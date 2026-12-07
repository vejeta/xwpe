#include "lib.h"

static int mod30_scale(int x)
{
    return x * 30;
}

int mod30_value(int x)
{
    return mod30_scale(x) + 2;
}
