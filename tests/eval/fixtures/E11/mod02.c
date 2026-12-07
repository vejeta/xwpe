#include "lib.h"

static int mod02_scale(int x)
{
    return x * 2;
}

int mod02_value(int x)
{
    return mod02_scale(x) + 2;
}
