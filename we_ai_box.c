/* we_ai_box.c -- the rows of the one question box.  See we_ai_box.h.
 *
 * Pure data and layout: no screen, no keyboard.  Source lines are stored
 * clean (nothing in them can move a terminal's cursor), laid out as rows of a
 * width, and each source line remembers whether every one of its rows has been
 * painted since the last layout, or was shown whole before it. */
#include <stdlib.h>
#include <string.h>

#include "we_ai_box.h"
#include "we_shown.h"

#define BOX_ROWS_START   64
#define BOX_LINES_START  32
#define BOX_SECTIONS_START 8
#define BOX_GROW         2

/* Source lines gone over by a layout, and by a measure: what a test counts instead of seconds. */
static long box_lines_laid, box_lines_measured;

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
 int            prose;          /* a row ends before a word that does not fit, not inside it */
};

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
 * box_tab_put - Append the spaces a tab at column @col stands for.
 * @buf/@len/@cap: the clean text; @col: the column the tab starts at.
 * Return: the columns it took, or -1 when memory is short.
 *
 * What the user gets: a tab in a line a hook or a file wrote lines the text up on the same stops
 * as the terminal does, whatever the shared classifier writes for a control.
 */
static int box_tab_put(char **buf, size_t *len, size_t *cap, int col)
{
 char pad[WPE_BOX_TAB_STOP];
 int n = WPE_BOX_TAB_STOP - col % WPE_BOX_TAB_STOP;

 memset(pad, ' ', sizeof pad);
 if (box_clean_put(buf, len, cap, pad, (size_t)n) != 0) return -1;
 return n;
}

/**
 * box_clean - Make the text of a source line safe for the screen.
 * @text/@len: the line as given; @cells: receives its width in columns.
 * Return: a malloc'd clean text, or NULL when memory is short.
 *
 * A tab is spaces to the next stop; every other unit is what wpe_shown_cluster says (a control byte
 * is ^ and a letter, DEL is ^?, a byte that is no character is \xNN, a character that reorders
 * the text around it is \uNNNN), so nothing a hook or a file holds reaches the terminal as a control.
 */
static char *box_clean(const char *text, size_t len, int *cells)
{
 char *buf = NULL;
 size_t blen = 0, cap = 0, i = 0;
 int col = 0;

 if (box_clean_put(&buf, &blen, &cap, "", 0) != 0) return NULL;
 while (i < len) {
  WpeShownUnit u = wpe_shown_cluster((const unsigned char *)text + i, (int)(len - i));

  if (u.kind == WPE_SHOWN_TAB) {
   int pad = box_tab_put(&buf, &blen, &cap, col);

   if (pad < 0) goto fail;
   col += pad;
  } else {
   if (box_clean_put(&buf, &blen, &cap, u.text, (size_t)u.len) != 0) goto fail;
   col += u.cells;
  }
  i += (size_t)u.bytes;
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
 buf = malloc((size_t)width * E_CLUSTER_MAX_BYTES + 1);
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

/** Where a walk over one source line stands: the text, how far it went, and the cells of the row it is on. */
typedef struct {
 const unsigned char *s;
 size_t               total, i;
 int                  width, cells;
 int                  prose;        /* a word that does not fit what is left of the row starts the next */
} BoxWalk;

/** One step of a walk: the unit to put next, and whether a new row has to start before it. */
typedef struct {
 const unsigned char *unit;
 int                  bytes;
 int                  new_row;      /* a row ends before this unit */
 int                  ended_cells;  /* the cells of the row that ended, when new_row */
} BoxStep;

/** box_walk_start - Begin a walk over @text at @width columns. */
static void box_walk_start(BoxWalk *w, const char *text, int width, int prose)
{
 w->prose = prose;
 w->s = (const unsigned char *)text;
 w->total = strlen(text);
 w->i = 0;
 w->width = width;
 w->cells = 0;
}

/** box_word_cells - The columns of the word that starts where the walk stands, up to the next blank. */
static int box_word_cells(const BoxWalk *w)
{
 size_t i = w->i;
 int cells = 0;

 while (i < w->total && w->s[i] != ' ') {
  WpeShownUnit u = wpe_shown_cluster(w->s + i, (int)(w->total - i));

  cells += u.cells;
  i += (size_t)u.bytes;
 }
 return cells;
}

/** box_word_moves - Does the word that starts here go whole to the next row?  One wider than a row is cut. */
static int box_word_moves(const BoxWalk *w)
{
 int cells;

 if (!w->prose || w->i == 0 || w->s[w->i - 1] != ' ' || w->s[w->i] == ' ') return 0;
 cells = box_word_cells(w);
 return w->cells + cells > w->width && cells + 1 <= w->width;
}

/**
 * box_walk_next - The next unit of a line, and where the rows break.
 * @w: the walk; @step: receives the unit.  Return 0 at the end of the line.
 *
 * The one place that decides where a line breaks: between the units a text is drawn in, never
 * inside one, the continuation mark taking the first column of every later row.  The layout
 * writes what it says and the measure counts it, so the two cannot differ.
 */
static int box_walk_next(BoxWalk *w, BoxStep *step)
{
 WpeShownUnit u;

 if (w->i >= w->total) return 0;
 u = wpe_shown_cluster(w->s + w->i, (int)(w->total - w->i));
 step->unit = w->s + w->i;
 step->bytes = u.bytes;
 step->new_row = 0;
 step->ended_cells = 0;
 if (w->cells + u.cells > w->width || box_word_moves(w)) {
  step->new_row = 1;
  step->ended_cells = w->cells;
  w->cells = 1;
 }
 w->cells += u.cells;
 w->i += (size_t)u.bytes;
 return 1;
}

/**
 * box_layout_line - Lay one source line out as rows.
 * @b: the rows; @l: the line; @width: the columns of a row.  Return 0, or -1 when memory is short.
 *
 * It breaks between the units a text is drawn in, never inside one, so a
 * letter keeps the marks typed after it.  Every row after the first starts
 * with the continuation mark, which is part of the width.
 */
static int box_layout_line(WpeBoxRows *b, BoxLine *l, int width)
{
 BoxWalk walk;
 BoxStep step;
 size_t len = 0;
 char *buf = box_row_open(b, width);

 l->row0 = b->n_rows;
 if (!buf) return -1;
 box_walk_start(&walk, l->text, width, b->prose);
 while (box_walk_next(&walk, &step)) {
  if (step.new_row) {
   box_row_close(b, buf, len, step.ended_cells, width, l->attr);
   buf = box_row_open(b, width);
   if (!buf) return -1;
   buf[0] = WPE_BOX_CONT_MARK;
   len = 1;
  }
  memcpy(buf + len, step.unit, (size_t)step.bytes);
  len += (size_t)step.bytes;
 }
 box_row_close(b, buf, len, walk.cells, width, l->attr);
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
 for (i = 0; i < b->n_lines; i++) {
  box_lines_laid++;
  if (box_layout_line(b, &b->line[i], width) != 0) break;
 }
 b->painted = calloc((size_t)(b->n_rows ? b->n_rows : 1), 1);
 for (s = 0; s < b->n_sec; s++) {
  BoxSection *sec = &b->sec[s];

  sec->row0 = sec->n_lines ? b->line[sec->first_line].row0 : b->n_rows;
  sec->nrows = 0;
  for (i = 0; i < sec->n_lines; i++) sec->nrows += b->line[sec->first_line + i].nrows;
 }
}

/**
 * box_text_rows - How many rows a source line takes at a width.
 * @text: the line; @width: the columns of a row.
 *
 * The breaks box_layout_line writes, from the same walk, counted and not written.
 */
static int box_text_rows(const char *text, int width, int prose)
{
 BoxWalk walk;
 BoxStep step;
 int rows = 1;

 box_walk_start(&walk, text, width, prose);
 while (box_walk_next(&walk, &step))
  if (step.new_row) rows++;
 return rows;
}

/**
 * wpe_box_section_rows_at - How many rows a section takes at a width, without laying the box out.
 * @b: the rows; @section: its index; @width: the columns of a row, as wpe_box_wrap takes it.
 * Return: the rows the section has after wpe_box_wrap(@b, @width), 0 when there is no such section.
 *
 * What the user gets: a box that measures each item as it builds the rows (the head of a long diff,
 * a line at a time) waits for that item alone, not for a new layout of everything added before it.
 */
int wpe_box_section_rows_at(const WpeBoxRows *b, int section, int width)
{
 const BoxSection *sec;
 int i, rows = 0;

 if (section < 0 || section >= b->n_sec) return 0;
 if (width < WPE_BOX_WIDTH_MIN) width = WPE_BOX_WIDTH_MIN;
 sec = &b->sec[section];
 for (i = 0; i < sec->n_lines; i++) {
  box_lines_measured++;
  rows += box_text_rows(b->line[sec->first_line + i].text, width, b->prose);
 }
 return rows;
}

/** wpe_box_lines_laid - How many source lines every layout and every measure has gone over, since the start. */
long wpe_box_lines_laid(void)
{
 return box_lines_laid + box_lines_measured;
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

/** wpe_box_prose - These rows are sentences: the user reads each word of a question whole where a row holds it. */
void wpe_box_prose(WpeBoxRows *b)
{
 b->prose = 1;
}

/** wpe_box_natural_width - The widest source line, in columns, before any wrap. */
int wpe_box_natural_width(const WpeBoxRows *b)
{
 return b->natural;
}
