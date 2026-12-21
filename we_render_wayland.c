/* we_render_wayland.c -- Cairo + Pango rendering backend for native Wayland.
 *
 * The X11 backend renders the SCREENCELL grid with Cairo onto a server-side
 * Pixmap (we_render_cairo.c).  Wayland has no server-side drawables, so this
 * backend points the very same Cairo drawing model at a CPU image surface laid
 * directly over the wl_shm frame buffer (WpeWl.pixels): the glyph/rect/line
 * primitives are identical in spirit; only the surface and the "present" step
 * differ (wl_surface attach/commit instead of XCopyArea).
 *
 * It is intentionally self-contained rather than sharing we_render_cairo.c's
 * statics: that file is X11-coupled (cairo-xlib, XCopyArea) and is
 * the long-verified desktop path, so the Wayland bring-up keeps it untouched.
 * Once both backends are covered by tests, the common Cairo core (primitives +
 * Pango font + fluid-scrollbar chrome) is a clean follow-up extraction.
 */

#ifdef HAVE_WAYLAND

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <cairo.h>
#include <pango/pangocairo.h>

#include "we_render.h"
#include "we_chrome.h"     /* the scrollbars' owner: this file gives it the Wayland canvas */
#include "we_wayland.h"
#include "we_wlframe.h"    /* wpe_wlframe_present: the one commit of the surface */
#include "we_lsp.h"       /* e_lsp_sem_slot_rgb, LSP_SEM_TC_MAX */
#include "we_render_glyphs.h"  /* wpe_glyph_acs / wpe_glyph_lock (shared with X11) */

static cairo_surface_t      *wcr_surface;   /* image surface over WpeWl.pixels */
static cairo_t              *wcr;
static PangoLayout          *pg_layout;
static PangoFontDescription *pg_font;

/* 16 base colours + up to LSP_SEM_TC_MAX semantic-token truecolor slots at
   indices 16+slot (a foreground index >= 16 paints a slot's exact RGB), in
   Cairo's 0..1 range -- the same layout as we_render_cairo.c's cairo_colors. */
static double wl_colors[16 + LSP_SEM_TC_MAX][3];

/* The 16 xwpe palette colours as RGB.  These are the standard X11 rgb.txt
   values for the names the X11 backend allocates (WpeXColorNames in WeXterm.c);
   listing them directly keeps the native backend free of any X11 dependency
   for colour resolution (Wayland has no colormap or X resource database). */
static const unsigned char wl_palette_rgb[16][3] = {
 {   0,   0,   0 },  /*  0 Black            */
 { 205,   0,   0 },  /*  1 Red3             */
 {  34, 139,  34 },  /*  2 Forest Green     */
 { 165,  42,  42 },  /*  3 Brown            */
 {  72,  61, 139 },  /*  4 Dark Slate Blue  */
 { 208,  32, 144 },  /*  5 Violet Red       */
 {   0, 197, 205 },  /*  6 Turquoise3       */
 { 211, 211, 211 },  /*  7 Light Gray       */
 {  47,  79,  79 },  /*  8 Dark Slate Grey  */
 { 255,   0,   0 },  /*  9 Red1             */
 {   0, 255,   0 },  /* 10 Green            */
 { 255, 255,   0 },  /* 11 Yellow           */
 {   0,   0, 255 },  /* 12 Blue             */
 { 238, 130, 238 },  /* 13 Violet           */
 {   0, 245, 255 },  /* 14 Turquoise1       */
 { 255, 255, 255 }   /* 15 White            */
};

/**
 * wpe_render_wayland_palette_rgb - The colour the Wayland window shows for
 * palette entry @idx.
 * @idx: palette index, 0..15
 * @rgb: receives red, green and blue, 8 bits each
 *
 * Fills the display table's palette slot (e_u_palette_rgb), so the User
 * Screen matches a program's colours against the sixteen the editor really
 * paints with: an ANSI red shows as the editor's red.
 *
 * Return: 1 for a palette index, 0 for any other number.
 */
int wpe_render_wayland_palette_rgb(int idx, unsigned char rgb[3])
{
 int ch;

 if (idx < 0 || idx >= 16)
  return 0;
 for (ch = 0; ch < 3; ch++)
  rgb[ch] = wl_palette_rgb[idx][ch];
 return 1;
}

static void wl_render_init_colors(void)
{
 int i, s, r, g, b;

 for (i = 0; i < 16; i++)
 {
  wl_colors[i][0] = wl_palette_rgb[i][0] / 255.0;
  wl_colors[i][1] = wl_palette_rgb[i][1] / 255.0;
  wl_colors[i][2] = wl_palette_rgb[i][2] / 255.0;
 }
 for (s = 0; s < LSP_SEM_TC_MAX; s++)
 {
  if (!e_lsp_sem_slot_rgb(s, &r, &g, &b))
   break;
  wl_colors[16 + s][0] = r / 255.0;
  wl_colors[16 + s][1] = g / 255.0;
  wl_colors[16 + s][2] = b / 255.0;
 }
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Drawing primitives (operate on the image surface / wl_shm memory)
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

static void wr_set_color(int idx)
{
 cairo_set_source_rgb(wcr, wl_colors[idx][0], wl_colors[idx][1], wl_colors[idx][2]);
}

static void wr_draw_rect(int x, int y, int w, int h, int color_idx)
{
 wr_set_color(color_idx);
 cairo_rectangle(wcr, x, y, w, h);
 cairo_fill(wcr);
}

static void wr_clear_rect(int x, int y, int w, int h, int color_idx)
{
 wr_draw_rect(x, y, w, h, color_idx);
}

static void wr_draw_text(int x, int y, const char *utf8, int u8len,
                         int cell_width, int fg_idx, int bg_idx)
{
 wr_draw_rect(x, y, WpeRender.font_width * cell_width, WpeRender.font_height, bg_idx);
 wr_set_color(fg_idx);
 wpe_glyph_show_text(wcr, pg_layout, x, y, WpeRender.font_width * cell_width,
                     WpeRender.font_height, utf8, u8len);
}

static void wr_draw_line(int x1, int y1, int x2, int y2, int color_idx, int width)
{
 wr_set_color(color_idx);
 cairo_set_line_width(wcr, width);
 cairo_move_to(wcr, x1 + 0.5, y1 + 0.5);
 cairo_line_to(wcr, x2 + 0.5, y2 + 0.5);
 cairo_stroke(wcr);
}

/* Box-drawing / scrollbar glyphs (sc 1..12) -- shared geometry with the X11
   renderer (wpe_glyph_acs), so the two backends draw an identical frame. */
static void wr_draw_acs(int sc, int px, int py, int fg_idx, int bg_idx)
{
 wpe_glyph_acs(wcr, sc, px, py, WpeRender.font_width, WpeRender.font_height,
               wl_colors[fg_idx], wl_colors[bg_idx]);
}

/* Read-only padlock -- shared geometry with the X11 renderer (wpe_glyph_lock). */
static void wr_draw_lock(int px, int py, int cw, int fg_idx, int bg_idx)
{
 wpe_glyph_lock(wcr, px, py, WpeRender.font_width * cw, WpeRender.font_height,
                wl_colors[fg_idx], wl_colors[bg_idx]);
}

/**
 * wpe_render_wayland_chrome - Paint the scrollbars over the cells just painted.
 *
 * What the user gets: the same pixel scrollbar as on X11 (the arrows, the
 * groove and a thumb that moves by pixels), drawn by the chrome owner
 * (we_chrome.c) onto the frame's own memory.  Called after the cells and
 * before the cursor, on every refresh, as the X11 refresh does.  The surface
 * is local shared memory, so there is nothing to refuse while painting (a
 * lost compositor is refused at wpe_wlframe_present), and the present sends
 * the whole frame, so no rectangle is reported.
 */
void wpe_render_wayland_chrome(void)
{
 WpeChromeCanvas canvas;

 if (!wcr)
  return;
 canvas.cr = wcr;
 canvas.colors = wl_colors;
 canvas.touch = NULL;
 canvas.usable = NULL;
 wpe_chrome_paint(&canvas);
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Present / blit / resize
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* The image surface writes straight into the displayed wl_shm buffer, so a
   "present" is: make sure Cairo has flushed its writes, then hand the changed
   rectangle to the frame owner, the only code that commits the surface (it
   acknowledges the compositor's configure with the first frame that fits it).
   (Proper buffer-release / double-buffering against tearing is added with the
   frame-callback work.) */
static void wr_present(int x, int y, int w, int h)
{
 if (!wcr_surface)
  return;
 cairo_surface_flush(wcr_surface);
 wpe_wlframe_present(x, y, w, h);
}

static void wr_flush(int x, int y, int w, int h) { wr_present(x, y, w, h); }
static void wr_flush_all(void)
{
 wr_present(0, 0, wpe_wlframe_width(), wpe_wlframe_height());
}

/**
 * wr_clip_blit - Keep a blit's rectangles inside the buffer.
 * @sx: source left; @sy: source top; @dx: destination left; @dy: destination top.
 * @w: width, shortened in place; @h: height, shortened in place.
 *
 * The grid can be larger than the buffer when the window is below the
 * minimum grid (the buffer is then the window's own size): Cairo clips its
 * drawing, a memmove does not, so a scroll there would copy past the buffer.
 */
static void wr_clip_blit(int sx, int sy, int dx, int dy, int *w, int *h)
{
 int right = sx > dx ? sx : dx;
 int bottom = sy > dy ? sy : dy;

 if (*w > wpe_wlframe_width() - right)
  *w = wpe_wlframe_width() - right;
 if (*h > wpe_wlframe_height() - bottom)
  *h = wpe_wlframe_height() - bottom;
}

/* Copy a pixel rectangle within the single buffer (used by smooth scroll).
   Row-wise memmove handles vertical overlap in both directions. */
static void wr_blit(int sx, int sy, int dx, int dy, int w, int h)
{
 int row, bytes;

 if (!WpeWl.pixels || w <= 0 || h <= 0 || sx < 0 || sy < 0 || dx < 0 || dy < 0)
  return;
 wr_clip_blit(sx, sy, dx, dy, &w, &h);
 if (w <= 0 || h <= 0)
  return;
 bytes = w * 4;
 cairo_surface_flush(wcr_surface);
 if (dy <= sy)
  for (row = 0; row < h; row++)
   memmove(WpeWl.pixels + (size_t)(dy + row) * WpeWl.width + dx,
           WpeWl.pixels + (size_t)(sy + row) * WpeWl.width + sx, bytes);
 else
  for (row = h - 1; row >= 0; row--)
   memmove(WpeWl.pixels + (size_t)(dy + row) * WpeWl.width + dx,
           WpeWl.pixels + (size_t)(sy + row) * WpeWl.width + sx, bytes);
 cairo_surface_mark_dirty_rectangle(wcr_surface, dx, dy, w, h);
}

/* Re-point the Cairo image surface at the (already reallocated) wl_shm buffer
   after a resize.  we_wayland.c reallocates WpeWl.pixels/stride first, then
   calls this. */
static void wr_resize(int pixel_w, int pixel_h)
{
 if (wcr)         cairo_destroy(wcr);
 if (wcr_surface) cairo_surface_destroy(wcr_surface);
 wcr_surface = cairo_image_surface_create_for_data(
   (unsigned char *)WpeWl.pixels, CAIRO_FORMAT_RGB24,
   pixel_w, pixel_h, WpeWl.stride);
 wcr = cairo_create(wcr_surface);
 cairo_set_antialias(wcr, CAIRO_ANTIALIAS_GRAY);
}

static void wr_cleanup(void)
{
 if (pg_font)    { pango_font_description_free(pg_font); pg_font = NULL; }
 if (pg_layout)  { g_object_unref(pg_layout); pg_layout = NULL; }
 if (wcr)        { cairo_destroy(wcr); wcr = NULL; }
 if (wcr_surface){ cairo_surface_destroy(wcr_surface); wcr_surface = NULL; }
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Font + init
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* Editor font point size: an explicit XWPE_FONT_SIZE wins (works headless and
   over SSH); otherwise a sane default.  Clamped so a typo cannot make a 1px or
   4000px grid. */
static int wl_font_point_size(void)
{
 const char *env = getenv("XWPE_FONT_SIZE");
 int pt = (env && *env) ? atoi(env) : 0;
 if (pt < 4 || pt > 96)
  pt = 11;
 return pt;
}

static void wl_render_init_font(void)
{
 PangoRectangle logical;
 PangoContext *ctx;
 PangoFontMetrics *metrics;
 char font_with_size[64];

 pg_layout = pango_cairo_create_layout(wcr);
 snprintf(font_with_size, sizeof font_with_size, "monospace %d", wl_font_point_size());
 pg_font = pango_font_description_from_string(font_with_size);
 pango_layout_set_font_description(pg_layout, pg_font);

 pango_layout_set_text(pg_layout, "M", 1);
 pango_layout_get_pixel_extents(pg_layout, NULL, &logical);

 ctx = pango_layout_get_context(pg_layout);
 metrics = pango_context_get_metrics(ctx, pg_font, NULL);

 WpeRender.font_width  = logical.width;
 WpeRender.font_height = logical.height;
 WpeRender.font_ascent = pango_font_metrics_get_ascent(metrics) / PANGO_SCALE;

 pango_font_metrics_unref(metrics);
}

static void wr_set_backend(void)
{
 WpeRender.draw_rect  = wr_draw_rect;
 WpeRender.draw_text  = wr_draw_text;
 WpeRender.draw_line  = wr_draw_line;
 WpeRender.clear_rect = wr_clear_rect;
 WpeRender.draw_acs   = wr_draw_acs;
 WpeRender.draw_lock  = wr_draw_lock;
 WpeRender.flush      = wr_flush;
 WpeRender.flush_all  = wr_flush_all;
 WpeRender.blit       = wr_blit;
 WpeRender.resize     = wr_resize;
 WpeRender.cleanup    = wr_cleanup;
}

/* wpe_render_wayland_probe_cell - measure the monospace cell (width x height in
   px) on a throwaway image surface, WITHOUT touching the real wl_shm buffer.
   Lets WpeWaylandInit size the window to a cell grid before the buffer exists
   (the persistent layout is built later by wpe_render_wayland_init). */
int wpe_render_wayland_probe_cell(int *cw, int *ch)
{
 cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 8, 8);
 cairo_t *c = cairo_create(s);
 PangoLayout *l = pango_cairo_create_layout(c);
 PangoFontDescription *f;
 PangoRectangle lg;
 char fws[64];

 snprintf(fws, sizeof fws, "monospace %d", wl_font_point_size());
 f = pango_font_description_from_string(fws);
 pango_layout_set_font_description(l, f);
 pango_layout_set_text(l, "M", 1);
 pango_layout_get_pixel_extents(l, NULL, &lg);
 *cw = lg.width  > 0 ? lg.width  : 8;
 *ch = lg.height > 0 ? lg.height : 16;
 pango_font_description_free(f);
 g_object_unref(l);
 cairo_destroy(c);
 cairo_surface_destroy(s);
 return 0;
}

/* wpe_render_wayland_init - lay a Cairo image surface over the (already
   allocated) wl_shm buffer, load the font, build the colour table and publish
   the primitives through WpeRender.  Returns 0 on success. */
int wpe_render_wayland_init(void)
{
 if (!WpeWl.pixels || WpeWl.width <= 0 || WpeWl.height <= 0)
  return -1;

 wl_render_init_colors();
 wcr_surface = cairo_image_surface_create_for_data(
   (unsigned char *)WpeWl.pixels, CAIRO_FORMAT_RGB24,
   WpeWl.width, WpeWl.height, WpeWl.stride);
 wcr = cairo_create(wcr_surface);
 cairo_set_antialias(wcr, CAIRO_ANTIALIAS_GRAY);
 wl_render_init_font();
 wr_set_backend();
 return 0;
}

#endif /* HAVE_WAYLAND */
