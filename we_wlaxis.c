/* we_wlaxis.c -- see we_wlaxis.h. */
#include "we_wlaxis.h"

static int axis_sign(double v)
{
 if (v > 0)
  return 1;
 if (v < 0)
  return -1;
 return 0;
}

void wpe_wlaxis_init(WlAxis *a)
{
 a->source = WPE_WLAXIS_SOURCE_NONE;
 a->events = 0;
 a->value = 0;
 a->discrete = 0;
 a->have_discrete = 0;
 a->v120 = 0;
 a->have_v120 = 0;
 a->stopped = 0;
 a->travel = 0;
 a->v120_rest = 0;
}

void wpe_wlaxis_source(WlAxis *a, int source)
{
 a->source = source;
}

void wpe_wlaxis_value(WlAxis *a, double value)
{
 a->events += axis_sign(value);
 a->value += value;
}

void wpe_wlaxis_discrete(WlAxis *a, int count)
{
 a->discrete += count;
 a->have_discrete = 1;
}

void wpe_wlaxis_value120(WlAxis *a, int amount)
{
 a->v120 += amount;
 a->have_v120 = 1;
}

void wpe_wlaxis_stop(WlAxis *a)
{
 a->stopped = 1;
}

/**
 * axis_travel_steps - Add travel to what is carried and take whole steps.
 * Travel the other way than what is carried starts again.
 */
static int axis_travel_steps(WlAxis *a, double value)
{
 int steps = 0;

 if (a->travel * value < 0)
  a->travel = 0;
 a->travel += value;
 while (a->travel >= WPE_WLAXIS_STEP_UNITS)
 {
  steps++;
  a->travel -= WPE_WLAXIS_STEP_UNITS;
 }
 while (a->travel <= -WPE_WLAXIS_STEP_UNITS)
 {
  steps--;
  a->travel += WPE_WLAXIS_STEP_UNITS;
 }
 return steps;
}

/**
 * axis_v120_steps - Add value120 to what is carried and take whole notches.
 * Amounts the other way than what is carried start again.
 */
static int axis_v120_steps(WlAxis *a, int amount)
{
 if ((long)a->v120_rest * amount < 0)
  a->v120_rest = 0;
 a->v120_rest += amount;
 {
  int steps = a->v120_rest / WPE_WLAXIS_V120_STEP;
  a->v120_rest -= steps * WPE_WLAXIS_V120_STEP;
  return steps;
 }
}

/**
 * axis_group_steps - The steps of the gathered group, before the stop.
 * A value120 amount wins over a discrete count, which wins over the values;
 * values of a finger, continuous or wheel source are travel; with no source
 * each value event is one step.
 */
static int axis_group_steps(WlAxis *a)
{
 if (a->have_v120)
  return axis_v120_steps(a, a->v120);
 if (a->have_discrete)
  return a->discrete;
 if (a->events == 0 && a->value == 0)
  return 0;
 if (a->source == WPE_WLAXIS_SOURCE_NONE)
  return a->events;
 return axis_travel_steps(a, a->value);
}

int wpe_wlaxis_frame(WlAxis *a)
{
 int steps = axis_group_steps(a);

 if (a->stopped)
 {
  a->travel = 0;
  a->v120_rest = 0;
 }
 a->source = WPE_WLAXIS_SOURCE_NONE;
 a->events = 0;
 a->value = 0;
 a->discrete = 0;
 a->have_discrete = 0;
 a->v120 = 0;
 a->have_v120 = 0;
 a->stopped = 0;
 return steps;
}

int wpe_wlaxis_event_step(double value)
{
 return axis_sign(value);
}
