/* we_block.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "we_rowread.h"
#include "we_clip.h"
#include "we_buffer.h"
#include "we_cancel.h"
#include "we_lineend.h"
#include "we_numtext.h"
#include "we_rowfind.h"
#include "we_testseam.h"
#include <ctype.h>
#include <limits.h>

/* The marked block of a window: from (kax, kay) up to, not including,
   (kex, key). */
typedef struct
{
 int kax, kay, kex, key;
} WpeBlock;

/* What a block move or copy does to the lines, which decides where the
   block is marked afterwards. */
/* A flag of the @kind of a block move: no undo record is reserved, and what
   a cut leaves of a wrapped line is wrapped again (the user's own delete). */
#define E_BLK_KIND_REWRAP        0x4000
/* Another flag: its splices make the rows records every key makes (one step, the
   rows they replaced kept), not the covered splices a record of the block's own replays. */
#define E_BLK_KIND_ROWS          0x2000
#define E_BLK_SHAPE_LINES        0   /* a block of several lines lands at the cursor */
#define E_BLK_SHAPE_CHARS        1   /* a block inside one line lands at the cursor */
#define E_BLK_SHAPE_REORDER      2   /* ... at another place of its own line */
#define E_BLK_SHAPE_SHIFT_LEFT   3   /* the text before the block goes after it */
#define E_BLK_SHAPE_SHIFT_RIGHT  4   /* the text after the block goes before it */

/* A splice of the operation, as it meets its buffer when it commits. */
typedef struct
{
 BUFFER *b;
 int y, n_del, n_ins;
} WpeBlockSplice;

/* A block move or copy being prepared: the change that makes it whole or
   not at all, its splices so far (each moves the rows below it, so the next
   is placed by where its line stands then), and where the block lands. */
typedef struct
{
 WpeBufferTxn t;
 WpeBlockSplice done[E_BUFFER_TXN_SPLICES];
 int ndone;
 WpeBlock k;            /* the block, where it is now */
 int from_row, from_off;   /* its begin as a place of its line: the row the line starts on,
                           the byte from there (the rows wrap again when it has gone) */
 BUFFER *bv, *bz;       /* the buffer it leaves (or is copied from), the one it reaches */
 int x, y;              /* the cursor in bz: its column on the line, its line */
 int shape;             /* E_BLK_SHAPE_* */
 int landed;            /* the row the block's start lands on ... */
 int landed_after;      /* ... as of this many splices */
 int mark_x;            /* the column the landed block starts at */
 int n;                 /* a block inside one line: its width */
 int wrapped;           /* the lines the shifted line became */
 Undo *rec;             /* the undo record taken with the operation, or NULL */
 int end_row;           /* the row the line holding the block's end starts on ... */
 int end_after;         /* ... as of this many splices */
 int step;              /* how its splices count for Ctrl-U: E_BUFFER_STEP_COVERED, the
                           record of a block copy or move replays them; E_BUFFER_STEP_NEW,
                           a paste over a selection, Undo gives the deleted text back */
 int rewrap;            /* 1: a user's delete: the rest of a wrapped line wraps again */
 int middle;            /* a delete: the lines between the first and the last, which the
                           cut takes out with them in the same splice */
 int replacing;         /* 1: a copy over a selection, from (y, x) to (sel_y, sel_x) */
 int sel_y, sel_x;      /* the end of the selection the copy replaces */
} WpeBlockOp;

static void e_blk_end_at_line_front(WpeBlockOp *op);

/* Which end of a block a column on a wrapped line is for: a column at the
   very end of a soft-wrapped row is the start of the next row for the
   block's start, and stays at the end of the row for the block's end. */
#define E_BLK_AT_START 0
#define E_BLK_AT_END   1
static POINT e_blk_point_on_rows(BUFFER *b, int y, int x, int which);
static POINT e_blk_onto_byte(BUFFER *b, POINT p);

static int e_blk_copy_into_empty(BUFFER *bs, BUFFER *bd);
static void e_clip_note_last_line(BUFFER *b0, int is);
static int e_paste_over_selection(FENSTER *f, BUFFER *bs, const POINT *begin, const POINT *end);
static int e_copy_block_as_rows(int x, int y, BUFFER *bs, BUFFER *bd, FENSTER *f, int paste);
static int e_blk_move_as_rows(FENSTER *f);
static void e_blk_last_line(FENSTER *f, int move);
static int e_copy_block_prepare(WpeBlockOp *op, int x, int y, BUFFER *bs, BUFFER *bd, int kind);
static void e_blk_mark_copied(WpeBlockOp *op);

/**
 * e_blk_of - The block a window has marked.
 * @s: the window's screen; @k: receives the block.
 */
static void e_blk_of(const SCHIRM *s, WpeBlock *k)
{
 k->kax = s->mark_begin.x;
 k->kay = s->mark_begin.y;
 k->kex = s->mark_end.x;
 k->key = s->mark_end.y;
}

/**
 * e_blk_is_empty - Does the block of @b hold no character?
 * Return: 1 when its end is not after its start, or when it only goes from
 * the end of a wrapped row to the start of the next, which is one place.
 */
static int e_blk_is_empty(BUFFER *b, const WpeBlock *k)
{
 if (k->key == k->kay + 1 && k->kex == 0 && wpe_row_has(b, k->key))
  return(k->kax >= wpe_row_len(b, k->kay) && !wpe_row_ends_line(b, k->kay));
 return(k->key < k->kay || (k->kay == k->key && k->kex <= k->kax));
}

/**
 * e_blk_cover_begin - Leave the steps of a block operation out of Undo.
 * @bv: the buffer the block comes from; @bz: the buffer it goes to.
 *
 * The operation's own record, pushed after e_blk_cover_end, replays the
 * whole of it, so one Ctrl-U takes the operation back; the lines, block
 * marks, breakpoints and colours of both buffers still move with every step.
 */
static void e_blk_cover_begin(BUFFER *bv, BUFFER *bz)
{
 e_buffer_cover_begin(bv, NULL);
 if (bz != bv)
  e_buffer_cover_begin(bz, NULL);
}

/**
 * e_blk_cover_end - Close what e_blk_cover_begin opened, in reverse order.
 */
static void e_blk_cover_end(BUFFER *bv, BUFFER *bz)
{
 if (bz != bv)
  e_buffer_cover_end(bz);
 e_buffer_cover_end(bv);
}

/**
 * e_blk_text_window - The window a block command acts on, if it holds text.
 * @f: the window the command came from; @action: the command's own name, as
 * the key reference and the menus print it, or NULL for the generic word.
 *
 * What the user gets: a block command acts on the window he is looking at,
 * or says why not.  It used to walk down the stack to the first text window
 * and bring it to the front, so Ctrl-K C with the File Manager on top cut a
 * block out of a file the user could not see and could not undo from where
 * he was.  Now the status row names the command and says it needs a text
 * window, and nothing changes.
 *
 * This asks the kind only.  Whether the window also refuses an edit is the
 * closed owner's question, and each command asks it where it matters: a
 * command that only reads the text (Copy block, Write block) must not be
 * refused for a window the user cannot change.
 * Return: the window, or NULL when it holds no text (said).
 */
static FENSTER *e_blk_text_window(FENSTER *f, const char *action)
{
 return(e_action_text_window(f, action));
}

/**
 * e_block_marks_nothing - Is there no block on @s, over the text @b?
 *
 * The one answer for the block commands, the line commands and the key loop,
 * so they never differ on whether the user has something marked.
 * Return: 1 when no block is marked or it holds no character.
 */
int e_block_marks_nothing(BUFFER *b, const SCHIRM *s)
{
 WpeBlock k;

 e_blk_of(s, &k);
 return(k.kay < 0 || e_blk_is_empty(b, &k));
}

/** e_blk_marks_empty - e_block_marks_nothing for the window @f. */
static int e_blk_marks_empty(FENSTER *f)
{
 return(e_block_marks_nothing(e_window_text(f), e_window_screen(f)));
}

/**
 * e_blk_say_nothing_marked - Tell the user a block command found no block.
 * @f: the window on top.
 *
 * The one place that spells the line.  A key, a menu item and the palette
 * all get the same words on the status row, so a command that did nothing
 * says why and no box has to be dismissed.
 */
static void e_blk_say_nothing_marked(FENSTER *f)
{
 e_status_say_until_key(f, E_SAY_NOTHING_MARKED);
}

/**
 * e_blk_refuse_unmarked - Refuse a block command that has no block to act on.
 * @f: the text window the command acts on.
 *
 * Says "Nothing is marked" on the status row.  Whether the window permits an
 * edit is a separate question, already answered at the command's entry.
 * Return: 1 when the command must not go on, 0 when a block is marked.
 */
static int e_blk_refuse_unmarked(FENSTER *f)
{
 if (!e_blk_marks_empty(f))
  return(0);
 e_blk_say_nothing_marked(f);
 return(1);
}

/**
 * e_blk_delete_in_line_now - Delete a block inside one line: its characters
 * go, and the cursor goes to where the block began, on that line.
 *
 * The deletion and its Undo record are made together by the buffer owner or
 * not at all, so a delete that could not be undone is not made.
 * Return: E_BLOCK_MOVED, or E_BLOCK_NOMEM with the text as it was.
 */
static int e_blk_delete_in_line_now(BUFFER *b, SCHIRM *s)
{
 Undo as_if;
 int r;

 memset(&as_if, 0, sizeof(as_if));
 as_if.type = 'a';
 e_buffer_record_at(&as_if, s->mark_begin.y, s->mark_begin.x);
 as_if.a.x = s->mark_end.x - s->mark_begin.x;
 r = e_buffer_apply_chars(b, s, &as_if);
 if (r == E_BUFFER_NOMEM)
  return(E_BLOCK_NOMEM);
 if (r != E_BUFFER_OK)
  return(E_BLOCK_NOT_MOVED);
 e_buffer_cursor_from(b, E_BUFFER_MARK_BEGIN);
 e_buffer_mark_from(b, E_BUFFER_MARK_END, E_BUFFER_MARK_BEGIN);
 return(E_BLOCK_MOVED);
}

/**
 * e_blk_delete_in_line - A delete inside one line, as one action a test can
 * starve of memory.
 * Return: as e_blk_delete_in_line_now.
 */
static int e_blk_delete_in_line(BUFFER *b, SCHIRM *s)
{
 int r, fault;

 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BLOCK_MOVE);
 r = e_blk_delete_in_line_now(b, s);
 e_buffer_test_fault_leave(fault);
 return(r);
}

/**
 * e_blk_delete_marked - Delete the block window @f marks.
 *
 * Block > Delete and Edit > Cut delete this way.  A block over several
 * lines is one step of rows records, made whole or, when memory runs out,
 * not at all with the window as it was.  What is left of a wrapped line is
 * wrapped again.
 * Return: E_BLOCK_MOVED, E_BLOCK_NOT_MOVED (no block) or E_BLOCK_NOMEM;
 * it says nothing itself.
 */
static int e_blk_delete_as_rows(FENSTER *f, int rewrap);

/**
 * e_blk_delete_last_line - Delete the last line of the text, marked as a line
 * (Ctrl-K L), with its line break: no empty line stays where it was, as after
 * any other line marked that way.
 *
 * The cursor goes to the end of the line above.  Ctrl-U gives the line back,
 * marked as it was, with the cursor behind it.
 * Return: E_BLOCK_MOVED or E_BLOCK_NOMEM.
 */
static int e_blk_delete_last_line(BUFFER *b, SCHIRM *s)
{
 POINT end = s->mark_end, left;
 int r, first = s->mark_begin.y, fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BLOCK_MOVE);

 e_buffer_step_begin(b);
 r = e_buffer_delete_lines(b, first, b->mxlines - first, E_BUFFER_STEP_NEW);
 if (r == E_BUFFER_OK)
 {
  e_buffer_cursor_set(b, b->mxlines - 1, wpe_row_len(b, b->mxlines - 1));
  e_buffer_block_between(b, E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
  left = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &end, &left);
 }
 e_buffer_step_end(b);
 e_buffer_test_fault_leave(fault);
 return(r == E_BUFFER_OK ? E_BLOCK_MOVED : E_BLOCK_NOMEM);
}

static int e_blk_delete_marked(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int r = E_BLOCK_MOVED, in_line;

 if (e_blk_marks_empty(f))
  return(E_BLOCK_NOT_MOVED);
 in_line = (s->mark_begin.y == s->mark_end.y);
 if (s->mark_begin.y > 0 && e_buffer_block_is_last_line(b))
 {
  in_line = 0;
  r = e_blk_delete_last_line(b, s);
 }
 else if (in_line)
  r = e_blk_delete_in_line(b, s);
 else
  r = e_blk_delete_as_rows(f, 1);
 if (r == E_BLOCK_MOVED && !in_line)
  f->save = b->cn->maxchg + 1;
 sc_txt_1(f);
 e_cursor(f, 1);
 e_schirm(f, 1);
 return(r);
}

/*	delete block */
int e_blck_del(FENSTER *f)
{
 f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_DELETE));
 if (f == NULL || e_blk_refuse_unmarked(f))
  return(0);
 if (e_blk_delete_marked(f) == E_BLOCK_NOMEM)
  wpe_buffer_say_nomem(e_window_text(f), "the block deletion");
 return(0);
}

/*      dup selected block BD*/
int e_blck_dup(char *dup, FENSTER *f)
{
 BUFFER *b;
 SCHIRM *s;
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_EDIT_COPY));
 if (f == NULL)
  return(0);
 b = e_window_text(f);  s = e_window_screen(f);
 i=s->mark_end.x - s->mark_begin.x;
 /* Brian thinks that 80 characters is enough.  For the time being return
    nothing if longer than that. */
 if ((s->mark_end.y != s->mark_begin.y) || (i <= 0) || (i >= 80))
 {
  return(0);
 }
 i = wpe_row_copy(b, s->mark_begin.y, s->mark_begin.x, dup, i);
 dup[i] = 0;
 return(i);
}

/*   write buffer to screen */
int e_show_clipboard(FENSTER *f)
{
 ECNT *cn = f->ed;
 FENSTER *fo;
 int i, j;

 for (j = 1; j <= cn->mxedt; j++)
  if (cn->f[j] == cn->f[0])
  {
   e_switch_window(cn->edt[j], f);
   return(0);
  }

 if (cn->mxedt > MAXEDT)
 {
  e_error(e_msg[ERR_MAXWINS], 0, cn->fb);
  return(0);
 }
 for (j = 1; j <= MAXEDT; j++)
 {
  for (i = 1; i <= cn->mxedt && cn->edt[i] != j; i++)
   ;
  if ( i > cn->mxedt) break;
 }
 cn->curedt=j;
 (cn->mxedt)++;
 cn->edt[cn->mxedt]=j;
 e_window_stack_changed();       /* the clipboard's viewer came to the front */

 f = cn->f[cn->mxedt] = cn->f[0];
 f->ins = WPE_INS_READONLY;   /* the Show Buffer is a read-only viewer: no typing/paste/copy,
                  and it wears the read-only padlock (see e_win_kind_of) */
#ifdef PROG
 if (WpeIsProg())
 {
  for (i = cn->mxedt-1; i > 0; i--)
   ;
  if (i < 1)
  {
   f->a = e_set_pnt(0, 1);
   f->e = e_set_pnt(MAXSCOL-1, 2*MAXSLNS/3);
  }
  else
  {
   f->a = e_set_pnt(cn->f[i]->a.x+1, cn->f[i]->a.y+1);
   f->e = e_set_pnt(cn->f[i]->e.x, cn->f[i]->e.y);
  }
 }
 else
#endif
 {
  if (cn->mxedt < 2)
  {
   f->a = e_set_pnt(0, 1);
   f->e = e_set_pnt(MAXSCOL-1, MAXSLNS-2);
  }
  else
  {
   f->a = e_set_pnt(cn->f[cn->mxedt-1]->a.x+1, cn->f[cn->mxedt-1]->a.y+1);
   f->e = e_set_pnt(cn->f[cn->mxedt-1]->e.x, cn->f[cn->mxedt-1]->e.y);
  }
 }
 f->winnum = cn->curedt;

 if (cn->mxedt > 1)
 {
  fo = cn->f[cn->mxedt-1];
  e_ed_rahmen(fo, 0);
 }
 /* The clipboard window (cn->f[0]) persists across shows; its view (pic) was
    freed when it was last closed.  We only reach here when it is NOT in the
    active list (the loop at the top would have switched to it otherwise), so
    f->pic is stale -- NULL it so e_firstl/e_ed_kst allocate a fresh view
    instead of closing an already-freed pic (the "free(): invalid pointer"
    double-free).  Matches e_firstl's contract that fresh windows have
    pic == NULL. */
 f->pic = NULL;
 e_firstl(f, 1);
 e_zlsplt(f);
 e_schirm(f, 1);
 e_cursor(f, 1);
 return(0);
}

/*   move block to buffer */
/* e_clip_export_buffer - mirror the internal clipboard (window 0) onto the OS
   clipboard, so a plain Copy or Cut (^C / ^Ins, Shift-Del) can be pasted into
   any other application.  Window 0 holds the just-copied block; we serialize it
   exactly as a save would (e_eol_buffer_text, one '\n' per line) and drop the
   single trailing newline that serializer always appends, so a one-line copy
   does not gain a spurious blank line in the OS clipboard.  The bytes go to the
   front-end's OS writer (OSC 52 in a terminal, the X selections under X11); a
   no-op when no front-end registered one (headless build). */
static void e_clip_hand_over(const char *text, int len);

static void e_clip_export_buffer(BUFFER *b0)
{
 char *text;
 int len;

 if (!b0)
  return;
 if (!(text = e_eol_buffer_text(b0)))
  return;
 len = (int)strlen(text);
 if (len > 0 && text[len - 1] == '\n')
  len--;
 e_clip_hand_over(text, len);
 free(text);
}

/**
 * e_clip_hand_over_refused_by_test - Does a test ask this hand-over to fail?
 *
 * Only with the test guard and XWPE_TEST_FAULT=clip-handover:N: the Nth
 * hand-over of the run is refused, as when the writer has no memory or the
 * display is gone, so a row can show what the editor tells and pastes then.
 */
static int e_clip_hand_over_refused_by_test(void)
{
 static int handovers;
 int nth = wpe_test_fault_count(WPE_TEST_FAULT_CLIP_HANDOVER);

 if (nth == 0)
  return(0);
 handovers++;
 return(handovers == nth);
}

/**
 * e_clip_hand_over - Give the text of a Copy or a Cut to other programs, and
 * tell the user when they did not get it.
 * @text, @len: the UTF-8 bytes.
 *
 * What the user gets: a copy that other programs could not take is in the
 * editor's clipboard, the status row says so, and the next Paste gives it
 * back instead of the text another program holds on the selection.
 */
static void e_clip_hand_over(const char *text, int len)
{
 int handed = E_CLIP_REFUSED;

 if (!e_clip_hand_over_refused_by_test())
  handed = e_clip_os_set(text, len);
 e_clip_handover_note(handed);
 if (handed == E_CLIP_REFUSED && WpeEditor != NULL && WpeEditor->mxedt >= 1 && !e_emergency_save_running())
  e_status_say_until_key(WpeEditor->f[WpeEditor->mxedt], E_SAY_CLIP_NOT_HANDED);
}

/* e_block_to_text - serialize the marked block straight from the SOURCE buffer.
   A line longer than mx.x is stored word-wrapped across several buffer lines;
   only a segment that ends in the real line marker (nrc > len, i.e. a trailing
   WPE_WR) is a true line break.  Joining the wrap-continuation segments -- as
   saving the file does -- keeps a copied long line whole, so the OS clipboard
   gets the full lines instead of the fragments the per-buffer-line clip serializer
   produced.  Returns a malloc'd string (caller frees), or NULL for an empty
   selection. */
static char *e_block_to_text(BUFFER *b, SCHIRM *s)
{
 int kay = s->mark_begin.y, kax = s->mark_begin.x;
 int key = s->mark_end.y, kex = s->mark_end.x;
 char *t = NULL;

 if (key < kay || (kay == key && kex <= kax)) return NULL;
 e_eol_block_text(b, kay, kax, key, kex, &t);
 return t;
}

/**
 * e_clip_copy_pieces - Empty the owner's copy of the clipboard @b0 and copy
 * the block into it.
 * @plan: the buffer whose window marks the block.
 *
 * It keeps one empty line that ends with a line break, as it always did, so
 * the copied block lands on a line of its own.  The last line of the text,
 * marked as a line, takes its line break along as every other line does, so a
 * Paste puts in a line.  Refused for want of memory,
 * it leaves that to the owner's count: the clipboard then has what it had.
 */
static void e_clip_copy_pieces(BUFFER *b0, SCHIRM *s, int top, void *plan)
{
 BUFFER *src = plan;

 if (e_buffer_clear(b0) != E_BUFFER_OK)
 {
  e_buffer_shell_refused(b0);
  return;
 }
 e_line_make_hard_empty(b0, 0);
 if (e_blk_copy_into_empty(src, b0) == E_BLOCK_NOMEM)
 {
  e_buffer_shell_refused(b0);
  return;
 }
 if (!e_buffer_block_is_last_line(src))
  return;
 if (e_buffer_row_below_last(b0) != E_BUFFER_OK)
  e_buffer_shell_refused(b0);
 else
  e_line_make_hard_empty(b0, b0->mxlines - 1);
}

/**
 * e_edt_del - Edit > Cut: copy the block to the clipboard, then delete it.
 * @f: the window the command came from.
 *
 * With nothing marked the delete says so, once: the copy step is silent.
 * Return: 0.
 */
int e_edt_del(FENSTER *f)
{
 f = e_edit_window(f, wpe_action_name(WPE_ACT_EDIT_CUT));
 if (f == NULL)
  return(0);
 if (e_edt_copy_block(f) == E_COPY_NOT_DONE)
  return(0);                    /* told already; the block stays, since the clipboard has not got it */
 e_blck_del(f);
 return(0);
}

/**
 * e_edt_copy - Edit > Copy: put the marked block on the clipboard.
 * @f: the window the command came from.
 *
 * With nothing marked the status row says so, the same line from the key,
 * the menu and the palette.
 * Return: 0.
 */
int e_edt_copy(FENSTER *f)
{
 if (e_edt_copy_block(f) == E_COPY_NOTHING_MARKED)
  e_blk_say_nothing_marked(f);
 return(0);
}

/**
 * e_edt_copy_block - Copy the marked block to the clipboard, saying nothing.
 * @f: the window the command came from.
 *
 * The copy step Cut, Block > Copy in a closed window and the recovery of a
 * saved buffer share; the commands that the user runs say the refusal.
 * Return: E_COPY_DONE, E_COPY_NOTHING_MARKED, or E_COPY_NOT_DONE when there
 * is no text window, the source is the clipboard viewer itself or memory
 * ran out (the last says so itself).
 */
int e_edt_copy_block(FENSTER *f)
{
 BUFFER *b;
 BUFFER *b0 = e_window_text(f->ed->f[0]);
 int save;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_COPY));
 if (f == NULL)
  return(E_COPY_NOT_DONE);
 b = e_window_text(f);  save = f->save;
 /* The only window that must NOT be a copy source is the clipboard viewer
    itself (window 0): the code below frees window 0's lines and then copies
    from the source, so if the source IS window 0 that is a use-after-free.
    Guard exactly that, by buffer identity -- other read-only panes (ins == 8:
    the AI chat/Messages output) are legitimate sources; refusing them left
    their text uncopyable. */
 if (b == b0)
  return(E_COPY_NOT_DONE);
 if (e_blk_marks_empty(f))
  return(E_COPY_NOTHING_MARKED);
 /* whole or not at all, said by the owner: a copy with no memory leaves the clipboard as it was */
 if (e_edit_action_run(b0, 0, b0->mxlines - 1, E_BUFFER_FAULT_CLIPBOARD, "the copy", e_clip_copy_pieces,
                       b) != E_BUFFER_OK)
  return(E_COPY_NOT_DONE);
 e_clip_note_last_line(b0, e_buffer_block_is_last_line(b));
 e_buffer_block_all(b0);
 e_cursor(f, 1);
 e_schirm(f, 1);
 f->save = save;
 /* Export to the OS clipboard from the SOURCE selection, not the clip buffer:
    e_buffer_to_text splits a wrapped long line at every buffer segment, so the
    OS clipboard got fragments.  e_block_to_text rejoins the wrap-continuations.
    Fall back to the clip buffer if serializing the selection fails. */
 {
  char *bt = e_block_to_text(b, e_window_screen(f));
  if (bt) {
   int L = (int)strlen(bt);
   if (L > 0 && bt[L - 1] == '\n') L--;
   e_clip_hand_over(bt, L);
   free(bt);
  } else {
   e_clip_export_buffer(b0);
  }
 }
 return(E_COPY_DONE);
}

/**
 * e_clip_say_unreadable - Say why another program's selection was not pasted.
 *
 * What the user gets: a selection that could not be read whole (its owner
 * stopped half way, Esc, no answer) is told on the status row, never as an
 * empty clipboard, and nothing of it is pasted.
 */
static void e_clip_say_unreadable(void)
{
 const char *why = e_clip_unreadable_take();

 if (why != NULL && WpeEditor != NULL && WpeEditor->mxedt >= 1)
 {
  e_status_say_until_key(WpeEditor->f[WpeEditor->mxedt], why);
  e_clip_unreadable_set(why);       /* the Paste that asked reads it again and pastes nothing */
 }
}

/**
 * e_clip_pull_os_into_buffer - Before a paste, take what another application
 * copied into the editor's clipboard.
 * @w0: window 0, the editor's clipboard.
 *
 * Ctrl-V, Shift-Insert, Alt-Insert and a dialog field's Alt-paste then paste
 * what was last copied in any application (the merged-clipboard model).  Does
 * nothing when the editor owns the selection, because its own clipboard is the
 * newer copy, and in a terminal, which cannot read the system's selection:
 * the editor's clipboard is pasted there.
 */
void e_clip_pull_os_into_buffer(FENSTER *w0)
{
 char *text;
 int len = 0;

 e_clip_unreadable_set(NULL);
 text = e_clip_os_get(&len);
 if (text == NULL && e_clip_unreadable_pending())
 {
  e_clip_say_unreadable();
  return;
 }
 if (e_clip_handover_own_stands(text, len))
 {
  /* Other programs never got the last copy and the selection holds what it held then: the editor's own copy is the newer. */
  free(text);
  e_status_say_until_key(WpeEditor->f[WpeEditor->mxedt], E_SAY_CLIP_OWN_PASTED);
  return;
 }
 if (text == NULL)
  return;
 if (e_eol_replace_all(e_window_text(w0), text, E_BUFFER_STEP_NEW, E_EOL_CLIPBOARD) == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(e_window_text(w0), "the pasted text");
 free(text);
 e_buffer_block_all(e_window_text(w0));
}

/**
 * e_clip_is_empty - Does the clipboard (window 0) hold no character?
 * @w0: window 0, after the OS clipboard was merged into it for a paste.
 *
 * The clipboard is one empty line until something is copied; it is read from
 * the text, not from its marks, which a paste may have cleared.
 */
static int e_clip_is_empty(FENSTER *w0)
{
 BUFFER *b0 = e_window_text(w0);

 return(b0->mxlines <= 1 && wpe_row_len(b0, 0) == 0);
}

/**
 * e_clip_say_empty - Tell the user a paste found nothing to paste.
 * @f: the window on top.
 *
 * The status row says it, the same line from Ctrl-V, Edit > Paste and the
 * palette, so a paste that did nothing tells why.
 */
static void e_clip_say_empty(FENSTER *f)
{
 e_status_say_until_key(f, E_SAY_CLIPBOARD_EMPTY);
}

static int e_blk_op_make(WpeBlockOp *op, int r);
static void e_blk_settle(WpeBlockOp *op);

/* The clipboard holds the last line of a text, marked as a line, as long as its text is
   the one that copy left: which text that was. */
static BUFFER *e_clip_last_line_of = NULL;
static unsigned e_clip_last_line_serial;

/** e_clip_note_last_line - A copy into the clipboard @b0 was made; @is: of the last line, marked as a line. */
static void e_clip_note_last_line(BUFFER *b0, int is)
{
 e_clip_last_line_of = is ? b0 : NULL;
 e_clip_last_line_serial = b0->text_serial;
}

/**
 * e_paste_ends_the_text - Does a paste at the cursor of @b put a last line back
 * where the text ends?  The clipboard @b0 holds one, and nothing is behind the
 * cursor.
 */
static int e_paste_ends_the_text(const BUFFER *b0, BUFFER *b)
{
 return(e_clip_last_line_of == b0 && e_clip_last_line_serial == b0->text_serial && b0->mxlines > 1 &&
        b->b.y == b->mxlines - 1 && b->b.x == wpe_row_len(b, b->b.y));
}

/**
 * e_paste_last_line_pieces - Put the line of the clipboard @plan below the last one
 * of the owner's copy @b, whose row 0 is row @top of the user's text, or in its
 * place when the text is one empty line.
 */
static void e_paste_last_line_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 BUFFER *b0 = plan;
 WpeBlockOp op;
 int last = b->mxlines - 1;
 unsigned at_end = e_buffer_markers_at(b, last, wpe_row_len(b, last));

 (void) s;
 /* the row behind the break ends as the last one did; an empty text needs none, the line is all of it */
 if ((top + last > 0 || wpe_row_len(b, last) > 0) &&
     e_buffer_split_line(b, last, wpe_row_len(b, last), E_BUFFER_STEP_NEW, E_BUFFER_HEAD_WR) != E_BUFFER_OK)
 {
  e_buffer_shell_refused(b);
  return;
 }
 if (e_blk_op_make(&op, e_copy_block_prepare(&op, 0, b->mxlines - 1, b0, b, E_BLK_KIND_ROWS)) != E_BLOCK_MOVED)
 {
  e_buffer_shell_refused(b);
  return;
 }
 e_blk_mark_copied(&op);
 e_blk_settle(&op);
 e_buffer_markers_put_at(b, at_end, b->b.y, b->b.x);     /* text put in at a marker pushes it on, on however many rows */
}

/**
 * e_paste_last_line - Paste the last line of a text, which Copy or Cut took as a
 * line, at the end of the text of @f.
 * @b0: the clipboard.
 *
 * What the user gets: Cut and Paste on the spot gives the text back.  The line
 * comes in below the one the cursor is on, and no empty line behind it.  One Undo
 * step, made whole or not at all.
 */
static void e_paste_last_line(FENSTER *f, BUFFER *b0)
{
 BUFFER *b = e_window_text(f);
 POINT before = b->b, after, begin = {0, 0}, end;

 end.y = b0->mxlines - 2;               /* the row behind it stands for its line break */
 end.x = wpe_row_len(b0, end.y);
 e_buffer_block_set(b0, &begin, &end);
 e_buffer_step_begin(b);
 if (e_edit_action_run(b, before.y, before.y, E_BUFFER_FAULT_BLOCK_COPY, "the paste",
                       e_paste_last_line_pieces, b0) == E_BUFFER_OK)
 {
  e_selection_end(f);
  after = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before, &after);
  sc_txt_2(f);
  f->save = b->cn->maxchg + 1;
 }
 e_buffer_step_end(b);
 e_buffer_block_all(b0);
 e_cursor(f, 1);
 e_schirm(f, 1);
}

/**
 * e_paste_clipboard - Put the text of the clipboard @b0 at the cursor of @f, or
 * in the place of what is selected there.
 *
 * One Undo step, made whole or not at all: refused for memory, the status row
 * says so.
 */
static void e_paste_clipboard(FENSTER *f, BUFFER *b0)
{
 BUFFER *b = e_window_text(f);
 POINT begin, end;
 int i;

 if (e_selection_range(f, &begin, &end))
  i = e_paste_over_selection(f, b0, &begin, &end);
 else if (e_paste_ends_the_text(b0, b))
 {
  e_paste_last_line(f, b0);
  return;
 }
 else
  i = e_copy_block_as_rows(b->b.x, b->b.y, b0, b, f, 1);
 if (i == E_BLOCK_NOMEM)
  wpe_buffer_say_nomem(b, "the paste");
 if (i != E_BLOCK_MOVED)
  return;
 sc_txt_2(f);
 f->save = b->cn->maxchg + 1;
}

/**
 * e_clip_drop_controls - Take the control bytes out of @text, where it stands.
 * Return: how many there were.
 */
static int e_clip_drop_controls(char *text)
{
 char *to = text;
 const char *from;

 for (from = text; *from != '\0'; from++)
  if (!e_text_byte_is_control((unsigned char)*from))
   *to++ = *from;
 *to = '\0';
 return((int)(from - to));
}

/**
 * e_clip_set_text - Make @text the text of the clipboard @b0, whole and marked.
 * @last_line: whether it is the last line of a text, taken as a line.
 */
static int e_clip_set_text(BUFFER *b0, const char *text, int last_line)
{
 int r = e_eol_replace_all(b0, text, E_BUFFER_STEP_NEW, E_EOL_CLIPBOARD);

 if (r == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b0, "the pasted text");
 e_buffer_block_all(b0);
 e_clip_note_last_line(b0, last_line);
 return(r);
}

/**
 * e_paste_as_prompt - Paste the clipboard @b0 into the assistant's composer
 * @f: its control bytes are left out and the status row says how many, as for
 * a paste of the terminal.
 *
 * The clipboard keeps them: a file it is pasted into next takes the text as
 * it was copied.
 */
static void e_paste_as_prompt(FENSTER *f, BUFFER *b0)
{
 int last = b0->mxlines - 1, left_out;
 int last_line = e_clip_last_line_of == b0 && e_clip_last_line_serial == b0->text_serial;
 char *copied = NULL, *words;

 e_eol_text(b0, 0, 0, last, wpe_row_len(b0, last), E_EOL_LF, 0, &copied);
 words = copied ? WpeStrdup(copied) : NULL;
 if (words == NULL)
 {
  free(copied);
  wpe_buffer_say_nomem(e_window_text(f), "the paste");
  return;
 }
 left_out = e_clip_drop_controls(words);
 if (left_out == 0)
  e_paste_clipboard(f, b0);
 else if (words[0] == '\0' || e_clip_set_text(b0, words, last_line) != E_BUFFER_NOMEM)
 {
  if (words[0] != '\0')
  {
   e_paste_clipboard(f, b0);
   (void)e_clip_set_text(b0, copied, last_line);
  }
  e_paste_left_out(left_out);
  e_paste_left_out_say();
 }
 free(words);
 free(copied);
}

/*            Copy block buffer into window  */
int e_edt_einf(FENSTER *f)
{
 BUFFER *b0;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_EDIT_PASTE));
 if (f == NULL)
  return(0);
 b0 = e_window_text(f->ed->f[0]);
 e_clip_pull_os_into_buffer(f->ed->f[0]);   /* merge: ^V from the OS clipboard */
 if (e_clip_unreadable_take() != NULL)
  return(0);                                /* told already: nothing of it is pasted */

 if (e_clip_is_empty(f->ed->f[0]))
  e_clip_say_empty(f);
 else if (e_window_limited(f))
  e_paste_as_prompt(f, b0);
 else
  e_paste_clipboard(f, b0);
 return(0);
}

/*   move block within window */
int e_blck_move(FENSTER *f)
{
 f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_MOVE));
 if (f == NULL || e_blk_refuse_unmarked(f))
  return(0);
 if (e_buffer_block_is_last_line(e_window_text(f)))
 {
  e_blk_last_line(f, 1);
  return(0);
 }
 if (e_blk_move_as_rows(f) == E_BLOCK_NOMEM)
  wpe_buffer_say_nomem(e_window_text(f), "the block move");
 return(0);
}

/*    move Block    */
/**
 * e_blk_line_bytes - The bytes of line @y, its line break included.
 */
static int e_blk_line_bytes(BUFFER *b, int y)
{
 int n = wpe_row_len(b, y);

 if (wpe_row_byte(b, y, n) != '\0')        /* the line break */
  n++;
 return(n);
}


/**
 * e_blk_lands_on_itself - Would a block land inside itself?  A move or copy
 * of a block of more than one line to a row of the block in the same
 * buffer changes nothing the user could want, so it is refused.
 */
static int e_blk_lands_on_itself(BUFFER *bv, BUFFER *bz, int y, const WpeBlock *k)
{
 return(bv == bz && y >= k->kay && y <= k->key);
}

/**
 * e_blk_column_on_line - The column (@x, @y) of @b stands for: a cursor
 * past the end of its line lands the block at the end of that line.
 * Return: the column, or -1 when @y is not a line of @b.
 */
static int e_blk_column_on_line(BUFFER *b, int x, int y)
{
 if (!wpe_row_has(b, y))
  return(-1);
 if (x > wpe_row_len(b, y))
  return(wpe_row_len(b, y));
 if (x < 0)
  return(0);
 return(x);
}

/* ---- a block operation as one change: prepared whole, then made ---- */

/**
 * e_blk_marks_on_glyphs - Do both ends of the marked block stand on a place
 * of @b: the first byte of a character, or a row's end?
 * @b: the buffer the block is in; @k: the block.
 *
 * The marks are written only through the owner, so they do; the question is
 * the guard that keeps a block move or copy from cutting a character if one
 * day a writer does not.  A block that is not set is not asked.
 * Return: 1 when the block may be taken, 0 when it may not.
 */
static int e_blk_marks_on_glyphs(const BUFFER *b, const WpeBlock *k)
{
 if (k->kay < 0 || k->key < 0)
  return(1);
 return(e_buffer_change_fits(b, k->kay, k->kax, 0, "block begin") &&
        e_buffer_change_fits(b, k->key, k->kex, 0, "block end"));
}

/**
 * e_blk_op_begin - Start preparing a block move or copy.
 * @op: on the caller's stack; @s: the screen whose marks are the block;
 * @bv: the buffer the block leaves or is copied from; @bz: the buffer it
 * reaches; @kind: the undo record to reserve with it ('c', 'v'), or 0.
 */
static void e_blk_op_begin(WpeBlockOp *op, SCHIRM *s, BUFFER *bv, BUFFER *bz, int kind)
{
 memset(op, 0, sizeof(*op));
 op->step = (kind & E_BLK_KIND_ROWS) ? E_BUFFER_STEP_NEW : E_BUFFER_STEP_COVERED;
 op->rewrap = (kind & E_BLK_KIND_REWRAP) != 0;
 kind &= ~(E_BLK_KIND_REWRAP | E_BLK_KIND_ROWS);
 e_buffer_txn_begin(&op->t);
 e_blk_of(s, &op->k);
 if (!e_blk_marks_on_glyphs(bv, &op->k))
  op->t.refused = E_BUFFER_RANGE;
 op->bv = bv;
 op->bz = bz;
 if (wpe_row_has(bv, op->k.kay))
 {
  POINT begin = e_set_pnt(op->k.kax, op->k.kay);

  op->from_row = e_buffer_line_place(bv, &begin, &op->from_off);
 }
 if (kind != 0)
  op->rec = e_buffer_txn_record(&op->t, kind);
}

/**
 * e_blk_op_state - How the preparation stands: every splice prepared, or
 * the operation refused.
 * Return: E_BLOCK_MOVED (ready to make), E_BLOCK_NOMEM, or
 * E_BLOCK_NOT_MOVED for a splice that did not fit the text.
 */
static int e_blk_op_state(const WpeBlockOp *op)
{
 if (op->t.refused == E_BUFFER_NOMEM)
  return(E_BLOCK_NOMEM);
 if (op->t.refused != E_BUFFER_OK)
  return(E_BLOCK_NOT_MOVED);
 return(E_BLOCK_MOVED);
}

/**
 * e_blk_op_make - Make a prepared operation, or give back what a refused
 * one took.
 * @prepared: what the preparation returned.
 * Return: E_BLOCK_MOVED when the text changed; otherwise the refusal, with
 * both buffers exactly as they were.
 */
static int e_blk_op_make(WpeBlockOp *op, int prepared)
{
 int r;

 if (prepared != E_BLOCK_MOVED)
 {
  e_buffer_txn_abort(&op->t);
  return(prepared);
 }
 r = e_buffer_txn_commit(&op->t);
 if (r == E_BUFFER_NOMEM)
  return(E_BLOCK_NOMEM);
 if (r != E_BUFFER_OK)
  return(E_BLOCK_NOT_MOVED);
 return(E_BLOCK_MOVED);
}

/**
 * e_blk_note - Remember a splice of the operation: the ones after it are
 * placed by where their lines stand once it has committed.
 */
static void e_blk_note(WpeBlockOp *op, BUFFER *b, int y, int n_del, int n_ins)
{
 WpeBlockSplice *d;

 if (op->ndone >= E_BUFFER_TXN_SPLICES)
  return;
 d = &op->done[op->ndone++];
 d->b = b;
 d->y = y;
 d->n_del = n_del;
 d->n_ins = n_ins;
}

/**
 * e_blk_row_since - Where a row of @b stands once the splices noted from
 * the @from-th on have committed.
 * @row: the row as it stood before them.
 */
static int e_blk_row_since(const WpeBlockOp *op, BUFFER *b, int row, int from)
{
 const WpeBlockSplice *d;
 int i;

 for (i = from; i < op->ndone; i++)
 {
  d = &op->done[i];
  if (d->b == b && row >= d->y + d->n_del)
   row += d->n_ins - d->n_del;
 }
 return(row);
}

/**
 * e_blk_row_now - Where line @row of @b, as the user sees it now, stands
 * when the next splice commits.  Lines put in at exactly its place go
 * above it.
 */
static int e_blk_row_now(const WpeBlockOp *op, BUFFER *b, int row)
{
 return(e_blk_row_since(op, b, row, 0));
}

/**
 * e_blk_set_landed - The block's start lands on row @y as the splices
 * noted so far leave the buffer; later ones may still move it.
 */
static void e_blk_set_landed(WpeBlockOp *op, int y)
{
 op->landed = y;
 op->landed_after = op->ndone;
}

/**
 * e_blk_landed_row - The row the block's start stands on once every splice
 * has committed: where the block is marked after the operation.
 */
static int e_blk_landed_row(const WpeBlockOp *op)
{
 return(e_blk_row_since(op, op->bz, op->landed, op->landed_after));
}

/**
 * e_blk_set_end - The line that holds the block's end, once landed, starts
 * on row @y as the splices noted so far leave the buffer.
 */
static void e_blk_set_end(WpeBlockOp *op, int y)
{
 op->end_row = y;
 op->end_after = op->ndone;
}

/**
 * e_blk_end_row - The row the line holding the block's end starts on once
 * every splice has committed.
 */
static int e_blk_end_row(const WpeBlockOp *op)
{
 return(e_blk_row_since(op, op->bz, op->end_row, op->end_after));
}

/**
 * e_blk_set_end_at_line - The block's end lands in front of line @row of
 * the buffer it reaches (as the user sees it now), which no splice
 * rewrites: a block that ends at column 0.
 */
static void e_blk_set_end_at_line(WpeBlockOp *op, int row)
{
 e_blk_set_end(op, e_blk_row_now(op, op->bz, row));
}

/* The end of a line, its line break included, as the end of a run. */
#define WPE_BLK_TO_END (-1)
/* The soft-wrapped rows one rebuilt line takes in with it, at most, and the
   parts such a line is built from (three runs and those rows).  The parts
   live on the stack, so the count is bounded; 64 rows is a line of about
   7600 characters in a window of 120 columns, longer than any line typed or
   read.  A longer line keeps its rows past the 64th as they are: the last
   row taken in has no line break, so the rebuilt line goes on into them and
   the file written is the same. */
#define WPE_BLK_PARAGRAPH_MAX 64
/* Four runs of a move inside one line, the rows between the place it is
   dropped at and the block, and the rows the line goes on to. */
#define WPE_BLK_PARTS_MAX (4 + 2 * WPE_BLK_PARAGRAPH_MAX)

/**
 * e_blk_part - A run of the bytes of line @y of @b, from column @from up to
 * @upto (WPE_BLK_TO_END: to the end, its line break included).
 *
 * Runs are read where the lines stand before anything moves, so a block
 * moved or copied onto one of its own lines carries exactly the text the
 * user marked.
 */
static WpeBufferPart e_blk_part(BUFFER *b, int y, int from, int upto)
{
 WpeBufferPart p;
 int end = e_blk_line_bytes(b, y);

 if (upto != WPE_BLK_TO_END && upto < end)
  end = upto;
 if (from > end)
  from = end;
 if (from < 0)
  from = 0;
 p.s = wpe_row_from(b, y, from);
 p.n = end - from;
 return(p);
}

/**
 * e_blk_put_parts_at - Add a splice at row @y as it will stand: @n_del
 * lines go, the runs @parts joined come (soft-wrapped at the width).
 * Return: how many lines it puts in, or a negative E_BUFFER_* refusal.
 */
static int e_blk_put_parts_at(WpeBlockOp *op, BUFFER *b, int y, int n_del,
                              const WpeBufferPart *parts, int nparts)
{
 int k = e_buffer_txn_splice_parts(&op->t, b, y, n_del, parts, nparts,
                                   op->step);

 if (k >= 0)
  e_blk_note(op, b, y, n_del, k);
 return(k);
}

/**
 * e_blk_put_parts - As e_blk_put_parts_at, at the place line @row (as the
 * user sees it now) will stand.
 * Return: the row it splices at.
 */
static int e_blk_put_parts(WpeBlockOp *op, BUFFER *b, int row, int n_del,
                           const WpeBufferPart *parts, int nparts)
{
 int y = e_blk_row_now(op, b, row);

 e_blk_put_parts_at(op, b, y, n_del, parts, nparts);
 return(y);
}

/**
 * e_blk_row_goes_on - Does row @r of @b continue the line of the row above
 * it (a soft-wrapped row), and may it be rewritten with that line?  Not
 * when it holds the block, or the place the block is dropped at.
 */
static int e_blk_row_goes_on(const WpeBlockOp *op, BUFFER *b, int r)
{
 if (r <= 0 || !wpe_row_has(b, r) ||
   wpe_row_byte(b, r - 1, wpe_row_len(b, r - 1)) != '\0')
  return(0);
 if (b == op->bv && r >= op->k.kay && r <= op->k.key)
  return(0);
 return(!(b == op->bz && r == op->y));
}

/**
 * e_blk_take_paragraph - Add to @parts the rows that go on from row @row
 * (a soft-wrapped line), so the splice rewrites the whole line and wraps it
 * as the file reader would: Undo of a paste that made a full line wrap
 * gives that line back on its one row.
 * @nparts: how many parts there are; grows.
 * Return: how many rows were added (the splice takes them out too).
 */
static int e_blk_take_paragraph(const WpeBlockOp *op, BUFFER *b, int row,
                                WpeBufferPart *parts, int *nparts)
{
 int r = row + 1, taken = 0;

 while (taken < WPE_BLK_PARAGRAPH_MAX && e_blk_row_goes_on(op, b, r))
 {
  parts[(*nparts)++] = e_blk_part(b, r, 0, WPE_BLK_TO_END);
  r++;
  taken++;
 }
 return(taken);
}

/**
 * e_blk_put_line - As e_blk_put_parts, for a line whose last part runs to
 * the end of row @tail_row of @b: the rows its soft-wrapped line goes on to
 * are rewritten with it.
 * @parts: room for WPE_BLK_PARTS_MAX parts.
 * Return: the row it splices at.
 */
static int e_blk_put_line(WpeBlockOp *op, BUFFER *b, int row, int n_del,
                          WpeBufferPart *parts, int nparts, int tail_row)
{
 int more = e_blk_take_paragraph(op, b, tail_row, parts, &nparts);

 return(e_blk_put_parts(op, b, row, n_del + more, parts, nparts));
}

/**
 * e_blk_move_whole_as_rows - The move of @n whole lines as the rows records of
 * every key: copies of the lines, with their breakpoints, go in above line
 * @row_to, then the originals are deleted, so each half keeps the rows it
 * replaced and Ctrl-U gives both back.
 * Return: the row the first copy stands on once the originals are gone.
 */
static int e_blk_move_whole_as_rows(WpeBlockOp *op, int row_from, int n, int row_to)
{
 int y_from = e_blk_row_now(op, op->bv, row_from);
 int y_to = e_blk_row_now(op, op->bz, row_to), y_del, landed;

 landed = e_buffer_txn_copy_lines_with_breakpoints(&op->t, op->bz, y_to, op->bv, y_from, n,
                                                   op->step);
 if (landed < 0)
  landed = n;                    /* refused: nothing commits, the count is never used */
 e_blk_note(op, op->bz, y_to, 0, landed);
 y_del = e_blk_row_now(op, op->bv, row_from);
 e_buffer_txn_delete_lines(&op->t, op->bv, y_del, n, op->step);
 e_blk_note(op, op->bv, y_del, n, 0);
 if (op->bv == op->bz && y_del < y_to)
  y_to -= n;                     /* the lines above the copies went too */
 return(y_to);
}

/**
 * e_blk_move_whole - Add the move of @n whole lines of the block's buffer
 * from @row_from to above line @row_to of the buffer it reaches (rows as
 * the user sees them now), each with its breakpoint.
 * Return: the row the first of them lands on, or -1 when there are none.
 */
static int e_blk_move_whole(WpeBlockOp *op, int row_from, int n, int row_to)
{
 int y_from, y_to, landed;

 if (n <= 0)
  return(-1);
 if (op->step == E_BUFFER_STEP_NEW)
  return(e_blk_move_whole_as_rows(op, row_from, n, row_to));
 y_from = e_blk_row_now(op, op->bv, row_from);
 e_blk_note(op, op->bv, y_from, n, 0);
 y_to = e_blk_row_now(op, op->bz, row_to);
 landed = e_buffer_txn_move_lines(&op->t, op->bv, y_from, n, op->bz, y_to);
 if (landed < 0)
  landed = n;                    /* refused: nothing commits, the count is never used */
 e_blk_note(op, op->bz, y_to, 0, landed);
 return(y_to);
}

/* The soft-wrapped rows above a block that starts at a row's first column
   which are rewritten with the line the cut leaves: two keep the parts of
   the splice within WPE_BLK_PARTS_MAX; a longer chain keeps its earlier rows
   as they are, and they go on into the rewritten ones. */
#define WPE_BLK_SOFT_ABOVE_MAX 2

/**
 * e_blk_soft_rows_above - How many soft-wrapped rows above the first row of
 * the block of @op go on into it, at most WPE_BLK_SOFT_ABOVE_MAX; none
 * unless the block is the user's own delete.  A move or a copy to a place of
 * the text, a paste and every replay (the Undo of a copy deletes the copy
 * the same way) keep the splices they always had, since a replay gives rows
 * back as they were and a drop lands in rows the rewrite would take.
 */
static int e_blk_soft_rows_above(const WpeBlockOp *op)
{
 BUFFER *b = op->bv;
 int n = 0, r = op->k.kay;

 if (!op->rewrap)
  return(0);
 while (n < WPE_BLK_SOFT_ABOVE_MAX && r > 0 && wpe_row_has(b, r) &&
        wpe_row_byte(b, r - 1, wpe_row_len(b, r - 1)) == '\0')
 {
  n++;
  r--;
 }
 return(n);
}

/**
 * e_blk_begin_on_its_row - A block that begins at the end of a wrapped row
 * begins at the start of the next one, the same place of the text: move or
 * copy it from there, so no empty part of a row goes in on the screen.
 */
static void e_blk_begin_on_its_row(WpeBlockOp *op)
{
 WpeBlock *k = &op->k;

 if (k->kay >= k->key || !wpe_row_has(op->bv, k->kay + 1) || k->kax < wpe_row_len(op->bv, k->kay) ||
     wpe_row_ends_line(op->bv, k->kay))
  return;
 k->kay++;
 k->kax = 0;
}

/**
 * e_blk_cut_source_below_soft - A block that starts at the first column of a
 * row that goes on a soft-wrapped line: what is left of that line is its
 * rows above and the rest of the block's last line, wrapped again where the
 * file reader would wrap it, so it does not keep a soft row with an empty
 * row after it.
 * @above: the soft rows above the block's first row (e_blk_soft_rows_above);
 * @block_rows_left: how many of the block's rows are still in the buffer,
 * 2 (its first and last) or 1 (the lines before the last have been moved).
 */
static void e_blk_cut_source_below_soft(WpeBlockOp *op, int above, int block_rows_left)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];
 int i;

 for (i = 0; i < above; i++)
  parts[i] = e_blk_part(op->bv, k->kay - above + i, 0, WPE_BLK_TO_END);
 parts[above] = e_blk_part(op->bv, k->key, k->kex, WPE_BLK_TO_END);
 e_blk_put_line(op, op->bv, k->kay - above, above + block_rows_left + op->middle, parts,
                above + 1, k->key);
}

/**
 * e_blk_is_text_of_one_line - Does the block start where a line starts and end
 * on that same line, wrapped over the block's rows?
 */
static int e_blk_is_text_of_one_line(const WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 int r;

 if (k->kax > 0 || wpe_row_is_continuation(op->bv, k->kay))
  return(0);
 for (r = k->kay; r < k->key; r++)
  if (wpe_row_ends_line(op->bv, r))
   return(0);
 return(1);
}

/**
 * e_blk_cut_source - Add the splices that take a moved block's partial
 * lines out of the buffer it leaves, joining what is left of its first and
 * last line (the lines between have gone already).
 *
 * The joined line keeps the breakpoint of the block's first line.  A block
 * that starts at column 0 takes its first line away whole; one that ends on
 * the line it starts on takes only text of it, on however many rows, and the
 * line stays with its breakpoint, empty when all of its text went.
 */
static void e_blk_cut_source(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];
 int y;

 if (k->kax > 0 || e_blk_is_text_of_one_line(op))
 {
  parts[0] = e_blk_part(op->bv, k->kay, 0, k->kax);
  parts[1] = e_blk_part(op->bv, k->key, k->kex, WPE_BLK_TO_END);
  e_blk_put_line(op, op->bv, k->kay, 2 + op->middle, parts, 2, k->key);
  return;
 }
 y = e_blk_soft_rows_above(op);
 if (y > 0)
 {
  e_blk_cut_source_below_soft(op, y, 2);
  return;
 }
 y = e_blk_row_now(op, op->bv, k->kay);
 e_buffer_txn_delete_lines(&op->t, op->bv, y, 1 + op->middle, op->step);
 e_blk_note(op, op->bv, y, 1 + op->middle, 0);
 if (k->kex == 0)
  return;
 parts[0] = e_blk_part(op->bv, k->key, k->kex, WPE_BLK_TO_END);
 e_blk_put_line(op, op->bv, k->key, 1, parts, 1, k->key);
}

/**
 * e_blk_move_starting_whole - A block that starts at column 0, dropped at
 * column 0: its whole lines go above the cursor's line with their
 * breakpoints, and its last line's part joins the front of that line.
 */
static void e_blk_move_starting_whole(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];
 int above = e_blk_soft_rows_above(op);

 e_blk_set_landed(op, e_blk_move_whole(op, k->kay, k->key - k->kay, op->y));
 e_blk_end_at_line_front(op);
 if (above > 0)
 {
  e_blk_cut_source_below_soft(op, above, 1);
  return;
 }
 if (k->kex == 0)
  return;
 parts[0] = e_blk_part(op->bv, k->key, k->kex, WPE_BLK_TO_END);
 e_blk_put_line(op, op->bv, k->key, 1, parts, 1, k->key);
}

/**
 * e_blk_end_at_line_front - Add the block's last line's part in front of the
 * cursor's line, which keeps its breakpoint (nothing to add for a block
 * that ends at column 0), and note the line holding the block's end.
 */
static void e_blk_end_at_line_front(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 if (k->kex == 0)
 {
  e_blk_set_end_at_line(op, op->y);
  return;
 }
 parts[0] = e_blk_part(op->bv, k->key, 0, k->kex);
 parts[1] = e_blk_part(op->bz, op->y, 0, WPE_BLK_TO_END);
 e_blk_set_end(op, e_blk_put_line(op, op->bz, op->y, 1, parts, 2, op->y));
}

/**
 * e_blk_rest_row - The row the text that stays behind the dropped block
 * is read from: the line it was dropped into, or, when it replaces a
 * selection, the line the selection ends on.
 */
static int e_blk_rest_row(const WpeBlockOp *op)
{
 return(op->replacing ? op->sel_y : op->y);
}

/** e_blk_rest_column - The column in that row where the text behind starts. */
static int e_blk_rest_column(const WpeBlockOp *op)
{
 return(op->replacing ? op->sel_x : op->x);
}

/**
 * e_blk_end_into_line - Add the block's last line's part, followed by the
 * rest of the line it was dropped into, below the lines already landed,
 * and note the line holding the block's end.
 */
static void e_blk_end_into_line(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 parts[0] = e_blk_part(op->bv, k->key, 0, k->kex);
 parts[1] = e_blk_part(op->bz, e_blk_rest_row(op), e_blk_rest_column(op), WPE_BLK_TO_END);
 e_blk_set_end(op, e_blk_put_line(op, op->bz, op->y + 1, e_blk_rest_row(op) - op->y, parts, 2,
                                  e_blk_rest_row(op)));
}

/**
 * e_blk_move_to_line_start - A block that starts inside a line, dropped at
 * column 0: its first line's part goes above the cursor's line, then the
 * lines between, and its last line's part joins the front of the cursor's
 * line, which keeps its breakpoint.
 */
static void e_blk_move_to_line_start(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];
 int at;

 at = e_blk_move_whole(op, k->kay + 1, k->key - k->kay - 1, op->y);
 if (at < 0)
  at = e_blk_row_now(op, op->bz, op->y);
 parts[0] = e_blk_part(op->bv, k->kay, k->kax, WPE_BLK_TO_END);
 e_blk_put_parts_at(op, op->bz, at, 0, parts, 1);
 e_blk_set_landed(op, at);
 e_blk_end_at_line_front(op);
 e_blk_cut_source(op);
}

/**
 * e_blk_move_into_line - A block dropped inside a line: the line keeps its
 * front and its breakpoint and takes the block's first line, the lines
 * between follow with their breakpoints, and the block's last line takes
 * the rest of the line.
 */
static void e_blk_move_into_line(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 e_blk_move_whole(op, k->kay + 1, k->key - k->kay - 1, op->y + 1);
 parts[0] = e_blk_part(op->bz, op->y, 0, op->x);
 parts[1] = e_blk_part(op->bv, k->kay, k->kax, WPE_BLK_TO_END);
 e_blk_set_landed(op, e_blk_put_parts(op, op->bz, op->y, 1, parts, 2));
 e_blk_end_into_line(op);
 e_blk_cut_source(op);
}

/**
 * e_blk_is_one_line - Does the block stand inside one line, on however many
 * rows the window wraps it?
 *
 * What the user gets: letters copied or moved to the start of a line go into that
 * line, which keeps its breakpoint, whether they stood on one row or on three.
 */
static int e_blk_is_one_line(const WpeBlockOp *op)
{
 int y;

 for (y = op->k.kay; y < op->k.key; y++)
  if (wpe_row_ends_line(op->bv, y))
   return(0);
 return(1);
}

/**
 * e_blk_plan_lines_move - Prepare the move of a block of several rows to
 * the cursor, by where the block starts and where it is dropped.
 */
static void e_blk_plan_lines_move(WpeBlockOp *op)
{
 op->shape = E_BLK_SHAPE_LINES;
 op->mark_x = op->x;
 if (e_blk_is_one_line(op))
  e_blk_move_into_line(op);
 else if (op->k.kax == 0 && op->x == 0)
  e_blk_move_starting_whole(op);
 else if (op->x == 0)
  e_blk_move_to_line_start(op);
 else
  e_blk_move_into_line(op);
}

/**
 * e_blk_plan_reorder - Prepare the move of a block inside one line to
 * another place of that same line: one line rewritten.
 */
static void e_blk_plan_reorder(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 op->shape = E_BLK_SHAPE_REORDER;
 op->mark_x = op->x;
 parts[0] = e_blk_part(op->bv, k->kay, 0, op->x);
 parts[1] = e_blk_part(op->bv, k->kay, k->kax, k->kex);
 parts[2] = e_blk_part(op->bv, k->kay, op->x, k->kax);
 parts[3] = e_blk_part(op->bv, k->kay, k->kex, WPE_BLK_TO_END);
 if (op->x > k->kex)
 {
  op->mark_x = op->x - op->n;
  parts[0] = e_blk_part(op->bv, k->kay, 0, k->kax);
  parts[1] = e_blk_part(op->bv, k->kay, k->kex, op->x);
  parts[2] = e_blk_part(op->bv, k->kay, k->kax, k->kex);
  parts[3] = e_blk_part(op->bv, k->kay, op->x, WPE_BLK_TO_END);
 }
 e_blk_set_landed(op, e_blk_put_line(op, op->bv, k->kay, 1, parts, 4, k->kay));
}

/**
 * e_blk_empties_wrapped_row - Does the block of @op take all of a row that
 * goes on the line of the row above?  Then that line is made again without
 * it, so no empty row stays on the screen.
 */
static int e_blk_empties_wrapped_row(const WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;

 return(k->kay == k->key && k->kay > 0 && k->kax == 0 && k->kex >= wpe_row_len(op->bv, k->kay) &&
        !wpe_row_ends_line(op->bv, k->kay - 1));
}

/**
 * e_blk_line_runs_to_block - Is the block of @op dropped on a row above it
 * whose line goes on, row after row, into the block's row?  Then the place
 * it lands and the place it leaves are one line, made again in one splice.
 */
static int e_blk_line_runs_to_block(const WpeBlockOp *op)
{
 int r;

 if (op->bv != op->bz || op->y >= op->k.kay)
  return(0);
 for (r = op->y; r < op->k.kay; r++)
  if (wpe_row_ends_line(op->bv, r))
   return(0);
 return(1);
}

/**
 * e_blk_plan_row_up_its_line - The move of a whole wrapped row to a row above
 * it of the same line: the line is made again from the row it lands on, the
 * rows between the two places included, up to its own end.
 * @parts: the first three hold the row it lands on, with the block in it.
 */
static void e_blk_plan_row_up_its_line(WpeBlockOp *op, WpeBufferPart *parts)
{
 const WpeBlock *k = &op->k;
 int n = 3, r;

 for (r = op->y + 1; r < k->kay; r++)
  parts[n++] = e_blk_part(op->bv, r, 0, WPE_BLK_TO_END);
 parts[n++] = e_blk_part(op->bv, k->kay, k->kex, WPE_BLK_TO_END);   /* the line's own end */
 e_blk_set_landed(op, e_blk_put_line(op, op->bz, op->y, k->kay - op->y + 1, parts, n, k->kay));
}

/**
 * e_blk_plan_chars_move - Prepare the move of a block inside one line to
 * the cursor on another line (or in another buffer): the characters go in
 * at the cursor and out of their line.
 */
static void e_blk_plan_chars_move(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];
 int empties = e_blk_empties_wrapped_row(op);

 op->n = k->kex - k->kax;
 if (op->bv == op->bz && op->y == k->kay)
 {
  e_blk_plan_reorder(op);
  return;
 }
 op->shape = E_BLK_SHAPE_CHARS;
 op->mark_x = op->x;
 parts[0] = e_blk_part(op->bz, op->y, 0, op->x);
 parts[1] = e_blk_part(op->bv, k->kay, k->kax, k->kex);
 parts[2] = e_blk_part(op->bz, op->y, op->x, WPE_BLK_TO_END);
 if (empties && e_blk_line_runs_to_block(op))
 {
  if (k->kay - op->y <= WPE_BLK_PARAGRAPH_MAX)
  {
   e_blk_plan_row_up_its_line(op, parts);
   return;
  }
  empties = 0;                  /* a line longer than one splice holds: its rows stay apart, an empty one with them */
 }
 e_blk_set_landed(op, e_blk_put_line(op, op->bz, op->y, 1, parts, 3, op->y));
 if (empties)
 {
  parts[0] = e_blk_part(op->bv, k->kay - 1, 0, WPE_BLK_TO_END);
  parts[1] = e_blk_part(op->bv, k->kay, k->kex, WPE_BLK_TO_END);   /* the line's own end */
  e_blk_put_line(op, op->bv, k->kay - 1, 2, parts, 2, k->kay);
  return;
 }
 parts[0] = e_blk_part(op->bv, k->kay, 0, k->kax);
 parts[1] = e_blk_part(op->bv, k->kay, k->kex, WPE_BLK_TO_END);
 e_blk_put_line(op, op->bv, k->kay, 1, parts, 2, k->kay);
}

/**
 * e_blk_plan_shift_left - The cursor is on the block's first line, before
 * the block: the text between them goes to the block's end, so the block
 * now starts at the cursor.
 */
static void e_blk_plan_shift_left(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 op->shape = E_BLK_SHAPE_SHIFT_LEFT;
 parts[0] = e_blk_part(op->bv, k->kay, 0, op->x);
 parts[1] = e_blk_part(op->bv, k->kay, k->kax, WPE_BLK_TO_END);
 e_blk_put_parts(op, op->bv, k->kay, 1, parts, 2);
 parts[0] = e_blk_part(op->bv, k->key, 0, k->kex);
 parts[1] = e_blk_part(op->bv, k->kay, op->x, k->kax);
 parts[2] = e_blk_part(op->bv, k->key, k->kex, WPE_BLK_TO_END);
 e_blk_put_line(op, op->bv, k->key, 1, parts, 3, k->key);
}

/**
 * e_blk_plan_shift_right - The cursor is on the block's last line, after
 * the block: the text between them goes to the block's start, so the block
 * now ends at the cursor.
 */
static void e_blk_plan_shift_right(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 op->shape = E_BLK_SHAPE_SHIFT_RIGHT;
 op->n = op->x - k->kex;
 parts[0] = e_blk_part(op->bv, k->key, 0, k->kex);
 parts[1] = e_blk_part(op->bv, k->key, op->x, WPE_BLK_TO_END);
 e_blk_put_line(op, op->bv, k->key, 1, parts, 2, k->key);
 parts[0] = e_blk_part(op->bv, k->kay, 0, k->kax);
 parts[1] = e_blk_part(op->bv, k->key, k->kex, op->x);
 parts[2] = e_blk_part(op->bv, k->kay, k->kax, WPE_BLK_TO_END);
 op->wrapped = e_blk_put_parts_at(op, op->bv, e_blk_row_now(op, op->bv, k->kay), 1, parts, 3);
}

/**
 * e_blk_drops_before_its_row - Is the block dropped at the end of a wrapped
 * row that goes on in the block's first row, before the block or right at it?
 */
static int e_blk_drops_before_its_row(const WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;

 return(op->bv == op->bz && op->y == k->kay - 1 && (k->key > k->kay || k->kax == 0) &&
        op->x >= wpe_row_len(op->bv, op->y) && !wpe_row_ends_line(op->bv, op->y));
}

/**
 * e_blk_cursor_inside - Is the cursor inside the block it would move?  The
 * block cannot be moved into itself.
 *
 * A block that ends at the end of a wrapped row ends at the start of the next row,
 * too: with the cursor there it is where it would go.
 */
static int e_blk_cursor_inside(const WpeBlockOp *op, int x, int y)
{
 const WpeBlock *k = &op->k;

 if (op->bv == op->bz && y == k->key + 1 && x == 0 && k->kex >= wpe_row_len(op->bv, k->key) &&
     wpe_row_is_continuation(op->bv, y))
  return(1);
 return(op->bv == op->bz && y >= k->kay && y <= k->key && x >= k->kax && x <= k->kex);
}

/**
 * e_blk_plan_move - Prepare a block move by the place it is dropped at.
 * @x: the cursor's column as the user placed it (past the end of the line
 * is allowed); op->x is that column on the line.
 * Return: E_BLOCK_MOVED when it was planned, E_BLOCK_NOT_MOVED when a
 * block of several lines would land on one of its own lines.
 */
static int e_blk_plan_move(WpeBlockOp *op, int x)
{
 const WpeBlock *k = &op->k;
 int same = (op->bv == op->bz);

 if (k->kay == k->key)
  e_blk_plan_chars_move(op);
 else if (same && op->y == k->kay && x < k->kax)
  e_blk_plan_shift_left(op);
 else if (same && op->y == k->key && op->x > k->kex)
  e_blk_plan_shift_right(op);
 else if (e_blk_lands_on_itself(op->bv, op->bz, op->y, k))
  return(E_BLOCK_NOT_MOVED);
 else
  e_blk_plan_lines_move(op);
 return(E_BLOCK_MOVED);
}

/**
 * e_move_block_prepare - Check a block move and prepare every splice of it;
 * nothing moves yet.
 * @x, @y: the cursor in @bz; @bv: the buffer the block leaves; @bz: the one
 * it reaches; the marks of @bv's window are the block; @kind: the undo record to reserve with the move ('v', 'c'), or 0.
 * Return: E_BLOCK_MOVED (ready to make), E_BLOCK_NOT_MOVED (nothing to move,
 * the cursor is inside the block) or E_BLOCK_NOMEM.
 */
static int e_move_block_prepare(WpeBlockOp *op, int x, int y, BUFFER *bv, BUFFER *bz,
                                int kind)
{
 e_blk_op_begin(op, e_window_screen(bv->f), bv, bz, kind);
 if (e_blk_is_empty(op->bv, &op->k) || e_blk_cursor_inside(op, x, y))
  return(E_BLOCK_NOT_MOVED);
 e_blk_begin_on_its_row(op);
 if (e_blk_cursor_inside(op, x, y))
  return(E_BLOCK_NOT_MOVED);
 op->y = y;
 op->x = e_blk_column_on_line(bz, x, y);
 if (op->x < 0)
  return(E_BLOCK_NOT_MOVED);
 if (e_blk_drops_before_its_row(op))
 {
  if (op->k.kax == 0)
   return(E_BLOCK_NOT_MOVED);   /* it is there already */
  op->y++;                      /* the end of a wrapped row is the start of the next, the block's first */
  op->x = x = 0;
 }
 if (e_blk_plan_move(op, x) != E_BLOCK_MOVED)
  return(E_BLOCK_NOT_MOVED);
 return(e_blk_op_state(op));
}

/**
 * e_blk_mark_source_left - The block has left its buffer: that buffer's
 * marks close up where the block began, and so does its cursor: on the row
 * that place is on now, above or below the old one when the line the cut
 * left wraps elsewhere.
 */
static void e_blk_mark_source_left(WpeBlockOp *op)
{
 POINT at;

 e_buffer_line_point(op->bv, op->from_row, op->from_off, &at);
 e_buffer_cursor_set(op->bv, at.y, at.x);
 e_buffer_mark_from(op->bv, E_BUFFER_MARK_BEGIN, E_BUFFER_POS_CURSOR);
 e_buffer_mark_from(op->bv, E_BUFFER_MARK_END, E_BUFFER_POS_CURSOR);
}

/**
 * e_blk_delete_prepare - Prepare the delete of the block of window @f over
 * several lines as the splices of one change: the lines between its first
 * and last line go, and what is left of those two joins.  Nothing changes yet.
 * @rewrap: what is left of a wrapped line is wrapped again.
 * Return: E_BLOCK_MOVED (ready to make), E_BLOCK_NOT_MOVED or E_BLOCK_NOMEM.
 */
static int e_blk_delete_prepare(WpeBlockOp *op, FENSTER *f, int rewrap)
{
 BUFFER *b = e_window_text(f);

 e_blk_op_begin(op, e_window_screen(f), b, b, rewrap ? E_BLK_KIND_REWRAP : 0);
 op->step = E_BUFFER_STEP_NEW;
 if (e_blk_is_empty(op->bv, &op->k))
  return(E_BLOCK_NOT_MOVED);
 op->middle = op->k.key - op->k.kay - 1;    /* they go with the first and the last line, in one splice */
 e_blk_cut_source(op);
 return(e_blk_op_state(op));
}

/**
 * e_blk_delete_as_rows - Delete the block of window @f over several lines
 * with the records every other key makes: the rows it replaced are kept,
 * with their breakpoints, so one Ctrl-U gives them back and marks the block
 * again, and one Ctrl-R deletes it again.  Made whole or not at all.
 * @rewrap: as e_blk_delete_prepare.
 * Return: E_BLOCK_MOVED, E_BLOCK_NOT_MOVED, or E_BLOCK_NOMEM with the text
 * as it was.
 */
static int e_blk_delete_as_rows(FENSTER *f, int rewrap)
{
 BUFFER *b = e_window_text(f);
 POINT cursor = b->b, end = e_window_screen(f)->mark_end;
 WpeMarkerCarry markers;
 WpeBlockOp op;
 int r, fault;

 e_buffer_step_begin(b);
 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BLOCK_MOVE);
 e_buffer_cursor_set(b, end.y, end.x);       /* Ctrl-U leaves the cursor behind the text it gives back */
 e_buffer_markers_carry_begin(b, &e_window_screen(f)->mark_begin, &end, NULL,
                              E_BUFFER_MARKERS_CLOSE_UP, &markers);
 r = e_blk_op_make(&op, e_blk_delete_prepare(&op, f, rewrap));
 if (r == E_BLOCK_MOVED)
 {
  e_buffer_markers_carry_end(b, &markers);
  e_blk_mark_source_left(&op);
  /* Ctrl-U marks the block again, the cursor behind it; Ctrl-R leaves the cursor where the text began */
  POINT left = b->b;

  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &end, &left);
 }
 else
  e_buffer_cursor_set(b, cursor.y, cursor.x);
 e_buffer_test_fault_leave(fault);
 e_buffer_step_end(b);
 return(r);
}


/**
 * e_blk_past_row - Does column @x of a line lie beyond a soft-wrapped row
 * of @len characters, for the end @which of a block?
 */
static int e_blk_past_row(int len, int x, int which)
{
 if (x > len)
  return(1);
 return(x == len && which == E_BLK_AT_START);
}

/**
 * e_blk_point_on_rows - Where column @x of the line that starts on row @y
 * of @b stands on the screen, once the line has wrapped onto the rows
 * below it.
 * @which: E_BLK_AT_START or E_BLK_AT_END.
 *
 * A block dropped near the end of a line as wide as the window makes the
 * line wrap before the block, so the block is marked on the row it is on:
 * Ctrl-U then takes back the copy, never the user's own characters.
 */
static POINT e_blk_point_on_rows(BUFFER *b, int y, int x, int which)
{
 POINT p;

 while (y + 1 < b->mxlines && wpe_row_byte(b, y, wpe_row_len(b, y)) == '\0' &&
        e_blk_past_row(wpe_row_len(b, y), x, which))
 {
  x -= wpe_row_len(b, y);
  y++;
 }
 p.x = x;
 p.y = y;
 return(p);
}

/**
 * e_blk_mark_chars_landed - Mark a block of @op->n characters where it
 * landed in a line, on the rows the line wrapped onto, the cursor at its
 * end.
 */
static void e_blk_mark_chars_landed(WpeBlockOp *op)
{
 int y = e_blk_landed_row(op);
 POINT begin = e_blk_point_on_rows(op->bz, y, op->mark_x, E_BLK_AT_START);
 POINT end = e_blk_point_on_rows(op->bz, y, op->mark_x + op->n, E_BLK_AT_END);

 e_buffer_block_set(op->bz, &begin, &end);
 e_buffer_cursor_from(op->bz, E_BUFFER_MARK_END);
}

/**
 * e_blk_mark_lines_landed - Mark a block of several lines where it landed,
 * its start in the line it starts in and its end in the line that holds
 * it, on the rows those lines wrapped onto; the cursor at its end.
 *
 * The undo record keeps these marks, so a block dropped into a line as
 * wide as the window is taken back exactly, wrap and all.
 */
static void e_blk_mark_lines_landed(WpeBlockOp *op)
{
 POINT begin = e_blk_point_on_rows(op->bz, e_blk_landed_row(op), op->mark_x,
                                   E_BLK_AT_START);
 POINT end = e_blk_point_on_rows(op->bz, e_blk_end_row(op), op->k.kex, E_BLK_AT_END);

 e_buffer_block_set(op->bz, &begin, &end);
 e_buffer_cursor_from(op->bz, E_BUFFER_MARK_END);
}

/**
 * e_blk_mark_lines_moved - A block of several lines moved: its old place
 * closes up, and it is marked where it landed with the cursor at its end.
 */
static void e_blk_mark_lines_moved(WpeBlockOp *op)
{
 e_blk_mark_source_left(op);
 e_blk_mark_lines_landed(op);
}

/**
 * e_blk_mark_chars_moved - A block inside one line moved: its old place
 * closes up, and it is marked where it landed.
 */
static void e_blk_mark_chars_moved(WpeBlockOp *op)
{
 e_blk_mark_source_left(op);
 e_blk_mark_chars_landed(op);
}

/**
 * e_blk_mark_shifted_left - After the text before the block went behind
 * it: the block starts where the cursor was, and the cursor is at its end,
 * as after every other move.
 */
static void e_blk_mark_shifted_left(WpeBlockOp *op)
{
 POINT begin = e_set_pnt(op->x, op->k.kay);
 POINT end = e_blk_point_on_rows(op->bv, op->k.key, op->k.kex, E_BLK_AT_END);

 e_buffer_block_set(op->bv, &begin, &end);
 e_buffer_cursor_from(op->bv, E_BUFFER_MARK_END);
}

/**
 * e_blk_mark_shifted_right - After the text behind the block went before
 * it: the block ends where the cursor was, and the cursor is at its end, on
 * the row that text is on now when the line wraps elsewhere without what left it.
 */
static void e_blk_mark_shifted_right(WpeBlockOp *op)
{
 POINT begin = e_blk_point_on_rows(op->bv, op->k.kay, op->k.kax + op->n, E_BLK_AT_START);
 POINT end = e_blk_point_on_rows(op->bv, op->k.key + op->wrapped - 1, op->k.kex, E_BLK_AT_END);

 e_buffer_block_set(op->bv, &begin, &end);
 e_buffer_cursor_from(op->bv, E_BUFFER_MARK_END);
}

/**
 * e_blk_mark_moved - Mark the block where a move put it, by the shape of
 * the move.
 */
static void e_blk_mark_moved(WpeBlockOp *op)
{
 if (op->shape == E_BLK_SHAPE_SHIFT_LEFT)
  e_blk_mark_shifted_left(op);
 else if (op->shape == E_BLK_SHAPE_SHIFT_RIGHT)
  e_blk_mark_shifted_right(op);
 else if (op->shape == E_BLK_SHAPE_LINES)
  e_blk_mark_lines_moved(op);
 else
  e_blk_mark_chars_moved(op);
}

/**
 * e_blk_settle - The splices of a move or a copy each wrapped their own
 * lines: fill the rows at their seams, as the file reader would.
 *
 * From the bottom up, so the rows of the ones above keep their numbers.  The
 * step of the command is open still, and its block marked.  Without memory
 * for it the rows stay as the splices left them; the text is right.
 */
static void e_blk_settle(WpeBlockOp *op)
{
 int first[E_BUFFER_TXN_SPLICES], last[E_BUFFER_TXN_SPLICES], n = 0, i, k, y;
 POINT at;

 for (i = 0; i < op->ndone; i++)
 {
  if (op->done[i].b != op->bz)
   continue;
  y = e_blk_row_since(op, op->bz, op->done[i].y, i + 1);
  for (k = n++; k > 0 && first[k - 1] < y; k--)
  {
   first[k] = first[k - 1];
   last[k] = last[k - 1];
  }
  first[k] = y;
  last[k] = y + op->done[i].n_ins - (op->done[i].n_ins > 0);
 }
 for (i = 0; i < n; i++)
  (void) e_wrap_settle(op->bz, first[i], last[i]);
 /* A block marked up to the start of a row takes its new end, and the cursor
    behind it, to the start of a row, also where the rows filled here end on it. */
 if (op->k.kex == 0)
 {
  SCHIRM *s = op->bz->f != NULL ? e_window_screen(op->bz->f) : NULL;

  if (s != NULL && s->mark_end.y >= 0)
  {
   at = e_blk_onto_byte(op->bz, s->mark_end);
   e_buffer_mark_set(op->bz, E_BUFFER_MARK_END, at.y, at.x);
  }
  at = e_blk_onto_byte(op->bz, op->bz->b);
  e_buffer_cursor_set(op->bz, at.y, at.x);
 }
}

/**
 * e_blk_show_moved - Show a move that was made: the block marked where it
 * landed, the rows at its seams filled, the colours of both buffers
 * recomputed, the window drawn.
 */
static void e_blk_show_moved(WpeBlockOp *op, FENSTER *f)
{
 e_blk_mark_moved(op);
 e_blk_settle(op);
 f->save = f->ed->maxchg + 1;
 sc_txt_1(op->bv->f);
 sc_txt_1(op->bz->f);
 e_cursor(f, 1);
 e_schirm(f, 1);
}

/**
 * e_blk_onto_byte - The place @p on the byte that stands there: the end of a
 * wrapped row is the start of the next.
 */
static POINT e_blk_onto_byte(BUFFER *b, POINT p)
{
 while (p.x >= wpe_row_len(b, p.y) && !wpe_row_ends_line(b, p.y) && wpe_row_has(b, p.y + 1))
 {
  p.y++;
  p.x = 0;
 }
 return(p);
}

/**
 * e_blk_byte_step - The byte of the text at @p, a line break one byte, and
 * @p behind it.
 */
static int e_blk_byte_step(BUFFER *b, POINT *p)
{
 *p = e_blk_onto_byte(b, *p);
 if (p->x < wpe_row_len(b, p->y))
  return(wpe_row_byte(b, p->y, p->x++));
 p->y++;
 p->x = 0;
 return(WPE_WR);
}

/** e_blk_point_before - Does place @p stand in front of place @q? */
static int e_blk_point_before(POINT p, POINT q)
{
 return(p.y < q.y || (p.y == q.y && p.x < q.x));
}

/** e_blk_same_place - Are @p and @q the same place of the text? */
static int e_blk_same_place(BUFFER *b, POINT p, POINT q)
{
 p = e_blk_onto_byte(b, p);
 q = e_blk_onto_byte(b, q);
 return(p.y == q.y && p.x == q.x);
}

/* What a move of a block changes (e_blk_move_changes). */
#define E_BLK_MOVE_NOTHING 0   /* not the text and nothing that stands on it */
#define E_BLK_MOVE_CARRIED 1   /* the text reads the same; a marker or a breakpoint goes along */
#define E_BLK_MOVE_TEXT    2   /* the text */

/**
 * e_blk_way_carries - Does a breakpoint or a marker stand on the text from
 * @first to @last that goes with it?  A marker goes with its character, a
 * breakpoint with its line, so inside one row only a marker does.
 */
static int e_blk_way_carries(BUFFER *b, POINT first, POINT last)
{
 int y;

 for (y = first.y; first.y != last.y && y <= last.y; y++)
  if (e_buffer_row_has_breakpoint(b, y))
   return(1);
 return(e_buffer_markers_between(b, first.y, first.x, last.y, last.x) != 0);
}

/**
 * e_blk_move_changes - What the prepared move of a block would change.
 * @landed: gets the two ends of the block where the move would put it, for
 * E_BLK_MOVE_NOTHING.
 *
 * Among equal text (blank lines moved among blank lines, a letter among the
 * same letters) the text reads the same after it.  With nothing of the
 * user's on the way there is then nothing for Ctrl-U to give back, and no
 * move is made; a marker or a breakpoint goes along, so with one the move is
 * a change.  A block dropped at its own end or start moves nothing at all.
 *
 * The block and the text it moves over change places; the text stays the
 * same when it reads the same from the place where the two meet, its first
 * part put behind its second.
 * Return: E_BLK_MOVE_TEXT, E_BLK_MOVE_CARRIED or E_BLK_MOVE_NOTHING.
 */
static int e_blk_move_changes(const WpeBlockOp *op, POINT landed[WPE_BLOCK_ENDS])
{
 BUFFER *b = op->bv;
 POINT begin = e_set_pnt(op->k.kax, op->k.kay), end = e_set_pnt(op->k.kex, op->k.key);
 POINT drop = e_set_pnt(op->x, op->y), first = drop, meet = begin, last = end, p, q;
 int down = e_blk_point_before(begin, drop);
 int i, n = 0, n_second = 0, block, skip = 0;

 if (op->bv != op->bz)
  return(E_BLK_MOVE_TEXT);
 landed[0] = begin;
 landed[1] = end;
 if (down)
 {
  first = begin;
  meet = end;
  last = drop;
 }
 if (e_blk_same_place(b, first, meet) || e_blk_same_place(b, meet, last))
  return(E_BLK_MOVE_NOTHING);
 /* byte by byte up to the first that differs, so a move over a long way costs nothing here */
 for (p = first, q = meet; !e_blk_same_place(b, p, last); n++)
 {
  if (n_second == 0 && e_blk_same_place(b, q, last))
  {
   q = first;
   n_second = n;
  }
  if (e_blk_byte_step(b, &p) != e_blk_byte_step(b, &q))
   return(E_BLK_MOVE_TEXT);
 }
 if (e_blk_way_carries(b, first, last))
  return(E_BLK_MOVE_CARRIED);
 block = n_second;
 if (down)
 {
  block = n - n_second;
  skip = n_second;
 }
 for (i = 0, p = first; i < skip; i++)
  e_blk_byte_step(b, &p);
 landed[0] = e_blk_onto_byte(b, p);
 for (i = 0; i < block; i++)
  e_blk_byte_step(b, &p);
 landed[1] = p;
 if (op->k.kex == 0)
  landed[1] = e_blk_onto_byte(b, p);
 return(E_BLK_MOVE_NOTHING);
}

/**
 * e_blk_show_kept - A move that leaves the text as it is: mark the block
 * where it would have landed, the cursor behind it, and take no Undo step.
 * An unused indent on the way is the user's now, as after any other move onto
 * its line: the next key does not take it off.
 */
static void e_blk_show_kept(FENSTER *f, const POINT landed[WPE_BLOCK_ENDS])
{
 BUFFER *b = e_window_text(f);

 e_buffer_block_set(b, &landed[0], &landed[1]);
 e_buffer_cursor_from(b, E_BUFFER_MARK_END);
 e_buffer_mark_unset(b, E_BUFFER_MARK_AUTO_INDENT);
 e_cursor(f, 1);
 e_schirm(f, 1);
}

/**
 * e_blk_move_as_rows - Move the block window @f marks to its cursor with the
 * records every other key makes: the copies of the lines go in with their
 * breakpoints and the originals leave, each half keeping the rows it
 * replaced, so one Ctrl-U gives the block back where it was and one Ctrl-R
 * moves it again, whatever rows the move made wrap.  Made whole or not at
 * all.
 * Return: E_BLOCK_MOVED, E_BLOCK_NOT_MOVED or E_BLOCK_NOMEM; it says
 * nothing itself.
 */
static int e_blk_move_as_rows(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 POINT end = e_window_screen(f)->mark_end, there, landed_at[WPE_BLOCK_ENDS];
 WpeMarkerCarry markers;
 WpeBlockOp op;
 int r, fault, prepared, changes = E_BLK_MOVE_TEXT;

 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BLOCK_MOVE);
 prepared = e_move_block_prepare(&op, b->b.x, b->b.y, b, b, E_BLK_KIND_ROWS);
 if (prepared == E_BLOCK_MOVED)
  changes = e_blk_move_changes(&op, landed_at);
 if (changes == E_BLK_MOVE_NOTHING)
 {
  e_buffer_txn_abort(&op.t);
  e_buffer_test_fault_leave(fault);
  e_blk_show_kept(f, landed_at);
  return(E_BLOCK_MOVED);
 }
 there = b->b;
 e_buffer_step_begin(b);
 if (changes == E_BLK_MOVE_CARRIED)
  e_buffer_step_keeps_same_text(b);
 e_buffer_markers_carry_begin(b, &e_window_screen(f)->mark_begin, &end, &there,
                              E_BUFFER_MARKERS_TRAVEL, &markers);
 r = e_blk_op_make(&op, prepared);
 if (r == E_BLOCK_MOVED)
 {
  POINT landed;

  e_buffer_markers_carry_end(b, &markers);

  e_blk_show_moved(&op, f);
  landed = b->b;
  /* Ctrl-U marks the block where it was, the cursor behind it; Ctrl-R marks it where it landed */
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &end, &landed);
 }
 e_buffer_test_fault_leave(fault);
 e_buffer_step_end(b);
 if (r == E_BLOCK_MOVED)
  f->save = b->cn->maxchg + 1;
 return(r);
}

/* What a copy or move of the last line, marked as a line, read of the text. */
typedef struct EBlkLastLine {
 POINT begin;       /* where the line begins */
 POINT drop;        /* the cursor, where it goes */
 int move;          /* 1: it moves there, 0: a copy does */
} EBlkLastLine;

/* Copy or move the last line of @b, whose row 0 is row @top of the user's text.
   A block of a whole line ends at the row below it: the last line gets such a
   row, empty, while the command runs. */
static void e_blk_last_line_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 const EBlkLastLine *p = plan;
 POINT begin = e_set_pnt(0, p->begin.y - top), below;
 WpeBlockOp op;
 int r;

 (void) s;
 if (e_buffer_row_below_last(b) != E_BUFFER_OK)
 {
  e_buffer_shell_refused(b);
  return;
 }
 below = e_set_pnt(0, b->mxlines - 1);
 e_buffer_block_set(b, &begin, &below);
 if (p->move)
  r = e_move_block_prepare(&op, p->drop.x, p->drop.y - top, b, b, E_BLK_KIND_ROWS);
 else
  r = e_copy_block_prepare(&op, p->drop.x, p->drop.y - top, b, b, E_BLK_KIND_ROWS);
 if (e_blk_op_make(&op, r) != E_BLOCK_MOVED)
 {
  e_buffer_shell_refused(b);
  return;
 }
 if (p->move)
  e_blk_mark_moved(&op);
 else
  e_blk_mark_copied(&op);
 e_blk_settle(&op);
 e_buffer_row_below_last_drop(b);
}

/* Do the rows from the cursor's to the last line, which begins at @begin, all
   read as that line, so that it moved there changes nothing? */
static int e_blk_last_line_repeats(BUFFER *b, const POINT *drop, const POINT *begin)
{
 int n = b->mxlines - begin->y, i, len, x, y;

 if (drop->x != 0 || wpe_row_is_continuation(b, drop->y) || (begin->y - drop->y) % n != 0 ||
     !wpe_row_ends_line(b, b->mxlines - 1))
  return(0);
 for (y = drop->y; y < begin->y; y++)
 {
  i = begin->y + (y - drop->y) % n;
  len = wpe_row_len(b, i);
  if (wpe_row_len(b, y) != len || wpe_row_ends_line(b, y) != wpe_row_ends_line(b, i))
   return(0);
  for (x = 0; x < len; x++)
   if (wpe_row_byte(b, y, x) != wpe_row_byte(b, i, x))
    return(0);
 }
 return(1);
}

/**
 * e_blk_last_line - Copy or move the last line of the text, marked with Ctrl-K L,
 * to the cursor of window @f.
 * @move: 1 for Ctrl-K V, 0 for Ctrl-K C.
 *
 * What the user gets: above another line it is a line, as every other line
 * marked that way is, though the text has no row below it for the block to end
 * at.  Made whole or not at all, and one Undo step.  With the cursor on the
 * line itself nothing happens, as inside any other block.
 */
static void e_blk_last_line(FENSTER *f, int move)
{
 BUFFER *b = e_window_text(f);
 POINT end = e_window_screen(f)->mark_end, before = b->b, after;
 WpeMarkerCarry markers;
 EBlkLastLine plan;
 const char *what = "the block copy";
 int point = E_BUFFER_FAULT_BLOCK_COPY;

 plan.begin = e_window_screen(f)->mark_begin;
 plan.drop = b->b;
 plan.move = move;
 if (plan.drop.y >= plan.begin.y)
  return;
 if (move && e_blk_last_line_repeats(b, &plan.drop, &plan.begin) &&
     !e_blk_way_carries(b, plan.drop, end))
 {
  POINT landed[WPE_BLOCK_ENDS] = { plan.drop, plan.drop };

  landed[1].y += b->mxlines - plan.begin.y;
  e_blk_show_kept(f, landed);
  return;
 }
 e_buffer_step_begin(b);
 if (move)
 {
  what = "the block move";
  point = E_BUFFER_FAULT_BLOCK_MOVE;
  before = end;                       /* Ctrl-U: the cursor behind the line, where it was */
  e_buffer_markers_carry_begin(b, &plan.begin, &end, &plan.drop, E_BUFFER_MARKERS_TRAVEL, &markers);
  markers.to++;                       /* the line break goes with the line */
 }
 else
  e_buffer_markers_carry_begin(b, NULL, NULL, &plan.drop, E_BUFFER_MARKERS_CLOSE_UP, &markers);
 if (e_edit_action_run(b, plan.drop.y, b->mxlines - 1, point, what, e_blk_last_line_pieces,
                       &plan) == E_BUFFER_OK)
 {
  e_buffer_markers_carry_end(b, &markers);
  after = b->b;
  if (e_buffer_step_pieces(b) > 0)
  {
   e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before, &after);
   f->save = b->cn->maxchg + 1;
  }
 }
 e_buffer_step_end(b);
 e_cursor(f, 1);
 e_schirm(f, 1);
}

/*   copy block within window   */
int e_blck_copy(FENSTER *f)
{
 BUFFER *b;
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_COPY));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 if (e_blk_refuse_unmarked(f))
  return(0);
 /* Block-Copy (Ctrl-K C / Block menu) duplicates the block at the cursor, which
    would edit the buffer -- impossible in a window closed to text changes (a
    read-only tool pane such as the AI chat / Messages output, or a window
    waiting for an assistant reply).  Rather than do nothing, treat it there as
    a clipboard copy, so the instinctive "Copy" pulls the selected text out
    like Edit > Copy does. */
 if (wpe_window_closed(f))
 {
  e_edt_copy_block(f);
  return(0);
 }
 if (e_buffer_block_is_last_line(b))
 {
  e_blk_last_line(f, 0);
  return(0);
 }
 i = e_copy_block_as_rows(b->b.x, b->b.y, b, b, f, 0);
 if (i == E_BLOCK_NOMEM)
  wpe_buffer_say_nomem(b, "the block copy");
 if (i != E_BLOCK_MOVED)
  return(0);
 sc_txt_2(f);
 f->save = b->cn->maxchg + 1;
 return(0);
}

/**
 * e_blk_copy_lands_inside - Would a copy land inside the block it copies?
 * A block of several lines may land at its own start or end; a block inside
 * one line anywhere but between its two ends.
 */
static int e_blk_copy_lands_inside(const WpeBlockOp *op, int x, int y)
{
 const WpeBlock *k = &op->k;

 if (op->bv != op->bz)
  return(0);
 if (k->kay == k->key)
  return(y == k->kay && x >= k->kax && x < k->kex);
 return((y > k->kay && y < k->key) || (y == k->kay && x >= k->kax) ||
        (y == k->key && x < k->kex));
}

/**
 * e_blk_copy_place_at_end - The cursor at the end of a wrapped row, where the
 * block ends at the start of the next: that is the block's end, where a copy
 * may land, though the row it shows on is the block's.  Name it so.
 */
static void e_blk_copy_place_at_end(const WpeBlockOp *op, int *x, int *y)
{
 const WpeBlock *k = &op->k;

 if (op->bv != op->bz || k->key <= k->kay || k->kex != 0 || *y != k->key - 1 ||
     *x < wpe_row_len(op->bv, *y) || wpe_row_ends_line(op->bv, *y))
  return;
 *y = k->key;
 *x = 0;
}

/**
 * e_blk_copy_middle - Add copies of the block's lines between its first
 * and its last, put in above line @row_to of the buffer it is copied to (as
 * the user sees it now).  A copy carries no breakpoint.
 */
static void e_blk_copy_middle(WpeBlockOp *op, int row_to)
{
 int m = op->k.key - op->k.kay - 1, y, landed;

 if (m <= 0)
  return;
 y = e_blk_row_now(op, op->bz, row_to);
 landed = e_buffer_txn_copy_lines(&op->t, op->bz, y, op->bv, op->k.kay + 1, m,
                                  op->step);
 if (landed >= 0)
  e_blk_note(op, op->bz, y, 0, landed);
}

/**
 * e_blk_copy_to_line_start - A block copied to column 0 of a line: its
 * first line's part goes above the line, then copies of the lines between,
 * and its last line's part joins the line's front, which keeps its
 * breakpoint.
 */
static void e_blk_copy_to_line_start(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];
 int at = e_blk_row_now(op, op->bz, op->y);

 parts[0] = e_blk_part(op->bv, k->kay, k->kax, WPE_BLK_TO_END);
 e_blk_put_parts_at(op, op->bz, at, 0, parts, 1);
 e_blk_set_landed(op, at);
 e_blk_copy_middle(op, op->y);
 e_blk_end_at_line_front(op);
}

/**
 * e_blk_copy_into_line - A block copied inside a line: the line keeps its
 * front and its breakpoint and takes the block's first line, copies of the
 * lines between follow, and the block's last line takes the rest of the
 * line.
 */
static void e_blk_copy_into_line(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 parts[0] = e_blk_part(op->bz, op->y, 0, op->x);
 parts[1] = e_blk_part(op->bv, k->kay, k->kax, WPE_BLK_TO_END);
 e_blk_set_landed(op, e_blk_put_parts(op, op->bz, op->y, 1, parts, 2));
 e_blk_copy_middle(op, op->y + 1);
 e_blk_end_into_line(op);
}

/**
 * e_blk_plan_chars_copy - Prepare the copy of a block inside one line: its
 * characters go in at the cursor, one line rewritten.
 */
static void e_blk_plan_chars_copy(WpeBlockOp *op)
{
 const WpeBlock *k = &op->k;
 WpeBufferPart parts[WPE_BLK_PARTS_MAX];

 op->shape = E_BLK_SHAPE_CHARS;
 op->n = k->kex - k->kax;
 op->mark_x = op->x;
 parts[0] = e_blk_part(op->bz, op->y, 0, op->x);
 parts[1] = e_blk_part(op->bv, k->kay, k->kax, k->kex);
 parts[2] = e_blk_part(op->bz, e_blk_rest_row(op), e_blk_rest_column(op), WPE_BLK_TO_END);
 e_blk_set_landed(op, e_blk_put_line(op, op->bz, op->y, e_blk_rest_row(op) - op->y + 1, parts,
                                     3, e_blk_rest_row(op)));
}

/**
 * e_blk_plan_copy - Prepare a block copy by the block's shape and the
 * place it is dropped at.
 */
static void e_blk_plan_copy(WpeBlockOp *op)
{
 op->shape = E_BLK_SHAPE_LINES;
 op->mark_x = op->x;
 if (op->k.kay == op->k.key)
  e_blk_plan_chars_copy(op);
 else if (op->x == 0 && !op->replacing && !e_blk_is_one_line(op))
  e_blk_copy_to_line_start(op);
 else
  e_blk_copy_into_line(op);
}

/**
 * e_copy_block_prepare - Check a block copy and prepare every splice of it;
 * nothing changes yet.
 * @x, @y: the cursor in @bd; @bs: the buffer whose window marks the block;
 * @bd: the buffer it is copied to; @kind: the undo record to reserve ('c'),
 * or 0.
 * Return: E_BLOCK_MOVED (ready to make), E_BLOCK_NOT_MOVED (nothing to
 * copy, the cursor is inside the block or not on a line) or E_BLOCK_NOMEM.
 */
static int e_copy_block_prepare(WpeBlockOp *op, int x, int y, BUFFER *bs, BUFFER *bd,
                                int kind)
{
 e_blk_op_begin(op, e_window_screen(bs->f), bs, bd, kind);
 e_blk_copy_place_at_end(op, &x, &y);
 if (e_blk_is_empty(op->bv, &op->k) || e_blk_copy_lands_inside(op, x, y))
  return(E_BLOCK_NOT_MOVED);
 e_blk_begin_on_its_row(op);
 op->y = y;
 op->x = e_blk_column_on_line(bd, x, y);
 if (op->x < 0)
  return(E_BLOCK_NOT_MOVED);
 e_blk_plan_copy(op);
 return(e_blk_op_state(op));
}

/**
 * e_blk_mark_copied - Mark the copy where it landed, the cursor at its end.
 */
static void e_blk_mark_copied(WpeBlockOp *op)
{
 if (op->shape == E_BLK_SHAPE_CHARS)
  e_blk_mark_chars_landed(op);
 else
  e_blk_mark_lines_landed(op);
}


/**
 * e_blk_copy_into_empty - Copy the block @bs's window marks into @bd, which
 * holds one empty line: how Copy fills the clipboard.
 *
 * Every line the copy builds is prepared before anything changes, so a copy
 * refused for want of memory leaves @bd as it was.  Nothing is recorded,
 * said or drawn here.
 * Return: E_BLOCK_MOVED, E_BLOCK_NOT_MOVED or E_BLOCK_NOMEM.
 */
static int e_blk_copy_into_empty(BUFFER *bs, BUFFER *bd)
{
 WpeBlockOp op;
 int r;

 e_blk_cover_begin(bs, bd);
 r = e_blk_op_make(&op, e_copy_block_prepare(&op, 0, 0, bs, bd, 0));
 e_blk_cover_end(bs, bd);
 return(r);
}

/**
 * e_copy_block_as_rows - Copy the block @bs's window marks to (@x, @y) of the
 * user's text @bd with the records every other key makes: the rows the copy
 * replaced are kept, with their breakpoints, so one Ctrl-U takes the copy
 * out and one Ctrl-R puts it in again, whatever the rows it made wrap to.
 * Made whole or not at all.
 * @f: the window the user works in.
 * Return: E_BLOCK_MOVED, E_BLOCK_NOT_MOVED or E_BLOCK_NOMEM; it says nothing
 * itself.
 */
static int e_copy_block_as_rows(int x, int y, BUFFER *bs, BUFFER *bd, FENSTER *f, int paste)
{
 POINT there;
 WpeMarkerCarry markers;
 WpeBlockOp op;
 int r, fault, prepared;

 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BLOCK_COPY);
 prepared = e_copy_block_prepare(&op, x, y, bs, bd, E_BLK_KIND_ROWS);
 there = e_set_pnt(op.x, op.y);
 e_buffer_step_begin(bd);
 e_buffer_markers_carry_begin(bd, NULL, NULL, &there, E_BUFFER_MARKERS_CLOSE_UP, &markers);
 r = e_blk_op_make(&op, prepared);
 if (r == E_BLOCK_MOVED)
 {
  e_buffer_markers_carry_end(bd, &markers);
  e_blk_mark_copied(&op);
  e_blk_settle(&op);
  if (paste)
   e_selection_end(f);      /* Selection mode: the pasted text is not selected, nor after Redo */
  /* Ctrl-U ends where the copy began with the block the user had (it brings back no
     text); Ctrl-R behind the copy, with it marked */
  POINT behind = bd->b;

  e_buffer_cursor_view_keep(bd, e_buffer_step_pieces(bd), &there, &behind);
 }
 e_buffer_test_fault_leave(fault);
 e_buffer_step_end(bd);
 if (r != E_BLOCK_MOVED)
  return(r);
 e_cursor(f, 1);
 e_schirm(f, 1);
 return(E_BLOCK_MOVED);
}

/**
 * e_paste_over_prepare - Prepare the copy of the clipboard block @bs over the
 * selection from @begin to @end of @bd, every splice of it; nothing changes yet.
 *
 * The selection's rows and the clipboard's lines are one splice list, so the
 * deletion and the insertion are made together or not at all.
 * Return: E_BLOCK_MOVED (ready to make), E_BLOCK_NOT_MOVED (the clipboard is
 * empty) or E_BLOCK_NOMEM.
 */
static int e_paste_over_prepare(WpeBlockOp *op, BUFFER *bs, BUFFER *bd, const POINT *begin,
                                const POINT *end)
{
 e_blk_op_begin(op, e_window_screen(bs->f), bs, bd, 0);
 e_blk_begin_on_its_row(op);
 op->step = E_BUFFER_STEP_NEW;
 if (e_blk_is_empty(op->bv, &op->k))
  return(E_BLOCK_NOT_MOVED);
 op->replacing = 1;
 op->sel_y = end->y;
 op->sel_x = end->x;
 op->y = begin->y;
 op->x = e_blk_column_on_line(bd, begin->x, begin->y);
 if (op->x < 0)
  return(E_BLOCK_NOT_MOVED);
 e_blk_plan_copy(op);
 return(e_blk_op_state(op));
}

/**
 * e_paste_over_selection - Paste the clipboard block @bs over the selection
 * of window @f, as one Undo step that is made whole or not at all.
 *
 * Paste in Selection mode with text selected replaces the selection, as in
 * other editors: one Ctrl-U gives back the text and the selection, and the
 * pasted text is not selected afterwards, so the next typed key goes after
 * it.  When memory runs out the text, cursor and selection stay as they
 * were.
 * Return: E_BLOCK_MOVED, E_BLOCK_NOT_MOVED or E_BLOCK_NOMEM; it says
 * nothing itself.
 */
static int e_paste_over_selection(FENSTER *f, BUFFER *bs, const POINT *begin, const POINT *end)
{
 BUFFER *bd = e_window_text(f);
 WpeMarkerCarry markers;
 WpeBlockOp op;
 int r, fault;

 e_buffer_step_begin(bd);
 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_REPLACE);
 e_buffer_markers_carry_begin(bd, begin, end, begin, E_BUFFER_MARKERS_CLOSE_UP, &markers);
 r = e_blk_op_make(&op, e_paste_over_prepare(&op, bs, bd, begin, end));
 if (r == E_BLOCK_MOVED)
 {
  e_buffer_markers_carry_end(bd, &markers);
  e_blk_mark_copied(&op);
  e_blk_settle(&op);
  e_selection_end(f);
  e_selection_redo_ends_here(f, e_buffer_step_pieces(bd));
  e_buffer_selection_block_keep(bd, e_buffer_step_pieces(bd));   /* Ctrl-U marks what was selected, all of it */
 }
 e_buffer_test_fault_leave(fault);
 e_buffer_step_end(bd);
 if (r != E_BLOCK_MOVED)
  return(r);
 e_cursor(f, 1);
 e_schirm(f, 1);
 return(E_BLOCK_MOVED);
}

/*   delete block marks   */
int e_blck_hide(FENSTER *f)
{
 POINT origin = e_set_pnt(0, 0);
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_HIDE));
 if (f == NULL)
  return(0);
 e_buffer_block_set(e_window_text(f), &origin, &origin);
 e_schirm(f, 1);
 return(0);
}

/*   mark begin of block   */
int e_blck_begin(FENSTER *f)
{
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_BEGIN));
 if (f == NULL) return(0);
 /* Modern (default): Begin Mark starts a FRESH, empty block at the cursor,
    so re-marking clears any stale end left over from a previous block (e.g.
    the destination marks of a just-completed Copy/Move) -- End Mark (^K K)
    then extends it.  WordStar mode (ED_BLOCK_WORDSTAR): begin and end are
    independent markers, so Begin Mark sets only the begin and leaves the end
    untouched (classic Borland behaviour).  Toggle in Options -> Editor. */
 if (e_opt_block_wordstar(f->ed->edopt))
  e_buffer_mark_from(e_window_text(f), E_BUFFER_MARK_BEGIN, E_BUFFER_POS_CURSOR);
 else
  e_buffer_block_open(e_window_text(f));
 e_schirm(f, 1);
 return(0);
}

/*           Set end of block   */
int e_blck_end(FENSTER *f)
{
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_END));
 if (f == NULL)
  return(0);
 e_buffer_mark_from(e_window_text(f), E_BUFFER_MARK_END, E_BUFFER_POS_CURSOR);
 e_schirm(f, 1);
 return(0);
}

/* goto begin of block   */
int e_blck_gt_beg(FENSTER *f)
{
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_GOTO_BEGIN));
 if (f == NULL)
  return(0);
 e_buffer_cursor_from(e_window_text(f), E_BUFFER_MARK_BEGIN);
 e_schirm(f, 1);
 return(0);
}

/*   goto end of block   */
int e_blck_gt_end(FENSTER *f)
{
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_GOTO_END));
 if (f == NULL)
  return(0);
 e_buffer_cursor_from(e_window_text(f), E_BUFFER_MARK_END);
 e_schirm(f, 1);
 return(0);
}

/*   mark text line in block   */
int e_blck_mrk_all(FENSTER *f)
{
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_ALL));
 if (f == NULL)
  return(0);
 e_buffer_block_all(e_window_text(f));
 e_schirm(f, 1);
 return(0);
}

/*   mark text line in block   */
int e_blck_mrk_line(FENSTER *f)
{
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_LINE));
 if (f == NULL)
  return(0);
 e_buffer_block_line(e_window_text(f));
 e_schirm(f, 1);
 return(0);
}

/**
 * e_blck_mrk_word - Block > MarK Word: mark the word under the cursor.
 * @f: the window the menu was opened from.
 *
 * Marks the letters and digits around the cursor as the block, the same
 * word Ctrl-D selects with the Modern keys, so a user of the menu and a
 * user of the key end with the same marked text.
 * Return: 0.
 */
int e_blck_mrk_word(FENSTER *f)
{
 int i;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_SELECT_WORD));
 if (f == NULL)
  return(0);
 e_select_word_at_cursor(e_window_text(f));
 e_schirm(f, 1);
 return(0);
}

/*	block: up- or downcase
mode=0 every character downcase
mode=1 every character upcase
mode=2 first character in each word upcase
mode=3 first character in each line upcase   */
/**
 * e_case_starts - Does a word (E_CASE_WORDS) or a line (E_CASE_LINE) start at
 * byte @x of row @y?  The start of a row that goes on with the line above is
 * neither in itself: what is before it is the end of that row.
 */
static int e_case_starts(BUFFER *b, int y, int x, int mode)
{
 if (x == 0 && wpe_row_is_continuation(b, y))
 {
  if (mode == E_CASE_LINE)
   return(0);
  y--;
  x = wpe_row_len(b, y);
 }
 if (x == 0)
  return(1);
 return(mode == E_CASE_WORDS && (wpe_row_byte(b, y, x - 1) == ' ' || wpe_row_byte(b, y, x - 1) == '\t'));
}

/**
 * e_case_line_changed - A copy of row @y of @b with the part the block
 * covers changed to case @mode.
 * @screen: the window's screen (its block); @lines: the copies being made,
 * @i: the one that receives this row's copy.
 * Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
static int e_case_line_changed(BUFFER *b, SCHIRM *screen, int y, int mode,
                               STRING *lines, int i)
{
 int x, x_begin = 0, x_end = wpe_row_len(b, y);

 if (e_buffer_row_copy(b, y, &lines[i]) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 if (y == screen->mark_begin.y)
  x_begin = screen->mark_begin.x;
 if (y == screen->mark_end.y)
  x_end = screen->mark_end.x;
 if (x_end > lines[i].len)
  x_end = lines[i].len;
 for (x = x_begin; x < x_end; )
  if (mode == E_CASE_DOWN || mode == E_CASE_UP || e_case_starts(b, y, x, mode))
   x += wpe_letter_change(lines[i].s + x, lines[i].len - x, mode != E_CASE_DOWN);
  else
   x++;
 return(E_BUFFER_OK);
}

/**
 * e_case_lines_changed - Copies of the block's rows with the case changed.
 * Return: the @n copies, or NULL when memory ran out.
 */
static STRING *e_case_lines_changed(BUFFER *b, SCHIRM *screen, int n, int mode)
{
 STRING *lines = MALLOC(n * sizeof(STRING));
 int i;

 if (lines == NULL)
  return(NULL);
 for (i = 0; i < n; i++)
  if (e_case_line_changed(b, screen, screen->mark_begin.y + i, mode, lines, i) != E_BUFFER_OK)
  {
   e_buffer_lines_free(lines, i);
   return(NULL);
  }
 return(lines);
}

/**
 * e_case_step_keep - A Change Case made @pieces records of the open step.
 *
 * What the user gets: the autosave is due, as after every block command, and
 * Ctrl-U and Ctrl-R put the cursor and the block where they stood at the
 * command.  A text that was in that case already made no record, and nothing
 * is due.
 */
static void e_case_step_keep(FENSTER *f, int pieces)
{
 BUFFER *b = e_window_text(f);
 POINT at = b->b;

 if (pieces <= 0)
  return;
 e_buffer_cursor_view_keep(b, pieces, &at, &at);
 f->save = b->cn->maxchg + 1;
}

/*	block: up- or downcase (mode: E_CASE_DOWN, E_CASE_UP, E_CASE_WORDS,
	E_CASE_LINE).  The rows change in place, so their breakpoints and the
	block stay; one Ctrl-U gives the old text back. */
int e_blck_changecase(FENSTER *f, int mode)
{
 BUFFER *b;
 SCHIRM *screen;
 STRING *lines;
 int i, n, r;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_CASE));
 if (f == NULL) return(0);
 b = e_window_text(f);
 screen = e_window_screen(f);
 n = screen->mark_end.y - screen->mark_begin.y + 1;
 if (screen->mark_begin.y < 0 || n <= 0 || screen->mark_end.y >= b->mxlines)
  return(0);
 if ((lines = e_case_lines_changed(b, screen, n, mode)) == NULL)
 {
  wpe_buffer_say_nomem(b, "the case change");
  return(0);
 }
 e_buffer_step_begin(b);
 r = e_buffer_splice(b, screen->mark_begin.y, n, lines, n, NULL, 0, E_BUFFER_STEP_NEW);
 e_case_step_keep(f, e_buffer_step_pieces(b));
 e_buffer_step_end(b);
 if (r != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, n);
  if (r == E_BUFFER_NOMEM)
   wpe_buffer_say_nomem(b, "the case change");
  return(0);
 }
 FREE(lines);
 e_schirm(f, 1);
 return 0;
}

int e_changecase_dialog(FENSTER *f)
{
 static int b_sw = 0;
 int ret;
 W_OPTSTR *o;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_CASE));
 if (f == NULL || e_blk_refuse_unmarked(f))
  return(0);
 o = e_init_opt_kst(f);
 if (!o) return(-1);
 o->xa = 21;
 o->xe = 52;
 o->ya = 4;
 o->ye = 15;

 o->bgsw = AltO;
 o->name = "Change Case";
 o->crsw = AltO;
 e_add_txtstr(4, 2, "Which mode:", o);

 e_add_pswstr(1, 5, 3, 0, AltD, 0, "Downcase          ", o);
 e_add_pswstr(0, 5, 4, 0, AltU, b_sw & 1, "Upcase            ", o);
 e_add_pswstr(0, 5, 5, 0, AltH, b_sw & 2, "Headline          ", o);
 e_add_pswstr(0, 5, 6, 0, AltE, b_sw & 3, "First character   ", o);

 e_add_bttstr(7, 9, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(18, 9, -1, WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst(o);

 if (ret != WPE_ESC)
  e_blck_changecase(f,o->pstr[0]->num);
 freeostr(o);
 return 0;
}

/**
 * e_unindent_blanks - The blanks Ctrl-K U may put back on one row.
 * @tabn: the tab width (Tabstops).
 *
 * A shift to the left takes Tabstops / 2 columns; when the last thing it
 * takes is a tab, the tab may have held up to one tab's width more than
 * that, and those columns come back as blanks so the line moves exactly
 * Tabstops / 2 to the left.  The string holds a whole tab's width of
 * blanks, so they are always blanks and never what lies past it.
 * Return: the string (the caller frees it), or NULL when memory ran out.
 */
static char *e_unindent_blanks(int tabn)
{
 char *blanks = MALLOC((tabn + 1) * sizeof(char));

 if (blanks == NULL)
  return(NULL);
 memset(blanks, ' ', tabn);
 blanks[tabn] = '\0';
 return(blanks);
}

/* What Ctrl-K I and U hand their pieces: the blanks one line moves by. */
typedef struct {
 char *blanks;     /* @n blanks */
 int n;            /* Tabstops / 2 */
 int tabn;         /* Tabstops */
} EShift;

/**
 * e_shift_first_row - The first line Ctrl-K I or U moves: the block's first
 * row, or the row below it when the block starts inside that row.
 */
static int e_shift_first_row(SCHIRM *s)
{
 if (s->mark_begin.x > 0)
  return(s->mark_begin.y + 1);
 return(s->mark_begin.y);
}

/**
 * e_shift_last_row - The last line Ctrl-K I or U moves: the block's last
 * row, or the row above it when the block ends at the start of that row.
 *
 * Before the first row (a block inside one row) there is no line to move,
 * and nothing is begun.
 */
static int e_shift_last_row(SCHIRM *s)
{
 if (s->mark_end.x > 0)
  return(s->mark_end.y);
 return(s->mark_end.y - 1);
}

/**
 * e_shift_right_pieces - Put the blanks of @plan in front of the first
 * character of every line of the block of @s.
 *
 * The lines are read from the block as the pieces leave it: a line that
 * wraps moves the end of the block down with it, as on the user's text.  A
 * row that goes on with the line of the row above holds no indent: blanks
 * there would come into the middle of the user's line.
 */
static void e_shift_right_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 EShift *sh = plan;
 int i, j;

 for (i = e_shift_first_row(s); i <= e_shift_last_row(s); i++)
 {
  if (wpe_row_is_continuation(b, i))
   continue;
  for (j = 0; j < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, j)); j++)
   ;                              /* a row of blanks stops at its end, before its line break */
  if (sh->n > 0)                 /* Tabstops 1 shifts no column: no change, no cursor move */
   e_ins_nchar(b, s, (unsigned char *)sh->blanks, j, i, sh->n);
  if (i == s->mark_begin.y)
   e_buffer_mark_carry(b, E_BUFFER_MARK_BEGIN, i, 0);
 }
}

/**
 * e_shift_left_pieces - Take Tabstops / 2 columns of indent from every line
 * of the block of @s; a tab that spans more gives back blanks for the rest.
 * The blanks a row that goes on with the line above starts with are text of
 * that line, not its indent, and stay.
 */
static void e_shift_left_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 EShift *sh = plan;
 int n = sh->n, i, j, k, l, m, nn;
 unsigned on_blanks;

 for (i = e_shift_first_row(s); i <= e_shift_last_row(s); i++)
 {
  if (wpe_row_is_continuation(b, i))
   continue;
  for(j = 0; j < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, j)); j++);
  for(l = j - 1, k = 0; l >= 0 && k < n; l--)
  {
   if(wpe_row_byte(b, i, l) == ' ') k++;
   else if(wpe_row_byte(b, i, l) == '\t')
   {
    for(nn = m = 0; m < l; m++)
    {
     if(wpe_row_byte(b, i, m) == ' ') nn++;
     else if(wpe_row_byte(b, i, m) == '\t')
     nn += sh->tabn - (nn % sh->tabn);
    }
    k += sh->tabn - (nn % sh->tabn);
   }
  }
  l = j - l - 1;
  if(l > 0)
  {
   nn = s->mark_begin.x;
   on_blanks = e_buffer_markers_between(b, i, j - l, i, j);
   e_del_nchar(b, s, j - l, i, l);
   if (k > n) e_ins_nchar(b, s, (unsigned char *)sh->blanks, j-l, i, k-n);
   e_buffer_markers_put_at(b, on_blanks, i, j - l);   /* the first of what stands for the blanks that went */
   e_buffer_mark_carry(b, E_BUFFER_MARK_BEGIN, s->mark_begin.y, nn);
  }
 }
}

/**
 * e_blck_to_left - Ctrl-K U: move every line of the block Tabstops / 2
 * columns to the left.
 * @f: the window the command came from.
 *
 * The lines are one action: one Ctrl-U gives the whole block back as it
 * was, one Ctrl-R shifts it again, however many lines it holds and whatever
 * Num. Undo is.
 * Return: 0.
 */
int e_blck_to_left(FENSTER *f)
{
 f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_UNINDENT));
 if (f != NULL)
  e_blck_shift_left(f);
 return(0);
}

/* The cursor before the lines of a block are shifted, and what is needed to find
   its character again afterwards. */
typedef struct {
 int above;            /* it stands above the shifted lines */
 int below;            /* it stands below them */
 int rows;             /* rows of the text before the shift */
 POINT at;
 ECursorInLine in_line;
} EShiftCursor;

/** e_shift_cursor_note - Note the cursor of @b before the lines of rows @first to @last are shifted. */
static void e_shift_cursor_note(BUFFER *b, int first, int last, EShiftCursor *c)
{
 c->at = b->b;
 c->above = (last < first || b->b.y < wpe_line_first_row(b, first));
 c->below = (!c->above && b->b.y > wpe_line_last_row(b, last));
 c->rows = b->mxlines;
 e_cursor_in_line_note(b, &c->in_line);
}

/**
 * e_shift_cursor_back - Put the cursor back on its character once the lines are
 * shifted: with its row when its line is not one of them.
 */
static void e_shift_cursor_back(BUFFER *b, const EShiftCursor *c)
{
 if (c->above)
  e_buffer_cursor_set(b, c->at.y, c->at.x);
 else if (c->below)
  e_buffer_cursor_set(b, c->at.y + b->mxlines - c->rows, c->at.x);
 else
  e_cursor_in_line_keep(b, &c->in_line);
}

/**
 * e_shift_run - Shift the lines of the block of window @f by @pieces, as one
 * Undo step that is made whole or not at all.
 * @what: the change in the user's words, for the status row when it is refused.
 *
 * It is one command on lines for the user, however many pieces it is made of:
 * one Ctrl-U gives back the lines, the block and the cursor as they were, one
 * Ctrl-R as the command left them.
 *
 * The cursor stays on its character, in the block, above it or below it, also
 * when the lines take more rows or fewer: the pieces work on a copy of the
 * block's rows and leave their own cursor there.
 * Return: E_BUFFER_OK, or why the lines are as they were (told already).
 */
static int e_shift_run(FENSTER *f, EEditPieces pieces, const char *what, EShift *shift)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 POINT before = b->b, after;
 EShiftCursor cursor;
 int r;

 e_shift_cursor_note(b, e_shift_first_row(s), e_shift_last_row(s), &cursor);
 e_buffer_step_begin(b);
 r = e_edit_action_run(b, e_shift_first_row(s), e_shift_last_row(s), E_BUFFER_FAULT_SHIFT, what,
                       pieces, shift);
 if (r == E_BUFFER_OK)
 {
  e_shift_cursor_back(b, &cursor);
  after = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before, &after);
 }
 e_buffer_step_end(b);
 return(r);
}

/**
 * e_blck_shift_left - What Ctrl-K U does, with its result: Shift-Tab, which
 * marks a line of its own for it, gives the user's block back as it was when
 * the shift was refused.
 * @f: a text window the user may change: the command has asked.
 * Return: E_BUFFER_OK, or why the lines are as they were (told already).
 */
int e_blck_shift_left(FENSTER *f)
{
 int n, r;
 char *tstr;
 EShift shift;

 n = f->ed->tabn / 2;
 if (e_blk_refuse_unmarked(f))
  return(E_BUFFER_RANGE);
 tstr = e_unindent_blanks(f->ed->tabn);
 if (tstr == NULL)
 {
  wpe_buffer_say_nomem(e_window_text(f), "the shift to the left");
  return(E_BUFFER_NOMEM);
 }
 shift.blanks = tstr;
 shift.n = n;
 shift.tabn = f->ed->tabn;
 r = e_shift_run(f, e_shift_left_pieces, "the shift to the left", &shift);
 FREE(tstr);
 e_schirm(f, 1);
 return(r);
}

/**
 * e_blck_to_right - Ctrl-K I: move every line of the block Tabstops / 2
 * columns to the right.
 * @f: the window the command came from.
 *
 * The lines are one action: one Ctrl-U gives the whole block back as it
 * was, one Ctrl-R shifts it again, however many lines it holds and whatever
 * Num. Undo is.
 * Return: 0.
 */
int e_blck_to_right(FENSTER *f)
{
 int n, i;
 char *tstr;
 EShift shift;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_INDENT));
 if (f == NULL)
  return(0);
 n = f->ed->tabn / 2;
 if (e_blk_refuse_unmarked(f))
  return(0);
 tstr = MALLOC((n+1)*sizeof(char));
 for (i = 0; i < n; i++)
  tstr[i] = ' ';
 tstr[n] = '\0';
 shift.blanks = tstr;
 shift.n = n;
 shift.tabn = f->ed->tabn;
 e_shift_run(f, e_shift_right_pieces, "the shift to the right", &shift);
 FREE(tstr);
 e_schirm(f, 1);
 return(0);
}

/*            Read block from file   */
int e_blck_read(FENSTER *f)
{
 f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_READ));
 if (f == NULL)
  return(WPE_ESC);
 WpeCreateFileManager(1, f->ed, "");
 f->save = f->ed->maxchg + 1;
 return(0);
}

/*   write block to file   */
int e_blck_write(FENSTER *f)
{
 FENSTER *text = e_blk_text_window(f, wpe_action_name(WPE_ACT_BLOCK_WRITE));

 if (text == NULL || e_blk_refuse_unmarked(text))
  return(0);
 WpeCreateFileManager(2, f->ed, "");
 return(0);
}

/**
 * e_find_say_not_found - Tell the user the search found nothing: "String
 * not found", or, when the Find text is a regular expression that does not
 * compile, the compiler's words for it.
 *
 * A mistyped expression is then told apart from a text that is not there.
 */
static void e_find_say_not_found(FENSTER *f)
{
 const char *why = wpe_rowfind_error();

 if (why != NULL)
  e_message(0, (char *)why, f);
 else
  e_message(0, e_msg[ERR_GETSTRING], f);
}

static void e_find_step_off_turned_hit(BUFFER *b, const FIND *fd);

/**
 * e_search_on - Go to the next hit of the search in the text window @f and
 * show it, or say that there is none.
 * Return: 1 when a hit was found.
 */
static int e_search_on(FENSTER *f)
{
 SCHIRM *s = e_window_screen(f);
 BUFFER *b = e_window_text(f);
 FIND *fd = &(f->ed->fd);
 int row;

 e_find_step_off_turned_hit(b, fd);
 if (e_find_next(b, s, fd))
 {
  if (!(fd->sw & 1))
  {
   row = s->fa.y;
   e_cursor(f, 1);
   e_buffer_find_mark_restore(b, row);
   e_schirm(f, 1);
  }
  return(1);
 }
 if (!(fd->sw & 1))
  e_find_say_not_found(f);
 return(0);
}

/* fd->sw: the search runs back from the cursor (Back from Cursor). */
#define E_FIND_BACKWARDS 4
/* fd->sw: the scope is the block (Selected Text). */
#define E_FIND_SELECTED 8

/**
 * e_rep_search - Search again: repeat the last search from the cursor.
 *
 * A search in Selected Text with no block marked any more says so and leaves
 * the cursor, and never looks through the rest of the text instead.
 * Return: 1 when a hit was found.
 */
int e_rep_search(FENSTER *f)
{
 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_SEARCH_AGAIN));
 if (f == NULL || ((f->ed->fd.sw & E_FIND_SELECTED) && e_blk_refuse_unmarked(f)))
  return(0);
 return(e_search_on(f));
}

/**
 * e_find_scope_end - The last row a search looks at.
 *
 * The end of the text, or of the block for Selected Text, going forward; the
 * start of either going back.
 */
static int e_find_scope_end(BUFFER *b, SCHIRM *s, const FIND *fd)
{
 int backward = (fd->sw & E_FIND_BACKWARDS) != 0;

 if (fd->sw & E_FIND_SELECTED)
  return(backward ? s->mark_begin.y : s->mark_end.y);
 return(backward ? 0 : b->mxlines - 1);
}

/**
 * e_find_row_kind - What row @j is in its line: a line longer than Max.
 * Columns is several rows, and `^` and `$` belong to the line.
 * Return: WPE_ROW_STARTS_LINE and WPE_ROW_ENDS_LINE as they hold.
 */
static unsigned e_find_row_kind(BUFFER *b, int j)
{
 unsigned kind = 0;

 if (j == 0 || wpe_row_ends_line(b, j - 1))
  kind |= WPE_ROW_STARTS_LINE;
 if (wpe_row_ends_line(b, j) || j == b->mxlines - 1)
  kind |= WPE_ROW_ENDS_LINE;
 return(kind);
}

/**
 * e_find_cursor_place - The cursor as a place in the text: the end of a row
 * that goes on in the next is the start of that next row.
 * @y, @x: receive the row and column.
 *
 * Search Again and Replace compare it with where the last hit left the
 * cursor, so a rewrap that moved the cursor from one name of a place to the
 * other still stands on it.
 */
static void e_find_cursor_place(BUFFER *b, int *y, int *x)
{
 *y = b->b.y;
 *x = b->b.x;
 wpe_rowfind_text_place(y, x, wpe_row_len(b, *y), e_find_row_kind(b, *y));
}

/**
 * e_find_note_resume - Remember where the cursor stands, after a hit or a
 * replacement, as the place the next search goes on from.
 *
 * A zero-width hit (`^`, `$`, `x*`) is found once per place: the search that
 * goes on from the place the last one left the cursor at does not find it
 * again, so Search Again and Change All move on.
 */
static void e_find_note_resume(BUFFER *b, int backward)
{
 int y, x;

 e_find_cursor_place(b, &y, &x);
 wpe_rowfind_note_resume(y, x, backward != 0);
}

/**
 * e_find_resume_check - Forget "the search goes on from a hit" once the
 * cursor has left the place the last hit or replacement put it at.
 * @b: the buffer of the window the next key goes to.
 *
 * Run before each key is read.  A user who moves away from a hit and comes
 * back to its place finds an empty hit there again, as a first search
 * would; only a cursor that has stood on the place since the hit goes on
 * past it.
 */
void e_find_resume_check(BUFFER *b)
{
 int y, x;

 e_find_cursor_place(b, &y, &x);
 if (!wpe_rowfind_resumes_at(y, x, 0) && !wpe_rowfind_resumes_at(y, x, 1))
  wpe_rowfind_forget_resume();
}

/**
 * e_find_goes_on - Does a search from the cursor go on from a hit?
 * Return: 1 when the cursor stands where the last hit or replacement left it.
 */
static int e_find_goes_on(BUFFER *b, const FIND *fd)
{
 int y, x;

 e_find_cursor_place(b, &y, &x);
 return(wpe_rowfind_resumes_at(y, x, (fd->sw & E_FIND_BACKWARDS) != 0));
}

/**
 * e_find_step_off_turned_hit - When the search turns round, put the cursor on
 * the other side of the last hit.
 * @b: the buffer; @fd: the search, in the direction it is about to go.
 *
 * A search leaves the cursor behind the hit it found (in front of it
 * searching back).  When the next search goes the other way, from there it
 * would find the same hit again, so the cursor first goes to the hit's other
 * end.  This is what makes Find next after Find previous (and the reverse)
 * reach the next match at once.  An empty hit (`^`, `$`) has both ends in one
 * place, so the search is told that it goes on from a hit there and passes it.
 * Nothing happens when the last hit was found in the same direction, or when
 * the cursor was moved since the hit.
 */
static void e_find_step_off_turned_hit(BUFFER *b, const FIND *fd)
{
 FIND last = *fd;
 int going_back = (fd->sw & E_FIND_BACKWARDS) != 0;
 int line, off;
 POINT at;

 last.sw ^= E_FIND_BACKWARDS;      /* the direction the hit was found in */
 if (!e_find_goes_on(b, &last))
  return;
 at = b->b;
 line = e_buffer_line_place(b, &at, &off);
 if (going_back && off < fd->sn)
  return;
 e_buffer_line_point(b, line, going_back ? off - fd->sn : off + fd->sn, &at);
 e_buffer_cursor_set(b, at.y, at.x);
 e_find_note_resume(b, going_back);
}

/**
 * e_rep_search_previous - Find previous: repeat the last search in the
 * opposite direction.
 * @f: the window.
 *
 * What the user gets: after Find (or Find next) found a match, one key goes
 * back to the match before it, as in VS Code, and the search direction the
 * Find dialog chose is left as it was, so the next Find next goes on the way
 * it always did.
 * Return: 1 when a match was found, else 0.
 */
int e_rep_search_previous(FENSTER *f)
{
 FIND *fd = &(f->ed->fd);
 int chosen = fd->sw;
 int found;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_SEARCH_PREVIOUS));
 if (f == NULL)
  return(0);
 fd->sw ^= E_FIND_BACKWARDS;
 found = e_rep_search(f);
 fd->sw = chosen;
 return(found);
}

/** e_find_line_first - The first row of the line that row @y is in. */
static int e_find_line_first(BUFFER *b, int y)
{
 while (!(e_find_row_kind(b, y) & WPE_ROW_STARTS_LINE))
  y--;
 return(y);
}

/** e_find_line_last - The last row of the line that row @y is in. */
static int e_find_line_last(BUFFER *b, int y)
{
 while (!(e_find_row_kind(b, y) & WPE_ROW_ENDS_LINE))
  y++;
 return(y);
}

/**
 * e_find_line_off - How many bytes of the line that starts at row @first stand
 * in front of column @x of row @y; -1 when row @y is not one of @first to
 * @last.
 */
static int e_find_line_off(BUFFER *b, int first, int last, int y, int x)
{
 int i;

 if (y < first || y > last)
  return(-1);
 for (i = first; i < y; i++)
  x += wpe_row_len(b, i);
 return(x);
}

/**
 * e_find_line_copy - The line on rows @first to @last, @len bytes, as one run
 * with the byte behind it readable.
 * Return: the copy, the caller's to free, or NULL without memory.
 */
static unsigned char *e_find_line_copy(BUFFER *b, int first, int last, int len)
{
 unsigned char *text = malloc((size_t)len + 1);
 int y, n, off = 0;

 if (text == NULL)
  return(NULL);
 for (y = first; y <= last; y++, off += n)
 {
  n = wpe_row_len(b, y);
  (void)wpe_row_copy(b, y, 0, text + off, n);
 }
 text[len] = wpe_row_ends_line(b, last) ? WPE_WR : '\0';
 return(text);
}

/* The line a Replace that goes back is at work on, as it stood before the
   first replacement on it.  What stands before the cursor is still that text,
   and what the hits there are is decided by the whole of it, as Change All
   decides it: the text put in behind a hit never makes it longer, or none. */
static struct {
 const BUFFER *b;
 int first;             /* the row the line starts on */
 unsigned char *text;   /* NULL: no line is held */
 int len;
} g_back_line;

/** e_back_line_drop - Hold no line any more: the Replace is over. */
static void e_back_line_drop(void)
{
 free(g_back_line.text);
 g_back_line.text = NULL;
}

/**
 * e_back_line_serves - Is the line held the one that starts on row @first of
 * @b, with its first @upto bytes still as they stood?
 */
static int e_back_line_serves(BUFFER *b, int first, int upto)
{
 const unsigned char *text = g_back_line.text;
 int y, n;

 if (text == NULL || g_back_line.b != b || g_back_line.first != first || upto > g_back_line.len)
  return(0);
 for (y = first; upto > 0; y++)
 {
  n = wpe_row_len(b, y);
  if (n > upto)
   n = upto;
  if (memcmp(wpe_row_bytes(b, y, NULL), text, (size_t)n) != 0)
   return(0);
  text += n;
  upto -= n;
  if (upto > 0 && wpe_row_ends_line(b, y))
   return(0);
 }
 return(1);
}

/**
 * e_back_line_hold - Before the @n bytes at column @x of row @y are replaced
 * going back, hold their line as it stands, or go on holding it as it stood.
 * Return: 1, or 0 without memory, which is said.
 */
static int e_back_line_hold(BUFFER *b, int x, int y, int n)
{
 POINT at = e_set_pnt(x, y);
 int off, first = e_buffer_line_place(b, &at, &off), last;

 if (e_back_line_serves(b, first, off + n))
  return(1);
 e_back_line_drop();
 last = e_find_line_last(b, first);
 g_back_line.b = b;
 g_back_line.first = first;
 g_back_line.len = e_find_line_off(b, first, last, last, wpe_row_len(b, last));
 g_back_line.text = e_find_line_copy(b, first, last, g_back_line.len);
 if (g_back_line.text != NULL)
  return(1);
 wpe_buffer_say_nomem(b, "the replacement");
 return(0);
}

/**
 * e_find_text_search - Ask the row search about a whole line of @len bytes at
 * @text, in the direction @fd says.  @scope, @cur, @how, @hit and the return:
 * as for e_find_line_search.
 */
static int e_find_text_search(const FIND *fd, const unsigned char *text, int len,
                              const WpeRowHit *scope, int cur, unsigned how, WpeRowHit *hit)
{
 const unsigned kind = WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE;
 int from = scope->so, to = scope->eo;

 if (fd->sw & E_FIND_BACKWARDS)
 {
  if (cur >= 0)
   to = cur;
  return(wpe_rowfind_row_back(fd, text, len, kind, scope, to, how, hit));
 }
 if (cur >= 0)
  from = cur;
 return(wpe_rowfind_row(fd, text, len, kind, from, to, how, hit));
}

/**
 * e_find_line_search - Ask the row search about the line on rows @first to
 * @last, @len bytes, as one run with the byte behind it readable.  A line on
 * one row is searched where it stands, a longer one in a copy.
 * @scope: the bytes of the line a hit must lie in.
 * @cur: where the search starts, in bytes of the line, or -1 when it comes
 * from another line; @how, @hit: as for wpe_rowfind_row.
 * Return: as wpe_rowfind_row, and -1 without memory, which is said.
 */
static int e_find_line_search(BUFFER *b, const FIND *fd, int first, int last, int len,
                              const WpeRowHit *scope, int cur, unsigned how, WpeRowHit *hit)
{
 unsigned char *text;
 int rc;

 if ((fd->sw & E_FIND_BACKWARDS) && cur >= 0 && e_back_line_serves(b, first, cur))
  return(e_find_text_search(fd, g_back_line.text, g_back_line.len, scope, cur, how, hit));
 if (first == last)
  return(e_find_text_search(fd, wpe_row_bytes(b, first, NULL), len, scope, cur, how, hit));
 if ((text = e_find_line_copy(b, first, last, len)) == NULL)
 {
  wpe_buffer_say_nomem(b, "the search");
  return(-1);
 }
 rc = e_find_text_search(fd, text, len, scope, cur, how, hit);
 free(text);
 return(rc);
}

/* An occurrence: where it starts, where it ends (behind its last byte, on that byte's row) and its bytes. */
typedef struct {
 POINT at;
 POINT end;
 int n;
 int past_start;   /* looked for behind another hit (FIND.past_start) */
} EFindHit;

/** e_find_places - Name the @n bytes that start @off bytes into the line that starts at row @line. */
static void e_find_places(BUFFER *b, int line, int off, int n, EFindHit *hit)
{
 e_buffer_line_point(b, line, off, &hit->at);
 hit->end = hit->at;
 hit->n = n;
 if (n <= 0)
  return;
 e_buffer_line_point(b, line, off + n - 1, &hit->end);
 hit->end.x++;
}

/**
 * e_find_line_scope - The part of the line of rows @first to @last, @len
 * bytes, a search looks at: the whole line, or what the block has of it for
 * Selected Text.  @scope: receives it, in bytes of the line.
 */
static void e_find_line_scope(BUFFER *b, SCHIRM *s, const FIND *fd, int first, int last, int len,
                              WpeRowHit *scope)
{
 int begin, end;

 scope->so = 0;
 scope->eo = len;
 if (!(fd->sw & E_FIND_SELECTED))
  return;
 begin = e_find_line_off(b, first, last, s->mark_begin.y, s->mark_begin.x);
 end = e_find_line_off(b, first, last, s->mark_end.y, s->mark_end.x);
 if (begin >= 0)
  scope->so = begin;
 if (end >= 0)
  scope->eo = end;
}

/**
 * e_find_past_hit - Must an empty hit at the cursor be passed over, as the one
 * the last search found there?
 *
 * Going back from a hit with letters in it, an empty one at its start is
 * another hit (`^|a` on "ab" has both), not reached yet.
 */
static int e_find_past_hit(BUFFER *b, const FIND *fd)
{
 if ((fd->sw & E_FIND_BACKWARDS) && fd->sn > 0)
  return(0);
 return(e_find_goes_on(b, fd));
}

/**
 * e_find_in_line - Look for the Find text on the line of rows @first to @last,
 * inside the scope.
 * @s: the screen whose block is the scope for Selected Text.
 * @found: receives the occurrence.
 *
 * The line is searched as one run of bytes, however many rows show it, so a
 * match the wrap cuts is found whole and ^, $ and a word edge are the line's.
 * The cursor's line is looked at from the cursor, the others whole.
 * Return: 1 a hit, 0 none on the line, -1 the search refused it.
 */
static int e_find_in_line(BUFFER *b, SCHIRM *s, const FIND *fd, int first, int last,
                          EFindHit *found)
{
 int len = e_find_line_off(b, first, last, last, wpe_row_len(b, last));
 int cur = e_find_line_off(b, first, last, b->b.y, b->b.x);
 WpeRowHit hit, scope;
 unsigned how = 0;
 int rc;

 e_find_line_scope(b, s, fd, first, last, len, &scope);
 if (cur >= 0 && e_find_past_hit(b, fd))
  how = WPE_ROWFIND_AFTER_HIT;
 rc = e_find_line_search(b, fd, first, last, len, &scope, cur, how, &hit);
 if (rc <= 0)
  return(rc);
 found->past_start = wpe_rowfind_hit_follows();
 e_find_places(b, first, hit.so, hit.eo - hit.so, found);
 return(rc);
}

/**
 * e_find_take_hit - Make @hit the found text and put the cursor behind it (in
 * front of it searching back).
 *
 * The length of the occurrence is what the owner found, for Replace to take
 * out; the place the cursor was put at is where the next search goes on from.
 */
static void e_find_take_hit(BUFFER *b, FIND *fd, const EFindHit *hit)
{
 fd->sn = hit->n;
 fd->past_start = hit->past_start;
 e_buffer_find_set(b, hit->at.y, hit->at.x, hit->end.y, hit->end.x);
 if (fd->sw & E_FIND_BACKWARDS)
  e_buffer_cursor_from(b, E_BUFFER_MARK_FIND_A);
 else
  e_buffer_cursor_from(b, E_BUFFER_MARK_FIND_E);
 e_find_note_resume(b, fd->sw & E_FIND_BACKWARDS);
}

/**
 * e_find_next - Find the next occurrence of what @fd names in @b, from the
 * cursor on, within the scope @fd and the block of @s give.
 *
 * Search > Find, Find Again and Replace look on the user's text; Change
 * All looks on the owner's copy of the rows it changes, the same search on
 * the same text, so it finds every occurrence the user's text would show.
 * Nothing is painted and nothing is said.
 * Return: 1 with the occurrence in @s->fa to @s->fe and the cursor behind
 * it (in front of it searching back), 0 when there is none.
 */
int e_find_next(BUFFER *b, SCHIRM *s, FIND *fd)
{
 int backward = (fd->sw & E_FIND_BACKWARDS) != 0;
 int jend = e_find_scope_end(b, s, fd);
 int first, last, rc;
 EFindHit hit;

 first = e_find_line_first(b, b->b.y);
 for (;;)
 {
  last = e_find_line_last(b, first);
  if (backward ? last < jend : first > jend)
   break;
  rc = e_find_in_line(b, s, fd, first, last, &hit);
  if (rc < 0)
   break;
  if (rc > 0)
  {
   e_find_take_hit(b, fd, &hit);
   return(1);
  }
  if (backward ? first == 0 : last >= b->mxlines - 1)
   break;
  first = backward ? e_find_line_first(b, first - 1) : last + 1;
 }
 wpe_rowfind_forget_resume();
 return(0);
}

/**
 * e_goto_place - Put the cursor on a line, and a column, of the window's text.
 * @f: a window; @line: the file's line, counted from 1, 0 or less is the
 * first (a line longer than Max. Columns is several rows: the first is it);
 * @col: counted from 1, 0 or less keeps the column the cursor was in.
 *
 * The one move Go to Line and the palette's ':' mode and "file:line:col"
 * share, so a place typed in any of them lands the same way (past the last
 * line it stops on the last).  A window that holds no text says so.
 */
void e_goto_place(FENSTER *f, int line, int col)
{
 BUFFER *b;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_GOTO_LINE));
 if (f == NULL)
  return;
 b = e_window_text(f);
 e_buffer_cursor_set_col(b, e_buffer_row_of_line(b, line), col > 0 ? col - 1 : b->clsv);
 e_cursor(f, 1);
}

/*   goto line  */
int e_goto_line(FENSTER *f)
{
 int num;
 BUFFER *b;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_GOTO_LINE));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 if ((num = e_num_kst("Goto Line Number", e_buffer_line_of_row(b, b->b.y), WPE_NUM(WPE_NUM_LINE), f, 0, AltG)) >= 0)
  e_goto_place(f, num, 0);
 else
  e_cursor(f, 1);
 return(0);
}

/**
 * e_marker_set_command - Set marker: ask which marker, 0 to 9, and set it
 * where the cursor is.
 * @f: a window.
 *
 * What the user gets: the Modern style's Ctrl-K digit by name from the
 * palette, for a terminal that keeps Ctrl-K or a user who does not know the
 * chord.  Marker N is then reached with ":mN" in the palette.  Cancel sets
 * nothing; a window that holds no text says so.
 */
int e_marker_set_command(FENSTER *f)
{
 int marker;

 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_MARKER_SET));
 if (f == NULL)
  return(0);
 marker = e_num_kst("Set Marker", 0, WPE_NUM(WPE_NUM_MARKER), f, 0, AltM);
 if (marker >= 0)
 {
  e_buffer_marker_set(e_window_text(f), marker);
  e_schirm(f, 1);
 }
 e_cursor(f, 1);
 return(0);
}

/**
 * e_find_to_scope_start - Put the cursor where a search over its whole scope
 * begins: the start of the text or of the block going forward, the end of
 * the text or of the block going backward.
 * @b: the buffer; @fd: the search's options (fd->sw).
 *
 * Find and Replace with "Entire Scope" then look at every place the scope
 * holds, whatever the cursor was.
 */
static void e_find_to_scope_start(BUFFER *b, FIND *fd)
{
 int in_block = (fd->sw & 8) != 0;

 if ((fd->sw & 4) == 0 && in_block)
  e_buffer_cursor_from(b, E_BUFFER_MARK_BEGIN);
 else if ((fd->sw & 4) == 0)
  e_buffer_cursor_set(b, 0, 0);
 else if (in_block)
  e_buffer_cursor_from(b, E_BUFFER_MARK_END);
 else
  e_buffer_cursor_set(b, b->mxlines - 1, wpe_row_len(b, b->mxlines - 1));
}

int e_find(FENSTER *f)
{
 SCHIRM *s;
 BUFFER *b;
 FIND *fd = &(f->ed->fd);
 int i, ret;
 char strTemp[80];
 W_OPTSTR *o = e_init_opt_kst(f);

 if (!o)
  return(-1);
 f = e_blk_text_window(f, wpe_action_name(WPE_ACT_FIND));
 if (f == NULL)
  return(0);
 b = e_window_text(f);  s = e_window_screen(f);
 if (e_blck_dup(strTemp, f))
  strcpy(fd->search, strTemp);
 o->xa = 7;  o->ya = 3;  o->xe = 63;  o->ye = 18;
 o->bgsw = 0;
 o->crsw = AltO;
 o->name = "Find";
 e_add_txtstr(32, 4, "Direction:", o);
 e_add_txtstr(4, 4, "Options:", o);
 e_add_txtstr(4, 9, "Scope:", o);
 e_add_txtstr(32, 9, "Begin:", o);
 e_add_wrstr(4, 2, 18, 2, 35, E_FIND_TEXT_MAX, 0, AltT, "Text to Find:", fd->search, &f->ed->sdf, o);
 e_add_sswstr(5, 5, 0, AltC, fd->sw & 128 ? 1 : 0, "Case sensitive    ", o);
 e_add_sswstr(5, 6, 0, AltW, fd->sw & 64 ? 1 : 0, "Whole words only  ", o);
 e_add_sswstr(5, 7, 0, AltR, fd->sw & 32 ? 1 : 0, "Regular expression", o);
 e_add_pswstr(0, 33, 5, 6, AltD, 0, "ForwarD        ", o);
 e_add_pswstr(0, 33, 6, 0, AltB, fd->sw & 4 ? 1 : 0, "Backward       ", o);
 e_add_pswstr(1, 5, 10, 0, AltG, 0, "Global            ", o);
 e_add_pswstr(1, 5, 11, 0, AltS, fd->sw & 8 ? 1 : 0, "Selected Text     ", o);
 e_add_pswstr(2, 33, 10, 0, AltF, 0, "From Cursor    ", o);
 e_add_pswstr(2, 33, 11, 0, AltE, fd->sw & 2 ? 1 : 0, "Entire Scope   ", o);
 e_add_bttstr(16, 13, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(34, 13, -1, WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst(o);
 if (ret != WPE_ESC && e_opt_field_take(o, 0, fd->search, sizeof fd->search) != 0)
  ret = WPE_ESC;
 if (ret != WPE_ESC)
 {
  fd->sw = (o->pstr[0]->num << 2) + (o->pstr[1]->num << 3) +
    (o->pstr[2]->num << 1) + (o->sstr[0]->num << 7) + (o->sstr[1]->num << 6) +
    (o->sstr[2]->num << 5);
  wpe_rowfind_forget_resume();
 }
 freeostr(o);
 if (ret == WPE_ESC)
  return(0);
 if ((fd->sw & E_FIND_SELECTED) && e_blk_marks_empty(f))
 {
  e_blk_say_nothing_marked(f);
  return(0);
 }
 if ((fd->sw & 2) != 0)
  e_find_to_scope_start(b, fd);
 e_rep_search(f);
 return(0);
}

/* The menu and menuhandling have been rewritten to support only 4 choices
  rather than 3 sets of 2 alternatives.
    1 Forward from Cursor
    2 Back from Cursor
    3 Global replace (forward from start of text)
    4 Selected Text (from start of selection, and only shown if a block _is_
      marked)
  The result window is either 'String NOT Found' or the number of
  occurrences found and the number actually replaced.
*/
/**
 * e_rep_search_on_after - Where Search > Replace looks next after it
 * replaced the occurrence found on row @y: behind the new text, on the row
 * where it ends (a replacement that wrapped ends on a row below), or, when
 * searching backwards, before where it starts now.
 * @b, @s: the buffer and its screen; @backwards: nonzero to search back;
 * @hit_x: the column the occurrence started at, read before it was replaced.
 *
 * The next occurrence is then never looked for inside the new text, nor
 * past the end of a row the replacement made shorter.  A wrap may have
 * moved the text just before the replacement to the row below with it; a
 * backward search starts behind that text, so no occurrence in it is
 * skipped.  The find mark moves with the text as it is replaced, so the
 * start is the one read before, not the mark's.
 */
static void e_rep_search_on_after(BUFFER *b, SCHIRM *s, int backwards, int y, int hit_x)
{
 if (backwards)
  e_buffer_cursor_from_offset(b, y, hit_x);
 else
  e_buffer_mark_from(b, E_BUFFER_MARK_FIND_E, E_BUFFER_POS_CURSOR);
 e_find_note_resume(b, backwards);
}

/* fd->sw: ask before each replacement (Prompt on Replace). */
#define E_FIND_PROMPT 16
/* A window whose top is above this screen row is scrolled so the hit shows
   at its top, clear of the question box. */
#define E_REPLACE_SCROLL_ROW 11
/* Change All, in the words of the status row when it was not made. */
#define E_CHANGE_ALL_WHAT "Change All"
/* What the bottom row says when the user stopped it: nothing was replaced. */
#define E_CHANGE_ALL_STOPPED E_CHANGE_ALL_WHAT " stopped: the text is unchanged."

/* The room for the sentence a search says when it refuses a row (the search
   owner's own are under 70 columns; its error buffer is 160 bytes). */
#define E_SEARCH_REFUSAL_MAX 160

/* What Search > Replace did, for the box it ends with. */
typedef struct {
 int found;          /* occurrences found */
 int replaced;       /* occurrences replaced */
 int out_of_memory;  /* 1: a replacement was refused for memory, and the command stopped */
 int not_made;       /* 1: Change All was not made at all; the status row says why */
 char refusal[E_SEARCH_REFUSAL_MAX]; /* Change All stopped at a row the search refused: its sentence, else empty */
} EReplaceReport;

/* What takes the place of one occurrence. */
typedef struct {
 unsigned char *s;   /* the New Text, or @made */
 int n;              /* its bytes */
 unsigned char *made; /* the New Text with its groups filled in, freed by the holder */
 size_t room;        /* the bytes @made has room for */
} EReplaceText;

/* What one replacement, or Change All on the owner's copy, works with. */
typedef struct {
 FIND *fd;           /* the editor's Find and Replace texts and options */
 EReplaceText text;  /* one replacement: what goes in */
 int x, y;           /* one replacement: the occurrence, on the user's rows */
 int found;          /* Change All: occurrences found on the copy */
 int replaced;       /* Change All: occurrences replaced there */
 int last_y;         /* Change All: the row of the last occurrence, on the user's rows */
 POINT start;        /* Change All: where the search began; going back, the copy's rows are the user's */
 char refusal[E_SEARCH_REFUSAL_MAX]; /* Change All: the sentence of the row the search refused, else empty */
} EReplacePlan;

/**
 * e_search_note_refusal - Keep, in @to, the sentence of the row the last
 * search refused, or nothing when it refused none.
 * @to, @size: where the sentence goes.
 *
 * A row that needs too many steps or too much memory is not "no more
 * occurrences": what was replaced before it stays, and the user is told that
 * the work stopped there and why, never left to think the rest has none.
 */
static void e_search_note_refusal(char *to, size_t size)
{
 const char *why = wpe_rowfind_error();

 to[0] = '\0';
 if (why != NULL)
  wpe_fmt_shown(to, size, "%s", why);
}

/**
 * e_replace_show_hit - Show the occurrence found on row @y of @f.
 *
 * Each hit Replace asks about, and the last one Change All replaced, is in
 * view when the user reads the question or the report, on the row it was
 * found on even when its replacement wrapped onto the row below.
 */
static void e_replace_show_hit(FENSTER *f, int y)
{
 if (f->a.y < E_REPLACE_SCROLL_ROW)
  e_window_screen(f)->c.y = y - 1;
 e_schirm(f, 1);
}

/**
 * e_replace_show_last - Show the last occurrence Change All replaced, on row @y.
 *
 * No question is asked about it, so nothing has to be moved out from under a
 * box: a text that shows the row already stays where the user was reading it,
 * and a short file is not left scrolled to its last rows.
 */
static void e_replace_show_last(FENSTER *f, int y)
{
 int top = e_window_screen(f)->c.y;

 if (y >= top && y < top + NUM_LINES_ON_SCREEN - 1)
  e_schirm(f, 1);
 else
  e_replace_show_hit(f, y);
}

/**
 * e_rep_search_past_hit - Search on behind the occurrence in @s->fa that
 * stays in the text, never at it again.
 */
static void e_rep_search_past_hit(BUFFER *b, SCHIRM *s, FIND *fd)
{
 EFindHit hit;
 POINT at = s->fa;
 int off, line = e_buffer_line_place(b, &at, &off);

 e_find_places(b, line, off, fd->sn, &hit);
 e_buffer_find_set(b, hit.at.y, hit.at.x, hit.end.y, hit.end.x);
 if (fd->sw & E_FIND_BACKWARDS)
  e_buffer_cursor_from(b, E_BUFFER_MARK_FIND_A);
 else
  e_buffer_cursor_from(b, E_BUFFER_MARK_FIND_E);
 e_find_note_resume(b, fd->sw & E_FIND_BACKWARDS);
}

/** e_replace_names_groups - May the New Text of @fd name a group of the expression? */
static int e_replace_names_groups(const FIND *fd)
{
 return((fd->sw & FIND_REGULAR) && strpbrk(fd->replace, "$\\") != NULL);
}

/**
 * e_replace_piece - Read one piece of the New Text at @t: `$1` to `$9` and
 * `\1` to `\9` are what that group of the last hit took, `$0` is the hit,
 * `$$` a dollar and `\\` a backslash.  Anything else is itself, a group the expression does not
 * have too, as VS Code does it.
 * @line: the text the hit's columns count in.
 * @piece, @n: receive the bytes that go in.
 * Return: the bytes of the New Text the piece is written with.
 */
static int e_replace_piece(const char *t, const unsigned char *line, const unsigned char **piece,
                           int *n)
{
 char digit = t[1], first = '1';
 WpeRowHit group;

 if (t[0] == '$')
  first = '0';
 *piece = (const unsigned char *)t;
 *n = 1;
 if ((t[0] == '$' || t[0] == '\\') && digit == t[0])
  return(2);
 if ((t[0] != '$' && t[0] != '\\') || digit < first || digit > '9' ||
     !wpe_rowfind_group(digit - '0', &group))
  return(1);
 *piece = line + group.so;
 *n = group.eo - group.so;
 return(2);
}

/** e_replace_text_put - Write the New Text of @fd for the last hit, whose
    columns count in @line, to @to, or only measure it with NULL.  Return: its bytes. */
static size_t e_replace_text_put(const FIND *fd, const unsigned char *line, unsigned char *to)
{
 const unsigned char *piece;
 const char *t = fd->replace;
 size_t size = 0;
 int n;

 while (*t != '\0')
 {
  t += e_replace_piece(t, line, &piece, &n);
  if (to != NULL)
   memcpy(to + size, piece, (size_t)n);
  size += (size_t)n;
 }
 return(size);
}

/**
 * e_replace_text_make - Make what goes in for the hit the last search found:
 * the New Text as it was typed, with the hit's groups filled in when it is
 * for a regular expression.
 * @line: the text that was searched, or NULL when no group is named.
 * Return: 1, or 0 without memory (or for a text no buffer could hold).
 */
static int e_replace_text_make(EReplaceText *r, const FIND *fd, const unsigned char *line)
{
 unsigned char *made;
 size_t size;

 r->s = (unsigned char *)fd->replace;
 r->n = fd->rn;
 if (!e_replace_names_groups(fd))
  return(1);
 size = e_replace_text_put(fd, line, NULL);
 if (size > INT_MAX)
  return(0);
 if (size >= r->room)
 {
  if ((made = realloc(r->made, size + 1)) == NULL)
   return(0);
  r->made = made;
  r->room = size + 1;
 }
 e_replace_text_put(fd, line, r->made);
 r->s = r->made;
 r->n = (int)size;
 return(1);
}

/**
 * e_replace_text_at - Make what goes in for the occurrence at (@x, @y) of @b.
 *
 * The occurrence is matched again where it stands, from its start to its end:
 * a question was shown since it was found, and another search may have run.
 * One that was looked for behind another hit is matched as that, without ^, or
 * another side of a `|` could take it; one of no width has no group to mistake
 * and is no hit where such a search starts.
 * Return: E_BUFFER_OK; E_BUFFER_NOMEM, said on the status row; E_BUFFER_RANGE
 * when the expression no longer matches there.
 */
static int e_replace_text_at(EReplaceText *r, BUFFER *b, const FIND *fd, int x, int y)
{
 POINT at = e_set_pnt(x, y);
 int off, len, first, last, rc = E_BUFFER_OK;
 unsigned char *copy = NULL;
 const unsigned char *line = NULL;
 unsigned how = 0;
 WpeRowHit hit;

 if (fd->past_start && fd->sn > 0)
  how = WPE_ROWFIND_AFTER_HIT;
 if (e_replace_names_groups(fd))
 {
  first = e_buffer_line_place(b, &at, &off);
  if (e_back_line_serves(b, first, off + fd->sn))
  {
   line = g_back_line.text;
   len = g_back_line.len;
  }
  else
  {
   last = e_find_line_last(b, first);
   len = e_find_line_off(b, first, last, last, wpe_row_len(b, last));
   line = copy = e_find_line_copy(b, first, last, len);
  }
  if (line == NULL)
   rc = E_BUFFER_NOMEM;
  else if (wpe_rowfind_row(fd, line, len, WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE, off,
                           off + fd->sn, how, &hit) <= 0 ||
           hit.so != off || hit.eo != off + fd->sn)
   rc = E_BUFFER_RANGE;
 }
 if (rc == E_BUFFER_OK && !e_replace_text_make(r, fd, line))
  rc = E_BUFFER_NOMEM;
 if (rc == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the replacement");
 free(copy);
 return(rc);
}

/**
 * e_replace_hit_pieces - Replace the one occurrence @plan names on the
 * owner's copy of its rows, whose row 0 is the user's row @top.
 */
static void e_replace_hit_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 EReplacePlan *p = plan;

 e_replace_occurrence(b, s, p->x, p->y - top, p->fd->sn, p->text.s, p->text.n);
}

/**
 * e_replace_make_run - Make what goes in for the occurrence @p names and put it
 * there, as one change of @b.  Return: as e_replace_hit.
 */
static int e_replace_make_run(BUFFER *b, EReplacePlan *p)
{
 int made = e_replace_text_at(&p->text, b, p->fd, p->x, p->y);

 if (made != E_BUFFER_OK)
  return(made);
 return(e_edit_action_run(b, p->y, e_find_line_last(b, p->y), E_BUFFER_FAULT_CHANGE_ALL,
                          "the replacement", e_replace_hit_pieces, p));
}

/**
 * e_replace_hit - Replace the occurrence at (@x, @y) of @b, whole or not at
 * all: what Replace does with each occurrence the user said yes to, and
 * with the one its OK button replaces.
 *
 * A replacement longer than a row is a deletion and the new rows; when
 * memory runs out for either, the occurrence stays as it was.
 * Return: E_BUFFER_OK, or the refusal (E_BUFFER_NOMEM or E_BUFFER_RANGE
 * said on the status row).
 */
static int e_replace_hit(BUFFER *b, FIND *fd, int x, int y)
{
 EReplacePlan p;
 int made;

 memset(&p.text, 0, sizeof p.text);
 p.fd = fd;
 p.x = x;
 p.y = y;
 made = E_BUFFER_NOMEM;
 if (!(fd->sw & E_FIND_BACKWARDS) || e_back_line_hold(b, x, y, fd->sn))
  made = e_replace_make_run(b, &p);
 free(p.text.made);
 return(made);
}

/**
 * e_replace_fill_rows - Fill the rows of the lines Replace has changed so far,
 * before the next question or the report stands over the text.
 *
 * What the user gets: no row behind those boxes ends early.  A search that
 * goes on from the replacement still does when the cursor's row moved.
 */
static void e_replace_fill_rows(FENSTER *f, const FIND *fd)
{
 BUFFER *b = e_window_text(f);

 if (!e_buffer_key_settle(b))
  return;
 e_find_note_resume(b, fd->sw & E_FIND_BACKWARDS);
 e_schirm(f, 1);
}

/**
 * e_replace_each - Replace on the user's text one occurrence at a time:
 * Replace's OK button and Change All with Prompt on Replace.
 * @ret: the button (AltA for Change All); @r: what was done, for the box.
 *
 * Each replacement is its own whole change and all of them are one Ctrl-U.
 * One refused for want of memory stops the command as Esc would, and the
 * box says why.  A window that became closed while the question was shown
 * (an assistant started on it) stops the command before the next
 * replacement, and the status row says why; what was replaced stays.
 */
static void e_replace_each(FENSTER *f, FIND *fd, int ret, EReplaceReport *r)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_CHANGE_ALL);
 int c, found_y, hit_x, made;
 unsigned asked;             /* the text's count as the question went up: the assistant can change the text under it */

 e_buffer_step_begin(b);
 /* OK is over after its one hit and stays there: the next Replace starts from it.  Only Change All looks on. */
 while (((ret == AltA) || (!r->found)) && e_search_on(f))   /* a replacement may have emptied the block */
 {
  r->found++;
  e_replace_show_hit(f, s->fa.y);
  c = 'Y';
  asked = b->text_serial;
  if (fd->sw & E_FIND_PROMPT)
   c = e_message_series("String found:\nReplace this occurrence ?", f);
  if (c == WPE_ESC)
   break;
  if (b->text_serial != asked)          /* his answer was for words that may be gone: look again, and ask again */
  {
   r->found--;
   e_schirm(f, 1);
   continue;
  }
  if (c != 'Y')
   continue;
  if (wpe_window_refuses_edit(f))
   break;
  if (ret != AltA && (fd->sw & E_FIND_PROMPT))
   e_buffer_key_begin(b);     /* the answer is the key, given at this occurrence: Ctrl-U comes back to it */
  found_y = s->fa.y;          /* where it starts: a hit can end on a later row */
  hit_x = s->fa.x;
  made = e_replace_hit(b, fd, hit_x, found_y);
  if (made == E_BUFFER_NOMEM)
  {
   r->out_of_memory = 1;
   e_schirm(f, 1);
   break;
  }
  if (made == E_BUFFER_OK)
  {
   r->replaced++;
   e_rep_search_on_after(b, s, fd->sw & E_FIND_BACKWARDS, found_y, hit_x);
   e_replace_fill_rows(f, fd);
  }
  else
   e_rep_search_past_hit(b, s, fd);
  e_schirm(f, 1);
 }
 e_search_note_refusal(r->refusal, sizeof r->refusal);
 e_back_line_drop();
 e_buffer_step_end(b);
 e_buffer_test_fault_leave(fault);
}

/**
 * e_change_all_rows - The rows of @b Change All can change, from the first
 * occurrence, which the cursor stands on, to the end of its scope.
 *
 * Rows above the first occurrence are never touched searching forward;
 * searching back, the rows from the top to the first occurrence are.
 */
static void e_change_all_rows(BUFFER *b, SCHIRM *s, FIND *fd, int *y0, int *y1)
{
 if (fd->sw & E_FIND_BACKWARDS)
 {
  *y0 = 0;
  *y1 = e_find_line_last(b, b->b.y);        /* the first occurrence may end below the cursor's row */
  return;
 }
 *y0 = e_find_line_first(b, s->fa.y);       /* and start above it */
 *y1 = b->mxlines - 1;
 if ((fd->sw & E_FIND_SELECTED) && s->mark_end.y >= *y0 && s->mark_end.y < *y1)
  *y1 = e_find_line_last(b, s->mark_end.y);
}

/**
 * e_change_all_starved - Has the owner's copy Change All works on run out
 * of memory?  The copy is then thrown away whole, so searching on would be
 * work for nothing.
 */
static int e_change_all_starved(BUFFER *copy)
{
 return(copy->refusals > 0);
}


/* Change All on a line, one row or many.  The hits are those of the line as
   it stood, so one pass finds them in a copy of it.  The changed line is held
   as one piece of text with a gap at the start of the row being changed, each
   row is cut from it as the file reader cuts rows, and the buffer gets the
   new rows once: changing one occurrence at a time would rewrap every row
   below it each time. */

/* The positions of the window that follow the text of their row: the block,
   the found text, the selection's anchor and the markers. */
#define E_LINE_FIXED_MARKS 5
#define E_LINE_MARKS (E_LINE_FIXED_MARKS + E_MARKERS)
/* A position that stands on none of the rows held. */
#define E_LINE_NOWHERE (-1)

static const int E_LINE_FIXED_IDS[E_LINE_FIXED_MARKS] = {
 E_BUFFER_MARK_BEGIN, E_BUFFER_MARK_END, E_BUFFER_MARK_FIND_A,
 E_BUFFER_MARK_FIND_E, E_BUFFER_MARK_ANCHOR
};
/* Their places in that list, where the pass reads or writes one itself. */
#define E_LINE_MARK_BEGIN  0
#define E_LINE_MARK_END    1
#define E_LINE_MARK_FIND_A 2
#define E_LINE_MARK_FIND_E 3

/* The text of the rows held, offsets counted from the first of them. */
typedef struct {
 unsigned char *s;
 int cap, gs, ge;      /* the text is s[0, gs) then s[ge, cap) */
 int hard;             /* 1: it ends with a line break, its last byte */
} ELineText;

typedef struct {
 BUFFER *b;
 SCHIRM *s;
 FIND *fd;
 EReplaceText text;    /* what takes the place of the hit in hand */
 ELineText t;
 int y0;               /* the buffer row offset 0 is the start of */
 int nrows;            /* rows held, to the end of the line */
 int *starts;          /* their offsets as they stood before the pass */
 int starts_line;      /* row y0 is the first of its line */
 int ends_in_break;    /* @t ends with a line break */
 int row;              /* the current row, counted from y0; it starts at t.gs */
 int top;              /* rows before it are as they stood; this one and later are cut anew */
 unsigned char *orig;  /* the line as it stood, which the search reads */
 int orig_len;
 int from, to;         /* the offsets of @orig the next hit must lie in */
 int stop;             /* a hit that ends behind this one, and all after it, stay */
 int added;            /* what turns an offset of @orig behind the last hit into one of @t */
 int searched;         /* 1: the search has read @orig once */
 int pos[E_LINE_MARKS];
 int cursor;
 int above;            /* what turns a row of @b into a row of the user's text */
 int changed;          /* 1: a byte of the line changed */
} ELinePass;

/** e_line_body - The bytes of the line held, without its line break. */
static int e_line_body(const ELinePass *p)
{
 return(p->t.cap - (p->t.ge - p->t.gs) - p->t.hard);
}

/** e_line_gap_to - Move the gap of @t to offset @at, where the next row looked at starts. */
static void e_line_gap_to(ELineText *t, int at)
{
 int n;

 if (at > t->gs)
 {
  n = at - t->gs;
  memmove(t->s + t->gs, t->s + t->ge, (size_t)n);
  t->gs += n;
  t->ge += n;
 }
 else if (at < t->gs)
 {
  n = t->gs - at;
  memmove(t->s + t->ge - n, t->s + at, (size_t)n);
  t->gs -= n;
  t->ge -= n;
 }
}

/** e_line_cut_len - The bytes the row starting at the gap keeps, cut as the file reader cuts it. */
static int e_line_cut_len(const ELinePass *p)
{
 int rest = e_line_body(p) - p->t.gs;

 return(e_buffer_wrap_cut(p->t.s + p->t.ge, rest, e_buffer_row_width(p->b)));
}

/** e_line_row_len - The length of the current row: its own where nothing before or in it changed. */
static int e_line_row_len(const ELinePass *p)
{
 if (p->row < p->top)
  return(p->starts[p->row + 1] - p->starts[p->row]);
 return(e_line_cut_len(p));
}

/** e_line_is_last - Is the current row, of @len bytes, the last of the line? */
static int e_line_is_last(const ELinePass *p, int len)
{
 return(p->t.gs + len >= e_line_body(p));
}

/** e_line_row_next - Make the row after the current one, of @len bytes, the current one. */
static void e_line_row_next(ELinePass *p, int len)
{
 e_line_gap_to(&p->t, p->t.gs + len);
 p->row++;
}

/** e_line_row_to - Make the row holding offset @at, on the current one or below, the current one. */
static void e_line_row_to(ELinePass *p, int at)
{
 int len = e_line_row_len(p);

 while (at >= p->t.gs + len && !e_line_is_last(p, len))
 {
  e_line_row_next(p, len);
  len = e_line_row_len(p);
 }
}

/**
 * e_line_find - The next hit of the line, looked for in the whole line as it
 * stood before the pass, so that a wrap cuts none in two and none turns on
 * what a replacement put beside it.
 * Return: 1 a hit, its offsets those of the line as it stood; 0 none; -1 the
 * search refused the line.
 */
static int e_line_find(ELinePass *p, WpeRowHit *hit)
{
 unsigned kind = WPE_ROW_ENDS_LINE, how = 0;
 int rc;

 if (p->from > p->to)
  return(0);
 if (p->starts_line)
  kind |= WPE_ROW_STARTS_LINE;
 if (p->searched)
  how = WPE_ROWFIND_SAME_TEXT | WPE_ROWFIND_AFTER_HIT;
 p->searched = 1;
 rc = wpe_rowfind_row(p->fd, p->orig, p->orig_len, kind, p->from, p->to, how, hit);
 if (rc > 0 && hit->eo > p->stop)
  return(0);
 if (rc > 0)
  p->from = hit->eo;
 return(rc);
}

/** e_line_room - Widen the gap of @t to @need bytes at least.  Return: 1, or 0 without memory. */
static int e_line_room(ELineText *t, int need)
{
 int tail = t->cap - t->ge, cap;
 unsigned char *s;

 if (t->ge - t->gs >= need)
  return(1);
 if (need > INT_MAX - t->cap - t->cap / 2)   /* longer than a line's offsets can count */
  return(0);
 cap = t->cap + need + t->cap / 2;
 if ((s = realloc(t->s, (size_t)cap)) == NULL)
  return(0);
 memmove(s + cap - tail, s + t->ge, (size_t)tail);
 t->s = s;
 t->ge = cap - tail;
 t->cap = cap;
 return(1);
}

/** e_line_mark_after - Where offset @off stands once @sn bytes at @at are @rn others. */
static int e_line_mark_after(int off, int at, int sn, int rn)
{
 if (off > at)
  off = (off - sn > at) ? off - sn : at;
 if (off >= at)
  off += rn;
 return(off);
}

/**
 * e_line_swap - Put the text made for the hit in place of the @sn bytes at offset @at,
 * on the current row.  Every position behind them moves with its text; a
 * marker on the text replaced stands on the first letter of what took its
 * place.
 * Return: 1, or 0 without memory.
 */
static int e_line_swap(ELinePass *p, int at, int sn)
{
 ELineText *t = &p->t;
 int i, on_text, k = at - t->gs, rn = p->text.n, ge;

 if (rn > sn && !e_line_room(t, rn - sn))
  return(0);
 ge = t->ge + sn - rn;
 memmove(t->s + ge, t->s + t->ge, (size_t)k);
 memcpy(t->s + ge + k, p->text.s, (size_t)rn);
 t->ge = ge;
 for (i = 0; i < E_LINE_MARKS; i++)
 {
  if (p->pos[i] == E_LINE_NOWHERE)
   continue;
  on_text = i >= E_LINE_FIXED_MARKS && p->pos[i] >= at && p->pos[i] < at + sn;
  p->pos[i] = on_text ? at : e_line_mark_after(p->pos[i], at, sn, rn);
 }
 if (p->row < p->top)
  p->top = p->row;
 p->added += rn - sn;
 p->changed = 1;
 return(1);
}

/** e_line_stand - Leave the found text behind the replacement at offset @at, and the cursor
    there too, or in front of it searching back. */
static void e_line_stand(ELinePass *p, int at)
{
 int behind = at + p->text.n;

 p->pos[E_LINE_MARK_FIND_A] = p->pos[E_LINE_MARK_FIND_E] = behind;
 p->cursor = (p->fd->sw & E_FIND_BACKWARDS) ? at : behind;
}

/**
 * e_line_replace - Replace the @sn bytes at offset @at, counted as Change All
 * counts.  Both ends are places of the line as it stood, so they are none of
 * a replacement's.
 * Return: 1 to go on, 0 without memory.
 */
static int e_line_replace(ELinePass *p, int at, int sn, EReplacePlan *plan)
{
 e_line_row_to(p, at);
 plan->found++;
 if (!e_replace_text_make(&p->text, p->fd, p->orig) ||
     ((sn > 0 || p->text.n > 0) && !e_line_swap(p, at, sn)))
 {
  wpe_buffer_say_nomem(p->b, E_CHANGE_ALL_WHAT);
  return(0);
 }
 plan->replaced++;
 return(1);
}

/** e_line_mark - The window's position number @i of the list the pass follows. */
static POINT e_line_mark(const SCHIRM *s, int i)
{
 POINT fixed[E_LINE_FIXED_MARKS];

 if (i >= E_LINE_FIXED_MARKS)
  return(s->pt[i - E_LINE_FIXED_MARKS]);
 fixed[0] = s->mark_begin;
 fixed[1] = s->mark_end;
 fixed[2] = s->fa;
 fixed[3] = s->fe;
 fixed[4] = s->ks;
 return(fixed[i]);
}

/** e_line_mark_id - The name the buffer's owner gives that position. */
static int e_line_mark_id(int i)
{
 if (i < E_LINE_FIXED_MARKS)
  return(E_LINE_FIXED_IDS[i]);
 return(E_BUFFER_MARKER_FIRST + i - E_LINE_FIXED_MARKS);
}

/** e_line_free - Give back what the pass held. */
static void e_line_free(ELinePass *p)
{
 free(p->text.made);
 free(p->t.s);
 free(p->starts);
 free(p->orig);
}

/**
 * e_line_load - Take the rows from @p->y0 to the end of their line into the
 * pass, with the positions that stand on them.
 * Return: 1, or 0 without memory.
 */
static int e_line_load(ELinePass *p)
{
 BUFFER *b = p->b;
 int end = e_find_line_last(b, p->y0), i, len, off = 0;
 POINT at;

 p->nrows = end - p->y0 + 1;
 p->ends_in_break = wpe_row_ends_line(b, end) != 0;
 p->starts_line = p->y0 == 0 || wpe_row_ends_line(b, p->y0 - 1);
 p->starts = malloc((size_t)(p->nrows + 1) * sizeof *p->starts);
 if (p->starts == NULL)
  return(0);
 for (i = 0; i < p->nrows; i++)
 {
  p->starts[i] = off;
  off += wpe_row_len(b, p->y0 + i);
 }
 p->starts[p->nrows] = off;
 p->t.hard = p->ends_in_break;
 p->t.cap = off + p->t.hard;
 if ((p->t.s = malloc((size_t)p->t.cap + 1)) == NULL)
  return(0);
 for (i = 0; i < p->nrows; i++)
 {
  len = wpe_row_len(b, p->y0 + i);
  (void)wpe_row_copy(b, p->y0 + i, 0, p->t.s + p->starts[i], len);
 }
 if (p->t.hard)
  p->t.s[off] = WPE_WR;
 p->orig_len = off;
 if ((p->orig = malloc((size_t)p->t.cap + 1)) == NULL)
  return(0);
 memcpy(p->orig, p->t.s, (size_t)p->t.cap);
 p->orig[p->t.cap] = '\0';
 p->t.gs = p->t.ge = p->t.cap;
 for (i = 0; i < E_LINE_MARKS; i++)
 {
  at = e_line_mark(p->s, i);
  p->pos[i] = E_LINE_NOWHERE;
  if (at.y >= p->y0 && at.y <= end)
   p->pos[i] = p->starts[at.y - p->y0] + at.x;
 }
 return(1);
}

/**
 * e_line_put_rows - Give the buffer the rows of the line as the pass left
 * them, one change for Ctrl-U; a row that had a breakpoint keeps it.
 * Return: E_BUFFER_OK, or why nothing changed.
 */
static int e_line_put_rows(ELinePass *p)
{
 BUFFER *b = p->b;
 int from = p->starts[p->top], i, nbrk = 0, r, *brk_at;

 if ((brk_at = malloc((size_t)p->nrows * sizeof *brk_at)) == NULL)
  return(E_BUFFER_NOMEM);
 for (i = p->top; i < p->nrows; i++)
  if (e_buffer_row_has_breakpoint(b, p->y0 + i))
   brk_at[nbrk++] = p->starts[i] - from;
 e_line_gap_to(&p->t, from);
 r = e_buffer_splice_text(b, p->y0 + p->top, p->nrows - p->top, p->t.s + p->t.ge,
                          p->t.cap - p->t.ge, brk_at, nbrk, E_BUFFER_STEP_NEW);
 free(brk_at);
 return(r);
}

/**
 * e_line_put - Give the buffer what the pass did: the line's rows when it
 * changed, and every position back on its text.
 * Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
static int e_line_put(ELinePass *p)
{
 BUFFER *b = p->b;
 int from = p->starts[p->top], first = p->y0 + p->top, i;
 POINT at;

 if (p->changed && e_line_put_rows(p) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 for (i = 0; i < E_LINE_MARKS; i++)
  if (p->pos[i] != E_LINE_NOWHERE)
  {
   e_buffer_line_point(b, first, p->pos[i] - from, &at);
   /* carried: the mark an Undo left on its text is no block of the user's for it */
   e_buffer_mark_carry(b, e_line_mark_id(i), at.y, at.x);
  }
 e_buffer_line_point(b, first, p->cursor - from, &at);
 e_buffer_cursor_set(b, at.y, at.x);
 return(E_BUFFER_OK);
}

/**
 * e_line_scope - Set the part of the line, as it stood, Change All may change:
 * from its first occurrence to the end of the line or of the block, or,
 * searching back, up to where the search began.  A hit that runs over that
 * place stays, as the first search from there passed it over.
 */
static void e_line_scope(ELinePass *p, const EReplacePlan *plan)
{
 int start = plan->start.y - p->y0;

 p->from = 0;
 p->to = p->orig_len;
 p->stop = p->orig_len;
 if (p->fd->sw & E_FIND_BACKWARDS)
 {
  if (start < p->nrows)
   p->stop = p->starts[start] + plan->start.x;
  return;
 }
 p->from = p->pos[E_LINE_MARK_FIND_A];
 if ((p->fd->sw & E_FIND_SELECTED) && p->pos[E_LINE_MARK_END] != E_LINE_NOWHERE &&
     p->pos[E_LINE_MARK_END] < p->to)
  p->to = p->pos[E_LINE_MARK_END];
}

/**
 * e_line_run - Replace every hit of the line in the scope, from the line's
 * start to its end whichever way the search goes, so that the direction never
 * decides what a hit is.
 * Return: 1 when the line is done and the search may go on below (above,
 * searching back); 0 when Change All ends here.
 */
static int e_line_run(ELinePass *p, EReplacePlan *plan)
{
 int back = (p->fd->sw & E_FIND_BACKWARDS) != 0, any = 0, rc, at;
 WpeRowHit hit;

 e_line_scope(p, plan);
 p->cursor = p->pos[back ? E_LINE_MARK_FIND_A : E_LINE_MARK_FIND_E];
 p->row = 0;
 p->top = p->nrows - 1;
 e_line_gap_to(&p->t, 0);
 while ((rc = e_line_find(p, &hit)) > 0)
 {
  at = hit.so + p->added;
  p->fd->sn = hit.eo - hit.so;
  if (!e_line_replace(p, at, hit.eo - hit.so, plan) || e_change_all_starved(p->b) ||
      e_work_stop())
   return(0);
  if (!back || !any)     /* going back, the first of the line is the one reached last */
  {
   e_line_stand(p, at);
   plan->last_y = p->above + p->y0 + p->row;
  }
  any = 1;
 }
 return(rc == 0);
}

/**
 * e_change_all_line - Change All on the line of the occurrence the cursor of
 * @b stands on.
 *
 * The hits are those of the line as it stood: what a replacement puts there
 * is never searched and never decides whether the text beside it is a hit.
 * The cursor is left behind the last occurrence, or in front of the first
 * searching back.
 * Return: 1 when the search goes on past the line, 0 when Change All ends here.
 */
static int e_change_all_line(BUFFER *b, SCHIRM *s, FIND *fd, int top, EReplacePlan *plan)
{
 ELinePass p;
 int go_on = 0;

 memset(&p, 0, sizeof p);
 p.b = b;
 p.s = s;
 p.fd = fd;
 p.above = top;
 p.y0 = e_find_line_first(b, b->b.y);
 if (!e_line_load(&p))
  wpe_buffer_say_nomem(b, E_CHANGE_ALL_WHAT);
 else
 {
  go_on = e_line_run(&p, plan);
  if (!e_change_all_starved(b) && e_line_put(&p) != E_BUFFER_OK)
   wpe_buffer_say_nomem(b, E_CHANGE_ALL_WHAT);
 }
 e_line_free(&p);
 return(go_on && !e_change_all_starved(b));
}

/**
 * e_change_all_past_line - Find the next occurrence behind the line just
 * done (before it, searching back); the cursor stays where it is when there
 * is none.
 * Return: 1 when one was found.
 */
static int e_change_all_past_line(BUFFER *b, SCHIRM *s, FIND *fd)
{
 POINT stay = b->b;
 int y;

 if (fd->sw & E_FIND_BACKWARDS)
 {
  if ((y = e_find_line_first(b, b->b.y) - 1) < 0)
   return(0);
  e_buffer_cursor_set(b, y, wpe_row_len(b, y));
 }
 else
 {
  if ((y = e_find_line_last(b, b->b.y) + 1) >= b->mxlines)
   return(0);
  e_buffer_cursor_set(b, y, 0);
 }
 wpe_rowfind_forget_resume();
 if (e_find_next(b, s, fd))
  return(1);
 e_buffer_cursor_set(b, stay.y, stay.x);
 return(0);
}

/**
 * e_change_all_pieces - Replace every occurrence in the scope on the copy @b,
 * line by line, from the one its cursor stands on.
 */
static void e_change_all_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 EReplacePlan *p = plan;

 while (e_change_all_line(b, s, p->fd, top, p) && !e_work_stop() &&
        e_change_all_past_line(b, s, p->fd))
  ;
 e_search_note_refusal(p->refusal, sizeof p->refusal);
}

/** e_change_all_say_stopped - Say the user stopped Change All, and the keys dropped. */
static void e_change_all_say_stopped(FENSTER *f)
{
 char said[E_SAY_STOPPED_ROOM];

 e_work_stopped_line(said, sizeof said, E_CHANGE_ALL_STOPPED);
 e_status_say_until_key(f, said);
}

/**
 * e_change_all_whole - Change All without a prompt, as one change: every
 * occurrence in the scope is replaced, or, when memory runs out, none is.
 * @r: what was done, for the box.
 *
 * The first occurrence is found on the user's text, so a Change All that
 * finds nothing needs no memory.  The rest are found and replaced on the
 * owner's copy of the rows from the first one to the end of the scope.
 * Refused or stopped, the text, the cursor and the found text are as they
 * were when the dialog opened, before its scope moved the cursor, and the
 * status row says Change All was not made.  @before: that view.
 */
static void e_change_all_whole(FENSTER *f, FIND *fd, EReplaceReport *r,
                               const WpeFindView *before)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 EReplacePlan p;
 WpeWork work;
 int y0, y1, made;
 POINT after;

 p.start = b->b;
 if (!e_rep_search(f))
  return;
 e_change_all_rows(b, s, fd, &y0, &y1);
 p.fd = fd;
 p.found = 0;
 p.replaced = 0;
 p.refusal[0] = '\0';
 p.last_y = s->fa.y;
 e_work_begin(&work, E_CHANGE_ALL_WHAT, 0);
 e_buffer_step_begin(b);
 made = e_edit_action_run(b, y0, y1, E_BUFFER_FAULT_CHANGE_ALL, E_CHANGE_ALL_WHAT,
                          e_change_all_pieces, &p);
 /* The records alone would leave Ctrl-R's cursor and block where the last
    of them put them, not where Change All did. */
 if (made == E_BUFFER_OK && e_buffer_step_pieces(b) > 0)
 {
  after = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before->cursor, &after);
  f->save = b->cn->maxchg + 1;   /* the autosave is due, as after every block command */
 }
 e_buffer_step_end(b);
 e_work_end(&work);
 if (made != E_BUFFER_OK)
 {
  e_buffer_find_view_back(b, before);
  r->not_made = 1;
  if (made == E_BUFFER_NOMEM)
   e_status_keep_nomem(E_CHANGE_ALL_WHAT);
  if (made == E_BUFFER_STOPPED)
   e_change_all_say_stopped(f);
  return;
 }
 r->found = p.found;
 r->replaced = p.replaced;
 WPE_FMT_SHOWN(r->refusal, "%s", p.refusal);
 e_replace_show_last(f, p.last_y);
 e_replace_fill_rows(f, fd);
}

/**
 * e_replace_report - Tell the user what Search > Replace did: the
 * occurrences found and replaced, and why any were not.
 *
 * A Change All that was not made at all shows no box: the status row
 * already says so, and a count of occurrences nobody replaced would
 * mislead.
 */
static void e_replace_report(FENSTER *f, const EReplaceReport *r)
{
 /* The room of the longest report, so the counts and the reason are always
    whole; a refusal of the builder opens no box. */
 char line[E_REPLACE_REPORT_ROOM(sizeof E_REPLACE_SAY_NOMEM)];
 int built;

 if (r->not_made)
  return;
 if (!r->found)
 {
  e_find_say_not_found(f);
  return;
 }
 if (r->out_of_memory)
  built = e_replace_report_text(line, sizeof line, r->found, r->replaced, E_REPLACE_SAY_NOMEM);
 else
  built = e_replace_report_text(line, sizeof line, r->found, r->replaced, NULL);
 if (built != WPE_FMT_OK)
  return;
 e_message(0, line, f);
 if (r->refusal[0] != '\0')
  e_message(0, (char *)r->refusal, f);
}

/**
 * e_replace_scope_chosen - Which option of the Replace dialog's scope was
 * chosen the last time, as the number e_add_pswstr wants with the last one.
 * @sw: the find options; Selected Text sets the bit of Global too.
 * Return: 0 Forward, 1 Back, 2 Global, 3 Selected Text.
 */
static int e_replace_scope_chosen(int sw)
{
 if (sw & E_FIND_SELECTED)
  return(3);
 if (sw & 2)
  return(2);
 return(sw & E_FIND_BACKWARDS ? 1 : 0);
}

/**
 * e_replace_scope_take - Add the scope chosen in the Replace dialog to the
 * find options and put the cursor where the search in it starts.
 * @choice: the option's number, as e_replace_scope_chosen gives it.
 *
 * Forward and Back from Cursor start where the cursor stands, as in Find, so
 * nothing on the other side of it is changed.
 */
static void e_replace_scope_take(BUFFER *b, FIND *fd, int choice)
{
 switch (choice)
 {
  case 3:
   fd->sw |= E_FIND_SELECTED | 2;
   e_buffer_cursor_from(b, E_BUFFER_MARK_BEGIN);
   break;
  case 2:
   fd->sw |= 2;
   e_buffer_cursor_set(b, 0, 0);
   break;
  case 1:
   fd->sw |= E_FIND_BACKWARDS;
   break;
  default:
   break;
 }
}

/**
 * e_replace - Search > Replace: ask what to replace, then replace it.
 * @f: the window the command came from.
 *
 * Like every command that changes text it asks first whether the window may
 * change: in a read-only file, the clipboard viewer, Help, Messages or a
 * window waiting for the assistant, the status row says so at once and no
 * dialog opens, so no replacement can meet a window that refuses it.
 */
int e_replace(FENSTER *f)
{
 SCHIRM *s;
 BUFFER *b;
 FIND *fd = &(f->ed->fd);
 int i, ret;
 EReplaceReport r;
 WpeFindView entry_view;
 char strTemp[80];
 W_OPTSTR *o;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_REPLACE));
 if (f == NULL)
  return(0);
 o = e_init_opt_kst(f);
 if (!o)
  return(-1);
 b = e_window_text(f);  s = e_window_screen(f);
 e_buffer_find_view_keep(b, &entry_view);        /* before the scope moves the cursor */
 if (e_blck_dup(strTemp, f))
  strcpy(fd->search, strTemp);
 o->xa = 7;  o->ya = 3;  o->xe = 67;  o->ye = 17;
 o->bgsw = 0;
 o->name = "Replace";
 o->crsw = AltO;
 e_add_txtstr(4, 6, "Options:", o);
 e_add_txtstr(32, 6, "Scope:", o);
 e_add_wrstr(4, 2, 18, 2, 35, E_FIND_TEXT_MAX, 0, AltT, "Text to Find:", fd->search, &f->ed->sdf, o);
 e_add_wrstr(4, 4, 18, 4, 35, E_FIND_TEXT_MAX, 0, AltN, "New Text:", fd->replace, &f->ed->rdf, o);
 e_add_sswstr(5, 7, 0, AltC, fd->sw & 128 ? 1 : 0, "Case sensitive    ", o);
 e_add_sswstr(5, 8, 0, AltW, fd->sw & 64 ? 1 : 0, "Whole words only  ", o);
 e_add_sswstr(5, 9, 0, AltR, fd->sw & 32 ? 1 : 0, "Regular expression", o);
 e_add_sswstr(5, 10, 0, AltP, 1, "Prompt on Replace ", o);
 e_add_pswstr(0, 33, 7, 0, AltF, 0, "Forward from Cursor", o);
 e_add_pswstr(0, 33, 8, 0, AltB, fd->sw & 4 ? 1 : 0, "Back from Cursor   ", o);
 e_add_pswstr(0, 33, 9, 0, AltG, fd->sw & 2 ? 1 : 0, "Global Replace     ", o);
 /* offered without a block too: a key the dialog ignores would leave Change All going through the whole text */
 e_add_pswstr(0, 33, 10, 0, AltS, e_replace_scope_chosen(fd->sw), "Selected Text      ", o);
 e_add_bttstr(10, 12, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(41, 12, -1, WPE_ESC, "Cancel", NULL, o);
 e_add_bttstr(22, 12, 7, AltA, "Change All", NULL, o);
 ret = e_opt_kst(o);
 if (ret != WPE_ESC && (e_opt_field_take(o, 0, fd->search, sizeof fd->search) != 0 ||
                        e_opt_field_take(o, 1, fd->replace, sizeof fd->replace) != 0))
  ret = WPE_ESC;
 if (ret != WPE_ESC)
 {
  fd->rn = strlen(fd->replace);
  wpe_rowfind_forget_resume();
  fd->sw = 1 + (o->sstr[0]->num << 7)+ (o->sstr[1]->num << 6)
    + (o->sstr[2]->num << 5) + (o->sstr[3]->num << 4);
  e_replace_scope_take(b, fd, o->pstr[0]->num);
 }
 freeostr(o);
 if (ret == WPE_ESC)
  return(0);
 if (wpe_window_refuses_edit(f))   /* it closed while the dialog was open */
  return(0);
 if ((fd->sw & E_FIND_SELECTED) && e_blk_marks_empty(f))
 {
  e_buffer_find_view_back(b, &entry_view);
  e_blk_say_nothing_marked(f);
  return(0);
 }
 memset(&r, 0, sizeof r);
 if (ret == AltA && !(fd->sw & E_FIND_PROMPT))
  e_change_all_whole(f, fd, &r, &entry_view);
 else
  e_replace_each(f, fd, ret, &r);
 e_replace_report(f, &r);
 return(0);
}

