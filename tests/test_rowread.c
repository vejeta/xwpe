/* test_rowread.c -- unit for the readers of a row (we_rowread.h).
 * Always runs; run it under ASan+UBSan too.
 *
 * What the user sees behind each group: Run > Beautify, Matching BracKet, the
 * painters of a window and the syntax colours all walk the rows of a text
 * through these functions.  A walk that steps off the text (the row above
 * the first, the row after the last, the byte before a row, the bytes past a
 * row's NUL) must read "no character", or the editor reads memory the row
 * does not own and the answer depends on what the allocator left there.
 *
 * The rows are built the way the row owner builds them: len+2 bytes from
 * s[0] (the text, a line break, a NUL) and nothing before s[0], in an array
 * of exactly as many rows as the text has.  The reader may touch s[0..len+1]
 * and rows 0..n-1 and nothing else, so under ASan every read outside that is
 * a report.
 *
 * Every row runs twice.  The second run is a hostile frame that makes a read
 * outside the text change the answer in a plain build too, which is the
 * only way a plain `make check` can see it: the bytes before each s[0]
 * alternate '*' and '/' (s[-1] is '\\'), the bytes past each NUL are '{',
 * and the row array has stale slots at [-1] and [n] holding rows of closers
 * with a real length.  A reader that does not test the row index returns a
 * closer; one that does not test the column returns a frame byte.
 */
#include <locale.h>
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

#include "../edit.h"
#include "../we_rowread.h"

#define MAX_ROWS     8
#define FRAME_BYTES  16     /* hostile frame: bytes before s[0] and past the NUL */
#define STALE_ROW    "}}}}"  /* hostile frame: the stale slots at [-1] and [n] */
#define LINE_BREAK   '\n'   /* the byte the editor keeps after a row */

struct frame_row {
  const char *text;
};

/* The rows of the text under test: one is empty, one has a multibyte
 * letter, one holds the byte a reader must hand back unchanged. */
static const char *const texts[] = {
  "abc", "", "x{y", "\xc3\xa9t", "  \t",
  /* a stray 0xff and 0xa9, a lone 0x85, a cut lead byte, and U+202E */
  "q\xffw\xa9""e\x85r\xc3t\xe2\x80\xae""Z",
  /* a letter and its accent, a letter and two accents, a plain letter */
  "e\xcc\x81x\xcc\x81\xcc\xa3""a"
};
#define BYTES_ROW 5
#define MARKS_ROW 6
#define NROWS ((int)(sizeof texts / sizeof texts[0]))

static int fails;

static void expect(int ok, const char *what, int hostile, int y, int x)
{
  if (ok)
    return;
  printf("FAIL: %s at row %d column %d (%s frame)\n", what, y, x,
         hostile ? "hostile" : "exact");
  fflush(stdout);   /* a later read may crash the process */
  fails++;
}

static int frame_before(int hostile)
{
  return hostile ? FRAME_BYTES : 0;
}

/* One row of @len text bytes, the row owner's way. */
static void make_row(STRING *row, const char *text, size_t len, int hostile)
{
  int before = frame_before(hostile);
  size_t total = (size_t)before + len + 2 + (hostile ? FRAME_BYTES : 0);
  unsigned char *area = calloc(1, total);
  size_t k;

  for (k = 0; k < (size_t)before; k++)
    area[k] = ((size_t)before - k) % 2 ? '\\' : '/';
  memcpy(area + before, text, len);
  area[before + len] = LINE_BREAK;
  area[before + len + 1] = 0;
  for (k = before + len + 2; k < total; k++)
    area[k] = '{';
  row->s = area + before;
  row->len = (int)len;
  row->nrc = (int)len + 1;
}

static void free_row(STRING *row, int hostile)
{
  free(row->s - frame_before(hostile));
}

/* The buffer: NROWS rows in an array of exactly NROWS entries; in a hostile
 * frame a stale slot of closers at [-1] and at [NROWS] too. */
static void build(BUFFER *b, int hostile)
{
  int slack = hostile ? 1 : 0;
  int i;
  STRING *rows = calloc(NROWS + 2 * slack, sizeof *rows);

  for (i = 0; i < NROWS; i++)
    make_row(&rows[slack + i], texts[i], strlen(texts[i]), hostile);
  if (hostile)
  {
    make_row(&rows[0], STALE_ROW, strlen(STALE_ROW), hostile);
    make_row(&rows[NROWS + 1], STALE_ROW, strlen(STALE_ROW), hostile);
  }
  memset(b, 0, sizeof *b);
  b->bf = rows + slack;
  b->mxlines = NROWS;
}

static void release(BUFFER *b, int hostile)
{
  int i;

  for (i = 0; i < NROWS; i++)
    free_row(&b->bf[i], hostile);
  if (hostile)
  {
    free_row(&b->bf[-1], hostile);
    free_row(&b->bf[NROWS], hostile);
    free(b->bf - 1);
  }
  else
    free(b->bf);
}

/* The rows the text does not have: above the first, below the last, and far
 * out. */
static void check_missing_row(BUFFER *b, int y, int hostile)
{
  WpeRowUnit u;
  int x, cut = -1;

  expect(!wpe_row_has(b, y), "wpe_row_has of a missing row", hostile, y, 0);
  expect(wpe_row_len(b, y) == 0, "wpe_row_len of a missing row", hostile, y, 0);
  for (x = -1; x <= 3; x++)
  {
    expect(wpe_row_byte(b, y, x) == WPE_ROW_NONE,
           "wpe_row_byte of a missing row", hostile, y, x);
    expect(wpe_row_text(b, y, x)[0] == '\0',
           "wpe_row_text of a missing row", hostile, y, x);
  }
  expect(wpe_row_unit_at(b, y, 0, 0, 8, &u) == 1 && u.kind == WPE_UNIT_END &&
         u.cells == 1 && u.cluster.base == 0,
         "wpe_row_unit_at of a missing row", hostile, y, 0);
  expect(wpe_row_edge(b, y, 3, 8, &cut) == 0 && cut == 0,
         "wpe_row_edge of a missing row", hostile, y, 0);
  expect(wpe_row_nrc(b, y) == 0, "wpe_row_nrc of a missing row", hostile, y, 0);
  expect(wpe_row_cstr(b, y) == NULL, "wpe_row_cstr of a missing row", hostile, y, 0);
  expect(wpe_row_find(b, y, "a") == WPE_ROW_NONE,
         "wpe_row_find in a missing row", hostile, y, 0);
}

/* A row the text has, at the columns around its ends. */
static void check_row(BUFFER *b, int y, int hostile)
{
  int len = (int)strlen(texts[y]), x, n = -1;
  const unsigned char *p;

  expect(wpe_row_has(b, y), "wpe_row_has", hostile, y, 0);
  expect(wpe_row_len(b, y) == len, "wpe_row_len", hostile, y, 0);
  for (x = 0; x < len; x++)
    expect(wpe_row_byte(b, y, x) == (unsigned char)texts[y][x],
           "wpe_row_byte inside the text", hostile, y, x);
  expect(wpe_row_byte(b, y, len) == LINE_BREAK, "the line break", hostile, y, len);
  expect(wpe_row_byte(b, y, len + 1) == 0, "the NUL", hostile, y, len + 1);
  expect(wpe_row_byte(b, y, len + 2) == WPE_ROW_NONE,
         "wpe_row_byte past the NUL", hostile, y, len + 2);
  expect(wpe_row_byte(b, y, len + FRAME_BYTES) == WPE_ROW_NONE,
         "wpe_row_byte far past the NUL", hostile, y, len + FRAME_BYTES);
  expect(wpe_row_byte(b, y, -1) == WPE_ROW_NONE,
         "wpe_row_byte before the row", hostile, y, -1);
  expect(wpe_row_byte(b, y, -FRAME_BYTES) == WPE_ROW_NONE,
         "wpe_row_byte far before the row", hostile, y, -FRAME_BYTES);
  expect(wpe_row_text(b, y, 0) == (const char *)b->bf[y].s, "wpe_row_text start",
         hostile, y, 0);
  expect(wpe_row_text(b, y, len + 1)[0] == '\0', "wpe_row_text at the NUL",
         hostile, y, len + 1);
  expect(wpe_row_text(b, y, len + 2)[0] == '\0', "wpe_row_text past the NUL",
         hostile, y, len + 2);
  expect(wpe_row_text(b, y, -1)[0] == '\0', "wpe_row_text before the row",
         hostile, y, -1);
  p = wpe_row_bytes(b, y, &n);
  expect(p == b->bf[y].s && n == len, "wpe_row_bytes", hostile, y, 0);
  expect(wpe_row_bytes(b, y, NULL) == b->bf[y].s, "wpe_row_bytes without a length",
         hostile, y, 0);
  expect(wpe_row_ends_line(b, y), "wpe_row_ends_line", hostile, y, len);
  expect(wpe_row_nrc(b, y) == len + 1, "wpe_row_nrc", hostile, y, len);
  expect(wpe_row_cstr(b, y) == (const char *)b->bf[y].s, "wpe_row_cstr", hostile, y, 0);
  expect(wpe_row_find(b, y, "\x01zz") == WPE_ROW_NONE,
         "wpe_row_find of a text the row lacks", hostile, y, 0);
  if (len > 0)
    expect(wpe_row_find(b, y, texts[y]) == 0, "wpe_row_find of the row's own text",
           hostile, y, 0);
  if (len > 1)
    expect(wpe_row_find(b, y, texts[y] + 1) == 1, "wpe_row_find of its tail",
           hostile, y, 1);
}

/* A byte that is no character, a cut lead byte and a character that reorders
 * the text are each one unit shown by their value, as the dialogs show them:
 * \xnn in four cells and \uNNNN in six. */
static void check_escapes(BUFFER *b, int hostile)
{
  static const struct { int x, bytes, cells; const char *shown; } want[] = {
    { 1, 1, 4, "\\xff" }, { 3, 1, 4, "\\xa9" }, { 5, 1, 4, "\\x85" },
    { 7, 1, 4, "\\xc3" }, { 9, 3, 6, "\\u202e" }
  };
  WpeRowUnit u;
  size_t i;

  for (i = 0; i < sizeof want / sizeof want[0]; i++)
  {
    wpe_row_unit_at(b, BYTES_ROW, want[i].x, 0, 8, &u);
    expect(u.kind == WPE_UNIT_ESCAPE && u.bytes == want[i].bytes &&
           u.cells == want[i].cells && u.shown.len == want[i].cells &&
           !memcmp(u.shown.text, want[i].shown, (size_t)want[i].cells),
           "wpe_row_unit_at on a byte that is no character", hostile,
           BYTES_ROW, want[i].x);
  }
  wpe_row_unit_at(b, BYTES_ROW, 2, 0, 8, &u);
  expect(u.kind == WPE_UNIT_BYTE && u.ch == 'w' && u.cells == 1,
         "wpe_row_unit_at on a plain letter between them", hostile, BYTES_ROW, 2);
}

/* A letter and the accents typed after it are one unit of one cell, the
 * accents' bytes in it, as the terminal draws them: a name a Mac stored as a
 * letter and an accent is not a column wider than it looks.  A plain letter
 * that no accent follows stays a unit of one byte. */
static void check_marks(BUFFER *b, int hostile)
{
  static const struct { int x, bytes, marks; } want[] = {
    { 0, 3, 1 }, { 3, 5, 2 }
  };
  WpeRowUnit u;
  size_t i;

  for (i = 0; i < sizeof want / sizeof want[0]; i++)
  {
    wpe_row_unit_at(b, MARKS_ROW, want[i].x, 0, 8, &u);
    expect(u.kind == WPE_UNIT_CLUSTER && u.bytes == want[i].bytes &&
           u.cells == 1 && u.cluster.nmarks == want[i].marks,
           "wpe_row_unit_at on a letter with its accents", hostile,
           MARKS_ROW, want[i].x);
  }
  wpe_row_unit_at(b, MARKS_ROW, 8, 0, 8, &u);
  expect(u.kind == WPE_UNIT_BYTE && u.ch == 'a' && u.bytes == 1,
         "wpe_row_unit_at on a plain letter after them", hostile, MARKS_ROW, 8);
}

/* The unit reader: a UTF-8 letter is one unit of two bytes and one cell, a
 * tab is one unit of the cells up to its stop, and a column of the line
 * break is no unit of the text. */
static void check_glyph(BUFFER *b, int hostile)
{
  WpeRowUnit u;
  int nb, cut = -1;

  nb = wpe_row_unit_at(b, 3, 0, 0, 8, &u);
  expect(nb == 2 && u.bytes == 2 && u.cells == 1 && u.kind == WPE_UNIT_CLUSTER &&
         u.cluster.base == 0xE9, "wpe_row_unit_at on a letter", hostile, 3, 0);
  nb = wpe_row_unit_at(b, 3, 3, 3, 8, &u);
  expect(nb == 1 && u.kind == WPE_UNIT_END && u.cluster.base == 0,
         "wpe_row_unit_at at the line break", hostile, 3, 3);
  nb = wpe_row_unit_at(b, 3, -1, 0, 8, &u);
  expect(nb == 1 && u.kind == WPE_UNIT_END && u.cluster.base == 0,
         "wpe_row_unit_at before the row", hostile, 3, -1);
  nb = wpe_row_unit_at(b, 4, 2, 2, 8, &u);
  expect(nb == 1 && u.kind == WPE_UNIT_TAB && u.cells == 6,
         "wpe_row_unit_at on a tab", hostile, 4, 2);
  expect(wpe_row_edge(b, 4, 4, 8, &cut) == 2 && cut == 2,
         "wpe_row_edge inside a tab", hostile, 4, 4);
  expect(wpe_row_edge(b, 4, 9, 8, &cut) == 3 && cut == 0,
         "wpe_row_edge past the row", hostile, 4, 9);
}

/* A copy takes what the row has: a count past the end, a column past the end
 * and a row the text lacks give the bytes of the text and nothing of the
 * frame around it (the frame is '{', and a copy that went past the NUL would
 * show one). */
static void check_copy(BUFFER *b, int hostile)
{
  char dst[2 * FRAME_BYTES];
  int got, k;

  memset(dst, '#', sizeof dst);
  got = wpe_row_copy(b, 0, 1, dst, FRAME_BYTES);
  expect(got == 2 && memcmp(dst, "bc", 2) == 0 && dst[2] == '#',
         "wpe_row_copy with a count past the end", hostile, 0, 1);
  got = wpe_row_copy(b, 2, 0, dst, 3);
  expect(got == 3 && memcmp(dst, "x{y", 3) == 0,
         "wpe_row_copy of the whole row", hostile, 2, 0);
  for (k = 0; k < 2; k++)
    expect(wpe_row_copy(b, 0, 3 + k, dst, FRAME_BYTES) == 0,
           "wpe_row_copy from the end of the row", hostile, 0, 3 + k);
  expect(wpe_row_copy(b, 1, 0, dst, FRAME_BYTES) == 0,
         "wpe_row_copy of an empty row", hostile, 1, 0);
  expect(wpe_row_copy(b, 0, -1, dst, FRAME_BYTES) == 0,
         "wpe_row_copy from before the row", hostile, 0, -1);
  expect(wpe_row_copy(b, NROWS, 0, dst, FRAME_BYTES) == 0,
         "wpe_row_copy of a row below the text", hostile, NROWS, 0);
  expect(wpe_row_copy(b, -1, 0, dst, FRAME_BYTES) == 0,
         "wpe_row_copy of a row above the text", hostile, -1, 0);
  expect(wpe_row_copy(b, 0, 0, dst, 0) == 0 && wpe_row_copy(b, 0, 0, dst, -3) == 0,
         "wpe_row_copy of no bytes", hostile, 0, 0);
}

/* A row that ends in no line break does not end a line. */
static void check_soft_row(BUFFER *b, int hostile)
{
  b->bf[0].s[b->bf[0].len] = 0;
  expect(!wpe_row_ends_line(b, 0), "wpe_row_ends_line of a soft row", hostile, 0, 3);
  b->bf[0].s[b->bf[0].len] = LINE_BREAK;
}

static void run_frame(int hostile)
{
  BUFFER b;
  int y;

  build(&b, hostile);
  check_missing_row(&b, -1, hostile);
  check_missing_row(&b, NROWS, hostile);
  check_missing_row(&b, NROWS + 100, hostile);
  check_missing_row(&b, -100, hostile);
  for (y = 0; y < NROWS; y++)
    check_row(&b, y, hostile);
  check_glyph(&b, hostile);
  check_escapes(&b, hostile);
  check_marks(&b, hostile);
  check_copy(&b, hostile);
  check_soft_row(&b, hostile);
  release(&b, hostile);
}

int main(void)
{
  if (setlocale(LC_CTYPE, "C.UTF-8") == NULL)
  {
    printf("FAIL: the C.UTF-8 locale is missing\n");
    return 1;
  }
  run_frame(1);
  run_frame(0);
  if (fails)
    return 1;
  printf("test_rowread: readers OK in both frames\n");
  return 0;
}
