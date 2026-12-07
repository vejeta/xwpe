#include <stdio.h>
#include <string.h>
#include "table.h"

static int failures;

static void check(int index, int code, int square, const char *name)
{
    const struct entry *e = &table[index];

    if (e->code != code || e->square != square || strcmp(e->name, name) != 0) {
        printf("FAIL table[%d]: expected {%d, %d, \"%s\"} got {%d, %d, \"%s\"}\n",
               index, code, square, name, e->code, e->square, e->name);
        failures++;
    }
}

int main(void)
{
    if (table_len != 300) {
        printf("FAIL table_len: expected 300 got %d\n", table_len);
        return 1;
    }
    check(0, 0, 0, "n000");
    check(7, 7, 49, "n007");
    check(120, 120, 14400, "n120");
    check(299, 299, 89401, "n299");
    if (failures == 0)
        printf("table checks passed\n");
    return failures != 0;
}
