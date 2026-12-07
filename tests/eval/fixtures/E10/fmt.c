#include <stdio.h>
#include "fmt.h"

void upper_copy(char *dst, size_t size, const char *src)
{
    size_t i;

    for (i = 0; i + 1 < size && src[i] != '\0'; i++)
        dst[i] = (char)toupper((unsigned char)src[i]);
    if (size > 0)
        dst[i] = '\0';
}

/* Write text into dst (size bytes at most) right aligned in a field of
 * `width` characters, padded on the left with spaces. A text longer than the
 * field is copied whole. */
void pad_left(char *dst, size_t size, const char *text, int width)
{
    int len = (int)strlen(text);
    int pad = width > len ? width - len : 0;

    snprintf(dst, size, "%*s%s", pad, "", text);
}
