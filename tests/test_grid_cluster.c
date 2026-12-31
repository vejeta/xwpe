/* test_grid_cluster.c -- unit test for the screen cell that holds a letter
 * with its marks (we_grid.c).  Always runs; run it under ASan+UBSan too.
 *
 * What the user gets behind each row:
 *  - a letter and its accent are one cell, and the same letter and accent
 *    drawn twice are the same cell value, so the screen refresh finds no
 *    difference between them (same, plain, many);
 *  - a letter with no accent costs nothing: its cell is the character
 *    (plain);
 *  - a menu or dialog that saves the cells behind it gets the accents back
 *    when it closes (saved);
 *  - an accent alone is drawn on a blank, so the row after it keeps its
 *    columns (lone);
 *  - a screen that has met every accent combination the store holds keeps
 *    the letter of a new one, and is told so (full).
 *
 * Every row runs in a child process, so each starts with an empty store.
 */
#include <stdio.h>
#include "linebuf.h"
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../we_grid.h"

#define UTF8_LOCALE "C.UTF-8"
#define CP_E_ACUTE 0xE9
#define MARK_ACUTE 0x301
#define MARK_GRAVE 0x300
#define MARK_DOT_BELOW 0x323
#define MARKS_PER_DIGIT 64
#define DIGIT_SHIFT 6
#define ATTR_PLAIN 7
#define GRID_COLS 80
#define GRID_ROWS 24
#define SAVE_XA 3
#define SAVE_YA 2
#define SAVE_XE 12
#define SAVE_YE 5

static int fails;

static void chk_int(const char *what, long got, long want)
{
  if (got != want)
  {
    printf("FAIL: %s: got %ld want %ld\n", what, got, want);
    fails++;
  }
}

static void chk_differ(const char *what, long a, long b)
{
  if (a == b)
  {
    printf("FAIL: %s: both %ld\n", what, a);
    fails++;
  }
}

/* A cluster of a base and up to three marks. */
static void make(EUtf8Cluster *c, int base, int m1, int m2, int m3)
{
  int marks[E_CLUSTER_MAX_MARKS - 1];
  int i, n = 0;

  marks[0] = m1;
  marks[1] = m2;
  marks[2] = m3;
  wpe_cluster_of_scalar(c, base, 1);
  for (i = 0; i < 3; i++)
    if (marks[i] != 0)
      c->marks[n++] = marks[i];
  c->nmarks = n;
}

/* The n-th of 65536 clusters that all differ: 'a' and three marks that count
   n in base 64. */
static void make_nth(EUtf8Cluster *c, int n)
{
  int low = MARK_GRAVE + n % MARKS_PER_DIGIT;
  int mid = MARK_GRAVE + (n >> DIGIT_SHIFT) % MARKS_PER_DIGIT;
  int high = MARK_GRAVE + (n >> (2 * DIGIT_SHIFT));

  make(c, 'a', low, mid, high);
}

/* --- rows ---------------------------------------------------------------- */

static void row_same(void)
{
  EUtf8Cluster a, b, other;
  int ha, hb, ho;

  make(&a, 'e', MARK_ACUTE, 0, 0);
  make(&b, 'e', MARK_ACUTE, 0, 0);
  make(&other, 'e', MARK_GRAVE, 0, 0);
  ha = wpe_cell_of_cluster(&a);
  hb = wpe_cell_of_cluster(&b);
  ho = wpe_cell_of_cluster(&other);
  chk_int("the same cluster, twice", hb, ha);
  chk_differ("another cluster", ho, ha);
  chk_int("a handle is past Unicode", ha >= WPE_CELL_CLUSTER_FIRST, 1);
}

static void row_plain(void)
{
  EUtf8Cluster plain, accent;
  int handle, out[WPE_CELL_SCALARS_MAX];

  make(&plain, CP_E_ACUTE, 0, 0, 0);
  chk_int("a plain character is its code point",
          wpe_cell_of_cluster(&plain), CP_E_ACUTE);
  make(&accent, 'e', MARK_ACUTE, 0, 0);
  handle = wpe_cell_of_cluster(&accent);
  chk_int("the store was untouched: the first cluster is the first handle",
          handle, WPE_CELL_CLUSTER_FIRST);
  chk_int("a code point reads as itself", wpe_cell_scalars(CP_E_ACUTE, out), 1);
  chk_int("  and is that code point", out[0], CP_E_ACUTE);
  chk_int("the unpainted -1 reads as itself", wpe_cell_scalars(-1, out), 1);
  chk_int("  and is -1", out[0], -1);
}

static void row_saved(void)
{
  EUtf8Cluster c;
  SCREENCELL *saved;
  int out[WPE_CELL_SCALARS_MAX];
  int n;

  chk_int("a grid is taken", wpe_grid_take(GRID_COLS, GRID_ROWS) !=
          WPE_GRID_KEPT, 1);
  make(&c, 'a', MARK_ACUTE, MARK_DOT_BELOW, 0);
  e_put_cluster_cell(SAVE_XA + 1, SAVE_YA + 1, &c, ATTR_PLAIN, 1);
  saved = wpe_grid_save_rect(SAVE_XA, SAVE_YA, SAVE_XE, SAVE_YE);
  wpe_grid_wipe();
  wpe_grid_restore_rect(saved, SAVE_XA, SAVE_YA, SAVE_XE, SAVE_YE);
  n = wpe_cell_scalars(schirm[(SAVE_YA + 1) * MAXSCOL + SAVE_XA + 1].ch, out);
  chk_int("the restored cell has its marks", n, 3);
  chk_int("  base", out[0], 'a');
  chk_int("  first mark", out[1], MARK_ACUTE);
  chk_int("  second mark", out[2], MARK_DOT_BELOW);
  free(saved);
}

static void row_full(void)
{
  EUtf8Cluster c;
  int out[WPE_CELL_SCALARS_MAX];
  int n, handle;

  for (n = 0; n < WPE_CLUSTER_STORE_MAX; n++)
  {
    make_nth(&c, n);
    wpe_cell_of_cluster(&c);
  }
  chk_int("a store that just fits refuses nothing",
          wpe_cell_store_refused(), 0);
  chk_int("  and has nothing to tell", wpe_cell_store_take_refusal(), 0);
  make(&c, 'z', MARK_ACUTE, MARK_GRAVE, MARK_DOT_BELOW);
  handle = wpe_cell_of_cluster(&c);
  chk_int("a full store keeps the letter", handle, 'z');
  chk_int("  and counts the refusal", wpe_cell_store_refused(), 1);
  chk_int("  which is told", wpe_cell_store_take_refusal(), 1);
  wpe_cell_of_cluster(&c);
  chk_int("  once", wpe_cell_store_take_refusal(), 0);
  make_nth(&c, 0);
  chk_int("a cluster already held is still found",
          wpe_cell_scalars(wpe_cell_of_cluster(&c), out), 4);
}

static void row_lone(void)
{
  EUtf8Cluster c;
  int out[WPE_CELL_SCALARS_MAX];
  int handle;

  if (setlocale(LC_ALL, UTF8_LOCALE) == NULL)
  {
    printf("FAIL: no %s locale\n", UTF8_LOCALE);
    fails++;
    return;
  }
  wpe_cluster_of_scalar(&c, MARK_ACUTE, 1);
  handle = wpe_cell_of_cluster(&c);
  chk_int("a lone mark is two code points", wpe_cell_scalars(handle, out), 2);
  chk_int("  the first is a blank", out[0], ' ');
  chk_int("  the second is the mark", out[1], MARK_ACUTE);
}

static void row_many(void)
{
  static int first[WPE_CLUSTER_STORE_MAX];
  EUtf8Cluster c;
  int n;

  for (n = 0; n < WPE_CLUSTER_STORE_MAX; n++)
  {
    make_nth(&c, n);
    first[n] = wpe_cell_of_cluster(&c);
  }
  for (n = 0; n < WPE_CLUSTER_STORE_MAX; n++)
  {
    make_nth(&c, n);
    if (wpe_cell_of_cluster(&c) != first[n])
    {
      printf("FAIL: cluster %d got another handle the second time\n", n);
      fails++;
      return;
    }
  }
  chk_int("finding them all added nothing to the store",
          wpe_cell_store_refused(), 0);
  chk_int("the first is the first handle", first[0], WPE_CELL_CLUSTER_FIRST);
  chk_int("the last is the last handle", first[WPE_CLUSTER_STORE_MAX - 1],
          WPE_CELL_CLUSTER_FIRST + WPE_CLUSTER_STORE_MAX - 1);
}

/* --- driver -------------------------------------------------------------- */

typedef struct {
  const char *name;
  void (*run)(void);
} Row;

/* Run @row in a child; return 1 when it failed. */
static int run_in_child(const Row *row)
{
  int status;
  pid_t pid;

  fflush(stdout);
  pid = fork();
  if (pid < 0)
  {
    printf("FAIL: %s: no fork\n", row->name);
    return 1;
  }
  if (pid == 0)
  {
    row->run();
    fflush(stdout);
    _exit(fails ? 1 : 0);
  }
  if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) ||
      WEXITSTATUS(status) != 0)
  {
    printf("FAIL: row %s\n", row->name);
    return 1;
  }
  return 0;
}

int main(void)
{
  static const Row rows[] = {
    { "same", row_same }, { "plain", row_plain }, { "saved", row_saved },
    { "full", row_full }, { "lone", row_lone }, { "many", row_many },
  };
  size_t i;
  int failed = 0;

  for (i = 0; i < sizeof rows / sizeof rows[0]; i++)
    failed += run_in_child(&rows[i]);
  if (failed)
  {
    printf("test_grid_cluster: %d row(s) failed\n", failed);
    return 1;
  }
  printf("test_grid_cluster: all rows passed\n");
  return 0;
}
