#include "price.h"

int apply_discount(int cents, int pct)
{
    int off = cents * pct / 100;

    return cents - off;
}
