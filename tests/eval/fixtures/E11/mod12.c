#include "lib.h"

static int mod12_scale(int x)
{
    return x * 12;
}

int mod12_value(int x)
{
    return mod12_scale(x) + 5;
}
