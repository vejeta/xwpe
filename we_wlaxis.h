/* we_wlaxis.h -- the one owner of how the Wayland compositor's scroll events
 * become wheel steps.
 *
 * A compositor describes one scroll as a group of events closed by a frame:
 * the source (wheel, finger, continuous), the axis value, and for a wheel the
 * discrete count (seat version 5) or the value120 amount (version 8).  The
 * events of a group arrive in any order, so they are gathered here and the
 * steps are decided once, at the frame, as the protocol says.
 *
 * What the user gets: a wheel notch scrolls one step however many events the
 * mouse sends for it, a touchpad scroll gives a step for each stretch of
 * travel, and a compositor too old to send frames still scrolls a step for
 * each event.  X11 sends one button press per notch; this is the same
 * meaning.
 *
 * The file calls no libwayland and no editor function, so it builds and is
 * tested without a compositor (tests/test_wlaxis.c).
 */
#ifndef WE_WLAXIS_H
#define WE_WLAXIS_H

/* The axis value of one wheel notch (libinput and weston send 10 per notch). */
#define WPE_WLAXIS_STEP_UNITS 10.0
/* One notch in value120 units (the protocol's own). */
#define WPE_WLAXIS_V120_STEP 120
/* The source values of the protocol (wl_pointer.axis_source). */
#define WPE_WLAXIS_SOURCE_NONE (-1)
#define WPE_WLAXIS_SOURCE_WHEEL 0
#define WPE_WLAXIS_SOURCE_FINGER 1
#define WPE_WLAXIS_SOURCE_CONTINUOUS 2

typedef struct WlAxis
{
 int source;               /* this group's source, or SOURCE_NONE */
 int events;               /* this group's value events, signed (for no source) */
 double value;             /* this group's value total */
 int discrete;             /* this group's discrete count, signed */
 int have_discrete;
 int v120;                 /* this group's value120 total */
 int have_v120;
 int stopped;              /* the fingers left in this group */
 double travel;            /* travel not yet a step, signed */
 int v120_rest;            /* value120 not yet a notch, signed */
} WlAxis;

/** Start with nothing gathered and nothing carried over. */
void wpe_wlaxis_init(WlAxis *a);

/** The source of the group being gathered (axis_source). */
void wpe_wlaxis_source(WlAxis *a, int source);

/** One axis value of the group (axis). */
void wpe_wlaxis_value(WlAxis *a, double value);

/** The discrete count of the group (axis_discrete), signed. */
void wpe_wlaxis_discrete(WlAxis *a, int count);

/** A value120 amount of the group (axis_value120), signed. */
void wpe_wlaxis_value120(WlAxis *a, int amount);

/** The fingers left the pad (axis_stop): travel that is not a step goes. */
void wpe_wlaxis_stop(WlAxis *a);

/**
 * wpe_wlaxis_frame - Close the group and decide its steps.
 * Return: the steps to scroll, positive down and negative up (0 for none);
 * the gathered group is cleared, the carried travel stays.
 */
int wpe_wlaxis_frame(WlAxis *a);

/**
 * wpe_wlaxis_event_step - The steps of one value event from a seat too old
 * to send frames (below version 5): one step in the direction of the value.
 * Return: +1, -1 or 0.
 */
int wpe_wlaxis_event_step(double value);

#endif
