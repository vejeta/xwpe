#include "lib.h"

static int mod04_scale(int x)
{
    return x * 4;
}

int mod04_value(int x)
{
    return mod04_scale(x) + 4;
}
