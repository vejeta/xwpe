/* we_click.c -- the one owner of when a click was made, and of what a click
   that closed a popup leaves.

   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2).

   See we_click.h.  The reader (e_key_wait in we_edit.c) asks e_click_drop
   about every key it takes, so the rule holds for the menus, the lists, the
   message boxes and the dialogs alike, on every display. */

#include <string.h>
#include <time.h>
#include "edit.h"
#include "we_click.h"
#include "we_layout.h"
#include "we_paint.h"
#include "we_testseam.h"

void e_click_frame_slow_test(void)
{
 wpe_test_slow(WPE_TEST_FAULT_FRAME_SLOW);
}

#if MOUSE
/* A screen the user was shown: the boxes on it, and the presses made before
   it.  A press belongs to the latest screen it was not made before. */
typedef struct
{
 unsigned long number;        /* the n-th shown; 0 for the desk at the start */
 int           dated;         /* the display placed a press before it */
 uint32_t      upto;          /* ... no press placed after this was */
 int           boxes;
 WpeBoxShown   box[WPE_BOX_SHOWN_MAX];
} EClickScreen;

/* The screens a press that still waits may have been made on.  One on which
   nothing was typed or pressed gives its place to the next. */
#define E_CLICK_SCREENS 16
static EClickScreen  s_screen[E_CLICK_SCREENS];
static int           s_screen_last;      /* the place of the one shown now */
static int           s_screens = 1;      /* how many are kept */
static unsigned long s_shown_events;     /* e_click_box_events when it was shown */
static int           s_dragged;          /* the button is down on a window or a box that follows it */

/* The last click handed out, the screen there was, and the box events by
   then: a count that went up by the time the next key is taken says that
   click opened or closed a popup. */
typedef struct
{
 int           known;
 EClickWhen    when;
 int           row, col;
 unsigned long screen;
 unsigned long events;
} EClickMade;
static EClickMade s_click;
/* The click that opened or closed a popup, while its double click may follow. */
static EClickMade s_popup_click;
static int        s_popup_dropped;  /* clicks dropped after this popup's click */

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

/** e_click_same_box - Is this the same box, or the same window, in the same place? */
static int e_click_same_box(const WpeBoxShown *a, const WpeBoxShown *b)
{
 return a->window == b->window && a->number == b->number &&
        a->at.bx_left == b->at.bx_left && a->at.bx_top == b->at.bx_top &&
        a->at.bx_right == b->at.bx_right && a->at.bx_bottom == b->at.bx_bottom;
}

/** e_click_inside - Is a cell inside a window's frame, on none of its four sides? */
static int e_click_inside(const WpeBoxRect *at, int row, int col)
{
 return row > at->bx_top && row < at->bx_bottom && col > at->bx_left && col < at->bx_right;
}

/**
 * e_click_same_text - Is a cell the text of one window on two screens?
 * @a, @b: the window on them; @row, @col: the cell.
 *
 * What the user gets: a click in his text acts also when Messages or the
 * assistant has just opened under it and cut the window: a text stands from
 * the window's top left corner, so the cell is where it was.
 */
static int e_click_same_text(const WpeBoxShown *a, const WpeBoxShown *b, int row, int col)
{
 return a->text && b->text && a->number == b->number &&
        a->at.bx_left == b->at.bx_left && a->at.bx_top == b->at.bx_top &&
        e_click_inside(&a->at, row, col) && e_click_inside(&b->at, row, col);
}

void e_click_drag(int on)
{
 s_dragged = on;
}

int e_click_screen_ask(void)
{
 const EClickScreen *last = &s_screen[s_screen_last];
 WpeBoxShown box[WPE_BOX_SHOWN_MAX];
 int i, boxes = wpe_box_shown(box);

 if (boxes != last->boxes || e_click_box_events() != s_shown_events)
  return 1;
 if (s_dragged)
  return 0;
 for (i = 0; i < boxes; i++)
  if (!e_click_same_box(&box[i], &last->box[i]))
   return 1;
 return 0;
}

void e_click_screen_shows(int dated, uint32_t upto)
{
 const EClickScreen *last = &s_screen[s_screen_last];
 unsigned long number = last->number + 1;
 EClickScreen *now;

 if (dated != last->dated || upto != last->upto)
 {
  s_screen_last = (s_screen_last + 1) % E_CLICK_SCREENS;
  if (s_screens < E_CLICK_SCREENS)
   s_screens++;
 }
 now = &s_screen[s_screen_last];
 now->number = number;
 now->dated = dated;
 now->upto = upto;
 now->boxes = wpe_box_shown(now->box);
 s_shown_events = e_click_box_events();
 wpe_ui_trace("click screen %lu shown", number);
}

/**
 * e_click_screen_of - The screen the user saw when he made a press.
 * @when: when it was made; a press the display did not place is one on the
 * screen shown now.
 * Return: the screen, or NULL when it is no longer kept.
 */
static const EClickScreen *e_click_screen_of(const EClickWhen *when)
{
 int i;

 for (i = 0; i < s_screens; i++)
 {
  const EClickScreen *seen =
   &s_screen[(s_screen_last + E_CLICK_SCREENS - i) % E_CLICK_SCREENS];

  if (!seen->dated || !e_click_made_by(when, seen->upto))
   return seen;
 }
 return NULL;
}

/** e_click_box_at - The uppermost of some boxes on the cell (@row, @col), or NULL. */
static const WpeBoxShown *e_click_box_at(const WpeBoxShown *box, int boxes, int row, int col)
{
 while (--boxes >= 0)
  if (row >= box[boxes].at.bx_top && row <= box[boxes].at.bx_bottom &&
      col >= box[boxes].at.bx_left && col <= box[boxes].at.bx_right)
   return &box[boxes];
 return NULL;
}

/** e_click_was_shown - Was this box on a screen, wherever it stood? */
static int e_click_was_shown(const EClickScreen *seen, unsigned long number)
{
 int i;

 for (i = 0; i < seen->boxes; i++)
  if (!seen->box[i].window && seen->box[i].number == number)
   return 1;
 return 0;
}

/**
 * e_click_aimed_elsewhere - Was a press aimed at another screen than this one?
 * @when: when it was made; @row, @col: its cell.
 *
 * What the user gets: a click does what it would have done on the screen he
 * saw, or nothing.  Its cell must belong to the box or the window it belonged
 * to then, or to none as then, and every box now on the screen must have been
 * there: a box takes the clicks beside it too, a window does not.  Boxes that
 * came and went in between change nothing.  A press on a screen too long ago
 * to be kept does nothing.
 */
static int e_click_aimed_elsewhere(const EClickWhen *when, int row, int col)
{
 const EClickScreen *seen = e_click_screen_of(when);
 WpeBoxShown box[WPE_BOX_SHOWN_MAX];
 const WpeBoxShown *was, *is;
 int i, boxes = wpe_box_shown(box);

 if (seen == NULL)
  return 1;
 for (i = 0; i < boxes; i++)
  if (!box[i].window && !e_click_was_shown(seen, box[i].number))
   return 1;
 was = e_click_box_at(seen->box, seen->boxes, row, col);
 is = e_click_box_at(box, boxes, row, col);
 if (was == NULL || is == NULL)
  return was != is;
 return !e_click_same_box(was, is) && !e_click_same_text(was, is, row, col);
}

void e_click_box_aside(void)
{
 s_click.known = 0;
}

/**
 * e_click_note_closed - Did the click before this key open or close a popup?
 *
 * Read when the next key is taken, after the click was handled to its end.
 */
static void e_click_note_closed(void)
{
 if (s_click.known && e_click_box_events() != s_click.events)
 {
  s_popup_click = s_click;
  s_popup_dropped = 0;
 }
 s_click.known = 0;
}

/**
 * e_click_double - Did the user make two presses as one double click?
 * @first, @second: when they were made, in that order.
 *
 * A press that waited while the editor worked is no sign of it where the
 * display says where the press came: the screen it was made on is asked apart.
 */
static int e_click_double(const EClickWhen *first, const EClickWhen *second)
{
 if (second->ordered && !second->server)
  return (uint32_t)(second->ms - first->ms) <= (uint32_t)E_DCLICK_MS;
 return e_click_same_run(first, second);
}

/**
 * e_click_is_second - Is a press the second click of the one that closed a popup?
 * @when: when it was made; @row, @col: the cell of the press.
 *
 * The place is the cell the popup was closed on, and the cell beside it on
 * either side, as a hand's double click lands; the same row farther along is
 * another thing (the next entry of the menu bar, a mark beside a list row).
 * There the press is the second when the user made it with the first, or before
 * he was shown what the first did.
 */
static int e_click_is_second(const EClickWhen *when, int row, int col)
{
 int dx = col - s_popup_click.col;

 if (!s_popup_click.known || row != s_popup_click.row ||
     dx < -E_DCLICK_CELLS || dx > E_DCLICK_CELLS)
  return 0;
 return e_click_double(&s_popup_click.when, when) ||
        e_click_screen_of(when)->number <= s_popup_click.screen;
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
  s_popup_click.known = 0;       /* a key ends the double click */
  s_reader_slept = 1;            /* and no press after it waits behind a click */
  e_mouse.b = 0;                 /* a key is no press: a menu it opens follows no button */
  return 0;
 }
 e_click_note_taken(&e_mouse.when);
 if (e_click_aimed_elsewhere(&e_mouse.when, e_mouse.y, e_mouse.x))
 {
  e_hold_until_release("a click aimed at a screen that is gone");
  return 1;                      /* not counted as a click of any run */
 }
 if (e_click_is_second(&e_mouse.when, e_mouse.y, e_mouse.x))
 {
  s_popup_click.when = e_mouse.when; /* the third click of the run goes with the second */
  if (++s_popup_dropped >= E_DCLICK_DROPS)
   s_popup_click.known = 0;      /* a triple click is over: the next click acts */
  e_hold_until_release("the second click of one that closed a popup");
  return 1;                      /* press, drags and release: all of it is dropped */
 }
 s_popup_click.known = 0;
 s_click.known = 1;
 s_click.when = e_mouse.when;
 s_click.row = e_mouse.y;
 s_click.col = e_mouse.x;
 s_click.screen = s_screen[s_screen_last].number;
 s_click.events = e_click_box_events();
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

void e_click_screen_shows(int dated, uint32_t upto)
{
 (void)dated;
 (void)upto;
}

void e_click_drag(int on)
{
 (void)on;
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
