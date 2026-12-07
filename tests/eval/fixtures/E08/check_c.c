#include <stdio.h>
#include "bugs.h"

static int failures;

static void check(unsigned x, int n, unsigned want)
{
    unsigned got = spin_left8(x, n);

    if (got != want) {
        printf("FAIL spin_left8(0x%02x, %d): expected 0x%02x got 0x%02x\n",
               x, n, want, got);
        failures++;
    }
}

int main(void)
{
    check(0x81, 1, 0x03);
    check(0xf0, 4, 0x0f);
    check(0x12, 0, 0x12);
    check(0x01, 7, 0x80);
    check(0x35, 3, 0xa9);
    if (failures == 0)
        printf("spin_left8 checks passed\n");
    return failures != 0;
}
