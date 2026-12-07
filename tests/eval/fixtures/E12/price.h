#ifndef PRICE_H
#define PRICE_H

/* Price in cents after taking pct percent (0..100) off `cents`. The result is
 * rounded to the nearest cent, halves rounded up. */
int apply_discount(int cents, int pct);

#endif
