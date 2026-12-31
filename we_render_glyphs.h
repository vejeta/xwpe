#ifndef WE_RENDER_GLYPHS_H
#define WE_RENDER_GLYPHS_H
/*-------------------------------------------------------------------------*\
  <we_render_glyphs.h> -- shared Cairo glyph geometry for xwpe

  The X11 (we_render_cairo.c) and Wayland (we_render_wayland.c) backends are
  deliberately self-contained -- each owns its cairo_t, surface and colour
  table -- but they must paint the SAME box-drawing / scrollbar glyphs and the
  SAME read-only padlock.  That geometry used to be duplicated by hand in both
  files with "keep identical" comments, which invites silent drift.

  These helpers are the single source of that geometry.  They are pure: each
  takes the target cairo_t and the foreground/background RGB triples, so they
  depend on neither backend's colour table nor its surface.  They are `static`
  (internal linkage) so including this header in both renderers adds no link
  dependency between them -- the self-containment is preserved at the object
  level, only the source is shared.
\*-------------------------------------------------------------------------*/
#include <cairo.h>
#include <math.h>
#include <pango/pangocairo.h>

#include "we_utf8.h"

/* Paint box-drawing / scrollbar glyph `sc` (1..12): fill the cell with bg, then
   draw the frame/scrollbar strokes in fg.  Same rectangles the window frames and
   scrollbars have always used. */
static void wpe_glyph_acs(cairo_t *cr, int sc, int px, int py, int fw, int fh,
                          const double fg[3], const double bg[3])
{
 int lw = fw > 8 ? 2 : 1;
 int mx = px + fw / 2;
 int my = py + fh / 2;

 cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
 cairo_rectangle(cr, px, py, fw, fh);
 cairo_fill(cr);

 cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
 switch (sc)
 {
 case 1: /* upper-left corner */
  cairo_rectangle(cr, mx, my, fw - fw/2, lw); cairo_fill(cr);
  cairo_rectangle(cr, mx, my, lw, fh - fh/2); cairo_fill(cr);
  break;
 case 2: /* upper-right corner */
  cairo_rectangle(cr, px, my, fw/2 + lw, lw); cairo_fill(cr);
  cairo_rectangle(cr, mx, my, lw, fh - fh/2); cairo_fill(cr);
  break;
 case 3: /* lower-left corner */
  cairo_rectangle(cr, mx, my, fw - fw/2, lw); cairo_fill(cr);
  cairo_rectangle(cr, mx, py, lw, fh/2 + lw); cairo_fill(cr);
  break;
 case 4: /* lower-right corner */
  cairo_rectangle(cr, px, my, fw/2 + lw, lw); cairo_fill(cr);
  cairo_rectangle(cr, mx, py, lw, fh/2 + lw); cairo_fill(cr);
  break;
 case 5: /* horizontal line */
  cairo_rectangle(cr, px, my, fw, lw); cairo_fill(cr);
  break;
 case 6: case 8: case 9: /* vertical line */
  cairo_rectangle(cr, mx, py, lw, fh); cairo_fill(cr);
  break;
 case 7: case 10: /* scrollbar track (stipple) */
  { int tx, ty;
    for (ty = py; ty < py + fh; ty += 2)
     for (tx = px; tx < px + fw; tx += 2)
      cairo_rectangle(cr, tx, ty, 1, 1);
    cairo_fill(cr);
  }
  break;
 case 11: /* scrollbar thumb */
  { int m = fw > 8 ? 2 : 1;
    cairo_rectangle(cr, px + m, py + m, fw - 2*m, fh - 2*m);
    cairo_fill(cr);
  }
  break;
 }
}

/* Read-only padlock as a crisp vector icon filling a cell_w x cell_h box: a
   rounded body, a stroked inverted-U shackle, and a keyhole punched out in bg.
   Used instead of the colour-emoji U+1F512, which renders at its own bitmap
   size and cannot be fit to a text cell. */
static void wpe_glyph_lock(cairo_t *cr, int px, int py, int cell_w, int cell_h,
                           const double fg[3], const double bg[3])
{
 double bw = cell_w * 0.60;               /* body width               */
 double bh = cell_h * 0.42;               /* body height              */
 double bx = px + (cell_w - bw) / 2.0;
 double by = py + cell_h - bh - cell_h * 0.10;
 double r  = bh * 0.24;                    /* body corner radius       */
 double sr = bw * 0.30;                    /* shackle radius           */
 double scx = px + cell_w / 2.0;           /* shackle / keyhole centre */
 double lw = cell_h * 0.11;                /* shackle thickness        */
 double kr = bh * 0.16;                    /* keyhole radius           */
 double ky = by + bh * 0.40;

 if (lw < 1.5) lw = 1.5;

 cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
 cairo_rectangle(cr, px, py, cell_w, cell_h);
 cairo_fill(cr);

 /* save/restore so the line width + round cap do not leak into later glyphs */
 cairo_save(cr);
 cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);

 cairo_set_line_width(cr, lw);
 cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
 cairo_new_path(cr);
 cairo_arc(cr, scx, by, sr, M_PI, 2.0 * M_PI);
 cairo_stroke(cr);

 cairo_new_path(cr);
 cairo_arc(cr, bx + r,      by + r,      r, M_PI,       1.5 * M_PI);
 cairo_arc(cr, bx + bw - r, by + r,      r, 1.5 * M_PI, 2.0 * M_PI);
 cairo_arc(cr, bx + bw - r, by + bh - r, r, 0.0,        0.5 * M_PI);
 cairo_arc(cr, bx + r,      by + bh - r, r, 0.5 * M_PI, M_PI);
 cairo_close_path(cr);
 cairo_fill(cr);

 cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
 cairo_new_path(cr);
 cairo_arc(cr, scx, ky, kr, 0.0, 2.0 * M_PI);
 cairo_fill(cr);
 cairo_rectangle(cr, scx - kr * 0.55, ky, kr * 1.1, bh * 0.32);
 cairo_fill(cr);

 cairo_restore(cr);
}

/**
 * wpe_glyph_mark_shift - How far right a blank's marks move to lie in their
 * own cells.
 * @layout: the layout that holds @utf8; @utf8/@u8len: the cell's text;
 * @cells_px: the width of the cell or cells in pixels.
 *
 * What the user gets: an accent with no letter before it is drawn inside its
 * own cell, centred, and not in the next one.  A font draws a mark after a
 * blank at an offset of its own (measured with the test font: ink from 13 to
 * 18 pixels in a cell 10 pixels wide), so the offset comes from the ink the
 * layout reports, never from a table.  Text whose base is not a blank is not
 * moved.
 * Return: the pixels to add to the layout's x, 0 when nothing moves.
 */
static int wpe_glyph_mark_shift(PangoLayout *layout, const char *utf8,
                                int u8len, int cells_px)
{
 EUtf8Cluster c;
 PangoRectangle ink;

 e_utf8_cluster_at((const unsigned char *)utf8, u8len, &c);
 if (c.base != ' ' || c.nmarks == 0)
  return 0;
 pango_layout_get_pixel_extents(layout, &ink, NULL);
 if (ink.width <= 0)
  return 0;
 if (ink.width >= cells_px)
  return -ink.x;
 return (cells_px - ink.width) / 2 - ink.x;
}

/**
 * wpe_glyph_fit_cells - Bring the ink of the character in @layout into the
 * width of its cells.
 * @place: where the layout is drawn, its origin at the top left of the cell;
 * the move and the size are put into it; @base: the character.
 *
 * Ink wider than the cells is made smaller, on the same line of writing as
 * the letters beside it; ink that only stands to one side is moved in.  What
 * the font makes for this very width is left alone: lines and blocks reach a
 * little past their cell so that a table has no gaps.  A
 * letter with accents is not asked here: its accents may reach out while the
 * letter itself has the right size.
 */
static void wpe_glyph_fit_cells(cairo_matrix_t *place, PangoLayout *layout,
                                int cells_px, int base)
{
 PangoRectangle ink, advance;
 double scale, baseline;

 pango_layout_get_pixel_extents(layout, &ink, &advance);
 if (ink.width <= 0 || (ink.x >= 0 && ink.x + ink.width <= cells_px))
  return;
 if (advance.width <= cells_px && !e_utf8_is_pictographic(base))
  return;
 if (ink.width <= cells_px)
 {
  place->x0 += ink.x < 0 ? -ink.x : cells_px - ink.width - ink.x;
  return;
 }
 scale = (double)cells_px / ink.width;
 baseline = (double)pango_layout_get_baseline(layout) / PANGO_SCALE;
 place->xx = place->yy = scale;
 place->x0 -= ink.x * scale;
 place->y0 += baseline * (1.0 - scale);
}

/* How far subpixel smoothing paints past the size a glyph reports. */
#define WPE_GLYPH_FRINGE_PX 1

/**
 * wpe_glyph_needs_gray - Would smoothing by colour channel paint beside the
 * cells?
 * @cr: the target; @layout: the text as it is about to be drawn; @place:
 * where it is drawn, in the cell's own coordinates; @cells_px/@cell_h: the
 * cell or cells.
 *
 * Subpixel smoothing filters a glyph one pixel wider than the size it
 * reports, and Cairo leaves out a clip that holds the reported size.  Ink
 * that leaves less than that pixel free inside an edge would so reach the
 * cell beside it (measured: a symbol made to fit 8 pixels marked the 16th and
 * the 25th pixel of a cell from the 17th to the 24th).  Text left where the
 * font puts it, a letter with its accent, is smoothed like every letter.
 * Return: non-zero when the text has to be smoothed with grey levels.
 */
static int wpe_glyph_needs_gray(cairo_t *cr, PangoLayout *layout,
                                const cairo_matrix_t *place, int cells_px,
                                int cell_h)
{
 cairo_font_options_t *options;
 cairo_antialias_t antialias;
 PangoRectangle ink;

 if (place->xx == 1.0 && place->x0 == 0.0)  /* the font's own place */
  return 0;
 options = cairo_font_options_create();
 cairo_get_font_options(cr, options);
 antialias = cairo_font_options_get_antialias(options);
 cairo_font_options_destroy(options);
 if (antialias == CAIRO_ANTIALIAS_NONE)     /* sharp glyphs stay sharp */
  return 0;
 pango_layout_get_pixel_extents(layout, &ink, NULL);
 if (ink.width <= 0)
  return 0;
 return place->x0 + place->xx * ink.x < 1.0
     || place->x0 + place->xx * (ink.x + ink.width) > cells_px - 1.0
     || place->y0 + place->yy * ink.y < 1.0
     || place->y0 + place->yy * (ink.y + ink.height) > cell_h - 1.0;
}

/**
 * wpe_glyph_smooth_gray - Smooth what @layout draws on @cr next with grey
 * levels; the caller's cairo_restore() and a second
 * pango_cairo_update_layout() give the desktop's smoothing back.
 */
static void wpe_glyph_smooth_gray(cairo_t *cr, PangoLayout *layout)
{
 cairo_font_options_t *options = cairo_font_options_create();

 cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
 cairo_set_font_options(cr, options);
 cairo_font_options_destroy(options);
 pango_cairo_update_layout(cr, layout);
}

/**
 * wpe_glyph_place - Where in its cells the text in @layout is drawn: a blank's
 * accents moved over the blank, a symbol too wide made to fit.
 * @place: set to the move and size, from the cell's top left.
 * Return: the pixels the text moved to the right.
 */
static int wpe_glyph_place(cairo_matrix_t *place, PangoLayout *layout,
                           const char *utf8, int u8len, int cells_px)
{
 static const cairo_matrix_t unmoved = { 1.0, 0.0, 0.0, 1.0, 0.0, 0.0 };
 EUtf8Cluster c;
 int shift;

 *place = unmoved;
 e_utf8_cluster_at((const unsigned char *)utf8, u8len, &c);
 shift = wpe_glyph_mark_shift(layout, utf8, u8len, cells_px);
 place->x0 = shift;
 if (c.nmarks == 0 || e_utf8_is_pictographic(c.base))
  wpe_glyph_fit_cells(place, layout, cells_px, c.base);
 return shift;
}

/**
 * wpe_glyph_show_letter - Draw one ASCII letter into its own cell.
 * @cr, @layout, @x, @y, @cells_px, @cell_h: as wpe_glyph_show_text; @letter:
 * the letter, already the text of @layout.
 *
 * What the user gets: a cursor that went over a letter leaves no speck beside
 * it.  A fixed-width font gives every letter the same width, but the foot of
 * an L or an underscore may still reach into the next cell, and there it stays
 * when the letter is painted again alone.
 *
 * Most letters keep clear of the cell's edges and are drawn as they are.  The
 * others are cut at the cell.  Cairo leaves out a clip that holds the size a
 * text reports, and subpixel smoothing paints a pixel more than that size, so
 * the letter is drawn together with a second one two cells on: the text then
 * reports more than the clip holds, and the clip takes the second one away.
 */
static void wpe_glyph_show_letter(cairo_t *cr, PangoLayout *layout, int x,
                                  int y, int cells_px, int cell_h, char letter)
{
 char pair[] = { letter, ' ', letter, '\0' };
 PangoRectangle ink;

 pango_layout_get_pixel_extents(layout, &ink, NULL);
 if (ink.width == 0 || ink.height == 0)
  return;   /* a blank: most cells of a screen, and nothing to paint */
 if (ink.x >= WPE_GLYPH_FRINGE_PX && ink.y >= WPE_GLYPH_FRINGE_PX
     && ink.x + ink.width <= cells_px - WPE_GLYPH_FRINGE_PX
     && ink.y + ink.height <= cell_h - WPE_GLYPH_FRINGE_PX)
 {
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, layout);
  return;
 }
 cairo_save(cr);
 cairo_rectangle(cr, x, y, cells_px, cell_h);
 cairo_clip(cr);
 cairo_move_to(cr, x, y);
 pango_layout_set_text(layout, pair, -1);
 pango_cairo_show_layout(cr, layout);
 cairo_restore(cr);
 pango_layout_set_text(layout, &letter, 1);   /* the caller measures the letter */
}

/**
 * wpe_glyph_show_text - Draw the text of one cell into its own cells.
 * @cr: the target; @layout: the layout to use; @x/@y: the top left of the
 * cell; @cells_px/@cell_h: its size in pixels; @utf8/@u8len: the text, in
 * the colour already set on @cr.
 *
 * What the user gets: a letter with accents never leaves ink in the cell
 * beside it, so repainting one cell on its own (the key that took the last
 * accent away) leaves no stale pixels.  A character whose font draws it wider
 * than its cells (a circled letter, a warning sign) is made smaller until it
 * fits, so it is seen whole and not under its neighbour.  Under subpixel
 * smoothing a character made smaller or moved to the edge is smoothed with
 * grey levels, which stay inside.  One ASCII letter keeps the place and the
 * smoothing the font gives it (wpe_glyph_show_letter).
 * Return: the x the layout was drawn at.
 */
static int wpe_glyph_show_text(cairo_t *cr, PangoLayout *layout, int x, int y,
                               int cells_px, int cell_h, const char *utf8,
                               int u8len)
{
 cairo_matrix_t place;
 int shift, gray;

 pango_layout_set_text(layout, utf8, u8len);
 if (u8len == 1)
 {
  wpe_glyph_show_letter(cr, layout, x, y, cells_px, cell_h, utf8[0]);
  return x;
 }
 shift = wpe_glyph_place(&place, layout, utf8, u8len, cells_px);
 gray = wpe_glyph_needs_gray(cr, layout, &place, cells_px, cell_h);
 cairo_save(cr);
 if (gray)
 {
  wpe_glyph_smooth_gray(cr, layout);
  shift = wpe_glyph_place(&place, layout, utf8, u8len, cells_px);
 }
 cairo_rectangle(cr, x, y, cells_px, cell_h);
 cairo_clip(cr);
 place.x0 += x;
 place.y0 += y;
 cairo_transform(cr, &place);      /* the clip left no path: drawn from 0, 0 */
 pango_cairo_show_layout(cr, layout);
 cairo_restore(cr);
 if (gray)
  pango_cairo_update_layout(cr, layout);
 return x + shift;
}

#endif /* WE_RENDER_GLYPHS_H */
