#include <string.h>
#include "table.h"

int lookup_price(const char *code)
{
    int i;

    for (i = 0; i < price_table_len; i++)
        if (strcmp(price_table[i].code, code) == 0)
            return price_table[i].cents;
    return -1;
}
