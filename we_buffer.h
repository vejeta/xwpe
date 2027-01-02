/* we_buffer.h -- the text a window shows has one owner.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Every change to the lines of a buffer goes through here, and the window's
   undo, dirty mark, block marks, breakpoint lines and syntax state move with
   the lines.  The characters inside a line stay with the char primitives of
   we_edit.c, which call the owner for every change of the line count and
   push their records through it. */

#ifndef WE_BUFFER_H
#define WE_BUFFER_H

#include "edit.h"

#define E_BUFFER_OK              0
#define E_BUFFER_NOMEM         (-1)  /* nothing changed: lines, marks, lists as they were */
#define E_BUFFER_RANGE         (-2)  /* y past the end, or a negative count: nothing changed */
#define E_BUFFER_NOTHING       (-3)  /* Undo or Redo with an empty list */
#define E_BUFFER_LOCKED        (-4)  /* the window is closed to the user's changes:
                                        nothing changed, the status row says so */
#define E_BUFFER_STOPPED       (-5)  /* the user stopped the work: nothing changed, both lists as they were */
#define E_BUFFER_SAVE_PER_LINE  10  /* what a line counts toward f->save */

/* The most edits (lines taken out plus lines put in) the diff of a
   whole-buffer swap looks for before it gives up and takes what is left as
   one changed hunk.  The search costs time in proportion to this bound times
   the number of lines, and memory in proportion to its square. */
#ifndef E_BUFFER_DIFF_MAX
#define E_BUFFER_DIFF_MAX     2000
#endif

/* b->history */
#define E_BUFFER_HISTORY_FULL    0   /* a file: undo, dirty mark, breakpoints */
#define E_BUFFER_NO_HISTORY      1   /* a view the editor writes: no record, no dirty
                                        count, no breakpoint rows; marks still kept */

/* The room of a row of a buffer W wide: W bytes of text, the line break,
   the terminating zero.  Every row the owner makes has it. */
#define E_BUFFER_ROW_BYTES(w)   ((w) + 2)
/* What a row of a file may hold is two numbers.  Max. Columns counts the
   cells it is drawn in, and only the wrap rule (e_buffer_wrap_cut) asks for
   it.  Its bytes are bounded too, so that marks without end cannot make a row
   without end: a column has the room of half an emoji with every mark that is
   drawn, so a row of family emoji is as wide as a row of letters, and only
   marks past those reach the bound.  A row's memory is its own text's
   (buffer_row_alloc), never sized by this bound. */
#define E_BUFFER_ROW_MOST_PER_CELL (E_CLUSTER_MAX_BYTES / E_CLUSTER_WIDE_COLS)
#define E_BUFFER_ROW_MOST_OVER     256
#define E_BUFFER_ROW_TEXT_MAX(b) (e_buffer_row_most((b)->mx.x))

static inline int e_buffer_row_most(int cols)
{
 if (cols > (INT_MAX / 2 - E_BUFFER_ROW_MOST_OVER) / E_BUFFER_ROW_MOST_PER_CELL)
  return(INT_MAX / 2);
 return(cols * E_BUFFER_ROW_MOST_PER_CELL + E_BUFFER_ROW_MOST_OVER);
}

/* What the wrap rule needs to know of the window a row belongs to. */
typedef struct {
 int cols;              /* Max. Columns: the cells a row may be drawn in */
 int tabn;              /* the columns a tab stop is apart */
 int bytes_are_cells;   /* a help page: its marks take no cell */
} WpeRowWidth;

/* The tab stops of a buffer that belongs to no editor. */
#define E_BUFFER_TABN_DEFAULT 8
/* "To the end of the row": a whole-text write passes it as its end column.
   A row ends where its text ends, whatever Max. Columns is now, so no row is
   too long to be written with its line break. */
#define E_BUFFER_ROW_END(b)     (INT_MAX)

/* what ends the head of a split line */
#define E_BUFFER_HEAD_OPEN       0   /* unterminated: the block code inserts the rest */
#define E_BUFFER_HEAD_WR         1   /* ends with the line break (Enter) */

/* b->replaying: the list a replay's inverses go to */
#define E_BUFFER_REPLAY_NONE     0
#define E_BUFFER_REPLAY_UNDO     1   /* inverses onto b->rd */
#define E_BUFFER_REPLAY_REDO     2   /* inverses onto b->ud */

/* Undo.type of a line record, and Undo.flags */
#define E_UNDO_LINES           'R'
#define E_UNDO_MORE              1   /* the record below this one belongs to the same step */
#define E_UNDO_EMPTIED           2   /* the canonical empty line is no changed row */
#define E_UNDO_STEP_BLOCK        4   /* blk_before and blk_after hold the step's block */
#define E_UNDO_REDO_VIEW         8   /* a Redo of this step ends with the cursor at redo_at and
                                        the block empty there (a paste in the selection mode) */
#define E_UNDO_CURSOR_VIEW      16   /* an Undo of this step ends with the cursor at undo_at and a
                                        Redo with it at redo_at; the block comes from the step */
#define E_UNDO_SUMMED           32   /* rows_now holds the sum of the rows the record left */
#define E_UNDO_JOINED          128   /* a paste's record that grew key by key: its sum is
                                        taken when the paste ends or a replay needs it */
#define E_UNDO_BLOCK_KEPT       64  /* a, e and blk_left hold the block before and after the
                                        change: a replay that finds the block as the change
                                        left it gives back the block as it found it */
#define E_UNDO_BLOCK_AS_STEP   256   /* with E_UNDO_STEP_BLOCK: a replay of the step marks the
                                        step's own block, not the text it brought back (a
                                        selection deleted or typed over) */
#define E_UNDO_EOL             512   /* a change of the line break style: a replay gives back
                                        eol_back, with the rows as they were in that style */
#define E_UNDO_CARET_LEFT     1024   /* caret_left holds the caret as the change left it: the
                                        inverse record ends its replay there */
#define E_UNDO_BLOCK_SIGN     2048   /* the block the record saw was only the mark of an earlier
                                        Undo: a replay that gives it back gives such a mark */
#define E_UNDO_BLOCK_LAST_LINE 4096  /* the block the step began with was the last line marked as
                                        a line: an Undo that gives it back gives the line */
#define E_UNDO_KEY_AT         8192   /* key_at holds the cursor as the key that made the step was
                                        pressed: an Undo puts it back there */
#define E_UNDO_REDO_CURSOR   16384   /* a Redo of this step ends with the cursor at redo_at, the
                                        block as the records give it (a key that moved the cursor
                                        behind its last change) */
#define E_UNDO_FILE_FORM     32768   /* with E_UNDO_EOL: a replay gives back bom_back and
                                        final_break_back too, for a change of the whole file */
#define E_UNDO_BLOCK_KINDS (E_UNDO_BLOCK_SIGN | E_UNDO_BLOCK_LAST_LINE)

/* No two flags of a record share a bit: a flag added on another branch with the same
   number is a build error, not a record that means two things. */
#define E_UNDO_FLAGS_ALL (E_UNDO_MORE | E_UNDO_EMPTIED | E_UNDO_STEP_BLOCK | E_UNDO_REDO_VIEW | \
                          E_UNDO_CURSOR_VIEW | E_UNDO_SUMMED | E_UNDO_BLOCK_KEPT | \
                          E_UNDO_JOINED | E_UNDO_BLOCK_AS_STEP | E_UNDO_EOL | E_UNDO_CARET_LEFT | \
                          E_UNDO_BLOCK_SIGN | E_UNDO_BLOCK_LAST_LINE | E_UNDO_KEY_AT | E_UNDO_REDO_CURSOR | \
                          E_UNDO_FILE_FORM)
#define E_UNDO_FLAGS_SUM (E_UNDO_MORE + E_UNDO_EMPTIED + E_UNDO_STEP_BLOCK + E_UNDO_REDO_VIEW + \
                          E_UNDO_CURSOR_VIEW + E_UNDO_SUMMED + E_UNDO_BLOCK_KEPT + \
                          E_UNDO_JOINED + E_UNDO_BLOCK_AS_STEP + E_UNDO_EOL + E_UNDO_CARET_LEFT + \
                          E_UNDO_BLOCK_SIGN + E_UNDO_BLOCK_LAST_LINE + E_UNDO_KEY_AT + E_UNDO_REDO_CURSOR + \
                          E_UNDO_FILE_FORM)
_Static_assert(E_UNDO_FLAGS_ALL == E_UNDO_FLAGS_SUM, "two Undo flags share a bit");

/* What e_buffer_change_end tells its caller. */
#define E_BUFFER_CHANGE_NONE     0   /* the bracket judged that the text did not change: no
                                        record, no step, and nothing to count */
#define E_BUFFER_CHANGE_KEPT     1   /* a record was kept, or the bracket was not the one
                                        that keeps it (nested, covered, a view) */

/* What wpe_buffer_say_undo says on the status row. */
#define E_BUFFER_SAY_UNDO_MOVED    1 /* Undo or Redo refused: the rows it names are not there */
#define E_BUFFER_SAY_UNDO_EMPTIED  2 /* a change could not keep its record: Undo was emptied */

/* how a splice counts for Ctrl-U */
typedef enum {
 E_BUFFER_STEP_NEW,      /* its own 'R' record (one Ctrl-U, or part of an open step) */
 E_BUFFER_STEP_COVERED,  /* no record: the caller's own record replays it */
 E_BUFFER_STEP_REPLAY    /* Undo/Redo: exactly one inverse on the list the replay names */
} WpeBufferStep;

void   e_buffer_init(BUFFER *b, struct CNT *cn, struct FNST *f, int mx_x, int history);
int    e_buffer_line_new(BUFFER *b, STRING *out);

int    e_buffer_splice(BUFFER *b, int y, int n_del, STRING *lines, int n_ins,
                       const int *brk, int nbrk, WpeBufferStep step);
int    e_buffer_splice_text(BUFFER *b, int y, int n_del, const unsigned char *text, int len,
                            int *brk_at, int nbrk, WpeBufferStep step);
int    e_buffer_insert_blank(BUFFER *b, int y, WpeBufferStep step);
int    e_buffer_insert_room(BUFFER *b, int y, int bytes, WpeBufferStep step);
/* the writes that make a row longer: the row has the room first */
int    e_buffer_row_reserve(BUFFER *b, int y, int bytes);
void   e_buffer_row_trim(BUFFER *b, int y);
int    e_buffer_row_bytes_insert(BUFFER *b, int y, int x, const unsigned char *s, int n);
int    e_buffer_row_bytes_put(BUFFER *b, int y, int at, const unsigned char *s, int n);
/* writes that make a row no longer, inside it only */
int    e_buffer_row_byte_over(BUFFER *b, int y, int x, int c);
int    e_buffer_row_bytes_drop(BUFFER *b, int y, int x, int n);
void   e_buffer_rows_free(BUFFER *b);
int    e_buffer_delete_lines(BUFFER *b, int y, int n, WpeBufferStep step);
int    e_buffer_swap_runs(BUFFER *b, int y, int n_first, int n_second, WpeBufferStep step);
void   e_buffer_markers_copied(BUFFER *b, int y, int n);
int    e_buffer_open_row(BUFFER *b, int y);
int    e_buffer_split_line(BUFFER *b, int y, int x, WpeBufferStep step, int head_term);
int    e_buffer_detach_lines(BUFFER *b, int y, int n, STRING *out, int *brk_out, int *nbrk);
int    e_buffer_replace_all(BUFFER *b, const char *text, WpeBufferStep step);
int    e_buffer_append_text(BUFFER *b, const char *text, int skip_blank);
int    e_buffer_replace_rows(BUFFER *b, STRING *lines, int n, WpeBufferStep step);
int    e_buffer_append_lines(BUFFER *b, STRING *lines, int n, int skip_blank);
int    e_buffer_append_rows(BUFFER *b, const char *text);
int    e_buffer_clear(BUFFER *b);
/* A row set with either of these keeps all @n bytes, even past the buffer's
   width: they are for views (the assistant's pane wraps a long row when it
   paints).  On a buffer that is not a view a row wider than the width is
   refused with E_BUFFER_RANGE and nothing changes. */
int    e_buffer_set_line(BUFFER *b, int y, const char *text, int n);
int    e_buffer_set_line_ended(BUFFER *b, int y, const char *text, int n, int term);
int    e_buffer_eol_set(BUFFER *b, int eol, int fold_cr);
int    e_buffer_file_form_set(BUFFER *b, int eol, int bom, int final_break);
char  *e_buffer_to_text(BUFFER *b);
WpeRowWidth e_buffer_row_width(const BUFFER *b);
STRING *e_buffer_lines_from_text(const char *text, WpeRowWidth w, int *n);
void   e_buffer_lines_free(STRING *lines, int n);
int    e_buffer_rows_push(STRING **lines, int *n, int *cap, WpeRowWidth w,
                          const unsigned char *str, int len, int term);
int    e_buffer_wrap_cut(const unsigned char *row, int len, WpeRowWidth w);
int    e_wrap_settle(BUFFER *b, int first, int last);
int    e_buffer_bytes_reserve(unsigned char **bytes, int *cap, int need);
int    e_buffer_line_copy(BUFFER *b, const STRING *src, STRING *out);
int    e_buffer_row_copy(BUFFER *b, int y, STRING *out);
int    e_buffer_rows_check(BUFFER *b);
/* One row's bytes, changed in place of a write to `bf[y].s`: the row's breakpoint and marks stay, and
   a view records nothing. */
int    e_buffer_row_set_byte(BUFFER *b, int y, int x, int c);
int    e_buffer_row_prepend(BUFFER *b, int y, const char *text, int n);
int    e_buffer_row_mark_continues(BUFFER *b, int y);
void   e_buffer_marks_inside(BUFFER *b);

/* ---- positions: the one owner of where the cursor and the marks stand ----

   A position is a row and a byte column.  It is a place when its row is in
   the text and its column is the first byte of a glyph (a whole UTF-8
   character, or one byte that is no character) or the end of the row, never
   between the bytes of one glyph.  Every write of the cursor, of a block
   mark, of the find mark, of the anchor a Shift key selects from, of a
   marker and of a record's position goes through the calls below, which end
   in the same rule, so no key, click or replay can leave the cursor inside an
   `é` for the next key to split. */

/* The positions of a window, for the calls below that take one by name. */
#define E_BUFFER_MARK_BEGIN   0   /* the block's begin */
#define E_BUFFER_MARK_END     1   /* the block's end */
#define E_BUFFER_MARK_FIND_A  2   /* the find mark's start */
#define E_BUFFER_MARK_FIND_E  3   /* the find mark's end */
#define E_BUFFER_MARK_ANCHOR  4   /* what a Shift key selects from */
#define E_BUFFER_POS_CURSOR   5   /* the cursor, where a call reads a place */
#define E_BUFFER_MARK_AUTO_INDENT 6 /* the end of the indent auto-indent put on a
                                       line that nothing has been typed on yet: the
                                       row's start is its begin (Options: Trim) */
#define E_BUFFER_MARKER_FIRST 10  /* marker n (Ctrl-K n) is E_BUFFER_MARKER_FIRST + n:
                                     it follows its text like the block's marks */

/* What the cursor and the block were before a block replay set the record's:
   put back when the replay is refused. */
typedef struct
{
 POINT cursor, mark_begin, mark_end;
} WpeReplayView;

/* The cursor and the find hit of a window, kept to put back when a change
   to the text that was to be made whole is refused. */
typedef struct
{
 POINT cursor, fa, fe;
} WpeFindView;

void   e_buffer_find_view_keep(BUFFER *b, WpeFindView *v);
void   e_buffer_find_view_back(BUFFER *b, const WpeFindView *v);
int    e_buffer_pos_fits(const BUFFER *b, const POINT *p);
int    e_buffer_cursor_fits(const BUFFER *b);
int    e_buffer_change_fits(const BUFFER *b, int y, int x, int n, const char *what);
int    e_buffer_first_misplaced(BUFFER *b);
void   e_buffer_pos_set(BUFFER *b, POINT *p, int y, int x);
void   e_buffer_pos_set_col(BUFFER *b, POINT *p, int y, int col);
int    e_buffer_col_of(const BUFFER *b, int y, int x);
int    e_buffer_col_in_line(const BUFFER *b, int y, int off);
void   e_buffer_pos_from_offset(BUFFER *b, POINT *p, int y, int off);
void   e_buffer_pos_step(BUFFER *b, POINT *p, int dir);
int    e_buffer_line_of_row(const BUFFER *b, int row);   /* the file's line of a row */
int    e_buffer_row_of_line(const BUFFER *b, int line);  /* the first row of a file's line */
int   *e_buffer_line_table(const BUFFER *b, int *nrows);  /* the line of every row, one walk */

/* A place of the text that does not depend on where its line wraps: the line
   of the file, counted from 0, and the byte of that line, counted through
   every row the line stands on. */
typedef struct
{
 int line, byte;
} WpeLinePlace;

void   e_buffer_file_place(const BUFFER *b, const POINT *p, WpeLinePlace *lp);
void   e_buffer_row_place(const BUFFER *b, const WpeLinePlace *lp, POINT *p);
void   e_buffer_cursor_set(BUFFER *b, int y, int x);
void   e_buffer_cursor_set_col(BUFFER *b, int y, int col);
void   e_buffer_cursor_step(BUFFER *b, int dir);
void   e_buffer_cursor_from_offset(BUFFER *b, int y, int off);
void   e_buffer_mark_set(BUFFER *b, int which, int y, int x);
void   e_buffer_mark_unset(BUFFER *b, int which);
void   e_buffer_mark_copy(BUFFER *b, int which, const POINT *from);
void   e_buffer_block_set(BUFFER *b, const POINT *begin, const POINT *end);
/* The same three, with the place read from another of the window's own
   positions by name (E_BUFFER_MARK_* or E_BUFFER_POS_CURSOR), so no caller
   hands out the address of a position. */
void   e_buffer_block_all(BUFFER *b);
void   e_buffer_block_line(BUFFER *b);
void   e_buffer_mark_from(BUFFER *b, int which, int from);
void   e_buffer_cursor_from(BUFFER *b, int from);
void   e_buffer_block_between(BUFFER *b, int from_a, int from_b);
void   e_buffer_block_open(BUFFER *b);
int    e_buffer_block_sign_end(BUFFER *b);
void   e_buffer_mark_carry(BUFFER *b, int which, int y, int x);
void   e_buffer_block_ends_to_cursor(BUFFER *b, const POINT *from);
void   e_buffer_block_carry(BUFFER *b, const POINT *begin, const POINT *end);
int    e_buffer_block_is_last_line(BUFFER *b);
int    e_buffer_row_below_last(BUFFER *b);
void   e_buffer_row_below_last_drop(BUFFER *b);
int    e_buffer_block_is_open(BUFFER *b);
int    e_buffer_step_pieces(const BUFFER *b);
void   e_buffer_redo_view_keep(BUFFER *b, int n);
void   e_buffer_cursor_view_keep(BUFFER *b, int n, const POINT *before, const POINT *after);
void   e_buffer_cursor_view_grow(BUFFER *b);
void   e_buffer_selection_block_keep(BUFFER *b, int n);
void   e_buffer_deleted_mark(BUFFER *b, int n, const POINT *begin, const POINT *end);
int    e_buffer_line_place(const BUFFER *b, const POINT *p, int *off);
void   e_buffer_line_point(BUFFER *b, int row, int off, POINT *p);

/* Do the markers on the text a command takes out go with it, or stand where it was? */
#define E_BUFFER_MARKERS_CLOSE_UP 0
#define E_BUFFER_MARKERS_TRAVEL   1

/* The places of a command's change, taken before it is made: bytes counted
   from the first row of the paragraph the change begins in. */
typedef struct {
 int top;              /* that row, or -1 when there is nothing to carry */
 int end;              /* the last row of the paragraph the change ends in */
 int lines;            /* how many rows the text had */
 int bytes;            /* the bytes of rows top to end */
 int from, to;         /* the text that goes, from == to when none does */
 int at;               /* where text comes in; from when it takes that text's place */
 int fills;            /* text comes in */
 int travel;           /* E_BUFFER_MARKERS_* */
 int pushed;           /* the records the open step held */
 int off[E_MARKERS];   /* the byte each marker stands on, or INT_MIN for one outside the rows */
} WpeMarkerCarry;
void   e_buffer_markers_carry_begin(BUFFER *b, const POINT *from, const POINT *to, const POINT *at,
                                    int travel, WpeMarkerCarry *c);
void   e_buffer_markers_carry_end(BUFFER *b, const WpeMarkerCarry *c);
int    e_buffer_row_has_breakpoint(const BUFFER *b, int y);
void   e_buffer_breakpoint_hand_down(BUFFER *b, int y);
void   e_buffer_find_set(BUFFER *b, int y, int xa, int y_end, int xe);
int    e_buffer_find_covers(const SCHIRM *s, int y, int x);
int    e_buffer_find_mark_erase_due(BUFFER *b);
void   e_buffer_find_mark_erased(BUFFER *b);
void   e_buffer_find_mark_shown(BUFFER *b);
void   e_buffer_find_mark_restore(BUFFER *b, int row);
void   e_buffer_marker_set(BUFFER *b, int n);
void   e_buffer_marker_goto(BUFFER *b, int n);
void   e_buffer_marker_unset(BUFFER *b, int n);
void   e_buffer_markers_settle(BUFFER *b);
unsigned e_buffer_markers_between(BUFFER *b, int y0, int x0, int y1, int x1);
unsigned e_buffer_markers_at(BUFFER *b, int y, int x);
void   e_buffer_markers_put_at(BUFFER *b, unsigned which, int y, int x);
void   e_buffer_record_at(Undo *rec, int y, int x);
void   e_buffer_view_keep(BUFFER *b, WpeReplayView *v);
void   e_buffer_view_back(BUFFER *b, const WpeReplayView *v);
void   e_buffer_block_lend(BUFFER *b, const BUFFER *from);
/* Marks and anchor after @n bytes were taken out of, or put into, row @y at
   column @x, or the row was cut at column @c; the bytes are already changed.
   Each ends by putting every position on the rows touched back on a glyph. */
void   e_buffer_text_removed(BUFFER *b, int y, int x, int n);
void   e_buffer_text_inserted(BUFFER *b, int y, int x, int n);
void   e_buffer_row_cut(BUFFER *b, int y, int c);
void   e_buffer_row_head_joined(BUFFER *b, int y, int at, int n);
int    e_buffer_row_became_continuation(BUFFER *b, int y);
#ifdef DEBUGGER
int   *e_buffer_margin_resize(SCHIRM *s, int ints);
#endif
void   e_buffer_row_positions_snap(BUFFER *b, int y);
/* Who else keeps the place of a row: told after each splice of any text that @n_del rows went at @y and @n_ins came. */
typedef void (*WpeRowsMoved)(const BUFFER *b, int y, int n_del, int n_ins);
void   e_buffer_rows_moved_tell(WpeRowsMoved told);

/* ---- a view's own lines at another width ----

   Where the rows of a view went when its lines were wrapped again: the
   @n_old rows from @y are @n_new now, and the row that was @y + i begins on
   row to[i].  Whoever keeps the number of a row asks e_buffer_row_followed. */
typedef struct WPE_ROW_MAP {
 const BUFFER *b;
 int y, n_old, n_new;
 int *to;
} WpeRowMap;

/* The row that holds what stood at the start of row @row; a number that names
   no row (-1) stays, and one under the last row stays under it. */
static inline int e_buffer_row_followed(const WpeRowMap *m, int row)
{
 if (row < m->y)
  return(row);
 if (row >= m->y + m->n_old)
  return(row + m->n_new - m->n_old);
 return(m->to[row - m->y]);
}

void   e_buffer_view_reflows(BUFFER *b, int from);
int    e_buffer_view_rewrap(BUFFER *b, int cols, WpeRowMap *map);

/* ---- a change made of several splices, whole or not at all ----

   A block move takes lines out of one place and puts them, and the parts of
   two lines, somewhere else, maybe in another buffer.  Every splice of it is
   prepared first (all the memory it needs is taken, nothing moves); only
   when all of them could be prepared do they commit, and a commit cannot
   fail.  So a move refused for want of memory leaves both buffers, their
   marks, breakpoints and undo exactly as they were.  The coordinates of an
   item are those its splice meets when it commits, after the items before
   it. */

/* What one splice needs from memory, taken before anything moves. */
typedef struct {
 STRING canon;        /* the canonical empty line of a buffer emptied */
 int need_canon;
 Undo *rec;           /* the line record, when this splice records */
 int *removed;        /* rows of removed lines, absolute, before */
 int *added;          /* rows set from brk[], absolute, after */
 int nremoved, nadded;
 int keeps;           /* only the first @keep rows of the span stay changed in place */
 int keep;
 unsigned char *goes; /* an item of a transaction: one flag for each row it changes in place,
                         set when that row stops being a line (decided when it is prepared) */
 int in_place;        /* every row stays the row it was, with a byte more or less at its end (a
                         change of the line break style): a marker stays on its own row */
 int rewrap;          /* the same bytes on other rows (e_wrap_settle): a marker stays on its byte */
 int mapped;          /* ... and the caller says where each row went: nobody is told of a splice */
} BufferSpliceMem;

#define E_BUFFER_TXN_SPLICES  12   /* splices held in the transaction itself; more
                                      (one per hunk of a format's Undo) take memory */
#define E_BUFFER_TXN_BUFFERS   2   /* the buffer a block leaves and the one it reaches */

/* WpeBufferTxnSplice.kind: how a splice of a transaction commits. */
#define E_BUFFER_ITEM_SPLICE   0   /* lines the caller built (or a move's halves) */
#define E_BUFFER_ITEM_REPLAY   1   /* the lines of a line record, put back by Undo or Redo */
#define E_BUFFER_ITEM_REWRITE  2   /* the lines a shell holds after a replay ran on it */

/* What the items of one buffer, from the first to some item, tell the view
   about a row without a walk: the lowest row any of them starts at, the
   row from which a row of the view is only moved by their net growth, that
   growth, and whether one of them is half of a move. */
typedef struct {
 int items;
 int min_y;
 int clear_from;
 int growth;
 int moves;
} WpeBufferTxnSpan;

/* One splice of a transaction, prepared and waiting to commit. */
typedef struct {
 BUFFER *b;
 int y, n_del, n_ins;
 STRING *lines;       /* what it puts in: the transaction's until commit */
 WpeBufferStep step;
 Undo *pocket;        /* where its removed rows go under a char record's cover */
 int detach;          /* a move's first half: the lines go to out[], not freed */
 STRING *out;         /* a detach: the lines taken out */
 int *brk_out;        /* ... and their breakpoint rows, relative to y */
 int nbrk_out;
 int landed_from;     /* a move's second half: the detach it lands, else -1 */
 int kind;            /* E_BUFFER_ITEM_* */
 int no_changed;      /* no row of the span is a changed row that keeps its breakpoint */
 const int *brk;      /* rows the new lines carry, relative to y: a replay's are its
                         record's, a rewrite's its own copy */
 int nbrk;
 Undo *rec;           /* a replay: the record whose lines come back */
 int lines_kept;      /* the lines are the record's: an abort leaves them to it */
 BUFFER *shell;       /* a rewrite: the shell whose lines it adopts */
 int g_top, g_bot;    /* ... the shell's guard rows above and below the span (0 or 1) */
 BufferSpliceMem m;
 int above_goes_on;   /* decided with it: the row above its span goes on the one above that,
                         so the first row it puts in goes on too */
 int below_goes;      /* decided once, when the item is prepared: the row below its span
                         stops being a line, so the view and the span it keeps take that
                         row in */
 WpeBufferTxnSpan before; /* what the items of its buffer before it tell the view */
 int prev;                /* the item of its buffer before it, or -1 */
 Undo *linked;            /* the record it left on the Undo list when it was committed, or NULL */
 int below_taken;         /* its commit took the breakpoint off the row below its span */} WpeBufferTxnSplice;

/* A buffer a transaction changes: its line count as the items so far leave
   it, and the breakpoint and pocket rows they may add. */
typedef struct {
 BUFFER *b;
 int lines;
 WpeBufferTxnSpan span;   /* of all its items so far */
 int last;                /* the newest of its items, or -1 */
 Undo *pocket;
 int brp_rows, pocket_rows;
} WpeBufferTxnBuffer;

/* A transaction lives on its caller's stack and is never copied: sp points
   into it until it grows past its inline slots. */
typedef struct {
 WpeBufferTxnSplice *sp;   /* sp_inline, or the heap once more were needed */
 int nsp, cap;
 WpeBufferTxnSplice sp_inline[E_BUFFER_TXN_SPLICES];
 WpeBufferTxnBuffer buf[E_BUFFER_TXN_BUFFERS];
 int nbuf;
 Undo *rec;           /* the record of the operation, reserved with the rest */
 int refused;         /* E_BUFFER_OK, or why an item was refused */
} WpeBufferTxn;

/* A run of bytes: one piece of a line a transaction builds. */
typedef struct {
 const unsigned char *s;
 int n;
} WpeBufferPart;

void   e_buffer_txn_begin(WpeBufferTxn *t);
int    e_buffer_txn_splice(WpeBufferTxn *t, BUFFER *b, int y, int n_del, STRING *lines,
                           int n_ins, WpeBufferStep step);
int    e_buffer_txn_splice_parts(WpeBufferTxn *t, BUFFER *b, int y, int n_del,
                                 const WpeBufferPart *parts, int nparts, WpeBufferStep step);
int    e_buffer_txn_move_lines(WpeBufferTxn *t, BUFFER *from, int y_from, int n,
                               BUFFER *to, int y_to);
int    e_buffer_txn_copy_lines_with_breakpoints(WpeBufferTxn *t, BUFFER *to, int y, BUFFER *src,
                                                int from, int n, WpeBufferStep step);
int    e_buffer_txn_delete_lines(WpeBufferTxn *t, BUFFER *b, int y, int n, WpeBufferStep step);
int    e_buffer_txn_repeat_lines(WpeBufferTxn *t, BUFFER *b, int y, int from, int n,
                                 WpeBufferStep step);
int    e_buffer_txn_copy_lines(WpeBufferTxn *t, BUFFER *to, int y, BUFFER *src, int from,
                               int n, WpeBufferStep step);
int    e_buffer_txn_replay_lines(WpeBufferTxn *t, BUFFER *b, Undo *rec);
int    e_buffer_txn_rewrite(WpeBufferTxn *t, BUFFER *b, int y, int n_del, BUFFER *shell,
                            int g_top, int g_bot, const int *brk, int nbrk);
int    e_buffer_txn_line(WpeBufferTxn *t, BUFFER *b, int y, const STRING **line,
                         int *has_row);
Undo  *e_buffer_txn_record(WpeBufferTxn *t, int kind);
int    e_buffer_txn_commit(WpeBufferTxn *t);
void   e_buffer_txn_abort(WpeBufferTxn *t);
STRING *e_buffer_lines_from_parts(WpeRowWidth w,const WpeBufferPart *parts, int nparts, int *n);
STRING *e_buffer_lines_copy(BUFFER *src, int from, int n, BUFFER *dst, int *n_out);

/* ---- a shell: a private buffer the owner makes ----

   A block delete keeps its lines in one until Undo brings them back; a
   character Undo replays the primitive on one holding copies of the rows it
   may touch, so a replay refused for memory costs the user nothing.  A
   shell has a window and a screen of its own (for its breakpoint rows and
   marks) but no file name, so no debugger is ever told of it. */
BUFFER *e_buffer_shell_new(BUFFER *like, int width);
int    e_buffer_shell_fill(BUFFER *shell, WpeBufferTxn *t, BUFFER *b, int y0, int n);
int    e_buffer_is_shell(BUFFER *b);
void   e_buffer_shell_refused(BUFFER *b);

/* ---- an editing action of several pieces, whole or not at all ----

   Tab and Backspace with auto-indent, Enter, Ctrl-K I and U, Ctrl-O U, M
   and H and Change All change the text in several pieces, each a character
   primitive.  The action asks the owner for a shell over the rows it may
   touch, runs its own pieces on the shell, and commits: the shell's rows
   become the user's in one rewrite, with the pieces' Undo records, the
   cursor and the marks the pieces left.  A piece refused for want of memory
   refuses the whole action, and the user's text, marks, breakpoints and
   both Undo lists stay as they were; the status row says so once. */
typedef struct {
 WpeBufferTxn t;
 BUFFER *b;           /* the user's buffer */
 BUFFER *shell;       /* the rows the pieces run on, until the commit */
 int y0, n_del;       /* the span: rows [y0, y0 + n_del) of b */
 int g_top, g_bot;    /* the shell's guard rows above and below the span (0 or 1) */
 int fault;           /* what e_buffer_test_fault_enter returned */
 const char *what;    /* the action, in the user's words, for the status row */
} WpeBufferAction;

int    e_buffer_action_begin(WpeBufferAction *a, BUFFER *b, int y0, int y1, int point,
                             const char *what);
int    e_buffer_action_commit(WpeBufferAction *a);
void   e_buffer_action_abort(WpeBufferAction *a);

void   e_buffer_cover_begin(BUFFER *b, Undo *pocket);
void   e_buffer_cover_end(BUFFER *b);
/* The bracket of one text change by a character primitive: the rows the
   change can touch are kept as they stood, and its end keeps them as one
   rows record that Undo gives back exactly, wrap included.  @change: 'a'
   (typed), 'r' (deleted), 's' (replaced) or 'p' (overwrote). */
int    e_buffer_change_begin(BUFFER *b, int y, int x, int n_out, int n_in, int change);
int    e_buffer_change_end(BUFFER *b);
void   e_buffer_change_refuse(BUFFER *b);
void   e_buffer_change_cursor_after(BUFFER *b);
void   e_buffer_record_cursor_after(BUFFER *b, int y, int x);
int    e_buffer_covered(BUFFER *b);
int    e_buffer_covered_by_change_only(BUFFER *b);
void   e_buffer_key_begin(BUFFER *b);
void   e_buffer_key_end(BUFFER *b);
int    e_buffer_key_settle(BUFFER *b);   /* before e_buffer_key_end; 1: rows changed, draw them */
void   e_buffer_step_begin(BUFFER *b);
void   e_buffer_step_end(BUFFER *b);
void   e_buffer_step_keeps_same_text(BUFFER *b);
/* What the owner hands out when a step closes, to join a later change to it. */
typedef struct WpeStepToken {
 int      usable;              /* the step added at least one record */
 unsigned serial;              /* the buffer's text identity at that moment */
 POINT    blk[WPE_BLOCK_ENDS]; /* the block as it was before the step */
} WpeStepToken;
void   e_buffer_step_token(BUFFER *b, WpeStepToken *t);   /* right after e_buffer_step_end */
int    e_buffer_step_resume(BUFFER *b, const WpeStepToken *t);
void   e_buffer_paste_join(BUFFER *b, int on);   /* a paste streams in: its keys' records grow one */
void   e_buffer_paste_stretch(BUFFER *b);        /* one change held the letters of several of its keys */
/* What e_buffer_step_later_begin tells its caller. */
#define E_BUFFER_STEP_REFUSED  0  /* the text changed since the token: no step is open */
#define E_BUFFER_STEP_JOINED   1  /* the step is open again: one Ctrl-U takes back both */
#define E_BUFFER_STEP_OWN      2  /* the step changed nothing: a step of its own is open */
int    e_buffer_step_later_begin(BUFFER *b, const WpeStepToken *t);
int    e_buffer_depth_check(BUFFER *b);

Undo  *e_buffer_record_new(int kind);
int    e_buffer_record_text(Undo *rec, const unsigned char *src, int n);
Undo  *e_buffer_record_push(BUFFER *b, Undo *rec);
void   e_buffer_record_free(Undo *rec);
void   e_buffer_shell_free(BUFFER *shell);
int    e_buffer_undo(BUFFER *b, SCHIRM *s);
int    e_buffer_redo(BUFFER *b, SCHIRM *s);
/* Make the character change record @rec describes, whole or not at all
   (E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE, nothing changed). */
int    e_buffer_apply_chars(BUFFER *b, SCHIRM *s, const Undo *rec);
void   e_buffer_history_drop(BUFFER *b);
void   e_buffer_mark_view(BUFFER *b);
/* Is @b closed to the changes the user's commands make (a file opened
   read-only, the clipboard while its viewer is in front)?  Says so on the
   status row.  Every character primitive and every recorded splice asks. */
int    e_buffer_change_refused(BUFFER *b);

/* The editor's side: a link seam, defined in we_edit.c and we_debug.c and
   stubbed by the C test.  A link seam cannot be unset, and the first file is
   read before the first window exists. */
void   wpe_buffer_syntax_changed(BUFFER *b, int y);
void   wpe_buffer_lines_moved(BUFFER *b, int y, int n_del, int n_ins,
                              int line_delta, const int *rows_removed, int n_removed,
                              const int *rows_added, int n_added);
void   wpe_buffer_say_nomem(BUFFER *b, const char *what);
void   wpe_buffer_say_shape(BUFFER *b, const char *what);
void   wpe_buffer_say_partial(BUFFER *b);
void   wpe_buffer_say_undo(BUFFER *b, int why);
void   wpe_buffer_say_read_only(BUFFER *b);
/* A long work asks the user's stop (we_cancel.c): 1 means give up.  The last
   ask, wpe_buffer_work_finish, comes just before the change is made. */
int    wpe_buffer_work_stop(void);
int    wpe_buffer_work_finish(void);
int    wpe_buffer_replay_kind(BUFFER *b, SCHIRM *s, Undo *rec);
/* Run the character primitive that replays @rec ('a' 'r' 's' 'p') on a
   shell whose row 0 is row @y0 of the buffer the record belongs to; a
   refusal inside counts on the shell (e_buffer_shell_refused). */
void   wpe_buffer_replay_on_shell(BUFFER *shell, SCHIRM *s, const Undo *rec, int y0);
void   wpe_buffer_trace(const char *fmt, ...);

int    e_str_len(const unsigned char *s);
void   e_buffer_test_fail_allocs(int n);
/* Tests only: how many items the transaction's view walked (an Undo of many
   rows must cost a step or two a row), and whether it walks every item as
   it did before the span shortcut, to compare the two. */
long   e_buffer_test_view_walked(int reset);
void   e_buffer_test_view_exact(int on);
/* Tests only: how many records the bound on Ctrl-U walked (the pieces of
   the action a user is in must cost it nothing). */
long   e_buffer_test_trim_walked(int reset);

/* Tests only: memory refused inside one action of the running editor.  A
   point is armed once at startup (the test seam owner, we_testseam.h,
   reads "<name>:<n>" from the environment); the first
   action that enters it has every owner allocation from its n-th on refused,
   until it leaves; then memory is back and the point never fires again. */
#define E_BUFFER_FAULT_NONE        0
#define E_BUFFER_FAULT_BLOCK_MOVE  1   /* "block-move": a block move or delete */
#define E_BUFFER_FAULT_UNDO        2   /* "undo": one Ctrl-U */
#define E_BUFFER_FAULT_REDO        3   /* "redo": one Ctrl-R */
#define E_BUFFER_FAULT_BLOCK_COPY  4   /* "block-copy": a block copy or paste */
#define E_BUFFER_FAULT_READ        5   /* "read": reading a file into a window */
#define E_BUFFER_FAULT_INDENT      6   /* "indent": Tab or Backspace with auto-indent */
#define E_BUFFER_FAULT_ENTER       7   /* "enter": Enter, with its auto-indent */
#define E_BUFFER_FAULT_SHIFT       8   /* "shift": Ctrl-K I or Ctrl-K U */
#define E_BUFFER_FAULT_HELP_MARKS  9   /* "help-marks": Ctrl-O U, M or H */
#define E_BUFFER_FAULT_CHANGE_ALL 10   /* "change-all": Search > Replace */
#define E_BUFFER_FAULT_REPLACE    11   /* "replace": typing, Enter, Tab, Delete or Backspace over a selection */
#define E_BUFFER_FAULT_COMMENT    12   /* "comment": Ctrl-/ and the other comment commands */
#define E_BUFFER_FAULT_EOL        13   /* "line-breaks": File > Line Breaks */
#define E_BUFFER_FAULT_CLIPBOARD  14   /* "clipboard": Copy or Cut into the editor's clipboard */
#define E_BUFFER_FAULT_SETTLE     15   /* "settle": the rows a key fills at its end */
#define E_BUFFER_FAULT_BEAUTIFY   16   /* "beautify": Beautify, on either of its paths */
#define E_BUFFER_FAULT_FIRED       1 /* the token of the action that fired it */

void   e_buffer_test_fault_arm_from_owner(void);
void   e_buffer_test_fault_arm(int point, int n);
void   e_buffer_test_fault_arm_at(int point, int n, int k);
int    e_buffer_test_fault_enter(int point);
void   e_buffer_test_fault_leave(int token);

#endif
