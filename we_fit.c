/* we_fit.c -- the one owner of a text that is wider than the cells it is
   drawn in.  See we_fit.h for what a caller gets.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later. */

#include <stdlib.h>
#include <string.h>

#include "we_fit.h"
#include "we_fmt.h"

/* The mark that stands for what was left out, and the cells it takes. */
#define FIT_MARK            WPE_FMT_CUT_MARK
#define FIT_MARK_CELLS      3
/* ".../": the mark and the slash that joins it to a tail. */
#define FIT_MARK_SLASH      4
/* "/.../": the glue between a head and a tail, or a folder and a name. */
#define FIT_GLUE            5
/* A leaf wider than its room is cut in its middle from this room up. */
#define FIT_MIDDLE_MIN      8
#define FIT_MIDDLE_PARTS    3
/* At this room or less a cut text carries no mark. */
#define FIT_NO_MARK_MAX     3
/* A part of a line that gives way gets at least this room or only the mark. */
#define FIT_GIVER_FLOOR     4

/* The parts of a sentence around a path: the words before, the path, the
   words after. */
#define FIT_AROUND_PARTS    3

#define FIT_BLANK           0x20
#define FIT_DEL             0x7f
#define FIT_ASCII_END       0x80
#define FIT_CTRL_FLIP       0x40
#define FIT_C1_FIRST        0x80
#define FIT_C1_LAST         0x9f
#define FIT_UNIT_MAX        10
#define FIT_HEX_SHIFT       4
#define FIT_HEX_MASK        0xf
#define FIT_HEX_DIGITS      "0123456789abcdef"
#define FIT_ESC_CELLS       4
#define FIT_UNICODE_CELLS   6
#define FIT_UNICODE_DIGITS  4
#define FIT_HOME_MAX        4096
#define FIT_MAX_AVAIL       0x7fffff

/* One character of the shown form: what to write, how many cells it takes
   and how many bytes of the input it used. */
typedef struct {
 int  bytes;
 int  cells;
 int  len;
 char text[FIT_UNIT_MAX];
} FitUnit;

/* Where a fitted text is written, bounded by its storage. */
typedef struct {
 char  *buf;
 size_t n;
 size_t len;
 int    cells;
 int    clipped;
} FitOut;

/* A piece of a line with its length, so a sentence can be cut in place. */
typedef struct {
 const char *text;
 size_t      len;
 WpeFitHow   how;
 int         keep_tail;
} FitSeg;

static char   fit_home[FIT_HOME_MAX];
static size_t fit_home_len;

/**
 * fit_is_format_char - Is a code point one that reorders or hides text?
 * The bidirectional embeddings, overrides and isolates make a name read in
 * another order than it is; the zero-width characters and the byte order
 * mark hide where a word ends.  Combining marks are not in the set.
 */
static int fit_is_format_char(unsigned long cp)
{
 if (cp >= 0x200b && cp <= 0x200f) return 1;   /* zero width, LRM, RLM   */
 if (cp >= 0x2028 && cp <= 0x202e) return 1;   /* separators, embeddings */
 if (cp >= 0x2060 && cp <= 0x2069) return 1;   /* joiner, isolates       */
 if (cp == 0x061c || cp == 0xfeff) return 1;   /* Arabic mark, BOM       */
 return 0;
}

/** fit_put_hex - Write the two lower-case hex digits of @c after "\x". */
static int fit_put_hex(char *dst, unsigned char c)
{
 dst[0] = '\\';
 dst[1] = 'x';
 dst[2] = FIT_HEX_DIGITS[(c >> FIT_HEX_SHIFT) & FIT_HEX_MASK];
 dst[3] = FIT_HEX_DIGITS[c & FIT_HEX_MASK];
 return FIT_ESC_CELLS;
}

/** fit_unit_control - A control byte is ^X, DEL is ^?, a tab is ^I. */
static FitUnit fit_unit_control(unsigned char c)
{
 FitUnit u;

 u.bytes = 1;
 u.cells = 2;
 u.len = 2;
 u.text[0] = '^';
 u.text[1] = c == FIT_DEL ? '?' : (char)(c + FIT_CTRL_FLIP);
 return u;
}

/** fit_unit_hex - @count bytes from @s, each written \xnn. */
static FitUnit fit_unit_hex(const unsigned char *s, int count)
{
 FitUnit u;
 int i;

 u.bytes = count;
 u.len = 0;
 for (i = 0; i < count; i++)
  u.len += fit_put_hex(u.text + u.len, s[i]);
 u.cells = u.len;
 return u;
}

/** fit_unit_format - A character that reorders or hides text, written \uNNNN. */
static FitUnit fit_unit_format(unsigned long cp, int bytes)
{
 FitUnit u;
 int i;

 u.bytes = bytes;
 u.cells = FIT_UNICODE_CELLS;
 u.len = FIT_UNICODE_CELLS;
 u.text[0] = '\\';
 u.text[1] = 'u';
 for (i = 0; i < FIT_UNICODE_DIGITS; i++)
  u.text[FIT_UNICODE_CELLS - 1 - i] =
   FIT_HEX_DIGITS[(cp >> (i * FIT_HEX_SHIFT)) & FIT_HEX_MASK];
 return u;
}

/** fit_unit_glyph - A character that is drawn as it is. */
static FitUnit fit_unit_glyph(const unsigned char *s, int bytes, int cells)
{
 FitUnit u;

 u.bytes = bytes;
 u.cells = cells;
 u.len = bytes;
 memcpy(u.text, s, (size_t)bytes);
 return u;
}

/**
 * fit_unit - The unit that starts at @s: one character, or the one escape
 * that stands for a byte or a character no terminal should be sent.
 * @avail: the bytes that may be read.
 *
 * Nothing is copied that was not classified here, so a file name never
 * reaches the screen as a control.  The same units are the measure of
 * wpe_fit_cells, so what is counted is what is written.
 */
static FitUnit fit_unit(const unsigned char *s, int avail)
{
 int cp, cols, n;

 if (s[0] < FIT_BLANK || s[0] == FIT_DEL)
  return fit_unit_control(s[0]);
 if (s[0] < FIT_ASCII_END)
  return fit_unit_glyph(s, 1, 1);
 n = e_utf8_glyph_at(s, avail, &cp, &cols);
 if (n < 2 || cp == 0)
  return fit_unit_hex(s, 1);
 if (cp >= FIT_C1_FIRST && cp <= FIT_C1_LAST)
  return fit_unit_hex(s, n);
 if (fit_is_format_char((unsigned long)cp))
  return fit_unit_format((unsigned long)cp, n);
 return fit_unit_glyph(s, n, cols);
}

/** fit_avail - The bytes of a span as the int the glyph reader takes. */
static int fit_avail(size_t from, size_t to)
{
 size_t room = to - from;

 if (room > FIT_MAX_AVAIL)
  return FIT_MAX_AVAIL;
 return (int)room;
}

/** fit_span_cells - The cells of the bytes [@from, @to) of @t, shown. */
static int fit_span_cells(const char *t, size_t from, size_t to)
{
 int cells = 0;
 size_t i = from;

 while (i < to) {
  FitUnit u = fit_unit((const unsigned char *)t + i, fit_avail(i, to));

  cells += u.cells;
  i += (size_t)u.bytes;
 }
 return cells;
}

/**
 * fit_prefix_end - Where the longest start of [@from, @to) that takes at most
 * @room cells ends.  A unit that would straddle the edge is left out.
 */
static size_t fit_prefix_end(const char *t, size_t from, size_t to, int room)
{
 int cells = 0;
 size_t i = from;

 while (i < to) {
  FitUnit u = fit_unit((const unsigned char *)t + i, fit_avail(i, to));

  if (cells + u.cells > room)
   break;
  cells += u.cells;
  i += (size_t)u.bytes;
 }
 return i;
}

/**
 * fit_suffix_start - Where the longest end of [@from, @to) that takes at most
 * @room cells starts.
 */
static size_t fit_suffix_start(const char *t, size_t from, size_t to, int room)
{
 int left = fit_span_cells(t, from, to);
 size_t i = from;

 while (i < to && left > room) {
  FitUnit u = fit_unit((const unsigned char *)t + i, fit_avail(i, to));

  left -= u.cells;
  i += (size_t)u.bytes;
 }
 return i;
}

/** fit_out_init - Start an empty text in @buf of @n bytes. */
static void fit_out_init(FitOut *o, char *buf, size_t n)
{
 o->buf = buf;
 o->n = n;
 o->len = 0;
 o->cells = 0;
 o->clipped = 0;
 if (n > 0)
  buf[0] = '\0';
}

/**
 * fit_out_add - Add one whole unit.  A unit that does not fit the storage is
 * refused and so is everything after it, so the text is never one with a
 * hole in it.
 */
static void fit_out_add(FitOut *o, const char *bytes, size_t len, int cells)
{
 if (o->clipped)
  return;
 if (o->len + len + 1 > o->n) {
  o->clipped = 1;
  return;
 }
 memcpy(o->buf + o->len, bytes, len);
 o->len += len;
 o->buf[o->len] = '\0';
 o->cells += cells;
}

/** fit_out_span - Add the bytes [@from, @to) of @t in their shown form. */
static void fit_out_span(FitOut *o, const char *t, size_t from, size_t to)
{
 size_t i = from;

 while (i < to && !o->clipped) {
  FitUnit u = fit_unit((const unsigned char *)t + i, fit_avail(i, to));

  fit_out_add(o, u.text, (size_t)u.len, u.cells);
  i += (size_t)u.bytes;
 }
}

/** fit_out_mark - Add the mark of a cut text. */
static void fit_out_mark(FitOut *o)
{
 fit_out_add(o, FIT_MARK, FIT_MARK_CELLS, FIT_MARK_CELLS);
}

/** fit_out_slash - Add a folder separator. */
static void fit_out_slash(FitOut *o)
{
 fit_out_add(o, "/", 1, 1);
}

/** fit_result - What a caller gets back from a finished text. */
static WpeFit fit_result(const FitOut *o, int cut)
{
 WpeFit r;

 r.cells = o->cells;
 r.cut = (cut || o->clipped) ? 1 : 0;
 return r;
}

/** fit_nothing - The result when there are no cells or no storage to fit in. */
static WpeFit fit_nothing(char *out, size_t n, int text_is_empty)
{
 WpeFit r;

 if (n > 0)
  out[0] = '\0';
 r.cells = 0;
 r.cut = text_is_empty ? 0 : 1;
 return r;
}

/** fit_start_into - Whole, else the first cells and the mark. */
static int fit_start_into(FitOut *o, const char *t, size_t len, int room)
{
 size_t end;

 if (fit_span_cells(t, 0, len) <= room) {
  fit_out_span(o, t, 0, len);
  return 0;
 }
 if (room <= FIT_NO_MARK_MAX) {
  end = fit_prefix_end(t, 0, len, room);
  fit_out_span(o, t, 0, end);
  return 1;
 }
 end = fit_prefix_end(t, 0, len, room - FIT_MARK_CELLS);
 fit_out_span(o, t, 0, end);
 fit_out_mark(o);
 return 1;
}

/** fit_end_into - Whole, else the mark and the last cells. */
static int fit_end_into(FitOut *o, const char *t, size_t len, int room)
{
 size_t from;

 if (fit_span_cells(t, 0, len) <= room) {
  fit_out_span(o, t, 0, len);
  return 0;
 }
 if (room <= FIT_NO_MARK_MAX) {
  from = fit_suffix_start(t, 0, len, room);
  fit_out_span(o, t, from, len);
  return 1;
 }
 from = fit_suffix_start(t, 0, len, room - FIT_MARK_CELLS);
 fit_out_mark(o);
 fit_out_span(o, t, from, len);
 return 1;
}

/**
 * fit_body_end - Where the last segment ends: a trailing slash belongs to
 * its leaf, so a folder keeps its slash.
 */
static size_t fit_body_end(const char *t, size_t len)
{
 if (len > 0 && t[len - 1] == '/')
  return len - 1;
 return len;
}

/** fit_leaf_start - Where the leaf starts: what follows the last slash. */
static size_t fit_leaf_start(const char *t, size_t len)
{
 size_t p = fit_body_end(t, len);

 while (p > 0 && t[p - 1] != '/')
  p--;
 return p;
}

/** fit_prev_boundary - The start of the segment before the one at @p (> 0). */
static size_t fit_prev_boundary(const char *t, size_t p)
{
 size_t r = p - 1;

 while (r > 0 && t[r - 1] != '/')
  r--;
 return r;
}

/**
 * fit_seg_start - Where the @k-th segment from the end starts; the start of
 * the text when there are fewer.
 */
static size_t fit_seg_start(const char *t, size_t len, int k)
{
 size_t cur = fit_leaf_start(t, len);
 int count = 1;

 while (count < k && cur > 0) {
  cur = fit_prev_boundary(t, cur);
  count++;
 }
 return cur;
}

/**
 * fit_tail_start - The earliest folder from which ".../<tail>" still fits
 * @room, never the start of the text.  The head does not shorten it.
 */
static size_t fit_tail_start(const char *t, size_t len, size_t leaf, int room)
{
 size_t s = leaf;
 size_t p;

 while (s > 0) {
  p = fit_prev_boundary(t, s);
  if (p == 0)
   break;
  if (FIT_MARK_SLASH + fit_span_cells(t, p, len) > room)
   break;
  s = p;
 }
 return s;
}

/**
 * fit_head_end - Where the longest head ends: the first folders that fit in
 * @room cells with the slash after them and leave at least one folder out
 * before @tail.  0 when none fits.
 */
static size_t fit_head_end(const char *t, size_t tail, int room)
{
 size_t best = 0;
 size_t q;

 for (q = 1; q + 1 < tail; q++) {
  if (t[q] != '/')
   continue;
  if (fit_span_cells(t, 0, q) + 1 > room)
   break;
  best = q;
 }
 return best;
}

/** fit_out_tail - Write "<head>/.../<tail>", or ".../<tail>" with no head. */
static void fit_out_tail(FitOut *o, const char *t, size_t len, size_t head,
                         size_t tail)
{
 if (head > 0) {
  fit_out_span(o, t, 0, head);
  fit_out_slash(o);
 }
 fit_out_mark(o);
 fit_out_slash(o);
 fit_out_span(o, t, tail, len);
}

/**
 * fit_try_apart - With @keep_tail above 1: when the tail does not reach the
 * folder that tells this path from its neighbour, write that folder, the
 * mark and the leaf.  Return 1 when written, 0 when no such form fits.
 */
static int fit_try_apart(FitOut *o, const char *t, size_t len, size_t leaf,
                         int room, int keep_tail)
{
 size_t sk = fit_seg_start(t, len, keep_tail);
 size_t e = sk;
 int body;

 if (sk >= leaf)
  return 0;
 if (FIT_MARK_SLASH + fit_span_cells(t, sk, len) <= room)
  return 0;
 while (e < leaf && t[e] != '/')
  e++;
 if (e + 1 >= leaf)
  return 0;
 body = fit_span_cells(t, sk, e) + FIT_GLUE + fit_span_cells(t, leaf, len);
 if (sk > 0 && body + FIT_MARK_SLASH <= room) {
  fit_out_mark(o);
  fit_out_slash(o);
 } else if (body > room) {
  return 0;
 }
 fit_out_span(o, t, sk, e);
 fit_out_slash(o);
 fit_out_mark(o);
 fit_out_slash(o);
 fit_out_span(o, t, leaf, len);
 return 1;
}

/**
 * fit_leaf_cut - The leaf is wider than its room: from FIT_MIDDLE_MIN cells
 * its start, the mark and its end (the extension survives); below, its start
 * and the mark; at three cells or fewer, its start alone.
 */
static void fit_leaf_cut(FitOut *o, const char *t, size_t leaf, size_t len,
                         int room)
{
 int tail_cells;
 size_t end, from;

 if (room >= FIT_MIDDLE_MIN) {
  tail_cells = (room - FIT_MARK_CELLS) / FIT_MIDDLE_PARTS;
  end = fit_prefix_end(t, leaf, len, room - FIT_MARK_CELLS - tail_cells);
  from = fit_suffix_start(t, leaf, len, tail_cells);
  fit_out_span(o, t, leaf, end);
  fit_out_mark(o);
  fit_out_span(o, t, from, len);
  return;
 }
 if (room > FIT_NO_MARK_MAX) {
  end = fit_prefix_end(t, leaf, len, room - FIT_MARK_CELLS);
  fit_out_span(o, t, leaf, end);
  fit_out_mark(o);
  return;
 }
 end = fit_prefix_end(t, leaf, len, room);
 fit_out_span(o, t, leaf, end);
}

/**
 * fit_path_cut - A path that does not fit: the leaf with the nearest
 * folders, then the start with what is left; the leaf alone when the mark
 * does not fit with it; the leaf cut when it is wider than the room.
 */
static void fit_path_cut(FitOut *o, const char *t, size_t len, int room,
                         int keep_tail)
{
 size_t leaf = fit_leaf_start(t, len);
 size_t tail, head;
 int leaf_cells = fit_span_cells(t, leaf, len);

 if (leaf_cells + FIT_MARK_SLASH > room) {
  if (leaf_cells <= room)
   fit_out_span(o, t, leaf, len);
  else
   fit_leaf_cut(o, t, leaf, len, room);
  return;
 }
 if (keep_tail > 1 && fit_try_apart(o, t, len, leaf, room, keep_tail))
  return;
 tail = fit_tail_start(t, len, leaf, room);
 head = fit_head_end(t, tail,
                     room - FIT_MARK_SLASH - fit_span_cells(t, tail, len));
 fit_out_tail(o, t, len, head, tail);
}

/**
 * fit_home_form - The path below the home folder with the home written ~:
 * a new text, or NULL when the path is not below the home or memory is
 * short.  /home/user2/x is not below /home/u.
 */
static char *fit_home_form(const char *t, size_t len, size_t *out_len)
{
 char *form;

 if (fit_home_len == 0 || len < fit_home_len)
  return NULL;
 if (memcmp(t, fit_home, fit_home_len) != 0)
  return NULL;
 if (len > fit_home_len && t[fit_home_len] != '/')
  return NULL;
 form = malloc(len - fit_home_len + 2);
 if (!form)
  return NULL;
 form[0] = '~';
 memcpy(form + 1, t + fit_home_len, len - fit_home_len);
 *out_len = len - fit_home_len + 1;
 form[*out_len] = '\0';
 return form;
}

/** fit_path_into - Fit a path: whole, then with ~, then cut. */
static int fit_path_into(FitOut *o, const char *t, size_t len, int room,
                         int keep_tail)
{
 char *form;
 size_t form_len = 0;

 if (fit_span_cells(t, 0, len) <= room) {
  fit_out_span(o, t, 0, len);
  return 0;
 }
 form = fit_home_form(t, len, &form_len);
 if (!form) {
  fit_path_cut(o, t, len, room, keep_tail);
  return 1;
 }
 if (fit_span_cells(form, 0, form_len) <= room) {
  fit_out_span(o, form, 0, form_len);
  free(form);
  return 0;
 }
 fit_path_cut(o, form, form_len, room, keep_tail);
 free(form);
 return 1;
}

/**
 * fit_giver - Fit the one part of a line that gives way into @room cells.
 * A part that fits is untouched; with fewer than FIT_GIVER_FLOOR cells it is
 * the mark alone, or nothing when not even the mark fits.
 * Return: 1 when something was left out.
 */
static int fit_giver(FitOut *o, const FitSeg *seg, int room)
{
 if (fit_span_cells(seg->text, 0, seg->len) <= room) {
  fit_out_span(o, seg->text, 0, seg->len);
  return 0;
 }
 if (room < FIT_GIVER_FLOOR) {
  if (room >= FIT_MARK_CELLS)
   fit_out_mark(o);
  return 1;
 }
 if (seg->how == WPE_FIT_PATH)
  return fit_path_into(o, seg->text, seg->len, room, seg->keep_tail);
 if (seg->how == WPE_FIT_END)
  return fit_end_into(o, seg->text, seg->len, room);
 return fit_start_into(o, seg->text, seg->len, room);
}

/** fit_keep_cells - The cells of the parts that must survive. */
static int fit_keep_cells(const FitSeg *segs, int count)
{
 int cells = 0;
 int i;

 for (i = 0; i < count; i++)
  if (segs[i].how == WPE_FIT_KEEP)
   cells += fit_span_cells(segs[i].text, 0, segs[i].len);
 return cells;
}

/** fit_segs_empty - Do the parts hold no byte at all? */
static int fit_segs_empty(const FitSeg *segs, int count)
{
 int i;

 for (i = 0; i < count; i++)
  if (segs[i].len > 0)
   return 0;
 return 1;
}

/**
 * fit_joined_start - The parts that must survive are wider than the line: the
 * joined text is cut by the start rule.  Return 1 (something was left out).
 */
static int fit_joined_start(FitOut *o, const FitSeg *segs, int count, int cells)
{
 size_t total = 0;
 size_t at = 0;
 char *joined;
 int i;

 for (i = 0; i < count; i++)
  total += segs[i].len;
 joined = malloc(total + 1);
 if (!joined) {
  o->clipped = 1;
  return 1;
 }
 for (i = 0; i < count; i++) {
  memcpy(joined + at, segs[i].text, segs[i].len);
  at += segs[i].len;
 }
 joined[total] = '\0';
 fit_start_into(o, joined, total, cells);
 free(joined);
 return 1;
}

/**
 * fit_line_into - Write the parts in order: the parts that must survive
 * whole, the part that gives way in what they leave.  A second part that
 * gives way is fitted in what the first left.
 */
static int fit_line_into(FitOut *o, const FitSeg *segs, int count, int cells)
{
 int room = cells - fit_keep_cells(segs, count);
 int cut = 0;
 int before;
 int i;

 if (room < 0)
  return fit_joined_start(o, segs, count, cells);
 for (i = 0; i < count; i++) {
  if (segs[i].how == WPE_FIT_KEEP) {
   fit_out_span(o, segs[i].text, 0, segs[i].len);
   continue;
  }
  before = o->cells;
  if (fit_giver(o, &segs[i], room))
   cut = 1;
  room -= o->cells - before;
 }
 return cut;
}

int wpe_fit_cells(const char *text)
{
 if (!text)
  return 0;
 return fit_span_cells(text, 0, strlen(text));
}

WpeFit wpe_fit_path(char *out, size_t n, const char *path, int cells,
                    int keep_tail)
{
 FitOut o;
 int cut;

 if (!path)
  path = "";
 if (cells <= 0 || n == 0)
  return fit_nothing(out, n, path[0] == '\0');
 fit_out_init(&o, out, n);
 cut = fit_path_into(&o, path, strlen(path), cells, keep_tail);
 return fit_result(&o, cut);
}

WpeFit wpe_fit_start(char *out, size_t n, const char *text, int cells)
{
 FitOut o;
 int cut;

 if (!text)
  text = "";
 if (cells <= 0 || n == 0)
  return fit_nothing(out, n, text[0] == '\0');
 fit_out_init(&o, out, n);
 cut = fit_start_into(&o, text, strlen(text), cells);
 return fit_result(&o, cut);
}

WpeFit wpe_fit_end(char *out, size_t n, const char *text, int cells)
{
 FitOut o;
 int cut;

 if (!text)
  text = "";
 if (cells <= 0 || n == 0)
  return fit_nothing(out, n, text[0] == '\0');
 fit_out_init(&o, out, n);
 cut = fit_end_into(&o, text, strlen(text), cells);
 return fit_result(&o, cut);
}

/**
 * fit_line_segs - wpe_fit_line over parts that already carry their length.
 */
static WpeFit fit_line_segs(char *out, size_t n, int cells, const FitSeg *segs,
                            int count)
{
 FitOut o;
 int cut;

 if (cells <= 0 || n == 0)
  return fit_nothing(out, n, fit_segs_empty(segs, count));
 fit_out_init(&o, out, n);
 cut = fit_line_into(&o, segs, count, cells);
 return fit_result(&o, cut);
}

/**
 * fit_segs_from_parts - The caller's parts with their lengths, in a new
 * array the caller frees; NULL when memory is short.  Any count of parts is
 * taken, so a long line is never emptied for having many pieces.
 */
static FitSeg *fit_segs_from_parts(const WpeFitPart *parts, int count)
{
 FitSeg *segs = malloc((size_t)count * sizeof *segs);
 int i;

 if (!segs)
  return NULL;
 for (i = 0; i < count; i++) {
  segs[i].text = parts[i].text ? parts[i].text : "";
  segs[i].len = strlen(segs[i].text);
  segs[i].how = parts[i].how;
  segs[i].keep_tail = parts[i].keep_tail;
 }
 return segs;
}

WpeFit wpe_fit_line(char *out, size_t n, int cells, const WpeFitPart *parts,
                    int count)
{
 FitSeg *segs;
 WpeFit fit;

 if (count <= 0 || !parts)
  return fit_nothing(out, n, 1);
 segs = fit_segs_from_parts(parts, count);
 if (!segs)
  return fit_nothing(out, n, 0);
 fit = fit_line_segs(out, n, cells, segs, count);
 free(segs);
 return fit;
}

WpeFit wpe_fit_around(char *out, size_t n, int cells, const char *sentence,
                      const char *path)
{
 FitSeg segs[FIT_AROUND_PARTS];
 const char *hit;
 size_t path_len;

 if (!sentence)
  sentence = "";
 hit = NULL;
 if (path && path[0])
  hit = strstr(sentence, path);
 if (!hit)
  return wpe_fit_start(out, n, sentence, cells);
 path_len = strlen(path);
 segs[0].text = sentence;
 segs[0].len = (size_t)(hit - sentence);
 segs[0].how = WPE_FIT_KEEP;
 segs[0].keep_tail = 0;
 segs[1].text = hit;
 segs[1].len = path_len;
 segs[1].how = WPE_FIT_PATH;
 segs[1].keep_tail = 0;
 segs[2].text = hit + path_len;
 segs[2].len = strlen(hit + path_len);
 segs[2].how = WPE_FIT_KEEP;
 segs[2].keep_tail = 0;
 return fit_line_segs(out, n, cells, segs, FIT_AROUND_PARTS);
}

/**
 * fit_seg_bounds - The segment of @t that ends at @end: its start, from the
 * last slash before it.
 */
static size_t fit_seg_bounds(const char *t, size_t end)
{
 size_t p = end;

 while (p > 0 && t[p - 1] != '/')
  p--;
 return p;
}

int wpe_fit_tail_apart(const char *path, const char *other)
{
 size_t ea, eb, sa, sb;
 int count = 1;

 if (!path)
  path = "";
 if (!other)
  other = "";
 ea = fit_body_end(path, strlen(path));
 eb = fit_body_end(other, strlen(other));
 for (;;) {
  sa = fit_seg_bounds(path, ea);
  sb = fit_seg_bounds(other, eb);
  if (ea - sa != eb - sb || memcmp(path + sa, other + sb, ea - sa) != 0)
   return count;
  if (sa == 0 && sb == 0)
   return 0;
  if (sa == 0 || sb == 0)
   return count + 1;
  ea = sa - 1;
  eb = sb - 1;
  count++;
 }
}

void wpe_fit_set_home(const char *home)
{
 size_t len;

 fit_home_len = 0;
 if (!home || home[0] != '/')
  return;
 len = strlen(home);
 while (len > 0 && home[len - 1] == '/')
  len--;
 if (len == 0 || len >= sizeof fit_home)
  return;
 memcpy(fit_home, home, len);
 fit_home[len] = '\0';
 fit_home_len = len;
}
