/* we_synrow.h -- the one owner of "what is a row of source text inside of".

   The colours of a source window are one state per row: whether the row
   starts inside a string, a character constant, a block comment or a
   preprocessor directive.  Two pieces of code used to decide how a row
   changes that state (the painter and the scan that hands the state to the
   next row) and they disagreed, so the rows below an odd line were painted
   from the wrong start.  This owner has the one walk: the class of every
   byte of a row, and the state the row hands on, come from the same steps.

   What the user gets: a comment, string or directive that is opened on one
   row is coloured the same way whether the editor paints the row or only
   works out the state for the row below it.

   The walk is pure C over a language's rule, the bytes of one row and a
   length.  It names no window, buffer or colour, so a test, or another
   scanner that has to agree with the colours, links this file alone.  It
   reads bytes[0..len) and the rule's strings up to their terminators,
   nothing else.

   Copyright (C) 2026 Juan Manuel Méndez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later. */

#ifndef WE_SYNROW_H
#define WE_SYNROW_H

#include "WeProg.h"

/** What a row starts inside of; the only thing a window keeps per row.
 *  Opaque outside we_synrow.c: other code stores, copies and compares it
 *  with WPE_SYN_START, and asks the functions below what it means. */
typedef int WpeSynState;

/** The state of the first row of a text, and of any row that starts afresh. */
#define WPE_SYN_START 0

/** How far after an apostrophe an escaped character constant may close
 *  ('\x41', '\u{10FFFF}'), and the most a syntax_def may give for a
 *  language's character-constant span. */
#define WPE_SYN_ESCAPE_SPAN 12

/** What a byte is, for the painter to turn into a colour. */
typedef enum {
 WPE_SYN_TEXT,        /* plain text: names, blanks, operators that are not words */
 WPE_SYN_KEYWORD,     /* a reserved word or an operator */
 WPE_SYN_CONSTANT,    /* a number, a string or a character constant */
 WPE_SYN_DIRECTIVE,   /* a preprocessor directive */
 WPE_SYN_COMMENT      /* a block comment or a comment to the end of the row */
} WpeSynClass;

/** One walk over one row.  The members are the walk's own: nothing outside
 *  we_synrow.c reads or writes them.  Allocate it on the stack and start it
 *  with wpe_syn_walk_begin. */
typedef struct WpeSynWalk {
 const WpeSyntaxRule *rule;   /* the language */
 const unsigned char *bytes;  /* the row's text, not necessarily terminated */
 int len;                     /* its length in bytes */
 int at;                      /* the next byte to step */
 int mode;                    /* what the walk is inside of at @at */
 int directive_row;           /* a directive surrounds the comment or string */
 int row_starts_in_code;      /* the row began in no string, constant or comment */
 int text_seen;               /* a byte that is not a blank was stepped over */
 int escaped;                 /* the last byte left an odd run of quoting chars */
 int comment_start_end;       /* last byte of the delimiter that opened the comment */
} WpeSynWalk;

/**
 * wpe_syn_walk_begin - Start a walk over one row.
 * @w: the walk to start; @rule: the language of the file; @bytes/@len: the
 * row's text; @start: the state the row above handed on (WPE_SYN_START for
 * the first row).
 *
 * A state this owner never produced is read as WPE_SYN_START, so a damaged
 * state cannot make the walk read or colour the row in a way no row can.
 */
void wpe_syn_walk_begin(WpeSynWalk *w, const WpeSyntaxRule *rule,
                        const unsigned char *bytes, int len,
                        WpeSynState start);

/**
 * wpe_syn_walk_step - Step over the next byte of the row and say what it is.
 * @w: the walk.
 *
 * The painter calls it once for every byte of the row, the bytes it does not
 * draw (left of the view, the later bytes of a multi-byte character) too, so
 * the colour of a byte never depends on which bytes are on the screen.  After
 * the last byte it does not move and answers what wpe_syn_walk_rest says: one
 * call then gives the colour for the blank cells to the right of the text,
 * and a row cut at the window's edge gets the colour of its next byte.
 * Return: the class of the byte just stepped over.
 */
WpeSynClass wpe_syn_walk_step(WpeSynWalk *w);

/**
 * wpe_syn_walk_rest - The class of the cells after the row's last byte.
 * @w: the walk, stepped over every byte of the row.
 *
 * A comment or a string left open paints the blank cells after the text in
 * its own colour, so a selection or a line-end mark does not break it.
 * Return: the class of those cells.
 */
WpeSynClass wpe_syn_walk_rest(const WpeSynWalk *w);

/**
 * wpe_syn_walk_end - Step over the bytes that are left, then give the state
 * the next row starts in.
 * @w: the walk.
 *
 * A block comment is handed on to every next row.  A string, a character
 * constant or a directive is handed on only when the row ends in the
 * language's continue character acting as an escape (a backslash before the
 * row break in C), or when the language marks a continued row by a column
 * (Fortran).  Anything else, a comment to the end of the row included,
 * starts the next row afresh.
 * Return: the state for the next row.
 */
WpeSynState wpe_syn_walk_end(WpeSynWalk *w);

/**
 * wpe_syn_row_end - The state the row after this one starts in, given the
 * state this row starts in.
 * @rule/@bytes/@len/@start: as wpe_syn_walk_begin.
 *
 * What the editor needs when it only has to know the state of the rows below
 * an edit and no row is painted.  It is wpe_syn_walk_begin and
 * wpe_syn_walk_end, so it cannot differ from the colours.
 * Return: the state for the next row (before wpe_syn_row_continues).
 */
WpeSynState wpe_syn_row_end(const WpeSyntaxRule *rule,
                            const unsigned char *bytes, int len,
                            WpeSynState start);

/**
 * wpe_syn_row_continues - Whether a row starts in the state the row above
 * handed on.
 * @rule: the language; @bytes/@len: the text of the row that follows;
 * @ends_line: whether that row is followed by a line break (as opposed to
 * being a segment the editor wrapped).
 *
 * Some languages mark a continued statement by a character in one column of
 * the next row (Fortran, column 6): a row with a blank there starts afresh and
 * the colours of a long string or comment do not run into it.  A row shorter
 * than that column has no blank there and carries the state, except that the
 * line break itself counts as a blank in the column just after the text.  A
 * language with no such column always carries it.
 * Return: 1 when the row carries the state, 0 when it starts afresh.
 */
int wpe_syn_row_continues(const WpeSyntaxRule *rule, const unsigned char *bytes,
                          int len, int ends_line);

/**
 * wpe_syn_rule_marks_continued_rows - Whether the language marks a continued
 * row by a column of the next row (Fortran, column 6).
 * @rule: the language.
 *
 * What the editor asks when the edit of one row can change the state of that
 * same row: for such a language the row's own text says whether it carries the
 * state of the row above, so the row itself is recomputed, not only those
 * below it.
 * Return: 1 or 0.
 */
int wpe_syn_rule_marks_continued_rows(const WpeSyntaxRule *rule);

/**
 * wpe_syn_state_is_directive - Whether a row starts inside a preprocessor
 * directive.
 * @state: a state handed on by this owner.
 *
 * What a caller asks to know that a row starts in a directive, so it never
 * compares a stored state with a number of its own.
 * Return: 1 or 0.
 */
int wpe_syn_state_is_directive(WpeSynState state);

#endif
