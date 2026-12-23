/* test_buffer_cols.c -- unit test for the columns of a text row
 * (we_buffer.c: e_buffer_col_of and e_buffer_pos_set_col).  Always runs; run
 * it under ASan+UBSan too.
 *
 * What the user would see go wrong if a rule broke: a click landing on the
 * character next to the one clicked, Up or Down putting the cursor a
 * character off after a row of tabs, the cursor drawn in a column whose
 * character the painter drew somewhere else, or a help page's cursor
 * drifting right by two cells for every button mark before it.
 *
 * The two functions are one walk of a row read in two directions, so the
 * rows here ask for both: the exact column of every character of a row (a
 * tab at each of its stops, a wide letter, a control, a two byte letter, a
 * byte that is no character, and the marks a help text carries inside its
 * rows), and that a column read back gives the character it was taken from.
 */
#include <stdio.h>
#include "linebuf.h"
#include <locale.h>
#include <stdlib.h>
#include <string.h>

#include "../we_buffer.h"

#define UTF8_LOCALE "C.UTF-8"
#define TABN        8          /* the editor's own tab stop */
#define ROW         0
#define UNITS_MAX   32

/* A row with a tab at three of its stops, a wide letter, a control, a two
   byte letter and a byte that starts no character.  Each escape ends its own
   literal: a hex escape swallows the letters after it, so "\x01" "c" is two
   bytes and "\x01c" is one. */
static const char *plain_row = "a\tbb\t" "\xe4\xb8\xad" "\x01" "c"
                               "\xc3\xa9" "d" "\x80" "e\tz";
static const int plain_bytes[] = { 0, 1, 2, 3, 4, 5, 8, 9, 10, 12, 13, 14, 15, 16 };
/* the byte that starts no character is drawn by its value, <80>: four cells */
static const int plain_cols[] = { 0, 1, 8, 9, 10, 16, 18, 20, 21, 22, 23, 27, 28, 32 };
#define PLAIN_UNITS ((int)(sizeof plain_cols / sizeof plain_cols[0]))

/* The same walk in a help window: the marks a help file carries inside its
   rows (a button's start, a link, an end) are bytes the user never sees, so
   they take no column and the letter after one shares its column. */
static const char *help_row = "a\x01" "b\x03" "c\x05" "d";
static const int help_bytes[] = { 0, 1, 2, 3, 4, 5, 6 };
static const int help_cols[] = { 0, 1, 1, 2, 2, 3, 3 };
#define HELP_UNITS ((int)(sizeof help_cols / sizeof help_cols[0]))

static int fails;

static void chk(const char *what, long got, long want)
{
 if (got != want)
 {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

/* ---- the editor's side of the buffer's seam, as no-ops ---- */

void wpe_buffer_syntax_changed(BUFFER *b, int y) { (void) b; (void) y; }

void wpe_buffer_lines_moved(BUFFER *b, int y, int n_del, int n_ins,
                            int line_delta, const int *rows_removed, int n_removed,
                            const int *rows_added, int n_added)
{
 (void) b; (void) y; (void) n_del; (void) n_ins; (void) rows_removed;
 (void) n_removed; (void) rows_added; (void) n_added;
}

void wpe_buffer_say_nomem(BUFFER *b, const char *what)
{
 (void) b;
 printf("FAIL: refused for memory: %s\n", what);
 fails++;
}

void wpe_buffer_say_shape(BUFFER *b, const char *what) { (void) b; (void) what; }
void wpe_buffer_say_undo(BUFFER *b, int why) { (void) b; (void) why; }
int wpe_buffer_work_stop(void) { return 0; }
int wpe_buffer_work_finish(void) { return 0; }
void wpe_buffer_say_partial(BUFFER *b) { (void) b; }
void wpe_buffer_say_read_only(BUFFER *b) { (void) b; }
int wpe_buffer_replay_kind(BUFFER *b, SCHIRM *s, Undo *rec)
{
 (void) b; (void) s; (void) rec;
 return(E_BUFFER_OK);
}
void wpe_buffer_replay_on_shell(BUFFER *shell, SCHIRM *s, const Undo *rec, int y0)
{
 (void) shell; (void) s; (void) rec; (void) y0;
}
void wpe_buffer_trace(const char *fmt, ...) { (void) fmt; }

/* ---- helpers ---- */

static ECNT options;
static FENSTER help_window;

/* A buffer of one row holding @text, in a window @help says is a help page.
   The row is built the way the row owner builds it: len + 2 bytes from s[0],
   the text, the line break and a NUL. */
static BUFFER *one_row(const char *text, int help)
{
 BUFFER *b = calloc(1, sizeof(BUFFER));
 size_t n = strlen(text);
 unsigned char *s = malloc(n + 2);

 memcpy(s, text, n);
 s[n] = '\n';
 s[n + 1] = '\0';
 b->bf = calloc(1, sizeof(STRING));
 b->bf[ROW].s = s;
 b->bf[ROW].len = (int)n;
 b->bf[ROW].nrc = (int)n + 1;
 b->mxlines = 1;
 if (help)
 {
  memset(&options, 0, sizeof options);
  memset(&help_window, 0, sizeof help_window);
  options.tabn = TABN;
  help_window.ed = &options;
  help_window.dtmd = DTMD_HELP;
  b->f = &help_window;
 }
 return(b);
}

static void free_row_buffer(BUFFER *b)
{
 free(b->bf[ROW].s);
 free(b->bf);
 free(b);
}

/* The exact column of every character of the row: a tab runs to its next
   stop, a control takes the two cells of its '^' and letter, a wide letter
   two, a byte that is no character one, and a help mark none.  The columns
   are hand counted, so a walk that gives a tab one cell too many or too few
   fails here. */
static void chk_columns(const char *what, BUFFER *b, const int *bytes,
                        const int *cols, int units)
{
 int k;

 for (k = 0; k < units; k++)
 {
  char name[64];

  sprintf(name, "%s: the column of the character at byte %d", what, bytes[k]);
  chk(name, e_buffer_col_of(b, ROW, bytes[k]), cols[k]);
 }
}

/* A column read back gives the character it was taken from, and the column
   of that character is the column asked for: the two directions of one walk.
   A column inside a tab or a wide letter gives the character after it, as a
   click on the second cell of a wide letter always has. */
static void chk_inverse(const char *what, BUFFER *b, const int *bytes,
                        const int *cols, int units)
{
 POINT p;
 int k, first = -1, at = -1;

 for (k = 0; k < units; k++)
 {
  char name[64];
  int col = e_buffer_col_of(b, ROW, bytes[k]);

  if (col != at)
  {
   at = col;
   first = bytes[k];
  }
  e_buffer_pos_set_col(b, &p, ROW, col);
  sprintf(name, "%s: the byte a column of %d gives back", what, col);
  chk(name, p.x, first);
  sprintf(name, "%s: the column of that byte", what);
  chk(name, e_buffer_col_of(b, ROW, p.x), col);
  if (k + 1 < units && cols[k + 1] > col + 1)
  {
   e_buffer_pos_set_col(b, &p, ROW, col + 1);
   sprintf(name, "%s: a column inside the character at byte %d", what, bytes[k]);
   chk(name, p.x, bytes[k + 1]);
  }
 }
}

/* A column past the row's end gives the row's end, and a column before its
   start its first byte: a click outside the text never lands outside it. */
static void chk_outside(const char *what, BUFFER *b, int len, int width)
{
 POINT p;

 e_buffer_pos_set_col(b, &p, ROW, width + 4);
 chk("a column past the row gives its end", p.x, len);
 chk("the column of the row's end", e_buffer_col_of(b, ROW, len), width);
 e_buffer_pos_set_col(b, &p, ROW, -3);
 chk("a column before the row gives its start", p.x, 0);
 chk("the column of a byte before the row", e_buffer_col_of(b, ROW, -3), 0);
 chk("the column of a row the text lacks", e_buffer_col_of(b, 4, 0), 0);
}

/* A buffer of the rows @text[i], each ending its line (@ends[i]) or going on
   in the next row, as a line longer than Max. Columns is stored. */
static BUFFER *rows_buffer(const char *const *text, const int *ends, int n)
{
 BUFFER *b = calloc(1, sizeof(BUFFER));
 int i;

 b->bf = calloc((size_t)n, sizeof(STRING));
 for (i = 0; i < n; i++)
 {
  size_t len = strlen(text[i]);
  unsigned char *s = malloc(len + 2);

  memcpy(s, text[i], len);
  s[len] = ends[i] ? '\n' : '\0';
  s[len + 1] = '\0';
  b->bf[i].s = s;
  b->bf[i].len = (int)len;
  b->bf[i].nrc = (int)len + 1;
 }
 b->mxlines = n;
 return(b);
}

static void free_rows_buffer(BUFFER *b)
{
 int i;

 for (i = 0; i < b->mxlines; i++)
  free(b->bf[i].s);
 free(b->bf);
 free(b);
}

/* Line 1 is three rows, line 2 one, line 3 empty, line 4 two: the file's
   line of each row, and the first row of each line, both ways, and what
   lies outside the text, and the table of every row's line, one entry per
   row.  @scenario SC-debug-03
   @scenario SC-debug-168 */
static void chk_lines_and_rows(void)
{
 static const char *const text[] = { "aaaa", "bbbb", "cc", "dd", "", "ee", "ff" };
 static const int ends[] = { 0, 0, 1, 1, 1, 0, 1 };
 static const int line_of[] = { 1, 1, 1, 2, 3, 4, 4 };
 static const int row_of[] = { 0, 0, 3, 4, 5 };    /* lines 0 to 4 */
 BUFFER *b = rows_buffer(text, ends, 7);
 int k;

 for (k = 0; k < 7; k++)
 {
  char name[64];

  sprintf(name, "the file's line of row %d", k);
  chk(name, e_buffer_line_of_row(b, k), line_of[k]);
 }
 for (k = 0; k < 5; k++)
 {
  char name[64];

  sprintf(name, "the first row of line %d", k);
  chk(name, e_buffer_row_of_line(b, k), row_of[k]);
 }
 chk("a row the text lacks is read as the last", e_buffer_line_of_row(b, 99), 4);
 chk("a line past the end is the last line's first row", e_buffer_row_of_line(b, 99), 5);
 {
  int nrows = 0;
  int *table = e_buffer_line_table(b, &nrows);

  chk("the table has a row for each row", nrows, 7);
  for (k = 0; table != NULL && k < nrows; k++)
   chk("the table is the line of each row", table[k], line_of[k]);
  free(table);
 }
 free_rows_buffer(b);
}

int main(void)
{
 BUFFER *plain, *help;

 if (setlocale(LC_ALL, UTF8_LOCALE) == NULL)
 {
  printf("FAIL: the locale %s is missing\n", UTF8_LOCALE);
  return(1);
 }
 plain = one_row(plain_row, 0);
 chk_columns("a plain row", plain, plain_bytes, plain_cols, PLAIN_UNITS);
 chk_inverse("a plain row", plain, plain_bytes, plain_cols, PLAIN_UNITS);
 chk_outside("a plain row", plain, (int)strlen(plain_row),
             plain_cols[PLAIN_UNITS - 1] + 1);
 free_row_buffer(plain);

 help = one_row(help_row, 1);
 chk_columns("a help row", help, help_bytes, help_cols, HELP_UNITS);
 chk_inverse("a help row", help, help_bytes, help_cols, HELP_UNITS);
 free_row_buffer(help);

 chk_lines_and_rows();

 if (fails != 0)
 {
  printf("%d check(s) failed\n", fails);
  return(1);
 }
 printf("all checks passed\n");
 return(0);
}
