#include "lib.h"

static int mod08_scale(int x)
{
    return x * 8;
}

int mod08_value(int x)
{
    return mod08_scale(x) + 1;
}
