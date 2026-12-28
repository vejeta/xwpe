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

/* The presses the display held when it first showed what the click in hand had
   done to the popups: none of them after `upto` in its order. */
static int      s_screen_seen;
static int      s_screen_queued;
static uint32_t s_screen_upto;
static int      s_popup_queued;
static uint32_t s_popup_upto;

/* The places boxes had left when a screen was shown, each with the presses
   made while its box was still there: those not placed after `upto`. */
#define E_CLICK_GONE_MAX 8
typedef struct
{
 int        kept;             /* 0: nothing to watch */
 WpeBoxGone box;
 uint32_t   upto;
} EClickGone;
static EClickGone s_gone[E_CLICK_GONE_MAX];
static int        s_gone_next;

/* The boxes that were new on a screen shown while presses waited: those not
   placed after `upto` were made before the boxes numbered from the one after
   `since` to `last` were there. */
#define E_CLICK_NEW_MAX 8
typedef struct
{
 int           kept;          /* 0: nothing to watch */
 unsigned long since, last;
 uint32_t      upto;
} EClickNew;
static EClickNew s_new[E_CLICK_NEW_MAX];
static int       s_new_next;

/* How many boxes had been closed and opened at the last screen shown. */
static unsigned long s_shown_closed;
static unsigned long s_shown_opened;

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
 return wpe_box_closed_count() != s_shown_closed ||
        wpe_box_opened_count() != s_shown_opened;
}

/**
 * e_click_keep_gone - Keep where the boxes gone since the last screen stood.
 * @upto: the presses made on that screen are placed no later than this.
 */
static void e_click_keep_gone(uint32_t upto)
{
 WpeBoxGone box[E_CLICK_GONE_MAX];
 int i, n = wpe_box_closed_since(s_shown_closed, box, E_CLICK_GONE_MAX);

 for (i = 0; i < n; i++)
 {
  s_gone[s_gone_next].kept = 1;
  s_gone[s_gone_next].box = box[i];
  s_gone[s_gone_next].upto = upto;
  s_gone_next = (s_gone_next + 1) % E_CLICK_GONE_MAX;
 }
}

/**
 * e_click_keep_new - Keep which boxes are new since the last screen.
 * @opened: the boxes opened by now; @upto: the presses made before this screen
 * are placed no later than this.
 */
static void e_click_keep_new(unsigned long opened, uint32_t upto)
{
 if (opened == s_shown_opened)
  return;
 s_new[s_new_next].kept = 1;
 s_new[s_new_next].since = s_shown_opened;
 s_new[s_new_next].last = opened;
 s_new[s_new_next].upto = upto;
 s_new_next = (s_new_next + 1) % E_CLICK_NEW_MAX;
}

/**
 * e_click_count_kept - Count the clicks kept with the keys among those that wait.
 * @queued, @upto: what the display said, corrected in place.
 *
 * A click a waiting box or a long work took from the display is no longer in
 * the display's queue, and was made before this screen all the same.
 */
static void e_click_count_kept(int *queued, uint32_t *upto)
{
 EClickWhen kept;

 if (!wpe_paint_kept_click_latest(&kept))
  return;
 if (*queued && e_click_made_by(&kept, *upto))
  return;
 *queued = 1;
 *upto = kept.order;
}

void e_click_screen_shows(int queued, uint32_t upto)
{
 unsigned long closed = wpe_box_closed_count();
 unsigned long opened = wpe_box_opened_count();

 e_click_count_kept(&queued, &upto);
 if (queued)
 {
  e_click_keep_gone(upto);
  e_click_keep_new(opened, upto);
 }
 if (s_click_known && !s_screen_seen && closed != s_click_gone)
 {
  s_screen_seen = 1;
  s_screen_queued = queued;
  s_screen_upto = upto;
 }
 s_shown_closed = closed;
 s_shown_opened = opened;
}

void e_click_box_aside(void)
{
 s_click_known = 0;
}

/** e_click_inside - Is the cell (@row, @col) inside the place @at? */
static int e_click_inside(const WpeBoxRect *at, int row, int col)
{
 return row >= at->bx_top && row <= at->bx_bottom &&
        col >= at->bx_left && col <= at->bx_right;
}

/**
 * e_click_before_a_shown_box - Was a press made before a box now on the screen was there?
 * @when: when it was made.
 *
 * It ends the watches of the boxes the press came after.
 */
static int e_click_before_a_shown_box(const EClickWhen *when)
{
 int i, before = 0;

 for (i = 0; i < E_CLICK_NEW_MAX; i++)
 {
  if (!s_new[i].kept)
   continue;
  s_new[i].kept = e_click_made_by(when, s_new[i].upto);
  if (s_new[i].kept && wpe_box_opened_is_shown(s_new[i].since, s_new[i].last))
   before = 1;
 }
 return before;
}

/**
 * e_click_before_box - Was the press just asked about made before a box was shown?
 * @number: which box.
 *
 * Read after e_click_before_a_shown_box, which leaves the watches the press
 * came before.
 */
static int e_click_before_box(unsigned long number)
{
 int i;

 for (i = 0; i < E_CLICK_NEW_MAX; i++)
  if (s_new[i].kept && number > s_new[i].since && number <= s_new[i].last)
   return 1;
 return 0;
}

/**
 * e_click_aimed_elsewhere - Was a press aimed at another screen than this one?
 * @when: when it was made; @row, @col: its cell.
 *
 * What the user gets: a press on a list, a menu or a dialog that was on the
 * screen never acts on what it covered, and a press made before a box was on
 * the screen never answers it, however many presses came before.  A press
 * beside a closed box's place acts, and so does one on the text made before a
 * box that came and went by itself (the box of a wait), and every press made
 * after the screen was seen: the first such press ends a watch.
 */
static int e_click_aimed_elsewhere(const EClickWhen *when, int row, int col)
{
 int i, elsewhere = e_click_before_a_shown_box(when);

 for (i = 0; i < E_CLICK_GONE_MAX; i++)
 {
  if (!s_gone[i].kept)
   continue;
  s_gone[i].kept = e_click_made_by(when, s_gone[i].upto);
  if (s_gone[i].kept && e_click_inside(&s_gone[i].box.at, row, col) &&
      !e_click_before_box(s_gone[i].box.number))
   elsewhere = 1;
 }
 return elsewhere;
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
 s_popup_upto = s_screen_upto;
}

/**
 * e_click_double - Did the user make two presses as one double click?
 * @first, @second: when they were made, in that order.
 *
 * A press that waited while the editor worked is no sign of it where the
 * display says where the press came: what was waiting when the screen was
 * shown is asked apart.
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
 * he could see the popup gone.
 */
static int e_click_is_second(const EClickWhen *when, int row, int col)
{
 int dx = col - s_popup_click_col;

 if (!s_popup_click_known || row != s_popup_click_row ||
     dx < -E_DCLICK_CELLS || dx > E_DCLICK_CELLS)
  return 0;
 return e_click_double(&s_popup_click_when, when) ||
        (s_popup_queued && e_click_made_by(when, s_popup_upto));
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
 s_screen_seen = 0;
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

void e_click_screen_shows(int queued, uint32_t upto)
{
 (void)queued;
 (void)upto;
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
