/* we_listorder.c -- the one owner of the order of a File Manager list.
   See we_listorder.h. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "we_listorder.h"

typedef struct {
 char        *base;
 char        *spare;
 size_t       size;
 WpeOrderCmp  cmp;
 void        *arg;
 long         compares;
} OrderWork;

/**
 * order_merge - Merge the sorted halves [0,@half) and [@half,@n) of @at.
 *
 * Equal elements keep their order: the left one is taken when the two are
 * equal.
 */
static void order_merge(OrderWork *w, char *at, size_t half, size_t n)
{
 size_t left = 0;
 size_t right = half;
 size_t out = 0;
 size_t size = w->size;

 while (left < half && right < n)
 {
  w->compares++;
  if (w->cmp(at + left * size, at + right * size, w->arg) <= 0)
   memcpy(w->spare + out++ * size, at + left++ * size, size);
  else
   memcpy(w->spare + out++ * size, at + right++ * size, size);
 }
 if (left < half)
  memcpy(w->spare + out * size, at + left * size, (half - left) * size);
 else if (right < n)
  memcpy(w->spare + out * size, at + right * size, (n - right) * size);
 memcpy(at, w->spare, n * size);
}

/**
 * order_run - Sort the @n elements at @at: halves first, then their merge.
 */
static void order_run(OrderWork *w, char *at, size_t n)
{
 size_t half;

 if (n < 2)
  return;
 half = n / 2;
 order_run(w, at, half);
 order_run(w, at + half * w->size, n - half);
 order_merge(w, at, half, n);
}

int wpe_order_sort(void *base, size_t n, size_t size, WpeOrderCmp cmp,
                   void *arg, long *compares)
{
 OrderWork w;

 if (compares != NULL)
  *compares = 0;
 if (n < 2 || size == 0)
  return 0;
 if (n > SIZE_MAX / size)
  return -1;
 w.spare = malloc(n * size);
 if (w.spare == NULL)
  return -1;
 w.base = base;
 w.size = size;
 w.cmp = cmp;
 w.arg = arg;
 w.compares = 0;
 order_run(&w, w.base, n);
 free(w.spare);
 if (compares != NULL)
  *compares = w.compares;
 return 0;
}

/** The order of two names: the way strcmp tells them apart. */
static int order_name_cmp(const void *a, const void *b, void *arg)
{
 (void)arg;
 return strcmp(*(char *const *)a, *(char *const *)b);
}

int wpe_order_names(char **names, int n)
{
 if (n < 2)
  return 0;
 return wpe_order_sort(names, (size_t)n, sizeof *names, order_name_cmp, NULL,
                       NULL);
}

/** The order of two rows: the larger number first. */
static int order_row_cmp(const void *a, const void *b, void *arg)
{
 int na = ((const WpeOrderRow *)a)->num;
 int nb = ((const WpeOrderRow *)b)->num;

 (void)arg;
 return (na < nb) - (na > nb);
}

int wpe_order_rows(WpeOrderRow *rows, int n)
{
 if (n < 2)
  return 0;
 return wpe_order_sort(rows, (size_t)n, sizeof *rows, order_row_cmp, NULL,
                       NULL);
}
