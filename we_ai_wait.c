/* we_ai_wait.c -- see we_ai_wait.h.

   The turn of the wait is the one the commit hooks' wait has always run: serve the display, take the
   box's keys, lay the box out again after a resize, say the seconds, wait for the loop for at most one
   second.  The waits are kept as a stack, and the families they belong to as a second one (the levels).
   The box and its clock belong to the outermost level that speaks. */
#include "config.h"
#include "messages.h"
#include "edit.h"
#include "we_ai.h"
#include "we_ai_wait.h"
#include "we_fdloop.h"
#include "we_paint.h"
#include "we_testseam.h"
#include "we_fmt.h"
#include "we_read.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define AI_WAIT_TICK_MS        1000   /* the slice of one turn of the wait, at most */
#define AI_WAIT_EMPTY_WAKES    2      /* input wakes in a row that took no key, before the rest of the slice is waited quietly */
#define AI_WAIT_WORK_LOOK_MS   50     /* work without a command looks at the keys this often, however often it asks */
#define AI_WAIT_KEYS_PER_WAKE  64    /* the most keys taken in one turn */
#define AI_WAIT_SLICE_SLACK_MS 50     /* a timeout this much short of its slice means the loop had nothing to wait on */
#define AI_WAIT_STALL_MS       2000   /* a turn, or a quiet time with no box, this much past its due time is said once in the trace */
/* The test seam wait-key-queued (we_testseam.h): one Esc handed over without a readable descriptor. */
#define AI_WAIT_KEYS_HELD      " Esc is held until this is done "   /* the key row while a level holds Esc off */
#define AI_WAIT_OUTSIDE_TRACE  "kept wait outside a scope"
#define AI_WAIT_NO_BOX_WORDS   "waiting"
#define AI_WAIT_UNSCOPED_FAMILY "unscoped"   /* the family of a start nobody waits for and no level owns: the assistant's own command */

/** The words of a wait that belongs to no level: it speaks nowhere, they only name it for the loop and the trace. */
static const WpeAiWaitWords ai_wait_outside_words = {
 "the assistant's command", "Waiting", AI_WAIT_NO_BOX_WORDS, "", "kept wait", "kept-wait"
};

/** The waits in progress, the innermost first.  The loop's predicate takes no argument. */
static WpeAiWaitRun *ai_wait_top;
static int           ai_wait_count;

/** The levels open, the innermost first. */
static WpeAiWaitScope *ai_level_top;

/** The box of the stack, the level that owns it, its clock and the screen size it was last laid out for. */
static struct wpe_ai_wait_box *ai_wait_box;
static WpeAiWaitScope *ai_wait_box_owner;
static WpeAiWaitScope *ai_wait_box_refused;    /* the owner a box could not be opened for: not asked again */
static long ai_wait_box_start_ms;
static int  ai_wait_laid_cols, ai_wait_laid_rows;
static int  ai_wait_box_ignored;               /* keys the box took and dropped since it opened */
static char ai_wait_painted[64];               /* the words the box shows now, so a turn paints only when they change */
#define AI_WAIT_ROW_MAX 160
#define AI_WAIT_ROW_FMT "The assistant is %s (%ld s): what you type is kept"
static char ai_wait_row_line[AI_WAIT_ROW_MAX];   /* what the status row says for a wait with no box, "" when nothing */
static int  ai_wait_esc_queued;               /* the test seam's one Esc, for the box of a family that opens at once (the hooks) */

/** ai_wait_now_ms - The monotonic clock, in milliseconds. */
static long ai_wait_now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- the levels ---------------------------------------------------------------------------------- */

/**
 * ai_level_matching - The level a start made now belongs to.
 *
 * The innermost open level whose number of waits at its enter equals the waits on the stack now: what a
 * callback starts under a wait is deeper and belongs to no level of the family that waits.
 * Return: the level, or NULL outside every scope.
 */
static WpeAiWaitScope *ai_level_matching(void)
{
 WpeAiWaitScope *s;

 for (s = ai_level_top; s; s = s->under)
  if (s->depth == ai_wait_count) return s;
 return NULL;
}

/** ai_level_voicing - The outermost open level that speaks (owns the box), or NULL. */
static WpeAiWaitScope *ai_level_voicing(void)
{
 WpeAiWaitScope *s, *found = NULL;

 for (s = ai_level_top; s; s = s->under)
  if (!(s->flags & WPE_AI_WAIT_SILENT)) found = s;
 return found;
}

/** ai_level_speaking - The innermost open level that speaks: the box says its words. */
static WpeAiWaitScope *ai_level_speaking(void)
{
 WpeAiWaitScope *s;

 for (s = ai_level_top; s; s = s->under)
  if (!(s->flags & WPE_AI_WAIT_SILENT)) return s;
 return NULL;
}

/** ai_level_holding - Does an open level hold Esc off? */
static int ai_level_holding(void)
{
 WpeAiWaitScope *s;

 for (s = ai_level_top; s; s = s->under)
  if (s->flags & WPE_AI_WAIT_HOLD_STOP) return 1;
 return 0;
}

/** ai_level_begins_work - Is the outermost open level one that begins work he asked for? */
static int ai_level_begins_work(void)
{
 WpeAiWaitScope *s = ai_level_top;

 while (s && s->under) s = s->under;
 return s && (s->flags & WPE_AI_WAIT_LEAVE_AFTER) != 0;
}

/**
 * ai_level_mark - Say how a level ended, once.
 * @s: the level; @outcome: WPE_AI_WAIT_*.
 *
 * The first outcome stays, except the editor's end, which wins over every other.
 */
static void ai_level_mark(WpeAiWaitScope *s, int outcome)
{
 if (s->outcome == WPE_AI_WAIT_WHOLE || outcome == WPE_AI_WAIT_ENDING) s->outcome = outcome;
}

/**
 * ai_wait_mark_all - Stop every open level and every wait on the stack.
 * @outcome: WPE_AI_WAIT_STOPPED or _ENDING.
 *
 * Esc has to end the outer waits too: they are C frames, and the outer one cannot return before the inner one does.
 */
static void ai_wait_mark_all(int outcome)
{
 WpeAiWaitScope *s;
 WpeAiWaitRun *r;

 for (s = ai_level_top; s; s = s->under) ai_level_mark(s, outcome);
 for (r = ai_wait_top; r; r = r->under) r->stopped = 1;
}

/**
 * ai_wait_words_in_use - The words the trace lines and the loop's name of this wait use.
 * Return: the innermost level's that speaks, else the innermost level's, else the words of a wait outside every scope.
 */
static const WpeAiWaitWords *ai_wait_words_in_use(void)
{
 WpeAiWaitScope *s = ai_level_speaking();

 if (s) return s->words;
 return ai_level_top ? ai_level_top->words : &ai_wait_outside_words;
}

void wpe_ai_wait_scope_enter(WpeAiWaitScope *s, const WpeAiWaitWords *words, int flags)
{
 memset(s, 0, sizeof *s);
 s->words = words;
 s->flags = flags;
 s->outcome = WPE_AI_WAIT_WHOLE;
 s->depth = ai_wait_count;
 s->start_ms = ai_wait_now_ms();
 s->under = ai_level_top;
 ai_level_top = s;
}

static void ai_wait_box_close_owned(void);
static void ai_wait_row_over(const WpeAiWaitScope *s);

static int ai_wait_leave_asked;   /* the user typed Alt-X or closed the window while a box was up: the quit is owed when the last level ends */
#define AI_WAIT_LEAVE_TWICE 2     /* ... and he did it again: he leaves, whatever became of the wait */
static int ai_wait_leave_queued;  /* the quit is on the paint owner's turn already */
static int ai_wait_insists;       /* he wished to leave twice before a task's checkpoint was there: the task that waits for it is not asked about */
static int ai_wait_begins;        /* a level that begins work has just ended whole, and that work is not there yet */

int wpe_ai_wait_work_begins(void)
{
 return ai_wait_begins;
}

int wpe_ai_wait_leave_insists(void)
{
 return ai_wait_insists;
}

/**
 * ai_wait_leave_run - At the paint owner's turn: the user's wish to leave, put to the quit's own question.
 */
static void ai_wait_leave_run(void *data)
{
 (void)data;
 ai_wait_leave_asked = 0;
 ai_wait_leave_queued = 0;
 wpe_ai_trace("wait leave asked");
 e_quit(WpeEditor->f[WpeEditor->mxedt]);
 ai_wait_insists = 0;                  /* he answered No to something else: the next wish is a new one */
}

/**
 * ai_wait_leave_deliver - The last level of waits is over: put the user's wish to leave to the quit's own question.
 *
 * What the user gets: the quit asks what it always asks (unsaved files, the review).  No leaves the editor open
 * with the work stopped.  The question reads keys, so the paint owner's key gate decides: it runs at once when
 * the wait was reached from the user's own key, and at the key loop's next turn when a callback is on the stack
 * (the end of a command), so it never opens a dialog under a callback.
 */
static void ai_wait_leave_deliver(void)
{
 if (!ai_wait_leave_asked || ai_level_top || ai_wait_top) return;
 if (ai_wait_leave_queued) return;
 if (wpe_paint_key_work(ai_wait_leave_run, NULL, "leave wish") == WPE_KEY_WORK_RAN) return;
 if (wpe_paint_at_every_turn(ai_wait_leave_run, NULL, "leave wish") == WPE_PAINT_REFUSED) return;
 ai_wait_leave_queued = 1;
}

int wpe_ai_wait_scope_leave(WpeAiWaitScope *s)
{
 int outcome;

 ai_wait_row_over(s);
 if (ai_wait_box_owner == s) ai_wait_box_close_owned();
 if (ai_wait_box_refused == s) ai_wait_box_refused = NULL;
 if (ai_level_top == s) ai_level_top = s->under;
 if (!ai_level_top) wpe_ai_wait_part(NULL);
 s->under = NULL;
 outcome = s->outcome;
 if ((s->flags & WPE_AI_WAIT_LEAVE_AFTER) && outcome != WPE_AI_WAIT_WHOLE) {
  ai_wait_insists = ai_wait_leave_asked >= AI_WAIT_LEAVE_TWICE;
  if (!ai_wait_insists)
   ai_wait_leave_asked = 0;    /* nothing begins that the quit could name: he stays, and the pane says why */
 }
 ai_wait_begins =(s->flags & WPE_AI_WAIT_LEAVE_AFTER) && outcome == WPE_AI_WAIT_WHOLE;
 ai_wait_leave_deliver();
 ai_wait_begins = 0;
 return outcome;
}

int wpe_ai_wait_scope_over(void)
{
 WpeAiWaitScope *s = ai_level_matching();

 return s && s->outcome != WPE_AI_WAIT_WHOLE;
}

int wpe_ai_wait_scope_stopped_by_key(void)
{
 WpeAiWaitScope *s = ai_level_matching();

 return s && s->outcome == WPE_AI_WAIT_STOPPED;
}

int wpe_ai_wait_start_refused(void)
{
 if (!wpe_ai_wait_scope_over()) return 0;
 wpe_ai_trace("kept wait start refused");
 return 1;
}

const char *wpe_ai_wait_start_family(int waited)
{
 WpeAiWaitScope *s = ai_level_matching();

 if (s) return s->words->hold;
 return waited ? ai_wait_outside_words.hold : AI_WAIT_UNSCOPED_FAMILY;
}

int wpe_ai_wait_depth(void)
{
 return ai_wait_count;
}

int wpe_ai_wait_in_look(void)
{
 WpeAiWaitScope *s;

 for (s = ai_level_top; s; s = s->under)
  if (s->flags & WPE_AI_WAIT_LOOK) return s->depth == ai_wait_count;
 return 0;
}

int wpe_ai_wait_look_outcome(void)
{
 WpeAiWaitScope *s;

 for (s = ai_level_top; s; s = s->under)
  if (s->flags & WPE_AI_WAIT_LOOK) return s->outcome;
 return WPE_AI_WAIT_WHOLE;
}

/* ---- one command ------------------------------------------------------------------------------- */

/**
 * wpe_ai_wait_run_init - Prepare a run for its wait.
 * @r: the run.
 */
void wpe_ai_wait_run_init(WpeAiWaitRun *r)
{
 memset(r, 0, sizeof *r);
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

/** The test's hold of the quiet second (see ai_wait_quiet_arm): none, held, released and not yet seen, seen. */
enum { AI_QUIET_NONE, AI_QUIET_HOLDING, AI_QUIET_RELEASED, AI_QUIET_DONE };
static int ai_wait_quiet_state = AI_QUIET_NONE;
static int ai_wait_quiet_checked;              /* a box's quiet second was held by the test: the hold is used once per run of the editor */

/** ai_wait_over - The loop's predicate: the run is over, stopped by a key, the editor must end, or the test lifted its hold. */
static int ai_wait_over(void)
{
 return !ai_wait_top || ai_wait_top->done || ai_wait_top->stopped || wpe_end_requested()
        || ai_wait_quiet_state == AI_QUIET_RELEASED;
}

/* ---- the box ------------------------------------------------------------------------------------ */

static char ai_wait_part[48];      /* what a long family is at now, said in place of its words; "" for none */

static int ai_wait_late_goes_on;    /* the command being waited for may run out of its time: its caller asks again */

/** wpe_ai_wait_late_ends - See we_ai_wait.h. */
void wpe_ai_wait_late_ends(int ends)
{
 ai_wait_late_goes_on = !ends;
}

/** wpe_ai_wait_part - See we_ai_wait.h. */
void wpe_ai_wait_part(const char *words)
{
 WPE_FMT_SHOWN(ai_wait_part, "%s", words ? words : "");
}

/** ai_wait_words_said - What the box or the row says of a level: the part it is at, else its own words. */
static const char *ai_wait_words_said(const WpeAiWaitWords *w)
{
 return ai_wait_part[0] ? ai_wait_part : w->words;
}

/* What the box says once the user pressed Alt-X while work he asked for begins; it fits the box's 36 columns. */
#define AI_WAIT_THEN_QUIT "the quit asks after this"

/** ai_wait_body - The box's body row: the words of the innermost level that speaks and the seconds since the box's clock began, never a count of slices. */
static void ai_wait_body(char *out, size_t sz)
{
 const char *words = ai_wait_words_said(ai_wait_words_in_use());

 if (ai_wait_leave_asked && ai_level_begins_work())
  words = AI_WAIT_THEN_QUIT;
 (void)wpe_fmt_shown(out, sz, "%s (%ld s)", words, (ai_wait_now_ms() - ai_wait_box_start_ms) / 1000);
}

/**
 * ai_wait_box_make - Open the waiting box, or answer that it cannot be (no window to anchor it, no memory).
 * @title, @body, @hint: what the box says.
 *
 * A test arms the "wait-box" fault of the test seams to make the box refuse, the one way to meet a box that
 * cannot open on a machine that has memory and a window.
 * Return: the box, or NULL.
 */
static struct wpe_ai_wait_box *ai_wait_box_make(const char *title, const char *body, const char *hint)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_WAIT_BOX) > 0) return NULL;
 return wpe_ai_wait_box_open(title, body, hint);
}

/**
 * ai_wait_open - Paint the box, and keep what was typed before it.
 * @owner: the outermost level that speaks.
 *
 * What the user gets: what was typed before the box was on the screen (with the Enter of the commit
 * message) is kept and given back after the box closes; an Esc among it is not kept, it stops the
 * wait at the first turn (Esc always means stop).  A level that speaks only after its quiet second, with no
 * window to anchor its box, goes on without a box and holds nothing: what was typed stays with the display.
 * A level that asked for its box at once (the user's own hooks) still holds the keys and reads Esc, box or no box,
 * so a hook that hangs can always be stopped.
 */
static void ai_wait_open(WpeAiWaitScope *owner)
{
 char body[64];
 const WpeAiWaitWords *w = owner->words;

 ai_wait_box_start_ms = owner->start_ms;
 ai_wait_body(body, sizeof body);
 WPE_FMT_SHOWN(ai_wait_painted, "%s", body);     /* the box opens with these words */
 ai_wait_box = ai_wait_box_make(w->title, body, ai_level_holding() ? AI_WAIT_KEYS_HELD : w->keys);
 if (!ai_wait_box) wpe_ai_trace("%s wait refused after=%ld", w->trace, ai_wait_now_ms() - owner->start_ms);   /* a box that did not open says so: the next line names why */
 if (!ai_wait_box && !(owner->flags & WPE_AI_WAIT_VOICE_NOW)) {
  ai_wait_box_refused = owner;
  return;
 }
 ai_wait_box_owner = owner;
 ai_wait_box_ignored = 0;
 ai_wait_esc_queued = (owner->flags & WPE_AI_WAIT_VOICE_NOW) && wpe_test_fault_count(WPE_TEST_FAULT_WAIT_KEY_QUEUED) != 0;
 ai_wait_laid_cols = MAXSCOL;
 ai_wait_laid_rows = MAXSLNS;
 wpe_paint_keys_hold(w->hold);
 wpe_ai_trace("%s wait open after=%ld", w->trace, ai_wait_now_ms() - owner->start_ms);   /* a key sent after this line is the box's; after= is the ms since the level began */
}

/**
 * ai_wait_box_close_owned - Close the box of the level that is being left, and give back what was typed before and under it.
 *
 * What the user gets: every letter he typed reaches the window he was in, in order; the box leaves the screen as the family ends.
 */
static void ai_wait_box_close_owned(void)
{
 const WpeAiWaitWords *w = ai_wait_box_owner->words;

 wpe_ai_wait_box_close(ai_wait_box);
 ai_wait_box = NULL;
 ai_wait_box_owner = NULL;
 ai_wait_box_ignored += wpe_paint_keys_release(w->hold);
 wpe_ai_trace("%s wait ignored=%d", w->trace, ai_wait_box_ignored);
}

/* The test hold of the quiet second: $XWPE_UI_HOLD="<hold>-quiet=<fifo>" keeps the box from opening until the
   test writes to the fifo, and the fifo is watched by the loop itself, so the editor goes on serving the loop
   and keeping the keys typed meanwhile for as long as the test needs.  Nothing here waits for a time. */

/** ai_wait_quiet_released - The test lifted its hold (called from the loop): the quiet second may end, and the wait is woken to see it. */
static void ai_wait_quiet_released(void)
{
 ai_wait_quiet_state = AI_QUIET_RELEASED;
}

/**
 * ai_wait_quiet_arm - Start the test's hold of the quiet second, when the test asked for one.
 * @owner: the outermost level that speaks.
 *
 * What the test author gets: a round whose box stays closed, while the loop is served and typed keys stay
 * queued, until the test writes to the fifo; the trace says "wait quiet held" when the editor is ready for it.
 */
static void ai_wait_quiet_arm(const WpeAiWaitScope *owner)
{
 if (ai_wait_quiet_checked) return;
 if (!wpe_paint_hold_watch(owner->words->hold, ai_wait_quiet_released)) return;   /* the test named another box: this one is not held, and a later one still can be */
 ai_wait_quiet_checked = 1;
 ai_wait_quiet_state = AI_QUIET_HOLDING;
 wpe_ai_trace("%s wait quiet held", owner->words->trace);
}

/**
 * ai_wait_quiet_seen - The turn has seen the test lift its hold: the hold is over.
 *
 * What the test author gets: a wait that has no level to open a box (the assistant's own command, a look made
 * while the editor leaves) is not kept spinning by a release that came after the wait that armed the hold had
 * ended; every wait's first turn takes the release in, whoever speaks.
 */
static void ai_wait_quiet_seen(void)
{
 if (ai_wait_quiet_state == AI_QUIET_RELEASED) ai_wait_quiet_state = AI_QUIET_DONE;
}

/**
 * ai_wait_box_due - Is it time to open the box, and may it?
 * @owner: the outermost level that speaks.
 */
static int ai_wait_box_due(const WpeAiWaitScope *owner)
{
 ai_wait_quiet_arm(owner);
 if (ai_wait_quiet_state == AI_QUIET_HOLDING) return 0;
 if (ai_wait_box_owner || ai_wait_box_refused == owner) return 0;
 if (owner->flags & WPE_AI_WAIT_VOICE_NOW) return 1;
 return ai_wait_now_ms() - owner->start_ms >= WPE_AI_WAIT_QUIET_MS;
}

/** ai_level_on_row - The innermost open level that says its words on the status row, or NULL. */
static WpeAiWaitScope *ai_level_on_row(void)
{
 WpeAiWaitScope *s;

 for (s = ai_level_top; s; s = s->under)
  if (s->flags & WPE_AI_WAIT_ROW) return s;
 return NULL;
}

/**
 * ai_wait_row_say - Say on the status row what a wait with no box waits for.
 *
 * What the user gets: a look at the run's end that takes longer than a second
 * (a slow git) would leave him typing at a screen that does not move.  The row
 * says what is read, for how long, and that his keys are kept; no box opens
 * over his file.
 */
static void ai_wait_row_say(void)
{
 WpeAiWaitScope *s = ai_level_on_row();
 char line[AI_WAIT_ROW_MAX];
 long ms;

 if (!s || ai_wait_box_owner) return;
 ms = ai_wait_now_ms() - s->start_ms;
 if (ms < WPE_AI_WAIT_QUIET_MS) return;
 WPE_FMT_SHOWN(line, AI_WAIT_ROW_FMT, ai_wait_words_said(s->words), ms / 1000);
 if (strcmp(line, ai_wait_row_line) == 0) return;
 WPE_FMT_SHOWN(ai_wait_row_line, "%s", line);
 e_status_say_when_free(ai_wait_row_line);
 wpe_ai_trace("%s wait on the row %s", s->words->trace, line);
}

/** ai_wait_row_over - The level that spoke on the status row ends: its line leaves the row. */
static void ai_wait_row_over(const WpeAiWaitScope *s)
{
 if (!(s->flags & WPE_AI_WAIT_ROW) || !ai_wait_row_line[0]) return;
 e_status_take_back(ai_wait_row_line);
 WPE_FMT_SHOWN(ai_wait_row_line, "%s", "");
}

/**
 * ai_wait_paint - Say the seconds again, when the words changed.
 *
 * What the user gets: Esc is taken at once under X11 and Wayland.  A paint is answered by the display
 * server, the answer wakes the wait, and a wait woken twice with no key stops listening until its second
 * ends: painting only when the seconds change leaves no such answer to wake it.
 */
static void ai_wait_paint(void)
{
 char body[64];

 if (!ai_wait_box) return;                    /* the box could not open (the keys are still held): nothing is on the screen to say */
 ai_wait_body(body, sizeof body);
 if (strcmp(body, ai_wait_painted) == 0) return;
 WPE_FMT_SHOWN(ai_wait_painted, "%s", body);
 wpe_ai_wait_box_say(ai_wait_box, body);
 wpe_ai_trace("%s wait said %s", ai_wait_words_in_use()->trace, body);   /* a new second is on the screen: the line a row waits for instead of a clock */
}

/**
 * ai_wait_leave_wish - The user asked to leave (Alt-X, or the window's close button) while the box was up.
 *
 * What the user gets: Alt-X and the close button are never swallowed.  The box stops what it waits for as Esc
 * does, and the quit goes on when the last level of waits is left (its box is closed and the keys are given
 * back), through its ordinary question (unsaved files, the review of the assistant's changes).  Answering No
 * there leaves the editor open with the work stopped.  A level that begins work he asked for (the checkpoint
 * before a task) is not stopped by the first wish: the box says that the question comes, and Cancel there lets
 * the task start.  The second wish stops it, and he leaves.  When such a level ends otherwise after one wish
 * (his Esc, or git ran past the limit), there is no work to ask about: the wish is dropped and he stays.
 * Return: 1 when the wish stops the wait, 0 when the wait goes on.
 */
static int ai_wait_leave_wish(void)
{
 int again = ai_wait_leave_asked != 0;

 if (!again) wpe_ai_trace("leave wished in the %s box", ai_wait_words_in_use()->trace);
 ai_wait_leave_asked = again ? AI_WAIT_LEAVE_TWICE : 1;
 return again || !ai_level_begins_work();
}

/**
 * ai_wait_keys - Take what was typed.
 * @r: the run; @resized: set to 1 when a resize was among the keys; @taken: the keys taken.
 * Return: 1 when Esc or the wish to leave was among the keys and no level holds Esc off.  The paint owner keeps every
 * other key and click for the window he types in.  Where a level holds Esc off the wish is kept for the quit's turn and the
 * work goes on to its end.
 */
static int ai_wait_keys(WpeAiWaitRun *r, int *resized, int *taken)
{
 int i, held = ai_level_holding();

 *taken = 0;
 if (ai_wait_esc_queued) {
  ai_wait_esc_queued = 0;
  if (!held) return 1;
 }
 for (i = 0; i < AI_WAIT_KEYS_PER_WAKE; i++) {
  int k = wpe_paint_keys_wait_key();

  if (k == 0) break;
  (*taken)++;
  if (k == WPE_ESC && !held) return 1;
  if (k == WPE_RESULT_QUIT) {
   if (ai_wait_leave_wish() && !held) return 1;
  }
  if (k == WPE_RESIZE) *resized = 1;
  else ai_wait_box_ignored++;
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

/**
 * ai_wait_slice - The time the next wait may last: to the next whole second of the box's clock, or to the end
 * of the quiet time while the box is not open yet, at most AI_WAIT_TICK_MS.
 */
static long ai_wait_slice(void)
{
 WpeAiWaitScope *owner = ai_level_voicing();
 long now = ai_wait_now_ms(), slice = AI_WAIT_TICK_MS;

 if (ai_wait_box_owner) {
  slice = AI_WAIT_TICK_MS - (now - ai_wait_box_start_ms) % AI_WAIT_TICK_MS;
 } else if (ai_wait_quiet_state == AI_QUIET_HOLDING) {
  /* the test holds the box: the fifo wakes the loop, so no shorter slice is needed */
 } else if (owner && ai_wait_box_refused != owner) {
  long left = owner->start_ms + WPE_AI_WAIT_QUIET_MS - now;

  if (left < slice) slice = left;
 } else if (!owner && ai_level_on_row()) {
  slice = AI_WAIT_TICK_MS - (now - ai_level_on_row()->start_ms) % AI_WAIT_TICK_MS;   /* the row says each second as it comes */
 }
 return slice < 1 ? 1 : slice;
}

/** ai_wait_relay - Lay the box out again after a resize. */
static void ai_wait_relay(void)
{
 ai_wait_laid_cols = MAXSCOL;
 ai_wait_laid_rows = MAXSLNS;
 WPE_FMT_SHOWN(ai_wait_painted, "%s", "");   /* the words are painted again after a new layout, to be sure they are on the screen */
 wpe_ai_wait_box_relayout(ai_wait_box);
 wpe_ai_trace("%s wait relaid", ai_wait_box_owner->words->trace);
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
 if (resized) ai_wait_relay();
 ai_wait_paint();
 return 0;
}

static const WpeAiWaitRun *ai_wait_stall_said;   /* the run whose stall the trace already named: once per run */

/**
 * ai_wait_stall_why - Why the level that speaks has no box although its quiet time is long over.
 * @owner: the outermost level that speaks, or NULL.
 */
static const char *ai_wait_stall_why(const WpeAiWaitScope *owner)
{
 if (!owner) return "no level speaks";
 if (ai_wait_quiet_state == AI_QUIET_HOLDING) return "the test holds the quiet second";
 if (ai_wait_box_refused == owner) return "its box was refused";
 if (ai_wait_box_owner) return "another level owns the box";
 return "the box was never asked for";
}

/**
 * ai_wait_trace_stall - Say once per run, in the trace, that a wait has gone on well past its quiet time
 * with no box, and why.
 * @r: the run; @run_start: when its wait began.
 *
 * When the user benefits: a box that never opens on a slow machine leaves a line that names the reason,
 * so the cause is read from one run instead of guessed from a timeout.
 */
static void ai_wait_trace_stall(const WpeAiWaitRun *r, long run_start)
{
 WpeAiWaitScope *owner = ai_level_voicing();
 long since = owner ? owner->start_ms : run_start;

 if (ai_wait_stall_said == r) return;
 if (owner && ai_wait_box_owner == owner) return;
 if (ai_wait_now_ms() - since < WPE_AI_WAIT_QUIET_MS + AI_WAIT_STALL_MS) return;
 ai_wait_stall_said = r;
 wpe_ai_trace("%s wait stalled after=%ld why=%s depth=%d", ai_wait_words_in_use()->trace,
              ai_wait_now_ms() - since, ai_wait_stall_why(owner), ai_wait_count);
}

/**
 * ai_wait_trace_long_turn - Say in the trace that one part of a turn took far longer than it may.
 * @part: which part ("serve", "slice"); @took: the ms it took; @allowed: the ms it was given.
 *
 * When the user benefits: a wait that blocks somewhere it should not (the display, the descriptor loop)
 * names where, so an editor that looks frozen on one machine can be fixed at the right place.
 */
static void ai_wait_trace_long_turn(const char *part, long took, long allowed)
{
 if (took < allowed + AI_WAIT_STALL_MS) return;
 wpe_ai_trace("%s wait long part=%s after=%ld allowed=%ld", ai_wait_words_in_use()->trace, part, took, allowed);
}

/** ai_wait_serve_timed - ai_wait_serve, with a trace line when serving the display took far too long. */
static int ai_wait_serve_timed(void)
{
 long t0 = ai_wait_now_ms();
 int resized = ai_wait_serve();

 ai_wait_trace_long_turn("serve", ai_wait_now_ms() - t0, 0);
 return resized;
}

/**
 * ai_wait_look_up - The part of a turn that waits for nothing: the display, the box when it is due, its keys, the seconds.
 * @r: the run, whose count of empty wakes the keys keep.
 * Return: 1 when Esc was among the keys: every level is marked stopped.
 */
static int ai_wait_look_up(WpeAiWaitRun *r)
{
 int resized = ai_wait_serve_timed();
 WpeAiWaitScope *owner = ai_level_voicing();

 ai_wait_quiet_seen();
 if (owner && ai_wait_box_due(owner)) ai_wait_open(owner);
 ai_wait_row_say();
 if (!ai_wait_box_owner || !ai_wait_boxed(r, resized)) return 0;   /* the keys belong to the owner whether its box opened or not */
 wpe_ai_trace("%s wait stopped by key", ai_wait_words_in_use()->trace);     /* the Esc was read: a row releases what it held after this line */
 ai_wait_mark_all(WPE_AI_WAIT_STOPPED);
 return 1;
}

/** wpe_ai_wait_scope_work - See we_ai_wait.h. */
int wpe_ai_wait_scope_work(void)
{
 static long looked_ms;
 WpeAiWaitRun none;
 long now;

 if (!ai_level_matching()) return 0;
 if (wpe_end_requested()) ai_wait_mark_all(WPE_AI_WAIT_ENDING);
 now = ai_wait_now_ms();
 if (!wpe_ai_wait_scope_over() && now - looked_ms >= AI_WAIT_WORK_LOOK_MS) {
  looked_ms = now;
  wpe_ai_wait_run_init(&none);
  (void)ai_wait_look_up(&none);
 }
 return wpe_ai_wait_scope_over();
}

/**
 * ai_wait_between_reads - Between two calls on the disk: show the box, take his Esc.
 * Return: 1 when the work is over (stopped, late or ending).  Inside a wait for a command that wait does both.
 */
static int ai_wait_between_reads(void)
{
 return wpe_ai_wait_depth() ? 0 : wpe_ai_wait_scope_work();
}

/** wpe_ai_wait_reading_enter - See we_ai_wait.h. */
void wpe_ai_wait_reading_enter(WpeAiWaitScope *s, const WpeAiWaitWords *words, int flags)
{
 wpe_ai_wait_scope_enter(s, words, flags);
 s->read_hook_under = wpe_read_between_looks_set(ai_wait_between_reads);
}

/** wpe_ai_wait_reading_leave - See we_ai_wait.h. */
int wpe_ai_wait_reading_leave(WpeAiWaitScope *s)
{
 wpe_read_between_looks_set(s->read_hook_under);
 return wpe_ai_wait_scope_leave(s);
}

/**
 * ai_wait_turn - One turn of the wait.
 * @r: the run.
 * Return: WPE_AI_WAIT_WHOLE to go on waiting, or the outcome that ends it (WPE_AI_WAIT_STOPPED).
 *
 * A wait with no box reads no key and waits muted, so what was typed stays queued.  A level that speaks opens
 * its box when its quiet second has passed.  In this order: serve the display; open the box when it is due;
 * take the keys (at every turn, so an Esc already queued waits a second at most); lay the box out again
 * after a resize; say the seconds; wait for the slice.  After AI_WAIT_EMPTY_WAKES wakes in a row that took no
 * key the rest of the slice is waited with every unread descriptor muted, so an input that ended without a
 * hang-up does not spin the editor.
 */
static int ai_wait_turn(WpeAiWaitRun *r)
{
 int rc;
 long slice, t0;

 if (ai_wait_look_up(r)) return WPE_AI_WAIT_STOPPED;
 r->woke_for_input = 0;
 slice = ai_wait_slice();
 t0 = ai_wait_now_ms();
 if (ai_wait_box_owner && r->empty_wakes >= AI_WAIT_EMPTY_WAKES)
  wpe_ai_trace("%s wait deaf", ai_wait_words_in_use()->trace);      /* the rest of this slice reads no key: Esc waits for the next second */
 if (!ai_wait_box_owner || r->empty_wakes >= AI_WAIT_EMPTY_WAKES) rc = wpe_fd_wait_serving(ai_wait_over, ai_wait_words_in_use()->what, -1, NULL, slice);
 else                                                       rc = wpe_fd_wait_for(ai_wait_over, slice, ai_wait_words_in_use()->what);
 r->woke_for_input = rc == WPE_WAIT_INPUT;
 if (rc == WPE_WAIT_TIMEOUT) r->empty_wakes = 0;   /* a slice that ended by its time: the answers to each second's paint do not add up, so the wait is not deaf again */
 ai_wait_trace_long_turn("slice", ai_wait_now_ms() - t0, slice);
 if (rc == WPE_WAIT_TIMEOUT && ai_wait_now_ms() - t0 + AI_WAIT_SLICE_SLACK_MS < slice) {
  wpe_ai_trace("%s lost after=%ld slice=%ld", ai_wait_words_in_use()->trace, ai_wait_now_ms() - t0, slice);   /* the wait ended on a short slice: after= is what it waited */
  return WPE_AI_WAIT_STOPPED;
 }
 return WPE_AI_WAIT_WHOLE;
}

/** ai_wait_push - Put @r on the stack of waits. */
static void ai_wait_push(WpeAiWaitRun *r)
{
 r->under = ai_wait_top;
 ai_wait_top = r;
 ai_wait_count++;
}

/** ai_wait_pop - Take @r off the stack of waits: from now on a wait started by anything @r does is above what was below it. */
static void ai_wait_pop(WpeAiWaitRun *r)
{
 ai_wait_top = r->under;
 ai_wait_count--;
 r->under = NULL;
}

/** ai_wait_level_over - Did something stop the level the run belongs to? */
static int ai_wait_level_over(const WpeAiWaitRun *r)
{
 return r->level && r->level->outcome != WPE_AI_WAIT_WHOLE;
}

/**
 * ai_wait_stopped_outcome - How a run that was marked stopped ended.
 * Return: the level's outcome when it has one and it is not a limit, else WPE_AI_WAIT_STOPPED.
 */
static int ai_wait_stopped_outcome(const WpeAiWaitRun *r)
{
 if (r->level && r->level->outcome == WPE_AI_WAIT_ENDING) return WPE_AI_WAIT_ENDING;
 return WPE_AI_WAIT_STOPPED;
}

/** ai_wait_loop - Take turns until the run is done, or the editor must end, or a turn stops the wait. */
static int ai_wait_loop(WpeAiWaitRun *r)
{
 long run_start = ai_wait_now_ms();

 if (ai_wait_stall_said == r) ai_wait_stall_said = NULL;   /* a new run on the same stack slot is a run of its own */
 for (;;) {
  int step;

  if (r->done) return r->timed_out ? WPE_AI_WAIT_LATE : WPE_AI_WAIT_WHOLE;
  if (wpe_end_requested()) {
   ai_wait_mark_all(WPE_AI_WAIT_ENDING);
   return WPE_AI_WAIT_ENDING;
  }
  if (r->stopped || ai_wait_level_over(r)) return ai_wait_stopped_outcome(r);
  ai_wait_trace_stall(r, run_start);
  step = ai_wait_turn(r);
  if (step != WPE_AI_WAIT_WHOLE) return step;
 }
}

/**
 * ai_wait_end_run - The wait is over: what its level and its command are left as.
 * @r: the run; @how: how the wait ended.
 *
 * A command that ran out of time marks only the level it was started in, and not that one when its caller asks
 * again in smaller parts (wpe_ai_wait_late_ends); a command still going after a stop
 * is cancelled, with nobody called back.
 */
static void ai_wait_end_run(WpeAiWaitRun *r, int how)
{
 if (how == WPE_AI_WAIT_LATE && r->level && !ai_wait_late_goes_on) ai_level_mark(r->level, WPE_AI_WAIT_LATE);
 if (how != WPE_AI_WAIT_WHOLE && how != WPE_AI_WAIT_LATE && r->cap) {
  wpe_ai_capture_cancel(r->cap);
  r->cap = NULL;
 }
}

/**
 * wpe_ai_wait_run - Wait for @r, until its command ends, Esc, or the editor must end.
 *
 * What the user gets: a command that hangs is stopped with one key (and the rest of its family with it); the
 * box closes when the family ends; nothing else typed meanwhile reaches the text.  A run of a family that is
 * already over is not waited for: it is cancelled and answered at once, so one Esc ends everything the family
 * would still have started.  The run leaves the stack before it is cancelled, so a wait that the cancel itself
 * starts is above what was below it.
 */
int wpe_ai_wait_run(WpeAiWaitRun *r)
{
 int how;

 r->level = ai_level_matching();
 if (!r->level) wpe_ai_trace(AI_WAIT_OUTSIDE_TRACE);
 ai_wait_push(r);
 how = ai_wait_loop(r);
 ai_wait_pop(r);
 ai_wait_end_run(r, how);
 return how;
}
