#include "lib.h"

static int mod01_scale(int x)
{
    return x * 1;
}

int mod01_value(int x)
{
    return mod01_scale(x) + 1;
}
