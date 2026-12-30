/* we_rowread.h                                           */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* The readers of a row.  A buffer has exactly mxlines rows, and a row holds
   len + 2 bytes from s[0]: the text, the line break, a NUL.  Nothing lies
   before s[0] and nothing behind the NUL.  Every walk of the editor that
   reads the bytes of a row (the bracket matcher, the painters, the syntax
   scanner, the beautifier) asks these functions for them, and a position the
   text does not have reads as "no character": no bracket, no quote, no
   slash, no hash, no space, no letter, so no walk acts on it and a step that
   ran off the text ends the walk instead of reading memory the row does not
   own.

   They are static inline, in a header of their own, so that a unit which
   links one walker (test_brkmatch, test_rowread) needs no object of the
   editor, and so that who may write a row (we_buffer.c) stays one file.
   Each call indexes afresh: the beautifier deletes and inserts inside the row
   it is walking, and a pointer kept across such a call would be stale.
   tests/check-brk-bounds.sh keeps every other file from indexing a row. */

#ifndef WE_ROWREAD_H
#define WE_ROWREAD_H

#include "edit.h"

/* What a read outside the text gives. */
#define WPE_ROW_NONE   (-1)

/**
 * wpe_row_has - Whether the text has a row @y.
 * The one place a walk learns where the text begins and ends: a loop runs
 * while the row it is on exists, and a walk that a skip left above row 0 or
 * below the last row stops at its next test.
 */
static inline int wpe_row_has(const BUFFER *b, int y)
{
 return y >= 0 && y < b->mxlines;
}

/**
 * wpe_rows_exist - Whether the buffer has its rows at all (a window being
 * built or closed has none yet or no more).
 */
static inline int wpe_rows_exist(const BUFFER *b)
{
 return b->bf != NULL;
}

/**
 * wpe_row_stored - Whether row @y exists and holds its bytes.
 * A row a buffer is still building (or has released) has no bytes yet; a dump
 * or a copy of the text asks this before it reads any.
 */
static inline int wpe_row_stored(const BUFFER *b, int y)
{
 return wpe_row_has(b, y) && b->bf[y].s != NULL;
}

/**
 * wpe_row_len - The length of a row's text, 0 when the text has no row @y.
 * A row the text does not have is empty, so a walk left there has nothing to
 * read.
 */
static inline int wpe_row_len(const BUFFER *b, int y)
{
 if (!wpe_row_has(b, y))
  return 0;
 return b->bf[y].len;
}

/**
 * wpe_row_nrc - The bytes of a row's text with its line break, the second
 * count the row owner keeps, 0 when the text has no row @y.
 * A walk that joins rows into lines asks it where a row ends its line (the
 * count is above the length) and where it is only a segment the editor
 * wrapped.
 */
static inline int wpe_row_nrc(const BUFFER *b, int y)
{
 if (!wpe_row_has(b, y))
  return 0;
 return b->bf[y].nrc;
}

/**
 * wpe_row_byte - The byte at (@y, @x), WPE_ROW_NONE when there is none.
 * @x: the column, 0..len+1 to read the text, the line break or the NUL
 * The one way a step looks at a character.  A column before the row or past
 * its NUL, or a row the buffer does not have, is WPE_ROW_NONE: a slash at
 * column 0 cannot close a comment, and a skip that ran off the text has
 * nothing left to read.
 */
static inline int wpe_row_byte(const BUFFER *b, int y, int x)
{
 if (!wpe_row_has(b, y))
  return WPE_ROW_NONE;
 if (x < 0 || x > b->bf[y].len + 1)
  return WPE_ROW_NONE;
 return b->bf[y].s[x];
}

/**
 * wpe_row_text - The text of a row from a column on, as a C string; "" when
 * the text has no such place.
 * For a test that reads a few bytes of a row (ispif, strncmp): it gets "",
 * which is no directive and no word, outside the text.  The result is a
 * row's start for a function that stops at the NUL, not a base for pointer
 * arithmetic.
 */
static inline const char *wpe_row_text(const BUFFER *b, int y, int x)
{
 if (!wpe_row_has(b, y))
  return "";
 if (x < 0 || x > b->bf[y].len + 1)
  return "";
 return (const char *) b->bf[y].s + x;
}

/**
 * wpe_row_bytes - A row's bytes, and its length in @len when that is not NULL.
 * For a function that takes the row and its length (the syntax scanner, a
 * search); "" and 0 when the text has no row @y.  A caller that has its own
 * wpe_row_len passes NULL.
 */
static inline const unsigned char *wpe_row_bytes(const BUFFER *b, int y, int *len)
{
 if (len)
  *len = wpe_row_len(b, y);
 return (const unsigned char *) wpe_row_text(b, y, 0);
}

/**
 * wpe_row_from - A row's bytes from column @x on, for a function that takes
 * them with their count (what follows a cut, the tail of a line).
 * The count is wpe_row_len(b, y) - @x; "" when @x is outside the text.  Like
 * wpe_row_bytes it is handed on whole and never indexed: to a function, or
 * into the one piece of a line the row owner is about to build.
 */
static inline const unsigned char *wpe_row_from(const BUFFER *b, int y, int x)
{
 return (const unsigned char *) wpe_row_text(b, y, x);
}

/**
 * wpe_row_copy - Copy up to @n bytes of row @y, from column @x on, into @dst.
 * For a function that gathers text out of rows (the selection, the text sent
 * to the assistant, the word under the cursor): a count that is a little too
 * large, or a column past the end of a short row, copies what the row has and
 * no more, instead of reading beyond the row's NUL into memory it does not own.
 * Return: the number of bytes copied, 0 when the text has no such place.
 */
static inline int wpe_row_copy(const BUFFER *b, int y, int x, void *dst, int n)
{
 int avail;

 if (!wpe_row_stored(b, y) || x < 0 || n <= 0)
  return 0;
 avail = wpe_row_len(b, y) - x;
 if (avail <= 0)
  return 0;
 if (n > avail)
  n = avail;
 memcpy(dst, b->bf[y].s + x, (size_t) n);
 return n;
}

/**
 * wpe_row_cstr - A row as a C string for an array of rows that a function
 * joins or walks, NULL when the row has no bytes.
 * For the language server's copy of the text: the array holds one entry per
 * row and the join stops each at its line break.  The entry is the row's own
 * bytes, good until the text changes, and it is const, so an array that keeps
 * it can read the text but cannot change it.
 */
static inline const char *wpe_row_cstr(const BUFFER *b, int y)
{
 if (!wpe_row_stored(b, y))
  return NULL;
 return (const char *) b->bf[y].s;
}

/**
 * wpe_row_find - The column where @needle first occurs in row @y, WPE_ROW_NONE
 * when it does not (or the text has no such row).
 * For a jump to the word a compiler message quoted: the cursor goes to the
 * column, and a row without the word leaves the caller to choose.
 */
static inline int wpe_row_find(const BUFFER *b, int y, const char *needle)
{
 const char *row = wpe_row_text(b, y, 0);
 const char *hit = strstr(row, needle);

 if (hit == NULL)
  return WPE_ROW_NONE;
 return (int) (hit - row);
}

/**
 * wpe_row_view - A row as a walker takes it: its bytes in @s and its length
 * in @len ("" and 0 outside the text).
 * For a walk that keeps one entry for each row of the text (the compiler
 * message matcher) and reads them later; the bytes are the row's own, so the
 * entry is good until the text changes.  Because the row's address leaves the
 * statement here, the walk that takes it is one the row check names: nothing
 * else may keep a row.
 */
static inline void wpe_row_view(const BUFFER *b, int y, const char **s, int *len)
{
 *s = wpe_row_text(b, y, 0);
 *len = wpe_row_len(b, y);
}

/**
 * wpe_row_is - Whether row @y of the text reads exactly as @text.
 * For an owner that takes back a row it wrote only while nobody changed it
 * (a waiting line at the foot of Messages): a row the user typed over is
 * not the owner's to delete.  A row the text does not have reads as nothing.
 */
static inline int wpe_row_is(const BUFFER *b, int y, const char *text)
{
 size_t n = strlen(text);

 if (!wpe_row_stored(b, y) || (size_t) wpe_row_len(b, y) != n)
  return 0;
 return memcmp(wpe_row_text(b, y, 0), text, n) == 0;
}

/**
 * wpe_row_ends_line - Whether row @y ends in a line break (not a soft row
 * the next one continues).  A row the text does not have ends nothing.
 */
static inline int wpe_row_ends_line(const BUFFER *b, int y)
{
 return wpe_row_byte(b, y, wpe_row_len(b, y)) == WPE_WR;
}

/**
 * wpe_row_is_continuation - Whether row @y is the rest of the line the row
 * above it begins: the editor wrapped that line at Max. Columns, so the file
 * has no line break between the two.  A layout that works on the file's lines
 * leaves such a row's head alone, since what stands there is the middle of a
 * line and not the start of one.
 */
static inline int wpe_row_is_continuation(const BUFFER *b, int y)
{
 return y > 0 && wpe_row_has(b, y) && !wpe_row_ends_line(b, y - 1);
}

/**
 * wpe_line_first_row - The first row of the line row @y belongs to; a row the
 * text does not have is its own.
 *
 * A line wider than Max. Columns goes on over the rows below its first.  A
 * command the user knows as one on lines (Delete Line, Mark Line, an indent, a
 * comment, a breakpoint) asks here where the line begins, and
 * wpe_line_last_row where it ends, and never takes a row for a line.
 */
static inline int wpe_line_first_row(const BUFFER *b, int y)
{
 while (wpe_row_is_continuation(b, y))
  y--;
 return y;
}

/**
 * wpe_line_last_row - The last row of the line row @y belongs to.
 */
static inline int wpe_line_last_row(const BUFFER *b, int y)
{
 while (wpe_row_has(b, y + 1) && !wpe_row_ends_line(b, y))
  y++;
 return y;
}

/**
 * The kinds of unit a walk of a row meets.  A cluster is the character one
 * cell holds; the others are what a row holds that is no character.
 */
#define WPE_UNIT_CLUSTER  0   /* a character: the cell's code point and columns */
#define WPE_UNIT_TAB      1   /* a tab: blanks up to its next stop */
#define WPE_UNIT_CONTROL  2   /* a control: '^' and its letter */
#define WPE_UNIT_BROKEN   3   /* a lead byte whose sequence is no character */
#define WPE_UNIT_BYTE     4   /* a byte that starts no character */
#define WPE_UNIT_END      5   /* a place the row's text does not have */
#define WPE_UNIT_ESCAPE   6   /* a byte that is no character, DEL or a character
                                 that reorders text: its shown form, \xnn, ^? or \uNNNN */


/* One unit of a row: what a walk of it paints, steps over or counts.  The
   tag is named so a header that does not read rows (edit.h) can declare a
   function that takes one. */
typedef struct WpeRowUnit {
 int kind;              /* one of WPE_UNIT_* */
 int bytes;             /* the row's bytes it takes, 1 or more */
 int cells;             /* the screen cells it takes, 1 or more */
 int ch;                /* the byte of a control, or of a byte that is no
                           character; 0 for every other kind */
 EUtf8Cluster cluster;  /* the character, for WPE_UNIT_CLUSTER */
 WpeShownUnit shown;    /* the shown form, for WPE_UNIT_ESCAPE; one cell a
                           character, so cells is its length */
} WpeRowUnit;

/**
 * wpe_row_is_latin1_text - Is the text of @b a help page, whose bytes are
 * Latin-1 letters and not stray bytes?
 *
 * The help files are old, 8-bit text; every other text is UTF-8, and a byte
 * in it that is no character is shown by its value.
 */
static inline int wpe_row_is_latin1_text(const BUFFER *b)
{
 return b->f != NULL && b->f->dtmd == DTMD_HELP;
}

/**
 * wpe_bytes_unit_at - The unit of the @len bytes at @s that starts at byte
 * @x and stands at display column @col.
 * @tabn: the columns a tab stop is apart; @latin1: the bytes are a help
 * page's Latin-1 text; @u: receives the unit.
 *
 * The one walk of a text row, on the bytes: the painters and the cursor ask
 * it through wpe_row_unit_at and the wrap rule asks it directly, so a row is
 * cut at the cells it is drawn in.  What a tab, a control, a character or a
 * byte that is no character takes comes from here, so no walk does that
 * arithmetic of its own.  A character is the cluster owner's answer
 * (e_utf8_cluster_at): a letter and the accents typed after it are one unit
 * in one cell, as the terminal draws them, so a name a Mac stored as a letter
 * and an accent is not a column wider than it looks.  A place the bytes do
 * not have is WPE_UNIT_END: one byte, one cell, no character, and no read
 * outside them.
 * Return: the bytes of the unit, 1 or more.
 */
static inline int wpe_bytes_unit_at(const unsigned char *s, int len, int x,
                                    int col, int tabn, int latin1,
                                    WpeRowUnit *u)
{
 int ch;

 u->kind = WPE_UNIT_END;
 u->bytes = 1;
 u->cells = 1;
 u->ch = 0;
 u->cluster.bytes = 0;
 u->cluster.cols = 1;
 u->cluster.base = 0;
 u->cluster.nmarks = 0;
 if (x < 0 || x >= len)
  return 1;
 ch = s[x];
 if (ch == WPE_TAB)
 {
  u->kind = WPE_UNIT_TAB;
  u->cells = tabn - col % tabn;
  return 1;
 }
 if (ch < WPE_SHOWN_BLANK)
 {
  u->kind = WPE_UNIT_CONTROL;
  u->cells = WPE_SHOWN_CTRL_CELLS;
  u->ch = ch;
  return 1;
 }
 if (ch >= WPE_SHOWN_DEL && !latin1)
 {
  u->shown = wpe_shown_unit(s + x, len - x);
  if (u->shown.kind == WPE_SHOWN_ESCAPE)
  {
   u->kind = WPE_UNIT_ESCAPE;
   u->bytes = u->shown.bytes;
   u->cells = u->shown.cells;
   return u->bytes;
  }
 }
 if (!e_utf8_is_lead((unsigned char)ch) &&
     !(ch < WPE_SHOWN_ASCII_END && x + 1 < len &&
       s[x + 1] >= WPE_SHOWN_ASCII_END))
 {                                /* a plain byte: no accent can follow it */
  u->kind = WPE_UNIT_BYTE;
  u->ch = ch;
  return 1;
 }
 u->bytes = e_utf8_cluster_at(s + x, len - x, &u->cluster);
 if (u->cluster.base == 0)
 {
  u->kind = WPE_UNIT_BROKEN;
  u->cells = 1;
  u->bytes = u->cluster.base_bytes;
  return u->bytes;
 }
 if (ch < WPE_SHOWN_ASCII_END && u->bytes == 1)
 {                                /* a plain byte that no accent followed */
  u->kind = WPE_UNIT_BYTE;
  u->ch = ch;
  return 1;
 }
 u->kind = WPE_UNIT_CLUSTER;
 u->cells = u->cluster.cols;
 return u->bytes;
}

/**
 * wpe_bytes_end_col - The column the @len bytes at @s end at when the first
 * of them is drawn at column @col.
 * @tabn: the columns a tab stop is apart; @latin1: a help page's bytes.
 */
static inline int wpe_bytes_end_col(const unsigned char *s, int len, int col,
                                    int tabn, int latin1)
{
 WpeRowUnit u;
 int at;

 for (at = 0; at < len; at += u.bytes)
 {
  wpe_bytes_unit_at(s, len, at, col, tabn, latin1, &u);
  col += u.cells;
 }
 return col;
}

/** wpe_row_unit_at - wpe_bytes_unit_at for row @y of @b; a row the text does
    not have is WPE_UNIT_END. */
static inline int wpe_row_unit_at(const BUFFER *b, int y, int x, int col,
                                  int tabn, WpeRowUnit *u)
{
 int len = 0;
 const unsigned char *s = NULL;

 if (wpe_row_has(b, y))
  s = wpe_row_bytes(b, y, &len);
 return wpe_bytes_unit_at(s, len, x, col, tabn, wpe_row_is_latin1_text(b), u);
}

/** wpe_col_behind_blank - The column behind the blank @byte that stands at column @col: the next tab stop
    for a tab (@tabn columns apart), else one on. */
static inline int wpe_col_behind_blank(int col, int byte, int tabn)
{
 if (byte == '\t')
  return (col / tabn + 1) * tabn;
 return col + 1;
}

/**
 * wpe_row_edge - Where a walk of row @y starts when the @edge leftmost cells
 * of the window are scrolled off it.
 * @tabn: the columns a tab stop is apart; @cut: receives the cells of that
 * unit the edge hides, 0 when the unit starts at the edge.
 *
 * What the user gets: a window scrolled right shows blanks in the cells a
 * cut character still has on screen, and the character after it in its own
 * column.  A walk that instead stepped back into the cut character drew one
 * byte of it as a character of its own: half a wide Chinese letter came out
 * as a soft hyphen.
 * Return: the byte of the unit at the edge, wpe_row_len(b, y) when the row
 * ends before it.
 */
static inline int wpe_row_edge(const BUFFER *b, int y, int edge, int tabn,
                               int *cut)
{
 WpeRowUnit u;
 int len = wpe_row_len(b, y);
 int i = 0, at = 0;

 *cut = 0;
 while (i < len && at < edge)
 {
  wpe_row_unit_at(b, y, i, at, tabn, &u);
  if (at + u.cells > edge)
  {
   *cut = edge - at;
   return i;
  }
  i += u.bytes;
  at += u.cells;
 }
 return i;
}

/**
 * wpe_row_ends_before_edge - Does row @y end to the left of the window's first cell?
 * @edge: the cells scrolled off the window's left side; @tabn: the columns a tab stop is apart.
 *
 * What the user gets: a window scrolled to the right shows nothing of a short row, and so not the sign that marks
 * its end either: that sign stands where the row ends, off the screen, and not at the window's left edge.  A row
 * that ends exactly at the edge is not before it, and keeps its sign in the first cell.
 * Return: 1 when the row's cells all lie left of the edge, else 0.
 */
static inline int wpe_row_ends_before_edge(const BUFFER *b, int y, int edge, int tabn)
{
 WpeRowUnit u;
 int len = wpe_row_len(b, y);
 int i = 0, at = 0;

 while (i < len && at < edge)
 {
  wpe_row_unit_at(b, y, i, at, tabn, &u);
  i += u.bytes;
  at += u.cells;
 }
 return at < edge;
}

#endif /* WE_ROWREAD_H */
