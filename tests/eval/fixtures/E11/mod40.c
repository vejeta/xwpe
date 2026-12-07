#include "lib.h"

static int mod40_scale(int x)
{
    return x * 40;
}

int mod40_value(int x)
{
    return mod40_scale(x) + 5;
}
