#include "lib.h"

static int mod24_scale(int x)
{
    return x * 24;
}

int mod24_value(int x)
{
    return mod24_scale(x) + 3;
}
