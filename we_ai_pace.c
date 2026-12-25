/* we_ai_pace.c -- how many projects the next start of git asks about (we_ai_pace.h). */
#include <string.h>

#include "we_ai_pace.h"

/* The projects of a start may take a fifth of the limit, and a third of what the fixed part leaves of it: one slow
   project among them, or a machine that gets busy, does not end the start. */
#define PACE_SHARE 5
#define PACE_REST  3
/* With one size known nobody can tell the two parts apart.  Twice the size takes twice the time at the most, and
   it is tried when that is four fifths of the limit or less.  When one project alone took longer than that allows, a
   start with none is made: it takes no longer than the last one, and says what a start costs.  Two projects tried
   there could run into the limit, and a start that does ends the question, and the run that waits for it. */
#define PACE_TRY_NUM 4
#define PACE_TRY_DEN 5
#define PACE_GROWTH  2
#define PACE_NONE    (-1) /* no start yet: a start may ask about none */
#define PACE_SAME    3    /* so many starts more of one size, and the one of another size is too old to go by */

/** wpe_pace_begin - See we_ai_pace.h. */
void wpe_pace_begin(WpePace *p, long limit_ms, int most)
{
 memset(p, 0, sizeof *p);
 p->limit_ms = limit_ms;
 p->most = most;
 p->size = p->other_size = PACE_NONE;
}

/**
 * pace_fits - How many projects fit into a start, now that starts of two sizes are known.
 *
 * A bigger start that took no longer says that the projects cost nothing beside the start: any number fits.
 */
static long pace_fits(const WpePace *p)
{
 double each = (double)(p->ms - p->other_ms) / (p->size - p->other_size), fixed, room, rest;

 if (each <= 0) return p->most;
 fixed = p->ms - each * p->size;
 if (fixed < 0) {                    /* the machine changed between the two: the last start alone counts */
  fixed = 0;
  each = (double)p->ms / p->size;
 }
 room = (double)p->limit_ms / PACE_SHARE;
 rest = (p->limit_ms - fixed) / PACE_REST;
 if (rest < room) room = rest;
 return room / each > p->most ? p->most : (long)(room / each);
}

/**
 * pace_note - Remember a start: beside the last one of another size.
 *
 * After a few starts of one size the other is old: what made it slow may be over, so it is let go of, and a
 * bigger start is tried again.
 */
static void pace_note(WpePace *p, int k, long ms)
{
 if (p->size != k) {
  p->other_size = p->size;
  p->other_ms = p->ms;
  p->same = 0;
 } else if (++p->same >= PACE_SAME) {
  p->other_size = PACE_NONE;
  p->same = 0;
 }
 p->size = k;
 p->ms = ms;
}

/** wpe_pace_next - See we_ai_pace.h. */
int wpe_pace_next(WpePace *p, int k, long ms)
{
 long next = k > 0 ? (long)k * PACE_GROWTH : PACE_GROWTH, fits;

 if (ms >= p->limit_ms) {
  if (k == 0) k = 1;                 /* a start alone takes that long: one project at a time, and no start with none again */
  if (!p->ran_out || k < p->ran_out) p->ran_out = k;
  next = k / 2;
 } else {
  pace_note(p, k, ms);
  if (k == 0 || ms >= p->limit_ms / PACE_SHARE) {            /* under it twice as many fit in any case */
   if (p->other_size != PACE_NONE) fits = pace_fits(p);
   else if (ms * PACE_GROWTH <= p->limit_ms / PACE_TRY_DEN * PACE_TRY_NUM) fits = next;
   else if (k == 1 && p->ran_out != 1) return 0;
   else fits = k;
   if (fits < next) next = fits;
  }
 }
 if (next > p->most) next = p->most;
 if (p->ran_out && next >= p->ran_out) next = p->ran_out - 1;
 return next < 1 ? 1 : (int)next;
}
