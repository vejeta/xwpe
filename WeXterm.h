#ifndef __WEXTERM_H
#define __WEXTERM_H
/*-------------------------------------------------------------------------*\
  <WeXterm.h> -- Header file of Xwpe routines for X window support

  Copyright (C) 1997 Dennis Payne
  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  Date      Programmer  Description
  05/04/97  Dennis      Created for xwpe reorganization.
\*-------------------------------------------------------------------------*/

#ifdef __cplusplus
extern "C" {
#endif

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Includes
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
#include <X11/Xlib.h>
#ifdef HAVE_XFT
#include <X11/Xft/Xft.h>
#include <fontconfig/fontconfig.h>
#endif
#include "Xwpe.h"

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Defines
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  New Types
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
typedef struct wpeXStruct {
 Display *display;
 int screen;
 Window window;
 GC gc;
 XFontStruct *font;
 int font_reach;       /* the highest code point the core font is asked for:
                          what its character set shares with Unicode */
 Atom delete_atom, protocol_atom, selection_atom, text_atom, property_atom,
      clipboard_atom, utf8_atom, targets_atom, incr_atom;
 int font_height, font_width;
 int font_descent;     /* baseline offset; from the core font, or Xft when the
                          legacy "8x13" core font is unavailable (no xfonts-base) */
 int altmask;
 int colors[16];
 WpeMouseShape shape_list[2];
 char *selection;
 int lost;             /* the X server went away: no call of the editor's may
                          reach it again (see e_x_conn_usable) */
#ifdef HAVE_XFT
 XftFont *xftfont;
 XftDraw *xftdraw;
 XftColor xftcolors[24];   /* 16 base + up to 8 LSP truecolor slots (we_lsp.h
                              LSP_SEM_TC_MAX): a fg index 16+slot picks a slot */
 FcPattern *xftpattern;
 FcFontSet *xftfont_set;
#endif
} WpeXStruct;

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Global Variables
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
extern WpeXStruct WpeXInfo;

/* The owner of the connection after the server is gone.  Xlib runs
   e_x_io_error inside whichever call of the editor's flushed or waited for a
   reply, so e_x_conn_lost marks the connection gone and from there on every
   call that can put a request on the wire, or wait for a reply, asks
   e_x_conn_usable first and returns what its caller already handles as
   "nothing happened".  The Wayland backend is the model (wl_conn_lost and
   wpe_wl_conn_flush of we_wayland.c); the X11 guard is a function rather than
   an inline read of the flag because it has about forty call sites in four
   files, and it names what it refused in $XWPE_UI_TRACE.

   e_x_conn_step_usable is the silent form for the middle of a call: a loop
   over cells, windows or rectangles, and the stages of a buffer remake.
   Xlib finds the loss inside one call of that loop, the handler returns, and
   the loop goes on; without this the next step of the same call still reaches
   the server that is gone.  It writes no trace line, because
   $XWPE_UI_TRACE opens its file once per line.

   The names a refusal says are fixed: a row asserts on them, in the order the
   four paths after a loss run.  "the refresh", "the pointer grab", "the
   pointer state", "the drag's next event", "the event queue", "the window
   size", "the picture copy", "the painted frame", "the scrollbar overlay",
   "the frame dump", "the selection", "the keyboard focus", "the window
   raise", "the font", "the display teardown".  There is no name for the
   cursor shape: we_xterm.c installs no-ops for it, so WpeXMouseChangeShape
   and WpeXMouseRestoreShape are reached by nothing. */
void e_x_conn_lost(void);
int e_x_conn_usable(const char *what);
int e_x_conn_step_usable(void);
/* The Option-key sides under libx11-compat (we_xterm.c): whether the window
   layer tells the two Option keys apart, and telling it which one is Meta. */
int e_x_shim_gives_option_sides(void);
void e_x_tell_shim_alt_sides(void);
void e_x_register_live_resize(void);

/* The core keyboard map: each layout has a plain and a shifted symbol, and
   there are two layouts. */
#define E_X_CORE_LAYOUTS 2
#define E_X_CORE_LEVELS  2
KeySym e_x_key_sym(KeyCode code, int layout);

void WpeXInit(int *argc, char **argv);
void e_x_grid_of_pixels(int pixel_w, int pixel_h, int *cols, int *rows);
void WpeXMouseChangeShape(WpeMouseShape new_shape);
void WpeXMouseRestoreShape();

/* The editor's colour table for a one-bit display (WeXterm.c calls it when
   the screen has depth 1; we_xterm.c defines it). */
int e_X_sw_color(void);

/* Reload the font at the current libx11-compat backing scale after a mixed-DPI
   monitor move. Returns nonzero when the font changed so the caller recomputes
   the grid. No-op (returns 0) on a real X server or without Xft. */
int e_x_refit_font_for_dpi(void);

/* Does the core font have a glyph for this code?  Asked of its metrics, so a
   letter it lacks can be shown as a stand-in (we_xterm.c). */
int e_x_font_holds(const XFontStruct *font, int code);

/* The code the core font draws for a screen cell, given the font and the
   highest code point its character set shares with Unicode (we_xterm.c). */
int e_x_core_code(const XFontStruct *font, int reach, int sc);

/* Re-advertise WM_NORMAL_HINTS resize increments from the current font metrics.
   Called after a DPI refit so the shim's cached PResizeInc snap grid tracks the
   new cell size; keeps WM_NORMAL_HINTS accurate on a real X server. */
void e_x_publish_size_hints(void);

/* The 16 palette colours as the X server allocated them, for the renderers
   that paint with the editor's own colours.  e_x_palette_rgb16 gives the
   server's 16-bit channels; e_x_palette_rgb is the display table's slot
   (e_u_palette_rgb): 8-bit channels, 1 when idx is a palette index. */
void e_x_palette_rgb16(int idx, unsigned short rgb[3]);
int e_x_palette_rgb(int idx, unsigned char rgb[3]);
/* The colormap those colours live in: the default one, or the private one
   the pcmap resource asked for. */
Colormap e_x_palette_colormap(void);
/* The pixel the X server gave palette entry idx, 0..15; entry 0's pixel for
   any other number. */
unsigned long e_x_palette_pixel(int idx);

/* How the painted picture reaches the window, decided once from the display's
   visual when the colours are allocated. */
typedef enum EXRenderRoute {
 /* cairo paints into the back buffer through the server's colour masks */
 E_X_RENDER_DIRECT,
 /* cairo paints into memory and each pixel becomes one of the 16 allocated */
 E_X_RENDER_INDEXED
} EXRenderRoute;
EXRenderRoute e_x_render_route(void);
/* The pixel a new back buffer starts in: the editor's own black on a palette
   display (where the screen's black pixel may be no colour of the editor's),
   the screen's black otherwise. */
unsigned long e_x_blank_pixel(void);
#ifdef __cplusplus
}
#endif

#endif

