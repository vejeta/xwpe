/* test_hold.c -- unit test for the order of a held button's end (we_hold.c).
 *
 * Links we_hold.c only; the display, the paint owner and the fd loop are
 * played by the stubs below, which write a log of what the owner asked of
 * them.  What the user would see go wrong if the order broke: a button
 * pressed in the window and let go outside it (another window on top, a new
 * size) reaching another handler as a click, because the pointer grab was let
 * go before the release was read.  A grab is the only thing that delivers a
 * release outside the window, which no headless display can show (the window
 * manager keeps the editor at the screen's size), so the order is held here.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

#include "../edit.h"
#include "../we_fdloop.h"

struct mouse e_mouse;
#include "../we_render.h"
WpeRenderBackend WpeRender;
ECNT *WpeEditor = NULL;
int (*fk_mouse)(int g[]);
int (*fk_u_grab_pointer)(int on);
EHoldWake (*fk_u_hold_wait)(int bound_ms);

static char log_text[1024];
static unsigned long top = 1;
static int buttons = 1;
static int waits = 0;

/* What the stubs saw, a blank after each word.  Every hold of the file adds
 * to it, so a word with no room left ends the test here with its own words
 * instead of running past the array. */
static void say(const char *what)
{
	size_t len = strlen(log_text);
	size_t room = sizeof log_text - len;

	if (strlen(what) + 2 > room)
	{
		printf("FAIL: the log of the stubs is full at \"%s\"\n", what);
		exit(1);
	}
	snprintf(log_text + len, room, "%s ", what);
}

static int stub_mouse(int g[])
{
	g[1] = buttons;
	g[2] = 0;
	g[3] = 0;
	say(buttons ? "level-down" : "level-up");
	return g[1];
}

static int stub_grab(int on)
{
	say(on ? "grab" : "ungrab");
	return 0;
}

static int lay_out_at_first_wait = 0;

/* The first wait puts another window on top, or lays the desk out when a
 * scenario asks; the next one is the release. */
static EHoldWake stub_wait(int bound_ms)
{
	(void)bound_ms;
	waits++;
	say("wait");
	if (waits == 1 && lay_out_at_first_wait)
		return E_HOLD_WAKE_LAID_OUT;
	if (waits == 1)
		top++;
	else
		buttons = 0;
	return E_HOLD_WAKE_NOTHING;
}

unsigned long e_window_top_count(void) { return top; }
int64_t wpe_clock_ms(void) { return 0; }
void wpe_ui_trace(const char *fmt, ...) { (void)fmt; }   /* the hold's trace line is a row's, not this test's */
void e_fd_hold_wait(int watched, int bound_ms) { (void)watched; (void)bound_ms; }
int e_repaint_desk(FENSTER *f) { (void)f; return 0; }
void wpe_paint_loop_enter(const WpeLoop *loop) { (void)loop; say("enter"); }
void wpe_paint_loop_leave(const WpeLoop *loop) { (void)loop; say("leave"); }
int wpe_paint_loop_resized(const WpeLoop *loop) { (void)loop; return 0; }
WpePaintVerdict wpe_paint_request(WpePaintReplay fn, void *data, const char *what)
{
	(void)fn; (void)data; (void)what;
	say("repaint-asked");
	return WPE_PAINT_DEFERRED;
}

/* A new size of the desk, reported by the wait of a repeating hold (an
 * arrow button held down), ends the hold with its own reason and the click
 * is not the user's.  No display can resize under the headless X server, so
 * the wake is played here.  Return: 0 when it holds, 1 when it does not. */
static int check_laid_out_ends_a_repeating_hold(void)
{
	EHold h;
	int rc = 0;

	log_text[0] = '\0';
	waits = 0;
	buttons = 1;
	lay_out_at_first_wait = 1;
	e_hold_begin(&h, "a test");
	while (e_hold_next(&h, E_HOLD_REPEAT))
		;
	if (h.why != E_HOLD_END_LAID_OUT)
	{
		printf("FAIL: a new size under a repeating hold ended it with reason %d\n", (int)h.why);
		rc = 1;
	}
	if (e_hold_ended_by_release(&h))
	{
		printf("FAIL: a new size under a repeating hold says the user let go\n");
		rc = 1;
	}
	e_hold_end(&h);
	lay_out_at_first_wait = 0;
	return rc;
}

/* A pointer that moves: each level read answers the next entry (a mask and
 * the cell, in the eighths the display reports), each wait says the pointer
 * spoke.  Used by the rows about the cell a hold ends on. */
#define SCRIPT_MAX 8
#define CELL_EIGHTHS 8
static struct { int mask; int cell_x; } script[SCRIPT_MAX];
static int script_len;
static int script_at;

static int scripted_mouse(int g[])
{
	int at = script_at < script_len ? script_at : script_len - 1;

	script_at++;
	g[1] = script[at].mask;
	g[2] = script[at].cell_x * CELL_EIGHTHS;
	g[3] = 0;
	return g[1];
}

static EHoldWake scripted_wait(int bound_ms)
{
	(void)bound_ms;
	return E_HOLD_WAKE_POINTER;
}

static void script_set(const int *masks, const int *cells, int n)
{
	int i;

	for (i = 0; i < n; i++)
	{
		script[i].mask = masks[i];
		script[i].cell_x = cells[i];
	}
	script_len = n;
	script_at = 0;
}

/* Run one hold over the script and say the cells the caller stepped on, a
 * space after each, and how the hold ended. */
static void script_run(EHoldPace pace, char *steps, size_t size, int *by_release)
{
	EHold h;

	steps[0] = '\0';
	e_hold_begin(&h, "a test");
	while (e_hold_next(&h, pace))
		snprintf(steps + strlen(steps), size - strlen(steps), "%d ", e_mouse.x);
	*by_release = e_hold_ended_by_release(&h);
	e_hold_end(&h);
}

/* A drag let go on a cell the last motion had not reached: the caller gets
 * a step on that cell before the hold ends by the release, whichever pace
 * follows the pointer.  Return: 0 when it holds, 1 when it does not. */
static int the_release_cell_is_stepped_on(void)
{
	static const EHoldPace paces[] = { E_HOLD_ON_EVENT, E_HOLD_EVENT_OR_TICK };
	static const int masks[] = { 1, 1, 0 };
	static const int cells[] = { 5, 6, 7 };
	int rc = 0;
	size_t i;

	for (i = 0; i < sizeof paces / sizeof paces[0]; i++)
	{
		char steps[64];
		int by_release;

		script_set(masks, cells, 3);
		script_run(paces[i], steps, sizeof steps, &by_release);
		if (strcmp(steps, "5 6 7 ") != 0 || !by_release)
		{
			printf("FAIL: pace %d stepped on \"%s\" (by release %d), not 5 6 7 by release\n",
			       (int)paces[i], steps, by_release);
			rc = 1;
		}
	}
	return rc;
}

/* A repeating hold counts time, not place: letting go on another cell gives
 * no step of its own. */
static int a_repeat_gets_no_step_at_release(void)
{
	static const int masks[] = { 1, 1, 0 };
	static const int cells[] = { 5, 6, 7 };
	char steps[64];
	int by_release;

	script_set(masks, cells, 3);
	script_run(E_HOLD_REPEAT, steps, sizeof steps, &by_release);
	if (strcmp(steps, "5 ") != 0 || !by_release)
	{
		printf("FAIL: a repeat stepped on \"%s\" (by release %d), not 5 by release\n", steps, by_release);
		return 1;
	}
	return 0;
}

/* A click whose press and release reached the editor in one read, so the
 * first level read finds the button up before the hold took a step.  The
 * click is over before the repeat delay began, so the caller gets the one
 * step the press asks for and the call after it ends the hold by the release.
 * A hold that ends with no step counts no step for a cursor the click moved
 * by one, and the editor's own word about the hold (its trace) then says the
 * click did nothing.  A plain click carries no modifier (e_mouse.k is 0 on
 * every display) and a button down at the press (e_mouse.b).
 * Return: 0 when it holds, 1 when it does not. */
static int a_click_read_with_its_release_steps_once(void)
{
	static const int masks[] = { 0 };
	static const int cells[] = { 5 };
	char steps[64];
	int by_release;

	e_mouse.x = 5;
	e_mouse.y = 0;
	e_mouse.k = 0;
	e_mouse.b = 1;
	script_set(masks, cells, 1);
	script_run(E_HOLD_REPEAT, steps, sizeof steps, &by_release);
	if (strcmp(steps, "5 ") != 0 || !by_release)
	{
		printf("FAIL: a click read with its release stepped on \"%s\" (by release %d), not 5 by release\n",
		       steps, by_release);
		return 1;
	}
	return 0;
}

/* One case of a press whose release was already read when the hold began:
 * the pace, the cell the release is on, and the cells the caller must step
 * on before the hold ends by the release. */
struct first_read_case
{
	EHoldPace pace;
	int release_x;
	const char *want;
};

/* A press, its motion and its release read together: the hold's first level
 * read already finds the button up.  A hold that follows the pointer steps on
 * the press's cell and then on the release's, once each; a release on the
 * press's cell steps on nothing more.  A repeating hold counts time, not
 * place: it steps on the press's cell alone, its click's own step.
 * Return: 0 when it holds, 1 when it does not. */
static int a_release_in_the_first_read_steps_on_press_then_release(void)
{
	static const struct first_read_case cases[] = {
		{ E_HOLD_ON_EVENT, 7, "5 7 " },
		{ E_HOLD_EVENT_OR_TICK, 7, "5 7 " },
		{ E_HOLD_ON_EVENT, 5, "" },
		{ E_HOLD_REPEAT, 7, "5 " },
	};
	static const int masks[] = { 0 };
	int rc = 0;
	size_t i;

	for (i = 0; i < sizeof cases / sizeof cases[0]; i++)
	{
		char steps[64];
		int by_release;

		e_mouse.x = 5;
		e_mouse.y = 0;
		e_mouse.k = 0;            /* a plain drag: no modifier held */
		e_mouse.b = 1;            /* the left button was down at the press */
		script_set(masks, &cases[i].release_x, 1);
		script_run(cases[i].pace, steps, sizeof steps, &by_release);
		if (strcmp(steps, cases[i].want) != 0 || !by_release)
		{
			printf("FAIL: pace %d, release on %d: stepped on \"%s\" (by release %d), not \"%s\" by release\n",
			       (int)cases[i].pace, cases[i].release_x, steps, by_release, cases[i].want);
			rc = 1;
		}
	}
	return rc;
}

/* Modifiers are not a press: Ctrl and Shift held with no button down at the
 * press make the first read "no press", whatever the release is on.
 * Return: 0 when it holds, 1 when it does not. */
static int modifiers_alone_are_no_press(void)
{
	static const int masks[] = { 0 };
	static const int cells[] = { 7 };
	char steps[64];
	int by_release;

	e_mouse.x = 5;
	e_mouse.y = 0;
	e_mouse.k = E_MOUSE_MOD_SHIFT | E_MOUSE_MOD_CTRL;
	e_mouse.b = 0;
	script_set(masks, cells, 1);
	script_run(E_HOLD_ON_EVENT, steps, sizeof steps, &by_release);
	if (steps[0] != '\0')
	{
		printf("FAIL: modifiers with no button stepped on \"%s\"\n", steps);
		return 1;
	}
	return 0;
}

int main(void)
{
	EHold h;
	int rc = 0;

	fk_mouse = stub_mouse;
	fk_u_grab_pointer = stub_grab;
	fk_u_hold_wait = stub_wait;

	e_hold_begin(&h, "a test");
	while (e_hold_next(&h, E_HOLD_ON_EVENT))
		;
	if (e_hold_ended_by_release(&h))
	{
		printf("FAIL: a hold cut short by another window says the user let go\n");
		rc = 1;
	}
	e_hold_end(&h);

	/* The grab goes after the last level read that saw the button up. */
	{
		const char *up = strstr(log_text, "level-up");
		const char *ungrab = strstr(log_text, "ungrab");
		if (!up || !ungrab || ungrab < up)
		{
			printf("FAIL: the grab was let go before the release was read: %s\n", log_text);
			rc = 1;
		}
	}
	if (!strstr(log_text, "repaint-asked"))
	{
		printf("FAIL: a hold cut short did not ask for the desk: %s\n", log_text);
		rc = 1;
	}
	rc |= check_laid_out_ends_a_repeating_hold();
	fk_mouse = scripted_mouse;
	fk_u_hold_wait = scripted_wait;
	rc |= the_release_cell_is_stepped_on();
	rc |= a_repeat_gets_no_step_at_release();
	rc |= a_click_read_with_its_release_steps_once();
	rc |= a_release_in_the_first_read_steps_on_press_then_release();
	rc |= modifiers_alone_are_no_press();
	if (rc == 0)
		printf("test_hold: OK\n");
	return rc;
}
