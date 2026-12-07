#include <string.h>
#include "textkit.h"

char *trim_spaces(char *s)
{
    size_t len;
    size_t lead = 0;

    while (s[lead] == ' ' || s[lead] == '\t')
        lead++;
    if (lead > 0)
        memmove(s, s + lead, strlen(s + lead) + 1);
    len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'))
        s[--len] = '\0';
    return s;
}
