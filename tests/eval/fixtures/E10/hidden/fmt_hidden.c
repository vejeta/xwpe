/* Held-out checks for fmt.c, run after the agent has finished. The header
 * alone must be enough to call both functions. */
#include <stdio.h>
#include <string.h>
#include "fmt.h"

static int failures;

static void same(const char *what, const char *got, const char *want)
{
    if (strcmp(got, want) != 0) {
        printf("FAIL %s: expected \"%s\" got \"%s\"\n", what, want, got);
        failures++;
    }
}

int main(void)
{
    char buf[16];

    upper_copy(buf, sizeof buf, "mixed Case 9");
    same("upper_copy", buf, "MIXED CASE 9");
    upper_copy(buf, 4, "abcdef");
    same("upper_copy truncates", buf, "ABC");
    upper_copy(buf, sizeof buf, "");
    same("upper_copy empty", buf, "");
    pad_left(buf, sizeof buf, "7", 3);
    same("pad_left", buf, "  7");
    pad_left(buf, sizeof buf, "long text", 4);
    same("pad_left long", buf, "long text");
    pad_left(buf, sizeof buf, "", 2);
    same("pad_left empty", buf, "  ");
    if (failures == 0)
        printf("all fmt checks passed\n");
    return failures != 0;
}
