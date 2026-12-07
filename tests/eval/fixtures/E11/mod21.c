#include "lib.h"

static int mod21_scale(int x)
{
    return x * 21;
}

int mod21_value(int x)
{
    return mod21_scale(x) + 0;
}
