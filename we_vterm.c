/* we_vterm.c - Embedded VT terminal for the xwpe Alt-F5 "User Screen"
 * (X11 and Wayland).
 *
 * See we_vterm.h for the rationale.  In short: the console backend hands the
 * real terminal back to the program (e_t_user_screen, we_term.c); the
 * graphical backends cannot, so they feed the captured program output to
 * libvterm and paint the resulting cell grid into xwpe's own SCREENCELL
 * buffer.
 *
 * Phase A (this file): a STATIC replay.  Alt-F5 takes the bytes already
 * captured in e_d_prog_output (filled during Ctrl-F9 Run / a debug session),
 * interprets them once, paints the final screen the program left behind,
 * waits for a key, and restores the editor.  A live, interactive terminal
 * (feeding keystrokes back to a running child) is a later phase; the parsing
 * and rendering core here is shared by both.
 */

#include "edit.h"
#include "we_vterm.h"

#ifdef HAVE_VTERM

#include <vterm.h>
#include "we_palette.h"

extern char *e_d_prog_output;
extern int e_d_prog_output_len;
extern void e_d_pty_drain(void);

/* xwpe's attribute byte packs both colours into one int: attr = bg*16 + fg,
   each index in 0..15 into the editor's 16-colour palette (the renderer reads
   fg = attr%16, bg = attr/16 -- see we_xterm.c).  These two indices are the
   classic terminal defaults: light grey on black. */
#define VT_FG_DEFAULT  7   /* Light Gray */
#define VT_BG_DEFAULT  0   /* Black */
#define VT_ATTR(bg, fg) ((bg) * 16 + (fg))

/* Entries of the editor's palette. */
#define VT_PALETTE_SIZE WPE_PALETTE_SIZE

/* ------------------------------------------------------------------ colours */

/* The 16 xwpe palette entries are not in ANSI order, so we cannot index them
   directly with an SGR number.  Instead we ask the display for the RGB it
   paints each entry with (e_palette_rgb) and map every VT colour to the
   NEAREST palette entry by Euclidean distance.  That is robust to whatever
   the display resolves its colour names to and matches what the renderer
   will actually show. */
static unsigned char vt_pal[VT_PALETTE_SIZE][3];
static int vt_pal_ready = 0;

/* e_vt_load_palette - Snapshot the display's 16 RGB colours, once, so the
   program's colours on the User Screen match the editor's own on whichever
   display (X11 or Wayland) the user runs. */
static void e_vt_load_palette(void)
{
 int i;

 if (vt_pal_ready)
  return;
 for (i = 0; i < VT_PALETTE_SIZE; i++)
  e_palette_rgb(i, vt_pal[i]);
 vt_pal_ready = 1;
}

/* e_vt_nearest - Index of the palette entry closest to (r,g,b), by the same
   rule the X11 renderer uses for colours it has no cell for on a palette
   display. */
static int e_vt_nearest(int r, int g, int b)
{
 return wpe_palette_nearest(vt_pal, r, g, b);
}

/* e_vt_fg - Foreground palette index for a cell colour.  A default
   foreground maps to light grey rather than the nearest match so unstyled
   output reads like a normal terminal. */
static int e_vt_fg(VTermScreen *vs, VTermColor col)
{
 if (VTERM_COLOR_IS_DEFAULT_FG(&col))
  return VT_FG_DEFAULT;
 vterm_screen_convert_color_to_rgb(vs, &col);
 return e_vt_nearest(col.rgb.red, col.rgb.green, col.rgb.blue);
}

/* e_vt_bg - Background palette index for a cell colour.  A default
   background maps to black. */
static int e_vt_bg(VTermScreen *vs, VTermColor col)
{
 if (VTERM_COLOR_IS_DEFAULT_BG(&col))
  return VT_BG_DEFAULT;
 vterm_screen_convert_color_to_rgb(vs, &col);
 return e_vt_nearest(col.rgb.red, col.rgb.green, col.rgb.blue);
}

/* e_vt_cell_attr - Pack a cell's colours into an xwpe attribute byte,
   honouring SGR reverse (swap fg/bg) and bold (brighten the foreground: the
   palette's bright variants live at index+8). */
static int e_vt_cell_attr(VTermScreen *vs, VTermScreenCell *cell)
{
 int fg = e_vt_fg(vs, cell->fg);
 int bg = e_vt_bg(vs, cell->bg);

 if (cell->attrs.bold && fg < 8)
  fg += 8;
 if (cell->attrs.reverse)
 {
  int t = fg; fg = bg; bg = t;
 }
 return VT_ATTR(bg, fg);
}

/* -------------------------------------------------------------- rendering */

/* ---------------------------------------------------------------- sequences

   The interpreter gives each emoji of a sequence cells of its own, holds only
   a few code points a cell and does not tell which cells were printed in one
   go.  So a sequence is read from what the program sent, where a cursor move
   ends it.  It is handed on as a blank of two cells with two marks that name
   the sequence, and more blanks for the rest of its cells: the program's
   cursor stands where the interpreter would have put it, and text printed over
   those cells leaves nothing of the other emoji behind. */

/* The marks that name a sequence: variation selectors, of no cell, that no
   emoji is written with.  Two are two digits. */
#define E_VT_NAME_FIRST 0xE0100
#define E_VT_NAME_DIGITS 240
/* The sequences kept for one screen, more than there are in Unicode; a
   program that prints others besides gets those as their single emoji. */
#define E_VT_SEQUENCES_MAX 4096
/* A blank of two cells, which goes to the next row where an emoji does.  A
   flag's first letter may have one cell, so no emoji itself carries the name. */
#define E_VT_WIDE_BLANK 0x3000
/* The width of the interpreter that is asked for the cells of a sequence. */
#define E_VT_PROBE_COLS 512

static struct {
 EUtf8Cluster *seq;       /* E_VT_SEQUENCES_MAX of them, NULL without memory */
 int n;
 VTerm *probe;
} vt_emoji;

/* e_vt_write_scalar - Send one code point to the interpreter @vt. */
static void e_vt_write_scalar(VTerm *vt, int cp)
{
 unsigned char out[E_UTF8_MAX_BYTES];
 int n = e_utf8_encode(cp, out);

 vterm_input_write(vt, (const char *)out, (size_t)n);
}

/* e_vt_cells_of - The cells the interpreter gives the @n bytes at @s. */
static int e_vt_cells_of(const unsigned char *s, int n)
{
 VTermPos at;

 vterm_input_write(vt_emoji.probe, "\r", 1);
 vterm_input_write(vt_emoji.probe, (const char *)s, (size_t)n);
 vterm_state_get_cursorpos(vterm_obtain_state(vt_emoji.probe), &at);
 return at.col;
}

/* e_vt_sequence_number - The number @c is kept under, -1 when there is no
   room for one more. */
static int e_vt_sequence_number(const EUtf8Cluster *c)
{
 int i;

 if (vt_emoji.seq == NULL)
  return -1;
 for (i = 0; i < vt_emoji.n; i++)
  if (vt_emoji.seq[i].base == c->base && vt_emoji.seq[i].nmarks == c->nmarks &&
      memcmp(vt_emoji.seq[i].marks, c->marks, (size_t)c->nmarks * sizeof c->marks[0]) == 0)
   return i;
 if (vt_emoji.n == E_VT_SEQUENCES_MAX)
  return -1;
 vt_emoji.seq[vt_emoji.n] = *c;
 return vt_emoji.n++;
}

/* e_vt_named_sequence - The sequence the code points of @cell name, NULL when
   it is a character like any other. */
static const EUtf8Cluster *e_vt_named_sequence(const VTermScreenCell *cell)
{
 int low = (int)cell->chars[1] - E_VT_NAME_FIRST, high = (int)cell->chars[2] - E_VT_NAME_FIRST;
 int number = high * E_VT_NAME_DIGITS + low;

 if (cell->chars[0] != E_VT_WIDE_BLANK || low < 0 || low >= E_VT_NAME_DIGITS || high < 0 ||
     number >= vt_emoji.n)
  return NULL;
 return &vt_emoji.seq[number];
}

/* e_vt_write_sequence - Send the sequence @c, whose bytes are at @s, to @vt as
   one picture of two cells and blanks.  Return: 0 when it is not sent, as it
   cannot be kept or is given one cell, which holds all of it. */
static int e_vt_write_sequence(VTerm *vt, const unsigned char *s, const EUtf8Cluster *c)
{
 int number, cells = e_vt_cells_of(s, c->bytes);

 if (cells < E_CLUSTER_WIDE_COLS || (number = e_vt_sequence_number(c)) < 0)
  return 0;
 e_vt_write_scalar(vt, E_VT_WIDE_BLANK);
 e_vt_write_scalar(vt, E_VT_NAME_FIRST + number % E_VT_NAME_DIGITS);
 e_vt_write_scalar(vt, E_VT_NAME_FIRST + number / E_VT_NAME_DIGITS);
 for (cells -= E_CLUSTER_WIDE_COLS; cells >= E_CLUSTER_WIDE_COLS; cells -= E_CLUSTER_WIDE_COLS)
  e_vt_write_scalar(vt, E_VT_WIDE_BLANK);
 if (cells > 0)
  e_vt_write_scalar(vt, WPE_SHOWN_BLANK);
 return 1;
}

/* e_vt_sequence_at - Does an emoji with something behind it that belongs to it
   start at @s, of which @avail bytes may be read?  @c receives it. */
static int e_vt_sequence_at(const unsigned char *s, int avail, EUtf8Cluster *c)
{
 int cp;

 (void)e_utf8_scalar_at(s, avail, &cp);
 if (!e_utf8_is_regional(cp) && !e_utf8_is_pictographic(cp))
  return 0;
 (void)e_utf8_cluster_at(s, avail, c);
 return c->nmarks > 0;
}

/* e_vt_write_output - Send what the program printed, the @len bytes at @s, to
   the interpreter @vt, every emoji sequence as one picture. */
static void e_vt_write_output(VTerm *vt, const unsigned char *s, int len)
{
 EUtf8Cluster c;
 int at = 0, sent = 0;

 while (at < len)
 {
  if (s[at] < E_UTF8_MIN_2_BYTES || !e_vt_sequence_at(s + at, len - at, &c))
  {
   at += e_utf8_seq_len(s + at, len - at);
   continue;
  }
  vterm_input_write(vt, (const char *)s + sent, (size_t)(at - sent));
  sent = at;
  at += c.bytes;
  if (e_vt_write_sequence(vt, s + sent, &c))
   sent = at;
 }
 vterm_input_write(vt, (const char *)s + sent, (size_t)(len - sent));
}

/* e_vt_sequences_begin - Make room for the sequences of one screen. */
static void e_vt_sequences_begin(void)
{
 vt_emoji.n = 0;
 vt_emoji.seq = malloc(E_VT_SEQUENCES_MAX * sizeof *vt_emoji.seq);
 vt_emoji.probe = vterm_new(1, E_VT_PROBE_COLS);
 vterm_set_utf8(vt_emoji.probe, 1);
 vterm_state_reset(vterm_obtain_state(vt_emoji.probe), 1);
}

/* e_vt_sequences_end - Give the room back once the screen is painted. */
static void e_vt_sequences_end(void)
{
 vterm_free(vt_emoji.probe);
 free(vt_emoji.seq);
 memset(&vt_emoji, 0, sizeof vt_emoji);
}

/* e_vt_glyph_at - The character @cell holds, @glyph, and its cells. */
static int e_vt_glyph_at(const VTermScreenCell *cell, EUtf8Cluster *glyph)
{
 const EUtf8Cluster *whole = e_vt_named_sequence(cell);
 int cps[VTERM_MAX_CHARS_PER_CELL], n;

 for (n = 0; n < VTERM_MAX_CHARS_PER_CELL && cell->chars[n]; n++)
  cps[n] = (int)cell->chars[n];
 if (whole != NULL)
  *glyph = *whole;
 else
  (void)e_utf8_cluster_of_scalars(cps, n, glyph);
 glyph->cols = cell->width > 1 ? 2 : 1;
 return glyph->cols;
}

/* e_vt_paint_cell - Render one VT cell at (x,y) into schirm and return
   how many extra columns it consumed (1 for a wide/CJK glyph, else 0).

   A cell holds the code points the program sent for it, its letter first and
   then the marks that belong to it, so the cluster owner decides which of
   them are one character and how wide it is: a program that prints a letter
   and its accent shows the accent on the letter, as the editor's own text
   does, and never the letter alone. */
static int e_vt_paint_cell(VTermScreen *vs, int x, int y)
{
 VTermScreenCell cell;
 VTermPos pos;
 EUtf8Cluster glyph;
 int attr, i, room, cells;

 pos.row = y;
 pos.col = x;
 if (!vterm_screen_get_cell(vs, pos, &cell))
 {
  e_pr_char(x, y, ' ', VT_ATTR(VT_BG_DEFAULT, VT_FG_DEFAULT));
  return 0;
 }

 attr = e_vt_cell_attr(vs, &cell);
 cells = e_vt_glyph_at(&cell, &glyph);
 room = x + 1 < MAXSCOL;
 i = 1 + e_put_cluster_cell(x, y, &glyph, attr, room);
 for (; i < cells && x + i < MAXSCOL; i++)
  e_pr_char(x + i, y, ' ', attr);
 return i - 1;
}

/* e_vt_paint_grid - Paint the whole interpreted screen into schirm. */
static void e_vt_paint_grid(VTermScreen *vs)
{
 int x, y;

 for (y = 0; y < MAXSLNS; y++)
  for (x = 0; x < MAXSCOL; x++)
   x += e_vt_paint_cell(vs, x, y);
}

/* e_vt_paint_prompt - Overlay a discreet reverse-video hint on the
   bottom row so the user knows how to return to the editor. */
static void e_vt_paint_prompt(void)
{
 static const char *msg = " xwpe: press any key to return to the editor ";
 int attr = VT_ATTR(VT_FG_DEFAULT, VT_BG_DEFAULT); /* black on light grey */
 int y = MAXSLNS - 1;
 int x;

 for (x = 0; x < MAXSCOL; x++)
 {
  int c = (x < (int)strlen(msg)) ? msg[x] : ' ';
  e_pr_char(x, y, c, attr);
 }
}

/* -------------------------------------------------------------- lifecycle */

/* e_vt_render_output - Build a VTerm sized to the xwpe screen, feed it
   the captured bytes, and paint the result.  Separated from the modal wait so
   the parsing/rendering core can be reused by a future live terminal. */
static void e_vt_render_output(void)
{
 VTerm *vt;
 VTermScreen *vs;

 vt = vterm_new(MAXSLNS, MAXSCOL);
 vterm_set_utf8(vt, 1);
 vs = vterm_obtain_screen(vt);
 vterm_screen_reset(vs, 1);

 e_vt_sequences_begin();
 e_vt_write_output(vt, (const unsigned char *)e_d_prog_output, e_d_prog_output_len);

 e_vt_load_palette();
 e_vt_paint_grid(vs);
 e_vt_paint_prompt();

 e_vt_sequences_end();
 vterm_free(vt);
}

/**
 * e_vt_wait_for_key - Hold the User Screen until the user presses a key.
 *
 * A window resize while the program's output is on show also ends it: the
 * editor is laid out again at the new size and the first key the user types
 * afterwards reaches the editor, it is not spent on closing this screen.
 */
static void e_vt_wait_for_key(void)
{
 wpe_paint_modal_getch();
}

/* e_vterm_user_screen - Alt-F5 entry point.  See header. */
int e_vterm_user_screen(FENSTER *f)
{
 int saved_chrome;

 e_d_pty_drain();

 if (!e_d_prog_output || e_d_prog_output_len <= 0)
 {
  char hint[160];

  snprintf(hint, sizeof hint,
           "No program output yet -- run with %s or start a debug session",
           wpe_binding_run_key(f->ed->edopt));
  e_error(hint, 0, f->fb);
  return 0;
 }

 /* The User Screen owns the whole window, so suppress the per-window fluid
    scrollbar overlay (wpe_render_chrome, called by every refresh): otherwise
    the editor's and Messages' scrollbars bleed on top of the program's
    painted screen.  Restored before the editor repaint so its scrollbars
    come back.  Same gate the scrollbar-drag path uses (we_mouse.c). */
 saved_chrome = wpe_paint_chrome_suppressed();
 wpe_paint_chrome_suppress(1);

 e_vt_render_output();
 e_refresh();

 e_vt_wait_for_key();   /* any key returns to the editor */

 wpe_paint_chrome_suppress(saved_chrome);
 e_repaint_desk(f->ed->f[f->ed->mxedt]);
 return 0;
}

#endif /* HAVE_VTERM */
