/*-------------------------------------------------------------------------*\
  <WeXterm.c> -- Xwpe routines for X window support

  Date      Programmer  Description
  05/04/97  Dennis      Created based on functions from "we_xterm.c".
\*-------------------------------------------------------------------------*/

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Original header of "we_xterm.c"
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
/* we_xterm.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#ifndef NO_XWINDOWS

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Includes
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xresource.h>
#include <X11/Xatom.h>
#include <string.h>
#include <strings.h>   /* strcasecmp */
#ifdef HAVE_X11_XKBLIB_H
#include <X11/XKBlib.h>
#endif
#include "Xwpe.h"
#include "WeXterm.h"
#include "we_xbackbuf.h"
#include "we_xim.h"
#include "we_render.h"

/* needed for the time being to call old routines */
#include "model.h"
#include "edit.h"
#include "we_lsp.h"           /* e_lsp_sem_slot_rgb: semantic-token truecolor */

#include "we_platform.h"     /* WPE_X11_DEFAULT_ALTMASK */
#include "we_shown.h"        /* wpe_print_shown_units: a name the user wrote */

/* Information from X that is needed throughout execution */
WpeXStruct WpeXInfo;

/* Standard colors (after initialization pointers may not be valid), by their
   values: a name is a question to the server, and each question is a wait for
   somebody whose editor runs on a machine far away.  All 16 bits of a channel
   are given, as the server's own table does: Xlib reads "#ff" as ff00, which
   is no full white on a display of 10 bits a channel. */
static char *x_palette_values[16] = {
 "#000000000000",
 "#cdcd00000000",
 "#22228b8b2222",
 "#a5a52a2a2a2a",
 "#48483d3d8b8b",
 "#d0d020209090",
 "#0000c5c5cdcd",
 "#d3d3d3d3d3d3",
 "#2f2f4f4f4f4f",
 "#ffff00000000",
 "#0000ffff0000",
 "#ffffffff0000",
 "#00000000ffff",
 "#eeee8282eeee",
 "#0000f5f5ffff",
 "#ffffffffffff"
};

/* The names of those colours, for what the user is told. */
static const char *const WpeXColorNames[16] = {
 "Black",
 "Red3",
 "Forest Green",
 "Brown",
 "Dark Slate Blue",
 "Violet Red",
 "Turquoise3",
 "Light Gray",
 "Dark Slate Grey",
 "Red1",
 "Green",
 "Yellow",
 "Blue",
 "Violet",
 "Turquoise1",
 "White"
};

/* The atoms the editor and Xlib use in its name; not _LIBX11_COMPAT_HIDPI_SCALE,
   which only a server that has it may know. */
static char *x_atom_names[] = {
 "WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_LOCALE_NAME", "_NET_WM_NAME", "_NET_WM_ICON_NAME", "_NET_WM_ICON",
 "PRIMARY", "CLIPBOARD", "STRING", "UTF8_STRING", "TARGETS", "INCR", "XWPE_SELECTION", "_XWPE_FRAME"
};
#define X_ATOM_NAMES ((int)(sizeof x_atom_names / sizeof x_atom_names[0]))

/**
 * x_atoms_ask - Ask the server for all the atoms of the editor in one go.
 *
 * What the user gets: an editor on a machine far away (ssh -X) opens sooner.
 * Xlib keeps the answers, so each XInternAtom of these names after this call
 * is answered here and waits for nobody.
 */
static void x_atoms_ask(void)
{
 Atom atoms[X_ATOM_NAMES];

 XInternAtoms(WpeXInfo.display, x_atom_names, X_ATOM_NAMES, False, atoms);
}

#define OPTION_TABLE_SIZE 7

/* Translation table for command line option to X resources */
static XrmOptionDescRec WpeXOptionTable[OPTION_TABLE_SIZE] = {
 {"-display",  ".display",  XrmoptionSepArg, (XPointer) NULL},
 {"-fn",       ".font",     XrmoptionSepArg, (XPointer) NULL},
 {"-font",     ".font",     XrmoptionSepArg, (XPointer) NULL},
 {"-g",        ".geometry", XrmoptionSepArg, (XPointer) NULL},
 {"-geometry", ".geometry", XrmoptionSepArg, (XPointer) NULL},
 {"-iconic",   ".iconic",   XrmoptionNoArg,  (XPointer) "on"},
 {"-pcmap",    ".pcmap",    XrmoptionNoArg,  (XPointer) "on"}
};

/* Shape for mouse in X */
static int WpeXMouseDefault[WpeLastShape] = {132, 142, 150, 88, 124};
static Cursor WpeXMouseCursor[WpeLastShape];

/* Backing scale the font was last built at, read from the libx11-compat root
   window property. Lets a mixed-DPI monitor move detect that the font must be
   reloaded at the new density. 1.0 (and unchanging) on a real X server. */
static double wpe_font_dpi_scale = 1.0;

/* Resolved core-font name from the last WpeXFontGet, so the DPI refit can
   reload it (the shim re-scales its metrics by the current backing) to reseed
   the Xft point size. */
static char wpe_font_name[128] = "8x13";

/* Read the libx11-compat HiDPI backing scale advertised on the root window
   (_LIBX11_COMPAT_HIDPI_SCALE, a CARDINAL of scale * 1000). Returns 1.0 when
   the property is absent, i.e. on a real X server or a non-HiDPI host, so the
   font handling there is unchanged. */
static double e_x_read_hidpi_scale(void)
{
 Atom scale_atom, actual_type;
 int actual_format;
 unsigned long nitems, bytes_after;
 unsigned char *prop = NULL;
 double scale = 1.0;

 if (!WpeXInfo.display)
  return 1.0;
 scale_atom = XInternAtom(WpeXInfo.display, "_LIBX11_COMPAT_HIDPI_SCALE", True);
 if (scale_atom == None)
  return 1.0;
 if (XGetWindowProperty(WpeXInfo.display,
       RootWindow(WpeXInfo.display, WpeXInfo.screen), scale_atom, 0, 1, False,
       XA_CARDINAL, &actual_type, &actual_format, &nitems, &bytes_after,
       &prop) == Success
     && prop)
 {
  if (actual_type == XA_CARDINAL && actual_format == 32 && nitems >= 1)
  {
   unsigned long fixed = *(unsigned long *)prop;
   if (fixed > 0)
    scale = (double)fixed / 1000.0;
  }
  XFree(prop);
 }
 if (scale < 0.5 || scale > 8.0)
  scale = 1.0;
 return scale;
}

/* The Unicode form of the default core font: the same cells as "8x13", with
   the letters of most scripts, box drawing and block characters. */
#define WPE_CORE_FONT_UNICODE \
 "-misc-fixed-medium-r-normal--13-120-75-75-c-80-iso10646-1"

/* The highest code point each character set shares with Unicode. */
#define WPE_REACH_UNICODE 0xFFFF
#define WPE_REACH_LATIN1  0xFF
#define WPE_REACH_ASCII   0x7E

/* Does the XLFD name end in this character set? */
static int e_x_name_ends(const char *name, const char *charset)
{
 size_t len = strlen(name), tail = strlen(charset);

 return len >= tail && strcasecmp(name + len - tail, charset) == 0;
}

/**
 * e_x_font_reach - The highest code point a core font can be asked for.
 *
 * What the user gets: a font in another character set shows ASCII and
 * stand-ins, never the wrong letter.
 */
static int e_x_font_reach(const XFontStruct *font)
{
 unsigned long atom;
 char *name;
 int reach = WPE_REACH_ASCII;

 if (!e_x_conn_usable("the font"))
  return reach;
 if (!font || !XGetFontProperty((XFontStruct *)font, XA_FONT, &atom))
  return reach;
 name = XGetAtomName(WpeXInfo.display, (Atom)atom);
 if (!name)
  return reach;
 if (e_x_name_ends(name, "iso10646-1"))
  reach = WPE_REACH_UNICODE;
 else if (e_x_name_ends(name, "iso8859-1"))
  reach = WPE_REACH_LATIN1;
 XFree(name);
 return reach;
}

/* Do two core fonts give the editor the same fixed-width cell? */
static int e_x_same_cell(const XFontStruct *a, const XFontStruct *b)
{
 return a->min_bounds.width == b->min_bounds.width &&
        a->max_bounds.width == b->max_bounds.width &&
        a->max_bounds.ascent == b->max_bounds.ascent &&
        a->max_bounds.descent == b->max_bounds.descent;
}

/**
 * e_x_core_font_unicode - Take the Unicode form of the default core font.
 *
 * What the user gets: where the core font draws the window, letters outside
 * ASCII and whole frame lines, in cells of the same size.  A server without
 * that font keeps the one already open.
 */
static void e_x_core_font_unicode(void)
{
 XFontStruct *wide;

 if (!e_x_conn_usable("the font"))
  return;
 wide = XLoadQueryFont(WpeXInfo.display, WPE_CORE_FONT_UNICODE);
 if (!wide)
  return;
 if (!WpeXInfo.font)
  WpeXInfo.font = wide;
 else if (e_x_same_cell(wide, WpeXInfo.font))
 {
  XFreeFont(WpeXInfo.display, WpeXInfo.font);
  WpeXInfo.font = wide;
 }
 else
  XFreeFont(WpeXInfo.display, wide);
}

/* Is the core font one whose letters all have the same width? */
static int e_x_font_is_fixed_width(const XFontStruct *font)
{
 return font && font->max_bounds.width == font->min_bounds.width;
}

/* The font every X server has, also one with no font package installed. */
#define WPE_CORE_FONT_BUILT_IN "fixed"

/**
 * e_x_core_font_built_in - Take the font the X server itself brings.
 *
 * What the user gets: on a machine with no font installed, neither for Xft nor
 * the 8x13 of the X server, the window is drawn whole, each letter in its own
 * cell.  With no font open the server draws with this one all the same, but
 * the cells had the width of another.
 */
static void e_x_core_font_built_in(void)
{
 if (!e_x_conn_usable("the font"))
  return;
 WpeXInfo.font = XLoadQueryFont(WpeXInfo.display, WPE_CORE_FONT_BUILT_IN);
 if (WpeXInfo.font && !e_x_font_is_fixed_width(WpeXInfo.font))
 {
  XFreeFont(WpeXInfo.display, WpeXInfo.font);
  WpeXInfo.font = NULL;
 }
}

/* The editor's cell is the cell of the core font that is open. */
static void e_x_core_font_cell(void)
{
 WpeXInfo.font_height  = WpeXInfo.font->max_bounds.ascent +
                         WpeXInfo.font->max_bounds.descent;
 WpeXInfo.font_width   = WpeXInfo.font->max_bounds.width;
 WpeXInfo.font_descent = WpeXInfo.font->max_bounds.descent;
}

/**
 * e_x_core_font_draws - Settle the font of a window the core font draws.
 * @user_named: the user's resources name the font, which stays if it is open;
 * one that is not there is said, and the window gets the usual one.
 */
static void e_x_core_font_draws(int user_named)
{
 if (user_named && !WpeXInfo.font)
 {
  fputs("Xwpe: no fixed-width font \"", stderr);
  wpe_print_shown_units(stderr, wpe_font_name);
  fputs("\", using another\n", stderr);
 }
 if (!user_named || !WpeXInfo.font)
  e_x_core_font_unicode();
 if (!WpeXInfo.font)
  e_x_core_font_built_in();
 if (WpeXInfo.font)
  e_x_core_font_cell();
}

/**
 * e_x_core_font_ready - Settle which core font draws, and what it can show.
 * @user_named: the user's resources name the font.
 */
static void e_x_core_font_ready(int user_named)
{
 int core_draws = 1;

#ifdef HAVE_XFT
 core_draws = WpeXInfo.xftfont == NULL;
#endif
 if (core_draws)
  e_x_core_font_draws(user_named);
 WpeXInfo.font_reach = e_x_font_reach(WpeXInfo.font);
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXFontGet - Get font settings from the X resources.

    Parameters:
      xresdb       (In)  X resource database
      name_list    (In)  Name quark list (second element unset)
      class_list   (In)  Class quark list (second element unset)
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXFontGet(XrmDatabase xresdb, XrmQuark *name_list,
                 XrmQuark *class_list)
{
 char *font_name = "8x13";
 XrmRepresentation return_value;
 XrmValue xval;
 int user_named = 0;

 wpe_font_dpi_scale = e_x_read_hidpi_scale();
 name_list[1] = XrmStringToQuark("font");
 class_list[1] = XrmStringToQuark("Font");
 if (XrmQGetResource(xresdb, name_list, class_list, &return_value, &xval))
 {
  font_name = (char *)xval.addr;
  user_named = 1;
 }
 snprintf(wpe_font_name, sizeof(wpe_font_name), "%s", font_name);
 WpeXInfo.font = XLoadQueryFont(WpeXInfo.display, font_name);
#ifdef HAVE_XFT
 /* With Xft built in, the legacy "8x13" core bitmap font (Debian: xfonts-base)
    is OPTIONAL: it only seeds the initial point size; Xft overrides the metrics
    below and does all the drawing.  Do NOT exit when it -- or any core font --
    is missing, so xwpe runs on a minimal X server (no core fonts installed). */
 if (e_x_font_is_fixed_width(WpeXInfo.font))
  e_x_core_font_cell();
 else
 {
  if (WpeXInfo.font)
   { XFreeFont(WpeXInfo.display, WpeXInfo.font); WpeXInfo.font = NULL; }
  WpeXInfo.font_height  = 13;   /* 8x13 seed values; Xft overrides them next */
  WpeXInfo.font_width   = 8;
  WpeXInfo.font_descent = 2;
 }
#else
 /* No Xft: the core font IS the renderer, so a fixed-width one is required. */
 if (WpeXInfo.font && !e_x_font_is_fixed_width(WpeXInfo.font))
 {
  fprintf(stderr, "Xwpe: Font \"%s\" not fixed width, using another\n",
    font_name);
  XFreeFont(WpeXInfo.display, WpeXInfo.font);
  WpeXInfo.font = XLoadQueryFont(WpeXInfo.display, "8x13");
  user_named = 0;
 }
#endif

#ifdef HAVE_XFT
 /* Initialize Xft font using fontconfig pattern matching (st pattern).
  * Derive point size from the core X font metrics so the Xft font is
  * the same visual size. */
 {
  char xft_spec[64];
  FcPattern *configured, *match;
  FcResult fcres;
  int pt_size = WpeXInfo.font_height <= 13 ? 10 : WpeXInfo.font_height - 3;

  snprintf(xft_spec, sizeof(xft_spec), "monospace:size=%d", pt_size);
  WpeXInfo.xftpattern = FcNameParse((const FcChar8 *)xft_spec);
  if (!WpeXInfo.xftpattern)
  {
   fprintf(stderr, "Xwpe: FcNameParse failed for \"%s\"\n", xft_spec);
   goto xft_skip;
  }

  configured = FcPatternDuplicate(WpeXInfo.xftpattern);
  if (!configured)
   goto xft_skip;

  FcConfigSubstitute(NULL, configured, FcMatchPattern);
  XftDefaultSubstitute(WpeXInfo.display, WpeXInfo.screen, configured);

  match = FcFontMatch(NULL, configured, &fcres);
  if (!match)
  {
   FcPatternDestroy(configured);
   goto xft_skip;
  }

  WpeXInfo.xftfont = XftFontOpenPattern(WpeXInfo.display, match);
  if (!WpeXInfo.xftfont)
  {
   FcPatternDestroy(configured);
   FcPatternDestroy(match);
   goto xft_skip;
  }

  /* Override font metrics from Xft */
  WpeXInfo.font_height = WpeXInfo.xftfont->ascent + WpeXInfo.xftfont->descent;
  WpeXInfo.font_width = WpeXInfo.xftfont->max_advance_width;
  WpeXInfo.font_descent = WpeXInfo.xftfont->descent;

  /* Save configured pattern for fallback lookups */
  FcPatternDestroy(WpeXInfo.xftpattern);
  WpeXInfo.xftpattern = configured;
  WpeXInfo.xftfont_set = NULL;

  goto xft_done;
xft_skip:
  fprintf(stderr, "Xwpe: Xft font init failed, falling back to core X font\n");
  WpeXInfo.xftfont = NULL;
xft_done:
  ;
 }
#endif

 e_x_core_font_ready(user_named);
#ifndef HAVE_XFT
 if (WpeXInfo.font == NULL)
 {
  fprintf(stderr, "Xwpe: unable to open font \"%s\", exiting ...\n", font_name);
  exit(-1);
 }
#endif
}

/* e_x_publish_size_hints - Re-send WM_NORMAL_HINTS with the current font
   metrics as the ICCCM resize increment. WpeXGeometryGet publishes these once at
   startup (width_inc=font_width, height_inc=font_height, min = 80x24 cells), but
   after e_x_refit_font_for_dpi reloads the font at a different backing scale the
   cell size changes, so the increment a resize snaps to must be re-advertised.
   Under libx11-compat there is no window manager; the shim caches PResizeInc and
   snaps drag-end resizes to it, so a stale increment leaves a sub-cell remainder
   band. On a real X server this just keeps WM_NORMAL_HINTS accurate. */
void e_x_publish_size_hints(void)
{
 XSizeHints size_hints;

 if (!e_x_conn_usable("the font"))
  return;
 if (!WpeXInfo.display || !WpeXInfo.window)
  return;
 if (WpeXInfo.font_width <= 0 || WpeXInfo.font_height <= 0)
  return;
 memset(&size_hints, 0, sizeof(size_hints));
 size_hints.flags = PResizeInc | PMinSize | PBaseSize;
 size_hints.width_inc  = WpeXInfo.font_width;
 size_hints.height_inc = WpeXInfo.font_height;
 size_hints.min_width  = size_hints.width_inc * 80;
 size_hints.min_height = size_hints.height_inc * 24;
 size_hints.base_width = size_hints.base_height = 0;
 XSetWMNormalHints(WpeXInfo.display, WpeXInfo.window, &size_hints);
}

/* e_x_refit_font_for_dpi - Reload the font at the current backing scale when a
   mixed-DPI monitor move changed it (libx11-compat advertises the scale on the
   root window; see e_x_read_hidpi_scale). The libx11-compat core-font path
   scales its metrics by the backing, so the Xft point size -- seeded from those
   metrics -- and thus the glyph size track the destination monitor. Returns 1
   when the font was reloaded (caller recomputes MAXSCOL/MAXSLNS and the back
   buffer), 0 when the scale was unchanged. No-op on a real X server, where the
   scale is always 1.0.  A resize taken after the server went away reloads no
   font: there is no server to ask for one, and the editor is on its way out. */
int e_x_refit_font_for_dpi(void)
{
 if (!e_x_conn_usable("the font"))
  return 0;
#ifdef HAVE_XFT
 double scale = e_x_read_hidpi_scale();
 int seed_h;
 int pt_size;
 char xft_spec[64];
 FcPattern *parsed, *configured, *match;
 FcResult fcres;
 XftFont *newfont;

 if (scale - wpe_font_dpi_scale < 0.001 &&
     wpe_font_dpi_scale - scale < 0.001)
  return 0;

 /* Reseed the point size from the core font reloaded at the new backing (the
    shim rescales its metrics); fall back to the 8x13 seed when no core font is
    available. */
 if (WpeXInfo.font)
  { XFreeFont(WpeXInfo.display, WpeXInfo.font); WpeXInfo.font = NULL; }
 WpeXInfo.font = XLoadQueryFont(WpeXInfo.display, wpe_font_name);
 WpeXInfo.font_reach = e_x_font_reach(WpeXInfo.font);
 if (WpeXInfo.font &&
     WpeXInfo.font->max_bounds.width == WpeXInfo.font->min_bounds.width)
  seed_h = WpeXInfo.font->max_bounds.ascent +
           WpeXInfo.font->max_bounds.descent;
 else
  seed_h = 13;
 pt_size = seed_h <= 13 ? 10 : seed_h - 3;

 snprintf(xft_spec, sizeof(xft_spec), "monospace:size=%d", pt_size);
 parsed = FcNameParse((const FcChar8 *)xft_spec);
 if (!parsed)
  return 0;
 configured = FcPatternDuplicate(parsed);
 FcPatternDestroy(parsed);
 if (!configured)
  return 0;
 FcConfigSubstitute(NULL, configured, FcMatchPattern);
 XftDefaultSubstitute(WpeXInfo.display, WpeXInfo.screen, configured);
 match = FcFontMatch(NULL, configured, &fcres);
 if (!match)
  { FcPatternDestroy(configured); return 0; }
 newfont = XftFontOpenPattern(WpeXInfo.display, match);
 if (!newfont)
  { FcPatternDestroy(configured); FcPatternDestroy(match); return 0; }

 if (WpeXInfo.xftfont)
  XftFontClose(WpeXInfo.display, WpeXInfo.xftfont);
 WpeXInfo.xftfont = newfont;
 WpeXInfo.font_height  = WpeXInfo.xftfont->ascent + WpeXInfo.xftfont->descent;
 WpeXInfo.font_width   = WpeXInfo.xftfont->max_advance_width;
 WpeXInfo.font_descent = WpeXInfo.xftfont->descent;

 if (WpeXInfo.xftpattern)
  FcPatternDestroy(WpeXInfo.xftpattern);
 WpeXInfo.xftpattern = configured;

 wpe_font_dpi_scale = scale;
 /* The cell size just changed, so re-advertise the resize increment. Under
    libx11-compat the shim caches PResizeInc and snaps drag-end resizes to it;
    without this it would keep snapping to the previous monitor's cell, leaving
    a sub-cell remainder band on the new display. */
 e_x_publish_size_hints();
 return 1;
#else
 return 0;
#endif
}

/* The 16 palette colours the way the X server allocated them: the 16-bit
   channels XAllocColor returned for each (the colour actually used, which on a
   TrueColor visual is the requested one rounded to the visual's depth), and the
   colormap the pixels live in.  Filled once, by WpeXColorGet.  Everything that
   needs the editor's colours as RGB (the Cairo renderer, the Xft glyph colours,
   the User Screen) reads these, so none of them asks the server again and none
   can ask the wrong colormap when the pcmap resource gives the editor a private
   one. */
#define X_PALETTE_SIZE 16
static unsigned short x_palette_rgb16[X_PALETTE_SIZE][3];
static Colormap x_palette_cmap = None;

/**
 * x_palette_record - Remember the RGB the server gave palette entry @idx.
 * @idx: palette index, 0..15
 * @color: the XColor XAllocColor filled in
 */
static void x_palette_record(int idx, const XColor *color)
{
 x_palette_rgb16[idx][0] = color->red;
 x_palette_rgb16[idx][1] = color->green;
 x_palette_rgb16[idx][2] = color->blue;
}

/**
 * x_palette_record_mono - Remember the colour of a pixel on a one-bit display.
 * @idx: palette index, 0..15
 * @pixel: the pixel the editor uses for that entry
 *
 * A one-bit screen has no colour cells to allocate: a pixel is black or white,
 * so the entry is the white of the screen when its pixel is the screen's white
 * and black otherwise.
 */
static void x_palette_record_mono(int idx, unsigned long pixel)
{
 XColor color;
 unsigned short level = 0;

 if (pixel == WhitePixel(WpeXInfo.display, WpeXInfo.screen))
  level = 0xffff;
 color.red = color.green = color.blue = level;
 x_palette_record(idx, &color);
}

/**
 * e_x_palette_colormap - The colormap the editor's 16 colours live in.
 *
 * The screen's default colormap, or the private one the pcmap resource gave
 * the editor.  A colour built for a glyph must be made in the same colormap as
 * the pixels it is drawn next to, or on a palette-indexed display it comes out
 * as the wrong colour; and it must be given back to that same colormap when
 * the editor ends.
 */
Colormap e_x_palette_colormap(void)
{
 if (x_palette_cmap != None)
  return x_palette_cmap;
 return DefaultColormap(WpeXInfo.display, WpeXInfo.screen);
}

#ifdef HAVE_XFT
/**
 * e_x_xftdraw_trace - Say in $XWPE_UI_TRACE which colormap a glyph surface got.
 * @cmap: the colormap the new XftDraw was made with
 *
 * A test (or someone chasing wrong glyph colours under the pcmap resource)
 * reads here whether the text is painted in the colormap the palette lives in.
 * On a true-colour display the two colormaps paint the same pixels, so this
 * line is the only place the choice can be seen.  Nothing is written when the
 * variable is not set.
 */
static void e_x_xftdraw_trace(Colormap cmap)
{
 wpe_ui_trace("xftdraw colormap=%lu private=%d", (unsigned long)cmap,
              cmap != DefaultColormap(WpeXInfo.display, WpeXInfo.screen));
}

/**
 * e_x_xftdraw_create - Make the glyph surface for the back buffer.
 *
 * The one place that makes the text surface (the back buffer's owner calls it
 * after every new buffer, through e_x_xftdraw_rewrap), so the editor's text is
 * always painted in the colormap the 16 colours were allocated in.  With the
 * pcmap resource on, that is the private colormap, and text made in the
 * screen's default one would come out in the wrong colours on a palette
 * display.
 *
 * Return: the new XftDraw, to be given back with XftDrawDestroy.
 */
static XftDraw *e_x_xftdraw_create(void)
{
 Colormap cmap = e_x_palette_colormap();

 e_x_xftdraw_trace(cmap);
 return XftDrawCreate(WpeXInfo.display, e_x_backbuf_target(),
                      DefaultVisual(WpeXInfo.display, WpeXInfo.screen), cmap);
}

/**
 * e_x_xftdraw_release - Give back the glyph surface before the buffer goes.
 *
 * Registered with the back buffer's owner, which calls it ahead of every
 * replacement of the buffer.
 */
static void e_x_xftdraw_release(void)
{
 if (WpeXInfo.xftdraw)
 {
  XftDrawDestroy(WpeXInfo.xftdraw);
  WpeXInfo.xftdraw = NULL;
 }
}

/**
 * e_x_xftdraw_rewrap - Make the glyph surface on the new back buffer.
 * @pixel_w: the new buffer's width (not needed here)
 * @pixel_h: the new buffer's height (not needed here)
 *
 * Registered with the back buffer's owner, which calls it after every
 * replacement of the buffer.  Without an Xft font nothing is drawn with Xft,
 * so there is no surface to make.
 */
static void e_x_xftdraw_rewrap(int pixel_w, int pixel_h)
{
 (void)pixel_w;
 (void)pixel_h;
 if (WpeXInfo.xftfont)
  WpeXInfo.xftdraw = e_x_xftdraw_create();
}
#endif

/**
 * e_x_palette_rgb16 - The colour the X server gave palette entry @idx.
 * @idx: palette index, 0..15
 * @rgb: receives red, green and blue as the server's 16-bit channels
 *
 * For the renderers of the X11 backend (Cairo, Xft): they paint the editor's
 * colours exactly as the server allocated them.  An index out of range gives
 * black.
 */
void e_x_palette_rgb16(int idx, unsigned short rgb[3])
{
 int ch;

 for (ch = 0; ch < 3; ch++)
  rgb[ch] = (idx >= 0 && idx < X_PALETTE_SIZE) ? x_palette_rgb16[idx][ch] : 0;
}

/**
 * e_x_palette_rgb - The X11 display's answer to "what colour is entry @idx".
 * @idx: palette index, 0..15
 * @rgb: receives red, green and blue, 8 bits each
 *
 * Fills the display table's palette slot (e_u_palette_rgb), so the User Screen
 * matches a program's colours against the ones the editor really shows.
 *
 * Return: 1 for a palette index, 0 for any other number.
 */
int e_x_palette_rgb(int idx, unsigned char rgb[3])
{
 unsigned short wide[3];
 int ch;

 if (idx < 0 || idx >= X_PALETTE_SIZE)
  return 0;
 e_x_palette_rgb16(idx, wide);
 for (ch = 0; ch < 3; ch++)
  rgb[ch] = wide[ch] >> 8;
 return 1;
}

/**
 * e_x_palette_pixel - The pixel the X server gave palette entry @idx.
 * @idx: palette index, 0..15
 *
 * For a renderer that turns its own picture into the editor's pixels: every
 * colour on the window is then one the editor allocated, in the colormap the
 * window uses, so a palette display shows the editor's colours and not
 * whatever happens to sit in other cells.  Any number outside the palette
 * gives entry 0's pixel.
 *
 * Return: the pixel value.
 */
unsigned long e_x_palette_pixel(int idx)
{
 if (idx < 0 || idx >= X_PALETTE_SIZE)
  return (unsigned long)WpeXInfo.colors[0];
 return (unsigned long)WpeXInfo.colors[idx];
}

/* How the painted picture reaches the window.  Decided by WpeXColorGet once
   the colours are allocated, read by the renderer when it makes its surface. */
static EXRenderRoute x_render_route = E_X_RENDER_DIRECT;

/**
 * e_x_render_route - How the painted picture reaches the window.
 *
 * The renderer asks this when it starts, so it paints in the way the
 * display's visual can show the editor's colours.
 *
 * Return: the route WpeXColorGet chose.
 */
EXRenderRoute e_x_render_route(void)
{
 return x_render_route;
}

/**
 * e_x_blank_pixel - The pixel a new back buffer starts in.
 *
 * Until the first frame is painted the window shows the buffer's fill, so it
 * is the editor's own black: on a palette display the entry the editor
 * allocated (the screen's black pixel may be no colour of its palette, in a
 * private colormap), otherwise the screen's black.
 *
 * Return: the pixel to fill a new buffer with.
 */
unsigned long e_x_blank_pixel(void)
{
#ifdef HAVE_CAIRO
 if (x_render_route == E_X_RENDER_INDEXED)
  return e_x_palette_pixel(0);
#endif
 return BlackPixel(WpeXInfo.display, WpeXInfo.screen);
}

/**
 * x_render_route_name - The word the trace uses for a route.
 * @route: a route
 *
 * Return: "direct" or "indexed".
 */
static const char *x_render_route_name(EXRenderRoute route)
{
 if (route == E_X_RENDER_INDEXED)
  return "indexed";
 return "direct";
}

/**
 * x_render_route_trace - Say in $XWPE_UI_TRACE which route the display got.
 * @visual: the window's visual
 * @depth: the screen's depth
 *
 * Someone chasing wrong colours on an unusual display, or a test, reads here
 * the route, the visual class and the colormap the editor paints with; the
 * picture alone cannot tell them apart on a true-colour display.  Nothing is
 * written when the variable is not set.
 */
static void x_render_route_trace(Visual *visual, int depth)
{
 Colormap cmap = e_x_palette_colormap();

 wpe_ui_trace("palette route=%s class=%d depth=%d cmap=%lu private=%d",
              x_render_route_name(x_render_route), visual->class, depth,
              (unsigned long)cmap, x_palette_cmap != None);
}

/* The shallowest true-colour display whose red, green and blue masks give
   the editor's colours closely enough to paint them straight through the
   server (15-bit and 16-bit displays and up). */
#define X_RENDER_DIRECT_MIN_DEPTH 15

/**
 * x_render_route_choose - Decide how the picture reaches the window.
 * @visual: the window's visual
 * @depth: the screen's depth
 *
 * Called once the colours are allocated, before the renderer starts.  On a
 * true-colour display of 15 bits or more cairo paints into the back buffer
 * and the back buffer is copied to the window, as the editor always did.
 * Every other display (a palette, a grey or fixed-colour display, a
 * DirectColor one, a shallow true-colour one) gets the indexed route: cairo
 * paints in memory and each pixel becomes one of the 16 the editor
 * allocated, so the user sees the editor's own colours there too.
 */
static void x_render_route_choose(Visual *visual, int depth)
{
 if (visual->class == TrueColor && depth >= X_RENDER_DIRECT_MIN_DEPTH)
  x_render_route = E_X_RENDER_DIRECT;
 else
  x_render_route = E_X_RENDER_INDEXED;
 x_render_route_trace(visual, depth);
}

/* How a palette entry got its colour cell, as the trace names it.  Exact:
   the colour itself (a free cell, or a read-only cell that already holds
   it).  Nearest: an existing cell of a full colormap close to it.  Private:
   the default colormap was full and held nothing close, so the editor moved
   to a colormap of its own and allocated the colour exactly there.  Black:
   not even that worked, and the entry shows as the screen's black. */
#define X_PALETTE_LEVEL_EXACT   1
#define X_PALETTE_LEVEL_NEAREST 2
#define X_PALETTE_LEVEL_PRIVATE 3
#define X_PALETTE_LEVEL_BLACK   4

/* How far, per channel of 0..255, an existing cell may be from the colour an
   entry asks for and still be taken for it: close enough to read as the same
   colour, far enough that the cell does not belong to some other colour. */
#define X_PALETTE_NEAREST_MAX 32
/* The largest colormap whose cells are read to find the nearest one; a
   colormap with more cells than this is not a palette worth searching. */
#define X_PALETTE_QUERY_MAX 4096
/* The 16-bit channels XQueryColors gives, cut to the 8 bits compared. */
#define X_PALETTE_CHANNEL_SHIFT 8

/* The cells of the colormap the nearest colour is searched in, read once
   with XQueryColors, and which of them were tried and refused (a writable
   cell of another client cannot be shared). */
static XColor *x_palette_cells;
static char *x_palette_tried;
static int x_palette_ncells;
/* The colour each entry asked for (before the server rounded it) and how
   many entries have a cell so far, so two different colours never end up
   in one cell. */
static XColor x_palette_requested[X_PALETTE_SIZE];
static int x_palette_assigned;

/**
 * x_palette_resource_names - Read the colour names the X resources set.
 * @xresdb: X resource database
 * @name_list: name quark list (second element set here)
 * @class_list: class quark list (second element set here)
 * @names: receives, per entry, the name to allocate: the resource
 *         (Xwpe.color1 .. Xwpe.color16) when set, else the built-in one
 *
 * A user who changed a colour in ~/.Xdefaults sees it; the built-in names
 * stay at hand for when the user's name is not a colour.
 */
static void x_palette_resource_names(XrmDatabase xresdb, XrmQuark *name_list,
                                     XrmQuark *class_list,
                                     char *names[X_PALETTE_SIZE])
{
 XrmRepresentation return_value;
 XrmValue xval;
 char color_name[8];
 int loop;

 memset(color_name, 0, sizeof color_name);
 strcpy(color_name, "color");
 for (loop = 0; loop < X_PALETTE_SIZE; loop++)
 {
  names[loop] = x_palette_values[loop];
  /* color names start at 1 not 0 */
  if (loop < 9)
   color_name[5] = loop + '1';
  else
  {
   color_name[5] = '1';
   color_name[6] = loop - 9 + '0';
  }
  name_list[1] = XrmStringToQuark(color_name);
  class_list[1] = XrmStringToQuark(color_name);
  if (XrmQGetResource(xresdb, name_list, class_list, &return_value, &xval))
   names[loop] = (char *)xval.addr;
 }
}

/**
 * x_palette_choose_colormap - The colormap the editor allocates in first.
 * @xresdb: X resource database
 * @name_list: name quark list (second element set here)
 * @class_list: class quark list (second element set here)
 * @visual: the window's visual
 *
 * The screen's default colormap, so the editor's colours show without a
 * colormap flash; or, when the user asked for one with -pcmap (the pcmap
 * resource "on"), a private colormap set on the window.
 *
 * Return: the colormap.
 */
static Colormap x_palette_choose_colormap(XrmDatabase xresdb,
                                          XrmQuark *name_list,
                                          XrmQuark *class_list, Visual *visual)
{
 XrmRepresentation return_value;
 XrmValue xval;
 Screen *xscreen;
 Colormap cmap;

 name_list[1] = XrmStringToQuark("pcmap");
 class_list[1] = XrmStringToQuark("Pcmap");
 if (!XrmQGetResource(xresdb, name_list, class_list, &return_value, &xval))
  return DefaultColormap(WpeXInfo.display, WpeXInfo.screen);
 if (WpeStrccmp((char *)xval.addr, "on") != 0)
  return DefaultColormap(WpeXInfo.display, WpeXInfo.screen);
 xscreen = DefaultScreenOfDisplay(WpeXInfo.display);
 cmap = XCreateColormap(WpeXInfo.display, RootWindowOfScreen(xscreen),
   visual, AllocNone);
 XSetWindowColormap(WpeXInfo.display, WpeXInfo.window, cmap);
 x_palette_cmap = cmap;
 return cmap;
}

/**
 * x_palette_parse - Turn an entry's colour name into the colour it asks for.
 * @idx: palette index, 0..15
 * @name: the name the resources gave it
 * @cmap: the colormap the name is looked up for
 * @color: receives the colour
 *
 * A mistyped colour in the user's resources costs that one colour, not the
 * editor: it is said once on stderr and the built-in colour is used.  Only
 * when the built-in name is unknown too (a server without a colour
 * database) does the editor give up.
 */
static void x_palette_parse(int idx, const char *name, Colormap cmap,
                            XColor *color)
{
 if (XParseColor(WpeXInfo.display, cmap, name, color))
  return;
 fprintf(stderr, "xwpe: unknown colour \"%s\" for color%d, using \"%s\"\n",
         name, idx + 1, WpeXColorNames[idx]);
 if (XParseColor(WpeXInfo.display, cmap, x_palette_values[idx], color))
  return;
 fprintf(stderr, "xwpe: unable to find color \"%s\", exiting ...\n",
         WpeXColorNames[idx]);
 exit(1);
}

/* A fixed display whose channels are bytes: the usual one of today. */
#define X_PALETTE_BYTE_BITS   8
#define X_PALETTE_BYTE_MAX    0xffUL
#define X_PALETTE_BYTE_TO_16  0x101   /* the level the server gives for a byte */
#define X_PALETTE_FIXED_DEPTH 24      /* deeper ones have bits that are no colour */

/**
 * x_palette_mask_shift - Where a channel of one byte stands in a pixel.
 * @mask: the channel's mask in the visual
 *
 * Return: the shift, or -1 when the mask is no byte of neighbouring bits.
 */
static int x_palette_mask_shift(unsigned long mask)
{
 int shift = 0;

 while (mask && !(mask & 1UL))
 {
  mask >>= 1;
  shift++;
 }
 return mask == X_PALETTE_BYTE_MAX ? shift : -1;
}

/**
 * x_palette_take_byte - Put one channel into a pixel, as the server does.
 * @level: the channel, 16 bits; receives the level the server gives
 * @shift: where the channel stands
 *
 * Return: the channel's bits of the pixel.
 */
static unsigned long x_palette_take_byte(unsigned short *level, int shift)
{
 unsigned long byte = *level >> X_PALETTE_CHANNEL_SHIFT;

 *level = (unsigned short)(byte * X_PALETTE_BYTE_TO_16);
 return byte << shift;
}

/**
 * x_palette_fixed_pixel - The pixel of a colour where the display's pixels are fixed.
 * @visual: the window's visual; @depth: its depth
 * @color: the colour; receives the pixel and the colour given
 *
 * What the user gets: on today's displays the sixteen colours cost no
 * question to the server, so the window of an editor on a machine far away
 * shows seconds sooner.
 *
 * Return: nonzero when the pixel is known without the server.
 */
static int x_palette_fixed_pixel(const Visual *visual, int depth, XColor *color)
{
 int red = x_palette_mask_shift(visual->red_mask);
 int green = x_palette_mask_shift(visual->green_mask);
 int blue = x_palette_mask_shift(visual->blue_mask);

 if (visual->class != TrueColor || visual->bits_per_rgb != X_PALETTE_BYTE_BITS || depth > X_PALETTE_FIXED_DEPTH ||
     red < 0 || green < 0 || blue < 0)
  return 0;
 color->pixel = x_palette_take_byte(&color->red, red) | x_palette_take_byte(&color->green, green) |
                x_palette_take_byte(&color->blue, blue);
 return 1;
}

/**
 * x_palette_alloc_exact - Allocate the colour an entry asks for.
 * @cmap: the colormap
 * @visual: the window's visual
 * @color: the colour; on success it holds the pixel and the colour the
 *         server really gave
 *
 * Level 1: a free cell, or a read-only cell that already holds this colour
 * (black and white, and on many servers a small colour cube, are always
 * there), so it works on a full colormap for those colours too.
 *
 * Return: nonzero when the colour was allocated.
 */
static int x_palette_alloc_exact(Colormap cmap, const Visual *visual, XColor *color)
{
 if (x_palette_fixed_pixel(visual, DisplayPlanes(WpeXInfo.display, WpeXInfo.screen), color))
  return 1;
 return XAllocColor(WpeXInfo.display, cmap, color) != 0;
}

/**
 * x_palette_forget_cells - Drop the cells read from a colormap.
 *
 * When the editor moves to another colormap, whose cells are other ones.
 */
static void x_palette_forget_cells(void)
{
 free(x_palette_cells);
 free(x_palette_tried);
 x_palette_cells = NULL;
 x_palette_tried = NULL;
 x_palette_ncells = 0;
}

/**
 * x_palette_searchable - Whether a visual's cells can be searched by pixel.
 * @visual: the window's visual
 *
 * On a palette or grey display with writable cells a pixel is an index into
 * the colormap, so its cells can be read one by one and shared.  Fixed
 * displays never run out of cells, and on a DirectColor display a pixel is
 * three indexes, so neither is searched.
 */
static int x_palette_searchable(Visual *visual)
{
 if (visual->class != PseudoColor && visual->class != GrayScale)
  return 0;
 return visual->map_entries > 0 && visual->map_entries <= X_PALETTE_QUERY_MAX;
}

/**
 * x_palette_read_cells - Read every cell of a colormap, once.
 * @cmap: the colormap
 * @visual: the window's visual
 *
 * The first entry that finds the colormap full pays for one XQueryColors;
 * the entries after it search the same answer.
 *
 * Return: nonzero when the cells are at hand.
 */
static int x_palette_read_cells(Colormap cmap, Visual *visual)
{
 int i, n;

 if (x_palette_cells)
  return 1;
 if (!x_palette_searchable(visual))
  return 0;
 n = visual->map_entries;
 x_palette_cells = calloc((size_t)n, sizeof *x_palette_cells);
 x_palette_tried = calloc((size_t)n, 1);
 if (!x_palette_cells || !x_palette_tried)
 {
  x_palette_forget_cells();
  return 0;
 }
 for (i = 0; i < n; i++)
 {
  x_palette_cells[i].pixel = (unsigned long)i;
  x_palette_cells[i].flags = DoRed | DoGreen | DoBlue;
 }
 XQueryColors(WpeXInfo.display, cmap, x_palette_cells, n);
 x_palette_ncells = n;
 return 1;
}

/**
 * x_palette_channel - A 16-bit channel cut to 8 bits.
 * @c: the channel as the server gives it
 *
 * Return: 0..255.
 */
static int x_palette_channel(unsigned short c)
{
 return c >> X_PALETTE_CHANNEL_SHIFT;
}

/**
 * x_palette_same_rgb - Whether two colours are the same colour.
 * @a: one colour
 * @b: the other
 *
 * Return: nonzero when red, green and blue all match.
 */
static int x_palette_same_rgb(const XColor *a, const XColor *b)
{
 return a->red == b->red && a->green == b->green && a->blue == b->blue;
}

/**
 * x_palette_cell_taken_by_other - Whether a cell already shows another entry.
 * @pixel: the cell
 * @want: the colour the entry being allocated asks for
 *
 * Two entries that ask for different colours must never share one cell:
 * the text in one would vanish into the background of the other.  Two that
 * ask for the same colour may.
 *
 * Return: nonzero when an entry with a different colour has this cell.
 */
static int x_palette_cell_taken_by_other(unsigned long pixel, const XColor *want)
{
 int j;

 for (j = 0; j < x_palette_assigned; j++)
  if ((unsigned long)WpeXInfo.colors[j] == pixel
      && !x_palette_same_rgb(&x_palette_requested[j], want))
   return 1;
 return 0;
}

/**
 * x_palette_near_enough - Whether a cell is close enough to stand for a colour.
 * @cell: the cell's colour
 * @want: the colour asked for
 *
 * Return: nonzero when every channel is within X_PALETTE_NEAREST_MAX.
 */
static int x_palette_near_enough(const XColor *cell, const XColor *want)
{
 return abs(x_palette_channel(cell->red) - x_palette_channel(want->red))
          <= X_PALETTE_NEAREST_MAX
        && abs(x_palette_channel(cell->green) - x_palette_channel(want->green))
          <= X_PALETTE_NEAREST_MAX
        && abs(x_palette_channel(cell->blue) - x_palette_channel(want->blue))
          <= X_PALETTE_NEAREST_MAX;
}

/**
 * x_palette_distance - How far a cell's colour is from the one asked for.
 * @cell: the cell's colour
 * @want: the colour asked for
 *
 * Return: the squared distance over the three 8-bit channels.
 */
static long x_palette_distance(const XColor *cell, const XColor *want)
{
 long dr = x_palette_channel(cell->red) - x_palette_channel(want->red);
 long dg = x_palette_channel(cell->green) - x_palette_channel(want->green);
 long db = x_palette_channel(cell->blue) - x_palette_channel(want->blue);

 return dr * dr + dg * dg + db * db;
}

/**
 * x_palette_nearest_cell - The closest cell not tried yet.
 * @want: the colour asked for
 *
 * Return: the index into the cells read, or -1 when none is near enough.
 */
static int x_palette_nearest_cell(const XColor *want)
{
 long best_distance = -1, d;
 int best = -1, i;

 for (i = 0; i < x_palette_ncells; i++)
 {
  if (x_palette_tried[i] || !x_palette_near_enough(&x_palette_cells[i], want))
   continue;
  if (x_palette_cell_taken_by_other(x_palette_cells[i].pixel, want))
   continue;
  d = x_palette_distance(&x_palette_cells[i], want);
  if (best < 0 || d < best_distance)
  {
   best = i;
   best_distance = d;
  }
 }
 return best;
}

/**
 * x_palette_share_cell - Take a read-only share of an existing cell.
 * @cmap: the colormap
 * @cell: the cell's colour
 * @want: the colour the entry asked for
 * @color: receives the pixel and colour on success
 *
 * Asking the server for exactly the colour a cell holds gives a share of a
 * read-only cell with that colour.  A writable cell of another client
 * cannot be shared, and the server then has no cell to give.
 *
 * Return: nonzero when the entry got a cell.
 */
static int x_palette_share_cell(Colormap cmap, const XColor *cell,
                                const XColor *want, XColor *color)
{
 XColor got = *cell;
 unsigned long pixel;

 got.flags = DoRed | DoGreen | DoBlue;
 if (!XAllocColor(WpeXInfo.display, cmap, &got))
  return 0;
 if (x_palette_cell_taken_by_other(got.pixel, want))
 {
  pixel = got.pixel;
  XFreeColors(WpeXInfo.display, cmap, &pixel, 1, 0);
  return 0;
 }
 *color = got;
 return 1;
}

/**
 * x_palette_alloc_nearest - Take the nearest existing cell of a full colormap.
 * @cmap: the colormap
 * @visual: the window's visual
 * @want: the colour the entry asked for
 * @color: receives the pixel and colour on success
 *
 * Level 2, as xterm and rxvt do: when another program filled the colormap,
 * the editor shows a colour very close to its own instead of ending, and
 * stays in the screen's colormap, so no colormap flash.
 *
 * Return: nonzero when the entry got a cell.
 */
static int x_palette_alloc_nearest(Colormap cmap, Visual *visual,
                                   const XColor *want, XColor *color)
{
 int i;

 if (!x_palette_read_cells(cmap, visual))
  return 0;
 while ((i = x_palette_nearest_cell(want)) >= 0)
 {
  if (x_palette_share_cell(cmap, &x_palette_cells[i], want, color))
   return 1;
  x_palette_tried[i] = 1;
 }
 return 0;
}

/**
 * x_palette_go_private - Move the editor to a colormap of its own.
 * @cmap: the full colormap the editor was allocating in
 *
 * Level 3: the default colormap holds nothing close to a colour the editor
 * needs.  The cells the editor already has move with it, at the same
 * pixels, and the rest of the new colormap is free for the colours still to
 * come.  The user is told once, because the editor's colours then show only
 * while its window has the colormap installed, as with -pcmap.
 *
 * Return: the new colormap.
 */
static Colormap x_palette_go_private(Colormap cmap)
{
 Colormap private_cmap;

 private_cmap = XCopyColormapAndFree(WpeXInfo.display, cmap);
 XSetWindowColormap(WpeXInfo.display, WpeXInfo.window, private_cmap);
 x_palette_cmap = private_cmap;
 x_palette_forget_cells();
 fprintf(stderr,
         "xwpe: the default colormap is full, using a private one (as -pcmap)\n");
 return private_cmap;
}

/**
 * x_palette_alloc_black - The last way an entry gets a pixel.
 * @idx: palette index, 0..15
 * @color: receives the screen's black
 *
 * Reached only when a private colormap is full too.  The editor keeps
 * running with that entry shown as black and says which colour it lost.
 */
static void x_palette_alloc_black(int idx, XColor *color)
{
 fprintf(stderr, "xwpe: no colour cell for \"%s\", showing it as black\n",
         WpeXColorNames[idx]);
 color->pixel = BlackPixel(WpeXInfo.display, WpeXInfo.screen);
 color->red = color->green = color->blue = 0;
}

/**
 * x_palette_alloc - Give a palette entry a colour cell, whatever is free.
 * @idx: palette index, 0..15
 * @cmap: the colormap; changed when the editor moves to a private one
 * @visual: the window's visual
 * @color: the colour asked for; receives the pixel and the colour given
 *
 * Tries the levels in order: the exact colour, the nearest existing cell,
 * a private colormap and the exact colour there.  A full colormap never
 * ends the editor.
 *
 * Return: the X_PALETTE_LEVEL_* that gave the cell.
 */
static int x_palette_alloc(int idx, Colormap *cmap, Visual *visual,
                           XColor *color)
{
 XColor want = *color;

 if (x_palette_alloc_exact(*cmap, visual, color))
  return X_PALETTE_LEVEL_EXACT;
 if (x_palette_alloc_nearest(*cmap, visual, &want, color))
  return X_PALETTE_LEVEL_NEAREST;
 if (x_palette_cmap == None)
 {
  *cmap = x_palette_go_private(*cmap);
  *color = want;
  if (x_palette_alloc_exact(*cmap, visual, color))
   return X_PALETTE_LEVEL_PRIVATE;
 }
 *color = want;
 if (x_palette_alloc_nearest(*cmap, visual, &want, color))
  return X_PALETTE_LEVEL_NEAREST;
 x_palette_alloc_black(idx, color);
 return X_PALETTE_LEVEL_BLACK;
}

/**
 * x_palette_alloc_trace - Say in $XWPE_UI_TRACE how an entry got its cell.
 * @idx: palette index, 0..15
 * @level: the X_PALETTE_LEVEL_* that gave it
 *
 * Someone whose colours look slightly off reads here which entries took a
 * nearby colour and whether the editor moved to a private colormap.
 * Nothing is written when the variable is not set.
 */
static void x_palette_alloc_trace(int idx, int level)
{
 wpe_ui_trace("palette alloc idx=%d level=%d", idx, level);
}

/**
 * x_palette_alloc_all - Give all 16 entries their cells.
 * @names: the colour name of each entry
 * @cmap: the colormap to start in
 * @visual: the window's visual
 */
static void x_palette_alloc_all(char *names[X_PALETTE_SIZE], Colormap cmap,
                                Visual *visual)
{
 XColor color;
 int loop, level;

 x_palette_assigned = 0;
 for (loop = 0; loop < X_PALETTE_SIZE; loop++)
 {
  x_palette_parse(loop, names[loop], cmap, &color);
  x_palette_requested[loop] = color;
  level = x_palette_alloc(loop, &cmap, visual, &color);
  WpeXInfo.colors[loop] = color.pixel;
  x_palette_record(loop, &color);
  x_palette_assigned = loop + 1;
  x_palette_alloc_trace(loop, level);
 }
 x_palette_forget_cells();
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXColorGet - Get color settings from the X resources.

    Parameters:
      xresdb       (In)  X resource database
      name_list    (In)  Name quark list (second element unset)
      class_list   (In)  Class quark list (second element unset)
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXColorGet(XrmDatabase xresdb, XrmQuark *name_list,
                  XrmQuark *class_list)
{
 char *names[X_PALETTE_SIZE];
 Colormap cmap;
 Visual *visual;
 int loop, depth;

 x_palette_resource_names(xresdb, name_list, class_list, names);
 depth = DisplayPlanes(WpeXInfo.display, WpeXInfo.screen);
 visual = DefaultVisual(WpeXInfo.display, WpeXInfo.screen);

 if (depth == 1)
 {
  /* Old code */
  /* Error message for depth of one removed */
  e_X_sw_color();
  WpeXInfo.colors[0] = BlackPixel(WpeXInfo.display, WpeXInfo.screen);
  WpeXInfo.colors[1] = WhitePixel(WpeXInfo.display, WpeXInfo.screen);
  for (loop = 0; loop < X_PALETTE_SIZE; loop++)
   x_palette_record_mono(loop, WpeXInfo.colors[loop]);
  x_render_route_choose(visual, depth);
  return ;
 }
 cmap = x_palette_choose_colormap(xresdb, name_list, class_list, visual);
 x_palette_alloc_all(names, cmap, visual);
 x_render_route_choose(visual, depth);
 return ;
}

/**
 * e_x_grid_of_pixels - The cells a window of a pixel size holds.
 * @pixel_w: @pixel_h: the window's size in pixels.
 * @cols: @rows: receive the whole cells that fit.
 *
 * The one place the editor turns pixels into cells on X11: at start, after
 * the window is mapped, and for every resize.
 */
void e_x_grid_of_pixels(int pixel_w, int pixel_h, int *cols, int *rows)
{
 *cols = pixel_w / WpeXInfo.font_width;
 *rows = pixel_h / WpeXInfo.font_height;
}

/**
 * WpeXTakeGrid - Give the grid owner the size of a window read from the
 * server, and make the window's size hints say what the grid really is.
 * @hints: the size hints of the window; their size follows the grid in use
 * (a grid the editor clamped or kept is not the window's size).
 * @pixel_w: @pixel_h: the window's size in pixels.
 */
static void WpeXTakeGrid(XSizeHints *hints, int pixel_w, int pixel_h)
{
 int cols, rows, old_cols, old_rows;

 e_x_grid_of_pixels(pixel_w, pixel_h, &cols, &rows);
 e_screen_take(cols, rows, &old_cols, &old_rows);
 hints->width = MAXSCOL * WpeXInfo.font_width;
 hints->height = MAXSLNS * WpeXInfo.font_height;
}

/**
 * WpeXClampGeometryToScreen - Keep a requested window inside the screen and
 * the grid's limits.
 * @hints: the window's requested size; changed in place to whole cells that
 * fit the screen.
 *
 * What the user gets: -geometry 30000x30000 starts the editor at the size of
 * the screen, and the editor says so, instead of the server refusing a
 * back buffer of that size and ending the program.
 */
static void WpeXClampGeometryToScreen(XSizeHints *hints)
{
 int screen_w = DisplayWidth(WpeXInfo.display, WpeXInfo.screen);
 int screen_h = DisplayHeight(WpeXInfo.display, WpeXInfo.screen);
 int asked_cols, asked_rows, cols, rows;

 e_x_grid_of_pixels(hints->width, hints->height, &asked_cols, &asked_rows);
 e_x_grid_of_pixels(hints->width < screen_w ? hints->width : screen_w,
                    hints->height < screen_h ? hints->height : screen_h,
                    &cols, &rows);
 wpe_grid_fit(&cols, &rows);
 if (cols == asked_cols && rows == asked_rows)
  return;
 hints->width = cols * WpeXInfo.font_width;
 hints->height = rows * WpeXInfo.font_height;
 if (asked_cols > cols || asked_rows > rows)
  wpe_grid_note_clamp(asked_cols, asked_rows, cols, rows);
}

/**
 * WpeXStartGrid - Make the first grid of the run from the window's hints.
 * @hints: the window's size hints.
 *
 * With no memory even for the usual 80 x 24 the program ends with a
 * sentence on standard error, before the window exists.
 */
static void WpeXStartGrid(XSizeHints *hints)
{
 int cols, rows;

 e_x_grid_of_pixels(hints->width, hints->height, &cols, &rows);
 if (e_screen_start(cols, rows) != 0)
 {
  fprintf(stderr, "xwpe: no memory for a screen of %d x %d\n",
          WPE_GRID_START_COLS, WPE_GRID_START_ROWS);
  exit(1);
 }
 hints->width = MAXSCOL * WpeXInfo.font_width;
 hints->height = MAXSLNS * WpeXInfo.font_height;
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXGeometryGet - Get geometry setting from the X resources.

    Parameters:
      xresdb       (In)  X resource database
      name_list    (In)  Name quark list (second element unset)
      class_list   (In)  Class quark list (second element unset)
      size_hints   (Out) Initial geometry of window
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXGeometryGet(XrmDatabase xresdb, XrmQuark *name_list,
                     XrmQuark *class_list, XSizeHints *size_hints)
{
 XrmRepresentation return_value;
 XrmValue xval;
 char geom_str[20];
 int grav;

 size_hints->flags = PResizeInc | PMinSize | PBaseSize;
 size_hints->height_inc = WpeXInfo.font_height;
 size_hints->width_inc = WpeXInfo.font_width;
 size_hints->min_width = size_hints->width_inc * 80;
 size_hints->min_height = size_hints->height_inc * 24;
 size_hints->base_width = size_hints->base_height = 0;
 name_list[1] = XrmStringToQuark("geometry");
 class_list[1] = XrmStringToQuark("Geometry");
 if (!XrmQGetResource(xresdb, name_list, class_list, &return_value, &xval))
 {
  xval.addr = NULL;
 }
 size_hints->x = size_hints->y = 0;
 /* Default to 80 columns and a number of lines to fill 3/4th of the screen */
 snprintf(geom_str, sizeof(geom_str), "80x%d", (3 *
         DisplayHeight(WpeXInfo.display, WpeXInfo.screen) / 4) /
         WpeXInfo.font_height);
 /* This doesn't correctly account for the title bar.  If someone could
   point me in the right direction for correcting this I'd be grateful. */
 if (XWMGeometry(WpeXInfo.display, WpeXInfo.screen, (char *)xval.addr,
                 geom_str, 4, size_hints, &size_hints->x, &size_hints->y,
                 &size_hints->width, &size_hints->height, &grav) &
     (XValue | YValue))
 {
  size_hints->flags |= PPosition;
 }
 WpeXClampGeometryToScreen(size_hints);
 WpeXStartGrid(size_hints);
 return ;
}

/**
 * WpeXAltSideGet - Read which Alt keys act as Alt from the xwpe*altSide
 * resource.
 * @xresdb: the resource database; @name_list, @class_list: the name and class
 * quark lists, whose second element this sets.
 *
 * What the user gets: "left" makes the left Alt or Option key the Alt of the
 * menus and chords while the right key types the characters of the layout;
 * "right" the reverse, "both" makes both act as Alt and "none" makes neither.
 * With no resource the default is "left" under libx11-compat (a Mac, where
 * the right Option key is how @, [ and { are typed) and "both" under a real
 * libX11 (Right Alt is Alt, as it always was; the keys that type those
 * characters are AltGr, which never carries Alt).  Anything else leaves the
 * default.
 */
static void WpeXAltSideGet(XrmDatabase xresdb, XrmQuark *name_list,
                           XrmQuark *class_list)
{
 XrmRepresentation return_value;
 XrmValue xval;

 if (e_x_shim_gives_option_sides())
  e_x_im_set_alt_sides(E_X_ALT_LEFT);
 else
  e_x_im_set_alt_sides(E_X_ALT_BOTH);
 name_list[1] = XrmStringToQuark("altSide");
 class_list[1] = XrmStringToQuark("AltSide");
 if (XrmQGetResource(xresdb, name_list, class_list, &return_value, &xval))
 {
  if (WpeStrccmp((char *)xval.addr, "left") == 0)
   e_x_im_set_alt_sides(E_X_ALT_LEFT);
  else if (WpeStrccmp((char *)xval.addr, "right") == 0)
   e_x_im_set_alt_sides(E_X_ALT_RIGHT);
  else if (WpeStrccmp((char *)xval.addr, "both") == 0)
   e_x_im_set_alt_sides(E_X_ALT_BOTH);
  else if (WpeStrccmp((char *)xval.addr, "none") == 0)
   e_x_im_set_alt_sides(E_X_ALT_NONE);
 }
 wpe_ui_trace("x11 alt side %d", e_x_im_alt_sides());
}

/* How the Alt modifier was chosen, for the trace line. */
#define E_X_ALT_HOW_RESOURCE "resource"
#define E_X_ALT_HOW_SERVER "server"
#define E_X_ALT_HOW_DEFAULT "default"

/* The modifiers a server can carry Alt on: Mod1 to Mod5, in the order of the
   rows of XGetModifierMapping after Shift, Lock and Control. */
#define E_X_FIRST_ALT_ROW 3
#define E_X_ALT_ROWS 5

/** The names of the keysyms that stand for Alt, best first: a real Alt before
    a Meta.  Looked up by name, as the key table (we_keymap.c) owns the XK_
    constants. */
static const char *const e_x_alt_keysyms[] =
 { "Alt_L", "Alt_R", "Meta_L", "Meta_R" };
#define E_X_ALT_KEYSYMS \
 ((int)(sizeof e_x_alt_keysyms / sizeof e_x_alt_keysyms[0]))

/**
 * x_alt_mask_name - The name of the modifier a mask stands for ("mod1" ..
 * "mod5"), for the trace; "none" for any other value.
 * @mask: one of Mod1Mask .. Mod5Mask.
 */
static const char *x_alt_mask_name(unsigned int mask)
{
 switch (mask)
 {
  case Mod1Mask: return "mod1";
  case Mod2Mask: return "mod2";
  case Mod3Mask: return "mod3";
  case Mod4Mask: return "mod4";
  case Mod5Mask: return "mod5";
  default: return "none";
 }
}

/**
 * e_x_key_sym - The unshifted symbol of a key in one of the user's layouts.
 * @code: the key.
 * @layout: the layout, from 0.
 *
 * What the user gets is that Ctrl-S is Save on a keyboard whose current
 * layout has no Latin letters.  Built without XKBlib.h it reads the core
 * keyboard map, which has the first two layouts.
 * Return: the symbol, or NoSymbol when the key has none in that layout or the
 * X server is gone (the map may have to be asked for).
 */
KeySym e_x_key_sym(KeyCode code, int layout)
{
 if (!e_x_conn_usable("the event queue"))
  return NoSymbol;
#ifdef HAVE_X11_XKBLIB_H
 return XkbKeycodeToKeysym(WpeXInfo.display, code, layout, 0);
#else
 if (layout >= E_X_CORE_LAYOUTS)
  return NoSymbol;
 return XKeycodeToKeysym(WpeXInfo.display, code, layout * E_X_CORE_LEVELS);
#endif
}

/**
 * x_ask_detectable_repeat - Ask that a held key gives presses with no
 * releases between them, so a repeat is told from a new press by the release.
 *
 * Where the server refuses, or the build has no XKBlib.h to ask with, the
 * release and press of one repeat carry the same time and that tells them
 * (e_x_note_key_release).
 */
static void x_ask_detectable_repeat(void)
{
#ifdef HAVE_X11_XKBLIB_H
 Bool detectable;

 XkbSetDetectableAutoRepeat(WpeXInfo.display, True, &detectable);
#endif
}

/**
 * x_alt_row_carries - Tell whether one modifier of the server holds a key
 * that makes @want.
 * @map: the server's modifier map.
 * @row: the modifier's row in the map (Mod1 is row 3).
 * @want: the keysym looked for.
 */
static int x_alt_row_carries(XModifierKeymap *map, int row, KeySym want)
{
 int i;
 KeyCode code;

 for (i = 0; i < map->max_keypermod; i++)
 {
  code = map->modifiermap[row * map->max_keypermod + i];
  if (code != 0 && e_x_key_sym(code, 0) == want)
   return 1;
 }
 return 0;
}

/**
 * x_alt_mask_from_server - Find which modifier the X server carries Alt on.
 *
 * Asks the server's modifier map for the modifier that holds Alt_L, then
 * Alt_R, then Meta_L, then Meta_R.  What the user gets is that the Alt menus
 * and Alt-F5 work on any X server without a resource: Mod1 on Linux, and
 * whatever XQuartz or libx11-compat on macOS maps the Option key to.
 *
 * Return: the Mod1Mask .. Mod5Mask bit, or 0 when no modifier carries Alt or
 * Meta (or the map cannot be read).
 */
static unsigned int x_alt_mask_from_server(void)
{
 XModifierKeymap *map = XGetModifierMapping(WpeXInfo.display);
 unsigned int found = 0;
 int k, r;

 if (map == NULL)
  return 0;
 for (k = 0; k < E_X_ALT_KEYSYMS && found == 0; k++)
 {
  for (r = 0; r < E_X_ALT_ROWS && found == 0; r++)
  {
   if (x_alt_row_carries(map, E_X_FIRST_ALT_ROW + r,
                         XStringToKeysym(e_x_alt_keysyms[k])))
    found = Mod1Mask << r;
  }
 }
 XFreeModifiermap(map);
 return found;
}

/**
 * x_alt_mask_from_resource - Read the xwpe.altMask resource ("mod1" ..
 * "mod5").
 * @xresdb: the X resource database.
 * @name_list: name quarks, second element free for this call.
 * @class_list: class quarks, second element free for this call.
 *
 * Return: the Mod1Mask .. Mod5Mask bit it names, or 0 when it is not set or
 * names nothing valid.
 */
static unsigned int x_alt_mask_from_resource(XrmDatabase xresdb,
                                             XrmQuark *name_list,
                                             XrmQuark *class_list)
{
 XrmRepresentation return_value;
 XrmValue xval;
 const char *p;
 int n;

 name_list[1] = XrmStringToQuark("altMask");
 class_list[1] = XrmStringToQuark("AltMask");
 if (!XrmQGetResource(xresdb, name_list, class_list, &return_value, &xval))
  return 0;
 if (WpeStrnccmp((char *)xval.addr, "mod", 3) != 0)
  return 0;
 /* Accept both "modN" (X11 convention) and "mod N" (a legacy spelling the
    historical parser at xval.addr[4] silently required): scan past the
    "mod" prefix and any whitespace to find the digit. */
 p = (const char *)xval.addr + 3;
 while (*p == ' ' || *p == '\t') p++;
 n = *p - '0';
 if (n < 1 || n > E_X_ALT_ROWS)
  return 0;
 return Mod1Mask << (n - 1);
}

/**
 * x_option_hint_arm - Say to the input owner whether the Option hint is due.
 * @how: how the Alt modifier was chosen.
 *
 * What the user gets: on XQuartz, where no resource and no server modifier
 * names Alt (the Option key is not Alt until XQuartz is told so), the editor
 * explains it once.  The decision is the owner's (e_x_im_option_hint_arm).
 */
static void x_option_hint_arm(const char *how)
{
 int alt_bound = strcmp(how, E_X_ALT_HOW_DEFAULT) != 0;

 e_x_im_option_hint_arm(ServerVendor(WpeXInfo.display),
                        DisplayString(WpeXInfo.display), alt_bound);
 wpe_ui_trace("x11 option hint %s",
              e_x_im_option_hint_armed() ? "armed" : "off");
}

/**
 * x_alt_mask_choose - Settle the modifier the editor takes as Alt.
 * @xresdb: the X resource database.
 * @name_list: name quarks, second element free for this call.
 * @class_list: class quarks, second element free for this call.
 *
 * The xwpe.altMask resource wins when set; else the server's own modifier map
 * says; else the platform default stands.  The choice is named in
 * $XWPE_UI_TRACE as "x11 alt mask <name> (<how>)".  The result is in
 * WpeXInfo.altmask.
 */
static void x_alt_mask_choose(XrmDatabase xresdb, XrmQuark *name_list,
                              XrmQuark *class_list)
{
 const char *how = E_X_ALT_HOW_RESOURCE;
 unsigned int mask = x_alt_mask_from_resource(xresdb, name_list, class_list);

 if (mask == 0)
 {
  how = E_X_ALT_HOW_SERVER;
  mask = x_alt_mask_from_server();
 }
 if (mask == 0)
 {
  how = E_X_ALT_HOW_DEFAULT;
  mask = WPE_X11_DEFAULT_ALTMASK;
 }
 WpeXInfo.altmask = mask;
 wpe_ui_trace("x11 alt mask %s (%s)", x_alt_mask_name(mask), how);
 x_option_hint_arm(how);
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXOptionsGet - Get miscellaneous options from the X resources, and the
  Alt modifier from the resource or the server (x_alt_mask_choose).

    Parameters:
      xresdb       (In)  X resource database
      name_list    (In)  Name quark list (second element unset)
      class_list   (In)  Class quark list (second element unset)
      iconic       (Out) Initial mode to start program in
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXOptionsGet(XrmDatabase xresdb, XrmQuark *name_list,
                    XrmQuark *class_list, int *iconic)
{
 XrmRepresentation return_value;
 XrmValue xval;

 x_alt_mask_choose(xresdb, name_list, class_list);
 WpeXAltSideGet(xresdb, name_list, class_list);
 *iconic = NormalState;
 name_list[1] = XrmStringToQuark("iconic");
 class_list[1] = XrmStringToQuark("Iconic");
 if (XrmQGetResource(xresdb, name_list, class_list, &return_value, &xval))
 {
  if (WpeStrccmp((char *)xval.addr, "on") == 0)
  {
   *iconic = IconicState;
  }
 }
}

/* The file in the home folder that holds the user's X resources. */
#define WPE_XDEFAULTS_FILE ".Xdefaults"

/* The noun of a refusal; the resources are left out and nothing is said. */
#define WPE_XDEFAULTS_WHAT "X resources file"

/* The directive of an X resources file that names another file. */
#define WPE_XDEFAULTS_INCLUDE "#include"
/* The character that starts a comment line of an X resources file. */
#define WPE_XDEFAULTS_COMMENT '!'

/**
 * WpeXDefaultsSkipIncludes - Turn each "#include" line of a resources text
 * into a comment.
 * @text: the file's text, changed in place.
 *
 * Xlib opens an included file by a name relative to the working folder when
 * it is given text rather than a file, and by its own plain open, which waits
 * on a pipe.  The directive is therefore not followed: the resources written
 * in ~/.Xdefaults itself are all the editor reads from it.
 */
static void WpeXDefaultsSkipIncludes(char *text)
{
 char *line = text;

 while (*line != '\0')
 {
  char *start = line + strspn(line, " \t");

  if (strncmp(start, WPE_XDEFAULTS_INCLUDE, strlen(WPE_XDEFAULTS_INCLUDE)) == 0)
   *start = WPE_XDEFAULTS_COMMENT;
  line = strchr(line, '\n');
  if (line == NULL)
   break;
  line++;
 }
}

/**
 * WpeXDefaultsFromFile - The X resources a file holds.
 * @path: the user's resources file.
 *
 * The file is judged before it is read, so a name that holds a pipe or a
 * terminal gives no resources and does not stop the window from opening.
 * An "#include" line is not followed (see WpeXDefaultsSkipIncludes).
 * Return: the resource database (the caller owns it), or NULL when the file
 * cannot be read.
 */
static XrmDatabase WpeXDefaultsFromFile(const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG(WPE_XDEFAULTS_WHAT);
 WpeReadOutcome o;
 XrmDatabase db;
 size_t len;
 char *text = wpe_read_text(path, &ask, &len, &o);

 if (text == NULL)
  return NULL;
 WpeXDefaultsSkipIncludes(text);
 db = XrmGetStringDatabase(text);
 free(text);
 return db;
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXDefaults - Gets the X default resources.

    Returns: X resource database
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
XrmDatabase WpeXDefaults()
{
 char *s;
 char home[WPE_PATH_SIZE], path[WPE_PATH_SIZE];

 s = XResourceManagerString(WpeXInfo.display);
 if (s)
 {
  return XrmGetStringDatabase(s);
 }
 /* The user's home as the editor knows it everywhere (we_places.c): $HOME,
    else the password file's entry. */
 if (wpe_user_home(home, sizeof home) != 0)
  return NULL;
 if (wpe_path_join(path, sizeof path, home, WPE_XDEFAULTS_FILE) != 0)
  return NULL;
 return WpeXDefaultsFromFile(path);
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXGCSetup - Sets up the graphic context with appropriate font, line, etc.
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXGCSetup()
{
 XGCValues values;
 static char dash_list[2] = {  12,  24  };
   
 WpeXInfo.gc = XCreateGC(WpeXInfo.display, WpeXInfo.window, 0, &values);
 if (WpeXInfo.font)
  XSetFont(WpeXInfo.display, WpeXInfo.gc, WpeXInfo.font->fid);
 XSetForeground(WpeXInfo.display, WpeXInfo.gc,
   BlackPixel(WpeXInfo.display, WpeXInfo.screen));
 XSetLineAttributes(WpeXInfo.display, WpeXInfo.gc, /*line width*/ 1,
   /*line style*/ LineSolid, /*cap style*/ CapRound,
   /*join style*/ JoinRound);
 XSetDashes(WpeXInfo.display, WpeXInfo.gc, /*dash offset*/ 0, dash_list,
   /*dash list length*/ 2);
 return ;
}

/* The line the owner of the connection writes about a call it refused, one
   line per call, naming what it refused in the user's words. */
#define E_X_CONN_REFUSED "x11 refused %s after the loss"

/**
 * e_x_conn_lost - The connection to the X server broke: say so once.
 *
 * Called from Xlib's I/O error handler and from nowhere else.  The window is
 * gone, so from here on no call of the editor's reaches the server: every
 * owner asks e_x_conn_usable first.  The end is asked for, not run, because
 * Xlib forbids work from inside its handler; the editor does it at its next
 * wait.  On a libX11 without an exit handler that may return (before 1.7) the
 * end runs here, the platform's own forced divergence.
 */
void e_x_conn_lost(void)
{
 if (WpeXInfo.lost)
  return;
 WpeXInfo.lost = 1;
 e_display_lost("the X server", "connection broken");
#ifndef HAVE_XSETIOERROREXITHANDLER
 e_display_lost_exit();
#endif
}

/**
 * e_x_conn_usable - May this call still reach the X server?
 * @what: the call, in the user's words ("the refresh", "the pointer grab").
 *
 * What the user gets: a server that crashed, a session that ended or a
 * connection that was cut costs no work that was saved, and the editor ends
 * the way it ends on SIGHUP.  Every owner of an X call asks here first, so
 * nothing reaches libX11's extensions, Xft, cairo or pango after the loss,
 * and what was refused is named in $XWPE_UI_TRACE, one line per refused call.
 *
 * Every refusal writes its line, and not only the first of a name: the same
 * name is refused on more than one path (the end of a drag refuses a refresh,
 * and the key reader that runs after it refuses another), so the order and
 * the number of the lines are what tell one path from the next, and a row
 * that loses the server inside a drag asserts both.  What keeps the volume
 * down is not a count of names here but the silent predicate the loops and
 * the stages of a remake ask instead (e_x_conn_step_usable): a paint storm
 * after the loss writes no line a cell.
 *
 * Return: 1 while the server is there, 0 once it is gone.
 */
int e_x_conn_usable(const char *what)
{
 if (!WpeXInfo.lost)
  return 1;
 wpe_ui_trace(E_X_CONN_REFUSED, what);
 return 0;
}

/**
 * e_x_conn_step_usable - May a step in the middle of a call still reach the
 * server?
 *
 * Xlib runs e_x_io_error inside whichever of the editor's calls flushed or
 * waited for a reply, and that call then goes on: a loop over cells, windows
 * or rectangles would keep putting one request per step on a wire that is
 * gone.  The long loops and the multi-step remakes ask this instead of the
 * traced e_x_conn_usable, so a paint storm after the loss costs no trace line
 * per cell ($XWPE_UI_TRACE opens its file for every line it writes).  The one
 * call inside which Xlib found the loss cannot be guarded by anyone: it is
 * already running, and only its next step is refused.
 *
 * Return: 1 while the server is there, 0 once it is gone.
 */
int e_x_conn_step_usable(void)
{
 return !WpeXInfo.lost;
}

/**
 * e_x_io_error - Xlib's handler for a connection to the X server that broke.
 * @display: the display that broke (unused).
 *
 * The X server crashed, the session ended or the connection was cut: the
 * window is gone.  The editor then saves the windows with unsaved changes to
 * .ESV files and exits with code 1, as it does when its terminal is closed;
 * Xlib's own handler would have exited at once and lost the text.  The work
 * is the connection owner's (e_x_conn_lost).
 * Return: 0 (Xlib then calls the exit handler).
 */
static int e_x_io_error(Display *display)
{
 (void)display;
 e_x_conn_lost();
 return 0;
}

#ifdef HAVE_XSETIOERROREXITHANDLER
/**
 * e_x_io_exit - Xlib's exit handler after a broken connection: let it return.
 * @display: the display that broke (unused).
 * @user_data: unused.
 *
 * Returning leaves the process running, so the editor can save the user's
 * work on its own thread before it exits; Xlib calls here once.  What keeps
 * the editor's later calls off the broken connection is the owner's own flag
 * (e_x_conn_usable), not a property of this libX11: dropping requests after
 * the I/O error handler returned is what one version does, and the editor
 * does not rest on it.
 */
static void e_x_io_exit(Display *display, void *user_data)
{
 (void)display;
 (void)user_data;
}
#endif

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXInit - Initializes the X display.

    Parameters:
      argc         (In & Out) Argument count
      argv         (In & Out) Argument values
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXInit(int *argc, char **argv)
{
 XrmDatabase xres = 0;
 XrmQuark class_list[3];
 XrmQuark name_list[3];
 XrmRepresentation return_value;
 XrmValue xval;
 XWMHints wm_hints;
 XClassHint class_hint;
 XSizeHints size_hints;
 Atom *atom_list, *new_atom_list;
 int atom_num, cursor_num;
 char *window_name;
 char *display_name;

 XrmInitialize();
 if (WpeIsProg())
 {
  window_name = "Window Programming Environment";
  class_hint.res_name = "xwpe";
 }
 else
 {
  window_name = "Window Editor";
  class_hint.res_name = "xwe";
 }
 class_hint.res_class = "Xwpe";
 XrmParseCommand(&xres, WpeXOptionTable, OPTION_TABLE_SIZE,
   class_hint.res_name, argc, argv);
 class_list[0] = XrmStringToQuark(class_hint.res_class);
 name_list[0] = XrmStringToQuark(class_hint.res_name);
 /* The second class quark is set to "display" since it doesn't matter */
 name_list[1] = class_list[1] = XrmStringToQuark("display");
 name_list[2] = class_list[2] = NULLQUARK;
 if (XrmQGetResource(xres, name_list, class_list, &return_value, &xval))
 {
  display_name = (char *)xval.addr;
 }
 else
 {
  display_name = NULL;
 }
 /* Cairo+Pango (and fontconfig) spawn worker threads.  Xlib is not
    thread-safe unless XInitThreads() is called BEFORE any other Xlib
    function: without it the X request/event buffers corrupt intermittently,
    which shows up as either a crash deep in libX11 (_XEventsQueued during a
    cairo_fill) or a hung, all-black window.  Must precede XOpenDisplay. */
 XInitThreads();
 if ((WpeXInfo.display = XOpenDisplay(display_name)) == NULL)
 {
  fprintf(stderr, "Xwpe: unable to open display \"%s\", exiting ...\n",
    XDisplayName(display_name));
  exit(-1);
 }
 /* What the editor starts (the xterm of File > Shell, the user's own program)
    opens its windows beside the editor's, on the server -display named. */
 if (display_name)
  (void)setenv("DISPLAY", DisplayString(WpeXInfo.display), 1);
 x_ask_detectable_repeat();
 XSetIOErrorHandler(e_x_io_error);
#ifdef HAVE_XSETIOERROREXITHANDLER
 XSetIOErrorExitHandler(WpeXInfo.display, e_x_io_exit, NULL);
#endif
 x_atoms_ask();
 WpeXInfo.screen = DefaultScreen(WpeXInfo.display);
 XrmCombineDatabase(WpeXDefaults(), &xres, False);
 WpeXFontGet(xres, name_list, class_list);
 WpeXGeometryGet(xres, name_list, class_list, &size_hints);
 WpeXOptionsGet(xres, name_list, class_list, &wm_hints.initial_state);

 WpeXInfo.window = XCreateSimpleWindow(WpeXInfo.display,
   RootWindow(WpeXInfo.display, WpeXInfo.screen), size_hints.x, size_hints.y,
   size_hints.width, size_hints.height, 4,
   BlackPixel(WpeXInfo.display, WpeXInfo.screen),
   BlackPixel(WpeXInfo.display, WpeXInfo.screen));
 { XSetWindowAttributes wa;
   wa.bit_gravity = StaticGravity;
   XChangeWindowAttributes(WpeXInfo.display, WpeXInfo.window,
     CWBitGravity, &wa);
 }

 WpeXColorGet(xres, name_list, class_list);
 XrmDestroyDatabase(xres);

 wm_hints.flags = InputHint | StateHint | WindowGroupHint; /*  make it serve the window */
 wm_hints.input = True;                  /*  right from start */
 wm_hints.window_group = WpeXInfo.window;
 
 XmbSetWMProperties(WpeXInfo.display, WpeXInfo.window, window_name,
   class_hint.res_name, argv, *argc, &size_hints, &wm_hints, &class_hint);
 /* XmbSetWMProperties silently drops WM_NAME/WM_ICON_NAME when the libX11
    locale module is incomplete (observed with the Homebrew libX11 on macOS,
    where xprop shows everything except WM_NAME).  Always set the legacy
    STRING properties and the EWMH UTF8_STRING properties directly so the
    title is discoverable by xdotool/wmctrl and modern window managers. */
 XStoreName(WpeXInfo.display, WpeXInfo.window, window_name);
 XSetIconName(WpeXInfo.display, WpeXInfo.window, window_name);
 {
  Atom net_wm_name      = XInternAtom(WpeXInfo.display, "_NET_WM_NAME", False);
  Atom net_wm_icon_name = XInternAtom(WpeXInfo.display, "_NET_WM_ICON_NAME", False);
  Atom utf8             = XInternAtom(WpeXInfo.display, "UTF8_STRING", False);
  XChangeProperty(WpeXInfo.display, WpeXInfo.window, net_wm_name, utf8, 8,
    PropModeReplace, (unsigned char *)window_name, strlen(window_name));
  XChangeProperty(WpeXInfo.display, WpeXInfo.window, net_wm_icon_name, utf8, 8,
    PropModeReplace, (unsigned char *)window_name, strlen(window_name));
 }
 XSelectInput(WpeXInfo.display, WpeXInfo.window, ExposureMask |
   KeyPressMask | ButtonPressMask | ButtonReleaseMask |
   Button1MotionMask | StructureNotifyMask | FocusChangeMask |
   KeyReleaseMask | PropertyChangeMask);

 if(!XGetWMProtocols(WpeXInfo.display, WpeXInfo.window, &atom_list, &atom_num))
 {
  atom_num = 0;
 }
 new_atom_list = WpeMalloc((atom_num + 1) * sizeof(Atom));
 if (atom_list != NULL)
 {
  memcpy(new_atom_list, atom_list, atom_num * sizeof(Atom));
 }
 if (atom_num) XFree(atom_list);
 new_atom_list[atom_num] = WpeXInfo.delete_atom =
   XInternAtom(WpeXInfo.display, "WM_DELETE_WINDOW", False);
 WpeXInfo.protocol_atom = XInternAtom(WpeXInfo.display, "WM_PROTOCOLS", False);
 XSetWMProtocols(WpeXInfo.display, WpeXInfo.window, new_atom_list,
   atom_num + 1);
 WpeFree(new_atom_list);

 WpeXInfo.selection_atom = XInternAtom(WpeXInfo.display, "PRIMARY", False);
 WpeXInfo.clipboard_atom = XInternAtom(WpeXInfo.display, "CLIPBOARD", False);
 WpeXInfo.text_atom = XInternAtom(WpeXInfo.display, "STRING", False);
 WpeXInfo.utf8_atom = XInternAtom(WpeXInfo.display, "UTF8_STRING", False);
 WpeXInfo.targets_atom = XInternAtom(WpeXInfo.display, "TARGETS", False);
 WpeXInfo.incr_atom = XInternAtom(WpeXInfo.display, "INCR", False);
 WpeXInfo.property_atom = XInternAtom(WpeXInfo.display, "XWPE_SELECTION", False);
 WpeXInfo.selection = NULL;
 WpeXGCSetup();

#ifdef HAVE_XFT
 /* Initialize XftColor array from the allocated X11 colors */
 if (WpeXInfo.xftfont)
 {
  Colormap cmap = e_x_palette_colormap();
  int ci;
  for (ci = 0; ci < X_PALETTE_SIZE; ci++)
  {
   unsigned short wide[3];
   e_x_palette_rgb16(ci, wide);
   {
    XRenderColor rc;
    rc.red = wide[0];
    rc.green = wide[1];
    rc.blue = wide[2];
    rc.alpha = 0xffff;
    XftColorAllocValue(WpeXInfo.display,
      DefaultVisual(WpeXInfo.display, WpeXInfo.screen),
      cmap, &rc, &WpeXInfo.xftcolors[ci]);
   }
  }
  /* LSP semantic-token truecolor slots occupy xftcolors[16 + slot]: a
     foreground index >= 16 from the renderer selects the exact 24-bit colour
     (e.g. method -> orange) that the 16-colour palette cannot express. */
  for (ci = 0; ci < LSP_SEM_TC_MAX; ci++)
  {
   int r, g, b;
   XRenderColor rc;
   if (!e_lsp_sem_slot_rgb(ci, &r, &g, &b))
    break;
   rc.red   = r * 257;     /* 0..255 -> 0..65535 */
   rc.green = g * 257;
   rc.blue  = b * 257;
   rc.alpha = 0xffff;
   XftColorAllocValue(WpeXInfo.display,
     DefaultVisual(WpeXInfo.display, WpeXInfo.screen),
     cmap, &rc, &WpeXInfo.xftcolors[16 + ci]);
  }
 }
#endif

 {
#include "icons/xwpe_icon_data.h"
  Atom net_wm_icon = XInternAtom(WpeXInfo.display, "_NET_WM_ICON", False);
  XChangeProperty(WpeXInfo.display, WpeXInfo.window, net_wm_icon,
    XA_CARDINAL, 32, PropModeReplace,
    (unsigned char *)xwpe_icon_data,
    sizeof(xwpe_icon_data) / sizeof(xwpe_icon_data[0]));
 }

 XMapWindow(WpeXInfo.display, WpeXInfo.window);

 /* The input method exists before the first key, so a dead key typed first
    keeps its accent. */
 e_x_im_open(WpeXInfo.display, WpeXInfo.window);

#ifdef HAVE_XFT
 /* The glyph surface follows the back buffer through its owner, also when the
    buffer first appears later (a font change finding Xft where the start did
    not). */
 e_x_backbuf_hooks_add(e_x_xftdraw_release, e_x_xftdraw_rewrap);
 /* Create the back buffer (after XMapWindow so window exists).  With no Xft
    font there is none: the editor draws with the core font on the window. */
 if (WpeXInfo.xftfont)
 {
  /* Size the initial cell grid from the MAPPED window rather than the requested
     size_hints.  Under libx11-compat on a HiDPI backing the top-level window is
     promoted to physical pixels at map time, so the real window is larger than
     what was requested (e.g. 3040x1728 vs 1520x864).  xwpe normally corrects
     MAXSCOL/MAXSLNS from that size only when it processes the post-map
     ConfigureNotify in its event loop -- but main() draws the initial File
     Manager before the event loop runs, so the first dialog would be laid out
     with the stale requested grid (MAXSCOL=80) and be the wrong size.  Reading
     the actual geometry here yields the same grid the ConfigureNotify handler
     would compute (MAXSCOL=160), so the first dialog matches later ones and the
     back buffer below is allocated at the correct size.  On a non-HiDPI host
     XGetWindowAttributes returns the requested size, leaving this a no-op. */
  {
   XWindowAttributes wattr;
   if (XGetWindowAttributes(WpeXInfo.display, WpeXInfo.window, &wattr) &&
       wattr.width > 0 && wattr.height > 0)
    WpeXTakeGrid(&size_hints, wattr.width, wattr.height);
  }
  e_x_backbuf_remake(size_hints.width, size_hints.height, 0,
    e_x_blank_pixel());
#ifdef HAVE_CAIRO
  wpe_render_cairo_init();
  /* cr_init_pango_font() may have overwritten WpeXInfo.font_width/height
     with Pango's actual rendered metrics, which can differ from the seed
     core/Xft values used by WpeXGeometryGet to compute MAXSCOL/MAXSLNS.
     Refit the cell grid to the existing window so the first frame -- and
     in particular any dialog laid out before the first ConfigureNotify --
     uses cell counts that match the chrome we are about to draw. */
  {
   XWindowAttributes wattr;
   int fit_w = size_hints.width, fit_h = size_hints.height;
   int old_w = size_hints.width, old_h = size_hints.height;
   if (XGetWindowAttributes(WpeXInfo.display, WpeXInfo.window, &wattr) &&
       wattr.width > 0 && wattr.height > 0)
   {
    fit_w = wattr.width;
    fit_h = wattr.height;
   }
   WpeXTakeGrid(&size_hints, fit_w, fit_h);
   /* wpe_render_cairo_init() sized the back buffer and cairo surface to the
      pre-refit grid.  When the refit enlarged it (HiDPI physical promotion),
      grow the render backing to match now, mirroring the ConfigureNotify
      handler, so the first dialog is not clipped to the stale surface. */
   if ((size_hints.width != old_w || size_hints.height != old_h) &&
       WpeRender.resize)
    WpeRender.resize(size_hints.width, size_hints.height);
  }
#endif
 }
#endif

 for (cursor_num = WpeEditingShape; cursor_num < WpeLastShape; cursor_num++)
 {
  WpeXMouseCursor[cursor_num] =
    XCreateFontCursor(WpeXInfo.display, WpeXMouseDefault[cursor_num]);
 }
 XDefineCursor(WpeXInfo.display, WpeXInfo.window,
   WpeXMouseCursor[WpeEditingShape]);
 WpeXInfo.shape_list[0] = WpeXInfo.shape_list[1] = WpeEditingShape;

 /* Copied with little change since I haven't had the time to look into
   what it does */
 (*e_u_screen_reset)();

 e_abs_refr();
 /* end of untouched section */

 /* Opt in to libx11-compat's live-resize reflow: during a macOS modal resize
    drag it invokes our hook on each tick so the editor reflows and paints real
    content into the grown area instead of a guessed fill.  Weak-linked, so this
    is a no-op under a real libX11.  Registered here, once, after the window,
    font metrics, back buffer and initial grid are all set up. */
 e_x_register_live_resize();

 /* Which Option keys the shim gives as Alt is told once, after the resource
    that says so was read. */
 e_x_tell_shim_alt_sides();

 return;
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXMouseChangeShape - Changes the mouse pointer to a different shape.

    Parameters:
      new_shape    (In) new shape of the mouse pointer
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXMouseChangeShape(WpeMouseShape new_shape)
{
 WpeXInfo.shape_list[1] = WpeXInfo.shape_list[0];
 WpeXInfo.shape_list[0] = new_shape;
 XDefineCursor(WpeXInfo.display, WpeXInfo.window, WpeXMouseCursor[new_shape]);
 XFlush(WpeXInfo.display);
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  WpeXMouseRestoreShape - Restores the mouse pointer to the previous shape.
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
void WpeXMouseRestoreShape()
{
 WpeXInfo.shape_list[0] = WpeXInfo.shape_list[1];
 WpeXInfo.shape_list[1] = WpeEditingShape;
 XDefineCursor(WpeXInfo.display, WpeXInfo.window,
   WpeXMouseCursor[WpeXInfo.shape_list[0]]);
}

#endif

