/* test_listorder.c -- unit test for the owner of the order of a File Manager
 * list (we_listorder.c).  Always runs; run it under ASan+UBSan+LSan too.
 *
 * What the user sees behind each group:
 *  - a folder of 50,000 files is ordered with a number of comparisons that
 *    grows as n log n, so the list appears at once (a count, not a time);
 *  - the order is the one the one-by-one insertion gave: by name, and by time
 *    or size with the largest first, entries with equal keys in the order the
 *    folder gave them (checked against that insertion on random lists full of
 *    equal keys);
 *  - a list that cannot be ordered is left as it was.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "../we_listorder.h"

static int fails;

static void chk_int(const char *what, long got, long want)
{
  if (got != want)
  {
    printf("FAIL: %s: got %ld want %ld\n", what, got, want);
    fails++;
  }
}

#define BIG 50000
#define SMALL 700
#define ROUNDS 40
#define COMPARES_PER_NAME 20

static unsigned long seed = 12345;

static unsigned next_random(void)
{
  seed = seed * 6364136223846793005UL + 1442695040888963407UL;
  return (unsigned)(seed >> 33);
}

/* The loop the File Manager used: each new name moved past the larger ones. */
static void old_insertion_names(char **list, char **sorted, int n)
{
  int i, k;

  for (i = 0; i < n; i++)
  {
    for (k = i; k > 0 && strcmp(sorted[k - 1], list[i]) > 0; k--)
      sorted[k] = sorted[k - 1];
    sorted[k] = list[i];
  }
}

/* The loop of the time and size orders: the larger number moved first. */
static void old_insertion_rows(const WpeOrderRow *list, WpeOrderRow *sorted, int n)
{
  int i, k;

  for (i = 0; i < n; i++)
  {
    for (k = i; k > 0 && list[i].num > sorted[k - 1].num; k--)
      sorted[k] = sorted[k - 1];
    sorted[k] = list[i];
  }
}

static char *random_name(int alphabet, int length)
{
  char *name = malloc(length + 1);
  int i;

  for (i = 0; i < length; i++)
    name[i] = (char)('a' + next_random() % alphabet);
  name[length] = '\0';
  return name;
}

static void names_match_the_old_loop(void)
{
  int round, i;

  for (round = 0; round < ROUNDS; round++)
  {
    char *list[SMALL], *sorted[SMALL], *mine[SMALL];
    int same = 1;

    for (i = 0; i < SMALL; i++)
      list[i] = random_name(2, 1 + round % 3);   /* few letters: many equal names */
    old_insertion_names(list, sorted, SMALL);
    memcpy(mine, list, sizeof list);
    chk_int("names sorted", wpe_order_names(mine, SMALL), 0);
    for (i = 0; i < SMALL; i++)
      if (mine[i] != sorted[i])
        same = 0;
    chk_int("names: same order as the old loop, equal names in folder order", same, 1);
    for (i = 0; i < SMALL; i++)
      free(list[i]);
  }
}

static void rows_match_the_old_loop(void)
{
  int round, i;

  for (round = 0; round < ROUNDS; round++)
  {
    WpeOrderRow list[SMALL], sorted[SMALL], mine[SMALL];
    int same = 1;

    for (i = 0; i < SMALL; i++)
    {
      list[i].num = (int)(next_random() % (round % 4 + 2)) - 1;   /* ties, a negative one */
      list[i].shown = (char *)&list[i];
      list[i].name = (char *)&list[i] + 1;
    }
    old_insertion_rows(list, sorted, SMALL);
    memcpy(mine, list, sizeof list);
    chk_int("rows sorted", wpe_order_rows(mine, SMALL), 0);
    for (i = 0; i < SMALL; i++)
      if (mine[i].shown != sorted[i].shown || mine[i].name != sorted[i].name)
        same = 0;
    chk_int("rows: same order as the old loop, equal numbers in folder order", same, 1);
  }
}

static int count_cmp(const void *a, const void *b, void *arg)
{
  (void)arg;
  return strcmp(*(char *const *)a, *(char *const *)b);
}

static void fifty_thousand_names_cost_n_log_n(void)
{
  char **list = malloc(BIG * sizeof *list);
  long compares = 0;
  int i, ordered = 1;

  for (i = 0; i < BIG; i++)
    list[i] = random_name(26, 8);
  chk_int("50,000 names sorted",
          wpe_order_sort(list, BIG, sizeof *list, count_cmp, NULL, &compares), 0);
  for (i = 1; i < BIG; i++)
    if (strcmp(list[i - 1], list[i]) > 0)
      ordered = 0;
  chk_int("50,000 names in order", ordered, 1);
  chk_int("comparisons under n times 20", compares < (long)BIG * COMPARES_PER_NAME, 1);
  printf("50,000 names: %ld comparisons (bound %d)\n", compares, BIG * COMPARES_PER_NAME);
  for (i = 0; i < BIG; i++)
    free(list[i]);
  free(list);
}

static void a_list_that_cannot_be_ordered_is_left_alone(void)
{
  char *two[2] = { "b", "a" };

  chk_int("a size no memory can hold is refused",
          wpe_order_sort(two, SIZE_MAX / 2 + 1, 4, count_cmp, NULL, NULL), -1);
  chk_int("the list is as it was (first)", strcmp(two[0], "b"), 0);
  chk_int("the list is as it was (second)", strcmp(two[1], "a"), 0);
  chk_int("an empty list is fine", wpe_order_names(NULL, 0), 0);
  chk_int("a list of one is fine", wpe_order_names(two, 1), 0);
}

int main(void)
{
  names_match_the_old_loop();
  rows_match_the_old_loop();
  fifty_thousand_names_cost_n_log_n();
  a_list_that_cannot_be_ordered_is_left_alone();
  if (fails)
  {
    printf("test_listorder: %d failed\n", fails);
    return 1;
  }
  printf("test_listorder: ok\n");
  return 0;
}
