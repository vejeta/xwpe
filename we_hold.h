#ifndef WE_HOLD_H
#define WE_HOLD_H
/*-------------------------------------------------------------------------*\
  <we_hold.h> -- the one owner of waiting while a mouse button is held

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  A loop that follows the pointer while a button is down (a text selection,
  a window drag, a click on a scrollbar track, a menu) asks this owner for
  its next step.  The wait is one wait in the editor's own fd loop, so the
  end request, a child that ended, a timer and a reply are served while the
  button is down, on every display; the screen is the paint owner's loop
  (paints wait meanwhile); and a size or a top-window change ends the hold.

  Invariants the owner keeps:
   I1. Every wait while a button is held is one wpe_fd_poll_held.
   I2. A hold is a WpeLoop: paints that arrive are kept and drawn after it.
   I3. When e_hold_next returns non-zero the desk has the geometry and the
       top window of the turn before.  A resize or a change of the top
       window ends the hold; a caller never recomputes, it stops.
   I4. The owner reads no key.  On X11, Wayland and the GPM console keys
       stay queued for the main reader; on the terminal reports are in-band
       so the one decoder runs, a key ends the hold and is given back whole.
   I5. No hold spins: a turn that found nothing sleeps in the fd loop (with
       nothing registered, for WPE_FD_POLL_MS).  A turn returns without
       sleeping only when it took a pointer event, when a repeat deadline is
       due, or when the hold is over.
\*-------------------------------------------------------------------------*/

#include "we_paint.h"

/* The pace a repeating hold steps at (an arrow button held down). */
#define E_HOLD_REPEAT_MS 50

/* The wait before a repeating hold's first repeat, so a click is one step. */
#define E_HOLD_REPEAT_DELAY_MS 400

typedef enum
{
 E_HOLD_ON_EVENT,       /* a step per pointer event */
 E_HOLD_REPEAT,         /* a step per E_HOLD_REPEAT_MS, whatever the pointer does */
 E_HOLD_EVENT_OR_TICK   /* both: a selection that follows the pointer and
                           scrolls while it rests at the edge */
} EHoldPace;

typedef enum                       /* why e_hold_next returned */
{
 E_HOLD_STEP_FIRST,                /* the hold goes on: the first step */
 E_HOLD_STEP_EVENT,                /* ... the pointer said something */
 E_HOLD_STEP_TICK,                 /* ... the repeat deadline came */
 E_HOLD_STEP_LAST,                 /* ... the button came up and one step is
                                      still the caller's: on a cell no step
                                      has been on, or a click's own when its
                                      release was read first.  The call after
                                      it ends the hold */
 E_HOLD_END_RELEASE,               /* over: the button came up */
 E_HOLD_END_TOP,                   /* over: another window is on top */
 E_HOLD_END_LAID_OUT,              /* over: the desk has a new size */
 E_HOLD_END_LOST,                  /* over: the display is gone */
 E_HOLD_END_KEY                    /* over: a key was typed */
} EHoldWhy;

typedef enum                       /* what a backend's wait reports */
{
 E_HOLD_WAKE_NOTHING,              /* the bound passed, or the loop served
                                      something that was not the pointer */
 E_HOLD_WAKE_POINTER,              /* the pointer state may have changed */
 E_HOLD_WAKE_LAID_OUT,             /* the desk was laid out inside the wait */
 E_HOLD_WAKE_LOST,                 /* the display is gone */
 E_HOLD_WAKE_KEY                   /* a key was typed: the key is not read, it
                                      waits for the reader after the hold */
} EHoldWake;

typedef struct
{
 WpeLoop loop;
 unsigned long top;                /* e_window_top_count() at begin */
 int buttons;                      /* the mask at the last turn */
 EHoldWhy why;
 long tick_due_ms;                 /* monotonic; the next E_HOLD_STEP_TICK */
 int turns;                        /* turns taken so far */
 int (*retrack)(void *ctx);        /* a hold that goes on after a new size: NULL
                                      for one that ends on it */
 void *retrack_ctx;
 int retrack_ok;                   /* what retrack said at the last new size */
 int repeating;                    /* the caller steps E_HOLD_REPEAT */
 int steps;                        /* steps handed to the caller so far */
 long press_ms;                    /* the editor's clock when it read the press */
 long release_ms;                  /* ... when it read the release, -1 if not */
 int press_bit;                    /* the button pressed, as e_mouse.b says it;
                                      0 for a hold no press began */
 int press_x, press_y;             /* the cell it was pressed on */
 int level_lost;                   /* the last level read said the display is gone */
 int step_mask;                    /* the mask of the last step */
 int step_x, step_y;               /* the cell of the last step */
 int release_pending;              /* the first turn found the button up on
                                      another cell: the press was stepped on,
                                      the release's cell is the next step */
 int release_x, release_y;         /* that cell */
 int release_eighths_x, release_eighths_y;   /* ... as the level read gave it */
} EHold;

/* What fk_mouse returns when the display is gone: no button is reported and
   none will ever come, and the hold must not take that for a release. */
#define E_MOUSE_DISPLAY_LOST (-1)

/* What a hold that goes on after a new size does with it: take the geometry
   the desk has now.  Non-zero when the hold can go on, 0 when it cannot (the
   thumb's track is gone) and ends. */
typedef int (*EHoldRetrack)(void *ctx);

void e_hold_begin(EHold *h, const char *what);
void e_hold_begin_retracking(EHold *h, const char *what, EHoldRetrack retrack, void *ctx);
int  e_hold_next(EHold *h, EHoldPace pace);      /* the mask; 0: over */
int  e_hold_step_is_tick(const EHold *h);
int  e_hold_ended_by_release(const EHold *h);
void e_hold_end(EHold *h);
int  e_hold_until_release(const char *what);     /* 1: ended by the release */

/* One step of a followed pointer: the cell it is on, as e_mouse holds it. */
typedef void (*EHoldStep)(void *ctx, int x, int y);

/* The shape of every loop that follows the pointer while the button is down
   (a window moved or resized, a dialog moved, a scrollbar thumb, a text
   selection, a file name carried): one step per turn, then the hold's end. */
EHoldWhy e_hold_follow(const char *what, EHoldPace pace, EHoldStep step, void *ctx);

/* The same for a drag that keeps geometry of its own (a scrollbar thumb's
   track): a new size does not end it, @retrack takes the new geometry and the
   drag goes on, unless @retrack says it cannot. */
EHoldWhy e_hold_follow_retracking(const char *what, EHoldPace pace, EHoldStep step,
                                  EHoldRetrack retrack, void *ctx);

/* The pointer in pixels, as the last level read of the hold gave it (to about
   a pixel; a terminal's cell size is one). */
void e_hold_pointer_pixels(int *px, int *py);
/* The size of a cell in those units (one by one on the terminal). */
void e_hold_cell_pixels(int *w, int *h);
int  e_hold_why_is_desk_change(EHoldWhy why);    /* the desk is not as the hold left it */

/* The backend's wait while a button is held: sleeps in the editor's loop for
   at most @bound_ms (-1: no bound but the timers') and says what woke it.
   One implementation per display (the function-pointer table). */
extern EHoldWake (*fk_u_hold_wait)(int bound_ms);

/* What fk_u_hold_let_go says of the button a press put down. */
typedef enum
{
 E_HOLD_STILL_HELD,                /* no word of its release: ask the pointer */
 E_HOLD_LET_GO_AT,                 /* released, at the place written to g[2], g[3] */
 E_HOLD_LET_GO_SPENT               /* released and already told: the place is
                                      not known any more */
} EHoldLetGo;
/* Where the button was let go, from the release itself and not from where the
   pointer is by the time it is read: a busy editor reads it after the pointer
   has gone on.  @button: as e_mouse.b says it; g as fk_mouse fills it.  NULL
   on a display whose reports arrive in order with the pointer's. */
extern EHoldLetGo (*fk_u_hold_let_go)(int button, int g[]);

#endif /* WE_HOLD_H */
