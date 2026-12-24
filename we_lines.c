/* we_lines.c                                             */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* The commands that work on whole lines: comment them, move them, copy them,
   take one step of indent off them.  The Modern key style binds them to keys
   (Ctrl-/, Alt-Up and Alt-Down, the Ctrl-K chords) and the command palette
   names every one of them, so a user whose terminal keeps a key still has
   the command.

   Each command is one change to the text: one Ctrl-U takes it back, and the
   lines that move take their breakpoints with them.  The lines a command
   works on are the lines the block touches when a block is marked (the
   selection, in the Modern style), else the cursor's line; a line that wraps
   over several rows is one line. */

#include <stdlib.h>
#include <string.h>

#include "messages.h"
#include "edit.h"
#include "progr.h"
#include "we_rowread.h"
#include "we_buffer.h"
#include "we_closed.h"
#include "WeProg.h"

/* What the status row says where a line command has nothing to do. */
#define E_LINES_SAY_FIRST "Already on the first line: the text is unchanged"
#define E_LINES_SAY_LAST "Already on the last line: the text is unchanged"
#define E_LINES_SAY_NO_MARK "No comment mark is known for this kind of file: the text is unchanged"
#define E_LINES_SAY_CLOSES "A line holds the comment end: the text is unchanged"
#define E_LINES_SAY_NO_COMMENT "No comment mark on these lines: the text is unchanged"

/* The blank that sets an inserted comment mark apart from the text. */
#define E_COMMENT_GAP_BYTE ' '
/* The longest comment mark the commands handle, and the room for a mark with
   its blank.  A syntax_def with a longer one has no comment command. */
#define E_COMMENT_MARK_LEN 16
#define E_COMMENT_MARK_MAX (E_COMMENT_MARK_LEN + 2)

/* ---- the lines a command works on ---- */

/**
 * e_lines_first_row - The first row of the line row @y belongs to.
 * @b: the buffer; @y: a row.
 *
 * A line wider than Max. Columns goes on over the rows below its first; a
 * command that works on lines never starts in the middle of one.
 */
static int e_lines_first_row(BUFFER *b, int y)
{
 return(wpe_line_first_row(b, y));
}

/**
 * e_lines_last_row - The last row of the line row @y belongs to.
 * @b: the buffer; @y: a row.
 */
static int e_lines_last_row(BUFFER *b, int y)
{
 return(wpe_line_last_row(b, y));
}

/**
 * e_lines_block_marked - Does the window mark a block that holds a character?
 * @s: the window's screen.
 */
static int e_lines_block_marked(const SCHIRM *s)
{
 if (s->mark_end.y < s->mark_begin.y)
  return(0);
 return(s->mark_end.y > s->mark_begin.y || s->mark_end.x > s->mark_begin.x);
}

/**
 * e_lines_rows - The rows of the lines a line command works on.
 * @f: the text window; @first, @last: out.
 *
 * With a block marked, every line the block touches (a block that ends at
 * the start of a line does not touch that line); without one, the cursor's
 * line.  So Alt-Down on a selection of three lines moves those three lines,
 * and on no selection moves the one the cursor is on.
 */
static void e_lines_rows(FENSTER *f, int *first, int *last)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int y0 = b->b.y, y1 = b->b.y;

 if (e_lines_block_marked(s))
 {
  y0 = s->mark_begin.y;
  y1 = s->mark_end.y;
  if (s->mark_end.x == 0 && y1 > y0)
   y1--;
 }
 if (y0 < 0)
  y0 = 0;
 if (y1 >= b->mxlines)
  y1 = b->mxlines - 1;
 *first = e_lines_first_row(b, y0);
 *last = e_lines_last_row(b, y1);
}

/**
 * e_lines_say - Tell the user why a line command did nothing.
 * @f: the window; @text: the sentence.
 */
static void e_lines_say(FENSTER *f, const char *text)
{
 e_status_say_until_key(f, text);
}

/* Where the block and the cursor stood before a command moved lines, so they
   can be put on the same lines after. */
typedef struct {
 int had_block;
 POINT begin, end;
 POINT cursor;
 POINT indent;          /* the end of an indent Return put in, nothing typed on it yet */
} ELinesPlace;

/**
 * e_lines_place_note - Remember where the cursor and the block are.
 * @f: the text window; @p: out.
 */
static void e_lines_place_note(FENSTER *f, ELinesPlace *p)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

 p->had_block = e_lines_block_marked(s);
 p->begin = s->mark_begin;
 p->end = s->mark_end;
 p->cursor = b->b;
 p->indent = s->ai;
}

/* Where the rows of the text went when a line command changed it: the run
   the command worked on went @run_rows rows, and the rows of a second range
   (the neighbour that traded places, or the lines under a copy) went
   @other_rows rows.  Every other row stayed. */
typedef struct {
 int first, last;
 int run_rows;
 int other_first, other_last;
 int other_rows;
} ELinesShift;

/**
 * e_lines_row_after - The row a row of the text stands on after a line
 * command.
 * @sh: what moved; @y: the row before.
 */
static int e_lines_row_after(const ELinesShift *sh, int y)
{
 if (y >= sh->first && y <= sh->last)
  return(y + sh->run_rows);
 if (y >= sh->other_first && y <= sh->other_last)
  return(y + sh->other_rows);
 return(y);
}

/**
 * e_lines_place_restore - Put the cursor and the block back where the lines
 * they were on went.
 * @f: the text window; @p: what e_lines_place_note saw; @sh: what moved.
 *
 * The block is the lines the command worked on, so it goes with them.  The
 * cursor goes with them only when it stands on them; a cursor on the line
 * that traded places moves the other way, and one elsewhere stays on its
 * line.  A cursor on an end of the block is that end: a Shift-Down selection
 * leaves it at the start of the line under the block, which is the neighbour
 * by rows but belongs to the block, so it moves with the block and the next
 * Shift-arrow keeps extending the selection instead of starting a new one.
 */
static void e_lines_place_restore(FENSTER *f, const ELinesPlace *p, const ELinesShift *sh)
{
 BUFFER *b = e_window_text(f);
 POINT begin = p->begin, end = p->end;
 int cursor_y = e_lines_row_after(sh, p->cursor.y);

 if (p->had_block)
 {
  if (p->cursor.y == p->begin.y && p->cursor.x == p->begin.x)
   cursor_y = p->cursor.y + sh->run_rows;
  else if (p->cursor.y == p->end.y && p->cursor.x == p->end.x)
   cursor_y = p->cursor.y + sh->run_rows;
  begin.y += sh->run_rows;
  end.y += sh->run_rows;
  e_buffer_block_set(b, &begin, &end);
 }
 e_buffer_cursor_set(b, cursor_y, p->cursor.x);
}

/**
 * e_lines_place_keep - Make Ctrl-U give the cursor back where it was before
 * the command and Ctrl-Y where the command left it, with the lines.
 * @b: the text after the command, its step still open; @at: the places before.
 */
static void e_lines_place_keep(BUFFER *b, const ELinesPlace *at)
{
 POINT after = b->b;

 e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &at->cursor, &after);
}

/**
 * e_lines_indent_follow - An indent Return put on a line goes with the line.
 * @b: the text after the lines traded places; @at: the places before; @sh:
 * what moved.
 *
 * What the user gets: Return, Alt-Down and then a cursor key leave no blanks
 * behind, as Return and a cursor key do (Options > Editor > Trim
 * Auto-indent): moving the line types nothing on it.
 */
static void e_lines_indent_follow(BUFFER *b, const ELinesPlace *at, const ELinesShift *sh)
{
 if (at->indent.y >= 0)
  e_buffer_mark_set(b, E_BUFFER_MARK_AUTO_INDENT, e_lines_row_after(sh, at->indent.y), at->indent.x);
}

/* ---- move and duplicate ---- */

/**
 * e_lines_swap_runs - Exchange two runs of whole lines, inside the step the
 * caller has open.
 * @b: the buffer; @y, @n_first, @n_second: as e_buffer_swap_runs.
 * Return: E_BUFFER_OK, or the owner's refusal (memory said on the status row).
 */
static int e_lines_swap_runs(BUFFER *b, int y, int n_first, int n_second)
{
 int r, fault;

 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BLOCK_MOVE);
 r = e_buffer_swap_runs(b, y, n_first, n_second, E_BUFFER_STEP_NEW);
 e_buffer_test_fault_leave(fault);
 if (r == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the line move");
 return(r);
}

/**
 * e_lines_swap - Let the lines trade places with their neighbour.
 * @f: the text window; @dir: -1 to go up, 1 to go down; @sh: out, where the
 * rows went.
 * Return: 1 when the lines moved, 0 when nothing did.
 */
static int e_lines_swap(FENSTER *f, int dir, ELinesShift *sh)
{
 BUFFER *b = e_window_text(f);
 int first, last, prev, next_last, r;

 e_lines_rows(f, &first, &last);
 sh->first = first;
 sh->last = last;
 if (dir < 0)
 {
  if (first == 0)
  {
   e_lines_say(f, E_LINES_SAY_FIRST);
   return(0);
  }
  prev = e_lines_first_row(b, first - 1);
  r = e_lines_swap_runs(b, prev, first - prev, last - first + 1);
  sh->run_rows = prev - first;
  sh->other_first = prev;
  sh->other_last = first - 1;
  sh->other_rows = last - first + 1;
  return(r == E_BUFFER_OK);
 }
 if (last >= b->mxlines - 1)
 {
  e_lines_say(f, E_LINES_SAY_LAST);
  return(0);
 }
 next_last = e_lines_last_row(b, last + 1);
 r = e_lines_swap_runs(b, first, last - first + 1, next_last - last);
 sh->run_rows = next_last - last;
 sh->other_first = last + 1;
 sh->other_last = next_last;
 sh->other_rows = -(last - first + 1);
 return(r == E_BUFFER_OK);
}

/**
 * e_line_move - Move the line, or the selected lines, one line up or down.
 * @f: the window the command came from; @dir: -1 up, 1 down; @action: the
 * command, for the words a window that cannot change says.
 *
 * What the user gets: the lines go past the line above (or below) them and
 * the cursor and the selection go with them; a breakpoint stays on its line.
 * One Ctrl-U puts the lines back.  At the first or last line the status row
 * says so.
 * Return: 0.
 */
static int e_line_move(FENSTER *f, int dir, int action)
{
 BUFFER *b;
 ELinesPlace at;
 ELinesShift sh;

 f = e_edit_window(f, wpe_action_name(action));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 e_lines_place_note(f, &at);
 e_buffer_step_begin(b);
 if (e_lines_swap(f, dir, &sh))
 {
  e_lines_place_restore(f, &at, &sh);
  e_lines_indent_follow(b, &at, &sh);
  e_lines_place_keep(b, &at);
  e_schirm(f, 1);
 }
 e_buffer_step_end(b);
 return(0);
}

/** e_line_move_up - Alt-Up: move the line, or the selected lines, up one line. */
int e_line_move_up(FENSTER *f)
{
 return(e_line_move(f, -1, WPE_ACT_MOVE_LINE_UP));
}

/** e_line_move_down - Alt-Down: move the line, or the selected lines, down one line. */
int e_line_move_down(FENSTER *f)
{
 return(e_line_move(f, 1, WPE_ACT_MOVE_LINE_DOWN));
}

/**
 * e_lines_copy_in - Put copies of the lines at row @at, inside the step the
 * caller has open.
 * @b: the buffer; @first, @n: the lines; @at: the row they go above.
 * Return: how many lines went in, -1 when none did (the status row says why
 * when memory ran out).
 */
static int e_lines_copy_in(BUFFER *b, int first, int n, int at)
{
 WpeBufferTxn t;
 int r, fault;

 if (e_buffer_change_refused(b))
  return(-1);
 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BLOCK_COPY);
 e_buffer_txn_begin(&t);
 e_buffer_txn_copy_lines(&t, b, at, b, first, n, E_BUFFER_STEP_NEW);
 r = e_buffer_txn_commit(&t);
 e_buffer_test_fault_leave(fault);
 if (r == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the line copy");
 return(r == E_BUFFER_OK ? n : -1);
}

/**
 * e_line_duplicate - Copy the line, or the selected lines, above or below
 * themselves.
 * @f: the window the command came from; @down: 1 to put the copy below, 0 above;
 * @action: the command, for the words a window that cannot change says.
 *
 * What the user gets: the copy stands next to the original, with no
 * breakpoint, and the cursor and the selection are on the copy when it is
 * below and stay in place (on the upper copy) when it is above.  One Ctrl-U
 * takes the copy away.
 * Return: 0.
 */
static int e_line_duplicate(FENSTER *f, int down, int action)
{
 BUFFER *b;
 ELinesPlace at;
 ELinesShift sh;
 int first, last, n, put;

 f = e_edit_window(f, wpe_action_name(action));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 e_lines_place_note(f, &at);
 e_lines_rows(f, &first, &last);
 n = last - first + 1;
 e_buffer_step_begin(b);
 put = e_lines_copy_in(b, first, n, down ? last + 1 : first);
 if (put >= 0)
 {
  sh.first = first;
  sh.last = last;
  sh.run_rows = down ? put : 0;
  sh.other_first = last + 1;
  sh.other_last = b->mxlines + put;
  sh.other_rows = put;
  e_lines_place_restore(f, &at, &sh);
  e_lines_place_keep(b, &at);
  e_schirm(f, 1);
 }
 e_buffer_step_end(b);
 return(0);
}

/** e_line_duplicate_down - Copy the line, or the selected lines, below themselves. */
int e_line_duplicate_down(FENSTER *f)
{
 return(e_line_duplicate(f, 1, WPE_ACT_DUPLICATE_LINE));
}

/** e_line_duplicate_up - Copy the line, or the selected lines, above themselves. */
int e_line_duplicate_up(FENSTER *f)
{
 return(e_line_duplicate(f, 0, WPE_ACT_DUPLICATE_LINE_UP));
}

/* ---- places of the text by line ---- */

/* A place of the text that rows the command adds do not move: the number of
   its line, and its byte offset from the first byte of that line, counted
   through every row the line runs over.  A place below the last row has the
   line numbers after the last line. */
typedef struct {
 int line, flat;
} ELinePoint;

/* Where the cursor and the block will stand once the command has been made. */
typedef struct {
 ELinePoint cursor, begin, end;
} ELineCarry;

/**
 * e_lines_point_note - Name the place (@p) of the text as a line and an
 * offset in it.
 * @b: the text; @p: a row and a byte column; @lp: out.
 */
static void e_lines_point_note(BUFFER *b, const POINT *p, ELinePoint *lp)
{
 int y, line = 0, flat = 0;

 for (y = 0; y < p->y && y < b->mxlines; y++)
 {
  if (wpe_row_ends_line(b, y))
  {
   line++;
   flat = 0;
  }
  else
   flat += wpe_row_len(b, y);
 }
 if (p->y > b->mxlines)
  line += p->y - b->mxlines;
 lp->line = line;
 lp->flat = (p->y >= b->mxlines) ? p->x : flat + p->x;
}

/**
 * e_lines_point_place - The row and byte column a line and an offset in it
 * stand at in the text as it is now.
 * @b: the text; @lp: the place; @p: out.
 *
 * An offset at the end of a row that goes on in the row below is that row's
 * first byte.
 */
static void e_lines_point_place(BUFFER *b, const ELinePoint *lp, POINT *p)
{
 int y = 0, line = 0, left = lp->flat, len;

 while (y < b->mxlines && line < lp->line)
 {
  if (wpe_row_ends_line(b, y))
   line++;
  y++;
 }
 if (y >= b->mxlines)
 {
  p->y = b->mxlines + (lp->line - line);
  p->x = lp->flat;
  return;
 }
 for (len = wpe_row_len(b, y); left >= len && !wpe_row_ends_line(b, y) && y < b->mxlines - 1;
      len = wpe_row_len(b, y))
 {
  left -= len;
  y++;
 }
 p->y = y;
 p->x = (left < len) ? left : len;
}

/**
 * e_lines_line_len - The bytes of the line that starts at row @y, on however
 * many rows it stands, its line break not counted; 0 for a row past the text.
 */
static int e_lines_line_len(BUFFER *b, int y)
{
 int last, n = 0;

 if (y >= b->mxlines)
  return(0);
 for (last = e_lines_last_row(b, y); y <= last; y++)
  n += wpe_row_len(b, y);
 return(n);
}

/* ---- unindent ---- */

/**
 * e_unindent_cursor_keep - Leave the cursor on the character it was on.
 * @b: the buffer; @at: the cursor before; @len: the length of its line before.
 *
 * What the user gets: after Shift-Tab the next typed character goes in front
 * of the same character as before, however many blanks the line lost and on
 * whichever of the line's rows the character stands now.
 */
static void e_unindent_cursor_keep(BUFFER *b, const ELinePoint *at, int len)
{
 ELinePoint start, now;
 POINT p;

 start.line = at->line;
 start.flat = 0;
 e_lines_point_place(b, &start, &p);
 now.line = at->line;
 now.flat = at->flat - (len - e_lines_line_len(b, e_lines_first_row(b, p.y)));
 if (now.flat < 0)
  now.flat = 0;
 e_lines_point_place(b, &now, &p);
 e_buffer_cursor_set(b, p.y, p.x);
}

/**
 * e_unindent_block_back - After the cursor's line was unindented through a
 * block of its own, give the user's block back, or leave none.
 * @b: the buffer, its cursor back on its character; @had_block: whether a
 * block was marked; @at: the cursor and the block before.
 *
 * What the user gets: a block marked on another line (Ctrl-K Y still deletes
 * it) survives Shift-Tab; a selection inside the line itself is let go, as
 * the line is what the key worked on.
 */
static void e_unindent_block_back(BUFFER *b, int had_block, const ELineCarry *at)
{
 POINT begin, end;

 if (!had_block || (at->begin.line <= at->cursor.line && at->end.line >= at->cursor.line))
 {
  e_buffer_block_between(b, E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
  return;
 }
 e_lines_point_place(b, &at->begin, &begin);
 e_lines_point_place(b, &at->end, &end);
 e_buffer_block_set(b, &begin, &end);
}

/**
 * e_unindent - Shift-Tab: take one step of indent off the selected lines, or
 * off the cursor's line when no line is selected.
 * @f: the window the key came from.
 *
 * The step is the one Block > Move to LefT takes (Tabstops / 2 columns), as
 * one change for Ctrl-U.  A selection over several lines stays on them; with
 * none, or one inside a line, the line is unindented and nothing is left
 * selected.
 * Return: 0.
 */
int e_unindent(FENSTER *f)
{
 BUFFER *b;
 SCHIRM *s;
 ELinesPlace at;
 ELineCarry by_line;
 int len, r;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_UNINDENT));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 s = e_window_screen(f);
 e_lines_place_note(f, &at);
 e_lines_point_note(b, &at.cursor, &by_line.cursor);
 e_lines_point_note(b, &at.begin, &by_line.begin);
 e_lines_point_note(b, &at.end, &by_line.end);
 len = e_lines_line_len(b, e_lines_first_row(b, b->b.y));
 if (at.had_block && by_line.begin.line != by_line.end.line)
 {
  e_buffer_step_begin(b);
  e_blck_to_left(f);
  e_unindent_cursor_keep(b, &by_line.cursor, len);
  e_lines_place_keep(b, &at);
  e_buffer_step_end(b);
  return(0);
 }
 if (len == 0)
  return(0);
 /* the block the shift works on is not the user's: the step begins and ends with theirs */
 e_buffer_step_begin(b);
 e_buffer_block_line(b);
 r = e_blck_shift_left(f);
 e_unindent_cursor_keep(b, &by_line.cursor, len);
 if (r == E_BUFFER_OK)
 {
  e_unindent_block_back(b, at.had_block, &by_line);
  e_lines_place_keep(b, &at);
 }
 else
 {
  /* refused: nothing changes, nor does the block, its ends in the order they were marked */
  e_buffer_mark_set(b, E_BUFFER_MARK_BEGIN, at.begin.y, at.begin.x);
  e_buffer_mark_set(b, E_BUFFER_MARK_END, at.end.y, at.end.x);
 }
 e_buffer_step_end(b);
 e_schirm(f, 1);
 return(0);
}

/* ---- comments ---- */

/* The marks a language comments a line with: a mark that runs to the end of
   the line, or a pair that wraps the line's text. */
typedef struct {
 const char *front;
 int open_n;
 const char *close;     /* NULL for a mark that runs to the end of the line */
 int close_n;
} ECommentMarks;

#define E_COMMENT_ADD    1
#define E_COMMENT_REMOVE 2
#define E_COMMENT_TOGGLE 3

/* What a comment command reads from the user's text before it changes it:
   the marks, what it does, the column its marks go at, and the lines. */
typedef struct {
 ECommentMarks marks;
 int mode;            /* E_COMMENT_ADD or E_COMMENT_REMOVE */
 int indent;          /* ADD: the blanks every line it comments starts with, in bytes */
 int y0, y1;          /* the first row of the first line, the last row of the last line */
 int skip_blank;      /* ADD: blank lines stay as they are */
} EComment;

/**
 * e_comment_marks_of - The marks the window's language comments with.
 * @f: the window; @m: out.
 *
 * Read from the language's syntax_def entry, the one the highlighting uses:
 * its mark to the end of the line when it has one, else its pair.
 * Return: 1 when there are marks, 0 for a file with no known language.
 */
static int e_comment_marks_of(FENSTER *f, ECommentMarks *m)
{
 const WpeSyntaxRule *rule = f->c_st;

 if (rule == NULL)
  return(0);
 memset(m, 0, sizeof *m);
 if (rule->line_comment != NULL && rule->line_comment[0] != '\0')
 {
  m->front = (const char *)rule->line_comment;
  m->open_n = (int)strlen(m->front);
  return(m->open_n <= E_COMMENT_MARK_LEN);
 }
 if (rule->begin_comment != NULL && rule->begin_comment[0] != '\0' &&
     rule->end_comment != NULL && rule->end_comment[0] != '\0')
 {
  m->front = (const char *)rule->begin_comment;
  m->open_n = (int)strlen(m->front);
  m->close = (const char *)rule->end_comment;
  m->close_n = (int)strlen(m->close);
  return(m->open_n <= E_COMMENT_MARK_LEN && m->close_n <= E_COMMENT_MARK_LEN);
 }
 return(0);
}

/** e_comment_is_blank_byte - Is @c a space or a tab? */
static int e_comment_is_blank_byte(int c)
{
 return(c == ' ' || c == '\t');
}

/**
 * e_comment_text_start - The column of the first character of a line that is
 * not a blank, in bytes.
 * @b: the buffer; @y: the line's first row.
 */
static int e_comment_text_start(BUFFER *b, int y)
{
 int x = 0, n = wpe_row_len(b, y);

 while (x < n && e_comment_is_blank_byte(wpe_row_byte(b, y, x)))
  x++;
 return(x);
}

/**
 * e_comment_text_end - The column after the last character of a line that is
 * not a blank.
 * @b: the buffer; @y: the line's last row.
 */
static int e_comment_text_end(BUFFER *b, int y)
{
 int x = wpe_row_len(b, y);

 while (x > 0 && e_comment_is_blank_byte(wpe_row_byte(b, y, x - 1)))
  x--;
 return(x);
}

/**
 * e_comment_row_has - Does row @y hold @text at column @x?
 */
static int e_comment_row_has(BUFFER *b, int y, int x, const char *text, int n)
{
 int i;

 if (x < 0 || x + n > wpe_row_len(b, y))
  return(0);
 for (i = 0; i < n; i++)
  if (wpe_row_byte(b, y, x + i) != (unsigned char)text[i])
   return(0);
 return(1);
}

/**
 * e_comment_line_blank - Does the line that starts on row @y hold only blanks?
 */
static int e_comment_line_blank(BUFFER *b, int y)
{
 return(e_comment_text_start(b, y) == wpe_row_len(b, y) && wpe_row_ends_line(b, y));
}

/**
 * e_comment_close_marks - How many times the pair's second mark stands in
 * the line from row @ls to row @le.
 *
 * A line that is one comment wrapped has exactly one, at its end; a line
 * such as a comment, code and a second comment has more and must not be
 * taken for a wrapped comment.
 */
static int e_comment_close_marks(BUFFER *b, int ls, int le, const ECommentMarks *m)
{
 int y, x, n = 0;

 for (y = ls; y <= le; y++)
  for (x = 0; x < wpe_row_len(b, y); x++)
   if (e_comment_row_has(b, y, x, m->close, m->close_n))
    n++;
 return(n);
}

/**
 * e_comment_line_commented - Does the line from row @ls to row @le start
 * with the marks (and, for a pair, end with the second)?
 */
static int e_comment_line_commented(BUFFER *b, int ls, int le, const ECommentMarks *m)
{
 int x = e_comment_text_start(b, ls), e;

 if (!e_comment_row_has(b, ls, x, m->front, m->open_n))
  return(0);
 if (m->close == NULL)
  return(1);
 e = e_comment_text_end(b, le);
 if (ls == le && e - m->close_n < x + m->open_n)
  return(0);
 if (!e_comment_row_has(b, le, e - m->close_n, m->close, m->close_n))
  return(0);
 return(e_comment_close_marks(b, ls, le, m) == 1);
}

/**
 * e_comment_line_holds_close - Does a row of the line hold the pair's second
 * mark, which would end the comment before the line's end?
 */
static int e_comment_line_holds_close(BUFFER *b, int ls, int le, const ECommentMarks *m)
{
 if (m->close == NULL)
  return(0);
 return(e_comment_close_marks(b, ls, le, m) > 0);
}

/**
 * e_comment_common_blanks - How many leading bytes of the line's blanks are
 * the same as the first @have bytes of the blanks of @shared.
 * @b: the buffer; @y: the line's first row; @shared_y: the row @have was read from;
 * @have: the bytes shared so far.
 */
static int e_comment_common_blanks(BUFFER *b, int y, int shared_y, int have)
{
 int n = e_comment_text_start(b, y), i;

 if (n > have)
  n = have;
 for (i = 0; i < n; i++)
  if (wpe_row_byte(b, y, i) != wpe_row_byte(b, shared_y, i))
   return(i);
 return(n);
}

/**
 * e_comment_survey - Read the lines a comment command will work on.
 * @b: the buffer; @plan: its rows and marks set.
 * @commented: out, how many lines that are not blank carry the marks;
 * @others: out, how many lines that are not blank do not.
 *
 * Sets @plan->indent to the blanks every non-blank line starts with, where an
 * added mark goes, so a block of lines keeps its shape under the marks.
 * Return: 1 when a line holds the pair's second mark (it cannot be wrapped),
 * else 0.
 */
static int e_comment_survey(BUFFER *b, EComment *plan, int *commented, int *others)
{
 int ls, le, shared_y = -1, have = 0, y = plan->y0;

 *commented = *others = 0;
 while (y <= plan->y1)
 {
  ls = y;
  le = e_lines_last_row(b, y);
  y = le + 1;
  if (e_comment_line_blank(b, ls))
   continue;
  if (e_comment_line_commented(b, ls, le, &plan->marks))
   (*commented)++;
  else
   (*others)++;
  if (plan->marks.close != NULL && e_comment_line_holds_close(b, ls, le, &plan->marks) &&
      !e_comment_line_commented(b, ls, le, &plan->marks))
   return(1);
  if (shared_y < 0)
  {
   shared_y = ls;
   have = e_comment_text_start(b, ls);
  }
  else
   have = e_comment_common_blanks(b, ls, shared_y, have);
 }
 plan->indent = have;
 return(0);
}

/**
 * e_comment_gap_at - Is the byte at column @x of row @y the one blank a
 * comment mark is set apart by?
 */
static int e_comment_gap_at(BUFFER *b, int y, int x)
{
 return(x >= 0 && x < wpe_row_len(b, y) && wpe_row_byte(b, y, x) == E_COMMENT_GAP_BYTE);
}

/* One change a comment command makes to a line: @del bytes taken out at
   column @x of row @y, or @ins bytes put in there, as the text stands before
   the command.  @front tells the mark at the front of the text from the end
   mark of a pair.  @at_end: the end mark of an added pair goes where the line
   ends when it is made, which is not row @y once the front mark has made the
   line wrap; @ls is the first row of the line. */
typedef struct {
 int y, x;
 int del, ins;
 int front;
 int at_end, ls;
} ECommentEdit;

#define E_COMMENT_EDITS 2   /* an added pair: the front mark, then the end mark */

/**
 * e_comment_line_edits - What the command does to the line from row @ls to
 * row @le, in the order it does it.
 * @b: the text the rows are of; @plan: what to do; @ed: out.
 *
 * The one place that knows where the marks go in and where they come out.
 * The command's own code applies these edits to the owner's copy, and the
 * cursor and the block are carried through the same edits on the user's text,
 * so they cannot disagree.
 *
 * The order keeps Ctrl-Z exact.  Every edit leaves an undo record at the row
 * and column it was made at, and Ctrl-Z takes the records back last to
 * first.  A mark put in at the front of a full row wraps its last bytes into
 * the row below, and taking the mark out does not wrap them back, so an end
 * mark put in before it would be recorded at a place that is no longer where
 * it stands.  An added pair therefore gets its front mark first and its end
 * mark after, where the line ends then; a removed pair loses its end mark
 * first, which leaves the front mark's place alone.
 * Return: how many edits.
 */
static int e_comment_line_edits(BUFFER *b, const EComment *plan, int ls, int le,
                                ECommentEdit ed[E_COMMENT_EDITS])
{
 const ECommentMarks *m = &plan->marks;
 int n = 0, x, e = 0, gap;

 if (plan->mode == E_COMMENT_ADD)
 {
  ed[n++] = (ECommentEdit){ls, plan->indent, 0, m->open_n + 1, 1, 0, ls};
  if (m->close != NULL)
   ed[n++] = (ECommentEdit){le, wpe_row_len(b, le), 0, 1 + m->close_n, 0, 1, ls};
  return(n);
 }
 if (m->close != NULL)
 {
  e = e_comment_text_end(b, le) - m->close_n;
  if (e_comment_gap_at(b, le, e - 1) &&
      (le != ls || e - 1 >= e_comment_text_start(b, ls) + m->open_n))
   e--;
  ed[n++] = (ECommentEdit){le, e, e_comment_text_end(b, le) - e, 0, 0, 0, ls};
 }
 x = e_comment_text_start(b, ls);
 gap = e_comment_gap_at(b, ls, x + m->open_n);
 if (m->close != NULL && le == ls && x + m->open_n >= e)
  gap = 0;
 ed[n++] = (ECommentEdit){ls, x, m->open_n + gap, 0, 1, 0, ls};
 return(n);
}

/**
 * e_comment_edit_apply - Make one edit of a line on the owner's copy.
 * @b, @s: the copy and its screen; @plan: what the command does; @ed: the edit.
 */
static void e_comment_edit_apply(BUFFER *b, SCHIRM *s, const EComment *plan, const ECommentEdit *ed)
{
 unsigned char text[E_COMMENT_MARK_MAX];
 int y = ed->y, x = ed->x;

 if (ed->at_end)
 {
  y = e_lines_last_row(b, ed->ls);
  x = wpe_row_len(b, y);
 }
 if (ed->del > 0)
 {
  e_del_nchar(b, s, x, y, ed->del);
  return;
 }
 if (ed->front)
 {
  memcpy(text, plan->marks.front, (size_t)plan->marks.open_n);
  text[plan->marks.open_n] = E_COMMENT_GAP_BYTE;
 }
 else
 {
  text[0] = E_COMMENT_GAP_BYTE;
  memcpy(text + 1, plan->marks.close, (size_t)plan->marks.close_n);
 }
 e_ins_nchar(b, s, text, x, y, ed->ins);
}

/**
 * e_comment_edit_carry - Where a place in a line stands after one edit.
 * @ed: the edit; @at: where the edit is, counted in bytes from the first
 * byte of the line (its rows run on); @flat: the place, counted the same way,
 * moved in place; @is_cursor: 1 for the cursor, 0 for an end of the block.
 *
 * A place after an inserted mark moves along with the text it stands on. The
 * cursor at the front mark's column stays on its character, behind the mark;
 * the block's begin there stays in front of the mark, so the mark is
 * selected.  A place after the end mark goes after it.  A place inside a
 * removed mark goes to where the mark was.
 */
static void e_comment_edit_carry(const ECommentEdit *ed, int at, int *flat, int is_cursor)
{
 if (ed->ins > 0)
 {
  if (*flat > at ||(*flat == at && (is_cursor || !ed->front)))
   *flat += ed->ins;
 }
 else if (*flat >= at + ed->del)
  *flat -= ed->del;
 else if (*flat > at)
  *flat = at;
}

/**
 * e_comment_line_is_touched - Will the command change the line from row @ls
 * to row @le?
 */
static int e_comment_line_is_touched(BUFFER *b, const EComment *plan, int ls, int le)
{
 if (plan->mode == E_COMMENT_ADD)
  return(!(e_comment_line_blank(b, ls) && plan->skip_blank));
 return(e_comment_line_commented(b, ls, le, &plan->marks));
}

/**
 * e_lines_flat_in_line - The byte offset of (@y, @x) from the first byte of
 * the line that starts at row @ls.
 */
static int e_lines_flat_in_line(BUFFER *b, int ls, int y, int x)
{
 int flat = x;

 for (; ls < y; ls++)
  flat += wpe_row_len(b, ls);
 return(flat);
}

/**
 * e_comment_edit_at - Where edit @i of a line is made, counted in bytes from
 * the first byte of the line, once the edits made before it have been.
 * @ed: the line's edits; @pre: where each is, in the text before the command.
 *
 * An edit made earlier in front of this one moves it along; one behind it
 * does not.
 */
static int e_comment_edit_at(const ECommentEdit *ed, const int *pre, int i)
{
 int at = pre[i], j;

 for (j = 0; j < i; j++)
  if (pre[j] <= pre[i])
   at += ed[j].ins - ed[j].del;
 return(at);
}

/**
 * e_comment_carry_point - Where a place of the user's text stands once the
 * command has been made.
 * @b: the user's text, not yet changed; @plan: what the command will do;
 * @p: the place; @is_cursor: as e_comment_edit_carry; @lp: out.
 *
 * A place on a line the command changes follows the marks put in or taken
 * out before it, on whichever row of the line it is and whether or not the
 * marks make the line wrap.  Any other place stays on its line.
 */
static void e_comment_carry_point(BUFFER *b, const EComment *plan, const POINT *p, int is_cursor,
                                  ELinePoint *lp)
{
 ECommentEdit ed[E_COMMENT_EDITS];
 int pre[E_COMMENT_EDITS];
 int ls, le, n, i;

 e_lines_point_note(b, p, lp);
 if (p->y < plan->y0 || p->y > plan->y1 || p->y >= b->mxlines)
  return;
 ls = e_lines_first_row(b, p->y);
 le = e_lines_last_row(b, p->y);
 if (!e_comment_line_is_touched(b, plan, ls, le))
  return;
 n = e_comment_line_edits(b, plan, ls, le, ed);
 for (i = 0; i < n; i++)
  pre[i] = e_lines_flat_in_line(b, ls, ed[i].y, ed[i].x);
 for (i = 0; i < n; i++)
  e_comment_edit_carry(&ed[i], e_comment_edit_at(ed, pre, i), &lp->flat, is_cursor);
}

/**
 * e_comment_place_carry - Where the cursor and the block stand once the
 * command has been made: on the text they were on.
 * @b: the user's text, not yet changed; @plan: what the command will do;
 * @at: the places before; @carry: out.
 *
 * A cursor on an end of the block is that end.
 */
static void e_comment_place_carry(BUFFER *b, const EComment *plan, const ELinesPlace *at,
                                  ELineCarry *carry)
{
 e_comment_carry_point(b, plan, &at->cursor, 1, &carry->cursor);
 e_comment_carry_point(b, plan, &at->begin, 0, &carry->begin);
 e_comment_carry_point(b, plan, &at->end, 0, &carry->end);
 if (!at->had_block)
  return;
 if (at->cursor.y == at->begin.y && at->cursor.x == at->begin.x)
  carry->cursor = carry->begin;
 else if (at->cursor.y == at->end.y && at->cursor.x == at->end.x)
  carry->cursor = carry->end;
}

/**
 * e_comment_place_put - Put the cursor and the block where the command
 * left the text they were on, and make Ctrl-U and Ctrl-Y give the cursor
 * back where it was and where it is now.
 * @b: the text after the command, its step still open; @at: the places
 * before; @carry: where they stand in the new rows.
 */
static void e_comment_place_put(BUFFER *b, const ELinesPlace *at, const ELineCarry *carry)
{
 ELinesPlace after;

 e_lines_point_place(b, &carry->cursor, &after.cursor);
 if (at->had_block)
 {
  e_lines_point_place(b, &carry->begin, &after.begin);
  e_lines_point_place(b, &carry->end, &after.end);
  e_buffer_block_set(b, &after.begin, &after.end);
 }
 e_buffer_cursor_set(b, after.cursor.y, after.cursor.x);
 e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &at->cursor, &after.cursor);
}

/**
 * e_comment_pieces - The comment command's own code, run on the owner's copy.
 * @b, @s: the copy and its screen; @top: the row of the user's text the
 * copy starts at; @plan: an EComment.
 *
 * The lines are visited from the last to the first, so what an insertion does
 * to the rows below it (a full row wraps) never moves a row not yet visited.
 */
static void e_comment_pieces(BUFFER *b, SCHIRM *s, int top, void *plan_)
{
 const EComment *plan = plan_;
 ECommentEdit ed[E_COMMENT_EDITS];
 int first = plan->y0 - top, last = plan->y1 - top, ls, le, y = last, n, i;

 while (y >= first)
 {
  ls = e_lines_first_row(b, y);
  le = y;
  y = ls - 1;
  if (!e_comment_line_is_touched(b, plan, ls, le))
   continue;
  n = e_comment_line_edits(b, plan, ls, le, ed);
  for (i = 0; i < n; i++)
   e_comment_edit_apply(b, s, plan, &ed[i]);
 }
}

/**
 * e_comment_decide - Decide what a comment command does to the lines.
 * @f: the window; @how: E_COMMENT_ADD, REMOVE or TOGGLE; @plan: out.
 * Return: 1 when it goes on, 0 when it said why it does not.
 */
static int e_comment_decide(FENSTER *f, int how, EComment *plan)
{
 BUFFER *b = e_window_text(f);
 int commented, others;

 if (!e_comment_marks_of(f, &plan->marks))
 {
  e_lines_say(f, E_LINES_SAY_NO_MARK);
  return(0);
 }
 e_lines_rows(f, &plan->y0, &plan->y1);
 if (e_comment_survey(b, plan, &commented, &others) && how != E_COMMENT_REMOVE)
 {
  e_lines_say(f, E_LINES_SAY_CLOSES);
  return(0);
 }
 if (how == E_COMMENT_TOGGLE)
  how = (commented > 0 && others == 0) ? E_COMMENT_REMOVE : E_COMMENT_ADD;
 plan->mode = how;
 plan->skip_blank = (commented + others > 0);
 if (how == E_COMMENT_REMOVE && commented == 0)
 {
  e_lines_say(f, E_LINES_SAY_NO_COMMENT);
  return(0);
 }
 return(1);
}

/**
 * e_comment_run - Comment or uncomment the lines, as one change.
 * @f: the window the command came from; @how: E_COMMENT_*; @action: the
 * command, for the words a window that cannot change says.
 *
 * What the user gets: the language's comment mark goes in front of every line
 * (at the column the lines share, so they keep their shape), or comes off
 * them; Toggle uncomments when every line is commented and comments
 * otherwise.  Blank lines are left alone.  The cursor stays on the character
 * it was on and a selection keeps covering the same lines, so the next
 * Shift-Down extends it.  One Ctrl-U takes it all back and puts the cursor
 * where it was before the command; Ctrl-Y puts it where the command left
 * it.  A file with no known language says so on the status row and stays as
 * it was.
 * Return: 0.
 */
static int e_comment_run(FENSTER *f, int how, int action)
{
 BUFFER *b;
 EComment plan;
 ELinesPlace at;
 ELineCarry carry;
 int r;

 f = e_edit_window(f, wpe_action_name(action));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 if (!e_comment_decide(f, how, &plan))
  return(0);
 e_lines_place_note(f, &at);
 e_comment_place_carry(b, &plan, &at, &carry);
 e_buffer_step_begin(b);
 r = e_edit_action_run(b, plan.y0, plan.y1, E_BUFFER_FAULT_COMMENT, "the comment",
                       e_comment_pieces, &plan);
 if (r == E_BUFFER_OK)
  e_comment_place_put(b, &at, &carry);
 e_buffer_step_end(b);
 e_schirm(f, 1);
 return(0);
}

/** e_comment_toggle - Ctrl-/: comment the lines, or uncomment them when they all are. */
int e_comment_toggle(FENSTER *f)
{
 return(e_comment_run(f, E_COMMENT_TOGGLE, WPE_ACT_COMMENT_TOGGLE));
}

/** e_comment_add - Ctrl-K Ctrl-C: put the comment mark in front of the lines. */
int e_comment_add(FENSTER *f)
{
 return(e_comment_run(f, E_COMMENT_ADD, WPE_ACT_COMMENT_ADD));
}

/** e_comment_remove - Ctrl-K Ctrl-U: take the comment mark off the lines. */
int e_comment_remove(FENSTER *f)
{
 return(e_comment_run(f, E_COMMENT_REMOVE, WPE_ACT_COMMENT_REMOVE));
}
