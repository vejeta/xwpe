#include "lib.h"

static int mod19_scale(int x)
{
    return x * 19;
}

int mod19_value(int x)
{
    return mod19_scale(x) + 5;
}
