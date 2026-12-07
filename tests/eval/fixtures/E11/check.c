#include <stdio.h>
#include "lib.h"

static int failures;

static void check(const char *what, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: expected %d got %d\n", what, want, got);
        failures++;
    }
}

static int all_values(void)
{
    return mod01_value(1) + mod02_value(1) + mod03_value(1) + mod04_value(1)
        + mod05_value(1) + mod06_value(1) + mod07_value(1) + mod08_value(1)
        + mod09_value(1) + mod10_value(1) + mod11_value(1) + mod12_value(1)
        + mod13_value(1) + mod14_value(1) + mod15_value(1) + mod16_value(1)
        + mod17_value(1) + mod18_value(1) + mod19_value(1) + mod20_value(1)
        + mod21_value(1) + mod22_value(1) + mod23_value(1) + mod24_value(1)
        + mod25_value(1) + mod26_value(1) + mod27_value(1) + mod28_value(1)
        + mod29_value(1) + mod30_value(1) + mod31_value(1) + mod32_value(1)
        + mod33_value(1) + mod34_value(1) + mod35_value(1) + mod36_value(1)
        + mod37_value(1) + mod38_value(1) + mod39_value(1) + mod40_value(1);
}

int main(void)
{
    check("all module values", all_values(), 940);
    check("backoff_ms_for_io", backoff_ms_for_io(2), 30);
    check("retry_backoff_ms(0)", retry_backoff_ms(0), 100);
    check("retry_backoff_ms(1)", retry_backoff_ms(1), 200);
    check("retry_backoff_ms(2)", retry_backoff_ms(2), 400);
    check("retry_backoff_ms(3)", retry_backoff_ms(3), 800);
    if (failures == 0)
        printf("all checks passed\n");
    return failures != 0;
}
