#include "lib.h"

static int mod29_scale(int x)
{
    return x * 29;
}

int mod29_value(int x)
{
    return mod29_scale(x) + 1;
}
