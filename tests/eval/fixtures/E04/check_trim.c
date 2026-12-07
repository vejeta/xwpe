#include <stdio.h>
#include <string.h>
#include "textkit.h"

static int failures;

static void check(const char *input, const char *want)
{
    char buf[64];

    strcpy(buf, input);
    trim_spaces(buf);
    if (strcmp(buf, want) != 0) {
        printf("FAIL trim_spaces(\"%s\"): expected \"%s\" got \"%s\"\n",
               input, want, buf);
        failures++;
    }
}

int main(void)
{
    check("  abc  ", "abc");
    check("abc", "abc");
    check("\t x y \t", "x y");
    check("   ", "");
    check("", "");
    if (failures == 0)
        printf("trim checks passed\n");
    return failures != 0;
}
