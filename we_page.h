/* we_page.h - where the view of a text window goes on a page step.
 *
 * ONE source for PgUp and PgDn in a window: the step moves the view by the
 * window's rows less WPE_PAGE_KEEP_ROWS and the cursor by the same rows, so
 * the line at the edge the view leaves stays on screen and no line of the
 * text is passed over between two pages (the Borland editors and every peer
 * keep this overlap).  The assistant pane pages its transcript by the same
 * wpe_page_rows while a turn runs.
 *
 * Pure and self-contained, so every backend uses it without linking another.
 */
#ifndef WE_PAGE_H
#define WE_PAGE_H

/** Rows of the page left behind that a page step keeps on screen. */
#define WPE_PAGE_KEEP_ROWS 1
/** The shortest step, for a window with room for one row. */
#define WPE_PAGE_MIN_ROWS 1

/**
 * wpe_page_rows - The rows one PgUp or PgDn moves in a window.
 * @text_rows: the rows of text the window shows.
 *
 * What the user gets: a page step shows the next window's worth of text
 * with the row at the edge kept, so the reader keeps the thread.
 * Return: @text_rows less WPE_PAGE_KEEP_ROWS, never less than one row.
 */
static inline int wpe_page_rows(int text_rows)
{
 int rows = text_rows - WPE_PAGE_KEEP_ROWS;

 if (rows < WPE_PAGE_MIN_ROWS)
  rows = WPE_PAGE_MIN_ROWS;
 return rows;
}

/**
 * wpe_page_cursor_on_screen - Is the cursor's row among the rows shown?
 * @top: the first row shown; @cursor: the cursor's row; @text_rows: the
 * rows of text the window shows.
 */
static inline int wpe_page_cursor_on_screen(int top, int cursor, int text_rows)
{
 return cursor >= top && cursor < top + text_rows;
}

/**
 * wpe_page_view_top - The first row a window shows after a page step.
 * @top: the first row shown now; @cursor: the cursor's row before the step;
 * @delta: the rows the step moves, negative for PgUp; @text_rows: the rows
 * of text the window shows; @nlines: the lines the text has.
 *
 * What the user gets: the view moves by the step, as the cursor does, so the
 * cursor keeps its row on the screen and the lines between two pages are all
 * shown.  The view stops at the first line, and on PgDn at the page that
 * shows the last line, never going back up from a view already past it.  A
 * cursor that is not on the screen (the window was scrolled away from it)
 * leaves the view to the cursor's own follow, which brings it back into view.
 * Return: the new first row.
 */
static inline int wpe_page_view_top(int top, int cursor, int delta, int text_rows, int nlines)
{
 int moved = top + delta;
 int last_page = nlines - text_rows;

 if (!wpe_page_cursor_on_screen(top, cursor, text_rows))
  return top;
 if (delta > 0 && moved > last_page)
  moved = last_page;
 if (delta > 0 && moved < top)
  moved = top;
 if (moved < 0)
  moved = 0;
 return moved;
}

#endif /* WE_PAGE_H */
