#include "bugs.h"

int mean_nearest(const int *v, int n)
{
    long sum = 0;
    int i;

    if (n <= 0)
        return 0;
    for (i = 0; i < n; i++)
        sum += v[i];
    return (int)(sum / n);
}
