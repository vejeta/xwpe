/* we_grid.h -- the screen grid: its size and the memory behind it, one owner.

   The editor draws into a grid of MAXSCOL x MAXSLNS cells and keeps four
   planes for it: what it drew, what the display last showed, and the same
   two for the window-frame lines.  The size and the planes are one object.
   They change together, in one step, inside we_grid.c: the new planes are
   made first, and only when all of them exist are the size and the pointers
   swapped.  A refused allocation leaves the old grid exactly as it was.

   The six names the rest of the editor reads (MAXSCOL, MAXSLNS, schirm,
   altschirm, extbyte, altextbyte) are read-only views of that object: an
   assignment to one of them anywhere else does not compile.

   This file and we_grid.c know no display and no editor structure, so a unit
   test links them alone. */

#ifndef WE_GRID_H
#define WE_GRID_H

#include <stddef.h>

#include "we_utf8.h"

/* One screen cell: one visual column on screen. */
typedef struct {
 int ch;    /* character (wchar_t or special char code) */
 int attr;  /* color/attribute byte (xwpe format) */
 int flags; /* CELL_WIDE, CELL_WIDE_SPACER */
} SCREENCELL;

#define CELL_WIDE        0x01  /* first cell of a wide character (wcwidth=2) */
#define CELL_WIDE_SPACER 0x02  /* second cell, continuation of wide char */

/* The smallest grid the editor works on (what the terminal and Wayland always
   had), the largest one it keeps (every index is an int: see we_grid.c), and
   the grid it starts on when it knows nothing better. */
#define WPE_GRID_MIN_COLS   30
#define WPE_GRID_MIN_ROWS   6
#define WPE_GRID_MAX_COLS   4096
#define WPE_GRID_MAX_ROWS   4096
#define WPE_GRID_START_COLS 80
#define WPE_GRID_START_ROWS 24

/* The grid in use.  Only we_grid.c writes it. */
typedef struct {
 int cols, rows;            /* the grid in use */
 SCREENCELL *cells;         /* what the editor drew            (schirm)     */
 SCREENCELL *shown;         /* what the display last showed    (altschirm)  */
 char *frames;              /* frame lines per cell            (extbyte)    */
 char *frames_shown;        /* frame lines last shown          (altextbyte) */
} WpeGrid;

extern const WpeGrid *const wpe_grid_now;

/* What the screen's owner counts to see a paint that reaches the screen
   from outside the box that owns it (we_paint.c).  The cell macros of
   unixmakr.h add one to wpe_paint_cells for each cell they write; the
   terminal write macros add one to wpe_paint_writes.  The counters live with
   the grid, so every program that has the cell macros has them. */
extern unsigned long wpe_paint_cells;
extern unsigned long wpe_paint_writes;

/* "+ 0" makes each name a value: MAXSCOL = n, MAXSCOL++, &MAXSCOL and
   schirm = p do not compile.  schirm[i].ch = c and &schirm[i] still do. */
#define MAXSCOL    (wpe_grid_now->cols + 0)
#define MAXSLNS    (wpe_grid_now->rows + 0)
#define schirm     (wpe_grid_now->cells + 0)
#define altschirm  (wpe_grid_now->shown + 0)
#define extbyte    (wpe_grid_now->frames + 0)
#define altextbyte (wpe_grid_now->frames_shown + 0)

/* What a take of a size did. */
typedef enum {
 WPE_GRID_SAME,     /* the grid already had this size and its planes */
 WPE_GRID_CHANGED,  /* the grid has the size (or the part of it that fits) */
 WPE_GRID_KEPT      /* no memory: the grid in use is what it was */
} WpeGridTake;

/* A fact the user should be told once. */
typedef enum {
 WPE_GRID_NOTICE_NONE,
 WPE_GRID_NOTICE_CLAMPED,   /* a size above the ceiling or the display's */
 WPE_GRID_NOTICE_REFUSED    /* the memory for a size was refused */
} WpeGridNoticeKind;

typedef struct {
 WpeGridNoticeKind kind;
 int asked_cols, asked_rows;   /* what was asked for */
 int used_cols, used_rows;     /* what the grid in use is */
} WpeGridNotice;

/* The memory the owner uses: replaceable by a unit test, and by the editor's
   fault seam.  begin_take, when set, is called at the start of every take
   that is going to allocate. */
typedef struct {
 void *(*alloc)(size_t bytes);
 void (*release)(void *block);
 void (*begin_take)(void);
} WpeGridAlloc;

void        wpe_grid_fit(int *cols, int *rows);
WpeGridTake wpe_grid_take(int cols, int rows);
int         wpe_grid_is_cut(void);
size_t      wpe_grid_cells(void);
int         wpe_grid_ready(void);
void        wpe_grid_wipe(void);
void        wpe_grid_forget_shown(void);
void        wpe_grid_forget_shown_frames(void);
SCREENCELL *wpe_grid_save_rect(int xa, int ya, int xe, int ye);
void        wpe_grid_restore_rect(const SCREENCELL *saved,
                                  int xa, int ya, int xe, int ye);
void        wpe_grid_note_clamp(int asked_cols, int asked_rows,
                                int used_cols, int used_rows);
WpeGridNoticeKind wpe_grid_take_notice(WpeGridNotice *notice);
void        wpe_grid_use_alloc(const WpeGridAlloc *ops);

/* What SCREENCELL.ch holds.  A character with no marks is its code point, so
   text without marks never touches the store.  A character with marks (a
   letter and its accent, an accent alone) is a handle at or past
   WPE_CELL_CLUSTER_FIRST, the first number past Unicode, into a store that
   only grows: the same cluster is always the same handle, and a handle never
   changes meaning, so a saved rectangle or window picture that holds one
   keeps it.  A cell is copied, saved, restored and compared as an int, as
   before.  Whoever draws or dumps a cell reads it with wpe_cell_scalars,
   never as a code point. */
#define WPE_CELL_CLUSTER_FIRST 0x110000
#define WPE_CLUSTER_STORE_MAX  65536

/* The most code points one cell holds: a base and its marks. */
#define WPE_CELL_SCALARS_MAX   (1 + E_CLUSTER_MAX_MARKS)

/* The cells one cluster fills: a wide one and the blank that carries its
   second half. */
#define WPE_CLUSTER_CELLS_MAX  E_CLUSTER_WIDE_COLS

/* The bytes of a cell's text: its code points, each at most
   E_UTF8_MAX_BYTES, and one to spare. */
#define WPE_CELL_UTF8_MAX      (WPE_CELL_SCALARS_MAX * E_UTF8_MAX_BYTES + 1)

int  wpe_cell_of_cluster(const EUtf8Cluster *c);
int  wpe_cell_scalars(int ch, int out[WPE_CELL_SCALARS_MAX]);
int  wpe_cell_utf8(int ch, unsigned char out[WPE_CELL_UTF8_MAX]);
int  wpe_cell_store_refused(void);
int  wpe_cell_store_take_refusal(void);
void wpe_cluster_of_scalar(EUtf8Cluster *c, int cp, int cols);

/**
 * wpe_chrome_ascii - ASCII stand-in for a title-bar symbol, for a terminal or
 * a font that cannot show it.
 *
 * What the user gets: the buttons stay visible and read as their action: 'x'
 * close, '^' zoom, 'v' restore.
 * Return: the stand-in, 0 when cp is no such symbol.
 */
static inline int wpe_chrome_ascii(int cp)
{
 switch (cp)
 {
  case 0x2715:           return 'x';   /* close box (multiplication X) */
  case 0x25A1:                         /* white square (console zoom) */
  case 0x25FB:           return '^';   /* white medium square (X11 zoom) */
  case 0x25A3:           return 'v';   /* square with inner square (restore) */
  case 0x1F512:          return '#';   /* lock (read-only file title bar) */
  case 0x2699:           return '%';   /* gear (tool/output pane title bar) */
  default:               return 0;
 }
}

/* Place a decoded character, and the marks drawn with it, into the cells;
   handles the wide-character (CELL_WIDE + spacer) invariant.  Returns the
   extra column advance.  Shared by the editor (we_wind.c), the project view
   (we_progn.c), the palette, the terminal pane and e_pr_text. */
int e_put_cluster_cell(int sx, int sy, const EUtf8Cluster *c, int frb,
                       int has_room);

/* Put @cells blank cells from (@sx, @sy) on, at most up to the screen column
   @last: a tab's blanks and the cells a character cut by the window's left
   edge still has.  Returns the cells painted. */
int e_put_blank_cells(int sx, int sy, int cells, int last, int frb);

/* Draw one unit of a text (wpe_shown_cluster) at (@x, @y) in @attr: a letter
   with its marks in one cell, a wide one in two, an escape in the cells it is
   written in.  Return the cells it took.  Every writer of a caption, a field
   or a name draws its units here, so a text takes the cells wpe_fit_cells
   counts for it. */
int e_pr_shown_unit(int x, int y, const WpeShownUnit *u, int attr);

/* Draw one unit as e_pr_shown_unit does, in at most @room cells: a unit that
   does not fit whole is blanks up to the edge.  Every writer with a right
   edge (a field, a list row) draws through it.  Return the cells taken. */
int e_pr_shown_unit_in(int x, int y, const WpeShownUnit *u, int attr, int room);

/* The cells a text is drawn in, for a picture of it: the name a drag carries,
   a rectangle saved for a repaint.  Return the cells written, at most @room. */
int wpe_cells_of_text(SCREENCELL *cells, int room, const char *text, int attr);

/* Draw @text at (@x, @y): a letter with its marks in one cell, a wide one in
   two, a blank before and after as e_pr_str does.  @pad_to > 0 fills with
   blanks up to that many cells.  @hot >= 0 draws that character (counted in
   characters, not bytes) in @col_hot: a caption's hot key.  Return: the cells
   the text took. */
int e_pr_text(int x, int y, const char *text, int col, int pad_to,
              int hot, int col_hot);

#endif
