#ifndef WE_ASKTEXT_H
#define WE_ASKTEXT_H
/*-------------------------------------------------------------------------*\
  <we_asktext.h> -- where the answers of a question written as text stand

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  A question of the assistant may be rows of a window ("y = allow    n / Esc =
  deny") and not a box.  Whoever writes such a row gives the words of its
  answers here; the painter of the window's rows says into which cell it drew
  each of their bytes, and a click on those cells is the answer's key.

  Nothing is looked for in the text.  A row is known by where it was written:
  the owner of the window's text says when rows come or go above it, and a row
  that no longer ends in the words given has no answers.  So the row of an
  older question, and a row of the assistant's own words that reads like one,
  is only text.  The cells are those of the last paint, and one that shows
  something else by now, or lies under another window, answers nothing.
\*-------------------------------------------------------------------------*/

#include "we_layout.h"
#include "we_askkey.h"

struct FNST;
struct WPE_ROW_MAP;

/** A question is about to write its rows: nothing of the one before can be clicked any more. */
void wpe_asktext_begin(void);

/** Row @row of @wf ends a line whose last words are @answers, as wpe_net_row_places reads them.  @letters: the
    letters among them that answer, upper case; @words: the other keys.  Its cells are known from the next paint on. */
void wpe_asktext_line(struct FNST *wf, int row, const char *answers, const char *letters, const WpeNetWord *words);

/** The lines of a window were wrapped again at another width: the answers are clicked where they stand now. */
void wpe_asktext_rows_follow(const struct WPE_ROW_MAP *m);

/** The question whose rows were given is open now. */
void wpe_asktext_open(void);

/** The open question is over.  Rows given for one that is still to open stay. */
void wpe_asktext_end(void);

/** The key whose words are drawn at the screen's cell (@x, @y), or 0. */
int wpe_asktext_key_at(int x, int y);

/** The @i-th answer as drawn: its key, its first cell and its cells, for the trace.  Return: 0 when there are no more. */
int wpe_asktext_nth(int i, int *key, int *x, int *y, int *w);

/* ---- the painter of the rows ---- */

/** The rows of @f are about to be drawn, all that show. */
void wpe_asktext_paint_begins(const struct FNST *f);

/** Row @y of @f is about to be drawn at the screen's row @sy.  Return: 1 when wpe_asktext_cell wants its bytes. */
int wpe_asktext_row_begins(const struct FNST *f, int y, int sy);

/** Byte @at of the row begun last was drawn into the one cell (@x, @sy). */
void wpe_asktext_cell(int at, int x, int sy);

/* ---- the owner of clicks (we_click.h) ---- */

/** The answers drawn in @f, as places a click is aimed at.  @out: room for WPE_ANSWER_SHOWN_MAX.  Return: how many. */
int wpe_asktext_shown(const struct FNST *f, WpeBoxShown *out);

#endif
