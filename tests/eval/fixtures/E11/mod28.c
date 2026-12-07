#include "lib.h"

static int mod28_scale(int x)
{
    return x * 28;
}

int mod28_value(int x)
{
    return mod28_scale(x) + 0;
}
