/* test_chrome_hit.c -- unit test for which window the scrollbar thumb's hit
 * test reads (we_chrome.c).
 *
 * Links we_chrome.c only; the editor's windows are two records here and the
 * window readers and the paint owner are the stubs below.  What the user would
 * see go wrong if it broke: after a window was raised (the stack no longer in
 * the order the windows were opened) a press on the visible thumb of a window
 * below another does not start the drag, because the hit test walked the
 * windows in the order of their numbers, met the window on top first, and its
 * "the press is above my bar" answer ended the walk.  The paint walks the
 * windows from the bottom (f[1]) to the top (f[mxedt]); the hit test is asked
 * about the one window the press landed on, so no other window's thumb or
 * track answers for it.
 *
 * The cases:
 *   in_order     windows opened and not raised: the press on the lower
 *                window's thumb is a hit
 *   raised       the same windows with the stack's numbers reversed (the
 *                lower window was raised and put back): still a hit
 *   off_thumb    a cell of the track below the thumb is no hit, in either order
 */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>

#include "../edit.h"
#include "../we_buffer.h"
#include "../we_render.h"
#include "../we_chrome.h"
#include "../we_layout.h"

WpeRenderBackend WpeRender;
ECNT *WpeEditor = NULL;

#define CELL_W 8
#define CELL_H 16
#define TEXT_KIND 'p'
#define LONG_TEXT_LINES 200
#define EDGE_COL 100

static FENSTER lower, upper;
static BUFFER text_of_lower, text_of_upper;
static SCHIRM view_of_lower, view_of_upper;

BUFFER *e_window_text(const FENSTER *f) { return f == &lower ? &text_of_lower : &text_of_upper; }
SCHIRM *e_window_screen(const FENSTER *f) { return f == &lower ? &view_of_lower : &view_of_upper; }
int wpe_paint_chrome_suppressed(void) { return 0; }
int wpe_paint_modal_depth(void) { return 0; }
int wpe_box_next_shown(int *slot, WpeBoxRect *at) { (void)slot; (void)at; return 0; }

static int failures;

static void check(int ok, const char *what)
{
	if (ok)
		return;
	failures++;
	fprintf(stderr, "FAIL %s\n", what);
}

/* A press on window @f at @row of the shared right edge: is it on f's thumb? */
static int press_v(const FENSTER *f, int row)
{
	return wpe_chrome_hit_vthumb_of((FENSTER *)f, EDGE_COL, row);
}

/* A desk of two text windows at the same right edge: the lower one starts at
 * row 1, the upper one at row 8 and covers its lower part. */
static void desk_with_numbers(ECNT *desk, int first, int second)
{
	memset(desk, 0, sizeof *desk);
	memset(&view_of_lower, 0, sizeof view_of_lower);
	memset(&view_of_upper, 0, sizeof view_of_upper);
	lower.dtmd = TEXT_KIND;
	lower.a.x = 10; lower.a.y = 1; lower.e.x = EDGE_COL; lower.e.y = 20;
	upper.dtmd = TEXT_KIND;
	upper.a.x = 20; upper.a.y = 8; upper.e.x = EDGE_COL; upper.e.y = 30;
	text_of_lower.mxlines = LONG_TEXT_LINES;
	text_of_upper.mxlines = LONG_TEXT_LINES;
	desk->mxedt = 2;
	desk->f[1] = &lower;           /* z-level 1 is the bottom */
	desk->f[2] = &upper;
	desk->edt[1] = first;          /* the numbers, in the order the stack keeps them */
	desk->edt[2] = second;
	WpeEditor = desk;
}

/* The row of the lower window's thumb: the first row of its track, which the
 * upper window (rows 8 on) does not cover. */
#define LOWER_THUMB_ROW 3
/* A row of the lower window's track far below its thumb (the thumb is short). */
#define LOWER_TRACK_ROW 15

static void in_order(void)
{
	ECNT desk;

	desk_with_numbers(&desk, 1, 2);
	check(press_v(&lower, LOWER_THUMB_ROW) == 1,
	      "in_order: the press on the lower window's thumb is a hit");
}

static void raised(void)
{
	ECNT desk;

	desk_with_numbers(&desk, 2, 1);
	check(press_v(&lower, LOWER_THUMB_ROW) == 1,
	      "raised: the press on the lower window's thumb is a hit");
}

static void off_thumb(void)
{
	ECNT desk;

	desk_with_numbers(&desk, 1, 2);
	check(press_v(&lower, LOWER_TRACK_ROW) == 0,
	      "off_thumb: in order, below the thumb is no hit");
	desk_with_numbers(&desk, 2, 1);
	check(press_v(&lower, LOWER_TRACK_ROW) == 0,
	      "off_thumb: raised, below the thumb is no hit");
}

/* Case A: two windows share the right edge; the upper one (the top of the
 * stack) reaches below the end of the lower one's track.  The lower window
 * spans rows 1-6 (track rows 3-4), the upper one rows 8-30; the upper
 * window's thumb sits on row 10, which is past the lower window's track. */
#define SHORT_LOWER_END 6
#define UPPER_THUMB_ROW 10

static void below_a_shorter_window(void)
{
	ECNT desk;

	desk_with_numbers(&desk, 1, 2);
	lower.e.y = SHORT_LOWER_END;
	check(press_v(&upper, UPPER_THUMB_ROW) == 1,
	      "below_a_shorter_window: a press on the upper window's thumb is a hit");
	check(press_v(&upper, UPPER_THUMB_ROW + 5) == 0,
	      "below_a_shorter_window: a press on the upper window's track is no hit");
}

/* Case B: the upper window covers the lower window's thumb.  The lower
 * thumb is scrolled to row 14 (pixels 209-231); the upper window, at the
 * top of its text, has its thumb on rows 10-11, so row 14 is its track. */
#define LOWER_SCROLLED_TO 126
#define COVERED_THUMB_ROW 14

static void over_a_covered_thumb(void)
{
	ECNT desk;

	desk_with_numbers(&desk, 1, 2);
	view_of_lower.c.y = LOWER_SCROLLED_TO;
	check(press_v(&upper, COVERED_THUMB_ROW) == 0,
	      "over_a_covered_thumb: a press on the upper window's track is no hit "
	      "though the lower window's thumb lies under it");
	check(press_v(&lower, COVERED_THUMB_ROW) == 1,
	      "over_a_covered_thumb: the lower window's own thumb is still its thumb");
}

int main(void)
{
	WpeRender.font_width = CELL_W;
	WpeRender.font_height = CELL_H;
	in_order();
	raised();
	off_thumb();
	below_a_shorter_window();
	over_a_covered_thumb();
	if (failures)
	{
		fprintf(stderr, "test_chrome_hit: %d failed\n", failures);
		return 1;
	}
	printf("test_chrome_hit: ok\n");
	return 0;
}
