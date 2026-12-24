/* we_fit.h -- the one owner of a text that is wider than the cells it is
   drawn in.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Every site that shows a path, a name or a sentence in a fixed number of
   cells asks here what the text becomes.  A path keeps its file name first,
   then the folders next to it, then its start; a sentence keeps the words the
   caller says must survive; nothing is cut inside a character.  The text that
   comes out is the shown form: a control byte is ^X, a byte that is no
   character is \xnn, a character that reorders or hides text is \uNNNN, so
   nothing a file name holds reaches the terminal as a control.

   The module is plain C over we_shown.h (the one unit classifier), we_utf8.h
   and the cut mark of we_fmt.h: it knows
   no window, no screen and no editor state, so a unit links it alone.  A
   fitted text is drawn glyph by glyph with the same measure it was counted
   with (wpe_fit_cells), so a title never leaves its frame. */

#ifndef WE_FIT_H
#define WE_FIT_H

#include <stddef.h>

#include "we_utf8.h"

/** The bytes a text of @cells cells can need, with its end: one cell can be
    a letter with every mark the grid draws. */
#define WPE_FIT_SIZE(cells) ((size_t)(cells) * E_CLUSTER_MAX_BYTES + 1)

/** The result of a fit. */
typedef struct {
 int cells;   /* the cells the text in @out takes when drawn */
 int cut;     /* 1 when something was left out, 0 when all of it is there */
} WpeFit;

/** How one part of a line gives way. */
typedef enum {
 WPE_FIT_KEEP,    /* must survive whole: a reason, a mark, the fixed words */
 WPE_FIT_PATH,    /* gives way as a path: file name, near folders, start */
 WPE_FIT_START,   /* gives way at its end, keeps its start: words, a name */
 WPE_FIT_END      /* gives way at its start, keeps its end */
} WpeFitHow;

/** One piece of a line, in order. */
typedef struct {
 const char *text;
 WpeFitHow   how;
 int         keep_tail;   /* WPE_FIT_PATH only: as wpe_fit_path; else 0 */
} WpeFitPart;

/**
 * wpe_fit_cells - The cells @text takes when drawn in its shown form.
 * Used by a caller that centres or pads what it drew; it is the measure the
 * drawer uses, so what was counted is what is drawn.
 * Return: the cells; 0 for NULL.
 */
int wpe_fit_cells(const char *text);

/**
 * wpe_fit_span_cells - The cells the first @bytes of @text take when drawn.
 * For a caller that measures a part of a text: a name inside a row, a caption
 * inside a line.  Return: the cells; 0 for no text.
 */
int wpe_fit_span_cells(const char *text, int bytes);

/**
 * wpe_fit_path - Fit a path into @cells cells of @out, keeping what tells it
 * from another path.
 * @out/@n: the storage, WPE_FIT_SIZE(@cells) bytes holds any result.
 * @keep_tail: the trailing segments that must be told apart, from
 * wpe_fit_tail_apart; 0 or 1 when the path is shown alone.
 *
 * A path that fits is written untouched.  Else, in order: the home folder as
 * ~, the file name with the nearest folders and as much of the start as is
 * left, the file name alone, the file name cut in its middle.
 * Return: the cells used and whether anything was left out.
 */
WpeFit wpe_fit_path(char *out, size_t n, const char *path, int cells,
                    int keep_tail);

/**
 * wpe_fit_tail_apart - How many trailing segments of @path reach the first
 * one that differs from @other: 1 when the leaves differ, 2 when the leaf is
 * the same and the folder above differs, and so on; 0 when the two are the
 * same path.  Two windows of files with one name use it to show the folder
 * that tells them apart.
 */
int wpe_fit_tail_apart(const char *path, const char *other);

/**
 * wpe_fit_pack_by_rank - Choose which of several words a row has room for, whole or not at all.
 * @cells: each word's width; @rank: each word's rank, 0 the last to go; @n: how many words; @room: the cells
 * the row has; @gap: the blanks between two words; @shown: receives 1 for a word that stays, 0 for one that goes.
 * Return: how many words stay.
 *
 * The words of a row of keys (the File Manager's, the bottom bar's) stay in the order they have; a word that
 * does not fit goes as a whole, never cut, and the lowest ranks go first.  Equal ranks go from the right.
 */
int wpe_fit_pack_by_rank(const int *cells, const int *rank, int n, int room, int gap, int *shown);

/**
 * wpe_fit_start - Fit words or a name that is not a path: whole, else its
 * start and the mark.
 */
WpeFit wpe_fit_start(char *out, size_t n, const char *text, int cells);

/**
 * wpe_fit_end - Fit a text whose end matters: whole, else the mark and its
 * end.
 */
WpeFit wpe_fit_end(char *out, size_t n, const char *text, int cells);

/**
 * wpe_fit_line - Fit a line made of @count parts joined with nothing between
 * them.  The parts marked WPE_FIT_KEEP survive whole; the part that gives way
 * gets what they leave.  Used for a sentence that holds a path and a reason:
 * the reader keeps the reason.
 */
WpeFit wpe_fit_line(char *out, size_t n, int cells,
                    const WpeFitPart *parts, int count);

/**
 * wpe_fit_around - Fit a finished sentence that holds @path: the path gives
 * way, the words around it are kept.  A sentence that does not hold @path is
 * fitted by the start rule.
 */
WpeFit wpe_fit_around(char *out, size_t n, int cells,
                      const char *sentence, const char *path);

/**
 * wpe_fit_set_home - Tell the fit the user's home folder, once at start, so a
 * path below it that does not fit is written with ~.  NULL, "", "/" and a
 * path that is not absolute mean no home.
 */
void wpe_fit_set_home(const char *home);

#endif
