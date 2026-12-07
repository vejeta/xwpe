#include "lib.h"

static int mod36_scale(int x)
{
    return x * 36;
}

int mod36_value(int x)
{
    return mod36_scale(x) + 1;
}
