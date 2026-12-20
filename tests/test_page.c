/* test_page.c -- unit for the view of a page step (we_page.h).
 *
 * What the user sees: PgUp and PgDn move the text by the window's rows less
 * one, so the line at the edge stays on screen and no line is passed over
 * between two pages, wherever the cursor stood.  The editor used to move only
 * the cursor and re-centre the view on it once it left the screen: from the
 * view's first row PgUp moved the text by more than a window, and the lines in
 * between (in the assistant pane, the first words of a refusal) were never
 * shown.
 */
#include <stdio.h>
#include <stdlib.h>

#include "linebuf.h"
#include "../we_page.h"

#define ROWS   18      /* the rows of text of the window */
#define LINES  200     /* the lines of the text */
#define KEPT   1       /* rows of the old view a step leaves on screen, as Borland's */

static int failures;

static void expect(const char *what, int got, int want)
{
 if (got != want)
 {
  printf("FAIL %s: got %d, want %d\n", what, got, want);
  failures++;
 }
}

/** The steps a user meets: each edge, each end, a view past the end. */
static void check_steps(void)
{
 int page = wpe_page_rows(ROWS);

 expect("page rows", page, ROWS - KEPT);
 expect("page rows of a one-row window", wpe_page_rows(1), WPE_PAGE_MIN_ROWS);
 expect("PgUp from the view's first row keeps that row at the bottom",
        wpe_page_view_top(100, 100, -page, ROWS, LINES), 100 - page);
 expect("PgDn from the view's last row keeps that row at the top",
        wpe_page_view_top(0, ROWS - 1, page, ROWS, LINES), page);
 expect("PgDn from the first line moves the view a page",
        wpe_page_view_top(0, 0, page, ROWS, LINES), page);
 expect("PgUp near the start stops at the first line",
        wpe_page_view_top(5, 5, -page, ROWS, LINES), 0);
 expect("PgDn near the end stops at the page of the last line",
        wpe_page_view_top(LINES - ROWS - 2, LINES - ROWS - 2, page, ROWS, LINES), LINES - ROWS);
 expect("PgDn from a view past the end does not go back up",
        wpe_page_view_top(LINES - 10, LINES - 5, page, ROWS, LINES), LINES - 10);
 expect("PgUp from a view past the end moves a page",
        wpe_page_view_top(LINES - 10, LINES - 10, -page, ROWS, LINES), LINES - 10 - page);
 expect("a cursor off the screen leaves the view to its follow",
        wpe_page_view_top(50, 10, -page, ROWS, LINES), 50);
 expect("a text shorter than the window does not move on PgDn",
        wpe_page_view_top(0, 3, page, ROWS, 5), 0);
}

/**
 * From every view and every cursor row on it, the step keeps a row of the
 * old view on screen, never moves more than a page, and leaves the cursor
 * (moved by the step, held inside the text) on the screen.
 */
static void check_no_line_passed_over(void)
{
 char what[128];
 int page = wpe_page_rows(ROWS), top, row, sign;

 for (top = 0; top < LINES; top++)
  for (row = 0; row < ROWS && top + row < LINES; row++)
   for (sign = -1; sign <= 1; sign += 2)
   {
    int cursor = top + row, delta = sign * page;
    int after = wpe_page_view_top(top, cursor, delta, ROWS, LINES);
    int moved_to = cursor + delta;
    int shift = after - top;

    if (moved_to < 0) moved_to = 0;
    if (moved_to > LINES - 1) moved_to = LINES - 1;
    if (shift < 0) shift = -shift;
    sprintf(what, "top=%d cursor=%d delta=%d: no row of the old view kept", top, cursor, delta);
    if (shift > ROWS - KEPT) expect(what, shift, ROWS - KEPT);
    sprintf(what, "top=%d cursor=%d delta=%d: cursor on screen", top, cursor, delta);
    expect(what, wpe_page_cursor_on_screen(after, moved_to, ROWS), 1);
   }
}

int main(void)
{
 check_steps();
 check_no_line_passed_over();
 if (failures)
 {
  printf("%d failure(s)\n", failures);
  return 1;
 }
 printf("test_page: ok\n");
 return 0;
}
