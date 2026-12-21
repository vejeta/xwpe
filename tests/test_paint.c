/* test_paint.c -- unit test for the screen's owner (we_paint.c).
 * Links we_paint.c and we_fdloop.c only; no editor, no display -- always
 * runs (no skip).  The editor's desk is played by the hooks below.
 *
 * What the user would see go wrong if a rule broke: output drawn under a
 * dialog (a paint not kept), the same stop shown twice (no coalescing), a
 * reply shown before the build that ended first (order), a box that lost
 * the screen to a box inside it, a paint drawn on a menu between two of its
 * keys (a replay on leave), or a lost update nobody is told about (bound).
 */
#include <stdio.h>
#include "linebuf.h"
#include <fcntl.h>
#include <locale.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>

#include "../we_paint.h"
#include "../we_traceline.h"
#include "../we_fdloop.h"
#include "../we_grid.h"
#include "../keys.h"

#define TRACE_FILE    "test_paint.trace"
#define LOG_MAX       256
#define KEY_ON_THE_BOX 'k'

/* The key loop's one door is wpe_paint_turn: it draws what waited behind a
   box and runs the work asked for its turn.  The rows below that speak of
   "the key loop draws it" call that door. */
#define wpe_paint_replay_if_idle wpe_paint_turn

static int fails;

static void chk(const char *what, int got, int want)
{
	if (got != want) {
		printf("FAIL: %s: got %d want %d\n", what, got, want);
		fails++;
	}
}

static void chk_str(const char *what, const char *got, const char *want)
{
	if (strcmp(got, want) != 0) {
		printf("FAIL: %s: got \"%s\" want \"%s\"\n", what, got, want);
		fails++;
	}
}

/* ---- the desk ---- */

static int text_on_top = 1;
static int depth_seen_by_read = -1;
static int boxes_opened = 0;
static char lost_said[LOG_MAX];
static int lost_times = 0;
/* The key the display hands a box, and how often what is on top has changed.
   A box's read is the one place both are under the test's own control: the
   editor never lets a display report a top-window change while a box owns
   the screen, and the rows below prove the owner would notice if it did. */
static int key_on_the_box = KEY_ON_THE_BOX;
static unsigned long top_changes = 0;
static int top_moves_in_the_read = 0;

static int desk_text_on_top(void) { return text_on_top; }

static int desk_read_key(void)
{
	depth_seen_by_read = wpe_paint_modal_depth();
	if (top_moves_in_the_read)
		top_changes++;       /* the top changed while the box waited */
	return key_on_the_box;
}

static unsigned long desk_top_count(void) { return top_changes; }

static void desk_box_opens(void) { boxes_opened++; }

static void desk_say_lost(const char *what)
{
	snprintf(lost_said, sizeof lost_said, "%s", what);
	lost_times++;
}

/* The display's answer to a key taken without waiting: the one key typed
   is ESC_TYPED; WPE_PAINT_ANY_KEY takes it, a named key only if it is it. */
#define ESC_TYPED 27
#define OTHER_KEY 'q'
static int asked_for = -1;
static int depth_seen_by_take = -1;

static int desk_take_key(int want)
{
	asked_for = want;
	depth_seen_by_take = wpe_paint_modal_depth();
	if (want == WPE_PAINT_ANY_KEY || want == ESC_TYPED)
		return ESC_TYPED;
	return 0;
}

/* A question's settle: how many presses the display says it dropped, whether
   it saw a paste, and how often it was asked.  The paste the display reports
   as still streaming lasts for streaming_reads more reads of the key. */
#define DROPPED_BY_THE_DISPLAY 3
static int settles = 0;
static int paste_in_the_drop = 0;
static int streaming_reads = 0;
static int question_begun = 0;
static int question_ended = 0;
static char question_name[LOG_MAX];
static int question_dropped = -1;
static int question_pasted = -1;

/* While the display drops, a test may ask whether a kept key is already readable. */
static int probe_readable_in_drop = 0;
static int readable_in_drop = 0;

static int desk_settle_and_drop(const char *what, int *pasted)
{
	WpeTypedKey probe;

	(void)what;
	if (probe_readable_in_drop)
		readable_in_drop = wpe_paint_keys_next(&probe);
	settles++;
	*pasted = paste_in_the_drop;
	return DROPPED_BY_THE_DISPLAY;
}

static int desk_paste_streaming(void)
{
	if (streaming_reads > 0) {
		streaming_reads--;
		return 1;
	}
	return 0;
}

static void desk_question_begins(const char *what, int dropped, int pasted)
{
	question_begun++;
	snprintf(question_name, sizeof question_name, "%s", what);
	question_dropped = dropped;
	question_pasted = pasted;
}

static void desk_question_ends(void) { question_ended++; }

static int desk_flush(void);

/* What the display has typed, as a script: the kind and the key of each thing,
   taken in order by the desk's typed_take; after the last the display has
   nothing.  A key is pasted when its entry says so. */
#define SCRIPT_MAX 70000
static struct { int kind; int key; int pasted; } script[SCRIPT_MAX];
static int script_n = 0, script_at = 0;
static int typed_settles = 0;
static char typed_settle_name[LOG_MAX];
static int paste_back_log[SCRIPT_MAX / 8];
static int paste_back_n = 0;
static int keys_lost_said = 0;

static void script_clear(void) { script_n = script_at = 0; }

static void script_add(int kind, int key, int pasted)
{
	script[script_n].kind = kind;
	script[script_n].key = key;
	script[script_n].pasted = pasted;
	script_n++;
}

static void desk_settle_typed(const char *what)
{
	typed_settles++;
	snprintf(typed_settle_name, sizeof typed_settle_name, "%s", what);
}

static int desk_typed_take(WpeTypedKey *out)
{
	if (script_at >= script_n)
		return WPE_TYPED_NONE;
	out->key = script[script_at].key;
	out->pasted = (unsigned char)script[script_at].pasted;
	return script[script_at++].kind;
}

static int desk_paste_back(int state)
{
	if (paste_back_n < (int)(sizeof paste_back_log / sizeof paste_back_log[0]))
		paste_back_log[paste_back_n++] = state;
	return 0;
}

static void desk_say_keys_lost(int count) { keys_lost_said += count; }

static int desk_fold_box_key(int raw) { return raw; }

static const WpePaintDesk desk = {
	desk_text_on_top, desk_read_key, desk_box_opens, desk_say_lost,
	desk_take_key, desk_top_count, desk_settle_and_drop,
	desk_paste_streaming, desk_question_begins, desk_question_ends,
	NULL, NULL, desk_flush, NULL,
	desk_settle_typed, desk_typed_take, desk_paste_back, desk_say_keys_lost,
	desk_fold_box_key
};

/* ---- the paints: each appends its letter to the log ---- */

static char order[LOG_MAX];

static void log_letter(char c)
{
	size_t n = strlen(order);

	if (n + 1 < sizeof order) {
		order[n] = c;
		order[n + 1] = '\0';
	}
}

static void paint_letter(void *data) { log_letter(*(const char *)data); }

static const char A = 'A', B = 'B', C = 'C';

/* A paint that opens a box and leaves it open (a review box whose reply
   came behind a dialog: it is still up when the paint returns, for this
   test's purpose). */
static void paint_opens_a_box(void *data)
{
	log_letter(*(const char *)data);
	wpe_paint_modal_enter("a box a paint opened");
}

/* A paint that asks for another paint while it runs. */
static void paint_asks_for_b(void *data)
{
	log_letter('[');
	wpe_paint_request(paint_letter, (void *)&B, "B");
	log_letter(*(const char *)data);
	log_letter(']');
}

/* A paint that asks for itself again every time it runs, until told not to. */
static int self_runs = 0;
static int self_keeps_asking = 1;
static void paint_asks_for_itself(void *data)
{
	self_runs++;
	if (self_keeps_asking)
		wpe_paint_request(paint_asks_for_itself, data, "itself");
}

/* ---- helpers ---- */

static void reset(void)
{
	text_on_top = 1;
	key_on_the_box = KEY_ON_THE_BOX;
	top_changes = 0;
	top_moves_in_the_read = 0;
	while (wpe_paint_modal_depth() > 0)
		wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	order[0] = '\0';
	lost_said[0] = '\0';
	lost_times = 0;
}

static int trace_has(const char *needle)
{
	char line[LOG_MAX];
	FILE *f = fopen(TRACE_FILE, "r");
	int found = 0;

	if (!f)
		return 0;
	while (!found && fgets(line, sizeof line, f))
		found = strstr(line, needle) != NULL;
	fclose(f);
	return found;
}

/* ---- the cases ---- */

static void test_idle_paints_at_once(void)
{
	reset();
	chk("idle: the paint runs now", wpe_paint_request(paint_letter, (void *)&A, "A"), WPE_PAINT_NOW);
	chk_str("idle: it ran once", order, "A");
}

/* @scenario SC-screen-01 */
static void test_under_a_box_the_paint_waits_for_the_key_loop(void)
{
	reset();
	wpe_paint_modal_enter("a dialog");
	chk("under a box: not idle", wpe_paint_idle(), 0);
	chk("under a box: kept", wpe_paint_request(paint_letter, (void *)&A, "A"), WPE_PAINT_DEFERRED);
	chk_str("under a box: not drawn", order, "");
	wpe_paint_replay_if_idle();
	chk_str("under a box: the key loop does not draw it either", order, "");
	wpe_paint_modal_leave();
	chk_str("leave never draws (a menu between two keys is still up)", order, "");
	wpe_paint_replay_if_idle();
	chk_str("the key loop draws it once the box is gone", order, "A");
	wpe_paint_replay_if_idle();
	chk_str("and only once", order, "A");
}

static void test_the_same_paint_is_kept_once(void)
{
	reset();
	wpe_paint_modal_enter("a dialog");
	wpe_paint_request(paint_letter, (void *)&A, "A");
	wpe_paint_request(paint_letter, (void *)&B, "B");
	wpe_paint_request(paint_letter, (void *)&A, "A again");
	wpe_paint_request(paint_letter, (void *)&A, "A again");
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("one A in its first place, then B", order, "AB");
}

static void test_paints_run_in_the_order_asked(void)
{
	reset();
	wpe_paint_modal_enter("a dialog");
	wpe_paint_request(paint_letter, (void *)&C, "C");
	wpe_paint_request(paint_letter, (void *)&A, "A");
	wpe_paint_request(paint_letter, (void *)&B, "B");
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("the order asked", order, "CAB");
}

static char bound_data[WPE_PAINT_DEFER_MAX + 1];

static void test_a_full_queue_refuses_and_says_so_once(void)
{
	int i;

	reset();
	wpe_paint_modal_enter("a dialog");
	for (i = 0; i < WPE_PAINT_DEFER_MAX; i++) {
		bound_data[i] = 'a' + i;
		chk("within the bound: kept", wpe_paint_request(paint_letter, &bound_data[i], "kept"), WPE_PAINT_DEFERRED);
	}
	bound_data[WPE_PAINT_DEFER_MAX] = 'z';
	chk("past the bound: refused", wpe_paint_request(paint_letter, &bound_data[WPE_PAINT_DEFER_MAX], "the seventeenth"), WPE_PAINT_REFUSED);
	chk("nothing said under the box", lost_times, 0);
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk("every kept paint ran", (int)strlen(order), WPE_PAINT_DEFER_MAX);
	chk("the refused one did not", strchr(order, 'z') != NULL, 0);
	chk("the status row names it once", lost_times, 1);
	chk_str("by its name", lost_said, "the seventeenth");
	wpe_paint_replay_if_idle();
	chk("and not again", lost_times, 1);
}

static void test_a_paint_that_opens_a_box_leaves_the_rest_for_later(void)
{
	reset();
	wpe_paint_modal_enter("a dialog");
	wpe_paint_request(paint_opens_a_box, (void *)&A, "A opens a box");
	wpe_paint_request(paint_letter, (void *)&B, "B");
	wpe_paint_request(paint_letter, (void *)&C, "C");
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("A ran and opened its box; B and C wait", order, "A");
	chk("the box A opened owns the screen", wpe_paint_modal_depth(), 1);
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("B and C run once A's box is gone, in order", order, "ABC");
}

/* @scenario SC-screen-03 */
static void test_a_box_inside_a_box_keeps_the_screen(void)
{
	reset();
	wpe_paint_modal_enter("the review box");
	wpe_paint_modal_enter("an error box inside it");
	wpe_paint_modal_leave();
	chk("the review box is still the owner", wpe_paint_idle(), 0);
	chk("a paint waits", wpe_paint_request(paint_letter, (void *)&A, "A"), WPE_PAINT_DEFERRED);
	wpe_paint_replay_if_idle();
	chk_str("nothing drawn under the review box", order, "");
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("drawn when the review box closes", order, "A");
}

static void test_a_paint_asked_for_inside_a_paint_runs_after_it(void)
{
	reset();
	wpe_paint_request(paint_asks_for_b, (void *)&A, "A asks for B");
	chk_str("B after A, never inside it", order, "[A]B");
}

static void test_a_paint_that_asks_for_itself_cannot_hold_the_key_loop(void)
{
	reset();
	self_runs = 0;
	wpe_paint_request(paint_asks_for_itself, NULL, "itself");
	chk("bounded runs", self_runs, WPE_PAINT_REPLAY_MAX + 1);
	self_runs = 0;
	wpe_paint_replay_if_idle();
	chk("the next turn of the key loop goes on, still bounded", self_runs, WPE_PAINT_REPLAY_MAX);
	self_keeps_asking = 0;
	self_runs = 0;
	wpe_paint_replay_if_idle();
	chk("once it stops asking, it runs out", self_runs, 1);
}

static void test_a_non_text_window_on_top_is_not_idle(void)
{
	reset();
	text_on_top = 0;
	chk("the File Manager on top: not idle", wpe_paint_idle(), 0);
	chk("a paint waits", wpe_paint_request(paint_letter, (void *)&A, "A"), WPE_PAINT_DEFERRED);
	text_on_top = 1;
	wpe_paint_replay_if_idle();
	chk_str("drawn once a text window is back on top", order, "A");
}

static int idle_inside_the_wait = -1;

static int wait_pred(void)
{
	idle_inside_the_wait = wpe_paint_idle();
	return 1;
}

static void test_a_nested_wait_is_not_idle(void)
{
	reset();
	wpe_fd_wait_for(wait_pred, 0, "a command that has the terminal");
	chk("inside the nested wait: not idle", idle_inside_the_wait, 0);
	chk("after it: idle", wpe_paint_idle(), 1);
}

static void test_a_box_reads_its_key_owning_the_screen(void)
{
	int c;

	reset();
	boxes_opened = 0;
	c = wpe_paint_modal_getch();
	chk("the key", c, KEY_ON_THE_BOX);
	chk("read with the box owning the screen", depth_seen_by_read, 1);
	chk("the owner gives the screen back", wpe_paint_modal_depth(), 0);
	chk("reading the next key is not a box opening", boxes_opened, 0);
}

/* A box owns the screen, so the owner keeps a build's end behind it and no
   display reports the window on top changing: across a box's key read the
   count stands still.  What the user would see if it did not is the crash
   this owner exists for -- the key he pressed handled by a window that is
   not the one he is looking at. */
static void test_a_boxs_key_read_sees_the_top_window_stand_still(void)
{
	reset();
	unlink(TRACE_FILE);
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
	chk("the box reads its key", wpe_paint_modal_getch(), KEY_ON_THE_BOX);
	chk("nothing said of a top-window change",
	    trace_has("saw the window on top change"), 0);
	unsetenv("XWPE_UI_TRACE");
	unlink(TRACE_FILE);
}

/* Were a display to report one anyway, the box throws the code away: it has
   no loop to leave and no window of its own to hand the key to. */
static void test_a_box_throws_the_top_window_notice_away(void)
{
	reset();
	unlink(TRACE_FILE);
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
	key_on_the_box = WPE_TOP_CHANGED;
	top_moves_in_the_read = 1;
	chk("the notice reaches no box", wpe_paint_modal_getch(), 0);
	chk("the throw is traced",
	    trace_has("threw away the top-window notice"), 1);
	chk("the change it noticed is traced too",
	    trace_has("saw the window on top change"), 1);
	chk("the box gives the screen back", wpe_paint_modal_depth(), 0);
	unsetenv("XWPE_UI_TRACE");
	unlink(TRACE_FILE);
}

/* A status line kept until the next key is the desk's to drop when a box
   opens; a menu bar or a Size/Move loop that reads key after key must not
   make it forget the line at each read. */
static void test_a_box_opening_tells_the_desk_but_a_key_read_does_not(void)
{
	reset();
	boxes_opened = 0;
	wpe_paint_modal_enter("a dialog");
	chk("a box opening: the desk is told", boxes_opened, 1);
	wpe_paint_modal_leave();
	wpe_paint_modal_getch();
	wpe_paint_modal_getch();
	wpe_paint_modal_getch();
	chk("three key reads: the desk is not told again", boxes_opened, 1);
}

static void test_depth_past_the_bound_is_traced_and_stays_balanced(void)
{
	int i;

	reset();
	unlink(TRACE_FILE);
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
	for (i = 0; i < WPE_PAINT_DEPTH_MAX + 1; i++)
		wpe_paint_modal_enter("deep");
	chk("past the bound: traced", trace_has("modal depth over"), 1);
	chk("every level counted", wpe_paint_modal_depth(), WPE_PAINT_DEPTH_MAX + 1);
	for (i = 0; i < WPE_PAINT_DEPTH_MAX + 1; i++)
		wpe_paint_modal_leave();
	chk("balanced back to none", wpe_paint_modal_depth(), 0);
	wpe_paint_modal_leave();
	chk("a leave too many: traced", trace_has("modal leave unbalanced"), 1);
	chk("and the depth stays none", wpe_paint_modal_depth(), 0);
	unsetenv("XWPE_UI_TRACE");
	unlink(TRACE_FILE);
}

static void test_the_trace_shows_deferred_then_replay(void)
{
	reset();
	unlink(TRACE_FILE);
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
	wpe_paint_modal_enter("a dialog");
	wpe_paint_request(paint_letter, (void *)&A, "program output");
	wpe_paint_modal_leave();
	chk("deferred traced", trace_has("paint deferred program output"), 1);
	chk("no replay yet", trace_has("paint replay program output"), 0);
	wpe_paint_replay_if_idle();
	chk("replay traced", trace_has("paint replay program output"), 1);
	unsetenv("XWPE_UI_TRACE");
	unlink(TRACE_FILE);
}

static void test_the_overlay_switch(void)
{
	wpe_paint_chrome_suppress(1);
	chk("the overlay kept off", wpe_paint_chrome_suppressed(), 1);
	wpe_paint_chrome_suppress(0);
	chk("the overlay back", wpe_paint_chrome_suppressed(), 0);
}

static void test_nothing_is_idle_before_the_desk_is_known(void)
{
	chk("before the editor said how to see its desk", wpe_paint_idle(), 0);
	chk("no key is taken before the desk is known",
	    wpe_paint_take_key(WPE_PAINT_ANY_KEY), 0);
}

/* @scenario SC-screen-07 */
/* The one key peek: what is asked for reaches the display unchanged, its
   answer comes back, and it opens no box (nothing is waited for). */
static void test_a_key_taken_without_waiting_is_the_displays(void)
{
	reset();
	boxes_opened = 0;
	chk("any key: the one typed", wpe_paint_take_key(WPE_PAINT_ANY_KEY),
	    ESC_TYPED);
	chk("asked for any key", asked_for, WPE_PAINT_ANY_KEY);
	chk("Esc asked for and typed", wpe_paint_take_key(ESC_TYPED), ESC_TYPED);
	chk("another key asked for is not taken", wpe_paint_take_key(OTHER_KEY), 0);
	chk("the display was asked for it", asked_for, OTHER_KEY);
	chk("no box owns the screen meanwhile", depth_seen_by_take, 0);
	chk("no box opened", boxes_opened, 0);
}

/* ---- callbacks of the loop ---- */

#define NO_WAIT_MS 0

static int in_callback_inside = -1;
static int callback_verdict = -1;
static int callback_pipe[2];

/* Make @callback run once on the loop, as a descriptor's callback. */
static void run_fd_callback(wpe_fd_callback callback)
{
	char byte = 'x';

	if (pipe(callback_pipe) != 0)
		return;
	if (write(callback_pipe[1], &byte, 1) != 1)
		return;
	wpe_fd_add(callback_pipe[0], POLLIN, callback, NULL);
	wpe_fd_poll(NO_WAIT_MS);
	wpe_fd_del(callback_pipe[0]);
	close(callback_pipe[0]);
	close(callback_pipe[1]);
}

/* Take what woke the descriptor, as a callback must. */
static void take_the_byte(int fd)
{
	char byte;

	if (read(fd, &byte, 1) != 1)
		return;
}

static void callback_asks_to_paint(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	in_callback_inside = wpe_paint_in_callback();
	callback_verdict = wpe_paint_request(paint_letter, (void *)&A, "A");
}

static void test_a_callback_that_asks_while_idle_is_drawn_at_once(void)
{
	reset();
	in_callback_inside = -1;
	run_fd_callback(callback_asks_to_paint);
	chk("inside the callback the owner says so", in_callback_inside, 1);
	chk("outside it, not", wpe_paint_in_callback(), 0);
	chk("idle: drawn now", callback_verdict, WPE_PAINT_NOW);
	chk_str("once", order, "A");
}

static void callback_asks_under_a_box(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_modal_enter("a dialog");
	callback_verdict = wpe_paint_request(paint_letter, (void *)&A, "A");
}

static void test_a_callback_under_a_box_draws_nothing_when_it_returns(void)
{
	reset();
	run_fd_callback(callback_asks_under_a_box);
	chk("kept", callback_verdict, WPE_PAINT_DEFERRED);
	chk_str("the box still owns the screen: nothing drawn", order, "");
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("drawn by the key loop when the box closes", order, "A");
}

/* A callback that finds the screen taken (a File Manager on top), asks, and
   gives the screen back before it returns: the capture a callback runs and
   the dialog it closes. */
static void callback_asks_then_the_screen_is_back(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	text_on_top = 0;
	wpe_paint_request(paint_letter, (void *)&A, "A");
	text_on_top = 1;
}

/* @scenario SC-screen-02 */
static void test_what_a_callback_kept_is_drawn_when_it_returns_idle(void)
{
	reset();
	run_fd_callback(callback_asks_then_the_screen_is_back);
	chk_str("drawn at the end of the callback, not at the next key", order, "A");
}

static void inner_callback_asks(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_request(paint_letter, (void *)&B, "B");
	log_letter('i');
}

/* A callback that polls the loop (a dialog it opens does): the callback that
   runs inside it is not the outermost, so nothing is drawn until the outer
   one has returned. */
static void callback_that_polls_inside(int fd, void *data)
{
	int inner[2];
	char byte = 'y';

	(void)data;
	take_the_byte(fd);
	text_on_top = 0;
	if (pipe(inner) != 0)
		return;
	if (write(inner[1], &byte, 1) != 1)
		return;
	wpe_fd_add(inner[0], POLLIN, inner_callback_asks, NULL);
	wpe_fd_poll(NO_WAIT_MS);
	wpe_fd_del(inner[0]);
	close(inner[0]);
	close(inner[1]);
	log_letter('o');
	text_on_top = 1;
}

static void test_only_the_outermost_callback_draws_what_was_kept(void)
{
	reset();
	run_fd_callback(callback_that_polls_inside);
	chk_str("the inner one drew nothing; the outer drew B after its own work",
	        order, "ioB");
}

static void timer_asks_then_the_screen_is_back(void *data)
{
	(void)data;
	text_on_top = 0;
	wpe_paint_request(paint_letter, (void *)&C, "C");
	text_on_top = 1;
}

/* @scenario SC-screen-05 */
static void test_a_timer_is_a_callback_too(void)
{
	reset();
	wpe_timer_add(NO_WAIT_MS, 0, timer_asks_then_the_screen_is_back, NULL);
	wpe_fd_poll(NO_WAIT_MS);
	chk_str("a timer's paint is drawn when it returns", order, "C");
}

/* A question drops what was typed before it, once, on its first read. */
static void test_a_question_settles_once_and_counts_what_it_dropped(void)
{
	WpeAsk ask = WPE_ASK("review");
	WpeAsk next = WPE_ASK("approve");
	int key;

	reset();
	settles = 0;
	key = wpe_paint_ask_key(&ask);
	chk("the answer is the key read after the settle", key, KEY_ON_THE_BOX);
	chk("the first read settles", settles, 1);
	chk("the display's count is the question's", wpe_paint_ask_dropped(&ask),
	    DROPPED_BY_THE_DISPLAY);
	wpe_paint_ask_key(&ask);
	wpe_paint_ask_key(&ask);
	chk("later reads of the same question settle nothing", settles, 1);
	wpe_paint_ask_key(&next);
	chk("a new question settles again", settles, 2);
}

/* A place to type or move never settles: its type-ahead is kept. */
static void test_a_plain_box_read_drops_nothing(void)
{
	reset();
	settles = 0;
	wpe_paint_modal_getch();
	wpe_paint_modal_getch();
	chk("a menu's or a field's key read does not settle", settles, 0);
}

/* The settle can be asked for before the first read, so the question can
   say what it ignored while it waits; the read then does not settle again. */
static void test_the_settle_can_come_before_the_read(void)
{
	WpeAsk ask = WPE_ASK("review");

	reset();
	settles = 0;
	chk("the settle says what went", wpe_paint_ask_settle(&ask),
	    DROPPED_BY_THE_DISPLAY);
	wpe_paint_ask_key(&ask);
	chk("the read after it settles nothing more", settles, 1);
}

/* Pasted text is never an answer: the read goes on until the paste has
   ended, and the question knows a paste was ignored. */
static void test_a_paste_is_never_the_answer(void)
{
	WpeAsk ask = WPE_ASK("review");

	reset();
	settles = 0;
	streaming_reads = 3;
	wpe_paint_ask_key(&ask);
	chk("the question read on while the paste streamed", streaming_reads, 0);
	chk("it knows it ignored a paste", wpe_paint_ask_pasted(&ask), 1);
}

static void test_a_paste_in_the_drop_is_remembered(void)
{
	WpeAsk ask = WPE_ASK("review");

	reset();
	paste_in_the_drop = 1;
	wpe_paint_ask_settle(&ask);
	paste_in_the_drop = 0;
	chk("the display's paste is the question's", wpe_paint_ask_pasted(&ask), 1);
}

/* The test's dump learns which question the keys answer, around each read. */
static void test_a_question_names_itself_around_its_read(void)
{
	WpeAsk ask = WPE_ASK("diff-box");

	reset();
	question_begun = question_ended = 0;
	wpe_paint_ask_key(&ask);
	chk("the desk was told the question began", question_begun, 1);
	chk("the desk was told the question ended", question_ended, 1);
	chk_str("it was told which question", question_name, "diff-box");
	chk("and what the question ignored", question_dropped,
	    DROPPED_BY_THE_DISPLAY);
	chk("no paste was among it", question_pasted, 0);
	chk("the question gives the screen back", wpe_paint_modal_depth(), 0);
}

/* One box serves a question and a place to type: the dialog engine runs a
   message box and a dialog.  The box says which by the question it carries,
   and the owner's reader follows it. */
static void test_a_box_key_follows_the_question_it_carries(void)
{
	WpeAsk ask = WPE_ASK("message");

	reset();
	settles = 0;
	question_begun = question_ended = 0;
	chk("a box with no question reads as a place to type",
	    wpe_paint_box_key(NULL), KEY_ON_THE_BOX);
	chk("it settles nothing, so what was typed ahead is kept", settles, 0);
	chk("a box with a question reads through the owner",
	    wpe_paint_box_key(&ask), KEY_ON_THE_BOX);
	chk("the question settled once", settles, 1);
	wpe_paint_box_key(&ask);
	chk("and not again for its next key", settles, 1);
	chk("the desk was told of the question's two reads, not of the plain box",
	    question_begun, 2);
}

/* ---- the one decision: now or later (wpe_paint_show) ---- */

static int show_verdict = -1;
static int inner_verdict = -1;
static int loop_resized_calls = 0;

static void loop_resized(void *self) { (void)self; loop_resized_calls++; }

static const WpeLoop modal_run_loop = { "a program's run", loop_resized, NULL };

static void box_opens_for_the_test(void)
{
	wpe_paint_modal_enter("a dialog");
}

static void test_show_with_nothing_open_draws_at_once(void)
{
	reset();
	show_verdict = wpe_paint_show(paint_letter, (void *)&A, "A");
	chk("from the user's own key: now", show_verdict, WPE_PAINT_NOW);
	chk_str("drawn", order, "A");
}

static void test_show_under_a_drawn_box_waits_whoever_calls(void)
{
	reset();
	box_opens_for_the_test();
	show_verdict = wpe_paint_show(paint_letter, (void *)&A, "A");
	chk("from no callback, under a drawn box: kept", show_verdict,
	    WPE_PAINT_DEFERRED);
	chk_str("nothing drawn under the box", order, "");
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("drawn when the box closes", order, "A");
}

/* A box's own key read raises the depth; the box under it still owns the
   screen, so what its key path says is kept too (the pane line asked for by a
   box's own key path). */
static void test_show_under_a_boxs_key_read_waits(void)
{
	reset();
	box_opens_for_the_test();
	wpe_paint_modal_enter("a key read by a box");
	show_verdict = wpe_paint_show(paint_letter, (void *)&A, "A");
	chk("under the box's key read: kept", show_verdict, WPE_PAINT_DEFERRED);
	wpe_paint_modal_leave();
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("drawn after the box", order, "A");
}

/* A menu running its chosen action is open but hidden: what the action says
   is drawn at once, not kept for the menu. */
static void test_show_from_a_hidden_menu_draws_at_once(void)
{
	reset();
	box_opens_for_the_test();
	wpe_paint_slot_drawn(1, 0);
	show_verdict = wpe_paint_show(paint_letter, (void *)&A, "A");
	chk("a hidden box does not keep the paint", show_verdict, WPE_PAINT_NOW);
	chk_str("drawn at once", order, "A");
	wpe_paint_slot_drawn(1, 1);
	show_verdict = wpe_paint_show(paint_letter, (void *)&B, "B");
	chk("the same box drawn again keeps it", show_verdict,
	    WPE_PAINT_DEFERRED);
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("then B", order, "AB");
}

static void callback_shows_under_a_loop(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	inner_verdict = wpe_paint_show(paint_letter, (void *)&B, "B");
}

/* A loop that runs a program owns the screen with no box: its own code
   draws at once; a callback that starts under it waits, as it always did. */
static void test_a_loops_own_code_draws_but_a_callback_under_it_waits(void)
{
	reset();
	wpe_paint_loop_enter(&modal_run_loop);
	show_verdict = wpe_paint_show(paint_letter, (void *)&A, "A");
	chk("the loop's own code: now", show_verdict, WPE_PAINT_NOW);
	inner_verdict = -1;
	run_fd_callback(callback_shows_under_a_loop);
	chk("a callback under the loop: kept", inner_verdict, WPE_PAINT_DEFERRED);
	chk_str("only the loop's own paint was drawn", order, "A");
	wpe_paint_loop_leave(&modal_run_loop);
	wpe_paint_replay_if_idle();
	chk_str("the callback's paint when the loop ends", order, "AB");
}

static int wait_pred_shows(void)
{
	inner_verdict = wpe_paint_show(paint_letter, (void *)&A, "A");
	return 1;
}

static void test_show_while_a_command_has_the_terminal_waits(void)
{
	reset();
	inner_verdict = -1;
	wpe_fd_wait_for(wait_pred_shows, 0, "a command that has the terminal");
	chk("kept while the command has the terminal", inner_verdict,
	    WPE_PAINT_DEFERRED);
	wpe_paint_replay_if_idle();
	chk_str("drawn when it ends", order, "A");
}

/* The loop's own work that is no callback (a stall said, a write finished)
   is content like a callback's: a window other than text on top keeps it. */
static void test_the_loops_own_work_is_asked_like_a_callback(void)
{
	reset();
	text_on_top = 0;
	wpe_paint_loop_work(1);
	show_verdict = wpe_paint_show(paint_letter, (void *)&A, "A");
	wpe_paint_loop_work(0);
	chk("loop work, no text window on top: kept", show_verdict,
	    WPE_PAINT_DEFERRED);
	text_on_top = 1;
	wpe_paint_replay_if_idle();
	chk_str("shown once the editor is idle", order, "A");
	order[0] = '\0';
	wpe_paint_loop_work(1);
	show_verdict = wpe_paint_show(paint_letter, (void *)&B, "B");
	wpe_paint_loop_work(0);
	chk("loop work, text window on top: now", show_verdict, WPE_PAINT_NOW);
	box_opens_for_the_test();
	wpe_paint_loop_work(1);
	show_verdict = wpe_paint_show(paint_letter, (void *)&C, "C");
	wpe_paint_loop_work(0);
	chk("loop work under a drawn box: kept", show_verdict, WPE_PAINT_DEFERRED);
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("drawn when the box closes", order, "BC");
}

/* The lines of one replay land in the order the replay wrote them: a show
   asked inside a replay at its own level is drawn at once. */
static void paint_shows_twice(void *data)
{
	(void)data;
	wpe_paint_show(paint_letter, (void *)&B, "B");
	wpe_paint_show(paint_letter, (void *)&C, "C");
}

static void test_a_replay_that_shows_draws_its_lines_in_order(void)
{
	reset();
	wpe_paint_request(paint_shows_twice, NULL, "a replay");
	chk_str("both drawn now, in the order written", order, "BC");
}

static void paint_opens_a_box_then_shows(void *data)
{
	(void)data;
	log_letter('o');
	wpe_paint_modal_enter("a box the replay opened");
	inner_verdict = wpe_paint_show(paint_letter, (void *)&C, "C");
}

/* A replay may open a box; what it asks under that box is kept and runs
   after the box closes. */
static void test_a_replay_that_opens_a_box_keeps_what_it_asks_after(void)
{
	reset();
	inner_verdict = -1;
	wpe_paint_request(paint_opens_a_box_then_shows, NULL, "a replay");
	chk("asked under the box the replay opened: kept", inner_verdict,
	    WPE_PAINT_DEFERRED);
	chk_str("only the box's opener ran", order, "o");
	wpe_paint_modal_leave();
	wpe_paint_replay_if_idle();
	chk_str("the kept paint runs after the box closed", order, "oC");
}

static int flush_calls = 0;
#define FLUSH_ANSWER 7
static int desk_flush(void) { flush_calls++; return FLUSH_ANSWER; }

static void test_the_one_flush_reaches_the_desk(void)
{
	flush_calls = 0;
	chk("the display's answer comes back", wpe_paint_flush(), FLUSH_ANSWER);
	chk("the desk was asked once", flush_calls, 1);
}

/* ---- the stray net: a callback that draws under a drawn box ---- */

static void callback_writes_a_cell(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_cells++;
}

static void callback_sends_terminal_bytes(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_writes++;
}

static void callback_writes_nothing(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
}

static void callback_draws_as_the_owner(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_owner_draws(1);
	wpe_paint_cells++;
	wpe_paint_owner_draws(0);
}

static void test_a_callback_that_writes_a_cell_under_a_box_is_a_stray(void)
{
	int before;

	reset();
	unlink(TRACE_FILE);
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
	box_opens_for_the_test();
	before = wpe_paint_stray_count();
	run_fd_callback(callback_writes_a_cell);
	chk("one stray", wpe_paint_stray_count() - before, 1);
	chk("the trace names the box", trace_has("paint stray under a dialog"), 1);
	run_fd_callback(callback_sends_terminal_bytes);
	chk("terminal bytes with no cell are a stray too",
	    wpe_paint_stray_count() - before, 2);
	run_fd_callback(callback_writes_nothing);
	chk("a callback that writes nothing is none",
	    wpe_paint_stray_count() - before, 2);
	run_fd_callback(callback_draws_as_the_owner);
	chk("the owner's own drawing is none", wpe_paint_stray_count() - before, 2);
	wpe_paint_modal_leave();
	run_fd_callback(callback_writes_a_cell);
	chk("no box: none", wpe_paint_stray_count() - before, 2);
	unsetenv("XWPE_UI_TRACE");
	unlink(TRACE_FILE);
}

/* The box the callback opened is not under a callback of its own: the cells
   it draws are the box's own, and a menu that runs its action is not a box
   drawn. */
static void callback_opens_a_box_and_writes(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	box_opens_for_the_test();
	wpe_paint_cells++;
}

static void test_the_callback_that_opened_the_box_is_not_a_stray(void)
{
	int before;

	reset();
	before = wpe_paint_stray_count();
	run_fd_callback(callback_opens_a_box_and_writes);
	chk("the opener's own writes", wpe_paint_stray_count() - before, 0);
	wpe_paint_modal_leave();
	box_opens_for_the_test();
	wpe_paint_slot_drawn(1, 0);
	run_fd_callback(callback_writes_a_cell);
	chk("under a hidden box: not counted", wpe_paint_stray_count() - before, 0);
	wpe_paint_modal_leave();
}

/* A box opened inside a callback (the assistant's approval opens inside the
   host's callback): a second callback that starts under it and draws is a
   stray, found at the level the box opened at and counted once. */
static void inner_callback_writes_a_cell(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_cells++;
}

static void callback_opens_a_box_then_polls(int fd, void *data)
{
	int inner[2];
	char byte = 'y';

	(void)data;
	take_the_byte(fd);
	box_opens_for_the_test();
	if (pipe(inner) != 0)
		return;
	if (write(inner[1], &byte, 1) != 1)
		return;
	wpe_fd_add(inner[0], POLLIN, inner_callback_writes_a_cell, NULL);
	wpe_fd_poll(NO_WAIT_MS);
	wpe_fd_del(inner[0]);
	close(inner[0]);
	close(inner[1]);
}

static void test_a_stray_under_a_box_a_callback_opened_is_counted_once(void)
{
	int before;

	reset();
	before = wpe_paint_stray_count();
	run_fd_callback(callback_opens_a_box_then_polls);
	chk("one stray, at the inner callback", wpe_paint_stray_count() - before, 1);
	wpe_paint_modal_leave();
}

/* ---- the keys a waiting box keeps (K1 to K6) ---- */

static void drain_kept(void)
{
	WpeTypedKey k;

	while (wpe_paint_keys_next(&k))
		;
}

/* @scenario SC-ai-capture-wait-k1-owner */
/* K1: what was typed before the box is kept in order, the box reads only
   later keys, what the display drops at the close is the box's, and the kept
   keys come back once, in order, with what they carried. */
static void test_k1_a_hold_keeps_what_was_typed_and_gives_it_back_in_order(void)
{
	WpeTypedKey k;
	int n;

	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, 'a', 0);
	script_add(WPE_TYPED_KEY, 'b', 1);
	script_add(WPE_TYPED_OTHER, 0, 0);       /* a wheel step: not kept, and the take goes on */
	script_add(WPE_TYPED_KEY, 'c', 0);
	script_add(WPE_TYPED_RESIZED, 0, 0);
	typed_settles = 0;
	wpe_paint_modal_enter("the waiting box");
	wpe_paint_keys_hold("hooks-wait");
	chk("the hold let the display settle once", typed_settles, 1);
	chk_str("the hold named itself to the display", typed_settle_name, "hooks-wait");
	chk("three keys and the resize are kept", wpe_paint_keys_kept(), 4);
	chk("nothing is readable between hold and release", wpe_paint_keys_next(&k), 0);
	script_clear();
	script_add(WPE_TYPED_KEY, 'z', 0);
	chk("the box reads only what came after the hold", wpe_paint_keys_wait_key(), 'z');
	script_add(WPE_TYPED_KEY, 27, 0);
	chk("the box reads Esc", wpe_paint_keys_wait_key(), 27);
	chk("and still nothing is readable", wpe_paint_keys_next(&k), 0);
	probe_readable_in_drop = 1;
	readable_in_drop = -1;
	n = wpe_paint_keys_release("hooks-wait");   /* the box is still up here, so a probe is not "left open" */
	probe_readable_in_drop = 0;
	wpe_paint_modal_leave();
	chk("the release says what the display dropped", n, DROPPED_BY_THE_DISPLAY);
	chk("no kept key was readable while the display dropped", readable_in_drop, 0);
	chk("the resize comes back first", wpe_paint_keys_next(&k) && k.key == WPE_RESIZE, 1);
	chk("then a", wpe_paint_keys_next(&k) && k.key == 'a' && !k.pasted, 1);
	chk("then b, still pasted", wpe_paint_keys_next(&k) && k.key == 'b' && k.pasted, 1);
	chk("then c", wpe_paint_keys_next(&k) && k.key == 'c', 1);
	chk("and no more, nothing twice", wpe_paint_keys_next(&k), 0);
	chk("nothing is kept now", wpe_paint_keys_kept(), 0);
}

/* K1: a second hold before the release keeps in front of nothing new and the
   last release gives back. */
static void test_k1_holds_nest_by_a_count(void)
{
	WpeTypedKey k;

	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, 'a', 0);
	wpe_paint_modal_enter("outer");
	wpe_paint_keys_hold("outer");
	script_clear();
	script_add(WPE_TYPED_KEY, 'b', 0);
	wpe_paint_keys_hold("inner");
	wpe_paint_keys_release("inner");
	chk("the inner release gives nothing back", wpe_paint_keys_next(&k), 0);
	wpe_paint_modal_leave();
	wpe_paint_keys_release("outer");
	chk("the outer release gives back the older key first", wpe_paint_keys_next(&k) && k.key == 'a', 1);
	chk("then the one kept by the inner hold", wpe_paint_keys_next(&k) && k.key == 'b', 1);
	drain_kept();
}

/* Esc always means stop: an Esc typed before the box is not kept, the box's first
   turn reads it, and the keys around it keep their order. */
static void test_k2_an_esc_typed_before_the_box_stops_the_wait_and_is_not_kept(void)
{
	WpeTypedKey k;

	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, 'a', 0);
	script_add(WPE_TYPED_KEY, ESC_TYPED, 0);
	script_add(WPE_TYPED_KEY, 'b', 0);
	script_add(WPE_TYPED_KEY, ESC_TYPED, 1);      /* a pasted byte is text, not the key */
	wpe_paint_modal_enter("the waiting box");
	wpe_paint_keys_hold("esc");
	chk("the Esc is not kept: a, b and the pasted byte are", wpe_paint_keys_kept(), 3);
	chk("the box's first turn reads the Esc", wpe_paint_keys_wait_key(), ESC_TYPED);
	chk("and only once", wpe_paint_keys_wait_key(), 0);
	wpe_paint_keys_release("esc");
	wpe_paint_modal_leave();
	chk("a is given back", wpe_paint_keys_next(&k) && k.key == 'a', 1);
	chk("then b: the Esc is not passed on", wpe_paint_keys_next(&k) && k.key == 'b', 1);
	chk("then the pasted byte", wpe_paint_keys_next(&k) && k.key == ESC_TYPED && k.pasted, 1);
	chk("and no Esc after", wpe_paint_keys_next(&k), 0);
}

/* An Esc a hold took out stops that wait only: a release with no turn in between
   clears it, so the next box's first turn does not read a stale stop. */
static void test_k2_the_release_clears_an_esc_nobody_read(void)
{
	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, ESC_TYPED, 0);
	wpe_paint_modal_enter("the waiting box");
	wpe_paint_keys_hold("first");
	wpe_paint_keys_release("first");             /* no turn read the Esc */
	script_clear();
	script_add(WPE_TYPED_KEY, 'a', 0);
	wpe_paint_keys_hold("second");
	chk("the next box does not read the old Esc", wpe_paint_keys_wait_key(), 0);
	wpe_paint_keys_release("second");
	wpe_paint_modal_leave();
	drain_kept();
}

/* K6: asked with no box and no wait up, the keys are never stranded. */
static void test_k6_a_hold_left_open_is_released_and_traced(void)
{
	WpeTypedKey k;

	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, 'q', 0);
	unlink(TRACE_FILE);
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
	wpe_paint_keys_hold("left");
	chk("a key is asked for with no box up: given", wpe_paint_keys_next(&k) && k.key == 'q', 1);
	chk("the trace says the hold was left open", trace_has("keys hold left open"), 1);
	unsetenv("XWPE_UI_TRACE");
	unlink(TRACE_FILE);
}

/* K5: the ceiling.  The newest is refused and counted, every older key is given
   back, and the status row hears it once at the release. */
static void test_k5_past_the_ceiling_the_newest_is_refused_and_said_once(void)
{
	WpeTypedKey k;
	int i, got = 0, in_order = 1;

	reset();
	script_clear();
	for (i = 0; i < WPE_PAINT_KEPT_MAX + 5; i++)
		script_add(WPE_TYPED_KEY, 'a' + (i % 26), 0);
	keys_lost_said = 0;
	wpe_paint_modal_enter("the waiting box");
	wpe_paint_keys_hold("ceiling");
	chk("no more than the ceiling is kept", wpe_paint_keys_kept(), WPE_PAINT_KEPT_MAX);
	script_clear();
	wpe_paint_modal_leave();
	wpe_paint_keys_release("ceiling");
	chk("the status row heard of the five refused, once", keys_lost_said, 5);
	while (wpe_paint_keys_next(&k)) {
		if (k.key != 'a' + (got % 26))
			in_order = 0;
		got++;
	}
	chk("every older key is given back", got, WPE_PAINT_KEPT_MAX);
	chk("in the order typed", in_order, 1);
}

/* R2-1: a paste kept ends where it is given back, as an entry of its own. */
static void test_r2_1_a_kept_paste_keeps_its_end(void)
{
	WpeTypedKey k;

	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, 'x', 1);
	script_add(WPE_TYPED_PASTE_END, 0, 0);
	script_add(WPE_TYPED_KEY, 'y', 0);
	wpe_paint_modal_enter("the waiting box");
	wpe_paint_keys_hold("paste");
	wpe_paint_modal_leave();
	wpe_paint_keys_release("paste");
	chk("the pasted key", wpe_paint_keys_next(&k) && k.key == 'x' && k.pasted && !k.paste_end, 1);
	chk("then the paste's end, in its place", wpe_paint_keys_next(&k) && k.paste_end, 1);
	chk("then the key typed after it", wpe_paint_keys_next(&k) && k.key == 'y' && !k.pasted, 1);
	chk("and nothing more", wpe_paint_keys_next(&k), 0);
}

/* A paste that still streams when the box opens goes on being the paste's: what
   arrives of it while the box is up is kept, not the box's. */
static void test_a_paste_that_streams_into_the_box_stays_whole(void)
{
	WpeTypedKey k;

	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, 'a', 1);       /* the hold ends inside a paste */
	wpe_paint_modal_enter("the waiting box");
	wpe_paint_keys_hold("paste");
	script_clear();
	script_add(WPE_TYPED_KEY, 'b', 1);
	script_add(WPE_TYPED_PASTE_END, 0, 0);
	script_add(WPE_TYPED_KEY, 'z', 0);
	chk("the rest of the paste is not the box's", wpe_paint_keys_wait_key(), 'z');
	wpe_paint_modal_leave();
	wpe_paint_keys_release("paste");
	chk("a", wpe_paint_keys_next(&k) && k.key == 'a', 1);
	chk("b joined it", wpe_paint_keys_next(&k) && k.key == 'b' && k.pasted, 1);
	chk("the end follows", wpe_paint_keys_next(&k) && k.paste_end, 1);
	chk("and nothing else", wpe_paint_keys_next(&k), 0);
}

/* K4: a question drops what was kept for the next reader, says how many, and a
   resize that was kept stays; a series keeps them. */
static void test_k4_a_question_drops_released_keys_as_type_ahead(void)
{
	WpeAsk ask = WPE_ASK("review");
	WpeAsk series = WPE_ASK_SERIES("series");
	WpeTypedKey k;
	int dropped;

	reset();
	script_clear();
	script_add(WPE_TYPED_KEY, 'a', 1);
	script_add(WPE_TYPED_KEY, 'b', 0);
	script_add(WPE_TYPED_RESIZED, 0, 0);
	script_add(WPE_TYPED_PASTE_END, 0, 0);
	wpe_paint_modal_enter("the waiting box");
	wpe_paint_keys_hold("k4");
	wpe_paint_modal_leave();
	wpe_paint_keys_release("k4");
	wpe_paint_ask_settle(&series);
	chk("a series keeps what was kept", wpe_paint_keys_kept(), 4);
	paste_back_n = 0;
	dropped = wpe_paint_ask_settle(&ask);
	chk("the question dropped the display's three and the two kept", dropped, DROPPED_BY_THE_DISPLAY + 2);
	chk("it saw the paste", wpe_paint_ask_pasted(&ask), 1);
	chk("the resize stays for the next read", wpe_paint_keys_kept(), 1);
	chk("and it is first", wpe_paint_keys_next(&k) && k.key == WPE_RESIZE, 1);
	chk("the paste's end ran and the readers' flag went back to the decoder's",
	    paste_back_n >= 2 && paste_back_log[paste_back_n - 2] == WPE_PASTE_BACK_END
	    && paste_back_log[paste_back_n - 1] == WPE_PASTE_BACK_DECODER, 1);
}

/* ---- work that reads keys runs at the key loop's turn (U1 to U8) ---- */

static void callback_does_nothing(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
}

/* A row that reads the trace starts a new one and ends it. */
static void trace_begin(void)
{
	unlink(TRACE_FILE);
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
}

static void trace_end(void)
{
	unsetenv("XWPE_UI_TRACE");
	unlink(TRACE_FILE);
}

/* Give the turn back to a clean queue and a clean display for the next row. */
static void turn_clean(void)
{
	script_clear();
	drain_kept();
	wpe_paint_loop_work(0);
	wpe_paint_turn();
	order[0] = '\0';
}

/* @scenario SC-lsp-turn-u1 */
/* U1: turn work is not run by the request that asked for it, by a paint that
   runs now, or by a callback's end; only the turn runs it. */
static void test_u1_turn_work_is_run_by_the_turn_only(void)
{
	reset();
	trace_begin();
	chk("asked for the turn: kept, never run now",
	    wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn"), WPE_PAINT_DEFERRED);
	chk_str("the caller did not run it", order, "");
	chk("a paint asked meanwhile runs now",
	    wpe_paint_request(paint_letter, (void *)&B, "B"), WPE_PAINT_NOW);
	chk_str("and that drain left the turn work alone", order, "B");
	run_fd_callback(callback_does_nothing);
	chk_str("a callback's end does not run it", order, "B");
	chk("the trace names the request", trace_has("paint at turn kept A at the turn"), 1);
	wpe_paint_turn();
	chk_str("the turn runs it", order, "BA");
	chk("the trace names the turn", trace_has("paint turn A at the turn"), 1);
	wpe_paint_turn();
	chk_str("and only once", order, "BA");
	trace_end();
}

/* @scenario SC-lsp-turn-u2 */
/* U2: order asked is order run; the end of a callback runs the paints ahead
   of the turn work and stops there. */
static void test_u2_paints_and_turn_work_run_in_the_order_asked(void)
{
	reset();
	wpe_paint_modal_enter("a dialog");
	wpe_paint_request(paint_letter, (void *)&C, "C");
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	wpe_paint_request(paint_letter, (void *)&B, "B");
	wpe_paint_modal_leave();
	run_fd_callback(callback_does_nothing);
	chk_str("the callback's end draws the paint ahead and stops", order, "C");
	wpe_paint_turn();
	chk_str("the turn runs the turn work, then the paint behind it", order, "CAB");
}

/* @scenario SC-lsp-turn-u3 */
/* U3: the same turn work asked twice is kept once; a full queue refuses and
   names it once; a refused request is not one the turn has to wait for. */
static void test_u3_turn_work_is_kept_once_and_the_queue_is_bounded(void)
{
	WpeWaitMark mark;
	int i;

	reset();
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	wpe_paint_turn();
	chk_str("kept once, run once", order, "A");
	wpe_paint_modal_enter("a dialog");
	for (i = 0; i < WPE_PAINT_DEFER_MAX; i++) {
		bound_data[i] = 'a' + i;
		wpe_paint_request(paint_letter, &bound_data[i], "kept");
	}
	wpe_paint_modal_leave();
	mark = wpe_paint_wait_begin();
	chk("the seventeenth is refused",
	    wpe_paint_at_turn(paint_letter, (void *)&B, "the turn work refused"), WPE_PAINT_REFUSED);
	chk("a refused request ends no wait", wpe_paint_wait_notice(&mark), 0);
	wpe_paint_turn();
	chk("the status row names it once", lost_times, 1);
	chk_str("by its name", lost_said, "the turn work refused");
	turn_clean();
}

/* @scenario SC-lsp-turn-u4 */
/* U4: the wait mark: a request made since the last turn ends a display's
   wait once, at depth 0 and idle only, and never again for the same one. */
static void test_u4_a_request_ends_a_wait_once(void)
{
	WpeWaitMark mark;

	reset();
	trace_begin();
	wpe_paint_turn();
	mark = wpe_paint_wait_begin();
	chk("nothing asked: no notice", wpe_paint_wait_notice(&mark), 0);
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	chk("asked during the wait: the key loop goes round",
	    wpe_paint_wait_notice(&mark), WPE_TOP_CHANGED);
	chk("the trace names the cause", trace_has("wait notice turn"), 1);
	wpe_paint_turn();
	mark = wpe_paint_wait_begin();
	chk("the turn saw it: the next wait is not ended", wpe_paint_wait_notice(&mark), 0);

	script_add(WPE_TYPED_KEY, 'x', 0);
	wpe_paint_at_turn(paint_letter, (void *)&B, "B at the turn");
	wpe_paint_turn();
	chk("a key first: B is still kept", wpe_paint_keys_kept(), 1);
	mark = wpe_paint_wait_begin();
	chk("kept and seen: no notice, nothing can spin on it", wpe_paint_wait_notice(&mark), 0);
	turn_clean();

	mark = wpe_paint_wait_begin();
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	wpe_paint_modal_enter("a dialog");
	chk("a box owns the screen: no notice", wpe_paint_wait_notice(&mark), 0);
	wpe_paint_modal_leave();
	turn_clean();

	wpe_paint_turn();
	mark = wpe_paint_wait_begin();
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	text_on_top = 0;
	chk("a list is on top: not idle, no notice", wpe_paint_wait_notice(&mark), 0);
	text_on_top = 1;
	turn_clean();

	wpe_paint_turn();
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	mark = wpe_paint_wait_begin();
	chk("asked after the last turn, before the wait began: the wait is ended",
	    wpe_paint_wait_notice(&mark), WPE_TOP_CHANGED);
	turn_clean();

	mark = wpe_paint_wait_begin();
	wpe_paint_modal_enter("a dialog");
	top_changes++;
	chk("a box owns the screen: a new top window is not told either",
	    wpe_paint_wait_notice(&mark), 0);
	wpe_paint_modal_leave();

	mark = wpe_paint_wait_begin();
	top_changes++;
	chk("a new window on top still ends the wait", wpe_paint_wait_notice(&mark), WPE_TOP_CHANGED);
	trace_end();
}

/* @scenario SC-lsp-turn-u5 */
/* U5: a box opened inside a callback, or by a paint replay, is counted; one
   opened by turn work is not. */
static void callback_opens_a_box_for_the_count(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_modal_enter("a box a callback opened");
}

static void test_u5_a_box_under_a_callback_or_a_replay_is_counted(void)
{
	int under_callback, under_replay;

	reset();
	trace_begin();
	under_callback = wpe_paint_modal_under_callback_count();
	under_replay = wpe_paint_modal_under_replay_count();
	run_fd_callback(callback_opens_a_box_for_the_count);
	chk("a box opened in a callback: one", wpe_paint_modal_under_callback_count() - under_callback, 1);
	chk("and no replay", wpe_paint_modal_under_replay_count() - under_replay, 0);
	chk("the trace says so", trace_has("modal under a callback a box a callback opened"), 1);
	wpe_paint_modal_leave();

	under_callback = wpe_paint_modal_under_callback_count();
	wpe_paint_request(paint_opens_a_box, (void *)&A, "A opens a box");
	chk("a box a paint replay opened: one", wpe_paint_modal_under_replay_count() - under_replay, 1);
	chk("and no callback", wpe_paint_modal_under_callback_count() - under_callback, 0);
	chk("the trace says so", trace_has("modal under a paint replay a box a paint opened"), 1);
	wpe_paint_modal_leave();

	order[0] = '\0';
	under_callback = wpe_paint_modal_under_callback_count();
	under_replay = wpe_paint_modal_under_replay_count();
	wpe_paint_at_turn(paint_opens_a_box, (void *)&B, "B opens a box at the turn");
	wpe_paint_turn();
	chk_str("the turn work ran and opened its box", order, "B");
	chk("the box is up", wpe_paint_modal_depth(), 1);
	chk("turn work is not under a callback", wpe_paint_modal_under_callback_count() - under_callback, 0);
	chk("turn work is not under a replay", wpe_paint_modal_under_replay_count() - under_replay, 0);
	wpe_paint_modal_leave();
	trace_end();
}

/* @scenario SC-lsp-turn-u6 */
/* U6: a key typed before the turn is read first; the turn work waits for the
   next round, and an Esc typed then is a key, not a stop. */
static void test_u6_a_key_typed_before_the_turn_is_read_first(void)
{
	WpeTypedKey k;

	reset();
	trace_begin();
	script_clear();
	script_add(WPE_TYPED_KEY, 'x', 0);
	script_add(WPE_TYPED_KEY, 27, 0);
	wpe_paint_request(paint_letter, (void *)&B, "B");
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	wpe_paint_turn();
	chk_str("the paint ahead is drawn, the turn work waits for the keys", order, "B");
	chk("both keys are kept for the reader, Esc among them", wpe_paint_keys_kept(), 2);
	chk("the first key comes back first", wpe_paint_keys_next(&k) && k.key == 'x', 1);
	wpe_paint_turn();
	chk_str("one key is still kept: the turn work still waits", order, "B");
	chk("Esc is given back as a key", wpe_paint_keys_next(&k) && k.key == 27, 1);
	wpe_paint_turn();
	chk_str("nothing typed: the turn runs the work", order, "BA");
	chk("the trace says why it waited", trace_has("paint turn waits for keys"), 1);
	trace_end();
	turn_clean();
}

/* @scenario SC-lsp-turn-u7 */
/* U7: no turn work while a callback or the loop's own work is running, even
   when a nested key loop calls the turn. */
static void callback_asks_then_goes_round(int fd, void *data)
{
	(void)data;
	take_the_byte(fd);
	wpe_paint_at_turn(paint_letter, (void *)&A, "A at the turn");
	wpe_paint_turn();
	log_letter('c');
}

static void test_u7_no_turn_work_inside_a_callback_or_loop_work(void)
{
	reset();
	trace_begin();
	run_fd_callback(callback_asks_then_goes_round);
	chk_str("a nested key loop in a callback ran nothing", order, "c");
	chk("the trace says it refused", trace_has("paint turn refused in a callback"), 1);
	wpe_paint_turn();
	chk_str("the turn after the callback runs it", order, "cA");

	order[0] = '\0';
	wpe_paint_at_turn(paint_letter, (void *)&B, "B at the turn");
	wpe_paint_loop_work(1);
	wpe_paint_turn();
	chk_str("loop work running: refused", order, "");
	wpe_paint_loop_work(0);
	wpe_paint_turn();
	chk_str("loop work over: run", order, "B");
	trace_end();
}

/* @scenario SC-lsp-turn-u8 */
/* U8: turn work runs outside the replay bracket, as the handling of the
   user's key does: a paint it asks for while idle draws now, and a box that
   paint opens is counted as under a replay. */
static int turn_verdict = -1;

static void turn_work_asks_for_a_paint(void *data)
{
	(void)data;
	log_letter('T');
	turn_verdict = wpe_paint_request(paint_letter, (void *)&B, "B");
	log_letter('t');
}

static void turn_work_asks_for_a_box_paint(void *data)
{
	(void)data;
	wpe_paint_request(paint_opens_a_box, (void *)&C, "C opens a box");
}

static void test_u8_turn_work_runs_outside_the_replay_bracket(void)
{
	int under_replay;

	reset();
	turn_verdict = -1;
	wpe_paint_at_turn(turn_work_asks_for_a_paint, NULL, "turn work");
	wpe_paint_turn();
	chk("a paint asked by turn work draws now", turn_verdict, WPE_PAINT_NOW);
	chk_str("in the order it was asked", order, "TBt");

	order[0] = '\0';
	under_replay = wpe_paint_modal_under_replay_count();
	wpe_paint_at_turn(turn_work_asks_for_a_box_paint, NULL, "turn work");
	wpe_paint_turn();
	chk_str("the paint ran and opened its box", order, "C");
	chk("that replay's box is counted", wpe_paint_modal_under_replay_count() - under_replay, 1);
	wpe_paint_modal_leave();
}

/* @scenario SC-lsp-turn-u9 */
/* U9: a paint and turn work with the same function and data are two entries:
   the paint runs in the replay bracket, the turn work outside it. */
static void test_u9_a_paint_and_turn_work_with_the_same_data_stay_two(void)
{
	int under_replay;

	reset();
	wpe_paint_modal_enter("a dialog");
	chk("the paint is kept",
	    wpe_paint_request(paint_opens_a_box, (void *)&A, "A opens a box"), WPE_PAINT_DEFERRED);
	chk("the same turn work is kept too, not folded into the paint",
	    wpe_paint_at_turn(paint_opens_a_box, (void *)&A, "A opens a box"), WPE_PAINT_DEFERRED);
	wpe_paint_modal_leave();
	under_replay = wpe_paint_modal_under_replay_count();
	wpe_paint_turn();
	chk_str("the paint ran and its box holds the turn work back", order, "A");
	chk("the paint's box is counted as under a replay",
	    wpe_paint_modal_under_replay_count() - under_replay, 1);
	wpe_paint_modal_leave();
	wpe_paint_turn();
	chk_str("the turn work is still there and runs", order, "AA");
	chk("outside the replay bracket: its box is not counted",
	    wpe_paint_modal_under_replay_count() - under_replay, 1);
	wpe_paint_modal_leave();
	turn_clean();
}

/* @scenario SC-lsp-turn-u10 */
/* U10: a turn that cannot run (nested in turn work, or called by a paint that
   is drawing) still notes what it has seen, so a wait cannot spin on it. */
static int notice_in_a_paint = -1;
static int notice_in_turn_work = -1;

static void paint_goes_round_the_loop(void *data)
{
	WpeWaitMark mark;

	(void)data;
	wpe_paint_at_turn(paint_letter, (void *)&B, "B at the turn");
	wpe_paint_turn();
	mark = wpe_paint_wait_begin();
	notice_in_a_paint = wpe_paint_wait_notice(&mark);
}

static void turn_work_goes_round_the_loop(void *data)
{
	WpeWaitMark mark;

	(void)data;
	wpe_paint_at_turn(paint_letter, (void *)&C, "C at the turn");
	wpe_paint_turn();
	mark = wpe_paint_wait_begin();
	notice_in_turn_work = wpe_paint_wait_notice(&mark);
}

static void test_u10_a_turn_that_cannot_run_still_notes_what_it_saw(void)
{
	reset();
	notice_in_a_paint = notice_in_turn_work = -1;
	wpe_paint_request(paint_goes_round_the_loop, NULL, "a paint that goes round");
	chk("a turn called by a paint: the wait is not ended", notice_in_a_paint, 0);
	turn_clean();

	wpe_paint_at_turn(turn_work_goes_round_the_loop, NULL, "turn work that goes round");
	wpe_paint_turn();
	chk("a turn nested in turn work: the wait is not ended", notice_in_turn_work, 0);
	turn_clean();
}

/* ---- the text drawer (e_pr_text, in the grid's owner) ---- */

#define DRAW_COLS        80
#define DRAW_ROWS        24
#define DRAW_X           10
#define DRAW_Y           5
#define DRAW_COL         0x07
#define DRAW_HOT         0x1e
#define DRAW_WIDE_CP     0x65e5
#define DRAW_N_TILDE_CP  0xf1
#define DRAW_U_ACUTE_CP  0xfa
#define DRAW_NO_HOT      (-1)
#define DRAW_NO_PAD      0

static int cell_ch(int x)
{
	return schirm[DRAW_Y * MAXSCOL + x].ch;
}

static int cell_attr(int x)
{
	return schirm[DRAW_Y * MAXSCOL + x].attr;
}

static int cell_flags(int x)
{
	return schirm[DRAW_Y * MAXSCOL + x].flags;
}

/* A UTF-8 locale and a grid with every cell zero: without the locale a wide
   character is one cell and the wide rows prove nothing, so this is the guard
   the drawer rows run first. */
static void drawer_ready(void)
{
	if (!setlocale(LC_ALL, "C.UTF-8"))
		setlocale(LC_ALL, "en_US.UTF-8");
	chk("a UTF-8 locale gives a wide character two columns",
	    wcwidth((wchar_t)DRAW_WIDE_CP), 2);
	wpe_grid_take(DRAW_COLS, DRAW_ROWS);
	wpe_grid_wipe();
}

static void test_text_drawer_puts_one_character_in_one_cell(void)
{
	int took;

	drawer_ready();
	took = e_pr_text(DRAW_X, DRAW_Y, "\xc3\xb1\xe6\x97\xa5" "a", DRAW_COL,
	                 DRAW_NO_PAD, DRAW_NO_HOT, DRAW_HOT);
	chk("e_pr_text returns the cells it took", took, 4);
	chk("a blank before the text", cell_ch(DRAW_X - 1), ' ');
	chk("a two-byte letter is one cell", cell_ch(DRAW_X), DRAW_N_TILDE_CP);
	chk("a wide character is in its own cell", cell_ch(DRAW_X + 1), DRAW_WIDE_CP);
	chk("a wide character is marked wide", cell_flags(DRAW_X + 1), CELL_WIDE);
	chk("its second cell is a spacer", cell_flags(DRAW_X + 2), CELL_WIDE_SPACER);
	chk("the next letter follows the two cells", cell_ch(DRAW_X + 3), 'a');
	chk("a blank after the text", cell_ch(DRAW_X + 4), ' ');
	chk("the text takes the colour given", cell_attr(DRAW_X), DRAW_COL);
}

static void test_text_drawer_lights_the_hot_character(void)
{
	int i;

	drawer_ready();
	e_pr_text(DRAW_X, DRAW_Y, "\xc3\xb1" "and\xc3\xba", DRAW_COL, DRAW_NO_PAD,
	          2, DRAW_HOT);
	chk("the first character keeps the colour", cell_attr(DRAW_X), DRAW_COL);
	chk("the second keeps the colour", cell_attr(DRAW_X + 1), DRAW_COL);
	chk("the third character is the hot one", cell_attr(DRAW_X + 2), DRAW_HOT);
	chk("the hot character is the third letter", cell_ch(DRAW_X + 2), 'n');
	chk("the fourth keeps the colour", cell_attr(DRAW_X + 3), DRAW_COL);
	chk("the last is the accented letter", cell_ch(DRAW_X + 4), DRAW_U_ACUTE_CP);
	for (i = 0; i < 5; i++)
		if (i != 2)
			chk("every other character has the plain colour",
			    cell_attr(DRAW_X + i), DRAW_COL);
}

static void test_text_drawer_pads_to_its_field(void)
{
	int i;

	drawer_ready();
	chk("two letters take two cells",
	    e_pr_text(DRAW_X, DRAW_Y, "ab", DRAW_COL, 6, DRAW_NO_HOT, DRAW_HOT), 2);
	chk("the first letter", cell_ch(DRAW_X), 'a');
	chk("the second letter", cell_ch(DRAW_X + 1), 'b');
	for (i = 2; i < 6; i++)
		chk("the field is filled with blanks", cell_ch(DRAW_X + i), ' ');
	chk("the field's blanks have the colour", cell_attr(DRAW_X + 5), DRAW_COL);
	chk("a blank after the field", cell_ch(DRAW_X + 6), ' ');
	chk("the cell after that is untouched", cell_attr(DRAW_X + 7), 0);
	drawer_ready();
	chk("a wide character takes two cells of the field",
	    e_pr_text(DRAW_X, DRAW_Y, "\xe6\x97\xa5", DRAW_COL, 4, DRAW_NO_HOT,
	              DRAW_HOT), 2);
	chk("the field's third cell is a blank", cell_ch(DRAW_X + 2), ' ');
	chk("the field's fourth cell is a blank", cell_ch(DRAW_X + 3), ' ');
	chk("the colour reaches the field's end", cell_attr(DRAW_X + 3), DRAW_COL);
	chk("the cell after the field is the closing blank",
	    cell_attr(DRAW_X + 4), DRAW_COL);
	chk("and nothing is drawn past it", cell_attr(DRAW_X + 5), 0);
}

/* A text with a control byte, a stray byte, a character that reorders the
   text and a tab, as an error or message box gets it unfitted: the cells
   e_pr_text takes are the ones wpe_fit_cells counts (1 + 2 + 4 + 6 + 2 + 1),
   and no control reaches the screen. */
#define DRAW_UNSAFE_TEXT "a\x1b" "\xe9" "\xe2\x80\xae" "\tb"
#define DRAW_UNSAFE_SHOWN "a^[\\xe9\\u202e^Ib"

static void test_text_drawer_writes_what_the_fit_counts(void)
{
	const char *want = DRAW_UNSAFE_SHOWN;
	int i, took;

	drawer_ready();
	took = e_pr_text(DRAW_X, DRAW_Y, DRAW_UNSAFE_TEXT, DRAW_COL, DRAW_NO_PAD,
	                 DRAW_NO_HOT, DRAW_HOT);
	chk("the text takes the cells of its shown form", took,
	    (int)strlen(DRAW_UNSAFE_SHOWN));
	for (i = 0; want[i]; i++)
		chk("each cell holds the shown form, never a control",
		    cell_ch(DRAW_X + i), (unsigned char)want[i]);
	chk("a blank after the shown form", cell_ch(DRAW_X + i), ' ');
}

/* ---- the one trace writer: its size limit and its descriptors -------------
   A trace is a file the user asked for, so what he loses when it cannot be
   written is the line, never the editor and the text in it; and a program the
   editor starts never holds a descriptor of it. */

/* How many of the process's own descriptors a scan looks at. */
#define TRACE_FD_SCAN_MAX 256

/* How many SIGXFSZ the row's handler saw: a writer that wears the size guard
   ignores the signal, so the count stays 0 and the line is simply lost. */
static int size_signals_seen;

static void size_signal_counted(int sig)
{
	(void)sig;
	size_signals_seen++;
}

/* The bytes the trace file holds, or -1 when there is no trace file. */
static long trace_file_size(void)
{
	struct stat st;

	if (stat(TRACE_FILE, &st) != 0)
		return(-1);
	return((long)st.st_size);
}

/* Does the process hold a descriptor of the trace file?  1 when one of its
   descriptors is that file, 0 when none is, -1 when there is no file to be.
   The scan is by number, not by /proc, so it reads the same on every system. */
static int trace_descriptor_held(void)
{
	struct stat want, got;
	int fd, held = 0;

	if (stat(TRACE_FILE, &want) != 0)
		return(-1);
	for (fd = 0; fd < TRACE_FD_SCAN_MAX; fd++) {
		if (fstat(fd, &got) != 0)
			continue;
		if (got.st_dev == want.st_dev && got.st_ino == want.st_ino)
			held = 1;
	}
	return(held);
}

/* A trace file that reached the session's size limit (`ulimit -f`): the line
   the writer was asked for is lost and the editor goes on.  Without the write
   owner's guard the same write raises SIGXFSZ, whose default action ends the
   editor with the user's unsaved text in it -- which is what a long traced
   session did to every editor a size-limited row started. */
static void test_a_trace_line_past_a_size_limit_costs_the_line(void)
{
	struct rlimit limit, saved;
	struct sigaction count, before;
	long size, after;
	int lost, signals, rc, set_rc;

	reset();
	trace_begin();
	wpe_ui_trace("a line before the limit");
	size = trace_file_size();
	chk("the line before the limit is in the file", trace_has("before the limit"), 1);
	if (size < 0) {
		printf("FAIL: no trace file to limit\n");
		fails++;
		trace_end();
		return;
	}
	/* The signal counted, not left at its default: a writer that does not
	   wear the guard then says so instead of ending the test. */
	size_signals_seen = 0;
	memset(&count, 0, sizeof count);
	count.sa_handler = size_signal_counted;
	sigemptyset(&count.sa_mask);
	sigaction(SIGXFSZ, &count, &before);
	rc = getrlimit(RLIMIT_FSIZE, &saved);
	chk("the size limit the session has is read", rc, 0);
	limit = saved;
	limit.rlim_cur = (rlim_t)size;
	fflush(NULL);       /* nothing of the test's own is written inside the limit */
	set_rc = setrlimit(RLIMIT_FSIZE, &limit);
	/* One line under the limit, and what it did is read out at once: the
	   limit is back before anything is said, so this row's own failure is
	   written in full and not cut by the limit it set. */
	wpe_ui_trace("a line past the limit");
	lost = trace_has("past the limit");
	signals = size_signals_seen;
	after = trace_file_size();
	setrlimit(RLIMIT_FSIZE, &saved);
	sigaction(SIGXFSZ, &before, NULL);
	chk("the limit came down to the file's size", set_rc, 0);
	chk("the line past the limit is lost", lost, 0);
	chk("and the write raised no signal the writer left at its default",
	    signals, 0);
	chk("the file kept the line written before the limit",
	    (int)(after == size), 1);
	trace_end();
}

/* The guard is worn for the length of the write and no longer: a program the
   editor starts later must not inherit an ignored SIGXFSZ, or a size limit
   the user set would silently not apply to it. */
static void test_a_trace_line_puts_the_size_signal_back(void)
{
	struct sigaction after;

	reset();
	trace_begin();
	wpe_ui_trace("one line");
	sigaction(SIGXFSZ, NULL, &after);
	chk("SIGXFSZ is back at its default once the line is out",
	    (int)(after.sa_handler == SIG_DFL), 1);
	trace_end();
}

/* A writer that opens the file for each line leaves no descriptor behind, so
   a program the editor starts cannot inherit one and write into the trace. */
static void test_a_trace_line_leaves_no_descriptor_of_the_file(void)
{
	reset();
	trace_begin();
	wpe_ui_trace("one line");
	chk("the line reached the file", trace_has("one line"), 1);
	chk("no descriptor of the process is the trace file",
	    trace_descriptor_held(), 0);
	trace_end();
}

/* The flags every trace file is opened with carry close-on-exec: for a writer
   that keeps one open (a language server's wire, a trace build's own lines) as
   much as for the one that opens per line, a program the editor starts never
   inherits a descriptor that writes into the user's trace.  The per-line
   writer's own descriptor is not observable from outside -- it is closed
   before the call returns, which the row above reads. */
static void test_the_trace_open_flags_close_the_descriptor_on_exec(void)
{
	int fd, flags;

	reset();
	trace_begin();
	fd = wpe_trace_open(TRACE_FILE);
	chk("a trace file opens with the writer's flags", fd >= 0, 1);
	if (fd >= 0) {
		flags = fcntl(fd, F_GETFD);
		chk("a program the editor starts does not inherit it",
		    (flags & FD_CLOEXEC) != 0, 1);
		close(fd);
	}
	trace_end();
}

/* One record onto a trace file a writer keeps open, through the one writer. */
static void kept_trace_put(int fd, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	wpe_trace_vput(fd, fmt, ap);
	va_end(ap);
}

/* A trace kept open for every message (a language server's wire, a trace
   build's own records) reaches the size limit like any other: the record is
   lost and the editor goes on, as for a line the writer opens itself. */
static void test_a_kept_trace_record_past_a_size_limit_costs_the_record(void)
{
	struct rlimit limit, saved;
	struct sigaction count, before;
	long size, after;
	int fd, lost, signals, set_rc;

	reset();
	trace_begin();
	fd = wpe_trace_open(TRACE_FILE);
	chk("a kept trace file opens", fd >= 0, 1);
	if (fd < 0) {
		trace_end();
		return;
	}
	kept_trace_put(fd, "a record before the limit\n");
	size = trace_file_size();
	chk("the record before the limit is in the file",
	    trace_has("record before the limit"), 1);
	size_signals_seen = 0;
	memset(&count, 0, sizeof count);
	count.sa_handler = size_signal_counted;
	sigemptyset(&count.sa_mask);
	sigaction(SIGXFSZ, &count, &before);
	getrlimit(RLIMIT_FSIZE, &saved);
	limit = saved;
	limit.rlim_cur = (rlim_t)size;
	fflush(NULL);       /* nothing of the test's own is written inside the limit */
	set_rc = setrlimit(RLIMIT_FSIZE, &limit);
	kept_trace_put(fd, "a record past the limit\n");
	lost = trace_has("record past the limit");
	signals = size_signals_seen;
	after = trace_file_size();
	setrlimit(RLIMIT_FSIZE, &saved);
	sigaction(SIGXFSZ, &before, NULL);
	close(fd);
	chk("the limit came down to the kept file's size", set_rc, 0);
	chk("the kept record past the limit is lost", lost, 0);
	chk("and the kept write raised no signal the writer left at its default",
	    signals, 0);
	chk("the kept file kept the record written before the limit",
	    (int)(after == size), 1);
	trace_end();
}

int main(void)
{
	test_nothing_is_idle_before_the_desk_is_known();
	wpe_paint_desk_set(&desk);
	test_idle_paints_at_once();
	test_under_a_box_the_paint_waits_for_the_key_loop();
	test_the_same_paint_is_kept_once();
	test_paints_run_in_the_order_asked();
	test_a_full_queue_refuses_and_says_so_once();
	test_a_paint_that_opens_a_box_leaves_the_rest_for_later();
	test_a_box_inside_a_box_keeps_the_screen();
	test_a_paint_asked_for_inside_a_paint_runs_after_it();
	test_a_non_text_window_on_top_is_not_idle();
	test_a_nested_wait_is_not_idle();
	test_a_box_reads_its_key_owning_the_screen();
	test_a_boxs_key_read_sees_the_top_window_stand_still();
	test_a_box_throws_the_top_window_notice_away();
	test_depth_past_the_bound_is_traced_and_stays_balanced();
	test_the_trace_shows_deferred_then_replay();
	test_the_overlay_switch();
	test_a_paint_that_asks_for_itself_cannot_hold_the_key_loop();
	test_a_key_taken_without_waiting_is_the_displays();
	test_a_box_opening_tells_the_desk_but_a_key_read_does_not();
	test_a_callback_that_asks_while_idle_is_drawn_at_once();
	test_a_callback_under_a_box_draws_nothing_when_it_returns();
	test_what_a_callback_kept_is_drawn_when_it_returns_idle();
	test_only_the_outermost_callback_draws_what_was_kept();
	test_a_timer_is_a_callback_too();
	test_a_question_settles_once_and_counts_what_it_dropped();
	test_a_plain_box_read_drops_nothing();
	test_the_settle_can_come_before_the_read();
	test_a_paste_is_never_the_answer();
	test_a_paste_in_the_drop_is_remembered();
	test_a_question_names_itself_around_its_read();
	test_a_box_key_follows_the_question_it_carries();
	test_show_with_nothing_open_draws_at_once();
	test_show_under_a_drawn_box_waits_whoever_calls();
	test_show_under_a_boxs_key_read_waits();
	test_show_from_a_hidden_menu_draws_at_once();
	test_a_loops_own_code_draws_but_a_callback_under_it_waits();
	test_show_while_a_command_has_the_terminal_waits();
	test_the_loops_own_work_is_asked_like_a_callback();
	test_a_replay_that_shows_draws_its_lines_in_order();
	test_a_replay_that_opens_a_box_keeps_what_it_asks_after();
	test_the_one_flush_reaches_the_desk();
	test_a_callback_that_writes_a_cell_under_a_box_is_a_stray();
	test_the_callback_that_opened_the_box_is_not_a_stray();
	test_a_stray_under_a_box_a_callback_opened_is_counted_once();
	test_k1_a_hold_keeps_what_was_typed_and_gives_it_back_in_order();
	test_k1_holds_nest_by_a_count();
	test_k2_an_esc_typed_before_the_box_stops_the_wait_and_is_not_kept();
	test_k2_the_release_clears_an_esc_nobody_read();
	test_k6_a_hold_left_open_is_released_and_traced();
	test_k5_past_the_ceiling_the_newest_is_refused_and_said_once();
	test_r2_1_a_kept_paste_keeps_its_end();
	test_a_paste_that_streams_into_the_box_stays_whole();
	test_k4_a_question_drops_released_keys_as_type_ahead();
	test_u1_turn_work_is_run_by_the_turn_only();
	test_u2_paints_and_turn_work_run_in_the_order_asked();
	test_u3_turn_work_is_kept_once_and_the_queue_is_bounded();
	test_u4_a_request_ends_a_wait_once();
	test_u5_a_box_under_a_callback_or_a_replay_is_counted();
	test_u6_a_key_typed_before_the_turn_is_read_first();
	test_u7_no_turn_work_inside_a_callback_or_loop_work();
	test_u8_turn_work_runs_outside_the_replay_bracket();
	test_u9_a_paint_and_turn_work_with_the_same_data_stay_two();
	test_u10_a_turn_that_cannot_run_still_notes_what_it_saw();
	test_text_drawer_puts_one_character_in_one_cell();
	test_text_drawer_lights_the_hot_character();
	test_text_drawer_pads_to_its_field();
	test_text_drawer_writes_what_the_fit_counts();
	test_a_trace_line_past_a_size_limit_costs_the_line();
	test_a_trace_line_puts_the_size_signal_back();
	test_a_trace_line_leaves_no_descriptor_of_the_file();
	test_the_trace_open_flags_close_the_descriptor_on_exec();
	test_a_kept_trace_record_past_a_size_limit_costs_the_record();
	if (fails) {
		printf("test_paint: %d failure(s)\n", fails);
		return 1;
	}
	printf("test_paint: all passed\n");
	return 0;
}
