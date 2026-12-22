#ifndef WE_CLICK_H
#define WE_CLICK_H
/*-------------------------------------------------------------------------*\
  <we_click.h> -- the one owner of what a click that closed a popup leaves

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  A click that closes a popup (a menu, a list, a message, a dialog) hands
  the screen back, and the second press of a double click then lands on what
  the popup covered: over a setting it changes the setting, over Ok it closes
  the dialog.  The editor's key reader asks this owner about every key it
  takes; a press that the double-click rule (the same row, within
  E_DCLICK_MS) counts as the second click of the click that closed a popup is
  dropped, and a deliberate click later or elsewhere is not.
\*-------------------------------------------------------------------------*/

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

/** A monotonic clock in milliseconds, for the double click. */
long e_click_now_ms(void);

/** Is the key the reader just took a press to drop?  @c: the key, negative
    for a click.  Return: 1 to drop it and read on, 0 to hand it out. */
int e_click_drop(int c);
#endif
