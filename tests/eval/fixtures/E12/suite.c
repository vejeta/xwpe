/* The pricing suite: runs every case, prints one line per case, and ends
 * with a line for each case that failed. */
#include <stdio.h>
#include "price.h"

#define BULK_CASES 650

static int failures;

static int expected_cents(int cents, int pct)
{
    return (cents * (100 - pct) + 50) / 100;
}

static void run_case(int number, int cents, int pct, const char *group)
{
    int want = expected_cents(cents, pct);
    int got = apply_discount(cents, pct);

    if (got == want) {
        printf("ok   case %04d apply_discount cents=%6d pct=%3d -> %6d"
               "  [group: %s]\n", number, cents, pct, got, group);
        return;
    }
    failures++;
    printf("FAIL case %04d apply_discount(%d, %d): expected %d got %d\n",
           number, cents, pct, want, got);
}

int main(void)
{
    int i;

    for (i = 0; i < BULK_CASES; i++)
        run_case(i + 1, (i + 1) * 100, i % 14 + 1, "bulk order pricing");
    run_case(BULK_CASES + 1, 1005, 15, "half cent rounding");
    return failures != 0;
}
