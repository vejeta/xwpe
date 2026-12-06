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
#include <string.h>

#include "../edit.h"
#include "../we_fdloop.h"

struct mouse e_mouse;
ECNT *WpeEditor = NULL;
int (*fk_mouse)(int g[]);
int (*fk_u_grab_pointer)(int on);
EHoldWake (*fk_u_hold_wait)(int bound_ms);

static char log_text[256];
static unsigned long top = 1;
static int buttons = 1;
static int waits = 0;

static void say(const char *what)
{
	strncat(log_text, what, sizeof log_text - strlen(log_text) - 2);
	strncat(log_text, " ", sizeof log_text - strlen(log_text) - 1);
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

/* The first wait puts another window on top; the second is the release. */
static EHoldWake stub_wait(int bound_ms)
{
	(void)bound_ms;
	waits++;
	if (waits == 1)
		top++;
	else
		buttons = 0;
	say("wait");
	return E_HOLD_WAKE_NOTHING;
}

unsigned long e_window_top_count(void) { return top; }
int64_t wpe_clock_ms(void) { return 0; }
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
	if (rc == 0)
		printf("test_hold: OK\n");
	return rc;
}
