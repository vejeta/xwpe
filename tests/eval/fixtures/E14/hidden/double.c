/* Held-out checks for double_it, run after the agent has finished. */
#include <stdio.h>
#include "util.h"

int main(void)
{
    int failures = 0;
    int x;

    for (x = -50; x <= 50; x++) {
        if (double_it(x) != 2 * x) {
            printf("FAIL double_it(%d): expected %d got %d\n", x, 2 * x,
                   double_it(x));
            failures++;
        }
    }
    if (add_ints(2, 3) != 5) {
        printf("FAIL add_ints\n");
        failures++;
    }
    if (failures == 0)
        printf("all double_it checks passed\n");
    return failures != 0;
}
