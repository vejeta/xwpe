#ifndef BUGS_H
#define BUGS_H

/* v limited to the range lo..hi (lo <= hi). */
int bound_span(int v, int lo, int hi);

/* Mean of v[0..n-1] rounded to the nearest integer, halves away from zero
 * (1.5 -> 2, -1.5 -> -2). An empty array has mean 0. */
int mean_nearest(const int *v, int n);

/* Rotate the low 8 bits of x left by n places, 0 <= n <= 7. The result is
 * in 0..255. */
unsigned spin_left8(unsigned x, int n);

#endif
