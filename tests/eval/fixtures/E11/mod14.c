#include "lib.h"

static int mod14_scale(int x)
{
    return x * 14;
}

/* The pause between attempts is computed in the timing
 * module; see retry_backoff_ms for the formula. */

int mod14_value(int x)
{
    return mod14_scale(x) + 0;
}
