/* we_rowfind.c -- the one owner of a search over a row.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   What this file decides, for the Find text of the Find, Replace, Change All
   and Grep dialogs, on one row of text:

   - what the engine sees: always the whole row, never a cut of it, so that
     a word boundary at the edge of a block or of the search's start looks at
     the byte beside it;
   - where a hit may start and end: on a character start of the editor's
     UTF-8 text, inside the scope [from, to];
   - what a case, a word and an empty hit are: "Case sensitive" off is the
     owner's own fold (we_rowfind_fold.h), one character for one character,
     written into the Find text and into the row the engine reads, and never
     asked of the engine; a word byte is a letter, a digit, `_` or any byte
     from 0x80; and an empty match (`^`, `$`, `x*`) is a position that is
     found once;
   - what a row is: ^ matches at the start of a line and $ at its end, and
     a line longer than Max. Columns is several rows.

   A plain text is escaped and goes through the same engine, so the rules are
   the same with and without "Regular expression".

   The engine reads a row one way only.  A byte that is no UTF-8 (a Latin-1
   file under a UTF-8 locale) is one character of its own to Find, as it is one
   glyph on the screen: before the engine sees the Find text or a row, the
   owner stands a code point of its own in for each such glyph
   (WPE_ROWFIND_STANDIN_BASE), and maps the engine's columns back to the
   row's.  So there is no second engine, no switch of the locale and no
   difference between a system whose engine refuses such a byte, one that
   faults on it and one that matches it as itself.

   With "Case sensitive" off the same one function (engine_glyph) writes the
   fold of every character into the Find text and into the row, and the
   engine is compiled case-sensitively on every system.  A character whose
   fold has another number of bytes (the dotted capital I, the Kelvin sign)
   moves the engine's columns, and the same column tables that bring the
   stand-ins back bring those back. */

#include <ctype.h>
#include <langinfo.h>
#include <limits.h>
#include <regex.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "we_rowfind.h"
#include "we_rowfind_fold.h"
#include "we_utf8.h"

/* The two flag sets of the owner's compile must not depend on the case bit:
   the engine never folds.  Every one of the eight combinations of the three
   option bits is pinned to its exact value, so a flag ORed on for any of
   them (a case flag included) fails the build. */
#define ROWFIND_CFLAGS_WORD(bits) \
 (REG_EXTENDED | (((bits) & FIND_REGULAR) ? WPE_REGEX_WORD_ESCAPES : 0))
typedef char rowfind_cflags_are_pinned[
 (WPE_ROWFIND_CFLAGS(0) == REG_EXTENDED &&
  WPE_ROWFIND_CFLAGS(FIND_CASE_SENSITIVE) == REG_EXTENDED &&
  WPE_ROWFIND_CFLAGS(FIND_WHOLE_WORDS) == REG_EXTENDED &&
  WPE_ROWFIND_CFLAGS(FIND_CASE_SENSITIVE | FIND_WHOLE_WORDS) == REG_EXTENDED &&
  WPE_ROWFIND_CFLAGS(FIND_REGULAR) == ROWFIND_CFLAGS_WORD(FIND_REGULAR) &&
  WPE_ROWFIND_CFLAGS(FIND_REGULAR | FIND_CASE_SENSITIVE) == ROWFIND_CFLAGS_WORD(FIND_REGULAR) &&
  WPE_ROWFIND_CFLAGS(FIND_REGULAR | FIND_WHOLE_WORDS) == ROWFIND_CFLAGS_WORD(FIND_REGULAR) &&
  WPE_ROWFIND_CFLAGS(FIND_COMPILE_BITS) == ROWFIND_CFLAGS_WORD(FIND_REGULAR)) ? 1 : -1];

#if WPE_ROWFIND_HAS_LOCALES
#define WPE_ROWFIND_LOCALES 1
#include <locale.h>
#endif

/* Only the BSDs' and macOS's multibyte engines have REG_ILLSEQ; the owner
   never hands them a byte that would earn it, and the name is here so that
   ROWFIND_BAD_ANSWER below is checked against it.  Where the name does not
   exist no answer is it. */
#ifndef REG_ILLSEQ
#define REG_ILLSEQ (-1)
#endif

/* The answer the owner gives itself when the engine reports a match outside
   the range it was given.  No REG_* code is this large (glibc's are 0 to 16,
   BSD's up to 256, REG_ILLSEQ is 17 or the fallback -1 above), so it is never
   taken for the engine's own; the check below fails the build if one is. */
#define ROWFIND_BAD_ANSWER 0x4000

/* The answer the owner gives itself when an engine that reads bytes matched,
   but the match starts or ends inside what it was given for one glyph of the
   row (the fold of a character whose fold changes its length).  A bytes
   engine does not know the glyph, so this is its ordinary answer: no hit
   there, and the search goes on at the next character start. */
#define ROWFIND_INSIDE_GLYPH 0x4001
typedef char rowfind_bad_answer_is_new[
 (ROWFIND_BAD_ANSWER != REG_NOMATCH && ROWFIND_BAD_ANSWER != REG_ESPACE &&
  ROWFIND_BAD_ANSWER != REG_ILLSEQ && ROWFIND_BAD_ANSWER != 0 &&
  ROWFIND_INSIDE_GLYPH != REG_NOMATCH && ROWFIND_INSIDE_GLYPH != REG_ESPACE &&
  ROWFIND_INSIDE_GLYPH != REG_ILLSEQ && ROWFIND_INSIDE_GLYPH != 0) ? 1 : -1];

/* The sentences Find says when the owner refuses a text the engine is
   measured to crash on (see we_rowfind.h); under 70 columns. */
#define ROWFIND_UNSAFE_GROUP_SENTENCE \
 "\\b \\B \\< \\> beside | can crash this system's regex: search refused"
#define ROWFIND_UNSAFE_ESCAPE_SENTENCE \
 "\\b \\B \\< \\> can crash this system's regex: search refused"

/* The sentence Find says for a back-reference beside `|` (or a misplaced ^ or
   $) on a system whose engine does back-references only in a basic
   expression; under 70 columns. */
#define ROWFIND_NO_BACKREF_SENTENCE \
 "\\1 to \\9 beside | not supported by this system's regex: refused"

/* The sentence Find says for \b or \B on a system whose engine has neither;
   under 70 columns. */
#define ROWFIND_NO_BOUND_SENTENCE \
 "\\b and \\B are not supported by this system's regex: refused"

/* The sentence Find says for a \b with no word character certain beside it,
   or a \B, on a system whose engine has only the word edges \< and \>;
   under 70 columns. */
#define ROWFIND_NO_EDGE_SENTENCE \
 "\\b needs a word character next to it, \\B is not supported: refused"

/* The sentence Find says when an engine that loses the text before a start
   cannot be given it for this Find text: a `)` with no `(`, a lone backslash
   at the end, or a back-reference \9 (see pattern_with_context). */
#define ROWFIND_NO_CONTEXT_SENTENCE \
 "\\b \\B \\< \\> with a lone ) or \\9 not supported here: refused"

/* The sentence Find says for a bracket that would need more than
   WPE_ROWFIND_BRACKET_LISTED_MAX folds added with Case sensitive off; under
   70 columns. */
#define ROWFIND_BRACKET_TOO_WIDE_SENTENCE \
 "a [...] has too many letters to fold: turn Case sensitive on"

/* The case classes a bracket may name, and the least a bracket is: `[`, one
   member and `]`. */
#define ROWFIND_CLASS_UPPER "[:upper:]"
#define ROWFIND_CLASS_LOWER "[:lower:]"
#define ROWFIND_CLASS_LEN 9
#define ROWFIND_BRACKET_MIN_BYTES 3

/* What bracket_missing_folds answers besides a count. */
#define ROWFIND_BRACKET_UNCOMPILED (-1)   /* the engine does not compile the bracket */
#define ROWFIND_BRACKET_NO_MEMORY  (-2)

/* What pattern_for_engine answers when the owner refuses the text itself
   (not regcomp's code): the sentence is in the cache's error. */
#define ROWFIND_PATTERN_REFUSED (-1)

/* The character the context expression takes before the start: any one
   character a row can hold.  A row never holds its line break, so the bracket
   leaves it out (the real byte, 0x0A), and a NUL is taken like any other. */
#define ROWFIND_CONSUMER "[^\n]"
#define ROWFIND_CONSUMER_LEN 4

/* A copy of the row from a start that begins with a NUL would be an empty
   string to the engine, so the copy path writes this byte (a non-word byte
   that is not a line break) in its place for the character before a start. */
#define ROWFIND_NUL_STAND_IN 0x01

/* The groups the context call asks for.  The owner reads two: the whole match
   and group 1, the hit itself.  But glibc's regexec answers "no match" for a
   back-reference \k when 2 <= nmatch <= k (measured: "(a)(b)\2" on "abb" fails
   with nmatch 2 and matches with 0, 1 or 3), and the wrapping group shifts the
   text's \1 to \9 up to \2 to \10, so the call asks for group 10 as well:
   nmatch 11 is the least that is right for every back-reference a text can
   hold. */
#define ROWFIND_CONTEXT_GROUPS 11

/* The first byte that is part of a word whatever the locale says: a letter
   beyond ASCII is a word letter, as it was in the Latin-1 locale of the
   original. */
#define WORD_BYTE_HIGH 0x80

#define ROWFIND_WINDOW_FIRST 16     /* bytes a backward search looks at first */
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
   gained are in it: a bracket gains at most WPE_ROWFIND_BRACKET_LISTED_MAX
   characters (a few kilobytes), so a text of a few dozen brackets stays far
   under this, and a text that would pass it is refused as the engine refuses
   what is too big. */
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

/* The one compiled search the owner keeps, keyed by the text and the three
   option bits. */
typedef struct {
 int valid;                         /* text and bits below are what is compiled (or refused) */
 char text[E_FIND_TEXT_MAX + 1];
 unsigned bits;
 int utf8_process;                  /* the process codeset was UTF-8 when it was compiled */
 int reads_utf8;                    /* the engine reads UTF-8 characters: stand-ins are in use */
 int failed;                        /* the engine refused the text */
 int compiled;
 int needs_context;                 /* the engine must be handed the character before a start */
 int ctx_compiled;                  /* ctx_re holds the context expression */
 int cflags;
 int folds;                         /* Case sensitive is off: the owner folds both texts */
 char *pattern;                     /* the Find text as the engine reads it (grown, freed by cache_clear) */
#ifdef WPE_ROWFIND_LOCALES
 locale_t ctype;                    /* ctype to run the engine under, or 0 for the process's */
#endif
 regex_t re;
 regex_t ctx_re;                    /* ROWFIND_CONSUMER "(" pattern ")", when needs_context */
} RowfindCache;

/* The last row the owner made an engine text of, and what it made.  A
   backward search calls the owner once for each hit of one row, so the row
   is compared with the saved copy (a memcmp) instead of being read again. */
typedef struct {
 int valid;                         /* src holds the row eng, to_engine and to_row were made from */
 int eng_is_row;                    /* the engine reads the row itself: eng is not used */
 int has_columns;                   /* a glyph changed its number of bytes: to_engine and to_row are made */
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
} EngineText;

static RowfindCache g_cache;
static int g_context_builds;        /* context expressions compiled since the start */
static EngineText g_text;
static char g_error[ROWFIND_ERROR_MAX];
static int g_has_error;
#ifndef WPE_ROWFIND_STARTEND
static char *g_scratch;
static size_t g_scratch_size;
#endif

/* Where the last hit left the cursor. */
static struct { int valid, y, x, backward; } g_resume;

/* What one search over one row works on. */
typedef struct {
 const unsigned char *row;
 int len;
 unsigned kind;
 unsigned how;
 int words;
 const unsigned char *eng;          /* what the engine reads: the row, or its folded and stand-in text */
 int eng_len;
 const int *to_engine;              /* NULL when the engine's columns are the row's */
 const int *to_row;
 int reads_bytes;                   /* the engine reads bytes: it may answer inside a glyph */
} RowSearch;

/* ---- the ctype the engine runs under ---- */

/**
 * process_codeset_is_utf8 - Does the process's own locale say UTF-8?
 *
 * The editor's text is UTF-8 in every locale; the engine reads characters by
 * the locale it runs under, so when the process runs under another codeset
 * the owner runs the engine under a UTF-8 ctype of its own where the system
 * has the calls, and reads bytes where it has not.
 */
static int process_codeset_is_utf8(void)
{
 const char *cs = nl_langinfo(CODESET);

 return(cs != NULL && (strcasecmp(cs, "UTF-8") == 0 || strcasecmp(cs, "UTF8") == 0));
}

#ifdef WPE_ROWFIND_LOCALES
static locale_t g_utf8_ctype;
static int g_ctype_probed;

/** probe_ctypes - Make the UTF-8 ctype once; 0 where a system has none. */
static void probe_ctypes(void)
{
 if (g_ctype_probed)
  return;
 g_ctype_probed = 1;
/* A UTF-8 ctype is made only where the engine reads characters under it
   (WPE_HAS_REGEX_MULTIBYTE, measured by configure: OpenBSD has a C.UTF-8
   locale and a single-byte engine).  Without it the engine runs under the
   process's own ctype and the owner keeps a hit to whole characters itself.
   The test builds a system that has none. */
#if WPE_HAS_REGEX_MULTIBYTE && !defined(WPE_ROWFIND_NO_UTF8_CTYPE)
 g_utf8_ctype = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
 if (g_utf8_ctype == (locale_t)0)
  g_utf8_ctype = newlocale(LC_CTYPE_MASK, "en_US.UTF-8", (locale_t)0);
#endif
}

/**
 * ctype_enter - Run what follows under @loc, when there is one.
 * @prev: receives what ctype_leave puts back.
 * Return: 1 when the thread's locale was changed.
 */
static int ctype_enter(locale_t loc, locale_t *prev)
{
 if (loc == (locale_t)0)
  return(0);
 *prev = uselocale(loc);
 return(1);
}

/** ctype_leave - Put back the locale ctype_enter replaced. */
static void ctype_leave(int entered, locale_t prev)
{
 if (entered)
  uselocale(prev);
}
#endif

/* ---- the compiled search ---- */

/** cache_clear - Free the compiled engine and its context expression; the text stays unset. */
static void cache_clear(RowfindCache *c)
{
 if (c->compiled)
  regfree(&c->re);
 if (c->ctx_compiled)
  regfree(&c->ctx_re);
 free(c->pattern);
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

/** error_note - Keep regerror's words for the compile that failed. */
static void error_note(int rc, const regex_t *re)
{
 regerror(rc, re, g_error, sizeof(g_error));
 g_has_error = 1;
}

/** refusal_note - Keep the owner's own sentence for a text it did not compile. */
static void refusal_note(const char *sentence)
{
 snprintf(g_error, sizeof(g_error), "%s", sentence);
 g_has_error = 1;
}

/** pattern_failed_note - Keep the engine's words for "no memory" when the owner could not make the text. */
static void pattern_failed_note(void)
{
 regex_t none;

 memset(&none, 0, sizeof(none));
 error_note(REG_ESPACE, &none);
}

/* ---- what the owner refuses: the text, read as an extended expression ---- */

#define ERE_PLAIN  0   /* nothing the refusal looks for */
#define ERE_BOUND  1   /* \b \B \< or \> */
#define ERE_ALT    2   /* an alternation bar */
#define ERE_OPEN   3   /* a ( that opens a group */
#define ERE_CLOSE  4   /* a ) outside a bracket and not escaped */
#define ERE_BACKREF 5  /* \1 to \9 */
#define ERE_TRAILING 6 /* a backslash that ends the text */

/* FreeBSD's (and, by its sources, NetBSD's and macOS's) libc also spell the
   start and the end of a word as bracket expressions; they reach the same
   engine code as \< and \>, so they count as word-boundary escapes. */
#define ERE_WORD_START "[[:<:]]"
#define ERE_WORD_END   "[[:>:]]"
#define ERE_WORD_EDGE_LEN 7

/**
 * ere_skip_bracket - Step over a bracket expression.
 * @p: points at the `[`.
 * Return: the byte after the closing `]`, or the terminating zero when the
 * bracket is not closed (regcomp refuses such a text anyway).
 *
 * A `]` right after `[` or `[^` is a member; `[:name:]`, `[=x=]` and `[.x.]`
 * are one member each; a backslash inside is a plain character.
 */
static const char *ere_skip_bracket(const char *p)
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

/**
 * ere_next - Read one piece of an extended expression.
 * @p: where to read, not at the terminating zero.
 * @kind: receives ERE_BOUND for a word-boundary escape (or [[:<:]], [[:>:]]), ERE_ALT for an
 * unescaped bar outside a bracket, ERE_OPEN and ERE_CLOSE for an unescaped
 * parenthesis outside a bracket, ERE_BACKREF for \1 to \9, ERE_TRAILING for a
 * backslash that ends the text, else ERE_PLAIN.
 * Return: where the next piece starts.
 *
 * A backslash and the byte after it are one piece, so an escaped backslash
 * (`\\`) is not the start of an escape, and `\|` is a bar that is no
 * alternation; a backslash before the end stops the text.
 */
static const char *ere_next(const char *p, int *kind)
{
 *kind = ERE_PLAIN;
 if (strncmp(p, ERE_WORD_START, ERE_WORD_EDGE_LEN) == 0 ||
     strncmp(p, ERE_WORD_END, ERE_WORD_EDGE_LEN) == 0)
 {
  *kind = ERE_BOUND;
  return(p + ERE_WORD_EDGE_LEN);
 }
 if (*p == '[')
  return(ere_skip_bracket(p));
 if (*p == '\\')
 {
  if (p[1] == '\0')
  {
   *kind = ERE_TRAILING;
   return(p + 1);
  }
  if (strchr("bB<>", p[1]) != NULL)
   *kind = ERE_BOUND;
  else if (p[1] >= '1' && p[1] <= '9')
   *kind = ERE_BACKREF;
  return(p + 2);
 }
 if (*p == '|')
  *kind = ERE_ALT;
 else if (*p == '(')
  *kind = ERE_OPEN;
 else if (*p == ')')
  *kind = ERE_CLOSE;
 return(p + 1);
}

/** ere_has - Does the expression @text hold a piece of @want outside brackets? */
static int ere_has(const char *text, int want)
{
 const char *p = text;
 int kind;

 while (*p != '\0')
 {
  p = ere_next(p, &kind);
  if (kind == want)
   return(1);
 }
 return(0);
}

/** ere_has_boundary_escape - Is there a \b, \B, \< or \> in the expression? */
static int ere_has_boundary_escape(const char *text)
{
 return(ere_has(text, ERE_BOUND));
}

/** ere_has_alternation - Is there an alternation bar in the expression? */
static int ere_has_alternation(const char *text)
{
 return(ere_has(text, ERE_ALT));
}

/**
 * wpe_rowfind_refuses_when - Would Find refuse @text, given what the engine is
 * measured to survive?
 * @group_safe: the engine survives an escape beside an alternation.
 * @boundary_safe: the engine survives an escape at all.
 *
 * A user searching on a system whose C library crashes on such a pattern gets
 * a sentence instead of a dead editor.  Only a regular expression is refused;
 * a plain text has its backslashes escaped and never reaches this.
 * Return: 0 the text may go to the engine, else WPE_ROWFIND_REFUSES_ESCAPE or
 * WPE_ROWFIND_REFUSES_GROUP.
 */
int wpe_rowfind_refuses_when(const char *text, unsigned sw, int group_safe, int boundary_safe)
{
 if (!(sw & FIND_REGULAR))
  return(0);
 if (!boundary_safe && ere_has_boundary_escape(text))
  return(WPE_ROWFIND_REFUSES_ESCAPE);
 if (!group_safe && ere_has_boundary_escape(text) && ere_has_alternation(text))
  return(WPE_ROWFIND_REFUSES_GROUP);
 return(0);
}

/* ---- an extended expression said as a basic one (back-references) ---- */

/* The longest basic spelling of one byte of an extended expression: `+` is
   `\{1,\}`, six bytes. */
#define BRE_SPELLING_MAX 6

/** bre_put - Append @s to the basic expression being made.
 * @o: the length so far, moved on.
 * Return: 0 done, -1 the buffer is too small (nothing is lost, the caller stops). */
static int bre_put(char *out, size_t cap, size_t *o, const char *s)
{
 size_t n = strlen(s);

 if (*o + n + 1 > cap)
  return(-1);
 memcpy(out + *o, s, n + 1);
 *o += n;
 return(0);
}

/** bre_put_byte - Append one byte, as bre_put. */
static int bre_put_byte(char *out, size_t cap, size_t *o, char ch)
{
 char s[2];

 s[0] = ch;
 s[1] = '\0';
 return(bre_put(out, cap, o, s));
}

/** bre_escape - Say an escape of an extended expression as a basic one.
 * @p: points at the backslash, not at the end.
 * Return: 0 done, -1 the buffer is too small.
 *
 * `\(` `\)` `\{` `\}` `\+` `\?` `\|` are the plain characters in an extended
 * expression and so are `(` `)` `{` `}` `+` `?` `|` in a basic one; every
 * other escape (`\1`, `\.`, `\[`, `\<`, `\w`) means the same in both. */
static int bre_escape(const char *p, char *out, size_t cap, size_t *o)
{
 if (strchr("(){}+?|", p[1]) != NULL && p[1] != '\0')
  return(bre_put_byte(out, cap, o, p[1]));
 if (bre_put_byte(out, cap, o, '\\') != 0)
  return(-1);
 return(p[1] != '\0' ? bre_put_byte(out, cap, o, p[1]) : 0);
}

/** bre_interval - Say an interval `{m,n}` of an extended expression as `\{m,n\}`.
 * @p: points at the `{`, which a digit follows.
 * @end: receives where the text goes on.
 * Return: 0 done, -1 the buffer is too small, -2 the interval is not closed. */
static int bre_interval(const char *p, const char **end, char *out, size_t cap, size_t *o)
{
 const char *q = p + 1;

 while (*q != '\0' && *q != '}')
  q++;
 if (*q == '\0')
  return(-2);
 if (bre_put(out, cap, o, "\\{") != 0)
  return(-1);
 for (p++; p < q; p++)
  if (bre_put_byte(out, cap, o, *p) != 0)
   return(-1);
 *end = q + 1;
 return(bre_put(out, cap, o, "\\}"));
}

/** bre_piece - Say one piece of an extended expression as a basic one.
 * @p: where to read; @opens: 1 when the last piece opened a group.
 * @end: receives where the text goes on.
 * Return: 0 done, WPE_ROWFIND_ERE_TO_BRE_REFUSED when a basic expression
 * cannot say it, -1 the buffer is too small. */
static int bre_piece(const char *text, const char *p, const char **end, int opens, char *out,
                     size_t cap, size_t *o)
{
 int rc;

 *end = p + 1;
 if (*p == '[')
 {
  const char *q = ere_skip_bracket(p);
  char save[2];

  *end = q;
  for (; p < q; p++)
  {
   save[0] = *p;
   save[1] = '\0';
   if (bre_put(out, cap, o, save) != 0)
    return(-1);
  }
  return(0);
 }
 if (*p == '\\')
 {
  *end = p[1] != '\0' ? p + 2 : p + 1;
  return(bre_escape(p, out, cap, o));
 }
 switch (*p)
 {
 case '(':
  return(bre_put(out, cap, o, "\\("));
 case ')':
  return(bre_put(out, cap, o, "\\)"));
 case '+':
  return(bre_put(out, cap, o, "\\{1,\\}"));
 case '?':
  return(bre_put(out, cap, o, "\\{0,1\\}"));
 case '|':
  return(WPE_ROWFIND_ERE_TO_BRE_REFUSED);
 case '^':
  if (p != text && !opens)
   return(WPE_ROWFIND_ERE_TO_BRE_REFUSED);
  break;
 case '$':
  if (p[1] != '\0' && p[1] != ')')
   return(WPE_ROWFIND_ERE_TO_BRE_REFUSED);
  break;
 case '{':
  if (p[1] >= '0' && p[1] <= '9')
  {
   rc = bre_interval(p, end, out, cap, o);
   return(rc == -2 ? WPE_ROWFIND_ERE_TO_BRE_REFUSED : rc);
  }
  break;
 default:
  break;
 }
 return(bre_put_byte(out, cap, o, *p));
}

/**
 * wpe_rowfind_ere_to_bre - Say an extended regular expression as the basic
 * one that means the same, group for group.
 * @ere: the expression the user's Find text became.
 * @out, @cap: where the basic expression goes, and its size; BRE_SPELLING_MAX
 * bytes for each byte of @ere and the end are always enough.
 * Return: 0 done, WPE_ROWFIND_ERE_TO_BRE_REFUSED when a basic expression cannot
 * say it (an alternation, a `^` that is not at the start of the text or of a
 * group, a `$` that is not at the end of the text or of a group, an interval
 * that is not closed), -1 @out is too small.
 *
 * FreeBSD's and OpenBSD's engines do back-references only in a basic
 * expression, so a Find like `(a)(b)\2` or `(\w+) \1` finds its match there
 * when it is compiled this way.  The groups keep their numbers, so `\1` to
 * `\9` mean what the user wrote.  Brackets are copied as they are.
 */
int wpe_rowfind_ere_to_bre(const char *ere, char *out, size_t cap)
{
 const char *p = ere;
 size_t o = 0;
 int opens = 0, rc;

 if (cap == 0)
  return(-1);
 out[0] = '\0';
 while (*p != '\0')
 {
  const char *next;

  rc = bre_piece(ere, p, &next, opens, out, cap, &o);
  if (rc != 0)
   return(rc);
  opens = (*p == '(');
  p = next;
 }
 return(0);
}

/** bre_sayable - Can a basic expression say the extended expression @text? */
static int bre_sayable(const char *text)
{
 size_t cap = BRE_SPELLING_MAX * strlen(text) + 1;
 char *bre = malloc(cap);
 int rc;

 if (bre == NULL)
  return(1);
 rc = wpe_rowfind_ere_to_bre(text, bre, cap);
 free(bre);
 return(rc == 0);
}

/* ---- the class escapes said as POSIX brackets ---- */

/* The longest bracket spelling of one escape, `[^[:alnum:]_]` (13 bytes), for
   the 2 bytes of `\W`: 7 bytes for each byte of the expression is enough. */
#define CLASS_SPELLING_MAX 7

/** class_bracket - The POSIX bracket for the class escape \@letter, or NULL when it is none. */
static const char *class_bracket(char letter)
{
 switch (letter)
 {
 case 'w':
  return("[[:alnum:]_]");
 case 'W':
  return("[^[:alnum:]_]");
 case 's':
  return("[[:space:]]");
 case 'S':
  return("[^[:space:]]");
 default:
  return(NULL);
 }
}

/** bre_copy - Append the bytes from @from up to @to. Return: 0 done, -1 the buffer is too small. */
static int bre_copy(const char *from, const char *to, char *out, size_t cap, size_t *o)
{
 for (; from < to; from++)
  if (bre_put_byte(out, cap, o, *from) != 0)
   return(-1);
 return(0);
}

/**
 * wpe_rowfind_ere_expand_classes - Say \w \W \s \S of an extended expression
 * as the POSIX brackets that mean the same.
 * @ere: the expression the user's Find text became.
 * @out, @cap: where the result goes; CLASS_SPELLING_MAX bytes for each byte of
 * @ere and the end are always enough.
 * Return: 0 done, -1 @out is too small.
 *
 * FreeBSD's engine refuses these escapes and OpenBSD's takes each for its
 * letter (a Find for `\w+` looks for a "w"), so a user's Find with one finds
 * its text there when it is compiled this way.  A bracket expression is
 * copied as it is: a backslash in it is a plain character in the engines that
 * have the escapes too, so `[\w]` stays a backslash and a "w".
 */
int wpe_rowfind_ere_expand_classes(const char *ere, char *out, size_t cap)
{
 const char *p = ere;
 size_t o = 0;

 if (cap == 0)
  return(-1);
 out[0] = '\0';
 while (*p != '\0')
 {
  const char *next, *spelling = NULL;
  int kind, rc;

  if (*p == '\\' && p[1] != '\0')
  {
   spelling = class_bracket(p[1]);
   next = p + 2;
  }
  else
   next = ere_next(p, &kind);
  if (spelling != NULL)
   rc = bre_put(out, cap, &o, spelling);
  else
   rc = bre_copy(p, next, out, cap, &o);
  if (rc != 0)
   return(-1);
  p = next;
 }
 return(0);
}

/** ere_has_class_escape - Is there a \w, \W, \s or \S outside brackets in the expression? */
static int ere_has_class_escape(const char *text)
{
 const char *p = text;
 int kind;

 while (*p != '\0')
 {
  if (*p == '\\' && p[1] != '\0' && class_bracket(p[1]) != NULL)
   return(1);
  if (*p == '\\' && p[1] != '\0')
   p += 2;
  else
   p = ere_next(p, &kind);
 }
 return(0);
}

/** ere_has_word_edge_b - Is there a \b or \B outside brackets in the expression? */
static int ere_has_word_edge_b(const char *text)
{
 const char *p = text;
 int kind;

 while (*p != '\0')
 {
  if (*p == '\\' && (p[1] == 'b' || p[1] == 'B'))
   return(1);
  if (*p == '\\' && p[1] != '\0')
   p += 2;
  else
   p = ere_next(p, &kind);
 }
 return(0);
}

/* ---- \b and \B said as the word edges \< and \> ---- */

#define WORD_UNKNOWN 0   /* a piece that may or may not be a word character */
#define WORD_YES     1   /* a piece that is always one letter, digit or _ */
#define WORD_NO      2   /* a piece that is never one */

/** word_ascii - The class of one ASCII byte: WORD_YES for a letter, digit or _. */
static int word_ascii(unsigned char c)
{
 if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
  return(WORD_YES);
 return(c < WORD_BYTE_HIGH ? WORD_NO : WORD_UNKNOWN);
}

/** word_class_name - The class of the bracket class `[:name:]` of @len bytes at @p. */
static int word_class_name(const char *p, size_t len)
{
 static const char *const words[] = { "alnum", "alpha", "digit", "upper", "lower", NULL };
 static const char *const others[] = { "space", "blank", NULL };
 int i;

 for (i = 0; words[i] != NULL; i++)
  if (strlen(words[i]) == len && strncmp(p, words[i], len) == 0)
   return(WORD_YES);
 for (i = 0; others[i] != NULL; i++)
  if (strlen(others[i]) == len && strncmp(p, others[i], len) == 0)
   return(WORD_NO);
 return(WORD_UNKNOWN);
}

/** word_range_ok - Is the range `x-y` at @p (3 bytes) made only of word characters? */
static int word_range_ok(const char *p)
{
 return((p[0] >= 'a' && p[2] <= 'z' && p[0] <= p[2]) ||
        (p[0] >= 'A' && p[2] <= 'Z' && p[0] <= p[2]) ||
        (p[0] >= '0' && p[2] <= '9' && p[0] <= p[2]));
}

/**
 * word_bracket_class - Is every member of the bracket expression @p..@q a word
 * character (WORD_YES), none of them one (WORD_NO), or can it be either?
 * @p points at the `[`, @q behind the closing `]`.  A negated bracket is
 * known only as the complement of the word characters.
 */
static int word_bracket_class(const char *p, const char *q)
{
 const char *s = p + 1, *e = q - 1;
 int all_word = 1, all_non = 1;

 if (q - p < 3 || q[-1] != ']')
  return(WORD_UNKNOWN);
 if (*s == '^')
 {
  return((q - p == 13 && (strncmp(p, "[^[:alnum:]_]", 13) == 0 ||
                          strncmp(p, "[^_[:alnum:]]", 13) == 0)) ? WORD_NO : WORD_UNKNOWN);
 }
 while (s < e)
 {
  int cls;

  if (s[0] == '[' && s[1] == ':')
  {
   const char *name = s + 2, *close = name;

   while (close < e && !(close[0] == ':' && close[1] == ']'))
    close++;
   cls = word_class_name(name, (size_t)(close - name));
   s = close + 2;
  }
  else if (s[0] == '[' && (s[1] == '=' || s[1] == '.'))
   return(WORD_UNKNOWN);
  else if (s + 2 < e && s[1] == '-')
  {
   cls = word_range_ok(s) ? WORD_YES : WORD_UNKNOWN;
   s += 3;
  }
  else
  {
   cls = word_ascii((unsigned char)*s);
   s++;
  }
  if (cls != WORD_YES)
   all_word = 0;
  if (cls != WORD_NO)
   all_non = 0;
 }
 if (all_word)
  return(WORD_YES);
 return(all_non ? WORD_NO : WORD_UNKNOWN);
}

/**
 * word_atom - The class of the one piece of an extended expression at @p.
 * @end: receives where the next piece starts.
 * Return: WORD_YES, WORD_NO or WORD_UNKNOWN.  `^`, `$`, a group edge, `.`, `|`,
 * a back-reference and any escape the rule does not know are WORD_UNKNOWN.
 */
static int word_atom(const char *p, const char **end)
{
 *end = p + 1;
 if (*p == '[')
 {
  *end = ere_skip_bracket(p);
  return(word_bracket_class(p, *end));
 }
 if (*p == '\\')
 {
  *end = p[1] != '\0' ? p + 2 : p + 1;
  if (p[1] == 'w')
   return(WORD_YES);
  if (p[1] == 'W' || p[1] == 's')
   return(WORD_NO);
  if (p[1] != '\0' && strchr("<>bBdDSn123456789", p[1]) == NULL && word_ascii((unsigned char)p[1]) == WORD_NO)
   return(WORD_NO);
  return(WORD_UNKNOWN);
 }
 if (strchr(".()|*+?{}^$", *p) != NULL)
  return(WORD_UNKNOWN);
 return(word_ascii((unsigned char)*p));
}

/** word_follows_quantifier - Does a quantifier that may match nothing (`*`, `?`, `{`) start at @p? */
static int word_follows_quantifier(const char *p)
{
 return(*p == '*' || *p == '?' || *p == '{');
}

/** word_next_edge - What the next piece after a \b at @p guarantees: WORD_YES when
 * a word character must follow. */
static int word_next_is_word(const char *p)
{
 const char *end;
 int cls;

 if (*p == '\0')
  return(WORD_UNKNOWN);
 cls = word_atom(p, &end);
 if (word_follows_quantifier(end))
  return(WORD_UNKNOWN);
 return(cls);
}

/** edges_put_assertion - Say the \b or \B at @p as \< or \> or nothing.
 * @last: the class of the piece before it.
 * Return: 0 done, WPE_ROWFIND_ERE_TO_BRE_REFUSED when no word edge says it, -1 the buffer is too small. */
static int edges_put_assertion(const char *p, int last, char *out, size_t cap, size_t *o)
{
 int next = word_next_is_word(p + 2);

 if (p[1] == 'B')
 {
  /* both neighbours known and alike: no boundary there, the assertion holds */
  if (next != WORD_UNKNOWN && next == last)
   return(0);
  return(WPE_ROWFIND_ERE_TO_BRE_REFUSED);
 }
 if (next == WORD_YES)
  return(bre_put(out, cap, o, "\\<"));
 if (last == WORD_YES)
  return(bre_put(out, cap, o, "\\>"));
 return(WPE_ROWFIND_ERE_TO_BRE_REFUSED);
}

/**
 * wpe_rowfind_ere_b_to_edges - Say \b and \B of an extended expression with the
 * word edges \< and \> where that means exactly the same.
 * @ere: the expression the user's Find text became.
 * @out, @cap: where the result goes; the result is never longer than @ere.
 * Return: 0 done, WPE_ROWFIND_ERE_TO_BRE_REFUSED when a \b has no word
 * character it is certain to touch, or a \B is not between two pieces of one
 * kind, -1 @out is too small.
 *
 * A \b before a word character is a \< and a \b after one is a \>, whatever is
 * on its other side, so `\bfoo\b` is `\<foo\>` and `\b\w+\b` is `\<\w+\>`.  A
 * piece that may be absent (`x*`), a group edge, a dot or an escape the rule
 * does not know is not certain, so such a text is refused: Find says so
 * instead of guessing.  FreeBSD's and OpenBSD's engines have \< and \> and
 * no \b.
 */
int wpe_rowfind_ere_b_to_edges(const char *ere, char *out, size_t cap)
{
 const char *p = ere;
 size_t o = 0;
 int last = WORD_UNKNOWN;

 if (cap == 0)
  return(-1);
 out[0] = '\0';
 while (*p != '\0')
 {
  const char *next;
  int rc = 0;

  if (*p == '\\' && (p[1] == 'b' || p[1] == 'B'))
  {
   rc = edges_put_assertion(p, last, out, cap, &o);
   next = p + 2;
  }
  else
  {
   int cls = word_atom(p, &next);

   if (word_follows_quantifier(p) || *p == '(' || *p == ')' || *p == '|')
    last = WORD_UNKNOWN;
   else if (*p != '+')
    last = cls;
   rc = bre_copy(p, next, out, cap, &o);
  }
  if (rc != 0)
   return(rc);
  p = next;
 }
 return(0);
}

/**
 * wpe_rowfind_refuses_nobound_when - Would Find refuse @text because it holds
 * \b or \B and the engine has neither, and no word edge can say it?
 * @bound_ok: the engine understands \b and \B.
 * @edges_ok: the engine's \< and \> are safe to hand it.
 *
 * FreeBSD's engine refuses \b and \B and OpenBSD's takes them for the letters b
 * and B, so a search with one would find nothing, or the wrong text, and say
 * nothing.  Where the word edges are safe the owner says \b as one
 * (wpe_rowfind_ere_b_to_edges); what they cannot say gets a sentence.
 * Return: 0 the text may go to the engine, WPE_ROWFIND_REFUSES_NOBOUND when
 * there is no word edge to use, WPE_ROWFIND_REFUSES_NOEDGE when there is one
 * and it cannot say this text.
 */
int wpe_rowfind_refuses_nobound_when(const char *text, unsigned sw, int bound_ok, int edges_ok)
{
 size_t cap;
 char *said;
 int rc;

 if (!(sw & FIND_REGULAR) || bound_ok || !ere_has_word_edge_b(text))
  return(0);
 if (!edges_ok)
  return(WPE_ROWFIND_REFUSES_NOBOUND);
 cap = strlen(text) + 1;
 said = malloc(cap);
 if (said == NULL)
  return(0);
 rc = wpe_rowfind_ere_b_to_edges(text, said, cap);
 free(said);
 return(rc == 0 ? 0 : WPE_ROWFIND_REFUSES_NOEDGE);
}

/**
 * wpe_rowfind_refuses_backref_when - Would Find refuse @text because it holds
 * a back-reference (\1 to \9) the engine's extended expressions do not do and
 * a basic one cannot say?
 * @backref_safe: the engine's extended expressions understand a back-reference.
 *
 * FreeBSD's and OpenBSD's engines take `\2` in an extended expression for
 * something that never matches the group's text, so the owner compiles such a
 * text as a basic expression (wpe_rowfind_ere_to_bre).  What a basic
 * expression cannot say there, a back-reference beside `|`, gets a sentence
 * instead of a silent "not found".  Only a regular expression is refused.
 * Return: 0 the text may go to the engine, else WPE_ROWFIND_REFUSES_BACKREF.
 */
int wpe_rowfind_refuses_backref_when(const char *text, unsigned sw, int backref_safe)
{
 if (!(sw & FIND_REGULAR) || backref_safe || !ere_has(text, ERE_BACKREF))
  return(0);
 return(bre_sayable(text) ? 0 : WPE_ROWFIND_REFUSES_BACKREF);
}

/** wpe_rowfind_refuses - The refusal rules with this system's measure. */
int wpe_rowfind_refuses(const char *text, unsigned sw)
{
 int refusal = wpe_rowfind_refuses_nobound_when(text, sw, WPE_ROWFIND_BOUND_ESCAPES_OK,
                                                WPE_ROWFIND_BOUNDARY_SAFE);

 /* a system with no \b says so first: it is the plainer sentence, and it
    holds whatever the engine does with \< and \> */
 if (refusal != 0)
  return(refusal);
 refusal = wpe_rowfind_refuses_when(text, sw, WPE_ROWFIND_BOUNDARY_GROUP_SAFE,
                                    WPE_ROWFIND_BOUNDARY_SAFE);
 if (refusal != 0)
  return(refusal);
 return(wpe_rowfind_refuses_backref_when(text, sw, WPE_ROWFIND_BACKREF_SAFE));
}

/** refusal_sentence - The words Find says for a refusal code. */
static const char *refusal_sentence(int refusal)
{
 if (refusal == WPE_ROWFIND_REFUSES_ESCAPE)
  return(ROWFIND_UNSAFE_ESCAPE_SENTENCE);
 if (refusal == WPE_ROWFIND_REFUSES_BACKREF)
  return(ROWFIND_NO_BACKREF_SENTENCE);
 if (refusal == WPE_ROWFIND_REFUSES_NOBOUND)
  return(ROWFIND_NO_BOUND_SENTENCE);
 if (refusal == WPE_ROWFIND_REFUSES_NOEDGE)
  return(ROWFIND_NO_EDGE_SENTENCE);
 return(ROWFIND_UNSAFE_GROUP_SENTENCE);
}

/* ---- the context expression: the character before a start ---- */

/* What pattern_with_context answers when it cannot keep the text's meaning. */
#define ROWFIND_CONTEXT_REFUSED (-1)

/* The context expression is the consumer, "(", the pattern, ")", and the end:
   this many bytes more than the pattern. */
#define ROWFIND_CONTEXT_WRAP_BYTES (ROWFIND_CONSUMER_LEN + 3)

/**
 * context_piece_refused - Would wrapping this piece change what the text means?
 * @p, @kind: the piece, as ere_next read it.
 * @depth: the groups open so far; changed by a ( or a ).
 *
 * A `)` with no `(` is a plain character to some engines (glibc takes it so),
 * and inside the wrapping group it would close that group instead; a lone
 * backslash at the end would escape the wrapping `)`; and \9 cannot be
 * renumbered to \10.
 * Return: 1 refuse the text, 0 the piece can be wrapped.
 */
static int context_piece_refused(const char *p, int kind, int *depth)
{
 if (kind == ERE_TRAILING)
  return(1);
 if (kind == ERE_BACKREF)
  return(p[1] == '9');
 if (kind == ERE_OPEN)
  (*depth)++;
 if (kind == ERE_CLOSE)
 {
  if (*depth == 0)
   return(1);
  (*depth)--;
 }
 return(0);
}

/**
 * context_emit_piece - Append one piece of the pattern to the context expression.
 * @o: the bytes written so far.
 *
 * The wrapping group is group 1, so a back-reference \N of the pattern is \N+1
 * here.
 * Return: the bytes written now.
 */
static int context_emit_piece(char *out, int o, const char *p, const char *next, int kind)
{
 if (kind == ERE_BACKREF)
 {
  out[o++] = '\\';
  out[o++] = (char)(p[1] + 1);
  return(o);
 }
 memcpy(out + o, p, (size_t)(next - p));
 return(o + (int)(next - p));
}

/**
 * pattern_with_context - The expression that finds the pattern one character
 * after where it would start.
 * @pattern: the expression the engine reads; @out: its length plus
 * ROWFIND_CONTEXT_WRAP_BYTES bytes.
 *
 * An engine that loses the text before a start judges a \b at that start as if
 * a line began there.  Asked from one character earlier, with this expression,
 * it takes that character and then judges the pattern with it behind: a hit
 * of the pattern is group 1.  The starts map one to one (a match at t here is
 * a match of the pattern at the next character start), so the leftmost and the
 * longest hit are the ones the pattern alone would give.
 * Return: 0 made, ROWFIND_CONTEXT_REFUSED when the text could mean something
 * else once wrapped (see context_piece_refused).
 */
static int pattern_with_context(const char *pattern, char *out)
{
 const char *p = pattern, *next;
 int kind, depth = 0, o = ROWFIND_CONSUMER_LEN + 1;

 memcpy(out, ROWFIND_CONSUMER "(", (size_t)o);
 while (*p != '\0')
 {
  next = ere_next(p, &kind);
  if (context_piece_refused(p, kind, &depth))
   return(ROWFIND_CONTEXT_REFUSED);
  o = context_emit_piece(out, o, p, next, kind);
  p = next;
 }
 if (depth != 0)
  return(ROWFIND_CONTEXT_REFUSED);
 out[o++] = ')';
 out[o] = '\0';
 return(0);
}

/* ---- what the engine reads: a stand-in for each glyph that is no UTF-8 ---- */

/**
 * glyph_for_engine - The bytes the engine reads for the glyph at @s.
 * @fold: 1 when the characters are read by their fold (Case sensitive off).
 * @s: the first byte; @avail: the bytes that may be read.
 * @n: receives the bytes of the glyph as the editor holds it.
 * @out: receives the bytes for the engine.
 * Return: the bytes written to @out, 1 to E_UTF8_MAX_BYTES.
 *
 * A Latin-1 byte in a UTF-8 file is one glyph on the screen, and so it is one
 * character to Find: where the engine reads characters, a stray byte becomes
 * WPE_ROWFIND_STANDIN_BASE plus its value, and a sequence of the right shape
 * that is no character (an overlong form, a surrogate, a lead above F4)
 * becomes one WPE_ROWFIND_STANDIN_BAD_GLYPH.  Where the engine reads bytes
 * such a glyph goes as it is.  A character, and an ASCII letter, goes as its
 * fold when @fold is set, so that two spellings of one letter are one text.
 * A stand-in is never folded.  This is the one place that says which glyph is
 * which and what the engine reads of it.
 */
static int glyph_for_engine(const RowfindCache *c, int fold, const unsigned char *s, int avail,
                            int *n, unsigned char out[E_UTF8_MAX_BYTES])
{
 int codepoint, cols, image;

 if (s[0] < ROWFIND_FIRST_NON_ASCII)
 {
  *n = 1;
  out[0] = fold ? (unsigned char)wpe_rowfind_fold(s[0]) : s[0];
  return(1);
 }
 *n = e_utf8_glyph_at(s, avail, &codepoint, &cols);
 if (codepoint == 0)
 {
  if (!c->reads_utf8)
   memcpy(out, s, (size_t)*n);
  else if (*n == 1)
   return(e_utf8_encode(WPE_ROWFIND_STANDIN_BASE + s[0], out));
  else
   return(e_utf8_encode(WPE_ROWFIND_STANDIN_BAD_GLYPH, out));
  return(*n);
 }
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
 return(glyph_for_engine(c, c->folds, s, avail, n, out));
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
 * A Find text that holds a Latin-1 byte finds that byte on every system, and
 * `[x]` with such a byte is a bracket of one character, because the byte is
 * replaced wherever it stands: bytes from 0x80 are never expression syntax.
 */
static void pattern_standins(const RowfindCache *c, const char *in, char *out)
{
 int len = (int)strlen(in), i = 0, o = 0, n;
 unsigned char bytes[E_UTF8_MAX_BYTES];

 while (i < len)
 {
  int m = glyph_for_engine(c, 0, (const unsigned char *)in + i, len - i, &n, bytes);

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

/* ---- the Find text with the fold in it ---- */

/* What the byte of the engine's text at the start of a call is. */
#define ROWFIND_START_IS_TEXT    0   /* the first byte of what the pattern reads */
#define ROWFIND_START_IS_CONTEXT 1   /* the character the context expression takes */

static int engine_compile_pattern(RowfindCache *c, regex_t *re, const char *pattern);
static int engine_match_direct(const RowfindCache *c, const regex_t *re, const RowSearch *x,
                               int pos, int flags, int *so, int *eo);

/* A text being made: it grows, and one failure (memory, or past
   ROWFIND_FOLDED_PATTERN_MAX) is kept until the end, and so is a refusal (a
   bracket that needs more folds than WPE_ROWFIND_BRACKET_LISTED_MAX). */
typedef struct {
 char *buf;
 size_t len;
 size_t size;
 int failed;
 int refused;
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
 * What an ASCII byte after a backslash means is the engine's (`\w`, `\b`, `\1`,
 * and whatever a system adds), so it is copied and never folded: `\W` stays
 * `\W`.  A character beyond ASCII after a backslash is a literal and is read
 * as any literal.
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
 *
 * One direct call of the engine over the few bytes of the character, asking
 * for the whole match only; a match that covers part of the character (a bytes
 * engine reads half of one) or none of it is "no".
 */
static int bracket_holds(const RowfindCache *c, const regex_t *re, int cp)
{
 unsigned char bytes[E_UTF8_MAX_BYTES + 1];
 RowSearch x;
 int n = e_utf8_encode(cp, bytes), so, eo;

 bytes[n] = 0;
 memset(&x, 0, sizeof(x));
 x.eng = bytes;
 x.eng_len = n;
 x.row = bytes;
 x.len = n;
 x.kind = WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE;
 if (engine_match_direct(c, re, &x, 0, 0, &so, &eo) != 0)
  return(0);
 return(so == 0 && eo == n);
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
static void bracket_add_image(const RowfindCache *c, const regex_t *re, int cp, int *images,
                              int *count)
{
 int image = wpe_rowfind_fold(cp);

 if (bracket_holds(c, re, cp) && !bracket_holds(c, re, image))
  images[(*count)++] = image;
}

/**
 * bracket_images - The folds a bracket must gain, sorted, each once.
 * @re: the bracket without its `^`, compiled case-sensitively.
 * @images: room for every character the table folds and every ASCII capital.
 * Return: how many.
 *
 * The row holds only folded characters, so a folded character matches a
 * bracket when some character that folds to it is a member.  The engine says
 * what a member is (a range in its own order, a class by its locale), and the
 * folds of those members are added: `[A-Z]` also finds `k` and the Kelvin
 * sign's fold.  A bracket that names a case class is asked as bracket_as_read
 * writes it, with both classes, so a class adds no list.  A bytes
 * engine holds no multibyte member, so there only the ASCII capitals count.
 */
static int bracket_images(const RowfindCache *c, const regex_t *re, int *images)
{
 int count = 0, k;

 for (k = 'A'; k < 'A' + ROWFIND_ASCII_CAPITALS; k++)
  bracket_add_image(c, re, k, images, &count);
 if (c->reads_utf8)
 {
  for (k = 0; k < (int)WPE_ROWFIND_FOLD_TABLE_SIZE; k++)
   bracket_add_image(c, re, (int)wpe_rowfind_fold_table[k].cp, images, &count);
 }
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
 * letter, the same on every system and in constant size, where listing the
 * lower-case letters of the capitals needs a bracket of fifteen hundred
 * members that some engines refuse.  A `^` stays where it is, so
 * `[^[:upper:]]` leaves out every cased letter.  A bracket that names both
 * classes or neither is written as typed.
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
static int bracket_missing_folds(RowfindCache *c, const char *text, int *images)
{
 size_t skip = 1 + (text[1] == '^'), body_len = strlen(text + skip);
 char *alone = malloc(body_len + 2);
 regex_t re;
 int count;

 if (alone == NULL)
  return(ROWFIND_BRACKET_NO_MEMORY);
 alone[0] = '[';
 memcpy(alone + 1, text + skip, body_len + 1);
 if (engine_compile_pattern(c, &re, alone) != 0)
  count = ROWFIND_BRACKET_UNCOMPILED;
 else
 {
  count = bracket_images(c, &re, images);
  regfree(&re);
 }
 free(alone);
 return(count);
}

/**
 * bracket_write_closed - Write the bracket [@p, @end) as it reads with Case
 * sensitive off, with the folds it lacks added.
 *
 * What the user gets: `[A-Z]` finds `k` and the Kelvin sign, `[[:upper:]]`
 * finds every cased letter, and no system turns a wide class into a bad
 * expression.  A bracket the engine does not compile is copied as typed, so
 * the whole text then fails with the engine's own words.  A bracket that
 * lacks more than WPE_ROWFIND_BRACKET_LISTED_MAX folds is refused, never cut:
 * a member is never dropped.
 */
static void bracket_write_closed(RowfindCache *c, const char *p, const char *end, PatternBuf *out)
{
 PatternBuf read;
 int *images = malloc((WPE_ROWFIND_FOLD_TABLE_SIZE + ROWFIND_ASCII_CAPITALS) * sizeof(int));
 int count = ROWFIND_BRACKET_UNCOMPILED;

 memset(&read, 0, sizeof(read));
 patbuf_add(&read, "", 0);
 if (end - p >= ROWFIND_BRACKET_MIN_BYTES)
  bracket_as_read(p, end, &read);
 if (images == NULL || read.failed)
  count = ROWFIND_BRACKET_NO_MEMORY;
 else if (end - p >= ROWFIND_BRACKET_MIN_BYTES)
  count = bracket_missing_folds(c, read.buf, images);
 if (count == ROWFIND_BRACKET_UNCOMPILED)
  patbuf_add(out, p, (size_t)(end - p));
 else if (count == ROWFIND_BRACKET_NO_MEMORY)
  out->failed = 1;
 else if (count > WPE_ROWFIND_BRACKET_LISTED_MAX)
  out->refused = 1;
 else
  bracket_emit(read.buf, read.buf + read.len, images, count, out);
 free(read.buf);
 free(images);
}

/**
 * pattern_fold_bracket - Write a bracket expression closed over the fold.
 * @p: at the `[`.
 *
 * Return: where the next piece starts (bracket_write_closed says what is
 * written).
 */
static const char *pattern_fold_bracket(RowfindCache *c, const char *p, PatternBuf *out)
{
 const char *end = ere_skip_bracket(p);

 bracket_write_closed(c, p, end, out);
 return(end);
}

/**
 * pattern_fold - Write the Find text with every character as the engine reads it.
 * @in: the text, with its stand-ins; @out: receives it.
 *
 * Each literal is written by engine_glyph, so it is made as the row's
 * characters are.  What the engine's syntax means is never folded: an escape,
 * a word edge, a repeat count, and the structure of a bracket (see
 * pattern_fold_bracket).
 */
static void pattern_fold(RowfindCache *c, const char *in, PatternBuf *out)
{
 const char *p = in;

 while (*p != '\0' && !out->failed && !out->refused)
 {
  if (strncmp(p, ERE_WORD_START, ERE_WORD_EDGE_LEN) == 0 ||
      strncmp(p, ERE_WORD_END, ERE_WORD_EDGE_LEN) == 0)
  {
   patbuf_add(out, p, ERE_WORD_EDGE_LEN);
   p += ERE_WORD_EDGE_LEN;
  }
  else if (*p == '[')
   p = pattern_fold_bracket(c, p, out);
  else if (*p == '\\')
   p = pattern_fold_escape(c, p, out);
  else
   p = pattern_fold_literal(c, p, out);
 }
}

/**
 * pattern_for_engine - Make the cache's pattern: the Find text, escaped when
 * it is a plain text, with its stand-ins when the engine reads UTF-8, and
 * with its fold when Case sensitive is off.
 * Return: 0 made, ROWFIND_PATTERN_REFUSED when a bracket needs more folds
 * than WPE_ROWFIND_BRACKET_LISTED_MAX, else REG_ESPACE (no memory, or a text
 * that outgrew ROWFIND_FOLDED_PATTERN_MAX once its brackets were closed over
 * the fold).
 */
static int pattern_for_engine(RowfindCache *c)
{
 char plain[ROWFIND_ESCAPED_MAX], stand[ROWFIND_PATTERN_MAX];
 const char *text = plain;
 PatternBuf b;

 memset(&b, 0, sizeof(b));
 if (c->bits & FIND_REGULAR)
  snprintf(plain, sizeof(plain), "%s", c->text);
 else
  pattern_escape(c->text, plain);
 if (c->reads_utf8)
 {
  pattern_standins(c, plain, stand);
  text = stand;
 }
 patbuf_add(&b, "", 0);
 if (c->folds)
  pattern_fold(c, text, &b);
 else
  patbuf_add(&b, text, strlen(text));
 if (b.refused)
 {
  free(b.buf);
  return(ROWFIND_PATTERN_REFUSED);
 }
 if (b.failed)
 {
  free(b.buf);
  return(REG_ESPACE);
 }
 c->pattern = b.buf;
 return(0);
}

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
 * A row is mostly ASCII, and an ASCII byte is its own glyph whatever the
 * locale, so the owner takes a whole run at once and Change All over a file
 * does not pay a call for each byte.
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
 * row_for_engine - Set what the engine reads of a row, once for the search.
 * @x: receives the engine's text and, when it is not the row, the two column
 * tables.
 *
 * Every call of the engine on the row, every window of a backward search,
 * reads this one text, so a row never reads two ways.  A row the engine reads
 * as it is, on every engine, is read in place; a row it reads as other bytes
 * (a stand-in, a fold) is read from the owner's text, on every engine, bytes
 * engines included.
 * Return: 1 ready, 0 no hit on this row (too long, or memory is short).
 */
static int row_for_engine(const RowfindCache *c, const unsigned char *row, int len, RowSearch *x)
{
 x->eng = row;
 x->eng_len = len;
 x->to_engine = NULL;
 x->to_row = NULL;
 if (!text_is_current(&g_text, row, len) && !text_rebuild(c, &g_text, row, len))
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
 * engine_choose_reading - Decide how the engine reads, once for a compiled search.
 *
 * It reads UTF-8 characters where the system's engine does (configure
 * measured it) and either the process locale says UTF-8 or the owner has a
 * UTF-8 ctype to run it under.  Under a process locale that is not UTF-8 the
 * owner runs the engine under a UTF-8 ctype of its own where the system has
 * one.  The answer is kept in the cache and never asked again per row.
 */
static void engine_choose_reading(RowfindCache *c)
{
 int own_ctype = 0;

 c->utf8_process = process_codeset_is_utf8();
#ifdef WPE_ROWFIND_LOCALES
 probe_ctypes();
 if (!c->utf8_process)
  c->ctype = g_utf8_ctype;
 own_ctype = (c->ctype != (locale_t)0);
#endif
 c->reads_utf8 = WPE_HAS_REGEX_MULTIBYTE && (c->utf8_process || own_ctype);
}

/**
 * engine_regcomp_basic - Compile the extended expression @pattern as the basic
 * expression that means the same (the engine does back-references only there).
 * Return: 0 compiled, else regcomp's code.
 */
static int engine_regcomp_basic(regex_t *re, const char *pattern, int cflags)
{
 size_t cap;
 char *bre;
 int rc;

 cap = BRE_SPELLING_MAX * strlen(pattern) + 1;
 bre = malloc(cap);
 if (bre == NULL)
  return(REG_ESPACE);
 if (wpe_rowfind_ere_to_bre(pattern, bre, cap) != 0)
  rc = REG_BADPAT;
 else
  rc = regcomp(re, bre, cflags & ~REG_EXTENDED);
 free(bre);
 return(rc);
}

/**
 * engine_regcomp_classes - Compile @pattern with \w \W \s \S said as POSIX
 * brackets (the engine lacks the escapes), as a basic expression when it also
 * holds a back-reference the engine does not do in an extended one.
 * Return: 0 compiled, else regcomp's code.
 */
static int engine_regcomp_classes(regex_t *re, const char *pattern, int cflags)
{
 size_t cap = CLASS_SPELLING_MAX * strlen(pattern) + 1;
 char *expanded = malloc(cap);
 int rc;

 if (expanded == NULL)
  return(REG_ESPACE);
 if (wpe_rowfind_ere_expand_classes(pattern, expanded, cap) != 0)
  rc = REG_BADPAT;
 else if (!WPE_ROWFIND_BACKREF_SAFE && ere_has(expanded, ERE_BACKREF))
  rc = engine_regcomp_basic(re, expanded, cflags);
 else
  rc = regcomp(re, expanded, cflags);
 free(expanded);
 return(rc);
}

/**
 * engine_regcomp_rest - Compile @pattern, whose \b and \B are already said,
 * with \w \W \s \S as POSIX brackets where the engine lacks them, and as the
 * basic expression that means the same where the engine does no
 * back-reference in an extended one and the text holds a back-reference.
 * Return: 0 compiled, else regcomp's code.
 */
static int engine_regcomp_rest(regex_t *re, const char *pattern, int cflags)
{
 if (!WPE_ROWFIND_CLASS_ESCAPES_OK && ere_has_class_escape(pattern))
  return(engine_regcomp_classes(re, pattern, cflags));
 if (!WPE_ROWFIND_BACKREF_SAFE && ere_has(pattern, ERE_BACKREF))
  return(engine_regcomp_basic(re, pattern, cflags));
 return(regcomp(re, pattern, cflags));
}

/**
 * engine_regcomp_edges - Compile @pattern with \b said as \< or \> (the
 * engine has no \b but has the word edges).
 * Return: 0 compiled, else regcomp's code (REG_BADPAT for a text the edges
 * cannot say, which the refusal rules keep from getting here).
 */
static int engine_regcomp_edges(regex_t *re, const char *pattern, int cflags)
{
 size_t cap = strlen(pattern) + 1;
 char *said = malloc(cap);
 int rc;

 if (said == NULL)
  return(REG_ESPACE);
 if (wpe_rowfind_ere_b_to_edges(pattern, said, cap) != 0)
  rc = REG_BADPAT;
 else
  rc = engine_regcomp_rest(re, said, cflags);
 free(said);
 return(rc);
}

/**
 * engine_regcomp - The one regcomp.  @pattern goes as an extended expression,
 * with \b as a word edge, \w \W \s \S as POSIX brackets, and back-references
 * through a basic expression, each where the engine lacks the plain form.
 * Return: 0 compiled, else regcomp's code.
 */
static int engine_regcomp(regex_t *re, const char *pattern, int cflags)
{
 if (!WPE_ROWFIND_BOUND_ESCAPES_OK && WPE_ROWFIND_BOUNDARY_SAFE && ere_has_word_edge_b(pattern))
  return(engine_regcomp_edges(re, pattern, cflags));
 return(engine_regcomp_rest(re, pattern, cflags));
}

#ifdef WPE_ROWFIND_TEST_BRACKET_MEMBERS
/**
 * bracket_items - How many items an engine with a member limit counts in the
 * bracket [@p, @end): a character, a class, an equivalence class or a
 * collating element is 1 and a range is 2.  Test builds only.
 */
static int bracket_items(const char *p, const char *end)
{
 const char *closing = end - 1, *q = p + 1, *e;
 int items = 0;

 if (end - p < 3 || *closing != ']')
  return(0);
 if (*q == '^')
  q++;
 while (q < closing)
 {
  e = bracket_member_end(q);
  if (*e == '-' && e + 1 < closing)
  {
   e = bracket_member_end(e + 1);
   items += 2;
  }
  else
   items++;
  q = e;
 }
 return(items);
}

/**
 * engine_test_refuses - Does the test engine refuse @pattern for the size of
 * a bracket?
 *
 * WPE_ROWFIND_TEST_BRACKET_MEMBERS stands for an engine that refuses a
 * bracket of more than that many items, as the macOS one does at 1024 (a
 * class is one item, a range two; measured with 1023 characters and a class
 * accepted and 1024 refused).  It lets every system run the rows that need
 * such an engine.  Return: 1 refuse, 0 compile.
 */
static int engine_test_refuses(const char *pattern)
{
 const char *p = pattern, *end;

 while (*p != '\0')
 {
  if (*p == '\\' && p[1] != '\0')
   p += 2;
  else if (*p == '[')
  {
   end = ere_skip_bracket(p);
   if (bracket_items(p, end) > WPE_ROWFIND_TEST_BRACKET_MEMBERS)
    return(1);
   p = (end > p) ? end : p + 1;
  }
  else
   p++;
 }
 return(0);
}
#endif

/**
 * engine_compile_pattern - Compile @pattern into @re with the cache's flags,
 * under the ctype the engine runs under.
 * Return: 0 compiled, else regcomp's code.
 */
static int engine_compile_pattern(RowfindCache *c, regex_t *re, const char *pattern)
{
 int rc;
#ifdef WPE_ROWFIND_LOCALES
 locale_t prev = (locale_t)0;
 int entered = ctype_enter(c->ctype, &prev);
#endif

#ifdef WPE_ROWFIND_TEST_BRACKET_MEMBERS
 if (engine_test_refuses(pattern))
 {
  memset(re, 0, sizeof(*re));
  rc = REG_ESPACE;
 }
 else
#endif
 rc = engine_regcomp(re, pattern, c->cflags);
#ifdef WPE_ROWFIND_LOCALES
 ctype_leave(entered, prev);
#endif
 return(rc);
}

/**
 * engine_compile - Compile the cache's pattern.
 * Return: 0 compiled, else regcomp's code.
 */
static int engine_compile(RowfindCache *c)
{
 int rc = engine_compile_pattern(c, &c->re, c->pattern);

 if (rc == 0)
  c->compiled = 1;
 else
  error_note(rc, &c->re);
 return(rc);
}

/**
 * context_compile - Compile the expression that hands the engine the
 * character before a start.
 *
 * Done with the Find text, not at the first row, so a text the owner cannot
 * wrap is refused once and for every row, like a text the engine refuses: Find
 * never gives a hit for a text and a refusal for the same text later.
 * Return: 0 compiled, else ROWFIND_CONTEXT_REFUSED with the refusal's sentence
 * kept as the error (also when the wrapped text does not compile although the
 * text alone did).
 */
static int context_compile(RowfindCache *c)
{
 char *wrapped = malloc(strlen(c->pattern) + ROWFIND_CONTEXT_WRAP_BYTES);
 int refused;

 g_context_builds++;
 if (wrapped == NULL)
 {
  pattern_failed_note();
  return(ROWFIND_CONTEXT_REFUSED);
 }
 refused = pattern_with_context(c->pattern, wrapped) != 0 ||
           engine_compile_pattern(c, &c->ctx_re, wrapped) != 0;
 free(wrapped);
 if (refused)
 {
  refusal_note(ROWFIND_NO_CONTEXT_SENTENCE);
  return(ROWFIND_CONTEXT_REFUSED);
 }
 c->ctx_compiled = 1;
 return(0);
}

/**
 * context_prepare - Make the context expression when this Find text needs one.
 *
 * Only a regular expression with a word-boundary escape reads the text before
 * a start, and only an engine that loses that text needs it handed over
 * (WPE_ROWFIND_START_CONTEXT is 0): everything else keeps the one compiled
 * expression and the one call per start.
 * Return: 0 ready or not needed, else context_compile's refusal.
 */
static int context_prepare(RowfindCache *c)
{
 c->needs_context = !WPE_ROWFIND_START_CONTEXT && (c->bits & FIND_REGULAR) &&
                    ere_has_boundary_escape(c->text);
 if (!c->needs_context)
  return(0);
 return(context_compile(c));
}

/** wpe_rowfind_context_builds - See we_rowfind.h. */
int wpe_rowfind_context_builds(void)
{
 return(g_context_builds);
}

/**
 * cache_build - Compile the Find text of @fd into the cache.
 *
 * A regular expression gets the platform's escapes flag; a plain text is
 * escaped.  Where the engine reads UTF-8 the text carries a stand-in for each
 * glyph that is no UTF-8, so a Latin-1 byte in the Find text is found on every
 * system.  A regular expression the engine is measured to crash on (see
 * wpe_rowfind_refuses) is not compiled: the refusal is kept as the error and
 * the text is cached as failed, so Change All over a hundred thousand rows
 * asks once.  Where the engine loses the text before a start, a Find text
 * with a word-boundary escape also gets its context expression here
 * (context_prepare), or a refusal when the text could not be wrapped.
 * Return: 1 when the engine is there, 0 when the text does not compile or is
 * refused.
 */
static int cache_build(RowfindCache *c, const FIND *fd)
{
 int rc, refusal;

 cache_clear(c);
 text_forget(&g_text);
 g_has_error = 0;
 strncpy(c->text, fd->search, E_FIND_TEXT_MAX);
 c->text[E_FIND_TEXT_MAX] = '\0';
 c->bits = fd->sw & FIND_COMPILE_BITS;
 c->valid = 1;
 c->cflags = WPE_ROWFIND_CFLAGS(c->bits);
 c->folds = !(c->bits & FIND_CASE_SENSITIVE);
 engine_choose_reading(c);
 refusal = wpe_rowfind_refuses(c->text, c->bits);
 if (refusal != 0)
 {
  refusal_note(refusal_sentence(refusal));
  c->failed = 1;
  return(0);
 }
 rc = pattern_for_engine(c);
 if (rc == ROWFIND_PATTERN_REFUSED)
  refusal_note(ROWFIND_BRACKET_TOO_WIDE_SENTENCE);
 else if (rc != 0)
  pattern_failed_note();
 else
  rc = engine_compile(c);
 if (rc == 0)
  rc = context_prepare(c);
 c->failed = (rc != 0);
 return(rc == 0);
}

/**
 * cache_ensure - Make the cache hold the search @fd asks for.
 *
 * The text, the three option bits and the process's codeset are the key; a
 * Change All over a hundred thousand rows compiles once.  The codeset is part
 * of the key on every system, since it decides how the engine reads.
 * Return: 1 when the search can run, 0 when the text does not compile.
 */
static int cache_ensure(const FIND *fd)
{
 RowfindCache *c = &g_cache;
 unsigned bits = fd->sw & FIND_COMPILE_BITS;
 int same;

 same = c->valid && c->bits == bits && strncmp(c->text, fd->search, E_FIND_TEXT_MAX) == 0;
 if (same && c->utf8_process != process_codeset_is_utf8())
  same = 0;
 if (!same)
  return(cache_build(c, fd));
 return(!c->failed);
}

/* ---- one call of the engine ---- */

/**
 * answer_in_range - Is a match [@so, @eo) inside [@lowest, @highest]?
 *
 * Find never uses an answer the engine gives outside the range it was asked
 * to look in: such an answer is no hit, never a replacement of a negative
 * length and never a search that stands still on one place.  The values are
 * the engine's own type (regoff_t is wider than int on some systems), so a
 * wild value cannot be cut into the range by a cast.
 */
static int answer_in_range(regoff_t so, regoff_t eo, regoff_t lowest, regoff_t highest)
{
 return(so >= lowest && so <= eo && eo <= highest);
}

/** engine_column - The engine's column of the row's column @pos. */
static int engine_column(const RowSearch *x, int pos)
{
 if (x->to_engine == NULL)
  return(pos);
 return(x->to_engine[pos]);
}

/**
 * answer_inside_glyph - What an answer that starts or ends where the engine's
 * text has no column of the row is.
 * @ecol_so: the engine column the answer starts at.
 * @so, @eo: receive, for a bytes engine, the start of the glyph the answer
 * begins in (both).
 * Return: ROWFIND_INSIDE_GLYPH for an engine that reads bytes, else
 * ROWFIND_BAD_ANSWER.
 *
 * The engine's text of a glyph that changed its length has only its first
 * byte marked with a row column; the glyph starts at the nearest column
 * before @ecol_so that is marked.
 */
static int answer_inside_glyph(const RowSearch *x, int ecol_so, int *so, int *eo)
{
 if (!x->reads_bytes)
  return(ROWFIND_BAD_ANSWER);
 while (ecol_so > 0 && x->to_row[ecol_so] == ROWFIND_NO_COLUMN)
  ecol_so--;
 *so = x->to_row[ecol_so];
 *eo = *so;
 return(ROWFIND_INSIDE_GLYPH);
}

/**
 * answer_to_row - Turn the engine's match into columns of the row.
 * @base: the engine column the match's columns count from (0 with a range, the
 * start of the copy without one).
 *
 * An engine column inside what the engine reads for a glyph (a stand-in, a
 * fold) has no column of the row: an answer that starts or ends there is no
 * answer, so a hit never lies inside a character the owner made up.  An
 * engine that reads characters never gives one, so from it the answer is
 * wrong and the row is given up; an engine that reads bytes gives one in the
 * ordinary way (`.` matches the middle of a folded letter), so there @so
 * receives the start of the glyph the answer begins in and the search goes on
 * after it, as it goes on after any answer that is no hit.  The columns are
 * in the range the caller checked.
 * Return: 0 the columns are in @so and @eo, ROWFIND_INSIDE_GLYPH for a bytes
 * engine's answer inside a glyph, else ROWFIND_BAD_ANSWER.
 */
static int answer_to_row(const RowSearch *x, int base, const regmatch_t *m, int *so, int *eo)
{
 int ecol_so = base + (int)m->rm_so, ecol_eo = base + (int)m->rm_eo;

 if (x->to_row != NULL)
 {
  *so = x->to_row[ecol_so];
  *eo = x->to_row[ecol_eo];
  if (*so == ROWFIND_NO_COLUMN || *eo == ROWFIND_NO_COLUMN)
   return(answer_inside_glyph(x, ecol_so, so, eo));
  return(0);
 }
 *so = ecol_so;
 *eo = ecol_eo;
 return(0);
}

/**
 * engine_groups - How many groups a call of the engine asks for.
 * @lead: what the byte at the start of the call is.
 *
 * The one place the group count is decided, so no caller can pick a value
 * that glibc answers wrongly for a back-reference (see ROWFIND_CONTEXT_GROUPS):
 * a call on the user's own expression asks for the whole match only, and a
 * call on the context expression asks for every group it can hold, so a Find
 * with a back-reference finds what it should whichever path it takes.
 */
static size_t engine_groups(int lead)
{
 if (lead == ROWFIND_START_IS_CONTEXT)
  return(ROWFIND_CONTEXT_GROUPS);
 return(1);
}

#ifdef WPE_ROWFIND_STARTEND
/**
 * engine_regexec - One regexec over the whole engine text, from @start.
 * @base: receives 0, the engine column the answer's columns count from.
 * @lead: not read here; the engine sees the byte at @start as it is.
 *
 * The engine reads the row whole and is told where to begin, so it may judge
 * a \b at @start by the byte before it (WPE_ROWFIND_START_CONTEXT says
 * whether it does).
 */
static int engine_regexec(const regex_t *re, const RowSearch *x, int start, int flags,
                          int lead, regmatch_t *m, int *base)
{
 *base = 0;
 m[0].rm_so = start;
 m[0].rm_eo = x->eng_len;
 return(regexec(re, (const char *)x->eng, engine_groups(lead), m, flags | REG_STARTEND));
}
#else
/**
 * engine_regexec - One regexec over a NUL-terminated copy of the engine text
 * from @start.
 * @base: receives @start, the engine column the answer's columns count from.
 * @lead: ROWFIND_START_IS_CONTEXT when the byte at @start is the character the
 * context expression takes.
 *
 * The byte before @start is out of the engine's sight, so a \b or \< at
 * @start would read as the start of the text: the context expression is what
 * gives it back.
 * A NUL at @start would end the copy before it begins, and every hit after
 * it would be lost, so the character that stands there is written as a byte
 * that is no word and no line break.
 */
static int engine_regexec(const regex_t *re, const RowSearch *x, int start, int flags,
                          int lead, regmatch_t *m, int *base)
{
 size_t tail = (size_t)(x->eng_len - start);
 void *copy = grown(g_scratch, &g_scratch_size, tail + 1, 1);

 if (copy == NULL)
  return(REG_ESPACE);
 g_scratch = copy;
 memcpy(g_scratch, x->eng + start, tail);
 g_scratch[tail] = '\0';
 if (lead == ROWFIND_START_IS_CONTEXT && tail > 0 && g_scratch[0] == '\0')
  g_scratch[0] = ROWFIND_NUL_STAND_IN;
 *base = start;
 return(regexec(re, g_scratch, engine_groups(lead), m, flags));
}
#endif

/**
 * engine_exec - The one place the engine is called: one regexec from the
 * engine column @start, under the engine's ctype.
 * @re: the compiled search, or its context expression.
 * @flags: REG_NOTBOL and REG_NOTEOL as the row's kind says.
 * @lead: what the byte at @start is (ROWFIND_START_IS_TEXT or _CONTEXT).
 * @m: where the groups are put, as many as engine_groups(@lead) says; their
 * columns count from @base.  The caller never chooses the count.
 * @base: receives the engine column the columns of @m count from.
 * Return: regexec's code (0 a match, REG_NOMATCH, or a refusal).
 */
static int engine_exec(const RowfindCache *c, const regex_t *re, const RowSearch *x, int start,
                       int flags, int lead, regmatch_t *m, int *base)
{
 int rc;
#ifdef WPE_ROWFIND_LOCALES
 locale_t prev = (locale_t)0;
 int entered = ctype_enter(c->ctype, &prev);
#endif

 rc = engine_regexec(re, x, start, flags, lead, m, base);
#ifdef WPE_ROWFIND_LOCALES
 ctype_leave(entered, prev);
#else
 (void)c;
#endif
 return(rc);
}

/**
 * engine_match_direct - Ask the engine for the first match from byte @pos.
 * @re: the compiled expression to ask (the search, or a bracket the owner
 * asks about one character, see bracket_holds).
 * @so, @eo: receive the match's columns of the whole row.
 * Return: 0 a match, else regexec's code, or ROWFIND_BAD_ANSWER when the
 * engine said it matched outside the range or inside a stand-in.
 *
 * The engine is asked from @pos itself: at column 0, with no \b to read, or
 * where it still sees the text before the start.
 */
static int engine_match_direct(const RowfindCache *c, const regex_t *re, const RowSearch *x,
                               int pos, int flags, int *so, int *eo)
{
 regmatch_t m[1];
 int base, rc, epos = engine_column(x, pos);

 rc = engine_exec(c, re, x, epos, flags, ROWFIND_START_IS_TEXT, m, &base);
 /* the check is on the engine's own type, before the cast to int */
 if (rc == 0 && !answer_in_range(m[0].rm_so, m[0].rm_eo, epos - base, x->eng_len - base))
  rc = ROWFIND_BAD_ANSWER;
 if (rc == 0)
  rc = answer_to_row(x, base, &m[0], so, eo);
 return(rc);
}

/**
 * engine_char_before - The engine column of the character before @epos.
 *
 * One character to an engine that reads characters (a glyph of its text, a
 * stand-in whole), one byte to an engine that reads bytes.
 */
static int engine_char_before(const RowfindCache *c, const RowSearch *x, int epos)
{
 if (!c->reads_utf8)
  return(epos - 1);
 return(e_utf8_glyph_floor(x->eng, x->eng_len, epos - 1));
}

/** engine_char_bytes - The bytes of the character of the engine's text at @col. */
static int engine_char_bytes(const RowfindCache *c, const RowSearch *x, int col)
{
 if (!c->reads_utf8)
  return(1);
 return(e_utf8_seq_len(x->eng + col, x->eng_len - col));
}

/**
 * context_answer_valid - Is the context expression's answer the shape it must be?
 * @base: the engine column the columns of @m count from; @epos: where the
 * pattern may begin.
 *
 * The whole match is one character and then the hit, so group 1 must end where
 * the match ends, begin one character after it begins, and lie in the range
 * the engine was asked to look in.  Any other shape is an engine that reports
 * a group wrongly, and it is no hit, as an answer outside the range is.
 * Return: 1 valid, 0 not.
 */
static int context_answer_valid(const RowfindCache *c, const RowSearch *x, int base, int epos,
                                const regmatch_t *m)
{
 if (m[0].rm_so < 0 || m[1].rm_so < 0)
  return(0);
 if (!answer_in_range(m[1].rm_so, m[1].rm_eo, epos - base, x->eng_len - base))
  return(0);
 if (m[1].rm_eo != m[0].rm_eo || m[0].rm_so >= x->eng_len - base)
  return(0);
 return(m[1].rm_so == m[0].rm_so + engine_char_bytes(c, x, base + (int)m[0].rm_so));
}

/**
 * engine_match_with_context - Ask the engine for the first match from byte
 * @pos, with the character before it in sight.
 * @so, @eo: receive the match's columns of the whole row.
 * Return: as engine_match_direct.
 *
 * The call starts one character earlier, with the context expression, and
 * the hit is its group 1: a \b at @pos is judged with that character beside
 * it on every engine, so Find from the middle of "xab" does not take the
 * `a` for the start of a word.  The row is past its start (@pos > 0), so
 * REG_NOTBOL always holds; a `^` of the text cannot match behind the
 * character the expression takes either.
 */
static int engine_match_with_context(RowfindCache *c, const RowSearch *x, int pos, int flags,
                                     int *so, int *eo)
{
 regmatch_t m[ROWFIND_CONTEXT_GROUPS];
 int base, rc, epos = engine_column(x, pos), start = engine_char_before(c, x, epos);

 rc = engine_exec(c, &c->ctx_re, x, start, flags | REG_NOTBOL, ROWFIND_START_IS_CONTEXT,
                  m, &base);
 if (rc == 0 && !context_answer_valid(c, x, base, epos, m))
  rc = ROWFIND_BAD_ANSWER;
 if (rc == 0)
  rc = answer_to_row(x, base, &m[1], so, eo);
 return(rc);
}

/* What engine_match says. */
#define ENGINE_NONE   0   /* no match on this row from here */
#define ENGINE_MATCH  1   /* a match, its columns are the row's */
#define ENGINE_INSIDE 2   /* a bytes engine's match inside one glyph's text: no hit, go on after it */

/** goes_on_forward - Is this a forward search going on from a hit? */
static int goes_on_forward(const RowSearch *x)
{
 return((x->how & WPE_ROWFIND_AFTER_HIT) && !(x->how & WPE_ROWFIND_BACKWARD));
}

/**
 * engine_match - The first match that starts at or after byte @pos.
 *
 * ^ is kept for the start of a line and $ for its end by the row's kind.  A
 * forward search that goes on from a hit has passed the start of the line,
 * so ^ is not there for it either: Change All of `^a` with nothing on "aab"
 * leaves "ab", as sed and Vim do, and `^.` takes one character, not the line.
 * Any answer that is neither a match nor "no match" (a match outside the row,
 * or inside what a character-reading engine was given for one glyph) is no
 * match on this row: the engine reads the row one way, so there is no other
 * reading to try.  A bytes engine's match inside the folded text of one glyph
 * is no hit, but the search goes on after that glyph (ENGINE_INSIDE, @so at
 * the glyph's start).
 * A \b, \B, \< or \> at a start inside the row is judged with the character
 * before it on every system: where the engine loses that text the owner
 * hands it over (engine_match_with_context), so the answer at a start is the
 * answer the engine gives reading the row from its first column.
 * Return: ENGINE_MATCH a match, ENGINE_INSIDE no hit and go on, ENGINE_NONE none.
 */
static int engine_match(RowfindCache *c, const RowSearch *x, int pos, int *so, int *eo)
{
 int flags = 0, rc;

 if (pos > 0 || !(x->kind & WPE_ROW_STARTS_LINE) || goes_on_forward(x))
  flags |= REG_NOTBOL;
 if (!(x->kind & WPE_ROW_ENDS_LINE))
  flags |= REG_NOTEOL;
 if (pos > 0 && c->needs_context)
  rc = engine_match_with_context(c, x, pos, flags, so, eo);
 else
  rc = engine_match_direct(c, &c->re, x, pos, flags, so, eo);
 if (rc == ROWFIND_INSIDE_GLYPH)
  return(ENGINE_INSIDE);
 if (rc != 0)
 {
  *so = *eo = 0;
  return(ENGINE_NONE);
 }
 return(ENGINE_MATCH);
}

/* ---- what a hit may be ---- */

/** is_char_start - Is @p the first byte of a character of the row, or its end? */
static int is_char_start(const RowSearch *x, int p)
{
 return(e_utf8_glyph_floor(x->row, x->len, p) == p);
}

/** char_start_up - The first character start at or after @p. */
static int char_start_up(const RowSearch *x, int p)
{
 int f;

 if (p <= 0)
  return(0);
 if (p >= x->len)
  return(x->len);
 f = e_utf8_glyph_floor(x->row, x->len, p);
 if (f == p)
  return(p);
 return(f + e_utf8_seq_len(x->row + f, x->len - f));
}

/** next_start_after - The first character start behind the byte @p. */
static int next_start_after(const RowSearch *x, int p)
{
 int f, n;

 if (p >= x->len)
  return(x->len + 1);
 f = e_utf8_glyph_floor(x->row, x->len, p);
 n = f + e_utf8_seq_len(x->row + f, x->len - f);
 return(n > p ? n : p + 1);
}

/** is_word_byte - A letter, a digit, `_`, or a byte of a character beyond ASCII. */
static int is_word_byte(unsigned char c)
{
 return(isalnum(c) || c == '_' || c >= WORD_BYTE_HIGH);
}

/** words_ok - Do no word bytes touch the hit's two edges? */
static int words_ok(const RowSearch *x, int so, int eo)
{
 if (so > 0 && is_word_byte(x->row[so - 1]))
  return(0);
 if (eo < x->len && is_word_byte(x->row[eo]))
  return(0);
 return(1);
}

/**
 * zero_width_ok - May an empty match at @so be a hit?
 *
 * Not at column 0 of a row that continues a line (that place is the end of
 * the row before, found there once), and not where the search starts when it
 * goes on from a hit, so a search never stands on one place.
 */
static int zero_width_ok(const RowSearch *x, int so, int from, int to)
{
 if (so == 0 && !(x->kind & WPE_ROW_STARTS_LINE))
  return(0);
 if (!(x->how & WPE_ROWFIND_AFTER_HIT))
  return(1);
 if (x->how & WPE_ROWFIND_BACKWARD)
  return(so != to);
 return(so != from);
}

/** hit_acceptable - Is the match [@so, @eo) a hit inside [@from, @to]? */
static int hit_acceptable(const RowSearch *x, int so, int eo, int from, int to)
{
 if (so < from || eo > to)
  return(0);
 if (!is_char_start(x, so) || !is_char_start(x, eo))
  return(0);
 if (so == eo)
  return(zero_width_ok(x, so, from, to));
 if (x->words && !words_ok(x, so, eo))
  return(0);
 return(1);
}

/**
 * walk - Visit the matches that start at or after @start, one per start.
 * @keep_last: 0 stops at the first hit, 1 goes on and keeps the last.
 *
 * After a match that is no hit the walk goes on at the next character start,
 * so every start of the row is seen once, as a search by hand would.
 * Return: 1 when a hit was found.
 */
static int walk(RowfindCache *c, const RowSearch *x, int start, int from, int to,
                int keep_last, WpeRowHit *hit)
{
 int pos = start, so, eo, found = 0, answer;

 while (pos <= x->len && pos <= to)
 {
  answer = engine_match(c, x, pos, &so, &eo);
  if (answer == ENGINE_NONE)
   break;
  if (so > to)
   break;
  if (answer == ENGINE_MATCH && hit_acceptable(x, so, eo, from, to))
  {
   hit->so = so;
   hit->eo = eo;
   found = 1;
   if (!keep_last)
    break;
  }
  pos = next_start_after(x, so);
 }
 return(found);
}

/**
 * search_backward - The hit that starts last in [@from, @to].
 *
 * Walks forward over a window that ends at @to and doubles until it holds a
 * hit or reaches @from: a hit in a narrow window is final, so a Change All
 * from the end of a long row costs the window and not the row each step.
 */
static int search_backward(RowfindCache *c, const RowSearch *x, int from, int to,
                           WpeRowHit *hit)
{
 int width = ROWFIND_WINDOW_FIRST, start;

 for (;;)
 {
  if (to - from <= width)
   start = from;
  else
  {
   start = e_utf8_glyph_floor(x->row, x->len, to - width);
   if (start < from)
    start = from;
  }
  if (walk(c, x, start, from, to, 1, hit))
   return(1);
  if (start <= from)
   return(0);
  width *= 2;
 }
}

/* ---- the owner's calls ---- */

/**
 * wpe_rowfind_row - Find the Find text of @fd on one row.
 * @row, @row_len: the row's bytes, without its line break.  The byte at
 * row[row_len] must exist and be readable (the row's line break, or a zero):
 * the C library's engine may look at the byte behind the range it is given
 * (NetBSD 10 does), and the owner never reads past it.
 * @kind: WPE_ROW_STARTS_LINE and WPE_ROW_ENDS_LINE as they hold for this row.
 * @from, @to: the byte columns a hit must lie in (the cursor and the block's
 * edges); a hit starts at or after @from and ends at or before @to.
 * @how: WPE_ROWFIND_BACKWARD for the hit that starts last, and
 * WPE_ROWFIND_AFTER_HIT when the search goes on from a hit.
 * @hit: receives the columns of the hit.
 *
 * A user sees the Find text found where it is a word, a character and a case
 * of its own, never inside an accented letter, never across the edge of a
 * block, and `^` and `$` only at the ends of a line.  An empty Find text
 * finds nothing, and neither does a row too long, or memory too short, to
 * make the text the engine reads of it (a row with a Latin-1 byte in it is
 * read with a stand-in for each, see row_for_engine).
 * Return: 1 a hit, 0 none on this row, -1 the text does not compile as an
 * expression (wpe_rowfind_error says why).
 */
int wpe_rowfind_row(const FIND *fd, const unsigned char *row, int row_len,
                    unsigned kind, int from, int to, unsigned how, WpeRowHit *hit)
{
 RowSearch x;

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
 x.row = row;
 x.len = row_len;
 x.kind = kind;
 x.how = how;
 x.words = (fd->sw & FIND_WHOLE_WORDS) != 0;
 x.reads_bytes = !g_cache.reads_utf8;
 if (from < 0)
  from = 0;
 if (to > row_len)
  to = row_len;
 if (from > to)
  return(0);
 from = char_start_up(&x, from);
 to = e_utf8_glyph_floor(row, row_len, to);
 if (from > to)
  return(0);
 if (!row_for_engine(&g_cache, row, row_len, &x))
  return(0);
 if (how & WPE_ROWFIND_BACKWARD)
  return(search_backward(&g_cache, &x, from, to, hit));
 return(walk(&g_cache, &x, from, from, to, 0, hit));
}

/**
 * wpe_rowfind_error - The words that say why the last Find text did not
 * compile, for the status row.
 * Return: regerror's text, or NULL when the last compile worked.
 */
const char *wpe_rowfind_error(void)
{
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
 * engine's text of the last row, the copy row and the ctype.  The editor
 * calls it once when it ends.
 */
void wpe_rowfind_release(void)
{
 cache_clear(&g_cache);
 text_release(&g_text);
 g_has_error = 0;
 g_resume.valid = 0;
#ifndef WPE_ROWFIND_STARTEND
 free(g_scratch);
 g_scratch = NULL;
 g_scratch_size = 0;
#endif
#ifdef WPE_ROWFIND_LOCALES
 if (g_utf8_ctype != (locale_t)0)
  freelocale(g_utf8_ctype);
 g_utf8_ctype = (locale_t)0;
 g_ctype_probed = 0;
#endif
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
