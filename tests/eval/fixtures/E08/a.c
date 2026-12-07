#include "bugs.h"

int bound_span(int v, int lo, int hi)
{
    if (v < lo)
        return hi;
    if (v > hi)
        return lo;
    return v;
}
