/* we_ai_box.c -- the rows of the one question box.  See we_ai_box.h.
 *
 * Pure data and layout: no screen, no keyboard.  Source lines are stored
 * clean (nothing in them can move a terminal's cursor), laid out as rows of a
 * width, and each source line remembers whether every one of its rows has been
 * painted since the last layout, or was shown whole before it. */
#include <stdlib.h>
#include <string.h>

#include "we_ai_box.h"
#include "we_utf8.h"

#define BOX_ROWS_START   64
#define BOX_LINES_START  32
#define BOX_SECTIONS_START 8
#define BOX_HEX_DIGITS   "0123456789abcdef"
#define BOX_ESC_HEX_LEN  4            /* "\xNN" */
#define BOX_CTRL_FLIP    64           /* a control byte shows as ^ and the byte plus this */
#define BOX_DEL          0x7f
#define BOX_C1_FIRST     0x80
#define BOX_C1_LAST      0x9f
#define BOX_GROW         2

/** One source line: its clean text, its colour and where its rows are. */
typedef struct {
 char *text;
 int   attr;
 int   section;
 int   cells;           /* the width of the clean text, in columns */
 int   shown;           /* every row of it has been painted, now or before a re-layout */
 int   row0, nrows;     /* its rows, after a layout */
} BoxLine;

/** One section: the source lines it owns (they are added in order, so they are contiguous). */
typedef struct {
 int first_line, n_lines;
 int row0, nrows;
} BoxSection;

struct WpeBoxRows {
 BoxLine       *line;
 int            n_lines, cap_lines;
 BoxSection    *sec;
 int            n_sec, cap_sec;
 char         **row;
 int           *row_attr;
 int            n_rows, cap_rows;
 unsigned char *painted;
 int            width;
 int            natural;
};

/**
 * box_utf8_next - Read one character of a text that is meant to be UTF-8.
 * @s: where it starts; @avail: the bytes left; @bytes: receives its length; @cells: receives its width.
 * Return: 1 for a character to draw, 0 for a byte that is not one (one byte long).
 *
 * A byte that no character starts with, a sequence that is cut or overlong, a surrogate, and the
 * C1 controls (which some terminals obey) are not characters: the caller makes them visible.
 */
static int box_utf8_next(const unsigned char *s, int avail, int *bytes, int *cells)
{
 int cp;

 *bytes = e_utf8_glyph_at(s, avail, &cp, cells);
 if (*bytes < 2 || cp == 0) {
  *bytes = 1;
  *cells = 1;
  return s[0] < BOX_C1_FIRST;
 }
 if (cp >= BOX_C1_FIRST && cp <= BOX_C1_LAST) {
  *bytes = 1;
  *cells = 1;
  return 0;
 }
 return 1;
}

/**
 * box_clean_put - Append a few bytes to a growing clean text.
 * @buf/@len/@cap: the text; @s/@n: the bytes to add.  Return 0, or -1 when memory is short.
 */
static int box_clean_put(char **buf, size_t *len, size_t *cap, const char *s, size_t n)
{
 if (*len + n + 1 > *cap) {
  size_t want = (*cap ? *cap : 64) * BOX_GROW;
  char *grown;

  while (want < *len + n + 1) want *= BOX_GROW;
  grown = realloc(*buf, want);
  if (!grown) return -1;
  *buf = grown;
  *cap = want;
 }
 memcpy(*buf + *len, s, n);
 *len += n;
 (*buf)[*len] = '\0';
 return 0;
}

/**
 * box_clean_one - Say one byte of a line the way the box shows it, and how many columns that takes.
 * @c: the byte; @col: the column it starts at; @out: receives the shown text (not NUL ended); @cells: its width.
 * Return: the bytes put in @out.
 *
 * A tab is spaces to the next stop, a control byte is ^ and a letter, DEL is ^?, and a byte that is no
 * character is \xNN, so nothing a hook or a file holds reaches the terminal as a control.
 */
static size_t box_clean_one(unsigned char c, int col, char *out, int *cells)
{
 if (c == '\t') {
  int pad = WPE_BOX_TAB_STOP - col % WPE_BOX_TAB_STOP;

  memset(out, ' ', (size_t)pad);
  *cells = pad;
  return (size_t)pad;
 }
 if (c < ' ' || c == BOX_DEL) {
  out[0] = '^';
  out[1] = c == BOX_DEL ? '?' : (char)(c + BOX_CTRL_FLIP);
  *cells = 2;
  return 2;
 }
 out[0] = '\\';
 out[1] = 'x';
 out[2] = BOX_HEX_DIGITS[c >> 4];
 out[3] = BOX_HEX_DIGITS[c & 0xf];
 *cells = BOX_ESC_HEX_LEN;
 return BOX_ESC_HEX_LEN;
}

/**
 * box_clean - Make the text of a source line safe for the screen.
 * @text/@len: the line as given; @cells: receives its width in columns.
 * Return: a malloc'd clean text, or NULL when memory is short.
 */
static char *box_clean(const char *text, size_t len, int *cells)
{
 char *buf = NULL;
 size_t blen = 0, cap = 0, i = 0;
 int col = 0;

 if (box_clean_put(&buf, &blen, &cap, "", 0) != 0) return NULL;
 while (i < len) {
  const unsigned char *s = (const unsigned char *)text + i;
  int bytes, w;

  if (*s >= ' ' && *s != BOX_DEL && *s < BOX_C1_FIRST) {
   if (box_clean_put(&buf, &blen, &cap, text + i, 1) != 0) goto fail;
   i++;
   col++;
   continue;
  }
  if (*s >= BOX_C1_FIRST && box_utf8_next(s, (int)(len - i), &bytes, &w)) {
   if (box_clean_put(&buf, &blen, &cap, text + i, (size_t)bytes) != 0) goto fail;
   i += (size_t)bytes;
   col += w;
   continue;
  } else {
   char out[BOX_ESC_HEX_LEN + WPE_BOX_TAB_STOP];

   w = 0;
   bytes = (int)box_clean_one(*s, col, out, &w);
   if (box_clean_put(&buf, &blen, &cap, out, (size_t)bytes) != 0) goto fail;
   i++;
   col += w;
  }
 }
 *cells = col;
 return buf;
fail:
 free(buf);
 return NULL;
}

/** wpe_box_rows_new - Make an empty set of rows.  Return it, or NULL when memory is short. */
WpeBoxRows *wpe_box_rows_new(void)
{
 return calloc(1, sizeof(WpeBoxRows));
}

/** box_rows_drop - Let go of the laid-out rows, not the source lines. */
static void box_rows_drop(WpeBoxRows *b)
{
 int i;

 for (i = 0; i < b->n_rows; i++) free(b->row[i]);
 free(b->row);
 free(b->row_attr);
 free(b->painted);
 b->row = NULL;
 b->row_attr = NULL;
 b->painted = NULL;
 b->n_rows = b->cap_rows = 0;
}

/** wpe_box_rows_free - Let go of every line and row. */
void wpe_box_rows_free(WpeBoxRows *b)
{
 int i;

 if (!b) return;
 box_rows_drop(b);
 for (i = 0; i < b->n_lines; i++) free(b->line[i].text);
 free(b->line);
 free(b->sec);
 free(b);
}

/**
 * box_grow - Make room for one more element of an array.
 * @arr: the array; @n/@cap: its count and room; @size: one element; @start: the first room.
 * Return: 0, or -1 when memory is short.
 */
static int box_grow(void **arr, int n, int *cap, size_t size, int start)
{
 void *grown;
 int want;

 if (n < *cap) return 0;
 want = *cap ? *cap * BOX_GROW : start;
 grown = realloc(*arr, (size_t)want * size);
 if (!grown) return -1;
 *arr = grown;
 *cap = want;
 return 0;
}

/**
 * box_line_add - Store one source line, clean, at the end.
 * @b: the rows; @section: its section; @text/@len/@attr: the line.  Return 0, or -1.
 */
static int box_line_add(WpeBoxRows *b, int section, const char *text, size_t len, int attr)
{
 BoxLine *l;
 int cells = 0;
 char *clean = box_clean(text, len, &cells);

 if (!clean) return -1;
 if (box_grow((void **)&b->line, b->n_lines, &b->cap_lines, sizeof *b->line, BOX_LINES_START) != 0) {
  free(clean);
  return -1;
 }
 l = &b->line[b->n_lines++];
 memset(l, 0, sizeof *l);
 l->text = clean;
 l->attr = attr;
 l->section = section;
 l->cells = cells;
 if (cells > b->natural) b->natural = cells;
 b->sec[section].n_lines++;
 return 0;
}

/**
 * wpe_box_section - Start a section.
 * @b: the rows; @heading: its heading line, or NULL or "" for none.
 * Return: the section's index, or -1 when memory is short.
 */
int wpe_box_section(WpeBoxRows *b, const char *heading)
{
 int idx;

 if (box_grow((void **)&b->sec, b->n_sec, &b->cap_sec, sizeof *b->sec, BOX_SECTIONS_START) != 0) return -1;
 idx = b->n_sec++;
 memset(&b->sec[idx], 0, sizeof b->sec[idx]);
 b->sec[idx].first_line = b->n_lines;
 if (heading && heading[0] && box_line_add(b, idx, heading, strlen(heading), WPE_BOX_ATTR_DEFAULT) != 0) return -1;
 return idx;
}

/**
 * wpe_box_line - Add one source line to the newest section.
 * @b: the rows; @section: the section (it must be the newest one); @text/@len: the line; @attr: its colour.
 * Return: 0, or -1 when the section is not the newest or memory is short.
 */
int wpe_box_line(WpeBoxRows *b, int section, const char *text, size_t len, int attr)
{
 if (section < 0 || section >= b->n_sec || section != b->n_sec - 1) return -1;
 return box_line_add(b, section, text, len, attr);
}

/**
 * box_row_open - Make room for one more row, with its text buffer.
 * @b: the rows; @width: its columns.  Return the buffer, or NULL when memory is short.
 */
static char *box_row_open(WpeBoxRows *b, int width)
{
 char *buf;
 int *attr;

 if (box_grow((void **)&b->row, b->n_rows, &b->cap_rows, sizeof *b->row, BOX_ROWS_START) != 0) return NULL;
 attr = realloc(b->row_attr, (size_t)b->cap_rows * sizeof *attr);
 if (!attr) return NULL;
 b->row_attr = attr;
 buf = malloc((size_t)width * E_UTF8_MAX_BYTES + 1);
 return buf;
}

/**
 * box_row_close - Pad a row to its width with spaces and keep it.
 * @b: the rows; @buf: the row's text, @len bytes, @cells columns; @width: the layout's width; @attr: its colour.
 */
static void box_row_close(WpeBoxRows *b, char *buf, size_t len, int cells, int width, int attr)
{
 if (cells < width) memset(buf + len, ' ', (size_t)(width - cells));
 buf[len + (size_t)(width > cells ? width - cells : 0)] = '\0';
 b->row[b->n_rows] = buf;
 b->row_attr[b->n_rows] = attr;
 b->n_rows++;
}

/**
 * box_layout_line - Lay one source line out as rows.
 * @b: the rows; @l: the line; @width: the columns of a row.  Return 0, or -1 when memory is short.
 *
 * It breaks between characters, never inside one.  Every row after the first starts with the
 * continuation mark, which is part of the width.
 */
static int box_layout_line(WpeBoxRows *b, BoxLine *l, int width)
{
 const unsigned char *s = (const unsigned char *)l->text;
 size_t total = strlen(l->text), i = 0, len = 0;
 int cells = 0;
 char *buf = box_row_open(b, width);

 l->row0 = b->n_rows;
 if (!buf) return -1;
 while (i < total) {
  int bytes, w;

  box_utf8_next(s + i, (int)(total - i), &bytes, &w);
  if (cells + w > width) {
   box_row_close(b, buf, len, cells, width, l->attr);
   buf = box_row_open(b, width);
   if (!buf) return -1;
   buf[0] = WPE_BOX_CONT_MARK;
   len = 1;
   cells = 1;
  }
  memcpy(buf + len, s + i, (size_t)bytes);
  len += (size_t)bytes;
  cells += w;
  i += (size_t)bytes;
 }
 box_row_close(b, buf, len, cells, width, l->attr);
 l->nrows = b->n_rows - l->row0;
 return 0;
}

/**
 * wpe_box_wrap - Lay every source line out as rows of @width columns.
 * @b: the rows; @width: the columns of a row (at least WPE_BOX_WIDTH_MIN).
 *
 * What the user gets: a long line is read whole, over several rows.  A line that was already on the
 * screen whole stays shown after a resize or a new layout; a line that was only partly painted
 * starts again, because its rows are not the same rows now.
 */
void wpe_box_wrap(WpeBoxRows *b, int width)
{
 int i, s;

 if (width < WPE_BOX_WIDTH_MIN) width = WPE_BOX_WIDTH_MIN;
 box_rows_drop(b);
 b->width = width;
 for (i = 0; i < b->n_lines; i++)
  if (box_layout_line(b, &b->line[i], width) != 0) break;
 b->painted = calloc((size_t)(b->n_rows ? b->n_rows : 1), 1);
 for (s = 0; s < b->n_sec; s++) {
  BoxSection *sec = &b->sec[s];

  sec->row0 = sec->n_lines ? b->line[sec->first_line].row0 : b->n_rows;
  sec->nrows = 0;
  for (i = 0; i < sec->n_lines; i++) sec->nrows += b->line[sec->first_line + i].nrows;
 }
}

/** wpe_box_row_count - How many rows the layout has (0 before the first wrap). */
int wpe_box_row_count(const WpeBoxRows *b)
{
 return b->n_rows;
}

/**
 * wpe_box_row - The text of one row, padded to the layout's width.
 * @b: the rows; @row: its index; @attr: receives its colour (may be NULL).
 * Return: the text, or NULL when there is no such row.
 */
const char *wpe_box_row(const WpeBoxRows *b, int row, int *attr)
{
 if (row < 0 || row >= b->n_rows) return NULL;
 if (attr) *attr = b->row_attr[row];
 return b->row[row];
}

/**
 * box_line_is_painted - Have all the rows of a source line been painted since the last layout?
 * @b: the rows; @l: the line.
 */
static int box_line_is_painted(const WpeBoxRows *b, const BoxLine *l)
{
 int r;

 for (r = l->row0; r < l->row0 + l->nrows; r++)
  if (!b->painted[r]) return 0;
 return 1;
}

/**
 * wpe_box_painted - Note that rows are on the screen, refreshed.
 * @b: the rows; @first_row/@count: the rows drawn.
 *
 * A source line is shown when every one of its rows has been painted, on one page or on two.
 */
void wpe_box_painted(WpeBoxRows *b, int first_row, int count)
{
 int r, i, last = first_row + count;

 if (first_row < 0) first_row = 0;
 if (last > b->n_rows) last = b->n_rows;
 for (r = first_row; r < last; r++) b->painted[r] = 1;
 for (i = 0; i < b->n_lines; i++) {
  BoxLine *l = &b->line[i];

  if (l->row0 + l->nrows <= first_row || l->row0 >= last) continue;
  if (!l->shown && box_line_is_painted(b, l)) l->shown = 1;
 }
}

/**
 * wpe_box_unshown - How many source lines have not been on the screen whole.
 * @b: the rows; @section: one section, or WPE_BOX_ALL.
 */
int wpe_box_unshown(const WpeBoxRows *b, int section)
{
 int i, n = 0;

 for (i = 0; i < b->n_lines; i++)
  if (!b->line[i].shown && (section == WPE_BOX_ALL || b->line[i].section == section)) n++;
 return n;
}

/** wpe_box_section_first_row - The first row of a section, 0 when there is no such section. */
int wpe_box_section_first_row(const WpeBoxRows *b, int section)
{
 return section >= 0 && section < b->n_sec ? b->sec[section].row0 : 0;
}

/** wpe_box_section_rows - How many rows a section has after the layout, 0 when there is no such section. */
int wpe_box_section_rows(const WpeBoxRows *b, int section)
{
 return section >= 0 && section < b->n_sec ? b->sec[section].nrows : 0;
}

/** wpe_box_natural_width - The widest source line, in columns, before any wrap. */
int wpe_box_natural_width(const WpeBoxRows *b)
{
 return b->natural;
}
