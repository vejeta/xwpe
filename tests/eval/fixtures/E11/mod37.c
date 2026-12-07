#include "lib.h"

static int mod37_scale(int x)
{
    return x * 37;
}

int mod37_value(int x)
{
    return mod37_scale(x) + 2;
}
