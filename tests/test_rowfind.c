/* test_rowfind.c -- unit test for the owner of a search over a row
 * (we_rowfind.c), linked alone.  Always runs.
 *
 * What the user would see go wrong if a rule broke: Find stopping on half
 * an accented letter, a case insensitive search turning `\w` into `\W`, a
 * word boundary at the edge of a block judged on a cut row, `^` or `$`
 * found in the middle of a long line that the editor wrapped, Change All
 * with `^` or `x*` standing on one place for ever or writing inside its own
 * text, a whole word search that takes `a_foo` for `foo`, Replace All on a
 * row of twenty thousand bytes taking seconds.
 *
 * Built from this file:
 *   test_rowfind         PCRE2 through its JIT where the library has one;
 *   test_rowfind_nojit   WPE_ROWFIND_TEST_NO_JIT: the interpreter on a system
 *                        that has a JIT.  Its digest and its counts of work
 *                        are the same constants as the plain build's, which
 *                        is the proof that the two matchers agree;
 *   test_rowfind_utfcheck  WPE_ROWFIND_TEST_UTFCHECK: the engine's own check
 *                        that a text is UTF-8 is never skipped, and any
 *                        complaint, or an answer inside a stand-in, fails;
 *   test_rowfind_split   WPE_ROWFIND_TEST_FORCE_SPLIT: the two-bracket
 *                        spelling a library older than 10.48 needs, forced
 *                        on this one;
 *   test_rowfind_bound   WPE_ROWFIND_TEST_ENGINE_MAX: the longest engine text
 *                        lowered to a megabyte.
 * Each runs its passes under the C locale, C.UTF-8 and en_US.iso885915, and
 * the digest of a fixed table under seven locales (a pass whose locale is
 * missing says so and is skipped).
 *
 * Rows that can kill or hang the engine run in a child (run_isolated), so a
 * crash is a FAIL that names the row (a search that never ends is the hang
 * guard's line, tests/test_watchdog.h); a row is also run on a row placed so
 * that the byte after it is on an unmapped page (the contract is one byte,
 * the line break), and a row with no byte behind it at all must not be read
 * past its end.
 *
 * The differential: for every character start p of a random row PCRE2 is
 * run by hand from p and the match taken only if it starts at p; the filters
 * (scope, whole characters, words, empty hits, the row's kind) are applied in
 * plain code below.  Backward the reference takes the hits of a look forward
 * from the scope's start, each behind the one before it, and keeps the last
 * that ends at or before the place the search goes back from.  The owner,
 * which starts near that place when it knows the row, must give the same hit.  With Case sensitive off
 * the reference runs the engine case-sensitively over the owner's own
 * pattern (wpe_rowfind_engine_pattern, which has rows of its own) and a row
 * it folds itself with the table, keeping its own map of columns by
 * character; the rows of casefold_rows pin the answers by name, and the
 * brackets are checked by brute force against the answers with Case sensitive
 * on.
 *
 * ROWFIND_ITERS sets the random rows per pass (default 20000);
 * ROWFIND_NO_PERF=1 skips the speed bounds (a sanitizer build). */
/* The scenario tag goes here when the manifest rows are added, with the
   callers' pass. */
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include <ctype.h>
#include <limits.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../we_rowfind.h"
#include "../we_rowfind_dialect.h"
#include "../we_rowfind_fold.h"
#include "../we_utf8.h"
#include "../we_sanitize.h"
#include "test_watchdog.h"

#ifndef MAP_ANON
#define MAP_ANON MAP_ANONYMOUS
#endif

#define SW_CASE   128
#define SW_WORD    64
#define SW_REGEX   32
#define BWD  0x1000u   /* the test's own: search backward (row_search) */
#define AFT  WPE_ROWFIND_AFTER_HIT
#define KIND_BOTH (WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE)

static int fails, checks;
static const char *pass_name = "";

/** row_search - Ask the owner: wpe_rowfind_row, or with BWD in @how
 *  wpe_rowfind_row_back from @to in the scope from @from to the row's end. */
static int row_search(const FIND *fd, const unsigned char *row, int len, unsigned kind, int from,
                      int to, unsigned how, WpeRowHit *hit)
{
 WpeRowHit scope;

 if (!(how & BWD))
  return(wpe_rowfind_row(fd, row, len, kind, from, to, how, hit));
 scope.so = from;
 scope.eo = len;
 return(wpe_rowfind_row_back(fd, row, len, kind, &scope, to, how & ~BWD, hit));
}

static void fail(const char *what)
{
 printf("FAIL [%s]: %s\n", pass_name, what);
 fails++;
}

/* ---- a deterministic generator ---- */

static uint64_t rng_state = 88172645463325252ULL;

static unsigned rnd(unsigned n)
{
 rng_state ^= rng_state << 13;
 rng_state ^= rng_state >> 7;
 rng_state ^= rng_state << 17;
 return((unsigned)((rng_state >> 11) % n));
}

/* ---- what the engine is ---- */

/** engine_version - The PCRE2 version the program runs against. */
static const char *engine_version(void)
{
 static char text[64];

 pcre2_config(PCRE2_CONFIG_VERSION, text);
 return(text);
}

/** engine_jit_name - Where a search runs here: "JIT" or "interpreter". */
static const char *engine_jit_name(void)
{
 return(wpe_rowfind_test_jit() ? "JIT" : "interpreter");
}

/* ---- the reference: the engine run by hand on every character start ---- */


/* A place start: the first byte of a letter with its accents, of a character,
   of an emoji sequence. */
static int ref_is_start(const unsigned char *row, int len, int p)
{
 return(e_utf8_place_floor(row, len, p) == p);
}

/* A code point start: where the engine may begin a match. */
static int ref_is_code_point(const unsigned char *row, int len, int p)
{
 return(e_utf8_glyph_floor(row, len, p) == p);
}

/* A character of a word, written here again on purpose: `_`, a letter, a digit
   or a mark of any script, the two joiners, and a stray byte that is a letter in
   Latin-1, by the code point the owner gives it. */
#define REF_WORD "(?:_|\\p{L}|\\p{N}|\\p{M}|\\x{200C}|\\x{200D}|\\x{10FEAA}|\\x{10FEB5}|\\x{10FEBA}|" \
 "(?![\\x{10FED7}\\x{10FEF7}])[\\x{10FEC0}-\\x{10FEFF}])"

/** ref_word_at - Is the character at byte @p of @row one of a word? */
static int ref_word_at(const unsigned char *row, int len, int p)
{
 static pcre2_code *re;
 static pcre2_match_data *md;
 unsigned char one[8];
 int cp, n = e_utf8_scalar_at(row + p, len - p, &cp), err;
 PCRE2_SIZE off;

 if (re == NULL)
 {
  re = pcre2_compile((PCRE2_SPTR)"^" REF_WORD "$", PCRE2_ZERO_TERMINATED, PCRE2_UTF | PCRE2_UCP, &err, &off, NULL);
  md = re != NULL ? pcre2_match_data_create_from_pattern(re, NULL) : NULL;
 }
 if (md == NULL)
  return(0);
 if (cp == E_UTF8_NO_CHARACTER)
  cp = n > 1 ? WPE_ROWFIND_STANDIN_BAD_GLYPH : WPE_ROWFIND_STANDIN_BASE + row[p];
 n = e_utf8_encode(cp, one);
 return(pcre2_match(re, one, (PCRE2_SIZE)n, 0, 0, md, NULL) > 0);
}

static void ref_escape(const char *text, char *out)
{
 for (; *text; text++)
 {
  if (strchr("\\^$.[]|()*+?{}", *text) != NULL)
   *out++ = '\\';
  *out++ = *text;
 }
 *out = '\0';
}

/* ---- what the engine reads: the reference's own stand-ins ---- */

/* How many rows the reference gave the engine with a stand-in in them (the
   row or the Find text), so a log shows the path ran: more than 0. */
static int ref_standin_rows;

/* The engine's text of a row or a Find text, with the tables between the two
   sets of columns.  Written here on its own, from the glyph rule of we_utf8.h
   and the constants of we_rowfind.h, and not from the owner's code: the
   loop and the tables are what a mistake of the owner's would be caught by. */
typedef struct {
 unsigned char *eng;
 int eng_len;
 int *to_engine;     /* row column -> engine column, defined on every column */
 int *to_row;        /* engine column -> row column, -1 inside a stand-in */
 int count;          /* the glyphs that were replaced */
} RefText;

/** ref_standin_for - The code point that stands for the glyph at @s, or 0 when
 * the glyph is read as it is.  @n receives the glyph's bytes. */
static int ref_standin_for(const unsigned char *s, int avail, int *n)
{
 int cp, cols;

 *n = e_utf8_glyph_at(s, avail, &cp, &cols);
 if (cp != 0 || s[0] < 0x80)
  return(0);
 if (*n == 1)
  return(WPE_ROWFIND_STANDIN_BASE + s[0]);
 return(WPE_ROWFIND_STANDIN_BAD_GLYPH);
}

/** ref_text_alloc - The buffers for a text of @len bytes: up to
 * E_UTF8_MAX_BYTES engine bytes for each. */
static void ref_text_alloc(RefText *t, int len)
{
 size_t n = (size_t)(len > 0 ? len : 0);

 t->eng = malloc(E_UTF8_MAX_BYTES * n + 1);
 t->to_engine = malloc(sizeof(int) * (n + 1));
 t->to_row = malloc(sizeof(int) * (E_UTF8_MAX_BYTES * n + 1));
 t->count = 0;
}

/** ref_glyph_bytes - The bytes the reference gives the engine for the glyph at @in.
 * @standins: the engine reads characters, so a glyph that is no character is
 * a stand-in; @fold: Case sensitive is off, so a character is its fold.
 * @n receives the glyph's bytes in the row; @repl receives 1 when the engine's
 * bytes are not the glyph's own, and @standin 1 when it is a stand-in.
 * Return: the bytes written to @bytes.  The fold is the table's, asked of
 * wpe_rowfind_fold (it has its own rows); the rest is written here. */
static int ref_glyph_bytes(const unsigned char *in, int avail, int standins, int fold, int *n,
                           int *repl, int *standin, unsigned char bytes[E_UTF8_MAX_BYTES])
{
 int cp = 0, cols, m, stand = standins ? ref_standin_for(in, avail, n) : 0;

 *repl = 0;
 *standin = 0;
 if (stand != 0)
 {
  *repl = 1;
  *standin = 1;
  return(e_utf8_encode(stand, bytes));
 }
 *n = e_utf8_glyph_at(in, avail, &cp, &cols);
 if (in[0] < 0x80)
  cp = in[0];
 if (cp != 0 && fold && wpe_rowfind_fold(cp) != cp)
 {
  m = e_utf8_encode(wpe_rowfind_fold(cp), bytes);
  *repl = 1;
  return(m);
 }
 memcpy(bytes, in, (size_t)*n);
 return(*n);
}

/** ref_text_engine - The text with a stand-in for each glyph that is no UTF-8
 * where @standins, and the fold of each character where @fold.  A column
 * inside what the engine reads for a replaced glyph is no column of the row. */
static void ref_text_engine(const unsigned char *in, int len, RefText *t, int standins, int fold)
{
 int i = 0, e = 0, n, k, m, repl, standin;
 unsigned char bytes[E_UTF8_MAX_BYTES];

 while (i < len)
 {
  m = ref_glyph_bytes(in + i, len - i, standins, fold, &n, &repl, &standin, bytes);
  if (standin)
   t->count++;
  for (k = 0; k < n; k++)
   t->to_engine[i + k] = repl ? e : e + k;
  for (k = 0; k < m; k++)
  {
   t->eng[e + k] = bytes[k];
   t->to_row[e + k] = (repl && k > 0) ? -1 : (repl ? i : i + k);
  }
  e += m;
  i += n;
 }
 t->eng[e] = '\0';
 t->to_engine[len] = e;
 t->to_row[e] = len;
 t->eng_len = e;
}

/** ref_text_make - Make the engine's text of the @len bytes at @in, as the
 * owner reads it: with a stand-in where the engine reads characters, and its
 * fold when @fold. */
static void ref_text_make(const unsigned char *in, int len, int fold, RefText *t)
{
 if (len < 0)
  len = 0;
 ref_text_alloc(t, len);
 ref_text_engine(in, len, t, 1, fold);
}

/** ref_text_free - Free what ref_text_make made. */
static void ref_text_free(RefText *t)
{
 free(t->eng);
 free(t->to_engine);
 free(t->to_row);
}

/* The options PCRE2 compiles with, written here again from the dialect's
   contract: UTF and Unicode properties, a dot that takes a line break, a `$`
   at the very end only, and never caseless. */
#define REF_OPTIONS (PCRE2_UTF | PCRE2_UCP | PCRE2_DOTALL | PCRE2_DOLLAR_ENDONLY)

/** ref_whole_words - The PCRE2 text @pcre2 for Whole Words, written here again
 * on purpose: no word character before it and none after it (as ref_word_at
 * reads one).  Return: a text for the caller to free. */
static char *ref_whole_words(const char *pcre2)
{
 static const char word[] = REF_WORD;
 size_t room = strlen(pcre2) + 2 * strlen(word) + 16;
 char *out = malloc(room);

 if (out != NULL)
  snprintf(out, room, "(?<!%s)(?:%s)(?!%s)", word, pcre2, word);
 return(out);
}

/** ref_compile - Compile the POSIX text @pat through the dialect, with no
 * callouts, as the reference does.  Return: the code, or NULL when the dialect
 * refuses the text or PCRE2 does. */
static pcre2_code *ref_compile(const char *pat, int whole_words)
{
 size_t cap = WPE_DIALECT_OUT_SIZE(strlen(pat));
 char *out = malloc(cap), *wrapped = NULL;
 pcre2_code *code = NULL;
 PCRE2_SIZE off;
 int err;

 if (out != NULL && wpe_rowfind_say_pcre2_flags(pat, out, cap, WPE_DIALECT_NO_CALLOUTS) == NULL)
 {
  if (whole_words)
   wrapped = ref_whole_words(out);
  code = pcre2_compile((PCRE2_SPTR)(wrapped != NULL ? wrapped : out), PCRE2_ZERO_TERMINATED, REF_OPTIONS,
                       &err, &off, NULL);
 }
 free(wrapped);
 free(out);
 return(code);
}

/* What ref_exec answers when PCRE2 gave up (its own match limit, on a text
   the owner's bound may refuse): the row is not compared.  The flags of a
   call: the row is not at the start, or not at the end, of its line. */
#define REF_UNKNOWN (-2)
#define REF_NOTBOL 1
#define REF_NOTEOL 2

/** ref_exec - One pcre2_match of the reference from the engine column @epos of
 * the engine's text @t, with the whole text.
 * Return: 1 a match (columns in @m), 0 none, REF_UNKNOWN when PCRE2 gave up. */
static int ref_exec(const pcre2_code *code, pcre2_match_data *md, const RefText *t, int epos,
                    int flags, PCRE2_SIZE m[2])
{
 uint32_t options = 0;
 PCRE2_SIZE *ov;
 int rc;

 if (flags & REF_NOTBOL)
  options |= PCRE2_NOTBOL;
 if (flags & REF_NOTEOL)
  options |= PCRE2_NOTEOL;
 rc = pcre2_match(code, t->eng, (PCRE2_SIZE)t->eng_len, (PCRE2_SIZE)epos, options, md, NULL);
 if (rc == PCRE2_ERROR_NOMATCH)
  return(0);
 if (rc < 0)
  return(REF_UNKNOWN);
 ov = pcre2_get_ovector_pointer(md);
 m[0] = ov[0];
 m[1] = ov[1];
 return(1);
}

/** ref_pattern_of_owner - The pattern the owner compiled for @fd, in @pt, for
 * a search with Case sensitive off: its fold, brackets included, is the owner's
 * and has rows of its own (the pattern rows and the bracket brute force).
 * Return: 0 taken, -1 when the owner refuses or cannot compile it. */
static int ref_pattern_of_owner(const FIND *fd, RefText *pt)
{
 const char *own = wpe_rowfind_engine_pattern(fd);
 size_t n;

 if (own == NULL)
  return(-1);
 n = strlen(own);
 ref_text_alloc(pt, (int)n);
 memcpy(pt->eng, own, n + 1);
 pt->eng_len = (int)n;
 return(0);
}

/** ref_compile_text - Make the POSIX text of the Find text @fd as the owner
 * does: with Case sensitive on the characters its escapes name written out
 * when it is an expression, escaped when it is a plain text, and a stand-in
 * for each glyph that is no UTF-8; with it off the owner's own pattern
 * (ref_pattern_of_owner).  It is then said to PCRE2 by the dialect.
 * @pt: receives the pattern's engine text, for the caller to free.
 * Return: the code, or NULL when the text does not compile. */
static pcre2_code *ref_compile_text(const FIND *fd, RefText *pt)
{
 char pat[2 * E_FIND_TEXT_MAX + 4];

 if (!(fd->sw & SW_CASE))
 {
  if (ref_pattern_of_owner(fd, pt) != 0)
  {
   ref_text_alloc(pt, 0);
   return(NULL);
  }
  return(ref_compile((const char *)pt->eng, (fd->sw & SW_WORD) != 0));
 }
 if (fd->sw & SW_REGEX)
 {
  if (wpe_rowfind_name_characters(fd->search, pat, sizeof pat) != NULL)
  {
   ref_text_alloc(pt, 0);
   return(NULL);
  }
 }
 else
  ref_escape(fd->search, pat);
 ref_text_make((const unsigned char *)pat, (int)strlen(pat), 0, pt);
 return(ref_compile((const char *)pt->eng, (fd->sw & SW_WORD) != 0));
}

/* 1 a hit, 0 none, -1 the text does not compile, REF_UNKNOWN when PCRE2 gave
   up on a row (its own limit: the owner's bound may refuse it). */
static int ref_find(const FIND *fd, const unsigned char *row, int len, unsigned kind,
                    int from, int to, unsigned how, WpeRowHit *hit)
{
 pcre2_code *code;
 pcre2_match_data *md;
 RefText pt, rt;
 int p, found = 0, f, t, unknown = 0, limit;
 int back = (how & BWD) != 0, after = !back && (how & AFT);

 if (fd->search[0] == '\0')
  return(0);
 code = ref_compile_text(fd, &pt);
 if (code == NULL)
 {
  ref_text_free(&pt);
  return(-1);
 }
 md = pcre2_match_data_create_from_pattern(code, NULL);
 ref_text_make(row, len, !(fd->sw & SW_CASE), &rt);
 if (pt.count > 0 || rt.count > 0)
  ref_standin_rows++;
 if (from < 0)
  from = 0;
 if (to > len)
  to = len;
 f = from;
 while (f < len && !ref_is_start(row, len, f))
  f++;
 t = (to < 0) ? -1 : e_utf8_place_floor(row, len, to);
 limit = (back && f <= t) ? len : t;
 for (p = f; p <= limit; p++)
 {
  PCRE2_SIZE m[2];
  int flags = 0, so, eo, got;

  if (!ref_is_code_point(row, len, p))
   continue;
  if (p > 0 || !(kind & WPE_ROW_STARTS_LINE) || after)
   flags |= REF_NOTBOL;
  if (!(kind & WPE_ROW_ENDS_LINE))
   flags |= REF_NOTEOL;
  got = ref_exec(code, md, &rt, rt.to_engine[p], flags, m);
  if (got == REF_UNKNOWN)
  {
   unknown = 1;
   break;
  }
  if (got == 0)
   continue;
  so = rt.to_row[m[0]];
  eo = rt.to_row[m[1]];
  if (so != p || eo < 0)
   continue;
  if ((fd->sw & SW_REGEX) && so != eo)
  {
   /* a regular expression's hit that begins or ends inside a place is widened
      to the whole place; a plain text's is no hit */
   so = e_utf8_place_floor(row, len, so);
   if (!ref_is_start(row, len, eo))
    eo = e_utf8_place_end(row, e_utf8_place_floor(row, len, eo), len);
  }
  if (so < f || eo > limit || !ref_is_start(row, len, so) || !ref_is_start(row, len, eo))
   continue;
  if (so == eo)
  {
   if (so == 0 && !(kind & WPE_ROW_STARTS_LINE))
    continue;
   if (after && so == f)
    continue;
  }
  if (back && (eo > t || (so == t && (how & AFT))))
   break;
  hit->so = so;
  hit->eo = eo;
  found = 1;
  if (!back)
   break;
  after = 1;
  f = eo;
  p = eo - 1;   /* the next look starts behind the hit */
 }
 pcre2_match_data_free(md);
 pcre2_code_free(code);
 ref_text_free(&pt);
 ref_text_free(&rt);
 return(unknown ? REF_UNKNOWN : found);
}

/* ---- helpers for the rows ---- */

static FIND the_fd;

static const FIND *fd_for(const char *text, unsigned sw)
{
 memset(&the_fd, 0, sizeof the_fd);
 strncpy(the_fd.search, text, E_FIND_TEXT_MAX);
 the_fd.sw = sw;
 return(&the_fd);
}

/* A row as the editor holds it: its bytes, then the line break and a NUL, in
   a heap block of exactly that size.  The owner must never take the line
   break for text. */
static unsigned char *row_copy(const void *bytes, int len)
{
 unsigned char *r = malloc((size_t)(len > 0 ? len : 0) + 2);

 if (r == NULL)
 {
  printf("FAIL: out of memory\n");
  exit(1);
 }
 if (len > 0)
  memcpy(r, bytes, (size_t)len);
 r[len > 0 ? len : 0] = '\n';
 r[(len > 0 ? len : 0) + 1] = '\0';
 return(r);
}

/* ---- a row at the edge of a mapping ---- */

/* Where a row's bytes live: a heap block with the line break and a NUL
   behind it (ROW_COPY), or a mapping whose next byte after the line break is
   on an unmapped page (ROW_GUARDED), so a read at row[len + 1] is a fault. */
#define ROW_COPY    0
#define ROW_GUARDED 1
#define ROW_NO_BREAK 2   /* the byte after the range is unmapped too (the diagnostic) */

/* The bytes readable behind a guarded row: the line break, which is the
   contract.  A sanitizer's build keeps a NUL after the break, as row_copy
   does. */
#ifdef WPE_BUILT_WITH_ASAN
#define GUARD_TAIL 2
#else
#define GUARD_TAIL 1
#endif

static int row_mode = ROW_COPY;

typedef struct {
 unsigned char *bytes;
 void *map;          /* the mapping of a guarded row, else NULL */
 size_t map_len;
} TestRow;

/** test_page_size - The system's page size. */
static size_t test_page_size(void)
{
 long n = sysconf(_SC_PAGESIZE);

 return(n > 0 ? (size_t)n : 4096u);
}

/** row_guarded - Place a row with @tail bytes (1: the line break) behind it
 * and the next page unmapped, so that only the contract's byte is readable.
 * @row: receives the row and what row_drop needs. */
static void row_guarded(TestRow *row, const void *bytes, int len, int tail)
{
 size_t page = test_page_size(), at;
 unsigned char *base;

 base = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
 if (base == MAP_FAILED || mprotect(base + page, page, PROT_NONE) != 0)
 {
  printf("FAIL: cannot map a guard page\n");
  exit(1);
 }
 row->map = base;
 row->map_len = 2 * page;
 at = page - (size_t)len - (size_t)tail;
 row->bytes = base + at;
 if (len > 0)
  memcpy(row->bytes, bytes, (size_t)len);
 if (tail > 0)
  row->bytes[len] = '\n';
 if (tail > 1)
  row->bytes[len + 1] = '\0';
}

/** row_make - A row of the current mode's kind holding @len bytes. */
static void row_make(TestRow *row, const void *bytes, int len)
{
 row->map = NULL;
 row->map_len = 0;
 if (row_mode == ROW_GUARDED)
  row_guarded(row, bytes, len > 0 ? len : 0, GUARD_TAIL);
 else if (row_mode == ROW_NO_BREAK)
  row_guarded(row, bytes, len > 0 ? len : 0, 0);
 else
  row->bytes = row_copy(bytes, len);
}

/** row_drop - Free what row_make made. */
static void row_drop(TestRow *row)
{
 if (row->map != NULL)
  munmap(row->map, row->map_len);
 else
  free(row->bytes);
}

/* ---- a child for the rows that may kill or hang ---- */

#define ISOLATED_SECONDS 5   /* a row that has not ended by then is a hang */
#define ISOLATED_LONG_SECONDS 60   /* a row that may spend a long time before it dies, as the old engine did */

/** spawn_body - Run @body in a child and wait for it.
 * @name: what the child runs, for the hang guard's line.
 * @seconds: how long the child may take.
 * @st: receives the wait status; the child's exit status is 1 when a check
 * failed in it (the body's own FAIL lines are printed there) or the guard
 * ended it, else 0.  A child that has not ended in @seconds is ended
 * by the one hang guard of the C tests, which prints "FAIL: @name did not
 * finish within N s".
 * Return: 0 the child ran and was waited for, -1 fork or waitpid failed. */
static int spawn_body(const char *name, void (*body)(void), int seconds, int *st)
{
 int before = fails;
 pid_t pid;

 fflush(stdout);
 pid = fork();
 if (pid < 0)
  return(-1);
 if (pid == 0)
 {
  test_watchdog_arm(name, seconds);
  body();
  fflush(stdout);
  _exit(fails > before ? 1 : 0);
 }
 if (waitpid(pid, st, 0) != pid)
  return(-1);
 return(0);
}

/** run_isolated - Run @body in a child and fail @name when the child dies or fails.
 *
 * A crash of the engine, or a search that never ends, must be a FAIL that
 * names the row, not the end of the test.  The child's stdout is flushed
 * before the fork and its status says whether any check in it failed.  Any
 * non-zero status fails, whatever the signal or the exit code (a sanitizer
 * ends a crash with exit 1).
 * Return: 0 the child ended cleanly, else the wait status. */
static int run_isolated_for(const char *name, void (*body)(void), int seconds)
{
 int st;
 char msg[300];

 checks++;
 if (spawn_body(name, body, seconds, &st) != 0)
 {
  fail("fork or waitpid failed");
  return(-1);
 }
 if (WIFSIGNALED(st))
  snprintf(msg, sizeof msg, "%s: the engine or the owner died with signal %d", name, WTERMSIG(st));
 else if (WIFEXITED(st) && WEXITSTATUS(st) != 0)
  snprintf(msg, sizeof msg, "%s: a check failed in the child or it did not end in %d s (exit %d; its own line says which)",
           name, seconds, WEXITSTATUS(st));
 else
  return(0);
 fail(msg);
 return(st != 0 ? st : -1);
}

/** run_isolated - run_isolated_for with the usual five seconds. */
static int run_isolated(const char *name, void (*body)(void))
{
 return(run_isolated_for(name, body, ISOLATED_SECONDS));
}

/* One search over the @len bytes of @row (which may hold a NUL); the result
   is rc, and the columns when rc == 1. */
static int run_bytes(const char *text, unsigned sw, const char *row, int len, unsigned kind,
                     int from, int to, unsigned how, int *so, int *eo)
{
 WpeRowHit h = { -7, -7 };
 int rc;
 TestRow r;

 row_make(&r, row, len);
 rc = row_search(fd_for(text, sw), r.bytes, len, kind, from, to < 0 ? len : to, how, &h);
 row_drop(&r);
 if (so != NULL)
  *so = h.so;
 if (eo != NULL)
  *eo = h.eo;
 return(rc);
}

/* One search; the result is rc, and the columns when rc == 1. */
static int run(const char *text, unsigned sw, const char *row, unsigned kind,
               int from, int to, unsigned how, int *so, int *eo)
{
 return(run_bytes(text, sw, row, (int)strlen(row), kind, from, to, how, so, eo));
}

/** expect_sentence_refused - A text or a row Find cannot search: Find says
 * @sentence and finds nothing, never a silent "not found". Counts as one
 * check. */
static void expect_sentence_refused(const char *name, const char *text, const char *row, int len,
                                    int rc, const char *sentence)
{
 const char *err = wpe_rowfind_error();
 char msg[400];

 checks++;
 if (rc != -1 || err == NULL || strcmp(err, sentence) != 0)
 {
  snprintf(msg, sizeof msg, "%s: Find \"%s\" on %d bytes starting \"%.8s\": rc %d, error \"%s\"; "
           "Find must refuse the text and say \"%s\"",
           name, text, len, row, rc, err != NULL ? err : "(none)", sentence);
  fail(msg);
 }
}

/** expect_bytes - One named row over the @len bytes of @row: the answer, and
 * the columns when it is a hit. */
static void expect_bytes(const char *name, const char *text, unsigned sw, const char *row, int len,
                         unsigned kind, int from, int to, unsigned how, int want_rc,
                         int want_so, int want_eo)
{
 int so = -7, eo = -7, rc = run_bytes(text, sw, row, len, kind, from, to, how, &so, &eo);
 char msg[400];

 checks++;
 if (rc != want_rc || (rc == 1 && (so != want_so || eo != want_eo)))
 {
  snprintf(msg, sizeof msg, "%s: Find \"%s\" on %d bytes starting \"%.8s\": got rc %d %d..%d, want rc %d %d..%d",
           name, text, len, row, rc, so, eo, want_rc, want_so, want_eo);
  fail(msg);
 }
}

static void expect(const char *name, const char *text, unsigned sw, const char *row,
                   unsigned kind, int from, int to, unsigned how, int want_rc,
                   int want_so, int want_eo)
{
 expect_bytes(name, text, sw, row, (int)strlen(row), kind, from, to, how, want_rc, want_so, want_eo);
}

/* ---- the named rows ---- */

/** skip_row - Say a named row did not run because the system lacks what it
 * needs, by its name, so a log shows what was not proved here. */
static void skip_row(const char *name, const char *needs)
{
 printf("SKIP [%s]: %s: needs %s\n", pass_name, name, needs);
}

/** context_group_rows - An alternation beside a word edge, from inside the row. */
static void context_group_rows(void)
{
 /* the alternative that is no escape matches at 1 on its own; the other is no
    word start there, and the text before the start says so */
 expect("x or ba from 1", "x|\\ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 expect("B or ba from 1", "\\Ba|\\bq", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
}

/** place_rows - A hit that would end or begin inside a place: a regular
 * expression's is widened to the whole place, a plain text's is no hit. */
static void place_rows(void)
{
 /* "x", an e with its acute accent (3 bytes), "y" */
 const char *row = "xe\xCC\x81y";

 if (e_utf8_scalar_cols(0x301) != 0)
  return;                  /* a locale that knows no width-0 character has no marks: no place of several code points */

 expect("plain e is no hit inside e with its accent", "e", SW_CASE, row, KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("plain x then y finds y", "y", SW_CASE, row, KIND_BOTH, 0, -1, 0, 1, 4, 5);
 expect("a dot alone from 1 takes the place whole", ".", SW_REGEX | SW_CASE, row, KIND_BOTH, 1, -1, 0, 1, 1, 4);
 expect("an e in a regular expression is widened to its place", "e", SW_REGEX | SW_CASE, row, KIND_BOTH,
        0, -1, 0, 1, 1, 4);
 expect("the accent alone in a regular expression is the place", "\xCC\x81", SW_REGEX | SW_CASE, row,
        KIND_BOTH, 0, -1, 0, 1, 1, 4);
}

/** context_character_rows - What stands before the start decides a \b there:
 * a letter, a letter of two bytes, a stray byte, a NUL.
 *
 * The engine looks at the text before a start offset, so the owner hands it
 * the whole row and the start.  The expected answers are written out here,
 * not asked of the engine: the differential proves the owner agrees with the
 * engine, and these name what a user sees. */
static void context_character_rows(void)
{
 static const char after_nul[] = { 'x', 0, 'a', 'b' };

 expect("ba from 1", "\\ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 expect("lt a from 1", "\\<a", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 expect("Ba from 1", "\\Ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
 expect("ba after a space", "\\ba", SW_REGEX | SW_CASE, " ab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
 expect("b gt, a control with nothing behind it", "b\\>", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 1, 2, 3);
 expect_bytes("ba after a NUL", "\\ba", SW_REGEX | SW_CASE, after_nul, 4, KIND_BOTH, 2, -1, 0, 1, 2, 3);
 expect("ba after a letter of two bytes", "\\ba", SW_REGEX | SW_CASE, "\xC3\xA9" "ab", KIND_BOTH, 2, -1, 0, 0, 0, 0);
 expect("ba after a stray byte", "\\ba", SW_REGEX | SW_CASE, "\xE9" "ab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
 expect("w ICASE", "\\w+", SW_REGEX, "ab cd", KIND_BOTH, 0, -1, 0, 1, 0, 2);
 /* the block's end is a range, not the end of the text */
 expect("b boundary at to", "b\\b", SW_REGEX | SW_CASE, "abc", KIND_BOTH, 0, 2, 0, 0, 0, 0);
}

/** context_progress_rows - The search that goes on from a hit, with a
 * back-reference, with Whole words on, and a block's edge. */
static void context_progress_rows(void)
{
 /* \b at 1 of "abcd" is no boundary: the next one is the end of the row */
 expect("zero-width b going on from a hit", "\\b", SW_REGEX | SW_CASE, "abcd", KIND_BOTH, 1, -1, AFT, 1, 4, 4);
 /* the group of the text is group 2 of the expression that wraps it */
 expect("b (a) back-reference 1", "\\b(a)\\1", SW_REGEX | SW_CASE, " aab", KIND_BOTH, 1, -1, 0, 1, 1, 3);
 expect("b (a) back-reference 1 after a letter", "\\b(a)\\1", SW_REGEX | SW_CASE, "xaa", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 expect("whole words with b", "\\b.", SW_REGEX | SW_CASE | SW_WORD, "a a", KIND_BOTH, 1, -1, 0, 1, 2, 3);
 /* the block ends at 2: the `c` is outside it, so \b is judged inside */
 expect("b boundary at the block's end", "b\\b", SW_REGEX | SW_CASE, "abc", KIND_BOTH, 1, 2, 0, 0, 0, 0);
}

/** context_window_rows - A backward search goes on from a column inside the
 * row, and a word letter just before it must still count.
 *
 * The row is all letters: the only word start is column 0.  A look that takes
 * the place behind a hit for a word start would give another. */
#define TEST_LONG_WORD 40

static void context_window_rows(void)
{
 char row[TEST_LONG_WORD + 1];

 memset(row, 'a', sizeof row - 1);
 row[sizeof row - 1] = '\0';
 expect("backward ba over a long word", "\\ba", SW_REGEX | SW_CASE, row, KIND_BOTH, 0, -1, BWD, 1, 0, 1);
 expect("backward a gt over a long word", "a\\>", SW_REGEX | SW_CASE, row, KIND_BOTH, 0, -1, BWD, 1,
        (int)sizeof row - 2, (int)sizeof row - 1);
 expect("backward Ba over a long word", "\\Ba", SW_REGEX | SW_CASE, row, KIND_BOTH, 0, -1, BWD, 1,
        (int)sizeof row - 2, (int)sizeof row - 1);
}

/** context_rows - The rows of a word edge at a start inside the row. */
static void context_rows(void)
{
 context_character_rows();
 context_progress_rows();
 context_window_rows();
 context_group_rows();
 place_rows();
}

/** group_count_rows - A back-reference to a group other than the first finds
 * its text, from the start of the row, from inside it, and beside a word
 * edge. */
static void group_count_rows(void)
{
 expect("(a)(b) back-reference 2, direct", "(a)(b)\\2", SW_REGEX | SW_CASE, "abb", KIND_BOTH,
        0, -1, 0, 1, 0, 3);
 expect("(a)(b) back-reference 2 after a start", "(a)(b)\\2", SW_REGEX | SW_CASE, "xabb", KIND_BOTH,
        1, -1, 0, 1, 1, 4);
 expect("b (a)(b) back-reference 2", "\\b(a)(b)\\2", SW_REGEX | SW_CASE, " abb", KIND_BOTH,
        1, -1, 0, 1, 1, 4);
}

/** stale_source_rows - A row the owner reads in place is never taken for the
 * row it saved before, whatever its length.
 *
 * The owner keeps the last row it made an engine text for.  A row of the same
 * length as the saved one, with other bytes, must be read again: here the
 * second row has no stray byte and the third has one, all two bytes long, and
 * Find of the stray byte must hit the first and the third. */
static void stale_source_rows(void)
{
 expect_bytes("stray byte, first row", "\xFF", SW_CASE, "\xFF" "a", 2, KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect_bytes("stray byte, a row without it", "\xFF", SW_CASE, "ab", 2, KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect_bytes("stray byte, the same length again", "\xFF", SW_CASE, "\xFF" "b", 2, KIND_BOTH,
              0, -1, 0, 1, 0, 1);
}

#ifndef WPE_ROWFIND_TEST_ENGINE_MAX   /* the bound build refuses a row of a megabyte */
#define STALE_LONG_LEN ((1 << 20) + 8)   /* longer than a row the owner keeps a copy of */

/** stale_long_hit - Find a stray byte on a row of @len bytes of 'a' with the
 * byte @first at its start, and say whether it is a hit at 0..1. */
static int stale_long_hit(unsigned char first, int len)
{
 unsigned char *row = malloc((size_t)len + 2);
 WpeRowHit h = { -7, -7 };
 int rc;

 if (row == NULL)
  return(-1);
 memset(row, 'a', (size_t)len);
 row[0] = first;
 row[len] = '\n';
 row[len + 1] = '\0';
 rc = wpe_rowfind_row(fd_for("\xFF", SW_CASE), row, len, KIND_BOTH, 0, len, 0, &h);
 free(row);
 return(rc == 1 && h.so == 0 && h.eo == 1);
}

/** stale_long_source_rows - The same, for rows too long for the owner to keep:
 * a row with a stray byte, one without it and one with it again, all of the
 * same length, are hit, no hit, hit. */
static void stale_long_source_rows(void)
{
 int first = stale_long_hit(0xFF, STALE_LONG_LEN);
 int second = stale_long_hit('a', STALE_LONG_LEN);
 int third = stale_long_hit(0xFF, STALE_LONG_LEN);

 checks++;
 if (first < 0 || first != 1 || second != 0 || third != 1)
 {
  char msg[200];

  snprintf(msg, sizeof msg, "long rows of one length: got %d %d %d, want 1 0 1", first, second, third);
  fail(msg);
 }
}
#else
static void stale_long_source_rows(void)
{
 skip_row("long rows of one length", "a build whose bound is above a megabyte");
}
#endif

#if defined(WPE_ROWFIND_TEST_ENGINE_MAX) || defined(WPE_ROWFIND_TEST_HUGE_ROWS)
/** refused_row_rc - What a row the owner cannot make an engine text of gives:
 * no hit (0), and the search goes on. */
static int refused_row_rc(void)
{
 return(0);
}
#endif

#ifdef WPE_ROWFIND_TEST_ENGINE_MAX
/* ---- the longest engine text (a build with a lower bound) ---- */

#define BIG_PREFIX     "zz"
#define BIG_PREFIX_LEN 2
#define BIG_LIMIT      WPE_ROWFIND_TEST_ENGINE_MAX
#define BIG_STANDIN_BYTES 4   /* what a stray byte is to the engine (E_UTF8_MAX_BYTES) */

/** big_row_expect - Find BIG_PREFIX on a row of it and @count bytes of @fill.
 * @want_rc: 1 for the hit at 0..2, 0 for the row the owner refuses, which is
 * no hit and no stop. */
static void big_row_expect(const char *name, int fill, int count, int want_rc)
{
 int len = BIG_PREFIX_LEN + count;
 unsigned char *row = malloc((size_t)len + 2);
 WpeRowHit h = { -7, -7 };
 int rc;
 char msg[300];

 if (row == NULL)
 {
  skip_row(name, "memory for the row");
  return;
 }
 memcpy(row, BIG_PREFIX, BIG_PREFIX_LEN);
 memset(row + BIG_PREFIX_LEN, fill, (size_t)count);
 row[len] = '\n';
 row[len + 1] = '\0';
 rc = wpe_rowfind_row(fd_for(BIG_PREFIX, SW_CASE), row, len, KIND_BOTH, 0, len, 0, &h);
 free(row);
 checks++;
 if (rc != want_rc || (rc == 1 && (h.so != 0 || h.eo != BIG_PREFIX_LEN)))
 {
  snprintf(msg, sizeof msg, "%s: %d bytes, got rc %d %d..%d, want rc %d", name, len, rc, h.so, h.eo,
           want_rc);
  fail(msg);
 }
}

/** engine_length_rows - The owner refuses a row by the length of its engine
 * text, not by the worst case.
 *
 * An ASCII row is its own engine text, so it is searched up to the bound; a
 * row of stray bytes grows four times and is refused at a quarter of it. */
static void engine_length_rows(void)
{
 big_row_expect("ascii row over a quarter of the bound", 'a', BIG_LIMIT / 2, 1);
 big_row_expect("ascii row at the bound", 'a', BIG_LIMIT - BIG_PREFIX_LEN, 1);
 big_row_expect("ascii row past the bound", 'a', BIG_LIMIT - BIG_PREFIX_LEN + 1, refused_row_rc());
 big_row_expect("stand-in row at the bound", 0xFF,
                (BIG_LIMIT - BIG_PREFIX_LEN) / BIG_STANDIN_BYTES, 1);
 big_row_expect("stand-in row past the bound", 0xFF,
                (BIG_LIMIT - BIG_PREFIX_LEN) / BIG_STANDIN_BYTES + 1, refused_row_rc());
}
#endif

#ifdef WPE_ROWFIND_TEST_HUGE_ROWS
/* ---- rows of half a gigabyte and more ---- */

#define HUGE_ASCII_OVER_OLD_MAX 100            /* bytes past the old worst-case limit */
#define HUGE_STANDIN_OVER_INT   16             /* stray bytes past a quarter of INT_MAX */

/** huge_row_expect - Find "zz" on a row of it and @count bytes of @fill, built in place. */
static void huge_row_expect(const char *name, int fill, int count, int want_rc)
{
 int len = 2 + count;
 unsigned char *row = malloc((size_t)len + 2);
 WpeRowHit h = { -7, -7 };
 int rc;
 char msg[300];

 if (row == NULL)
 {
  skip_row(name, "memory for the row");
  return;
 }
 memcpy(row, "zz", 2);
 memset(row + 2, fill, (size_t)count);
 row[len] = '\n';
 row[len + 1] = '\0';
 rc = wpe_rowfind_row(fd_for("zz", SW_CASE), row, len, KIND_BOTH, 0, len, 0, &h);
 free(row);
 checks++;
 if (rc != want_rc || (rc == 1 && (h.so != 0 || h.eo != 2)))
 {
  snprintf(msg, sizeof msg, "%s: %d bytes, got rc %d %d..%d, want rc %d", name, len, rc, h.so, h.eo,
           want_rc);
  fail(msg);
 }
}

/** huge_row_rows - The real limit: an ASCII row past what a worst-case limit
 * allowed is searched, and a row of stray bytes whose engine text would not
 * fit an int is no hit, not a wrapped size. */
static void huge_row_rows(void)
{
 huge_row_expect("ascii row past the old limit", 'a', INT_MAX / 4 + HUGE_ASCII_OVER_OLD_MAX, 1);
 huge_row_expect("stand-in row whose engine text overflows an int", 0xFF,
                 INT_MAX / 4 + HUGE_STANDIN_OVER_INT, refused_row_rc());
}
#endif

/** whole_word_edge_rows - Whole Words at the edges of a word: a letter beyond
 * ASCII, a digit and `_` touch a word, a mark does not, the row's ends are
 * edges, and the engine looks for the whole-word hit among all the ways the
 * text can match, with Case sensitive on and off. */
static void whole_word_edge_rows(void)
{
 static const unsigned on = SW_CASE | SW_WORD, off = SW_WORD;
 unsigned sw;

 for (sw = 0; sw < 2; sw++)
 {
  unsigned c = sw ? on : off;

  expect("word edge: a digit after touches", "foo", c, "foo1 foo", KIND_BOTH, 0, -1, 0, 1, 5, 8);
  expect("word edge: a digit before touches", "foo", c, "1foo foo", KIND_BOTH, 0, -1, 0, 1, 5, 8);
  expect("word edge: a letter beyond ASCII before touches", "foo", c, "\xC3\xA9" "foo foo", KIND_BOTH,
         0, -1, 0, 1, 6, 9);
  expect("word edge: a letter beyond ASCII after touches", "foo", c, "foo\xC3\xA9 foo", KIND_BOTH,
         0, -1, 0, 1, 6, 9);
  expect("word edge: a capital beyond ASCII before touches", "foo", c, "\xC3\x89" "foo foo", KIND_BOTH,
         0, -1, 0, 1, 6, 9);
  expect("word edge: a CJK letter before touches", "x", c, "\xE4\xB8\x80x x", KIND_BOTH, 0, -1, 0, 1, 5, 6);
  expect("word edge: a stray byte after touches", "foo", c, "foo\xE9 foo", KIND_BOTH, 0, -1, 0, 1, 5, 8);
  expect("word edge: marks do not touch", "foo", c, "(foo)", KIND_BOTH, 0, -1, 0, 1, 1, 4);
  expect("word edge: the row's ends are edges", "foo", c, "foo", KIND_BOTH, 0, -1, 0, 1, 0, 3);
  expect("word edge: backward takes the last whole word", "a", c, "a ba a x", KIND_BOTH, 0, -1, BWD, 1, 5, 6);
 }
 expect("word edge: a longer way of matching is taken", "foo|foobar", on | SW_REGEX, "foobar", KIND_BOTH,
        0, -1, 0, 1, 0, 6);
 expect("word edge: a long run of one letter", "a+", on | SW_REGEX, "xaaaaaaaaaaaaaaaaaaa b a", KIND_BOTH,
        0, -1, 0, 1, 23, 24);
 expect("word edge: no empty hit between two letters", "x*", on | SW_REGEX, "ab", KIND_BOTH, 0, -1, 0, 0, 0, 0);
}

static void named_rows(void)
{
 const char *e_acute = "\xC3\xA9", *E_acute = "\xC3\x89";
 int so, eo, rc, i;

 group_count_rows();
 stale_source_rows();
 stale_long_source_rows();
 context_rows();
 expect("b at to", "b", SW_CASE, "abc", KIND_BOTH, 0, 2, 0, 1, 1, 2);
 expect("c at to", "c", SW_CASE, "abc", KIND_BOTH, 0, 2, 0, 0, 0, 0);
 /* the row's kind */
 expect("c$", "c$", SW_REGEX | SW_CASE, "abc", KIND_BOTH, 0, -1, 0, 1, 2, 3);
 expect("c$ not the end of the line", "c$", SW_REGEX | SW_CASE, "abc", WPE_ROW_STARTS_LINE,
        0, -1, 0, 0, 0, 0);
 expect("c$ past to", "c$", SW_REGEX | SW_CASE, "abc", KIND_BOTH, 0, 2, 0, 0, 0, 0);
 expect("^a not the start of the line", "^a", SW_REGEX | SW_CASE, "abc", WPE_ROW_ENDS_LINE,
        0, -1, 0, 0, 0, 0);
 /* an empty match is a position, found once */
 expect("^ fresh", "^", SW_REGEX, "abc", KIND_BOTH, 0, -1, 0, 1, 0, 0);
 expect("^ after a hit", "^", SW_REGEX, "abc", KIND_BOTH, 0, -1, AFT, 0, 0, 0);
 expect("^ on a continuation row", "^", SW_REGEX, "abc", WPE_ROW_ENDS_LINE, 0, -1, 0, 0, 0, 0);
 expect("$ fresh", "$", SW_REGEX, "abc", KIND_BOTH, 0, 3, 0, 1, 3, 3);
 expect("$ after a hit, backward", "$", SW_REGEX, "abc", KIND_BOTH, 0, 3, AFT | BWD, 0, 0, 0);
 expect("x* fresh", "x*", SW_REGEX, "abc", KIND_BOTH, 0, -1, 0, 1, 0, 0);
 expect("x* after a hit from 1", "x*", SW_REGEX, "abc", KIND_BOTH, 1, -1, AFT, 1, 2, 2);
 expect("x* on a continuation row", "x*", SW_REGEX, "abc", WPE_ROW_ENDS_LINE, 0, -1, 0, 1, 1, 1);
 expect("x* backward fresh", "x*", SW_REGEX, "ab", KIND_BOTH, 0, -1, BWD, 1, 2, 2);
 expect("x* backward after a hit", "x*", SW_REGEX, "ab", KIND_BOTH, 0, -1, BWD | AFT, 1, 1, 1);
 expect("a* hit with text, from 0", "a*", SW_REGEX, "aab", KIND_BOTH, 0, -1, AFT, 1, 0, 2);
 /* going on from a hit at a line's start (Change All with nothing for New
    Text) has passed the ^: `^a` on "aab" is replaced once, `^.` once */
 expect("^a after a hit at column 0", "^a", SW_REGEX, "ab", KIND_BOTH, 0, -1, AFT, 0, 0, 0);
 expect("^. after a hit at column 0", "^.", SW_REGEX, "bc", KIND_BOTH, 0, -1, AFT, 0, 0, 0);
 expect("^a fresh", "^a", SW_REGEX, "ab", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect("^a backward after a hit", "^a", SW_REGEX, "aab", KIND_BOTH, 0, 2, BWD | AFT, 1, 0, 1);
 /* whole characters */
 expect(". is a character", ".", SW_REGEX, "\xC3\xA9" "a", KIND_BOTH, 0, -1, 0, 1, 0, 2);
 expect("e acute ICASE finds E acute", e_acute, 0, E_acute, KIND_BOTH, 0, -1, 0, 1, 0, 2);
 expect("e acute ICASE finds E acute, regular", e_acute, SW_REGEX, E_acute, KIND_BOTH, 0, -1, 0, 1, 0, 2);
 expect("[e acute] on A tilde", "[\xC3\xA9]", SW_REGEX, "\xC3\x83", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("[copyright] on e acute", "[\xC2\xA9]", SW_REGEX, "\xC3\xA9", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("e acute ICASE is no fold of U+3A40", e_acute, 0, "\xE3\xA9\x80", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 /* plain text goes through the engine as text */
 expect("plain a.b", "a.b", SW_CASE, "axb a.b", KIND_BOTH, 0, -1, 0, 1, 4, 7);
 expect("plain a*b", "a*b", SW_CASE, "aab a*b", KIND_BOTH, 0, -1, 0, 1, 4, 7);
 expect("plain ICASE", "AbC", 0, "xaBc", KIND_BOTH, 0, -1, 0, 1, 1, 4);
 expect("plain ASCII on a lone 0xE9", "a", SW_CASE, "\xE9" "a", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 expect("plain 0xE9", "\xE9", SW_CASE, "x\xE9y", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 expect("plain 0xFF", "\xFF", SW_CASE, "x\xFFy", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 /* an empty text finds nothing; a bad expression is an error */
 expect("empty text", "", 0, "abc", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("empty text, expression", "", SW_REGEX, "abc", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("bad expression", "(", SW_REGEX | SW_WORD, "abc", KIND_BOTH, 0, -1, 0, -1, 0, 0);
 checks++;
 if (wpe_rowfind_error() == NULL || wpe_rowfind_error()[0] == '\0')
  fail("bad expression: wpe_rowfind_error says nothing");
 expect("good text clears the error", "a", SW_CASE, "abc", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 checks++;
 if (wpe_rowfind_error() != NULL)
  fail("a text that compiles leaves an error");
 /* whole words */
 expect("word: _ is a word byte", "foo", SW_CASE | SW_WORD, "a_foo foo", KIND_BOTH, 0, -1, 0, 1, 6, 9);
 expect("word: accented letter is a word letter", "caf", SW_CASE | SW_WORD, "caf\xC3\xA9", KIND_BOTH,
        0, -1, 0, 0, 0, 0);
 expect("word: space then e acute", "caf", SW_CASE | SW_WORD, "caf \xC3\xA9", KIND_BOTH, 0, -1, 0, 1, 0, 3);
 expect("word: in angle quotes", "qu\xC3\xA9", SW_CASE | SW_WORD, "\xC2\xABqu\xC3\xA9\xC2\xBB", KIND_BOTH, 0, -1, 0, 1, 2, 6);
 expect("word: between a turned question mark and a dash", "qu\xC3\xA9", SW_CASE | SW_WORD,
        "\xC2\xBFqu\xC3\xA9\xE2\x80\x94", KIND_BOTH, 0, -1, 0, 1, 2, 6);
 expect("word: a part of a cyrillic word is none", "\xD0\xB4\xD0\xBE", SW_CASE | SW_WORD, "\xD0\xB4\xD0\xBE\xD0\xBC",
        KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("word: beside a Latin-1 letter is none", "a", SW_CASE | SW_WORD, "a\xF1o", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("word: beside a Latin-1 quote", "a", SW_CASE | SW_WORD, "a\xBB", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect("word: a later one, not the first only", "foo", SW_CASE | SW_WORD, "foo_x foo", KIND_BOTH,
        0, -1, 0, 1, 6, 9);
 expect("word: regular expression", "fo+", SW_CASE | SW_WORD | SW_REGEX, "xfoo fo", KIND_BOTH,
        0, -1, 0, 1, 5, 7);
 whole_word_edge_rows();
 /* backward */
 expect("backward b", "b", SW_CASE, "abab", KIND_BOTH, 0, 4, BWD, 1, 3, 4);
 expect("backward b to 3", "b", SW_CASE, "abab", KIND_BOTH, 0, 3, BWD, 1, 1, 2);
 expect("backward none", "b", SW_CASE, "abab", KIND_BOTH, 0, 1, BWD, 0, 0, 0);
 expect("backward aba, none over another", "aba", SW_CASE, "ababa", KIND_BOTH, 0, 5, BWD, 1, 0, 3);
 expect("backward aa counts from the start", "aa", SW_CASE, "aaaaa", KIND_BOTH, 0, 5, BWD, 1, 2, 4);
 expect("backward aa counts from the scope's start", "aa", SW_CASE, "aaaaa", KIND_BOTH, 1, 5, BWD, 1, 3, 5);
 expect("backward takes a run whole", "b+", SW_CASE | SW_REGEX, "abbb", KIND_BOTH, 0, 4, BWD, 1, 1, 4);
 expect("backward passes a hit it starts in", "b+", SW_CASE | SW_REGEX, "bb abbb", KIND_BOTH, 0, 6, BWD, 1, 0, 2);
 expect("backward, a letter behind an empty hit", "^|a", SW_CASE | SW_REGEX, "ab", KIND_BOTH, 0, 2, BWD, 1, 0, 1);
 /* the range */
 expect("from > to", "a", SW_CASE, "aaa", KIND_BOTH, 2, 1, 0, 0, 0, 0);
 expect("from > to backward", "a", SW_CASE, "aaa", KIND_BOTH, 2, 1, BWD, 0, 0, 0);
 expect("from inside a character", "a", SW_CASE, "\xC3\xA9" "a", KIND_BOTH, 1, -1, 0, 1, 2, 3);
 expect("to inside a character", ".", SW_REGEX, "a\xC3\xA9", KIND_BOTH, 0, 2, 0, 1, 0, 1);
 /* the look-behind probe: reports, and asserts what each build must say */
 rc = run("\\<b", SW_REGEX | SW_CASE, "ab", KIND_BOTH, 1, -1, 0, &so, &eo);
 checks++;
 if (rc == 1)
  fail("look-behind: \\<b on \"ab\" from 1 hit although the byte before it is a letter");
 /* a window that has to double: the hit is at the far start of a long row */
 {
  char row[2100];

  row[0] = 'a';
  for (i = 1; i < 2000; i++)
   row[i] = 'b';
  row[2000] = '\0';
  expect("backward doubles to the far start", "a", SW_CASE, row, KIND_BOTH, 0, -1, BWD, 1, 0, 1);
  expect("backward doubles, regular", "a", SW_CASE | SW_REGEX, row, KIND_BOTH, 0, -1, BWD, 1, 0, 1);
  expect("backward doubles, none", "x", SW_CASE | SW_REGEX, row, KIND_BOTH, 0, -1, BWD, 0, 0, 0);
 }
}

/* ---- the differential and the invariants ---- */

static const char *ALPHA = "abAB x_.\t-1";
static const char *UNITS[] = {
 "\xC3\xA9", "\xC3\x89", "\xE2\x86\x92", "\xFF", "\xE9", "\xC3\x83",
 /* the letters whose spellings take different numbers of bytes: the dotted
    capital I, the small and the capital letter with a swash tail, the A with
    a stroke, the capital sharp s, the Kelvin sign and the long s */
 "\xC4\xB0", "\xC9\x80", "\xC8\xBA", "\xE1\xBA\x9E", "\xE2\x84\xAA", "\xC5\xBF"
};
#define UNIT_COUNT 12

static int make_row(unsigned char *out, int max_len, int long_row)
{
 int n = long_row ? 1000 + (int)rnd(1000) : (int)rnd(15);
 int len = 0, k;

 if (n > max_len - 8)
  n = max_len - 8;
 while (len < n)
 {
  if (rnd(6) == 0)
  {
   const char *u = UNITS[rnd(UNIT_COUNT)];

   k = (int)strlen(u);
   memcpy(out + len, u, (size_t)k);
   len += k;
  }
  else
   out[len++] = (unsigned char)ALPHA[rnd((unsigned)strlen(ALPHA))];
 }
 return(len);
}

static const char *TOKENS[] = {
 "a", "b", "A", "x", "\xC3\xA9", "\xC3\x89", ".", "*", "+", "?", "^", "$", "\\w", "\\b",
 "\\<", "\\>", "[ab]", "(a|b)", "a*", "[\xC3\xA9]", "\\s", "_", " ", ".*", "x*", "\\B",
 "[A-Z]", "[^a]", "[\xC8\xBA]", "\xC4\xB0"
};
#define TOKEN_COUNT 30

static const char *PLAIN[] = {
 "a", "b", "ab", "A", "ab ", " ", "\xC3\xA9", "\xC3\x89", "x_", ".", "a.b", "(", "*", "\xE9", "\xFF", "-1",
 "\xC4\xB0", "\xE2\x84\xAA", "\xC5\xBF", "\xC8\xBA", "\xE1\xBA\x9E", "k"
};
#define PLAIN_COUNT 22

static void make_text(char *out, unsigned *sw)
{
 *sw = rnd(2) ? SW_CASE : 0;
 if (rnd(2))
  *sw |= SW_WORD;
 out[0] = '\0';
 if (rnd(2))
 {
  int n = 1 + (int)rnd(4);

  *sw |= SW_REGEX;
  while (n-- > 0)
   strcat(out, TOKENS[rnd(TOKEN_COUNT)]);
 }
 else
  strcpy(out, PLAIN[rnd(PLAIN_COUNT)]);
}

static int word_bytes_ok(const unsigned char *row, int len, int so, int eo)
{
 if (so > 0 && ref_word_at(row, len, e_utf8_glyph_floor(row, len, so - 1)))
  return(0);
 if (eo < len && ref_word_at(row, len, eo))
  return(0);
 return(1);
}

/* Rows the differential did not settle: PCRE2 gave up on the reference's
   by-hand calls, or the owner's bound stopped a text that runs for seconds. */
static int differential_skipped;

/** owner_stopped_by_bound - Did the last call of the owner end with the
 * sentence of the work bound or of the memory bound? */
static int owner_stopped_by_bound(void)
{
 const char *why = wpe_rowfind_error();

 return(why != NULL && (strcmp(why, WPE_DIALECT_S1) == 0 || strcmp(why, WPE_DIALECT_S1B) == 0));
}

/* Invariants of a hit that hold whatever the engine did. */
static void check_hit(const char *label, const FIND *fd, const unsigned char *row,
                      int len, int from, int to, unsigned how, const WpeRowHit *h)
{
 int f = from < 0 ? 0 : from, t = to > len ? len : to;

 while (f < len && !ref_is_start(row, len, f))
  f++;
 t = e_utf8_place_floor(row, len, t);
 if (h->so < f || h->so > h->eo || h->eo > t)
  fail(label), printf("   hit %d..%d outside [%d,%d]\n", h->so, h->eo, f, t);
 if (!ref_is_start(row, len, h->so) || !ref_is_start(row, len, h->eo))
  fail(label), printf("   hit %d..%d is not on character starts\n", h->so, h->eo);
 if ((fd->sw & SW_WORD) && !word_bytes_ok(row, len, h->so, h->eo))
  fail(label), printf("   whole word hit %d..%d has a word byte beside it\n", h->so, h->eo);
 if (h->so == h->eo && (how & AFT) && !(how & BWD) && h->so == f)
  fail(label), printf("   empty hit stands where the search starts\n");
 if (h->so == h->eo && (how & AFT) && (how & BWD) && h->so == t)
  fail(label), printf("   empty hit stands where the backward search starts\n");
}

/* One case of the differential: the owner against the reference, and the
   invariants of the owner's hit. */
static void compare_case(const char *text, unsigned sw, const unsigned char *tmp, int len,
                         unsigned kind, int from, int to, unsigned how, int it)
{
 unsigned char *row, *before;
 int rc_own, rc_ref;
 WpeRowHit own = { -1, -1 }, ref = { -1, -1 };
 const FIND *fd;
 char label[300];
 TestRow placed;

 row_make(&placed, tmp, len);
 row = placed.bytes;
 before = row_copy(tmp, len);
 fd = fd_for(text, sw);
 rc_own = row_search(fd, row, len, kind, from, to, how, &own);
 rc_ref = ref_find(fd, row, len, kind, from, to, how, &ref);
 checks++;
 snprintf(label, sizeof label, "differential: Find \"%s\" sw %u kind %u [%d,%d] how %u on %d bytes (it %d)",
          text, sw, kind, from, to, how, len, it);
 if (memcmp(row, before, (size_t)(len > 0 ? len : 0)) != 0)
  fail("the owner changed the row");
 if (rc_ref == REF_UNKNOWN || (rc_own == -1 && rc_ref != -1 && owner_stopped_by_bound()))
 {
  differential_skipped++;
  row_drop(&placed);
  free(before);
  return;
 }
 if (rc_own != rc_ref || (rc_own == 1 && (own.so != ref.so || own.eo != ref.eo)))
 {
  int b;

  fail(label);
  printf("   owner rc %d %d..%d, reference rc %d %d..%d\n   row:", rc_own, own.so, own.eo,
         rc_ref, ref.so, ref.eo);
  for (b = 0; b < len && b < 40; b++)
   printf(" %02X", row[b]);
  printf("\n");
  if (fails > 20)
   exit(1);
 }
 if (rc_own == 1)
  check_hit(label, fd, row, len, from, to, how, &own);
 row_drop(&placed);
 free(before);
}

/* @scenario SC-edit-model-56 */
static void differential(int iterations, int long_rows)
{
 int it;

 for (it = 0; it < iterations; it++)
 {
  unsigned char tmp[2100];
  char text[200];
  unsigned sw, kind = rnd(4), how = 0;
  int len, from, to;

  len = make_row(tmp, (int)sizeof tmp, long_rows);
  make_text(text, &sw);
  if (rnd(2))
   how |= BWD;
  if (rnd(3) == 0)
   how |= AFT;
  from = (int)rnd((unsigned)len + 3) - 1;
  to = (rnd(4) == 0) ? (int)rnd((unsigned)len + 3) - 1 : len - (int)rnd((unsigned)len + 1);
  if (to < from && rnd(4) != 0)
  {
   int room = len + 1 - (from < 0 ? 0 : from);

   to = from + (int)rnd((unsigned)(room > 0 ? room : 1));
  }
  compare_case(text, sw, tmp, len, kind, from, to, how, it);
 }
}

/* A row an engine of the C library read differently from the owner: a
   backward Find of a bracket with `?` over a row whose stray byte E9 stands
   before an accented capital. */
static const unsigned char fb_row[] = { 0x5F, 0x78, 0x62, 0x2D, 0x61, 0xE9, 0x2E, 0x61, 0x41, 0xC3, 0x89, 0x00 };
#define FB_ROW_LEN 11   /* the bytes before the zero, which makes it a C string for expect() */
#define FB_ROW_FROM 5
#define FB_ROW_TO 12
#define FB_ROW_SW (SW_CASE | SW_WORD | SW_REGEX)

static void window_rows(void);

/** stray_byte_rows - What Find does with a byte that is no UTF-8.
 *
 * A user who opens a Latin-1 file under a UTF-8 locale sees each such byte
 * as one replacement glyph, and Find treats it as one character of its own
 * on every system: `.` finds it, the same byte in the Find text finds it,
 * and it is neither the letter it would be in Latin-1 nor another stray
 * byte.  A glyph of the right shape that is no character (an overlong form,
 * a surrogate) is one such character too, and all of them are the same one
 * to Find. */
static void stray_byte_rows(void)
{
 expect(". finds e acute before a stray byte", ".", SW_REGEX, "\xC3\xA9\xE9", KIND_BOTH, 0, -1, 0, 1, 0, 2);
 expect("e acute ICASE finds E acute before a stray byte", "\xC3\xA9", 0, "\xC3\x89\xFF", KIND_BOTH,
        0, -1, 0, 1, 0, 2);
 expect(". finds a stray byte", ".", SW_REGEX, "x\xE9", KIND_BOTH, 1, -1, 0, 1, 1, 2);
 expect("[stray] finds itself", "[\xE9]", SW_REGEX, "x\xE9y", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 expect("[stray] is not another stray", "[\xE9]", SW_REGEX, "x\xFFy", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect(". takes an overlong glyph whole", ".", SW_REGEX, "\xC0\x80" "a", KIND_BOTH, 0, -1, 0, 1, 0, 2);
 expect(". takes a surrogate glyph whole", ".", SW_REGEX, "\xED\xA0\x80" "a", KIND_BOTH, 0, -1, 0, 1, 0, 3);
 /* all glyphs that are no character are the one same character to Find:
    a surrogate in the Find text finds an overlong form (documented) */
 expect("a bad glyph in the text finds another bad glyph", "\xED\xA0\x80", SW_CASE, "x\xC0\x80y", KIND_BOTH,
        0, -1, 0, 1, 1, 3);
 /* the backward search with an optional bracket over a stray byte reads the
    row once, so the owner and the reference agree */
 expect("backward [e acute]? over a stray byte", "[\xC3\xA9]?", SW_CASE | SW_REGEX, (const char *)fb_row,
        WPE_ROW_ENDS_LINE, FB_ROW_FROM, FB_ROW_TO, BWD | AFT, 1, 9, 9);
 /* with Whole Words the empty place between two letters is no whole word */
 expect("backward [e acute]? Whole Words over a stray byte", "[\xC3\xA9]?", FB_ROW_SW, (const char *)fb_row,
        WPE_ROW_ENDS_LINE, FB_ROW_FROM, FB_ROW_TO, BWD | AFT, 0, 0, 0);
 compare_case("[\xC3\xA9]?", FB_ROW_SW, fb_row, FB_ROW_LEN, WPE_ROW_ENDS_LINE, FB_ROW_FROM, FB_ROW_TO,
              BWD | AFT, -1);
 window_rows();
}

/** window_rows - A backward search whose window starts inside the row gives
 * the answer of the walk over the whole row, at every window width.
 *
 * The rows are Latin-1 bytes between letters, searched for `[\xE9]?` (an
 * optional stray byte, which is an empty hit on every other character) with
 * Case sensitive on and off, whole row and a scope that cuts it at every
 * column; the owner is compared with the reference on each. */
static void window_rows(void)
{
 static const unsigned char row[] = "ab\xE9" "cd\xE9\xE9" "ef\xC3\xA9" "gh\xE9" "ij_klmnop\xE9qrstuvw";
 const int len = (int)sizeof row - 1;
 int to, from, how;

 for (how = 0; how < 3; how++)
  for (from = 0; from <= len; from += 3)
   for (to = from; to <= len; to++)
    compare_case("[\xE9]?", SW_REGEX | SW_CASE, row, len, KIND_BOTH, from, to,
                 how == 0 ? BWD : (how == 1 ? (BWD | AFT) : AFT), -1);
}

/* ---- Case sensitive off: the owner's fold, on a row that holds a changer ---- */

/* The characters the table folds and what they fold to, with the ASCII
   letters, in order of code point, and the groups of them that are one letter
   to Find (one group per fold).  A changer is a member of a group whose
   members do not all take the same number of UTF-8 bytes: the characters the
   engine's own folding lost hits on and put at the wrong place. */
#define CF_CAND_MAX (2 * (int)WPE_ROWFIND_FOLD_TABLE_SIZE + 64)
#define CF_ASCII_LETTERS 26
#define CF_ASCII_LOWER_OFFSET ('a' - 'A')
#define CF_CHANGER_COUNT_EXPECTED 88   /* the changers the table makes; pinned, never derived */
#define CF_ROW_MAX 64
#define CF_NAME_MAX 160

static int cf_cand[CF_CAND_MAX];
static int cf_fold[CF_CAND_MAX];
static int cf_count;
static int cf_group_start[CF_CAND_MAX];   /* index into cf_order_of of the group's first member, per candidate */
static int cf_order_of[CF_CAND_MAX];      /* candidates sorted by (fold, code point) */
static int cf_group_end[CF_CAND_MAX];     /* one past the last member, per candidate */
static int cf_ready;
static int cf_changers;

/** cf_int_order - qsort's order of two ints. */
static int cf_int_order(const void *a, const void *b)
{
 int x = *(const int *)a, y = *(const int *)b;

 return((x > y) - (x < y));
}

/** cf_by_fold - qsort's order of two candidate indexes: by fold, then by code point. */
static int cf_by_fold(const void *a, const void *b)
{
 int i = *(const int *)a, j = *(const int *)b;

 if (cf_fold[i] != cf_fold[j])
  return((cf_fold[i] > cf_fold[j]) - (cf_fold[i] < cf_fold[j]));
 return((cf_cand[i] > cf_cand[j]) - (cf_cand[i] < cf_cand[j]));
}

/** cf_utf8_len - The UTF-8 bytes of @cp. */
static int cf_utf8_len(int cp)
{
 unsigned char b[E_UTF8_MAX_BYTES];

 return(e_utf8_encode(cp, b));
}

/** cf_collect - The candidates: every ASCII letter, every character the table
 * folds and every fold, each once. */
static void cf_collect(void)
{
 int k, kept = 0;

 cf_count = 0;
 for (k = 'A'; k < 'A' + CF_ASCII_LETTERS; k++)
 {
  cf_cand[cf_count++] = k;
  cf_cand[cf_count++] = k + CF_ASCII_LOWER_OFFSET;
 }
 for (k = 0; k < (int)WPE_ROWFIND_FOLD_TABLE_SIZE; k++)
 {
  cf_cand[cf_count++] = (int)wpe_rowfind_fold_table[k].cp;
  cf_cand[cf_count++] = (int)wpe_rowfind_fold_table[k].image;
 }
 qsort(cf_cand, (size_t)cf_count, sizeof(int), cf_int_order);
 for (k = 0; k < cf_count; k++)
  if (kept == 0 || cf_cand[kept - 1] != cf_cand[k])
   cf_cand[kept++] = cf_cand[k];
 cf_count = kept;
}

/** cf_group - Fill cf_order_of and the group bounds of every candidate. */
static void cf_group(void)
{
 int i, first = 0, last;

 for (i = 0; i < cf_count; i++)
 {
  cf_fold[i] = wpe_rowfind_fold(cf_cand[i]);
  cf_order_of[i] = i;
 }
 qsort(cf_order_of, (size_t)cf_count, sizeof(int), cf_by_fold);
 while (first < cf_count)
 {
  last = first;
  while (last < cf_count && cf_fold[cf_order_of[last]] == cf_fold[cf_order_of[first]])
   last++;
  for (i = first; i < last; i++)
  {
   cf_group_start[cf_order_of[i]] = first;
   cf_group_end[cf_order_of[i]] = last;
  }
  first = last;
 }
}

/** cf_group_is_mixed - Do the members of the group of candidate @i not all take one number of bytes? */
static int cf_group_is_mixed(int i)
{
 int k, len = cf_utf8_len(cf_cand[cf_order_of[cf_group_start[i]]]);

 for (k = cf_group_start[i]; k < cf_group_end[i]; k++)
  if (cf_utf8_len(cf_cand[cf_order_of[k]]) != len)
   return(1);
 return(0);
}

/** cf_prepare - Make the candidates and their groups once, and count the changers. */
static void cf_prepare(void)
{
 int i;

 if (cf_ready)
  return;
 cf_ready = 1;
 cf_collect();
 cf_group();
 for (i = 0; i < cf_count; i++)
  if (cf_group_is_mixed(i))
   cf_changers++;
}

/** cf_cat - Append the ASCII text @s to a row. */
static void cf_cat(unsigned char *row, int *len, const char *s)
{
 size_t n = strlen(s);

 memcpy(row + *len, s, n);
 *len += (int)n;
}

/** cf_cat_cp - Append the character @cp to a row. */
static void cf_cat_cp(unsigned char *row, int *len, int cp)
{
 *len += e_utf8_encode(cp, row + *len);
}

/** cf_text_of - The Find text that is the character @cp, as a C string. */
static void cf_text_of(char *text, int cp)
{
 text[e_utf8_encode(cp, (unsigned char *)text)] = '\0';
}

/** cf_name - A row's name in the log: the shape and the changer. */
static void cf_name(char *name, const char *shape, int cp)
{
 snprintf(name, CF_NAME_MAX, "casefold %s with U+%04X", shape, cp);
}

/** cf_say_error - After a failed row whose search did not compile, say the
 * engine's own words, so a log of another system shows why. */
static void cf_say_error(int rc)
{
 const char *why = wpe_rowfind_error();

 if (rc == -1 && why != NULL)
  printf("   the engine says: %s\n", why);
}

/** cf_expect_rc - Check a search's answer: rc, and the columns when it is 1. */
static void cf_expect_rc(const char *name, int rc, int so, int eo, int want_rc, int want_so,
                         int want_eo)
{
 char msg[CF_NAME_MAX + 100];

 checks++;
 if (rc != want_rc || (rc == 1 && (so != want_so || eo != want_eo)))
 {
  snprintf(msg, sizeof msg, "%s: got rc %d %d..%d, want rc %d %d..%d", name, rc, so, eo, want_rc,
           want_so, want_eo);
  fail(msg);
  cf_say_error(rc);
 }
}

/** cf_search - One search of @text over the @len bytes of @row, from @from, to its end. */
static int cf_search(const char *text, unsigned sw, const unsigned char *row, int len, int from,
                     unsigned how, int *so, int *eo)
{
 return(run_bytes(text, sw, (const char *)row, len, KIND_BOTH, from, -1, how, so, eo));
}

/** cf_row_a - Find e acute after the changer: the engine's own folding lost
 * this hit for the characters whose fold changes the length (shape A). */
static void cf_row_a(int c)
{
 unsigned char row[CF_ROW_MAX];
 int len = 0, so, eo, rc, lc = cf_utf8_len(c);
 char name[CF_NAME_MAX];

 cf_cat_cp(row, &len, c);
 cf_cat(row, &len, " \xC3\xA9 .");
 rc = cf_search("\xC3\x89", 0, row, len, 0, 0, &so, &eo);
 cf_name(name, "A: Find E acute on c e acute", c);
 cf_expect_rc(name, rc, so, eo, 1, lc + 1, lc + 3);
}

/** cf_row_b - Find another case of the changer: the hit is the row's own
 * columns, whatever the lengths of the two spellings (shape B). */
static void cf_row_b(int c, int d)
{
 unsigned char row[CF_ROW_MAX];
 char text[E_UTF8_MAX_BYTES + 1], name[CF_NAME_MAX];
 int len = 0, so, eo, rc, lc = cf_utf8_len(c);

 cf_text_of(text, d);
 cf_cat(row, &len, "\t");          /* a tab takes no mark: a changer that is a mark is no part of a place here */
 cf_cat_cp(row, &len, c);
 cf_cat(row, &len, "y");
 rc = cf_search(text, 0, row, len, 0, 0, &so, &eo);
 snprintf(name, sizeof name, "casefold B: Find U+%04X on tab U+%04X y", d, c);
 cf_expect_rc(name, rc, so, eo, 1, 1, 1 + lc);
}

/** cf_row_c - A back-reference follows the fold: `(.)\1` finds the two
 * spellings of one letter next to each other (shape C). */
static void cf_row_c(int c, int d)
{
 unsigned char row[CF_ROW_MAX];
 char name[CF_NAME_MAX];
 int len = 0, so, eo, rc;

 cf_cat_cp(row, &len, c);
 cf_cat_cp(row, &len, d);
 rc = cf_search("(.)\\1", SW_REGEX, row, len, 0, 0, &so, &eo);
 snprintf(name, sizeof name, "casefold C: (.)\\1 on U+%04X U+%04X", c, d);
 cf_expect_rc(name, rc, so, eo, 1, 0, len);
}

/** cf_row_d - Find e acute after a stray byte and the changer: the stand-in
 * and the fold are in one map (shape D). */
static void cf_row_d(int c)
{
 unsigned char row[CF_ROW_MAX];
 int len = 0, so, eo, rc, lc = cf_utf8_len(c);
 char name[CF_NAME_MAX];

 cf_cat(row, &len, "\xFF");
 cf_cat_cp(row, &len, c);
 cf_cat(row, &len, "\xC3\x89");
 rc = cf_search("\xC3\xA9", 0, row, len, 0, 0, &so, &eo);
 cf_name(name, "D: Find e acute on FF c E acute", c);
 cf_expect_rc(name, rc, so, eo, 1, 1 + lc, 3 + lc);
}

/** cf_row_e - Backward Find takes the last hit, not the first: a Replace
 * going backward would change the wrong one (shape E). */
static void cf_row_e(int c)
{
 unsigned char row[CF_ROW_MAX];
 int len = 0, so, eo, rc, lc = cf_utf8_len(c);
 char name[CF_NAME_MAX];

 cf_cat(row, &len, "\xC3\x89");
 cf_cat_cp(row, &len, c);
 cf_cat(row, &len, "\xC3\x89");
 rc = cf_search("\xC3\xA9", 0, row, len, 0, BWD, &so, &eo);
 cf_name(name, "E: Find e acute backward on E c E", c);
 cf_expect_rc(name, rc, so, eo, 1, 2 + lc, 4 + lc);
}

/** cf_row_f - A bracket of the other case finds the changer (shape F). */
static void cf_row_f(int c, int d)
{
 unsigned char row[CF_ROW_MAX];
 char text[E_UTF8_MAX_BYTES + 3], name[CF_NAME_MAX];
 int len = 0, so, eo, rc, n;

 text[0] = '[';
 n = e_utf8_encode(d, (unsigned char *)text + 1);
 text[n + 1] = ']';
 text[n + 2] = '\0';
 cf_cat_cp(row, &len, c);
 rc = cf_search(text, SW_REGEX, row, len, 0, 0, &so, &eo);
 snprintf(name, sizeof name, "casefold F: [U+%04X] on U+%04X", d, c);
 cf_expect_rc(name, rc, so, eo, 1, 0, len);
}

/** cf_row_g - Find going on from each hit, three times, on a row where the
 * changer sits between the hits: every hit on its glyph starts (shape G). */
static void cf_row_g(int c)
{
 unsigned char row[CF_ROW_MAX];
 int len = 0, so, eo, rc, from = 0, k, seg = cf_utf8_len(c) + 4;
 char name[CF_NAME_MAX];

 for (k = 0; k < 3; k++)
 {
  cf_cat_cp(row, &len, c);
  cf_cat(row, &len, " \xC3\xA9 ");
 }
 for (k = 0; k < 3; k++)
 {
  rc = cf_search("\xC3\x89", 0, row, len, from, 0, &so, &eo);
  snprintf(name, sizeof name, "casefold G: hit %d going on, with U+%04X", k + 1, c);
  cf_expect_rc(name, rc, so, eo, 1, k * seg + seg - 3, k * seg + seg - 1);
  from = eo;
 }
}

/** cf_row_h - A word edge before the folded character is judged on the
 * folded text the engine reads: no edge between two letters, one after a
 * space (shape H).  Only where the engine takes `\b` and reads characters. */
static void cf_row_h(int c)
{
 unsigned char tight[CF_ROW_MAX], spaced[CF_ROW_MAX];
 int tlen = 0, slen = 0, so, eo, rc, lc = cf_utf8_len(c);
 char name[CF_NAME_MAX];

 cf_cat_cp(tight, &tlen, c);
 cf_cat(tight, &tlen, "\xC3\xA9");
 cf_cat_cp(spaced, &slen, c);
 cf_cat(spaced, &slen, " \xC3\xA9");
 rc = cf_search("\\b\xC3\xA9", SW_REGEX, tight, tlen, 0, 0, &so, &eo);
 cf_name(name, "H: \\b e acute after a letter", c);
 cf_expect_rc(name, rc, so, eo, 0, 0, 0);
 rc = cf_search("\\b\xC3\xA9", SW_REGEX, spaced, slen, 0, 0, &so, &eo);
 cf_name(name, "H: \\b e acute after a space", c);
 cf_expect_rc(name, rc, so, eo, 1, lc + 1, lc + 3);
 /* going on from the column of e acute: an engine that loses the text before
    a start is handed the character before it, which is one of the folded text */
 rc = cf_search("\\b\xC3\xA9", SW_REGEX, tight, tlen, lc, 0, &so, &eo);
 cf_name(name, "H: \\b e acute from it, after a letter", c);
 cf_expect_rc(name, rc, so, eo, 0, 0, 0);
 rc = cf_search("\\b\xC3\xA9", SW_REGEX, spaced, slen, lc + 1, 0, &so, &eo);
 cf_name(name, "H: \\b e acute from it, after a space", c);
 cf_expect_rc(name, rc, so, eo, 1, lc + 1, lc + 3);
}

static void cf_length_changing_row(void);

/** cf_backref_over_character - Does this engine's back-reference match the same
 * character beyond ASCII twice, with Case sensitive on?
 * Return: 1 yes, 0 no (the shape C rows are then skipped by name).
 *
 * The fold makes the two spellings of a letter one text, and the engine then
 * compares that text with itself.  The probe asks the engine without the
 * fold first, so a row of shape C that the engine itself cannot answer is
 * skipped by name and the log says so. */
static int cf_backref_over_character(void)
{
 static const char row[] = "\xC3\xA5\xC3\xA5";
 int so, eo, rc;

 rc = run_bytes("(.)\\1", SW_REGEX | SW_CASE, row, 4, KIND_BOTH, 0, -1, 0, &so, &eo);
 if (rc == 1 && so == 0 && eo == 4)
  return(1);
 skip_row("casefold C: (.)\\1 on two spellings of a letter",
          "an engine whose (.)\\1 matches an accented letter twice with Case sensitive on");
 return(0);
}

/** cf_changer_rows - Every row shape for every character whose letter has
 * spellings of different lengths (the dotted capital I, the Kelvin sign, the
 * capital sharp s and the rest): Find with Case sensitive off finds them and
 * keeps the row's own columns.  Shapes B and C pair the changer with each
 * other spelling of its letter. */
static void cf_changer_rows(void)
{
 int i, k, c, d, rows = 0, group_first, backref_ok = cf_backref_over_character();

 for (i = 0; i < cf_count; i++)
 {
  if (!cf_group_is_mixed(i))
   continue;
  c = cf_cand[i];
  rows++;
  cf_row_a(c);
  cf_row_d(c);
  cf_row_e(c);
  cf_row_g(c);
  cf_row_h(c);
  group_first = cf_group_start[i];
  for (k = group_first; k < cf_group_end[i]; k++)
  {
   d = cf_cand[cf_order_of[k]];
   if (d == c)
    continue;
   cf_row_b(c, d);
   if (backref_ok)
    cf_row_c(c, d);
   cf_row_f(c, d);
  }
 }
 checks++;
 if (rows != cf_changers || cf_changers != CF_CHANGER_COUNT_EXPECTED)
 {
  printf("FAIL [%s]: casefold: %d changers walked, %d counted, the table makes %d\n", pass_name,
         rows, cf_changers, CF_CHANGER_COUNT_EXPECTED);
  fails++;
 }
 cf_length_changing_row();
}

/** cf_length_changing_row - The folds that change the number of bytes, counted
 * from the table, are the number the header says: the changers above are made
 * from these. */
static void cf_length_changing_row(void)
{
 int k, changing = 0;

 for (k = 0; k < (int)WPE_ROWFIND_FOLD_TABLE_SIZE; k++)
  if (cf_utf8_len((int)wpe_rowfind_fold_table[k].cp) != cf_utf8_len((int)wpe_rowfind_fold_table[k].image))
   changing++;
 checks++;
 if (changing != WPE_ROWFIND_FOLD_COUNT_LENGTH_CHANGING)
 {
  printf("FAIL [%s]: casefold: %d folds change the length, the header says %d\n", pass_name, changing,
         WPE_ROWFIND_FOLD_COUNT_LENGTH_CHANGING);
  fails++;
 }
}

/** cf_table_rows - Every pair of the table both ways: the character finds its
 * fold and the fold finds the character, whole and nothing else. */
static void cf_table_rows(void)
{
 int k, cp, image, len;
 char text[E_UTF8_MAX_BYTES + 1], name[CF_NAME_MAX];
 unsigned char row[E_UTF8_MAX_BYTES];
 int so, eo, rc;

 for (k = 0; k < (int)WPE_ROWFIND_FOLD_TABLE_SIZE; k++)
 {
  cp = (int)wpe_rowfind_fold_table[k].cp;
  image = (int)wpe_rowfind_fold_table[k].image;
  cf_text_of(text, image);
  len = e_utf8_encode(cp, row);
  rc = cf_search(text, 0, row, len, 0, 0, &so, &eo);
  snprintf(name, sizeof name, "casefold table: Find U+%04X on U+%04X", image, cp);
  cf_expect_rc(name, rc, so, eo, 1, 0, len);
  cf_text_of(text, cp);
  len = e_utf8_encode(image, row);
  rc = cf_search(text, 0, row, len, 0, 0, &so, &eo);
  snprintf(name, sizeof name, "casefold table: Find U+%04X on U+%04X", cp, image);
  cf_expect_rc(name, rc, so, eo, 1, 0, len);
 }
}

/** cf_hit_whole - Does the search of @text (a regular expression) over the one
 * character @cp hit all of it?  Return: 1 yes, 0 no hit, -1 does not compile. */
static int cf_hit_whole(const char *text, unsigned sw, int cp)
{
 unsigned char row[E_UTF8_MAX_BYTES];
 int len = e_utf8_encode(cp, row), so, eo, rc;

 rc = cf_search(text, sw, row, len, 0, 0, &so, &eo);
 if (rc != 1)
  return(rc);
 return(so == 0 && eo == len);
}

/** cf_group_holds - What a bracket holds of one group of spellings, from the
 * answers with Case sensitive on: some member for a bracket, every member for
 * a negated one (the letter is out when any of its spellings is in the set). */
static int cf_group_holds(const int *on, int i, int negated)
{
 int k, any = 0, all = 1, answer;

 for (k = cf_group_start[i]; k < cf_group_end[i]; k++)
 {
  answer = on[cf_order_of[k]];
  if (answer == 1)
   any = 1;
  else
   all = 0;
 }
 return(negated ? all : any);
}

/** cf_bracket_rows_of - One bracket against every candidate: the answer with
 * Case sensitive off is the answer with it on, asked of the bracket as it is
 * read with Case sensitive off (@as_read: `[:upper:]` and `[:lower:]` each
 * stand for both), closed over the fold, a compile error for a compile error.
 * Where the engine reads bytes only the ASCII letters are candidates (it
 * holds no multibyte member). */
static void cf_bracket_rows_of(const char *bracket, const char *as_read)
{
 static int on[CF_CAND_MAX];
 int i, want, got, negated = (bracket[1] == '^'), broken = 0;
 char name[CF_NAME_MAX];

 for (i = 0; i < cf_count; i++)
 {
  on[i] = cf_hit_whole(as_read, SW_REGEX | SW_CASE, cf_cand[i]);
  if (on[i] < 0)
   broken = 1;
 }
 for (i = 0; i < cf_count; i++)
 {
  got =cf_hit_whole(bracket, SW_REGEX, cf_cand[i]);
  want = broken ? -1 : cf_group_holds(on, i, negated);
  checks++;
  if (got != want)
  {
   snprintf(name, sizeof name, "casefold bracket %s on U+%04X: got %d, want %d", bracket,
            cf_cand[i], got, want);
   fail(name);
   cf_say_error(got);
   return;
  }
 }
}

static void cf_expect_find(const char *name, const char *text, unsigned sw, const char *row,
                           int want_rc, int want_so, int want_eo);
static void cf_bracket_limit_rows(void);
static void cf_class_rows(void);
static void cf_no_limit_rows(void);

/** The brackets of the brute force: what a user types, and the same as it is
 * read with Case sensitive off (each case class stands for both). */
static const struct { const char *typed, *as_read; } cf_brackets[] = {
 { "[A-Z]", "[A-Z]" }, { "[^A-Z]", "[^A-Z]" }, { "[a-z]", "[a-z]" }, { "[^a-z]", "[^a-z]" },
 { "[Z-a]", "[Z-a]" }, { "[A-z]", "[A-z]" }, { "[A-]", "[A-]" }, { "[+--]", "[+--]" },
 { "[]A]", "[]A]" }, { "[^]A-]", "[^]A-]" },
 { "[[:upper:]]", "[[:upper:][:lower:]]" }, { "[[:lower:]]", "[[:lower:][:upper:]]" },
 { "[[:alpha:]]", "[[:alpha:]]" }, { "[\xC5\xBF]", "[\xC5\xBF]" }, { "[K-M]", "[K-M]" },
 { "[\\]a]", "[\\]a]" },
 { "[^[:upper:]]", "[^[:upper:][:lower:]]" }, { "[^[:lower:]]", "[^[:lower:][:upper:]]" },
 { "[[:upper:]-]", "[[:upper:][:lower:]-]" },
 { "[[:upper:][:digit:]]", "[[:upper:][:lower:][:digit:]]" },
 { "[[:upper:]0-9_]", "[[:upper:][:lower:]0-9_]" },
 { "[^[:lower:]x]", "[^[:lower:][:upper:]x]" },
 { "[[:upper:][:lower:]]", "[[:upper:][:lower:]]" },
 { "[^[:upper:][:lower:]]", "[^[:upper:][:lower:]]" },
 { "[[:upper:]K]", "[[:upper:][:lower:]K]" }, { "[]A[:upper:]]", "[]A[:upper:][:lower:]]" }
};
#define CF_BRACKET_COUNT ((int)(sizeof cf_brackets / sizeof cf_brackets[0]))

/** cf_bracket_rows - The brute force of the closure: each of the brackets that
 * a user can type for a range, a class, a hyphen or a bracket in a bracket,
 * over every character the table folds and its fold, then the rows that name
 * what an engine with a limit on the members of a bracket still takes. */
static void cf_bracket_rows(void)
{
 int k;

 for (k = 0; k < CF_BRACKET_COUNT; k++)
  cf_bracket_rows_of(cf_brackets[k].typed, cf_brackets[k].as_read);
 cf_bracket_limit_rows();
 cf_class_rows();
 cf_no_limit_rows();
}

/** cf_bracket_limit_rows - `[[:upper:]]` is a good expression and the letters
 * of most texts are found: q, Q and a grave a, and no digit. */
static void cf_bracket_limit_rows(void)
{
 cf_expect_find("limit: [[:upper:]] compiles and finds q", "[[:upper:]]", SW_REGEX, "q", 1, 0, 1);
 cf_expect_find("limit: [[:upper:]] finds Q", "[[:upper:]]", SW_REGEX, "Q", 1, 0, 1);
 cf_expect_find("limit: [[:upper:]] finds a grave a", "[[:upper:]]", SW_REGEX, "\xC3\xA0", 1, 0, 2);
 cf_expect_find("limit: [[:upper:]] finds no digit", "[[:upper:]]", SW_REGEX, "7", 0, 0, 0);
}

/** cf_expect_find - A named row of a Find on a row of text, for the pinned rows. */
static void cf_expect_find(const char *name, const char *text, unsigned sw, const char *row,
                           int want_rc, int want_so, int want_eo)
{
 expect(name, text, sw, row, KIND_BOTH, 0, -1, 0, want_rc, want_so, want_eo);
}

/** cf_class_same_as_read - Does the character @cp answer to @typed with Case
 * sensitive off what it answers to @as_read with it on?  A name says which
 * row failed.  The wanted answer is asked of the engine, never written down:
 * the C library says which letters it calls capital or small. */
static void cf_class_same_as_read(const char *typed, const char *as_read, int cp)
{
 char name[CF_NAME_MAX];
 int got = cf_hit_whole(typed, SW_REGEX, cp), want = cf_hit_whole(as_read, SW_REGEX | SW_CASE, cp);

 checks++;
 if (got != want)
 {
  snprintf(name, sizeof name, "casefold class: %s on U+%04X: got %d, want %d (what %s answers)",
           typed, cp, got, want, as_read);
  fail(name);
 }
}

/** cf_class_rows - What the case classes find with Case sensitive off, by
 * name: `[[:upper:]]` and `[[:lower:]]` find every letter the C library calls
 * capital or small, the ones with no partner included (U+0138, U+1D400), and
 * a negated class leaves them all out.  U+023A and its fold U+2C65 are found
 * on every system, whatever its limit on a bracket. */
static void cf_class_rows(void)
{
 static const int partnerless[] = { 0x0138, 0x1D400, 0x00AA, 0x4E2D };
 int k;

 cf_expect_find("class: [[:upper:]] on U+023A", "[[:upper:]]", SW_REGEX, "\xC8\xBA", 1, 0, 2);
 cf_expect_find("class: [[:upper:]] on U+2C65", "[[:upper:]]", SW_REGEX, "\xE2\xB1\xA5", 1, 0, 3);
 cf_expect_find("class: [^[:upper:]] on U+023A", "[^[:upper:]]", SW_REGEX, "\xC8\xBA", 0, 0, 0);
 cf_expect_find("class: [^[:upper:]] on U+2C65", "[^[:upper:]]", SW_REGEX, "\xE2\xB1\xA5", 0, 0, 0);
 for (k = 0; k < (int)(sizeof partnerless / sizeof partnerless[0]); k++)
 {
  cf_class_same_as_read("[[:upper:]]", "[[:upper:][:lower:]]", partnerless[k]);
  cf_class_same_as_read("[[:lower:]]", "[[:upper:][:lower:]]", partnerless[k]);
  cf_class_same_as_read("[^[:upper:]]", "[^[:upper:][:lower:]]", partnerless[k]);
  cf_class_same_as_read("[^[:lower:]]", "[^[:upper:][:lower:]]", partnerless[k]);
 }
}

/** cf_no_limit_rows - A bracket has no size limit: `[A-Z]` with Case sensitive
 * off adds the folds of its twenty-six letters and nothing is refused, and
 * the engine text of `[[:upper:]]` is one length in every locale (the
 * first pass says it, the others must say the same). */
static void cf_no_limit_rows(void)
{
 static size_t first_length;
 const char *pattern = wpe_rowfind_engine_pattern(fd_for("[A-Z]", SW_REGEX));

 cf_expect_find("no limit: [A-Z] finds Q", "[A-Z]", SW_REGEX, "Q", 1, 0, 1);
 cf_expect_find("no limit: [A-Z] finds the Kelvin sign", "[A-Z]", SW_REGEX, "\xE2\x84\xAA", 1, 0, 3);
 cf_expect_find("no limit: [A-Z] finds a small k", "[A-Z]", SW_REGEX, "k", 1, 0, 1);
 checks++;
 if (pattern == NULL)
 {
  fail("no limit: the owner has no engine text for [A-Z] with Case sensitive off");
  return;
 }
 if (first_length == 0)
  first_length = strlen(pattern);
 checks++;
 if (strlen(pattern) != first_length)
 {
  char msg[CF_NAME_MAX];

  snprintf(msg, sizeof msg, "the engine text of [A-Z] with Case sensitive off is %zu bytes here and %zu in the first pass",
           strlen(pattern), first_length);
  fail(msg);
 }
}

/** cf_collation_pass - The bracket rows under en_US.UTF-8, where glibc's own
 * regex read a range in collation order and `[A-Z]` held hundreds of
 * accented capitals.  The range is by code point in every locale now, and
 * the pass proves it is. */
static void cf_collation_pass(void)
{
 pass_name = "en_US.UTF-8";
 if (setlocale(LC_ALL, pass_name) == NULL)
 {
  printf("skip: locale %s is not installed (the collation order of a range is not run)\n", pass_name);
  return;
 }
 wpe_rowfind_release();
 cf_prepare();
 cf_bracket_rows();
 wpe_rowfind_release();
}

/** cf_pinned_rows - The answers a user reads off, each one by name. */
static void cf_pinned_rows(void)
{
 cf_expect_find("\\W on a finds nothing", "\\W", SW_REGEX, "a", 0, 0, 0);
 cf_expect_find("\\w finds A", "\\w", SW_REGEX, "A", 1, 0, 1);
 cf_expect_find("doubled word with a capital", "(\\w+) \\1", SW_REGEX, "The the", 1, 0, 7);
 cf_expect_find("long s finds s", "\xC5\xBF", 0, "s", 1, 0, 1);
 cf_expect_find("s finds long s", "s", 0, "\xC5\xBF", 1, 0, 2);
 cf_expect_find("dotless i finds I", "\xC4\xB1", 0, "I", 1, 0, 1);
 cf_expect_find("dotted capital I finds i", "i", 0, "\xC4\xB0", 1, 0, 2);
 cf_expect_find("I finds dotted capital I", "I", 0, "\xC4\xB0", 1, 0, 2);
 cf_expect_find("i finds dotless i", "i", 0, "\xC4\xB1", 1, 0, 2);
 cf_expect_find("micro finds mu", "\xC2\xB5", 0, "\xCE\xBC", 1, 0, 2);
 cf_expect_find("mu finds micro", "\xCE\xBC", 0, "\xC2\xB5", 1, 0, 2);
 cf_expect_find("final sigma finds sigma", "\xCF\x82", 0, "\xCF\x83", 1, 0, 2);
 cf_expect_find("sigma finds final sigma", "\xCF\x83", 0, "\xCF\x82", 1, 0, 2);
 cf_expect_find("capital sharp s finds sharp s", "\xE1\xBA\x9E", 0, "\xC3\x9F", 1, 0, 2);
 cf_expect_find("Kelvin sign finds k", "\xE2\x84\xAA", 0, "k", 1, 0, 1);
 cf_expect_find("k finds Kelvin sign", "k", 0, "\xE2\x84\xAA", 1, 0, 3);
 cf_expect_find("Angstrom sign finds a ring", "\xE2\x84\xAB", 0, "\xC3\xA5", 1, 0, 2);
 cf_expect_find("a stroke capital, found by its small form", "\xE2\xB1\xA5", 0, "\xC8\xBA", 1, 0, 2);
 cf_expect_find("[[:upper:]] on a letter with no case", "[[:upper:]]", SW_REGEX, "\xE4\xB8\x80", 0, 0, 0);
 cf_expect_find("[[:upper:]] finds a small letter", "[[:upper:]]", SW_REGEX, "q", 1, 0, 1);
 cf_expect_find("[Z-a] holds _", "[Z-a]", SW_REGEX, "_", 1, 0, 1);
 cf_expect_find("[A-z] holds _", "[A-z]", SW_REGEX, "_", 1, 0, 1);
 /* a hit never starts inside a character the owner rewrote */
 cf_expect_find("[^ ] goes on past a capital sharp s", "[^ ]", SW_REGEX, "\xE1\xBA\x9E abc", 1, 0, 3);
 cf_expect_find("[^ ] goes on past the Ohm sign", "[^ ]", SW_REGEX, "\xE2\x84\xA6 abc", 1, 0, 3);
 cf_expect_find(". takes A stroke whole", ".", SW_REGEX, "\xC8\xBA a", 1, 0, 2);
 cf_expect_find("[^ ] after E acute, a fold that keeps its length", "[^ ]", SW_REGEX,
                "\xC3\x89 abc", 1, 0, 2);
 /* a character the owner folds never hides a hit that stands behind it */
 cf_expect_find("e acute behind Z with hook, Case sensitive on", "\xC3\xA9", SW_CASE,
                "\xC9\x80\xC3\xA9.", 1, 2, 4);
 cf_expect_find("e acute behind Z with hook, Case sensitive off", "\xC3\xA9", 0,
                "\xC9\x80\xC3\xA9.", 1, 2, 4);
}

/** cf_titlecase_rows - The titlecase letters (U+01C5 and three more) are in
 * neither case class with Case sensitive on, and with it off the row holds
 * their fold, a small letter, so both classes find them.  The wanted answer
 * is the owner's own with Case sensitive on, never a literal: the class is
 * the library's and the row says what it does with the letter itself. */
static void cf_titlecase_rows(void)
{
 static const char dz[] = "\xC7\x85";
 int on_upper = cf_hit_whole("[[:upper:]]", SW_REGEX | SW_CASE, 0x1C5);
 int on_lower = cf_hit_whole("[[:lower:]]", SW_REGEX | SW_CASE, 0x1C5);

 checks += 2;
 if (on_upper != 0 || on_lower != 0)
  fail("titlecase: U+01C5 is in a case class with Case sensitive on");
 cf_expect_find("titlecase: [[:upper:]] finds U+01C5 with Case sensitive off", "[[:upper:]]", SW_REGEX,
                dz, 1, 0, 2);
 cf_expect_find("titlecase: [[:lower:]] finds U+01C5 with Case sensitive off", "[[:lower:]]", SW_REGEX,
                dz, 1, 0, 2);
 cf_expect_find("titlecase: [^[:upper:]] leaves U+01C5 out with Case sensitive off", "[^[:upper:]]",
                SW_REGEX, dz, 0, 0, 0);
}

/** cf_stale_text_rows - One row searched with Case sensitive on, off and on
 * again: the engine's text of the row made for one search is never the text
 * another search reads.  Find I with it on, then i with it off must hit (the
 * row is read as it is the first time and rewritten the second), and i with
 * it on must not. */
static void cf_stale_text_rows(void)
{
 static const char row[] = "abId";

 cf_expect_find("stale: I with Case sensitive on", "I", SW_CASE, row, 1, 2, 3);
 cf_expect_find("stale: i with Case sensitive off, same row", "i", 0, row, 1, 2, 3);
 cf_expect_find("stale: i with Case sensitive on, same row", "i", SW_CASE, row, 0, 0, 0);
 cf_expect_find("stale: I with Case sensitive on, same row again", "I", SW_CASE, row, 1, 2, 3);
}

/** cf_pattern_rows - The Find text the engine is made from, by name. */
static void cf_pattern_rows(void)
{
 static const struct { const char *text; unsigned sw; const char *want; } rows[] = {
  { "[A-]", SW_REGEX, "[Aa-]" },
  { "A.b", 0, "a\\.b" },
  { "\\Wx", SW_REGEX, "\\Wx" },
  { "[^A-]", SW_REGEX, "[^Aa-]" },
  { "[]A]", SW_REGEX, "[]Aa]" },
  { "[A-Z]", SW_REGEX | SW_CASE, "[A-Z]" },
  { "\\bAb\\b", SW_REGEX, "\\bab\\b" }
 };
 int k;
 char msg[300];

 for (k = 0; k < (int)(sizeof rows / sizeof rows[0]); k++)
 {
  const char *got;

  got = wpe_rowfind_engine_pattern(fd_for(rows[k].text, rows[k].sw));
  checks++;
  if (got == NULL || strcmp(got, rows[k].want) != 0)
  {
   snprintf(msg, sizeof msg, "engine pattern of \"%s\" sw %u: got \"%s\", want \"%s\"", rows[k].text,
            rows[k].sw, got != NULL ? got : "(none)", rows[k].want);
   fail(msg);
  }
 }
}

/** casefold_rows - Find with Case sensitive off, on rows that hold the
 * characters whose fold changes their length. */
static void casefold_rows(void)
{
 cf_prepare();
 cf_pattern_rows();
 cf_pinned_rows();
 cf_stale_text_rows();
 cf_titlecase_rows();
 cf_table_rows();
 cf_changer_rows();
 cf_bracket_rows();
}

/* ---- progress: Search Again and Change All on rows wrapped at a width ---- */

#define LINE_MAX_BYTES 600
#define LINES_MAX 4
#define ROWS_MAX 256

typedef struct {
 unsigned char t[LINE_MAX_BYTES];
 int orig[LINE_MAX_BYTES];       /* the old byte a byte came from, -1 for the New Text */
 int len, oldlen;
 unsigned char placed[LINE_MAX_BYTES + 2]; /* old places an empty hit was found at */
} Line;

typedef struct { int line, start, len; unsigned kind; } Row;

typedef struct {
 Line line[LINES_MAX];
 int nlines, width;
 Row row[ROWS_MAX];
 int nrows;
} Model;

static int model_cut(const Line *l, int start, int width)
{
 int n = l->len - start, cut;

 if (n <= width)
  return(n);
 cut = e_utf8_glyph_floor(l->t + start, n, width);
 return(cut > 0 ? cut : width);
}

static void model_wrap(Model *m)
{
 int i;

 m->nrows = 0;
 for (i = 0; i < m->nlines; i++)
 {
  const Line *l = &m->line[i];
  int start = 0;

  do {
   int n = model_cut(l, start, m->width);
   Row *r = &m->row[m->nrows++];

   r->line = i;
   r->start = start;
   r->len = n;
   r->kind = (start == 0 ? WPE_ROW_STARTS_LINE : 0u) | (start + n >= l->len ? WPE_ROW_ENDS_LINE : 0u);
   start += n;
  } while (start < l->len && m->nrows < ROWS_MAX);
 }
}

static void model_make(Model *m, int width)
{
 int i, k;

 memset(m, 0, sizeof *m);
 m->width = width;
 m->nlines = 1 + (int)rnd(LINES_MAX);
 for (i = 0; i < m->nlines; i++)
 {
  Line *l = &m->line[i];

  int target = (rnd(3) == 0) ? (int)rnd(8) : (int)rnd(3 * (unsigned)width);

  l->len = 0;
  while (l->len < target)
  {
   if (rnd(6) == 0)
   {
    const char *u = UNITS[rnd(UNIT_COUNT)];
    int n = (int)strlen(u);

    memcpy(l->t + l->len, u, (size_t)n);
    l->len += n;
   }
   else
    l->t[l->len++] = (unsigned char)ALPHA[rnd((unsigned)strlen(ALPHA))];
  }
  for (k = 0; k < l->len; k++)
   l->orig[k] = k;
  l->oldlen = l->len;
 }
 model_wrap(m);
}

/* Normal name of the place (row, col) in the model. */
static void model_place(const Model *m, int row, int col, int *py, int *px)
{
 const Row *r = &m->row[row];

 *py = row;
 *px = col;
 wpe_rowfind_text_place(py, px, r->len, r->kind);
}

/* The row and column a logical offset of a line is shown at; at a soft edge
   either name, by a coin. */
static void model_locate(const Model *m, int line, int off, int *row, int *col)
{
 int i;

 for (i = 0; i < m->nrows; i++)
 {
  const Row *r = &m->row[i];

  if (r->line != line)
   continue;
  if (off >= r->start && off < r->start + r->len)
  {
   *row = i;
   *col = off - r->start;
   return;
  }
  if (off == r->start + r->len && ((r->kind & WPE_ROW_ENDS_LINE) || rnd(2)))
  {
   *row = i;
   *col = off - r->start;
   return;
  }
 }
 for (i = 0; i < m->nrows; i++)       /* off at the end of a soft row, coin said the next */
  if (m->row[i].line == line && off == m->row[i].start)
  {
   *row = i;
   *col = 0;
   return;
  }
 *row = m->nrows - 1;
 *col = m->row[*row].len;
}

static int model_total_bytes(const Model *m)
{
 int i, n = 0;

 for (i = 0; i < m->nlines; i++)
  n += m->line[i].len;
 return(n);
}

/* One search from the cursor, as e_find_next goes over the rows.  The place
   a search starts at on each row is asked of the owner as the resume place. */
static int model_find(const Model *m, const FIND *fd, int backward, int y, int x, int *hrow, WpeRowHit *h)
{
 int j;

 if (!backward)
 {
  for (j = y; j < m->nrows; j++)
  {
   const Row *r = &m->row[j];
   int from = (j == y) ? x : 0, py, px, rc;
   unsigned how = 0;
   unsigned char *copy = row_copy(m->line[r->line].t + r->start, r->len);

   model_place(m, j, from, &py, &px);
   if (wpe_rowfind_resumes_at(py, px, 0))
    how |= AFT;
   rc = wpe_rowfind_row(fd, copy, r->len, r->kind, from, r->len, how, h);
   free(copy);
   if (rc == 1)
   {
    *hrow = j;
    return(1);
   }
  }
  return(0);
 }
 for (j = y; j >= 0; j--)
 {
  const Row *r = &m->row[j];
  int to = (j == y) ? x : r->len, py, px, rc;
  unsigned how = BWD;
  unsigned char *copy = row_copy(m->line[r->line].t + r->start, r->len);

  model_place(m, j, to, &py, &px);
  if (wpe_rowfind_resumes_at(py, px, 1))
   how |= AFT;
  rc = row_search(fd, copy, r->len, r->kind, 0, to, how, h);
  free(copy);
  if (rc == 1)
  {
   *hrow = j;
   return(1);
  }
 }
 return(0);
}

static void model_note(const Model *m, int row, int col, int backward)
{
 int py, px;

 model_place(m, row, col, &py, &px);
 wpe_rowfind_note_resume(py, px, backward);
}

static void model_progress(int search_again, int backward, int width)
{
 Model m;
 char text[200], label[300];
 unsigned sw;
 const FIND *fd;
 int y, x, steps = 0, bound, prev_line = -1, prev_so = 0, prev_eo = 0, first = 1;
 int rn = (int)rnd(4);
 char news[64];
 int i;

 model_make(&m, width);
 make_text(text, &sw);
 if (rnd(3) != 0)
  sw &= ~(unsigned)SW_WORD;
 fd = fd_for(text, sw);
 snprintf(label, sizeof label, "progress: %s %s Find \"%s\" sw %u width %d",
          search_again ? "Search Again" : "Change All", backward ? "backward" : "forward",
          text, sw, width);
 if (rn == 3)
  rn = width;
 if (rn > 60)
  rn = 60;
 for (i = 0; i < rn; i++)
  news[i] = 'Z';
 news[rn] = '\0';
 for (i = 0; i < m.nlines; i++)
  memset(m.line[i].placed, 0, sizeof m.line[i].placed);
 wpe_rowfind_forget_resume();
 if (backward)
 {
  y = m.nrows - 1;
  x = m.row[y].len;
 }
 else
 {
  y = 0;
  x = 0;
 }
 bound = 2 * (model_total_bytes(&m) + m.nlines) + m.nrows + 8;
 for (;;)
 {
  WpeRowHit h;
  int hrow, line, so_off, eo_off, k, nrow, ncol;
  Line *l;

  if (!model_find(&m, fd, backward, y, x, &hrow, &h))
   break;
  if (++steps > bound)
  {
   fail(label);
   printf("   no end within %d steps\n", bound);
   return;
  }
  line = m.row[hrow].line;
  l = &m.line[line];
  so_off = m.row[hrow].start + h.so;
  eo_off = m.row[hrow].start + h.eo;
  if (search_again)
  {
   /* the hits strictly advance along the text */
   if (!first && prev_line == line &&
       (backward ? !(eo_off <= prev_so && (so_off < prev_so || eo_off < prev_eo))
                 : !(so_off >= prev_eo && (so_off > prev_so || eo_off > prev_eo))))
   {
    fail(label);
    printf("   hit %d..%d does not advance from %d..%d\n", so_off, eo_off, prev_so, prev_eo);
    return;
   }
   if (!first && (backward ? line > prev_line : line < prev_line))
   {
    fail(label);
    printf("   hit went to an earlier place\n");
    return;
   }
   first = 0;
   prev_line = line;
   prev_so = so_off;
   prev_eo = eo_off;
   if (backward)
   {
    y = hrow;
    x = h.so;
    model_note(&m, y, x, 1);
   }
   else
   {
    y = hrow;
    x = h.eo;
    model_note(&m, y, x, 0);
   }
   continue;
  }
  /* Change All: the hit lies in old text, an empty hit once per old place */
  for (k = so_off; k < eo_off; k++)
   if (l->orig[k] < 0)
   {
    fail(label);
    printf("   hit %d..%d covers text the replacement made\n", so_off, eo_off);
    return;
   }
  if (so_off == eo_off)
  {
   int place = l->oldlen;

   for (k = so_off; k < l->len; k++)
    if (l->orig[k] >= 0)
    {
     place = l->orig[k];
     break;
    }
   if (l->placed[place])
   {
    fail(label);
    printf("   an empty hit found twice at old place %d of line %d\n", place, line);
    return;
   }
   l->placed[place] = 1;
  }
  if (l->len - (eo_off - so_off) + rn >= LINE_MAX_BYTES)
   break;
  memmove(l->t + so_off + rn, l->t + eo_off, (size_t)(l->len - eo_off));
  memmove(l->orig + so_off + rn, l->orig + eo_off, (size_t)(l->len - eo_off) * sizeof(int));
  memcpy(l->t + so_off, news, (size_t)rn);
  for (k = 0; k < rn; k++)
   l->orig[so_off + k] = -1;
  l->len += rn - (eo_off - so_off);
  model_wrap(&m);
  model_locate(&m, line, backward ? so_off : so_off + rn, &nrow, &ncol);
  y = nrow;
  x = ncol;
  model_note(&m, y, x, backward);
 }
}

static void progress_models(int iterations)
{
 static const int widths[] = { 8, 9, 12, 20 };
 int it;

 for (it = 0; it < iterations; it++)
 {
  int width = widths[rnd(4)];

  checks++;
  model_progress(it % 2, (it / 2) % 2, width);
  if (fails > 20)
   exit(1);
 }
}

/* ---- speed ---- */

/* now_ms - The processor time this program has used.  Not the clock on the wall: on a
   machine that other work keeps full that one counts the time the program waited, and
   a search of 5 ms was measured at 18.8 (2026-12-23). */
static double now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
 return(ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6);
}

static int perf_wanted(void)
{
 const char *e = getenv("ROWFIND_NO_PERF");

#if defined(WPE_BUILT_WITH_ASAN) || defined(WPE_ROWFIND_TEST_UTFCHECK)
 return(0);   /* a sanitizer, or an engine that checks every text again, is no speed to bound */
#endif
 return(!(e != NULL && e[0] == '1'));
}

/* Backward over a whole row to the last hit, one call per hit. */
static int exhaust_backward(const FIND *fd, const unsigned char *row, int len, int *calls)
{
 int to = len, hits = 0;
 unsigned how = BWD;

 for (;;)
 {
  WpeRowHit h;
  int rc = row_search(fd, row, len, KIND_BOTH, 0, to, how, &h);

  (*calls)++;
  if (rc != 1)
   return(hits);
  hits++;
  to = h.so;
  how = (h.so == h.eo) ? (BWD | AFT) : BWD;
 }
}

#define PERF_UNIT_BYTES 5
#define PERF_UNIT_ROW_LEN 20000
#define PERF_UNIT_HITS 4000
/* How many times the work of a plain read of the row for each hit (the yardstick below) a search backward to
   exhaustion may cost.  The search is allowed to look at the row once for each hit, as the yardstick does; a
   search that converts or checks the whole row for each hit costs a multiple of that, well past this.  The
   yardstick is run on the same machine, so a slow or a loaded one moves both and a bound in milliseconds,
   which failed at 108 ms on OpenBSD against 1.3 ms here, is not needed. */
#define PERF_YARDSTICK_RATIO_MAX 15.0
/* The least of the runs is what the work costs; the others were disturbed.  A search that does more work than
   it may is over the bound in every one of them. */
#define PERF_RUNS 9
#define PERF_YARDSTICK_FLOOR_MS 0.2

/** perf_yardstick_ms - The time to read a row of PERF_UNIT_ROW_LEN bytes once for each of its hits.
 * It is a compare of the row with a copy of itself, the cheapest thing a search can do for each hit. */
static double perf_yardstick_ms(void)
{
 unsigned char *a = malloc(PERF_UNIT_ROW_LEN), *b = malloc(PERF_UNIT_ROW_LEN);
 volatile int sink = 0;
 double best = 0, t0, ms;
 int run, hit;

 memset(a, 'b', PERF_UNIT_ROW_LEN);
 memset(b, 'b', PERF_UNIT_ROW_LEN);
 for (run = 0; run < PERF_RUNS; run++)
 {
  t0 = now_ms();
  for (hit = 0; hit < PERF_UNIT_HITS; hit++)
  {
   /* The compare cannot be hoisted, and it reads the whole row each time: the two rows differ only at the
      last byte, so memcmp goes to the end whatever the hit. */
   b[PERF_UNIT_ROW_LEN - 1] = (unsigned char)('b' + (hit & 1));
   sink += memcmp(a, b, PERF_UNIT_ROW_LEN);
  }
  ms = now_ms() - t0;
  if (run == 0 || ms < best)
   best = ms;
 }
 free(a);
 free(b);
 return(best > PERF_YARDSTICK_FLOOR_MS ? best : PERF_YARDSTICK_FLOOR_MS);
}

/** perf_exhaust_ms - The least of PERF_RUNS runs of backward-to-exhaustion over a row of one unit.
 * @fd: the search; @unit: PERF_UNIT_BYTES bytes, the last one the `a` found once per unit; @len: the row's
 * length; @hits: receives the hits of the last run. */
static double perf_exhaust_ms(const FIND *fd, const unsigned char unit[PERF_UNIT_BYTES], int len, int *hits)
{
 unsigned char *row = malloc((size_t)len + 2);
 double best = 0, t0, ms;
 int i, run, calls;

 for (i = 0; i < len; i++)
  row[i] = unit[i % PERF_UNIT_BYTES];
 row[len] = '\n';
 row[len + 1] = '\0';
 for (run = 0; run < PERF_RUNS; run++)
 {
  calls = 0;
  t0 = now_ms();
  *hits = exhaust_backward(fd, row, len, &calls);
  ms = now_ms() - t0;
  if (run == 0 || ms < best)
   best = ms;
 }
 free(row);
 return(best);
}

/** perf_unit_row - Backward to exhaustion over a long row made of one unit.
 * @what: names the row in the log; @unit: PERF_UNIT_BYTES bytes, the last one
 * the `a` that is found once per unit; @fd: the search.
 *
 * A Change All from the end of a long Latin-1 file, or of one with accented
 * letters, must cost the window of each step and not the whole row, whatever
 * the row holds.  The time is held against a yardstick of the same machine,
 * not against a number of milliseconds. */
static void perf_unit_row(const char *what, const unsigned char unit[PERF_UNIT_BYTES], const FIND *fd)
{
 int hits;
 double yard = perf_yardstick_ms();
 double ms = perf_exhaust_ms(fd, unit, PERF_UNIT_ROW_LEN, &hits);
 char msg[200];

 printf("perf [%s]: backward to exhaustion, 20000 bytes, %s: %d hits in %.1f ms (a read of the row for each hit: %.1f ms)\n",
        pass_name, what, hits, ms, yard);
 checks++;
 if (hits != PERF_UNIT_HITS)
  fail("perf: wrong number of hits");
 if (perf_wanted() && ms > PERF_YARDSTICK_RATIO_MAX * yard)
 {
  snprintf(msg, sizeof msg, "perf: backward over %s took %.1f ms, more than %.0f times the %.1f ms of a read of "
           "the row for each hit", what, ms, PERF_YARDSTICK_RATIO_MAX, yard);
  fail(msg);
 }
}

static void perf_forward_rows(void);

static void perf_rows(void)
{
 unsigned char *row;
 int i, len, calls, hits;
 double t0, ms;
 char msg[200];

 /* the shape the review measured: 20000 bytes, 4000 hits, backward to the start */
 {
  static const unsigned char ascii_unit[PERF_UNIT_BYTES] = { 'b', 'b', 'b', 'b', 'a' };
  static const unsigned sws[] = { SW_CASE, SW_CASE | SW_REGEX, 0 };
  static const char *names[] = { "plain", "regular", "plain ICASE" };

  for (i = 0; i < 3; i++)
   perf_unit_row(names[i], ascii_unit, fd_for("a", sws[i]));
 }
 {
  static const unsigned char latin1_unit[PERF_UNIT_BYTES] = { 0xE9, 'b', 'b', 'b', 'a' };
  static const unsigned char utf8_unit[PERF_UNIT_BYTES] = { 0xC3, 0xA9, 'b', 'b', 'a' };

  perf_unit_row("Latin-1 bytes", latin1_unit, fd_for("a", SW_CASE));
  perf_unit_row("accented letters", utf8_unit, fd_for("a", SW_CASE));
 }
 /* the 2000-byte shape: every byte a hit of `.`, and `a*` on a row of a */
 len = 2000;
 row = malloc((size_t)len + 2);
 memset(row, 'a', (size_t)len);
 row[len] = '\n';
 row[len + 1] = '\0';
 {
  static const char *pats[] = { ".", "a*" };

  for (i = 0; i < 2; i++)
  {
   calls = 0;
   t0 = now_ms();
   hits = exhaust_backward(fd_for(pats[i], SW_CASE | SW_REGEX), row, len, &calls);
   ms = now_ms() - t0;
   printf("perf [%s]: backward, 2000 bytes, `%s`: %d hits in %.1f ms\n", pass_name, pats[i], hits, ms);
   checks++;
   if (perf_wanted() && ms > 500.0)
   {
    snprintf(msg, sizeof msg, "perf: backward `%s` took %.1f ms, bound 500", pats[i], ms);
    fail(msg);
   }
  }
 }
 free(row);
 perf_forward_rows();
}

/** perf_fold_row - Fill @row (80 bytes) with a row the fold must rewrite: capitals,
 * and with @tables a dotted capital I that takes two bytes and folds to one, so
 * the engine's text moves the columns.  @variant makes consecutive rows differ,
 * so each is a row the owner has not seen. */
static void perf_fold_row(unsigned char *row, int tables, int variant)
{
 memset(row, 'X', 80);
 memcpy(row + 10, "FOO", 3);
 memcpy(row + 40, "Foo", 3);
 row[20] = (unsigned char)('A' + variant % 26);
 if (tables)
 {
  memcpy(row + 60, "\xC4\xB0", 2);
  memcpy(row + 70, "\xE2\x84\xAA", 3);
 }
 row[80] = '\n';
 row[81] = '\0';
}

#define PERF_FORWARD_ROWS 100000
#define PERF_FORWARD_BOUND_MS 2000.0

/** perf_forward_one - Change All over 100000 rows of 80 bytes, Find "foo".
 * @sw: the option bits; @fold: 0 rows of lower case x, 1 rows the fold rewrites
 * with their columns kept, 2 rows whose fold moves the columns.  The rows of
 * the last two differ one from the next, as the rows of a file do, so the
 * owner makes the engine's text of each. */
static void perf_forward_one(unsigned sw, int fold, const char *what)
{
 unsigned char plain[82], a[82];
 int j, n = 0, from;
 double t0, ms;
 WpeRowHit h;

 memset(plain, 'x', 80);
 memcpy(plain + 10, "foo", 3);
 memcpy(plain + 40, "foo", 3);
 plain[80] = '\n';
 plain[81] = '\0';
 t0 = now_ms();
 for (j = 0; j < PERF_FORWARD_ROWS; j++)
 {
  const unsigned char *row = plain;

  if (fold > 0)
  {
   perf_fold_row(a, fold == 2, j);
   row = a;
  }
  from = 0;
  while (wpe_rowfind_row(fd_for("foo", sw), row, 80, KIND_BOTH, from, 80, 0, &h) == 1)
  {
   n++;
   from = h.eo;
  }
 }
 ms = now_ms() - t0;
 printf("perf [%s]: forward, 100000 rows of 80 bytes, %s: %d hits in %.1f ms\n", pass_name, what, n, ms);
 checks++;
 if (perf_wanted() && ms > PERF_FORWARD_BOUND_MS)
  fail("perf: forward over 100000 rows took more than 2 s");
}

/** perf_forward_rows - The gate of Change All over a file: plain, plain with
 * the fold on, and with the fold writing a new text for every row. */
static void perf_forward_rows(void)
{
 perf_forward_one(SW_CASE, 0, "plain");
 perf_forward_one(0, 0, "plain ICASE");
 perf_forward_one(0, 1, "fold, columns kept");
 perf_forward_one(0, 2, "fold, columns moved");
}

/* ---- the dialect, through the owner ---- */

/** expect_said - A Find text the owner refuses with the sentence @sentence,
 * which is under the columns every sentence keeps. */
static void expect_said(const char *name, const char *text, unsigned sw, const char *sentence)
{
 int rc = run(text, sw, "ab", KIND_BOTH, 0, -1, 0, NULL, NULL);

 expect_sentence_refused(name, text, "ab", 2, rc, sentence);
 checks++;
 if (strlen(sentence) >= WPE_DIALECT_SENTENCE_COLUMNS)
  fail("a sentence is not under 70 columns");
}

/** expect_words - A Find text PCRE2 itself refuses: Find says its words, which
 * hold @fragment, stay under 70 columns and name only what was typed (no
 * offset into the text the owner wrote). */
static void expect_words(const char *name, const char *text, const char *fragment)
{
 int rc = run(text, SW_REGEX | SW_CASE, "ab", KIND_BOTH, 0, -1, 0, NULL, NULL);
 const char *err = wpe_rowfind_error();
 char msg[400];

 checks++;
 if (rc != -1 || err == NULL || strstr(err, fragment) == NULL || strlen(err) >= WPE_DIALECT_SENTENCE_COLUMNS ||
     strstr(err, "offset") != NULL)
 {
  snprintf(msg, sizeof msg, "engine words %s: Find \"%s\": rc %d, error \"%s\", want -1 and \"%s\"", name,
           text, rc, err != NULL ? err : "(none)", fragment);
  fail(msg);
 }
}

/** reads - Does the expression @text hold the whole of the one character
 * @row (@want 1 or 0), with Case sensitive on? */
static void reads(const char *name, const char *text, const char *row, int want)
{
 int len = (int)strlen(row);

 expect(name, text, SW_REGEX | SW_CASE, row, KIND_BOTH, 0, -1, 0, want, 0, want ? len : 0);
}

/** reading_rows - What a bracket holds, by name: a hyphen after a range is a
 * hyphen, a leading `]` or `^` or `[` is a member, an equivalence class or a
 * collating symbol of one character is that character, and a range is by
 * code point.  Case sensitive on, so each row names one answer. */
static void reading_rows(void)
{
 reads("[a-c-e] holds b", "[a-c-e]", "b", 1);
 reads("[a-c-e] holds a hyphen", "[a-c-e]", "-", 1);
 reads("[a-c-e] holds e", "[a-c-e]", "e", 1);
 reads("[a-c-e] holds no d", "[a-c-e]", "d", 0);
 reads("[--/] holds a dot", "[--/]", ".", 1);
 reads("[--/] holds a slash", "[--/]", "/", 1);
 reads("[--/] holds no comma", "[--/]", ",", 0);
 reads("[]-a] holds a caret", "[]-a]", "^", 1);
 reads("[]-a] holds no b", "[]-a]", "b", 0);
 reads("[^-a] holds b", "[^-a]", "b", 1);
 reads("[^-a] holds no hyphen", "[^-a]", "-", 0);
 reads("[a-fc-z] holds y", "[a-fc-z]", "y", 1);
 reads("[a-fc-z] holds no capital", "[a-fc-z]", "A", 0);
 reads("[-^] holds a caret", "[-^]", "^", 1);
 reads("[-^] holds a hyphen", "[-^]", "-", 1);
 reads("[-^] holds no a", "[-^]", "a", 0);
 reads("[[^] holds an open bracket", "[[^]", "[", 1);
 reads("[[^] holds a caret", "[[^]", "^", 1);
 reads("[[^] holds no a", "[[^]", "a", 0);
 reads("[-[^] holds an open bracket", "[-[^]", "[", 1);
 reads("[stray range] holds a stray byte inside", "[\xE0-\xFF]", "\xF0", 1);
 reads("[stray range] holds its last end", "[\xE0-\xFF]", "\xFF", 1);
 reads("[stray range] holds no byte below", "[\xE0-\xFF]", "\xDF", 0);
 expect_words("a range out of order", "[z-a]", "range out of order");
 reads("[[=e=]] finds e", "[[=e=]]", "e", 1);
 reads("[[=e=]] does not find e acute", "[[=e=]]", "\xC3\xA9", 0);
 reads("[[.-.]a] finds a hyphen", "[[.-.]a]", "-", 1);
 reads("[[.a.]-c] finds b", "[[.a.]-c]", "b", 1);
 expect("[[=K=]] finds k with Case sensitive off", "[[=K=]]", SW_REGEX, "k", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect_said("[[.ch.]] is refused", "[[.ch.]]", SW_REGEX | SW_CASE, WPE_DIALECT_S2);
 expect_said("[[=ab=]] is refused", "[[=ab=]]", SW_REGEX | SW_CASE, WPE_DIALECT_S2);
 expect_said("[[=e=]-f] is refused", "[[=e=]-f]", SW_REGEX | SW_CASE, WPE_DIALECT_S2B);
 expect_said("[[:alpha:]-z] is refused", "[[:alpha:]-z]", SW_REGEX | SW_CASE, WPE_DIALECT_S2B);
}

/** model_in_group - Is the character @cp, or a character that folds to the
 * same letter, in [@lo, @hi]?  The fold group is asked of the fold table
 * and the ASCII capitals, the way a user thinks of "the same letter". */
static int model_in_group(int lo, int hi, int cp)
{
 int image = wpe_rowfind_fold(cp), k;

 if ((cp >= lo && cp <= hi) || (image >= lo && image <= hi))
  return(1);
 for (k = 'A'; k <= 'Z'; k++)
  if (wpe_rowfind_fold(k) == image && k >= lo && k <= hi)
   return(1);
 for (k = 0; k < (int)WPE_ROWFIND_FOLD_TABLE_SIZE; k++)
 {
  int c = (int)wpe_rowfind_fold_table[k].cp;

  if (wpe_rowfind_fold(c) == image && c >= lo && c <= hi)
   return(1);
 }
 return(0);
}

/** model_range - What the range [@lo, @hi] holds of @cp, by number: with Case
 * sensitive on the character is in it or not, with it off any spelling of its
 * letter is; a negated bracket answers the other way round. */
static int model_range(int lo, int hi, int negated, int cp, int case_on)
{
 int in = case_on ? (cp >= lo && cp <= hi) : model_in_group(lo, hi, cp);

 return(negated ? !in : in);
}

/** typed_range - The bracket a user types for [@lo, @hi], @negated or not. */
static void typed_range(char *out, int lo, int hi, int negated)
{
 unsigned char a[E_UTF8_MAX_BYTES], b[E_UTF8_MAX_BYTES];
 int n = e_utf8_encode(lo, a), m = e_utf8_encode(hi, b);

 *out++ = '[';
 if (negated)
  *out++ = '^';
 memcpy(out, a, (size_t)n);
 out += n;
 *out++ = '-';
 memcpy(out, b, (size_t)m);
 out += m;
 *out++ = ']';
 *out = '\0';
}

/** range_rows - A range is the characters between its two ends by number,
 * in every locale and on every C library: against a model that compares the
 * numbers, for the ranges users type (Cyrillic, Latin-1, ASCII, Hangul, the
 * CJK block, Greek), negated or not, Case sensitive on and off. */
static void range_rows(void)
{
 static const int ends[][2] = {
  { 0x430, 0x44F }, { 0x410, 0x42F }, { 0xE0, 0xFF }, { 'a', 'z' }, { ' ', '~' },
  { 0xAC00, 0xD7A3 }, { 0x4E00, 0x9FA5 }, { 0x370, 0x3FF }
 };
 static const int fixed[] = { 'a', 'Z', 'z', 0xE1, 0x411, 0x431, 0x44F, 0x451, 0x4E2D, 0x4E00, 0x9FA5,
                              0xAC00, 0xD7A3, 0x3B1 };
 char bracket[40], name[CF_NAME_MAX];
 int r, neg, on, k, cps[5 + (int)(sizeof fixed / sizeof fixed[0])], count, want, got;

 for (r = 0; r < (int)(sizeof ends / sizeof ends[0]); r++)
 {
  count = 0;
  cps[count++] = ends[r][0] - 1;
  cps[count++] = ends[r][0];
  cps[count++] = (ends[r][0] + ends[r][1]) / 2;
  cps[count++] = ends[r][1];
  cps[count++] = ends[r][1] + 1;
  for (k = 0; k < (int)(sizeof fixed / sizeof fixed[0]); k++)
   cps[count++] = fixed[k];
  for (neg = 0; neg < 2; neg++)
   for (on = 0; on < 2; on++)
   {
    typed_range(bracket, ends[r][0], ends[r][1], neg);
    for (k = 0; k < count; k++)
    {
     want = model_range(ends[r][0], ends[r][1], neg, cps[k], on);
     got = cf_hit_whole(bracket, SW_REGEX | (on ? SW_CASE : 0), cps[k]);
     checks++;
     if (got != want)
     {
      snprintf(name, sizeof name, "range %s on U+%04X, Case sensitive %s: got %d, want %d", bracket,
               cps[k], on ? "on" : "off", got, want);
      fail(name);
     }
    }
   }
 }
}

/** escape_rows - `\d \D \t \x{..}` mean the same on every system and are
 * folded with the rest of the text: `\x{41}` finds "a" when case does not
 * matter, because the character is written before the fold. */
static void escape_rows(void)
{
 expect("d+ finds the digits", "\\d+", SW_REGEX | SW_CASE, "ab42c", KIND_BOTH, 0, -1, 0, 1, 2, 4);
 expect("d+ finds the digits, Case sensitive off", "\\d+", SW_REGEX, "ab42c", KIND_BOTH, 0, -1, 0, 1, 2, 4);
 expect("d is not the letter d", "\\d", SW_REGEX | SW_CASE, "abcd", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("d does not find an Arabic digit", "\\d+", SW_REGEX | SW_CASE, "\xD9\xA3", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("D finds what is no digit", "\\D", SW_REGEX | SW_CASE, "5x", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 expect("t is a tab", "\\t", SW_REGEX | SW_CASE, "a\tb", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 expect("x{41} is A", "\\x{41}", SW_REGEX | SW_CASE, "xA", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 expect("x{41} is no a with Case sensitive on", "\\x{41}", SW_REGEX | SW_CASE, "a", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("x{41} finds a with Case sensitive off", "\\x{41}", SW_REGEX, "a", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect("x{130} finds i with Case sensitive off", "\\x{130}", SW_REGEX, "i", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect("x{212A} finds k with Case sensitive off", "\\x{212A}", SW_REGEX, "k", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect("K finds k with Case sensitive off", "\\K", SW_REGEX, "k", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect("x{2A} is a star, not a repeat", "a\\x{2A}b", SW_REGEX | SW_CASE, "xa*b", KIND_BOTH, 0, -1, 0, 1, 1, 4);
 expect_said("x41 needs braces", "\\x41", SW_REGEX | SW_CASE, WPE_DIALECT_S8);
 expect_said("x{} needs digits", "\\x{}", SW_REGEX | SW_CASE, WPE_DIALECT_S8);
 expect_said("x{D800} is no character", "\\x{D800}", SW_REGEX | SW_CASE, WPE_DIALECT_S9);
 expect_said("x{110000} is no character", "\\x{110000}", SW_REGEX | SW_CASE, WPE_DIALECT_S9);
 expect_said("(?i) names Case sensitive", "(?i)a", SW_REGEX | SW_CASE, WPE_DIALECT_S10);
 expect_said("(?-i) names Case sensitive", "(?-i)a", SW_REGEX | SW_CASE, WPE_DIALECT_S10);
 expect_said("(?: is not a group", "(?:a)", SW_REGEX | SW_CASE, WPE_DIALECT_S11);
}

/** refusal_rows - What the editor refuses, each with its sentence: a back-
 * reference to a group that is not closed before it, a repeat with nothing to
 * repeat, a bad interval, a class name that is none of the twelve. */
static void refusal_rows(void)
{
 expect_said("back-reference to another branch", "(a)|b\\1", SW_REGEX | SW_CASE, WPE_DIALECT_S6);
 expect_said("back-reference inside its group", "(a\\1)", SW_REGEX | SW_CASE, WPE_DIALECT_S6);
 expect_said("back-reference before its group", "\\1(a)", SW_REGEX | SW_CASE, WPE_DIALECT_S6);
 expect("a group of another branch that closed is allowed", "(a|(b))\\2", SW_REGEX | SW_CASE, "bb", KIND_BOTH,
        0, -1, 0, 1, 0, 2);
 expect_said("a repeat with nothing before it", "*a", SW_REGEX | SW_CASE, WPE_DIALECT_S3);
 expect_said("a repeat after a bar", "a|*b", SW_REGEX | SW_CASE, WPE_DIALECT_S3);
 expect_said("an interval without its brace", "a{1", SW_REGEX | SW_CASE, WPE_DIALECT_S4);
 expect_said("an interval that is no number", "a{x}", SW_REGEX | SW_CASE, WPE_DIALECT_S5);
 expect_said("an interval past 32767", "a{40000}", SW_REGEX | SW_CASE, WPE_DIALECT_S5);
 expect_said("an interval upside down", "a{2,1}", SW_REGEX | SW_CASE, WPE_DIALECT_S5);
 expect("a{,} is a*", "a{,}", SW_REGEX | SW_CASE, "aaa", KIND_BOTH, 0, -1, 0, 1, 0, 3);
 expect("a{,2} is at most two", "a{,2}", SW_REGEX | SW_CASE, "aaa", KIND_BOTH, 0, -1, 0, 1, 0, 2);
 expect_said("a class name that is none", "[[:word:]]", SW_REGEX | SW_CASE, WPE_DIALECT_S7);
 expect_said("a negated class name", "[[:^alpha:]]", SW_REGEX | SW_CASE, WPE_DIALECT_S7);
 expect("a doubled repeat repeats the repeat", "a+?", SW_REGEX | SW_CASE, "aa", KIND_BOTH, 0, -1, 0, 1, 0, 2);
 expect("a plus after a star is not possessive", "a*+", SW_REGEX | SW_CASE, "aa", KIND_BOTH, 0, -1, 0, 1, 0, 2);
}

/** engine_words_rows - The six refusals that are PCRE2's own: the text the
 * owner writes for it keeps what is wrong, and the words say what. */
static void engine_words_rows(void)
{
 expect_words("a bracket never closed", "[a", "missing terminating ]");
 expect_words("a group never closed", "(a", "missing closing parenthesis");
 expect_words("a backslash at the end", "ab\\", "\\ at end of pattern");
 expect_words("a text too large", "(abc){32767}", "too large");
}

/** word_edge_rows - Back-references and word edges with nothing forced on
 * any system: the same hits everywhere. */
static void word_edge_rows(void)
{
 expect("(a)(b)\\2", "(a)(b)\\2", SW_REGEX | SW_CASE, "abb", KIND_BOTH, 0, -1, 0, 1, 0, 3);
 expect("(\\w+) \\1", "(\\w+) \\1", SW_REGEX | SW_CASE, "say the the end", KIND_BOTH, 0, -1, 0, 1, 4, 11);
 expect("\\Wx", "\\Wx", SW_REGEX | SW_CASE, "ab x", KIND_BOTH, 0, -1, 0, 1, 2, 4);
 expect("\\bfoo\\b", "\\bfoo\\b", SW_REGEX | SW_CASE, "a foo b", KIND_BOTH, 0, -1, 0, 1, 2, 5);
 expect("\\bfoo\\b inside a word", "\\bfoo\\b", SW_REGEX | SW_CASE, "afoob", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("\\B(a|b)b over a two-byte letter", "\\B(a|b)b", SW_REGEX | SW_CASE, "\x20\xC3\x83" "bb", KIND_BOTH,
        0, -1, 0, 1, 3, 5);
 expect("\\B(a|b)[ab] over a two-byte letter, backward", "\\B(a|b)[ab]", SW_REGEX | SW_CASE,
        "\x20\xC3\x83" "bb", KIND_BOTH, 0, -1, BWD, 1, 3, 5);
 expect("\\s and \\S", "\\s\\S", SW_REGEX | SW_CASE, "a  b", KIND_BOTH, 0, -1, 0, 1, 2, 4);
 expect("a word edge in brackets", "[[:<:]]fo+[[:>:]]", SW_REGEX | SW_CASE, "x foo", KIND_BOTH, 0, -1, 0, 1, 2, 5);
 expect("the start of the text, `\\`", "\\`a", SW_REGEX | SW_CASE, "aa", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 expect("the end of the text, `\\'`", "a\\'", SW_REGEX | SW_CASE, "aa", KIND_BOTH, 0, -1, 0, 1, 1, 2);
 expect("the first alternative that matches is taken", "foo|foobar", SW_REGEX | SW_CASE, "foobar", KIND_BOTH,
        0, -1, 0, 1, 0, 3);
}

/* Whether the owner writes a bracket that mixes characters up to U+00FF with
   characters from U+8000 up as two: asked of the owner, which reads the
   version of the library that runs (older than 10.48, or the build that
   forces it). */
#define TEST_SPLITS_WIDE_BRACKETS wpe_rowfind_test_splits_wide()

/** pcre2_text_row - The text PCRE2 is given for @text is @split when the owner
 * splits wide brackets here and @whole when it does not. */
static void pcre2_text_row(const char *name, const char *text, const char *split, const char *whole)
{
 const char *got = wpe_rowfind_test_pcre2_text(fd_for(text, SW_REGEX | SW_CASE));
 const char *want = TEST_SPLITS_WIDE_BRACKETS ? split : whole;
 char msg[400];

 checks++;
 if (got == NULL || strcmp(got, want) != 0)
 {
  snprintf(msg, sizeof msg, "wide bracket %s: PCRE2 is given \"%s\", want \"%s\"", name,
           got != NULL ? got : "(none)", want);
  fail(msg);
 }
}

/** wide_rows - A bracket that mixes characters up to U+00FF with characters
 * from U+8000 up finds each of its members and none else, whether the owner
 * writes it as one bracket (PCRE2 10.48 and later) or as two (before: that
 * library compiled such a class wrongly), and the two spellings are the ones
 * written in the rows below. */
static void wide_rows(void)
{
 static const char mixed[] = "[a\xD1\x8F\xE9\xBE\xA5]";
 static const char negated[] = "[^a\xD1\x8F\xE9\xBE\xA5]";
 static const char range_far[] = "[\xC2\xAF-\xCD\xAC\xE8\xBF\xA1\xED\x97\x96\xE8\xAA\xA6\xF0\x9D\x8C\xA7\xF0\x94\x84\xAF]";

 /* A class a library from 10.42 to 10.47 reads wrongly even where the narrow
    member is a range: U+00AF-U+036C with four members from U+8000 up holds
    U+0100 (the one-bracket spelling missed it). */
 reads("[U+AF-U+36C and far members] holds U+0100", range_far, "\xC4\x80", 1);
 reads("[U+AF-U+36C and far members] holds U+036C", range_far, "\xCD\xAC", 1);
 reads("[U+AF-U+36C and far members] holds U+D5D6", range_far, "\xED\x97\x96", 1);
 reads("[U+AF-U+36C and far members] holds U+1412F", range_far, "\xF0\x94\x84\xAF", 1);
 reads("[U+AF-U+36C and far members] holds no U+0400", range_far, "\xD0\x80", 0);
 reads("[U+AF-U+36C and far members] holds no a", range_far, "a", 0);
 reads("[a, ya, far] holds a", mixed, "a", 1);
 reads("[a, ya, far] holds ya", mixed, "\xD1\x8F", 1);
 reads("[a, ya, far] holds far", mixed, "\xE9\xBE\xA5", 1);
 reads("[a, ya, far] holds no b", mixed, "b", 0);
 reads("[a, ya, far] holds no e acute", mixed, "\xC3\xA9", 0);
 reads("[a, ya, far] holds no two", mixed, "\xE4\xBA\x8C", 0);
 reads("[^a, ya, far] holds no a", negated, "a", 0);
 reads("[^a, ya, far] holds no far", negated, "\xE9\xBE\xA5", 0);
 reads("[^a, ya, far] holds b", negated, "b", 1);
 reads("[^a, ya, far] holds two", negated, "\xE4\xBA\x8C", 1);
 reads("[a to U+9FA5] holds m", "[a-\xE9\xBE\xA5]", "m", 1);
 reads("[a to U+9FA5] holds the ya", "[a-\xE9\xBE\xA5]", "\xD1\x8F", 1);
 reads("[a to U+9FA5] holds the last end", "[a-\xE9\xBE\xA5]", "\xE9\xBE\xA5", 1);
 reads("[a to U+9FA5] holds no digit", "[a-\xE9\xBE\xA5]", "5", 0);
 reads("[a to U+9FA5] holds nothing after", "[a-\xE9\xBE\xA5]", "\xE9\xBE\xA6", 0);
 reads("[e acute or far] holds e acute", "[\xC3\xA9\xE9\xBE\xA5]", "\xC3\xA9", 1);
 reads("[e acute or far] holds far", "[\xC3\xA9\xE9\xBE\xA5]", "\xE9\xBE\xA5", 1);
 reads("[[:digit:] or far] holds 5", "[[:digit:]\xE9\xBE\xA5]", "5", 1);
 reads("[[:digit:] or far] holds far", "[[:digit:]\xE9\xBE\xA5]", "\xE9\xBE\xA5", 1);
 expect("[a, ya, far]+ is a run of its members", "[a\xD1\x8F\xE9\xBE\xA5]+", SW_REGEX | SW_CASE,
        "xa\xD1\x8F\xE9\xBE\xA5" "ay", KIND_BOTH, 0, -1, 0, 1, 1, 8);
 expect("Case sensitive off, [a, ya, far] finds A", mixed, SW_REGEX, "A", KIND_BOTH, 0, -1, 0, 1, 0, 1);
 pcre2_text_row("[a, ya, far]", mixed, "(?:[a]|[\xD1\x8F\xE9\xBE\xA5])", mixed);
 pcre2_text_row("[^a, ya, far]", negated, "(?:(?![\xD1\x8F\xE9\xBE\xA5])[^a])", negated);
 pcre2_text_row("[a to U+9FA5]", "[a-\xE9\xBE\xA5]", "(?:[a-\\x{ff}]|[\\x{100}-\xE9\xBE\xA5])", "[a-\xE9\xBE\xA5]");
 pcre2_text_row("[a, ya] holds nothing from U+8000", "[a\xD1\x8F]", "[a\xD1\x8F]", "[a\xD1\x8F]");
 pcre2_text_row("[one, two] holds nothing up to U+00FF", "[\xE4\xB8\x80\xE4\xBA\x8C]", "[\xE4\xB8\x80\xE4\xBA\x8C]",
                "[\xE4\xB8\x80\xE4\xBA\x8C]");
}

/** dialect_rows - The rows of the dialect, through the owner. */
static void dialect_rows(void)
{
 reading_rows();
 range_rows();
 escape_rows();
 refusal_rows();
 word_edge_rows();
 wide_rows();
}

/** no_byte_behind_body - Searches over rows that have no byte behind them at
 * all: the owner and the engine must read nothing past the row's end. */
static void no_byte_behind_body(void)
{
 static const char *texts[] = { "b\\b", "\\B(a|b)[ab]", "[\xE9]?", "a$", "\\w+" };
 int t;

 row_mode = ROW_NO_BREAK;
 for (t = 0; t < 5; t++)
 {
  run("ab \xC3\x83" "bb \xE9", SW_REGEX, "ab \xC3\x83" "bb \xE9", KIND_BOTH, 0, -1, 0, NULL, NULL);
  run(texts[t], SW_REGEX | SW_CASE, "ab \xC3\x83" "bb \xE9", KIND_BOTH, 0, -1, 0, NULL, NULL);
  run(texts[t], SW_REGEX, "ab \xC3\x83" "bb \xE9", KIND_BOTH, 0, -1, BWD, NULL, NULL);
 }
 _exit(0);
}

/** no_byte_behind_rows - The row is read to its end and no further: the child
 * that searches a row with an unmapped page behind it does not die. */
static void no_byte_behind_rows(void)
{
#ifdef WPE_BUILT_WITH_ASAN
 skip_row("no byte behind the row", "a build without a sanitizer");
#else
 run_isolated("no byte behind the row", no_byte_behind_body);
#endif
}

/* ---- the bound ---- */

/** row_made - A row of @times copies of @unit and then @tail, with its line
 * break and a zero behind it.  @len receives its length. */
static unsigned char *row_made(const char *unit, size_t times, const char *tail, int *len)
{
 size_t ul = strlen(unit), tl = strlen(tail), i;
 unsigned char *row = malloc(ul * times + tl + 2);

 if (row == NULL)
 {
  printf("FAIL: out of memory\n");
  exit(1);
 }
 for (i = 0; i < times; i++)
  memcpy(row + i * ul, unit, ul);
 memcpy(row + ul * times, tail, tl);
 *len = (int)(ul * times + tl);
 row[*len] = '\n';
 row[*len + 1] = '\0';
 return(row);
}

/* One row of the bound table: the text, the row it is searched on, what the
   owner answers, the hit's end (the start is 0) when it is a hit, and the
   work it counted.  A refusal is -1 and its sentence; the count is the same
   under the JIT and under the interpreter, so the nojit build has the same
   numbers. */
typedef struct {
 const char *name;
 const char *text;
 const char *unit;
 size_t times;
 const char *tail;
 int want_rc;
 int want_so;
 int want_eo;
 const char *sentence;
 unsigned long long cost;
 unsigned how;   /* BWD for a backward search; 0 is forward */
 unsigned sw;    /* switches added to the expression and Case sensitive: SW_WORD */
} BoundRow;

#define LONG_ROW_UNIT "\xE9\xBE\xA5"

static const BoundRow bound_table[] = {
 { "(a|b)*y over a whole line", "(a|b)*y", "ab", 4999, "by", 1, 0, 10000, NULL, 970191ULL },
 { "(a|b)*y over ten times the line", "(a|b)*y", "ab", 49999, "by", 1, 0, 100000, NULL, 9700191ULL },
 { "\\w+!$ at the end of a line of words", "\\w+!$", "word ", 1999, "word!", 1, 9995, 10000, NULL, 1185539ULL },
 { "^(\\w+ )*\\w+! over the line", "^(\\w+ )*\\w+!", "word ", 1999, "word!", 1, 0, 10000, NULL, 394263ULL },
 { "CJK range, every start tried, no hit", "[\xE4\xB8\x80-\xE9\xBE\xA5]+x", LONG_ROW_UNIT, 3331, "\xE3\x80\x82x", 0, 0, 0,
   NULL, 33713051ULL },
 { "a+a+b on 1200 bytes answers", "a+a+b", "a", 1198, "cb", 0, 0, 0, NULL, 712454194ULL },
 { "a+a+b on 9999 bytes is stopped", "a+a+b", "a", 9997, "cb", -1, 0, 0, WPE_DIALECT_S1, 1005127861ULL },
 { "\\s*\\s*x on 1200 bytes answers", "\\s*\\s*x", " ", 1198, "yx", 1, 1199, 1200, NULL, 714197797ULL },
 { "\\s*\\s*x on 9999 bytes is stopped", "\\s*\\s*x", " ", 9997, "yx", -1, 0, 0, WPE_DIALECT_S1, 1005121493ULL },
 { "(x+x+)+y is stopped", "(x+x+)+y", "x", 60, "zy", -1, 0, 0, WPE_DIALECT_S1, 1000031750ULL },
 { "(x|xx)+y is stopped", "(x|xx)+y", "x", 60, "zy", -1, 0, 0, WPE_DIALECT_S1, 1000031762ULL },
 { "(x*)*\\1y is stopped", "(x*)*\\1y", "x", 60, "zy", -1, 0, 0, WPE_DIALECT_S1, 1000031800ULL },
 /* A backward search looks at the row from its start as a forward one does,
    so with no hit it costs the same, and a refusal stays -1 through it. */
 { "a+a+b forward on 1200 a's answers", "a+a+b", "a", 1200, "cb", 0, 0, 0, NULL, 715794800ULL, 0 },
 { "a+a+b backward on 1200 a's answers too", "a+a+b", "a", 1200, "cb", 0, 0, 0, NULL, 715794800ULL, BWD },
 { "a+a+b backward on 9999 bytes is -1, not no hit", "a+a+b", "a", 9997, "cb", -1, 0, 0, WPE_DIALECT_S1,
   1005127861ULL, BWD },
 /* Whole Words is decided inside the one search, so a long run of one letter
    before the word that is found costs the run once and not once for each of
    its letters (a Grep line of 60 000 letters was refused). */
 { "a+ Whole Words over a run of 60000 a's and a word", "a+", "a", 60000, "b a", 1, 60002, 60003, NULL, 4020193ULL, 0,
   SW_WORD },
 { "a+ Whole Words over a run of 60000 a's, backward", "a+", "a", 60000, "b a", 1, 60002, 60003, NULL, 4020193ULL,
   BWD, SW_WORD }
};

/* The steps a refused text may go past its bound: the callouts of the match that was running when the
   count crossed it (each costs the callout and the bytes the engine moved since the last). */
#define BOUND_OVERSHOOT_MAX (1ULL << 16)

/** bound_row - One row of the bound table through the owner: its answer, its
 * sentence and the work it counted, to the digit. */
static void bound_row(const BoundRow *b)
{
 int len, rc;
 WpeRowHit h = { -7, -7 };
 unsigned char *row = row_made(b->unit, b->times, b->tail, &len);
 const char *err;
 char msg[400];

 rc = row_search(fd_for(b->text, SW_REGEX | SW_CASE | b->sw), row, len, KIND_BOTH, 0, len, b->how, &h);
 err = wpe_rowfind_error();
 checks++;
 if (rc != b->want_rc || (rc == 1 && (h.so != b->want_so || h.eo != b->want_eo)) ||
     (b->sentence != NULL && (err == NULL || strcmp(err, b->sentence) != 0)) ||
     (b->sentence == NULL && err != NULL))
 {
  snprintf(msg, sizeof msg, "bound %s: %d bytes, got rc %d %d..%d (%s), want rc %d %d..%d (%s)", b->name, len, rc,
           h.so, h.eo, err != NULL ? err : "no sentence", b->want_rc, b->want_so, b->want_eo,
           b->sentence != NULL ? b->sentence : "no sentence");
  fail(msg);
 }
 checks++;
 if (wpe_rowfind_test_cost() != b->cost)
 {
  snprintf(msg, sizeof msg, "bound %s: counted %llu, want %llu", b->name, wpe_rowfind_test_cost(), b->cost);
  fail(msg);
 }
 if (b->want_rc == -1)
 {
  /* A refused text is stopped by the count, not by a clock: it was refused at the bound, so the
     engine went over its work at least up to it and never past it by more than the last steps. */
  unsigned long long fixed = WPE_ROWFIND_WORK_FIXED, per_byte = WPE_ROWFIND_WORK_PER_BYTE;
  unsigned long long cost = wpe_rowfind_test_cost();

  checks++;
  if (cost < fixed || cost > fixed + per_byte * (unsigned long long)len + BOUND_OVERSHOOT_MAX)
  {
   snprintf(msg, sizeof msg, "bound %s: refused at %llu steps, the bound is %llu plus %llu a byte of %d",
            b->name, cost, fixed, per_byte, len);
   fail(msg);
  }
 }
 free(row);
}

/** bound_table_rows - Every row of the table. */
static void bound_table_rows(void)
{
 size_t k;

 for (k = 0; k < sizeof bound_table / sizeof bound_table[0]; k++)
  bound_row(&bound_table[k]);
}

/** limit_row - The row of 9999 bytes `(a|b)*y` with a limit of the engine set
 * low: the answer is -1 and S1b, never "no hit"; with the limit put back the
 * same row is a hit.
 * @heap_kib, @depth, @jit_stack: the limits (0 leaves one as it is). */
static void limit_row(const char *name, unsigned heap_kib, unsigned depth, unsigned long jit_stack)
{
 int len, rc, again;
 unsigned char *row = row_made("ab", 4999, "by", &len);
 WpeRowHit h;
 char msg[300];

 wpe_rowfind_test_limits(heap_kib, depth, jit_stack);
 rc = wpe_rowfind_row(fd_for("(a|b)*y", SW_REGEX | SW_CASE), row, len, KIND_BOTH, 0, len, 0, &h);
 expect_sentence_refused(name, "(a|b)*y", (const char *)row, len, rc, WPE_DIALECT_S1B);
 wpe_rowfind_test_limits(0, 0, 0);
 again = wpe_rowfind_row(fd_for("(a|b)*y", SW_REGEX | SW_CASE), row, len, KIND_BOTH, 0, len, 0, &h);
 checks++;
 if (again != 1 || h.so != 0 || h.eo != len)
 {
  snprintf(msg, sizeof msg, "%s: the limit put back, got rc %d %d..%d, want a hit over the line", name, again,
           h.so, h.eo);
  fail(msg);
 }
 free(row);
}

/** sentence_rows - The table of what the engine can answer and what Find says:
 * the owner's count and the engine's match limit are "too many steps"; the
 * heap, the depth, the JIT stack and an allocation that failed are "too much
 * memory"; anything else is PCRE2's own words. */
static void sentence_rows(void)
{
 static const struct { int rc; const char *want; } rows[] = {
  { PCRE2_ERROR_CALLOUT, WPE_DIALECT_S1 }, { PCRE2_ERROR_MATCHLIMIT, WPE_DIALECT_S1 },
  { PCRE2_ERROR_HEAPLIMIT, WPE_DIALECT_S1B }, { PCRE2_ERROR_DEPTHLIMIT, WPE_DIALECT_S1B },
  { PCRE2_ERROR_JIT_STACKLIMIT, WPE_DIALECT_S1B }, { PCRE2_ERROR_NOMEMORY, WPE_DIALECT_S1B }
 };
 size_t k;
 const char *got;
 char msg[300];

 for (k = 0; k < sizeof rows / sizeof rows[0]; k++)
 {
  got = wpe_rowfind_test_sentence_of(rows[k].rc);
  checks++;
  if (strcmp(got, rows[k].want) != 0)
  {
   snprintf(msg, sizeof msg, "the sentence of PCRE2 return %d: \"%s\", want \"%s\"", rows[k].rc, got, rows[k].want);
   fail(msg);
  }
 }
 got = wpe_rowfind_test_sentence_of(PCRE2_ERROR_BADOFFSET);
 checks++;
 if (got[0] == '\0' || strcmp(got, WPE_DIALECT_S1) == 0 || strcmp(got, WPE_DIALECT_S1B) == 0)
  fail("another answer of the engine does not say PCRE2's own words");
}

#ifndef WPE_ROWFIND_TEST_ENGINE_MAX
/** megabyte_rows - A line of a megabyte of `(a|b)*y` (the longest Grep line an
 * honest text needs) is a hit on the JIT and on the interpreter, and spends
 * the work and memory its length buys. */
static void megabyte_rows(void)
{
 int len;
 unsigned char *row = row_made("ab", (size_t)(1 << 19) - 1, "by", &len);
 WpeRowHit h = { -7, -7 };
 int rc = wpe_rowfind_row(fd_for("(a|b)*y", SW_REGEX | SW_CASE), row, len, KIND_BOTH, 0, len, 0, &h);
 char msg[300];

 checks++;
 if (rc != 1 || h.so != 0 || h.eo != len)
 {
  snprintf(msg, sizeof msg, "a line of a megabyte: got rc %d %d..%d (%s), want a hit over the line", rc, h.so,
           h.eo, wpe_rowfind_error() != NULL ? wpe_rowfind_error() : "no sentence");
  fail(msg);
 }
 free(row);
}
#endif

/** held_after_row - Run `(a|b)*y` over a row of @pairs times "ab" and "by" and
 * check what the owner still holds afterwards: the match data and, where the
 * JIT runs, the JIT stack are kept after a short row and given back after a
 * long one, so a rarely used big text does not keep its memory for the whole
 * session. */
static void held_after_row(const char *name, size_t pairs, int want_held)
{
 int len, rc, data = -1, stack = -1;
 unsigned char *row = row_made("ab", pairs, "by", &len);
 WpeRowHit h = { -7, -7 };
 char msg[300];

 rc = wpe_rowfind_row(fd_for("(a|b)*y", SW_REGEX | SW_CASE), row, len, KIND_BOTH, 0, len, 0, &h);
 wpe_rowfind_test_held(&data, &stack);
 checks++;
 if (rc != 1 || data != want_held || stack != (want_held && wpe_rowfind_test_jit()))
 {
  snprintf(msg, sizeof msg, "%s: %d bytes, rc %d, match data held %d, JIT stack held %d, want %d and %d", name,
           len, rc, data, stack, want_held, want_held && wpe_rowfind_test_jit());
  fail(msg);
 }
 free(row);
}

/** give_back_rows - Memory is given back after a long text and kept after a
 * short one, again and again. */
static void give_back_rows(void)
{
 held_after_row("a short row keeps the engine's memory", 4999, 1);
 held_after_row("a row of 100000 bytes gives it back", 49999, 0);
 held_after_row("the next short row makes it again", 4999, 1);
}

/** bound_rows - The bound: runaway texts are refused with a sentence in
 * seconds, honest ones are not, the count is the same on both matchers, and
 * a limit of the engine is a sentence and never "no hit". */
static void bound_rows(void)
{
 bound_table_rows();
 sentence_rows();
 if (wpe_rowfind_test_jit())
  limit_row("a JIT stack too small", 0, 0, 32UL * 1024);
 else
 {
  limit_row("a heap too small", 64, 0, 0);
  limit_row("a depth too small", 0, 20, 0);
 }
 give_back_rows();
#ifndef WPE_ROWFIND_TEST_ENGINE_MAX
 megabyte_rows();
#endif
 wpe_rowfind_release();
}

/** crash_body - Find of the texts that killed the editor on glibc: an
 * interval after a back-reference to an empty group.  Each answers an empty
 * hit at the start of the row. */
static void crash_body(void)
{
 static const char *texts[] = { "()\\1{1,2}+", "(\\b)\\1{1,2}+" };
 int t, so = -7, eo = -7, rc;

 for (t = 0; t < 2; t++)
 {
  rc = run(texts[t], SW_REGEX | SW_CASE, "ab", KIND_BOTH, 0, -1, 0, &so, &eo);
  checks++;
  if (rc != 1 || so != 0 || eo != 0)
   printf("FAIL [%s]: Find \"%s\" on \"ab\": rc %d %d..%d, want an empty hit at 0\n", pass_name, texts[t], rc,
          so, eo), fails++;
 }
}

/** crash_rows - The engine of the C library answered `()\1{1,2}+` with a fault
 * in regexec after eleven seconds; the editor must answer at once.  The row
 * has a guard of a minute, so on the old engine it ends in the fault. */
static void crash_rows(void)
{
 run_isolated_for("Find of ()\\1{1,2}+ answers", crash_body, ISOLATED_LONG_SECONDS);
}

/* ---- one digest in every locale ---- */

/* A table of rows whose answers must be the same on every system and in every
   locale, hashed.  It holds no character whose class changed between the
   oldest PCRE2 the build accepts and the newest (not U+FF21 in `xdigit`, not
   U+0301 in a word): the digest below is one constant. */
typedef struct {
 const char *text;
 unsigned sw;
 const char *row;
 unsigned kind;
 int from, to;
 unsigned how;
} DigestRow;

static const DigestRow digest_table[] = {
 { "[\xD0\xB0-\xD1\x8F]", SW_REGEX | SW_CASE, "\xD1\x8F", KIND_BOTH, 0, -1, 0 },
 { "[\xD0\xB0-\xD1\x8F]", SW_REGEX | SW_CASE, "\xD0\x91", KIND_BOTH, 0, -1, 0 },
 { "[\xD0\xB0-\xD1\x8F]", SW_REGEX, "\xD0\x91", KIND_BOTH, 0, -1, 0 },
 { "[a-z]", SW_REGEX | SW_CASE, "\xC3\xA1", KIND_BOTH, 0, -1, 0 },
 { "[^a-z]", SW_REGEX | SW_CASE, "\xC3\xA1", KIND_BOTH, 0, -1, 0 },
 { "[\xE4\xB8\x80-\xE9\xBE\xA5]", SW_REGEX | SW_CASE, "\xE4\xB8\xAD", KIND_BOTH, 0, -1, 0 },
 { "[\xEA\xB0\x80-\xED\x9E\xA3]+", SW_REGEX | SW_CASE, "x\xED\x95\x9C\xEA\xB8\x80y", KIND_BOTH, 0, -1, 0 },
 { "[ -~]+", SW_REGEX | SW_CASE, "\\ab\xC3\xA9", KIND_BOTH, 0, -1, 0 },
 { "\\d+", SW_REGEX | SW_CASE, "x42y", KIND_BOTH, 0, -1, 0 },
 { "\\d+", SW_REGEX | SW_CASE, "\xD9\xA3", KIND_BOTH, 0, -1, 0 },
 { "\\w+", SW_REGEX | SW_CASE, "caf\xC3\xA9 x", KIND_BOTH, 0, -1, 0 },
 { "\\s+", SW_REGEX | SW_CASE, "a \t b", KIND_BOTH, 0, -1, 0 },
 { "\\W", SW_REGEX | SW_CASE, "ab-c", KIND_BOTH, 0, -1, 0 },
 { "\\bfoo\\b", SW_REGEX | SW_CASE, "a foo b", KIND_BOTH, 0, -1, 0 },
 { "\\bfoo\\b", SW_REGEX | SW_CASE, "afoob", KIND_BOTH, 0, -1, 0 },
 { "\\Bb", SW_REGEX | SW_CASE, "abab", KIND_BOTH, 1, -1, 0 },
 { "\\<a", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0 },
 { "b\\>", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0 },
 { "(\\w+) \\1", SW_REGEX | SW_CASE, "say the the end", KIND_BOTH, 0, -1, 0 },
 { "(a)(b)\\2", SW_REGEX | SW_CASE, "xabb", KIND_BOTH, 0, -1, 0 },
 { "(a)|b\\1", SW_REGEX | SW_CASE, "ab", KIND_BOTH, 0, -1, 0 },
 { "\\x{41}", SW_REGEX, "a", KIND_BOTH, 0, -1, 0 },
 { "\\x{130}", SW_REGEX, "i", KIND_BOTH, 0, -1, 0 },
 { "\\t", SW_REGEX | SW_CASE, "a\tb", KIND_BOTH, 0, -1, 0 },
 { "[[=e=]]", SW_REGEX | SW_CASE, "\xC3\xA9", KIND_BOTH, 0, -1, 0 },
 { "[[=e=]]", SW_REGEX | SW_CASE, "e", KIND_BOTH, 0, -1, 0 },
 { "[[.a.]-c]", SW_REGEX | SW_CASE, "b", KIND_BOTH, 0, -1, 0 },
 { "[[:upper:]]+", SW_REGEX, "aBc", KIND_BOTH, 0, -1, 0 },
 { "[[:upper:]]", SW_REGEX | SW_CASE, "\xC7\x85", KIND_BOTH, 0, -1, 0 },
 { "[[:lower:]]", SW_REGEX, "\xC7\x85", KIND_BOTH, 0, -1, 0 },
 { "fo+|ba+r", SW_REGEX | SW_CASE, "xbaaar fooo", KIND_BOTH, 0, -1, 0 },
 { "fo+|ba+r", SW_REGEX | SW_CASE, "xbaaar fooo", KIND_BOTH, 0, -1, BWD },
 { "^$", SW_REGEX, "", KIND_BOTH, 0, 0, 0 },
 { "x*", SW_REGEX, "abc", KIND_BOTH, 1, -1, AFT },
 { "a$", SW_REGEX | SW_CASE, "aa", WPE_ROW_STARTS_LINE, 0, -1, 0 },
 { "\xC3\xA9", 0, "\xC3\x89", KIND_BOTH, 0, -1, 0 },
 { "I", 0, "\xC4\xB0", KIND_BOTH, 0, -1, 0 },
 { "\xE2\x84\xAA", 0, "k", KIND_BOTH, 0, -1, 0 },
 { "\xE9", SW_CASE, "x\xE9y", KIND_BOTH, 0, -1, 0 },
 { "[\xE9]", SW_REGEX | SW_CASE, "x\xE9y", KIND_BOTH, 0, -1, 0 },
 { ".", SW_REGEX, "\xC3\xA9\xFF", KIND_BOTH, 0, -1, 0 },
 { "a.b", SW_CASE, "axb a.b", KIND_BOTH, 0, -1, 0 },
 { "foo", SW_CASE | SW_WORD, "a_foo foo", KIND_BOTH, 0, -1, 0 },
 { "[", SW_REGEX | SW_CASE, "a", KIND_BOTH, 0, -1, 0 },
 { "(?i)a", SW_REGEX | SW_CASE, "A", KIND_BOTH, 0, -1, 0 }
};
#define DIGEST_ROWS ((int)(sizeof digest_table / sizeof digest_table[0]))
#define DIGEST_EXPECTED UINT64_C(0x07020588276C48D7)

/** digest_add - Fold one 32-bit number into the digest (FNV-1a over its bytes). */
static uint64_t digest_add(uint64_t digest, int number)
{
 int k;

 for (k = 0; k < 4; k++)
 {
  digest ^= (uint64_t)((unsigned)number >> (8 * k)) & 0xFFu;
  digest *= UINT64_C(1099511628211);
 }
 return(digest);
}

/** digest_of_table - The digest of every answer of the table in this locale. */
static uint64_t digest_of_table(void)
{
 uint64_t digest = UINT64_C(14695981039346656037);
 int k, rc, so, eo;

 for (k = 0; k < DIGEST_ROWS; k++)
 {
  const DigestRow *d = &digest_table[k];

  rc = run(d->text, d->sw, d->row, d->kind, d->from, d->to, d->how, &so, &eo);
  digest = digest_add(digest, rc);
  digest = digest_add(digest, rc == 1 ? so : 0);
  digest = digest_add(digest, rc == 1 ? eo : 0);
 }
 return(digest);
}

/** digest_passes - The table under C, C.UTF-8, en_US.iso885915, en_US.UTF-8,
 * tr_TR.UTF-8, ko_KR.UTF-8 and zh_CN.UTF-8: the digest of every answer is the
 * same in all of them and is the one written here, so a system or a locale
 * that reads a range or a class its own way is a failure.  A locale that is
 * not installed is said and skipped. */
static void digest_passes(void)
{
 static const char *locales[] = { "C", "C.UTF-8", "en_US.iso885915", "en_US.UTF-8", "tr_TR.UTF-8",
                                  "ko_KR.UTF-8", "zh_CN.UTF-8" };
 size_t k;
 uint64_t digest;
 char msg[300];

 for (k = 0; k < sizeof locales / sizeof locales[0]; k++)
 {
  pass_name = locales[k];
  if (setlocale(LC_ALL, locales[k]) == NULL)
  {
   printf("skip: locale %s is not installed (its digest is not run)\n", locales[k]);
   continue;
  }
  wpe_rowfind_release();
  digest = digest_of_table();
  printf("digest [%s]: 0x%016llX over %d rows\n", locales[k], (unsigned long long)digest, DIGEST_ROWS);
  checks++;
  if (digest != DIGEST_EXPECTED)
  {
   snprintf(msg, sizeof msg, "the digest under %s is 0x%016llX, want 0x%016llX", locales[k],
            (unsigned long long)digest, (unsigned long long)DIGEST_EXPECTED);
   fail(msg);
  }
  wpe_rowfind_release();
 }
}

/* ---- the passes ---- */

#define GUARDED_DIFFERENTIAL_ROWS 500

/** differential_guarded - The differential on rows with only the line break
 * readable behind them: a read at row[len + 1] by the owner, the engine or the
 * reference is a fault that stops the test. */
static void differential_guarded(int iterations)
{
 row_mode = ROW_GUARDED;
 differential(iterations, 0);
 row_mode = ROW_COPY;
}

static void one_pass(const char *locale, int with_perf, int iterations)
{
 pass_name = locale;
 if (setlocale(LC_ALL, locale) == NULL)
 {
  printf("skip: locale %s is not installed\n", locale);
  return;
 }
 wpe_rowfind_release();
 rng_state = 88172645463325252ULL;
 named_rows();
 row_mode = ROW_GUARDED;
 named_rows();
 row_mode = ROW_COPY;
 dialect_rows();
 engine_words_rows();
 no_byte_behind_rows();
 stray_byte_rows();
 row_mode = ROW_GUARDED;
 stray_byte_rows();
 row_mode = ROW_COPY;
 casefold_rows();
 row_mode = ROW_GUARDED;
 cf_changer_rows();
 row_mode = ROW_COPY;
 differential(iterations, 0);
 differential(iterations / 200 + 5, 1);
 progress_models(iterations / 4);
 differential_guarded(GUARDED_DIFFERENTIAL_ROWS);
 if (with_perf)
  perf_rows();
#ifdef WPE_ROWFIND_TEST_ENGINE_MAX
 engine_length_rows();
#endif
#ifdef WPE_ROWFIND_TEST_HUGE_ROWS
 if (with_perf && perf_wanted())   /* gigabytes of rows: not under a sanitizer or valgrind */
  huge_row_rows();
#endif
 wpe_rowfind_release();
}

/** check_engine_saw_only_utf8 - The engine is never handed a text that is no
 * UTF-8, and never answers where the owner's text has no column of the row.
 *
 * A Find on a Latin-1 file must give the same hits on every system, which is
 * only so if the owner makes every byte it hands the engine a character.  The
 * owner counts each complaint of the engine and each answer inside a
 * stand-in; one is a failure, whichever row it was.  The utfcheck build never
 * skips the engine's own check, so there it is proven for every call. */
static void check_engine_saw_only_utf8(void)
{
 checks++;
 if (wpe_rowfind_test_violations() != 0)
 {
  printf("FAIL: the engine complained of %d texts, or answered inside a stand-in\n",
         wpe_rowfind_test_violations());
  fails++;
 }
}

/**
 * same_text_rows - A pass over one long line that says the line is the last
 * call's gets the hits it gets without saying so, and reads the line once.
 * @sw: the options; with Case sensitive off the engine reads the capitals as
 * other bytes, without it the line as it is.
 */
static void same_text_rows(const char *what, unsigned sw)
{
 static unsigned char line[3000 * 8 + 1];
 int len = (int)sizeof line - 1, from = 0, plain_from = 0, i, rc, plain_rc, hits = 0;
 const FIND *fd = fd_for("Ab", sw);
 WpeRowHit hit, plain[64];
 unsigned long reads;

 for (i = 0; i < len; i++)
  line[i] = (unsigned char)"xxxxxxAb"[i % 8];
 line[len] = '\0';
 for (i = 0; i < 64; i++, plain_from = plain[i - 1].eo)
 {
  plain_rc = wpe_rowfind_row(fd, line, len, KIND_BOTH, plain_from, len, 0, &plain[i]);
  checks++;
  if (plain_rc != 1)
   printf("FAIL [%s]: no hit %d\n", what, i), fails++;
 }
 (void)wpe_rowfind_row(fd, line, len, KIND_BOTH, 0, len, 0, &hit);
 reads = wpe_rowfind_test_reads();
 for (i = 0; i < 64; i++, from = hit.eo)
 {
  rc = wpe_rowfind_row(fd, line, len, KIND_BOTH, from, len, WPE_ROWFIND_SAME_TEXT, &hit);
  hits += rc == 1 && hit.so == plain[i].so && hit.eo == plain[i].eo;
 }
 checks += 2;
 if (hits != 64)
  printf("FAIL [%s]: %d of 64 hits agree\n", what, hits), fails++;
 if (wpe_rowfind_test_reads() != reads)
  printf("FAIL [%s]: the line was read %lu times more\n", what, wpe_rowfind_test_reads() - reads), fails++;
}

/**
 * same_text_keeps_the_engine - Over a long line, a call that says the line is
 * the last call's keeps what the engine works in, for the next hit of the
 * pass; the first call that does not say so gives it back.
 */
static void same_text_keeps_the_engine(void)
{
 static unsigned char line[100000 + 1];
 int len = (int)sizeof line - 1, data, stack, i;
 const FIND *fd = fd_for("Ab", SW_CASE | SW_REGEX);
 WpeRowHit hit;

 for (i = 0; i < len; i++)
  line[i] = (unsigned char)"xxxxxxAb"[i % 8];
 line[len] = '\0';
 (void)wpe_rowfind_row(fd, line, len, KIND_BOTH, 0, len, 0, &hit);
 (void)wpe_rowfind_row(fd, line, len, KIND_BOTH, hit.eo, len, WPE_ROWFIND_SAME_TEXT, &hit);
 wpe_rowfind_test_held(&data, &stack);
 checks += 2;
 if (!data)
  printf("FAIL [same text keeps the engine]: the match data was freed between hits\n"), fails++;
 (void)wpe_rowfind_row(fd, line, len, KIND_BOTH, 0, len, 0, &hit);
 wpe_rowfind_test_held(&data, &stack);
 if (data || stack)
  printf("FAIL [same text keeps the engine]: held after the pass, %d %d\n", data, stack), fails++;
}

/** group_is - Check that group @n of the last hit is the bytes [@so, @eo) of the row; @so -1: there is no such group. */
static void group_is(const char *what, int n, int so, int eo)
{
 WpeRowHit g = {-1, -1};
 int have = wpe_rowfind_group(n, &g);

 checks++;
 if (have == (so >= 0) && (!have || (g.so == so && g.eo == eo)))
  return;
 printf("FAIL [groups, %s]: group %d is %d [%d, %d), want [%d, %d)\n", what, n, have, g.so, g.eo, so, eo);
 fails++;
}

/** group_find - Search @row for the expression @text, which must match, so its groups can be asked for. */
static void group_find(const char *text, unsigned sw, const char *row, unsigned how)
{
 int len = (int)strlen(row);
 WpeRowHit hit;

 checks++;
 if (row_search(fd_for(text, sw), (const unsigned char *)row, len, KIND_BOTH, 0, len, how, &hit) == 1)
  return;
 printf("FAIL [groups]: '%s' is not found in '%s'\n", text, row);
 fails++;
}

/**
 * group_rows - What Replace puts in for `$1` to `$9` is what the group took,
 * in the columns of the row the user sees: with the fold and the stand-ins
 * between, at a letter with its accent, searching back.
 */
static void group_rows(void)
{
 group_find("(b)(x)?(c)", FIND_REGULAR | SW_CASE, "abcd", 0);
 group_is("the hit", 0, 1, 3);
 group_is("first", 1, 1, 2);
 group_is("no part", 2, 1, 1);
 group_is("third", 3, 2, 3);
 group_is("one more than there are", 4, -1, -1);
 group_find("(a)(b)", FIND_REGULAR, "\xC8\xBA\xFF" "AB", 0);     /* U+023A folds to three bytes */
 group_is("folded, first", 1, 3, 4);
 group_is("folded, second", 2, 4, 5);
 group_find("(x)(.)", FIND_REGULAR | SW_CASE, "xe\xCC\x81z", 0);
 group_is("a letter with its accent", 2, 1, 4);
 group_find("([a-z])([0-9])", FIND_REGULAR | SW_CASE, "a1 b2 ", BWD);
 group_is("the last hit, first", 1, 3, 4);
 group_is("the last hit, second", 2, 4, 5);
 group_find("(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)", FIND_REGULAR | SW_CASE, "abcdefghij", 0);
 group_is("the ninth", 9, 8, 9);
 group_is("a tenth has no name", 10, -1, -1);
 group_find("a", SW_CASE, "ba", 0);
 group_is("a plain text", 1, -1, -1);
}

int main(void)
{
 const char *e = getenv("ROWFIND_ITERS");
 int iterations = (e != NULL && atoi(e) > 0) ? atoi(e) : 20000;

 run("a", SW_CASE, "a", KIND_BOTH, 0, -1, 0, NULL, NULL);
 printf("engine: PCRE2 %s, the search runs in the %s\n", engine_version(),
        engine_jit_name());
 one_pass("C", 0, iterations);
 one_pass("C.UTF-8", 1, iterations);
 one_pass("en_US.iso885915", 0, iterations);
 cf_collation_pass();
 digest_passes();
 pass_name = "bound";
 setlocale(LC_ALL, "C.UTF-8");
 bound_rows();
 crash_rows();
 same_text_rows("same text read as it is", SW_CASE);
 same_text_rows("same text read folded", 0);
 same_text_keeps_the_engine();
 group_rows();
 wpe_rowfind_release();
 check_engine_saw_only_utf8();
 printf("differential: %d rows not settled (PCRE2 gave up, or the bound stopped a slow text)\n",
        differential_skipped);
 printf("casefold: %d changer characters among %d candidates (the table says %d folds change the length)\n",
        cf_changers, cf_ready ? cf_count : 0, WPE_ROWFIND_FOLD_COUNT_LENGTH_CHANGING);
 printf("reference: %d rows carried a stand-in\n", ref_standin_rows);
 if (fails == 0)
  printf("test_rowfind: %d checks, all green\n", checks);
 else
  printf("test_rowfind: %d FAILED of %d checks\n", fails, checks);
 return(fails == 0 ? 0 : 1);
}
