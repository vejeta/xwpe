/* test_glyph_ink.c -- unit test for how a graphical cell draws a letter with
 * its marks (we_render_glyphs.h, shared by the X11 and Wayland renderers).
 * Needs no display: it draws on a cairo image surface.
 *
 * What the user gets behind each row:
 *  - a letter with more than one accent leaves no ink in the cell beside it,
 *    so repainting one cell on its own (the key that took the last accent
 *    away) leaves no stale pixels next to it (clip);
 *  - an accent with no letter is drawn inside its own cell, and not in the
 *    next one, where the font puts a mark that follows a blank (alone);
 *  - a letter with no accent is drawn as it always was (plain), and no ASCII
 *    character leaves ink beside its cell (letters);
 *  - a character the font draws wider than its cell leaves no ink beside it
 *    (wide ink), in a cell of any width (every width) and from any font of
 *    the machine (every family), and the colours behind it stay (ground);
 *  - it is drawn also when no surface can be made to cut it on (no surface).
 *
 * A row whose premise the font does not meet (no ink beside the cell when
 * the text is drawn unclipped) says so and passes: it could not tell a clip
 * from none.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE                        /* RTLD_NEXT */
#endif
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include "linebuf.h"
#include <locale.h>
#include <string.h>

#include "../we_render_glyphs.h"

#define UTF8_LOCALE "C.UTF-8"
#define FONT_DESCRIPTION "DejaVu Sans Mono 12"
#define CELLS_ACROSS 5
#define LEFT_CELLS 2
#define PAD_ROWS 8
#define WHITE_PIXEL 0x00FFFFFFu
#define WHAT_MAX 128

static int fails;

static PangoLayout *layout;
static int cell_w, cell_h;

static void chk(const char *what, int ok)
{
  if (!ok)
  {
    printf("FAIL: %s\n", what);
    fails++;
  }
}

/* One pixel of an RGB24 surface. */
static unsigned pixel_at(cairo_surface_t *s, int x, int y)
{
  unsigned char *data = cairo_image_surface_get_data(s);
  int stride = cairo_image_surface_get_stride(s);

  return *(unsigned *)(data + (size_t)y * stride + (size_t)x * 4) & 0x00FFFFFFu;
}

/* Is there ink in the columns [from, to) of the surface? */
static int ink_between(cairo_surface_t *s, int from, int to)
{
  int x, y;

  for (x = from; x < to; x++)
    for (y = 0; y < cell_h + PAD_ROWS; y++)
      if (pixel_at(s, x, y) != WHITE_PIXEL)
        return 1;
  return 0;
}

/* Draw @utf8 into the cell LEFT_CELLS in, and give back the surface. */
static cairo_surface_t *draw(const char *utf8, int clipped)
{
  int width = cell_w * CELLS_ACROSS, height = cell_h + PAD_ROWS;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width,
                                                  height);
  cairo_t *cr = cairo_create(s);
  int x = cell_w * LEFT_CELLS;

  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  cairo_set_source_rgb(cr, 0, 0, 0);
  if (clipped)
    wpe_glyph_show_text(cr, layout, x, PAD_ROWS / 2, cell_w, cell_h, utf8,
                        (int)strlen(utf8));
  else
  {
    pango_layout_set_text(layout, utf8, (int)strlen(utf8));
    cairo_move_to(cr, x, PAD_ROWS / 2);
    pango_cairo_show_layout(cr, layout);
  }
  cairo_destroy(cr);
  cairo_surface_flush(s);
  return s;
}

/* Ink left of the cell or right of it, for @utf8 drawn the given way. */
static int ink_outside(const char *utf8, int clipped)
{
  cairo_surface_t *s = draw(utf8, clipped);
  int outside = ink_between(s, 0, cell_w * LEFT_CELLS) ||
                ink_between(s, cell_w * (LEFT_CELLS + 1), cell_w * CELLS_ACROSS);

  cairo_surface_destroy(s);
  return outside;
}

static int ink_inside(const char *utf8, int clipped)
{
  cairo_surface_t *s = draw(utf8, clipped);
  int inside = ink_between(s, cell_w * LEFT_CELLS, cell_w * (LEFT_CELLS + 1));

  cairo_surface_destroy(s);
  return inside;
}

/* --- rows ---------------------------------------------------------------- */

static void row_clip(void)
{
  const char *letter = "a\xCC\x81\xCC\xA3";    /* a, acute, dot below */

  if (!ink_outside(letter, 0))
  {
    printf("SKIP clip: this font keeps two accents inside the cell\n");
    return;
  }
  chk("a letter with two accents leaves no ink beside its cell",
      !ink_outside(letter, 1));
  chk("  and has ink in its own cell", ink_inside(letter, 1));
}

static void row_alone(void)
{
  const char *mark = " \xCC\x81";             /* a blank and the acute */

  if (!ink_outside(mark, 0))
  {
    printf("SKIP alone: this font draws a mark after a blank in its cell\n");
    return;
  }
  chk("an accent alone has ink in its own cell", ink_inside(mark, 1));
  chk("  and none beside it", !ink_outside(mark, 1));
}

static void row_plain(void)
{
  chk("a plain letter has ink in its cell", ink_inside("a", 1));
  chk("  and is drawn as it was without the clip",
      ink_inside("a", 1) == ink_inside("a", 0));
}

static void row_wide_ink(void)
{
  const char *circled = "\xE2\x92\xB6";       /* a circled A: one column */

  if (!ink_outside(circled, 0))
  {
    printf("SKIP wide ink: this font keeps a circled letter in its cell\n");
    return;
  }
  chk("a circled letter has ink in its own cell", ink_inside(circled, 1));
  chk("  and none beside it", !ink_outside(circled, 1));
}

/* Is the cell of @utf8 the same, pixel by pixel, drawn with the clip and without? */
static int cell_unchanged(const char *utf8)
{
  cairo_surface_t *a = draw(utf8, 0), *b = draw(utf8, 1);
  int x, y, same = 1;

  for (x = cell_w * LEFT_CELLS; x < cell_w * (LEFT_CELLS + 1); x++)
    for (y = PAD_ROWS / 2; y < PAD_ROWS / 2 + cell_h; y++)
      if (pixel_at(a, x, y) != pixel_at(b, x, y))
        same = 0;
  cairo_surface_destroy(a);
  cairo_surface_destroy(b);
  return same;
}

/* What the fixed-width font makes for one cell keeps its size and its place,
 * also where its ink reaches the edge or a little past it: the lines and
 * blocks a table is drawn with would else leave gaps between the rows. */
static void row_own_width(void)
{
  static const char *const made[] = {
    "\xE2\x94\x80", "\xE2\x94\x82", "\xE2\x94\xBC", "\xE2\x95\xAC",    /* lines and crossings */
    "\xE2\x96\x88", "\xE2\x96\x93", "\xE2\x96\x91",                    /* blocks and shades */
    "\xC3\xA9", "\xC3\xB1", "\xC3\x86", "\xC5\x93",                    /* accented e and n, AE, oe */
    "\xD0\x96", "\xD0\xA9", "\xD1\x8E", "\xCE\xA9",                    /* wide Cyrillic, Omega */
    "\xE2\x82\xAC", "\xE2\x80\xA6", "\xE2\x86\x92"                     /* euro, dots, arrow */
  };
  char what[WHAT_MAX];
  size_t i;

  for (i = 0; i < sizeof made / sizeof made[0]; i++)
  {
    PangoRectangle ink, logical;

    pango_layout_set_text(layout, made[i], -1);
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    snprintf(what, sizeof what, "%s is drawn as the font makes it (cell %d, ink %d+%d, wide %d)",
             made[i], cell_w, ink.x, ink.width, logical.width);
    chk(what, cell_unchanged(made[i]));
  }
}

/* Pango, cairo and fontconfig keep their font caches until the process ends,
 * and a thread of Pango's may still be reading them then, so they cannot be
 * given back: cairo ends the process when one of its fonts is still held.
 * A sanitizer build asks this for whether to look for leaks.  All this test
 * could report are those caches; it still looks for every wrong access. */
int __lsan_is_turned_off(void);
int __lsan_is_turned_off(void)
{
  return 1;
}

/* The rows ask where ink lies, pixel by pixel, so the smoothing must not be
 * the machine's choice.  With coloured (subpixel) smoothing cairo drops the
 * pale fringe beside a stroke when it draws under a clip, and may leave one
 * beside the clip: the stroke itself is the same, but no two such pictures
 * are equal. */
static void smoothing(PangoLayout *of, cairo_antialias_t antialias)
{
  cairo_font_options_t *options = cairo_font_options_create();

  cairo_font_options_set_antialias(options, antialias);
  cairo_font_options_set_subpixel_order(options, CAIRO_SUBPIXEL_ORDER_RGB);
  pango_cairo_context_set_font_options(pango_layout_get_context(of), options);
  pango_layout_context_changed(of);
  cairo_font_options_destroy(options);
}

/* No printable ASCII letter leaves ink beside its cell, and each has some in
 * it, also under subpixel smoothing, which paints past the size it reports. */
static void row_letters(const char *how, cairo_antialias_t antialias)
{
  char what[WHAT_MAX], letter[] = "!";

  smoothing(layout, antialias);
  for (; letter[0] <= '~'; letter[0]++)
  {
    snprintf(what, sizeof what, "%s has ink in its cell, %s", letter, how);
    chk(what, ink_inside(letter, 1));
    snprintf(what, sizeof what, "%s has none beside it, %s", letter, how);
    chk(what, !ink_outside(letter, 1));
  }
  smoothing(layout, CAIRO_ANTIALIAS_GRAY);
}

#define FAMILY_CELL_W 8                    /* the cell of the usual 10 point font */
#define FAMILY_CELL_H 17
#define FAMILY_POINTS 10
#define FAMILY_TEXTS (sizeof family_texts / sizeof family_texts[0])

/* What a fixed-width font lacks or draws to the edge of its cell. */
static const char *const family_texts[] = {
  "\xE2\x92\xB6", "\xE2\x91\xA0", "\xE2\x9A\xA0\xEF\xB8\x8F", "\xEF\xB7\xBA",  /* circled A and 1, warning, ligature */
  "\xC3\xA9", "e\xCC\x81", "a\xCC\x81\xCC\xA3", "\xD0\x96", "\xE2\x96\x88"     /* accented, wide Cyrillic, full block */
};

/* Is there ink above or below the cell? */
static int ink_above_or_below(cairo_surface_t *s)
{
  int x, y;

  for (x = 0; x < cell_w * CELLS_ACROSS; x++)
    for (y = 0; y < cell_h + PAD_ROWS; y++)
      if ((y < PAD_ROWS / 2 || y >= PAD_ROWS / 2 + cell_h)
          && pixel_at(s, x, y) != WHITE_PIXEL)
        return 1;
  return 0;
}

/* The pictures of @utf8 that have ink outside the cell, drawn as the editor
 * draws it in the font the layout has now: 0 or 1. */
static int spills(const char *utf8)
{
  cairo_surface_t *s = draw(utf8, 1);
  int out = ink_between(s, 0, cell_w * LEFT_CELLS)
            || ink_between(s, cell_w * (LEFT_CELLS + 1), cell_w * CELLS_ACROSS)
            || ink_above_or_below(s);

  cairo_surface_destroy(s);
  return out;
}

/* Whatever font of the machine a character is taken from, it leaves no ink
 * beside its cell.  The size a font reports is rounded, so ink that seems to
 * end at the edge may go a pixel past it: which font does so differs from
 * machine to machine, and all that are here are asked. */
static void row_every_family(const char *how, cairo_antialias_t antialias)
{
  PangoFontDescription *own =
    pango_font_description_copy(pango_layout_get_font_description(layout));
  PangoFontDescription *desc = pango_font_description_new();
  PangoFontFamily **families;
  int own_w = cell_w, own_h = cell_h, count, i;
  char what[WHAT_MAX];
  size_t t;

  cell_w = FAMILY_CELL_W;
  cell_h = FAMILY_CELL_H;
  smoothing(layout, antialias);
  pango_font_description_set_size(desc, FAMILY_POINTS * PANGO_SCALE);
  pango_font_map_list_families(pango_cairo_font_map_get_default(), &families, &count);
  chk("this machine has a font", count > 0);
  for (i = 0; i < count; i++)
  {
    pango_font_description_set_family(desc, pango_font_family_get_name(families[i]));
    pango_layout_set_font_description(layout, desc);
    for (t = 0; t < FAMILY_TEXTS; t++)
    {
      snprintf(what, sizeof what, "%s of %s has none beside it, %s",
               family_texts[t], pango_font_family_get_name(families[i]), how);
      chk(what, !spills(family_texts[t]));
    }
  }
  g_free(families);
  cell_w = own_w;
  cell_h = own_h;
  pango_layout_set_font_description(layout, own);
  pango_font_description_free(own);
  pango_font_description_free(desc);
  smoothing(layout, CAIRO_ANTIALIAS_GRAY);
}

#define HIDPI_SCALE 2
#define GROUND_STRIPE 3

/* A striped ground with a circled letter over it in a colour that covers
 * nothing (@seen 0) or in black, on a surface of @scale pixels a unit. */
static cairo_surface_t *on_stripes(int scale, double seen, int drawn)
{
  int width = cell_w * CELLS_ACROSS, height = cell_h + PAD_ROWS, x;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                                  width * scale, height * scale);
  cairo_t *cr;

  cairo_surface_set_device_scale(s, scale, scale);
  cr = cairo_create(s);
  for (x = 0; x < width; x++)
  {
    cairo_set_source_rgb(cr, x % GROUND_STRIPE / 2.0, 0.5, 1);
    cairo_rectangle(cr, x, 0, 1, height);
    cairo_fill(cr);
  }
  cairo_set_source_rgba(cr, 0, 0, 0, seen);
  if (drawn)
    wpe_glyph_show_text(cr, layout, cell_w * LEFT_CELLS, PAD_ROWS / 2, cell_w,
                        cell_h, "\xE2\x91\xA0", 3);
  cairo_destroy(cr);
  cairo_surface_flush(s);
  return s;
}

static int same_picture(cairo_surface_t *a, cairo_surface_t *b)
{
  return memcmp(cairo_image_surface_get_data(a), cairo_image_surface_get_data(b),
                (size_t)cairo_image_surface_get_stride(a)
                  * cairo_image_surface_get_height(a)) == 0;
}

/* The colours behind a character stay as they were, on an ordinary screen and
 * on one with two pixels a unit; only its ink changes the cell. */
static void row_ground(int scale)
{
  cairo_surface_t *ground = on_stripes(scale, 0, 0);
  cairo_surface_t *unseen = on_stripes(scale, 0, 1);
  cairo_surface_t *seen = on_stripes(scale, 1, 1);

  chk(scale == 1 ? "the ground behind a character stays"
                 : "the ground behind a character stays, two pixels a unit",
      same_picture(ground, unseen));
  chk("  and the character is drawn on it", !same_picture(ground, seen));
  cairo_surface_destroy(ground);
  cairo_surface_destroy(unseen);
  cairo_surface_destroy(seen);
}

typedef void *(*PixmanCreateBits)(int, int, int, uint32_t *, int);

static int no_cell_surface;                /* 1: no picture of the size of the cell can be made */
static int cell_surfaces_refused;

void *pixman_image_create_bits(int format, int width, int height,
                               uint32_t *bits, int stride);

/* Cairo asks its pixel library for each picture here, and this row refuses
 * those of the size of the cell, as a machine out of memory would. */
void *pixman_image_create_bits(int format, int width, int height,
                               uint32_t *bits, int stride)
{
  static PixmanCreateBits real;

  if (!real)
    real = (PixmanCreateBits)dlsym(RTLD_NEXT, "pixman_image_create_bits");
  if (no_cell_surface && !bits && width == cell_w && height == cell_h)
  {
    cell_surfaces_refused++;
    return NULL;
  }
  return real(format, width, height, bits, stride);
}

/* When no surface can be made for a character it is drawn all the same, and
 * so is what comes after it: a failed Cairo context draws nothing any more. */
static void row_no_surface(void)
{
  int width = cell_w * CELLS_ACROSS, height = cell_h + PAD_ROWS;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
  cairo_t *cr = cairo_create(s);

  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  cairo_set_source_rgb(cr, 0, 0, 0);
  no_cell_surface = 1;
  wpe_glyph_show_text(cr, layout, cell_w * LEFT_CELLS, PAD_ROWS / 2, cell_w,
                      cell_h, "\xE2\x91\xA0", 3);
  no_cell_surface = 0;
  cairo_surface_flush(s);
  if (cell_surfaces_refused == 0)
    printf("no surface: this system gave no way to refuse one, nothing shown\n");
  chk("a character with no surface of its own is drawn",
      ink_between(s, cell_w * LEFT_CELLS, cell_w * (LEFT_CELLS + 1)));
  chk("  and the window can still be drawn on", cairo_status(cr) == CAIRO_STATUS_SUCCESS);
  cairo_destroy(cr);
  cairo_surface_destroy(s);
}

#define NARROWEST_CELL 5
#define WIDEST_CELL 24

/* The same for cells of every width with the one font this test names, so
 * that a machine with few fonts shows it too. */
static void row_every_width(const char *how, cairo_antialias_t antialias)
{
  char what[WHAT_MAX];
  int own_w = cell_w;
  size_t t;

  smoothing(layout, antialias);
  for (cell_w = NARROWEST_CELL; cell_w <= WIDEST_CELL; cell_w++)
    for (t = 0; t < FAMILY_TEXTS; t++)
    {
      snprintf(what, sizeof what, "%s has none beside a cell %d wide, %s",
               family_texts[t], cell_w, how);
      chk(what, !spills(family_texts[t]));
    }
  cell_w = own_w;
  smoothing(layout, CAIRO_ANTIALIAS_GRAY);
}

int main(void)
{
  PangoFontDescription *desc;
  PangoContext *context;
  PangoFontMetrics *metrics;
  PangoFont *font;
  cairo_surface_t *probe = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 8, 8);
  cairo_t *cr = cairo_create(probe);

  setlocale(LC_ALL, UTF8_LOCALE);
  layout = pango_cairo_create_layout(cr);
  smoothing(layout, CAIRO_ANTIALIAS_GRAY);
  desc = pango_font_description_from_string(FONT_DESCRIPTION);
  pango_layout_set_font_description(layout, desc);
  context = pango_layout_get_context(layout);
  font = pango_context_load_font(context, desc);
  metrics = pango_font_get_metrics(font, NULL);
  cell_w = PANGO_PIXELS(pango_font_metrics_get_approximate_char_width(metrics));
  cell_h = PANGO_PIXELS(pango_font_metrics_get_height(metrics));
  if (cell_w < 1 || cell_h < 1)
  {
    printf("FAIL: no font metrics for %s\n", FONT_DESCRIPTION);
    return 1;
  }
  row_clip();
  row_alone();
  row_plain();
  row_letters("smoothed with grey levels", CAIRO_ANTIALIAS_GRAY);
  row_letters("smoothed by colour channel", CAIRO_ANTIALIAS_SUBPIXEL);
  row_wide_ink();
  row_own_width();
  row_ground(1);
  row_ground(HIDPI_SCALE);
  row_no_surface();
  row_every_width("smoothed with grey levels", CAIRO_ANTIALIAS_GRAY);
  row_every_width("smoothed by colour channel", CAIRO_ANTIALIAS_SUBPIXEL);
  row_every_family("smoothed with grey levels", CAIRO_ANTIALIAS_GRAY);
  row_every_family("smoothed by colour channel", CAIRO_ANTIALIAS_SUBPIXEL);
  pango_font_metrics_unref(metrics);
  g_object_unref(font);
  pango_font_description_free(desc);
  g_object_unref(layout);
  cairo_destroy(cr);
  cairo_surface_destroy(probe);
  if (fails)
  {
    printf("test_glyph_ink: %d check(s) failed\n", fails);
    return 1;
  }
  printf("test_glyph_ink: all rows passed\n");
  return 0;
}
