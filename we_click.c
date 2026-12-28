/* we_click.c -- the one owner of when a click was made, and of what a click
   that closed a popup leaves.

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
static EClickWhen    s_click_when;
static int           s_click_row;
static int           s_click_col;
static unsigned long s_click_closed;
static unsigned long s_click_gone;    /* the boxes closed by then */

/* The click that closed a popup, while its double click may still follow. */
static int        s_popup_click_known;
static EClickWhen s_popup_click_when;
static int        s_popup_click_row;
static int        s_popup_click_col;
static int        s_popup_dropped;  /* clicks dropped after this popup's click */

/* The presses a display with click times held when it first showed what the
   click in hand had done to the popups: the latest one's time. */
static int      s_screen_asked;
static int      s_screen_queued;
static uint32_t s_screen_latest_ms;
static int      s_popup_queued;
static uint32_t s_popup_latest_ms;

/* Which click a press is waiting behind, for a display with no click times. */
static uint32_t s_click_serial;    /* the clicks numbered so far */
static uint32_t s_click_taken;     /* the one taken and not yet handled, or 0 */
static uint32_t s_click_handled;   /* the last one handled to its end */
static int      s_reader_slept = 1;  /* something typed may have come since */
static int      s_reader_tells;      /* this display's reader says when it sleeps */

/** e_click_now_ms - A monotonic clock of this machine, in milliseconds. */
static long e_click_now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return((long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

void e_click_reader_waits(void)
{
 if (s_click_taken == 0)
  return;
 s_click_handled = s_click_taken;
 s_click_taken = 0;
 s_reader_slept = 0;
}

void e_click_reader_sleeps(void)
{
 s_reader_tells = 1;
 s_reader_slept = 1;
}

/**
 * e_click_note_taken - Complete the record of when a click was made.
 * @when: what the display said, completed in place.
 *
 * A display that gave no time of the press gets the time of this read, and the
 * word which click the press was waiting behind.
 */
static void e_click_note_taken(EClickWhen *when)
{
 if (!when->server)
  when->ms = (uint32_t)e_click_now_ms();
 when->serial = ++s_click_serial;
 when->behind = 0;
 if (s_reader_tells && !s_reader_slept)
  when->behind = s_click_handled;
 s_click_taken = when->serial;
}

/**
 * e_click_box_events - How many boxes were opened or closed so far.
 *
 * A rise while a click was handled says the click opened or closed a popup.
 */
static unsigned long e_click_box_events(void)
{
 return wpe_box_closed_count() + wpe_box_opened_count();
}

int e_click_screen_ask(void)
{
 if (!s_click_known || s_screen_asked || wpe_box_closed_count() == s_click_gone)
  return 0;
 s_screen_asked = 1;
 return 1;
}

void e_click_screen_shows(int queued, uint32_t latest_ms)
{
 s_screen_queued = queued;
 s_screen_latest_ms = latest_ms;
}

void e_click_box_aside(void)
{
 s_click_known = 0;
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
 if (e_click_box_events() == s_click_closed)
  return;
 s_popup_click_known = 1;
 s_popup_dropped = 0;
 s_popup_click_when = s_click_when;
 s_popup_click_row = s_click_row;
 s_popup_click_col = s_click_col;
 s_popup_queued = s_screen_queued;
 s_popup_latest_ms = s_screen_latest_ms;
}

/**
 * e_click_is_second - Is a press the second click of the one that closed a popup?
 * @when: when it was made; @row, @col: the cell of the press.
 *
 * The place is the cell the popup was closed on, and the cell beside it on
 * either side, as a hand's double click lands; the same row farther along is
 * another thing (the next entry of the menu bar, a mark beside a list row).
 * There the press is the second when the user made it with the first, or before
 * he could see the popup gone.
 */
static int e_click_is_second(const EClickWhen *when, int row, int col)
{
 int dx = col - s_popup_click_col;

 if (!s_popup_click_known || row != s_popup_click_row ||
     dx < -E_DCLICK_CELLS || dx > E_DCLICK_CELLS)
  return 0;
 return e_click_same_run(&s_popup_click_when, when) ||
        (s_popup_queued && e_click_made_by(when, s_popup_latest_ms));
}

/**
 * e_click_is_notice - Is a key the reader took only a notice, not a key typed?
 * @c: the key.
 */
static int e_click_is_notice(int c)
{
 return c == 0 || c == WPE_RESIZE || c == WPE_TOP_CHANGED;
}

int e_click_drop(int c)
{
 extern struct mouse e_mouse;

 e_click_note_closed();
 if (c >= 0)
 {
  if (e_click_is_notice(c))
   return 0;                     /* a notice is no key: the double click goes on */
  s_popup_click_known = 0;       /* a key ends the double click */
  s_reader_slept = 1;            /* and no press after it waits behind a click */
  return 0;
 }
 e_click_note_taken(&e_mouse.when);
 if (e_click_is_second(&e_mouse.when, e_mouse.y, e_mouse.x))
 {
  s_popup_click_when = e_mouse.when; /* the third click of the run goes with the second */
  if (++s_popup_dropped >= E_DCLICK_DROPS)
   s_popup_click_known = 0;      /* a triple click is over: the next click acts */
  e_hold_until_release("the second click of one that closed a popup");
  return 1;                      /* press, drags and release: all of it is dropped */
 }
 s_popup_click_known = 0;
 s_click_col = e_mouse.x;
 s_click_known = 1;
 s_click_when = e_mouse.when;
 s_click_row = e_mouse.y;
 s_click_closed = e_click_box_events();
 s_click_gone = wpe_box_closed_count();
 s_screen_asked = 0;
 s_screen_queued = 0;
 return 0;
}
#else
void e_click_reader_waits(void)
{
}

void e_click_reader_sleeps(void)
{
}

int e_click_screen_ask(void)
{
 return 0;
}

void e_click_screen_shows(int queued, uint32_t latest_ms)
{
 (void)queued;
 (void)latest_ms;
}

void e_click_box_aside(void)
{
}

int e_click_drop(int c)
{
 (void)c;
 return 0;
}
#endif
