#ifndef WE_CLICK_H
#define WE_CLICK_H
/*-------------------------------------------------------------------------*\
  <we_click.h> -- the one owner of when a click was made, and of what a click
  that closed a popup leaves

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  A click that closes a popup (a menu, a list, a message, a dialog) hands
  the screen back, and the second press of a double click then lands on what
  the popup covered: over a setting it changes the setting, over Ok it closes
  the dialog.  The editor's key reader asks this owner about every key it
  takes; a press that the double-click rule (the same row, the same run of
  clicks) counts as the second click of the click that closed a popup is
  dropped, and a deliberate click later or elsewhere is not.

  Two presses are one run when the user made them together, not when the
  editor got round to reading them: a busy machine reads the second press of a
  double click long after the first.  Where the display says when a button was
  pressed (X11, Wayland) that time decides.  A terminal and the console say
  nothing, so there the time of the read decides, and a press that was already
  waiting when the click before had been handled belongs to its run too.

  And a click is aimed at what the screen showed when it was pressed: a press
  made before a popup had gone from the screen never acts on what the popup
  covered, however long after the click that closed it.
\*-------------------------------------------------------------------------*/

#include <stdint.h>

/* Two presses on the same row closer together than this are one double
   click, the usual desktop interval. */
#define E_DCLICK_MS 500L

/* The second click of a double click lands on the cell of the first or on the
   cell beside it, either side. */
#define E_DCLICK_CELLS 1

/* A double click, and a triple click, are the clicks dropped after the one
   that closed or opened a popup: after this many the next click acts, so
   somebody who clicks steadily on one place is not kept waiting for a pause. */
#define E_DCLICK_DROPS 2

/* When a click was made. */
typedef struct
{
 uint32_t ms;            /* milliseconds of one of the two clocks; it wraps */
 unsigned char server;   /* the display server's clock, else this machine's */
 uint32_t serial;        /* the click's number as the reader took it */
 uint32_t behind;        /* the number of the click it was waiting behind, 0
                            when the reader found nothing typed in between */
} EClickWhen;

/**
 * e_click_stamp - A display's word on when the click it reads was pressed.
 * @when: the click's record.
 * @server_ms: the server's time of the press, 0 when the server gave none
 *             (the owner then takes the time the click is read).
 */
static inline void e_click_stamp(EClickWhen *when, unsigned long server_ms)
{
 when->ms = (uint32_t)server_ms;
 when->server = server_ms != 0;
}

/**
 * e_click_made_by - Was a press made no later than the server's time @ms?
 * @when: the press; @ms: a time of the same server clock, which wraps.
 */
static inline int e_click_made_by(const EClickWhen *when, uint32_t ms)
{
 return when->server && (int32_t)(when->ms - ms) <= 0;
}

/**
 * e_click_same_run - Were two presses made as one double click?
 * @first, @second: when they were made, in that order.
 *
 * Times are compared only when both are of the same clock, and as the
 * difference in 32 bits, so a clock that wraps between them does no harm.
 */
static inline int e_click_same_run(const EClickWhen *first,
                                   const EClickWhen *second)
{
 if (first->server != second->server)
  return 0;
 if (!second->server && second->behind != 0 && second->behind == first->serial)
  return 1;
 return (uint32_t)(second->ms - first->ms) <= (uint32_t)E_DCLICK_MS;
}

/** Is the key the reader just took a press to drop?  @c: the key, negative
    for a click.  Return: 1 to drop it and read on, 0 to hand it out. */
int e_click_drop(int c);

/** The key reader is about to take a key: the click before it, if any, has
    been handled to its end. */
void e_click_reader_waits(void);

/** A reader of a display that gives no click times found nothing typed and
    goes to sleep: what comes after was not waiting.  A display that never
    says so has no press waiting by this rule. */
void e_click_reader_sleeps(void);

/** A display with click times just showed the screen: does the owner want to
    know which presses it already holds?  Return: 1 once, when the click in
    hand has just taken a popup off the screen. */
int e_click_screen_ask(void);

/** The answer: @queued is set when presses are waiting, the latest of them
    made at the server's time @latest_ms.  They were pressed before the user
    could see the screen as it is now. */
void e_click_screen_shows(int queued, uint32_t latest_ms);

/** The click in hand closed a box nobody asked for and goes on to what is
    beside it: it closed no popup, and its double click is a double click
    there. */
void e_click_box_aside(void);
#endif
