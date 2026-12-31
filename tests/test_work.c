/* test_work.c -- the owner of a work that holds the key loop (we_cancel.c),
   with the keys, the clock and the end request scripted.

   What it proves, by counting and never by timing: the keys are looked at
   once per WORK_LOOK_MS however many times the work asks; an Esc that was
   typed before the work, or is found before one look has found none, never
   stops it; a level that is WHOLE or finished answers 0 even inside a stopped
   work; the last ask is final; the editor's end closes every work. */
#include <stdio.h>
#include <string.h>

#include "linebuf.h"
#include "../edit.h"
#include "../we_cancel.h"
#include "../we_rowkey.h"

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

/* ---- what the owner calls ---- */

static long now_ms = 100000;
static int ahead_esc;          /* what the take at begin finds */
static int look_script[16];    /* per look: 1 when an Esc is among the keys */
static int look_at, looks, last_esc_stops, hand_backs, end_asked, trace_lines, look_dropped;

int64_t wpe_clock_ms(void) { return now_ms; }
int wpe_end_requested(void) { return end_asked; }
int wpe_paint_keys_take_ahead(void) { return ahead_esc; }
int wpe_paint_keys_look(int esc_stops, int *dropped)
{
	*dropped += look_dropped;
	looks++;
	last_esc_stops = esc_stops;
	return look_at < 16 ? look_script[look_at++] : 0;
}
int wpe_paint_keys_look_whole(int esc_stops, int *dropped) { return wpe_paint_keys_look(esc_stops, dropped); }
static int last_drop_all;
int wpe_paint_keys_hand_back(int drop_all) { hand_backs++; last_drop_all = drop_all; return 0; }
int wpe_paint_test_hold_named(const char *what) { (void)what; return 0; }
void wpe_paint_test_hold_again(const char *what) { (void)what; }
void wpe_ui_trace(const char *fmt, ...) { (void)fmt; trace_lines++; }
struct CNT *WpeEditor;
static char row_text[160];
static int row_paints, hints_back;
/* The one line kept on the bottom row until the next key, as the editor keeps it. */
static char held_line[160];
void e_status_say_when_free(const char *text)
{
	row_paints++;
	snprintf(row_text, sizeof row_text, "%s", text);
	snprintf(held_line, sizeof held_line, "%s", text);
}
int e_emergency_save_running(void) { return 0; }
void e_status_say_until_key(struct FNST *f, const char *text)
{
	(void)f;
	e_status_say_when_free(text);
}
int e_status_holds(void) { return held_line[0] != '\0'; }
static int row_key;                               /* the key given with the last line, for a click on it */
void e_row_keys(const char *line, const WpeRowKey *keys, int n)
{
	row_key = n == 1 && strstr(line, keys[0].words) != NULL ? keys[0].key : 0;
}
static int status_room = 78;                      /* the cells of the bottom row */
int e_status_room(void) { return status_room; }
int e_status_drop_held(void) { held_line[0] = '\0'; return 1; }
int e_status_held_is(const char *text) { return held_line[0] != '\0' && strcmp(held_line, text) == 0; }
int e_status_drop_held_line(const char *text)
{
	if (!e_status_held_is(text))
		return 0;
	held_line[0] = '\0';
	return 1;
}
/* The screen's owner runs what it is given at once: the hints are drawn. */
WpePaintVerdict wpe_paint_show(WpePaintReplay fn, void *data, const char *what)
{
	(void)what;
	fn(data);
	return WPE_PAINT_NOW;
}
int e_pr_uul(FARBE *fb) { (void)fb; hints_back++; return 0; }
int (*e_u_refresh)(void);
int wpe_paint_flush(void) { return 0; }

/* The claims of the table are not under test: nothing is running. */
int e_build_busy(void) { return 0; }
int e_build_ending(void) { return 0; }
int e_messages_window_on_top(const FENSTER *top) { (void)top; return 0; }
int e_build_result_held(void) { return 0; }
void e_build_cancel(void) { }
int e_d_start_busy(void) { return 0; }
int e_d_start_ending(void) { return 0; }
int e_d_start_result_held(void) { return 0; }
int e_d_start_cancel(void) { return 0; }
int e_d_build_starts_session(void) { return 0; }
int e_scala_setup_busy_any(void) { return 0; }
void e_scala_setup_cancel(void) { }
int e_d_bsp_busy(void) { return 0; }
void e_d_bsp_cancel(void) { }
int e_lsp_answer_busy(void) { return 0; }
void e_lsp_answer_cancel(void) { }
int e_d_compile_busy(void) { return 0; }
void e_d_compile_cancel(void) { }
int e_d_answer_busy(void) { return 0; }
void e_d_answer_cancel(void) { }
void wpe_ai_cancel(void) { }
void wpe_ai_host_interrupt(void) { }
int wpe_ai_cancellable(void) { return 0; }
int wpe_ai_task_in_front(const struct FNST *top) { (void)top; return 0; }
int wpe_ai_host_turn_active(void) { return 0; }
int wpe_ai_host_interrupt_pending(void) { return 0; }
int wpe_ai_chat_pane_in_front(const struct FNST *top) { (void)top; return 0; }
int wpe_ai_chat_pane_open(void) { return 0; }
void wpe_ai_chat_pane_close(struct FNST *top) { (void)top; }

#define LOOK_MS 20     /* the owner's interval: asks closer than this never look */

static void reset(void)
{
	memset(look_script, 0, sizeof look_script);
	look_at = looks = hand_backs = trace_lines = 0;
	ahead_esc = end_asked = 0;
	last_esc_stops = -1;
}

/* ask @n times with the clock standing still, then move it @ms */
static int ask_many(int n)
{
	int i, r = 0;

	for (i = 0; i < n; i++)
		r = e_work_stop();
	return r;
}

static void test_the_keys_are_looked_at_once_per_interval(void)
{
	WpeWork w;

	reset();
	e_work_begin(&w, "Undo", 0);
	ask_many(1000);
	chk("a thousand asks with no time between: one look", looks, 1);
	now_ms += LOOK_MS - 1;
	ask_many(1000);
	chk("just under the interval: still one", looks, 1);
	now_ms += 1;
	ask_many(1000);
	chk("at the interval: the second", looks, 2);
	e_work_end(&w);
	chk("nothing is looked at with no work open", (e_work_stop(), looks), 2);
}

static void test_an_esc_ahead_of_the_work_never_stops_it(void)
{
	WpeWork w;

	reset();
	ahead_esc = 1;
	look_script[0] = 1;      /* an Esc again at the first look: still ahead */
	look_script[1] = 0;      /* a look that finds none arms the work */
	look_script[2] = 1;      /* the Esc now is the user's */
	e_work_begin(&w, "Undo", 0);
	chk("first look, unarmed: no stop", e_work_stop(), 0);
	chk("the look did not let the Esc stop", last_esc_stops, 0);
	now_ms += LOOK_MS;
	chk("second look finds none", e_work_stop(), 0);
	now_ms += LOOK_MS;
	chk("the Esc after it stops the work", e_work_stop(), 1);
	chk("the look was armed", last_esc_stops, 1);
	chk("and the work stays stopped", e_work_stop(), 1);
	chk("the end says so", e_work_end(&w), 1);
	chk("and uses up the other Esc", hand_backs, 1);
}

static void test_a_work_nothing_precedes_stops_at_its_first_esc(void)
{
	WpeWork w;

	reset();
	look_script[0] = 1;
	e_work_begin(&w, "Undo", 0);
	chk("the first look stops it", e_work_stop(), 1);
	e_work_end(&w);
	chk("a stopped work ended once: the next work is not stopped", (e_work_begin(&w, "Undo", 0), e_work_stop()), 0);
	e_work_end(&w);
}

static void test_finish_is_the_last_ask(void)
{
	WpeWork w;

	reset();
	look_script[0] = 0;
	look_script[1] = 1;      /* an Esc typed just before the commit */
	e_work_begin(&w, "Undo", 0);
	chk("the work goes on", e_work_stop(), 0);
	chk("the Esc found by finish stops it", e_work_finish(), 1);
	chk("ended stopped", e_work_end(&w), 1);

	reset();
	look_script[1] = 1;
	e_work_begin(&w, "Undo", 0);
	chk("nothing in the way", e_work_finish(), 0);
	chk("after finish every ask is 0", (look_script[2] = 1, now_ms += LOOK_MS, e_work_stop()), 0);
	chk("and the end says it was made whole", e_work_end(&w), 0);
}

static void test_a_whole_level_inside_a_stopped_work_is_never_cut(void)
{
	WpeWork outer, save;

	reset();
	look_script[0] = 1;
	e_work_begin(&outer, "Change All", 0);
	chk("the outer work is stopped", e_work_stop(), 1);
	e_work_begin(&save, "Save", WPE_WORK_WHOLE);
	chk("a Save inside it is never cut", e_work_stop(), 0);
	chk("nor at its last ask", e_work_finish(), 0);
	chk("its end says whole", e_work_end(&save), 0);
	chk("back in the outer work the stop is still there", e_work_stop(), 1);
	chk("and ends as stopped", e_work_end(&outer), 1);

	reset();
	e_work_begin(&outer, "Change All", 0);
	e_work_begin(&save, "Rescue copy", 0);
	chk("a finished inner level", e_work_finish(), 0);
	chk("holds until its own end", e_work_stop(), 0);
	e_work_end(&save);
	look_script[look_at] = 1;
	now_ms += LOOK_MS;
	chk("the outer level can still be stopped", e_work_stop(), 1);
	e_work_end(&outer);
}

/* The outermost work owns the row, the looks and the stop; an inner one only
   asks, and the row goes with the outermost. */
static void test_a_work_inside_a_work_leaves_the_row_to_the_outer_one(void)
{
	static struct CNT editor;
	static FARBE colours;
	WpeWork outer, inner;
	int looks_before;

	reset();
	row_paints = hints_back = 0;
	row_text[0] = '\0';
	editor.fb = &colours;
	WpeEditor = &editor;
	e_work_begin(&outer, "Outer", 0);
	now_ms += 400;                                    /* past the quiet time */
	e_work_stop();
	chk("the outer work says itself", strncmp(row_text, "Outer, ", 7), 0);
	e_work_begin(&inner, "Inner", 0);
	now_ms += 1200;                                   /* the row is due again */
	looks_before = looks;
	e_work_stop();
	chk("the inner one's ask is the outer one's look", looks - looks_before, 1);
	chk("the row still names the outer work", strncmp(row_text, "Outer, ", 7), 0);
	chk("and the key", strstr(row_text, "Esc stops it") != NULL, 1);
	chk("which a click on it presses", row_key, WPE_ESC);
	e_work_end(&inner);
	chk("the inner end gives no hints back", hints_back, 0);
	e_work_end(&outer);
	chk("the outer end does, once", hints_back, 1);
	WpeEditor = NULL;
}

/* A folder copy drops every key typed meanwhile, stopped or not, and says its
   own row. */
static void test_a_work_that_drops_keys_and_says_its_own_row(void)
{
	static struct CNT editor;
	static FARBE colours;
	WpeWork w;

	reset();
	row_paints = 0;
	editor.fb = &colours;
	WpeEditor = &editor;
	e_work_begin(&w, "Copy", WPE_WORK_DROPS_KEYS | WPE_WORK_OWN_ROW);
	now_ms += 2000;
	e_work_stop();
	chk("the owner paints no row for a work with its own", row_paints, 0);
	e_work_row_shown();                               /* the command says its row */
	chk("not stopped", e_work_end(&w), 0);
	chk("the keys that came under the row are dropped", hand_backs * 10 + last_drop_all, 11);

	reset();
	e_work_begin(&w, "Copy", WPE_WORK_DROPS_KEYS | WPE_WORK_OWN_ROW);
	now_ms += 2000;                                   /* a long copy, but no row was shown */
	e_work_stop();
	e_work_end(&w);
	chk("no row shown: every key is kept, however long", hand_backs, 0);

	reset();
	look_script[0] = 1;                               /* stopped before any row: the Esc is used up, the rest dropped */
	e_work_begin(&w, "Copy", WPE_WORK_DROPS_KEYS | WPE_WORK_OWN_ROW);
	chk("stopped", e_work_stop(), 1);
	e_work_end(&w);
	chk("a short stopped work drops what came after the Esc: the list it leaves was not seen",
	    hand_backs * 10 + last_drop_all, 11);

	reset();
	e_work_begin(&w, "Copy", WPE_WORK_DROPS_KEYS | WPE_WORK_OWN_ROW);
	e_work_row_shown();
	e_work_pause();                                   /* a question inside the work */
	e_work_resume();
	e_work_end(&w);
	chk("what was typed with the answer is kept: no key dropped", hand_backs, 0);

	reset();
	snprintf(held_line, sizeof held_line, "%s", "Change All stopped: the text is unchanged.");
	e_work_begin(&w, "Undo", 0);
	chk("a line nobody has read yet is not taken by the next work", held_line[0] != '\0', 1);
	e_work_end(&w);
	held_line[0] = '\0';                              /* a key has been read since, in the editor */

	reset();
	e_work_begin(&w, "Undo", 0);
	e_work_end(&w);
	chk("another work hands nothing back when not stopped", hand_backs, 0);

	reset();
	ahead_esc = 2;                                    /* a Ctrl-C was typed before the copy began */
	e_work_begin(&w, "Copy", WPE_WORK_DROPS_KEYS);
	chk("a folder operation ends at once for it", e_work_stop(), 1);
	e_work_end(&w);
	reset();
	ahead_esc = 2;
	e_work_begin(&w, "Undo", 0);
	chk("any other work goes on", e_work_stop(), 0);
	e_work_end(&w);
	WpeEditor = NULL;
}

/* A line another part of the editor said stays: the work neither draws over it
   nor takes it away, and draws no hints over it. */
static void test_a_line_someone_else_said_is_left_alone(void)
{
	static struct CNT editor;
	static FARBE colours;
	WpeWork w;

	reset();
	row_paints = hints_back = 0;
	editor.fb = &colours;
	WpeEditor = &editor;
	e_work_begin(&w, "Undo", 0);
	now_ms += 400;
	e_work_stop();
	chk("the work said its row", row_paints, 1);
	e_status_say_when_free("Undo refused: no memory");      /* the owner of the text says why */
	now_ms += 1200;
	e_work_stop();
	chk("the work does not draw over it", row_paints, 2);
	chk("the line is still the other one's", strcmp(held_line, "Undo refused: no memory"), 0);
	e_work_end(&w);
	chk("the end leaves it", strcmp(held_line, "Undo refused: no memory"), 0);
	chk("and draws no hints over it", hints_back, 0);
	held_line[0] = '\0';
	WpeEditor = NULL;
}

/* The one sentence that tells the keys a work dropped. */
static void test_the_dropped_keys_are_told_in_one_sentence(void)
{
	char line[E_WORK_KEYS_LINE_MAX];
	WpeWork w;

	e_work_keys_dropped_line(line, sizeof line, 12);
	chk("many keys", strcmp(line, "12 keys not used."), 0);
	e_work_keys_dropped_line(line, sizeof line, 1);
	chk("one key", strcmp(line, "1 key not used."), 0);
	reset();
	e_work_begin(&w, "Copy", WPE_WORK_DROPS_KEYS);
	e_work_end(&w);
	chk("a work that dropped none says none", e_work_keys_dropped(), 0);
	e_work_stopped_line(line, sizeof line, "Undo stopped.");
	chk("and its command adds nothing", strcmp(line, "Undo stopped."), 0);

	reset();
	look_script[0] = 1;
	look_dropped = 3;                                 /* three keys were typed before the Esc */
	e_work_begin(&w, "Undo", 0);
	chk("stopped", e_work_stop(), 1);
	e_work_end(&w);
	look_dropped = 0;
	e_work_stopped_line(line, sizeof line, "Undo stopped.");
	chk("the stop first, whole, and the count after it when it fits", strcmp(line, "Undo stopped. 3 keys not used."), 0);
	status_room = 20;                                 /* a row too narrow for both */
	e_work_stopped_line(line, sizeof line, "Undo stopped: the text is unchanged.");
	chk("at 80 columns the count gives way: the sentence stays whole", strcmp(line, "Undo stopped: the text is unchanged."), 0);
	status_room = 78;
}

static void test_the_end_request_stops_a_work(void)
{
	WpeWork w;

	reset();
	e_work_begin(&w, "Undo", 0);
	end_asked = 1;
	chk("the editor must end: give up", e_work_stop(), 1);
	chk("ended stopped", e_work_end(&w), 1);

	reset();
	e_work_begin(&w, "Save", WPE_WORK_WHOLE);
	end_asked = 1;
	chk("a Save is not cut by it", e_work_stop(), 0);
	e_work_end(&w);
	end_asked = 0;
}

static void test_the_editors_end_closes_every_work(void)
{
	WpeWork a, b;

	reset();
	e_work_begin(&a, "Grep", 0);
	e_work_begin(&b, "Find", 0);
	chk("two works are open", e_work_open(), 1);
	e_work_close_all();
	chk("none is open once the end began", e_work_open(), 0);
	end_asked = 1;
	chk("nothing asks, not even for the end", e_work_stop(), 0);
	e_work_begin(&a, "Late", 0);
	chk("a work begun after the end is inert", e_work_open(), 0);
	chk("and ends quietly", e_work_end(&a), 0);
	end_asked = 0;
}

int main(void)
{
	test_the_keys_are_looked_at_once_per_interval();
	test_an_esc_ahead_of_the_work_never_stops_it();
	test_a_work_nothing_precedes_stops_at_its_first_esc();
	test_finish_is_the_last_ask();
	test_a_whole_level_inside_a_stopped_work_is_never_cut();
	test_a_work_inside_a_work_leaves_the_row_to_the_outer_one();
	test_a_work_that_drops_keys_and_says_its_own_row();
	test_a_line_someone_else_said_is_left_alone();
	test_the_dropped_keys_are_told_in_one_sentence();
	test_the_end_request_stops_a_work();
	test_the_editors_end_closes_every_work();
	if (fails) {
		printf("test_work: %d failure(s)\n", fails);
		return 1;
	}
	printf("test_work: all passed\n");
	return 0;
}
