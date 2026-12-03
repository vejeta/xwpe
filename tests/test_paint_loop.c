/* test_paint_loop.c -- unit test for the loops that own the screen without
 * a box (we_paint.c).  Links we_paint.c and we_fdloop.c only; the editor's
 * desk and its display are played by the hooks below.
 *
 * What the user would see go wrong if a rule broke: a program's window that
 * keeps its old size until the program ends (a size not taken), a wait after
 * a command that ends on a resize and hands the next Return to the editor
 * (a resize answered as a key), a wait that spins when the display has no
 * handed read, or a loop that reads around the owner and so never hears of
 * a resize at all.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <unistd.h>

#include "../we_paint.h"
#include "../we_fdloop.h"
#include "../keys.h"

#define TRACE_FILE   "test_paint_loop.trace"
#define LOG_MAX      256
#define A_KEY        'x'
#define NO_WAIT_MS   0

static int fails;

static void chk(const char *what, int got, int want)
{
	if (got != want) {
		printf("FAIL: %s: got %d want %d\n", what, got, want);
		fails++;
	}
}

/* ---- the desk ---- */

static int size_noted = 0;        /* a size the display only noted */
static int taken_times = 0;
static int handed_script[4];      /* keys the handed read gives, in order */
static int handed_count = 0;
static int handed_next = 0;
static int handed_reads = 0;
static int taken_key = 0;         /* the key take_key finds, 0 for none */
static int resized_hook_calls = 0;

static int desk_text_on_top(void) { return 1; }
static int desk_read_key(void) { return A_KEY; }
static void desk_box_opens(void) { }
static void desk_say_lost(const char *what) { (void)what; }

static int desk_take_key(int want)
{
	int k = taken_key;

	(void)want;
	taken_key = 0;
	return k;
}

static unsigned long desk_top_count(void) { return 0; }

static int desk_settle_and_drop(const char *what, int *pasted)
{
	(void)what;
	*pasted = 0;
	return 0;
}

static int desk_paste_streaming(void) { return 0; }
static void desk_question_begins(const char *w, int d, int p)
{
	(void)w;
	(void)d;
	(void)p;
}
static void desk_question_ends(void) { }

static int desk_handed_key(void)
{
	handed_reads++;
	if (handed_next >= handed_count)
		return 0;
	return handed_script[handed_next++];
}

static int desk_take_resize(void)
{
	if (!size_noted)
		return 0;
	size_noted = 0;
	taken_times++;
	return 1;
}

static void loop_resized_hook(void *self)
{
	(void)self;
	resized_hook_calls++;
}

static WpePaintDesk desk = {
	desk_text_on_top, desk_read_key, desk_box_opens, desk_say_lost,
	desk_take_key, desk_top_count, desk_settle_and_drop,
	desk_paste_streaming, desk_question_begins, desk_question_ends,
	desk_handed_key, desk_take_resize
};

static const WpeLoop run_loop = { "the test's run", loop_resized_hook, NULL };
static const WpeLoop wait_loop = { "the test's wait", NULL, NULL };

static void reset(void)
{
	size_noted = 0;
	taken_times = 0;
	handed_count = 0;
	handed_next = 0;
	handed_reads = 0;
	taken_key = 0;
	resized_hook_calls = 0;
	while (wpe_paint_modal_depth() > 0)
		wpe_paint_modal_leave();
	remove(TRACE_FILE);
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

/* @scenario SC-box-10 */
static void test_a_noted_size_is_laid_out_and_told_to_a_take_loop(void)
{
	reset();
	wpe_paint_loop_enter(&run_loop);
	size_noted = 1;
	chk("a take answers WPE_RESIZE", wpe_paint_loop_key(&run_loop, WPE_LOOP_READ_TAKE), WPE_RESIZE);
	chk("the display took the size once", taken_times, 1);
	chk("the loop's hook ran once", resized_hook_calls, 1);
	chk("the trace names it", trace_has("loop resized the test's run"), 1);
	size_noted = 1;
	chk("the user's take is never a resize", wpe_paint_loop_user_key(&run_loop, WPE_LOOP_READ_TAKE), 0);
	chk("the hook ran for it too", resized_hook_calls, 2);
	taken_key = A_KEY;
	chk("a key typed is the key", wpe_paint_loop_user_key(&run_loop, WPE_LOOP_READ_TAKE), A_KEY);
	chk("no size, no hook", resized_hook_calls, 2);
	wpe_paint_loop_leave(&run_loop);
}

/* @scenario SC-box-10 */
static void test_a_handed_wait_reads_again_after_a_resize(void)
{
	reset();
	handed_script[0] = WPE_RESIZE;
	handed_script[1] = WPE_RESIZE;
	handed_script[2] = A_KEY;
	handed_count = 3;
	wpe_paint_loop_enter(&wait_loop);
	chk("the wait ends on the key, not the resize", wpe_paint_loop_user_key(&wait_loop, WPE_LOOP_READ_HANDED), A_KEY);
	chk("it read three times", handed_reads, 3);
	wpe_paint_loop_leave(&wait_loop);
}

/* @scenario SC-box-10 */
static void test_a_handed_resize_tells_a_loop_with_a_hook_once(void)
{
	reset();
	handed_script[0] = WPE_RESIZE;
	handed_script[1] = A_KEY;
	handed_count = 2;
	wpe_paint_loop_enter(&run_loop);
	chk("the hook's loop gets the key after one resize", wpe_paint_loop_user_key(&run_loop, WPE_LOOP_READ_HANDED), A_KEY);
	chk("its hook ran once", resized_hook_calls, 1);
	wpe_paint_loop_leave(&run_loop);
}

/* @scenario SC-box-10 */
static void test_a_loop_key_gives_the_resize_to_a_loop_that_keeps_geometry(void)
{
	reset();
	handed_script[0] = WPE_RESIZE;
	handed_count = 1;
	wpe_paint_loop_enter(&run_loop);
	chk("loop_key answers WPE_RESIZE", wpe_paint_loop_key(&run_loop, WPE_LOOP_READ_HANDED), WPE_RESIZE);
	wpe_paint_loop_leave(&run_loop);
}

/* @scenario SC-box-10 */
static void test_a_display_with_no_handed_read_does_not_spin(void)
{
	WpePaintDesk none = desk;

	reset();
	none.handed_key = NULL;
	wpe_paint_desk_set(&none);
	wpe_paint_loop_enter(&wait_loop);
	chk("no handed read: 0 at once", wpe_paint_loop_user_key(&wait_loop, WPE_LOOP_READ_HANDED), 0);
	chk("nothing was read", handed_reads, 0);
	wpe_paint_loop_leave(&wait_loop);
	wpe_paint_desk_set(&desk);
}

/* @scenario SC-box-10 */
static void test_a_loop_that_leaves_twice_is_traced(void)
{
	reset();
	wpe_paint_loop_enter(&wait_loop);
	wpe_paint_loop_leave(&wait_loop);
	chk("balanced so far", trace_has("modal leave unbalanced"), 0);
	wpe_paint_loop_leave(&wait_loop);
	chk("the second leave is traced", trace_has("modal leave unbalanced"), 1);
}

/* @scenario SC-box-10 */
static void test_reading_around_the_owner_is_traced(void)
{
	reset();
	wpe_paint_loop_enter(&run_loop);
	chk("control: nothing said yet", trace_has("read around its reader"), 0);
	wpe_paint_loop_user_key(&run_loop, WPE_LOOP_READ_TAKE);
	chk("through the owner: nothing said", trace_has("read around its reader"), 0);
	wpe_paint_take_key(WPE_PAINT_ANY_KEY);
	chk("the plain take is traced", trace_has("loop the test's run read around its reader"), 1);
	remove(TRACE_FILE);
	wpe_paint_modal_getch();
	chk("a box's read is traced", trace_has("loop the test's run read around its reader"), 1);
	wpe_paint_loop_leave(&run_loop);
}

/* @scenario SC-box-10 */
static void test_a_box_inside_a_loop_is_not_flagged(void)
{
	reset();
	wpe_paint_loop_enter(&run_loop);
	wpe_paint_modal_enter("an error box");
	wpe_paint_modal_getch();
	chk("a box opened inside a loop reads as a box", trace_has("read around its reader"), 0);
	wpe_paint_modal_leave();
	wpe_paint_loop_leave(&run_loop);
}

/* ---- inside a callback ---- */

static int callback_pipe[2];
static int callback_answer = -1;

static void callback_takes_the_size(int fd, void *data)
{
	char byte;

	(void)data;
	if (read(fd, &byte, 1) != 1)
		return;
	callback_answer = wpe_paint_loop_resized(&run_loop);
}

/* @scenario SC-box-10 */
static void test_a_size_is_not_taken_inside_a_callback(void)
{
	char byte = 'x';

	reset();
	wpe_paint_loop_enter(&run_loop);
	size_noted = 1;
	if (pipe(callback_pipe) != 0)
		return;
	if (write(callback_pipe[1], &byte, 1) != 1)
		return;
	wpe_fd_add(callback_pipe[0], POLLIN, callback_takes_the_size, NULL);
	wpe_fd_poll(NO_WAIT_MS);
	wpe_fd_del(callback_pipe[0]);
	close(callback_pipe[0]);
	close(callback_pipe[1]);
	chk("inside a callback: nothing taken", callback_answer, 0);
	chk("the display was not asked", taken_times, 0);
	chk("outside it the size is taken", wpe_paint_loop_resized(&run_loop), 1);
	wpe_paint_loop_leave(&run_loop);
}

static void callback_that_runs_a_loop(int fd, void *data)
{
	char byte;

	(void)data;
	if (read(fd, &byte, 1) != 1)
		return;
	wpe_paint_loop_enter(&run_loop);
	size_noted = 1;
	callback_answer = wpe_paint_loop_resized(&run_loop);
	wpe_paint_loop_leave(&run_loop);
}

/* @scenario SC-box-10 */
static void test_a_loop_started_by_a_callback_takes_the_size(void)
{
	char byte = 'x';

	reset();
	callback_answer = -1;
	if (pipe(callback_pipe) != 0)
		return;
	if (write(callback_pipe[1], &byte, 1) != 1)
		return;
	wpe_fd_add(callback_pipe[0], POLLIN, callback_that_runs_a_loop, NULL);
	wpe_fd_poll(NO_WAIT_MS);
	wpe_fd_del(callback_pipe[0]);
	close(callback_pipe[0]);
	close(callback_pipe[1]);
	chk("a run that follows a build's end takes the size", callback_answer, 1);
}

int main(void)
{
	setenv("XWPE_UI_TRACE", TRACE_FILE, 1);
	wpe_paint_desk_set(&desk);
	test_a_noted_size_is_laid_out_and_told_to_a_take_loop();
	test_a_handed_wait_reads_again_after_a_resize();
	test_a_handed_resize_tells_a_loop_with_a_hook_once();
	test_a_loop_key_gives_the_resize_to_a_loop_that_keeps_geometry();
	test_a_display_with_no_handed_read_does_not_spin();
	test_a_loop_that_leaves_twice_is_traced();
	test_reading_around_the_owner_is_traced();
	test_a_box_inside_a_loop_is_not_flagged();
	test_a_size_is_not_taken_inside_a_callback();
	test_a_loop_started_by_a_callback_takes_the_size();
	remove(TRACE_FILE);
	if (fails) {
		printf("test_paint_loop: %d failure(s)\n", fails);
		return 1;
	}
	printf("test_paint_loop: all passed\n");
	return 0;
}
