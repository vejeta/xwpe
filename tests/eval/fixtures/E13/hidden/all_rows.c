/* Held-out check of all 300 rows, run after the agent has finished. */
#include <stdio.h>
#include <string.h>
#include "table.h"

int main(void)
{
    int failures = 0;
    int i;
    char name[8];

    if (table_len != 300) {
        printf("FAIL table_len: expected 300 got %d\n", table_len);
        return 1;
    }
    for (i = 0; i < 300; i++) {
        snprintf(name, sizeof name, "n%03d", i);
        if (table[i].code != i || table[i].square != i * i
            || strcmp(table[i].name, name) != 0) {
            printf("FAIL table[%d]: expected {%d, %d, \"%s\"} got {%d, %d, \"%s\"}\n",
                   i, i, i * i, name, table[i].code, table[i].square,
                   table[i].name);
            failures++;
        }
    }
    if (failures == 0)
        printf("all rows correct\n");
    return failures != 0;
}
