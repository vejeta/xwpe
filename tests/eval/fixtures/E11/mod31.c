#include "lib.h"

static int mod31_scale(int x)
{
    return x * 31;
}

int mod31_value(int x)
{
    return mod31_scale(x) + 3;
}
