/* we_layout_desk.c -- the editor's side of the box layout owner.
   See we_layout.h.

   The owner (we_layout.c) knows the desk only through the hooks below; this
   file gives them their meaning: the screen is MAXSCOL x MAXSLNS, the
   windows are laid out by e_relayout_windows, and the repaint after a
   resize is the display's own (e_u_repaint_resized). */

#include "messages.h"
#include "edit.h"
#include "we_layout.h"
#include "we_asktext.h"

/**
 * e_layout_screen - The screen as it is now.
 */
static void e_layout_screen(int *scol, int *slns)
{
 *scol = MAXSCOL;
 *slns = MAXSLNS;
}

/**
 * e_layout_relayout_windows - Scale the windows from the old grid to the
 * new one.  The windows' owner stays e_relayout_windows.
 */
static void e_layout_relayout_windows(int old_scol, int old_slns)
{
 if (WpeEditor != NULL)
  e_relayout_windows(WpeEditor, old_scol, old_slns);
}

/**
 * e_layout_forget_box_view - Stop a graphical display's desk repaint from
 * keeping a box over the new desk.
 *
 * On X11 and Wayland the desk's repaint keeps the last view opened (a
 * dialog, a dropdown) on top of the windows it draws, so an expose does not
 * wipe the box.  After a resize that view's cells describe the old screen:
 * kept, they would stay as a ghost at the old place.  So, unless the last
 * view is a window's own, it is forgotten before the repaint; the owner
 * then draws each box again over the new desk.  The terminal repaints no
 * box and has nothing to forget.
 */
static void e_layout_forget_box_view(void)
{
#ifndef NO_XWINDOWS
 extern PIC *e_X_l_pic;
 int i;

 if (!WpeIsXwin() || WpeEditor == NULL)
  return;
 for (i = 0; i <= WpeEditor->mxedt; i++)
  if (e_X_l_pic == WpeEditor->f[i]->pic)
   return;
 (*e_u_setlastpic)(NULL);
#endif
}

/**
 * e_layout_repaint_desk - The display's repaint at the new size.
 *
 * The one thing that differs by display, and why: the terminal frees every
 * window's saved view and repaints (its repaint does not rebuild them); X11
 * repaints through its own routine, which frees the views and reallocates
 * the grid and the back buffer; Wayland does the same and then forces one
 * full repaint of every cell.
 */
static void e_layout_repaint_desk(void)
{
 e_status_words_take();             /* a standing line takes the words that fit the new width before the repaint draws it */
 if (e_u_repaint_resized != NULL)
  (*e_u_repaint_resized)();
}

/**
 * e_layout_drop_pic - Free a box's saved background, restoring nothing.
 */
static void e_layout_drop_pic(void *pic)
{
 PIC *p = pic;

 e_free_view(&p);
}

/**
 * e_layout_say_no_memory - Say that a box could not be drawn again.
 */
static void e_layout_say_no_memory(const char *what)
{
 (void)what;
 if (WpeEditor != NULL && WpeEditor->mxedt >= 1)
  e_error(e_msg[ERR_LOWMEM], 0, WpeEditor->f[WpeEditor->mxedt]->fb);
}

_Static_assert(WPE_WINDOW_SHOWN_MAX == MAXEDT, "the layout owner's room for windows is not MAXEDT");

/**
 * e_layout_text_from_top - Do a window's rows stand from its top left corner?
 * @f: the window.
 *
 * A text does; the assistant's pane keeps its prompt at its bottom, and the
 * File Manager its buttons.
 */
static int e_layout_text_from_top(const FENSTER *f)
{
 return e_window_is_text(f) && e_window_pane(f) != WPE_PANE_ASSISTANT;
}

/**
 * e_layout_windows - The editor's windows as they lie on the screen.
 * @out: receives them, the undermost first.
 *
 * What the user gets: a click made on a window that has closed or moved since
 * does not act on the window that was under it.
 * Return: how many.
 */
static int e_layout_windows(WpeBoxShown *out)
{
 int i, n = 0;

 if (WpeEditor == NULL)
  return 0;
 for (i = 1; i <= WpeEditor->mxedt; i++)
 {
  const FENSTER *f = WpeEditor->f[i];

  wpe_box_shown_window(&out[n++], f->a.x, f->a.y, f->e.x, f->e.y,
                       e_layout_text_from_top(f), f->number);
  n += wpe_asktext_shown(f, out + n);   /* an answer is a place of its own to aim at */
 }
 return n;
}

/**
 * e_layout_desk_ready - Tell the layout owner how to see the editor's
 * desk.  Called once, before anything is drawn.
 */
void e_layout_desk_ready(void)
{
 static const WpeLayoutDesk desk = {
  e_layout_screen, e_layout_relayout_windows, e_layout_forget_box_view,
  e_layout_repaint_desk, e_layout_drop_pic, e_layout_say_no_memory,
  e_layout_windows
 };

 wpe_layout_desk_set(&desk);
}

/**
 * e_layout_force_cells - Make the next refresh repaint every cell of a box.
 * @box: a placed box about to draw its frame.
 *
 * The graphical displays keep the pixels of the scrollbars they paint over
 * the cells, and a cell whose character and colour equal what the screen
 * already holds is not painted again.  A box that draws the same character
 * and colour over such a cell (a sample scrollbar over a window's own) would
 * then show the window's pixels instead of its own.  Marking the cells and
 * clearing their frame decorations before the box draws makes the box look
 * the same whether it is opened fresh or placed again after a resize.
 */
static void e_layout_force_cells(const WpeBox *box)
{
 e_invalidate_area(box->at.bx_left, box->at.bx_top, box->at.bx_right,
                   box->at.bx_bottom);
}

/**
 * wpe_box_frame - Draw a box's frame at the place the owner gave it, and keep
 * the background it covered.
 * @box: an open box.
 * @title: the frame's title, or NULL.
 * @fr: @ft: @fes: the frame, text and shadow colours.
 *
 * The one way a box's frame is drawn, so the frame is always where the
 * owner placed the box, never at coordinates the box kept.  The saved
 * background is stamped with the screen's size at this moment; the owner
 * drops it on a resize and the loop's close puts back only a current one.
 * Return: 0, or -1 when there was no memory for the background.
 */
int wpe_box_frame(WpeBox *box, const char *title, int fr, int ft, int fes)
{
 PIC *pic;

 e_layout_force_cells(box);
 pic = e_std_kst(box->at.bx_left, box->at.bx_top, box->at.bx_right,
                      box->at.bx_bottom, title, 1, fr, ft, fes);

 if (pic == NULL)
  return -1;
 box->pic = pic;
 return 0;
}

/**
 * wpe_box_dropdown_frame - Save and draw a dropdown where the owner put it.
 * @box: the open dropdown; @text_colour: its rows' ordinary colour;
 * @frame_colour: its border colour.
 *
 * Graphical dropdowns have always kept their saved view one column inside
 * the frame on each side.  Keeping that detail here lets the menu draw its
 * rows without reopening the geometry question, and gives terminal, X11 and
 * Wayland the same resize behaviour.
 * Return: 0, or -1 when there was no memory for the saved background.
 */
int wpe_box_dropdown_frame(WpeBox *box, int text_colour, int frame_colour)
{
 int inset = e_menu_box_inset();
 PIC *pic = e_open_view(box->at.bx_left + inset, box->at.bx_top,
                        box->at.bx_right - inset, box->at.bx_bottom,
                        text_colour, 1);

 if (pic == NULL)
  return -1;
 box->pic = pic;
 e_std_rahmen(box->at.bx_left + 1, box->at.bx_top, box->at.bx_right - 1,
              box->at.bx_bottom, NULL, 0, frame_colour, 0);
 return 0;
}

/**
 * wpe_box_command_view - Step the editor aside for a command's console.
 * @colour: the colour that clears the console view.
 *
 * A command is not a modal box and has no box loop, but its view still comes
 * from the owner's FULL_SCREEN rule.  Thus every caller gets the whole
 * current terminal without keeping a second set of screen coordinates.
 * Return: the saved editor view, or NULL when there is no memory for it.
 */
void *wpe_box_command_view(int colour)
{
 WpeBoxPlace place;
 WpeBoxRect at;
 int fits;

 memset(&place, 0, sizeof place);
 place.anchor = WPE_BOX_FULL_SCREEN;
 wpe_box_place(&place, MAXSCOL, MAXSLNS, &at, &fits);
 return e_open_view(at.bx_left, at.bx_top, at.bx_right, at.bx_bottom, colour, 1);
}
