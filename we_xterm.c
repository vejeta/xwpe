/* we_xterm.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#ifndef NO_XWINDOWS

#include "edit.h"
#include "we_render.h"
#include "we_fdloop.h"
#include "we_childsig.h"
#include "we_cancel.h"
#include "we_clip.h"
#include "we_compose.h"
#include "we_fmt.h"
#include "we_keymap.h"
#include "we_layout.h"
#include "we_rundir.h"
#include "we_startplan.h"
#include <X11/Xatom.h>
#include <poll.h>

/* partial conversion in place */
#include "WeXterm.h"
#include "we_xbackbuf.h"
#include "we_xim.h"
#include "we_endwork.h"
#include "we_paint.h"

/* The display's own flushes (expose, frame, backbuffer copies) show what is
   already on the screen: they are not content and are not asked of the
   owner (we_paint.h). */
#undef e_refresh
#define e_refresh() (*e_u_refresh)()

#ifndef XWPE_DLL
#define WpeDllInit WpeXtermInit
#endif

int fk_show_cursor(void);
void e_x_screen_reset(void);
int e_x_getch(void);
int fk_x_mouse(int *g);
int fk_x_grab_pointer(int on);
static EHoldWake fk_x_hold_wait(int bound_ms);
static EHoldLetGo fk_x_hold_let_go(int button, int g[]);
int e_x_refresh(void);
int fk_x_locate(int x, int y);
int fk_x_cursor(int x);
int fk_x_cursor_shown(void);
int e_x_sys_ini(void);
int e_x_sys_end(void);
int fk_x_putchar(int c);
int e_x_system(struct WpeStartPlan *plan);
int x_bioskey(void);
static int e_clip_x_set(const char *utf8, int len);
static char *e_clip_x_get(int *len);
static void e_x_serve_display(void);
static void e_x_repaint_resized(void);
static void e_x_focus_editor(void);
static void e_x_raise_editor(void);
static void e_x_key_facts(WpeKeyFacts *facts);
int e_x_repaint_desk(FENSTER *f);
void e_setlastpic(PIC *pic);
int e_make_xr_rahmen(int xa, int ya, int xe, int ye, int sw);
int e_x_kbhit(void);
static int e_x_key_take(int want);
static int e_x_take_noted_resize(void);
static int e_x_type_ahead_drop(int *pasted);
static void e_x_type_ahead_settle(void);
static int e_x_typed_take(int *key);
static int e_x_take_press(int *key);
static unsigned long e_x_key_hold(int key);
static void e_x_settle_output(void);

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xos.h>

#include <X11/keysym.h>
#include <X11/cursorfont.h>

#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef HAVE_XFT
#include <X11/Xft/Xft.h>
#include <fontconfig/fontconfig.h>
#include <wchar.h>

/* Font cache for fallback fonts (same pattern as st) */
typedef struct {
 XftFont *font;
 int flags;
 long unicodep;
} Fontcache;
static Fontcache *frc = NULL;
static int frclen = 0, frccap = 0;

/* Forward declarations for Xft helper functions */
static XftFont *e_xft_fallback_font(int rune);
#endif


#ifndef NEWSTYLE
#define NOXCACHE
#endif

#define BUFSIZE 80


/*  global constants  */

/*  for TextSchirm (text screen)   */

int old_cursor_x = 0, old_cursor_y = 0, cur_on = 1;
extern PIC *e_X_l_pic;

extern struct mouse e_mouse;

/* Real X11 teardown at exit, installed as WpeDisplayEnd (X11 used to leave it
   as WpeNullFunction, so nothing was released).  XCloseDisplay reclaims the
   server-side resources (window, GC, Pixmap, core font) and Xlib's own
   client-side memory, but it does NOT know about the foreign client-side
   allocations layered on top: the render backend's cairo/Pango/FreeType stack
   (via WpeRender.cleanup) and libXft's font glyph cache and colour cells.
   Free those explicitly -- the one-time init leaks the valgrind sweep (#166)
   flagged -- then close the display.  cr_cleanup runs first because its cairo
   surface wraps the back buffer. */
static void e_x_display_end(void)
{
 /* Platform-forced divergence from the Wayland display's end: Xlib forbids
    calling it from inside its I/O error handler, and XCloseDisplay on a
    connection that broke is undefined, so a lost server's resources are left
    to the process exit.  On a libX11 whose exit handler may not return
    (before 1.7) the end runs inside the handler, where the owner has already
    marked the connection gone, so this refusal is what keeps that end off the
    wire too. */
 if (!e_x_conn_usable("the display teardown"))
  return;
 if (!WpeXInfo.display)
  return;

 e_x_im_close();
 if (WpeRender.cleanup)
  WpeRender.cleanup();
#ifdef HAVE_XFT
 if (WpeXInfo.xftfont)
 {
  Visual *vis = DefaultVisual(WpeXInfo.display, WpeXInfo.screen);
  Colormap cmap = e_x_palette_colormap();   /* where the colours were made */
  int i;
  for (i = 0; i < 16; i++)
   XftColorFree(WpeXInfo.display, vis, cmap, &WpeXInfo.xftcolors[i]);
  if (WpeXInfo.xftdraw)
   XftDrawDestroy(WpeXInfo.xftdraw);
  XftFontClose(WpeXInfo.display, WpeXInfo.xftfont);
 }
#endif
 XCloseDisplay(WpeXInfo.display);
 WpeXInfo.display = NULL;
}

int WpeDllInit(int *argc, char **argv)
{
 e_s_u_clr = e_s_x_clr;
 e_n_u_clr = e_n_x_clr;
 e_frb_u_menue = e_frb_x_menue;
 e_pr_u_col_kasten = e_pr_x_col_kasten;
 fk_u_cursor = fk_x_cursor;
 fk_u_cursor_shown = fk_x_cursor_shown;
 fk_u_locate = fk_x_locate;
 e_u_refresh = e_x_refresh;
 e_u_getch = e_x_getch;
 u_bioskey = x_bioskey;
 e_u_sys_ini = e_x_sys_ini;
 e_u_sys_end = e_x_sys_end;
 e_u_system = e_x_system;
 fk_u_putchar = fk_x_putchar;
 fk_mouse = fk_x_mouse;
 fk_u_grab_pointer = fk_x_grab_pointer;
 fk_u_hold_wait = fk_x_hold_wait;  fk_u_hold_let_go = fk_x_hold_let_go;
 e_clip_os_set = e_clip_x_set;   /* ^C / ^Ins -> PRIMARY + CLIPBOARD (UTF-8) */
 e_clip_os_get = e_clip_x_get;   /* ^V <- the OS selection when another app owns it */
 e_u_key_take = e_x_key_take;
 e_u_take_resize = e_x_take_noted_resize;
 e_u_type_ahead_drop = e_x_type_ahead_drop;
 e_u_type_ahead_settle = e_x_type_ahead_settle;
 e_u_typed_take = e_x_typed_take;
 e_u_typed_look = e_x_typed_take;
 e_u_key_hold = e_x_key_hold;
 e_u_palette_rgb = e_x_palette_rgb;
 e_u_key_facts = e_x_key_facts;
 e_u_serve_display = e_x_serve_display;
 e_u_repaint_resized = e_x_repaint_resized;
 e_u_focus_editor = e_x_focus_editor;
 e_u_raise_editor = e_x_raise_editor;
 e_u_screen_reset = e_x_screen_reset;
 e_u_setlastpic = e_setlastpic;
 WpeMouseChangeShape = (void (*)(WpeMouseShape))WpeNullFunction;
 /* The restore hook takes nothing, as WpeNullFunction does: the cast that
    used to stand here hid that mismatch from the compiler. */
 WpeMouseRestoreShape = WpeNullFunction;
/* WpeMouseChangeShape = WpeXMouseChangeShape;
 WpeMouseRestoreShape = WpeXMouseRestoreShape;*/
 WpeDisplayEnd = e_x_display_end;
 WpeDisplayReleaseFromHandler = WpeNullFunction;   /* no terminal of the editor's to give back */
 e_u_switch_screen = WpeZeroFunction;
 e_u_d_switch_out = (int (*)(int sw))WpeZeroFunction;
 { extern int e_t_deb_out(FENSTER *);
   e_u_deb_out = e_t_deb_out;
 }
 MCI = 7;   /* scrollbar track: ACS_S9 (same as terminal mode) */
 MCA = 11;  /* scrollbar thumb: ACS_DIAMOND (same as terminal mode) */
 RD1 = 1;  /* ACS_ULCORNER */
 RD2 = 2;  /* ACS_URCORNER */
 RD3 = 3;  /* ACS_LLCORNER */
 RD4 = 4;  /* ACS_LRCORNER */
 RD5 = 5;  /* ACS_HLINE */
 RD6 = 6;  /* ACS_VLINE */
 RE1 = 1;
 RE2 = 2;
 RE3 = 3;
 RE4 = 4;
 RE5 = 5;
 RE6 = 6;
 WBT = 1;
 WpeXInit(argc, argv);
 return 0;
}

#ifdef NEWSTYLE
#ifdef NOXCACHE

#define e_print_xrect(x, y, n)                                               \
  if(extbyte[n])							     \
  {									     \
   XSetForeground(WpeXInfo.display, WpeXInfo.gc, 						     \
			!(extbyte[n] & 16) ? WpeXInfo.colors[0] : WpeXInfo.colors[15]);\
   if(extbyte[n] & 2)							     \
	XDrawLine(WpeXInfo.display, e_x_backbuf_target(), WpeXInfo.gc, WpeXInfo.font_width*((x)+1)-1, 		     \
		WpeXinfo.font_height*(y), WpeXInfo.font_width*((x)+1)-1, 			     \
					   WpeXInfo.font_height*((y)+1)-1);	     \
   if(extbyte[n] & 4)							     \
   	XDrawLine(WpeXInfo.display, e_x_backbuf_target(), WpeXInfo.gc, WpeXInfo.font_width*(x), 			     \
		WpeXInfo.font_height*((y)+1)-1, 					     \
		WpeXInfo.font_width*((x)+1)-1, WpeXInfo.font_height*((y)+1)-1);		     \
									     \
   XSetForeground(WpeXInfo.display, WpeXInfo.gc, 						     \
		!(extbyte[n] & 16) ? WpeXInfo.colors[15] : WpeXInfo.colors[0]);	     \
   if(extbyte[n] & 8)							     \
	XDrawLine(WpeXInfo.display, e_x_backbuf_target(), WpeXInfo.gc, WpeXInfo.font_width*(x), 			     \
		WpeXInfo.font_height*(y), WpeXInfo.font_width*(x), 				     \
		WpeXInfo.font_height*((y)+1)-1);					     \
   if(extbyte[n] & 1)							     \
	XDrawLine(WpeXInfo.display, e_x_backbuf_target(), WpeXInfo.gc, WpeXInfo.font_width*(x), 			     \
		WpeXInfo.font_height*(y), WpeXInfo.font_width*((x)+1)-1, 			     \
		WpeXInfo.font_height*(y));					     \
  }


#else				/* cached  a.r. */

static void e_x_core_flush(void);

#define WPE_MAXSEG 1000
int nseg[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
XSegment seg[8][WPE_MAXSEG];
int scol[8] = { 0, 0, 15, 15, 15, 15, 0, 0 };

void e_flush_xrect()
{
 int i;
 Drawable target = e_x_backbuf_target();

 for (i = 0; i < 8; i++)
  if (nseg[i])
  {
   XSetForeground(WpeXInfo.display, WpeXInfo.gc, WpeXInfo.colors[scol[i]]);
   XDrawSegments(WpeXInfo.display, target, WpeXInfo.gc, seg[i], nseg[i]);
   nseg[i] = 0;
  }
}

/* Has one kind of outline no room for another line? */
static int e_xrect_no_room(void)
{
 int i;

 for (i = 0; i < 8; i++)
  if (nseg[i] >= WPE_MAXSEG)
   return 1;
 return 0;
}

void e_print_xrect(int x, int y, int n)
{
 int c = extbyte[n] & 16 ? 4 : 0;

 if (extbyte[n])
 {
  if (e_xrect_no_room())
  {
   e_x_core_flush();   /* the letters go under their outlines */
   e_flush_xrect();
  }
  if (extbyte[n] & 2)
  {
   seg[c][nseg[c]].x1 = WpeXInfo.font_width*((x)+1)-1;
   seg[c][nseg[c]].y1 = WpeXInfo.font_height*(y);
   seg[c][nseg[c]].x2 = WpeXInfo.font_width*((x)+1)-1;
   seg[c][nseg[c]].y2 = WpeXInfo.font_height*((y)+1)-1;
   nseg[c]++;
  }
  if (extbyte[n] & 4)
  {
   seg[c+1][nseg[c+1]].x1 = WpeXInfo.font_width*(x);
   seg[c+1][nseg[c+1]].y1 = WpeXInfo.font_height*((y)+1)-1;
   seg[c+1][nseg[c+1]].x2 = WpeXInfo.font_width*((x)+1)-1;
   seg[c+1][nseg[c+1]].y2 = WpeXInfo.font_height*((y)+1)-1;
   nseg[c+1]++;
  }
  if (extbyte[n] & 8)
  {
   seg[c+2][nseg[c+2]].x1 = WpeXInfo.font_width*(x);
   seg[c+2][nseg[c+2]].y1 = WpeXInfo.font_height*(y);
   seg[c+2][nseg[c+2]].x2 = WpeXInfo.font_width*(x);
   seg[c+2][nseg[c+2]].y2 = WpeXInfo.font_height*((y)+1)-1;
   nseg[c+2]++;
  }
  if (extbyte[n] & 1)
  {
   seg[c+3][nseg[c+3]].x1 = WpeXInfo.font_width*(x);
   seg[c+3][nseg[c+3]].y1 = WpeXInfo.font_height*(y);
   seg[c+3][nseg[c+3]].x2 = WpeXInfo.font_width*((x)+1)-1;
   seg[c+3][nseg[c+3]].y2 = WpeXInfo.font_height*(y);
   nseg[c+3]++;
  }
 }
}
#endif

#endif

/* What a border or scrollbar cell (an sp_chr[] index) is drawn as: the
   character of a core font that has it, the ASCII one of a font that does
   not. */
static const struct { unsigned short box; char ascii; } e_x_acs_glyph[] = {
 { ' ',    ' ' },   /*  0: space */
 { 0x250C, '+' },   /*  1: upper left corner */
 { 0x2510, '+' },   /*  2: upper right corner */
 { 0x2514, '+' },   /*  3: lower left corner */
 { 0x2518, '+' },   /*  4: lower right corner */
 { 0x2500, '-' },   /*  5: horizontal line */
 { 0x2502, '|' },   /*  6: vertical line */
 { 0x2591, '~' },   /*  7: scrollbar track */
 { 0x2502, '|' },   /*  8: vertical line */
 { 0x2502, '|' },   /*  9: vertical line */
 { 0x2591, '~' },   /* 10: scrollbar track */
 { 0x2588, '#' },   /* 11: scrollbar thumb */
 { ' ',    ' ' },   /* 12: space */
};
#define X_ACS_GLYPHS ((int)(sizeof(e_x_acs_glyph) / sizeof(e_x_acs_glyph[0])))

/* Nothing is shown for the two control ranges and for the blanks that end
   them. */
#define X_DELETE_CODE    0x7F
#define X_NO_BREAK_SPACE 0xA0
/* The highest code an XChar2b holds. */
#define X_CORE_CODE_LAST 0xFFFF
/* What is shown for a character the core font lacks. */
#define X_CORE_STAND_IN  '?'

/**
 * e_x_font_holds - Does the core font have a glyph for this code?
 * @font: the opened font, NULL for the server's default one (ASCII).
 * @code: the two-byte code XDrawImageString16 would be given.
 *
 * What the user gets: a letter the font lacks can be shown as a stand-in
 * instead of the blank the server would draw.  A font lists a code it lacks
 * as a character with no metrics at all.
 * Return: 1 when the font draws it, else 0.
 */
int e_x_font_holds(const XFontStruct *font, int code)
{
 unsigned int row, col, index;
 const XCharStruct *c;

 if (code < 0 || code > X_CORE_CODE_LAST)
  return 0;
 if (!font)
  return code >= ' ' && code < X_DELETE_CODE;
 row = (unsigned int)code >> 8;
 col = (unsigned int)code & 0xff;
 if (font->min_byte1 == 0 && font->max_byte1 == 0)
 {                                  /* one row, indexed by the whole code */
  row = 0;
  col = (unsigned int)code;
 }
 if (row < font->min_byte1 || row > font->max_byte1 ||
     col < font->min_char_or_byte2 || col > font->max_char_or_byte2)
  return 0;
 if (!font->per_char)
  return 1;
 index = (row - font->min_byte1) *
         (font->max_char_or_byte2 - font->min_char_or_byte2 + 1) +
         col - font->min_char_or_byte2;
 c = font->per_char + index;
 return c->lbearing || c->rbearing || c->width || c->ascent || c->descent;
}

/* May the core font be asked for this code point, and does it have it? */
static int e_x_core_can(const XFontStruct *font, int reach, int cp)
{
 return cp <= reach && e_x_font_holds(font, cp);
}

/**
 * e_x_core_code - The code the core font draws for a screen cell.
 * @font: the opened font; @reach: the highest code point its character set
 * shares with Unicode; @sc: SCREENCELL.ch.
 *
 * What the user gets: every letter the font has, frames drawn as lines when it
 * has them, and a visible stand-in in place of a letter it lacks.  A letter
 * with accents is the composed character where the font has one.
 * Return: the code for XDrawImageString16; ' ' only for a cell with nothing
 * to show.
 */
int e_x_core_code(const XFontStruct *font, int reach, int sc)
{
 int scalars[WPE_CELL_SCALARS_MAX];
 int n = wpe_cell_scalars(sc, scalars);
 int i = n > 1 && scalars[0] == ' ' ? 1 : 0;   /* an accent alone */
 int cp = scalars[i];
 int whole = cp, best = 0;

 if (cp >= 0 && cp < X_ACS_GLYPHS)
  return e_x_core_can(font, reach, e_x_acs_glyph[cp].box)
         ? e_x_acs_glyph[cp].box : e_x_acs_glyph[cp].ascii;
 if (cp <= ' ' || (cp >= X_DELETE_CODE && cp <= X_NO_BREAK_SPACE))
  return ' ';
 if (e_x_core_can(font, reach, cp))
  best = cp;
 for (i++; i < n && (whole = wpe_compose(whole, scalars[i])); i++)
  if (e_x_core_can(font, reach, whole))
   best = whole;
 if (best)
  return best;
 if (wpe_chrome_ascii(cp))
  return wpe_chrome_ascii(cp);
 return X_CORE_STAND_IN;
}

/* The cells collected for one request of the core font: a stretch of one row
   in one pair of colours. */
#define X_CORE_RUN_CELLS 1024
static struct {
 XChar2b text[X_CORE_RUN_CELLS];
 int n, col, row;
 unsigned long fg, bg;
} s_core_run;

/* Send the collected cells, unless the X server is gone. */
static void e_x_core_flush(void)
{
 if (s_core_run.n && e_x_conn_step_usable())
 {
  XSetForeground(WpeXInfo.display, WpeXInfo.gc, s_core_run.fg);
  XSetBackground(WpeXInfo.display, WpeXInfo.gc, s_core_run.bg);
  XDrawImageString16(WpeXInfo.display, e_x_backbuf_target(), WpeXInfo.gc,
    WpeXInfo.font_width * s_core_run.col,
    WpeXInfo.font_height * (s_core_run.row + 1) - WpeXInfo.font_descent,
    s_core_run.text, s_core_run.n);
 }
 s_core_run.n = 0;
}

/**
 * e_x_core_put - Draw one screen cell with the core font.
 *
 * The one way a cell reaches that font, for the text and for the cursor.  A
 * cell that continues the collected stretch joins it, so a row of one colour
 * is one request; e_x_core_flush sends what is left.
 */
static void e_x_core_put(int sc, int col, int row,
                         unsigned long fg, unsigned long bg)
{
 int code = e_x_core_code(WpeXInfo.font, WpeXInfo.font_reach, sc);

 if (s_core_run.n &&
     (row != s_core_run.row || col != s_core_run.col + s_core_run.n ||
      fg != s_core_run.fg || bg != s_core_run.bg ||
      s_core_run.n >= X_CORE_RUN_CELLS))
  e_x_core_flush();
 if (!s_core_run.n)
 {
  s_core_run.col = col;
  s_core_run.row = row;
  s_core_run.fg = fg;
  s_core_run.bg = bg;
 }
 s_core_run.text[s_core_run.n].byte1 = (unsigned char)(code >> 8);
 s_core_run.text[s_core_run.n].byte2 = (unsigned char)(code & 0xff);
 s_core_run.n++;
}

#ifdef HAVE_XFT
static XftFont *e_xft_fallback_font(int codepoint);
static void e_xft_draw_acs(int sc, int px, int py, int fg_idx);
static void e_xft_copy_cell_area(int x1, int y1, int x2, int y2);

/* The marks that only choose how the letter before them looks: no ink. */
#define X_VARIATION_FIRST 0xFE00
#define X_VARIATION_LAST 0xFE0F
#define X_ASCII_END 128

/**
 * e_xft_font_for - The font a character is drawn with: the editor's own, or
 * for a character it lacks one that has it.
 */
static XftFont *e_xft_font_for(int rune)
{
 if (rune < 128 || XftCharExists(WpeXInfo.display, WpeXInfo.xftfont, rune))
  return(WpeXInfo.xftfont);
 return(e_xft_fallback_font(rune));
}

/**
 * e_xft_mark_has_ink - Is there something to draw for this mark?
 *
 * What the user gets: a joiner, a variation selector and a mark no font has
 * put no box over the letter.
 */
static int e_xft_mark_has_ink(int mark)
{
 if (mark == E_PLACE_ZWJ || (mark >= X_VARIATION_FIRST && mark <= X_VARIATION_LAST))
  return(0);
 return(XftCharExists(WpeXInfo.display, e_xft_font_for(mark), mark));
}

/**
 * e_xft_draw_mark - Draw one accent centred over its cell or cells.
 * @mark: the accent; @px, @py: the cell's top left; @cells_px: its width.
 *
 * The place comes from the ink the font reports, as in wpe_glyph_mark_shift:
 * a font draws a mark at an offset of its own, often in the next cell.
 */
static void e_xft_draw_mark(int mark, int px, int py, int cells_px, int fg_idx)
{
 XftFont *font = e_xft_font_for(mark);
 FcChar32 rune = (FcChar32)mark;
 XGlyphInfo ink;

 XftTextExtents32(WpeXInfo.display, font, &rune, 1, &ink);
 XftDrawString32(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx], font,
                 px + (cells_px - (int)ink.width) / 2 + ink.x,
                 py + WpeXInfo.xftfont->ascent, &rune, 1);
}

/**
 * e_xft_compose - Put as many of a cell's marks into its letter as the font
 * has a character for.
 * @scalars/@n: the cell's letter and marks; @base: set to the character to
 * draw first.
 *
 * What the user gets: an accent where the font designer put it, not centred
 * over the letter.  Marks are taken in the order typed and the first one that
 * makes nothing ends the run.  A composition the font lacks may still lead to
 * one it has.
 * Return: the index of the first mark still to be drawn over @base.
 */
static int e_xft_compose(const int *scalars, int n, int *base)
{
 XftFont *font = e_xft_font_for(scalars[0]);
 int i, whole = scalars[0], next = 1;

 *base = scalars[0];
 for (i = 1; i < n && (whole = wpe_compose(whole, scalars[i])); i++)
  if (XftCharExists(WpeXInfo.display, font, whole))
  {
   *base = whole;
   next = i + 1;
  }
 return(next);
}

/**
 * e_xft_draw_cell_text - Draw the text of one cell with the Xft renderer, on
 * the background already painted.
 * @sc: the cell; @px, @py: its top left; @cells_px: its width in pixels.
 *
 * What the user gets: as wpe_glyph_show_text on the other renderer, a letter
 * with accents or a symbol wider than its cells leaves no ink in the cell
 * beside it, and an accent alone is drawn in its own cell.  A letter and
 * accents the font has as one character are drawn as that character.
 */
static void e_xft_draw_cell_text(int sc, int px, int py, int cells_px, int fg_idx)
{
 int scalars[WPE_CELL_SCALARS_MAX];
 int i, letter, n = wpe_cell_scalars(sc, scalars);
 FcChar32 base;
 XRectangle cell = { px, py, cells_px, WpeXInfo.font_height };
 /* one ASCII letter fits the fixed-width font by itself */
 int clipped = n > 1 || scalars[0] >= X_ASCII_END;

 i = e_xft_compose(scalars, n, &letter);
 base = (FcChar32)letter;
 if (clipped)
  XftDrawSetClipRectangles(WpeXInfo.xftdraw, 0, 0, &cell, 1);
 XftDrawString32(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx],
                 e_xft_font_for(scalars[0]), px, py + WpeXInfo.xftfont->ascent,
                 &base, 1);
 for (; i < n; i++)
  if (e_xft_mark_has_ink(scalars[i]))
   e_xft_draw_mark(scalars[i], px, py, cells_px, fg_idx);
 if (clipped)
  XftDrawSetClip(WpeXInfo.xftdraw, NULL);
}

static void e_x_render_cell(int sc, int px, int py, int cw,
                            int fg_idx, int bg_idx)
{
 if (sc >= 1 && sc <= 12)
 {
  if (WpeRender.draw_acs)
   WpeRender.draw_acs(sc, px, py, fg_idx, bg_idx);
  else
  {
   XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[bg_idx],
     px, py, WpeXInfo.font_width * cw, WpeXInfo.font_height);
   e_xft_draw_acs(sc, px, py, fg_idx);
  }
 }
 else if (sc == WR_GLYPH_LOCK && WpeRender.draw_lock)
 {
  WpeRender.draw_lock(px, py, cw, fg_idx, bg_idx);
 }
 else if (sc > 12 && sc != ' ')
 {
  unsigned char u8[WPE_CELL_UTF8_MAX];
  int u8len = wpe_cell_utf8(sc, u8);

  if (WpeRender.draw_text)
   WpeRender.draw_text(px, py, (const char *)u8, u8len, cw, fg_idx, bg_idx);
  else
  {
   XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[bg_idx],
     px, py, WpeXInfo.font_width * cw, WpeXInfo.font_height);
   e_xft_draw_cell_text(sc, px, py, WpeXInfo.font_width * cw, fg_idx);
  }
 }
 else
 {
  if (WpeRender.draw_rect)
   WpeRender.draw_rect(px, py, WpeXInfo.font_width * cw,
     WpeXInfo.font_height, bg_idx);
  else
   XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[bg_idx],
     px, py, WpeXInfo.font_width * cw, WpeXInfo.font_height);
 }
}
#endif

#ifdef HAVE_XFT
/* Repaint one cell at the cursor position with the Xft renderer.  inverted
   swaps fg/bg: the cell the cursor now occupies is drawn reverse-video, the
   cell it just left is restored to normal video.  Honours the CELL_WIDE flag.
   The cell it left can be outside a screen that has shrunk since: there is
   nothing to restore there. */
static void e_xft_paint_cursor_cell(int cx, int cy, int inverted)
{
 if (!SCHIRM_INBOUNDS(cx, cy))
  return;

 int ch = e_gt_char(cx, cy);
 int raw = e_gt_col(cx, cy);
 int attr = ATTR_BASE(raw);
 int fg_idx = inverted ? attr / 16 : attr % 16;
 int bg_idx = inverted ? attr % 16 : attr / 16;
 int n = cy * MAXSCOL + cx;
 int cw = (schirm[n].flags & CELL_WIDE) ? 2 : 1;

 /* Restoring (not inverted) a semantic-token cell keeps its 24-bit colour, so
    the cursor leaving an orange method does not smear it back to fallback red.
    Under the cursor (inverted) the glyph takes the cell bg, as for any cell. */
 if (!inverted && ATTR_IS_TC(raw))
  fg_idx = 16 + ATTR_TC_SLOT(raw);

 e_x_render_cell(ch, WpeXInfo.font_width * cx, WpeXInfo.font_height * cy,
                 cw, fg_idx, bg_idx);
}
#endif /* HAVE_XFT */

/* A block stands on old_cursor_x/y and has not been given back. */
static int s_x_block_drawn;

/** e_x_font_cell_give_back - Paint the cell the block was last on as text again (core X font). */
static void e_x_font_cell_give_back(void)
{
 if (!e_x_conn_usable("the cell below the cursor"))
  return;
 if ((old_cursor_x > 0 || old_cursor_y > 0) && SCHIRM_INBOUNDS(old_cursor_x, old_cursor_y))
 {
  int oc = e_gt_char(old_cursor_x, old_cursor_y);
  int oa = ATTR_BASE(e_gt_col(old_cursor_x, old_cursor_y));

  e_x_core_put(oc, old_cursor_x, old_cursor_y,
    WpeXInfo.colors[oa % 16], WpeXInfo.colors[oa / 16]);
  e_x_core_flush();
#ifdef NEWSTYLE
  { int _n = old_cursor_y * MAXSCOL + old_cursor_x;
    e_print_xrect(old_cursor_x, old_cursor_y, _n);
#ifndef NOXCACHE
    e_flush_xrect();
#endif
  }
#endif
 }
}

/**
 * e_x_cursor_give_back - Take the block away when the cursor goes off.
 *
 * What the user gets: a box that hides the cursor as it leaves a field leaves
 * no solid block behind in the text.
 */
static void e_x_cursor_give_back(void)
{
 if (!e_x_conn_usable("the cursor's block"))
  return;
 if (!s_x_block_drawn)
  return;
 s_x_block_drawn = 0;
#ifdef HAVE_XFT
 if (e_x_backbuf_exists())
 {
  if (!SCHIRM_INBOUNDS(old_cursor_x, old_cursor_y))
   return;
  e_xft_paint_cursor_cell(old_cursor_x, old_cursor_y, 0);
  e_xft_copy_cell_area(old_cursor_x, old_cursor_y,
    old_cursor_x + ((schirm[old_cursor_y * MAXSCOL + old_cursor_x].flags & CELL_WIDE) ? 2 : 1),
    old_cursor_y + 1);
  return;
 }
#endif /* HAVE_XFT */
 e_x_font_cell_give_back();
}

int fk_show_cursor()
{
 if (!cur_on)
 {
  e_x_cursor_give_back();
  return(0);
 }

#ifdef HAVE_XFT
 if (e_x_backbuf_exists())
 {
  if (cur_x < 0 || cur_x >= MAXSCOL || cur_y < 0 || cur_y >= MAXSLNS)
   return 1;
  int x1 = cur_x, y1 = cur_y, x2, y2 = cur_y + 1;
  x2 = cur_x + ((schirm[cur_y * MAXSCOL + cur_x].flags & CELL_WIDE) ? 2 : 1);
  if (old_cursor_x > 0 || old_cursor_y > 0)
  {
   int on = old_cursor_y * MAXSCOL + old_cursor_x;
   int ocw = (old_cursor_x >= 0 && old_cursor_x < MAXSCOL &&
              old_cursor_y >= 0 && old_cursor_y < MAXSLNS &&
              (schirm[on].flags & CELL_WIDE)) ? 2 : 1;
   e_xft_paint_cursor_cell(old_cursor_x, old_cursor_y, 0);  /* restore */
   if (old_cursor_x < x1) x1 = old_cursor_x;
   if (old_cursor_y < y1) y1 = old_cursor_y;
   if (old_cursor_x + ocw > x2) x2 = old_cursor_x + ocw;
   if (old_cursor_y + 1 > y2) y2 = old_cursor_y + 1;
  }
  e_xft_paint_cursor_cell(cur_x, cur_y, 1);                 /* draw inverted */
  e_xft_copy_cell_area(x1, y1, x2, y2);
 }
 else
#endif /* HAVE_XFT */
 {
  /* Original core X font cursor rendering */
  e_x_font_cell_give_back();
  {
   int cc = e_gt_char(cur_x, cur_y);
   int ca = ATTR_BASE(e_gt_col(cur_x, cur_y));
   e_x_core_put(cc, cur_x, cur_y,
     WpeXInfo.colors[ca / 16], WpeXInfo.colors[ca % 16]);
   e_x_core_flush();
  }
 }

 old_cursor_x = cur_x;
 old_cursor_y = cur_y;
 s_x_block_drawn = 1;
 return(cur_on);
}

#ifdef HAVE_XFT
/* The pixel size the Xft frame and the back buffer were last given. */
static int e_x_frame_w, e_x_frame_h;

/**
 * e_x_resize_frame - Make the frame the editor paints fit a new grid.
 * @pixel_w: the grid's width, in pixels
 * @pixel_h: the grid's height, in pixels
 *
 * After a resize the user sees the old picture kept in place while the editor
 * lays the screen out again.  The renderer (Cairo) remakes the back buffer
 * itself when there is one; otherwise the buffer's owner does, starting
 * black.  Either way the glyph surface follows through the owner, so no
 * caller rewraps it.  A server that is gone gets no frame: the screen reset
 * that asks for one is a step on the way to the end, and the frame it would
 * remake is the picture of a window that no longer exists.
 */
static void e_x_resize_frame(int pixel_w, int pixel_h)
{
 if (!e_x_conn_usable("the painted frame"))
  return;
 if (WpeRender.resize)
  WpeRender.resize(pixel_w, pixel_h);
 else
  e_x_backbuf_remake(pixel_w, pixel_h, 0, e_x_blank_pixel());
}
#endif

/**
 * e_x_screen_reset - Start the screen again at the size in use.
 *
 * The slot the desk's repaint calls (e_u_screen_reset): forget the cursor,
 * blank the grid's four planes and make the Xft frame the grid's pixel size.
 * The grid and its planes are the owner's and already have the size, so
 * nothing here can be refused.
 */
void e_x_screen_reset(void)
{
 old_cursor_x = cur_x;
 old_cursor_y = cur_y;
 wpe_grid_wipe();
#ifdef HAVE_XFT
 if (WpeXInfo.xftfont)
 {
  e_x_frame_w = WpeXInfo.font_width * MAXSCOL;
  e_x_frame_h = WpeXInfo.font_height * MAXSLNS;
  e_x_resize_frame(e_x_frame_w, e_x_frame_h);
 }
#endif
}

#define A_Normal 	16
#define A_Reverse 	1
#define A_Standout	1
#define A_Underline	1
#define A_Bold		16

int e_X_sw_color()
{
 FARBE *fb = WpeEditor->fb;
 fb->er = e_n_clr(A_Normal);
 fb->et = e_n_clr(A_Normal);
 fb->ez = e_n_clr(A_Reverse);
 fb->es = e_n_clr(A_Normal);
 fb->em = e_n_clr(A_Standout);
 fb->ek = e_n_clr(A_Underline);
 fb->nr = e_n_clr(A_Standout);
 fb->nt = e_n_clr(A_Reverse);
 fb->nz = e_n_clr(A_Normal);
 fb->ns = e_n_clr(A_Bold);
 fb->mr = e_n_clr(A_Standout);
 fb->mt = e_n_clr(A_Standout);
 fb->mz = e_n_clr(A_Normal);
 fb->ms = e_n_clr(A_Normal);
 fb->fr = e_n_clr(A_Normal);
 fb->ft = e_n_clr(A_Normal);
 fb->fz = e_n_clr(A_Standout);
 fb->fs = e_n_clr(A_Standout);
 fb->of = e_n_clr(A_Standout);
 /* The AI pane's roles on a one-plane display: the user's words and errors
    bold, a line awaiting a key in reverse; the machinery stays plain, since
    this display has no dim. */
 fb->aiu = e_n_clr(A_Bold);
 fb->aim = e_n_clr(A_Normal);
 fb->aia = e_n_clr(A_Reverse);
 fb->aie = e_n_clr(A_Bold);
 fb->du = e_n_clr(A_Underline);
 fb->df = e_s_x_clr(7, 4);
 fb->dc = 0xB1;
#ifdef DEBUGGER
 fb->db = e_n_clr(A_Standout);
 fb->dy = e_n_clr(A_Standout);
#endif
 return(0);
}

#ifdef HAVE_XFT
static void e_xft_draw_hline(int px, int py, int fg_idx)
{
 int fw = WpeXInfo.font_width, fh = WpeXInfo.font_height;
 int lw = fw > 8 ? 2 : 1;
 XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx],
   px, py + fh/2, fw, lw);
}

static void e_xft_draw_vline(int px, int py, int fg_idx)
{
 int fw = WpeXInfo.font_width, fh = WpeXInfo.font_height;
 int lw = fw > 8 ? 2 : 1;
 XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx],
   px + fw/2, py, lw, fh);
}

static void e_xft_draw_corner(int px, int py, int fg_idx, int right, int bottom)
{
 int fw = WpeXInfo.font_width, fh = WpeXInfo.font_height;
 int lw = fw > 8 ? 2 : 1;
 int mx = px + fw/2, my = py + fh/2;
 int hx = right ? px : mx, hw = right ? fw/2 + lw : fw - fw/2;
 int vy = bottom ? py : my, vh = bottom ? fh/2 + lw : fh - fh/2;
 XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx],
   hx, my, hw, lw);
 XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx],
   mx, vy, lw, vh);
}

static void e_xft_draw_scrollbar_track(int px, int py, int fg_idx)
{
 int fw = WpeXInfo.font_width, fh = WpeXInfo.font_height;
 int tx, ty;
 for (ty = py; ty < py + fh; ty += 2)
  for (tx = px; tx < px + fw; tx += 2)
   XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx],
     tx, ty, 1, 1);
}

static void e_xft_draw_scrollbar_thumb(int px, int py, int fg_idx)
{
 int fw = WpeXInfo.font_width, fh = WpeXInfo.font_height;
 int m = fw > 8 ? 2 : 1;
 XftDrawRect(WpeXInfo.xftdraw, &WpeXInfo.xftcolors[fg_idx],
   px + m, py + m, fw - 2*m, fh - 2*m);
}

/**
 * e_xft_draw_acs - Draw an ACS (box-drawing/scrollbar) character as pixels.
 * @sc:     ACS index (1-12).
 * @px, py: Pixel position of the cell.
 * @fg_idx: Foreground color index.
 */
static void e_xft_draw_acs(int sc, int px, int py, int fg_idx)
{
 switch (sc)
 {
  case 1:  e_xft_draw_corner(px, py, fg_idx, 0, 0); break;
  case 2:  e_xft_draw_corner(px, py, fg_idx, 1, 0); break;
  case 3:  e_xft_draw_corner(px, py, fg_idx, 0, 1); break;
  case 4:  e_xft_draw_corner(px, py, fg_idx, 1, 1); break;
  case 5:  e_xft_draw_hline(px, py, fg_idx); break;
  case 6: case 8: case 9:
           e_xft_draw_vline(px, py, fg_idx); break;
  case 7: case 10:
           e_xft_draw_scrollbar_track(px, py, fg_idx); break;
  case 11: e_xft_draw_scrollbar_thumb(px, py, fg_idx); break;
 }
}

/**
 * e_xft_fallback_font - Find a font for a character not in the main font.
 * @rune: The Unicode code point to find a font for.
 *
 * Uses fontconfig to search for a fallback font, following st's pattern
 * of caching results in frc[] to avoid repeated lookups.
 *
 * Return: An XftFont that can render the character (may be the main font
 *         if no better match is found).
 */
/* Ensure the fallback-font cache (frc) has room for one more entry.  Returns 0
   on success, -1 if it could not grow (out of memory) -- in which case the
   existing cache is left intact so the caller can degrade to the main font
   instead of dereferencing a freed/NULL pointer. */
static int e_xft_frc_reserve(void)
{
 Fontcache *grown;

 if (frclen < frccap)
  return 0;
 grown = realloc(frc, (frccap + 16) * sizeof(Fontcache));
 if (!grown)
  return -1;
 frc = grown;
 frccap += 16;
 return 0;
}

static XftFont *e_xft_fallback_font(int rune)
{
 int f;
 FT_UInt glyphidx;

 /* Search font cache */
 for (f = 0; f < frclen; f++)
 {
  glyphidx = XftCharIndex(WpeXInfo.display, frc[f].font, rune);
  if (glyphidx)
   return frc[f].font;
  /* Default glyph for this rune (already looked up, no better match) */
  if (!glyphidx && frc[f].unicodep == rune)
   return frc[f].font;
 }

 /* Not in cache - use fontconfig to find a font */
 {
  FcPattern *fcpattern, *fontpattern;
  FcCharSet *fccharset;
  FcResult fcres;
  FcFontSet *fcsets[1];

  if (!WpeXInfo.xftfont_set)
   WpeXInfo.xftfont_set = FcFontSort(0, WpeXInfo.xftpattern, 1, 0, &fcres);
  fcsets[0] = WpeXInfo.xftfont_set;

  fcpattern = FcPatternCreate();
  fccharset = FcCharSetCreate();

  FcCharSetAddChar(fccharset, rune);
  FcPatternAddCharSet(fcpattern, FC_CHARSET, fccharset);
  FcPatternAddBool(fcpattern, FC_SCALABLE, 1);
  if (rune > 0x2600)
   FcPatternAddBool(fcpattern, FC_COLOR, FcTrue);
  FcPatternAddInteger(fcpattern, FC_SIZE,
    WpeXInfo.font_height <= 13 ? 10 : WpeXInfo.font_height - 3);

  FcConfigSubstitute(0, fcpattern, FcMatchPattern);
  FcDefaultSubstitute(fcpattern);

  fontpattern = FcFontMatch(0, fcpattern, &fcres);

  /* Grow cache; on OOM degrade to the main font rather than crash */
  if (e_xft_frc_reserve() < 0)
  {
   FcPatternDestroy(fontpattern);
   FcPatternDestroy(fcpattern);
   FcCharSetDestroy(fccharset);
   return WpeXInfo.xftfont;
  }

  frc[frclen].font = XftFontOpenPattern(WpeXInfo.display, fontpattern);
  frc[frclen].unicodep = rune;
  frc[frclen].flags = 0;

  if (!frc[frclen].font)
  {
   /* Use main font as fallback */
   frc[frclen].font = WpeXInfo.xftfont;
   FcPatternDestroy(fontpattern);
  }

  f = frclen++;

  FcPatternDestroy(fcpattern);
  FcCharSetDestroy(fccharset);
 }
 return frc[f].font;
}
#endif

#ifdef HAVE_XFT
/* Walk the screen-cell grid and (re)paint cells via e_x_render_cell.  force=0
   redraws only cells that differ from altschirm[] (the incremental refresh);
   force=1 redraws every cell (a full repaint).  CELL_WIDE_SPACER cells are
   never drawn -- the wide glyph to their left already covered them. */
static void e_xft_copy_cell_area(int x1, int y1, int x2, int y2)
{
 if (x1 < 0) x1 = 0;
 if (y1 < 0) y1 = 0;
 if (x2 > MAXSCOL) x2 = MAXSCOL;
 if (y2 > MAXSLNS) y2 = MAXSLNS;
 if (x2 <= x1 || y2 <= y1)
  return;
 e_x_backbuf_present(WpeXInfo.font_width * x1, WpeXInfo.font_height * y1,
   WpeXInfo.font_width * (x2 - x1), WpeXInfo.font_height * (y2 - y1));
}

static int e_x_render_dirty_cells(int force, int *x1, int *y1, int *x2, int *y2)
{
 int i, j;
 int have_dirty = 0;
 int dx1 = MAXSCOL, dy1 = MAXSLNS, dx2 = 0, dy2 = 0;
 /* Every cell of the direct route is a request of its own, and Xlib reports a
    broken connection from inside the one that flushed: one request into
    libXrender on a display that is gone is what ended the editor with
    SIGSEGV, so the cells after it are left alone, silently, and a paint storm
    writes no trace line a cell. */
 for (i = 0; i < MAXSLNS && e_x_conn_step_usable(); i++)
 for (j = 0; j < MAXSCOL && e_x_conn_step_usable(); j++)
 {
  int _n = i * MAXSCOL + j;
  int sc, sa;

  if (schirm[_n].flags & CELL_WIDE_SPACER)
  {
   if (!force)
    altschirm[_n] = schirm[_n];
   continue;
  }
  sc = e_gt_char(j, i);
  sa = e_gt_col(j, i);
  if (force || sc != altschirm[_n].ch || sa != altschirm[_n].attr
      || schirm[_n].flags != altschirm[_n].flags)
  {
   int cw = (schirm[_n].flags & CELL_WIDE) ? 2 : 1;
   e_x_render_cell(sc, WpeXInfo.font_width * j, WpeXInfo.font_height * i,
     cw,
     ATTR_IS_TC(sa) ? 16 + ATTR_TC_SLOT(sa) : ATTR_BASE(sa) % 16,
     ATTR_BASE(sa) / 16);
   altschirm[_n] = schirm[_n];
   if (j < dx1) dx1 = j;
   if (i < dy1) dy1 = i;
   if (j + cw > dx2) dx2 = j + cw;
   if (i + 1 > dy2) dy2 = i + 1;
   have_dirty = 1;
  }
 }
 if (have_dirty && x1 && y1 && x2 && y2)
 {
  *x1 = dx1;
  *y1 = dy1;
  *x2 = dx2;
  *y2 = dy2;
 }
 return have_dirty;
}

static void e_x_refresh_xft(void)
{
 int x1, y1, x2, y2;
 if (e_x_render_dirty_cells(0, &x1, &y1, &x2, &y2))
  e_xft_copy_cell_area(x1, y1, x2, y2);
}

/* The Cairo refresh path calls wpe_render_chrome(), which lives in
   we_render_cairo.c and only exists when Cairo+Pango are present. Guard
   it on HAVE_CAIRO (not just HAVE_XFT) so an Xft-only build still links. */
#ifdef HAVE_CAIRO
static void e_x_refresh_cairo(void)
{
 e_x_render_dirty_cells(0, NULL, NULL, NULL, NULL);
 wpe_render_chrome();
}

#endif /* HAVE_CAIRO */
#endif

#ifndef NO_XWINDOWS
/* Extract one 8-bit colour channel from an XImage pixel using its bit mask,
   scaling sub-8-bit masks (e.g. 16bpp 5-6-5) up to full range. */
static unsigned char wpe_x_chan(unsigned long px, unsigned long mask)
{
 if (!mask)
  return 0;
 while (!(mask & 1UL)) { px >>= 1; mask >>= 1; }
 px &= mask;
 while (mask < 0xffUL) { px = (px << 1) | (px >> 4); mask = (mask << 1) | 1UL; }
 while (mask > 0xffUL) { px >>= 1; mask >>= 1; }
 return (unsigned char)(px & 0xffUL);
}

/* The largest colormap a dump reads to decode a palette window; a colormap
   with more cells than this belongs to no palette display. */
#define WPE_X_DUMP_CELLS_MAX 4096
/* The 16-bit channels XQueryColors gives, cut to the 8 bits a PPM holds. */
#define WPE_X_DUMP_CHANNEL_SHIFT 8

/**
 * wpe_x_dump_mask_shift - The lowest bit a channel mask covers.
 * @mask: a visual's red, green or blue mask
 *
 * Return: the bit number, 0 for an empty mask.
 */
static int wpe_x_dump_mask_shift(unsigned long mask)
{
 int shift = 0;

 if (!mask)
  return 0;
 while (!(mask & 1UL))
 {
  mask >>= 1;
  shift++;
 }
 return shift;
}

/**
 * wpe_x_dump_uses_colormap - Whether a window's pixels go through its colormap.
 * @visual: the window's visual
 *
 * On a true-colour window a pixel holds its colour in its bits; on every
 * other visual (a palette, grey or fixed-colour one, or DirectColor, whose
 * channels index the colormap) only the colormap says what colour it is.
 *
 * Return: nonzero when the colormap must be read to decode a pixel.
 */
static int wpe_x_dump_uses_colormap(const Visual *visual)
{
 if (visual->class == TrueColor)
  return 0;
 return visual->map_entries > 0 && visual->map_entries <= WPE_X_DUMP_CELLS_MAX;
}

/**
 * wpe_x_dump_cell_pixel - The pixel whose colour is colormap entry @i.
 * @visual: the window's visual
 * @i: the entry
 *
 * On DirectColor the same entry number in all three channels, so one query
 * gives the red, green and blue entry @i at once.
 *
 * Return: the pixel to ask the colormap for.
 */
static unsigned long wpe_x_dump_cell_pixel(const Visual *visual, int i)
{
 unsigned long n = (unsigned long)i;

 if (visual->class != DirectColor)
  return n;
 return ((n << wpe_x_dump_mask_shift(visual->red_mask)) & visual->red_mask)
        | ((n << wpe_x_dump_mask_shift(visual->green_mask)) & visual->green_mask)
        | ((n << wpe_x_dump_mask_shift(visual->blue_mask)) & visual->blue_mask);
}

/**
 * wpe_x_dump_read_colormap - The colours of a window's colormap, as 8 bits.
 * @cmap: the window's colormap
 * @visual: the window's visual
 *
 * Read once per dump, so a palette window is dumped in the colours it
 * really shows through its own colormap, also when that colormap is a
 * private one the screen has not installed.
 *
 * Return: visual->map_entries rows of red, green and blue, to be freed by
 * the caller; NULL when there is no memory.
 */
static unsigned char (*wpe_x_dump_read_colormap(Colormap cmap,
                                                Visual *visual))[3]
{
 int n = visual->map_entries, i;
 XColor *cells = calloc((size_t)n, sizeof *cells);
 unsigned char (*rgb)[3] = calloc((size_t)n, sizeof *rgb);

 if (!cells || !rgb)
 {
  free(cells);
  free(rgb);
  return NULL;
 }
 for (i = 0; i < n; i++)
 {
  cells[i].pixel = wpe_x_dump_cell_pixel(visual, i);
  cells[i].flags = DoRed | DoGreen | DoBlue;
 }
 XQueryColors(WpeXInfo.display, cmap, cells, n);
 for (i = 0; i < n; i++)
 {
  rgb[i][0] = cells[i].red >> WPE_X_DUMP_CHANNEL_SHIFT;
  rgb[i][1] = cells[i].green >> WPE_X_DUMP_CHANNEL_SHIFT;
  rgb[i][2] = cells[i].blue >> WPE_X_DUMP_CHANNEL_SHIFT;
 }
 free(cells);
 return rgb;
}

/**
 * wpe_x_dump_channel_cell - The colormap entry one channel of a pixel names.
 * @px: the pixel
 * @mask: that channel's mask
 * @n: how many entries the colormap has
 *
 * Return: the entry, or -1 when it lies outside the colormap.
 */
static int wpe_x_dump_channel_cell(unsigned long px, unsigned long mask, int n)
{
 unsigned long cell = (px & mask) >> wpe_x_dump_mask_shift(mask);

 if (cell >= (unsigned long)n)
  return -1;
 return (int)cell;
}

/**
 * wpe_x_dump_colormap_rgb - Decode a pixel through the window's colormap.
 * @visual: the window's visual
 * @cmap_rgb: the colormap's colours, from wpe_x_dump_read_colormap
 * @px: the pixel
 * @rgb: receives red, green and blue
 *
 * A pixel outside the colormap shows as black.
 */
static void wpe_x_dump_colormap_rgb(const Visual *visual,
                                    unsigned char (*cmap_rgb)[3],
                                    unsigned long px, unsigned char rgb[3])
{
 int n = visual->map_entries, r, g, b;

 rgb[0] = rgb[1] = rgb[2] = 0;
 if (visual->class != DirectColor)
 {
  if (px < (unsigned long)n)
   memcpy(rgb, cmap_rgb[px], 3);
  return;
 }
 r = wpe_x_dump_channel_cell(px, visual->red_mask, n);
 g = wpe_x_dump_channel_cell(px, visual->green_mask, n);
 b = wpe_x_dump_channel_cell(px, visual->blue_mask, n);
 if (r >= 0)
  rgb[0] = cmap_rgb[r][0];
 if (g >= 0)
  rgb[1] = cmap_rgb[g][1];
 if (b >= 0)
  rgb[2] = cmap_rgb[b][2];
}

/**
 * wpe_x_dump_mask_rgb - Decode a true-colour pixel by its channel masks.
 * @img: the image the pixel comes from
 * @px: the pixel
 * @rgb: receives red, green and blue
 */
static void wpe_x_dump_mask_rgb(const XImage *img, unsigned long px,
                                unsigned char rgb[3])
{
 rgb[0] = wpe_x_chan(px, img->red_mask);
 rgb[1] = wpe_x_chan(px, img->green_mask);
 rgb[2] = wpe_x_chan(px, img->blue_mask);
}

/* XGetImage raises a fatal Xlib error (BadMatch) if the window is not fully
   viewable -- e.g. a window manager placed it partly off-screen.  A debug
   screenshot must never kill the editor, so trap the error here and let the
   dump just fail. */
static int g_x_dump_error;
static int wpe_x_dump_errh(Display *dpy, XErrorEvent *ev)
{
 (void)dpy; (void)ev;
 g_x_dump_error = 1;
 return 0;
}

/* Headless screenshot: dump the on-screen window as a binary PPM, the X11
   analogue of the Wayland XWPE_WL_DUMP path, so an X11 build can be verified
   under Xvfb with no real screen and no external screenshot tool.  We grab the
   window (not the back-buffer Pixmap): a Pixmap carries no visual, so XGetImage
   leaves its RGB masks zero and every pixel decodes to black.  Captured at the
   window's actual size (a WM may have resized it) and only when it is viewable.
   On any visual but TrueColor the pixels are decoded through the window's own
   colormap, so a palette display dumps the colours the window shows.
   Written to a temp file and renamed atomically by the caller. */
static int wpe_x_dump_ppm(const char *path)
{
 XWindowAttributes wa;
 int (*old_handler)(Display *, XErrorEvent *);
 int w, h;
 XImage *img;
 FILE *fp;
 int x, y;
 unsigned char (*cmap_rgb)[3] = NULL;

 if (!e_x_conn_usable("the frame dump"))
  return -1;
 if (!WpeXInfo.window
     || !XGetWindowAttributes(WpeXInfo.display, WpeXInfo.window, &wa)
     || wa.map_state != IsViewable)
  return -1;
 w = wa.width;
 h = wa.height;
 if (w <= 0 || h <= 0)
  return -1;
 /* XGetImage on a window BadMatches if the requested rectangle is not wholly
    on-screen.  Clamp to the screen size so an over-large window (e.g. a bad
    font metric under a headless X server) still yields its visible top-left
    corner instead of failing. */
 {
  int screen_w = DisplayWidth(WpeXInfo.display, WpeXInfo.screen);
  int screen_h = DisplayHeight(WpeXInfo.display, WpeXInfo.screen);
  if (w > screen_w) w = screen_w;
  if (h > screen_h) h = screen_h;
 }

 g_x_dump_error = 0;
 XSync(WpeXInfo.display, False);
 old_handler = XSetErrorHandler(wpe_x_dump_errh);
 img = XGetImage(WpeXInfo.display, WpeXInfo.window, 0, 0, w, h,
                 AllPlanes, ZPixmap);
 XSync(WpeXInfo.display, False);
 XSetErrorHandler(old_handler);
 if (g_x_dump_error || !img)
 {
  if (img)
   XDestroyImage(img);
  return -1;
 }
 if (wpe_x_dump_uses_colormap(wa.visual))
 {
  cmap_rgb = wpe_x_dump_read_colormap(wa.colormap, wa.visual);
  if (!cmap_rgb) { XDestroyImage(img); return -1; }
 }
 fp = fopen(path, "wb");
 if (!fp) { free(cmap_rgb); XDestroyImage(img); return -1; }
 fprintf(fp, "P6\n%d %d\n255\n", w, h);
 for (y = 0; y < h; y++)
  for (x = 0; x < w; x++)
  {
   unsigned long px = XGetPixel(img, x, y);
   unsigned char rgb[3];
   if (cmap_rgb)
    wpe_x_dump_colormap_rgb(wa.visual, cmap_rgb, px, rgb);
   else
    wpe_x_dump_mask_rgb(img, px, rgb);
   fwrite(rgb, 1, 3, fp);
  }
 fclose(fp);
 free(cmap_rgb);
 XDestroyImage(img);
 return 0;
}
#endif /* NO_XWINDOWS */

#ifdef NEWSTYLE
/**
 * e_x_clear_inside_window - No frame line is left inside a window's text.
 * @f: the window.
 *
 * Only cells of the screen are cleared, on all four sides: on a very small
 * screen a window can be larger than the screen.
 */
static void e_x_clear_inside_window(const FENSTER *f)
{
 int top = f->a.y + 1 > 0 ? f->a.y + 1 : 0;
 int left = f->a.x + 1 > 0 ? f->a.x + 1 : 0;
 int right = f->e.x < MAXSCOL ? f->e.x : MAXSCOL;
 int bottom = f->e.y < MAXSLNS ? f->e.y : MAXSLNS;
 int i, j;

 for (i = top; i < bottom; i++)
  for (j = left; j < right; j++)
   extbyte[i * MAXSCOL + j] = 0;
}
#endif

/* The presses made before a frame: the server's time of the frame, 0 when it
   gave none, and of the last press up to then. */
typedef struct
{
 Time frame;
 Time latest;
} EXPressesBefore;
/* The server's time of the last press taken from the queue, 0 before any. */
static Time s_x_press_taken;

/** e_x_probe_latest_press - Note the time of a queued button press made before
    the frame; every event stays queued. */
static Bool e_x_probe_latest_press(Display *dpy, XEvent *ev, XPointer arg)
{
 EXPressesBefore *before = (EXPressesBefore *)arg;

 (void)dpy;
 if (ev->type != ButtonPress || ev->xbutton.button < Button1 ||
     ev->xbutton.button > Button3)
  return False;
 if (before->frame == 0 ||
     (int32_t)(uint32_t)(ev->xbutton.time - before->frame) <= 0)
  before->latest = ev->xbutton.time;
 return False;
}

/* The window's property whose change tells the time of a frame. */
static Atom e_x_frame_atom;

/** e_x_is_frame_mark - Is this the server's answer to e_x_mark_frame? */
static Bool e_x_is_frame_mark(Display *dpy, XEvent *ev, XPointer arg)
{
 (void)dpy;
 (void)arg;
 return ev->type == PropertyNotify && ev->xproperty.window == WpeXInfo.window &&
        ev->xproperty.atom == e_x_frame_atom;
}

/**
 * e_x_mark_frame - Ask the server for the time at which it has drawn the frame.
 *
 * The property holds nothing; the server says when it wrote it, in its order
 * behind the frame's drawing.
 */
static void e_x_mark_frame(void)
{
 if (!e_x_conn_usable("the frame's mark"))
  return;
 if (e_x_frame_atom == None)
  e_x_frame_atom = XInternAtom(WpeXInfo.display, "_XWPE_FRAME", False);
 XChangeProperty(WpeXInfo.display, WpeXInfo.window, e_x_frame_atom, XA_STRING, 8,
                 PropModeReplace, (unsigned char *)"", 0);
}

/**
 * e_x_send_frame - Send what a refresh drew to the server, and tell the click
 * owner, when it asks, which presses were made before it could be seen.
 *
 * What the user gets: a click made on a list that was still there never acts
 * on what the list covered, and one made on the new screen acts, also when the
 * line to the display is slow.  After XSync every press made before the frame
 * was drawn is in the queue or was taken from it, and the frame's own time
 * tells it from a later one.
 */
static void e_x_send_frame(void)
{
 XEvent ev;
 EXPressesBefore before = { 0, s_x_press_taken };
 int asked;

 if (!e_x_conn_usable("the frame's send"))
  return;
 asked = e_click_screen_ask();
 if (asked)
  e_x_mark_frame();
 XFlush(WpeXInfo.display);
 if (!asked || !e_x_conn_step_usable())
  return;
 e_click_frame_slow_test();
 XSync(WpeXInfo.display, False);
 if (!e_x_conn_step_usable())
  return;
 while (XCheckIfEvent(WpeXInfo.display, &ev, e_x_is_frame_mark, NULL))
  before.frame = ev.xproperty.time;
 XCheckIfEvent(WpeXInfo.display, &ev, e_x_probe_latest_press, (XPointer)&before);
 e_click_screen_shows(before.latest != 0, (uint32_t)before.latest);
}

/**
 * e_x_refresh - Paint what changed and put it on the window.
 *
 * What the user gets: the screen follows the edit at once, and a server that
 * is gone gets no request at all.  Every path that asks for a refresh (a key,
 * a drag that ends, an Expose, the emergency save's own boxes) is then the
 * way the editor reaches its end instead of reaching libXrender with a window
 * that no longer exists.
 * Return: 0.
 */
int e_x_refresh()
{
   int i, j, cur_tmp = cur_on;

   if (!e_x_conn_usable("the refresh"))
    return(0);
#ifdef NEWSTYLE
   /* Clear extbyte for window interiors (shadow fix) */
   for (i = 1; i <= WpeEditor->mxedt; i++)
    e_x_clear_inside_window(WpeEditor->f[i]);
#endif
   fk_cursor(0);

#ifdef HAVE_XFT
   if (e_x_backbuf_exists())
   {
#ifdef HAVE_CAIRO
    if (WpeRender.draw_rect)
     e_x_refresh_cairo();
    else
#endif /* HAVE_CAIRO */
     e_x_refresh_xft();
   }
   else
#endif /* HAVE_XFT */
   {
    /* The core X font path (fallback when no Xft) */
    /* A cell that differs may send a request of its own here too, so the
       connection is asked a cell and not a row: a loss found inside one of
       them leaves the cells after it alone (e_x_render_dirty_cells). */
    for (i = 0; i < MAXSLNS && e_x_conn_step_usable(); i++)
    for (j = 0; j < MAXSCOL && e_x_conn_step_usable(); j++)
    {
     int sc = e_gt_char(j, i);
     int sa = e_gt_col(j, i);
     int sab = ATTR_BASE(sa);   /* 16-colour indices; sa keeps any TC flag for
                                   the dirty-check below */
     { int _n = i * MAXSCOL + j;
     if (sc != altschirm[_n].ch || sa != altschirm[_n].attr
#ifdef NEWSTYLE
         || extbyte[_n] != altextbyte[_n]
#endif
        )
     {
      e_x_core_put(sc, j, i, WpeXInfo.colors[sab % 16],
        WpeXInfo.colors[sab / 16]);
      altschirm[_n] = schirm[_n];
#ifdef NEWSTYLE
      e_print_xrect(j, i, _n);
      altextbyte[_n] = extbyte[_n];
#endif
     }
    } } /* _n block */
   e_x_core_flush();
#ifndef NOXCACHE
#ifdef NEWSTYLE
   if (e_x_conn_step_usable())
    e_flush_xrect();
#endif
#endif
   } /* end of non-Xft path */

   fk_cursor(cur_tmp);
   /* The cell loop is where Xlib reports a broken connection, from inside the
      one call that flushed or waited for a reply: the cursor, the present and
      the flush after it are then left alone.  Silently, because this
      refresh's own refusal is already in the trace. */
   if (e_x_conn_step_usable())
    fk_show_cursor();
   if (e_x_conn_step_usable() && WpeRender.flush_all)
    WpeRender.flush_all();
   e_x_send_frame();
#ifndef NO_XWINDOWS
   {
    /* Mirror each painted frame to XWPE_X_DUMP (a PPM), like the Wayland dump,
       for headless X11 verification under Xvfb. */
    static const char *dump_path;
    static int dump_read;
    if (!dump_read) { dump_path = getenv("XWPE_X_DUMP"); dump_read = 1; }
    if (dump_path && *dump_path && WpeXInfo.window)
    {
     char tmp[WPE_PATH_SIZE];
     if (wpe_path_copy(tmp, sizeof tmp, dump_path) == 0 &&
         wpe_path_cat(tmp, sizeof tmp, ".tmp") == 0 &&
         wpe_x_dump_ppm(tmp) == 0)
      rename(tmp, dump_path);
    }
   }
#endif
   return(0);
}

/* The key reader's ConfigureNotify: drain the queued configures down to the
   final size and take it (e_x_apply_size).  Returns 1 with the new pixel
   size (*pw,*ph) and the old grid (*old_scol,*old_slns) when the grid
   changed, 0 otherwise; the caller then has the layout owner lay the editor
   out again.  A size that arrives while a command runs is only noted
   (e_x_answer_configure) and taken by the same e_x_apply_size later. */
static int e_x_apply_size(int raw_w, int raw_h, int *pw, int *ph,
                          int *old_scol, int *old_slns);

static int e_x_apply_configure(XEvent *report, int *pw, int *ph,
                               int *old_scol, int *old_slns)
{
 if (!e_x_conn_usable("the window size"))
  return 0;
 while (XCheckTypedWindowEvent(WpeXInfo.display, WpeXInfo.window,
        ConfigureNotify, report))
  ;
 return e_x_apply_size(report->xconfigure.width, report->xconfigure.height,
                       pw, ph, old_scol, old_slns);
}

/* The size a window had been given while the editor could not take it: the
   serve path (a command runs) and the live-resize hook only store it, and
   the key reader applies it, grid, buffers and layout together, before it
   paints anything (e_x_apply_pending_resize).  Taking it earlier changed
   MAXSCOL while schirm was still the old size. */
static int e_x_size_pending;
static int e_x_size_pending_w, e_x_size_pending_h;

static void e_x_set_pending_size(int raw_w, int raw_h)
{
 e_x_size_pending = 1;
 e_x_size_pending_w = raw_w;
 e_x_size_pending_h = raw_h;
}

/**
 * e_x_fit_frame_to_grid - Make the Xft draw and the back buffer the pixel
 * size of the grid in use.
 * @pw: @ph: receive that pixel size.
 *
 * The frame follows the grid, not the window: a grid the editor kept or
 * clamped is smaller than its window, and the rest is the window's own
 * background.  A change of the cell's pixels (a monitor of another density)
 * changes the size without changing the grid, and is caught here.
 * Return: 1 when the frame was made again, 0 when it already had the size.
 */
static int e_x_fit_frame_to_grid(int *pw, int *ph)
{
 int w = MAXSCOL * WpeXInfo.font_width;
 int h = MAXSLNS * WpeXInfo.font_height;

 *pw = w;
 *ph = h;
#ifdef HAVE_XFT
 if (WpeXInfo.xftfont && (w != e_x_frame_w || h != e_x_frame_h))
 {
  e_x_resize_frame(w, h);
  e_x_frame_w = w;
  e_x_frame_h = h;
  return 1;
 }
#endif
 return 0;
}

/**
 * e_x_apply_size - Take a window size: snap it to whole cells, give the grid
 * owner the size, and make the Xft draw and back buffer follow the grid.
 * @raw_w: @raw_h: the window's size in pixels.
 * Return: 1 with the grid's pixel size and the old grid when the editor must
 * lay out and paint again (the grid changed, or the frame was made again for
 * a cell of other pixels); 0 otherwise.  A refused size answers 0: the grid
 * and its frame are what they were.
 */
static int e_x_apply_size(int raw_w, int raw_h, int *pw, int *ph,
                          int *old_scol, int *old_slns)
{
 int cols, rows, frame_made;
 WpeGridTake took;

 /* A mixed-DPI monitor move changes the backing scale under libx11-compat; the
    font is reloaded to the new density before the grid is snapped so the glyph
    size tracks the destination monitor (no-op on a real X server). The frame
    is then fitted to the grid's pixels, which the new font_width/height
    change even when the cell count does not. */
 e_x_refit_font_for_dpi();
 e_x_grid_of_pixels(raw_w, raw_h, &cols, &rows);
 took = e_screen_take(cols, rows, old_scol, old_slns);
 frame_made = e_x_fit_frame_to_grid(pw, ph);
 return took == WPE_GRID_CHANGED || frame_made;
}

/**
 * e_x_answer_expose - Repaint the part of the window an Expose event names.
 * @report: the event, which may be replaced by a later one of the same
 * window that this answer reads ahead.
 *
 * Whoever covered the window and moved away gets the editor's picture back
 * from the back buffer, or, in the core-font state with no buffer, from the
 * screen cells.  Every Expose already waiting is answered in the same run (one
 * refresh for the whole run without a buffer).  With a buffer, a pending size
 * change is taken first: the layout repaints after it, so the old picture
 * would only flash.  This is the one place an Expose is handled.
 */
static void e_x_answer_expose(XEvent *report)
{
 XExposeEvent *expose_report = (XExposeEvent *)report;

 if (!e_x_conn_usable("the event queue"))
  return;
 if (e_x_backbuf_exists() &&
     XCheckTypedWindowEvent(WpeXInfo.display, WpeXInfo.window,
      ConfigureNotify, report))
 {
  XPutBackEvent(WpeXInfo.display, report);
  return;
 }
 do {
  e_x_backbuf_restore(expose_report->x, expose_report->y,
    expose_report->width, expose_report->height);
 } while (XCheckTypedWindowEvent(WpeXInfo.display, WpeXInfo.window,
          Expose, report));
 e_x_backbuf_restore_done();
 wpe_ui_trace("x11 expose answered");
}

/**
 * e_x_repaint_resized - X11's repaint of the desk after a resize.
 *
 * Called only by the layout owner's walk.  X11's own repaint frees every
 * window's saved view and reallocates the grid and the back buffer, so the
 * views are not freed first as on the terminal.
 */
static void e_x_repaint_resized(void)
{
 if (WpeEditor != NULL)
  e_x_repaint_desk(WpeEditor->f[WpeEditor->mxedt]);
}

/**
 * e_x_answer_configure - Take the window's new size while the editor waits
 * for something else (a command run in a window of its own).
 * @report: the ConfigureNotify event.
 *
 * Only the final size is kept.  The grid, the screen buffers and the layout
 * follow together at the top of the key reader (e_x_apply_pending_resize),
 * where nothing is being drawn: the editor still paints the frame it left
 * when the command ends, and that must be the old grid's.
 */
static void e_x_answer_configure(XEvent *report)
{
 if (!e_x_conn_usable("the event queue"))
  return;
 while (XCheckTypedWindowEvent(WpeXInfo.display, WpeXInfo.window,
        ConfigureNotify, report))
  ;
 e_x_set_pending_size(report->xconfigure.width, report->xconfigure.height);
}

/**
 * e_x_apply_pending_resize - Take a size noted while the editor was busy.
 *
 * Called first thing in the key reader, before anything is refreshed, and by
 * the loops that read no keys between two events (e_x_take_noted_resize, for
 * a program's run and a scrollbar drag): the grid and buffers change, the
 * window shows the back buffer, and the layout owner lays the windows and
 * every box out again.  The loops call it only outside a callback of the
 * editor's loop (wpe_paint_loop_resized), so no paint is running.  A size noted before the
 * server went away is not taken after it: the pending size stays noted, which
 * costs one refusal line per key read and no request.
 * Return: non-zero when the grid changed (the reader returns the resize
 * sentinel).
 */
static int e_x_apply_pending_resize(void)
{
 int pw, ph, old_scol, old_slns;

 if (!e_x_conn_usable("the window size"))
  return 0;
 if (!e_x_size_pending)
  return 0;
 e_x_size_pending = 0;
 if (!e_x_apply_size(e_x_size_pending_w, e_x_size_pending_h, &pw, &ph,
                     &old_scol, &old_slns))
  return 0;
 e_x_backbuf_present(0, 0, pw, ph);
 wpe_layout_screen_resized(old_scol, old_slns);
 return 1;
}

/**
 * e_x_serve_display - Answer the window's repaint and resize events while
 * the editor waits for something else (a command run in a window of its
 * own).
 *
 * Keys and clicks stay queued for the editor's own reader.
 */
static void e_x_serve_display(void)
{
 XEvent report;

 if (!e_x_conn_usable("the event queue"))
  return;
 while (XCheckMaskEvent(WpeXInfo.display, ExposureMask | StructureNotifyMask,
                        &report) == True)
 {
  if (report.type == Expose)
   e_x_answer_expose(&report);
  else if (report.type == ConfigureNotify)
   e_x_answer_configure(&report);
 }
}

/**
 * e_x_take_noted_resize - Take a size the window's events have noted, for a
 * loop that reads no keys (a program's run, a scrollbar drag).
 *
 * The queued configure and expose events are answered, then the size is
 * taken as the key reader takes it at its top.  What the user gets: the
 * window of a running program or of a drag follows the window the moment it
 * is resized, not when the loop ends.
 * Return: non-zero when the desk was laid out for a new size.
 */
static int e_x_take_noted_resize(void)
{
 e_x_serve_display();
 if (e_x_apply_pending_resize() || wpe_layout_run_pending())
  return 1;
 return 0;
}

extern int e_utf8_to_codepoint(unsigned char *buf, int len);
extern int e_utf8_charlen(unsigned char c);

static unsigned char e_x_pending_utf8[BUFSIZE];
static int e_x_pending_utf8_len;
static int e_x_pending_utf8_pos;

/**
 * e_x_utf8_codepoint - The character one UTF-8 sequence spells.
 * @buf, @len: the sequence.
 *
 * What the user gets: a decoded character is text or U+FFFD and never the
 * number of an editor key.  A single ASCII byte is itself.
 * Return: the code, or what e_utf8_to_codepoint gave (0 or less) when the
 * sequence spells nothing.
 */
static int e_x_utf8_codepoint(unsigned char *buf, int len)
{
 int cp;

 if (len == 1 && buf[0] < 0x80)
  return buf[0];
 cp = e_utf8_to_codepoint(buf, len);
 if (cp <= 0)
  return cp;
 return wpe_text_code(cp);
}

static int e_x_next_pending_utf8(void)
{
 if (e_x_pending_utf8_pos >= e_x_pending_utf8_len)
  return -1;
 int len = e_utf8_charlen(e_x_pending_utf8[e_x_pending_utf8_pos]);
 if (len > e_x_pending_utf8_len - e_x_pending_utf8_pos)
 {
  e_x_pending_utf8_len = e_x_pending_utf8_pos = 0;
  return -1;
 }
 int cp = e_x_utf8_codepoint(e_x_pending_utf8 + e_x_pending_utf8_pos, len);
 e_x_pending_utf8_pos += len;
 if (e_x_pending_utf8_pos >= e_x_pending_utf8_len)
  e_x_pending_utf8_len = e_x_pending_utf8_pos = 0;
 return cp;
}

/**
 * e_x_mods - The modifiers a key event carried, as the key table reads them.
 * @state: the XKeyEvent state mask.
 *
 * Alt is whichever modifier the server maps to it (WpeXInfo.altmask), as
 * for every other Alt test of this reader.
 * Return: WPE_MOD_* bits.
 */
static unsigned e_x_mods(unsigned int state)
{
 unsigned mods = WPE_MOD_NONE;

 if (state & ShiftMask)
  mods |= WPE_MOD_SHIFT;
 if (state & ControlMask)
  mods |= WPE_MOD_CTRL;
 if (state & WpeXInfo.altmask)
  mods |= WPE_MOD_ALT;
 return(mods);
}

/**
 * e_x_table_key - The editor key for a keysym the key table binds.
 * @keysym: the key's symbol; @mods: the modifiers held (WPE_MOD_*).
 *
 * Function keys, the cursor block, Shift+Tab, Break (and Ctrl+Pause, which a
 * PC keyboard reaches X as) and the Sun keys give the same code here as on
 * the terminal and on Wayland.
 * Return: the key code, or 0 when the symbol is not a bound key (a letter,
 * a dead key, a modifier), so the caller goes on with the text it produced.
 */
static int e_x_table_key(KeySym keysym, unsigned mods)
{
 WpeBaseKey base;

 if (!wpe_key_from_keysym((unsigned long)keysym, &mods, &base))
  return(0);
 return(wpe_key_code(base, mods));
}

/* The keyboard groups (layouts) XKB offers at most. */
#define E_X_XKB_GROUPS_MAX 4

/**
 * e_x_chord_codepoint - The character of the physical key behind a chord.
 * @keycode: the key.
 *
 * Reads the first layout of the keyboard map that has a Latin letter on the
 * key, so Ctrl-S is Save on a Cyrillic or Greek layout too, where the
 * current layout would give the layout's own letter.  A key with no Latin
 * letter gives its first layout's symbol when that is a digit, punctuation,
 * Space or Tab.
 * Return: the codepoint, or 0 when the key is none of those.
 */
static int e_x_chord_codepoint(KeyCode keycode)
{
 KeySym first = NoSymbol, sym;
 int group;

 for (group = 0; group < E_X_XKB_GROUPS_MAX; group++)
 {
  sym = e_x_key_sym(keycode, group);
  if (sym == NoSymbol)
   continue;
  if (first == NoSymbol)
   first = sym;
  if (wpe_keysym_is_chord_letter((unsigned long)sym))
   return(wpe_keysym_chord_codepoint((unsigned long)sym));
 }
 if (first == NoSymbol)
  return(0);
 return(wpe_keysym_chord_codepoint((unsigned long)first));
}

/**
 * e_x_chord_code - The editor's code for a key pressed with Ctrl or Alt.
 * @ev: the key event; @state: its modifier mask.
 *
 * One call to the key owner, so Ctrl-Shift-P, Alt-Shift-S and Ctrl-H are the
 * same codes here as on the terminal and on Wayland.  The distinct Ctrl
 * codes are returned as they are; the editor folds them once, where it
 * takes a key (wpe_binding_fold).
 * Return: the code, or 0 when the chord is not one the owner knows (the
 * caller goes on with the character the key typed).
 */
static int e_x_chord_code(XKeyEvent *ev, unsigned int state)
{
 unsigned mods = e_x_mods(state);
 int codepoint;

 if (!(mods & (WPE_MOD_CTRL | WPE_MOD_ALT)))
  return(0);
 codepoint = e_x_chord_codepoint(ev->keycode);
 if (codepoint == 0)
  return(0);
 return(wpe_key_code_char(codepoint, mods));
}

static int e_x_first_utf8_codepoint(unsigned char *buf, int len)
{
 int first_len = e_utf8_charlen(buf[0]);
 if (first_len > len)
  return -1;
 int cp = e_x_utf8_codepoint(buf, first_len);
 if (cp > 0 && len > first_len)
 {
  int tail = len - first_len;
  if (tail > BUFSIZE)
   tail = BUFSIZE;
  memcpy(e_x_pending_utf8, buf + first_len, tail);
  e_x_pending_utf8_len = tail;
  e_x_pending_utf8_pos = 0;
 }
 return cp;
}

/**
 * e_x_byte_code - The code of the one byte a key typed.
 * @byte: the byte XLookupString gave.
 *
 * What the user gets: in a locale that is not UTF-8 a key makes one byte of
 * its character set (Latin-1 y with a diaeresis is 0xFF) and it is inserted
 * as that letter.  A control byte stays the control key it is.
 * Return: the character, or the control byte.
 */
static int e_x_byte_code(unsigned char byte)
{
 if (byte < WPE_TEXT_FIRST)
  return(byte);
 return(wpe_text_code(byte));
}

/**
 * e_x_alt_byte_code - Alt with the one byte a key typed, as ESC and that
 * byte would be read in a terminal.
 * @byte: the byte; @state: the event's modifier mask.
 *
 * For a key the chord owner did not place (punctuation the layout shifts):
 * the user still gets the Alt chord a terminal gives for the same byte.
 * Return: the code, or 0.
 */
static int e_x_alt_byte_code(unsigned char byte, unsigned int state)
{
 if (state & ShiftMask)
  return(e_tast_sim(toupper(byte)));
 return(e_tast_sim(byte));
}

/* The keysym and modifier state of the last key press, for the key-codes view. */
static KeySym e_x_key_noted_keysym = NoSymbol;
static unsigned int e_x_key_noted_state = 0;

/**
 * e_x_key_facts - What the last key press was, as text.
 * @facts: out; raw holds the keysym and the modifiers X reported, protocol
 *   says that X reports keys whole.
 *
 * The key-codes view reads this: a graphical display has no bytes, so it names
 * the keysym the way xev does.
 */
static void e_x_key_facts(WpeKeyFacts *facts)
{
 const char *name;

 facts->raw[0] = '\0';
 WPE_FMT_SHOWN(facts->protocol, "X11 key events, no protocol to ask");
 if (!e_x_conn_usable("the key facts"))
  return;
 if (e_x_key_noted_keysym == NoSymbol)
  return;
 name = XKeysymToString(e_x_key_noted_keysym);
 if (name != NULL)
  WPE_FMT_SHOWN(facts->raw, "keysym %s (0x%lx), state 0x%x", name,
                (unsigned long)e_x_key_noted_keysym, e_x_key_noted_state);
}

/* The key the user holds down: its keycode, the editor's code it gave, the
   number of the press that began the hold, and whether it is still down. */
static unsigned int  e_x_hold_keycode = 0;
static int           e_x_hold_key = 0;
static unsigned long e_x_hold_id = 0;
static int           e_x_hold_down = 0;
static int           e_x_release_pending = 0;   /* its release came; a press at the same time cancels it */
static Time          e_x_release_time = 0;
/* The release of a key whose press never came here, and its time: a press of the same time is its repeat. */
static unsigned int  e_x_unseen_keycode = 0;
static Time          e_x_unseen_time = 0;

/**
 * e_x_note_key_release - Follow a key let go, for the Alt keys held.
 * @ev: the KeyRelease event.
 *
 * What the user gets: after the right Alt key is let go the left one is Alt
 * again for the next key, and the other way round.  The server tells the
 * side of an Alt key only in the key's own event, so the editor follows the
 * presses and the releases of those keys itself.
 */
static void e_x_note_key_release(XKeyEvent *ev)
{
 e_x_im_note_modifier(XLookupKeysym(ev, 0), 0);
 if (!e_x_hold_down || ev->keycode != e_x_hold_keycode) {
  e_x_unseen_keycode = ev->keycode;      /* pressed before the keyboard came here: its press was another window's */
  e_x_unseen_time = ev->time;
  return;
 }
 /* Where the server does not mark its auto-repeat, a repeat is a release and
    a press of the same key at the same time: the release is kept, unconfirmed,
    and the press that follows it at the same time cancels it (the hold goes
    on); any other press, and any other release, confirms it. */
 e_x_release_pending = 1;
 e_x_release_time = ev->time;
}

/**
 * e_x_key_hold - Is this key the one the user holds down now?
 * @key: the editor's code of a key.
 * Return: 0 when it is not held (let go, another key, focus lost), else the
 * number of the press that began the hold: a repeat of the held key has the
 * same number, a new press a new one.
 */
static unsigned long e_x_key_hold(int key)
{
 /* A release that no press has confirmed or cancelled yet is not taken for
    a release: its press, when the server repeats that way, comes next. */
 return (e_x_hold_down && key == e_x_hold_key) ? e_x_hold_id : 0;
}

/**
 * e_x_note_key_press - Follow a key press for e_x_key_hold.
 * @ev: the KeyPress event; @c: the code it gave, 0 for none.
 *
 * A press of the key that is down already is a repeat; any other press, or
 * a press after the release, begins a new hold.
 */
static void e_x_note_key_press(const XKeyEvent *ev, int c)
{
 if (c == 0)
  return;
 if (e_x_unseen_keycode != 0 && ev->keycode == e_x_unseen_keycode && ev->time == e_x_unseen_time) {
  wpe_paint_keyboard_came();     /* the repeat of a key held since another window: no new press, the second runs again */
  return;
 }
 if (e_x_hold_down && e_x_release_pending)
 {
  if (ev->keycode == e_x_hold_keycode && ev->time == e_x_release_time)
  {
   e_x_release_pending = 0;      /* a release and a press of one time: one repeat */
   return;
  }
  e_x_hold_down = 0;             /* the release was real */
  e_x_release_pending = 0;
 }
 if (e_x_hold_down && ev->keycode == e_x_hold_keycode)
  return;
 e_x_hold_down = 1;
 e_x_hold_keycode = ev->keycode;
 e_x_hold_key = c;
 e_x_hold_id++;
}

/**
 * e_x_focus_changed - The keyboard came to the window or left it.
 * @ev: the FocusIn or FocusOut event.
 *
 * What the user gets: no key is held here any more once it left, a half typed
 * accent goes, and a question that opened while he was elsewhere has its
 * second from the moment he is back (wpe_paint_keyboard_came).
 */
static void e_x_focus_changed(const XFocusChangeEvent *ev)
{
 if (ev->type == FocusOut)
  e_x_hold_down = 0;
 else
  wpe_paint_keyboard_came();
 e_x_im_focus_event(ev);
}

/**
 * e_x_option_hint_say - Explain, once, why an Option key is not Alt.
 * @keysym: the key symbol the input owner decoded, NoSymbol when it kept the
 * key (then nothing is said).
 *
 * What the user sees: on XQuartz with no Alt key bound, the first press of
 * the Option key puts one line on the status row naming the setting that
 * makes it Alt, so an Alt menu that does not open is explained.  The line is
 * said once per session.
 */
static void e_x_option_hint_say(KeySym keysym)
{
 FENSTER *f;
 const char *hint;

 if (!e_x_im_option_hint_armed())
  return;
 if (!WpeEditor || WpeEditor->mxedt < 0)
  return;
 f = WpeEditor->f[WpeEditor->mxedt];
 hint = e_x_im_option_hint_take(keysym);
 if (hint)
  e_status_say_until_key(f, hint);
}

/**
 * e_x_key_press_code - The editor's code for one key press.
 * @ev: the KeyPress event.
 *
 * The one decoder of X11 key presses, for the editor's own read and for the
 * key a program started from the Run menu is sent, so the program gets the
 * arrow and function keys, Ctrl and Alt chords and typed characters exactly
 * as the editor would read them.
 * Return: the code, or 0 when the press gives none (a dead key waiting for
 * its letter, a modifier alone).
 */
static int e_x_key_press_decode(XKeyEvent *ev);

static int e_x_key_press_code(XKeyEvent *ev)
{
 int c = e_x_key_press_decode(ev);

 e_x_note_key_press(ev, c);
 return(c);
}

static int e_x_key_press_decode(XKeyEvent *ev)
{
 KeySym keysym;
 int charcount;
 unsigned char buffer[BUFSIZE];
 unsigned int key_b;
 XKeyEvent seen;
 int c;

 /* Which Alt key is held decides whether the event is an Alt chord: the
    left key (by default) is Alt, the right one composes, so the state the
    rest of the reader and the input method see has no Alt bit for it. */
 seen = *ev;
 seen.state = e_x_im_alt_state(ev->state, WpeXInfo.altmask);
 charcount = e_x_im_lookup(&seen, (char *)buffer, BUFSIZE, &keysym);
 e_x_im_note_modifier(keysym, 1);
 e_x_option_hint_say(keysym);
 key_b = seen.state;
 e_x_key_noted_keysym = keysym;
 e_x_key_noted_state = key_b;
 /* A chord with Ctrl or Alt is decided by the key's place on the
    keyboard, not by the character the layout, a dead key or XQuartz's
    "Option-as-Compose" mode made of it (Alt+E would be the dead_acute
    keysym, Alt+B the integral glyph): the chord key owner turns the
    physical key's Latin letter and the modifiers into the code.  Eat any
    compose state the chord would otherwise leave armed, so the next plain
    letter is not turned into an accented character.  The input method's own
    half composition goes too. */
 c = e_x_chord_code(ev, key_b);
 if (c != 0)
 {
  e_x_im_reset();
  return(c);
 }
 /* The keys the table binds (function keys, the cursor block, Shift+Tab
    arriving as ISO_Left_Tab, Break, the Sun keys) are decoded by the
    one table every display shares. */
 c = e_x_table_key(keysym, e_x_mods(key_b));
 if (c != 0)
  return(c);
 if (charcount == 1)
 {
  if (*buffer == 127)
   return(wpe_key_code(WPE_KEY_DELETE, e_x_mods(key_b)));
  if ((key_b & ShiftMask) && (*buffer == '\t'))
   return(wpe_key_code(WPE_KEY_TAB, WPE_MOD_SHIFT));
  if (!(key_b & WpeXInfo.altmask))
   return(e_x_byte_code(*buffer));
  c = e_x_alt_byte_code(*buffer, key_b);
 }
 if (c != 0)
  return(c);
 if (charcount >= 2)
 {
  c = e_x_first_utf8_codepoint(buffer, charcount);
  if (c > 0)
   return(c);
 }
 return(0);
}

/* The ordinary mouse buttons; the wheel's are 4 and 5 and are not presses. */
#define E_X_LAST_BUTTON 3
#define X_WHEEL_UP_BUTTON   4
#define X_WHEEL_DOWN_BUTTON 5

/**
 * e_x_wheel_key - The scroll key a pointer button stands for.
 * @button: the button number of a ButtonPress.
 *
 * What the user gets: the wheel scrolls the view the same whether the press
 * is read by the key loop or taken off the queue by a screen owner.
 * Return: WPE_SCROLL_UP or WPE_SCROLL_DOWN for a wheel step, else 0.
 */
static int e_x_wheel_key(unsigned int button)
{
 if (button == X_WHEEL_UP_BUTTON)
  return(WPE_SCROLL_UP);
 if (button == X_WHEEL_DOWN_BUTTON)
  return(WPE_SCROLL_DOWN);
 return(0);
}

/* The modifier bits of a click report in e_mouse.k (every reader sets the same
   ones): Shift is 3, Ctrl 4, Alt 8, OR-ed together. */
#define E_X_CLICK_SHIFT E_MOUSE_MOD_SHIFT
#define E_X_CLICK_CTRL  E_MOUSE_MOD_CTRL
#define E_X_CLICK_ALT   E_MOUSE_MOD_ALT

/**
 * e_x_click_modifiers - Publish the modifiers held at a ButtonPress.
 * @key_b: the state field of the press.
 *
 * What the user gets: Ctrl+Shift held for a click reaches the editor as
 * both, whichever of the two places reads the press, and the same as it does
 * on Wayland; one modifier no longer hides the others.
 */
static void e_x_click_modifiers(unsigned int key_b)
{
 int k = 0;

 key_b = e_x_im_alt_state(key_b, WpeXInfo.altmask);
 if (key_b & ShiftMask)
  k |= E_X_CLICK_SHIFT;
 if (key_b & ControlMask)
  k |= E_X_CLICK_CTRL;
 if (key_b & WpeXInfo.altmask)
  k |= E_X_CLICK_ALT;
 e_mouse.k = k;
 wpe_ui_trace("x11 click modifiers k=%d", k);
}

/**
 * e_x_note_pointer_cell - Take the cell under a ButtonPress as the click's
 * place, and the server's time of the press as the click's time.
 * @press: the ButtonPress.
 *
 * What the user gets: the click lands on the cell that is drawn under the
 * pointer, at any window size.  The grid starts at the window's top left
 * corner and a cell is the font's, so the cell is the pixel divided by the
 * font's cell; the place is traced, so a test can compare it with the
 * pixel it sent.
 */
static void e_x_note_pointer_cell(const XButtonEvent *press)
{
 e_mouse.x = wpe_pixel_to_cell(press->x, WpeXInfo.font_width);
 e_mouse.y = wpe_pixel_to_cell(press->y, WpeXInfo.font_height);
 e_click_stamp(&e_mouse.when, press->time);   /* CurrentTime is 0: none given */
 if (press->time != CurrentTime)
  s_x_press_taken = press->time;
 wpe_ui_trace("x11 pointer %d,%d is cell %d,%d of %dx%d", press->x, press->y, e_mouse.x, e_mouse.y,
              MAXSCOL, MAXSLNS);
}

/**
 * e_x_press_is_beside - Was a button pressed beside the editor's window?
 * @press: the ButtonPress, its cell already noted.
 *
 * What the user gets: while a button held on the editor keeps the pointer's
 * grab, the server sends the editor a press made on another window.  That
 * press is not the editor's: it opens no menu and no Help here.
 * Return: 1 for such a press.
 */
static int e_x_press_is_beside(const XButtonEvent *press)
{
 /* cell MAXSCOL or MAXSLNS is the window's own margin past the last cell */
 return press->x < 0 || press->y < 0 ||
        e_mouse.x > MAXSCOL || e_mouse.y > MAXSLNS;
}

/**
 * e_x_button_press - What the key reader gets for a ButtonPress.
 * @press: the ButtonPress.
 *
 * A wheel step has a place too: the window under it scrolls.
 * Return: the wheel's scroll key, a click as its negative button mask, or 0
 * for a press that is not the editor's.
 */
static int e_x_button_press(const XButtonEvent *press)
{
 int c;

 e_x_note_pointer_cell(press);
 if (e_x_press_is_beside(press))
  return 0;
 c = e_x_wheel_key(press->button);
 if (c != 0)
  return c;
 e_x_click_modifiers(press->state);
 if (press->button == 1) c |= 1;
 if (press->button == 2) c |= 2;
 if (press->button == 3) c |= 4;
 e_mouse.b = c;
 return -c;
}

/**
 * e_x_press_counts - Is a queued press something the user pressed?
 * @report: a KeyPress or a ButtonPress.
 *
 * A modifier alone and a wheel step are not counted among the keys a
 * question ignored.
 * Return: non-zero for a key with a code or an ordinary button.
 */
static int e_x_press_counts(XEvent *report)
{
 if (report->type == ButtonPress)
  return report->xbutton.button >= 1 && report->xbutton.button <= E_X_LAST_BUTTON;
 return e_x_key_press_code(&report->xkey) > 0;
}

/**
 * e_x_check_press - Take the next key or button press off the queue, without
 * waiting, and follow the key releases in front of it.
 * @report: receives the press.
 *
 * What the user gets: a reader that takes the presses ahead of the rest of
 * the queue (a box waiting for a key, a question dropping what was typed
 * before it) still sees an Alt key let go, so the Alt key that is held down
 * in the editor's mind is the one that is held down in the user's hand.  A
 * release taken here is only followed, never answered.
 * Return: True when a press was taken, False when the queue has none.
 */
static Bool e_x_check_press(XEvent *report)
{
 while (XCheckMaskEvent(WpeXInfo.display,
                        KeyPressMask | KeyReleaseMask | ButtonPressMask,
                        report))
 {
  if (report->type != KeyRelease)
   return True;
  e_x_note_key_release(&report->xkey);
 }
 return False;
}

/**
 * e_x_type_ahead_drop - X11's part of a question: drop what was typed before it.
 * @pasted: not set; a paste on X11 is a key the question drops.
 *
 * What the user gets: keys and clicks typed before a question was shown are
 * not its answer.  The editor's output is sent and the server has answered
 * it (XSync) before the queue is read, so everything the user did before
 * that moment is in the queue.  It drops presses only, as e_x_kbhit does:
 * focus and expose events stay for their readers, and the Alt keys let go
 * in front of a press are followed.
 * Return: how many key and button presses went.
 */
static int e_x_type_ahead_drop(int *pasted)
{
 XEvent report;
 int dropped = 0;

 (void)pasted;
 if (!e_x_conn_usable("the event queue"))
  return 0;
 e_x_settle_output();
 while (e_x_check_press(&report))
  dropped += e_x_press_counts(&report);
 e_x_pending_utf8_len = e_x_pending_utf8_pos = 0;
 /* A dead key among the dropped presses must not wait for the user's next
    letter, in the editor's table or in the input method. */
 e_x_im_reset();
 return dropped;
}

/* Note a window pixel size the live-resize hook reports: clear the sub-cell
   band at the edges now, and leave the grid, its buffers and the layout to
   the key reader (e_x_apply_pending_resize), which takes only the last size
   noted.  Safe to call once per live-resize drag tick. */
static void e_x_apply_resize(int win_pixel_w, int win_pixel_h)
{
 int snap_w = (win_pixel_w / WpeXInfo.font_width) * WpeXInfo.font_width;
 int snap_h = (win_pixel_h / WpeXInfo.font_height) * WpeXInfo.font_height;
 /* The cell grid snaps DOWN to whole font cells, but under libx11-compat the
    window backing is the full physical pixel size.  That leaves a sub-cell
    remainder band at the right/bottom edge (< one font cell) that we never
    draw into: the back buffer's copy to the window only covers the snapped
    grid.  During a live-resize grow the shim carries the old backing over to
    avoid a flash, so stale pixels (e.g. the previous bottom function-key bar)
    survive in that band and show as a second, half-drawn bar.  Clear the band
    to the window background so only real grid content ever appears there.  Run
    this before the grid-unchanged early return so sub-cell growth (which
    enlarges the backing without changing the grid) is handled too.  Uses the
    same XClearArea path the shim uses for its own growth-margin clears, so the
    band matches the surrounding background and never flashes real content. */
 e_x_backbuf_clear_outside(win_pixel_w, win_pixel_h, snap_w, snap_h);
 /* The size is only noted here: the editor may be in the middle of a paint
    that still reads the old grid.  The key reader takes it at its top
    (e_x_apply_pending_resize), or at once when the hook runs inside one of
    the reader's own Xlib calls (e_x_live_resize_reflow). */
 e_x_set_pending_size(win_pixel_w, win_pixel_h);
}

/* Where the editor is when the window system gives it a size.  Under
   libx11-compat the hook below runs INSIDE whichever Xlib call pumped the
   platform's events, because AppKit holds the thread in a modal loop for the
   whole drag; a real X server never does that.  Wayland has the same
   difference (no synchronous pointer query, so the pump can run under a
   paint) and answers it with one apply point at the top of its reader.  Here
   the point is widened by the length of one Xlib call, and only the key
   reader's own calls are inside it: an XPending, and the flush and probe of
   the wait that sleeps for a key.  A size that arrives anywhere else (a
   paint's flush, the desk repaint's pointer poll, a hold, a callback) is
   only noted. */
static int e_x_at_take_point;     /* inside one Xlib call of the key reader */
static int e_x_live_taking;       /* a live take is running now */
static int e_x_live_took;         /* a live take changed the grid, not yet told */

/**
 * e_x_take_point_enter - The key reader is about to make one Xlib call at
 * which a size may be taken.
 *
 * Written by this function and e_x_take_point_leave only.  What the user
 * gets: a window dragged while the editor waits for a key follows the drag.
 */
static void e_x_take_point_enter(void)
{
 e_x_at_take_point = 1;
}

/** e_x_take_point_leave - The Xlib call of the take point has returned. */
static void e_x_take_point_leave(void)
{
 e_x_at_take_point = 0;
}

/**
 * e_x_live_take_allowed - May a size given now be taken at once?
 *
 * Only at a take point, and never under a take that is running: the layout
 * owner keeps a second walk pending, the take must not start another.
 */
static int e_x_live_take_allowed(void)
{
 return e_x_at_take_point && !e_x_live_taking;
}

/**
 * e_x_take_live_size - Take the newest noted size now, inside the Xlib call
 * the hook runs in.
 *
 * The same take the key reader would make as its next statement
 * (e_x_apply_pending_resize), earlier by no editor step.  When the grid
 * changed the reader hands the resize sentinel before it reads any key
 * (e_x_live_took_take), so a box's loop is told of its new size first.
 */
static void e_x_take_live_size(void)
{
 e_x_live_taking = 1;
 if (e_x_apply_pending_resize())
  e_x_live_took = 1;
 e_x_live_taking = 0;
}

/**
 * e_x_live_took_take - Did a live take change the grid since the reader last
 * asked?  Asking clears the answer.
 *
 * The reader calls it as the statement after each Xlib call of a take point
 * and returns WPE_RESIZE when it says yes, so no key is handed to a loop
 * whose geometry is still the old one.
 */
static int e_x_live_took_take(void)
{
 int took = e_x_live_took;

 e_x_live_took = 0;
 return took;
}

/**
 * e_x_refuse_read_under_take - Refuse a key read that starts inside a live
 * take.
 *
 * The take runs inside an Xlib call that the platform's modal loop holds: a
 * reader entered there would wait for a key for ever and the window would
 * freeze.  The walk reads no key (wpe_layout_say_pending), so nothing does
 * today; this keeps a future path that does from freezing the window.  The
 * reader answers with the cancel key, which every box closes on, and writes
 * a trace line so the path is found.
 * Return: 1 when the read is refused.
 */
static int e_x_refuse_read_under_take(void)
{
 if (!e_x_live_taking)
  return 0;
 wpe_ui_trace("key read under a live take");
 return 1;
}

/** e_x_live_took_pending - Is a live take not yet handed on?  Asking keeps it. */
static int e_x_live_took_pending(void)
{
 return e_x_live_took;
}

/* libx11-compat live-resize hook: invoked on each tick of the macOS modal
   resize loop with the live physical-pixel window size. */
static void e_x_live_resize_reflow(int win_pixel_w, int win_pixel_h)
{
 e_x_apply_resize(win_pixel_w, win_pixel_h);
 if (e_x_live_take_allowed())
  e_x_take_live_size();
}

/* The functions only libx11-compat has: one registers the reflow hook, the
   other says which Option keys act as Meta (Mod1).  Declared weak so a build
   against a real libX11 (symbols absent) links and no-ops; the names are in
   configure's xwpe_shim_hooks, which tells the Mach-O linker to leave them
   unresolved.  Where the linker takes no absent weak function at all the
   names are null here, so nothing refers to them. */
#ifdef NO_X11_SHIM_HOOKS
static void (*const libx11CompatRegisterLiveResizeReflow)(void (*)(int, int)) = NULL;
static void (*const libx11CompatSetOptionAsMeta)(int) = NULL;
#else
extern void libx11CompatRegisterLiveResizeReflow(void (*)(int, int))
 __attribute__((weak));
extern void libx11CompatSetOptionAsMeta(int) __attribute__((weak));
#endif

/** e_x_register_live_resize - Give libx11-compat the reflow hook, if it is there. */
void e_x_register_live_resize(void)
{
 if (libx11CompatRegisterLiveResizeReflow)
  libx11CompatRegisterLiveResizeReflow(e_x_live_resize_reflow);
}

/**
 * e_x_tell_shim_alt_sides - Ask the macOS window layer to give the Option
 * keys the editor takes as Alt as Alt, and let the others compose.
 *
 * What the user of a Mac gets: the left Option key opens the menus (Option-F
 * is Alt-F) while the right Option key types the characters of the layout,
 * @, [ and { included.  The shim's default is that Option composes; the
 * editor asks for its Alt sides once, at start, with the same bits as the
 * xwpe*altSide resource.  Under a real libX11 the call does not exist and
 * nothing happens.
 */
/**
 * e_x_shim_gives_option_sides - Does the window layer under the editor tell
 * the left Option key from the right one?
 *
 * What the user gets: the left Alt and right Alt split (left is Alt, right
 * types the layout's characters) is on where it gains something, the Mac
 * through libx11-compat, and off on a Linux X server, where the keys that
 * type @, [ and { are AltGr and never carry Alt, so taking Right Alt from
 * Alt would only break Right-Alt-F.
 * Return: non-zero under libx11-compat, 0 under a real libX11.
 */
int e_x_shim_gives_option_sides(void)
{
 return libx11CompatSetOptionAsMeta != NULL;
}

void e_x_tell_shim_alt_sides(void)
{
 if (!libx11CompatSetOptionAsMeta)
  return;
 libx11CompatSetOptionAsMeta(e_x_im_alt_sides());
 wpe_ui_trace("x11 option as meta sides=%d", e_x_im_alt_sides());
}

/* The text of a Copy, counted: the editor holds one reference as the current
   copy and each program that is taking it in pieces holds one, so a new Copy
   never cuts a transfer under way. */
typedef struct
{
 size_t        refs;
 size_t        len;
 unsigned char bytes[];
} EXText;

/* The copy that goes to one program in pieces (INCR): who it goes to, where
   in its text it is, and when it last moved.  One record for each asker (its
   window and property), so up to E_X_TRANSFERS programs may take a copy at
   once; a ninth takes the place of the one that moved longest ago. */
typedef struct
{
 int      active;
 Window   requestor;
 Atom     property, target;
 size_t   offset;
 EXText  *text;
 int64_t  last_ms;
} EXTransfer;

#define E_X_TRANSFERS         8
#define E_X_TRANSFER_SILENT_MS 60000L      /* an asker that takes nothing for this long is let go */

static EXText     *e_x_text_now;                 /* the current copy */
static EXTransfer  e_x_out[E_X_TRANSFERS];
static EXTransfer *e_x_serving;                  /* the transfer the event under work belongs to */

/**
 * e_x_text_new - Keep a copy of the text of a Copy, with one reference.
 * Return: the text, or NULL when memory ran out.
 */
static EXText *e_x_text_new(const char *utf8, size_t len)
{
 EXText *t = WpeMalloc(sizeof(EXText) + len + 1);

 if (t == NULL)
  return NULL;
 t->refs = 1;
 t->len = len;
 memcpy(t->bytes, utf8, len);
 t->bytes[len] = '\0';
 return t;
}

/** e_x_text_release - Give up one reference; the last one frees the text. */
static void e_x_text_release(EXText *t)
{
 if (t == NULL)
  return;
 if (--t->refs == 0)
  WpeFree(t);
}

/**
 * e_x_transfer_end - Let one transfer go and free its hold on the text.
 * @t: the transfer.
 */
static void e_x_transfer_end(EXTransfer *t)
{
 if (!t->active)
  return;
 t->active = 0;
 e_x_text_release(t->text);
 t->text = NULL;
}

/**
 * e_x_transfer_find - The transfer of one asker.
 * @window, @property: the asker's.
 * Return: the transfer, or NULL.
 */
static EXTransfer *e_x_transfer_find(Window window, Atom property)
{
 int i;

 for (i = 0; i < E_X_TRANSFERS; i++)
  if (e_x_out[i].active && e_x_out[i].requestor == window &&
      e_x_out[i].property == property)
   return &e_x_out[i];
 return NULL;
}

/**
 * e_x_transfer_slot - A record for a new transfer.
 *
 * What the user gets: a second and a third program may take a copy at the
 * same time.  Only when every record is busy does the one that moved longest
 * ago give way.
 * Return: a free record.
 */
static EXTransfer *e_x_transfer_slot(void)
{
 EXTransfer *oldest = &e_x_out[0];
 int i;

 for (i = 0; i < E_X_TRANSFERS; i++)
 {
  if (!e_x_out[i].active)
   return &e_x_out[i];
  if (e_x_out[i].last_ms < oldest->last_ms)
   oldest = &e_x_out[i];
 }
 e_x_transfer_end(oldest);
 return oldest;
}

/**
 * e_x_transfer_drop_silent - Let go of the askers that stopped taking pieces.
 *
 * What the user gets: a program that hangs in the middle of a paste does not
 * keep a big text in memory for the rest of the session.
 */
static void e_x_transfer_drop_silent(void)
{
 int64_t now = wpe_clock_ms();
 int i;

 for (i = 0; i < E_X_TRANSFERS; i++)
  if (e_x_out[i].active && now - e_x_out[i].last_ms > E_X_TRANSFER_SILENT_MS)
   e_x_transfer_end(&e_x_out[i]);
}

/* The most one piece of an INCR copy carries: under the request size every
   server allows (262140 bytes), so no piece fails for being too big. */
#define E_X_INCR_PIECE_BYTES 250000

/* The server counts a request in units of 4 bytes.  A ChangeProperty request
   puts before its data: opcode (1), mode (1), length (2), window (4),
   property (4), type (4), format (1), padding (3), number of data items (4):
   24 bytes.  A request longer than the plain length field holds (what the
   BIG-REQUESTS extension allows, and what XExtendedMaxRequestSize counts)
   has the length field 0 and a 4 byte length right after it: 28 bytes.  The
   data is padded to a whole unit, so the most it carries is the request size
   less those 28 bytes. */
#define E_X_REQUEST_UNIT_BYTES 4L
#define E_X_CHANGE_PROPERTY_HEADER_BYTES 28L

/**
 * e_x_one_request_bytes - The most text one request of the server carries.
 *
 * What the user gets: a copy that fits in one request goes to the other
 * program as one property, as every program expects; only a bigger one is
 * cut in pieces.  The size is what the server says it takes, the extended
 * size when the big-requests extension is there.
 * Return: bytes of text; 0 when the server's size is not a usable one.
 */
static size_t e_x_one_request_bytes(void)
{
 long units;
 long bytes;

 if (!e_x_conn_usable("the selection"))
  return 0;
 units = XExtendedMaxRequestSize(WpeXInfo.display);
 if (units <= 0)
  units = XMaxRequestSize(WpeXInfo.display);
 bytes = units * E_X_REQUEST_UNIT_BYTES - E_X_CHANGE_PROPERTY_HEADER_BYTES;
 return bytes > 0 ? (size_t)bytes : 0;
}

/**
 * e_x_incr_piece_bytes - The most one piece of an INCR copy carries.
 *
 * Return: E_X_INCR_PIECE_BYTES, or less when the server takes less.
 */
static size_t e_x_incr_piece_bytes(void)
{
 size_t one = e_x_one_request_bytes();

 return one < E_X_INCR_PIECE_BYTES ? one : E_X_INCR_PIECE_BYTES;
}

/**
 * e_x_give_text - Put the copied text in the asker's property, whole or by
 * INCR.
 * @se: the answer being built; its requestor, property and target are set.
 *
 * What the user gets: a big Cut or Copy (more than a request may carry)
 * arrives in the other program whole, in pieces it asks for one by one,
 * instead of an error and an empty paste.  Every program that asks gets
 * all of the text it asked for, at the same time as the others, and a new
 * Copy meanwhile does not cut it.
 */
static void e_x_give_text(XSelectionEvent *se)
{
 EXTransfer *t;
 long size;

 if (!e_x_conn_usable("the selection"))
  return;
 if (e_x_text_now->len <= e_x_one_request_bytes())
 {
  XChangeProperty(se->display, se->requestor, se->property, se->target, 8,
    PropModeReplace, e_x_text_now->bytes, (int)e_x_text_now->len);
  return;
 }
 t = e_x_transfer_find(se->requestor, se->property);
 if (t != NULL)
  e_x_transfer_end(t);
 t = e_x_transfer_slot();
 t->active = 1;
 t->requestor = se->requestor;
 t->property = se->property;
 t->target = se->target;
 t->offset = 0;
 t->text = e_x_text_now;
 t->text->refs++;
 t->last_ms = wpe_clock_ms();
 e_x_serving = t;
 size = (long)t->text->len;
 XSelectInput(se->display, se->requestor, PropertyChangeMask);
 XChangeProperty(se->display, se->requestor, se->property, WpeXInfo.incr_atom, 32,
   PropModeReplace, (unsigned char *)&size, 1);
}

/**
 * e_x_incr_next_piece - The asker took the last piece: give it the next, or
 * the empty one that ends the copy.
 * @ev: a PropertyNotify of the display.
 */
static void e_x_incr_next_piece(XPropertyEvent *ev)
{
 EXTransfer *t;
 size_t piece;

 if (!e_x_conn_usable("the selection"))
  return;
 if (ev->state != PropertyDelete)
  return;
 t = e_x_transfer_find(ev->window, ev->atom);
 if (t == NULL)
  return;
 e_x_serving = t;
 t->last_ms = wpe_clock_ms();
 piece = t->text->len - t->offset;
 if (piece > e_x_incr_piece_bytes())
  piece = e_x_incr_piece_bytes();
 XChangeProperty(WpeXInfo.display, t->requestor, t->property,
   t->target, 8, PropModeReplace, t->text->bytes + t->offset, (int)piece);
 t->offset += piece;
 if (piece == 0)
  e_x_transfer_end(t);
 XFlush(WpeXInfo.display);
}

/**
 * e_x_answer_selection_request - Give another application the text we copied.
 * @req: the SelectionRequest event.
 *
 * What the user gets: a paste in any other program after a copy in the
 * editor.  We own both PRIMARY and CLIPBOARD; the requestor's `selection`
 * field says which, and the same cached bytes are served for either.  TARGETS
 * (the list a GTK/Qt app probes first) is answered, and UTF8_STRING or STRING
 * carries the UTF-8 bytes.  A request that arrives after the server went away
 * is dropped: there is no requestor left to answer.
 */
static void e_x_answer_selection_request(XSelectionRequestEvent *req)
{
 XSelectionEvent se;

 if (!e_x_conn_usable("the selection"))
  return;
 se.type = SelectionNotify;
 se.display = req->display;
 se.requestor = req->requestor;
 se.selection = req->selection;
 se.time = req->time;
 se.target = req->target;
 se.property = (req->property == None) ? req->target : req->property;
 if (!WpeXInfo.selection)
  se.property = None;           /* the text is gone (no memory for the last copy): the asker is told, not left waiting */
 else if (req->target == WpeXInfo.targets_atom)
 {
  Atom targets[3];
  targets[0] = WpeXInfo.targets_atom;
  targets[1] = WpeXInfo.utf8_atom;
  targets[2] = WpeXInfo.text_atom;
  XChangeProperty(se.display, se.requestor, se.property, XA_ATOM, 32,
    PropModeReplace, (unsigned char *)targets, 3);
 }
 else if (req->target == WpeXInfo.utf8_atom ||
          req->target == WpeXInfo.text_atom)
  e_x_give_text(&se);
 else
  se.property = None;
 XSendEvent(WpeXInfo.display, se.requestor, False, 0, (XEvent *)&se);
}

/**
 * e_x_answer_selection_clear - Forget the copied text another app took over.
 *
 * What the user gets: a paste in the editor reads what is on the clipboard
 * now, not bytes copied before another application took the selection over.
 * ONE selection (PRIMARY or CLIPBOARD) is lost at a time, so the cached bytes
 * are dropped only once the editor owns NEITHER: losing CLIPBOARD does not
 * stop it serving a still-owned PRIMARY, and the other way round.  After the
 * server went away there is no owner left to ask, and the cached bytes go
 * with the process.
 */
static void e_x_answer_selection_clear(void)
{
 if (!e_x_conn_usable("the selection"))
  return;
 if (WpeXInfo.selection &&
     XGetSelectionOwner(WpeXInfo.display, WpeXInfo.selection_atom)
       != WpeXInfo.window &&
     XGetSelectionOwner(WpeXInfo.display, WpeXInfo.clipboard_atom)
       != WpeXInfo.window)
 {
  e_x_text_release(e_x_text_now);       /* a program still taking it keeps its own reference */
  e_x_text_now = NULL;
  WpeXInfo.selection = NULL;
 }
}

/**
 * e_x_transfer_error - An X error while a copy goes to another program.
 *
 * What the user gets: a program that closes its window in the middle of a
 * paste (or asks for what no longer exists) ends that transfer, never the
 * editor with its unsaved text, which is what Xlib's own handler does.
 * Return: 0, the error is dropped.
 */
static int e_x_transfer_error(Display *dpy, XErrorEvent *err)
{
 int i;

 (void)dpy;
 for (i = 0; i < E_X_TRANSFERS; i++)
  if (e_x_out[i].active && e_x_out[i].requestor == err->resourceid)
   e_x_transfer_end(&e_x_out[i]);
 if (e_x_serving != NULL)
  e_x_transfer_end(e_x_serving);
 return 0;
}

/**
 * e_x_selection_event - Serve one event of the selections we own.
 * @ev: a SelectionRequest, a SelectionClear or the PropertyNotify of a copy
 * that goes out in pieces.
 */
static void e_x_selection_event(XEvent *ev)
{
 int (*kept)(Display *, XErrorEvent *);

 if (!e_x_conn_usable("the selection"))
  return;
 kept = XSetErrorHandler(e_x_transfer_error);
 e_x_serving = NULL;
 e_x_transfer_drop_silent();
 if (ev->type == SelectionRequest)
  e_x_answer_selection_request(&ev->xselectionrequest);
 else if (ev->type == SelectionClear)
  e_x_answer_selection_clear();
 else
  e_x_incr_next_piece(&ev->xproperty);
 XSync(WpeXInfo.display, False);          /* an error of the asker's window comes here, not later */
 e_x_serving = NULL;
 XSetErrorHandler(kept);
}

/**
 * e_x_wait_if_lost - Go to the editor's own wait once the server is gone.
 * @keyboard_watched: whether the connection's descriptor is watched already.
 *
 * What the user gets: a server that crashed, a session that ended or a
 * connection that was cut costs no hang and no crash.  The key reader has one
 * thing left to do and it is not an X call: the editor's own wait serves the
 * end request, so the windows with unsaved changes are written to .ESV files
 * and the editor ends as it does when its terminal is closed.  Nothing of the
 * dispatch that follows runs after the loss, so no handler answers an event
 * from a server that is gone (wl_conn_dispatch of the Wayland backend is the
 * model).
 * Return: 1 once the connection is gone, and the wait was served (the caller
 * returns no key), 0 while the server is there.
 */
static int e_x_wait_if_lost(int keyboard_watched)
{
 if (e_x_conn_step_usable())
  return 0;
 e_fd_key_wait(keyboard_watched);
 return 1;
}

/**
 * e_x_flush_painted - Put the requests of a repaint out at once.
 *
 * What the user gets: after a size the server sent, the new picture reaches
 * the window in one step, so a window that just changed size is never shown
 * half laid out.  A server that is gone gets no flush: the size it sent was
 * refused, so there is nothing of the editor's left to put out.  This is no
 * wait, so it asks the owner like any other call and does not ride on the
 * exemption of the key reader's own wait.
 */
static void e_x_flush_painted(void)
{
 if (!e_x_conn_usable("the painted frame"))
  return;
 XFlush(WpeXInfo.display);
}

/* e_x_wait_for_event: no bound but what the loop's timers give. */
#define E_X_WAIT_NO_BOUND (-1)
/* e_x_wait_for_event: which events end the wait.  A drag keeps the keys and
   the close request for the key reader; a hold ends on a typed key as well
   (the key stays queued for the reader after it); the key reader itself is
   woken by every event. */
#define E_X_WAKE_ON_POINTER 0
#define E_X_WAKE_ON_ANY_EVENT 1
#define E_X_WAKE_ON_POINTER_OR_KEY 2
static void e_x_wait_for_event(int bound_ms, int wake_on);

/* A close request that came while a box was open, to be asked when none is. */
static int e_x_close_pending;

/**
 * e_x_close_now - Run the quit a close request asks for, and paint the screen
 * whole after it if it was asked and given up.
 */
static void e_x_close_now(void)
{
 e_quit(WpeEditor->f[WpeEditor->mxedt]);
 e_paint_after_close_box();
}

/**
 * e_x_is_close_request - Is @report the window manager's request to close the window?
 */
static int e_x_is_close_request(const XEvent *report)
{
 if (report->type != ClientMessage || report->xclient.message_type != WpeXInfo.protocol_atom)
  return 0;
 return (report->xclient.format == 8 && report->xclient.data.b[0] == WpeXInfo.delete_atom) ||
        (report->xclient.format == 16 && report->xclient.data.s[0] == WpeXInfo.delete_atom) ||
        (report->xclient.format == 32 && report->xclient.data.l[0] == (long)WpeXInfo.delete_atom);
}

int e_x_getch()
{
 XEvent report;
 KeySym keysym;
 int charcount;
 unsigned char buffer[BUFSIZE];
 int c;
 XSizeHints size_hints;
 int keyboard_watched;
 WpeWaitMark wait_mark;           /* what the owner had seen before the wait */
 int notice;                      /* what the owner says happened during it */
 int queued;                      /* events XPending found in the queue */

 if (e_x_refuse_read_under_take())
  return WPE_ESC;
 if (e_x_apply_pending_resize())
  return WPE_RESIZE;
 /* A size the grid kept, or one it cut down, is said here: after the size a
    command's window noted has been taken, and before anything is drawn, so
    the user learns of it at once and not at his next key. */
 e_screen_say_pending();
 e_refresh();
 c = e_x_next_pending_utf8();
 if (c > 0)
  return c;

 /* A click is reported once, from its own ButtonPress below (the same
    edge Wayland and the terminal report), never from the level of the
    buttons: a reader entered again while the button is still down waits in
    the fd loop, where the end request and every stream are served, instead
    of answering the same click without end. */

 keyboard_watched = (e_fd_watch(ConnectionNumber(WpeXInfo.display), POLLIN, NULL, NULL,
                                 "the keyboard") == 0);

 while (1)
 {
  if (e_x_close_pending && wpe_paint_modal_depth() == 0)
  {
   e_x_close_pending = 0;               /* asked for while a box was open */
   e_x_close_now();
  }
  /* A connection that is gone leaves the editor one thing to do: its own
     wait, which serves the end request and touches no Xlib call, so nothing
     of the dispatch below runs after the loss and the editor never spins. */
  if (e_x_wait_if_lost(keyboard_watched))
   return(0);
  /* A resize a command's window noted while it ran is laid out here, at
     the one point where nothing is being drawn. */
  if (e_x_apply_pending_resize() || wpe_layout_run_pending())
   return WPE_RESIZE;
  e_x_take_point_enter();
  queued = XPending(WpeXInfo.display);
  e_x_take_point_leave();
  /* A size the hook took inside that call is handed on before any key. */
  if (e_x_live_took_take())
   return WPE_RESIZE;
  if (!queued)
  {
   extern int e_d_async_pending;
   extern void e_d_place_cursor_in_messages(void);
   if (e_d_async_pending)
    e_d_place_cursor_in_messages();
   wait_mark = wpe_paint_wait_begin();
   e_x_wait_for_event(E_X_WAIT_NO_BOUND, E_X_WAKE_ON_ANY_EVENT);
   /* A size the wait's own look at the queue took is handed on first. */
   if (e_x_live_took_take())
    return WPE_RESIZE;
   /* A build that ended while the editor waited can put another window on
      top, and an answer can wait for the key loop's turn.  No physical key
      was consumed, so the wait says so with a code of its own and the key
      loop goes round; a resize that arrived at the same time is still
      pending and is laid out at the top of the next turn, exactly as
      WPE_RESIZE above is.  A box that owns the screen keeps both behind
      itself, so only the editor's own loops, at depth 0, are told. */
   notice = wpe_paint_wait_notice(&wait_mark);
   if (notice)
    return notice;
  }
  e_x_take_point_enter();
  queued = XPending(WpeXInfo.display);
  e_x_take_point_leave();
  if (e_x_live_took_take())
   return WPE_RESIZE;
  if (!queued)
   continue;
  XNextEvent(WpeXInfo.display, &report);

  switch (report.type)
  {
   case Expose:
    e_x_answer_expose(&report);
    break;
   case ConfigureNotify:
    { int _pw, _ph, _old_scol, _old_slns;
      if (e_x_apply_configure(&report, &_pw, &_ph, &_old_scol, &_old_slns))
      {
       e_x_backbuf_present(0, 0, _pw, _ph);
       e_x_flush_painted();

       /* The layout owner lays the windows and every box out again, and
          forgets a stale last view first (the grid, and so every pic, was
          just resized). */
       wpe_layout_screen_resized(_old_scol, _old_slns);
       return WPE_RESIZE;
      }
      /* The size was refused and the grid is what it was: say it now, while
         the reader is still at the point where nothing is being drawn.  A
         resize of the window hands the editor no key, so without this the
         box waits for the user's next one. */
      e_screen_say_pending();
    }
    break;
   case ClientMessage:
    if (e_x_is_close_request(&report))
    {
     /* A box is open: the question it is, or any other box.  The question
        is answered where it stands; another box is waited for, and the
        close asks when the editor's own loop has the screen again. */
     if (wpe_paint_modal_depth() > 0)
     {
      if (!wpe_endwork_asking())
       e_x_close_pending = 1;
     }
     else
      e_x_close_now();
    }
    break;
   case KeyPress:
    c = e_x_key_press_code(&report.xkey);
    if (c != 0)
     return(c);
    break;
   case ButtonPress:
    return(e_x_button_press(&report.xbutton));
   case SelectionRequest:
   case SelectionClear:
   case PropertyNotify:
    e_x_selection_event(&report);
    break;
   case KeyRelease:
    e_x_note_key_release(&report.xkey);
    break;
   case FocusIn:
   case FocusOut:
    e_x_focus_changed(&report.xfocus);
    break;
   default:
    break;
  }
 }
 return(0);
}

/**
 * e_x_take_press - Take one thing typed off X11's queue, without waiting.
 * @key: receives the key for a press: a code, or a click as a negative
 * button mask with the click's place in e_mouse.
 *
 * What the user gets: the one place the queue is read for presses.  A wheel
 * step is answered as a wheel step with its scroll code, so the key loop's
 * turn can keep it; a key with no code is taken and answered as something
 * that is no press, so a caller that wants every key goes on past it and
 * none is left behind in the queue.
 * Return: WPE_TYPED_NONE, WPE_TYPED_KEY, WPE_TYPED_WHEEL (the key is its
 * scroll code) or WPE_TYPED_OTHER.
 */
static int e_x_take_press(int *key)
{
 XEvent report;
 int c;
 int wheel;

 if (!e_x_conn_usable("the event queue"))
  return(WPE_TYPED_NONE);
 c = e_x_next_pending_utf8();
 if (c > 0)
 {
  *key = c;
  return(WPE_TYPED_KEY);
 }

 if (e_x_check_press(&report) == False)
  return(WPE_TYPED_NONE);

 if (report.type == ButtonPress)
 {
  e_x_click_modifiers(report.xbutton.state);
  e_x_note_pointer_cell(&report.xbutton);
  if (e_x_press_is_beside(&report.xbutton))
   return(WPE_TYPED_OTHER);
  c = 0;
  if(report.xbutton.button == 1) c |= 1;
  if(report.xbutton.button == 2) c |= 2;
  if(report.xbutton.button == 3) c |= 4;
  e_mouse.b = c;
  wheel = e_x_wheel_key(report.xbutton.button);
  if (wheel != 0)
  {
   *key = wheel;
   return(WPE_TYPED_WHEEL);
  }
  if (c == 0)
   return(WPE_TYPED_OTHER);
  *key = -c;
  return(WPE_TYPED_KEY);
 }
 c = e_x_key_press_code(&report.xkey);
 if (c == 0)
  return(WPE_TYPED_OTHER);
 *key = c;
 return(WPE_TYPED_KEY);
}

/**
 * e_x_settle_output - Let what the editor sent finish on X11.
 *
 * What the user gets: the server has answered what the editor drew (XSync)
 * before the queue is read, so everything typed before the words of the box
 * is in the queue and nothing typed after them is taken for it.  The one body
 * both the question's drop and the waiting box's settle use.
 */
static void e_x_settle_output(void)
{
 if (!e_x_conn_usable("the event queue"))
  return;
 e_refresh();
 XSync(WpeXInfo.display, False);
}

/** e_x_type_ahead_settle - X11's part of a waiting box: see e_u_type_ahead_settle. */
static void e_x_type_ahead_settle(void)
{
 e_x_settle_output();
}

/**
 * e_x_take_close_request - Take the window manager's close request off the queue, without waiting.
 *
 * What the user gets: the close button is heard by a box that waits (the hooks' box), as Alt-X is.
 * Return: 1 when a close request was taken.
 */
static int e_x_take_close_request(void)
{
 XEvent report;

 while (XCheckTypedEvent(WpeXInfo.display, ClientMessage, &report) == True)
 {
  if (e_x_is_close_request(&report))
   return 1;
 }
 return 0;
}

/** e_x_typed_take - X11's part of a waiting box: see e_u_typed_take. */
static int e_x_typed_take(int *key)
{
 if (!e_x_conn_usable("the event queue"))
  return(WPE_TYPED_NONE);
 if (e_x_take_close_request())
 {
  *key = WPE_RESULT_QUIT;
  return(WPE_TYPED_KEY);
 }
 return(e_x_take_press(key));
}

int e_x_kbhit()
{
 int key = 0;

 if (!e_x_conn_usable("the event queue"))
  return(0);
 e_refresh();
 if (e_x_take_press(&key) == WPE_TYPED_KEY)
  return(key);
 return(0);
}

/* The editor keys a loop can ask for by name, with the X name of their key.
   A printable ASCII key is its own X keysym and needs no row. */
static const struct
{
 int key;
 const char *keysym_name;
} e_x_named_keys[] = {
 { WPE_ESC, "Escape" },
};
#define E_X_NAMED_KEYS ((int)(sizeof e_x_named_keys / sizeof e_x_named_keys[0]))
#define E_X_FIRST_PRINTABLE ' '
#define E_X_LAST_PRINTABLE  '~'

/**
 * e_x_keysym_of - The X keysym of the editor key @key, or NoSymbol.
 */
static KeySym e_x_keysym_of(int key)
{
 int i;

 for (i = 0; i < E_X_NAMED_KEYS; i++)
 {
  if (e_x_named_keys[i].key == key)
   return XStringToKeysym(e_x_named_keys[i].keysym_name);
 }
 if (key >= E_X_FIRST_PRINTABLE && key <= E_X_LAST_PRINTABLE)
  return (KeySym)key;
 return NoSymbol;
}

/**
 * e_x_is_press_of - Is @ev a press of the key whose keycode @arg points to?
 *
 * Asked by Xlib of every queued event while it looks for that one press;
 * it only compares, as Xlib requires of such a test.
 */
static Bool e_x_is_press_of(Display *display, XEvent *ev, XPointer arg)
{
 (void)display;
 return ev->type == KeyPress && ev->xkey.keycode == *(KeyCode *)arg;
}

/**
 * e_x_key_take - X11's answer to wpe_paint_take_key: the key the user
 * typed, taken without waiting, or 0.
 * @want: WPE_PAINT_ANY_KEY for the next key or click; or one key, taken
 * only if it was pressed.
 *
 * A key asked for by name is picked out of the queue with every other
 * event left in its place and order, so the user who typed ahead and then
 * pressed Esc to stop a wait keeps what was typed.  A server that is gone
 * has no queue left to pick from, so the wait ends with no key.
 * Return: the key, or 0.
 */
static int e_x_key_take(int want)
{
 XEvent report;
 KeySym sym;
 KeyCode code;

 if (!e_x_conn_usable("the event queue"))
  return 0;
 if (want == WPE_PAINT_ANY_KEY)
  return e_x_kbhit();
 sym = e_x_keysym_of(want);
 if (sym == NoSymbol)
  return 0;
 code = XKeysymToKeycode(WpeXInfo.display, sym);
 if (code == 0)
  return 0;
 if (XCheckIfEvent(WpeXInfo.display, &report, e_x_is_press_of,
                   (XPointer)&code) == False)
  return 0;
 return want;
}

void e_setlastpic(PIC *pic)
{
 extern PIC *e_X_l_pic;

 e_X_l_pic = pic;
}

int fk_x_locate(int x, int y)
{
 cur_x = x;
 return(cur_y = y);
}

int fk_x_cursor(int x)
{
 return(cur_on = x);
}

/**
 * fk_x_cursor_shown - Whether the drawn text cursor is on.
 *
 * Lets a drag put the cursor back as it found it, on the displays that draw
 * the cursor themselves (X11 and Wayland).
 */
int fk_x_cursor_shown(void)
{
 return(cur_on);
}

int e_x_sys_ini()
{
 return(0);
}

int e_x_sys_end()
{
 return(0);
}

static Time e_x_get_server_time(void)
{
 XEvent ev;
 Time ts = CurrentTime;

 if (!e_x_conn_usable("the window raise"))
  return CurrentTime;
 XChangeProperty(WpeXInfo.display, WpeXInfo.window,
   XA_WM_NAME, XA_STRING, 8, PropModeAppend, (unsigned char *)"", 0);
 XFlush(WpeXInfo.display);
 while (XCheckTypedWindowEvent(WpeXInfo.display, WpeXInfo.window,
        PropertyNotify, &ev))
  ts = ev.xproperty.time;
 return ts;
}

static void e_x_send_active_window(Time ts)
{
 XEvent ev;

 if (!e_x_conn_usable("the window raise"))
  return;
 memset(&ev, 0, sizeof(ev));
 ev.type = ClientMessage;
 ev.xclient.window = WpeXInfo.window;
 ev.xclient.message_type = XInternAtom(WpeXInfo.display,
   "_NET_ACTIVE_WINDOW", False);
 ev.xclient.format = 32;
 ev.xclient.data.l[0] = 1;
 ev.xclient.data.l[1] = ts;
 XSendEvent(WpeXInfo.display, DefaultRootWindow(WpeXInfo.display),
   False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
}

/**
 * e_x_focus_editor - Give the editor's X window the keyboard.
 *
 * After a debug session starts the user types into the editor, not into a
 * window the debugger came up behind.  The stacking stays as it is, so the
 * debugger's own terminal stays in view.  A debug session that starts after
 * the server went away gets no focus request: the editor is on its way out.
 */
static void e_x_focus_editor(void)
{
 if (!e_x_conn_usable("the keyboard focus"))
  return;
 XSetInputFocus(WpeXInfo.display, WpeXInfo.window,
   RevertToParent, CurrentTime);
 XFlush(WpeXInfo.display);
}

/**
 * e_x_raise_editor - Bring the editor's X window back to the front and
 * give it the keyboard, when a debug stop brought the user's attention
 * elsewhere.  A server that is gone gets no request: there is no window left
 * to raise, and the editor ends at its next wait.
 */
static void e_x_raise_editor(void)
{
 Time ts;

 if (!e_x_conn_usable("the window raise"))
  return;
 ts = e_x_get_server_time();

 XRaiseWindow(WpeXInfo.display, WpeXInfo.window);
 e_x_send_active_window(ts);
 XSetInputFocus(WpeXInfo.display, WpeXInfo.window,
   RevertToParent, ts);
 XFlush(WpeXInfo.display);
}

int fk_x_putchar(int c)
{
 return(fputc(c, stdout));
}

int x_bioskey()
{
 return(e_mouse.k);
}

/* The helper script the terminal runs: the plan's command, each of its
   words as given, then a wait for Return so the user reads its output. */
#define E_X_SYSTEM_SCRIPT "\"$@\"\necho type \\<Return\\> to continue\nread i\n"
#define E_X_SYSTEM_NAME   "we_sys_tmp"

/**
 * e_x_system_script - Write the helper script the terminal runs.
 * @file/@sz: receive its path, in the editor's own temporary folder.
 * Return: 0, or -1 when it could not be written.
 *
 * A temporary folder too long to hold the script's path is said in a box,
 * so the user can set a shorter $TMPDIR instead of seeing nothing run.
 */
static int e_x_system_script(char *file, size_t sz)
{
 FILE *fp;

 if (wpe_run_path(file, sz, E_X_SYSTEM_NAME) != 0)
 {
  char msg[WPE_PATH_MSG_MAX];

  wpe_path_say_too_long(msg, sizeof msg, "temporary folder");
  if (WpeEditor && WpeEditor->mxedt >= 0)
   e_message(0, msg, WpeEditor->f[WpeEditor->mxedt]);
  return(-1);
 }
 if (!(fp = fopen(file, "w+")))
  return(-1);
 fputs(E_X_SYSTEM_SCRIPT, fp);
 fclose(fp);
 chmod(file, 0700);
 return(0);
}

/* What the user reads when the program that gives a command its window is
   not installed; it is named twice, what is missing and what to install. */
#define E_X_NO_TERMINAL_FMT \
  "%s was not found: the command runs in its window. Install %s."

/* ... and when it is there and has no X server to open its window on.  A box
   of one row is cut at the screen's width less 6: whole at 80 columns. */
#define E_X_TERMINAL_NO_DISPLAY_FMT \
  "%s needs an X server and DISPLAY is not set. Install Xwayland."

/**
 * e_x_terminal_missing - Say when the terminal program cannot open its window.
 *
 * What the user gets: a box that names what is missing, instead of a File >
 * Shell or a Run that does nothing at all.  The native Wayland window needs
 * no X server and the terminal does, so a desktop without Xwayland is told.
 * Return: 1 when it cannot and that was said, else 0.
 */
static int e_x_terminal_missing(void)
{
 char found[WPE_PATH_SIZE], text[WPE_PATH_MSG_MAX];
 const char *display = getenv("DISPLAY");

 if (wpe_path_search(XTERM_CMD, found, sizeof found) != 0)
  WPE_FMT_SHOWN(text, E_X_NO_TERMINAL_FMT, XTERM_CMD, XTERM_CMD);
 else if (!display || !*display)
  WPE_FMT_SHOWN(text, E_X_TERMINAL_NO_DISPLAY_FMT, XTERM_CMD);
 else
  return(0);
 if (WpeEditor && WpeEditor->mxedt >= 0)
  e_error(text, 0, WpeEditor->f[WpeEditor->mxedt]->fb);
 return(1);
}

/**
 * e_x_system - Run a command the user watches in a terminal of its own
 * (File > Shell, Execute a file, a script run with Ctrl-F9).
 * @plan: the command's start plan, judged and answered.
 *
 * The terminal and the helper script that waits for Return are the
 * editor's own carriers; the command's words follow them one by one, as
 * the plan holds them, so a file named with a quote or a ';' reaches the
 * terminal as that one file's name and is never read as shell text.  The
 * helper always runs under /bin/sh, whatever the user's login shell is: a
 * csh or tcsh cannot run its "$@", and the user would see the terminal
 * close with nothing run.  The user's own shell is still what File > Shell
 * starts, as the plan's command.
 * Return: the terminal's wait status, or -1 when it could not be started.
 */
int e_x_system(struct WpeStartPlan *plan)
{
 char file[WPE_PATH_SIZE];
 int ret;

 if (e_x_terminal_missing())
  return(-1);
 if (e_x_system_script(file, sizeof file) < 0)
  return(-1);
 ret = -1;
 if (wpe_startplan_terminal_carrier(plan, file, NULL) == 0)
  ret = e_shell_run(plan, NULL);
 remove(file);
 return(ret);
}

int e_x_repaint_desk(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i, g[4];
 extern PIC *e_X_l_pic;
 PIC *sv_pic = NULL, *nw_pic = NULL;

 if (e_X_l_pic && e_X_l_pic != cn->f[cn->mxedt]->pic)
 {
  sv_pic = e_X_l_pic;
  nw_pic = e_open_view(e_X_l_pic->a.x, e_X_l_pic->a.y, e_X_l_pic->e.x,
    e_X_l_pic->e.y, 0, 2);
 }
 (*e_u_screen_reset)();
 if (cn->mxedt < 1)
 {
  e_cls(f->fb->df.fb, f->fb->dc);
  e_ini_desk(f->ed);
  if (nw_pic)
  {
   e_close_view(nw_pic, 1);
   e_X_l_pic = sv_pic;
  }
  return(0);
 }
 ini_repaint(cn);
 e_abs_refr();
 wpe_grid_forget_shown_frames();
 for (i = cn->mxedt; i >= 1; i--)
  e_free_view(&cn->f[i]->pic);
 /* relayout already done by ConfigureNotify handler -- just clamp */
 for (i = 0; i <= cn->mxedt; i++)
 {
  if (cn->f[i]->e.x >= MAXSCOL) cn->f[i]->e.x = MAXSCOL - 1;
  if (cn->f[i]->e.y >= MAXSLNS - 1) cn->f[i]->e.y = MAXSLNS - 2;
  if (cn->f[i]->a.y >= cn->f[i]->e.y) cn->f[i]->a.y = cn->f[i]->e.y - 3;
  if (cn->f[i]->a.x >= cn->f[i]->e.x) cn->f[i]->a.x = cn->f[i]->e.x - 26;
  if (cn->f[i]->a.y < 1) cn->f[i]->a.y = 1;
  if (cn->f[i]->a.x < 0) cn->f[i]->a.x = 0;
 }
 for (i = 1; i < cn->mxedt; i++)
 {
  e_firstl(cn->f[i], 0);
  e_schirm(cn->f[i], 0);
 }
 e_firstl(cn->f[i], 1);
 e_schirm(cn->f[i], 1);
 if (nw_pic)
 {
  e_close_view(nw_pic, 1);
  e_X_l_pic = sv_pic;
 }
 g[0] = 2; fk_mouse(g);
 end_repaint();
 e_cursor(cn->f[i], 1);
 g[0] = 0; fk_mouse(g);
 g[0] = 1; fk_mouse(g);
 return(0);
}


/**
 * fk_x_mouse_no_server - The pointer answer for a server that is gone.
 * @g: receives the buttons and the position the last query gave.
 *
 * No release will ever come from a server that is gone, so no button is
 * reported: a loop that polls the mouse ends instead of spinning on a click
 * that cannot come, and reaches the wait that saves the user's work.  The
 * answer says the display is lost, so a hold does not take the missing button
 * for the user letting go.
 * Return: E_MOUSE_DISPLAY_LOST.
 */
static int fk_x_mouse_no_server(int *g)
{
 g[2] = e_mouse.x * 8;
 g[3] = e_mouse.y * 8;
 g[0] = g[1] = 0;
 return(E_MOUSE_DISPLAY_LOST);
}

/**
 * fk_x_mouse_off_window - Answer a pointer query the server declined while
 * the connection is still there: the pointer is on another screen.
 * @g: the mouse answer to fill in.
 *
 * What the user gets: on a display with more than one screen, moving the
 * pointer to the other screen does not end the editor as if the server were
 * gone.  Xlib answers False from XQueryPointer for that case too, so only a
 * connection that really broke (see e_x_conn_step_usable) is a lost display.
 * Here no button is held on this screen and the last known position stays.
 * Return: 0, no button.
 */
static int fk_x_mouse_off_window(int *g)
{
 g[2] = e_mouse.x * 8;
 g[3] = e_mouse.y * 8;
 g[0] = g[1] = 0;
 return(0);
}

/**
 * fk_x_mouse_query_failed - Answer a pointer query that Xlib reported False.
 * @g: the mouse answer to fill in.
 *
 * Return: E_MOUSE_DISPLAY_LOST when the connection broke, else 0.
 */
static int fk_x_mouse_query_failed(int *g)
{
 if (!e_x_conn_step_usable())
  return fk_x_mouse_no_server(g);
 return fk_x_mouse_off_window(g);
}

int fk_x_mouse(int *g)
{
 Window tmp_win, tmp_root;
 int root_x, root_y, x, y;
 unsigned int key_b;

 if (!e_x_conn_usable("the pointer state"))
  return fk_x_mouse_no_server(g);
 key_b = 0;
 if (!XQueryPointer(WpeXInfo.display, WpeXInfo.window, &tmp_root, &tmp_win,
        &root_x, &root_y, &x, &y, &key_b))
  return fk_x_mouse_query_failed(g);
 g[0] = 0;
 if (key_b & Button1Mask)
  g[0] |= 1;
 if(key_b & Button2Mask)
  g[0] |= 4;
 if(key_b & Button3Mask)
  g[0] |= 2;
 g[1] = g[0];
 /* In eighths of a cell, so a hold that needs the pixel (a scrollbar thumb)
    has it to about a pixel; the cell is still g[2] / 8. */
 g[2] = x * 8 / WpeXInfo.font_width;
 g[3] = y * 8 / WpeXInfo.font_height;
 return(g[1]);
}

/**
 * fk_x_grab_pointer - Hold the pointer for the whole of a drag, or let it go.
 * @on: non-zero to grab, 0 to release.
 *
 * What the user gets: a scrollbar drag keeps tracking the pointer even when
 * it leaves the window, and the pointer is the user's again once the drag
 * ends.  A server that is gone gets neither request: the drag that the loss
 * ended has no pointer left to let go of.
 * Return: 0.
 */
int fk_x_grab_pointer(int on)
{
 if (!e_x_conn_usable("the pointer grab"))
  return(0);
 if (on)
  XGrabPointer(WpeXInfo.display, WpeXInfo.window, False,
    ButtonMotionMask | ButtonReleaseMask | ButtonPressMask,  /* a click made
      before the grab is let go of is not lost */
    GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
 else
  XUngrabPointer(WpeXInfo.display, CurrentTime);
 return(0);
}

/**
 * e_x_hold_keeps - Is this queued event one the main reader must find in the
 * queue after a held button?
 *
 * A key press or release, and a client message (the window manager's close
 * request): the hold never takes them and its wake probe never looks at
 * them, so what the user typed during the hold is read after it and a close
 * request ends the editor then, once.  The test XCheckIfEvent runs.
 * Return: True for an event of the kept set.
 */
static Bool e_x_hold_keeps(Display *dpy, XEvent *ev, XPointer arg)
{
 (void)dpy;
 (void)arg;
 return (ev->type == KeyPress || ev->type == KeyRelease ||
         ev->type == ClientMessage) ? True : False;
}

/**
 * e_x_hold_serves - Is this queued event one the hold answers itself?
 *
 * The window's repaint and size events (the size is only noted, the owner of
 * the hold takes it at its one point) and another client's request for the
 * selection we own or the end of our ownership, which draw nothing, and the
 * window's keyboard focus events, which go to the input method's owner.  What
 * the user gets: another program asking for the selected text is answered
 * while a button is down, not after the release, and a focus change during
 * the hold is not lost.  The test XCheckIfEvent runs.
 * Return: True for an event of the served set.
 */
static Bool e_x_hold_serves(Display *dpy, XEvent *ev, XPointer arg)
{
 (void)dpy;
 (void)arg;
 return (ev->type == Expose || ev->type == ConfigureNotify ||
         ev->type == SelectionRequest || ev->type == SelectionClear ||
         ev->type == PropertyNotify ||
         ev->type == FocusIn || ev->type == FocusOut)
        ? True : False;
}

/* fk_x_mouse gives the pointer in eighths of a cell. */
#define E_X_CELL_EIGHTHS 8

/* The button the hold in hand waits for, as e_mouse.b says it; 0 for none. */
static int s_x_hold_button;

/** e_x_button_bit - The server's button @button as e_mouse.b says it. */
static int e_x_button_bit(unsigned int button)
{
 if (button == Button1)
  return 1;
 if (button == Button2)
  return 2;
 if (button == Button3)
  return 4;
 return 0;
}

/** e_x_is_a_pointer_event - Is this a move, a press or a release? */
static int e_x_is_a_pointer_event(const XEvent *ev)
{
 return ev->type == MotionNotify || ev->type == ButtonPress ||
        ev->type == ButtonRelease;
}

/** The test XCheckIfEvent runs: take the next pointer event. */
static Bool e_x_takes_a_pointer_event(Display *dpy, XEvent *ev, XPointer arg)
{
 (void)dpy;
 (void)arg;
 return e_x_is_a_pointer_event(ev) ? True : False;
}

/* What a search of the queue for a button found: 0, ButtonPress or
   ButtonRelease. */
typedef struct
{
 int button;
 int found;
} EXHoldSeek;

/** e_x_probe_seeks_button - Note which comes first for the button sought, a
    press or a release; every event stays queued. */
static Bool e_x_probe_seeks_button(Display *dpy, XEvent *ev, XPointer arg)
{
 EXHoldSeek *seek = (EXHoldSeek *)arg;

 (void)dpy;
 if (seek->found == 0 &&
     (ev->type == ButtonPress || ev->type == ButtonRelease) &&
     e_x_button_bit(ev->xbutton.button) == seek->button)
  seek->found = ev->type;
 return False;
}

/* A hold's drain: it takes no pointer event from the held button's release
   on. */
typedef struct
{
 int button;
 int stopped;                    /* this scan has passed the release */
 int release_waits;              /* a release is there for the level read */
} EXHoldDrain;

/**
 * e_x_hold_drains - Is this queued event one the hold takes and drops?
 *
 * Every event that is neither kept nor served: the pointer's own (motion,
 * button presses and releases) up to the held button's release, and the types
 * the main reader's switch drops as well (map, reparent, mapping, no-expose).
 * A press of a second button or a wheel step is dropped during a hold, as on
 * Wayland and the terminal.  The test XCheckIfEvent runs.
 * Return: True for an event of the taken set.
 */
static Bool e_x_hold_drains(Display *dpy, XEvent *ev, XPointer arg)
{
 EXHoldDrain *drain = (EXHoldDrain *)arg;

 if (e_x_hold_keeps(dpy, ev, NULL) || e_x_hold_serves(dpy, ev, NULL))
  return False;
 if (!e_x_is_a_pointer_event(ev))
  return True;
 if (ev->type == ButtonRelease &&
     e_x_button_bit(ev->xbutton.button) == drain->button)
  drain->stopped = drain->release_waits = 1;
 return drain->stopped ? False : True;
}

/**
 * e_x_probe_wakes_a_hold - Tell that an event a hold must act on is queued,
 * and leave it queued.
 *
 * The test XCheckIfEvent runs on each queued event: it notes the first event
 * that is not kept for the main reader in @arg and says False, so nothing is
 * taken from the queue.  Kept events sit in Xlib's queue, not in the socket,
 * so a queued close request or a typed key neither wakes the probe nor makes
 * the descriptor readable: after a wake the hold empties the other two sets
 * and the wait sleeps in the loop.
 */
static Bool e_x_probe_wakes_a_hold(Display *dpy, XEvent *ev, XPointer arg)
{
 if (!e_x_hold_keeps(dpy, ev, arg))
  *(int *)arg = 1;
 return False;
}

/**
 * e_x_is_a_typed_key - Is this queued event a key the user typed?
 *
 * A press of a modifier alone (Shift, Ctrl, Alt, a lock) is no key: it
 * gives the editor nothing to read, so it does not end a hold.  The test
 * only looks at the key's symbol and leaves the compose state alone.
 * Return: True for a key press that is not a modifier.
 */
static Bool e_x_is_a_typed_key(const XEvent *ev)
{
 if (ev->type != KeyPress)
  return False;
 return IsModifierKey(XLookupKeysym((XKeyEvent *)&ev->xkey, 0)) ? False : True;
}

/**
 * e_x_probe_wakes_a_hold_or_key - The hold's probe, which a typed key wakes
 * as well; the key stays queued.
 */
static Bool e_x_probe_wakes_a_hold_or_key(Display *dpy, XEvent *ev, XPointer arg)
{
 if (e_x_is_a_typed_key(ev))
  *(int *)arg = 1;
 return e_x_probe_wakes_a_hold(dpy, ev, arg);
}

/* What a hold's queue probe found first: neither, a typed key, or the
   release of the button. */
enum { E_X_HOLD_FIRST_NONE, E_X_HOLD_FIRST_KEY, E_X_HOLD_FIRST_RELEASE };

/**
 * e_x_probe_finds_first_key_or_release - Note which of a typed key and a
 * button release comes first in the queue; every event stays queued.
 */
static Bool e_x_probe_finds_first_key_or_release(Display *dpy, XEvent *ev,
                                                 XPointer arg)
{
 int *first = (int *)arg;

 (void)dpy;
 if (*first != E_X_HOLD_FIRST_NONE)
  return False;
 if (e_x_is_a_typed_key(ev))
  *first = E_X_HOLD_FIRST_KEY;
 else if (ev->type == ButtonRelease)
  *first = E_X_HOLD_FIRST_RELEASE;
 return False;
}

/**
 * e_x_hold_first_decisive - Which came first during the hold, a typed key or
 * the release of the button?
 *
 * What the user gets: a release followed by a key in one wake runs the row
 * the release was on, and a key followed by a release chooses nothing, in the
 * order the user did them.  Nothing is read: the reader after the hold finds
 * the key once.
 * Return: E_X_HOLD_FIRST_KEY, E_X_HOLD_FIRST_RELEASE or E_X_HOLD_FIRST_NONE.
 */
static int e_x_hold_first_decisive(void)
{
 XEvent ev;
 int first = E_X_HOLD_FIRST_NONE;

 if (!e_x_conn_usable("a key typed during a held button"))
  return E_X_HOLD_FIRST_NONE;
 XCheckIfEvent(WpeXInfo.display, &ev, e_x_probe_finds_first_key_or_release,
               (XPointer)&first);
 return first;
}

/**
 * e_x_probe_wakes_a_key_wait - Tell that any event is queued, and leave it
 * queued.
 *
 * The test XCheckIfEvent runs on each queued event: it notes the first one
 * in @arg and says False, so nothing is taken from the queue.  The key
 * reader is woken by every event, a key above all.
 */
static Bool e_x_probe_wakes_a_key_wait(Display *dpy, XEvent *ev, XPointer arg)
{
 (void)dpy;
 (void)ev;
 *(int *)arg = 1;
 return False;
}

/**
 * e_x_wait_for_event - Wait until an event that wakes the caller is queued,
 * @bound_ms passes, or the server is gone.
 * @bound_ms: the longest wait, or E_X_WAIT_NO_BOUND.
 * @wake_on: E_X_WAKE_ON_ANY_EVENT for the key reader, E_X_WAKE_ON_POINTER
 * for a drag and a held button.
 *
 * What the user gets: a key typed or a pointer event sent reaches the editor
 * at once, never when the next event comes.  The wait flushes first and looks
 * at the queue after, because Xlib's flush reads the socket into Xlib's own
 * queue: an event that arrived between a look and a flush would sit there
 * while the editor slept on a socket with nothing left in it.  It sleeps in
 * the loop only when no event that wakes the caller is queued after the
 * flush.  It is the one X11 wait: the key reader, a drag and a held button
 * go through it (tests/check-x11-lost-owner.sh).
 *
 * A drag and a held button block for the next pointer
 * event.  Keys and close requests that wait in the queue do not end their
 * wait: they are kept for the editor's reader and the wait sleeps on the
 * connection until the pointer says something.  XNextEvent would wait inside Xlib, and
 * if the server dies there Xlib's handlers run and XNextEvent then crashes
 * once they return.  So the wait is the editor's own, in the shared loop
 * (which also serves the end request): flush, wait on the connection once,
 * and let the queue probe read it; the caller goes round, because it must
 * look at the top window and the size after every wake.  The user whose
 * server died mid-drag gets the emergency save instead of a crash.  This is
 * the one wait that may touch a connection which may be gone, because it is
 * the place that finds out (wl_conn_dispatch is the model): it returns with
 * WpeXInfo.lost set, and the caller's end then runs with every request of
 * its own refused.
 */
static void e_x_wait_for_event(int bound_ms, int wake_on)
{
 int watched;
 int found = 0;
 XEvent ev;
 Bool (*probe)(Display *, XEvent *, XPointer) = e_x_probe_wakes_a_hold;

 if (WpeXInfo.lost)
  return;
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  probe = e_x_probe_wakes_a_key_wait;
 else if (wake_on == E_X_WAKE_ON_POINTER_OR_KEY)
  probe = e_x_probe_wakes_a_hold_or_key;
 watched = (e_fd_watch(ConnectionNumber(WpeXInfo.display), POLLIN, NULL, NULL,
                       "the keyboard") == 0);
 /* The flush comes first: Xlib's flush reads the socket into its queue, so
    whatever it read is looked at by the probe below and not slept on. */
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_enter();
 XFlush(WpeXInfo.display);
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_leave();
 if (WpeXInfo.lost)
  return;
 /* A size the hook took inside the flush wakes the key reader, which hands
    it on before it looks at anything else: it must not sleep with it. */
 if (e_x_live_took_pending())
  return;
 /* XCheckIfEvent reads what the server has sent before it gives up, so an
    event still in the socket is found as well; the probe leaves every
    event queued. */
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_enter();
 XCheckIfEvent(WpeXInfo.display, &ev, probe, (XPointer)&found);
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_leave();
 if (found || e_x_live_took_pending())
  return;
 e_fd_hold_wait(watched, bound_ms);
}

/**
 * e_x_hold_serve_queued - Answer what the hold serves itself.
 *
 * The window's repaint and size events through the display's own server
 * (e_x_serve_display), then each queued request for or loss of the selection
 * by type, which draw nothing.
 */
static void e_x_hold_serve_queued(void)
{
 XEvent ev;

 e_x_serve_display();
 /* The one list of what is served is e_x_hold_serves: whatever it holds
    and the display's own server did not take is a selection event, or a
    repaint or size event that came in meanwhile: that one is put back,
    wakes the next probe and is served on the next turn. */
 while (XCheckIfEvent(WpeXInfo.display, &ev, e_x_hold_serves, NULL))
 {
  if (ev.type == SelectionRequest || ev.type == PropertyNotify || ev.type == SelectionClear)
   e_x_selection_event(&ev);
  else if (ev.type == FocusIn || ev.type == FocusOut)
   e_x_focus_changed(&ev.xfocus);
  else
  {
   XPutBackEvent(WpeXInfo.display, &ev);
   break;
  }
 }
}

/**
 * e_x_hold_take_queued - Take and drop what the hold takes.
 *
 * Motion is coalesced by the drain itself.  An Expose that arrives between
 * serving and taking is not in the taken set, so it stays queued, wakes the
 * next probe and is served on the next turn.
 * Return: non-zero when a pointer event was among them.
 */
static int e_x_hold_take_queued(void)
{
 XEvent ev;
 EXHoldDrain drain = { s_x_hold_button, 0, 0 };
 int pointer = 0;

 while (XCheckIfEvent(WpeXInfo.display, &ev, e_x_hold_drains, (XPointer)&drain))
 {
  if (e_x_is_a_pointer_event(&ev))
   pointer = 1;
  drain.stopped = 0;            /* each scan starts at the head of the queue */
 }
 return pointer || drain.release_waits;
}

/**
 * fk_x_hold_let_go - Where the button was let go, from its release.
 * @button: the button pressed, as e_mouse.b says it; g[2], g[3] take the
 * place in eighths of a cell.
 *
 * What the user gets: a click ends where it was made, however far the pointer
 * has gone since.  A press of the same button queued before any release says
 * the release was taken by an earlier hold of the same press.  The release
 * is taken with the pointer's events before it; what came after it stays.
 */
static EHoldLetGo fk_x_hold_let_go(int button, int g[])
{
 XEvent ev;
 EXHoldSeek seek = { button, 0 };

 s_x_hold_button = button;
 if (!e_x_conn_usable("a button's release"))
  return E_HOLD_STILL_HELD;
 if (button != 0)
  XCheckIfEvent(WpeXInfo.display, &ev, e_x_probe_seeks_button, (XPointer)&seek);
 if (seek.found == 0)
  return E_HOLD_STILL_HELD;
 if (seek.found == ButtonPress)
  return E_HOLD_LET_GO_SPENT;
 while (XCheckIfEvent(WpeXInfo.display, &ev, e_x_takes_a_pointer_event, NULL))
  if (ev.type == ButtonRelease && e_x_button_bit(ev.xbutton.button) == button)
  {
   g[2] = ev.xbutton.x * E_X_CELL_EIGHTHS / WpeXInfo.font_width;
   g[3] = ev.xbutton.y * E_X_CELL_EIGHTHS / WpeXInfo.font_height;
   return E_HOLD_LET_GO_AT;
  }
 return E_HOLD_STILL_HELD;
}

/**
 * fk_x_hold_wait - Wait for the pointer while a button is held (X11).
 * @bound_ms: the longest wait, or -1.
 *
 * What the user gets: the editor serves its loop while a button is down, so
 * a terminate request, a child that ended, a reply that came and another
 * program's request for the selection are served within one wait; a close
 * request sent by the window manager during the hold waits in the queue for
 * the main reader.  A key typed ends the hold without being read (the click
 * chooses nothing) and waits in the queue for the reader after it, once.
 * The position comes from the level read (fk_x_mouse) the owner makes after
 * the wake.
 * Return: E_HOLD_WAKE_POINTER when the pointer spoke, E_HOLD_WAKE_KEY when a
 * key was typed, E_HOLD_WAKE_LOST when the server is gone, else
 * E_HOLD_WAKE_NOTHING.  Never E_HOLD_WAKE_LAID_OUT:
 * X11 only notes the size and the owner takes it.
 */
static EHoldWake fk_x_hold_wait(int bound_ms)
{
 if (!e_x_conn_usable("a held button"))
  return E_HOLD_WAKE_LOST;
 e_x_wait_for_event(bound_ms, E_X_WAKE_ON_POINTER_OR_KEY);
 /* The wait above is the place that finds the loss out. */
 if (!e_x_conn_usable("a held button"))
  return E_HOLD_WAKE_LOST;
 e_x_hold_serve_queued();
 /* A key typed before the release ends the hold: the click is not chosen and
    the key waits in the queue for the reader after it.  A release that came
    first is taken as the pointer's word, and the key ends the next wait. */
 if (e_x_hold_first_decisive() == E_X_HOLD_FIRST_KEY)
  return E_HOLD_WAKE_KEY;
 if (e_x_hold_take_queued())
  return E_HOLD_WAKE_POINTER;
 return E_HOLD_WAKE_NOTHING;
}

/* How long a paste waits for the selection's owner, and what the wait is
   called on the status line. */
#define E_CLIP_X_WAIT_MS   1000L
#define E_CLIP_X_WAIT_WHAT "the selection's owner"

static XEvent e_clip_x_answer;     /* the SelectionNotify that came */
static int    e_clip_x_answer_seen;

/* The property of the paste under way: one of its own for each paste, so the
   late pieces of a paste that was given up (Esc, silence, another owner)
   land in a property nobody reads and are never taken for this one. */
static Atom          e_clip_x_prop = None;
static unsigned long e_clip_x_paste_count;
#define E_CLIP_X_PROP_NAME_BYTES 48

/**
 * e_clip_x_begin_paste - Give the paste about to start a property of its own.
 *
 * What the user gets: a paste is never mixed with the leftovers of an earlier
 * one that was stopped, and never ends half a text taken as whole.  The
 * property of the last paste is emptied, which frees a late piece it holds.
 * Return: 1 when the property is ready, 0 when the server is gone.
 */
static int e_clip_x_begin_paste(void)
{
 char name[E_CLIP_X_PROP_NAME_BYTES];

 if (!e_x_conn_usable("the selection"))
  return 0;
 if (e_clip_x_prop != None)
  XDeleteProperty(WpeXInfo.display, WpeXInfo.window, e_clip_x_prop);
 e_clip_x_paste_count++;
 WPE_FMT_SHOWN(name, "XWPE_SELECTION_%lu", e_clip_x_paste_count);
 e_clip_x_prop = XInternAtom(WpeXInfo.display, name, False);
 return 1;
}

/**
 * e_clip_x_is_our_answer - Is this SelectionNotify the answer to the paste
 * under way?
 * @ev: the event.
 * Return: non-zero for the answer of this paste (its own property, or None
 * for "no such text"); zero for the late answer of a paste given up.
 */
static int e_clip_x_is_our_answer(const XEvent *ev)
{
 return ev->xselection.requestor == WpeXInfo.window &&
        (ev->xselection.property == e_clip_x_prop ||
         ev->xselection.property == None);
}

/**
 * e_clip_x_drop_late_answers - Forget the answers that came before the request.
 *
 * What the user gets: the late answer of a paste that was given up is not
 * read as the answer of the next one.
 */
static void e_clip_x_drop_late_answers(void)
{
 XEvent ev;

 if (!e_x_conn_usable("the selection"))
  return;
 XEventsQueued(WpeXInfo.display, QueuedAfterFlush);
 while (XCheckTypedEvent(WpeXInfo.display, SelectionNotify, &ev))
  ;
}

/**
 * e_clip_x_answer_arrived - Has the selection's owner answered, or is the
 * connection gone?
 *
 * Asked by the loop's wait, so a paste from a slow owner ends as soon as the
 * answer is queued and a lost server ends it at once.  The answer of a
 * paste that was given up is dropped.
 * Return: non-zero when the wait is over.
 */
static int e_clip_x_answer_arrived(void)
{
 XEvent ev;

 if (!e_x_conn_usable("the selection"))
  return 1;
 while (!e_clip_x_answer_seen &&
        XCheckTypedEvent(WpeXInfo.display, SelectionNotify, &ev))
 {
  if (e_clip_x_is_our_answer(&ev))
  {
   e_clip_x_answer = ev;
   e_clip_x_answer_seen = 1;
  }
 }
 return e_clip_x_answer_seen;
}

/**
 * e_clip_x_serve - Read what the server has sent into Xlib's queue.
 *
 * The loop calls it when the connection wakes it, so the answer is found
 * by the next look and the socket is empty (no wake again and again).  Other
 * events, keys among them, stay queued for the editor's reader.
 */
static void e_clip_x_serve(void)
{
 if (!e_x_conn_usable("the selection"))
  return;
 XEventsQueued(WpeXInfo.display, QueuedAfterReading);
}

/* e_clip_x_wait_notify - wait up to E_CLIP_X_WAIT_MS for the SelectionNotify
   that answers an XConvertSelection, in the editor's loop: the build, the
   debugger and the timers are served meanwhile, so a slow owner never
   freezes the editor.  Returns 1 with the event in *ev, or 0 on timeout or a
   lost connection; non-matching events stay queued (XCheckTypedEvent). */
static int e_clip_x_wait_notify(XEvent *ev)
{
 int64_t start = wpe_clock_ms();
 int     ended;

 if (!e_x_conn_usable("the selection"))
  return 0;
 e_fd_watch(ConnectionNumber(WpeXInfo.display), POLLIN, NULL, NULL,
            "the selection");
 e_clip_x_answer_seen = 0;
 do
 {
  long left = E_CLIP_X_WAIT_MS - (long)(wpe_clock_ms() - start);

  ended = wpe_fd_wait_for(e_clip_x_answer_arrived,
                          left > 0 ? left : 0, E_CLIP_X_WAIT_WHAT);
  if (ended == WPE_WAIT_INPUT)
   e_clip_x_serve();        /* the connection spoke: read it, look again */
 } while (ended == WPE_WAIT_INPUT);
 if (ended != WPE_WAIT_DONE || !e_clip_x_answer_seen)
  return 0;
 *ev = e_clip_x_answer;
 return 1;
}

/* e_clip_x_set - X11 OS-clipboard writer (the e_clip_os_set backend).
   Caches the UTF-8 bytes and takes ownership of BOTH the PRIMARY (middle-click
   paste) and CLIPBOARD (^C/^V in GTK/Qt apps) selections, so a plain Copy in
   xwpe is pasteable everywhere.  The SelectionRequest handler then serves these
   bytes as UTF8_STRING/STRING and answers TARGETS.  Installed at X11 start-up,
   so e_edt_copy's transparent export reaches the X selections.  A Copy asked
   for after the server went away (a debugger's callback, a box the emergency
   save opens) keeps the bytes and takes no selection. */
static int e_clip_x_set(const char *utf8, int len)
{
 if (!e_x_conn_usable("the selection"))
  return(E_CLIP_REFUSED);
 if (len < 0)
  return(E_CLIP_REFUSED);
 e_x_transfer_drop_silent();
 e_x_text_release(e_x_text_now);         /* a program still taking the old copy keeps its own reference */
 e_x_text_now = e_x_text_new(utf8, (size_t)len);
 if (e_x_text_now == NULL)
 {
  WpeXInfo.selection = NULL;
  return(E_CLIP_REFUSED);       /* no memory for the bytes: no selection is taken */
 }
 WpeXInfo.selection = e_x_text_now->bytes;
 XSetSelectionOwner(WpeXInfo.display, WpeXInfo.selection_atom,
                    WpeXInfo.window, CurrentTime);
 XSetSelectionOwner(WpeXInfo.display, WpeXInfo.clipboard_atom,
                    WpeXInfo.window, CurrentTime);
 XFlush(WpeXInfo.display);
 return(E_CLIP_HANDED);
}

/* The most a paste takes from another program, the silence allowed between
   the pieces of a selection that comes in parts (INCR), and what the paste is
   called on the status row. */
#define E_CLIP_X_MAX_BYTES  (256L * 1024 * 1024)
#define E_CLIP_X_IDLE_MS    3000L
#define E_CLIP_X_PASTE_WORK "the paste"

/* What one paste has read so far. */
typedef struct
{
 char  *buf;
 size_t used, cap;
} EClipXBuf;

/**
 * e_clip_x_append - Add bytes the owner sent to what the paste has.
 * Return: 0, or -1 when the paste would pass E_CLIP_X_MAX_BYTES or memory ran out.
 */
static int e_clip_x_append(EClipXBuf *b, const unsigned char *p, size_t n)
{
 size_t ncap = b->cap ? b->cap : 65536;
 char  *nb;

 if (b->used + n > (size_t)E_CLIP_X_MAX_BYTES)
  return -1;
 if (b->used + n + 1 > b->cap)
 {
  while (ncap < b->used + n + 1)
   ncap *= 2;
  if ((nb = realloc(b->buf, ncap)) == NULL)
   return -1;
  b->buf = nb;
  b->cap = ncap;
 }
 memcpy(b->buf + b->used, p, n);
 b->used += n;
 return 0;
}

/**
 * e_clip_x_take_property - Read what the owner left in our property, and
 * delete it (which tells an INCR owner to send the next piece).
 * @type: receives the property's type; @nitems: its bytes (format 8).
 * Return: the bytes (XFree them), or NULL when there is none.
 */
static unsigned char *e_clip_x_take_property(Atom *type, unsigned long *nitems, Bool del)
{
 int format;
 unsigned long bytes_left;
 unsigned char *prop = NULL;

 *nitems = 0;
 *type = None;
 if (!e_x_conn_usable("the selection"))
  return NULL;
 if (XGetWindowProperty(WpeXInfo.display, WpeXInfo.window,
       e_clip_x_prop, 0, E_CLIP_X_MAX_BYTES / 4, del, AnyPropertyType,
       type, &format, nitems, &bytes_left, &prop) != Success)
  return NULL;
 if (format != 8 && *type != WpeXInfo.incr_atom)
 {
  *nitems = 0;
  *type = None;             /* not a text piece: not there, and never an end */
 }
 return prop;
}

static int e_clip_x_piece_seen;     /* a new piece of an INCR selection is in our property */

/**
 * e_clip_x_take_notice - Take the next notice that the owner wrote our property.
 *
 * Other property notices of the window (its title, say) are taken and dropped.
 * Return: 1 for a write of the selection's property, 0 when none is queued.
 */
static int e_clip_x_take_notice(void)
{
 XEvent ev;

 if (!e_x_conn_usable("the selection"))
  return 0;
 while (XCheckTypedWindowEvent(WpeXInfo.display, WpeXInfo.window, PropertyNotify, &ev))
 {
  if (ev.xproperty.atom == e_clip_x_prop && ev.xproperty.state == PropertyNewValue)
   return 1;
 }
 return 0;
}

/**
 * e_clip_x_drop_announcement - Forget the notices that came before the first piece.
 *
 * The owner's INCR notice is itself a write of our property; it must not be
 * read as the first piece.  Called before the notice is deleted, which is
 * what asks the owner to send.
 */
static void e_clip_x_drop_announcement(void)
{
 if (!e_x_conn_usable("the selection"))
  return;
 XEventsQueued(WpeXInfo.display, QueuedAfterFlush);
 while (e_clip_x_take_notice())
  ;
}

/** e_clip_x_piece_arrived - The loop's condition: a piece came, or the connection is gone. */
static int e_clip_x_piece_arrived(void)
{
 if (!e_x_conn_usable("the selection"))
  return 1;
 if (e_clip_x_take_notice())
  e_clip_x_piece_seen = 1;
 return e_clip_x_piece_seen;
}

/**
 * e_clip_x_say_unreadable - Keep the line a paste tells when it took nothing.
 * @how: what happened; @got: the bytes that came first.
 */
static void e_clip_x_say_unreadable(const char *how, size_t got)
{
 char line[160];

 WPE_FMT_SHOWN(line, "%s after %lu bytes of the clipboard: nothing pasted, paste again to retry",
               how, (unsigned long)got);
 e_clip_unreadable_set(line);
}

/* What taking the property of the paste found. */
enum
{
 E_CLIP_X_PIECE_NONE,           /* nothing of this paste is there (yet) */
 E_CLIP_X_PIECE_TEXT,           /* a piece, added to the text */
 E_CLIP_X_PIECE_END,            /* the empty piece the owner ends with */
 E_CLIP_X_PIECE_NO_ROOM         /* a piece that does not fit */
};

/**
 * e_clip_x_take_piece - Take the piece the owner wrote in the paste's property.
 * @b: what came already.
 *
 * What the user gets: only the owner's own empty piece ends a paste.  A
 * property that is not there (a late notice, a piece of another paste) is
 * waited for, and never read as the end of a half text.
 * Return: an E_CLIP_X_PIECE_* value.
 */
static int e_clip_x_take_piece(EClipXBuf *b)
{
 Atom type;
 unsigned long n;
 unsigned char *prop = e_clip_x_take_property(&type, &n, True);
 int got = E_CLIP_X_PIECE_TEXT;

 e_clip_x_piece_seen = 0;
 if (type == None)
  got = E_CLIP_X_PIECE_NONE;
 else if (n == 0)
  got = E_CLIP_X_PIECE_END;
 else if (prop && e_clip_x_append(b, prop, n) != 0)
  got = E_CLIP_X_PIECE_NO_ROOM;
 if (prop)
  XFree(prop);
 return got;
}

/**
 * e_clip_x_receive_pieces - Take a selection the owner hands over in pieces.
 * @b: what came already (nothing); the owner starts when the first notice was deleted.
 *
 * What the user gets: a big copy from another program (over about 1 MB) is
 * pasted whole, the editor keeps answering while it comes, Esc stops it, and
 * an owner that goes silent for E_CLIP_X_IDLE_MS ends it.  In both nothing is
 * pasted and the status row says how much came.
 * Return: 1 when the last piece came, 0 when it was stopped or went silent.
 */
static int e_clip_x_receive_pieces(EClipXBuf *b)
{
 WpeWork work;
 int64_t last = wpe_clock_ms();
 int done = 0, stopped = 0, silent = 0, broken = 0;

 e_work_begin(&work, E_CLIP_X_PASTE_WORK, 0);
 e_fd_watch(ConnectionNumber(WpeXInfo.display), POLLIN, NULL, NULL, "the selection");
 e_clip_x_piece_seen = 0;
 while (!done && !stopped && !silent && !broken)
 {
  long left = E_CLIP_X_IDLE_MS - (long)(wpe_clock_ms() - last);
  int how = wpe_fd_wait_for(e_clip_x_piece_arrived, left > 0 ? left : 0, E_CLIP_X_WAIT_WHAT);

  wpe_ui_trace("clip pieces wait=%d have=%lu", how, (unsigned long)b->used);
  if (how == WPE_WAIT_INPUT)
   e_clip_x_serve();
  else if (how != WPE_WAIT_DONE)
   silent = 1;
  else if (!e_x_conn_usable("the selection"))
   broken = 1;
  else
  {
   int got = e_clip_x_take_piece(b);

   done = got == E_CLIP_X_PIECE_END;
   broken = got == E_CLIP_X_PIECE_NO_ROOM;
   if (got != E_CLIP_X_PIECE_NONE)
    last = wpe_clock_ms();
  }
  if (!done && e_work_stop())
   stopped = 1;
 }
 e_work_end(&work);
 if (done)
  return 1;
 if (stopped)
  e_clip_x_say_unreadable("The paste was stopped", b->used);
 else if (broken && !e_x_conn_usable("the selection"))
  e_clip_x_say_unreadable("The display went away", b->used);
 else if (broken)
  e_clip_x_say_unreadable("No room for the paste", b->used);
 else
  e_clip_x_say_unreadable("The program that holds it stopped sending", b->used);
 return 0;
}

/**
 * e_clip_x_read_selection - Ask the owner of @sel for its text and take it.
 * @sel: PRIMARY or CLIPBOARD; @len: receives the bytes.
 *
 * What the user gets: the whole text, however big the owner's copy is (it
 * comes in one piece or, over about 1 MB, in several), or a line that says
 * why not (the owner never answered, stopped half way, Esc), never "empty".
 * Return: the bytes, malloc'd and NUL-terminated, or NULL.
 */
static char *e_clip_x_read_selection(Atom sel, int *len)
{
 XEvent ev;
 EClipXBuf b = { NULL, 0, 0 };
 Atom type;
 unsigned long n;
 unsigned char *prop;
 int whole = 1;

 if (!e_x_conn_usable("the selection"))
  return NULL;
 if (!e_clip_x_begin_paste())
  return NULL;
 e_clip_x_drop_late_answers();
 XConvertSelection(WpeXInfo.display, sel, WpeXInfo.utf8_atom,
                   e_clip_x_prop, WpeXInfo.window, CurrentTime);
 XFlush(WpeXInfo.display);
 if (!e_clip_x_wait_notify(&ev))
 {
  if (e_x_conn_usable("the selection"))
   e_clip_x_say_unreadable("The program that holds it said nothing", 0);
  return NULL;
 }
 if (ev.xselection.property == None)
  return NULL;                       /* the owner has no text: nothing to paste */
 prop = e_clip_x_take_property(&type, &n, False);
 if (type == WpeXInfo.incr_atom)
 {
  e_clip_x_drop_announcement();      /* the notice of the INCR property itself is not a piece */
  XDeleteProperty(WpeXInfo.display, WpeXInfo.window, e_clip_x_prop);
  XFlush(WpeXInfo.display);
  whole = e_clip_x_receive_pieces(&b);
 }
 else if (prop && n > 0 && e_clip_x_append(&b, prop, n) != 0)
 {
  e_clip_x_say_unreadable("No room for the paste", 0);
  whole = 0;
 }
 else
  XDeleteProperty(WpeXInfo.display, WpeXInfo.window, e_clip_x_prop);
 if (prop)
  XFree(prop);
 if (!whole || b.used == 0)
 {
  free(b.buf);
  return NULL;
 }
 b.buf[b.used] = '\0';
 *len = (int)b.used;
 return b.buf;
}

/* e_clip_x_get - X11 OS-clipboard reader (the e_clip_os_get backend).
   Which selection is read follows e_clip_paste_order: the newest copy, that
   is CLIPBOARD (another application's, or the editor's own, which gives NULL
   so Paste uses xwpe's internal clipboard, no round-trip), else another
   application's PRIMARY.  The text is fetched as UTF8_STRING, event-driven,
   and returned malloc'd + NUL-terminated (caller frees).  A Paste asked for
   after the server went away reads no selection: there is nothing to read it
   from, and the editor is on its way out. */
static char *e_clip_x_get(int *len)
{
 Atom sels[2];
 int order[2];
 int count, si;
 Window own_clip, own_prim;

 if (!e_x_conn_usable("the selection"))
  return NULL;
 own_clip = XGetSelectionOwner(WpeXInfo.display, WpeXInfo.clipboard_atom);
 own_prim = XGetSelectionOwner(WpeXInfo.display, WpeXInfo.selection_atom);

 count = e_clip_paste_order(own_clip == WpeXInfo.window,
                            own_clip != None && own_clip != WpeXInfo.window,
                            own_prim != None && own_prim != WpeXInfo.window,
                            order);
 for (si = 0; si < count; si++)
  sels[si] = order[si] == E_CLIP_SEL_CLIPBOARD ? WpeXInfo.clipboard_atom
                                               : WpeXInfo.selection_atom;
 for (si = 0; si < count; si++)
 {
  char *out = e_clip_x_read_selection(sels[si], len);

  if (out != NULL || e_clip_unreadable_pending())
   return out;
 }
 return NULL;
}

#endif

