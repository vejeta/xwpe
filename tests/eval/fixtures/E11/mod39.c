#include "lib.h"

static int mod39_scale(int x)
{
    return x * 39;
}

int mod39_value(int x)
{
    return mod39_scale(x) + 4;
}
