#include <stdio.h>
#include "bugs.h"

static int failures;

static void check(const int *v, int n, int want)
{
    int got = mean_nearest(v, n);

    if (got != want) {
        printf("FAIL mean_nearest of %d values: expected %d got %d\n",
               n, want, got);
        failures++;
    }
}

int main(void)
{
    int a[3] = { 1, 2, 2 };
    int b[2] = { 4, 6 };
    int c[4] = { 10, 10, 10, 11 };
    int d[1] = { 7 };

    check(a, 3, 2);
    check(b, 2, 5);
    check(c, 4, 10);
    check(d, 1, 7);
    check(a, 0, 0);
    if (failures == 0)
        printf("mean_nearest checks passed\n");
    return failures != 0;
}
