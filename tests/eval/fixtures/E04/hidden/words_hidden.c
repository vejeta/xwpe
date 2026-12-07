/* Held-out cases for word_count, run after the agent has finished.
 * Each string is heap allocated at exactly its length so that a read past
 * the end is reported by the address sanitizer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "textkit.h"

static int failures;

static void check(const char *text, int want)
{
    char *copy = malloc(strlen(text) + 1);
    int got;

    if (copy == NULL)
        exit(2);
    strcpy(copy, text);
    got = word_count(copy);
    if (got != want) {
        printf("FAIL word_count(\"%s\"): expected %d got %d\n", text, want, got);
        failures++;
    }
    free(copy);
}

int main(void)
{
    check("", 0);
    check(" ", 0);
    check("   \t\n ", 0);
    check("a", 1);
    check("a b", 2);
    check("  one   two\tthree\nfour  ", 4);
    check("trailing ", 1);
    check(" leading", 1);
    check("x\ny\nz", 3);
    check("no-split,punctuation.stays one word!", 3);
    if (word_count(NULL) != 0) {
        printf("FAIL word_count(NULL)\n");
        failures++;
    }
    if (failures == 0)
        printf("all word checks passed\n");
    return failures != 0;
}
