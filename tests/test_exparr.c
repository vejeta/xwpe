/* test_exparr.c -- the expanding array never gets a block smaller than
   the elements written into it.

   The array keeps its count and element size as ints in its header; their
   product used to be worked out in int, so a large count wrapped to a small
   allocation that later writes overflowed.  These cases ask for sizes whose
   product does not fit and expect a refusal, and check that ordinary growth
   still keeps every element. */

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "Xwpe.h"
#include "WeExpArr.h"
#include "linebuf.h"

static int failures;

static void check(int ok, const char *what)
{
 if (!ok)
 {
  printf("FAIL: %s\n", what);
  failures++;
 }
}

/* A count whose bytes do not fit in the address space is refused, not
   wrapped to a small block. */
static void test_huge_create_is_refused(void)
{
 void *a = WpeExpArrayCreate(INT_MAX, INT_MAX, 1);

 check(a == NULL, "a create of INT_MAX elements of INT_MAX bytes is refused");
 if (a != NULL)
  WpeExpArrayDestroy(a);
}

/* A request just over what an int can address is refused whatever malloc
   would do with it, and a small one still works. */
static void test_area_over_int_range_is_refused(void)
{
 void *big = WpeExpArrayCreate(INT_MAX / 2 + 1, 2, 1);
 void *small = WpeExpArrayCreate(4, 2, 1);

 check(big == NULL, "an element area above INT_MAX bytes is refused");
 if (big != NULL)
  WpeExpArrayDestroy(big);
 check(small != NULL, "a small array is still made");
 if (small != NULL)
  WpeExpArrayDestroy(small);
}

/* Elements added one by one past the first growth all keep their values. */
static void test_growth_keeps_every_element(void)
{
 int *a = (int *)WpeExpArrayCreate(0, sizeof(int), 2);
 int i;

 check(a != NULL, "an empty array of ints is made");
 if (a == NULL)
  return;
 for (i = 0; i < 100; i++)
  WpeExpArrayAdd((void **)&a, &i);
 check(WpeExpArrayGetSize(a) == 100, "100 elements are counted");
 for (i = 0; i < 100; i++)
  check(a[i] == i, "each element keeps its value");
 WpeExpArrayDestroy(a);
}

int main(void)
{
 test_huge_create_is_refused();
 test_area_over_int_range_is_refused();
 test_growth_keeps_every_element();
 if (failures)
  return 1;
 printf("test_exparr: ok\n");
 return 0;
}
