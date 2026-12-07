#include "lib.h"

static int mod18_scale(int x)
{
    return x * 18;
}

int mod18_value(int x)
{
    return mod18_scale(x) + 4;
}
