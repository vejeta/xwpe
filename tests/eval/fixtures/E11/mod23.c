#include "lib.h"

static int mod23_scale(int x)
{
    return x * 23;
}

int mod23_value(int x)
{
    return mod23_scale(x) + 2;
}
