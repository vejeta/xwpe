#ifndef FMT_H
#define FMT_H

#include <stddef.h>

/* Copy src into dst (size bytes at most, always terminated) in capitals. */
void upper_copy(char *dst, size_t size, const char *src);

#endif
