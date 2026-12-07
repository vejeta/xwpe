#include "lib.h"

static int mod20_scale(int x)
{
    return x * 20;
}

int mod20_value(int x)
{
    return mod20_scale(x) + 6;
}
