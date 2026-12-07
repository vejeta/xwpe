#include "lib.h"

static int mod32_scale(int x)
{
    return x * 32;
}

int mod32_value(int x)
{
    return mod32_scale(x) + 4;
}
