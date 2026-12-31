/* we_rowfind.c -- the one owner of a search over a row.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   What this file decides, for the Find text of the Find, Replace, Change All
   and Grep dialogs, on one row of text:

   - what the engine sees: always the whole row, never a cut of it, so that
     a word boundary at the edge of a block or of the search's start looks at
     the byte beside it (PCRE2 looks behind the start offset);
   - where a hit may start and end: on a character start of the editor's
     UTF-8 text, inside the scope [from, to];
   - what a case, a word and an empty hit are: "Case sensitive" off is the
     owner's own fold (we_rowfind_fold.h), one character for one character,
     written into the Find text and into the row the engine reads, and never
     asked of the engine; a word byte is a letter, a digit, `_` or any byte
     from 0x80; and an empty match (`^`, `$`, `x*`) is a position that is
     found once;
   - what a row is: ^ matches at the start of a line and $ at its end, and
     a line longer than Max. Columns is several rows;
   - how much work and memory one call may spend: the owner counts the work
     itself (the bound), so the same text is refused on every system.

   A plain text is escaped and goes through the same engine, so the rules are
   the same with and without "Regular expression".

   The engine reads a row one way only.  A byte that is no UTF-8 (a Latin-1
   file) is one character of its own to Find, as it is one glyph on the
   screen: before the engine sees the Find text or a row, the owner stands a
   code point of its own in for each such glyph (WPE_ROWFIND_STANDIN_BASE),
   and maps the engine's columns back to the row's.

   With "Case sensitive" off the same one function (engine_glyph) writes the
   fold of every character into the Find text and into the row, and the
   engine is compiled case-sensitively.  A character whose fold has another
   number of bytes (the dotted capital I, the Kelvin sign) moves the engine's
   columns, and the same column tables that bring the stand-ins back bring
   those back.

   The typed expression is said in PCRE2's syntax by we_rowfind_dialect.c;
   this file is the only one that calls the library. */

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_fmt.h"
#include "we_rowfind.h"
#include "we_rowfind_dialect.h"
#include "we_rowfind_fold.h"
#include "we_utf8.h"

/* The one set of options every search is compiled with.  The engine never
   folds case (the owner does), so a flag for it is never in the set;
   tests/check-one-owner.sh pins the text of this line and the options of every
   compile to it. */
#define ROWFIND_PCRE2_OPTIONS (PCRE2_UTF | PCRE2_UCP | PCRE2_DOTALL | PCRE2_DOLLAR_ENDONLY)

/* PCRE2 before 10.48 compiled wrongly a class that mixes characters up to
   U+00FF with characters at U+0100 and at U+8000 or above.  On such a library
   the owner writes that class as two (wide_split_bracket).  The library that
   runs is asked (engine_splits_wide), not the header the program was built
   with: a program built on 10.48 and run on 10.46 has the bug.  A test build
   forces the split on any library. */
#define ROWFIND_FIXED_MAJOR 10
#define ROWFIND_FIXED_MINOR 48
#define ROWFIND_VERSION_ROOM 32
#define ROWFIND_SPLIT_UNKNOWN (-1)

/* The sentences Find says besides the translator's (we_rowfind_dialect.h). */
#define ROWFIND_NO_MEMORY_SENTENCE "not enough memory to prepare this search"

/* What pattern_for_engine answers when the text could not be made. */
#define ROWFIND_PATTERN_REFUSED (-1)   /* the owner's own sentence is in the cache's error */
#define ROWFIND_PATTERN_NO_MEMORY (-2) /* no memory, or a text past ROWFIND_FOLDED_PATTERN_MAX */

/* The case classes a bracket may name, and the least a bracket is: `[`, one
   member and `]`. */
#define ROWFIND_CLASS_UPPER "[:upper:]"
#define ROWFIND_CLASS_LOWER "[:lower:]"
#define ROWFIND_CLASS_LEN 9
#define ROWFIND_BRACKET_MIN_BYTES 3

/* What bracket_missing_folds answers besides a count. */
#define ROWFIND_BRACKET_UNCOMPILED (-1)   /* the engine does not compile the bracket */
#define ROWFIND_BRACKET_NO_MEMORY  (-2)

#define ROWFIND_CHAIN_MARKS 1024    /* hits of a line a backward search remembers; even */
#define ROWFIND_ERROR_MAX 160
#define ROWFIND_FIRST_NON_ASCII 0x80   /* the first byte that is no ASCII character */

/* The Find text, escaped: two bytes for each of the ASCII characters that
   mean something in an expression, and the end. */
#define ROWFIND_ESCAPED_MAX (2 * E_FIND_TEXT_MAX + 2)

/* The Find text as the engine reads it: a stray byte is E_UTF8_MAX_BYTES
   bytes as a stand-in, and an escaped byte is two, never both for one byte of
   the text, so the larger bound is four bytes for each byte of the text and
   the end (513 for a text of E_FIND_TEXT_MAX bytes). */
#define ROWFIND_PATTERN_MAX (E_UTF8_MAX_BYTES * E_FIND_TEXT_MAX + 1)

/* The longest Find text the owner hands the engine once the folds a bracket
   gained are in it: a text that would pass it is refused as too long. */
#define ROWFIND_FOLDED_PATTERN_MAX (1 << 20)

/* The characters the table folds: every ASCII capital and every table row.
   The bracket closure asks the engine about each one. */
#define ROWFIND_ASCII_CAPITALS 26

/* The longest engine text the owner makes: the engine's columns are ints, so
   a text longer than this is no hit instead of a wrapped size.  What counts
   is the engine's text, measured for the row (an ASCII row is its own text,
   a row of stray bytes grows four times), never a worst case for any row.  A
   test build lowers the bound to run the rows at it without gigabytes. */
#ifdef WPE_ROWFIND_TEST_ENGINE_MAX
#define ROWFIND_ENGINE_MAX WPE_ROWFIND_TEST_ENGINE_MAX
#else
#define ROWFIND_ENGINE_MAX (INT_MAX - 1)
#endif

/* The longest row with no stand-in whose source the owner keeps to find it
   again by a compare (a megabyte: a line of the editor is far shorter).  A
   longer row is read in place and measured again at each call. */
#define ROWFIND_SOURCE_KEEP_MAX (1 << 20)

/* The row column of an engine column that is inside a stand-in: there is
   none, and an answer that starts or ends there is no answer. */
#define ROWFIND_NO_COLUMN (-1)

/* ---- the bound ----

   One call of wpe_rowfind_row, every start position and every hit a
   backward search goes over together, may spend this much work: ROWFIND_WORK_FIXED
   plus ROWFIND_WORK_PER_BYTE for each byte of the engine's text.  The work is
   counted at the callouts the translator writes (at the start of every group
   and alternative, before and after every repeated piece): each costs
   ROWFIND_CALLOUT_COST plus the bytes the engine moved since the last one.
   The count is the same number under the JIT and under the interpreter, so a
   text is refused on every system or on none, and a refusal is a sentence,
   never "not found".  The engine's own match limit is set to its largest, so
   that only this count decides.

   The heap and the JIT stack get ROWFIND_MEMORY_FIXED plus
   ROWFIND_MEMORY_PER_BYTE for each byte of the engine's text, never more than
   ROWFIND_MEMORY_MAX.  The JIT stack is created at its full size and never
   grows. */
#define ROWFIND_CALLOUT_COST 64ULL
#define ROWFIND_JIT_STACK_STEP (16ULL << 20)   /* stack sizes come in steps, so rows share one */
#define ROWFIND_BIG_TEXT (64 * 1024)           /* the engine text past which the owner gives its memory back */
#define ROWFIND_LIMIT_MAX 0xFFFFFFFFu

/* The one compiled search the owner keeps, keyed by the text and the three
   option bits. */
typedef struct {
 int valid;                         /* text and bits below are what is compiled (or refused) */
 char text[E_FIND_TEXT_MAX + 1];
 unsigned bits;
 int failed;                        /* the engine refused the text */
 int folds;                         /* Case sensitive is off: the owner folds both texts */
 char *pattern;                     /* the Find text as the engine reads it (grown, freed by cache_clear) */
 pcre2_code *code;
 pcre2_match_context *context;      /* the callout, the limits and the JIT stack of a call */
 pcre2_match_data *data;            /* made by the first call, given back after a big text */
 int jit;                           /* the JIT compiled the search */
#ifdef WPE_ROWFIND_TEST_HOOKS
 char *pcre2_text;                  /* what PCRE2 was given */
#endif
} RowfindCache;

/* One hit of the chain: where the look for it began, and its columns. */
typedef struct {
 int at;
 WpeRowHit hit;
} ChainMark;

/* The hits a look forward over the kept row takes one after the other, for the
   backward searches that go over them the other way.  Hit 0 and every
   @stride-th one after it is kept, and when the room is full every second one
   is let go, so a line of any length has a mark at most a few thousand hits
   before any place. */
typedef struct {
 int count;                         /* the marks held */
 int stride;
 WpeRowHit scope;                   /* the columns the look covered */
 unsigned kind;
 ChainMark marks[ROWFIND_CHAIN_MARKS];
} HitChain;

/* The last row the owner made an engine text of, and what it made.  A
   backward search calls the owner once for each hit of one row, so the row
   is compared with the saved copy (a memcmp) instead of being read again. */
typedef struct {
 HitChain chain;                    /* the hits known of the row; none when it is another row or search */
 int valid;                         /* src holds the row eng, to_engine and to_row were made from */
 int eng_is_row;                    /* the engine reads the row itself: eng is not used */
 int has_columns;                   /* a glyph changed its number of bytes: to_engine and to_row are made */
 int utf_checked;                   /* a call on this text passed PCRE2's check that it is UTF-8 */
 unsigned char *src;
 size_t src_size;
 int src_len;
 unsigned char *eng;                /* the engine's bytes, with a zero after them */
 size_t eng_size;
 int eng_len;
 int *to_engine;                    /* row column -> engine column, 0 to src_len */
 size_t to_engine_size;
 int *to_row;                       /* engine column -> row column, or ROWFIND_NO_COLUMN */
 size_t to_row_size;
 const unsigned char *of_row;       /* the row of the last call, while its engine text holds */
 int of_len;
#ifdef WPE_ROWFIND_TEST_HOOKS
 unsigned long reads;               /* the calls that read their row from end to end */
#endif
} EngineText;

/* The work of the call in progress. */
typedef struct {
 uint64_t cost;
 uint64_t budget;
 size_t last;                       /* where the engine was at the last callout */
 int stopped;                       /* the budget was spent and the match stopped */
} WorkMeter;

static RowfindCache g_cache;
static EngineText g_text;
static WorkMeter g_meter;
static char g_error[ROWFIND_ERROR_MAX];   /* why the Find text does not compile */
static int g_has_error;
static char g_run_error[ROWFIND_ERROR_MAX];   /* why the last call answered -1 */
static int g_run_has_error;
static pcre2_jit_stack *g_jit_stack;
static size_t g_jit_stack_size;
static int g_violations;
static unsigned g_test_heap_kib, g_test_depth;
static unsigned long g_test_jit_stack;

/* The groups of the last hit: [0] is the hit, count how many of the rest the
   expression has, nine at most. */
typedef struct {
 int count;
 int follows;                       /* the hit was looked for behind another one */
 WpeRowHit at[WPE_ROWFIND_GROUPS + 1];
} HitGroups;

static HitGroups g_groups;

/* Where the last hit left the cursor. */
static struct { int valid, y, x, backward; } g_resume;

/* What one search over one row works on. */
typedef struct {
 const unsigned char *row;
 int len;
 unsigned kind;
 unsigned how;
 int regex;                         /* the Find text is a regular expression */
 const unsigned char *eng;         /* what the engine reads: the row, or its folded and stand-in text */
 int eng_len;
 const int *to_engine;              /* NULL when the engine's columns are the row's */
 const int *to_row;
 int *utf_checked;                  /* where the owner notes that the engine text is checked */
} RowSearch;

/* ---- the compiled search ---- */

/** cache_clear - Free the compiled engine; the text stays unset. */
static void cache_clear(RowfindCache *c)
{
 if (c->data != NULL)
  pcre2_match_data_free(c->data);
 if (c->context != NULL)
  pcre2_match_context_free(c->context);
 if (c->code != NULL)
  pcre2_code_free(c->code);
 free(c->pattern);
#ifdef WPE_ROWFIND_TEST_HOOKS
 free(c->pcre2_text);
#endif
 memset(c, 0, sizeof(*c));
}

/**
 * pattern_escape - The Find text as an expression that matches exactly it.
 * @text: the plain text; @out: ROWFIND_ESCAPED_MAX bytes.
 *
 * A backslash goes before each character that means something in an
 * extended expression, so that "a.b" finds those three characters.  A byte
 * that is no character (Latin-1 from a file) is copied as it is.
 */
static void pattern_escape(const char *text, char *out)
{
 const char *p;
 char *q = out;

 for (p = text; *p != '\0'; p++)
 {
  if (strchr("\\^$.[]|()*+?{}", *p) != NULL)
   *q++ = '\\';
  *q++ = *p;
 }
 *q = '\0';
}

/** refusal_note - Keep a sentence for a text the owner did not compile. */
static void refusal_note(const char *sentence)
{
 WPE_FMT_SHOWN(g_error, "%s", sentence);
 g_has_error = 1;
}

/** run_note - Keep the sentence for a call that answered -1. */
static void run_note(const char *sentence)
{
 WPE_FMT_SHOWN(g_run_error, "%s", sentence);
 g_run_has_error = 1;
}

/* ---- what the engine reads: a stand-in for each glyph that is no UTF-8 ---- */

/**
 * glyph_char - The character the glyph at @s is to the engine: its code point, or
 * a stand-in when it is none (see glyph_for_engine).  This is the one place that
 * says which glyph is which.
 * @n: receives the bytes of the glyph.
 */
static int glyph_char(const unsigned char *s, int avail, int *n)
{
 int codepoint, cols;

 *n = 1;
 if (s[0] < ROWFIND_FIRST_NON_ASCII)
  return(s[0]);
 *n = e_utf8_glyph_at(s, avail, &codepoint, &cols);
 if (codepoint != 0)
  return(codepoint);
 return(*n == 1 ? WPE_ROWFIND_STANDIN_BASE + s[0] : WPE_ROWFIND_STANDIN_BAD_GLYPH);
}

/**
 * glyph_for_engine - The bytes the engine reads for the glyph at @s.
 * @fold: 1 when the characters are read by their fold (Case sensitive off).
 * @s: the first byte; @avail: the bytes that may be read.
 * @n: receives the bytes of the glyph as the editor holds it.
 * @out: receives the bytes for the engine.
 * Return: the bytes written to @out, 1 to E_UTF8_MAX_BYTES.
 *
 * A Latin-1 byte in a UTF-8 file is one glyph on the screen, and so it is one
 * character to Find: a stray byte becomes WPE_ROWFIND_STANDIN_BASE plus its
 * value, and a sequence of the right shape that is no character (an overlong
 * form, a surrogate, a lead above F4) becomes one
 * WPE_ROWFIND_STANDIN_BAD_GLYPH.  A character, and an ASCII letter, goes as
 * its fold when @fold is set, so that two spellings of one letter are one
 * text.  A stand-in is never folded.  Which glyph is which says glyph_char.
 */
static int glyph_for_engine(int fold, const unsigned char *s, int avail, int *n,
                            unsigned char out[E_UTF8_MAX_BYTES])
{
 int codepoint, image;

 if (s[0] < ROWFIND_FIRST_NON_ASCII)
 {
  *n = 1;
  out[0] = fold ? (unsigned char)wpe_rowfind_fold(s[0]) : s[0];
  return(1);
 }
 codepoint = glyph_char(s, avail, n);
 if (codepoint >= WPE_ROWFIND_STANDIN_BAD_GLYPH)
  return(e_utf8_encode(codepoint, out));
 image = fold ? wpe_rowfind_fold(codepoint) : codepoint;
 if (image != codepoint)
  return(e_utf8_encode(image, out));
 memcpy(out, s, (size_t)*n);
 return(*n);
}

/**
 * engine_glyph - The bytes the engine reads for the glyph at @s, as the
 * search is compiled (its fold when Case sensitive is off).
 *
 * The row and every literal of the Find text are written by this function and
 * by nothing else, so a literal and the row character it should find are made
 * by the same call.  See glyph_for_engine.
 */
static int engine_glyph(const RowfindCache *c, const unsigned char *s, int avail, int *n,
                        unsigned char out[E_UTF8_MAX_BYTES])
{
 return(glyph_for_engine(c->folds, s, avail, n, out));
}

/** glyph_was_rewritten - Did the engine's bytes for a glyph differ from the glyph's own? */
static int glyph_was_rewritten(const unsigned char *s, int n, const unsigned char *out, int m)
{
 return(m != n || memcmp(s, out, (size_t)n) != 0);
}

/**
 * pattern_standins - The Find text with a stand-in for each glyph that is no
 * UTF-8, and no fold yet.
 * @in: the escaped text; @out: ROWFIND_PATTERN_MAX bytes.
 *
 * A Find text that holds a Latin-1 byte finds that byte, and `[x]` with such
 * a byte is a bracket of one character, because the byte is replaced
 * wherever it stands: bytes from 0x80 are never expression syntax.
 */
static void pattern_standins(const char *in, char *out)
{
 int len = (int)strlen(in), i = 0, o = 0, n;
 unsigned char bytes[E_UTF8_MAX_BYTES];

 while (i < len)
 {
  int m = glyph_for_engine(0, (const unsigned char *)in + i, len - i, &n, bytes);

  memcpy(out + o, bytes, (size_t)m);
  o += m;
  i += n;
 }
 out[o] = '\0';
}

/**
 * grown - A buffer of @want units of @unit bytes, kept when it is big enough.
 * @buf, @have: the buffer and its units; @have is raised on success.
 * Return: the buffer, or NULL when the size does not fit or memory is short
 * (@buf is then still valid).
 */
static void *grown(void *buf, size_t *have, size_t want, size_t unit)
{
 void *bigger;

 if (want == 0)
  want = 1;                /* a buffer even for nothing, so NULL always means failure */
 if (want <= *have)
  return(buf);
 if (want > SIZE_MAX / unit)
  return(NULL);
 bigger = realloc(buf, want * unit);
 if (bigger != NULL)
  *have = want;
 return(bigger);
}

/* ---- the engine: compile ---- */

/**
 * bracket_skip - Step over a bracket expression of the Find text.
 * @p: points at the `[`.
 * Return: the byte after the closing `]`, or the terminating zero when the
 * bracket is not closed (the engine refuses such a text anyway).
 *
 * A `]` right after `[` or `[^` is a member; `[:name:]`, `[=x=]` and `[.x.]`
 * are one member each; a backslash inside is a plain character.
 */
static const char *bracket_skip(const char *p)
{
 p++;
 if (*p == '^')
  p++;
 if (*p == ']')
  p++;
 while (*p != '\0')
 {
  if (*p == '[' && (p[1] == ':' || p[1] == '=' || p[1] == '.'))
  {
   char member_end = p[1];

   p += 2;
   while (*p != '\0' && !(*p == member_end && p[1] == ']'))
    p++;
   if (*p == '\0')
    return(p);
   p += 2;
   continue;
  }
  if (*p == ']')
   return(p + 1);
  p++;
 }
 return(p);
}

/* A text being made: it grows, and one failure (memory, or past
   ROWFIND_FOLDED_PATTERN_MAX) is kept until the end. */
typedef struct {
 char *buf;
 size_t len;
 size_t size;
 int failed;
} PatternBuf;

/** patbuf_add - Append @n bytes; the text stays a C string. */
static void patbuf_add(PatternBuf *b, const char *bytes, size_t n)
{
 size_t want = b->len + n + 1;
 void *bigger;

 if (b->failed)
  return;
 if (want > ROWFIND_FOLDED_PATTERN_MAX)
 {
  b->failed = 1;
  return;
 }
 if (want > b->size && want < 2 * b->size)
  want = 2 * b->size;
 bigger = grown(b->buf, &b->size, want, 1);
 if (bigger == NULL)
 {
  b->failed = 1;
  return;
 }
 b->buf = bigger;
 if (n > 0)
  memcpy(b->buf + b->len, bytes, n);
 b->len += n;
 b->buf[b->len] = '\0';
}

/** pattern_avail - The bytes of a glyph that may be read at @p: up to E_UTF8_MAX_BYTES, never past the end. */
static int pattern_avail(const char *p)
{
 int k = 0;

 while (k < E_UTF8_MAX_BYTES && p[k] != '\0')
  k++;
 return(k);
}

/** pattern_glyph_bytes - The bytes of the character at @p (one for a byte that is no character). */
static int pattern_glyph_bytes(const char *p)
{
 return(e_utf8_seq_len((const unsigned char *)p, pattern_avail(p)));
}

/** wide_char_at - The code point of the character at @p, with a backslash before it or not. */
static long wide_char_at(const char *p, int *bytes)
{
 int escaped = (*p == '\\'), cp, cols, n;
 const unsigned char *s = (const unsigned char *)p + escaped;

 if (s[0] < ROWFIND_FIRST_NON_ASCII)
 {
  *bytes = escaped + 1;
  return(s[0]);
 }
 n = e_utf8_glyph_at(s, pattern_avail((const char *)s), &cp, &cols);
 *bytes = escaped + n;
 return(cp != 0 ? cp : s[0]);
}

/* One member of a bracket the engine is given: a character, a range or a
   class name, with the code points of its ends (a class is 0). */
typedef struct {
 const char *text;
 int len;
 const char *lo_text;      /* the first end as written */
 int lo_len;
 const char *hi_text;      /* the last end as written */
 int hi_len;
 long lo, hi;
} WideMember;

#define WIDE_LOW_MAX 0xFF            /* the last code point the library's byte table holds */
#define WIDE_HIGH_FIRST 0x100        /* the first code point of the wider part */
#define WIDE_FAR_FIRST 0x8000        /* where the library read the wider part wrongly */
#define WIDE_WHOLE 0                 /* a member goes as it is */
#define WIDE_LOW_PART 1              /* the part of a range up to U+00FF */
#define WIDE_HIGH_PART 2             /* the part of a range from U+0100 */

/**
 * wide_read_member - Read the member of the bracket the engine is given at @q.
 * @q: where it starts; @closing: where the bracket ends.
 * @m: receives it.
 * Return: where the next member starts.
 *
 * The translator writes a member as one character (an ASCII punctuation
 * mark behind a backslash), a range `x-y`, or a class `[:name:]`.
 */
static const char *wide_read_member(const char *q, const char *closing, WideMember *m)
{
 int n, n2;
 const char *e;

 m->text = q;
 m->lo = m->hi = 0;
 m->lo_text = m->hi_text = q;
 m->lo_len = m->hi_len = 0;
 if (q[0] == '[' && q[1] == ':')
 {
  e = strstr(q, ":]");
  e = (e != NULL && e + 2 <= closing) ? e + 2 : closing;
  m->len = (int)(e - q);
  return(e);
 }
 m->lo = m->hi = wide_char_at(q, &n);
 m->lo_len = m->hi_len = n;
 e = q + n;
 if (*e == '-' && e + 1 < closing)
 {
  m->hi = wide_char_at(e + 1, &n2);
  m->hi_text = e + 1;
  m->hi_len = n2;
  e += 1 + n2;
 }
 m->len = (int)(e - q);
 return(e);
}

/**
 * wide_writes - Does the member go into the part of the bracket named by @part?
 * @part: WIDE_LOW_PART (a member up to U+00FF, a class) or WIDE_HIGH_PART.
 * Return: WIDE_WHOLE, WIDE_LOW_PART or WIDE_HIGH_PART for how the member is
 * written there (a range across U+00FF is written in two), or -1 not at all.
 */
static int wide_writes(const WideMember *m, int part)
{
 if (m->hi <= WIDE_LOW_MAX)
  return(part == WIDE_LOW_PART ? WIDE_WHOLE : -1);
 if (m->lo >= WIDE_HIGH_FIRST)
  return(part == WIDE_HIGH_PART ? WIDE_WHOLE : -1);
 return(part);
}

/** wide_put_member - Write @m as @how says (see wide_writes). */
static void wide_put_member(PatternBuf *out, const WideMember *m, int how)
{
 char end[16];

 if (how == WIDE_WHOLE)
 {
  patbuf_add(out, m->text, (size_t)m->len);
  return;
 }
 if (how == WIDE_LOW_PART)
 {
  patbuf_add(out, m->lo_text, (size_t)m->lo_len);
  patbuf_add(out, "-\\x{ff}", 7);
  return;
 }
 WPE_FMT_SHOWN(end, "\\x{%x}-", WIDE_HIGH_FIRST);
 patbuf_add(out, end, strlen(end));
 patbuf_add(out, m->hi_text, (size_t)m->hi_len);
}

/** wide_put_set - Write the bracket of the members that belong to @part, `^` when @negated. */
static void wide_put_set(PatternBuf *out, const WideMember *m, int count, int part, int negated)
{
 int k, how;

 patbuf_add(out, negated ? "[^" : "[", negated ? 2 : 1);
 for (k = 0; k < count; k++)
 {
  how = wide_writes(&m[k], part);
  if (how >= 0)
   wide_put_member(out, &m[k], how);
 }
 patbuf_add(out, "]", 1);
}

/**
 * wide_needs_split - Does the bracket mix characters up to U+00FF with
 * characters from U+8000 up?
 */
static int wide_needs_split(const WideMember *m, int count)
{
 int k, low = 0, far = 0;

 for (k = 0; k < count; k++)
 {
  if (m[k].lo <= WIDE_LOW_MAX)
   low = 1;
  if (m[k].hi >= WIDE_FAR_FIRST)
   far = 1;
 }
 return(low && far);
}

/**
 * wide_split_bracket - Write the bracket [@p, @end) of the engine's text as
 * the two brackets a library older than 10.48 reads rightly.
 * @p: at the `[`; @end: after the `]`.
 *
 * `[aя一]` is `(?:[a]|[я一])`, and the negated `[^aя一]` is
 * `(?:(?![я一])[^a])`: the same characters, in a group a repeat applies to as
 * it applies to the bracket.  A bracket that does not mix the two ends goes as
 * it is.  Libraries from 10.48 read the one bracket rightly, so the split is
 * never written there.
 */
static void wide_split_bracket(const char *p, const char *end, PatternBuf *out)
{
 const char *q = p + 1, *closing = end - 1;
 int negated, count = 0;
 WideMember *m;

 negated = (*q == '^');
 if (negated)
  q++;
 m = malloc(sizeof(*m) * (size_t)(closing - q + 1));
 if (m == NULL)
 {
  out->failed = 1;
  return;
 }
 while (q < closing)
  q = wide_read_member(q, closing, &m[count++]);
 if (!wide_needs_split(m, count))
 {
  patbuf_add(out, p, (size_t)(end - p));
  free(m);
  return;
 }
 if (negated)
 {
  patbuf_add(out, "(?:(?!", 6);
  wide_put_set(out, m, count, WIDE_HIGH_PART, 0);
  patbuf_add(out, ")", 1);
  wide_put_set(out, m, count, WIDE_LOW_PART, 1);
  patbuf_add(out, ")", 1);
 }
 else
 {
  patbuf_add(out, "(?:", 3);
  wide_put_set(out, m, count, WIDE_LOW_PART, 0);
  patbuf_add(out, "|", 1);
  wide_put_set(out, m, count, WIDE_HIGH_PART, 0);
  patbuf_add(out, ")", 1);
 }
 free(m);
}

/**
 * wide_bracket_end - Where the bracket the engine is given at @p ends.
 *
 * The translator writes every `]` that is a member behind a backslash, so the
 * first one that is not escaped ends the bracket; `[:name:]` is skipped whole.
 * Return: the byte after the `]`, or NULL when the bracket is not closed (the
 * engine then refuses the text in its own words).
 */
static const char *wide_bracket_end(const char *p)
{
 const char *q = p + 1;

 if (*q == '^')
  q++;
 while (*q != '\0')
 {
  if (*q == '\\' && q[1] != '\0')
   q += 1 + pattern_glyph_bytes(q + 1);
  else if (q[0] == '[' && q[1] == ':' && strstr(q, ":]") != NULL)
   q = strstr(q, ":]") + 2;
  else if (*q == ']')
   return(q + 1);
  else
   q += pattern_glyph_bytes(q);
 }
 return(NULL);
}

/**
 * bracket_split_wide - The text given to the engine, with every bracket that
 * mixes the ends of the code space written as two (see wide_split_bracket).
 * @in: the translator's text.
 * Return: a new string, or NULL when memory is short.  The caller frees it.
 */
static char *bracket_split_wide(const char *in)
{
 PatternBuf b;
 const char *p = in, *end;

 memset(&b, 0, sizeof(b));
 patbuf_add(&b, "", 0);
 while (*p != '\0' && !b.failed)
 {
  if (*p == '\\' && p[1] != '\0')
  {
   int n = 1 + pattern_glyph_bytes(p + 1);

   patbuf_add(&b, p, (size_t)n);
   p += n;
  }
  else if (*p == '[')
  {
   end = wide_bracket_end(p);
   if (end == NULL)
   {
    patbuf_add(&b, p, strlen(p));
    end = p + strlen(p);
   }
   else
    wide_split_bracket(p, end, &b);
   p = end;
  }
  else
  {
   int n = pattern_glyph_bytes(p);

   patbuf_add(&b, p, (size_t)n);
   p += n;
  }
 }
 if (b.failed)
 {
  free(b.buf);
  return(NULL);
 }
 return(b.buf);
}

/**
 * engine_splits_wide - Does the PCRE2 library that runs read a class of wide
 * and narrow members wrongly, so the owner must write it as two?
 *
 * What the user gets: `[aя一]` finds each of its letters on a distribution
 * whose library is older than 10.48, as on a newer one, whatever library the
 * editor was built against.  The version is read once, from the library.
 * Return: 1 when the library is older than 10.48 (or its version is not
 * readable), 0 otherwise.
 */
static int engine_splits_wide(void)
{
 static int answer = ROWFIND_SPLIT_UNKNOWN;
 char text[ROWFIND_VERSION_ROOM];
 int major = 0, minor = 0;

 if (answer != ROWFIND_SPLIT_UNKNOWN)
  return(answer);
#ifdef WPE_ROWFIND_TEST_FORCE_SPLIT
 answer = 1;
#else
 text[0] = '\0';
 if (pcre2_config(PCRE2_CONFIG_VERSION, NULL) < (int)sizeof(text) &&
     pcre2_config(PCRE2_CONFIG_VERSION, text) > 0 && sscanf(text, "%d.%d", &major, &minor) == 2)
  answer = major < ROWFIND_FIXED_MAJOR || (major == ROWFIND_FIXED_MAJOR && minor < ROWFIND_FIXED_MINOR);
 else
  answer = 1;
#endif
 return(answer);
}

/**
 * engine_say - The Find text, said in PCRE2's syntax.
 * @pattern: the POSIX text the owner made (stand-ins and fold in it).
 * @flags: WPE_DIALECT_* flags of the translator.
 * @why: receives the sentence when the text is refused.
 * Return: the text for PCRE2 (the caller frees it), or NULL with the sentence
 * in @why.
 */
static char *engine_say(const char *pattern, unsigned flags, char *why, size_t why_size)
{
 size_t cap = WPE_DIALECT_OUT_SIZE(strlen(pattern));
 char *said = malloc(cap), *wide;
 const char *sentence;

 if (said == NULL)
 {
  wpe_fmt_shown(why, why_size, "%s", ROWFIND_NO_MEMORY_SENTENCE);
  return(NULL);
 }
 sentence = wpe_rowfind_say_pcre2_flags(pattern, said, cap, flags);
 if (sentence != NULL)
 {
  wpe_fmt_shown(why, why_size, "%s", sentence);
  free(said);
  return(NULL);
 }
 if (!engine_splits_wide())
  return(said);
 wide = bracket_split_wide(said);
 free(said);
 if (wide == NULL)
  wpe_fmt_shown(why, why_size, "%s", ROWFIND_NO_MEMORY_SENTENCE);
 return(wide);
}

/* A character of a word, as the editor reads it: `_`, a letter or a digit of any
   script, a mark that goes with a letter, a joiner inside a word (U+200C and
   U+200D), and a stray byte that is a letter in Latin-1 (AA, B5, BA, and C0 to
   FF but D7 and F7), by its stand-in.  Alternated classes, never one mixing
   narrow and wide members, which a library before 10.48 reads wrongly. */
#define ROWFIND_WORD_CHAR \
 "(?:[A-Za-z0-9_]|\\p{L}|\\p{M}|\\p{N}|[\\x{200C}\\x{200D}]|" \
 "[\\x{10FEAA}\\x{10FEB5}\\x{10FEBA}\\x{10FEC0}-\\x{10FED6}\\x{10FED8}-\\x{10FEF6}\\x{10FEF8}-\\x{10FEFF}])"
#define ROWFIND_WORD_BEFORE "(?<!" ROWFIND_WORD_CHAR ")(?:"
#define ROWFIND_WORD_AFTER ")(?!" ROWFIND_WORD_CHAR ")"

/* What wpe_rowfind_word_char has asked the engine about the characters below
   U+10000: for each one a bit that it was asked and a bit for the answer. */
#define WORD_ASKED_BELOW 0x10000
#define WORD_BITS_PER_BYTE 8
static unsigned char word_asked[WORD_ASKED_BELOW / WORD_BITS_PER_BYTE];
static unsigned char word_answer[WORD_ASKED_BELOW / WORD_BITS_PER_BYTE];

static int bracket_holds(const pcre2_code *re, pcre2_match_data *md, int cp);

/** word_char_asks_engine - Does the engine take the character @cp for one of a word? */
static int word_char_asks_engine(int cp)
{
 static pcre2_code *word;
 static pcre2_match_data *md;
 static int tried;
 PCRE2_SIZE off;
 int err;

 if (!tried)
 {
  tried = 1;
  word = pcre2_compile((PCRE2_SPTR) ROWFIND_WORD_CHAR, PCRE2_ZERO_TERMINATED, ROWFIND_PCRE2_OPTIONS,
                       &err, &off, NULL);
  md = word != NULL ? pcre2_match_data_create_from_pattern(word, NULL) : NULL;
 }
 if (md == NULL)
  return(1);                          /* no memory for the question: no letter beyond ASCII is taken for a blank */
 return(bracket_holds(word, md, cp));
}

/**
 * wpe_rowfind_word_char - Is the character @cp one of a word?
 *
 * The one answer for Whole Words of Find and for every key that knows a word.
 * The engine's own tables say it, so it is the same on every system and in every
 * locale.  A character is asked once; a word key over a long line pays no call
 * of the engine for each one.
 */
int wpe_rowfind_word_char(int cp)
{
 int byte = cp / WORD_BITS_PER_BYTE, bit = 1 << (cp % WORD_BITS_PER_BYTE);

 if (cp < ROWFIND_FIRST_NON_ASCII)                  /* a blank is one without memory for the engine too */
  return((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '_');
 if (cp >= WORD_ASKED_BELOW)
  return(word_char_asks_engine(cp));
 if (!(word_asked[byte] & bit))
 {
  word_asked[byte] |= bit;
  if (word_char_asks_engine(cp))
   word_answer[byte] |= bit;
 }
 return((word_answer[byte] & bit) != 0);
}

/** letter_is_capital - Does the engine take the character @cp for a capital letter, or
 * for a letter pair with a capital first? */
static int letter_is_capital(int cp)
{
 static pcre2_code *capital;
 static pcre2_match_data *md;
 static int tried;
 PCRE2_SIZE off;
 int err;

 if (cp < ROWFIND_FIRST_NON_ASCII)
  return(cp >= 'A' && cp <= 'Z');
 if (!tried)
 {
  tried = 1;
  capital = pcre2_compile((PCRE2_SPTR) "\\p{Lu}|\\p{Lt}", PCRE2_ZERO_TERMINATED, ROWFIND_PCRE2_OPTIONS, &err, &off,
                          NULL);
  md = capital != NULL ? pcre2_match_data_create_from_pattern(capital, NULL) : NULL;
 }
 return(md != NULL && bracket_holds(capital, md, cp));
}

/** letter_down - The small letter of @cp when it is a capital, else @cp. */
static int letter_down(int cp)
{
 return(letter_is_capital(cp) ? wpe_rowfind_fold(cp) : cp);
}

/* The capitals of the fold table by the small letter each folds to, for the way
   back: made at the first question, in the order of the small letters. */
static struct wpe_rowfind_fold_pair capital_of[WPE_ROWFIND_FOLD_TABLE_SIZE];
static size_t capitals;

/** capital_order - qsort's order of two capitals: by their small letter, then their own. */
static int capital_order(const void *a, const void *b)
{
 const struct wpe_rowfind_fold_pair *p = a, *q = b;

 if (p->image != q->image)
  return(p->image < q->image ? -1 : 1);
 return((p->cp > q->cp) - (p->cp < q->cp));
}

/** capitals_make - Fill capital_of from the table Find folds with. */
static void capitals_make(void)
{
 size_t k;

 for (k = 0; k < WPE_ROWFIND_FOLD_TABLE_SIZE; k++)
  if (letter_is_capital((int)wpe_rowfind_fold_table[k].cp))
   capital_of[capitals++] = wpe_rowfind_fold_table[k];
 qsort(capital_of, capitals, sizeof(capital_of[0]), capital_order);
}

/**
 * letter_up - The capital of the letter @cp, or @cp when it has none.
 *
 * Several letters can share one capital (the two small sigmas), so the way goes
 * over the fold; of several capitals of one letter the first is its own, the
 * others are signs that look like it (the Kelvin sign for K).
 */
static int letter_up(int cp)
{
 int small = wpe_rowfind_fold(cp);
 size_t low = 0, high;

 if (letter_is_capital(cp))
  return(cp);
 if (small >= 'a' && small <= 'z')
  return(small - 'a' + 'A');
 if (capitals == 0)
  capitals_make();
 for (high = capitals; low < high; )
 {
  size_t mid = low + (high - low) / 2;

  if (capital_of[mid].image < (uint32_t)small)
   low = mid + 1;
  else
   high = mid;
 }
 return(low < capitals && capital_of[low].image == (uint32_t)small ? (int)capital_of[low].cp : cp);
}

/**
 * wpe_letter_change - Make the letter at @s, of which @avail bytes may be read, a
 * capital (@up) or a small letter, in place.
 *
 * What the user gets: Change Case takes a letter of any script for one, and a
 * byte that is a letter in Latin-1 in a file of that kind.  The few letters whose
 * other form has another number of bytes stay as they are.
 * Return: the bytes of the character, changed or not.
 */
int wpe_letter_change(unsigned char *s, int avail, int up)
{
 unsigned char other[E_UTF8_MAX_BYTES];
 int n, cp = glyph_char(s, avail, &n), stray = (n == 1 && s[0] >= ROWFIND_FIRST_NON_ASCII), to;

 if (stray)
  cp = s[0];
 to = up ? letter_up(cp) : letter_down(cp);
 if (stray && to > UCHAR_MAX)
  return(n);
 if (n == 1)
  s[0] = (unsigned char)to;
 else if (to != cp && e_utf8_encode(to, other) == n)
  memcpy(s, other, (size_t)n);
 return(n);
}

/**
 * wpe_word_at - Is the character at byte @x of the text @s, @len bytes long, one
 * of a word?  A byte that is no UTF-8 is a character of its own, a letter when
 * it is one in Latin-1.
 */
int wpe_word_at(const unsigned char *s, int len, int x)
{
 int n;

 return(x >= 0 && x < len && wpe_rowfind_word_char(glyph_char(s + x, len - x, &n)));
}

/**
 * engine_wrap_whole_words - Put Whole Words into the engine's text: a match
 * must have no word character before it and none after it.
 * @text: the PCRE2 text (malloc'd; freed here).
 * @why: receives the sentence when memory is short.
 * Return: the wrapped text (the caller frees it), or NULL with the sentence.
 *
 * What the user gets: Whole Words is decided inside the one search of the
 * row, so `a+` finds the word `a` after a long run of a's at once, instead
 * of the search starting again at each letter of the run.
 */
static char *engine_wrap_whole_words(char *text, char *why, size_t why_size)
{
 size_t before = sizeof(ROWFIND_WORD_BEFORE) - 1, after = sizeof(ROWFIND_WORD_AFTER), len = strlen(text);
 char *wrapped = malloc(before + len + after);

 if (wrapped == NULL)
 {
  wpe_fmt_shown(why, why_size, "%s", ROWFIND_NO_MEMORY_SENTENCE);
  free(text);
  return(NULL);
 }
 memcpy(wrapped, ROWFIND_WORD_BEFORE, before);
 memcpy(wrapped + before, text, len);
 memcpy(wrapped + before + len, ROWFIND_WORD_AFTER, after);   /* with its end of text */
 free(text);
 return(wrapped);
}

/**
 * engine_compile_text - Compile the POSIX text @pattern into PCRE2 code.
 * @flags: WPE_DIALECT_* flags of the translator.
 * @words: 1 for Whole Words: the text is then the one that only matches
 * between characters that are no part of a word.
 * @why: receives the sentence, or PCRE2's own words, when it fails.
 * @said: when not NULL, receives the text PCRE2 was given (the caller frees it).
 * Return: the code, not yet JIT compiled, or NULL.
 *
 * The one pcre2_compile of the owner, with the one set of options.  PCRE2's
 * words for a text it refuses are said without the offset, which counts in
 * the translated text.
 */
static pcre2_code *engine_compile_text(const char *pattern, unsigned flags, int words, char *why,
                                       size_t why_size, char **said)
{
 char *text = engine_say(pattern, flags, why, why_size);
 pcre2_code *code;
 int err;
 PCRE2_SIZE off;

 if (text != NULL && words)
  text = engine_wrap_whole_words(text, why, why_size);
 if (text == NULL)
  return(NULL);
 code = pcre2_compile((PCRE2_SPTR)text, PCRE2_ZERO_TERMINATED, ROWFIND_PCRE2_OPTIONS, &err, &off,
                      NULL);
 if (code == NULL)
  pcre2_get_error_message(err, (PCRE2_UCHAR *)why, why_size);
 if (said != NULL && code != NULL)
  *said = text;
 else
  free(text);
 return(code);
}

/* ---- the Find text with the fold in it ---- */

/**
 * pattern_fold_literal - Write the glyph at @p as the engine reads it.
 * Return: where the next piece starts.
 */
static const char *pattern_fold_literal(const RowfindCache *c, const char *p, PatternBuf *out)
{
 unsigned char bytes[E_UTF8_MAX_BYTES];
 int n, m = engine_glyph(c, (const unsigned char *)p, pattern_avail(p), &n, bytes);

 patbuf_add(out, (const char *)bytes, (size_t)m);
 return(p + n);
}

/**
 * pattern_fold_escape - Write a backslash and what it escapes.
 * @p: at the backslash.
 *
 * What an ASCII byte after a backslash means is the translator's (`\w`, `\b`,
 * `\1`), so it is copied and never folded: `\W` stays `\W`.  A character
 * beyond ASCII after a backslash is a literal and is read as any literal.
 * Return: where the next piece starts.
 */
static const char *pattern_fold_escape(const RowfindCache *c, const char *p, PatternBuf *out)
{
 if (p[1] == '\0')
 {
  patbuf_add(out, p, 1);
  return(p + 1);
 }
 if ((unsigned char)p[1] < ROWFIND_FIRST_NON_ASCII)
 {
  patbuf_add(out, p, 2);
  return(p + 2);
 }
 patbuf_add(out, p, 1);
 return(pattern_fold_literal(c, p + 1, out));
}

/**
 * bracket_member_end - The end of the member of a bracket that starts at @q.
 *
 * `[:name:]`, `[=x=]` and `[.x.]` are one member each; anything else is one
 * character.
 */
static const char *bracket_member_end(const char *q)
{
 const char *r;

 if (q[0] == '[' && (q[1] == ':' || q[1] == '=' || q[1] == '.'))
 {
  r = q + 2;
  while (*r != '\0' && !(*r == q[1] && r[1] == ']'))
   r++;
  return(*r == '\0' ? r : r + 2);
 }
 return(q + pattern_glyph_bytes(q));
}

/**
 * bracket_insert_point - Where members may be added to the bracket [@p, @end).
 *
 * Before the closing `]`, or before the last member when that is a hyphen
 * standing alone: `[A-]` takes `a` as `[Aa-]`, and `[+--]` (a range that ends
 * in a hyphen) takes it at the end.  A hyphen between two members is a range,
 * so the walk reads a range as one member.
 */
static const char *bracket_insert_point(const char *p, const char *end)
{
 const char *closing = end - 1, *q = p + 1, *start, *e, *last = NULL;
 int lone = 0;

 if (*q == '^')
  q++;
 while (q < closing)
 {
  start = q;
  e = bracket_member_end(q);
  if (*e == '-' && e + 1 < closing)
   e = bracket_member_end(e + 1);
  last = start;
  lone = (e == start + 1 && *start == '-');
  q = e;
 }
 return(lone ? last : closing);
}

/**
 * bracket_holds - Does the compiled bracket @re match the character @cp whole?
 * @md: match data made for @re.
 *
 * One call of the engine over the few bytes of the character; a match that
 * covers part of the character or none of it is "no".
 */
static int bracket_holds(const pcre2_code *re, pcre2_match_data *md, int cp)
{
 unsigned char bytes[E_UTF8_MAX_BYTES + 1];
 int n = e_utf8_encode(cp, bytes), rc;
 PCRE2_SIZE *ovector;

 rc = pcre2_match(re, bytes, (PCRE2_SIZE)n, 0, 0, md, NULL);
 if (rc < 0)
  return(0);
 ovector = pcre2_get_ovector_pointer(md);
 return(ovector[0] == 0 && ovector[1] == (PCRE2_SIZE)n);
}

/** image_order - qsort's order of two folds. */
static int image_order(const void *a, const void *b)
{
 int x = *(const int *)a, y = *(const int *)b;

 return((x > y) - (x < y));
}

/**
 * images_unique - Drop the repeats of a sorted list of folds (several
 * characters share one fold, so a bracket would name it twice).
 * Return: how many are left.
 */
static int images_unique(int *images, int count)
{
 int k, kept = 0;

 for (k = 0; k < count; k++)
  if (kept == 0 || images[kept - 1] != images[k])
   images[kept++] = images[k];
 return(kept);
}

/**
 * bracket_add_image - Keep the fold of @cp when the bracket holds @cp and not its fold.
 * @images, @count: the folds kept so far.
 */
static void bracket_add_image(const pcre2_code *re, pcre2_match_data *md, int cp, int *images,
                              int *count)
{
 int image = wpe_rowfind_fold(cp);

 if (bracket_holds(re, md, cp) && !bracket_holds(re, md, image))
  images[(*count)++] = image;
}

/**
 * bracket_images - The folds a bracket must gain, sorted, each once.
 * @re: the bracket without its `^`, compiled case-sensitively.
 * @images: room for every character the table folds and every ASCII capital.
 * Return: how many; ROWFIND_BRACKET_NO_MEMORY when the match data cannot be made.
 *
 * The row holds only folded characters, so a folded character matches a
 * bracket when some character that folds to it is a member.  The engine says
 * what a member is (a range by code point, a class by its tables), and the
 * folds of those members are added: `[A-Z]` also finds `k` and the Kelvin
 * sign's fold.  A bracket that names a case class is asked as bracket_as_read
 * writes it, with both classes, so a class adds no list.
 */
static int bracket_images(const pcre2_code *re, int *images)
{
 int count = 0, k;
 pcre2_match_data *md = pcre2_match_data_create_from_pattern(re, NULL);

 if (md == NULL)
  return(ROWFIND_BRACKET_NO_MEMORY);
 for (k = 'A'; k < 'A' + ROWFIND_ASCII_CAPITALS; k++)
  bracket_add_image(re, md, k, images, &count);
 for (k = 0; k < (int)WPE_ROWFIND_FOLD_TABLE_SIZE; k++)
  bracket_add_image(re, md, (int)wpe_rowfind_fold_table[k].cp, images, &count);
 pcre2_match_data_free(md);
 qsort(images, (size_t)count, sizeof(int), image_order);
 return(images_unique(images, count));
}

/**
 * bracket_emit - Write the bracket [@p, @end) with the folds in @images added.
 */
static void bracket_emit(const char *p, const char *end, const int *images, int count,
                         PatternBuf *out)
{
 const char *at = bracket_insert_point(p, end);
 unsigned char bytes[E_UTF8_MAX_BYTES];
 int k, n;

 patbuf_add(out, p, (size_t)(at - p));
 for (k = 0; k < count; k++)
 {
  n = e_utf8_encode(images[k], bytes);
  patbuf_add(out, (const char *)bytes, (size_t)n);
 }
 patbuf_add(out, at, (size_t)(end - at));
}

/**
 * bracket_names_class - Is the member [@q, @e) of a bracket the class @name
 * (`[:upper:]`)?
 */
static int bracket_names_class(const char *q, const char *e, const char *name)
{
 size_t len = strlen(name);

 return((size_t)(e - q) == len && strncmp(q, name, len) == 0);
}

/**
 * bracket_case_classes - Which case classes the bracket [@p, @end) names.
 * @upper, @lower: receive 1 for each of `[:upper:]` and `[:lower:]` found.
 * Return: 1 when the members end exactly at the closing `]`, 0 for a bracket
 * that is not closed (the engine refuses it, and so does the owner's caller).
 *
 * The members are walked as the engine reads them, never searched as text, so
 * a `[:upper:]` that is the tail of another member is not taken for one.
 */
static int bracket_case_classes(const char *p, const char *end, int *upper, int *lower)
{
 const char *closing = end - 1, *q = p + 1, *e;

 *upper = 0;
 *lower = 0;
 if (*q == '^')
  q++;
 while (q < closing)
 {
  e = bracket_member_end(q);
  if (bracket_names_class(q, e, ROWFIND_CLASS_UPPER))
   *upper = 1;
  if (bracket_names_class(q, e, ROWFIND_CLASS_LOWER))
   *lower = 1;
  q = e;
 }
 return(q == closing && *closing == ']');
}

/**
 * bracket_as_read - Write the bracket [@p, @end) as it reads with Case
 * sensitive off: `[:upper:]` and `[:lower:]` each stand for both.
 *
 * The owner folds every row character, so a capital is never in a row and
 * `[[:upper:]]` would find nothing.  Both classes together find every cased
 * letter, in constant size.  A `^` stays where it is, so `[^[:upper:]]`
 * leaves out every cased letter.  A bracket that names both classes or
 * neither is written as typed.  A titlecase letter (U+01C5) is in neither
 * class with Case sensitive on; with it off the row holds its fold, a small
 * letter, and both classes find it.
 */
static void bracket_as_read(const char *p, const char *end, PatternBuf *out)
{
 const char *at;
 int upper, lower;

 if (!bracket_case_classes(p, end, &upper, &lower) || upper == lower)
 {
  patbuf_add(out, p, (size_t)(end - p));
  return;
 }
 at = bracket_insert_point(p, end);
 patbuf_add(out, p, (size_t)(at - p));
 patbuf_add(out, upper ? ROWFIND_CLASS_LOWER : ROWFIND_CLASS_UPPER, ROWFIND_CLASS_LEN);
 patbuf_add(out, at, (size_t)(end - at));
}

/**
 * bracket_missing_folds - The folds the bracket @text lacks.
 * @text: a whole bracket, `^` included.
 * @images: room for every character the table folds and every ASCII capital.
 * Return: how many (bracket_images), ROWFIND_BRACKET_UNCOMPILED when the
 * engine does not compile the bracket, ROWFIND_BRACKET_NO_MEMORY.
 *
 * The bracket is compiled alone and without its `^`, case-sensitively, so
 * the engine says what its members are.
 */
static int bracket_missing_folds(const char *text, int *images)
{
 size_t skip = 1 + (text[1] == '^'), body_len = strlen(text + skip);
 char *alone = malloc(body_len + 2), why[ROWFIND_ERROR_MAX];
 pcre2_code *re;
 int count;

 if (alone == NULL)
  return(ROWFIND_BRACKET_NO_MEMORY);
 alone[0] = '[';
 memcpy(alone + 1, text + skip, body_len + 1);
 re = engine_compile_text(alone, WPE_DIALECT_NO_CALLOUTS, 0, why, sizeof(why), NULL);
 if (re == NULL)
  count = ROWFIND_BRACKET_UNCOMPILED;
 else
 {
  count = bracket_images(re, images);
  pcre2_code_free(re);
 }
 free(alone);
 return(count);
}

/**
 * bracket_write_closed - Write the bracket [@p, @end) as it reads with Case
 * sensitive off, with the folds it lacks added.
 *
 * What the user gets: `[A-Z]` finds `k` and the Kelvin sign, and
 * `[[:upper:]]` finds every cased letter.  A bracket the engine does not
 * compile is copied as typed, so the whole text then fails with the
 * translator's or the engine's own words.
 */
static void bracket_write_closed(const char *p, const char *end, PatternBuf *out)
{
 PatternBuf as_typed;
 int *images = malloc((WPE_ROWFIND_FOLD_TABLE_SIZE + ROWFIND_ASCII_CAPITALS) * sizeof(int));
 int count = ROWFIND_BRACKET_UNCOMPILED;

 memset(&as_typed, 0, sizeof(as_typed));
 patbuf_add(&as_typed, "", 0);
 if (end - p >= ROWFIND_BRACKET_MIN_BYTES)
  bracket_as_read(p, end, &as_typed);
 if (images == NULL || as_typed.failed)
  count = ROWFIND_BRACKET_NO_MEMORY;
 else if (end - p >= ROWFIND_BRACKET_MIN_BYTES)
  count = bracket_missing_folds(as_typed.buf, images);
 if (count == ROWFIND_BRACKET_UNCOMPILED)
  patbuf_add(out, p, (size_t)(end - p));
 else if (count == ROWFIND_BRACKET_NO_MEMORY)
  out->failed = 1;
 else
  bracket_emit(as_typed.buf, as_typed.buf + as_typed.len, images, count, out);
 free(as_typed.buf);
 free(images);
}

/**
 * pattern_fold_bracket - Write a bracket expression closed over the fold.
 * @p: at the `[`.
 *
 * Return: where the next piece starts (bracket_write_closed says what is
 * written).
 */
static const char *pattern_fold_bracket(const char *p, PatternBuf *out)
{
 const char *end = bracket_skip(p);

 bracket_write_closed(p, end, out);
 return(end);
}

/**
 * pattern_fold - Write the Find text with every character as the engine reads it.
 * @in: the text, with its stand-ins; @out: receives it.
 *
 * Each literal is written by engine_glyph, so it is made as the row's
 * characters are.  What the translator reads as syntax is never folded: an
 * escape, a word edge, a repeat count, and the structure of a bracket (see
 * pattern_fold_bracket).
 */
static void pattern_fold(const RowfindCache *c, const char *in, PatternBuf *out)
{
 const char *p = in;

 while (*p != '\0' && !out->failed)
 {
  if (strncmp(p, "[[:<:]]", 7) == 0 || strncmp(p, "[[:>:]]", 7) == 0)
  {
   patbuf_add(out, p, 7);
   p += 7;
  }
  else if (*p == '[')
   p = pattern_fold_bracket(p, out);
  else if (*p == '\\')
   p = pattern_fold_escape(c, p, out);
  else
   p = pattern_fold_literal(c, p, out);
 }
}

/**
 * pattern_named - The Find text of a regular expression with the characters
 * its escapes name written out (step 1 of the dialect), or the plain text
 * escaped.
 * @plain: ROWFIND_ESCAPED_MAX bytes.
 * Return: 0 made, ROWFIND_PATTERN_REFUSED with the sentence kept.
 *
 * `\x{41}` becomes A before the fold, so with Case sensitive off it finds
 * "a" like a typed letter.
 */
static int pattern_named(const RowfindCache *c, char *plain)
{
 const char *sentence;

 if (!(c->bits & FIND_REGULAR))
 {
  pattern_escape(c->text, plain);
  return(0);
 }
 sentence = wpe_rowfind_name_characters(c->text, plain, ROWFIND_ESCAPED_MAX);
 if (sentence == NULL)
  return(0);
 refusal_note(sentence);
 return(ROWFIND_PATTERN_REFUSED);
}

/**
 * pattern_for_engine - Make the cache's pattern: the Find text, escaped when
 * it is a plain text, with the characters its escapes name, its stand-ins,
 * and with its fold when Case sensitive is off.
 * Return: 0 made, ROWFIND_PATTERN_REFUSED when the dialect refuses it (the
 * sentence is kept), ROWFIND_PATTERN_NO_MEMORY for no memory or a text that
 * outgrew ROWFIND_FOLDED_PATTERN_MAX once its brackets were closed over the
 * fold.
 */
static int pattern_for_engine(RowfindCache *c)
{
 char plain[ROWFIND_ESCAPED_MAX], stand[ROWFIND_PATTERN_MAX];
 PatternBuf b;
 int rc = pattern_named(c, plain);

 if (rc != 0)
  return(rc);
 pattern_standins(plain, stand);
 memset(&b, 0, sizeof(b));
 patbuf_add(&b, "", 0);
 if (c->folds)
  pattern_fold(c, stand, &b);
 else
  patbuf_add(&b, stand, strlen(stand));
 if (b.failed)
 {
  free(b.buf);
  return(ROWFIND_PATTERN_NO_MEMORY);
 }
 c->pattern = b.buf;
 return(0);
}

/* ---- the engine text of a row ---- */

/**
 * engine_len_add - Add @bytes to the engine text's length @e unless it would
 * pass ROWFIND_ENGINE_MAX.
 * Return: 1 added, 0 not (the row's text is too long).
 *
 * The sum is a size_t and is compared before it is made, so no row, however
 * long, can wrap it.
 */
static int engine_len_add(size_t *e, int bytes)
{
 if ((size_t)bytes > (size_t)ROWFIND_ENGINE_MAX || *e > (size_t)ROWFIND_ENGINE_MAX - (size_t)bytes)
  return(0);
 *e += (size_t)bytes;
 return(1);
}

/**
 * ascii_run - How many bytes at @s, up to @avail, are ASCII.
 * @capitals: receives 1 when one of them is a capital letter.
 *
 * A row is mostly ASCII, and an ASCII byte is its own glyph, so the owner
 * takes a whole run at once and Change All over a file does not pay a call
 * for each byte.
 */
static int ascii_run(const unsigned char *s, int avail, int *capitals)
{
 int k = 0;

 *capitals = 0;
 while (k < avail && s[k] < ROWFIND_FIRST_NON_ASCII)
 {
  if (s[k] >= 'A' && s[k] <= 'Z')
   *capitals = 1;
  k++;
 }
 return(k);
}

/* What the engine's text of a row is, measured. */
typedef struct {
 int eng_len;                       /* the bytes of the engine's text */
 int rewritten;                     /* some glyph reads as other bytes than its own */
 int resized;                       /* some glyph reads as another number of bytes */
} EngineMeasure;

/**
 * engine_text_measure - Measure the engine's text of a row, with no allocation.
 * @m: receives the length and whether the text is the row, the row with other
 * bytes of the same lengths, or a text whose columns move.
 * Return: 1 measured, 0 when the text is longer than ROWFIND_ENGINE_MAX: Find
 * then says "no hit on this row" and does not stop.
 */
static int engine_text_measure(const RowfindCache *c, const unsigned char *row, int len,
                               EngineMeasure *m)
{
 int i = 0, n, bytes_out, run, capitals;
 size_t e = 0;
 unsigned char bytes[E_UTF8_MAX_BYTES];

 m->rewritten = 0;
 m->resized = 0;
 while (i < len)
 {
  run = ascii_run(row + i, len - i, &capitals);
  if (run > 0)
  {
   if (!engine_len_add(&e, run))
    return(0);
   if (capitals && c->folds)
    m->rewritten = 1;
   i += run;
   continue;
  }
  bytes_out = engine_glyph(c, row + i, len - i, &n, bytes);
  if (!engine_len_add(&e, bytes_out))
   return(0);
  if (glyph_was_rewritten(row + i, n, bytes, bytes_out))
   m->rewritten = 1;
  if (bytes_out != n)
   m->resized = 1;
  i += n;
 }
 m->eng_len = (int)e;
 return(1);
}

/** engine_write_ascii - Write @n ASCII bytes of a row as the engine reads them: as their fold, or as they are. */
static void engine_write_ascii(const RowfindCache *c, unsigned char *out, const unsigned char *s,
                               int n)
{
 int k;

 if (!c->folds)
 {
  memcpy(out, s, (size_t)n);
  return;
 }
 for (k = 0; k < n; k++)
  out[k] = (unsigned char)wpe_rowfind_fold(s[k]);
}

/**
 * tables_note_same - Record a run of glyphs the engine reads as bytes of the
 * same number: every column of it has its own column on the other side.
 * @i, @n: the run's start and bytes in the row; @e: its start in the engine's text.
 */
static void tables_note_same(EngineText *t, int i, int n, int e)
{
 int k;

 for (k = 0; k < n; k++)
 {
  t->to_engine[i + k] = e + k;
  t->to_row[e + k] = i + k;
 }
}

/**
 * tables_note_rewritten - Record a glyph the engine reads as other bytes.
 * @m: the bytes the engine reads for it.
 *
 * Every column of the glyph is its start for the engine, and only the start
 * of what the engine reads is a column of the row: an answer that starts or
 * ends inside it is no answer.
 */
static void tables_note_rewritten(EngineText *t, int i, int n, int e, int m)
{
 int k;

 for (k = 0; k < n; k++)
  t->to_engine[i + k] = e;
 t->to_row[e] = i;
 for (k = 1; k < m; k++)
  t->to_row[e + k] = ROWFIND_NO_COLUMN;
}

/**
 * engine_text_write - Write the engine's text of a row, and its two column
 * tables when a glyph changed its number of bytes.
 * @tables: 1 to write the tables, 0 when the columns are the row's.
 *
 * A column inside a glyph that was rewritten is the glyph's start for the
 * engine; a column inside what the engine reads for it is no column of the
 * row.  A glyph read as itself keeps every column of its own.  The buffers
 * hold what engine_text_measure said.
 */
static void engine_text_write(const RowfindCache *c, EngineText *t, const unsigned char *row,
                              int len, int tables)
{
 int i = 0, e = 0, n, m, run, capitals;
 unsigned char bytes[E_UTF8_MAX_BYTES];

 while (i < len)
 {
  run = ascii_run(row + i, len - i, &capitals);
  if (run > 0)
  {
   engine_write_ascii(c, t->eng + e, row + i, run);
   if (tables)
    tables_note_same(t, i, run, e);
   e += run;
   i += run;
   continue;
  }
  m = engine_glyph(c, row + i, len - i, &n, bytes);
  memcpy(t->eng + e, bytes, (size_t)m);
  if (tables && m != n)
   tables_note_rewritten(t, i, n, e, m);
  else if (tables)
   tables_note_same(t, i, n, e);
  e += m;
  i += n;
 }
 if (tables)
 {
  t->to_engine[len] = e;
  t->to_row[e] = len;
 }
 t->eng[e] = 0;
 t->eng_len = e;
}

/** text_keep_source - Save the row, for the next call to compare with. */
static int text_keep_source(EngineText *t, const unsigned char *row, int len)
{
 void *p = grown(t->src, &t->src_size, (size_t)len, 1);

 if (p == NULL)
  return(0);
 t->src = p;
 if (len > 0)
  memcpy(t->src, row, (size_t)len);
 t->src_len = len;
 return(1);
}

/**
 * text_make_tables - Make room for the two column tables of a row whose
 * engine text moves its columns.
 * Return: 1 made, 0 when memory is short.
 */
static int text_make_tables(EngineText *t, int len, int eng_len)
{
 void *to_engine = grown(t->to_engine, &t->to_engine_size, (size_t)len + 1, sizeof(int));
 void *to_row;

 if (to_engine == NULL)
  return(0);
 t->to_engine = to_engine;
 to_row = grown(t->to_row, &t->to_row_size, (size_t)eng_len + 1, sizeof(int));
 if (to_row == NULL)
  return(0);
 t->to_row = to_row;
 return(1);
}

/**
 * text_make_engine - Make the engine's text of a row that is read as other
 * bytes than its own, and the tables when its columns move.
 */
static int text_make_engine(const RowfindCache *c, EngineText *t, const unsigned char *row, int len,
                            const EngineMeasure *m)
{
 void *eng = grown(t->eng, &t->eng_size, (size_t)m->eng_len + 1, 1);

 if (eng == NULL)
  return(0);
 t->eng = eng;
 if (m->resized && !text_make_tables(t, len, m->eng_len))
  return(0);
 engine_text_write(c, t, row, len, m->resized);
 return(1);
}

/**
 * text_rebuild - Make the engine's text of a row the saved one is not of.
 * Return: 1 made, 0 when the row is too long for its columns or memory is
 * short: Find then says "no hit on this row" and does not stop.
 *
 * A row the engine reads as it is (no stray byte, and every character its own
 * fold) is read in place.  Its source is saved only when it is short
 * (ROWFIND_SOURCE_KEEP_MAX), so that a backward search over a line, which
 * calls once for each hit, finds it current by a compare instead of
 * measuring it again; a longer row saves nothing, so a very long ASCII row
 * costs no second copy of itself, and is measured again on the next call
 * (one pass over it).  A row the engine reads as other bytes always keeps its
 * source: its engine text, and its tables when a glyph changed its number of
 * bytes, are what the next call reuses.
 */
static int text_rebuild(const RowfindCache *c, EngineText *t, const unsigned char *row, int len)
{
 EngineMeasure m;

 t->valid = 0;
 t->chain.count = 0;
 t->utf_checked = 0;
 t->eng_is_row = 1;
 t->has_columns = 0;
 if (!engine_text_measure(c, row, len, &m))
  return(0);
 if (!m.rewritten)
 {
  t->valid = (len <= ROWFIND_SOURCE_KEEP_MAX && text_keep_source(t, row, len));
  return(1);
 }
 if (!text_keep_source(t, row, len))
  return(0);
 if (!text_make_engine(c, t, row, len, &m))
  return(0);
 t->eng_is_row = 0;
 t->has_columns = m.resized;
 t->valid = 1;
 return(1);
}

/**
 * text_is_current - Is the saved engine text the one of exactly this row?
 *
 * Only after the bytes of the saved source equal the row's: a length match
 * says nothing, since a row of the same length with other bytes may or may
 * not need stand-ins.  A row too long to keep saved nothing and is never
 * current.
 */
static int text_is_current(const EngineText *t, const unsigned char *row, int len)
{
 if (!t->valid || t->src_len != len)
  return(0);
 return(len == 0 || memcmp(t->src, row, (size_t)len) == 0);
}

/** text_forget - Drop the saved engine text; its buffers stay for the next row. */
static void text_forget(EngineText *t)
{
 t->valid = 0;
 t->chain.count = 0;
 t->of_row = NULL;
}

/** text_release - Free the engine text's buffers. */
static void text_release(EngineText *t)
{
 free(t->src);
 free(t->eng);
 free(t->to_engine);
 free(t->to_row);
 memset(t, 0, sizeof(*t));
}

/**
 * text_take - Have the saved engine text be the one of @row, reading the row
 * only when the caller does not say that it is the last call's, unchanged.
 * Return: as text_rebuild.
 */
static int text_take(const RowfindCache *c, EngineText *t, const unsigned char *row, int len,
                     unsigned how)
{
 if ((how & WPE_ROWFIND_SAME_TEXT) && t->of_row == row && t->of_len == len)
  return(1);
 t->of_row = NULL;
#ifdef WPE_ROWFIND_TEST_HOOKS
 t->reads++;
#endif
 if (!text_is_current(t, row, len) && !text_rebuild(c, t, row, len))
  return(0);
 t->of_row = row;
 t->of_len = len;
 return(1);
}

/**
 * row_for_engine - Set what the engine reads of a row, once for the search.
 * @x: receives the engine's text and, when it is not the row, the two column
 * tables.
 *
 * Every call of the engine on the row, for every hit a backward search goes over,
 * reads this one text, so a row never reads two ways.  A row the engine reads
 * as it is is read in place; a row it reads as other bytes (a stand-in, a
 * fold) is read from the owner's text.
 * Return: 1 ready, 0 no hit on this row (too long, or memory is short).
 */
static int row_for_engine(const RowfindCache *c, const unsigned char *row, int len, RowSearch *x)
{
 x->eng = row;
 x->eng_len = len;
 x->to_engine = NULL;
 x->to_row = NULL;
 x->utf_checked = &g_text.utf_checked;
 if (!text_take(c, &g_text, row, len, x->how))
  return(0);
 if (g_text.eng_is_row)
  return(1);
 x->eng = g_text.eng;
 x->eng_len = g_text.eng_len;
 if (g_text.has_columns)
 {
  x->to_engine = g_text.to_engine;
  x->to_row = g_text.to_row;
 }
 return(1);
}

/* ---- the compiled search ---- */

/**
 * meter_callout - The one callout function: count the work and stop a match
 * that has spent its budget.
 *
 * Each callout costs ROWFIND_CALLOUT_COST plus the bytes the engine moved
 * since the last one, so a long run counts for its length.  The engine ends
 * the match with PCRE2_ERROR_CALLOUT, which the owner reads as "needs too
 * many steps".
 */
static int meter_callout(pcre2_callout_block *block, void *data)
{
 WorkMeter *meter = data;
 size_t at = block->current_position;
 size_t moved = at > meter->last ? at - meter->last : meter->last - at;

 meter->last = at;
 meter->cost += ROWFIND_CALLOUT_COST + moved;
 if (meter->cost > meter->budget)
 {
  meter->stopped = 1;
  return(PCRE2_ERROR_CALLOUT);
 }
 return(0);
}

/**
 * engine_jit - Compile the search for the JIT where the library has one.
 *
 * A library without a JIT, or one that cannot get its memory, leaves the
 * interpreter, which gives the same answers and the same count.
 */
static void engine_jit(RowfindCache *c)
{
#ifndef WPE_ROWFIND_TEST_NO_JIT
 c->jit = (pcre2_jit_compile(c->code, PCRE2_JIT_COMPLETE) == 0);
#else
 c->jit = 0;
#endif
}

/**
 * engine_context - Make the match context of the cache: the callout, and the
 * match and depth limits at their largest so that only the owner's count
 * decides.
 * Return: 1 made, 0 for no memory.
 */
static int engine_context(RowfindCache *c)
{
 c->context = pcre2_match_context_create(NULL);
 if (c->context == NULL)
  return(0);
 pcre2_set_callout(c->context, meter_callout, &g_meter);
 pcre2_set_match_limit(c->context, ROWFIND_LIMIT_MAX);
 return(1);
}

/**
 * engine_compile - Compile the cache's pattern.
 * Return: 1 compiled, 0 refused (the sentence is kept as the error).
 */
static int engine_compile(RowfindCache *c)
{
 char why[ROWFIND_ERROR_MAX], *said = NULL;

 c->code = engine_compile_text(c->pattern, 0, (c->bits & FIND_WHOLE_WORDS) != 0, why, sizeof(why),
                               &said);
 if (c->code == NULL)
 {
  refusal_note(why);
  return(0);
 }
#ifdef WPE_ROWFIND_TEST_HOOKS
 c->pcre2_text = said;
#else
 free(said);
#endif
 if (!engine_context(c))
 {
  refusal_note(ROWFIND_NO_MEMORY_SENTENCE);
  return(0);
 }
 engine_jit(c);
 return(1);
}

/**
 * cache_build - Compile the Find text of @fd into the cache.
 *
 * A regular expression is said in PCRE2's syntax by the dialect; a plain text
 * is escaped.  The text carries a stand-in for each glyph that is no UTF-8, so
 * a Latin-1 byte in the Find text is found.  A text that does not compile or
 * is refused is cached as failed, so Change All over a hundred thousand rows
 * asks once.
 * Return: 1 when the engine is there, 0 when the text does not compile or is
 * refused.
 */
static int cache_build(RowfindCache *c, const FIND *fd)
{
 int rc;

 cache_clear(c);
 text_forget(&g_text);
 g_has_error = 0;
 strncpy(c->text, fd->search, E_FIND_TEXT_MAX);
 c->text[E_FIND_TEXT_MAX] = '\0';
 c->bits = fd->sw & FIND_COMPILE_BITS;
 c->valid = 1;
 c->folds = !(c->bits & FIND_CASE_SENSITIVE);
 rc = pattern_for_engine(c);
 if (rc == ROWFIND_PATTERN_NO_MEMORY)
  refusal_note(ROWFIND_NO_MEMORY_SENTENCE);
 if (rc == 0 && !engine_compile(c))
  rc = ROWFIND_PATTERN_REFUSED;
 c->failed = (rc != 0);
 return(rc == 0);
}

/**
 * cache_ensure - Make the cache hold the search @fd asks for.
 *
 * The text and the three option bits are the key; a Change All over a
 * hundred thousand rows compiles once.
 * Return: 1 when the search can run, 0 when the text does not compile.
 */
static int cache_ensure(const FIND *fd)
{
 RowfindCache *c = &g_cache;
 unsigned bits = fd->sw & FIND_COMPILE_BITS;
 int same;

 same = c->valid && c->bits == bits && strncmp(c->text, fd->search, E_FIND_TEXT_MAX) == 0;
 if (!same)
  return(cache_build(c, fd));
 return(!c->failed);
}

/* ---- one call of the engine ---- */

/** engine_column - The engine's column of the row's column @pos. */
static int engine_column(const RowSearch *x, int pos)
{
 if (x->to_engine == NULL)
  return(pos);
 return(x->to_engine[pos]);
}

/**
 * memory_limit - The bytes the heap and the JIT stack of a call on an engine
 * text of @eng_len bytes may use (see the bound above).
 */
static uint64_t memory_limit(int eng_len)
{
 uint64_t limit = WPE_ROWFIND_MEMORY_FIXED + WPE_ROWFIND_MEMORY_PER_BYTE * (uint64_t)eng_len;

 return(limit > WPE_ROWFIND_MEMORY_MAX ? WPE_ROWFIND_MEMORY_MAX : limit);
}

/**
 * jit_stack_make - A JIT stack of @bytes, created at its full size so it never
 * grows, kept for the next call when it is big enough.
 * Return: the stack, or NULL when memory is short.
 *
 * Sizes come in ROWFIND_JIT_STACK_STEP steps, so the rows of an editor share
 * one stack, and a longer row asks for a bigger one.
 */
static pcre2_jit_stack *jit_stack_make(uint64_t bytes)
{
 uint64_t size = bytes;

 if (g_test_jit_stack != 0)
  size = g_test_jit_stack;
 else
  size = ((bytes + ROWFIND_JIT_STACK_STEP - 1) / ROWFIND_JIT_STACK_STEP) * ROWFIND_JIT_STACK_STEP;
 if (g_jit_stack != NULL && g_jit_stack_size == size)
  return(g_jit_stack);
 if (g_jit_stack != NULL)
  pcre2_jit_stack_free(g_jit_stack);
 g_jit_stack = pcre2_jit_stack_create((size_t)size, (size_t)size, NULL);
 g_jit_stack_size = (g_jit_stack != NULL) ? (size_t)size : 0;
 return(g_jit_stack);
}

/** jit_stack_release - Give the JIT stack back. */
static void jit_stack_release(void)
{
 if (g_jit_stack != NULL)
  pcre2_jit_stack_free(g_jit_stack);
 g_jit_stack = NULL;
 g_jit_stack_size = 0;
}

/**
 * engine_limits - Set the memory limits of the next call on an engine text
 * of @eng_len bytes.
 * Return: the options to add to the call (PCRE2_NO_JIT when the JIT stack
 * could not be made, so the interpreter answers the same).
 */
static uint32_t engine_limits(RowfindCache *c, int eng_len)
{
 uint64_t limit = memory_limit(eng_len);
 unsigned heap_kib = g_test_heap_kib != 0 ? g_test_heap_kib : (unsigned)(limit / 1024);
 pcre2_jit_stack *stack;

 pcre2_set_heap_limit(c->context, heap_kib);
 pcre2_set_depth_limit(c->context, g_test_depth != 0 ? g_test_depth : ROWFIND_LIMIT_MAX);
 if (!c->jit)
  return(0);
 stack = jit_stack_make(limit);
 if (stack == NULL)
  return(PCRE2_NO_JIT);
 pcre2_jit_stack_assign(c->context, NULL, stack);
 return(0);
}

/** rc_is_utf_error - Is @rc one of PCRE2's complaints that the text is not UTF-8? */
static int rc_is_utf_error(int rc)
{
 return((rc <= PCRE2_ERROR_UTF8_ERR1 && rc >= PCRE2_ERROR_UTF8_ERR21) ||
        rc == PCRE2_ERROR_BADUTFOFFSET);
}

/**
 * engine_sentence - The words Find says for a refused call of the engine.
 * @rc: PCRE2's negative return.
 * @words: room for PCRE2's own words.
 *
 * The owner's count that ran out and the engine's match limit are "too many
 * steps"; the heap, the depth, the JIT stack and a failed allocation are "too
 * much memory"; anything else is PCRE2's words.  Never "no hit".
 */
static const char *engine_sentence(int rc, char *words, size_t size)
{
 if (rc == PCRE2_ERROR_CALLOUT || rc == PCRE2_ERROR_MATCHLIMIT)
  return(WPE_DIALECT_S1);
 if (rc == PCRE2_ERROR_HEAPLIMIT || rc == PCRE2_ERROR_DEPTHLIMIT ||
     rc == PCRE2_ERROR_JIT_STACKLIMIT || rc == PCRE2_ERROR_NOMEMORY)
  return(WPE_DIALECT_S1B);
 pcre2_get_error_message(rc, (PCRE2_UCHAR *)words, size);
 return(words);
}

/**
 * engine_match_data - The match data of the cache, made when a call first
 * needs it.
 */
static pcre2_match_data *engine_match_data(RowfindCache *c)
{
 if (c->data == NULL)
  c->data = pcre2_match_data_create_from_pattern(c->code, NULL);
 return(c->data);
}

/**
 * engine_note_utf - Note, after a call, that the engine text passed PCRE2's
 * check that it is UTF-8, so the next call may skip it.
 *
 * A test build never skips it, and counts every complaint: the owner makes the
 * text, so none may come.
 */
static void engine_note_utf(const RowSearch *x, int rc)
{
 if (rc_is_utf_error(rc))
 {
  g_violations++;
  return;
 }
#ifndef WPE_ROWFIND_TEST_UTFCHECK
 *x->utf_checked = 1;
#else
 (void)x;
#endif
}

/** engine_options - The options of one call: the row's ends, and no second UTF check. */
static uint32_t engine_options(const RowSearch *x, int flags)
{
 uint32_t options = 0;

 if (flags & PCRE2_NOTBOL)
  options |= PCRE2_NOTBOL;
 if (flags & PCRE2_NOTEOL)
  options |= PCRE2_NOTEOL;
#ifndef WPE_ROWFIND_TEST_UTFCHECK
 if (*x->utf_checked)
  options |= PCRE2_NO_UTF_CHECK;
#else
 (void)x;
#endif
 return(options);
}

/**
 * engine_exec - The one place the engine is called: one pcre2_match over the
 * whole engine text from the engine column @start.
 * @flags: PCRE2_NOTBOL and PCRE2_NOTEOL as the row's kind says.
 * @m: receives the match's engine columns.
 * Return: 1 a match, 0 none, -1 refused (the sentence is kept for the call).
 */
static int engine_exec(RowfindCache *c, const RowSearch *x, int start, int flags,
                       PCRE2_SIZE m[2])
{
 pcre2_match_data *md = engine_match_data(c);
 uint32_t options;
 char words[ROWFIND_ERROR_MAX];
 PCRE2_SIZE *ovector;
 int rc;

 if (md == NULL)
 {
  run_note(WPE_DIALECT_S1B);
  return(-1);
 }
 options = engine_options(x, flags) | engine_limits(c, x->eng_len);
 g_meter.last = (size_t)start;
 rc = pcre2_match(c->code, x->eng, (PCRE2_SIZE)x->eng_len, (PCRE2_SIZE)start, options, md,
                  c->context);
 engine_note_utf(x, rc);
 if (rc == PCRE2_ERROR_NOMATCH)
  return(0);
 if (rc < 0)
 {
  run_note(engine_sentence(rc, words, sizeof(words)));
  return(-1);
 }
 ovector = pcre2_get_ovector_pointer(md);
 m[0] = ovector[0];
 m[1] = ovector[1];
 return(1);
}

/**
 * answer_to_row - Turn the engine's match into columns of the row.
 *
 * An engine column inside what the engine reads for a glyph (a stand-in, a
 * fold) has no column of the row.  PCRE2 reads each as one character and
 * answers only between characters, so none can come; a test build counts it.
 * Return: 1 the columns are in @so and @eo, 0 not.
 */
static int answer_to_row(const RowSearch *x, const PCRE2_SIZE m[2], int *so, int *eo)
{
 if (x->to_row != NULL)
 {
  *so = x->to_row[m[0]];
  *eo = x->to_row[m[1]];
  if (*so == ROWFIND_NO_COLUMN || *eo == ROWFIND_NO_COLUMN)
  {
   g_violations++;
   return(0);
  }
  return(1);
 }
 *so = (int)m[0];
 *eo = (int)m[1];
 return(1);
}

/* What engine_match says. */
#define ENGINE_NONE   0   /* no match on this row from here */
#define ENGINE_MATCH  1   /* a match, its columns are the row's */
#define ENGINE_FAILED 2   /* the call was refused: the row cannot be searched */

/**
 * engine_match - The first match that starts at or after byte @pos.
 *
 * ^ is kept for the start of a line and $ for its end by the row's kind.  A
 * forward search that goes on from a hit has passed the start of the line,
 * so ^ is not there for it either: Change All of `^a` with nothing on "aab"
 * leaves "ab", as sed and Vim do, and `^.` takes one character, not the line.
 * A \b, \B, \< or \> at a start inside the row is judged with the character
 * before it: PCRE2 looks behind the start offset.
 * Return: ENGINE_MATCH a match, ENGINE_NONE none, ENGINE_FAILED refused.
 */
static int engine_match(RowfindCache *c, const RowSearch *x, int pos, int *so, int *eo)
{
 int flags = 0, rc;
 PCRE2_SIZE m[2];

 if (pos > 0 || !(x->kind & WPE_ROW_STARTS_LINE) || (x->how & WPE_ROWFIND_AFTER_HIT))
  flags |= PCRE2_NOTBOL;
 if (!(x->kind & WPE_ROW_ENDS_LINE))
  flags |= PCRE2_NOTEOL;
 rc = engine_exec(c, x, engine_column(x, pos), flags, m);
 if (rc < 0)
  return(ENGINE_FAILED);
 if (rc == 0 || !answer_to_row(x, m, so, eo))
 {
  *so = *eo = 0;
  return(ENGINE_NONE);
 }
 return(ENGINE_MATCH);
}

/* ---- what a hit may be ---- */

/** is_char_start - Is @p the first byte of a place of the row (a letter with
    its accents is one), or the row's end? */
static int is_char_start(const RowSearch *x, int p)
{
 return(e_utf8_place_floor(x->row, x->len, p) == p);
}

/** char_start_up - The first character start at or after @p. */
static int char_start_up(const RowSearch *x, int p)
{
 int f;

 if (p <= 0)
  return(0);
 if (p >= x->len)
  return(x->len);
 f = e_utf8_place_floor(x->row, x->len, p);
 if (f == p)
  return(p);
 return(e_utf8_place_end(x->row, f, x->len));
}

/** next_start_after - The first character start behind the byte @p. */
static int next_start_after(const RowSearch *x, int p)
{
 int f, n;

 if (p >= x->len)
  return(x->len + 1);
 f = e_utf8_place_floor(x->row, x->len, p);
 n = e_utf8_place_end(x->row, f, x->len);
 return(n > p ? n : p + 1);
}

/**
 * zero_width_ok - May an empty match at @so be a hit?
 *
 * Not at column 0 of a row that continues a line (that place is the end of
 * the row before, found there once), and not where the search starts when it
 * goes on from a hit, so a search never stands on one place.
 */
static int zero_width_ok(const RowSearch *x, int so, int from)
{
 if (so == 0 && !(x->kind & WPE_ROW_STARTS_LINE))
  return(0);
 return(so != from || !(x->how & WPE_ROWFIND_AFTER_HIT));
}

/**
 * hit_acceptable - Is the match [@so, @eo) a hit inside [@from, @to]?
 *
 * A regular expression that matches part of a place (a `.` that takes the
 * letter of a letter with its accent) has its hit widened to the whole place,
 * so it is found, and replaced, whole; a plain text that starts or ends
 * inside a place is no hit, as a plain e does not find an é typed as one
 * letter.  A match with no width inside a place is no hit.
 */
static int hit_acceptable(const RowSearch *x, int *so, int *eo, int from, int to)
{
 if (x->regex && *so != *eo)
 {
  *so = e_utf8_place_floor(x->row, x->len, *so);
  if (!is_char_start(x, *eo))
   *eo = e_utf8_place_end(x->row, e_utf8_place_floor(x->row, x->len, *eo), x->len);
 }
 if (*so < from || *eo > to)
  return(0);
 if (!is_char_start(x, *so) || !is_char_start(x, *eo))
  return(0);
 if (*so == *eo)
  return(zero_width_ok(x, *so, from));
 return(1);
}

/**
 * groups_keep - Keep what the groups took in the match just accepted.
 * @so, @eo: the match as the engine gave it; @hit: as it was widened.
 *
 * A group at an edge of the match takes what the hit was widened by, so that
 * `(.)` replaced by `$1` leaves a letter its accent.
 */
static void groups_keep(RowfindCache *c, const RowSearch *x, int so, int eo, const WpeRowHit *hit)
{
 const PCRE2_SIZE *m = pcre2_get_ovector_pointer(c->data);
 int n, count = (int)pcre2_get_ovector_count(c->data) - 1;
 WpeRowHit *g;

 if (count > WPE_ROWFIND_GROUPS)
  count = WPE_ROWFIND_GROUPS;
 g_groups.count = count;
 g_groups.at[0] = *hit;
 for (n = 1; n <= count; n++)
 {
  g = &g_groups.at[n];
  if (m[2 * n] == PCRE2_UNSET || !answer_to_row(x, m + 2 * n, &g->so, &g->eo) || g->so == g->eo)
  {
   g->so = g->eo = hit->so;
   continue;
  }
  if (g->so == so)
   g->so = hit->so;
  if (g->eo == eo)
   g->eo = hit->eo;
 }
}

/** wpe_rowfind_hit_follows - See we_rowfind.h. */
int wpe_rowfind_hit_follows(void)
{
 return(g_groups.follows);
}

/** wpe_rowfind_group - See we_rowfind.h. */
int wpe_rowfind_group(int n, WpeRowHit *group)
{
 if (n < 0 || n > g_groups.count)
  return(0);
 *group = g_groups.at[n];
 return(1);
}

/**
 * search_forward - The first hit in [@from, @to].
 *
 * After a match that is no hit the look goes on at the next character start,
 * so every start of the row is seen once, as a search by hand would.
 * Return: 1 when a hit was found, 0 none, -1 when the engine refused.
 */
static int search_forward(RowfindCache *c, const RowSearch *x, int from, int to, WpeRowHit *hit)
{
 int pos = from, so, eo, raw_so, raw_eo, answer;

 while (pos <= x->len && pos <= to)
 {
  answer = engine_match(c, x, pos, &so, &eo);
  if (answer == ENGINE_FAILED)
   return(-1);
  if (answer == ENGINE_NONE)
   break;
  if (so > to)
   break;
  raw_so = so;
  raw_eo = eo;
  if (hit_acceptable(x, &so, &eo, from, to))
  {
   hit->so = so;
   hit->eo = eo;
   groups_keep(c, x, raw_so, raw_eo, hit);
   g_groups.follows = (x->how & WPE_ROWFIND_AFTER_HIT) != 0;
   return(1);
  }
  pos = next_start_after(x, so);
 }
 return(0);
}

/* ---- the hits of a line, for a search backward ---- */

/** chain_open - Have @h be the chain of the look over @scope, empty when it was another's. */
static void chain_open(HitChain *h, const RowSearch *x, const WpeRowHit *scope)
{
 if (h->count > 0 && h->kind == x->kind && h->scope.so == scope->so && h->scope.eo == scope->eo)
  return;
 h->count = 0;
 h->stride = 1;
 h->kind = x->kind;
 h->scope = *scope;
}

/** chain_note - Hit number @nth of the look, found from column @at on, is @hit: keep it when it is one to keep. */
static void chain_note(HitChain *h, int nth, int at, const WpeRowHit *hit)
{
 int i;

 if (nth / h->stride != h->count || nth % h->stride != 0)
  return;
 if (h->count == ROWFIND_CHAIN_MARKS)
 {
  h->count /= 2;
  h->stride *= 2;
  for (i = 0; i < h->count; i++)
   h->marks[i] = h->marks[2 * i];
 }
 h->marks[h->count].at = at;
 h->marks[h->count].hit = *hit;
 h->count++;
}

/** hit_is_before - Does @hit end at or before @to?  An empty one at @to is not
    before it for a search that goes on from the hit there. */
static int hit_is_before(const RowSearch *x, const WpeRowHit *hit, int to)
{
 if (hit->so == to && (x->how & WPE_ROWFIND_AFTER_HIT))
  return(0);
 return(hit->eo <= to);
}

/** chain_mark_before - The last mark of @h whose hit is before @to, or -1. */
static int chain_mark_before(const HitChain *h, const RowSearch *x, int to)
{
 int i = h->count - 1;

 while (i >= 0 && !hit_is_before(x, &h->marks[i].hit, to))
  i--;
 return(i);
}

/**
 * search_backward - The last hit before @to of those a look forward over
 * @scope takes, from its start, none over another.
 *
 * What the user gets: going back stops at the very text going forward stops
 * at and Change All takes, a run of blanks whole and not its last blank.  A
 * hit that runs over @to is not taken, nor a part of it.
 *
 * Where a hit starts depends on every hit before it, so there is no place
 * near @to the look could start at.  It starts at the scope's start, and the
 * hits it kept on the way let the next search on the same text start near its
 * place.  A look the engine refused keeps nothing, so asking again gives the
 * same answer.
 * Return: 1 a hit, 0 none, -1 when the engine refused.
 */
static int search_backward(RowfindCache *c, HitChain *h, const RowSearch *x, const WpeRowHit *scope,
                           int to, WpeRowHit *hit)
{
 RowSearch look = *x;
 WpeRowHit next;
 HitGroups groups;
 int mark, nth, at, rc, found = 0;

 chain_open(h, x, scope);
 mark = chain_mark_before(h, x, to);
 if (mark < 0 && h->count > 0)
  return(0);                        /* the first hit of the scope is not before @to */
 nth = (mark < 0) ? 0 : mark * h->stride;
 at = (mark < 0) ? scope->so : h->marks[mark].at;
 for (;; nth++)
 {
  look.how = (nth > 0) ? WPE_ROWFIND_AFTER_HIT : 0;
  rc = search_forward(c, &look, at, scope->eo, &next);
  if (rc <= 0)
   break;
  chain_note(h, nth, at, &next);
  if (!hit_is_before(x, &next, to))
   break;
  *hit = next;
  groups = g_groups;                /* the look goes on past it */
  found = 1;
  at = next.eo;
 }
 if (rc < 0)
 {
  h->count = 0;
  return(-1);
 }
 if (found)
  g_groups = groups;
 return(found);
}

/* ---- the owner's calls ---- */

/**
 * meter_start - Begin the count of one call of wpe_rowfind_row on an engine
 * text of @eng_len bytes.
 */
static void meter_start(int eng_len)
{
 g_meter.cost = 0;
 g_meter.last = 0;
 g_meter.stopped = 0;
 g_meter.budget = WPE_ROWFIND_WORK_FIXED + WPE_ROWFIND_WORK_PER_BYTE * (uint64_t)eng_len;
}

/**
 * engine_give_back - After a call on a big engine text, give back the match
 * data and the JIT stack, which keep the frames of the largest call.  A call
 * on the same text as the last is one hit of a pass with more to come, and
 * allocating both again for every hit cost ten times the search.
 */
static void engine_give_back(RowfindCache *c, int eng_len)
{
 if (eng_len <= ROWFIND_BIG_TEXT)
  return;
 if (c->data != NULL)
  pcre2_match_data_free(c->data);
 c->data = NULL;
 jit_stack_release();
}

/**
 * row_prepare - Make ready to search the row in [*@from, *@to]: the engine,
 * the row's engine text in @x, and the two columns moved in to places.
 * Return: 1 ready, 0 nothing can be found there, -1 the Find text is no
 * expression.
 */
static int row_prepare(const FIND *fd, const unsigned char *row, int row_len, unsigned kind,
                       int *from, int *to, unsigned how, RowSearch *x)
{
 g_run_has_error = 0;
 if (fd->search[0] == '\0')
 {
  cache_clear(&g_cache);   /* no compile error of an earlier text speaks for this one */
  g_has_error = 0;
  return(0);
 }
 if (!cache_ensure(fd))
  return(-1);
 if (row_len < 0)
  row_len = 0;
 x->row = row;
 x->len = row_len;
 x->kind = kind;
 x->how = how;
 x->regex = (fd->sw & FIND_REGULAR) != 0;
 if (*from < 0)
  *from = 0;
 if (*to > row_len)
  *to = row_len;
 if (*from > *to)
  return(0);
 *from = char_start_up(x, *from);
 *to = e_utf8_place_floor(row, row_len, *to);
 if (*from > *to || !row_for_engine(&g_cache, row, row_len, x))
  return(0);
 meter_start(x->eng_len);
 return(1);
}

/** wpe_rowfind_row_back - See we_rowfind.h. */
int wpe_rowfind_row_back(const FIND *fd, const unsigned char *row, int row_len, unsigned kind,
                         const WpeRowHit *scope, int to, unsigned how, WpeRowHit *hit)
{
 RowSearch x;
 WpeRowHit in = *scope;
 int found = row_prepare(fd, row, row_len, kind, &in.so, &in.eo, how, &x);

 if (found <= 0)
  return(found);
 to = e_utf8_place_floor(row, x.len, to < in.eo ? to : in.eo);
 if (to < in.so)
  return(0);
 found = search_backward(&g_cache, &g_text.chain, &x, &in, to, hit);
 if (!(how & WPE_ROWFIND_SAME_TEXT))
  engine_give_back(&g_cache, x.eng_len);
 return(found);
}

/**
 * wpe_rowfind_row - See we_rowfind.h.
 *
 * A user sees the Find text found where it is a word, a character and a case
 * of its own, never inside an accented letter, never across the edge of a
 * block, and `^` and `$` only at the ends of a line.  An empty Find text
 * finds nothing, and neither does a row too long, or memory too short, to
 * make the text the engine reads of it.  A text that needs more steps or more
 * memory than the bound allows is -1 with its sentence, never "no hit".
 */
int wpe_rowfind_row(const FIND *fd, const unsigned char *row, int row_len,
                    unsigned kind, int from, int to, unsigned how, WpeRowHit *hit)
{
 RowSearch x;
 int found = row_prepare(fd, row, row_len, kind, &from, &to, how, &x);

 if (found <= 0)
  return(found);
 found = search_forward(&g_cache, &x, from, to, hit);
 if (!(how & WPE_ROWFIND_SAME_TEXT))
  engine_give_back(&g_cache, x.eng_len);
 return(found);
}

/**
 * wpe_rowfind_error - The words that say why the last call answered -1, or
 * why the last Find text did not compile, for the status row.
 * Return: the sentence, or NULL when the last call worked.
 */
const char *wpe_rowfind_error(void)
{
 if (g_run_has_error)
  return(g_run_error);
 return(g_has_error && g_cache.failed ? g_error : NULL);
}

/**
 * wpe_rowfind_engine_pattern - The text the engine is compiled from for the
 * Find text of @fd: escaped when it is a plain text, with its stand-ins and,
 * with Case sensitive off, its fold.
 * Return: the text, valid until the next call of the owner; NULL when the
 * text is refused or does not compile.
 *
 * Read only, for the test: its reference runs the engine itself and must read
 * the same pattern, which has its own rows.
 */
const char *wpe_rowfind_engine_pattern(const FIND *fd)
{
 if (fd->search[0] == '\0' || !cache_ensure(fd))
  return(NULL);
 return(g_cache.pattern);
}

/**
 * wpe_rowfind_release - Free what the owner keeps: the compiled search, the
 * engine's text of the last row and the JIT stack.  The editor calls it once
 * when it ends.
 */
void wpe_rowfind_release(void)
{
 cache_clear(&g_cache);
 text_release(&g_text);
 jit_stack_release();
 g_has_error = 0;
 g_run_has_error = 0;
 g_resume.valid = 0;
}

/**
 * wpe_rowfind_text_place - Give a place in the text its one name.
 * @y, @x: a row and a byte column; @row_len and @kind are the row's.
 *
 * The end of a row that continues a line and the start of the next row are
 * one place in the text.  Its name is the second one, so a cursor that the
 * rewrap of an insertion moved from one to the other still stands on the
 * place the last hit left it on.
 */
void wpe_rowfind_text_place(int *y, int *x, int row_len, unsigned kind)
{
 if (!(kind & WPE_ROW_ENDS_LINE) && *x >= row_len)
 {
  *y += 1;
  *x = 0;
 }
}

/** wpe_rowfind_note_resume - Remember the place a hit left the cursor at. */
void wpe_rowfind_note_resume(int y, int x, int backward)
{
 g_resume.valid = 1;
 g_resume.y = y;
 g_resume.x = x;
 g_resume.backward = backward != 0;
}

/**
 * wpe_rowfind_resumes_at - Does a search from this place go on from a hit?
 *
 * Search Again from where the last hit left the cursor does not find an
 * empty hit on that place again.  The note says only where the hit left the
 * cursor: a cursor that moved away and came back stands there again, so the
 * caller forgets the note when the cursor moves by other means than the
 * search, if the empty hit there is to be found again.
 */
int wpe_rowfind_resumes_at(int y, int x, int backward)
{
 return(g_resume.valid && g_resume.y == y && g_resume.x == x &&
        g_resume.backward == (backward != 0));
}

/** wpe_rowfind_forget_resume - A miss or a new dialog ends "from a hit". */
void wpe_rowfind_forget_resume(void)
{
 g_resume.valid = 0;
}

#ifdef WPE_ROWFIND_TEST_HOOKS
/* ---- what the tests read ---- */

unsigned long wpe_rowfind_test_reads(void)
{
 return(g_text.reads);
}

unsigned long long wpe_rowfind_test_cost(void)
{
 return(g_meter.cost);
}

void wpe_rowfind_test_limits(unsigned heap_kib, unsigned depth, unsigned long jit_stack_bytes)
{
 g_test_heap_kib = heap_kib;
 g_test_depth = depth;
 g_test_jit_stack = jit_stack_bytes;
}

int wpe_rowfind_test_jit(void)
{
 return(g_cache.jit);
}

const char *wpe_rowfind_test_pcre2_text(const FIND *fd)
{
 if (fd->search[0] == '\0' || !cache_ensure(fd))
  return(NULL);
 return(g_cache.pcre2_text);
}

int wpe_rowfind_test_splits_wide(void)
{
 return(engine_splits_wide());
}

void wpe_rowfind_test_held(int *match_data, int *jit_stack)
{
 *match_data = g_cache.data != NULL;
 *jit_stack = g_jit_stack != NULL;
}

int wpe_rowfind_test_violations(void)
{
 return(g_violations);
}

const char *wpe_rowfind_test_sentence_of(int rc)
{
 static char words[ROWFIND_ERROR_MAX];

 return(engine_sentence(rc, words, sizeof(words)));
}
#endif
