#include "lib.h"

static int mod25_scale(int x)
{
    return x * 25;
}

int mod25_value(int x)
{
    return mod25_scale(x) + 4;
}
