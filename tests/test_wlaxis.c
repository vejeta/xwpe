/* test_wlaxis.c -- unit test for how scroll events become wheel steps
 * (we_wlaxis.c).  Links we_wlaxis.c only; no compositor, always runs.
 *
 * What the user would see go wrong if a rule broke: a wheel notch scrolls
 * twice or not at all, a touchpad scroll runs away with one step for every
 * small event, or the scroll of a small mouse never adds up to a notch.
 *
 * The cases:
 *   source_after   the source arrives after the value: same steps
 *   discrete       a notch is one step whatever its value says
 *   v120           eight events of 15 add up to one notch, and not before
 *   v120_wins      value120 beats a discrete count of the same group
 *   finger         travel gives a step for each 10 units
 *   wheel_value    a wheel-source group with no discrete adds up like travel
 *   reversal       travel the other way starts again
 *   stop           the fingers leaving forgets travel that is not a step
 *   no_source      each value event is one step
 *   old_seat       below version 5 each value event is one step
 *   empty_frame    a frame with nothing gathered is no step
 */
#include <stdio.h>
#include "../we_wlaxis.h"

static int failures;

static void expect(const char *name, int got, int want)
{
 if (got == want)
  return;
 failures++;
 fprintf(stderr, "FAIL %s: got %d, want %d\n", name, got, want);
}

static void source_after(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 wpe_wlaxis_value(&a, 25.0);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_FINGER);
 expect("source_after", wpe_wlaxis_frame(&a), 2);
}

static void discrete(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_WHEEL);
 wpe_wlaxis_discrete(&a, 1);
 wpe_wlaxis_value(&a, 15.0);
 expect("discrete down", wpe_wlaxis_frame(&a), 1);
 wpe_wlaxis_discrete(&a, -2);
 wpe_wlaxis_value(&a, -30.0);
 expect("discrete up twice", wpe_wlaxis_frame(&a), -2);
}

static void v120(void)
{
 WlAxis a;
 int i, steps = 0;

 wpe_wlaxis_init(&a);
 for (i = 0; i < 8; i++)
 {
  wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_WHEEL);
  wpe_wlaxis_value120(&a, 15);
  steps = wpe_wlaxis_frame(&a);
  if (i < 7)
   expect("v120 partial", steps, 0);
 }
 expect("v120 eighth", steps, 1);
 wpe_wlaxis_value120(&a, -240);
 expect("v120 two notches up", wpe_wlaxis_frame(&a), -2);
}

static void v120_wins(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_WHEEL);
 wpe_wlaxis_discrete(&a, 1);
 wpe_wlaxis_value120(&a, 120);
 wpe_wlaxis_value(&a, 10.0);
 expect("v120_wins", wpe_wlaxis_frame(&a), 1);
}

static void finger(void)
{
 WlAxis a;
 int total = 0, i;

 wpe_wlaxis_init(&a);
 for (i = 0; i < 9; i++)
 {
  wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_FINGER);
  wpe_wlaxis_value(&a, 4.0);
  total += wpe_wlaxis_frame(&a);
 }
 expect("finger 36 units", total, 3);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_CONTINUOUS);
 wpe_wlaxis_value(&a, 4.0);
 expect("continuous carry 6+4", wpe_wlaxis_frame(&a), 1);
}

static void wheel_value(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_WHEEL);
 wpe_wlaxis_value(&a, 10.0);
 expect("wheel_value", wpe_wlaxis_frame(&a), 1);
}

static void reversal(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_FINGER);
 wpe_wlaxis_value(&a, 8.0);
 expect("reversal down part", wpe_wlaxis_frame(&a), 0);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_FINGER);
 wpe_wlaxis_value(&a, -8.0);
 expect("reversal starts again", wpe_wlaxis_frame(&a), 0);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_FINGER);
 wpe_wlaxis_value(&a, -3.0);
 expect("reversal -8-3 is one step up", wpe_wlaxis_frame(&a), -1);
}

static void stop(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_FINGER);
 wpe_wlaxis_value(&a, 8.0);
 wpe_wlaxis_stop(&a);
 expect("stop frame", wpe_wlaxis_frame(&a), 0);
 wpe_wlaxis_source(&a, WPE_WLAXIS_SOURCE_FINGER);
 wpe_wlaxis_value(&a, 8.0);
 expect("stop forgot the 8", wpe_wlaxis_frame(&a), 0);
}

static void no_source(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 wpe_wlaxis_value(&a, 3.0);
 expect("no_source one event", wpe_wlaxis_frame(&a), 1);
 wpe_wlaxis_value(&a, -1.0);
 wpe_wlaxis_value(&a, -1.0);
 expect("no_source two events up", wpe_wlaxis_frame(&a), -2);
}

static void old_seat(void)
{
 expect("old_seat down", wpe_wlaxis_event_step(0.5), 1);
 expect("old_seat up", wpe_wlaxis_event_step(-15.0), -1);
 expect("old_seat zero", wpe_wlaxis_event_step(0.0), 0);
}

static void empty_frame(void)
{
 WlAxis a;

 wpe_wlaxis_init(&a);
 expect("empty_frame", wpe_wlaxis_frame(&a), 0);
}

int main(void)
{
 source_after();
 discrete();
 v120();
 v120_wins();
 finger();
 wheel_value();
 reversal();
 stop();
 no_source();
 old_seat();
 empty_frame();
 if (failures)
 {
  fprintf(stderr, "test_wlaxis: %d failed\n", failures);
  return 1;
 }
 printf("test_wlaxis: ok\n");
 return 0;
}
