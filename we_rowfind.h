/* we_rowfind.h -- the one owner of a search over a row.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Find, Replace, Change All and Grep ask this owner where the Find text
   occurs on a row; none of them runs a regular expression engine or decides
   what a word, a character, a case or an empty hit is.

   The engine is PCRE2 (libpcre2-8), read through the dialect translator of
   we_rowfind_dialect.h: one engine, one set of Unicode tables and one
   meaning of every escape on every system and in every locale.  It looks at
   the text before a start, so a \b at a start inside a row is judged by the
   character beside it, and it reads code points, so a range such as [а-я]
   is the characters between those two.  The owner counts the work of a
   search itself (a budget for one call, the same number under the JIT and
   under the interpreter), so a text that would run for minutes is refused
   with a sentence instead of being searched. */

#ifndef WE_ROWFIND_H
#define WE_ROWFIND_H

#include "edit.h"

/** A hit on a row: byte columns of the row, both on a character start or at
 *  the row's length.  eo == so is a zero-width hit: a position. */
typedef struct {
 int so;
 int eo;
} WpeRowHit;

/* The engine never sees a byte that is not UTF-8.  A glyph the editor shows
   as no character (a stray byte, a bad-scalar sequence: we_utf8.h,
   e_utf8_glyph_at) is handed to the engine as a code point of its own in the
   last private-use plane, one character to the engine as it is one glyph on
   the screen, the same on every system.  A stray byte b (0x80 to 0xFF) is
   BASE + b, U+10FE80 to U+10FEFF; the sequences of the right shape that are
   no scalar (an overlong form, a surrogate, a lead above F4) are all
   BAD_GLYPH, U+10FE7F, so a Find text that holds one finds any other.  The
   range stays clear of the plane's last code points (U+10FFFE and U+10FFFF
   are noncharacters).  A file that holds these code points itself reads the
   same as the byte it stands for. */
#define WPE_ROWFIND_STANDIN_BASE      0x10FE00
#define WPE_ROWFIND_STANDIN_BAD_GLYPH 0x10FE7F

/* What a word of a text is made of: letters and digits of any script and `_`,
   with the marks and joiners that go with them; no punctuation, no sign, no
   blank.  Whole Words of Find, the word keys (Ctrl-Right, Ctrl-Left, Ctrl-T,
   Ctrl-Del, Ctrl-Backspace), Mark Word and the double click all ask here.  A
   name of a programming language is another thing: its own reader decides it. */
int wpe_rowfind_word_char(int cp);
int wpe_word_at(const unsigned char *s, int len, int x);

/* The letter at @s made a capital (@up) or a small one in place, by the table Find
   folds with, so on every system and in every locale the same. */
int wpe_letter_change(unsigned char *s, int avail, int up);

/* The option bits of FIND.sw that decide how a search is compiled. */
#define FIND_CASE_SENSITIVE 128
#define FIND_WHOLE_WORDS     64
#define FIND_REGULAR         32
#define FIND_COMPILE_BITS (FIND_CASE_SENSITIVE | FIND_WHOLE_WORDS | FIND_REGULAR)

/* What a row is in its line (a line longer than Max. Columns is several
   rows, and ^ and $ belong to the line, not to the row). */
#define WPE_ROW_STARTS_LINE  1u   /* the first row, or the row before ends with a line break */
#define WPE_ROW_ENDS_LINE    2u   /* the row ends with a line break, or is the last row */

/* How the search runs. */
#define WPE_ROWFIND_AFTER_HIT  8u /* the search goes on from a hit: no zero-width hit where it starts */
/* @row and @row_len are those of the last call and no byte of them changed
   since: the call then costs what it scans and not the row's length, so a
   pass over a long line does not read all of it again at each hit. */
#define WPE_ROWFIND_SAME_TEXT 16u

/* The work and the memory one call of wpe_rowfind_row may spend, as the
   owner counts them (we_rowfind.c, section "the bound"). */
#define WPE_ROWFIND_WORK_FIXED     1000000000ULL  /* steps, for any row */
#define WPE_ROWFIND_WORK_PER_BYTE  512ULL         /* steps more for each byte of the engine's text */
#define WPE_ROWFIND_MEMORY_FIXED   (64ULL << 20)  /* bytes, for any row */
#define WPE_ROWFIND_MEMORY_PER_BYTE 512ULL        /* bytes more for each byte of the engine's text */
#define WPE_ROWFIND_MEMORY_MAX     (1ULL << 30)   /* never more than this */

/* The caller's contract for @row: the byte at row[row_len] must exist and be
   readable.  The editor's rows have one (the line break after them), Grep's
   line buffer a zero. */

/**
 * wpe_rowfind_row - Find the Find text of @fd on one row.
 * @row, @row_len: the row's bytes, without its line break.
 * @kind: WPE_ROW_STARTS_LINE and WPE_ROW_ENDS_LINE as they hold for this row.
 * @from, @to: the byte columns a hit must lie in (the cursor and the block's
 * edges); a hit starts at or after @from and ends at or before @to.
 * @how: WPE_ROWFIND_AFTER_HIT when the search goes on from a hit.
 * @hit: receives the columns of the first hit.
 *
 * Return: 1 a hit, 0 none on this row, -1 the search cannot be done:
 * the Find text is no expression, or the row needs more work or memory than
 * the owner allows.  wpe_rowfind_error says why.  A row is never skipped in
 * silence: "no hit" always means the row was searched.
 */
int wpe_rowfind_row(const FIND *fd, const unsigned char *row, int row_len,
                    unsigned kind, int from, int to, unsigned how,
                    WpeRowHit *hit);

/**
 * wpe_rowfind_row_back - Find the Find text of @fd on one row, going back.
 * @scope: the columns the search is held to: the row, or the block on it.
 * @to: the column the search goes back from.
 * @how: WPE_ROWFIND_AFTER_HIT when it goes on from a hit at @to.
 * @hit: receives the columns of the hit.
 *
 * The hits are the ones Change All takes in @scope: looked for from its start,
 * left to right, none over another.  The answer is the last of them that ends
 * at or before @to; one that @to is in the middle of is passed over whole.
 *
 * Return: as wpe_rowfind_row.
 */
int wpe_rowfind_row_back(const FIND *fd, const unsigned char *row, int row_len,
                         unsigned kind, const WpeRowHit *scope, int to, unsigned how,
                         WpeRowHit *hit);

/** wpe_rowfind_hit_follows - Was the last hit looked for behind another one,
 * where the line's start is passed and ^ is no more?  Return: 1 or 0. */
int wpe_rowfind_hit_follows(void);

/* The groups a New Text may name, `$1` to `$9`. */
#define WPE_ROWFIND_GROUPS 9

/**
 * wpe_rowfind_group - What group @n of the expression took in the hit the last
 * call of wpe_rowfind_row answered with, so Replace can put it in the New Text.
 * @n: 1 to WPE_ROWFIND_GROUPS; 0 is the whole hit.
 * @group: receives its columns, on the row of that call; empty when the group
 * had no part in the match (one side of a `|`).
 * Return: 1, or 0 when the expression has no such group.
 */
int wpe_rowfind_group(int n, WpeRowHit *group);

/** wpe_rowfind_error - The sentence that says why the last call answered -1
 *  (or why the Find text does not compile), NULL when it did not. */
const char *wpe_rowfind_error(void);

/** wpe_rowfind_engine_pattern - The text the engine is compiled from for the
 * Find text of @fd (escaped, with its stand-ins and, with Case sensitive off,
 * its fold), or NULL when the text is refused or does not compile.  Read only,
 * for the test's reference, so that it reads the pattern the owner made; the
 * text is valid until the next call of the owner. */
const char *wpe_rowfind_engine_pattern(const FIND *fd);

/** wpe_rowfind_release - Free what the owner keeps.  The editor calls it
 *  once when it ends. */
void wpe_rowfind_release(void);

/* Where the last search left the cursor, so that the next one knows it goes
   on from a hit (zero-width hits are found once per place). */
void wpe_rowfind_text_place(int *y, int *x, int row_len, unsigned kind);
void wpe_rowfind_note_resume(int y, int x, int backward);
int  wpe_rowfind_resumes_at(int y, int x, int backward);
void wpe_rowfind_forget_resume(void);

#ifdef WPE_ROWFIND_TEST_HOOKS
/* What the tests read of the owner and no product code does. */

/** The work counted by the last wpe_rowfind_row, in the owner's units. */
unsigned long long wpe_rowfind_test_cost(void);

/** How many calls have read their row from end to end so far. */
unsigned long wpe_rowfind_test_reads(void);

/** Lower a limit of the engine so the row that hits it fits a test: the heap
 *  in KiB, the depth, the JIT stack in bytes; 0 puts the owner's own back. */
void wpe_rowfind_test_limits(unsigned heap_kib, unsigned depth, unsigned long jit_stack_bytes);

/** 1 when the last compiled search runs in the JIT, 0 in the interpreter. */
int wpe_rowfind_test_jit(void);

/** The text given to PCRE2 for the Find text of @fd (after the translator and
 *  the split of wide brackets), or NULL. */
const char *wpe_rowfind_test_pcre2_text(const FIND *fd);

/** 1 when the owner writes a class of wide and narrow members as two for the
 *  PCRE2 library that runs (older than 10.48, or a test build that forces it). */
int wpe_rowfind_test_splits_wide(void);

/** Whether the owner still holds, after the last call, the engine's match
 *  data and its JIT stack (1 held, 0 given back).  A call on a long text
 *  gives both back; a short one keeps them for the next. */
void wpe_rowfind_test_held(int *match_data, int *jit_stack);

/** How many answers of the engine fell where the owner's text has no column
 *  of the row, or were UTF errors, since the process began.  Always 0. */
int wpe_rowfind_test_violations(void);

/** The words Find says for the PCRE2 return code @rc of a match. */
const char *wpe_rowfind_test_sentence_of(int rc);
#endif

#endif
