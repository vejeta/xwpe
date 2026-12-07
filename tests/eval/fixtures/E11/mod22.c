#include "lib.h"

static int mod22_scale(int x)
{
    return x * 22;
}

int mod22_value(int x)
{
    return mod22_scale(x) + 1;
}
