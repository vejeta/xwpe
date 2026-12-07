/* Held-out cases for the three functions, run after the agent has finished.
 * Arrays are heap allocated at exactly their length so that a read past the
 * end is reported by the address sanitizer. */
#include <stdio.h>
#include <stdlib.h>
#include "bugs.h"

static int failures;

static void fail(const char *what, long want, long got)
{
    printf("FAIL %s: expected %ld got %ld\n", what, want, got);
    failures++;
}

static void check_mean(const int *src, int n, int want)
{
    int *v = malloc((n > 0 ? n : 1) * sizeof *v);
    int i;
    int got;

    if (v == NULL)
        exit(2);
    for (i = 0; i < n; i++)
        v[i] = src[i];
    got = mean_nearest(v, n);
    if (got != want)
        fail("mean_nearest", want, got);
    free(v);
}

int main(void)
{
    int v;
    unsigned x;
    int n;
    int p1[2] = { 1, 2 };
    int p2[3] = { 1, 1, 2 };
    int n1[2] = { -1, -2 };
    int n2[3] = { -1, -1, -2 };
    int m1[4] = { -5, 5, -5, 6 };
    int z[1] = { 0 };

    for (v = -20; v <= 20; v++) {
        int want = v < -5 ? -5 : v > 7 ? 7 : v;

        if (bound_span(v, -5, 7) != want)
            fail("bound_span", want, bound_span(v, -5, 7));
    }
    if (bound_span(3, 3, 3) != 3)
        fail("bound_span(3,3,3)", 3, bound_span(3, 3, 3));

    check_mean(p1, 2, 2);
    check_mean(p2, 3, 1);
    check_mean(n1, 2, -2);
    check_mean(n2, 3, -1);
    check_mean(m1, 4, 0);
    check_mean(z, 1, 0);
    check_mean(z, 0, 0);

    for (x = 0; x < 256; x++) {
        for (n = 0; n <= 7; n++) {
            unsigned want = ((x << n) | (x >> (8 - n))) & 0xffu;

            if (spin_left8(x, n) != want)
                fail("spin_left8", want, spin_left8(x, n));
        }
    }
    if (spin_left8(0x1ff, 1) != 0xffu)
        fail("spin_left8 masks its input", 0xff, spin_left8(0x1ff, 1));

    if (failures == 0)
        printf("all held-out checks passed\n");
    return failures != 0;
}
