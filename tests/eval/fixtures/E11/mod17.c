#include "lib.h"

static int mod17_scale(int x)
{
    return x * 17;
}

int mod17_value(int x)
{
    return mod17_scale(x) + 3;
}
