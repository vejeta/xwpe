#include "lib.h"

static int mod15_scale(int x)
{
    return x * 15;
}

int mod15_value(int x)
{
    return mod15_scale(x) + 1;
}
