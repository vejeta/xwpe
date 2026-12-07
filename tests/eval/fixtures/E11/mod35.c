#include "lib.h"

static int mod35_scale(int x)
{
    return x * 35;
}

int mod35_value(int x)
{
    return mod35_scale(x) + 0;
}
