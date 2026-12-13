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
 * Built several times from this file:
 *   test_rowfind         the engine runs on the whole row (REG_STARTEND);
 *   test_rowfind_copy    WPE_ROWFIND_NO_STARTEND: the engine runs on a copy
 *                        from the start of each call, which cannot see the
 *                        byte before it; the owner hands it that character
 *                        itself (the context expression), so no row may
 *                        differ from the reference;
 *   test_rowfind_nocontext  WPE_ROWFIND_MOCK_NOCONTEXT and
 *                        WPE_ROWFIND_NO_START_CONTEXT: a mock engine that
 *                        takes the start of a call for the beginning of the
 *                        string (macOS's does) under REG_STARTEND, with the
 *                        reference calling the real engine through the mock's
 *                        hook: again no row may differ;
 *   test_rowfind_reject  WPE_ROWFIND_NO_UTF8_CTYPE: no UTF-8 ctype to run the
 *                        engine under, so a process locale that is not UTF-8
 *                        leaves the engine reading bytes and the owner has
 *                        to reject a match that covers part of a character.
 *   test_rowfind_illseq  WPE_ROWFIND_MOCK_ILLSEQ: a mock engine that refuses
 *                        invalid UTF-8 as FreeBSD's does (REG_ILLSEQ) and
 *                        counts each refusal: the owner must hand the
 *                        engine none, so the run fails on a count above 0;
 *   test_rowfind_illseq_copy  the same on the copy path (no REG_STARTEND),
 *                        where the engine reads a copy the owner makes;
 *   test_rowfind_nolocale  the same mock, on the configuration of a system
 *                        with no uselocale (NetBSD, WPE_ROWFIND_NO_LOCALES);
 *   test_rowfind_badengine  WPE_ROWFIND_MOCK_BADENGINE and
 *                        WPE_ROWFIND_UNSAFE_BOUNDARY_GROUP: a mock engine
 *                        that crashes on a word-boundary escape beside an
 *                        alternation over a multibyte row (NetBSD 10's) and
 *                        answers outside the row, with the owner's refusal
 *                        forced on;
 *   test_rowfind_badengine_copy  the same on the copy path (no REG_STARTEND),
 *                        where the check of the engine's answer is separate;
 *   test_rowfind_boundary  WPE_ROWFIND_UNSAFE_BOUNDARY: the real engine, with
 *                        the refusal of every word-boundary escape forced on;
 *   test_rowfind_boundary_copy  the same on the copy path
 *                        (WPE_ROWFIND_NO_STARTEND with
 *                        WPE_ROWFIND_UNSAFE_BOUNDARY): no word-boundary
 *                        escape reaches the engine, as on a system whose
 *                        engine is measured unsafe.
 * Each runs its passes under the C locale, C.UTF-8 and en_US.iso885915 (a
 * pass whose locale is missing says so and is skipped).
 *
 * Rows that can kill or hang the engine run in a child (run_isolated), so a
 * crash is a FAIL that names the row (a search that never ends is the hang
 * guard's line, tests/test_watchdog.h); a row is also run on a row placed so
 * that the byte after it is on an unmapped page (the contract is one byte,
 * the line break), and the byte-behind-the-range read is reported as a note.
 *
 * The differential: for every character start p of a random row the engine
 * is run by hand with rm_so = p and the match taken only if it starts at p;
 * the filters (scope, whole characters, words, empty hits, the row's kind)
 * are applied in plain code below.  The owner, which walks and doubles a
 * window, must give the same first (forward) or last (backward) hit.  With
 * Case sensitive off the reference runs the engine case-sensitively over the
 * owner's own pattern (wpe_rowfind_engine_pattern, which has rows of its own)
 * and a row it folds itself with the table, keeping its own map of columns by
 * character; the rows of casefold_rows pin the answers by name, and the
 * brackets are checked by brute force against the answers with Case sensitive
 * on.  An answer of a bytes engine inside one folded character is no hit and
 * the reference goes on to the next start, as the owner does.
 *
 * ROWFIND_ITERS sets the random rows per pass (default 20000);
 * ROWFIND_NO_PERF=1 skips the speed bounds (a sanitizer build). */
/* The scenario tag goes here when the manifest rows are added, with the
   callers' pass. */
#include <ctype.h>
#include <langinfo.h>
#include <limits.h>
#include <locale.h>
#include <regex.h>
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
#include "../we_rowfind_fold.h"
#include "../we_utf8.h"
#include "test_watchdog.h"

#ifndef MAP_ANON
#define MAP_ANON MAP_ANONYMOUS
#endif

/* newlocale and uselocale are POSIX 2008 and not on every system: NetBSD has
   no uselocale.  The owner then runs the engine under the process locale and
   never under a UTF-8 ctype of its own, so the pass that needs the reference
   to do the same cannot exist: it is skipped by name below, and the build is
   the same as test_rowfind_reject.  The decision is the owner's, read from
   we_rowfind.h. */
#define TEST_HAS_LOCALES WPE_ROWFIND_HAS_LOCALES

/* The owner makes its own UTF-8 ctype only where the engine reads characters
   under it (WPE_HAS_REGEX_MULTIBYTE, measured by configure: OpenBSD has a
   C.UTF-8 locale and a single-byte engine), so the test reads that same fact
   and never infers it from a locale existing.

   Forcing WPE_HAS_REGEX_MULTIBYTE to 0 on glibc (a scratch config.h) gives
   the reject expectations only in the [C] and en_US.iso885915 passes.  Its
   [C.UTF-8] pass fails ("." rejects half a character), because glibc really
   reads characters there and the forced 0 is false on glibc.  Those failures are the red proof that the fact's gate on
   process_utf8() in engine_reads_chars is live; only OpenBSD, whose engine
   reads bytes under C.UTF-8 as well, runs that pass green. */
#if defined(WPE_ROWFIND_NO_UTF8_CTYPE) || !TEST_HAS_LOCALES || !WPE_HAS_REGEX_MULTIBYTE
#define OWNER_HAS_UTF8_CTYPE 0
#else
#define OWNER_HAS_UTF8_CTYPE 1
#endif

/* Whether a word-boundary escape reaches the engine in this build, so that
   the context path has rows to run: the engine understands the escapes
   (WPE_HAS_REGEX_GNU_ESCAPES, the spelling the rows use) and the owner does
   not refuse them (WPE_ROWFIND_BOUNDARY_SAFE). */
#define ESCAPE_REACHES_ENGINE (WPE_HAS_REGEX_GNU_ESCAPES && WPE_ROWFIND_BOUNDARY_SAFE && \
                               WPE_ROWFIND_BOUND_ESCAPES_OK)

#define SW_CASE   128
#define SW_WORD    64
#define SW_REGEX   32
#define BWD  WPE_ROWFIND_BACKWARD
#define AFT  WPE_ROWFIND_AFTER_HIT
#define KIND_BOTH (WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE)

static int fails, checks;
/* glibc judges \B after an atom that may match empty differently when a call
   starts before the place and when it starts there, on ASCII rows too
   (measured with a bare regexec: ".*\B" on " ..e" from 2 gives 3..3, from 3
   no match).  The engine disagrees with itself, so such a row cannot be a
   reference; engine_self_inconsistent finds those rows, which are counted
   and said, and every other row is compared. */
static int byte_engine_quirks;
/* Whether the engine the reference asks keeps the text before a start.  The
   C library's own does on glibc; macOS's does not (the reference then calls
   the same engine the owner has to work around), and the macsim build puts
   the mock under the reference too.  Where it does not, a row with a
   word-boundary escape that the owner and the reference answer differently
   cannot be settled by the reference, and the test must not write the
   owner's own wrapper a second time to settle it: such rows are counted as
   unverifiable and printed.  The named rows, which run everywhere, and the
   nocontext build, whose reference is glibc with context, are the oracle. */
#if defined(WPE_ROWFIND_MOCK_MACSIM) || !WPE_ROWFIND_ENGINE_START_CONTEXT
#define REF_ENGINE_HAS_CONTEXT 0
#else
#define REF_ENGINE_HAS_CONTEXT 1
#endif
static int unverifiable_rows;
/* Rows where owner and reference both said "refused" because the engine is
   measured unsafe for the text (wpe_rowfind_refuses): the log shows the path
   ran on a system that has it (NetBSD 10) and 0 on one that has not. */
static int differential_refused;
static const char *pass_name = "";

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

/* ---- the process's locale and what the engine will read ---- */

static int process_utf8(void)
{
 const char *cs = nl_langinfo(CODESET);

 return(cs != NULL && (strcasecmp(cs, "UTF-8") == 0 || strcasecmp(cs, "UTF8") == 0));
}

/* Does the engine read characters (the owner made a UTF-8 ctype, or the
   process already has one), or bytes?  An engine that reads bytes whatever
   the locale (OpenBSD) reads bytes under a UTF-8 process locale too, so the
   fact gates both terms. */
static int engine_reads_chars(void)
{
 return(WPE_HAS_REGEX_MULTIBYTE && (OWNER_HAS_UTF8_CTYPE || process_utf8()));
}

/* The reference's ctype: a locale_t where the system has newlocale and
   uselocale, and a plain 0 that is never entered where it has not. */
#if TEST_HAS_LOCALES
typedef locale_t ref_ctype_t;
#else
typedef int ref_ctype_t;
#endif
#define REF_NO_CTYPE ((ref_ctype_t)0)

#if TEST_HAS_LOCALES
/** ref_utf8_ctype - the UTF-8 ctype the reference runs the engine under when
 * the process locale is not UTF-8, so it reads characters as the owner does.
 * Returns REF_NO_CTYPE when the system has no such locale. */
static ref_ctype_t ref_utf8_ctype(void)
{
 static locale_t loc;
 static int made;

 if (!made)
 {
  made = 1;
  loc = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
  if (loc == (locale_t)0)
   loc = newlocale(LC_CTYPE_MASK, "en_US.UTF-8", (locale_t)0);
 }
 return(loc);
}

/** ref_ctype_enter - switch the calling thread to LOC and give back what it
 * ran under, for ref_ctype_leave.  A LOC of REF_NO_CTYPE changes nothing. */
static ref_ctype_t ref_ctype_enter(ref_ctype_t loc)
{
 if (loc == REF_NO_CTYPE)
  return(REF_NO_CTYPE);
 return(uselocale(loc));
}

/** ref_ctype_leave - undo ref_ctype_enter. */
static void ref_ctype_leave(ref_ctype_t loc, ref_ctype_t prev)
{
 if (loc != REF_NO_CTYPE)
  uselocale(prev);
}
#else
static ref_ctype_t ref_utf8_ctype(void)
{
 return(REF_NO_CTYPE);
}

static ref_ctype_t ref_ctype_enter(ref_ctype_t loc)
{
 return(loc);
}

static void ref_ctype_leave(ref_ctype_t loc, ref_ctype_t prev)
{
 (void)loc;
 (void)prev;
}
#endif

/* ---- the reference: the engine run by hand on every character start ---- */


static int ref_is_start(const unsigned char *row, int len, int p)
{
 return(e_utf8_glyph_floor(row, len, p) == p);
}

static int ref_word_byte(unsigned char c)
{
 return(isalnum(c) || c == '_' || c >= 0x80);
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
   row or the Find text), so a log shows the path ran: 0 on a system whose
   engine reads bytes (OpenBSD), more than 0 everywhere else. */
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
 ref_text_engine(in, len, t, engine_reads_chars(), fold);
}

/** ref_text_free - Free what ref_text_make made. */
static void ref_text_free(RefText *t)
{
 free(t->eng);
 free(t->to_engine);
 free(t->to_row);
}

/** ref_regcomp - Compile @pat as the owner compiles a search with option bits
 * @sw, under the ctype @loc.  The one place the reference compiles, so its
 * flags are the owner's. */
static int ref_regcomp(regex_t *re, const char *pat, unsigned sw, ref_ctype_t loc)
{
 ref_ctype_t prev;
 int rc;

 /* Every compile of the reference comes here, so the reference never hands
    the engine a text the owner refuses for its measured safety: the owner
    is asked, the rule is not restated. */
 if (wpe_rowfind_refuses(pat, sw))
  return(REG_BADPAT);
 prev = ref_ctype_enter(loc);
 rc = regcomp(re, pat, WPE_ROWFIND_CFLAGS(sw));
 ref_ctype_leave(loc, prev);
 return(rc);
}

/** ref_exec - One regexec of the reference from the engine column @epos of the
 * engine's text @t, with the whole text and the range to look in.
 * Return: 1 a match (in @m), 0 none.  An engine that refuses the text is no
 * match here: the owner never hands it one, and the mock counts it if it does. */
static int ref_exec(const regex_t *re, const RefText *t, int epos, int flags, regmatch_t *m)
{
 m->rm_so = epos;
 m->rm_eo = t->eng_len;
#ifdef WPE_ROWFIND_MOCK_NOCONTEXT
 /* the mock engine under the owner loses the text before the start; the
    reference is what the engine answers reading from the first column, so it
    asks the C library's own */
 return(mock_real_regexec(re, (const char *)t->eng, 1, m, flags | REG_STARTEND) == 0);
#else
 return(regexec(re, (const char *)t->eng, 1, m, flags | REG_STARTEND) == 0);
#endif
}

/** ref_pattern_of_owner - The pattern the owner compiled for @fd, in @pt, for
 * a search with Case sensitive off: its fold, brackets included, is the owner's
 * and has rows of its own (the pattern rows and the bracket brute force).
 * Return: 0 taken, REG_BADPAT when the owner refuses or cannot compile it. */
static int ref_pattern_of_owner(const FIND *fd, RefText *pt)
{
 const char *own = wpe_rowfind_engine_pattern(fd);
 size_t n;

 if (own == NULL)
  return(REG_BADPAT);
 n = strlen(own);
 ref_text_alloc(pt, (int)n);
 memcpy(pt->eng, own, n + 1);
 pt->eng_len = (int)n;
 return(0);
}

/** ref_compile_text - Compile the Find text @fd as the owner does: escaped
 * when it is a plain text, with its stand-ins where the engine reads
 * characters, under the ctype @loc.  With Case sensitive off the pattern is
 * the owner's own (ref_pattern_of_owner), compiled here case-sensitively.
 * @pt: receives the pattern's engine text, for the caller to free.
 * Return: regcomp's code. */
static int ref_compile_text(regex_t *re, const FIND *fd, ref_ctype_t loc, RefText *pt)
{
 char pat[2 * E_FIND_TEXT_MAX + 4];
 int rc;

 if (!(fd->sw & SW_CASE))
 {
  rc = ref_pattern_of_owner(fd, pt);
  if (rc != 0)
  {
   ref_text_alloc(pt, 0);
   return(rc);
  }
  return(ref_regcomp(re, (const char *)pt->eng, fd->sw, loc));
 }
 if (fd->sw & SW_REGEX)
  strcpy(pat, fd->search);
 else
  ref_escape(fd->search, pat);
 ref_text_make((const unsigned char *)pat, (int)strlen(pat), 0, pt);
 rc = ref_regcomp(re, (const char *)pt->eng, fd->sw, loc);
 return(rc);
}

/* 1 a hit, 0 none, -1 the text does not compile. */
static int ref_find(const FIND *fd, const unsigned char *row, int len, unsigned kind,
                    int from, int to, unsigned how, WpeRowHit *hit)
{
 regex_t re;
 RefText pt, rt;
 int rc, p, found = 0, f, t;
 ref_ctype_t loc = (OWNER_HAS_UTF8_CTYPE && !process_utf8()) ? ref_utf8_ctype() : REF_NO_CTYPE;
 ref_ctype_t prev;

 if (fd->search[0] == '\0')
  return(0);
 rc = ref_compile_text(&re, fd, loc, &pt);
 if (rc != 0)
 {
  ref_text_free(&pt);
  return(-1);
 }
 ref_text_make(row, len, !(fd->sw & SW_CASE), &rt);
 if (pt.count > 0 || rt.count > 0)
  ref_standin_rows++;
 prev = ref_ctype_enter(loc);
 if (from < 0)
  from = 0;
 if (to > len)
  to = len;
 f = from;
 while (f < len && !ref_is_start(row, len, f))
  f++;
 t = (to < 0) ? -1 : e_utf8_glyph_floor(row, len, to);
 for (p = f; p <= t; p++)
 {
  regmatch_t m;
  int flags = 0, so, eo;

  if (!ref_is_start(row, len, p))
   continue;
  if (p > 0 || !(kind & WPE_ROW_STARTS_LINE) || ((how & AFT) && !(how & BWD)))
   flags |= REG_NOTBOL;
  if (!(kind & WPE_ROW_ENDS_LINE))
   flags |= REG_NOTEOL;
  if (!ref_exec(&re, &rt, rt.to_engine[p], flags, &m))
   continue;
  so = rt.to_row[m.rm_so];
  eo = rt.to_row[m.rm_eo];
  if (so != p || eo < 0 || eo > t || !ref_is_start(row, len, eo))
   continue;
  if (so == eo)
  {
   if (so == 0 && !(kind & WPE_ROW_STARTS_LINE))
    continue;
   if ((how & AFT) && !(how & BWD) && so == f)
    continue;
   if ((how & AFT) && (how & BWD) && so == t)
    continue;
  }
  else if (fd->sw & SW_WORD)
  {
   if (so > 0 && ref_word_byte(row[so - 1]))
    continue;
   if (eo < len && ref_word_byte(row[eo]))
    continue;
  }
  hit->so = so;
  hit->eo = eo;
  found = 1;
  if (!(how & BWD))
   break;
 }
 regfree(&re);
 ref_text_free(&pt);
 ref_text_free(&rt);
 ref_ctype_leave(loc, prev);
 return(found);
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
   break for text (a sanitizer's regexec check also reads up to the NUL). */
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
   contract.  A sanitizer's regexec check also reads up to a NUL (the editor's
   rows are not NUL-terminated in the REG_STARTEND call), so its build keeps
   a NUL after the break, as row_copy does. */
#ifdef __SANITIZE_ADDRESS__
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

/** spawn_body - Run @body in a child and wait for it.
 * @name: what the child runs, for the hang guard's line.
 * @st: receives the wait status; the child's exit status is 1 when a check
 * failed in it (the body's own FAIL lines are printed there) or the guard
 * ended it, else 0.  A child that has not ended in ISOLATED_SECONDS is ended
 * by the one hang guard of the C tests, which prints "FAIL: @name did not
 * finish within 5 s".
 * Return: 0 the child ran and was waited for, -1 fork or waitpid failed. */
static int spawn_body(const char *name, void (*body)(void), int *st)
{
 int before = fails;
 pid_t pid;

 fflush(stdout);
 pid = fork();
 if (pid < 0)
  return(-1);
 if (pid == 0)
 {
  test_watchdog_arm(name, ISOLATED_SECONDS);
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
static int run_isolated(const char *name, void (*body)(void))
{
 int st;
 char msg[300];

 checks++;
 if (spawn_body(name, body, &st) != 0)
 {
  fail("fork or waitpid failed");
  return(-1);
 }
 if (WIFSIGNALED(st))
  snprintf(msg, sizeof msg, "%s: the engine or the owner died with signal %d", name, WTERMSIG(st));
 else if (WIFEXITED(st) && WEXITSTATUS(st) != 0)
  snprintf(msg, sizeof msg, "%s: a check failed in the child or it did not end in %d s (exit %d; its own line says which)",
           name, ISOLATED_SECONDS, WEXITSTATUS(st));
 else
  return(0);
 fail(msg);
 return(st != 0 ? st : -1);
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
 rc = wpe_rowfind_row(fd_for(text, sw), r.bytes, len, kind, from, to < 0 ? len : to, how, &h);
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

/* What the user reads when the engine does no back-reference and the text has
   one (user-visible, so the rows pin the words). */
#define TEST_BACKREF_SENTENCE "\\1 to \\9 beside | not supported by this system's regex: refused"

#define TEST_NOBOUND_SENTENCE "\\b and \\B are not supported by this system's regex: refused"
#define TEST_NOEDGE_SENTENCE "\\b needs a word character next to it, \\B is not supported: refused"

/** nobound_words - The sentence for a \b \B refusal code of the owner, NULL for any other code. */
static const char *nobound_words(int code)
{
 if (code == WPE_ROWFIND_REFUSES_NOBOUND)
  return(TEST_NOBOUND_SENTENCE);
 if (code == WPE_ROWFIND_REFUSES_NOEDGE)
  return(TEST_NOEDGE_SENTENCE);
 return(NULL);
}

/** expect_sentence_refused - A text the engine cannot take and a basic
 * expression cannot say: Find says @sentence and finds nothing, never a
 * silent "not found". Counts as one check. */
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

/** expect_backref_refused - A back-reference text refused here: its sentence. */
static void expect_backref_refused(const char *name, const char *text, unsigned sw,
                                   const char *row, int len, int rc)
{
 (void)sw;
 expect_sentence_refused(name, text, row, len, rc, TEST_BACKREF_SENTENCE);
}

/** expect_bytes - One named row over the @len bytes of @row; the same checks as expect.
 * A text the owner refuses for a back-reference is checked for the refusal. */
static void expect_bytes(const char *name, const char *text, unsigned sw, const char *row, int len,
                         unsigned kind, int from, int to, unsigned how, int want_rc,
                         int want_so, int want_eo)
{
 int so = -7, eo = -7, rc = run_bytes(text, sw, row, len, kind, from, to, how, &so, &eo);
 char msg[400];

 int refusal = wpe_rowfind_refuses(text, sw);

 if (refusal == WPE_ROWFIND_REFUSES_BACKREF)
 {
  expect_backref_refused(name, text, sw, row, len, rc);
  return;
 }
 if (nobound_words(refusal) != NULL)
 {
  expect_sentence_refused(name, text, row, len, rc, nobound_words(refusal));
  return;
 }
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

/** gnu_escape_rows - The rows that use \w and \b in a regular expression.
 * They run where configure measured that regcomp understands the escapes
 * (WPE_HAS_REGEX_GNU_ESCAPES): FreeBSD's engine refuses them and OpenBSD's
 * takes them as letters, and there Find does the same by design. */
static void gnu_escape_rows(void)
{
 if (!WPE_HAS_REGEX_GNU_ESCAPES)
 {
  skip_row("w ICASE", "\\w in the C library's regex (WPE_HAS_REGEX_GNU_ESCAPES)");
  skip_row("ba from 1", "\\b in the C library's regex (WPE_HAS_REGEX_GNU_ESCAPES)");
  skip_row("b boundary at to", "\\b in the C library's regex (WPE_HAS_REGEX_GNU_ESCAPES)");
  return;
 }
 /* case: a regular expression keeps its meaning with Case sensitive off */
 expect("w ICASE", "\\w+", SW_REGEX, "ab cd", KIND_BOTH, 0, -1, 0, 1, 0, 2);
 /* On an engine measured unsafe for any word-boundary escape the owner
    refuses these two texts (rc -1, the escape sentence); the engine is not asked. */
 if (!WPE_ROWFIND_BOUNDARY_SAFE)
 {
  expect("ba from 1", "\\ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, -1, 0, 0);
  expect("b boundary at to", "b\\b", SW_REGEX | SW_CASE, "abc", KIND_BOTH, 0, 2, 0, -1, 0, 0);
  return;
 }
 /* look-behind at the start of the call: the owner sees the byte before, on
    every build (the engine's own, or the context expression's) */
 expect("ba from 1", "\\ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 /* the block's end is a range, not the end of the text */
 expect("b boundary at to", "b\\b", SW_REGEX | SW_CASE, "abc", KIND_BOTH, 0, 2, 0, 0, 0, 0);
}

/* What Find says when it cannot give an engine the character before a start
   (user-visible, so the rows pin the words). */
#define TEST_NO_CONTEXT_SENTENCE "\\b \\B \\< \\> with a lone ) or \\9 not supported here: refused"

/** expect_no_context_refusal - A text Find refuses with the sentence of an
 * engine that has to be handed the character before a start.
 *
 * Only where the owner builds a context expression: an engine that keeps the
 * text before a start takes the text as it is. */
static void expect_no_context_refusal(const char *name, const char *text)
{
 const char *err;
 int rc = run(text, SW_REGEX | SW_CASE, "xa)b", KIND_BOTH, 0, -1, 0, NULL, NULL);
 char msg[300];

 checks++;
 err = wpe_rowfind_error();
 if (rc != -1 || err == NULL || strcmp(err, TEST_NO_CONTEXT_SENTENCE) != 0)
 {
  snprintf(msg, sizeof msg, "%s: Find \"%s\": rc %d, error \"%s\", want -1 and the context sentence",
           name, text, rc, err != NULL ? err : "(none)");
  fail(msg);
 }
}

/** context_refusal_rows - The texts that cannot be wrapped with the character
 * before a start are refused once, whole, and never answered wrongly.
 *
 * A `)` with no `(` (an ordinary character to glibc) would close the wrapping
 * group, and `a)|b` would turn into a top-level alternation; \9 cannot be
 * renumbered.  A user who types one gets the sentence, not a hit at the wrong
 * place. */
static void context_refusal_rows(void)
{
 if (WPE_ROWFIND_START_CONTEXT)
 {
  skip_row("a text the context expression cannot wrap", "an engine that loses the text before a start");
  return;
 }
 expect_no_context_refusal("lone ) after an escape", "\\ba)");
 if (WPE_ROWFIND_BOUNDARY_GROUP_SAFE)
  expect_no_context_refusal("lone ) before a bar", "\\ba)|b");
 else
  skip_row("lone ) before a bar", "an engine measured safe for an escape beside | (the bar is refused first)");
 expect_no_context_refusal("lone ) between groups", "x)(y)\\b");
 expect_no_context_refusal("back-reference 9", "\\b(a)(a)(a)(a)(a)(a)(a)(a)(a)\\9");
}

/** context_group_rows - The rows that need an escape beside an alternation. */
static void context_group_rows(void)
{
 if (!WPE_ROWFIND_BOUNDARY_GROUP_SAFE)
 {
  skip_row("an alternation beside an escape, from 1", "an engine measured safe for an escape beside |");
  return;
 }
 /* the alternative that is no escape matches at 1 on its own; the other is no
    word start there, and the text before the start says so */
 expect("x or ba from 1", "x|\\ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 expect("B or ba from 1", "\\Ba|\\bq", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
}

/** context_character_rows - What stands before the start decides a \b there:
 * a letter, a letter of two bytes, a stray byte, a NUL.
 *
 * The expected answers are written out here, not asked of the engine: the
 * differential proves the owner agrees with the engine, and these name what a
 * user sees. */
static void context_character_rows(void)
{
 static const char after_nul[] = { 'x', 0, 'a', 'b' };

 expect("ba from 1", "\\ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 expect("lt a from 1", "\\<a", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 0, 0, 0);
 expect("Ba from 1", "\\Ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
 expect("ba after a space", "\\ba", SW_REGEX | SW_CASE, " ab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
 expect("b gt, a control with nothing behind it", "b\\>", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, 1, 2, 3);
 expect_bytes("ba after a NUL", "\\ba", SW_REGEX | SW_CASE, after_nul, 4, KIND_BOTH, 2, -1, 0, 1, 2, 3);
 if (engine_reads_chars())
 {
  expect("ba after a letter of two bytes", "\\ba", SW_REGEX | SW_CASE, "\xC3\xA9" "ab", KIND_BOTH, 2, -1, 0, 0, 0, 0);
  expect("ba after a stray byte", "\\ba", SW_REGEX | SW_CASE, "\xE9" "ab", KIND_BOTH, 1, -1, 0, 1, 1, 2);
 }
 else
  skip_row("a \\b after a character of more than one byte", "an engine that reads UTF-8 characters here");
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

/** context_window_rows - A backward search starts a window at a column inside
 * the row, and a word letter just before it must still count.
 *
 * The row is longer than the first window, all letters: the only word start is
 * column 0.  A window that begins at 16 and takes its start for a word start
 * would give 16 (and the answer would change with the width of the window). */
#define TEST_LONG_WORD 40   /* more than twice the owner's first backward window (16 bytes) */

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

/** context_rows - The rows of the context path (we_rowfind.c, engine_match_with_context). */
static void context_rows(void)
{
 if (!ESCAPE_REACHES_ENGINE || !WPE_HAS_REGEX_WORD_ESCAPES)
 {
  skip_row("a word boundary at a start", "a word-boundary escape the engine is measured safe for "
           "(WPE_HAS_REGEX_WORD_ESCAPES, WPE_ROWFIND_BOUNDARY_SAFE)");
  return;
 }
 context_character_rows();
 context_progress_rows();
 context_window_rows();
 context_group_rows();
 context_refusal_rows();
}

/** group_count_rows - A back-reference to a group other than the first finds
 * its text, on the direct path and on the context path.
 *
 * glibc's regexec says "no match" for a back-reference \k when the call asks
 * for 2 <= nmatch <= k groups, so a Find like (a)(b)\2 must run with a group
 * count that is safe for every k the owner can build.  The context row has
 * the text's \2 renumbered to \3 by the wrapping group, and the engine's
 * group 1 is the hit: a call that asked for one group only would leave it
 * unwritten. */
static void group_count_rows(void)
{
 expect("(a)(b) back-reference 2, direct", "(a)(b)\\2", SW_REGEX | SW_CASE, "abb", KIND_BOTH,
        0, -1, 0, 1, 0, 3);
 expect("(a)(b) back-reference 2 after a start", "(a)(b)\\2", SW_REGEX | SW_CASE, "xabb", KIND_BOTH,
        1, -1, 0, 1, 1, 4);
 if (!ESCAPE_REACHES_ENGINE || !WPE_HAS_REGEX_WORD_ESCAPES)
 {
  skip_row("b (a)(b) back-reference 2", "a word-boundary escape the engine is measured safe for");
  return;
 }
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
 * no hit (0).  An engine that reads bytes is handed the row as it is, so no
 * row is too long for it and the hit stays (1). */
static int refused_row_rc(void)
{
 return(engine_reads_chars() ? 0 : 1);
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

static void named_rows(void)
{
 const char *e_acute = "\xC3\xA9", *E_acute = "\xC3\x89";
 int so, eo, rc, i;

 group_count_rows();
 stale_source_rows();
 stale_long_source_rows();
 gnu_escape_rows();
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
 if (engine_reads_chars())
 {
  expect(". is a character", ".", SW_REGEX, "\xC3\xA9" "a", KIND_BOTH, 0, -1, 0, 1, 0, 2);
  expect("e acute ICASE finds E acute", e_acute, 0, E_acute, KIND_BOTH, 0, -1, 0, 1, 0, 2);
  expect("e acute ICASE finds E acute, regular", e_acute, SW_REGEX, E_acute, KIND_BOTH, 0, -1, 0, 1, 0, 2);
 }
 else
 {
  expect(". rejects half a character", ".", SW_REGEX, "\xC3\xA9" "a", KIND_BOTH, 0, -1, 0, 1, 2, 3);
  /* the fold is the owner's, on a bytes engine as on any: the same hit */
  expect("e acute ICASE finds E acute, bytes engine", e_acute, 0, E_acute, KIND_BOTH, 0, -1, 0, 1, 0, 2);
 }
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
 expect("word: a later one, not the first only", "foo", SW_CASE | SW_WORD, "foo_x foo", KIND_BOTH,
        0, -1, 0, 1, 6, 9);
 expect("word: regular expression", "fo+", SW_CASE | SW_WORD | SW_REGEX, "xfoo fo", KIND_BOTH,
        0, -1, 0, 1, 5, 7);
 /* backward */
 expect("backward b", "b", SW_CASE, "abab", KIND_BOTH, 0, 4, BWD, 1, 3, 4);
 expect("backward b to 3", "b", SW_CASE, "abab", KIND_BOTH, 0, 3, BWD, 1, 1, 2);
 expect("backward none", "b", SW_CASE, "abab", KIND_BOTH, 0, 1, BWD, 0, 0, 0);
 expect("backward ab overlaps", "aba", SW_CASE, "ababa", KIND_BOTH, 0, 5, BWD, 1, 2, 5);
 expect("backward longest at the last start", "b+", SW_CASE | SW_REGEX, "abbb", KIND_BOTH, 0, 4, BWD, 1, 3, 4);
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

/* ---- the engine's safety: what the owner refuses, a crash in a child ---- */

/* What the user reads when the owner refuses a text (user-visible, so the
   rows pin the words). */
#define TEST_GROUP_SENTENCE "\\b \\B \\< \\> beside | can crash this system's regex: search refused"
#define TEST_ESCAPE_SENTENCE "\\b \\B \\< \\> can crash this system's regex: search refused"
#define GROUP WPE_ROWFIND_REFUSES_GROUP
#define ESCAPE WPE_ROWFIND_REFUSES_ESCAPE

/** refuses_row - One row of the refusal predicate, whatever this system's engine.
 * @group_safe, @boundary_safe: the two decisions the predicate is asked with. */
static void refuses_row(const char *name, const char *text, unsigned sw, int group_safe,
                        int boundary_safe, int want)
{
 int got = wpe_rowfind_refuses_when(text, sw, group_safe, boundary_safe);
 char msg[300];

 checks++;
 if (got != want)
 {
  snprintf(msg, sizeof msg, "refusal %s: \"%s\" sw %u (group_safe %d, boundary_safe %d): got %d, want %d",
           name, text, sw, group_safe, boundary_safe, got, want);
  fail(msg);
 }
}

/** backref_row - One row of the back-reference refusal predicate, whatever
 * this system's engine. */
static void backref_row(const char *name, const char *text, unsigned sw, int backref_safe, int want)
{
 int got = wpe_rowfind_refuses_backref_when(text, sw, backref_safe);
 char msg[300];

 checks++;
 if (got != want)
 {
  snprintf(msg, sizeof msg, "back-reference refusal %s: \"%s\" sw %u (backref_safe %d): got %d, want %d",
           name, text, sw, backref_safe, got, want);
  fail(msg);
 }
}

/** backref_predicate_rows - Which texts a system whose extended expressions
 * do no back-reference refuses: those a basic expression cannot say (a
 * back-reference beside `|`, a misplaced ^ or $), and nothing else.  Runs on
 * every system, so a Linux run pins what the BSDs do. */
static void backref_predicate_rows(void)
{
 const int BR = WPE_ROWFIND_REFUSES_BACKREF;

 backref_row("group then \\2", "(a)(b)\\2", SW_REGEX, 0, 0);
 backref_row("\\1 alone", "\\1", SW_REGEX | SW_CASE, 0, 0);
 backref_row("repeat then \\1", "x(ab)+\\1", SW_REGEX, 0, 0);
 backref_row("bar and \\1", "(a|b)\\1", SW_REGEX, 0, BR);
 backref_row("top bar and \\1", "(a)\\1|b", SW_REGEX | SW_CASE, 0, BR);
 backref_row("inner ^ and \\1", "(a)\\1^", SW_REGEX, 0, BR);
 backref_row("inner $ and \\1", "(a)$\\1", SW_REGEX, 0, BR);
 backref_row("engine does them", "(a|b)\\1", SW_REGEX, 1, 0);
 backref_row("plain text is escaped", "(a|b)\\1", 0, 0, 0);
 backref_row("whole words, plain", "(a|b)\\1", SW_WORD, 0, 0);
 backref_row("\\0 is no group", "(a|b)\\0", SW_REGEX, 0, 0);
 backref_row("bar without a back-reference", "(a|b)+c", SW_REGEX, 0, 0);
}

/** bre_row - One row of the translator: @ere says as @want, group for group. */
static void bre_row(const char *name, const char *ere, const char *want)
{
 char out[200];
 int rc = wpe_rowfind_ere_to_bre(ere, out, sizeof out);
 char msg[400];

 checks++;
 if (rc != 0 || strcmp(out, want) != 0)
 {
  snprintf(msg, sizeof msg, "ere to bre %s: \"%s\": rc %d, got \"%s\", want \"%s\"", name, ere, rc,
           rc == 0 ? out : "(none)", want);
  fail(msg);
 }
}

/** bre_refused_row - One text the translator must refuse, or a buffer it must find too small. */
static void bre_refused_row(const char *name, const char *ere, size_t cap, int want)
{
 char out[200];
 int rc = wpe_rowfind_ere_to_bre(ere, out, cap);
 char msg[300];

 checks++;
 if (rc != want)
 {
  snprintf(msg, sizeof msg, "ere to bre %s: \"%s\": got %d, want %d", name, ere, rc, want);
  fail(msg);
 }
}

/** bre_translator_rows - The translator from an extended expression to the
 * basic one, run directly on every system.  Group numbers never move. */
static void bre_translator_rows(void)
{
 bre_row("groups", "(a)(b)\\2", "\\(a\\)\\(b\\)\\2");
 bre_row("plus", "x(ab)+\\1", "x\\(ab\\)\\{1,\\}\\1");
 bre_row("question", "(a)?\\1", "\\(a\\)\\{0,1\\}\\1");
 bre_row("interval", "(a){2,3}\\1", "\\(a\\)\\{2,3\\}\\1");
 bre_row("open interval", "(a){2,}\\1", "\\(a\\)\\{2,\\}\\1");
 bre_row("brace that is no interval", "(a)\\1{x", "\\(a\\)\\1{x");
 bre_row("escaped parentheses are plain", "\\(a\\)\\1", "(a)\\1");
 bre_row("escaped plus, question, bar, braces", "(a)\\+\\?\\|\\{\\}", "\\(a\\)+?|{}");
 bre_row("other escapes stay", "(\\w+) \\1", "\\(\\w\\{1,\\}\\) \\1");
 bre_row("word edges stay", "\\<(a)\\1\\>", "\\<\\(a\\)\\1\\>");
 bre_row("bracket untouched", "([(+?|{]a)\\1", "\\([(+?|{]a\\)\\1");
 bre_row("bracket with class and close", "([]|[:alpha:]])\\1", "\\([]|[:alpha:]]\\)\\1");
 bre_row("anchors at the ends", "^(a)\\1$", "^\\(a\\)\\1$");
 bre_row("anchors in a group", "((^a)\\2$)", "\\(\\(^a\\)\\2$\\)");
 bre_row("escaped backslash then digit", "(a)\\\\1", "\\(a\\)\\\\1");
 bre_row("dot and star", "(a.*)\\1", "\\(a.*\\)\\1");
 bre_refused_row("bar", "(a|b)\\1", 200, WPE_ROWFIND_ERE_TO_BRE_REFUSED);
 bre_refused_row("caret in the middle", "(a)^\\1", 200, WPE_ROWFIND_ERE_TO_BRE_REFUSED);
 bre_refused_row("dollar in the middle", "(a)$\\1", 200, WPE_ROWFIND_ERE_TO_BRE_REFUSED);
 bre_refused_row("interval not closed", "(a){2\\1", 200, WPE_ROWFIND_ERE_TO_BRE_REFUSED);
 bre_refused_row("buffer too small", "(a)\\1", 5, -1);
}

/** class_row - One row of the class translator: @ere says as @want. */
static void class_row(const char *name, const char *ere, const char *want)
{
 char out[300];
 int rc = wpe_rowfind_ere_expand_classes(ere, out, sizeof out);
 char msg[500];

 checks++;
 if (rc != 0 || strcmp(out, want) != 0)
 {
  snprintf(msg, sizeof msg, "class escapes %s: \"%s\": rc %d, got \"%s\", want \"%s\"", name, ere, rc,
           rc == 0 ? out : "(none)", want);
  fail(msg);
 }
}

/** nobound_row - One row of the \b \B refusal predicate, whatever this system's engine. */
static void nobound_row(const char *name, const char *text, unsigned sw, int bound_ok, int edges_ok,
                        int want)
{
 int got = wpe_rowfind_refuses_nobound_when(text, sw, bound_ok, edges_ok);
 char msg[300];

 checks++;
 if (got != want)
 {
  snprintf(msg, sizeof msg, "b B refusal %s: \"%s\" sw %u (bound_ok %d): got %d, want %d", name,
           text, sw, bound_ok, got, want);
  fail(msg);
 }
}

/** class_escape_rows - \w \W \s \S said as POSIX brackets, and \b \B refused
 * where the engine has neither, run directly on every system. */
static void class_escape_rows(void)
{
 const int NB = WPE_ROWFIND_REFUSES_NOBOUND;
 char tiny[4];

 class_row("w", "\\w+x", "[[:alnum:]_]+x");
 class_row("W", "\\Wx", "[^[:alnum:]_]x");
 class_row("s", "a\\s*b", "a[[:space:]]*b");
 class_row("S", "\\S\\S", "[^[:space:]][^[:space:]]");
 class_row("all four with a group", "(\\w\\W\\s\\S)\\1", "([[:alnum:]_][^[:alnum:]_][[:space:]][^[:space:]])\\1");
 class_row("bracket untouched", "[\\w]+", "[\\w]+");
 class_row("escaped backslash then w", "a\\\\w", "a\\\\w");
 class_row("other escapes stay", "\\bx\\<y\\>\\.\\1", "\\bx\\<y\\>\\.\\1");
 class_row("nothing to say", "abc", "abc");
 checks++;
 if (wpe_rowfind_ere_expand_classes("\\W\\W", tiny, sizeof tiny) != -1)
  fail("class escapes: a buffer that is too small was not reported");
 const int NE = WPE_ROWFIND_REFUSES_NOEDGE;

 nobound_row("b, no word edge", "\\bx", SW_REGEX, 0, 0, NB);
 nobound_row("B in a group, no word edge", "(a\\Bb)", SW_REGEX | SW_CASE, 0, 0, NB);
 nobound_row("b before a word character", "\\bx", SW_REGEX, 0, 1, 0);
 nobound_row("b after a word character", "x\\b", SW_REGEX, 0, 1, 0);
 nobound_row("b at a group edge", "\\b(x)", SW_REGEX, 0, 1, NE);
 nobound_row("b between non-word pieces", " \\b ", SW_REGEX, 0, 1, NE);
 nobound_row("B between two letters", "a\\Bb", SW_REGEX, 0, 1, 0);
 nobound_row("B at a word edge", "\\Bx", SW_REGEX, 0, 1, NE);
 nobound_row("engine has them", "\\b(", SW_REGEX, 1, 0, 0);
 nobound_row("plain text is escaped", "\\b(", 0, 0, 0, 0);
 nobound_row("word edges are not b", "\\<x\\>", SW_REGEX, 0, 0, 0);
 nobound_row("b in a bracket", "[\\b]", SW_REGEX, 0, 0, 0);
 nobound_row("escaped backslash then b", "a\\\\b", SW_REGEX, 0, 0, 0);
}

/** edges_row - One row of the \b to word edge translator: @ere says as @want. */
static void edges_row(const char *name, const char *ere, const char *want)
{
 char out[200];
 int rc = wpe_rowfind_ere_b_to_edges(ere, out, sizeof out);
 char msg[400];

 checks++;
 if (rc != 0 || strcmp(out, want) != 0)
 {
  snprintf(msg, sizeof msg, "b to edges %s: \"%s\": rc %d, got \"%s\", want \"%s\"", name, ere, rc,
           rc == 0 ? out : "(none)", want);
  fail(msg);
 }
}

/** edges_refused_row - One text the \b translator must refuse. */
static void edges_refused_row(const char *name, const char *ere)
{
 char out[200];
 int rc = wpe_rowfind_ere_b_to_edges(ere, out, sizeof out);
 char msg[300];

 checks++;
 if (rc != WPE_ROWFIND_ERE_TO_BRE_REFUSED)
 {
  snprintf(msg, sizeof msg, "b to edges %s: \"%s\": got %d, want a refusal", name, ere, rc);
  fail(msg);
 }
}

/** edges_translator_rows - \b said as \< or \> by the piece beside it, and
 * what is refused, run directly on every system. */
static void edges_translator_rows(void)
{
 edges_row("word on both edges", "\\bword\\b", "\\<word\\>");
 edges_row("word run", "\\b\\w+\\b", "\\<\\w+\\>");
 edges_row("at the end", "x\\b", "x\\>");
 edges_row("at the start", "\\bx", "\\<x");
 edges_row("digit and underscore", "\\b_9", "\\<_9");
 edges_row("word bracket", "\\b[[:alnum:]_]+\\b", "\\<[[:alnum:]_]+\\>");
 edges_row("letter range", "\\b[a-z]\\b", "\\<[a-z]\\>");
 edges_row("folded letter", "\\b[aA][bB]\\b", "\\<[aA][bB]\\>");
 edges_row("quantifier that needs one", "\\bx+\\b", "\\<x+\\>");
 edges_row("after a group, before a letter", "(a)\\bx", "(a)\\<x");
 edges_row("escaped dot then a letter", "\\.\\bx", "\\.\\<x");
 edges_row("B between two letters is dropped", "a\\Bb", "ab");
 edges_row("B between two spaces is dropped", " \\B ", "  ");
 edges_row("no \\b at all", "(a)\\1", "(a)\\1");
 edges_row("escaped backslash then b", "a\\\\b", "a\\\\b");
 edges_refused_row("group edge", "\\b(");
 edges_refused_row("dot", "\\b.");
 edges_refused_row("two non-word pieces", " \\b ");
 edges_refused_row("optional word piece", "\\bx*");
 edges_refused_row("optional piece before", "x*\\b");
 edges_refused_row("question piece", "\\bx?y");
 edges_refused_row("interval before", "x{2}\\b");
 edges_refused_row("a letter beyond ASCII", "\\b\xC3\xA9");
 edges_refused_row("alternation", "a|\\b");
 edges_refused_row("B at an edge", "\\Bx");
 edges_refused_row("B between a letter and a space", "a\\B ");
 edges_refused_row("back-reference beside", "(a)\\b\\1");
 edges_refused_row("negated bracket that is no complement", "\\b[^a]");
}

/** class_system_rows - What Find does here with the class escapes: it finds
 * the text on every system, as a POSIX bracket where the engine lacks them. */
static void class_system_rows(void)
{
 expect("non-word then x", "\\Wx", SW_REGEX | SW_CASE, "ab x", KIND_BOTH, 0, -1, 0, 1, 2, 4);
 expect("word run", "\\w+", SW_REGEX | SW_CASE, "  ab_9 ", KIND_BOTH, 0, -1, 0, 1, 2, 6);
 expect("space then non-space", "\\s\\S", SW_REGEX | SW_CASE, "a  b", KIND_BOTH, 0, -1, 0, 1, 2, 4);
 expect("no word character", "^\\W+$", SW_REGEX | SW_CASE, "a ", KIND_BOTH, 0, -1, 0, 0, 0, 0);
 expect("doubled word", "(\\w+) \\1", SW_REGEX | SW_CASE, "say the the end", KIND_BOTH,
        0, -1, 0, 1, 4, 11);
 if (WPE_ROWFIND_BOUNDARY_SAFE || !WPE_ROWFIND_BOUND_ESCAPES_OK)
 {
  /* where the engine has no \b, the owner says it as a word edge when those
     are safe, and refuses with a sentence when they are not */
  expect("word boundary", "\\bx", SW_REGEX | SW_CASE, " x", KIND_BOTH, 0, -1, 0, 1, 1, 2);
  expect("word on both edges", "\\bfoo\\b", SW_REGEX | SW_CASE, "a foo b", KIND_BOTH, 0, -1, 0, 1, 2, 5);
  expect("word inside a word", "\\bfoo\\b", SW_REGEX | SW_CASE, "afoob", KIND_BOTH, 0, -1, 0, 0, 0, 0);
  expect("word run on both edges", "\\b\\w+\\b", SW_REGEX | SW_CASE, "  ab9 ", KIND_BOTH, 0, -1, 0, 1, 2, 5);
  expect("end of word", "x\\b", SW_REGEX | SW_CASE, "xa x b", KIND_BOTH, 0, -1, 0, 1, 3, 4);
 }
 else
  skip_row("word boundary", "a word-boundary escape the engine is measured safe for");
#if !WPE_ROWFIND_BOUND_ESCAPES_OK
 /* stated here, not asked of the owner: the system with neither \b nor \B */
 expect_sentence_refused("b at a group edge refused", "\\b(x)", " x", 2,
                         run("\\b(x)", SW_REGEX | SW_CASE, " x", KIND_BOTH, 0, -1, 0, NULL, NULL),
                         WPE_ROWFIND_BOUNDARY_SAFE ? TEST_NOEDGE_SENTENCE : TEST_NOBOUND_SENTENCE);
#endif
}

/** backref_system_rows - What Find does here with a back-reference: it finds
 * the text on every system (an extended expression where the engine does
 * them, the basic one where it does not), and refuses what a basic
 * expression cannot say, with the sentence. */
static void backref_system_rows(void)
{
 expect("back-reference \\1 on a doubled letter", "(a)\\1", SW_REGEX | SW_CASE, "xaab", KIND_BOTH,
        0, -1, 0, 1, 1, 3);
 expect("back-reference \\1 on no double", "(a)\\1", SW_REGEX | SW_CASE, "xab", KIND_BOTH,
        0, -1, 0, 0, 0, 0);
 expect("back-reference after a start", "(a)(b)\\2", SW_REGEX | SW_CASE, "abxabb", KIND_BOTH,
        1, -1, 0, 1, 3, 6);
 expect("repeated group then \\1", "x(ab)+\\1", SW_REGEX | SW_CASE, "yxababab", KIND_BOTH,
        0, -1, 0, 1, 1, 8);
 /* stated here, not asked of the owner: a bar beside a back-reference is
    refused wherever the engine does no back-reference in an extended
    expression */
#if !WPE_ROWFIND_BACKREF_SAFE
 expect_backref_refused("bar beside a back-reference", "(a|b)\\1", SW_REGEX | SW_CASE, "aa", 2,
                        run("(a|b)\\1", SW_REGEX | SW_CASE, "aa", KIND_BOTH, 0, -1, 0, NULL, NULL));
#endif
}

/** refusal_predicate_rows - The edges of "an escape beside |": each is a text
 * the user could type, and what Find does with it when the engine is unsafe. */
static void refusal_predicate_rows(void)
{
 /* the class: an escape and an alternation outside a bracket (group unsafe) */
 refuses_row("B group", "\\B(a|b)[ab]", SW_REGEX, 0, 1, GROUP);
 refuses_row("b group", "\\b(a|b)[ab]", SW_REGEX, 0, 1, GROUP);
 refuses_row("group B", "(a|b)\\B", SW_REGEX, 0, 1, GROUP);
 refuses_row("top alternation", "\\Ba|\\Bb", SW_REGEX, 0, 1, GROUP);
 refuses_row("lt group gt", "\\<(a|b)\\>", SW_REGEX, 0, 1, GROUP);
 refuses_row("escape then a bare bar", "\\b|", SW_REGEX, 0, 1, GROUP);
 refuses_row("bar then gt", "a|\\>", SW_REGEX, 0, 1, GROUP);
 refuses_row("case sensitive", "\\b(a|b)", SW_REGEX | SW_CASE, 0, 1, GROUP);
 /* the bracket spellings of the word edges are the same operators */
 refuses_row("word start bracket, group", "[[:<:]](a|b)", SW_REGEX, 0, 1, GROUP);
 refuses_row("word end bracket, group", "(a|b)[[:>:]]", SW_REGEX, 0, 1, GROUP);
 refuses_row("word start bracket alone", "[[:<:]]b", SW_REGEX, 0, 1, 0);
 refuses_row("word start bracket, any escape", "[[:<:]]b", SW_REGEX, 0, 0, ESCAPE);
 refuses_row("word end bracket, any escape", "[[:>:]].", SW_REGEX, 0, 0, ESCAPE);
 refuses_row("word end bracket, safe", "[[:>:]].", SW_REGEX, 1, 1, 0);
 /* not the class */
 refuses_row("group without a bar", "\\B(b)b", SW_REGEX, 0, 1, 0);
 refuses_row("a bar only", "(a|b)[ab]", SW_REGEX, 0, 1, 0);
 refuses_row("bar in a bracket", "[|]\\b", SW_REGEX, 0, 1, 0);
 refuses_row("escaped backslash then b", "\\\\b|x", SW_REGEX, 0, 1, 0);
 refuses_row("escaped bar", "\\|\\b", SW_REGEX, 0, 1, 0);
 refuses_row("plain text is escaped", "\\b|", 0, 0, 0, 0);
 refuses_row("plain text, word", "\\b|", SW_WORD, 0, 0, 0);
 /* brackets: a backslash inside is a plain character, a leading ] is a member */
 refuses_row("backslash closes nothing", "[\\]|\\b", SW_REGEX, 0, 1, GROUP);
 refuses_row("escape inside brackets", "[\\b]|x", SW_REGEX, 0, 1, 0);
 refuses_row("leading ] is a member", "[]|]\\b", SW_REGEX, 0, 1, 0);
 refuses_row("negated leading ]", "[^]|]\\b|x", SW_REGEX, 0, 1, GROUP);
 refuses_row("character class", "[[:alpha:]|]\\b", SW_REGEX, 0, 1, 0);
 refuses_row("equivalence class", "[[=a=]|]\\b", SW_REGEX, 0, 1, 0);
 refuses_row("collating symbol", "[[.-.]|]\\b", SW_REGEX, 0, 1, 0);
 refuses_row("backslash before the end", "a|\\", SW_REGEX, 0, 1, 0);
 refuses_row("unclosed bracket", "\\b[|", SW_REGEX, 0, 1, 0);
 /* any escape, when a control of the probe failed (boundary unsafe) */
 refuses_row("escape alone", "\\bfoo", SW_REGEX, 0, 0, ESCAPE);
 refuses_row("escape alone, B", "x\\B", SW_REGEX, 0, 0, ESCAPE);
 refuses_row("no escape", "foo|bar", SW_REGEX, 0, 0, 0);
 refuses_row("escape in a bracket", "[\\b]", SW_REGEX, 0, 0, 0);
 refuses_row("escaped backslash", "\\\\b", SW_REGEX, 0, 0, 0);
 refuses_row("escape alone, plain text", "\\bfoo", 0, 0, 0, 0);
 /* the engine is safe: nothing is refused */
 refuses_row("safe, class", "\\B(a|b)[ab]", SW_REGEX, 1, 1, 0);
 refuses_row("safe, escape", "\\b", SW_REGEX, 1, 1, 0);
}

/* The call that killed the editor on NetBSD 10 (the 9-byte row, Case
   sensitive off, backward after a hit): a \B before an alternation over a row
   that holds a multibyte character.  Its engine faults in mbrtowc. */
static const unsigned char nb_row[] = { 0x09, 0x20, 0xC3, 0x83, 0x62, 0x62, 0x20, 0x62, 0x61 };
#define NB_ROW_LEN 9

/** nb_expect - Check one call of the NetBSD row against what this build owes.
 * @sw: Find's option bits. */
static void nb_expect(unsigned sw)
{
 WpeRowHit h = { -7, -7 };
 TestRow r;
 const char *err;
 int rc;

 row_make(&r, nb_row, NB_ROW_LEN);
 rc = wpe_rowfind_row(fd_for("\\B(a|b)[ab]", sw), r.bytes, NB_ROW_LEN, WPE_ROW_STARTS_LINE, 1, 3,
                      BWD | AFT, &h);
 row_drop(&r);
 err = wpe_rowfind_error();
 checks++;
#if WPE_ROWFIND_BOUNDARY_GROUP_SAFE
 if (!WPE_ROWFIND_BOUND_ESCAPES_OK)
 {
  /* the engine has no \B at all: Find says so, whatever the bytes */
  if (rc != -1 || err == NULL || strcmp(err, TEST_NOEDGE_SENTENCE) != 0)
   fail("nb_row: the engine has no \\B, and Find did not refuse \\B(a|b)[ab] with its sentence");
 }
 else if (rc != 0)
  fail("nb_row: the engine is measured safe, and the row \\B(a|b)[ab] over the NetBSD bytes gave a hit");
#else
 if (rc != -1)
  fail("nb_row: the owner did not refuse \\B(a|b)[ab]");
 else if (err == NULL)
  fail("nb_row: the refusal says nothing");
 else if (strcmp(err, !WPE_ROWFIND_BOUND_ESCAPES_OK ? nobound_words(wpe_rowfind_refuses_nobound_when(
                        "\\B(a|b)[ab]", SW_REGEX, WPE_ROWFIND_BOUND_ESCAPES_OK, WPE_ROWFIND_BOUNDARY_SAFE)) :
                 WPE_ROWFIND_BOUNDARY_SAFE ? TEST_GROUP_SENTENCE : TEST_ESCAPE_SENTENCE) != 0)
  fail("nb_row: the refusal's words are not the sentence Find shows");
#endif
}

/** body_nb_row - The NetBSD row, Case sensitive off and on, in the child. */
static void body_nb_row(void)
{
 nb_expect(SW_REGEX);
 nb_expect(SW_REGEX | SW_CASE);
}

/** expect_refused - A text Find must refuse here, with the sentence for this build. */
static void expect_refused(const char *name, const char *text)
{
 const char *err, *want;
 int rc = run(text, SW_REGEX, "ab", KIND_BOTH, 0, -1, 0, NULL, NULL);
 char msg[300];

 if (nobound_words(wpe_rowfind_refuses_nobound_when(text, SW_REGEX, WPE_ROWFIND_BOUND_ESCAPES_OK,
                                                     WPE_ROWFIND_BOUNDARY_SAFE)) != NULL)
  want = nobound_words(wpe_rowfind_refuses_nobound_when(text, SW_REGEX, WPE_ROWFIND_BOUND_ESCAPES_OK,
                                                         WPE_ROWFIND_BOUNDARY_SAFE));
 else if (WPE_ROWFIND_BOUNDARY_SAFE)
  want = TEST_GROUP_SENTENCE;
 else
  want = TEST_ESCAPE_SENTENCE;
 err = wpe_rowfind_error();
 checks++;
 if (rc != -1 || err == NULL || strcmp(err, want) != 0)
 {
  snprintf(msg, sizeof msg, "refused %s: Find \"%s\": rc %d, error \"%s\"", name, text, rc,
           err != NULL ? err : "(none)");
  fail(msg);
 }
}

/** safe_boundary_rows - The engine is measured safe for an escape beside |:
 * the call that killed NetBSD runs on the real engine, and its forward twin hits. */
static void safe_boundary_rows(void)
{
 if (!engine_reads_chars())
 {
  skip_row("forward B group over a multibyte row", "an engine that reads characters here");
  return;
 }
 expect("forward B group over a multibyte row", "\\B(a|b)b", SW_REGEX | SW_CASE, "\x20\xC3\x83" "bb",
        KIND_BOTH, 0, -1, 0, 1, 3, 5);
}

/** boundary_rows - The engine's safety rows of this build.
 *
 * Where configure measured the engine safe for an escape beside |, the
 * NetBSD call runs on the engine and the owner finds nothing there; where it
 * measured it unsafe (NetBSD 10, or the build that forces it) the owner
 * refuses the text with the sentence and never calls the engine, whatever
 * the row.  The call runs in a child, so a crash is a FAIL by name. */
static void boundary_rows(void)
{
 run_isolated("nb_row (the call that killed the editor on NetBSD 10)", body_nb_row);
 refusal_predicate_rows();
 backref_predicate_rows();
 bre_translator_rows();
 class_escape_rows();
 edges_translator_rows();
 class_system_rows();
 backref_system_rows();
#if WPE_ROWFIND_BOUNDARY_GROUP_SAFE
 safe_boundary_rows();
 skip_row("refusal of an escape beside |", "an engine measured unsafe (WPE_HAS_REGEX_SAFE_BOUNDARY_GROUP is 0, or test_rowfind_badengine)");
#else
 skip_row("forward twin on the engine", "an engine measured safe for an escape beside |");
 expect_refused("B group", "\\B(a|b)[ab]");
 expect_refused("B group, no bracket", "\\B(a|b)b");
 expect_refused("b group", "\\b(a|b)[ab]");
 expect_refused("group B", "(a|b)\\B");
 expect_refused("top alternation", "\\Ba|\\Bb");
 expect_refused("lt group gt", "\\<(a|b)\\>");
 expect_refused("bar then gt", "a|\\>");
#if WPE_ROWFIND_BOUNDARY_SAFE
 /* not refused: no bar, a bar in a bracket, an escaped backslash */
 checks++;
 if (run("\\B(b)b", SW_REGEX, "ab", KIND_BOTH, 0, -1, 0, NULL, NULL) == -1)
  fail("refused \\B(b)b: it has no alternation");
 checks++;
 if (run("[|]\\b", SW_REGEX, "ab", KIND_BOTH, 0, -1, 0, NULL, NULL) == -1)
  fail("refused [|]\\b: the bar is in a bracket");
 checks++;
 if (run("\\\\b|x", SW_REGEX, "ab", KIND_BOTH, 0, -1, 0, NULL, NULL) == -1)
  fail("refused \\\\b|x: the backslash is escaped");
#else
 /* a failed control: any word-boundary escape is refused, with no bar needed */
 expect_refused("escape alone", "\\bfoo");
 expect_refused("gt then dot", "\\>.");
 expect_refused("lt then b", "\\<b");
 expect_refused("word start bracket", "[[:<:]]b");
 expect_refused("word end bracket", "[[:>:]].");
 checks++;
 if (run("[|]x", SW_REGEX, "ab", KIND_BOTH, 0, -1, 0, NULL, NULL) == -1)
  fail("refused [|]x: it has no word-boundary escape");
#endif
#endif
}

/** diag_body_word - \b at the end of a row that has no byte behind it. */
static void diag_body_word(void)
{
 WpeRowHit h = { -7, -7 };
 TestRow r;

 row_make(&r, "ab", 2);
 wpe_rowfind_row(fd_for("b\\b", SW_REGEX | SW_CASE), r.bytes, 2, KIND_BOTH, 0, 2, 0, &h);
 _exit(0);
}

/** diag_body_group - \B before a group over the NetBSD bytes, no byte behind the row. */
static void diag_body_group(void)
{
 WpeRowHit h = { -7, -7 };
 TestRow r;

 row_make(&r, "\x20\xC3\x83" "bb", 5);
 wpe_rowfind_row(fd_for("\\B(a|b)[ab]", SW_REGEX | SW_CASE), r.bytes, 5, KIND_BOTH, 0, 5, 0, &h);
 _exit(0);
}

/** diag_one - Run a body on a row with no byte behind it; 1 when it died. */
static int diag_one(void (*body)(void))
{
 int st;

 row_mode = ROW_NO_BREAK;
 if (spawn_body("the byte behind the range", body, &st) != 0)
  st = 0;
 row_mode = ROW_COPY;
 return(WIFSIGNALED(st));
}

/** diagnostic_reads_behind - The byte behind the range, as a note.
 *
 * The C library's engine may read row[rm_eo] although REG_STARTEND gives it
 * the range [rm_so, rm_eo) (NetBSD 10 does).  A row placed so that the byte
 * after it is unmapped shows it: when the child dies the note says so, and on
 * a system whose engine reads nothing there the line stays silent.  This is a
 * report, not a FAIL: the contract (we_rowfind.h) is that the byte exists. */
static void diagnostic_reads_behind(void)
{
 int died = 0;

#ifdef __SANITIZE_ADDRESS__
 skip_row("the byte behind the range", "a build without a sanitizer (its regexec check reads to a NUL)");
 return;
#endif
 if (WPE_HAS_REGEX_GNU_ESCAPES)
  died |= diag_one(diag_body_word);
 if (WPE_HAS_REGEX_GNU_ESCAPES && !wpe_rowfind_refuses("\\B(a|b)[ab]", SW_REGEX))
  died |= diag_one(diag_body_group);
 row_mode = ROW_COPY;
 if (died)
  printf("note [%s]: the engine reads the byte behind the range (rm_eo); the row's line break must stand there\n",
         pass_name);
}

#ifdef WPE_ROWFIND_MOCK_NOCONTEXT
/* ---- an engine that reports the hit's group wrongly ---- */

/** lie_row - Find `\Ba` from 1 of "xab" while the mock misreports group 1.
 * @lie: a MOCK_LIE_* mode; @name: what the engine got wrong.
 *
 * The true answer is the hit 1..2 (the control row, with no lie).  An engine
 * that reports its group out of shape gives no hit, never a hit at columns the
 * owner took on trust. */
static void lie_row(const char *name, int lie)
{
 mock_nocontext_lie = lie;
 expect(name, "\\Ba", SW_REGEX | SW_CASE, "xab", KIND_BOTH, 1, -1, 0, lie == MOCK_LIE_NONE ? 1 : 0, 1, 2);
 mock_nocontext_lie = MOCK_LIE_NONE;
}

/** nocontext_lie_rows - The owner checks the group the context expression reports.
 *
 * Group 1 must end where the whole match ends, begin one character after it
 * begins and lie inside the range; each way to break that is a row. */
static void nocontext_lie_rows(void)
{
 if (!ESCAPE_REACHES_ENGINE || !WPE_HAS_REGEX_WORD_ESCAPES)
 {
  skip_row("an engine that misreports its group", "a word-boundary escape the engine is measured safe for");
  return;
 }
 lie_row("group 1 as the engine gives it", MOCK_LIE_NONE);
 lie_row("group 1 ends before the match does", MOCK_LIE_SHORT_END);
 lie_row("group 1 starts with the whole match", MOCK_LIE_STARTS_AT_0);
 lie_row("group 1 did not take part", MOCK_LIE_UNSET);
 lie_row("the match is far past the row", MOCK_LIE_PAST_RANGE);
}
#endif

#ifdef WPE_ROWFIND_MOCK_BADENGINE
/* ---- the mock engine's answers outside the row ---- */

static const char *marker_row;

/** body_marker_row - Find on a row the mock answers outside the range for.
 *
 * Plain and regular, forward and backward, from the start and from 3 (the
 * marker starts at 3, so it is in the range of both): the answer is no hit
 * and the search ends (a hang is the hang guard's line from the child). */
static void body_marker_row(void)
{
 static const char *texts[] = { "a", "x+" };
 static const unsigned sws[] = { SW_CASE, SW_CASE | SW_REGEX };
 int t, backward, start;

 for (t = 0; t < 2; t++)
  for (backward = 0; backward < 2; backward++)
   for (start = 0; start <= 3; start += 3)
   {
    int rc = run(texts[t], sws[t], marker_row, KIND_BOTH, start, -1, backward ? BWD : 0, NULL, NULL);
    char msg[300];

    checks++;
    if (rc != 0)
    {
     snprintf(msg, sizeof msg, "answer outside the range: Find \"%s\" %s from %d on \"%s\": rc %d, want 0",
              texts[t], backward ? "backward" : "forward", start, marker_row, rc);
     fail(msg);
    }
   }
}

/** run_marker - body_marker_row on one marker row, in a child named by the row. */
static void run_marker(const char *row)
{
 marker_row = row;
 run_isolated(row, body_marker_row);
}

/** badengine_rows - An engine that answers a match outside the row is no hit.
 *
 * The three markers make mock_badengine answer far past the row, one byte
 * before where the search starts, with the end before the start, and with the
 * end one byte past the row (the check on the end alone): Find
 * says "nothing here" for each, never a hit with a negative length and never
 * a search that stands on one place. */
static void badengine_rows(void)
{
 run_marker("aaa<<FAR>> aaaa");
 run_marker("aaa<<PRE>> aaaa");
 run_marker("aaa<<NEG>> aaaa");
 run_marker("aaa<<END>> aaaa");
 /* an answer that starts inside the stand-in of a stray byte has no column of
    the row: no hit, never a hit inside a character the owner made up */
 if (engine_reads_chars())
  run_marker("aaa<<MID>> \xE9 aaaa");
 else
  skip_row("answer inside a stand-in", "an engine that reads UTF-8 characters here");
}
#endif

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

/* The tokens a random expression is made of: all of them where the engine
   understands \w \b \s \B, and without those four where it does not (a
   system whose engine refuses or reads them as letters: the owner and the
   reference then agree on them, and a row made of them tests nothing).  The
   order of the rest is kept, so a system with the escapes draws the same
   expressions as before. */
static const char *token_list[TOKEN_COUNT];
static int token_count;
static int tokens_dropped;

/** token_is_gnu - Is @t one of the escapes WPE_HAS_REGEX_GNU_ESCAPES covers? */
static int token_is_gnu(const char *t)
{
 return(strcmp(t, "\\w") == 0 || strcmp(t, "\\b") == 0 || strcmp(t, "\\s") == 0 ||
        strcmp(t, "\\B") == 0);
}

/** tokens_choose - Fill token_list from TOKENS by what the engine understands
 * and say which was chosen, once. */
static void tokens_choose(void)
{
 int i;

 token_count = 0;
 tokens_dropped = 0;
 for (i = 0; i < TOKEN_COUNT; i++)
 {
  if (!WPE_HAS_REGEX_GNU_ESCAPES && token_is_gnu(TOKENS[i]))
   tokens_dropped++;
  else
   token_list[token_count++] = TOKENS[i];
 }
 if (tokens_dropped > 0)
  printf("tokens: gnu escapes off (%d of %d dropped)\n", tokens_dropped, TOKEN_COUNT);
 else
  printf("tokens: gnu escapes on (all %d)\n", TOKEN_COUNT);
}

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
   strcat(out, token_list[rnd((unsigned)token_count)]);
 }
 else
  strcpy(out, PLAIN[rnd(PLAIN_COUNT)]);
}

static int has_boundary_escape(const char *text, unsigned sw)
{
 return((sw & SW_REGEX) &&
        (strstr(text, "\\b") || strstr(text, "\\B") || strstr(text, "\\<") || strstr(text, "\\>")));
}

/* One bare call of the engine from @p with the owner's flags for the row.
   1 a match (its columns in *so, *eo), 0 none. */
static int bare_match(regex_t *re, const RefText *t, unsigned kind, int p, int *so, int *eo)
{
 regmatch_t m;
 int flags = 0;

 if (p > 0 || !(kind & WPE_ROW_STARTS_LINE))
  flags |= REG_NOTBOL;
 if (!(kind & WPE_ROW_ENDS_LINE))
  flags |= REG_NOTEOL;
 if (!ref_exec(re, t, t->to_engine[p], flags, &m))
  return(0);
 *so = t->to_row[m.rm_so];
 *eo = t->to_row[m.rm_eo];
 return(*so >= 0 && *eo >= 0);
}

/* Does the engine disagree with itself on this row: a call from p gives a
   match at s, and a call from s gives another match (or none)?  On such a row
   the answer depends on where a call starts, so no walk can be compared with
   the reference. */
static int engine_self_inconsistent(const FIND *fd, const unsigned char *row, int len,
                                    unsigned kind)
{
 regex_t re;
 RefText pt, rt;
 int p, so, eo, so2, eo2, odd = 0;
 ref_ctype_t loc = (OWNER_HAS_UTF8_CTYPE && !process_utf8()) ? ref_utf8_ctype() : REF_NO_CTYPE;
 ref_ctype_t prev;

 if (!(fd->sw & SW_REGEX))
  return(0);
 prev = ref_ctype_enter(loc);
 ref_text_make(row, len, !(fd->sw & SW_CASE), &rt);
 if (ref_compile_text(&re, fd, REF_NO_CTYPE, &pt) == 0)
 {
  for (p = 0; p <= len && !odd; p++)
  {
   if (!bare_match(&re, &rt, kind, p, &so, &eo))
    continue;
   if (!bare_match(&re, &rt, kind, so, &so2, &eo2) || so2 != so || eo2 != eo)
    odd = 1;
  }
  regfree(&re);
 }
 ref_text_free(&pt);
 ref_text_free(&rt);
 ref_ctype_leave(loc, prev);
 return(odd);
}

/* A row glibc's \B disagrees with itself on, in plain ASCII: the
   differential must skip it by that measure and not by its bytes. */
static void engine_quirk_rows(void)
{
 static const char row[] = " ..e";

 checks++;
 if (!engine_self_inconsistent(fd_for(".*\\B", SW_REGEX | SW_CASE), (const unsigned char *)row,
                               (int)strlen(row), KIND_BOTH))
  printf("note [%s]: the engine is consistent on \".*\\B\" over \" ..e\" (not glibc's)\n", pass_name);
}

static int word_bytes_ok(const unsigned char *row, int len, int so, int eo)
{
 if (so > 0 && ref_word_byte(row[so - 1]))
  return(0);
 if (eo < len && ref_word_byte(row[eo]))
  return(0);
 return(1);
}

/* Invariants of a hit that hold whatever the engine did. */
static void check_hit(const char *label, const FIND *fd, const unsigned char *row,
                      int len, int from, int to, unsigned how, const WpeRowHit *h)
{
 int f = from < 0 ? 0 : from, t = to > len ? len : to;

 while (f < len && !ref_is_start(row, len, f))
  f++;
 t = e_utf8_glyph_floor(row, len, t);
 if (h->so < f || h->so > h->eo || h->eo > t)
  fail(label), printf("   hit %d..%d outside [%d,%d]\n", h->so, h->eo, f, t);
 if (!ref_is_start(row, len, h->so) || !ref_is_start(row, len, h->eo))
  fail(label), printf("   hit %d..%d is not on character starts\n", h->so, h->eo);
 if (h->so < h->eo && (fd->sw & SW_WORD) && !word_bytes_ok(row, len, h->so, h->eo))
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
 rc_own = wpe_rowfind_row(fd, row, len, kind, from, to, how, &own);
 rc_ref = ref_find(fd, row, len, kind, from, to, how, &ref);
 checks++;
 snprintf(label, sizeof label, "differential: Find \"%s\" sw %u kind %u [%d,%d] how %u on %d bytes (it %d)",
          text, sw, kind, from, to, how, len, it);
 if (memcmp(row, before, (size_t)(len > 0 ? len : 0)) != 0)
  fail("the owner changed the row");
 if (rc_own != rc_ref || (rc_own == 1 && (own.so != ref.so || own.eo != ref.eo)))
 {
  if (!REF_ENGINE_HAS_CONTEXT && has_boundary_escape(text, sw))
   unverifiable_rows++;
  else if (has_boundary_escape(text, sw) && engine_self_inconsistent(fd, row, len, kind))
   byte_engine_quirks++;
  else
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
 }
 if (rc_own == -1 && rc_ref == -1 && wpe_rowfind_refuses(text, sw))
  differential_refused++;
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

/* The FreeBSD row that read differently from the owner and from glibc: a
   backward Find of a bracket with `?` over a row whose stray byte E9 stands
   before an accented capital. */
static const unsigned char fb_row[] = { 0x5F, 0x78, 0x62, 0x2D, 0x61, 0xE9, 0x2E, 0x61, 0x41, 0xC3, 0x89, 0x00 };
#define FB_ROW_LEN 11   /* the bytes before the zero, which makes it a C string for expect() */
#define FB_ROW_FROM 5
#define FB_ROW_TO 12
#define FB_ROW_SW (SW_CASE | SW_WORD | SW_REGEX)

/** stray_byte_rows - What Find does with a byte that is no UTF-8.
 *
 * A user who opens a Latin-1 file under a UTF-8 locale sees each such byte
 * as one replacement glyph, and Find treats it as one character of its own
 * on every system: `.` finds it, the same byte in the Find text finds it,
 * and it is neither the letter it would be in Latin-1 nor another stray
 * byte.  A glyph of the right shape that is no character (an overlong form,
 * a surrogate) is one such character too, and all of them are the same one
 * to Find.  The rows run where the engine reads UTF-8; where it reads bytes
 * the byte is already one unit for it and the rows say so by name. */
static void stray_byte_rows(void)
{
 if (!engine_reads_chars())
 {
  skip_row("a stray byte is one character", "an engine that reads UTF-8 characters here");
  return;
 }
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
    row once, so the owner and the reference agree with glibc's own answer */
 expect("backward [e acute]? over a stray byte", "[\xC3\xA9]?", FB_ROW_SW, (const char *)fb_row,
        WPE_ROW_ENDS_LINE, FB_ROW_FROM, FB_ROW_TO, BWD | AFT, 1, 9, 9);
 compare_case("[\xC3\xA9]?", FB_ROW_SW, fb_row, FB_ROW_LEN, WPE_ROW_ENDS_LINE, FB_ROW_FROM, FB_ROW_TO,
              BWD | AFT, -1);
}

/* Pinned rows of the differential: glibc's \B over plain ASCII disagrees
   with itself, so the skip must be by that measure and not by the row's
   bytes (a skip by bytes fails this row although the owner is right). */
static void pinned_rows(void)
{
 static const char row[] = " ..e";

 engine_quirk_rows();
 compare_case(".*\\B", SW_REGEX | SW_CASE, (const unsigned char *)row, (int)strlen(row),
              KIND_BOTH, 0, (int)strlen(row), BWD, -1);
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
#define CF_NOT_ASKED (-2)   /* a candidate a bytes engine holds no member for */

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
 cf_cat(row, &len, "x");
 cf_cat_cp(row, &len, c);
 cf_cat(row, &len, "y");
 rc = cf_search(text, 0, row, len, 0, 0, &so, &eo);
 snprintf(name, sizeof name, "casefold B: Find U+%04X on x U+%04X y", d, c);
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
 * compares that text with itself.  An engine whose `(.)\1` fails on a repeated
 * accented letter (the C library of macOS was seen to fail every such row) fails
 * it with no fold at all, so the rows of shape C cannot say anything about the
 * owner there: the probe asks the engine without the fold and the log says so. */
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
  if (engine_reads_chars() && ESCAPE_REACHES_ENGINE && WPE_HAS_REGEX_GNU_ESCAPES)
   cf_row_h(c);
  group_first = cf_group_start[i];
  for (k = group_first; k < cf_group_end[i]; k++)
  {
   d = cf_cand[cf_order_of[k]];
   if (d == c)
    continue;
   cf_row_b(c, d);
   if (engine_reads_chars())
   {
    if (backref_ok)
     cf_row_c(c, d);
    cf_row_f(c, d);
   }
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
  if (answer == CF_NOT_ASKED)
   continue;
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
  on[i] = CF_NOT_ASKED;
  if (cf_cand[i] >= 0x80 && !engine_reads_chars())
   continue;
  on[i] = cf_hit_whole(as_read, SW_REGEX | SW_CASE, cf_cand[i]);
  if (on[i] < 0)
   broken = 1;
 }
 for (i = 0; i < cf_count; i++)
 {
  if (cf_cand[i] >= 0x80 && !engine_reads_chars())
   continue;
  got = cf_hit_whole(bracket, SW_REGEX, cf_cand[i]);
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
static void cf_member_rows(void);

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
 cf_member_rows();
}

/** cf_bracket_limit_rows - `[[:upper:]]` is a bad expression on no engine and
 * the letters of most texts are found: q, Q and a grave a, and no digit.  In
 * a build whose engine refuses a bracket of more than a thousand items the
 * rows are what a user of that system sees. */
static void cf_bracket_limit_rows(void)
{
 cf_expect_find("limit: [[:upper:]] compiles and finds q", "[[:upper:]]", SW_REGEX, "q", 1, 0, 1);
 cf_expect_find("limit: [[:upper:]] finds Q", "[[:upper:]]", SW_REGEX, "Q", 1, 0, 1);
 if (engine_reads_chars())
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

 if (!engine_reads_chars())
  return;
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

/** cf_members - How many members the text @s holds, a character or a class
 * (`[:upper:]`) being one each.  The brackets around them count too, in the
 * typed text and in the engine's alike, so the two counts compare. */
static int cf_members(const char *s)
{
 const char *p = s;
 int n = 0;

 while (*p != '\0')
 {
  if (p[0] == '[' && p[1] == ':')
  {
   p += 2;
   while (*p != '\0' && !(p[0] == ':' && p[1] == ']'))
    p++;
   p += (*p == '\0') ? 0 : 2;
   n++;
  }
  else
  {
   if (((unsigned char)*p & 0xC0) != 0x80)
    n++;
   p++;
  }
 }
 return(n);
}

/** cf_member_rows - The owner never lists more than the budget: the engine's
 * text of each bracket of the brute force holds at most what was typed, one
 * class and WPE_ROWFIND_BRACKET_LISTED_MAX members.  The least engine the
 * owner works on takes that many, so no system halves a list or drops a
 * member.  The count for `[[:upper:]]` and `[A-Z]` is printed. */
static void cf_member_rows(void)
{
 int k, got, bound;
 const char *pattern;
 char name[CF_NAME_MAX];

 for (k = 0; k < CF_BRACKET_COUNT; k++)
 {
  pattern = wpe_rowfind_engine_pattern(fd_for(cf_brackets[k].typed, SW_REGEX));
  checks++;
  bound = cf_members(cf_brackets[k].typed) + 1 + WPE_ROWFIND_BRACKET_LISTED_MAX;
  got = (pattern != NULL) ? cf_members(pattern) : -1;
  if (pattern == NULL && cf_hit_whole(cf_brackets[k].typed, SW_REGEX | SW_CASE, 'a') == -1)
   continue;   /* the engine refuses the bracket as typed, in this locale's order */
  if (got < 0 || got > bound)
  {
   snprintf(name, sizeof name, "casefold members: engine text of %s holds %d, at most %d",
            cf_brackets[k].typed, got, bound);
   fail(name);
  }
  if (strcmp(cf_brackets[k].typed, "[[:upper:]]") == 0 || strcmp(cf_brackets[k].typed, "[A-Z]") == 0)
   printf("casefold [%s]: engine text of %s holds %d members (typed %d, budget %d)\n", pass_name,
          cf_brackets[k].typed, got, cf_members(cf_brackets[k].typed),
          WPE_ROWFIND_BRACKET_LISTED_MAX);
 }
}

#ifdef WPE_ROWFIND_TEST_BUDGET_ROWS
#define CF_BUDGET_SENTENCE "a [...] has too many letters to fold: turn Case sensitive on"
#define CF_SENTENCE_COLUMNS 70

/** cf_budget_expect_refused - A regular expression that needs more folds than
 * the budget is refused with the sentence, not compiled, and the refusal is
 * the same when the same text is asked again (Change All asks once per row). */
static void cf_budget_expect_refused(const char *text)
{
 unsigned char row[] = "q";
 int so, eo, rc, again;
 const char *said;
 char name[CF_NAME_MAX], first[CF_NAME_MAX];

 rc = cf_search(text, SW_REGEX, row, 1, 0, 0, &so, &eo);
 said = wpe_rowfind_error();
 snprintf(name, sizeof name, "budget: %s is refused (rc %d)", text, rc);
 checks++;
 if (rc != -1 || said == NULL || strcmp(said, CF_BUDGET_SENTENCE) != 0)
  fail(name);
 snprintf(first, sizeof first, "%s", said != NULL ? said : "");
 checks++;
 if (said != NULL && strlen(said) >= CF_SENTENCE_COLUMNS)
  fail("budget: the sentence is not under 70 columns");
 again = cf_search(text, SW_REGEX, row, 1, 0, 0, &so, &eo);
 said = wpe_rowfind_error();
 checks++;
 if (again != -1 || said == NULL || strcmp(said, first) != 0)
  fail("budget: the refusal is not kept for the next row");
}

/** cf_budget_rows - The refusal of a bracket that needs more folds than the
 * budget (16 in this build): `[A-Z]` needs 26 with Case sensitive off and is
 * refused; `[K-M]` needs 3 and finds k and the Kelvin sign; with Case
 * sensitive on, or for a plain text, nothing is added and nothing is refused;
 * a text that follows a refused one is searched as usual. */
static void cf_budget_rows(void)
{
 cf_budget_expect_refused("[A-Z]");
 cf_budget_expect_refused("x[^A-Z]y");
 cf_expect_find("budget: [K-M] finds k", "[K-M]", SW_REGEX, "k", 1, 0, 1);
 if (engine_reads_chars())
  cf_expect_find("budget: [K-M] finds the Kelvin sign", "[K-M]", SW_REGEX, "\xE2\x84\xAA", 1, 0, 3);
 cf_expect_find("budget: [A-Z] with Case sensitive on is not refused", "[A-Z]", SW_REGEX | SW_CASE, "Q", 1, 0, 1);
 cf_expect_find("budget: a plain text is not refused", "[A-Z]", 0, "a[a-z]", 1, 1, 6);
}

/** cf_budget_pass - The budget rows under @locale. */
static void cf_budget_pass(const char *locale)
{
 pass_name = locale;
 if (setlocale(LC_ALL, locale) == NULL)
 {
  printf("skip: locale %s is not installed\n", locale);
  return;
 }
 wpe_rowfind_release();
 cf_budget_rows();
 wpe_rowfind_release();
}
#endif

/** cf_collation_pass - The bracket rows under en_US.UTF-8, where glibc reads
 * a range in collation order and `[A-Z]` holds hundreds of accented capitals
 * whose folds the owner then adds.  The passes of C, C.UTF-8 and
 * en_US.iso885915 never show that list. */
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

/** cf_ctype_is_c_utf8 - Does the engine run under C.UTF-8's ctype and order? */
static int cf_ctype_is_c_utf8(void)
{
 const char *loc = setlocale(LC_CTYPE, NULL);

 return(engine_reads_chars() && (strcmp(pass_name, "C.UTF-8") == 0 ||
                                 (loc != NULL && strcmp(loc, "C") == 0 && OWNER_HAS_UTF8_CTYPE)));
}

/** cf_pinned_rows - The answers a user reads off, each one by name. */
static void cf_pinned_rows(void)
{
 if (WPE_HAS_REGEX_GNU_ESCAPES && WPE_ROWFIND_BOUNDARY_SAFE)
 {
  cf_expect_find("\\W on a finds nothing", "\\W", SW_REGEX, "a", 0, 0, 0);
  cf_expect_find("\\w finds A", "\\w", SW_REGEX, "A", 1, 0, 1);
  cf_expect_find("doubled word with a capital", "(\\w+) \\1", SW_REGEX, "The the", 1, 0, 7);
 }
 if (!engine_reads_chars())
  return;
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
 if (cf_ctype_is_c_utf8())
 {
  cf_expect_find("[Z-a] compiles and holds _", "[Z-a]", SW_REGEX, "_", 1, 0, 1);
  cf_expect_find("[A-z] holds _", "[A-z]", SW_REGEX, "_", 1, 0, 1);
 }
}

/** cf_bytes_engine_rows - What a bytes engine used to do with the pairs of an
 * 8-bit ctype (Latin-9 folds A6 to A8, B4 to B8 and BC to BD, which are
 * continuation bytes of different characters), and what it does now: nothing
 * of the sort, and a match inside a folded character is no hit. */
static void cf_bytes_engine_rows(void)
{
 if (engine_reads_chars())
  return;
 cf_expect_find("bytes: ae finds no egrave", "\xC3\xA6", 0, "\xC3\xA8", 0, 0, 0);
 cf_expect_find("bytes: acute accent finds no cedilla", "\xC2\xB4", 0, "\xC2\xB8", 0, 0, 0);
 cf_expect_find("bytes: one quarter finds no one half", "\xC2\xBC", 0, "\xC2\xBD", 0, 0, 0);
 cf_expect_find("bytes: ASCII folds", "IF", 0, "if", 1, 0, 2);
 cf_expect_find("bytes: .x on A stroke x finds nothing", ".x", SW_REGEX, "\xC8\xBA" "x", 0, 0, 0);
 /* an answer inside a folded character is no hit and the row goes on: the
    rest of the row is searched, as it is on a row whose folds keep their length */
 cf_expect_find("bytes: [^ ] goes on past a capital sharp s", "[^ ]", SW_REGEX, "\xE1\xBA\x9E abc", 1, 4, 5);
 cf_expect_find("bytes: [^ ] goes on past the Ohm sign", "[^ ]", SW_REGEX, "\xE2\x84\xA6 abc", 1, 4, 5);
 cf_expect_find("bytes: . goes on past A stroke", ".", SW_REGEX, "\xC8\xBA a", 1, 2, 3);
 cf_expect_find("bytes: [^ ] goes on past E acute, a fold that keeps its length", "[^ ]", SW_REGEX,
                "\xC3\x89 abc", 1, 3, 4);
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

  if (rows[k].text[0] == '\\' && rows[k].text[1] == 'b' &&
      !(WPE_ROWFIND_BOUNDARY_SAFE && WPE_ROWFIND_BOUND_ESCAPES_OK))
   continue;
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
 cf_bytes_engine_rows();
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
  rc = wpe_rowfind_row(fd, copy, r->len, r->kind, 0, to, how, h);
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

static double now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return(ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6);
}

static int perf_wanted(void)
{
 const char *e = getenv("ROWFIND_NO_PERF");

#if defined(__SANITIZE_ADDRESS__) || defined(WPE_ROWFIND_MOCK_ILLSEQ) || defined(WPE_ROWFIND_MOCK_BADENGINE)
 return(0);   /* the mock engine reads each row to check it, which is no speed to bound */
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
  int rc = wpe_rowfind_row(fd, row, len, KIND_BOTH, 0, to, how, &h);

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
#define PERF_EXHAUST_BOUND_MS 50.0

/** perf_unit_row - Backward to exhaustion over a long row made of one unit.
 * @what: names the row in the log; @unit: PERF_UNIT_BYTES bytes, the last one
 * the `a` that is found once per unit.
 *
 * A Change All from the end of a long Latin-1 file, or of one with accented
 * letters, must cost the window of each step and not the whole row: the same
 * bound as the ASCII row, whatever the row holds. */
static void perf_unit_row(const char *what, const unsigned char unit[PERF_UNIT_BYTES])
{
 unsigned char *row = malloc((size_t)PERF_UNIT_ROW_LEN + 2);
 int i, calls = 0, hits;
 double t0, ms;
 char msg[200];

 for (i = 0; i < PERF_UNIT_ROW_LEN; i++)
  row[i] = unit[i % PERF_UNIT_BYTES];
 row[PERF_UNIT_ROW_LEN] = '\n';
 row[PERF_UNIT_ROW_LEN + 1] = '\0';
 t0 = now_ms();
 hits = exhaust_backward(fd_for("a", SW_CASE), row, PERF_UNIT_ROW_LEN, &calls);
 ms = now_ms() - t0;
 printf("perf [%s]: backward to exhaustion, 20000 bytes, %s: %d hits in %.1f ms\n",
        pass_name, what, hits, ms);
 checks++;
 if (hits != PERF_UNIT_HITS)
  fail("perf: wrong number of hits");
 if (perf_wanted() && ms > PERF_EXHAUST_BOUND_MS)
 {
  snprintf(msg, sizeof msg, "perf: backward over %s took %.1f ms, bound 50", what, ms);
  fail(msg);
 }
 free(row);
}

static void perf_forward_rows(void);

static void perf_rows(void)
{
 unsigned char *row;
 int i, len, calls, hits;
 double t0, ms;
 char msg[200];

 /* the shape the review measured: 20000 bytes, 4000 hits, backward to the start */
 len = 20000;
 row = malloc((size_t)len + 2);
 for (i = 0; i < len; i++)
  row[i] = (i % 5 == 4) ? 'a' : 'b';
 row[len] = '\n';
 row[len + 1] = '\0';
 {
  static const unsigned sws[] = { SW_CASE, SW_CASE | SW_REGEX, 0 };
  static const char *names[] = { "plain", "regular", "plain ICASE" };

  for (i = 0; i < 3; i++)
  {
   calls = 0;
   t0 = now_ms();
   hits = exhaust_backward(fd_for("a", sws[i]), row, len, &calls);
   ms = now_ms() - t0;
   printf("perf [%s]: backward to exhaustion, 20000 bytes, %s: %d hits in %.1f ms\n",
          pass_name, names[i], hits, ms);
   checks++;
   if (hits != 4000)
    fail("perf: wrong number of hits");
   if (perf_wanted() && ms > 50.0)
   {
    snprintf(msg, sizeof msg, "perf: backward %s took %.1f ms, bound 50", names[i], ms);
    fail(msg);
   }
  }
 }
 free(row);
 {
  static const unsigned char latin1_unit[PERF_UNIT_BYTES] = { 0xE9, 'b', 'b', 'b', 'a' };
  static const unsigned char utf8_unit[PERF_UNIT_BYTES] = { 0xC3, 0xA9, 'b', 'b', 'a' };

  perf_unit_row("Latin-1 bytes", latin1_unit);
  perf_unit_row("accented letters", utf8_unit);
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
 boundary_rows();
#ifdef WPE_ROWFIND_MOCK_BADENGINE
 badengine_rows();
#endif
#ifdef WPE_ROWFIND_MOCK_NOCONTEXT
 nocontext_lie_rows();
#endif
 diagnostic_reads_behind();
 pinned_rows();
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

/** check_context_path - The second expression is made where the engine needs
 * it, and nowhere else.
 *
 * The owner hands an engine that loses the text before a start the character
 * before it, with a second compiled expression (the context path).  An engine
 * that keeps the text (glibc with REG_STARTEND) must never cause one to be
 * compiled, so the fast path stays the fast path; an engine that does not
 * must have had one compiled by the rows, or the rows never reached the
 * path and the run proves nothing about it. */
static void check_context_path(void)
{
 int builds = wpe_rowfind_context_builds();

 checks++;
 if (WPE_ROWFIND_START_CONTEXT)
 {
  if (builds != 0)
  {
   printf("FAIL: the engine keeps the text before a start, but %d context expressions were compiled\n",
          builds);
   fails++;
  }
  else
   printf("context path: none compiled (the engine sees the text before a start)\n");
  return;
 }
 if (!ESCAPE_REACHES_ENGINE || !WPE_HAS_REGEX_WORD_ESCAPES)
 {
  printf("SKIP: the context path: needs a word-boundary escape the engine is measured safe for "
         "(WPE_HAS_REGEX_WORD_ESCAPES, WPE_ROWFIND_BOUNDARY_SAFE)\n");
  return;
 }
 if (builds == 0)
 {
  printf("FAIL: the engine loses the text before a start, but no context expression was compiled\n");
  fails++;
 }
 else
  printf("context path: %d expressions compiled\n", builds);
}

/** check_unverifiable_rows - Say how many rows the reference could not settle.
 *
 * Only an engine that loses the text before a start has any (macOS, the
 * macsim build); the count is printed so a log shows the path ran, and the
 * macsim build fails on 0, since then the exemption was never needed and
 * the build proves nothing about it.  It does so only where the owner hands
 * word-boundary escapes to the engine (WPE_ROWFIND_BOUNDARY_SAFE): where the
 * host's engine is measured unsafe for them (FreeBSD and NetBSD 10) the owner
 * refuses those rows, there is nothing to count, and the build says SKIP and
 * why.  The gate is the refusal itself and not the narrower one of the context
 * path (check_context_path, which also needs the GNU spelling): OpenBSD's
 * engine takes the other spellings, has no GNU escapes, and counts 242 rows,
 * so there the assertion stays live. */
static void check_unverifiable_rows(void)
{
 if (REF_ENGINE_HAS_CONTEXT)
  return;
 printf("unverifiable: %d differential rows with a word-boundary escape (the reference engine loses the text before a start)\n",
        unverifiable_rows);
#ifdef WPE_ROWFIND_MOCK_MACSIM
 if (!WPE_ROWFIND_BOUNDARY_SAFE)
 {
  printf("SKIP: the macsim build counts no unverifiable row: the owner refuses word-boundary escapes here "
         "(WPE_ROWFIND_BOUNDARY_SAFE is 0: configure measured the host's engine unsafe for them)\n");
  return;
 }
 checks++;
 if (unverifiable_rows == 0)
 {
  printf("FAIL: the macsim build counted no unverifiable row\n");
  fails++;
 }
#endif
}

#ifdef WPE_ROWFIND_MOCK_ILLSEQ
/** check_engine_saw_only_utf8 - The engine is never handed a byte that is no UTF-8.
 *
 * A Find on a Latin-1 file must give the same hits on every system, and the
 * systems whose engine refuses such a byte (FreeBSD, macOS) or faults on it
 * (NetBSD) can only be served if the owner never hands it one.  The mock
 * counts every call that did; one is a failure, whichever row it was. */
static void check_engine_saw_only_utf8(void)
{
 checks++;
 if (mock_illseq_refusals != 0)
 {
  printf("FAIL: the engine was handed %d texts that are not UTF-8\n", mock_illseq_refusals);
  fails++;
 }
}
#endif

int main(void)
{
 const char *e = getenv("ROWFIND_ITERS");
 int iterations = (e != NULL && atoi(e) > 0) ? atoi(e) : 20000;

 if (!TEST_HAS_LOCALES)
  printf("skip: the pass that runs the reference under its own UTF-8 ctype "
         "(this system has no uselocale, as NetBSD); the owner uses the process locale here\n");
 tokens_choose();
 printf("engine: reads UTF-8 characters %s, understands \\b \\B \\w \\s %s\n",
        WPE_HAS_REGEX_MULTIBYTE ? "yes" : "no", WPE_HAS_REGEX_GNU_ESCAPES ? "yes" : "no");
#ifdef WPE_ROWFIND_TEST_BUDGET_ROWS
 cf_budget_pass("C");
 cf_budget_pass("C.UTF-8");
 printf("test_rowfind_budget: %d checks, %d failed\n", checks, fails);
 return(fails == 0 ? 0 : 1);
#endif
 one_pass("C", 0, iterations);
 one_pass("C.UTF-8", 1, iterations);
 one_pass("en_US.iso885915", 0, iterations);
 cf_collation_pass();
 check_context_path();
 check_unverifiable_rows();
#ifdef WPE_ROWFIND_MOCK_ILLSEQ
 check_engine_saw_only_utf8();
#endif
 printf("casefold: %d changer characters among %d candidates (the table says %d folds change the length)\n",
        cf_changers, cf_ready ? cf_count : 0, WPE_ROWFIND_FOLD_COUNT_LENGTH_CHANGING);
 printf("reference: %d rows carried a stand-in\n", ref_standin_rows);
 printf("refused: %d differential rows (the engine is measured unsafe for them)\n",
        differential_refused);
 if (byte_engine_quirks > 0)
  printf("engine quirk: %d differential rows skipped, the engine disagrees with itself on a word boundary\n",
         byte_engine_quirks);
 if (fails == 0)
  printf("test_rowfind: %d checks, all green\n", checks);
 else
  printf("test_rowfind: %d FAILED of %d checks\n", fails, checks);
 return(fails == 0 ? 0 : 1);
}
