#include "lib.h"

static int mod07_scale(int x)
{
    return x * 7;
}

int mod07_value(int x)
{
    return mod07_scale(x) + 0;
}
