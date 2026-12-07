#include "lib.h"

static int mod16_scale(int x)
{
    return x * 16;
}

int mod16_value(int x)
{
    return mod16_scale(x) + 2;
}
