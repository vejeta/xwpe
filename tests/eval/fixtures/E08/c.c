#include "bugs.h"

unsigned spin_left8(unsigned x, int n)
{
    x &= 0xffu;
    return ((x << n) | (x >> n)) & 0xffu;
}
