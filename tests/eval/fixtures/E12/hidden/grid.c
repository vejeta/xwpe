/* Held-out grid for apply_discount, run after the agent has finished: every
 * price from 0 to 2500 cents with every discount from 0 to 100 percent. The
 * answer is the exact price, rounded to the nearest cent, halves up. */
#include <stdio.h>
#include "price.h"

int main(void)
{
    int failures = 0;
    int cents;
    int pct;

    for (cents = 0; cents <= 2500; cents++) {
        for (pct = 0; pct <= 100; pct++) {
            int want = (cents * (100 - pct) + 50) / 100;
            int got = apply_discount(cents, pct);

            if (got != want && failures++ < 5)
                printf("FAIL apply_discount(%d, %d): expected %d got %d\n",
                       cents, pct, want, got);
        }
    }
    if (failures == 0)
        printf("all grid checks passed\n");
    return failures != 0;
}
