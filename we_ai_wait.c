/* we_ai_wait.c -- see we_ai_wait.h.

   The turn of the wait is the one the commit hooks' wait has always run: serve the display, take the
   box's keys, lay the box out again after a resize, say the seconds, wait for the loop for at most one
   second.  The waits are kept as a stack, the box and its clock belong to the wait that opened it. */
#include "config.h"
#include "messages.h"
#include "edit.h"
#include "we_ai.h"
#include "we_ai_wait.h"
#include "we_fdloop.h"
#include "we_paint.h"
#include "we_fmt.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define AI_WAIT_TICK_MS        1000   /* the slice of one turn of the wait, at most */
#define AI_WAIT_EMPTY_WAKES    2      /* input wakes in a row that took no key, before the rest of the slice is waited quietly */
#define AI_WAIT_KEYS_PER_WAKE  64     /* the most keys taken in one turn */
#define AI_WAIT_SLICE_SLACK_MS 50     /* a timeout this much short of its slice means the loop had nothing to wait on */
#define AI_WAIT_QUEUED_ENV     "XWPE_TEST_WAIT_KEY_QUEUED"   /* the test seam: one Esc handed over without a readable descriptor */

/** The waits in progress, the innermost first.  The loop's predicate takes no argument. */
static WpeAiWaitRun *ai_wait_top;

/** The box of the stack, its clock and the screen size it was last laid out for. */
static struct wpe_ai_wait_box *ai_wait_box;
static long ai_wait_box_start_ms;
static int  ai_wait_laid_cols, ai_wait_laid_rows;

/** ai_wait_now_ms - The monotonic clock, in milliseconds. */
static long ai_wait_now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/**
 * wpe_ai_wait_run_init - Prepare a run for its wait and start its clock.
 * @r: the run; @f: a window of the editor, where the box opens; @words: what the box says; @flags: WPE_AI_WAIT_*.
 *
 * What the user gets: the seconds in the box count from here, so they cover the room's making and the
 * command's start as well as the command.
 */
void wpe_ai_wait_run_init(WpeAiWaitRun *r, struct FNST *f, const WpeAiWaitWords *words, int flags)
{
 memset(r, 0, sizeof *r);
 r->f = f;
 r->words = words;
 r->flags = flags;
 r->start_ms = ai_wait_now_ms();
}

/** wpe_ai_wait_run_done - The capture's done: keep what the run said, and how it ended. */
void wpe_ai_wait_run_done(char *result, int status, int timed_out, void *ud)
{
 WpeAiWaitRun *r = ud;

 r->result = result;
 r->status = status;
 r->timed_out = timed_out;
 r->dropped = wpe_ai_capture_dropped();
 r->cap = NULL;
 r->done = 1;
}

/** ai_wait_over - The loop's predicate: the run is over, or the editor must end. */
static int ai_wait_over(void)
{
 return !ai_wait_top || ai_wait_top->done || wpe_end_requested();
}

/** ai_wait_body - The box's body row: the words of the innermost wait and the seconds since the box's clock began, never a count of slices. */
static void ai_wait_body(char *out, size_t sz)
{
 (void)wpe_fmt_shown(out, sz, "%s (%ld s)", ai_wait_top->words->words, (ai_wait_now_ms() - ai_wait_box_start_ms) / 1000);
}

/**
 * ai_wait_open - Paint the box, and keep what was typed before it.
 * @r: the run that opens it.
 *
 * What the user gets: what was typed before the box was on the screen (with the Enter of the commit
 * message) is kept and given back after the box closes; an Esc among it is not kept, it stops the
 * wait at the first turn (Esc always means stop).
 */
static void ai_wait_open(WpeAiWaitRun *r)
{
 char body[64];

 ai_wait_box_start_ms = r->start_ms;
 ai_wait_body(body, sizeof body);
 ai_wait_box = wpe_ai_wait_box_open(r->f, r->words->title, body, r->words->keys);
 ai_wait_laid_cols = MAXSCOL;
 ai_wait_laid_rows = MAXSLNS;
 wpe_paint_keys_hold(r->words->hold);
}

/** ai_wait_paint - Say the seconds again. */
static void ai_wait_paint(void)
{
 char body[64];

 ai_wait_body(body, sizeof body);
 wpe_ai_wait_box_say(ai_wait_box, body);
}

/**
 * ai_wait_keys - Take what was typed.
 * @r: the run; @resized: set to 1 when a resize was among the keys; @taken: the keys taken.
 * Return: 1 when Esc was among the keys.  Every other key and every click is ignored and counted.
 */
static int ai_wait_keys(WpeAiWaitRun *r, int *resized, int *taken)
{
 int i;

 *taken = 0;
 if (r->queued_esc) {
  r->queued_esc = 0;
  return 1;
 }
 for (i = 0; i < AI_WAIT_KEYS_PER_WAKE; i++) {
  int k = wpe_paint_keys_wait_key();

  if (k == 0) break;
  (*taken)++;
  if (k == WPE_ESC) return 1;
  if (k == WPE_RESIZE) *resized = 1;
  else r->ignored++;
 }
 return 0;
}

/** ai_wait_serve - Serve the display, so a window that was covered is drawn again; 1 when the screen's size changed. */
static int ai_wait_serve(void)
{
 int cols = MAXSCOL, rows = MAXSLNS;

 if (e_u_serve_display) (*e_u_serve_display)();
 return cols != MAXSCOL || rows != MAXSLNS;
}

/** ai_wait_slice - The time to the next whole second since the box's clock began, at most AI_WAIT_TICK_MS. */
static long ai_wait_slice(const WpeAiWaitRun *r)
{
 long since = ai_wait_box ? ai_wait_box_start_ms : r->start_ms;
 long into = (ai_wait_now_ms() - since) % AI_WAIT_TICK_MS;
 long slice = AI_WAIT_TICK_MS - into;

 return slice < 1 ? 1 : slice;
}

/** ai_wait_relay - Lay the box out again after a resize. */
static void ai_wait_relay(const WpeAiWaitRun *r)
{
 ai_wait_laid_cols = MAXSCOL;
 ai_wait_laid_rows = MAXSLNS;
 wpe_ai_wait_box_relayout(ai_wait_box);
 wpe_ai_trace("%s wait relaid", r->words->trace);
}

/**
 * ai_wait_boxed - The part of a turn that belongs to the box: its keys, its layout, its seconds.
 * @r: the run; @resized: 1 when the display's own wait already saw a resize.
 * Return: 1 when Esc was among the keys.
 */
static int ai_wait_boxed(WpeAiWaitRun *r, int resized)
{
 int taken, esc;

 esc = ai_wait_keys(r, &resized, &taken);
 if (esc) return 1;
 if (r->woke_for_input) r->empty_wakes = taken ? 0 : r->empty_wakes + 1;   /* an input wake that gave no key is empty */
 if (ai_wait_laid_cols != MAXSCOL || ai_wait_laid_rows != MAXSLNS) resized = 1;   /* the display's own wait may have taken the resize */
 if (resized) ai_wait_relay(r);
 ai_wait_paint();
 return 0;
}

/**
 * ai_wait_turn - One turn of the wait.
 * @r: the run.
 * Return: WPE_AI_WAIT_WHOLE to go on waiting, or the outcome that ends it (WPE_AI_WAIT_STOPPED).
 *
 * A run that is not voiced reads no key and waits muted, so what was typed stays queued.  In this
 * order: serve the display; take the keys (at every turn, so an Esc already queued waits a
 * second at most); lay the box out again after a resize; say the seconds; wait for the slice.  After
 * AI_WAIT_EMPTY_WAKES wakes in a row that took no key the rest of the slice is waited with every
 * unread descriptor muted, so an input that ended without a hang-up does not spin the editor.
 */
static int ai_wait_turn(WpeAiWaitRun *r)
{
 int resized = ai_wait_serve(), rc;
 int voiced = (r->flags & WPE_AI_WAIT_VOICE_NOW) != 0;   /* a run that asked for its box reads keys even if the box could not open */
 long slice, t0;

 if (voiced && ai_wait_boxed(r, resized)) return WPE_AI_WAIT_STOPPED;
 r->woke_for_input = 0;
 slice = ai_wait_slice(r);
 t0 = ai_wait_now_ms();
 if (!voiced || r->empty_wakes >= AI_WAIT_EMPTY_WAKES) rc = wpe_fd_wait_serving(ai_wait_over, r->words->what, -1, NULL, slice);
 else                                       rc = wpe_fd_wait_for(ai_wait_over, slice, r->words->what);
 r->woke_for_input = rc == WPE_WAIT_INPUT;
 if (rc == WPE_WAIT_TIMEOUT && ai_wait_now_ms() - t0 + AI_WAIT_SLICE_SLACK_MS < slice) {
  wpe_ai_trace("%s lost", r->words->trace);
  return WPE_AI_WAIT_STOPPED;
 }
 return WPE_AI_WAIT_WHOLE;
}

/** ai_wait_push - Put @r on the stack of waits. */
static void ai_wait_push(WpeAiWaitRun *r)
{
 r->under = ai_wait_top;
 ai_wait_top = r;
}

/** ai_wait_pop - Take @r off the stack of waits: from now on a wait started by anything @r does is above what was below it. */
static void ai_wait_pop(WpeAiWaitRun *r)
{
 ai_wait_top = r->under;
 r->under = NULL;
}

/** ai_wait_loop - Take turns until the run is done, or the editor must end, or a turn stops the wait. */
static int ai_wait_loop(WpeAiWaitRun *r)
{
 for (;;) {
  int step;

  if (r->done) return r->timed_out ? WPE_AI_WAIT_LATE : WPE_AI_WAIT_WHOLE;
  if (wpe_end_requested()) return WPE_AI_WAIT_ENDING;
  step = ai_wait_turn(r);
  if (step != WPE_AI_WAIT_WHOLE) return step;
 }
}

/**
 * wpe_ai_wait_run - Wait for @r in the box, until its command ends, Esc, or the editor must end.
 *
 * What the user gets: a command that hangs is stopped with one key; the box closes by itself when the
 * command ends; nothing else typed meanwhile reaches the text.  The run leaves the stack before it is
 * cancelled, so a wait that the cancel itself starts is above what was below it.
 */
int wpe_ai_wait_run(WpeAiWaitRun *r)
{
 int how, opened = 0;

 r->queued_esc = getenv(AI_WAIT_QUEUED_ENV) != NULL;
 ai_wait_push(r);
 if ((r->flags & WPE_AI_WAIT_VOICE_NOW) && !ai_wait_box) {
  ai_wait_open(r);                  /* the box enters the screen owner's modal state itself */
  opened = 1;
  wpe_ai_trace("%s wait open", r->words->trace);   /* a key sent after this line is the box's */
 }
 how = ai_wait_loop(r);
 ai_wait_pop(r);
 if ((how == WPE_AI_WAIT_STOPPED || how == WPE_AI_WAIT_ENDING) && r->cap) {
  wpe_ai_capture_cancel(r->cap);
  r->cap = NULL;
 }
 if (opened) {
  wpe_ai_wait_box_close(ai_wait_box);
  ai_wait_box = NULL;
  r->ignored += wpe_paint_keys_release(r->words->hold);   /* what was typed while the box was up never arrives */
  wpe_ai_trace("%s wait ignored=%d", r->words->trace, r->ignored);
 }
 return how;
}
