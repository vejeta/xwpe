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
 * the move and the size are put into it; @emoji: it is one.
 *
 * Ink wider than the cells is made smaller, on the same line of writing as
 * the letters beside it; ink that only stands to one side is moved in.  What
 * the font makes for this very width is left alone: lines and blocks reach a
 * little past their cell so that a table has no gaps.  A
 * letter with accents is not asked here: its accents may reach out while the
 * letter itself has the right size.
 */
static void wpe_glyph_fit_cells(cairo_matrix_t *place, PangoLayout *layout,
                                int cells_px, int emoji)
{
 PangoRectangle ink, advance;
 double scale, baseline;

 pango_layout_get_pixel_extents(layout, &ink, &advance);
 if (ink.width <= 0 || (ink.x >= 0 && ink.x + ink.width <= cells_px))
  return;
 if (advance.width <= cells_px && !emoji)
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
 if (c.nmarks == 0 || e_utf8_is_emoji(&c))
  wpe_glyph_fit_cells(place, layout, cells_px, e_utf8_is_emoji(&c));
 return shift;
}

/**
 * wpe_glyph_is_one_picture - Did the font make one picture of the text in
 * @layout, and not one for each of its parts?
 */
static int wpe_glyph_is_one_picture(PangoLayout *layout)
{
 PangoLayoutIter *iter = pango_layout_get_iter(layout);
 PangoLayoutRun *run;
 int k, wide = 0;

 do
 {
  run = pango_layout_iter_get_run_readonly(iter);
  for (k = 0; run != NULL && k < run->glyphs->num_glyphs; k++)
   wide += run->glyphs->glyphs[k].geometry.width > 0;
 }
 while (pango_layout_iter_next_run(iter));
 pango_layout_iter_free(iter);
 return wide <= 1;
}

/**
 * wpe_glyph_set_text - Put the text of one cell into @layout.
 * @utf8/@u8len: the text.
 *
 * What the user gets: an emoji sequence is one picture.  Where the font has
 * none for it (a family whose members each have a skin tone), the first
 * member is shown in the two cells, and not all of them too small to see.
 * Return: the bytes of the text that are in @layout.
 */
static int wpe_glyph_set_text(PangoLayout *layout, const char *utf8, int u8len)
{
 EUtf8Cluster c;
 int at;

 pango_layout_set_text(layout, utf8, u8len);
 if (u8len <= E_UTF8_MAX_BYTES)
  return u8len;
 e_utf8_cluster_at((const unsigned char *)utf8, u8len, &c);
 if (!e_utf8_is_pictographic(c.base) || wpe_glyph_is_one_picture(layout))
  return u8len;
 for (at = c.base_bytes; at < u8len && !e_utf8_ends_in_joiner((const unsigned char *)utf8, 0, at); at++)
  ;
 pango_layout_set_text(layout, utf8, at);
 if (wpe_glyph_is_one_picture(layout))
  return at;
 pango_layout_set_text(layout, utf8, c.base_bytes);
 return c.base_bytes;
}

/**
 * wpe_glyph_keeps_clear - Is the ink of @layout, drawn at @place, so far from
 * the edges of its cells that smoothing cannot carry it into the next one?
 * @cells_px/@cell_h: the size of the cells in pixels.  Text with no ink is
 * clear.
 */
static int wpe_glyph_keeps_clear(PangoLayout *layout,
                                 const cairo_matrix_t *place, int cells_px,
                                 int cell_h)
{
 PangoRectangle ink;

 pango_layout_get_pixel_extents(layout, &ink, NULL);
 if (ink.width == 0 || ink.height == 0)
  return 1;
 return place->x0 + place->xx * ink.x >= WPE_GLYPH_FRINGE_PX
     && place->y0 + place->yy * ink.y >= WPE_GLYPH_FRINGE_PX
     && place->x0 + place->xx * (ink.x + ink.width)
        <= cells_px - WPE_GLYPH_FRINGE_PX
     && place->y0 + place->yy * (ink.y + ink.height)
        <= cell_h - WPE_GLYPH_FRINGE_PX;
}

/**
 * wpe_glyph_show_placed - Draw @layout moved and sized by @place, in the cell
 * whose top left is @x, @y.
 */
static void wpe_glyph_show_placed(cairo_t *cr, PangoLayout *layout,
                                  const cairo_matrix_t *place, int x, int y)
{
 cairo_matrix_t at = *place;
 PangoRectangle ink;

 pango_layout_get_pixel_extents(layout, &ink, NULL);
 if (ink.width == 0 || ink.height == 0)
  return;   /* a blank: most cells of a screen, and nothing to paint */
 at.x0 += x;
 at.y0 += y;
 cairo_save(cr);
 cairo_transform(cr, &at);
 cairo_move_to(cr, 0, 0);
 pango_cairo_show_layout(cr, layout);
 cairo_restore(cr);
}

/**
 * wpe_glyph_letter_clipped - Draw one ASCII letter under the clip of its cell.
 *
 * Cairo leaves out a clip that holds the size a text reports, so the letter
 * is drawn together with a second one two cells on: the text then reports
 * more than the clip holds, and the clip takes the second one away.  This
 * costs little, and holds because the pair is one run of one font.
 */
static void wpe_glyph_letter_clipped(cairo_t *cr, PangoLayout *layout,
                                     const cairo_matrix_t *place, int x, int y,
                                     char letter)
{
 char pair[] = { letter, ' ', letter, '\0' };

 pango_layout_set_text(layout, pair, -1);
 wpe_glyph_show_placed(cr, layout, place, x, y);
 pango_layout_set_text(layout, &letter, 1);   /* the caller measures the letter */
}

/**
 * wpe_glyph_on_own_surface - Draw text on a surface of the size of its cells,
 * and that on the target.
 *
 * Text of more than one run (a letter and an accent from another font) is
 * drawn run by run, and the clip is left out for each run that it holds.
 * What does not lie on the surface cannot be drawn.  The surface starts as a
 * copy of the ground, so that smoothing by colour channel works on it.
 *
 * The surface has a context of its own.  A Cairo context that failed once
 * draws nothing any more, so @cr is not touched before the text is ready: a
 * machine short of memory loses no more than the cut.
 * Return: 1 when the text is on the target, 0 when nothing was drawn.
 */
static int wpe_glyph_on_own_surface(cairo_t *cr, PangoLayout *layout,
                                    const cairo_matrix_t *place, int x, int y,
                                    int cells_px, int cell_h)
{
 cairo_surface_t *under = cairo_get_target(cr);
 cairo_surface_t *own = cairo_surface_create_similar(under, CAIRO_CONTENT_COLOR,
                                                     cells_px, cell_h);
 cairo_t *on = cairo_create(own);
 int drawn;

 cairo_set_source_surface(on, under, -x, -y);
 cairo_pattern_set_filter(cairo_get_source(on), CAIRO_FILTER_NEAREST);
 cairo_paint(on);
 cairo_set_source(on, cairo_get_source(cr));
 wpe_glyph_show_placed(on, layout, place, 0, 0);
 drawn = cairo_status(on) == CAIRO_STATUS_SUCCESS;
 cairo_destroy(on);
 if (drawn)
 {
  cairo_set_source_surface(cr, own, x, y);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
  cairo_paint(cr);
 }
 cairo_surface_destroy(own);
 return drawn;
}

/**
 * wpe_glyph_show_cut - Draw text that reaches the edge of its cells, cut there.
 * The parameters are those of wpe_glyph_show_text, with the @place it found.
 *
 * What the user gets: a cursor that went over a character leaves no speck
 * beside it.  The foot of an L or a circled digit may reach into the next
 * cell, and there it stays when the character is painted again alone.
 *
 * The size a text reports is rounded and leaves out what smoothing adds, so
 * ink that seems to end at the edge may go a pixel past it, and a clip alone
 * does not stop it (see the two ways above).
 */
static void wpe_glyph_show_cut(cairo_t *cr, PangoLayout *layout,
                               const cairo_matrix_t *place, int x, int y,
                               int cells_px, int cell_h, const char *utf8,
                               int u8len)
{
 cairo_save(cr);
 cairo_rectangle(cr, x, y, cells_px, cell_h);
 cairo_clip(cr);
 if (u8len == 1)
  wpe_glyph_letter_clipped(cr, layout, place, x, y, utf8[0]);
 else if (!wpe_glyph_on_own_surface(cr, layout, place, x, y, cells_px, cell_h))
  wpe_glyph_show_placed(cr, layout, place, x, y);
 cairo_restore(cr);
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
 * fits, so it is seen whole and not under its neighbour.  One ASCII letter
 * keeps the place the font gives it.  All are smoothed as the desktop asks.
 * Return: the x the layout was drawn at.
 */
static int wpe_glyph_show_text(cairo_t *cr, PangoLayout *layout, int x, int y,
                               int cells_px, int cell_h, const char *utf8,
                               int u8len)
{
 cairo_matrix_t place;
 int shift = 0;

 u8len = wpe_glyph_set_text(layout, utf8, u8len);
 cairo_matrix_init_identity(&place);
 if (u8len > 1)
  shift = wpe_glyph_place(&place, layout, utf8, u8len, cells_px);
 if (wpe_glyph_keeps_clear(layout, &place, cells_px, cell_h))
  wpe_glyph_show_placed(cr, layout, &place, x, y);
 else
  wpe_glyph_show_cut(cr, layout, &place, x, y, cells_px, cell_h, utf8, u8len);
 return x + shift;
}

#endif /* WE_RENDER_GLYPHS_H */
