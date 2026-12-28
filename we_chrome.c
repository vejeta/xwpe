/* we_chrome.c -- the one owner of the fluid pixel scrollbars; see we_chrome.h.
 * Copyright (C) 2026 Juan Manuel Mendez Rey
 * This is free software; see the file COPYING.
 *
 * Moved out of we_render_cairo.c so the native Wayland backend draws the same
 * bars as X11 from the same code: the backends differ only in the canvas.
 */
#ifdef HAVE_CAIRO

#include "we_chrome.h"
#include "we_render.h"
#include "edit.h"
#include "we_thumb.h"            /* the thumb's geometry, shared with the drag and the terminal */
#include "we_paint.h"            /* wpe_paint_chrome_suppressed, wpe_paint_modal_depth */
#include "we_layout.h"           /* wpe_box_next_shown: the cells a box covers */

/* The canvas of the paint in progress; the helpers below read it, so each
   keeps the short signature it had when it lived beside the X11 surface. */
static const WpeChromeCanvas *cv;

/**
 * chrome_color - Make palette entry @ci the source colour, scaled by @scale.
 */
static void chrome_color(int ci, double scale)
{
 cairo_set_source_rgb(cv->cr, cv->colors[ci][0] * scale,
   cv->colors[ci][1] * scale, cv->colors[ci][2] * scale);
}

/** chrome_touch - Tell the canvas a rectangle was painted. */
static void chrome_touch(int x, int y, int w, int h)
{
 if (cv->touch)
  cv->touch(x, y, w, h);
}

/** chrome_touch_arrow - Tell the canvas an arrow was painted. */
static void chrome_touch_arrow(int cx, int cy, int sz)
{
 chrome_touch(cx - sz, cy - sz, 2 * sz + 1, 2 * sz + 1);
}

/** chrome_rect - Fill a rectangle with palette entry @ci. */
static void chrome_rect(int x, int y, int w, int h, int ci)
{
 chrome_color(ci, 1.0);
 cairo_rectangle(cv->cr, x, y, w, h);
 cairo_fill(cv->cr);
 chrome_touch(x, y, w, h);
}

/**
 * chrome_bar_blank - Empty a scroll bar's own cells and keep what is drawn next inside them.
 *
 * What the user gets: the bar looks the same however often it is painted.  The tip of an arrow is wider
 * than its cell and half clear; painted again over a neighbour cell nobody emptied, it grew darker there.
 * The caller ends the limit with cairo_restore.
 */
static void chrome_bar_blank(int x, int y, int w, int h, int ci)
{
 cairo_save(cv->cr);
 cairo_rectangle(cv->cr, x, y, w, h);
 cairo_clip(cv->cr);
 chrome_rect(x, y, w, h, ci);
}

static void chrome_arrow_up(int cx, int cy, int sz, int ci)
{
 chrome_color(ci, 1.0);
 cairo_move_to(cv->cr, cx, cy - sz);
 cairo_line_to(cv->cr, cx - sz, cy + sz / 2);
 cairo_line_to(cv->cr, cx + sz, cy + sz / 2);
 cairo_close_path(cv->cr);
 cairo_fill(cv->cr);
 chrome_touch_arrow(cx, cy, sz);
}

static void chrome_arrow_down(int cx, int cy, int sz, int ci)
{
 chrome_color(ci, 1.0);
 cairo_move_to(cv->cr, cx, cy + sz);
 cairo_line_to(cv->cr, cx - sz, cy - sz / 2);
 cairo_line_to(cv->cr, cx + sz, cy - sz / 2);
 cairo_close_path(cv->cr);
 cairo_fill(cv->cr);
 chrome_touch_arrow(cx, cy, sz);
}

/* The groove is the track colour at half brightness. */
static void chrome_track(int x, int y, int w, int h, int ci)
{
 chrome_color(ci, 0.5);
 cairo_rectangle(cv->cr, x, y, w, h);
 cairo_fill(cv->cr);
 chrome_touch(x, y, w, h);
}

static void chrome_thumb(int x, int y, int w, int h, int ci)
{
 chrome_color(ci, 1.0);
 cairo_rectangle(cv->cr, x, y, w, h);
 cairo_fill(cv->cr);
 chrome_touch(x, y, w, h);
}

/* Thumb offset+length within a track, from the scroll position.  Shared by the
   vertical and horizontal paint and hit-test so a click always lands on the
   painted thumb.  When the content fits the view the thumb fills the track. */
static void chrome_thumb_geometry(int track_start, int track_len,
                                  int total, int visible, int pos,
                                  int *thumb_start, int *thumb_len)
{
 wpe_thumb_geometry(track_start, track_len, total, visible, pos,
                    WPE_THUMB_MIN_PX, track_len, thumb_start, thumb_len);
}

/* The horizontal scrollbar thumb track, in pixels.  This MUST equal the track
   e_scroll_drag_h() maps in we_mouse.c (columns ax+20 .. ex-3), because the
   drag handler is the source of truth: a drag only starts once the hit-test
   confirms the press is on the thumb, and the drag then maps the pointer
   through this same span.  Paint and hit-test both call this so the painted
   thumb, the clickable area and the drag mapping cannot drift apart. */
static void chrome_hscroll_track(FENSTER *f, int *track_left_px, int *track_w_px)
{
 int fw = WpeRender.font_width;
 *track_left_px = (f->a.x + 20) * fw;
 *track_w_px = (f->e.x - 3) * fw - *track_left_px;
}

/* What a window's bars show: how many rows and columns its text has, and the first of each in view. */
typedef struct {
 int known;                  /* 0: nothing painted yet under this window number */
 int rows, top, columns, left;
} ChromeScroll;

/* The places of the text that is on the screen, by the window's number. */
static ChromeScroll chrome_shown[MAXEDT + 1];

/** chrome_scroll_now - Where the text of @f stands at this moment. */
static ChromeScroll chrome_scroll_now(const FENSTER *f)
{
 ChromeScroll at = { 1, 0, 0, 0, 0 };

 if (e_window_text(f))
 {
  at.rows = e_window_text(f)->mxlines;
  at.columns = e_window_text(f)->mx.x;
  at.top = e_window_screen(f)->c.y;
  at.left = e_window_screen(f)->c.x;
 }
 return at;
}

/** chrome_numbered - Is @f a window whose place is kept? */
static int chrome_numbered(const FENSTER *f)
{
 return f->winnum >= 0 && f->winnum <= MAXEDT;
}

/**
 * wpe_chrome_text_painted - The text of window @f was just painted.
 *
 * What the user gets: the thumbs stand beside the text that is on the screen,
 * also when it scrolled under a box (Replace showing the hit it asks about).
 */
void wpe_chrome_text_painted(const FENSTER *f)
{
 if (chrome_numbered(f))
  chrome_shown[f->winnum] = chrome_scroll_now(f);
}

/**
 * chrome_scroll_shown - What the bars of the window @f are to show.
 *
 * What the user gets: a program's output that waits behind an open box moves
 * nothing under it.  Under a box the thumbs stay where the last paint of the
 * window's text put them; with no box they follow the window.
 */
static ChromeScroll chrome_scroll_shown(const FENSTER *f)
{
 ChromeScroll *shown;

 if (!chrome_numbered(f))
  return chrome_scroll_now(f);
 shown = &chrome_shown[f->winnum];
 if (wpe_paint_modal_depth() == 0 || !shown->known)
  *shown = chrome_scroll_now(f);
 return *shown;
}

static void chrome_vscrollbar(FENSTER *f, const ChromeScroll *at, int ci_bg, int ci_fg)
{
 int fw = WpeRender.font_width;
 int fh = WpeRender.font_height;
 int ay = f->a.y, ey = f->e.y, ex = f->e.x;
 int col_x = ex * fw;
 int top = (ay + 1) * fh;
 int bot = ey * fh;
 int h = bot - top;
 int bar_w = fw > 8 ? 5 : 4;
 int bar_x = col_x + (fw - bar_w) / 2;
 int arrow_sz = fw > 8 ? 5 : 3;
 int track_top, track_h, thumb_h, thumb_y;

 if (h < fh * 3)
  return;

 chrome_bar_blank(col_x, top, fw, h, ci_bg);
 chrome_arrow_up(col_x + fw / 2, top + fh / 2, arrow_sz, ci_fg);
 chrome_arrow_down(col_x + fw / 2, bot - fh / 2, arrow_sz, ci_fg);
 cairo_restore(cv->cr);

 track_top = top + fh;
 track_h = h - fh * 2;
 if (track_h <= 0)
  return;

 chrome_track(bar_x, track_top, bar_w, track_h, ci_bg);

 thumb_h = track_h;
 thumb_y = track_top;
 if (at->rows > 1)
  chrome_thumb_geometry(track_top, track_h, at->rows, ey - ay - 1, at->top, &thumb_y, &thumb_h);
 chrome_thumb(bar_x, thumb_y, bar_w, thumb_h, ci_fg);
}

static void chrome_arrow_left(int cx, int cy, int sz, int ci)
{
 chrome_color(ci, 1.0);
 cairo_move_to(cv->cr, cx - sz, cy);
 cairo_line_to(cv->cr, cx + sz / 2, cy - sz);
 cairo_line_to(cv->cr, cx + sz / 2, cy + sz);
 cairo_close_path(cv->cr);
 cairo_fill(cv->cr);
 chrome_touch_arrow(cx, cy, sz);
}

static void chrome_arrow_right(int cx, int cy, int sz, int ci)
{
 chrome_color(ci, 1.0);
 cairo_move_to(cv->cr, cx + sz, cy);
 cairo_line_to(cv->cr, cx - sz / 2, cy - sz);
 cairo_line_to(cv->cr, cx - sz / 2, cy + sz);
 cairo_close_path(cv->cr);
 cairo_fill(cv->cr);
 chrome_touch_arrow(cx, cy, sz);
}

static void chrome_hscrollbar(FENSTER *f, const ChromeScroll *at, int ci_bg, int ci_fg)
{
 int fw = WpeRender.font_width;
 int fh = WpeRender.font_height;
 int ax = f->a.x, ex = f->e.x, ey = f->e.y;
 int hsb_start = ax + 19;
 int hsb_end = ex - 2;
 int row_y = ey * fh;
 int left = hsb_start * fw;
 int right = (hsb_end + 1) * fw;
 int w = right - left;
 int bar_h = fh > 12 ? 5 : 4;
 int bar_y = row_y + (fh - bar_h) / 2;
 int arrow_sz = fh > 12 ? 5 : 3;
 int track_left, track_w, thumb_w, thumb_x;

 if (w < fw * 5)
  return;

 chrome_bar_blank(left, row_y, w, fh, ci_bg);

 /* Arrows sit at the two ends of the bar (left..right); the draggable thumb
    lives in the narrower track between them, whose span is owned by
    chrome_hscroll_track so paint/hit/drag agree. */
 chrome_arrow_left(left + fw / 2, row_y + fh / 2, arrow_sz, ci_fg);
 chrome_arrow_right(right - fw / 2, row_y + fh / 2, arrow_sz, ci_fg);
 cairo_restore(cv->cr);

 chrome_hscroll_track(f, &track_left, &track_w);
 if (track_w <= 0)
  return;

 chrome_track(track_left, bar_y, track_w, bar_h, ci_bg);

 thumb_w = track_w;
 thumb_x = track_left;
 if (at->columns > 1)
  chrome_thumb_geometry(track_left, track_w, at->columns, ex - ax - 1, at->left, &thumb_x, &thumb_w);
 chrome_thumb(thumb_x, bar_y, thumb_w, bar_h, ci_fg);
}

/* A window covered down to just its border column/row would show a lone
   "floating" scrollbar -- its interior hidden by the windows on top, the bar
   peeking out only because it is one column/row wider or offset.  These return
   true only if some interior cell BESIDE the bar is still visible (not covered
   by a window stacked above f).  When false, skip the fluid scrollbar overlay;
   the plain border line drawn by the cell renderer still shows the exposed
   edge -- the authentic Borland look, no stray scrollbar. */
static int chrome_col_content_visible(ECNT *ed, FENSTER *f, int col, int w)
{
 int row, w2;
 for (row = f->a.y + 1; row <= f->e.y - 1; row++)
 {
  int covered = 0;
  for (w2 = w + 1; w2 <= ed->mxedt; w2++)
  {
   FENSTER *g = ed->f[w2];
   if (col >= g->a.x && col <= g->e.x && row >= g->a.y && row <= g->e.y)
   {  covered = 1;  break;  }
  }
  if (!covered)
   return 1;
 }
 return 0;
}

static int chrome_row_content_visible(ECNT *ed, FENSTER *f, int row, int w)
{
 int col, w2;
 for (col = f->a.x + 1; col <= f->e.x - 1; col++)
 {
  int covered = 0;
  for (w2 = w + 1; w2 <= ed->mxedt; w2++)
  {
   FENSTER *g = ed->f[w2];
   if (col >= g->a.x && col <= g->e.x && row >= g->a.y && row <= g->e.y)
   {  covered = 1;  break;  }
  }
  if (!covered)
   return 1;
 }
 return 0;
}

/* chrome_window_pixel_rect - A window's full extent in device pixels.  Windows
   are stored in character cells (a.x..e.x, a.y..e.y); the chrome works in
   pixels.  Used wherever a window must be clipped or subtracted as a region. */
static void chrome_window_pixel_rect(FENSTER *f, cairo_rectangle_int_t *r)
{
 int fw = WpeRender.font_width, fh = WpeRender.font_height;
 r->x = fw * f->a.x;
 r->y = fh * f->a.y;
 r->width = fw * (f->e.x - f->a.x + 1);
 r->height = fh * (f->e.y - f->a.y + 1);
}

/* chrome_subtract_boxes - Take the cells the boxes on the screen cover out of
   @vis: a dialog, a menu or a list is no window, and the bars are painted
   after the cells. */
static void chrome_subtract_boxes(cairo_region_t *vis)
{
 int fw = WpeRender.font_width, fh = WpeRender.font_height, slot = 0;
 WpeBoxRect at;

 while (wpe_box_next_shown(&slot, &at))
 {
  cairo_rectangle_int_t r;

  r.x = fw * at.bx_left;
  r.y = fh * at.bx_top;
  r.width = fw * (at.bx_right - at.bx_left + 1);
  r.height = fh * (at.bx_bottom - at.bx_top + 1);
  cairo_region_subtract_rectangle(vis, &r);
 }
}

/* chrome_visible_region - The on-screen region of the window at z-level w that
   is NOT hidden by any window stacked above it or by a box: its own rectangle
   MINUS the union of every higher window (f[w+1..mxedt]).  cairo_region_t does exact
   integer-rectangle set algebra, so this stays correct even when the covering
   windows overlap EACH OTHER (a cascade) -- where an even-odd path clip would
   miscount the triple-overlap band and let a covered scrollbar bleed through.
   Caller owns the returned region (cairo_region_destroy). */
static cairo_region_t *chrome_visible_region(ECNT *ed, int w)
{
 cairo_rectangle_int_t r;
 cairo_region_t *vis;
 int w2;

 chrome_window_pixel_rect(ed->f[w], &r);
 vis = cairo_region_create_rectangle(&r);
 for (w2 = w + 1; w2 <= ed->mxedt; w2++)
 {
  cairo_rectangle_int_t gr;
  chrome_window_pixel_rect(ed->f[w2], &gr);
  cairo_region_subtract_rectangle(vis, &gr);
 }
 chrome_subtract_boxes(vis);
 return vis;
}

/* chrome_clip_to_region - Restrict subsequent Cairo drawing to a region.  A
   region is a set of DISJOINT rectangles, so adding them all to the path and
   filling with the default winding rule is an exact clip; an empty region
   (window fully covered) clips to nothing, which is exactly what such a window
   wants. */
static void chrome_clip_to_region(cairo_region_t *reg)
{
 int n = cairo_region_num_rectangles(reg), i;

 for (i = 0; i < n; i++)
 {
  cairo_rectangle_int_t r;
  cairo_region_get_rectangle(reg, i, &r);
  cairo_rectangle(cv->cr, r.x, r.y, r.width, r.height);
 }
 cairo_clip(cv->cr);
}

/* Scrollbar colour indices into the editor palette: a focused window draws its
   bars in the bright "active" pair, a background window in the dimmed pair, so
   the user can tell at a glance which window has focus (Borland convention). */
#define CHROME_BAR_TRACK_ACTIVE    4   /* track groove, focused window  */
#define CHROME_BAR_TRACK_INACTIVE  0   /* track groove, background window */
#define CHROME_BAR_THUMB_ACTIVE    7   /* thumb + arrow markers, focused */
#define CHROME_BAR_THUMB_INACTIVE  8   /* thumb + arrow markers, background */

/* chrome_paint_window_scrollbars - Paint window w's fluid vertical and
   horizontal scrollbars, in focused or background colours.  Each bar is drawn
   only when some interior cell BESIDE it is still exposed, so a window covered
   down to just its border shows the plain border line, not a lone floating bar.
   The caller has already clipped the context to the window's visible region. */
static void chrome_paint_window_scrollbars(ECNT *ed, FENSTER *f, int w,
                                           int is_active)
{
 int track = is_active ? CHROME_BAR_TRACK_ACTIVE : CHROME_BAR_TRACK_INACTIVE;
 int thumb = is_active ? CHROME_BAR_THUMB_ACTIVE : CHROME_BAR_THUMB_INACTIVE;
 ChromeScroll at = chrome_scroll_shown(f);

 if (chrome_col_content_visible(ed, f, f->e.x - 1, w))
  chrome_vscrollbar(f, &at, track, thumb);
 /* A scrollbar is a run of requests of its own, and a display library may
    report a broken connection from inside the one that flushed: the bar
    after it is left alone, silently, as the cell loops leave the cells after
    one. */
 if (chrome_row_content_visible(ed, f, f->e.y - 1, w) &&
     (!cv->usable || cv->usable()))
  chrome_hscrollbar(f, &at, track, thumb);
}

void wpe_chrome_paint(const WpeChromeCanvas *canvas)
{
 int w;

 if (!canvas || !canvas->cr || !WpeEditor || wpe_paint_chrome_suppressed())
  return;
 cv = canvas;

 /* One window a pass, and every glyph of it may be a request: a loss found
    inside the paint of one window leaves the ones after it alone. */
 for (w = 1; w <= WpeEditor->mxedt && (!cv->usable || cv->usable()); w++)
 {
  /* f[] is indexed by Z-LEVEL (f[1]=bottom .. f[mxedt]=top), the same
     convention the cell compositor uses (e_repaint_desk_nopic).  The active
     window is the topmost, f[mxedt].  (An earlier version indexed f[edt[w]]
     -- by window NUMBER -- which only matches when edt is the identity, i.e.
     windows never reordered; after a click/raise it read the WRONG window's
     geometry and the scrollbars bled.) */
  FENSTER *f = WpeEditor->f[w];
  int is_active = (w == WpeEditor->mxedt);

  if (!DTMD_ISTEXT(f->dtmd))
   continue;

  /* Clip this window's fluid scrollbars to the part of it still visible -- its
     rectangle minus the union of the windows stacked above it.  Drawn here
     after the cells and z-order-blind, an unclipped covered scrollbar paints
     over the window covering it (the zoom/drag/3-window bleed). */
  cairo_save(cv->cr);
  {
   cairo_region_t *vis = chrome_visible_region(WpeEditor, w);
   chrome_clip_to_region(vis);
   cairo_region_destroy(vis);
  }

  chrome_paint_window_scrollbars(WpeEditor, f, w, is_active);

  cairo_restore(cv->cr);
 }
 cv = NULL;
}

int wpe_chrome_hit_vthumb_of(FENSTER *f, int col, int row)
{
 int fh = WpeRender.font_height;
 int ay, ey, track_top, track_h, thumb_h, thumb_y;

 if (!f || !DTMD_ISTEXT(f->dtmd) || col != f->e.x)
  return 0;
 ay = f->a.y;
 ey = f->e.y;
 if (row <= ay + 1 || row >= ey - 1)
  return 0;

 /* Same track as chrome_vscrollbar's paint: top (ay+1)*fh + one arrow
    row, height minus the two arrow rows. */
 track_top = (ay + 2) * fh;
 track_h = (ey - ay - 3) * fh;
 if (track_h <= 0)
  return 0;

 /* Only a draggable thumb counts as a hit.  When the content fits the view
    (mxlines <= visible) chrome_thumb_geometry reports a full-track thumb, but
    there is nothing to drag -- report no hit so the caller treats the press
    as click-to-position instead. */
 if (!e_window_text(f) || e_window_text(f)->mxlines <= ey - ay - 1)
  return 0;
 chrome_thumb_geometry(track_top, track_h, e_window_text(f)->mxlines, ey - ay - 1,
                       e_window_screen(f)->c.y, &thumb_y, &thumb_h);
 return row * fh >= thumb_y && row * fh < thumb_y + thumb_h;
}

int wpe_chrome_hit_hthumb_of(FENSTER *f, int col, int row)
{
 int fw = WpeRender.font_width;
 int ex, ax, track_left, track_w, thumb_w, thumb_x;

 if (!f || !DTMD_ISTEXT(f->dtmd) || row != f->e.y)
  return 0;
 ex = f->e.x;
 ax = f->a.x;

 /* Same track and thumb math as the paint (chrome_hscroll_track +
    chrome_thumb_geometry), so a press only registers on the visible thumb.
    Require the content to overflow the view (mx.x > visible): when it fits,
    there is no draggable thumb and the press must fall through to
    click-to-position, exactly as the drag handler (e_scroll_drag_h) expects. */
 chrome_hscroll_track(f, &track_left, &track_w);
 if (!e_window_text(f) || e_window_text(f)->mx.x <= ex - ax - 1 || track_w <= 0)
  return 0;
 chrome_thumb_geometry(track_left, track_w, e_window_text(f)->mx.x, ex - ax - 1,
                       e_window_screen(f)->c.x, &thumb_x, &thumb_w);
 return col * fw >= thumb_x && col * fw < thumb_x + thumb_w;
}

#endif /* HAVE_CAIRO */
