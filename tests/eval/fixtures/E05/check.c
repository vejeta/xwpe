#include <stdio.h>
#include "table.h"

static int failures;

static void check(const char *code, int want)
{
    int got = lookup_price(code);

    if (got != want) {
        printf("FAIL lookup_price(%s): expected %d got %d\n", code, want, got);
        failures++;
    }
}

int main(void)
{
    check("K0001", 137);
    check("K0100", 200);
    check("K1500", 700);
    check("K2417", 345);
    check("K3000", 400);
    check("K9999", -1);
    if (failures == 0)
        printf("all price checks passed\n");
    return failures != 0;
}
