/* we_click.c -- the one owner of what a click that closed a popup leaves.

   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2).

   See we_click.h.  The reader (e_key_wait in we_edit.c) asks e_click_drop
   about every key it takes, so the rule holds for the menus, the lists, the
   message boxes and the dialogs alike, on every display. */

#include <time.h>
#include "edit.h"
#include "we_click.h"
#include "we_layout.h"

#if MOUSE
/* The last click handed out: when, on which row, and how many boxes had been
   closed by then.  A count that went up by the time the next key is taken
   says that click closed a popup. */
static int           s_click_known;
static long          s_click_ms;
static int           s_click_row;
static unsigned long s_click_closed;

/* The click that closed a popup, while its double click may still follow. */
static int  s_popup_click_known;
static long s_popup_click_ms;
static int  s_popup_click_row;

long e_click_now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return((long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

/**
 * e_click_note_closed - Did the click before this key close a popup?
 *
 * Read when the next key is taken, after the click was handled to its end.
 */
static void e_click_note_closed(void)
{
 if (!s_click_known)
  return;
 s_click_known = 0;
 if (wpe_box_closed_count() == s_click_closed)
  return;
 s_popup_click_known = 1;
 s_popup_click_ms = s_click_ms;
 s_popup_click_row = s_click_row;
}

/**
 * e_click_is_second - Is a press the second click of the one that closed a popup?
 * @now: the clock; @row: the row of the press.
 */
static int e_click_is_second(long now, int row)
{
 return s_popup_click_known && row == s_popup_click_row &&
        now - s_popup_click_ms <= E_DCLICK_MS;
}

int e_click_drop(int c)
{
 extern struct mouse e_mouse;
 long now;

 e_click_note_closed();
 if (c >= 0)
 {
  s_popup_click_known = 0;       /* a key ends the double click */
  return 0;
 }
 now = e_click_now_ms();
 if (e_click_is_second(now, e_mouse.y))
 {
  s_popup_click_known = 0;       /* a third press starts a new click */
  return 1;
 }
 s_popup_click_known = 0;
 s_click_known = 1;
 s_click_ms = now;
 s_click_row = e_mouse.y;
 s_click_closed = wpe_box_closed_count();
 return 0;
}
#else
long e_click_now_ms(void)
{
 return 0;
}

int e_click_drop(int c)
{
 (void)c;
 return 0;
}
#endif
