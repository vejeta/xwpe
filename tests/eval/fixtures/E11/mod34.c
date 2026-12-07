#include "lib.h"

static int mod34_scale(int x)
{
    return x * 34;
}

int mod34_value(int x)
{
    return mod34_scale(x) + 6;
}
