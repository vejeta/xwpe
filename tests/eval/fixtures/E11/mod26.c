#include "lib.h"

static int mod26_scale(int x)
{
    return x * 26;
}

int mod26_value(int x)
{
    return mod26_scale(x) + 5;
}
