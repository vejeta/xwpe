/*
 * test_syntax_def.c -- Verify syntax_def parses without errors.
 *
 * Mimics the fscanf loop in WeSyntax.c:WpeSyntaxReadFile() to ensure
 * every entry in syntax_def is well-formed: correct keyword counts,
 * long-operator counts, 5 string fields, 6 config chars, and 3 ints.
 *
 * Returns 0 (pass) if all entries parse, 1 (fail) on any error.
 */

#include <stdio.h>
#include <ctype.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

/*
 * option_word_ok - Judge the word after an entry's three numbers.
 * @word: the word; @is_option: set to 1 when it is an option (name=value),
 * 0 when it is the first word of the next entry.
 * Return: 1 when it is fine, 0 for an option with an unknown name or a value
 * out of range (char-span 0..12, number-separator one byte, line-splice 0
 * or 1).
 */
static int option_word_ok(const char *word, int *is_option)
{
    const char *eq = strchr(word, '=');
    char *end;
    long span;

    *is_option = isalpha((unsigned char)word[0]) && eq != NULL;
    if (!*is_option)
        return 1;
    if (!strncmp(word, "char-span", (size_t)(eq - word)) &&
        eq - word == (long)strlen("char-span")) {
        span = strtol(eq + 1, &end, 10);
        return end != eq + 1 && *end == '\0' && span >= 0 && span <= 12;
    }
    if (!strncmp(word, "number-separator", (size_t)(eq - word)) &&
        eq - word == (long)strlen("number-separator"))
        return strlen(eq + 1) == 1;
    if (!strncmp(word, "line-splice", (size_t)(eq - word)) &&
        eq - word == (long)strlen("line-splice"))
        return !strcmp(eq + 1, "0") || !strcmp(eq + 1, "1");
    return 0;
}

static int parse_syntax_file(const char *path)
{
    FILE *f;
    char tmp[256];
    char held[256];
    int has_held = 0;
    int is_option;
    int entry = 0;
    int i, k, ext_count, kw_count, lo_count;
    char c1, c2, c3, c4, c5, c6;
    int i1, i2, i3;

    f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "FAIL: cannot open %s\n", path);
        return 1;
    }

    while (has_held ? (strcpy(tmp, held), has_held = 0, 1)
                    : fscanf(f, "%255s", tmp) == 1) {
        entry++;
        i = atoi(tmp);

        if (i > 0) {
            ext_count = i;
            for (k = 0; k < ext_count; k++) {
                if (fscanf(f, "%255s", tmp) != 1) {
                    fprintf(stderr, "FAIL: entry %d: cannot read extension %d\n", entry, k);
                    fclose(f);
                    return 1;
                }
            }
        }

        if (fscanf(f, "%d", &kw_count) != 1) {
            fprintf(stderr, "FAIL: entry %d: cannot read keyword count\n", entry);
            fclose(f);
            return 1;
        }
        for (k = 0; k < kw_count; k++) {
            if (fscanf(f, "%255s", tmp) != 1) {
                fprintf(stderr, "FAIL: entry %d: cannot read keyword %d/%d\n", entry, k, kw_count);
                fclose(f);
                return 1;
            }
        }

        if (fscanf(f, "%d", &lo_count) != 1) {
            fprintf(stderr, "FAIL: entry %d: cannot read long-operator count\n", entry);
            fclose(f);
            return 1;
        }
        for (k = 0; k < lo_count; k++) {
            if (fscanf(f, "%255s", tmp) != 1) {
                fprintf(stderr, "FAIL: entry %d: cannot read long-op %d/%d\n", entry, k, lo_count);
                fclose(f);
                return 1;
            }
        }

        for (k = 0; k < 5; k++) {
            if (fscanf(f, "%255s", tmp) != 1) {
                fprintf(stderr, "FAIL: entry %d: cannot read string field %d\n", entry, k);
                fclose(f);
                return 1;
            }
        }

        if (fscanf(f, " %c%c%c%c%c%c", &c1, &c2, &c3, &c4, &c5, &c6) != 6) {
            fprintf(stderr, "FAIL: entry %d: cannot read 6 config chars\n", entry);
            fclose(f);
            return 1;
        }

        if (fscanf(f, "%d%d%d", &i1, &i2, &i3) != 3) {
            fprintf(stderr, "FAIL: entry %d: cannot read 3 config ints\n", entry);
            fclose(f);
            return 1;
        }

        /* Option words (name=value) follow the three numbers; the first
         * word that is not one starts the next entry. */
        while (fscanf(f, "%255s", held) == 1) {
            if (!option_word_ok(held, &is_option)) {
                fprintf(stderr, "FAIL: entry %d: bad option word %s\n", entry, held);
                fclose(f);
                return 1;
            }
            if (!is_option) {
                has_held = 1;
                break;
            }
        }
    }

    fclose(f);

    if (entry == 0) {
        fprintf(stderr, "FAIL: no entries found in %s\n", path);
        return 1;
    }

    printf("PASS: %d entries parsed from %s\n", entry, path);
    return 0;
}

/*
 * shipped_syntax_def - Path of the syntax_def that ships with the sources.
 *
 * make check runs tests in the build directory, which is not the source
 * directory when building out of tree (make distcheck, packagers' VPATH
 * builds).  The test harness exports srcdir for this; without it, the
 * current directory is assumed.
 */
static const char *shipped_syntax_def(char *buf, size_t size)
{
    const char *srcdir = getenv("srcdir");

    if (srcdir == NULL || srcdir[0] == '\0')
        return "syntax_def";
    snprintf(buf, size, "%s/syntax_def", srcdir);
    return buf;
}

int main(int argc, char *argv[])
{
    char buf[4096];
    const char *path;

    if (argc > 1) {
        path = argv[1];
    } else {
        path = shipped_syntax_def(buf, sizeof buf);
    }

    return parse_syntax_file(path);
}
