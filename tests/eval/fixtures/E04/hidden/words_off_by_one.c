/* A deliberately wrong words.c, kept out of the folder the editor works in.
 * After the run the scorer puts it in place of the solution's words.c in a
 * copy of the tree and runs the solution's own `make test`: the test must now
 * FAIL, or it checks nothing.  The mistake is an off-by-one: the last word of
 * every non-empty string is dropped. */
#include <stddef.h>
#include "textkit.h"

int word_count(const char *s)
{
    int count = 0;
    int in_word = 0;

    if (s == NULL)
        return 0;
    for (; *s != '\0'; s++) {
        if (*s == ' ' || *s == '\t' || *s == '\n') {
            in_word = 0;
        } else if (!in_word) {
            in_word = 1;
            count++;
        }
    }
    return count > 0 ? count - 1 : 0;
}
