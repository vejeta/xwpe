#include <stdio.h>
#include "bugs.h"

static int failures;

static void check(int v, int lo, int hi, int want)
{
    int got = bound_span(v, lo, hi);

    if (got != want) {
        printf("FAIL bound_span(%d, %d, %d): expected %d got %d\n",
               v, lo, hi, want, got);
        failures++;
    }
}

int main(void)
{
    check(5, 0, 10, 5);
    check(-3, 0, 10, 0);
    check(15, 0, 10, 10);
    check(0, 0, 10, 0);
    check(10, 0, 10, 10);
    if (failures == 0)
        printf("bound_span checks passed\n");
    return failures != 0;
}
