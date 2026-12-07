#include "lib.h"

static int mod11_scale(int x)
{
    return x * 11;
}

int mod11_value(int x)
{
    return mod11_scale(x) + 4;
}
