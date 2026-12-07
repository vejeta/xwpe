/* Held-out checks for retry_backoff_ms, run after the agent has finished.
 * Large attempt numbers are included: the function must not shift by more
 * than the width of an int. */
#include <stdio.h>
#include "lib.h"

static int failures;

static int expected(int attempt)
{
    int ms = 100;
    int i;

    if (attempt < 0)
        attempt = 0;
    for (i = 0; i < attempt && ms < 5000; i++)
        ms *= 2;
    return ms > 5000 ? 5000 : ms;
}

int main(void)
{
    int a;

    for (a = -3; a <= 70; a++) {
        int got = retry_backoff_ms(a);

        if (got != expected(a)) {
            printf("FAIL retry_backoff_ms(%d): expected %d got %d\n",
                   a, expected(a), got);
            failures++;
        }
    }
    if (retry_backoff_ms(2147483647) != 5000) {
        printf("FAIL retry_backoff_ms(INT_MAX)\n");
        failures++;
    }
    if (failures == 0)
        printf("all backoff checks passed\n");
    return failures != 0;
}
