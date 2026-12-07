#include "lib.h"

static int mod03_scale(int x)
{
    return x * 3;
}

int mod03_value(int x)
{
    return mod03_scale(x) + 3;
}
