#include "lib.h"

static int mod10_scale(int x)
{
    return x * 10;
}

int mod10_value(int x)
{
    return mod10_scale(x) + 3;
}
