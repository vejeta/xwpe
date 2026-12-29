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
  nothing, so there the time of the read decides.  A press that was already
  waiting when the click before had been handled belongs to its run too, on
  the console and for a double click on a Messages row; after a popup the
  terminal asks instead whether the press was made before the user was shown
  what the first click did.

  And a click is aimed at what the screen showed when it was pressed.  The
  owner keeps the last screens, each with the editor's windows and the boxes on
  it, and finds the one a press was made on.  The press acts when its cell
  belongs to the same box or window, or to none, on that screen and now, and no
  box is there now that was not there then.  A text window that was only cut or
  grew at its right or its bottom is the same for a cell of its text.  Each time a display shows a screen
  on which boxes or windows have come, gone or moved, it says which was the last press made before that, in the order its
  own presses have: the server's time of the press (X11, Wayland), or the
  press's place in the bytes the terminal sent.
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
 uint32_t order;         /* where the press stands among the display's own:
                            the server's time, or its place in the bytes of
                            the terminal; it wraps */
 unsigned char ordered;  /* the display gave that place */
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
 when->order = when->ms;
 when->ordered = when->server;
}

/**
 * e_click_stamp_place - A terminal's word on where a press came in its bytes.
 * @when: the click's record; @place: the count of bytes before the press.
 */
static inline void e_click_stamp_place(EClickWhen *when, uint32_t place)
{
 when->server = 0;
 when->order = place;
 when->ordered = 1;
}

/**
 * e_click_made_by - Was a press made no later than @upto?
 * @when: the press; @upto: a place in the same display's order, which wraps.
 */
static inline int e_click_made_by(const EClickWhen *when, uint32_t upto)
{
 return when->ordered && (int32_t)(when->order - upto) <= 0;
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

/** A display shows the screen: does the owner want to know which presses were
    made before it?  Return: 1 when a box has come, gone or moved since the
    last screen it was told of. */
int e_click_screen_ask(void);

/** The answer: every press made before the user could see the screen as it is
    now, taken from the display already or not, is placed no later than @upto in
    the display's order.  @dated: 0 when the display has had no press yet. */
void e_click_screen_shows(int dated, uint32_t upto);

/** A window or a dialog follows the pointer while the button is down (@on 1),
    or has stopped (@on 0; the caller then shows the screen once).  The user can
    make no other press meanwhile, so its steps are not asked about one by one:
    the drag keeps up with the pointer on a slow line. */
void e_click_drag(int on);

/** Test seam frame-slow: time passes between the send of a frame and the
    display's word on what was pressed, as on a slow line. */
void e_click_frame_slow_test(void);

/** The click in hand closed a box nobody asked for and goes on to what is
    beside it: it closed no popup, and its double click is a double click
    there. */
void e_click_box_aside(void);
#endif
