#include "lib.h"

static int mod06_scale(int x)
{
    return x * 6;
}

int mod06_value(int x)
{
    return mod06_scale(x) + 6;
}
