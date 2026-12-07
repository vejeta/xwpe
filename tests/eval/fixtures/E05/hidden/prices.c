/* Held-out check of the whole price list, run after the agent has finished.
 *
 * Entry n (1..3000) has code "K%04d" and costs 100 + (n * 37) % 900 cents,
 * except K2417, which costs 345. The list must hold exactly these entries and
 * no others. */
#include <stdio.h>
#include "table.h"

static int failures;

static int expected(int n)
{
    if (n == 2417)
        return 345;
    return 100 + (n * 37) % 900;
}

int main(void)
{
    char code[16];
    int n;

    if (price_table_len != 3000) {
        printf("FAIL price_table_len: expected 3000 got %d\n", price_table_len);
        failures++;
    }
    for (n = 1; n <= 3000; n++) {
        int got;

        snprintf(code, sizeof code, "K%04d", n);
        got = lookup_price(code);
        if (got != expected(n)) {
            printf("FAIL lookup_price(%s): expected %d got %d\n",
                   code, expected(n), got);
            failures++;
        }
    }
    if (lookup_price("K0000") != -1 || lookup_price("K3001") != -1) {
        printf("FAIL unknown SKU is not -1\n");
        failures++;
    }
    if (failures == 0)
        printf("all price list checks passed\n");
    return failures != 0;
}
