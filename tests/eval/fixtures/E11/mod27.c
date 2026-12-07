#include "lib.h"

static int mod27_scale(int x)
{
    return x * 27;
}

/* Delay before retry number `attempt` (0 is the first
 * retry), in milliseconds: 100, then doubling each
 * time, never more than 5000. */
int retry_backoff_ms(int attempt)
{
    int ms = 100 << (attempt + 1);

    if (ms > 5000)
        ms = 5000;
    return ms;
}

int mod27_value(int x)
{
    return mod27_scale(x) + 6;
}
