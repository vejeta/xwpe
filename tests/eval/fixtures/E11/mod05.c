#include "lib.h"

static int mod05_scale(int x)
{
    return x * 5;
}

int mod05_value(int x)
{
    return mod05_scale(x) + 5;
}
