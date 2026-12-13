/* we_chrome.h -- the one owner of the fluid pixel scrollbars.
 *
 * The graphical editors draw a text window's scrollbars as pixels over the
 * cells just painted: arrows, a groove, and a thumb whose place and length
 * follow the view to the pixel.  The drawing is cairo and editor state only,
 * so both graphical backends (X11, native Wayland) hand this owner the one
 * thing that differs between them, a canvas, and get the same bars.
 *
 * What the user gets: the same scrollbar on every graphical display, a thumb
 * that moves by pixels, covered windows with no bar showing through, and a
 * press that starts a drag exactly where the thumb is painted.
 *
 * Invariants:
 *  I1. The bars are painted after the cells and before the cursor, every
 *      refresh, whether or not a cell changed (the first thing a bar paints
 *      is an opaque rectangle), and never while the bars are suppressed (the
 *      embedded terminal) or a modal box owns the screen.
 *  I2. A window's bars are clipped to the part of it no window above covers.
 *  I3. The windows are walked by Z-LEVEL, f[1] the bottom to f[mxedt] the top;
 *      a hit test never walks them: it is asked about the one window the
 *      press landed on, so a press and the paint agree for that window.
 *  I4. The thumb's place comes from wpe_thumb_geometry (we_thumb.h), the one
 *      geometry the drag in we_mouse.c also uses.
 */
#ifndef WE_CHROME_H
#define WE_CHROME_H

#include <cairo.h>

/* What a backend gives the owner to draw with. */
typedef struct WpeChromeCanvas
{
 cairo_t *cr;                 /* the context to paint on; read at each paint */
 double (*colors)[3];         /* red, green, blue (0..1) by palette index */
 void (*touch)(int x, int y, int w, int h);  /* a rectangle was painted */
 int (*usable)(void);         /* non-zero while painting may go on (X11: the
                                 server is there; the others: always) */
} WpeChromeCanvas;

/**
 * wpe_chrome_paint - Paint the scrollbars of every text window on @canvas.
 *
 * Does nothing without a canvas context, an editor, while the bars are
 * suppressed or a modal box is up.
 */
void wpe_chrome_paint(const WpeChromeCanvas *canvas);

struct FNST;

/**
 * wpe_chrome_hit_vthumb_of - Is the cell (@col, @row) on @f's painted vertical thumb?
 *
 * Asked by the mouse code for the window the press landed on, so a thumb of
 * another window at the same edge, above or below, never answers for it.
 */
int wpe_chrome_hit_vthumb_of(struct FNST *f, int col, int row);

/** Is the cell (@col, @row) on @f's painted horizontal thumb?  Same asker as above. */
int wpe_chrome_hit_hthumb_of(struct FNST *f, int col, int row);

#endif
