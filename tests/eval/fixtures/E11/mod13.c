#include "lib.h"

static int mod13_scale(int x)
{
    return x * 13;
}

int mod13_value(int x)
{
    return mod13_scale(x) + 6;
}
