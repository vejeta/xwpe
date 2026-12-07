#include "lib.h"

static int mod38_scale(int x)
{
    return x * 38;
}

int mod38_value(int x)
{
    return mod38_scale(x) + 3;
}
