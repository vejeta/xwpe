/* we_hold.c -- the one owner of waiting while a mouse button is held.

   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2).

   See we_hold.h for what the owner guarantees.  The backends supply only
   the sleep (fk_u_hold_wait) and the level read of the pointer (fk_mouse);
   everything else, in particular the end of the hold and who draws after
   it, is decided here, once. */

#include "edit.h"
#include "we_fdloop.h"
#include "we_render.h"

/* What the trace and the status row call the desk's repaint a hold asks for. */
#define E_HOLD_DESK_WHAT "the desk after a held button"

/* fk_mouse's request for the held mask without moving the pointer's shape. */
#define E_HOLD_LEVEL_READ 3
/* What e_hold_step_for says when the wake makes no step: no reason to return,
   which is not a reason the hold ended (the ends are E_HOLD_END_*). */
#define E_HOLD_NO_STEP (-1)
/* The position fk_mouse gives is in eighths of a cell. */
#define E_HOLD_CELL_SUBDIV 8
/* The mask a step is handed with when the button it was made with is up
   already: the press and its release reached the editor in one read, so the
   level read shows no button before the hold took a step and the press's own
   mask went with it.  No caller reads the value (each one asks which step it
   is, or steps on the cell in e_mouse); it says the step is the caller's. */
#define E_HOLD_MASK_BUTTON_UP 1

/* The pointer as the last level read gave it, in eighths of a cell. */
static int s_hold_eighths_x;
static int s_hold_eighths_y;

/**
 * e_hold_pointer_pixels - Where the pointer is, in pixels.
 * @px, @py: receive the position of the last level read of a hold.
 *
 * What the user gets: a scrollbar thumb follows the pointer pixel by pixel
 * along its track, not cell by cell.  The terminal has no pixels: its cell
 * counts as one, so the position is the cell.
 */
void e_hold_pointer_pixels(int *px, int *py)
{
 int cell_w, cell_h;

 e_hold_cell_pixels(&cell_w, &cell_h);
 *px = s_hold_eighths_x * cell_w / E_HOLD_CELL_SUBDIV;
 *py = s_hold_eighths_y * cell_h / E_HOLD_CELL_SUBDIV;
}

/**
 * e_hold_cell_pixels - The size of a cell in the units the pointer is read in.
 * @w, @h: receive the cell's width and height.
 *
 * What the user gets: a scrollbar thumb is dragged over a track measured in
 * the same units as the pointer, pixels on a graphical display and cells on
 * the terminal (where a cell counts as one), so the thumb follows the
 * pointer on every display.
 */
void e_hold_cell_pixels(int *w, int *h)
{
 *w = WpeRender.font_width > 0 ? WpeRender.font_width : 1;
 *h = WpeRender.font_height > 0 ? WpeRender.font_height : 1;
}

/* NULL until a graphical display sets it. */
EHoldLetGo (*fk_u_hold_let_go)(int button, int g[]);

/**
 * e_hold_read_let_go - Has the press's button come up, and where?
 * @h: the hold; @g: the level read just made, corrected in place.
 *
 * What the user gets: a click ends where the button was let go, also when the
 * pointer has moved on before the editor looked, so a click followed by
 * another on a busy machine selects nothing between the two.
 */
static void e_hold_read_let_go(const EHold *h, int *g)
{
 EHoldLetGo let_go;

 if (h->level_lost || !fk_u_hold_let_go)
  return;
 let_go = fk_u_hold_let_go(h->press_bit, g);
 if (let_go == E_HOLD_STILL_HELD)
  return;
 g[1] = 0;
 if (let_go == E_HOLD_LET_GO_SPENT)
 {
  g[2] = h->press_x * E_HOLD_CELL_SUBDIV;
  g[3] = h->press_y * E_HOLD_CELL_SUBDIV;
 }
}

/**
 * e_hold_level - Read where the pointer is and which buttons are down.
 * @h: the hold; its mask is kept.
 *
 * One level read through the display's pointer slot; the cell is published
 * in e_mouse for the caller's step.
 * A display that is gone answers E_MOUSE_DISPLAY_LOST: the read is then no
 * release, and the hold ends as lost (e_hold_read_ended).
 * Return: the held mask, 0 when no button is down.
 */
static int e_hold_level(EHold *h)
{
 extern struct mouse e_mouse;
 int g[4];

 g[0] = E_HOLD_LEVEL_READ;
 g[1] = 0;
 g[2] = 0;
 g[3] = 0;
 h->level_lost = (fk_mouse(g) == E_MOUSE_DISPLAY_LOST);
 e_hold_read_let_go(h, g);   /* after the read: it brought what was sent */
 s_hold_eighths_x = g[2];
 s_hold_eighths_y = g[3];
 e_mouse.x = g[2] / E_HOLD_CELL_SUBDIV;
 e_mouse.y = g[3] / E_HOLD_CELL_SUBDIV;
 h->buttons = g[1];
 return g[1];
}

/**
 * e_hold_wait - Sleep until the pointer, a stream or a timer speaks.
 * @bound_ms: the longest wait, or -1.
 *
 * The display's own wait.  A display that has none (before the displays
 * are set up) still sleeps in the editor's loop, so a hold never spins.
 * Return: what woke the wait.
 */
static EHoldWake e_hold_wait(int bound_ms)
{
 if (!fk_u_hold_wait)
 {
  e_fd_hold_wait(0, bound_ms);
  return E_HOLD_WAKE_NOTHING;
 }
 return fk_u_hold_wait(bound_ms);
}

/**
 * e_hold_bound - How long the next wait may last.
 * @h: the hold; @pace: how the caller steps.
 * @now: the monotonic clock.
 *
 * Return: -1 for a hold that steps per pointer event, else the time left to
 * the repeat deadline, 0 when it has passed.
 */
static int e_hold_bound(const EHold *h, EHoldPace pace, long now)
{
 long left;

 if (pace == E_HOLD_ON_EVENT)
  return -1;
 left = h->tick_due_ms - now;
 if (left < 0)
  left = 0;
 return (int)left;
}

/**
 * e_hold_tick_due - Has the repeat deadline come? If so, set the next one.
 * @h: the hold; @now: the monotonic clock.
 *
 * The next tick follows the last due time so the pace does not drift; a hold
 * that fell a whole interval behind (the editor was busy) restarts from now,
 * so the user never sees a burst of catch-up steps.
 * Return: non-zero when a tick is due.
 */
static int e_hold_tick_due(EHold *h, long now)
{
 if (now < h->tick_due_ms)
  return 0;
 h->tick_due_ms += E_HOLD_REPEAT_MS;
 if (h->tick_due_ms <= now)
  h->tick_due_ms = now + E_HOLD_REPEAT_MS;
 return 1;
}

/**
 * e_hold_step_for - Does this wake make a step, and which one?
 * @h: the hold; @pace: how the caller steps; @wake: what woke the wait;
 * @now: the monotonic clock.
 *
 * A pointer event of a hold that steps per tick only updates e_mouse; it
 * never makes a step.
 * Return: the E_HOLD_STEP_* reason, or E_HOLD_NO_STEP when the turn goes
 * round again.
 */
static int e_hold_step_for(EHold *h, EHoldPace pace, EHoldWake wake, long now)
{
 if (pace == E_HOLD_ON_EVENT)
  return (wake == E_HOLD_WAKE_POINTER) ? E_HOLD_STEP_EVENT : E_HOLD_NO_STEP;
 if (pace == E_HOLD_EVENT_OR_TICK && wake == E_HOLD_WAKE_POINTER)
  return E_HOLD_STEP_EVENT;
 if (e_hold_tick_due(h, now))
  return E_HOLD_STEP_TICK;
 return E_HOLD_NO_STEP;
}

/**
 * e_hold_read_ended - The level read found no button down: say why.
 * @h: the hold.
 *
 * A display that is gone reports no button too, and that is not the user
 * letting go: the hold ends as lost, so the caller does not act on a click
 * that is not the user's.  Otherwise it notes the editor's own time of the
 * release, the one the repeat delay is counted against, so a test can tell a
 * click from a hold by the editor's clock and not by how late the release
 * reached it.
 */
static void e_hold_read_ended(EHold *h)
{
 if (h->level_lost)
 {
  h->why = E_HOLD_END_LOST;
  return;
 }
 h->why = E_HOLD_END_RELEASE;
 h->release_ms = (long)wpe_clock_ms();
}

/**
 * e_hold_note_step - Remember the cell and the mask of the step just made.
 * @h: the hold; @mask: the held mask the step is made with.
 *
 * The cell is in e_mouse, from the level read the step follows.
 */
static void e_hold_note_step(EHold *h, int mask)
{
 extern struct mouse e_mouse;

 h->step_mask = mask;
 h->step_x = e_mouse.x;
 h->step_y = e_mouse.y;
}

/**
 * e_hold_release_cell_is_new - Did the button come up on a cell no step was on?
 * @h: the hold, after a level read that found no button.
 * @pace: how the caller steps.
 *
 * What the user gets: a drag ends on the cell the pointer was let go on, also
 * when the terminal folded the last motion into the release, so a selection
 * or a window does not stop a cell short.  A repeating hold counts time, not
 * place, and a lost display has no cell to step on.
 * Return: non-zero when the release deserves one more step.
 */
static int e_hold_release_cell_is_new(const EHold *h, EHoldPace pace)
{
 extern struct mouse e_mouse;

 if (pace == E_HOLD_REPEAT || h->level_lost)
  return 0;
 return e_mouse.x != h->step_x || e_mouse.y != h->step_y;
}

/**
 * e_hold_last_step - The one step the release asks for: the caller steps on
 * the release's cell with the mask of the step before.
 * @h: the hold.
 * Return: the mask of the last step.
 */
static int e_hold_last_step(EHold *h)
{
 h->why = E_HOLD_STEP_LAST;
 h->steps++;
 return h->step_mask;
}

/**
 * e_hold_back_to_press - Put the pointer back on the cell the press was on.
 * @press: the pointer as the press left it, before the level read.
 *
 * The level read that found the button up published the cell the release was
 * read on.  The step that follows is the press's, so it is handed with the
 * press's cell, in cells and in the eighths a display reports.
 */
static void e_hold_back_to_press(const struct mouse *press)
{
 extern struct mouse e_mouse;

 e_mouse.x = press->x;
 e_mouse.y = press->y;
 s_hold_eighths_x = press->x * E_HOLD_CELL_SUBDIV;
 s_hold_eighths_y = press->y * E_HOLD_CELL_SUBDIV;
}

/**
 * e_hold_click_step - The click's own step, its release read before it.
 * @h: the hold; @press: the pointer as the press left it.
 *
 * The press and its release reached the editor in one read, so a repeating
 * hold finds no button down before it took a step.  The hold counts time and
 * the click was over before the repeat delay began: the caller gets the one
 * step the press asks for, on the cell pressed, and the call after it ends
 * the hold as a release.  What the user gets: a click on a scrollbar arrow
 * moves one step, however fast the button came up and however late a loaded
 * machine delivered it, and the steps the editor says it took are the steps
 * its caller took.
 * Return: the mask the step is handed with.
 */
static int e_hold_click_step(EHold *h, const struct mouse *press)
{
 e_hold_back_to_press(press);
 h->why = E_HOLD_STEP_LAST;
 h->steps++;
 e_hold_note_step(h, E_HOLD_MASK_BUTTON_UP);
 return E_HOLD_MASK_BUTTON_UP;
}

/**
 * e_hold_first_turn_released - The first level read found the button up.
 * @h: the hold; @pace: how the caller steps;
 * @press: the pointer as the press left it, before the level read.
 *
 * A press, its motion and its release that reach the editor in one read are
 * over when the hold begins.  What the user gets: a drag still goes from the
 * cell pressed to the cell let go on, as two steps, when the hold follows the
 * pointer, so a selection, a window or a menu title is not left on the cell
 * pressed, and a repeating hold still takes its click's own step.  Otherwise
 * (the release is on the cell pressed, a lost display) the hold simply ends.
 * Return: the press's mask for the step on the press's cell, 0 when the hold
 * is over.
 */
static int e_hold_first_turn_released(EHold *h, EHoldPace pace, const struct mouse *press)
{
 extern struct mouse e_mouse;

 if (h->level_lost)
 {
  e_hold_read_ended(h);
  return 0;
 }
 if (pace == E_HOLD_REPEAT)
  return e_hold_click_step(h, press);
 if (press->b == 0 || (e_mouse.x == press->x && e_mouse.y == press->y))
 {
  e_hold_read_ended(h);
  return 0;
 }
 h->release_x = e_mouse.x;
 h->release_y = e_mouse.y;
 h->release_eighths_x = s_hold_eighths_x;
 h->release_eighths_y = s_hold_eighths_y;
 e_hold_back_to_press(press);
 h->why = E_HOLD_STEP_FIRST;
 h->release_pending = 1;
 h->steps++;
 e_hold_note_step(h, press->b);
 return press->b;
}

/**
 * e_hold_release_step - The step on the cell the release was read on.
 * @h: the hold, after e_hold_first_turn_released.
 * Return: the mask of the step before.
 */
static int e_hold_release_step(EHold *h)
{
 extern struct mouse e_mouse;

 h->release_pending = 0;
 e_mouse.x = h->release_x;
 e_mouse.y = h->release_y;
 s_hold_eighths_x = h->release_eighths_x;
 s_hold_eighths_y = h->release_eighths_y;
 return e_hold_last_step(h);
}

/**
 * e_hold_first_turn - The first step of a hold: no wait.
 * @h: the hold; @pace: how the caller steps.
 *
 * A repeating hold waits E_HOLD_REPEAT_DELAY_MS before its first repeat, so
 * a click moves one step and a button held down starts to repeat after a
 * short pause; later repeats come every E_HOLD_REPEAT_MS.
 * Return: the mask, 0 when the button is already up.
 */
static int e_hold_first_turn(EHold *h, EHoldPace pace)
{
 extern struct mouse e_mouse;
 long first_ms = E_HOLD_REPEAT_MS;
 int mask;
 struct mouse press = e_mouse;

 h->repeating = (pace == E_HOLD_REPEAT);
 h->press_ms = (long)wpe_clock_ms();
 h->press_bit = press.b;
 h->press_x = press.x;
 h->press_y = press.y;
 mask = e_hold_level(h);
 if (!mask)
  return e_hold_first_turn_released(h, pace, &press);
 h->why = E_HOLD_STEP_FIRST;
 if (pace == E_HOLD_REPEAT)
  first_ms = E_HOLD_REPEAT_DELAY_MS;
 h->tick_due_ms = h->press_ms + first_ms;
 h->steps++;
 e_hold_note_step(h, mask);
 return mask;
}

/**
 * e_hold_trace_repeat - Say in the trace how a repeating hold went.
 * @h: the hold, at its end.
 *
 * One line: when the editor read the press and the release (its monotonic
 * clock in ms, the release -1 when the hold did not end by it) and the steps
 * the caller took.  A click shorter than the repeat delay by this clock has
 * one step, however late the release reached the editor.
 */
static void e_hold_trace_repeat(const EHold *h)
{
 if (!h->repeating)
  return;
 wpe_ui_trace("hold repeat press-read=%ld release-read=%ld steps=%d",
              h->press_ms, h->release_ms, h->steps);
}

/**
 * e_hold_over - Has the hold ended already?
 * @h: the hold.
 */
static int e_hold_over(const EHold *h)
{
 return h->why >= E_HOLD_END_RELEASE;
}

/**
 * e_hold_loop_resized - The desk was laid out under a hold that goes on: it
 * takes the new geometry.
 * @self: the EHold, as the loop was entered with it.
 */
static void e_hold_loop_resized(void *self)
{
 EHold *h = (EHold *)self;

 h->retrack_ok = h->retrack(h->retrack_ctx);
}

/**
 * e_hold_laid_out - Was the desk laid out for a new size in this wake?
 * @h: the hold; @wake: what the wait reported.
 *
 * The display says so itself (the terminal), or the owner takes the size the
 * display only noted (X11, Wayland).  A hold that goes on after a new size
 * is told in either case, once.
 * Return: non-zero when the desk has a new size.
 */
static int e_hold_laid_out(EHold *h, EHoldWake wake)
{
 if (wake == E_HOLD_WAKE_LAID_OUT)
 {
  if (h->retrack)
   e_hold_loop_resized(h);
  return 1;
 }
 return wpe_paint_loop_resized(&h->loop);
}

/**
 * e_hold_retracked - After a new size: can this hold go on?
 * @h: the hold, told of the new size.
 *
 * A hold that ends on a new size has no retrack and says no.
 * Return: non-zero when it takes the new geometry and goes on.
 */
static int e_hold_retracked(const EHold *h)
{
 return h->retrack != NULL && h->retrack_ok;
}

/**
 * e_hold_turn_ended - Does what a wake found end the hold?
 * @h: the hold; @wake: what the wait reported.
 *
 * The checks run after every wake, also a wake for a stream or a timer,
 * because a callback may have run in it: a key was typed (the key waits
 * for the reader after the hold), the display is gone, the desk was
 * laid out (by the display's slot, or by the size the owner takes here), or
 * another window is on top.
 * Return: non-zero when the hold is over; the reason is in h->why.
 */
static int e_hold_turn_ended(EHold *h, EHoldWake wake)
{
 if (wake == E_HOLD_WAKE_LOST)
 {
  h->why = E_HOLD_END_LOST;
  return 1;
 }
 if (wake == E_HOLD_WAKE_KEY)
 {
  h->why = E_HOLD_END_KEY;
  return 1;
 }
 if (e_hold_laid_out(h, wake) && !e_hold_retracked(h))
 {
  h->why = E_HOLD_END_LAID_OUT;
  return 1;
 }
 if (e_window_top_count() != h->top)
 {
  h->why = E_HOLD_END_TOP;
  return 1;
 }
 return 0;
}

/**
 * e_hold_begin - A button is held: the hold owns the screen from here.
 * @h: the hold, filled in; @what: names it in the trace, a string that lives
 * as long as the editor.
 *
 * Paints that arrive meanwhile (a reply, a stop, program output) are kept and
 * drawn after the hold, whichever display.  The pointer is grabbed so the
 * release reaches the editor wherever the pointer is.
 */
void e_hold_begin(EHold *h, const char *what)
{
 e_hold_begin_retracking(h, what, NULL, NULL);
}

/**
 * e_hold_begin_retracking - A button is held on a drag with a track of its own.
 * @h: the hold, filled in; @what: as e_hold_begin.
 * @retrack: takes the geometry the desk has after a new size, or NULL for a
 * hold that ends on one; @ctx: what @retrack works on.
 *
 * What the user gets: a scrollbar thumb goes on following the pointer on the
 * track the window has after it was resized with the button down.
 */
void e_hold_begin_retracking(EHold *h, const char *what, EHoldRetrack retrack, void *ctx)
{
 h->loop.what = what;
 h->retrack = retrack;
 h->retrack_ctx = ctx;
 h->retrack_ok = 0;
 h->loop.resized = retrack ? e_hold_loop_resized : NULL;
 h->loop.self = h;
 h->top = e_window_top_count();
 h->buttons = 0;
 h->why = E_HOLD_STEP_FIRST;
 h->tick_due_ms = 0;
 h->turns = 0;
 h->repeating = 0;
 h->steps = 0;
 h->press_ms = 0;
 h->release_ms = -1;
 h->level_lost = 0;
 h->press_bit = 0;
 h->press_x = 0;
 h->press_y = 0;
 h->step_mask = 0;
 h->step_x = 0;
 h->step_y = 0;
 h->release_pending = 0;
 wpe_paint_loop_enter(&h->loop);
 fk_u_grab_pointer(1);
}

/**
 * e_hold_next - The next step of a held button, or the end of the hold.
 * @h: the hold; @pace: when a step is due.
 *
 * The first call returns at once with the mask when a button is down; each
 * later call sleeps in the editor's loop (so the end request and every other
 * stream are served) until the pointer spoke, the repeat deadline came or
 * the hold is over.  The caller steps while this returns non-zero; the
 * position is in e_mouse.  When the button comes up on a cell no step has
 * been on, a hold that follows the pointer answers one more step there (the
 * release's own cell), and the call after it answers 0.  After 0 the caller
 * asks e_hold_ended_by_release before it acts on the click.
 * Return: the held button mask, 0 when the hold is over.
 */
int e_hold_next(EHold *h, EHoldPace pace)
{
 if (h->why == E_HOLD_STEP_LAST)
 {
  e_hold_read_ended(h);
  return 0;
 }
 if (h->release_pending)
  return e_hold_release_step(h);
 if (e_hold_over(h))
  return 0;
 if (h->turns++ == 0)
  return e_hold_first_turn(h, pace);
 for (;;)
 {
  long now = (long)wpe_clock_ms();
  EHoldWake wake = e_hold_wait(e_hold_bound(h, pace, now));
  int mask;
  int why;

  if (e_hold_turn_ended(h, wake))
   return 0;
  mask = e_hold_level(h);
  if (!mask)
  {
   if (!e_hold_release_cell_is_new(h, pace))
   {
    e_hold_read_ended(h);
    return 0;
   }
   return e_hold_last_step(h);
  }
  why = e_hold_step_for(h, pace, wake, (long)wpe_clock_ms());
  if (why != E_HOLD_NO_STEP)
  {
   h->why = (EHoldWhy)why;
   h->steps++;
   e_hold_note_step(h, mask);
   return mask;
  }
 }
}

/**
 * e_hold_step_is_tick - Was the step e_hold_next just returned a repeat?
 * @h: the hold.
 *
 * A caller that follows the pointer and also repeats tells its two steps
 * apart by this.
 */
int e_hold_step_is_tick(const EHold *h)
{
 return h->why == E_HOLD_STEP_TICK;
}

/**
 * e_hold_ended_by_release - Did the user let the button go?
 * @h: the hold, after e_hold_next returned 0.
 *
 * A caller acts on the click (opens the file, chooses the menu entry,
 * commits the move) only when this is true.  When another window came on
 * top, the desk was laid out, a key was typed or the display was lost, the
 * click is not the
 * user's: the caller touches nothing of its window and returns what its
 * handler returns for "nothing to do".
 */
int e_hold_ended_by_release(const EHold *h)
{
 return h->why == E_HOLD_END_RELEASE;
}

/**
 * e_hold_wait_release - Wait, in the editor's loop, for the button to come up.
 * @h: the hold whose button was not seen released.
 *
 * Used when the hold ended for another reason: the release is read before
 * the grab is let go, so it never reaches another handler as a click.  A
 * noted size is taken at each wake.
 */
static void e_hold_wait_release(EHold *h)
{
 while (e_hold_level(h))
 {
  if (e_hold_wait(-1) == E_HOLD_WAKE_LOST)
   return;
  wpe_paint_loop_resized(&h->loop);
 }
}

/**
 * e_hold_desk_replay - Draw the whole desk again, for the window on top.
 * @data: unused.
 *
 * Asked at the end of a hold that another window or a new size cut short:
 * the screen shows what the hold drew last, the owner draws the desk once
 * the editor is back in its key loop.
 */
static void e_hold_desk_replay(void *data)
{
 ECNT *cn = WpeEditor;

 (void)data;
 if (cn && cn->mxedt > 0)
  e_repaint_desk(cn->f[cn->mxedt]);
}

/**
 * e_hold_end - The hold is over: give the pointer and the screen back.
 * @h: the hold.
 *
 * In this order: when the hold was cut short, the release is read first (in
 * the loop, so the end request is still served); then the grab is let go,
 * because only now has the release been read; then, for a cut short hold,
 * the desk's repaint is asked of the paint owner before the hold leaves the
 * screen, so the key loop replays it with what else waited.
 */
void e_hold_end(EHold *h)
{
 int cut_short = (h->why == E_HOLD_END_TOP || h->why == E_HOLD_END_LAID_OUT);

 e_hold_trace_repeat(h);
 if (cut_short)
  e_hold_wait_release(h);
 fk_u_grab_pointer(0);
 if (cut_short)
  wpe_paint_request(e_hold_desk_replay, NULL, E_HOLD_DESK_WHAT);
 wpe_paint_loop_leave(&h->loop);
}

/**
 * e_hold_until_release - Wait for the user to let the button go.
 * @what: names the wait in the trace.
 *
 * For a click whose action comes after the release (a menu entry, a dialog
 * button, a page jump on a scrollbar track).  What the user gets: a terminate
 * request, a child's end or a reply is served while the button is down, and
 * the editor never spins.
 * Return: 1 when the release ended the wait (act on the click), 0 when the
 * hold was cut short by another window, a new size or a lost display.
 */
int e_hold_until_release(const char *what)
{
 EHold h;
 int released;

 e_hold_begin(&h, what);
 while (e_hold_next(&h, E_HOLD_ON_EVENT))
  ;
 released = e_hold_ended_by_release(&h);
 e_hold_end(&h);
 return released;
}

/**
 * e_hold_follow - Follow the pointer with @step for as long as the button is down.
 * @what: names the wait in the trace.
 * @pace: when a step is due (see EHoldPace).
 * @step: what one step does; it reads the cell it is handed, never the
 * display.
 * @ctx: what @step works on.
 *
 * What the user gets: a window, a dialog, a scrollbar thumb or a text
 * selection follows the pointer while the button is down, the editor sleeps
 * between the pointer's moves, and a request to end it, a key, a new size or
 * another window on top ends the drag where it stands instead of leaving the
 * editor deaf to them.
 * Return: why the hold ended (E_HOLD_END_*).  The caller finishes its drag on
 * a release, and touches nothing of the desk when the reason is a change of
 * the desk (e_hold_why_is_desk_change).
 */
EHoldWhy e_hold_follow(const char *what, EHoldPace pace, EHoldStep step, void *ctx)
{
 return e_hold_follow_retracking(what, pace, step, NULL, ctx);
}

/**
 * e_hold_follow_retracking - Follow the pointer with @step, and go on after a
 * new size.
 * @what, @pace, @step, @ctx: as e_hold_follow.
 * @retrack: takes the geometry the desk has after a new size and says whether
 * the drag can go on; NULL ends the drag on a new size, as e_hold_follow does.
 *
 * What the user gets: a scrollbar thumb dragged while the window is resized
 * keeps following the pointer on the track the window has now; when the
 * window has no track left the drag ends where it stands.
 * Return: why the hold ended, as e_hold_follow.
 */
EHoldWhy e_hold_follow_retracking(const char *what, EHoldPace pace, EHoldStep step,
                                  EHoldRetrack retrack, void *ctx)
{
 extern struct mouse e_mouse;
 EHold h;
 EHoldWhy why;

 e_hold_begin_retracking(&h, what, retrack, retrack ? ctx : NULL);
 while (e_hold_next(&h, pace))
  step(ctx, e_mouse.x, e_mouse.y);
 why = h.why;
 e_hold_end(&h);
 return why;
}

/**
 * e_hold_why_is_desk_change - Did the desk change under the hold?
 * @why: the reason e_hold_follow returned.
 *
 * True when another window came on top or the desk was laid out again: the
 * windows and the screen are not where the drag left them, so the caller
 * draws nothing of its own and the owner repaints the desk.
 */
int e_hold_why_is_desk_change(EHoldWhy why)
{
 return why == E_HOLD_END_TOP || why == E_HOLD_END_LAID_OUT;
}
