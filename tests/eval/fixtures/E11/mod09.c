#include "lib.h"

static int mod09_scale(int x)
{
    return x * 9;
}

int mod09_value(int x)
{
    return mod09_scale(x) + 2;
}
