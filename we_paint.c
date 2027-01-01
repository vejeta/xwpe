/* we_paint.c -- the screen has one owner: who may draw, and when.
   See we_paint.h.

   One depth says how many boxes own the screen; nothing else in the editor
   keeps a flag for it, so a box that opened and closed another box inside
   itself is still the screen's owner afterwards.  Paints asked for while
   the editor is not idle wait in a short queue and are run, in the order
   they were asked for, by the key loop before it waits for the next key:
   the one point that is outside every box, however the user got back. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_paint.h"
#include "we_fdloop.h"
#include "we_fmt.h"        /* a kept notice's text, cut where a character ends */
#include "we_grid.h"       /* wpe_paint_cells, wpe_paint_writes */
#include "keys.h"          /* WPE_TOP_CHANGED: the one code a box throws away */
#include "unixkeys.h"      /* WPE_ESC: the key that stops a wait */
#include "we_testseam.h"   /* the test's paint-refuse fault */
#include "we_traceline.h"  /* the one writer of a trace file */

typedef struct
{
 WpePaintReplay fn;
 void          *data;
 const char    *what;
 int            at_turn;    /* work that reads keys: only the key loop's turn runs it */
 int            needs_text; /* it runs only with a text window on top */
} WpePaintEntry;

/* What a slot of the owner's stack is: a box on the screen, a loop that owns
   the screen without a box, or the read of a key by the box below it. */
typedef enum
{
 PAINT_SLOT_BOX,
 PAINT_SLOT_LOOP,
 PAINT_SLOT_READ
} PaintSlotKind;

/* Who owns the screen innermost, for the decision of wpe_paint_show. */
typedef enum
{
 PAINT_OWNER_NONE,       /* no slot: the user's key loop */
 PAINT_OWNER_BOX,        /* a box drawn on the screen */
 PAINT_OWNER_HIDDEN,     /* a box that is open but not drawn (a menu running
                            its chosen action) */
 PAINT_OWNER_LOOP        /* a loop that reads keys of its own */
} PaintOwner;

/* Where code that asks for work that reads keys is.  The key gate runs the
   work at PAINT_AT_KEY only; the other three name the place it was kept out
   of, in the trace and in the net that looks at boxes. */
typedef enum
{
 PAINT_AT_KEY,           /* the user's own key, or the key loop's turn */
 PAINT_AT_CALLBACK,      /* a callback that started after the innermost slot took the screen */
 PAINT_AT_REPLAY,        /* a paint replay at its own level */
 PAINT_AT_LOOP_WORK      /* the loop's own work between two keys */
} PaintKeyPlace;

/* How many callbacks one run can track for the stray net; deeper ones are
   not tracked (and not counted). */
#define PAINT_CALLBACK_TRACK_MAX 16

static WpePaintDesk  paint_desk;
static int           paint_desk_known = 0;
static int           paint_flush_held = 0;   /* wpe_paint_flush_hold: a step that draws in parts */
static int           paint_flush_owed = 0;   /* the flushes asked for while it was held */
static int           paint_depth = 0;
/* What owns each depth, and whether a box's slot is drawn.  Kept per slot so
   a box opened inside a loop is a box, not the loop. */
static int           paint_slot_kind[WPE_PAINT_DEPTH_MAX + 1];
static int           paint_slot_hidden[WPE_PAINT_DEPTH_MAX + 1];
/* How many callbacks of the loop were running when a loop took its slot. */
static int           paint_slot_callbacks[WPE_PAINT_DEPTH_MAX + 1];
static const char   *paint_slot_what[WPE_PAINT_DEPTH_MAX + 1];
static int           paint_running = 0;
static int           paint_chrome_off = 0;
static int           paint_callbacks = 0;
static WpePaintEntry paint_queue[WPE_PAINT_DEFER_MAX];
static int           paint_queued = 0;
static const char   *paint_lost_what = NULL;
/* The loop's own work that is no callback is running (a nesting count). */
static int           paint_loop_work = 0;
/* The replay now running: the depth and callbacks it began at, so what it
   draws itself is told from what something under it draws. */
static int           paint_replay_active = 0;
static int           paint_replay_depth = 0;
static int           paint_replay_callbacks = 0;
/* The key loop's turn: how many requests for it were kept, how many of them
   the last turn had seen when it ended, and whether a turn is running.  The
   desk pair counts the requests that need no text window, which every key
   loop serves and a display's wait ends for however the desk looks. */
static unsigned long paint_turns_asked = 0;
static unsigned long paint_turns_seen = 0;
static unsigned long paint_turns_desk_asked = 0;
static unsigned long paint_turns_desk_seen = 0;
static int           paint_turn_running = 0;
/* Boxes and loops that took the screen where they should not have: from a
   callback, and from a paint replay.  The net only looks and counts. */
static int           paint_modal_under_callback = 0;
static int           paint_modal_under_replay = 0;
/* The stray net.  Activity is cells written plus terminal bytes sent; the
   owner's own drawing (the layout walk, a box's draw, a replay) is excused,
   and so is what a stray already counted, so one stray is counted once. */
static int           paint_owner_drawing = 0;
static unsigned long paint_owner_start = 0;
static unsigned long paint_activity_excused = 0;
static unsigned long paint_callback_mark[PAINT_CALLBACK_TRACK_MAX];
static int           paint_callback_tracked[PAINT_CALLBACK_TRACK_MAX];
static int           paint_strays = 0;
/* The depth of the read slot of the panel read now waiting, or -1: a display's
   wait at that depth may end for work that needs no text window. */
static int           paint_told_depth = -1;
/* The editor's end: what it runs at, and how many callbacks were running when
   it began, so its own boxes pass the gate and a callback that starts later
   does not open one over them. */
static int           paint_ending = 0;
static int           paint_end_callbacks = 0;
/* Notices kept for the key loop's turn, oldest first, and how many a full
   store refused.  No allocation: the box that reports a lack of memory is the
   first user of the store. */
typedef struct
{
 char text[WPE_PAINT_NOTICE_TEXT];
 int  kind;
} PaintNotice;
static PaintNotice   paint_notices[WPE_PAINT_NOTICE_MAX];
static int           paint_notice_n = 0;
static int           paint_notice_dropped = 0;
/* The clock of the quiet wait: when the owner last saw the user type, and the
   loop's timer that brings it round once the pause is long enough. */
static int64_t       paint_key_ms = 0;
static unsigned long paint_user_events = 0;
/* Whether the key just read came after a full second of silence.  Silence is
   counted by a timer that ticks while a question waits for a key, after it was
   drawn, and that every thing the user does starts again: a process that was
   stopped for a while is owed one tick when it runs again, never the whole of
   its stop. */
static int           paint_key_silent = 0;
static int           paint_came_back = 0;       /* the keyboard came to the window, and no key was read since */
static int           paint_key_came_back = 0;   /* the key just read was the first since then */
static int           paint_quiet_wanted = 0;    /* a question or a box counts its second now */
/* The last key that could answer (a letter or Enter), and the turns of the key
   loop that ran when the last key was read: what a question the user opened
   asks to tell his own key from one still held. */
static int           paint_last_key = 0;
static unsigned long paint_turns_run = 0;         /* the turns of the key loop that ran */
#define PAINT_NO_KEY_YET ((unsigned long)-1)      /* no key was read since the start: nothing opens in a key's turn */
static unsigned long paint_turns_at_key = PAINT_NO_KEY_YET;   /* ... when the last key was read */
/* The key last handed out of the kept queue and its hold, until a box asks:
   a reader of the kept keys gets the hold the key had when it was taken. */
static int           paint_popped_key = 0;
static unsigned long paint_popped_hold = 0;
static int           paint_quiet_ticks = 0;
static int           paint_quiet_need = WPE_PAINT_QUIET_TICKS;   /* ticks that make a second of silence */
static int           paint_quiet_timer = WPE_TIMER_NONE;
static int           paint_drop_text = 0;   /* text keys the last settle dropped */
static int           paint_drop_last_text = 0;   /* the last of them */
static int           paint_notice_timer = WPE_TIMER_NONE;

static void wpe_paint_callback_enter(void);
static void wpe_paint_callback_leave(void);
static void wpe_paint_work_begin(void);
static void wpe_paint_work_end(void);
static int wpe_paint_innermost_slot(void);
static int wpe_paint_in_own_replay(void);
static int wpe_paint_callback_under_slot(int depth);
static int wpe_paint_desk_idle(void);
static int wpe_paint_ask_stream(void);

/* The screen owner's own lines go through the editor's one trace writer. */
#define wpe_paint_trace wpe_ui_trace

/**
 * wpe_ui_trace - Write one line to the file $XWPE_UI_TRACE names.
 * @fmt: printf format of the line, without the newline.
 *
 * A test, or a user chasing a screen that did not change, reads there which
 * box held the screen, which paint waited for it, or which colormap the text
 * was drawn in.  It is written on every build.  Nothing is opened or written
 * when the variable is not set.
 */
void wpe_ui_trace(const char *fmt, ...)
{
 va_list ap;

 va_start(ap, fmt);
 wpe_trace_vline(getenv("XWPE_UI_TRACE"), fmt, ap);
 va_end(ap);
}

/**
 * wpe_paint_trace_say - Write a line the editor said on the status row to
 * the trace.
 * @line: what was said.
 *
 * A test, or a user chasing a "why did it stop", reads there what the
 * editor told about a command it waited for or ended.
 */
void wpe_paint_trace_say(const char *line)
{
 wpe_paint_trace("say %s", line);
}

/* What a trace line calls a box or a paint whose caller gave no name. */
#define WPE_PAINT_UNNAMED "?"

/**
 * wpe_paint_label - The name a trace line gives a box or a paint.
 * @what: the caller's name for it, or NULL.
 *
 * Every line of the trace names what it is about, so a user reading it
 * can tell which box held the screen even when its caller named none.
 */
static const char *wpe_paint_label(const char *what)
{
 if (what)
  return what;
 return WPE_PAINT_UNNAMED;
}

/**
 * wpe_paint_desk_set - Tell the owner how to see the editor's desk.
 * @desk: the hooks, copied.
 *
 * Given once when the editor starts; until then nothing is idle, so a
 * paint asked for that early waits for the key loop instead of drawing on
 * a screen that is not set up.
 */
void wpe_paint_desk_set(const WpePaintDesk *desk)
{
 paint_desk = *desk;
 paint_desk_known = 1;
 wpe_loop_hooks_set(wpe_paint_callback_enter, wpe_paint_callback_leave);
 wpe_loop_work_hooks_set(wpe_paint_work_begin, wpe_paint_work_end);
}

/**
 * wpe_paint_text_on_top - Is a text window on top of the desk, whatever is
 * drawn over it?
 *
 * What the user gets: a key that needs the user to be in a text window (Alt-A
 * O opening the assistant's question) is not refused while he is in one, even
 * when the key's own prefix or menu is on the screen at that moment.
 * Return: non-zero when a text window is the top window.
 */
int wpe_paint_text_on_top(void)
{
 if (!paint_desk_known || !paint_desk.text_on_top)
  return 0;
 return paint_desk.text_on_top();
}

/**
 * wpe_paint_top_count - How often what is on top has changed.
 *
 * The window kind's owner counts every push, pop, raise and reorder.  The
 * screen's owner reads the count around a box's key wait only to put the
 * answer in the trace: while a box owns the screen a build's end is kept
 * behind it, so nothing puts another window on top and the two counts are
 * the same.  A row holds that, and the trace names the run where it stops
 * being true.
 * Return: the count, or 0 when the editor has not given the hook.
 */
static unsigned long wpe_paint_top_count(void)
{
 if (!paint_desk_known || !paint_desk.top_count)
  return 0;
 return paint_desk.top_count();
}

/**
 * wpe_paint_desk_idle - May work that needs no text window run now?
 *
 * True when no box, menu or prefix owns the screen and no command has the
 * terminal (the editor is not inside its nested wait).  The File Manager, a
 * list window and the empty desk have key loops of their own with no text
 * window on top: what the owner keeps for a turn and needs no text for (a
 * notice's box, what follows a build) runs there too, instead of waiting for
 * the user to come back to a text window.
 * Return: non-zero when the desk is idle.
 */
static int wpe_paint_desk_idle(void)
{
 if (paint_depth > 0)
  return 0;
 return wpe_fd_waiting_for() == NULL;
}

/**
 * wpe_paint_idle - May content be drawn now?
 *
 * True when no box, menu or prefix owns the screen, no command has the
 * terminal (the editor is not inside its nested wait), and a text window is
 * on top.  Every painter that draws from outside the user's own keys asks
 * this one question, so a reply, a stop or a line of output never lands
 * under a box, whoever opened it.
 * Return: non-zero when idle.
 */
int wpe_paint_idle(void)
{
 if (!wpe_paint_desk_idle())
  return 0;
 return wpe_paint_text_on_top();
}

/**
 * paint_key_place_name - What a trace line calls a place work was kept out of.
 * @where: the place.
 */
static const char *paint_key_place_name(PaintKeyPlace where)
{
 if (where == PAINT_AT_CALLBACK)
  return "a callback";
 if (where == PAINT_AT_REPLAY)
  return "a paint replay";
 if (where == PAINT_AT_LOOP_WORK)
  return "loop work";
 return "a key";
}

/**
 * paint_key_work_where - Where the code asking for work that reads keys is.
 *
 * One answer for the key gate and for the net that looks at boxes, so the two
 * can never disagree about the same box.  In this order: the editor's end (its
 * own box and the save questions it opens are the user's last keys, and only a
 * callback that started after the end did is kept out), a callback that
 * started after the innermost slot took the screen, a paint replay at its own
 * level, and the loop's own work between two keys.  Anything else is the
 * handling of the user's own key, the turn included.
 * Return: the place.
 */
static PaintKeyPlace paint_key_work_where(void)
{
 int depth = wpe_paint_innermost_slot();

 if (paint_ending)
 {
  if (paint_callbacks <= paint_end_callbacks)
   return PAINT_AT_KEY;
  return PAINT_AT_CALLBACK;
 }
 if (wpe_paint_callback_under_slot(depth))
  return PAINT_AT_CALLBACK;
 if (wpe_paint_in_own_replay())
  return PAINT_AT_REPLAY;
 if (paint_loop_work > 0)
  return PAINT_AT_LOOP_WORK;
 return PAINT_AT_KEY;
}

/**
 * wpe_paint_modal_stray_look - Note a box or a loop that takes the screen
 * where work that reads keys must not start.
 * @what: names the box in the trace.
 *
 * Work that reads keys starts from the user's own key or from the key loop's
 * turn.  One that starts inside a callback, or inside a paint replay that is
 * not the turn's, is the defect a tooltip opened by a language server's
 * answer was: the user then sees the descriptor stop being read while the box
 * is up, and a box opened by the loop's own work takes keys nobody meant for
 * it.  This only looks: the trace says `modal under a callback`, `modal under
 * a paint replay` or `modal under loop work`, and the counts let a test hold
 * that none came.  The editor's own end is none of them.
 * Called before the slot is taken, so the enclosing slot is the innermost.
 */
static void wpe_paint_modal_stray_look(const char *what)
{
 PaintKeyPlace where = paint_key_work_where();

 if (where == PAINT_AT_CALLBACK)
 {
  paint_modal_under_callback++;
  wpe_paint_trace("modal under a callback %s", wpe_paint_label(what));
  return;
 }
 if (where == PAINT_AT_REPLAY)
 {
  paint_modal_under_replay++;
  wpe_paint_trace("modal under a paint replay %s", wpe_paint_label(what));
  return;
 }
 if (where == PAINT_AT_LOOP_WORK)
  wpe_paint_trace("modal under loop work %s", wpe_paint_label(what));
}

/**
 * wpe_paint_modal_under_callback_count - How many boxes opened inside a callback.
 */
int wpe_paint_modal_under_callback_count(void)
{
 return paint_modal_under_callback;
}

/**
 * wpe_paint_modal_under_replay_count - How many boxes a paint replay opened.
 */
int wpe_paint_modal_under_replay_count(void)
{
 return paint_modal_under_replay;
}

/* ---- work that reads keys: the gate ---- */

/**
 * wpe_paint_key_work_may - May work that reads keys start here? (we_paint.h)
 */
int wpe_paint_key_work_may(void)
{
 return paint_key_work_where() == PAINT_AT_KEY;
}

/**
 * wpe_paint_key_work - The key gate: run work that reads keys, or keep it out
 * (we_paint.h).
 */
WpeKeyWork wpe_paint_key_work(WpePaintReplay fn, void *data, const char *what)
{
 PaintKeyPlace where = paint_key_work_where();

 if (!fn)
  return WPE_KEY_WORK_REFUSED;
 if (where != PAINT_AT_KEY)
 {
  wpe_paint_trace("key work kept out %s (%s)", wpe_paint_label(what),
                  paint_key_place_name(where));
  return WPE_KEY_WORK_REFUSED;
 }
 fn(data);
 return WPE_KEY_WORK_RAN;
}

/**
 * wpe_paint_end_work - The editor's last work: run it now (we_paint.h).
 */
int wpe_paint_end_work(WpePaintReplay fn, void *data, const char *what)
{
 if (!fn || paint_ending)
  return 0;
 paint_ending = 1;
 paint_end_callbacks = paint_callbacks;
 wpe_paint_trace("editor ends %s", wpe_paint_label(what));
 fn(data);
 /* The work does not return: it asks the last questions and leaves.  One that
    does return has not ended the editor, so boxes may open again. */
 paint_ending = 0;
 return 1;
}

/**
 * wpe_paint_ending - Is the editor's end under way?
 */
int wpe_paint_ending(void)
{
 return paint_ending;
}

/* ---- the notices kept for the key loop's turn ---- */

/**
 * paint_key_seen - The owner saw the user type: the quiet wait starts again.
 *
 * A notice is a box the user did not ask for, and a box drops what was typed
 * before it and swallows every key that is not its answer, so a burst typed as
 * the notice arrives would be lost to it.  Every key counts, a box's own
 * answer included: a second notice opens only after a pause, so a doubled
 * Return does not dismiss a box nobody read.  One more click where he clicked a
 * key of the bottom row is no new thing he does: a double click on the key that
 * opens a question opens it as one click does.
 * @c: the key, negative for a click.
 */
static void paint_key_seen(int c)
{
 paint_key_ms = wpe_clock_ms();
 if (c < 0 && paint_desk_known && paint_desk.click_is_again && paint_desk.click_is_again())
  return;
 paint_user_events++;
}

/**
 * paint_key_is_text - Is this key a character of text (a letter, a digit, a sign)?
 * @c: the key.
 */
static int paint_key_is_text(int c)
{
 return c >= ' ' && c != 0x7f && c < WPE_KEY_BASE;
}

/**
 * paint_key_can_answer - Could a question take this key as its answer?
 * @c: the key.
 *
 * Text and Enter.  A click, a wheel step and a key that moves in a box (an
 * arrow, a page key, Tab) answer nothing.
 */
static int paint_key_can_answer(int c)
{
 return paint_key_is_text(c) || c == WPE_CR || c == WPE_WR;
}

/** paint_key_only_moves - An arrow, a page key, Home, End, Tab, the wheel or a click: he reads the question with it. */
static int paint_key_only_moves(int c)
{
 return c < 0 || c == CUP || c == CDO || c == CLE || c == CRI || c == BUP || c == BDO || c == POS1 || c == ENDE ||
        c == WPE_TAB || c == WPE_SCROLL_UP || c == WPE_SCROLL_DOWN;
}

/**
 * paint_key_noted - The user did this thing (a key read, or dropped): note it.
 * @c: the key.
 * @reads: whether a reader took it, and so asks whether it came after silence.
 *
 * A terminal cannot tell a held key from a new press, nor a press typed at the
 * instant a question is drawn from one typed after reading it.  The silence of
 * a question is counted in ticks of a timer that runs only while the question
 * waits for a key, after it was drawn; every press, whatever it is, a key
 * dropped as the question opened and a wheel step included, starts it again.
 * A key came after silence when the question counted WPE_PAINT_QUIET_TICKS
 * ticks before it.
 */
static void paint_key_noted(int c, int reads)
{
 int silent = (paint_quiet_ticks >= paint_quiet_need);

 if (reads) {
  paint_key_silent = silent;
  paint_key_came_back = paint_came_back;
  paint_came_back = 0;
  paint_turns_at_key = paint_turns_run;
 }
 if (paint_key_can_answer(c))
  paint_last_key = c;
 /* Once the second has passed, a key that only moves (an arrow, a page key, Tab,
    the wheel) does not start it again: that is how a long diff is read.  Any
    other key does, a Ctrl letter too, which may be the first half of a key from
    another editor (Ctrl-Q Y); before the second has passed, every key does. */
 if (!silent || !paint_key_only_moves(c))
  paint_quiet_ticks = 0;
 paint_key_seen(c);
}

/**
 * wpe_paint_key_answers_at_once - Does this key answer a question that was opened for him with no wait?
 * @c: what the reader returned.
 *
 * What the user gets: Esc and a click answer at once, always (a click is a
 * negative code; a new size, nothing and a change of the window on top are no
 * key at all); the box's reader adds Alt with a letter, which the key table
 * names.  Every other key waits for the silence.
 * Return: 1 when it answers at once.
 */
int wpe_paint_key_answers_at_once(int c)
{
 return c <= 0 || c == WPE_ESC || c == WPE_RESIZE || c == WPE_TOP_CHANGED;
}

/**
 * wpe_paint_key_after_silence - Did the key just read come after a full second of the open question?
 *
 * What the user gets: a question can take a plain key as its answer only from
 * a user who had it on the screen for a second with no key at all, so a held
 * key, a double press, a key typed as it was drawn and a busy editor never
 * answer it unread.
 */
int wpe_paint_key_after_silence(void)
{
 return paint_key_silent;
}

/**
 * wpe_paint_opens_in_key_turn - Does a box opening now answer the key just read?
 *
 * What the user gets: a question the program opens in the very turn of the
 * key loop that took his own key (a menu row, F9 with nothing to wait for)
 * answers him at once; one that comes in a later turn (a build's end, a
 * reply, a stop) is held back until he stops typing.  It is a fact of the
 * loop, not a time: a slow machine does not change it.
 * Return: 1 when no turn of the key loop ran since the last key was read.
 */
int wpe_paint_opens_in_key_turn(void)
{
 return paint_turns_run == paint_turns_at_key;
}

static void paint_quiet_end(void);
static void paint_quiet_begin(void);
static void (*paint_quiet_fn)(void) = NULL;

/** paint_quiet_tick - One tick of silence while a question waits for a key. */
static void paint_quiet_tick(void *data)
{
 (void)data;
 if (paint_quiet_ticks < paint_quiet_need)
  paint_quiet_ticks++;
 if (paint_quiet_ticks >= paint_quiet_need)
 {
  paint_quiet_end();           /* nothing left to count: the loop is not woken any more */
  wpe_paint_trace("a second of silence is over");
  if (paint_quiet_fn)
   paint_quiet_fn();           /* a second of silence is over: say so */
 }
}

/**
 * wpe_paint_quiet_restart - The second of a waiting question begins again now.
 *
 * What the user gets: a long diff that he has paged to its last page is read
 * from that page: a key right after it answers nothing, and the question says
 * so, whatever second the pages before it had passed.
 */
void wpe_paint_quiet_restart(void)
{
 paint_quiet_ticks = 0;
 paint_quiet_begin();
}

/**
 * wpe_paint_keyboard_came - The keyboard came to the editor's window from another one.
 *
 * What the user gets: a second that passed while he worked elsewhere is not
 * one he had the question before him, so it begins again now.  A key he
 * pressed in the other window and still holds is no new press either: its
 * repeats come inside the second, and each starts it again.
 */
void wpe_paint_keyboard_came(void)
{
 paint_came_back = 1;
 if (!paint_quiet_wanted)
  return;
 wpe_paint_trace("the keyboard came to the window: the second begins again");
 wpe_paint_quiet_restart();
}

/** wpe_paint_key_after_coming - Was the key just read his first since the keyboard came to the window? */
int wpe_paint_key_after_coming(void)
{
 return paint_key_came_back;
}

/**
 * wpe_paint_quiet_need - How many ticks make the silence a question waits for.
 * @ticks: WPE_PAINT_QUIET_TICKS for the user; a test of something else may ask for fewer.
 */
void wpe_paint_quiet_need(int ticks)
{
 paint_quiet_need = ticks < 0 ? 0 : ticks;
}

/**
 * wpe_paint_quiet_hook - Ask to be told when a question has been quiet for a second.
 * @fn: called once each time a waiting question counts its full second with no key.
 */
void wpe_paint_quiet_hook(void (*fn)(void))
{
 paint_quiet_fn = fn;
}

/** paint_quiet_begin - A question starts waiting for a key: the ticks run. */
static void paint_quiet_begin(void)
{
 if (paint_quiet_timer != WPE_TIMER_NONE)
  return;
 paint_quiet_timer = wpe_timer_add(WPE_PAINT_QUIET_TICK_MS, 1, paint_quiet_tick, NULL);
}

/** paint_quiet_end - The question has its key: the ticks stop. */
static void paint_quiet_end(void)
{
 if (paint_quiet_timer == WPE_TIMER_NONE)
  return;
 wpe_timer_del(paint_quiet_timer);
 paint_quiet_timer = WPE_TIMER_NONE;
}

/**
 * wpe_paint_notice_watch - A box nobody asked for is on the screen: its second begins.
 *
 * What the user gets: the notice does not take its Enter before it has been
 * on the screen for a second with no key, the same second a question waits for.
 */
void wpe_paint_notice_watch(void)
{
 paint_quiet_ticks = 0;
 paint_key_silent = 0;
 paint_quiet_wanted = 1;
 paint_quiet_begin();
}

/** wpe_paint_notice_unwatch - The box is gone: the ticks stop. */
void wpe_paint_notice_unwatch(void)
{
 paint_quiet_wanted = 0;
 paint_quiet_end();
}

/**
 * wpe_paint_user_events - How many things the user did, in all, since the start.
 *
 * One counter that goes up at each key and each mouse button the editor's
 * readers took.  It is a fact of the key reader, not a clock: a caller notes
 * it at an act of the user and asks later whether it has moved, which says
 * whether the user has pressed anything since, however long ago.
 */
unsigned long wpe_paint_user_events(void)
{
 return paint_user_events;
}

/**
 * wpe_paint_key_read - The editor's reader took a key: the pause starts again.
 * @c: what the reader returned.
 *
 * The text loop, every box, every panel and the bar read through one place,
 * which calls this once per key from the display.  Keys that are no typing
 * (nothing, a resize, a change of the window on top) do not count.  The keys
 * the owner takes itself note the time where they are taken.
 */
void wpe_paint_key_read(int c)
{
 if (c == 0 || c == WPE_RESIZE || c == WPE_TOP_CHANGED || c == WPE_KEYS_KEPT)
  return;
 paint_key_noted(c, 1);
}

static void paint_kept_add(const WpeTypedKey *k);

/**
 * wpe_paint_notice_give_back - A box nobody asked for steps aside for a key.
 * @k: what the user did: a key, or a click with its place.
 *
 * The key is kept whole, as the display gave it, in front of whatever else is
 * kept, and the editor's next reader takes it first, so it does what it would
 * have done without the box: a letter goes into the text, F2 saves, Alt-X
 * quits, an arrow moves.
 */
void wpe_paint_notice_give_back(const WpeTypedKey *k)
{
 paint_kept_add(k);
 wpe_paint_trace("notice box stepped aside for a key");
}

/**
 * wpe_paint_notice_answer - What a key does to the box nobody asked for.
 * @c: what the box's reader returned.
 *
 * What the user gets: Esc and Enter close the box and are used up.  Any other
 * key closes it and is given back whole (wpe_paint_notice_give_back), so
 * typing that was going on while the box opened is never lost and never its
 * answer.  A paste is given back from its first key.
 * Return: WPE_ESC or WPE_CR when they close it, WPE_NOTICE_ASIDE when another
 * key did, @c for a new size, 0 for nothing.
 */
int wpe_paint_notice_answer(int c)
{
 WpeTypedKey k;
 int pasted = paint_desk_known && paint_desk.paste_streaming &&
              paint_desk.paste_streaming();

 /* A line break that opens a paste is part of the paste, not the Enter that
    closes the box: the whole paste is given back. */
 if (c == WPE_CR && !pasted)
 {
  /* The box was not asked for, so an Enter closes it only from a user who had it
     on the screen for a full second with no key (wpe_paint_key_after_silence): a
     held Enter, a double press or a key typed as it opened never closes it unread. */
  if (!paint_key_silent)           /* set as the key was read (paint_key_noted) */
  {
   wpe_paint_trace("notice box kept open for an Enter inside its second");
   return 0;
  }
  return c;
 }
 if ((c == WPE_ESC && !pasted) || c == WPE_RESIZE || c == 0)
  return c;
 if (c < 0)
  return 0;                    /* a click: the box's reader places it */
 memset(&k, 0, sizeof k);
 k.key = c;
 k.pasted = (unsigned char)pasted;
 wpe_paint_notice_give_back(&k);
 return WPE_NOTICE_ASIDE;
}

/**
 * paint_notice_quiet_over - Has nothing been typed for the quiet wait?
 */
static int paint_notice_quiet_over(void)
{
 return wpe_clock_ms() - paint_key_ms >= WPE_PAINT_NOTICE_QUIET_MS;
}

/**
 * paint_notice_quiet_fire - The pause is long enough: bring the key loop round.
 *
 * A timer of the loop, never a sleep: it ends a display's wait the way a
 * request for the turn does, so an editor nobody types in still shows what a
 * background task reported.  A key typed since it was armed means the pause is
 * not over: the turn after that key arms the timer again.
 */
static void paint_notice_quiet_fire(void *data)
{
 (void)data;
 paint_notice_timer = WPE_TIMER_NONE;
 if (!paint_notice_quiet_over())
  return;
 if (wpe_paint_ask_stream())
 {
  wpe_paint_trace("notice waits for a paste");
  return;                         /* the paste's end asks the loop round */
 }
 paint_turns_desk_asked++;
 wpe_paint_trace("notice quiet over");
}

/**
 * paint_notice_quiet_arm - Ask the loop to come round when the quiet wait ends.
 */
static void paint_notice_quiet_arm(void)
{
 int64_t left = WPE_PAINT_NOTICE_QUIET_MS - (wpe_clock_ms() - paint_key_ms);

 if (paint_notice_timer != WPE_TIMER_NONE)
  wpe_timer_del(paint_notice_timer);
 if (left < 1)
  left = 1;
 paint_notice_timer = wpe_timer_add((long)left, 0, paint_notice_quiet_fire,
                                    NULL);
}

/**
 * paint_notice_quiet_stop - Nothing is kept any more: the wait's timer goes.
 *
 * Without it the editor would keep waking for a notice it has shown, and an
 * idle editor would not sleep until the next key.
 */
static void paint_notice_quiet_stop(void)
{
 if (paint_notice_timer == WPE_TIMER_NONE)
  return;
 wpe_timer_del(paint_notice_timer);
 paint_notice_timer = WPE_TIMER_NONE;
}

/**
 * paint_notice_owed - A notice is kept: the key loop must come round for it.
 *
 * Counted with the requests that need no text window, so a display's wait ends
 * for it however the desk looks: the File Manager's, a list window's and the
 * empty desk's loops serve it as the text window's does.
 */
static void paint_notice_owed(void)
{
 paint_turns_desk_asked++;
 paint_notice_quiet_arm();
}

/**
 * paint_notice_same - Is this text, as the store keeps it, kept already?
 * @shown: the notice already cut to the store's size; @kind: what its box
 * answers.
 */
static int paint_notice_same(const char *shown, int kind)
{
 int i;

 for (i = 0; i < paint_notice_n; i++)
 {
  if (paint_notices[i].kind == kind &&
      strcmp(paint_notices[i].text, shown) == 0)
   return 1;
 }
 return 0;
}

/**
 * wpe_paint_notice_keep - Keep a notice for the key loop's turn.
 * @text: what the user is to read; @kind: what its box answers, which travels
 * with the text to the desk's hook.
 *
 * The store is static: the box that reports a lack of memory is its first
 * user.  The text is cut to the store's size first and compared as it would
 * be kept, so the same long text twice is kept once.
 * Return: WPE_NOTICE_KEPT, WPE_NOTICE_SAME or WPE_NOTICE_FULL.
 */
WpeNoticeKept wpe_paint_notice_keep(const char *text, int kind)
{
 PaintNotice *slot;
 char shown[WPE_PAINT_NOTICE_TEXT];

 WPE_FMT_SHOWN(shown, "%s", text ? text : "");
 if (paint_notice_same(shown, kind))
 {
  wpe_paint_trace("notice kept already %.40s", shown);
  return WPE_NOTICE_SAME;
 }
 if (paint_notice_n >= WPE_PAINT_NOTICE_MAX)
 {
  paint_notice_dropped++;
  wpe_paint_trace("notice refused %.40s (%d kept)", shown, paint_notice_dropped);
  return WPE_NOTICE_FULL;
 }
 slot = &paint_notices[paint_notice_n++];
 slot->kind = kind;
 memcpy(slot->text, shown, sizeof slot->text);
 wpe_paint_trace("notice kept for the turn %.40s", slot->text);
 paint_notice_owed();
 return WPE_NOTICE_KEPT;
}

/**
 * wpe_paint_notices_kept - How many notices wait for the key loop's turn.
 */
int wpe_paint_notices_kept(void)
{
 return paint_notice_n;
}

/**
 * paint_notice_count_line - The line that says what a full store refused.
 * @out: receives it; @n: its bytes; @kind: receives its kind.
 */
static void paint_notice_count_line(char *out, size_t n, int *kind)
{
 wpe_fmt_shown(out, n, "%d more messages could not be kept",
               paint_notice_dropped);
 paint_notice_dropped = 0;
 if (kind)
  *kind = WPE_PAINT_NOTICE_COUNT;
}

/**
 * wpe_paint_notice_take - The oldest notice kept, taken.
 * @out: receives the text; @n: its bytes; @kind: receives the kind its keeper
 * gave, or NULL when the caller does not show a box for it.
 *
 * The turn takes one per round, so the user answers one box at a time.  Once
 * every kept notice has been taken, the count of what a full store refused is
 * owed as one more notice.
 * Return: 1 when @out was filled, 0 when nothing is owed.
 */
int wpe_paint_notice_take(char *out, size_t n, int *kind)
{
 PaintNotice notice;
 int i;

 if (paint_notice_n == 0)
 {
  if (paint_notice_dropped == 0)
   return 0;
  paint_notice_count_line(out, n, kind);
  paint_notice_quiet_stop();
  return 1;
 }
 notice = paint_notices[0];
 for (i = 1; i < paint_notice_n; i++)
  paint_notices[i - 1] = paint_notices[i];
 paint_notice_n--;
 wpe_fmt_shown(out, n, "%s", notice.text);
 if (kind)
  *kind = notice.kind;
 if (paint_notice_n == 0 && paint_notice_dropped == 0)
  paint_notice_quiet_stop();
 return 1;
}

/**
 * wpe_paint_depth_up - One box more owns the screen.
 * @what: names it in the trace.
 * @kind: PAINT_SLOT_LOOP when the box owns a loop of its own that reads keys
 *        or the mouse (a drag, a wait); such a slot is told of a resize.
 *        PAINT_SLOT_READ for the read of one key by the box below.
 */
/**
 * paint_row_words - What the user stands in changed: a line on the bottom row whose words follow
 * where he stands asks for its words again.
 */
static void paint_row_words(void)
{
 if (paint_desk_known && paint_desk.row_words)
  paint_desk.row_words();
}

static void wpe_paint_depth_up(const char *what, PaintSlotKind kind)
{
 if (kind != PAINT_SLOT_READ)
  wpe_paint_modal_stray_look(what);
 paint_depth++;
 if (paint_depth > WPE_PAINT_DEPTH_MAX)
  wpe_paint_trace("modal depth over %d at %s", WPE_PAINT_DEPTH_MAX,
                  wpe_paint_label(what));
 else
 {
  paint_slot_kind[paint_depth] = kind;
  paint_slot_hidden[paint_depth] = 0;
  paint_slot_what[paint_depth] = what;
  paint_slot_callbacks[paint_depth] = paint_callbacks;
 }
 wpe_paint_trace("modal enter depth=%d %s", paint_depth,
                 wpe_paint_label(what));
 paint_row_words();
}

/**
 * wpe_paint_modal_enter - A box, a menu or a prefix takes the screen.
 * @what: names it in the trace.
 *
 * Until the matching wpe_paint_modal_leave, paints wait.  A status line
 * kept until the next key gives way: the box is what the user reads next.
 */
/* A box said the keys it takes and the bottom row names them: the row is given back when the last box is gone. */
static int paint_box_row_named;
/* The words the row names while the box of each slot is up (a literal of the box), or NULL for a box that
   said none.  Indexed like paint_slot_kind. */
static const char *paint_box_row_keys[WPE_PAINT_DEPTH_MAX + 1];

/**
 * paint_box_keys_slot - The slot of the box that is on top, or -1 with no box.
 *
 * The read of one key by a box is a slot of its own over the box; the words belong to the box under it.
 */
static int paint_box_keys_slot(void)
{
 int slot = paint_depth > WPE_PAINT_DEPTH_MAX ? WPE_PAINT_DEPTH_MAX : paint_depth;

 while (slot > 0 && paint_slot_kind[slot] == PAINT_SLOT_READ)
  slot--;
 return slot > 0 ? slot : -1;
}

/** wpe_paint_box_row_keys - See we_paint.h. */
const char *wpe_paint_box_row_keys(void)
{
 int slot = paint_box_keys_slot();

 return slot < 0 ? NULL : paint_box_row_keys[slot];
}
/* The keys the box that opens next takes, said before it opened. */
static const char *paint_box_keys_next;

/** paint_box_row_name - Name the keys of the box that is open on the bottom row. */
static void paint_box_row_name(const char *keys)
{
 if (!paint_desk_known || !paint_desk.box_row_off)
  return;
 paint_box_row_named = 1;
 if (paint_box_keys_slot() >= 0)
  paint_box_row_keys[paint_box_keys_slot()] = keys;
 paint_desk.box_row_off(keys);
}

void wpe_paint_modal_enter(const char *what)
{
 if (paint_depth == 0 && paint_desk_known && paint_desk.box_row_new)
  paint_desk.box_row_new();       /* the outermost box: what the row kept for an earlier one is over */
 if (paint_desk_known && paint_desk.box_opens)
  paint_desk.box_opens();
 wpe_paint_depth_up(what, PAINT_SLOT_BOX);
 if (paint_depth <= WPE_PAINT_DEPTH_MAX)
  paint_box_row_keys[paint_depth] = NULL;
 if (paint_box_keys_next)
 {
  const char *keys = paint_box_keys_next;

  paint_box_keys_next = NULL;
  paint_box_row_name(keys);
 }
}

/**
 * wpe_paint_box_keys - A box says the keys it takes; the bottom row names them while it is up.
 * @keys: the words ("Enter Ok  Esc Close"); they stay valid (a literal).
 *
 * Said by a box that is open: the row names them now.  A box that does not say leaves the row as it is (a
 * menu, a picker and a dialog have their own bar or none): the owner names no key it does not know.
 */
void wpe_paint_box_keys(const char *keys)
{
 if (keys)
  paint_box_row_name(keys);
}

/**
 * wpe_paint_box_keys_next - The box that opens next takes these keys; NULL forgets what was said.
 * @keys: the words, as wpe_paint_box_keys, or NULL.
 *
 * For a box whose own reader opens it, so it cannot say its keys after it is open.  Whatever depth the
 * screen is at (a menu may be open), the next box to open gets them; a caller whose box was not drawn says NULL.
 */
void wpe_paint_box_keys_next(const char *keys)
{
 paint_box_keys_next = keys;
}

/**
 * wpe_paint_loop_innermost - The loop that is the innermost owner, or NULL.
 *
 * Only a loop's own name is kept; the answer is the name, which is all the
 * trace needs.  A box opened inside the loop is the innermost owner, and the
 * loop's reader is then not being read around.
 */
static const char *wpe_paint_loop_innermost(void)
{
 if (paint_depth < 1 || paint_depth > WPE_PAINT_DEPTH_MAX)
  return NULL;
 if (paint_slot_kind[paint_depth] != PAINT_SLOT_LOOP)
  return NULL;
 return wpe_paint_label(paint_slot_what[paint_depth]);
}

/**
 * wpe_paint_loop_callbacks - How many callbacks were running when the
 * innermost loop started.
 *
 * A program's run that follows a build is started by the build's end, which
 * is a callback; the loop's own reads are not "inside a callback" for that
 * reason.  Only a callback that started under the loop is one.
 */
static int wpe_paint_loop_callbacks(void)
{
 int depth = paint_depth;

 if (depth > WPE_PAINT_DEPTH_MAX)
  depth = WPE_PAINT_DEPTH_MAX;
 while (depth > 0 && paint_slot_kind[depth] != PAINT_SLOT_LOOP)
  depth--;
 if (depth == 0)
  return 0;
 return paint_slot_callbacks[depth];
}

/**
 * wpe_paint_loop_check_read - Say when a loop's stretch reads on its own.
 *
 * A loop that owns the screen without a box must read through the owner's
 * loop calls, or a resize reaches nobody: the user would see the window
 * keep its old size until the loop ends.  Reading through the box's reader
 * or the plain take while a loop is the innermost owner is written to the
 * trace, where a test holds it.
 */
static void wpe_paint_loop_check_read(void)
{
 const char *what = wpe_paint_loop_innermost();

 if (what)
  wpe_paint_trace("loop %s read around its reader", what);
}

/**
 * wpe_paint_modal_leave - One box less.
 *
 * Nothing is drawn here: a box that reads one key at a time comes back
 * here between two keys while it is still on the screen, and a paint now
 * would land on it.  What waited is drawn by the key loop.
 */
void wpe_paint_modal_leave(void)
{
 int leaving_box;

 if (paint_depth == 0)
 {
  wpe_paint_trace("modal leave unbalanced");
  return;
 }
 leaving_box = paint_depth <= WPE_PAINT_DEPTH_MAX && paint_slot_kind[paint_depth] != PAINT_SLOT_READ;
 if (paint_depth <= WPE_PAINT_DEPTH_MAX)
  paint_box_row_keys[paint_depth] = NULL;
 paint_depth--;
 wpe_paint_trace("modal leave depth=%d", paint_depth);
 if (leaving_box && paint_depth > 0 && wpe_paint_box_row_keys() && paint_desk_known && paint_desk.box_row_off)
  paint_desk.box_row_off(wpe_paint_box_row_keys());   /* a box that named its keys is the top again: its words are back */
 if (paint_depth == 0 && paint_box_row_named)
 {
  paint_box_row_named = 0;
  if (paint_desk_known && paint_desk.box_row_back)
   paint_desk.box_row_back();     /* the last box is gone: the row names the keys of the state the user is in */
 }
 paint_row_words();
}

/**
 * wpe_paint_modal_depth - How many boxes own the screen.
 *
 * For what is drawn over every window rather than in one (the scrollbar
 * overlay, the assistant's pane): it stays off while a box is up.
 */
int wpe_paint_modal_depth(void)
{
 return paint_depth;
}

static int paint_modal_read(int (*desk_key)(void), int panel);
static int paint_read_past_paste(int (*desk_key)(void), int panel);

/**
 * paint_key_to_window - A key came for a window's loop to act on: the line
 * kept for the user to read gives way, as it does for the text window.
 * @c: what the wait returned.
 *
 * Every panel's read (the File Manager, the project list, the window list,
 * the data window) comes through paint_modal_read, so this is the one place
 * for them.  A notice and a thrown-away read are no key; a box's key never
 * comes here, because a box's read is not a panel's.
 */
static void paint_key_to_window(int c)
{
 if (c == 0 || wpe_key_is_notice(c))
  return;
 if (paint_desk_known && paint_desk.key_to_window)
  paint_desk.key_to_window();
}

/**
 * wpe_paint_modal_getch - Read one key for a box that is on the screen.
 *
 * The one way a box reads a key: while the key is awaited, output, replies
 * and answers wait instead of drawing under the box.  Reading the next key
 * is not a new box opening, so a status line kept for the user to read
 * stays until that key is pressed, however many keys the menu bar or the
 * Size/Move loop reads.
 *
 * A box owns the screen, so the owner keeps a build's end behind it and no
 * display reports the window on top changing here: the count is read before
 * and after the wait to say so in the trace, where a row holds it.  A notice
 * that reaches a box anyway is thrown away, because a box has no loop to
 * leave and no window of its own to hand the key to; the box reads on.
 * A paste is text and these places take none: every key of one is passed
 * over, so a pasted Esc closes no box or menu and a pasted letter or line end
 * picks nothing.  The first key typed after the paste is returned.
 * Return: the key, or 0 for a notice that was thrown away.
 */
int wpe_paint_modal_getch(void)
{
 return paint_read_past_paste(paint_desk_known ? paint_desk.read_key : NULL, 0);
}

/**
 * wpe_paint_field_getch - Read one key of a box's input, a paste's keys too.
 *
 * For a reader that holds pasted text: a field, a question that keeps what
 * belongs to the window under it, the dialog engine.  It answers for the
 * paste itself: a control byte of one is never a key to it.
 * Return: the key, as wpe_paint_modal_getch.
 */
int wpe_paint_field_getch(void)
{
 return paint_modal_read(paint_desk_known ? paint_desk.read_key : NULL, 0);
}

/**
 * wpe_paint_tip_getch - Read the key that takes a tip off his text.
 *
 * What the user gets: a typed key closes the tip and is used up.  A paste
 * closes it too, and goes whole into the text he had the tip open on.
 * Return: the key, WPE_ESC for a paste, WPE_RESIZE for a new size.
 */
int wpe_paint_tip_getch(void)
{
 int c = wpe_paint_field_getch();

 if (c <= 0 || c == WPE_RESIZE || !wpe_paint_ask_stream())
  return c;
 (void)wpe_paint_notice_answer(c);      /* gives the paste back from its first key */
 return WPE_ESC;
}

/**
 * paint_window_key - The desk's reader for a list window's keys.
 */
static int (*paint_window_key(void))(void)
{
 if (!paint_desk_known)
  return NULL;
 return paint_desk.read_window_key ? paint_desk.read_window_key
                                   : paint_desk.read_key;
}

/**
 * wpe_paint_window_getch - Read one key for a list window that is on the
 * screen.
 *
 * What the user gets: the project list answers the window keys of the style
 * (Ctrl-Space completes, Ctrl-Shift-I formats) as an editor window does,
 * where a box's field gives such a key no meaning.  The wait is a panel's: see
 * wpe_paint_panel_getch.
 * Return: the key, or 0 for a notice that was thrown away.
 */
int wpe_paint_window_getch(void)
{
 return paint_read_past_paste(paint_window_key(), 1);
}

/**
 * wpe_paint_panel_getch - Read one key for a panel of a window (see
 * we_paint.h for what it answers).
 */
int wpe_paint_panel_getch(void)
{
 return paint_read_past_paste(paint_desk_known ? paint_desk.read_key : NULL, 1);
}

/**
 * wpe_paint_field_panel_getch - wpe_paint_panel_getch for a panel's input,
 * a paste's keys too (see wpe_paint_field_getch).
 */
int wpe_paint_field_panel_getch(void)
{
 return paint_modal_read(paint_desk_known ? paint_desk.read_key : NULL, 1);
}

/**
 * wpe_paint_field_window_getch - wpe_paint_window_getch for a list that finds
 * what is typed in it, a paste's keys too (see wpe_paint_field_getch).
 */
int wpe_paint_field_window_getch(void)
{
 return paint_modal_read(paint_window_key(), 1);
}

/** paint_top_window - The window on top, or NULL on the empty desk. */
static const void *paint_top_window(void)
{
 if (!paint_desk_known || !paint_desk.top_window)
  return NULL;
 return paint_desk.top_window();
}

/** paint_layout_serial - How often the screen took a new size. */
static unsigned long paint_layout_serial(void)
{
 if (!paint_desk_known || !paint_desk.layout_serial)
  return 0;
 return paint_desk.layout_serial();
}

/**
 * paint_panel_told - Is the read about to be taken one whose wait serves desk
 * work?
 *
 * With a window on top, the panel's own read at depth 0.  On the empty desk,
 * the menu bar's highlight at depth 1.  The same field in a dialog is not told
 * (the dialog's slot is below), nor is F10's bar over a window.
 */
static int paint_panel_told(void)
{
 if (paint_turn_running)    /* a box the turn's work opened is no panel */
  return 0;
 if (paint_top_window() != NULL)
  return paint_depth == 0;
 return paint_depth == 1;
}

/**
 * paint_read_slot - One key through the desk's reader, with the screen's owner
 * holding output back for the wait.
 * @desk_key: the desk's reader, or NULL for none; @told: whether the wait
 * serves desk work.
 */
static int paint_read_slot(int (*desk_key)(void), int told)
{
 unsigned long top_before = wpe_paint_top_count();
 int saved_told = paint_told_depth;
 int c = 0;

 paint_popped_key = 0;              /* the hold of an older kept key says nothing of the one read now */
 paint_popped_hold = 0;
 wpe_paint_loop_check_read();
 wpe_paint_depth_up("a key read by a box", PAINT_SLOT_READ);
 paint_told_depth = told ? paint_depth : -1;
 if (desk_key)
  c = desk_key();
 paint_told_depth = saved_told;
 wpe_paint_modal_leave();
 if (wpe_paint_top_count() != top_before)
  wpe_paint_trace("a box's key read saw the window on top change");
 return c;
}

/**
 * paint_panel_answer - What a panel read answers after desk work ran.
 * @top: the window that was on top before the work.
 * Return: 0 when it still is, WPE_TOP_CHANGED when it is not.
 */
static int paint_panel_answer(const void *top, unsigned long serial)
{
 if (paint_top_window() != top)
  return WPE_TOP_CHANGED;
 if (paint_layout_serial() != serial)
  return WPE_RESIZE;
 return 0;
}

/**
 * paint_panel_read - A panel's read: desk work is served between two keys.
 * @desk_key: the desk's reader.
 *
 * Keys typed before the work are taken into the kept keys by the turn and read
 * first, so none is lost or reordered.  With no window on top the highlight of
 * the bar is a box: the read says WPE_TOP_CHANGED and the bar serves the work.
 */
static int paint_panel_read(int (*desk_key)(void))
{
 const void *top = paint_top_window();
 unsigned long serial = paint_layout_serial();
 int c;

 if (top == NULL)
  return paint_read_slot(desk_key, 1);
 for (;;)
 {
  if (wpe_paint_turn() > 0)
   return paint_panel_answer(top, serial);
  c = paint_read_slot(desk_key, 1);
  if (c != WPE_TOP_CHANGED)
   return c;
  if (paint_top_window() != top)
   return WPE_TOP_CHANGED;
 }
}

/**
 * paint_modal_read - The wait the readers share.
 * @desk_key: the desk's reader for this kind of key, or NULL for none;
 * @panel: whether the reader is a panel's.
 */
static int paint_modal_read(int (*desk_key)(void), int panel)
{
 int c;

 if (panel && paint_panel_told())
 {
  c = paint_panel_read(desk_key);
  paint_key_to_window(c);
  return c;
 }
 c = paint_read_slot(desk_key, 0);
 if (panel)
  paint_key_to_window(c);
 if (c == WPE_TOP_CHANGED)
 {
  wpe_paint_trace("a box threw away the top-window notice");
  return 0;
 }
 return c;
}

/**
 * paint_read_past_paste - The next key that is none of a paste.
 * @desk_key, @panel: as paint_modal_read.
 *
 * A click, a new size and desk work are no bytes of the paste and are
 * answered as they come.
 */
static int paint_read_past_paste(int (*desk_key)(void), int panel)
{
 int c;

 do
  c = paint_modal_read(desk_key, panel);
 while (c > 0 && c != WPE_RESIZE && c != WPE_TOP_CHANGED && wpe_paint_ask_stream());
 return c;
}

/**
 * wpe_paint_letter_getch - Read the letter a prefix key waits for.
 *
 * A new window size that arrives while a prefix (Alt-Q) waits is the
 * display's notice, not the letter: the desk is laid out already, so the
 * read goes on and the user's next key is the letter.  Without this the
 * notice was taken for an unknown letter and the action menu opened under
 * a window that had only been resized.
 * Return: the letter, or 0 for a notice that was thrown away.
 */
int wpe_paint_letter_getch(void)
{
 int c;

 do
  c = wpe_paint_modal_getch();
 while (c == WPE_RESIZE);
 return c;
}

/* ---- the keys a waiting box keeps ---- */

/* The kept keys, oldest first; the queue is storage from paint_kept_head
   for paint_kept_n entries and doubles from WPE_PAINT_KEPT_START. */
static WpeTypedKey *paint_kept;
static int          paint_kept_cap;
static int          paint_kept_head;
static int          paint_kept_n;
/* How many of the kept keys were typed before the work that runs began. */
static int          paint_ahead_n;
/* How many of the oldest kept keys a question has already counted as typed before it. */
static int          paint_counted_n;
/* A resize was taken while the keys were kept: it is the first thing given back. */
static int          paint_kept_resize;
/* Holds made and not released; the keys are readable only at zero. */
static int          paint_hold_depth;
/* Keys the ceiling or the memory refused since the last release said so. */
static int          paint_hold_refused;
/* The hold ended inside a paste that still streams: its rest belongs to it. */
static int          paint_hold_paste_open;
/* An Esc was typed before the box: it is not kept, it stops the wait at the
   box's first turn (Esc always means stop). */
static int          paint_hold_esc;

/**
 * paint_key_is_esc - Is a taken key the Esc that stops a wait?
 * @k: what the display gave.
 *
 * Folded as every box's key is, so a key the style binds to nothing counts as
 * the Esc it stands for.  A pasted byte is text, never the key.
 */
static int paint_key_is_esc(const WpeTypedKey *k)
{
 int key = k->key;

 if (k->pasted)
  return 0;
 if (paint_desk.fold_box_key)
  key = paint_desk.fold_box_key(key);
 return key == WPE_ESC;
}

static int          paint_hold_quit;   /* the Quit key came before the box: its wish to leave is not typed text */
static int          paint_asking;      /* a question is reading its answer now */

/**
 * paint_key_is_quit - Is a taken key the Quit of the style, the wish to leave a waiting box hears?
 * @k: what the display gave.  A pasted byte is text, never the key.
 */
static int paint_key_is_quit(const WpeTypedKey *k)
{
 int key = k->key;

 if (k->pasted || !paint_desk.is_quit_key)
  return 0;
 if (paint_desk.fold_box_key)
  key = paint_desk.fold_box_key(key);
 return paint_desk.is_quit_key(key);
}

/**
 * paint_kept_room - Make room for one more kept key.
 * Return: 1 when there is room, 0 at the ceiling or when memory was refused.
 */
static int paint_kept_room(void)
{
 WpeTypedKey *grown;
 int cap;

 if (paint_kept_head > 0 && paint_kept_head + paint_kept_n == paint_kept_cap)
 {
  memmove(paint_kept, paint_kept + paint_kept_head,
          (size_t)paint_kept_n * sizeof *paint_kept);
  paint_kept_head = 0;
 }
 if (paint_kept_head + paint_kept_n < paint_kept_cap)
  return 1;
 if (paint_kept_cap >= WPE_PAINT_KEPT_MAX)
  return 0;
 cap = paint_kept_cap ? paint_kept_cap * 2 : WPE_PAINT_KEPT_START;
 if (cap > WPE_PAINT_KEPT_MAX)
  cap = WPE_PAINT_KEPT_MAX;
 grown = realloc(paint_kept, (size_t)cap * sizeof *paint_kept);
 if (!grown)
  return 0;
 paint_kept = grown;
 paint_kept_cap = cap;
 return 1;
}

/**
 * paint_kept_add - Keep one more thing the user did, after the older ones.
 * @k: it.
 *
 * Nothing older is ever dropped to make room: past the ceiling, or when
 * memory is refused, the newest is the one that is not kept.  A thing the user
 * did starts the quiet wait again, so a notice kept for the turn waits for a
 * pause in the typing.
 */
static void paint_kept_add(const WpeTypedKey *k)
{
 if (!paint_kept_room())
 {
  paint_hold_refused++;
  return;
 }
 paint_kept[paint_kept_head + paint_kept_n] = *k;
 paint_kept_n++;
 paint_key_seen(k->key);
}

/** paint_kept_remove_at - Leave out the kept thing at @at, counted from the oldest; the others keep their order. */
static void paint_kept_remove_at(int at)
{
 WpeTypedKey *q = paint_kept + paint_kept_head;

 if (at == 0)
  paint_kept_head++;
 else
  memmove(q + at, q + at + 1, (size_t)(paint_kept_n - at - 1) * sizeof *q);
 paint_kept_n--;
 if (at < paint_ahead_n)
  paint_ahead_n--;
 if (at < paint_counted_n)
  paint_counted_n--;
 if (paint_kept_n == 0)
  paint_kept_head = 0;
}

/** paint_kept_pop_at - Take the kept thing at @at for its reader. */
static void paint_kept_pop_at(int at, WpeTypedKey *out)
{
 *out = paint_kept[paint_kept_head + at];
 paint_popped_key = out->key;
 paint_popped_hold = out->hold;
 paint_kept_remove_at(at);
}

/** paint_kept_pop -Take the oldest kept thing; 1 when there was one. */
static int paint_kept_pop(WpeTypedKey *out)
{
 if (paint_kept_n == 0)
  return 0;
 paint_kept_pop_at(0, out);
 return 1;
}

/**
 * paint_kept_by_question - Was this kept key typed under a question that stood already?
 * @k: the key.
 *
 * What the user gets: his text waits for his file while he answers, and the
 * next question of the same work neither says that it ignored that text nor
 * takes him for one who is typing now.
 */
static int paint_kept_by_question(const WpeTypedKey *k)
{
 return k->window != NULL || k->window_gone;
}

/** paint_box_stands - Is a box on the screen, below the read that goes on?  A field of a window is none. */
static int paint_box_stands(void)
{
 int i;

 for (i = 1; i <= paint_depth && i <= WPE_PAINT_DEPTH_MAX; i++)
  if (paint_slot_kind[i] == PAINT_SLOT_BOX)
   return 1;
 return 0;
}

/**
 * paint_kept_next_at - Where the kept key is that the reader of now gets, or -1 for none.
 *
 * What the user gets: a letter he typed for his file while a question stood is never typed into the box that
 * comes after it (the message of a commit): it waits until no box stands and goes into his file.  A command
 * he typed ahead (Alt-R for Find) opens its box, and the keys behind it are that box's.  A letter whose window
 * is gone is given at once, to be dropped and counted.
 */
static int paint_kept_next_at(void)
{
 int i;

 if (!paint_box_stands())
  return paint_kept_n > 0 ? 0 : -1;
 for (i = 0; i < paint_kept_n; i++)
 {
  const WpeTypedKey *k = paint_kept + paint_kept_head + i;

  if (!k->for_text || k->window_gone)
   return i;
 }
 return -1;
}

/* The last key the open question read from the store, whole, and whether it
   is the one just read; and whether the key it read straight from the display
   came inside a paste. */
static WpeTypedKey  paint_question_last;
static int          paint_question_last_set;
static int          paint_question_in_paste;

/** paint_question_key_at - Where the oldest kept key typed to the open question is, or -1 for none. */
static int paint_question_key_at(void)
{
 int i;

 for (i = 0; i < paint_kept_n; i++)
  if (paint_kept[paint_kept_head + i].for_question)
   return i;
 return -1;
}

/**
 * paint_question_key_pop - Take the oldest kept key typed to the open question.
 *
 * What the user gets: the question answers the key he pressed after it was
 * shown, and what he typed before it stays kept, in order, for his window.
 * Return: 1 when @out was filled, 0 for none.
 */
static int paint_question_key_pop(WpeTypedKey *out)
{
 int at = paint_question_key_at();

 if (at < 0)
  return 0;
 paint_kept_pop_at(at, out);
 paint_question_last = *out;
 paint_question_last_set = 1;
 return 1;
}

/** paint_question_keys_to_window - Another question opens: what was typed to the last one was typed before it. */
static void paint_question_keys_to_window(void)
{
 int i;

 for (i = 0; i < paint_kept_n; i++)
  paint_kept[paint_kept_head + i].for_question = 0;
}

/* What an Esc is to a take: the stop of a waiting box's wait (a hold), or a
   key like any other the editor reads first (the key loop's turn). */
#define PAINT_TAKE_ESC_STOPS      0
#define PAINT_TAKE_ESC_IS_A_KEY   1

/* The take going on is a waiting box's hold: its keys are dropped or stopped
   by a question that is about to be asked, so the display gives a lone Esc up
   at once.  A turn's take only keeps them. */
static int paint_take_for_hold;

/**
 * wpe_paint_take_is_hold - Is the display's take going on a box's hold?
 *
 * Asked by the terminal's take, which gives a lone Esc up at once for a hold
 * (an Esc typed before a question goes with the other keys) and lets it wait
 * its own deadline for a turn (its bytes may still be on their way).
 * Return: non-zero for a hold.
 */
int wpe_paint_take_is_hold(void)
{
 return(paint_take_for_hold);
}

/**
 * paint_kept_take_display - Take everything the display has typed into the queue.
 *
 * A display's take answers three things besides "nothing": a press, a thing
 * that is no press (a wheel step, half a sequence) and a resize.  The loop
 * goes on past the second, as the drop does, or the keys behind it would
 * stay in the display and a box would read them as its own.
 */
static void paint_kept_take_display(int esc_is_a_key)
{
 WpeTypedKey k;
 int kind;

 paint_hold_paste_open = paint_desk.paste_streaming ? paint_desk.paste_streaming() : 0;
 for (;;)
 {
  memset(&k, 0, sizeof k);
  paint_take_for_hold = !esc_is_a_key;
  kind = paint_desk.typed_take(&k);
  paint_take_for_hold = 0;
  if (kind == WPE_TYPED_NONE)
   return;
  if (kind == WPE_TYPED_RESIZED)
   paint_kept_resize = 1;
  else if (kind == WPE_TYPED_PASTE_END)
  {
   k.paste_end = 1;
   paint_kept_add(&k);
   paint_hold_paste_open = 0;
  }
  else if (kind == WPE_TYPED_WHEEL && esc_is_a_key)
   paint_kept_add(&k);       /* the turn's take: a wheel step is the user's, handled first */
  else if (kind == WPE_TYPED_KEY && !esc_is_a_key && paint_key_is_esc(&k))
   paint_hold_esc = 1;
  else if (kind == WPE_TYPED_KEY && !esc_is_a_key && paint_key_is_quit(&k))
   paint_hold_quit = 1;      /* the wish to leave, typed just before the box, is heard at its first turn as Esc is */
  else if (kind == WPE_TYPED_KEY)
  {
   paint_kept_add(&k);
   paint_hold_paste_open = k.pasted;
  }
 }
}

/**
 * wpe_paint_keys_hold - A waiting box is drawn: keep what was typed before it.
 * @what: the box's name, for the trace and a test's hold.
 *
 * What the user gets: keys typed while a command ran (the next request, the
 * Enter of a commit message) are not thrown away by the box that says the
 * editor is waiting.  The display lets what the editor sent finish, then every
 * key, click and pasted character it already has is taken out, in order,
 * and kept.  An Esc among them is not kept: Esc always means stop, so it stops
 * the wait at the box's first turn and is not passed on.  Holds nest by a count.
 */
void wpe_paint_keys_hold(const char *what)
{
 int before = paint_hold_refused;

 paint_hold_depth++;
 if (!paint_desk_known || !paint_desk.typed_take || !paint_desk.settle_typed)
  return;
 paint_desk.settle_typed(wpe_paint_label(what));
 paint_kept_take_display(PAINT_TAKE_ESC_STOPS);
 wpe_paint_trace("keys hold %s kept=%d refused=%d stop=%d", wpe_paint_label(what),
                 wpe_paint_keys_kept(), paint_hold_refused - before,
                 paint_hold_esc);
}

/**
 * paint_keys_wait_pasted - Keep what a paste that began before the hold goes on to type.
 * @k: what the display gave; @kind: its WPE_TYPED_* kind (a key or a paste's end).
 *
 * Return: 1 when @k belonged to that paste and was kept.
 */
static int paint_keys_wait_pasted(WpeTypedKey *k, int kind)
{
 if (!paint_hold_paste_open)
  return 0;
 if (kind == WPE_TYPED_PASTE_END)
 {
  k->paste_end = 1;
  paint_kept_add(k);
  paint_hold_paste_open = 0;
  return 1;
 }
 if (!k->pasted)
  return 0;
 paint_kept_add(k);
 return 1;
}

/**
 * wpe_paint_keys_wait_key - The waiting box's read at each turn, without waiting.
 *
 * Esc stops the wait, any other key is the box's to drop and count.  What was
 * typed before the hold is never here: it was kept.  One exception keeps a
 * paste whole: when the hold ended inside a paste that still streams, what
 * arrives of it is added to the kept keys and nothing is answered, until the
 * first key that is not part of it.
 * Return: the key as a box reads it, WPE_RESIZE for a new size, or 0.
 */
int wpe_paint_keys_wait_key(void)
{
 WpeTypedKey k;
 int kind;

 if (!paint_desk_known || !paint_desk.typed_take || paint_hold_depth == 0)
  return 0;
 if (paint_hold_esc)
 {
  paint_hold_esc = 0;
  return WPE_ESC;
 }
 if (paint_hold_quit)
 {
  paint_hold_quit = 0;
  return WPE_RESULT_QUIT;
 }
 for (;;)
 {
  memset(&k, 0, sizeof k);
  kind = paint_desk.typed_take(&k);
  if (kind == WPE_TYPED_NONE)
   return 0;
  if (kind == WPE_TYPED_RESIZED)
   return WPE_RESIZE;
  if (kind != WPE_TYPED_KEY && kind != WPE_TYPED_PASTE_END)
   continue;
  if (paint_keys_wait_pasted(&k, kind))
   continue;
  if (kind == WPE_TYPED_PASTE_END)
   continue;
  paint_hold_paste_open = 0;
  if (paint_key_is_quit(&k))
   return WPE_RESULT_QUIT;   /* the style's Quit, as the box hears it: one code for every style */
  if (paint_key_is_esc(&k))
   return paint_desk.fold_box_key ? paint_desk.fold_box_key(k.key) : k.key;
  /* A waiting box asks nothing: what is typed while it is up is his text, and
     stays in the queue, after what was kept before it, for the window that had
     the keyboard.  Nothing is dropped (see wpe_paint_keys_hand_back for a work
     that was stopped: keys kept in order, an Esc used up). */
  paint_kept_add(&k);
 }
}

/**
 * wpe_paint_keys_release - The waiting box is closed and the screen under it is back.
 * @what: the box's name, as given to the hold.
 *
 * What the user gets: a key typed while the box was on the screen never
 * arrives, whether a turn of the box read it or the command ended first; the
 * keys typed before it are given back, in order, to the editor's next
 * reader.  The last release of nested holds does this.
 * Return: how many presses the close dropped, for the box's "ignored" count.
 */
int wpe_paint_keys_release(const char *what)
{
 int dropped = 0, pasted = 0;

 if (paint_hold_depth == 0)
  return 0;
 if (paint_hold_depth > 1)
 {
  paint_hold_depth--;
  return 0;
 }
 /* Still held while the display gives what was typed while the box was up: it
    goes into the queue after what was kept before, in order, and reaches the
    window that had the keyboard when the box is gone.  An Esc or Quit among it
    is used up: the wait it would have stopped is over. */
 if (paint_desk_known && paint_desk.settle_typed && paint_desk.typed_take)
 {
  paint_desk.settle_typed(wpe_paint_label(what));
  paint_kept_take_display(PAINT_TAKE_ESC_STOPS);
 }
 (void)pasted;
 paint_hold_depth = 0;
 paint_hold_esc = 0;
 paint_hold_quit = 0;
 if (paint_hold_refused > 0 && paint_desk_known && paint_desk.say_keys_lost)
  paint_desk.say_keys_lost(paint_hold_refused);
 paint_hold_refused = 0;
 wpe_paint_trace("keys release %s dropped=%d back=%d", wpe_paint_label(what),
                 dropped, wpe_paint_keys_kept());
 return dropped;
}

/**
 * wpe_paint_keys_kept - How many things are kept or waiting to be read.
 */
int wpe_paint_keys_kept(void)
{
 return paint_kept_n + (paint_kept_resize ? 1 : 0);
}

/** wpe_paint_keys_give_back - Are kept keys being given back now?  An open question reads the display past them. */
int wpe_paint_keys_give_back(void)
{
 return paint_asking == 0 && (paint_kept_resize || paint_kept_next_at() >= 0);
}

/**
 * wpe_paint_keys_room - How many more keys the store of kept keys takes.
 *
 * What the user gets: a box that keeps what he types can say, before the
 * store is full, that what he types from then on is lost.
 */
int wpe_paint_keys_room(void)
{
 return(WPE_PAINT_KEPT_MAX - paint_kept_n);
}

/**
 * wpe_paint_keys_next - The oldest kept key that was released, taken.
 * @out: what it carried.
 *
 * Called by the editor's readers only, through the one giving-back door in
 * we_edit.c.  A resize taken while the keys were kept comes first.  Between a
 * hold and its release nothing is given, except when no box and no wait is up
 * any more: the keys are then never stranded, the trace says "keys hold left
 * open" (a test's close check fails on it) and the hold is released.
 * Return: 1 when @out was filled, 0 for none.
 */
int wpe_paint_keys_next(WpeTypedKey *out)
{
 int at;

 if (paint_asking > 0)
  return paint_question_key_pop(out);     /* the other kept keys are for the window, not its answer */
 if (paint_hold_depth > 0)
 {
  if (paint_depth > 0 || wpe_fd_waiting_for() != NULL)
   return 0;
  wpe_paint_trace("keys hold left open");
  paint_hold_depth = 1;
  wpe_paint_keys_release("left open");
 }
 if (paint_kept_resize)
 {
  paint_kept_resize = 0;
  memset(out, 0, sizeof *out);
  out->key = WPE_RESIZE;
  return 1;
 }
 at = paint_kept_next_at();
 if (at < 0)
  return 0;
 paint_kept_pop_at(at, out);
 return 1;
}

/**
 * paint_key_dropped - A key was dropped as a question opened: it is a thing the user did.
 * @k: the key.
 *
 * It is noted like a key a reader took, so the next read of the same key is a
 * repeat of it, and a key of text is counted for the question, which then
 * opens for a user who is typing.  A click and a control key are no text.
 */
static void paint_key_dropped(const WpeTypedKey *k)
{
 if (k->mouse_k == 0 && paint_key_is_text(k->key))
 {
  paint_drop_text++;
  paint_drop_last_text = k->key;
 }
 paint_key_noted(k->key, 0);
}

/**
 * paint_keys_drop_released - Drop what a hold gave back and no reader took yet.
 * @pasted: set when pasted text was among it.
 *
 * What the user gets: a question is answered only by a key pressed after it
 * was shown, so keys kept for the editor's next reader are type-ahead to it,
 * as the display's are.  A resize stays for the next read.  A paste's end
 * that is dropped still runs, so the reader that waits for it is not left
 * waiting.
 * Return: how many presses went.
 */
static int paint_keys_drop_released(int *pasted)
{
 WpeTypedKey k;
 int dropped = 0;

 if (paint_hold_depth > 0)
  return 0;
 while (paint_kept_pop(&k))
 {
  if (k.paste_end)
  {
   if (paint_desk.paste_back)
    paint_desk.paste_back(WPE_PASTE_BACK_END);
   continue;
  }
  dropped++;
  if (k.pasted)
   *pasted = 1;
  paint_key_dropped(&k);
 }
 paint_ahead_n = 0;
 if (paint_desk.paste_back)
  paint_desk.paste_back(WPE_PASTE_BACK_DECODER);
 return dropped;
}

/* A Ctrl-C was among the keys the last take kept: told to the work that began. */
static int paint_ctrl_c_seen;

/**
 * paint_keys_take_all - Take everything the display has typed, for a long work.
 * @take: the display's take; @esc_stops: the first Esc is the user's stop, so
 * it is not kept and the presses kept before it go; else it is a key like any
 * other.  @dropped: adds the presses that went.
 *
 * The Esc is seen before the store is asked for room, so a full store cannot
 * hide it.  Nothing is painted and no callback runs.
 * Return: 1 when an Esc was among what was taken.
 */
static int paint_keys_take_all(int (*take)(WpeTypedKey *), int esc_stops, int *dropped)
{
 WpeTypedKey k;
 int kind, esc = 0, pasted = 0;

 for (;;)
 {
  memset(&k, 0, sizeof k);
  kind = take(&k);
  if (kind == WPE_TYPED_NONE)
   return esc;
  if (kind == WPE_TYPED_RESIZED)
   paint_kept_resize = 1;
  else if (kind == WPE_TYPED_PASTE_END)
  {
   k.paste_end = 1;
   paint_kept_add(&k);
   paint_hold_paste_open = 0;
  }
  else if (kind == WPE_TYPED_KEY && esc_stops && !esc &&
           (paint_key_is_esc(&k) || (esc_stops == WPE_LOOK_ESC_OR_CTRL_C && !k.pasted && k.key == CtrlC)))
  {
   esc = 1;
   *dropped += paint_keys_drop_released(&pasted);
  }
  else if (kind == WPE_TYPED_KEY || kind == WPE_TYPED_WHEEL)
  {
   esc |= (kind == WPE_TYPED_KEY && paint_key_is_esc(&k));
   if (kind == WPE_TYPED_KEY && !k.pasted && k.key == CtrlC)
    paint_ctrl_c_seen = 1;
   paint_kept_add(&k);
   paint_hold_paste_open = k.pasted;
  }
 }
}

/**
 * paint_await_half_key - Wait for the rest of a key that has only half arrived.
 *
 * What the user gets: an Esc typed before a box or a long work belongs to what
 * was there before, though it may still be the beginning of an arrow when the
 * box is about to open.  The keyboard is polled until its other bytes come or
 * the display's own short time for it is up; the next take then has the key.
 * Return: 1 when there was one to wait for, 0 when every key is whole.
 */
static int paint_await_half_key(void)
{
 int half_ms;

 if (!paint_desk.half_key_ms || !paint_desk.wait_input)
  return 0;
 half_ms = paint_desk.half_key_ms();
 if (half_ms <= 0)
  return 0;
 paint_desk.wait_input(half_ms);
 return 1;
}

/**
 * paint_keys_take_all_whole - Take everything typed so far, the last key whole.
 * @dropped: adds the presses that went.
 *
 * For the two ends of a long work: an Esc typed with the key that began it is
 * type-ahead and never stops it, and a second Esc typed with the one that
 * stopped it goes with that one.
 * Return: 1 when an Esc was among what was taken.
 */
static int paint_keys_take_all_whole(int *dropped)
{
 int esc = 0;

 do
  esc |= paint_keys_take_all(paint_desk.typed_take, 0, dropped);
 while (paint_await_half_key());
 return esc;
}

/**
 * wpe_paint_keys_take_ahead - A long work begins: keep what was typed before it.
 *
 * What the user gets: an Esc typed before the work (or held down since) is
 * type-ahead for the editor and never stops the work.
 * Return: 1 when an Esc was among the keys.
 */
int wpe_paint_keys_take_ahead(void)
{
 int dropped = 0, esc;

 if (!paint_desk_known || !paint_desk.typed_take || paint_hold_depth > 0)
  return 0;                  /* under a waiting box the keys are the box's: its Esc is not type-ahead of a file written there */
 paint_ctrl_c_seen = 0;
 esc = paint_keys_take_all_whole(&dropped);
 paint_ahead_n = paint_kept_n;       /* what the work must hand back, whatever it does */
 return esc | (paint_ctrl_c_seen ? WPE_AHEAD_CTRL_C : 0);
}

/**
 * wpe_paint_keys_look - A long work looks at the keys, without serving the loop.
 * @esc_stops: 0 for a work that an Esc must not stop yet (see we_cancel.c);
 * @dropped: adds the presses typed before an Esc that stops it.
 *
 * What the user gets: Esc stops the work, the keys typed before it were
 * meant for the text the work would have left and go, those typed after are
 * kept in order for the next reader.  A key that is half arrived stays with
 * the decoder.  No callback runs, so no reply, timer or tool changes the
 * text in the middle.
 * Return: 1 when an Esc was among the keys.
 */
int wpe_paint_keys_look(int esc_stops, int *dropped)
{
 int (*take)(WpeTypedKey *);

 if (!paint_desk_known || paint_hold_depth > 0)
  return 0;
 take = paint_desk.typed_look ? paint_desk.typed_look : paint_desk.typed_take;
 if (take == NULL)
  return 0;
 return paint_keys_take_all(take, esc_stops, dropped);
}

/**
 * wpe_paint_keys_look_whole - The last look of a long work, before it changes anything: wpe_paint_keys_look, and a
 * key that has half arrived is waited for.
 *
 * What the user gets: an Esc typed while a slow folder held the editor stops the work, though its byte is read only
 * now and could still be the beginning of an arrow.
 */
int wpe_paint_keys_look_whole(int esc_stops, int *dropped)
{
 int esc = 0;

 do
  esc |= wpe_paint_keys_look(esc_stops, dropped);
 while (!esc && paint_desk_known && paint_hold_depth <= 0 && paint_await_half_key());
 return esc;
}

/**
 * paint_keys_drop_typed_during - Drop the kept keys a work's user typed during it.
 *
 * The keys typed before the work began stay: they are the next reader's, as
 * they were.  A paste's end among those that go still runs.
 * Return: how many presses went.
 */
static int paint_keys_drop_typed_during(void)
{
 WpeTypedKey *q = paint_kept + paint_kept_head;
 int i, dropped = 0, keep = paint_ahead_n < paint_kept_n ? paint_ahead_n : paint_kept_n;

 for (i = keep; i < paint_kept_n; i++)
 {
  if (q[i].paste_end && paint_desk.paste_back)
   paint_desk.paste_back(WPE_PASTE_BACK_END);
  else if (!q[i].paste_end)
   dropped++;
 }
 paint_kept_n = keep;
 if (paint_counted_n > keep)
  paint_counted_n = keep;
 if (keep == 0)
  paint_kept_head = 0;
 return dropped;
}

/**
 * wpe_paint_keys_hand_back - A work that was stopped ends: the Esc that stopped
 * it is used up with every other Esc typed meanwhile.
 *
 * What the user gets: a nervous second Esc ends nothing else, such as a build
 * that runs beside the work.  The other kept keys wait in order for the next
 * reader.  @drop_all, for a work whose keys could act on what the user has
 * not seen (a folder copy), drops every kept key as well.
 */
int wpe_paint_keys_hand_back(int drop_all)
{
 WpeTypedKey *q;
 int i, kept = 0, dropped = 0;

 if (!paint_desk_known || !paint_desk.typed_take)
  return 0;
 paint_keys_take_all_whole(&dropped);
 if (drop_all)
  return paint_keys_drop_typed_during();     /* a replayed key could act on a list the user has not seen */
 q = paint_kept + paint_kept_head;
 for (i = 0; i < paint_kept_n; i++)
 {
  if (!paint_key_is_esc(&q[i]))
   q[kept++] = q[i];
 }
 paint_kept_n = kept;
 if (paint_counted_n > kept)
  paint_counted_n = kept;
 if (kept == 0)
  paint_kept_head = 0;
 return 0;
}

/**
 * wpe_paint_kept_clicks_drop - A program gets the screen: forget the clicks kept for the editor.
 *
 * What the user gets: the third of three fast clicks on a program, kept by the look at its folder before it
 * started, does not end the wait under its output.  The keys stay, in order: they were typed for the editor.
 * Return: how many clicks went.
 */
int wpe_paint_kept_clicks_drop(void)
{
 int at = 0, dropped = 0;

 while (at < paint_kept_n)
 {
  const WpeTypedKey *k = &paint_kept[paint_kept_head + at];

  if (k->key < 0 && !k->paste_end)      /* a press is its button, negative */
  {
   paint_kept_remove_at(at);
   dropped++;
  }
  else
   at++;
 }
 return dropped;
}

/**
 * paint_keys_count_kept - Count what was typed before a question, which is not its answer.
 * @pasted: set when pasted text was among it.
 *
 * What the user gets: a question is answered only by a key pressed after it
 * was shown, and what he typed before it is not thrown away: it stays in the
 * queue, in order, and reaches his window when the question has closed.  The
 * question only learns that it was there (its note, and whether he is typing).
 * The keys were counted as the user's acts when they were kept.  Each is
 * counted once: a box that settles again at another page, and the question
 * after this one, do not say it a second time.
 * Return: how many presses were ignored by the question.
 */
static int paint_keys_count_kept(int *pasted)
{
 const WpeTypedKey *q = paint_kept + paint_kept_head;
 int i, n = 0;

 if (paint_hold_depth > 0)
  return 0;
 i = paint_counted_n < paint_kept_n ? paint_counted_n : paint_kept_n;
 paint_counted_n = paint_kept_n;
 for (; i < paint_kept_n; i++)
 {
  if (q[i].paste_end || paint_kept_by_question(&q[i]))
   continue;
  n++;
  if (q[i].pasted)
   *pasted = 1;
  if (q[i].mouse_k == 0 && paint_key_is_text(q[i].key))
  {
   paint_drop_text++;
   paint_drop_last_text = q[i].key;
  }
 }
 return n;
}

/**
 * wpe_paint_ask_trace_drop - Write what a question's first read ignored.
 * @ask: the question.
 *
 * A line a test reads: which question, how many presses it dropped, whether
 * pasted text was among them, and whether a paint was still waiting (the
 * question's words may not have been on the screen yet).
 */
static void wpe_paint_ask_trace_drop(const WpeAsk *ask)
{
 if (paint_queued > 0)
  wpe_paint_trace("ask %s paint pending", wpe_paint_label(ask->what));
 wpe_paint_trace("ask %s dropped=%d pasted=%d", wpe_paint_label(ask->what),
                 ask->dropped, ask->pasted);
}

/* The key that asked the question being opened, whether the next key read is
   the first in the box, and whether a held series is being dropped. */
static int paint_box_opener = 0;
static int paint_box_first = 0;
static int paint_held_on = 0;
/* The hold of the key that asked: 0 when it was let go, WPE_PAINT_NO_HOLD
   when the display follows no release. */
static unsigned long paint_opener_hold = WPE_PAINT_NO_HOLD;

/** paint_question_keys_take - Keep what the display has typed now as keys typed to the open question. */
static void paint_question_keys_take(void)
{
 int i, before = paint_kept_n;

 paint_kept_take_display(PAINT_TAKE_ESC_IS_A_KEY);
 for (i = before; i < paint_kept_n; i++)
  paint_kept[paint_kept_head + i].for_question = 1;
}

/**
 * paint_next_key_equals - Does the next key to come equal @c, within the held-key pause?
 * @c: the key.
 *
 * The keys already typed are looked at first, then the display is asked for a
 * key within WPE_PAINT_HELD_MS milliseconds (a poll, never a sleep).  The key
 * found stays kept, marked as the question's, so the box's next read takes it.
 * What was typed before the question is his window's and is not looked at.
 * Return: 1 when it is the same key.
 */
static int paint_next_key_equals(int c)
{
 const WpeTypedKey *k;
 int at;

 if (!paint_desk_known || !paint_desk.typed_take || paint_hold_depth > 0)
  return 0;
 paint_question_keys_take();
 if (paint_question_key_at() < 0 && paint_desk.wait_input && paint_desk.wait_input(WPE_PAINT_HELD_MS))
  paint_question_keys_take();
 at = paint_question_key_at();
 if (at < 0)
  return 0;
 k = &paint_kept[paint_kept_head + at];
 return k->mouse_k == 0 && !k->paste_end && k->key == c;
}

/**
 * wpe_paint_held_key - Is this key one he still holds from before the question opened?
 * @c: the key a question the user opened read.
 *
 * What the user gets: a new press of any key answers his own question at
 * once; only the key that asked it, still held, does not.  A window display
 * tells a held key by its release: the key that asked is remembered with its
 * hold, its release ends it, and a press while it lasts is a repeat.  A
 * terminal gives no release: a held key arrives as a series of equal keys, so
 * the first key in the box, the same as the one that opened it and followed
 * within a moment by another equal one, starts a series that is dropped until
 * it stops.  A single press of that key answers.
 * Return: 1 when the key is dropped.
 */
int wpe_paint_held_key(int c)
{
 if (paint_opener_hold != WPE_PAINT_NO_HOLD)
 {
  /* A window display tells it by the release: the key that asked, still the
     same hold (no release, no new press) is a repeat of it. */
  unsigned long now = paint_desk.key_hold(c);

  if (paint_popped_key == c && paint_popped_hold != 0)
   now = paint_popped_hold;      /* it waited in the kept keys: the hold it had when taken */
  paint_popped_key = 0;
  paint_popped_hold = 0;
  return paint_opener_hold != 0 && c == paint_box_opener && now == paint_opener_hold;
 }
 if (paint_held_on)
 {
  paint_held_on = paint_next_key_equals(c);
  return 1;
 }
 if (!paint_box_first)
  return 0;
 paint_box_first = 0;
 if (c != paint_box_opener || !paint_next_key_equals(c))
  return 0;
 paint_held_on = 1;
 return 1;
}

/**
 * paint_key_repeats_opener - Is this kept key a repeat of the Enter that opened the question?
 * @k: the kept key.
 *
 * A window display tells a repeat by its hold (no release between the
 * presses).  A terminal tells nothing: there a held Enter is a series of
 * equal keys, and paint_drop_opener_repeats asks for two or more.
 */
static int paint_key_repeats_opener(const WpeTypedKey *k)
{
 if (k->paste_end || k->mouse_k != 0 || k->key != paint_box_opener)
  return 0;
 if (paint_opener_hold != WPE_PAINT_NO_HOLD)
  return paint_opener_hold != 0 && k->hold == paint_opener_hold;
 return 1;
}

/**
 * paint_drop_opener_repeats - Of a held Enter that opened a question, only the first is his.
 *
 * What the user gets: Enter that opens a question and is held down while the
 * question is drawn does not leave a row of empty lines in his text when the
 * question is gone.  The Enters typed after it, in front of everything else
 * he typed, and equal to it, are the key repeating, and are dropped.
 */
static void paint_drop_opener_repeats(void)
{
 int run = 0, at;

 if (!wpe_paint_opens_in_key_turn() || !paint_key_can_answer(paint_box_opener) ||
     paint_key_is_text(paint_box_opener))
  return;
 while (run < paint_kept_n && paint_key_repeats_opener(&paint_kept[paint_kept_head + run]))
  run++;
 if (run == 0 || (paint_opener_hold == WPE_PAINT_NO_HOLD && run < 2))
  return;
 at = paint_kept_head;
 memmove(paint_kept + at, paint_kept + at + run, (size_t)(paint_kept_n - run) * sizeof *paint_kept);
 paint_kept_n -= run;
 paint_ahead_n = paint_ahead_n > run ? paint_ahead_n - run : 0;
 paint_counted_n = paint_counted_n > run ? paint_counted_n - run : 0;
 wpe_paint_trace("question dropped %d repeats of the key that asked it", run);
}

/**
 * wpe_paint_ask_settle - Let the display finish, and drop what was typed
 * before the question.
 * @ask: the question, its words already drawn.
 *
 * What the user gets: a key or click typed before the question was shown is
 * never its answer, so typing the next request while a run ends cannot
 * revert the run.  The drop happens once per question; a caller that wants
 * to say what was ignored calls this first, says it, then reads.
 * Return: how many key and button presses were ignored.
 */
int wpe_paint_ask_settle(WpeAsk *ask)
{
 int pasted = 0;

 if (ask->shown)
  return ask->dropped;
 ask->shown = 1;
 paint_question_in_paste = 0;
 paint_question_keys_to_window();
 paint_box_opener = paint_last_key;
 paint_box_first = 1;
 paint_held_on = 0;
 paint_opener_hold = (paint_desk_known && paint_desk.key_hold) ?
                     paint_desk.key_hold(paint_box_opener) : WPE_PAINT_NO_HOLD;
 if (ask->series)
  return 0;
 paint_drop_text = 0;
 /* The display settles first, then every key it holds is taken and noted, then
    what is still left is dropped: a key typed while the display settled is a
    thing the user did, as any other. */
 if (paint_desk_known && paint_desk.typed_take && paint_desk.settle_typed &&
     paint_hold_depth == 0)
  paint_desk.settle_typed(wpe_paint_label(ask->what));
 if (paint_desk_known && paint_desk.typed_take && paint_hold_depth == 0)
  paint_kept_take_display(PAINT_TAKE_ESC_IS_A_KEY);   /* so each key dropped is known */
 paint_drop_opener_repeats();
 if (paint_desk_known)
  ask->dropped = paint_keys_count_kept(&pasted);
 ask->kept = ask->dropped;     /* these wait in the store; what the display drops next does not */
 if (paint_desk_known && paint_desk.settle_and_drop)
 {
  int displays = 0;

  ask->dropped += paint_desk.settle_and_drop(wpe_paint_label(ask->what), &displays);
  pasted |= displays;
 }
 paint_quiet_ticks = 0;        /* the silence of the question begins now it is drawn and settled */
 if (paint_quiet_need == 0 && paint_quiet_fn)
  paint_quiet_fn();            /* no silence is asked for: it is quiet at once */
 ask->pasted = pasted;
 ask->dropped_text = paint_drop_text;
 ask->dropped_key = paint_drop_last_text;
 wpe_paint_ask_trace_drop(ask);
 return ask->dropped;
}

/**
 * wpe_paint_ask_again - Make a question that opened a key settle again.
 * @ask: the question, already settled once.
 *
 * What the user gets: a box that opens one of its keys only after the last of
 * its lines was drawn does not take a key typed before that paint.  "PgDn PgDn
 * a" typed at once pages twice and answers nothing: the `a` was typed before
 * the last lines were on the screen.  The next read settles the display and
 * drops what is waiting, as the first read of a question does.
 */
void wpe_paint_ask_again(WpeAsk *ask)
{
 ask->shown = 0;
}

/**
 * wpe_paint_ask_stream - Is pasted text still arriving?
 */
static int wpe_paint_ask_stream(void)
{
 if (!paint_desk_known || !paint_desk.paste_streaming)
  return 0;
 return paint_desk.paste_streaming();
}

/**
 * paint_question_paste_over - The paste the question kept for his window has ended: keep its end behind it.
 *
 * What the user gets: the paste is one step of Undo in his file, and the key he pressed after it is a typed
 * key again, whether the question took that key or not.
 */
static void paint_question_paste_over(void)
{
 const WpeTypedKey *newest = paint_kept + paint_kept_head + paint_kept_n - 1;
 WpeTypedKey end;

 if (paint_kept_n == 0 || !newest->pasted || newest->paste_end)
  return;                      /* nothing of it was kept */
 memset(&end, 0, sizeof end);
 end.paste_end = 1;
 end.window = newest->window;
 end.for_text = newest->for_text;
 end.window_gone = newest->window_gone;
 paint_kept_add(&end);
}

/**
 * paint_question_read_one - Read one key of a question that keeps what is typed.
 * @ask: the question.
 *
 * A pasted key is returned like any other, so the question sees every one of
 * them and can say, before the store of kept keys is full, that no more is
 * kept.  What stays in the module is whether this key was inside a paste, for
 * wpe_paint_question_keep.
 * Return: the key.
 */
static int paint_question_read_one(WpeAsk *ask)
{
 int was_in_paste = paint_question_in_paste, c;

 paint_question_last_set = 0;
 c = wpe_paint_field_getch();
 paint_question_in_paste = wpe_paint_ask_stream() != 0;
 if (paint_question_in_paste)
  ask->pasted = 1;
 else if (was_in_paste)
  paint_question_paste_over();
 return c;
}

/**
 * wpe_paint_ask_key - Read the user's answer to a question on the screen.
 * @ask: the question; its words are already drawn.
 *
 * The only way a question reads its answer.  What was typed before the
 * question was shown is dropped on the first read, and pasted text is never
 * an answer: the read goes on until the paste has ended.  A place to type
 * or move (a menu, a picker, a field) reads with wpe_paint_modal_getch and
 * keeps its type-ahead.  A question of a series the user answers on purpose
 * (WPE_ASK_SERIES) is read like a field: nothing is dropped, so "y y y"
 * typed at once answers three boxes.
 * Return: the key, as wpe_paint_modal_getch gives it.
 */
int wpe_paint_ask_key(WpeAsk *ask)
{
 int c, streaming;

 if (ask->series)          /* a paste is no answer to these either */
  return ask->keeps_letters ? wpe_paint_field_getch() : wpe_paint_modal_getch();
 wpe_paint_ask_settle(ask);
 if (paint_desk_known && paint_desk.question_begins)
  paint_desk.question_begins(wpe_paint_label(ask->what), ask->dropped,
                             ask->pasted);
 paint_quiet_wanted = 1;
 paint_quiet_begin();
 paint_asking++;              /* what is kept for his window waits for the question to close */
 paint_question_last_set = 0;
 if (ask->keeps_letters)
  c = paint_question_read_one(ask);
 else
 {
  do
  {
   c = wpe_paint_field_getch();
   streaming = wpe_paint_ask_stream();
   if (streaming)
    ask->pasted = 1;
  }
  while (streaming);
 }
 paint_asking--;
 paint_quiet_wanted = 0;
 paint_quiet_end();
 if (paint_desk_known && paint_desk.question_ends)
  paint_desk.question_ends();
 return c;
}

/* The window the open question was asked from: what it keeps goes to that one. */
static void *paint_question_for;
/**
 * wpe_paint_window_closing - A window ends: the keys kept for it have no window.
 * @window: the window, still whole.
 *
 * What the user gets: text he typed under a question for a window that is
 * closed before it is given back (Ctrl-W among the kept keys, a server that
 * closes its Messages) is dropped and counted, never given to a window that
 * took its place at the same address.
 */
void wpe_paint_window_closing(void *window)
{
 int i;

 if (paint_question_for == window)
  paint_question_for = NULL;
 for (i = 0; i < paint_kept_n; i++)
 {
  WpeTypedKey *k = paint_kept + paint_kept_head + i;

  if (k->window == window)
  {
   k->window = NULL;
   k->window_gone = 1;
  }
 }
}
/* How many keys the full store refused while a question stood. */
static int paint_question_lost;

/**
 * wpe_paint_question_lost_take - How many keys typed under a question the store refused.
 *
 * What the user gets: the bottom row says how many were lost after the kept
 * keys are used up, so the first of them does not wipe the words.
 * Return: the count, which is then forgotten.
 */
int wpe_paint_question_lost_take(void)
{
 int lost = paint_question_lost;

 if (paint_asking > 0 || paint_kept_n > 0)
  return 0;                   /* the question stands, or kept keys are still to be given back */
 paint_question_lost = 0;
 return lost;
}

/**
 * wpe_paint_question_window - Name the window an open question was asked from.
 * @window: it (an opaque FENSTER), or NULL when the question is closed.
 *
 * What the user gets: the text kept while a question stood is given to the
 * window he was typing in, not to one the answer brought up.
 */
void wpe_paint_question_window(void *window)
{
 paint_question_for = window;
}

/** wpe_paint_question_pasted - Was the key a question that keeps his text has just read a part of a paste? */
int wpe_paint_question_pasted(void)
{
 return paint_question_in_paste || (paint_question_last_set && paint_question_last.pasted);
}

/**
 * wpe_paint_question_text_next - Under an open question: the oldest kept key, when it writes in his window.
 * @window: the window he types in; @writes: does a key write or move in a text?  @out: the key.
 *
 * What the user gets: his letters go into his file while the question waits, in their order.  A command he
 * pressed among them stays kept, and what he typed behind it stays behind it.
 * Return: 1 when @out was taken from the store, else 0.
 */
int wpe_paint_question_text_next(const void *window, int (*writes)(int), WpeTypedKey *out)
{
 const WpeTypedKey *k = paint_kept + paint_kept_head;

 if (paint_hold_depth > 0 || paint_kept_resize || paint_kept_n == 0 || k->for_question)
  return 0;
 if (paint_kept_by_question(k) && k->window != window)
  return 0;
 if (!k->paste_end && !k->pasted && (k->mouse_k != 0 || !writes(k->key)))
  return 0;
 return paint_kept_pop(out);
}

/** wpe_paint_question_letters - How many letters are kept for his window until the open question is over. */
int wpe_paint_question_letters(void)
{
 int i, n = 0;

 for (i = 0; i < paint_kept_n; i++)
 {
  const WpeTypedKey *k = &paint_kept[paint_kept_head + i];

  if (!k->paste_end && !k->for_question && k->mouse_k == 0 && paint_key_is_text(k->key))
   n++;
 }
 return n;
}

/**
 * wpe_paint_question_keep - Keep a key a question did not take, for his window.
 * @c: the key the question's reader returned.
 *
 * What the user gets: a question that opened by itself while he typed takes
 * no plain key as its answer, and nothing he types for his file is lost to it.
 * The key goes into the store that already keeps what was typed before a
 * question, after it, in order, and reaches the window he was typing in when
 * the box is gone.  A key that came inside a paste is kept as pasted text and
 * the end of the paste with it.  When the store is full the status row says
 * how many keys were lost.
 * Return: 1 when the key was kept, 0 when it is no key of his (a click, a new
 * size, nothing) or the store refused it.
 */
int wpe_paint_question_keep(int c)
{
 WpeTypedKey k;
 int before = paint_hold_refused;

 if (c <= 0 || wpe_key_is_notice(c))
  return 0;
 if (paint_question_last_set)
  k = paint_question_last;
 else
 {
  memset(&k, 0, sizeof k);
  k.key = c;
  k.pasted = (unsigned char)paint_question_in_paste;
 }
 paint_question_last_set = 0;
 k.for_question = 0;
 k.window = paint_question_for;
 paint_kept_add(&k);
 if (paint_hold_refused > before)
 {
  paint_question_lost += paint_hold_refused - before;   /* said when the kept keys are used up */
  paint_hold_refused = before;
  return 0;
 }
 wpe_paint_trace("question kept a key for his window");
 return 1;
}

/**
 * wpe_paint_question_keep_text - Keep a letter a question did not take, for the text of his window alone.
 * @c: the key; the caller has seen that it writes in a text or moves in it.
 *
 * What the user gets: as wpe_paint_question_keep, and no box that opens before he is back in that window reads
 * the letter as if it were typed for the box.
 * Return: as wpe_paint_question_keep.
 */
int wpe_paint_question_keep_text(int c)
{
 int kept = wpe_paint_question_keep(c);

 if (kept)
  paint_kept[paint_kept_head + paint_kept_n - 1].for_text = 1;
 return kept;
}

/**
 * wpe_paint_box_key - Read the next key of a box that is on the screen.
 * @ask: the question the box asks, or NULL for a box the user types or moves
 * in (a dialog with fields, a picker, a menu).
 *
 * What the user gets: a box that asks a question is answered only by a key
 * pressed after the question was shown, and a box he types in keeps what he
 * typed before it appeared, as it always did.  One box can be either (the
 * dialog engine runs a message box and a dialog), so which reader serves it
 * is decided here, in the screen's owner, and not by the box itself.
 * Return: the key, as wpe_paint_modal_getch gives it.
 */
int wpe_paint_box_key(WpeAsk *ask)
{
 if (ask != NULL)
  return wpe_paint_ask_key(ask);
 return wpe_paint_field_getch();
}

/**
 * wpe_paint_keys_behind - How many keys were there already behind the one just read?
 *
 * What the user gets: "yes" and a line end that come in one piece are text and
 * no answer, also from a terminal that does not mark a paste.  A finger gives
 * one key at a time.  The keys stay kept as the question's own, for it to drop
 * (wpe_paint_ask_drop_piece).
 */
int wpe_paint_keys_behind(void)
{
 int before = paint_kept_n;

 if (!paint_desk_known || !paint_desk.typed_take || paint_hold_depth > 0)
  return 0;
 paint_question_keys_take();
 return paint_kept_n - before;
}

/**
 * wpe_paint_ask_drop_piece - Drop the keys that were typed at this question, and let it settle again.
 * @ask: the question.
 *
 * What the user gets: nothing of a text that came in one piece stays behind.
 * Its last letters are not in his file later, and the next question of the
 * series is not taken for one that came while he types.  What he typed for
 * his window before the question stays kept.
 */
void wpe_paint_ask_drop_piece(WpeAsk *ask)
{
 int i, kept = 0;

 for (i = 0; i < paint_kept_n; i++)
  if (!paint_kept[paint_kept_head + i].for_question)
   paint_kept[paint_kept_head + kept++] = paint_kept[paint_kept_head + i];
 paint_kept_n = kept;
 paint_ahead_n = paint_ahead_n > kept ? kept : paint_ahead_n;
 paint_counted_n = paint_counted_n > kept ? kept : paint_counted_n;
 wpe_paint_ask_again(ask);
}

/**
 * wpe_paint_keys_waiting_text - How many text keys wait to be read now.
 *
 * What the user gets: a question that is about to be drawn can tell a user who
 * is typing (letters already waiting) from one who presses a key only after
 * it is on the screen.  The keys stay kept, in order, for the question's first
 * read to drop.
 * Return: the count of text keys among what the display and the kept queue hold.
 */
int wpe_paint_keys_waiting_text(void)
{
 int i, n = 0;

 if (!paint_desk_known || !paint_desk.typed_take || paint_hold_depth > 0)
  return 0;
 paint_kept_take_display(PAINT_TAKE_ESC_IS_A_KEY);
 for (i = 0; i < paint_kept_n; i++)
 {
  const WpeTypedKey *k = &paint_kept[paint_kept_head + i];

  if (!k->paste_end && k->mouse_k == 0 && !paint_kept_by_question(k) && paint_key_is_text(k->key))
   n++;
 }
 return n;
}

/**
 * wpe_paint_ask_dropped_key - The last text key the question dropped.
 * @ask: the question, after its first read or settle.
 */
int wpe_paint_ask_dropped_key(const WpeAsk *ask)
{
 return ask->dropped_key;
}

/**
 * wpe_paint_ask_dropped_text - How many of the dropped presses were text.
 * @ask: the question, after its first read or settle.
 *
 * For a question that opens unarmed when the user was typing as it opened.
 */
int wpe_paint_ask_dropped_text(const WpeAsk *ask)
{
 return ask->dropped_text;
}

/**
 * wpe_paint_ask_dropped - How many presses the question ignored.
 * @ask: the question, after its first read or settle.
 *
 * For the line that tells the user what was ignored.
 */
int wpe_paint_ask_dropped(const WpeAsk *ask)
{
 return ask->dropped;
}

/**
 * wpe_paint_ask_lost - Of the presses the question ignored, how many are gone.
 * @ask: the question, after its first read or settle.
 *
 * For a question that keeps his text for his file: only what is gone may be called ignored.
 */
int wpe_paint_ask_lost(const WpeAsk *ask)
{
 return ask->dropped - ask->kept;
}

/**
 * wpe_paint_ask_shown - Has the question settled already?
 * @ask: the question.
 *
 * For a caller that says what was ignored once, however many times it comes
 * round (a box that paints again after a resize or a scroll).
 */
int wpe_paint_ask_shown(const WpeAsk *ask)
{
 return ask->shown;
}

/**
 * wpe_paint_ask_pasted - Did the question ignore pasted text?
 * @ask: the question, after its first read or settle.
 */
int wpe_paint_ask_pasted(const WpeAsk *ask)
{
 return ask->pasted;
}

/**
 * wpe_paint_take_key - Take a key the user has typed, without waiting.
 * @want: WPE_PAINT_ANY_KEY for the first key, whatever it is; or one key
 * (WPE_ESC), taken only if it was typed, every other key left where it is.
 *
 * The one way a loop that must not wait looks at the keyboard: the Run
 * loop passes the user's typing to the program, and a short command the
 * editor waits for is ended by Esc while the keys typed before it are
 * still the editor's afterwards.  The same on the terminal, X11 and
 * Wayland, because each display answers it through its own table entry.
 * Nothing is waited for, so no output or reply can arrive meanwhile.
 * Return: the key taken, 0 for none.
 */
int wpe_paint_take_key(int want)
{
 int c;

 if (want == WPE_PAINT_ANY_KEY)
  wpe_paint_loop_check_read();
 if (!paint_desk_known || !paint_desk.take_key)
  return 0;
 c = paint_desk.take_key(want);
 if (c)
  paint_key_noted(c, 1);
 return c;
}

/**
 * wpe_paint_loop_enter - A loop takes the screen without a box.
 * @loop: the loop; its name is the trace's.
 *
 * Once for the whole stretch, like a box's enter: paints wait and a kept
 * status line gives way.  Until wpe_paint_loop_leave the loop reads through
 * wpe_paint_loop_key or wpe_paint_loop_user_key, so a window resized while
 * the loop runs is laid out again, on the terminal, X11 and Wayland alike.
 */
void wpe_paint_loop_enter(const WpeLoop *loop)
{
 if (paint_desk_known && paint_desk.box_opens)
  paint_desk.box_opens();
 wpe_paint_depth_up(loop->what, PAINT_SLOT_LOOP);
}

/**
 * wpe_paint_loop_leave - The loop gives the screen back.
 * @loop: the loop that was entered.
 *
 * Nothing is drawn here, as with a box: the key loop draws what waited.
 */
void wpe_paint_loop_leave(const WpeLoop *loop)
{
 (void)loop;
 wpe_paint_modal_leave();
}

/**
 * wpe_paint_loop_after_walk - The desk was laid out for a new size: the loop
 * draws what it owns and recomputes what it kept.
 * @loop: the loop.
 */
static void wpe_paint_loop_after_walk(const WpeLoop *loop)
{
 if (loop->resized)
  loop->resized(loop->self);
 wpe_paint_trace("loop resized %s", wpe_paint_label(loop->what));
}

/**
 * wpe_paint_loop_may_take_resize - May a loop lay the desk out now?
 *
 * No when a callback that started after the loop did is running: the size is
 * taken at the next read, not under a paint.  The one test for the display's
 * take (wpe_paint_loop_resized) and for the terminal's pending walk of a held
 * button's wait, so a hold inside a callback refuses a resize alike on the
 * terminal, X11 and Wayland.
 * Return: non-zero when the desk may be laid out.
 */
int wpe_paint_loop_may_take_resize(void)
{
 return paint_callbacks <= wpe_paint_loop_callbacks();
}

/**
 * wpe_paint_loop_resized - Take a size the display only noted.
 * @loop: the loop that is running.
 *
 * A window system tells the editor its new size when its reader runs; a loop
 * that does not read keys between two events (a drag, a program's run) would
 * show the old size until it ended.  The display's own take lays the desk out
 * once; the loop is then told so it can draw and recompute.  Nothing is done
 * inside a callback that started after the loop did, or while a walk is
 * running: the size is taken at the next read, not under a paint.  A loop
 * that was itself started by a callback (a program's run after a build ends
 * in the loop's callback) is not inside one that started under it.
 * Return: 1 when the desk was laid out for a new size, 0 for none.
 */
int wpe_paint_loop_resized(const WpeLoop *loop)
{
 if (!wpe_paint_loop_may_take_resize())
  return 0;
 if (!paint_desk_known || !paint_desk.take_resize)
  return 0;
 if (!paint_desk.take_resize())
  return 0;
 wpe_paint_loop_after_walk(loop);
 return 1;
}

/**
 * wpe_paint_loop_fold - What a loop's read gives, with the notices a loop
 * has no use for thrown away.
 * @loop: the loop.
 * @c: what the display returned.
 *
 * A resize the display decoded inside its read is laid out already; the loop
 * is told so here.  The top-window notice is thrown away, as a box throws it.
 * Return: the key, WPE_RESIZE, or 0.
 */
static int wpe_paint_loop_fold(const WpeLoop *loop, int c)
{
 if (c == WPE_RESIZE)
 {
  wpe_paint_loop_after_walk(loop);
  return WPE_RESIZE;
 }
 if (c == WPE_TOP_CHANGED)
  return 0;
 return c;
}

/**
 * wpe_paint_loop_key - One key for a loop that keeps geometry of its own.
 * @loop: the loop that is running.
 * @how: WPE_LOOP_READ_TAKE for a key already typed, WPE_LOOP_READ_HANDED for
 * one blocking read while the screen is handed to a command.
 *
 * A size that arrived is laid out first and answered as WPE_RESIZE, so the
 * loop recomputes what it kept (a drag's track) before it goes on.
 * Return: a key, 0 for none, or WPE_RESIZE.
 */
int wpe_paint_loop_key(const WpeLoop *loop, WpeLoopRead how)
{
 int c = 0;

 if (how == WPE_LOOP_READ_TAKE)
 {
  if (wpe_paint_loop_resized(loop))
   return WPE_RESIZE;
  if (paint_desk_known && paint_desk.take_key)
   c = paint_desk.take_key(WPE_PAINT_ANY_KEY);
  return wpe_paint_loop_fold(loop, c);
 }
 if (!paint_desk_known || !paint_desk.handed_key)
  return 0;
 c = paint_desk.handed_key();
 return wpe_paint_loop_fold(loop, c);
}

/**
 * wpe_paint_loop_user_key - One key for a loop with nothing to recompute.
 * @loop: the loop that is running.
 * @how: as for wpe_paint_loop_key.
 *
 * Never WPE_RESIZE: a wait for a key reads again after a resize, so the
 * command's output stays up and the next Return is still the wait's; a take
 * answers 0 for it.  A display with no handed read answers 0 at once, so the
 * wait cannot spin.
 * Return: a key, or 0 for none.
 */
int wpe_paint_loop_user_key(const WpeLoop *loop, WpeLoopRead how)
{
 int c = wpe_paint_loop_key(loop, how);

 if (how == WPE_LOOP_READ_TAKE)
 {
  if (c == WPE_RESIZE)
   return 0;
  return c;
 }
 while (c == WPE_RESIZE)
  c = wpe_paint_loop_key(loop, how);
 return c;
}

/**
 * wpe_paint_find - The queue slot of the paint (@fn, @data, @at_turn,
 * @needs_text), or -1.
 */
static int wpe_paint_find(WpePaintReplay fn, void *data, int at_turn,
                          int needs_text)
{
 int i;

 for (i = 0; i < paint_queued; i++)
 {
  if (paint_queue[i].fn == fn && paint_queue[i].data == data &&
      paint_queue[i].at_turn == at_turn &&
      paint_queue[i].needs_text == needs_text)
   return i;
 }
 return -1;
}

/**
 * wpe_paint_test_refuses - Does a test want this keep refused as if the queue
 * were full?
 *
 * What a test gets from it: the fault paint-refuse:N (XWPE_TEST_FAULT, with
 * the test guard on) makes the next N keeps of a new paint answer
 * WPE_PAINT_REFUSED, so a row can reach the path of a refused paint without
 * filling the queue with unrelated paints.  With @2 only the debugger's stop
 * is refused and with @3 only its end, whatever others are kept before it.
 * Without the guard it answers 0 and the editor is not touched.
 * @what: the name of the paint asked for.
 * Return: 1 to refuse this keep (and count it), 0 otherwise.
 */
static int wpe_paint_test_refuses(const char *what)
{
 static int left = -1;
 int entry;

 if (left < 0)
  left = wpe_test_fault_count(WPE_TEST_FAULT_PAINT_REFUSE);
 if (left == 0)
  return 0;
 entry = wpe_test_fault_entry(WPE_TEST_FAULT_PAINT_REFUSE);
 if (entry == WPE_PAINT_REFUSE_STOP && (what == NULL || strcmp(what, WPE_PAINT_WHAT_STOP) != 0))
  return 0;
 if (entry == WPE_PAINT_REFUSE_END && (what == NULL || strcmp(what, WPE_PAINT_WHAT_END) != 0))
  return 0;
 left--;
 return 1;
}

/**
 * wpe_paint_keep_as - Keep a paint, or work for the key loop's turn.
 * @at_turn: non-zero for work that reads keys, which only the turn runs.
 * @needs_text: non-zero when it runs only with a text window on top.
 *
 * The same paint asked for twice is kept once, in its first place: the
 * user sees the latest state once, not every step.  A full queue refuses
 * it; the first refused one is named on the status row later.
 * Return: WPE_PAINT_DEFERRED, or WPE_PAINT_REFUSED.
 */
static WpePaintVerdict wpe_paint_keep_as(WpePaintReplay fn, void *data,
                                         const char *what, int at_turn,
                                         int needs_text)
{
 if (wpe_paint_find(fn, data, at_turn, needs_text) >= 0)
 {
  wpe_paint_trace("paint deferred %s (already kept)", wpe_paint_label(what));
  return WPE_PAINT_DEFERRED;
 }
 if (paint_queued >= WPE_PAINT_DEFER_MAX || wpe_paint_test_refuses(what))
 {
  if (!paint_lost_what)
   paint_lost_what = what ? what : "an update";
  wpe_paint_trace("paint refused %s", wpe_paint_label(what));
  return WPE_PAINT_REFUSED;
 }
 paint_queue[paint_queued].fn = fn;
 paint_queue[paint_queued].data = data;
 paint_queue[paint_queued].what = what;
 paint_queue[paint_queued].at_turn = at_turn;
 paint_queue[paint_queued].needs_text = needs_text;
 paint_queued++;
 wpe_paint_trace("paint deferred %s", wpe_paint_label(what));
 return WPE_PAINT_DEFERRED;
}

/** wpe_paint_keep - Keep a paint (one that only draws) for the key loop. */
static WpePaintVerdict wpe_paint_keep(WpePaintReplay fn, void *data,
                                      const char *what)
{
 return wpe_paint_keep_as(fn, data, what, 0, 1);
}

/**
 * paint_at_turn_as - The one keep of work for the key loop's turn.
 * @fn, @data, @what: as the two doors below; @needs_text: non-zero when the
 * work draws in a text window and must wait for one.
 *
 * A request ends a display's wait once, so the loop comes round for it.
 * Return: WPE_PAINT_DEFERRED or WPE_PAINT_REFUSED, never WPE_PAINT_NOW.
 */
static WpePaintVerdict paint_at_turn_as(WpePaintReplay fn, void *data,
                                        const char *what, int needs_text)
{
 WpePaintVerdict verdict;

 if (!fn)
  return WPE_PAINT_REFUSED;
 verdict = wpe_paint_keep_as(fn, data, what, 1, needs_text);
 if (verdict != WPE_PAINT_DEFERRED)
  return verdict;
 if (needs_text)
  paint_turns_asked++;
 else
  paint_turns_desk_asked++;
 wpe_paint_trace("paint at turn kept %s", wpe_paint_label(what));
 return verdict;
}

/**
 * wpe_paint_at_turn - Ask for work that reads keys, to run at the key loop's
 * turn of a text window.
 * @fn: the work; @data: tells two entries of the same function apart and
 * nothing else (the work looks its state up when it runs, so nothing here can
 * die before it); @what: names it in the trace and on the status row.
 *
 * What the user gets: an answer that wants a box (a tooltip, a list, a menu)
 * is shown between two keys, with no callback running and the descriptor that
 * brought it being read again, instead of from inside the callback that read
 * it.  The work never runs in the caller.  The same entry asked twice is kept
 * once, in its first place; a full queue refuses it and says so once.  It
 * waits for a text window, because what it draws belongs in one.
 * Return: WPE_PAINT_DEFERRED or WPE_PAINT_REFUSED, never WPE_PAINT_NOW.
 */
WpePaintVerdict wpe_paint_at_turn(WpePaintReplay fn, void *data,
                                  const char *what)
{
 return paint_at_turn_as(fn, data, what, 1);
}

/**
 * wpe_paint_at_every_turn - Ask for work that reads keys and needs no text
 * window, to run at the turn of any key loop (we_paint.h).
 */
WpePaintVerdict wpe_paint_at_every_turn(WpePaintReplay fn, void *data,
                                        const char *what)
{
 return paint_at_turn_as(fn, data, what, 0);
}

/**
 * wpe_paint_take_at - Take the kept entry at @at off the queue.
 * @at: its place, 0 for the oldest; @out: receives it.
 */
static void wpe_paint_take_at(int at, WpePaintEntry *out)
{
 int i;

 *out = paint_queue[at];
 for (i = at + 1; i < paint_queued; i++)
  paint_queue[i - 1] = paint_queue[i];
 paint_queued--;
}

/**
 * wpe_paint_say_lost - Name, once, the paint the full queue refused.
 *
 * Said only once the queue is empty and the editor idle, so the line is
 * not drawn under a box and is not overwritten by a paint that follows.
 */
static void wpe_paint_say_lost(void)
{
 const char *what = paint_lost_what;

 if (!what || paint_queued > 0)
  return;
 paint_lost_what = NULL;
 if (paint_desk_known && paint_desk.say_lost)
  paint_desk.say_lost(what);
}

/**
 * wpe_paint_drain - Run what was kept, oldest first, while the editor
 * stays idle.
 *
 * Each paint is taken off before it runs, so one that asks for itself
 * again is kept again; one that opens a box leaves the rest for the next
 * time the key loop comes round.  Work that reads keys is never taken here:
 * the drain stops at the first such entry and leaves it, and what was asked
 * behind it, for the key loop's turn (wpe_paint_turn), so the order asked is
 * the order run.
 */
static void wpe_paint_drain(void)
{
 WpePaintEntry e;
 int runs = 0;

 while (paint_queued > 0 && wpe_paint_idle())
 {
  if (paint_queue[0].at_turn)
   return;
  if (runs >= WPE_PAINT_REPLAY_MAX)
  {
   wpe_paint_trace("paint replay bound reached");
   return;
  }
  wpe_paint_take_at(0, &e);
  wpe_paint_trace("paint replay %s", wpe_paint_label(e.what));
  e.fn(e.data);
  runs++;
 }
 if (wpe_paint_idle())
  wpe_paint_say_lost();
}

/** The replay that was running, kept while a nested one is. */
typedef struct
{
 int active;
 int depth;
 int callbacks;
} PaintReplayMark;

/**
 * wpe_paint_replay_begin - A replay starts: note the level it draws at.
 *
 * What a replay writes itself is the owner's drawing, so it is not a stray;
 * what a box it opens, or a callback under that box, writes is not at its
 * level.
 * Return: the replay that was running, to give back to wpe_paint_replay_end.
 */
static PaintReplayMark wpe_paint_replay_begin(void)
{
 PaintReplayMark before;

 before.active = paint_replay_active;
 before.depth = paint_replay_depth;
 before.callbacks = paint_replay_callbacks;
 paint_replay_active = 1;
 paint_replay_depth = paint_depth;
 paint_replay_callbacks = paint_callbacks;
 wpe_paint_owner_draws(1);
 return before;
}

/** wpe_paint_replay_end - The replay is over: the one under it runs again. */
static void wpe_paint_replay_end(PaintReplayMark before)
{
 wpe_paint_owner_draws(0);
 paint_replay_active = before.active;
 paint_replay_depth = before.depth;
 paint_replay_callbacks = before.callbacks;
}

/**
 * wpe_paint_run_now - Run a paint while the editor is idle, then what it
 * asked for meanwhile.
 */
static void wpe_paint_run_now(WpePaintReplay fn, void *data)
{
 PaintReplayMark before = wpe_paint_replay_begin();

 paint_running = 1;
 fn(data);
 wpe_paint_drain();
 paint_running = 0;
 wpe_paint_replay_end(before);
}

/**
 * wpe_paint_request - Draw now if the editor is idle, else when it is.
 * @fn: the paint; @data: its argument, also what tells two paints of the
 * same function apart; @what: names it in the trace and on the status row,
 * a string that lives as long as the editor.
 *
 * Program output, a stop, a reply or an answer that arrives while a box is
 * up is kept and shown when the box closes, on the window the user then
 * sees.  A paint asked for while another runs is run right after it, never
 * inside it.
 * Return: WPE_PAINT_NOW, WPE_PAINT_DEFERRED or WPE_PAINT_REFUSED.
 */
WpePaintVerdict wpe_paint_request(WpePaintReplay fn, void *data,
                                  const char *what)
{
 if (!fn)
  return WPE_PAINT_REFUSED;
 if (paint_running || !wpe_paint_idle())
  return wpe_paint_keep(fn, data, what);
 wpe_paint_run_now(fn, data);
 return WPE_PAINT_NOW;
}

/**
 * wpe_paint_innermost_slot - The depth of the slot that owns the screen
 * innermost, leaving out the reads of a box's keys.
 *
 * A read slot is only the box below it waiting for a key, so the box is what
 * owns the screen.
 * Return: the depth, or 0 when no box or loop owns it.
 */
static int wpe_paint_innermost_slot(void)
{
 int depth = paint_depth;

 if (depth > WPE_PAINT_DEPTH_MAX)
  depth = WPE_PAINT_DEPTH_MAX;
 while (depth > 0 && paint_slot_kind[depth] == PAINT_SLOT_READ)
  depth--;
 return depth;
}

/**
 * wpe_paint_owner_of - Say what the slot at @depth is to the screen.
 * @depth: a slot, or 0 for none.
 *
 * What the user sees: a box that is drawn on the screen is the only owner
 * whose screen a message must not be written over.  A menu that is running
 * its chosen action is open but hidden, and a loop that runs a program owns
 * the screen with no box on it; what they say is drawn at once.
 * Return: the PaintOwner of the slot.
 */
static PaintOwner wpe_paint_owner_of(int depth)
{
 if (depth == 0 && paint_depth == 0)
  return PAINT_OWNER_NONE;
 if (depth == 0)
  return PAINT_OWNER_BOX;       /* only a read of a prefix key: keep, as ever */
 if (paint_slot_kind[depth] == PAINT_SLOT_LOOP)
  return PAINT_OWNER_LOOP;
 if (paint_slot_hidden[depth])
  return PAINT_OWNER_HIDDEN;
 return PAINT_OWNER_BOX;
}

/**
 * wpe_paint_in_own_replay - Is the code asking running in a replay, at the
 * level the replay began at?
 *
 * A box the replay opened, or a callback under that box, is not at its
 * level: the screen is that box's again.
 */
static int wpe_paint_in_own_replay(void)
{
 return paint_replay_active && paint_depth == paint_replay_depth &&
        paint_callbacks == paint_replay_callbacks;
}

/**
 * wpe_paint_callback_under_slot - Is a callback running that started after
 * the slot at @depth took the screen?
 */
static int wpe_paint_callback_under_slot(int depth)
{
 return paint_callbacks > paint_slot_callbacks[depth];
}

/**
 * wpe_paint_nobox_now - The decision when no drawn box owns the screen.
 * @owner: what owns it innermost.
 * @depth: that owner's slot.
 *
 * A loop's own code, or a menu's chosen action, draws at once; a callback
 * that runs under them waits, as it always did.  With no slot, the user's own
 * key draws at once; a callback draws when a text window is on top.
 * Return: non-zero when the caller draws now.
 */
static int wpe_paint_nobox_now(PaintOwner owner, int depth)
{
 if (owner != PAINT_OWNER_NONE)
  return !wpe_paint_callback_under_slot(depth);
 if (paint_callbacks == 0 && paint_loop_work == 0)
  return 1;
 return wpe_paint_text_on_top();
}

/**
 * wpe_paint_whose_turn - Now or later: the one decision of the owner.
 *
 * In this order: a replay at its own level draws now; a drawn box keeps the
 * paint whoever asks (the box's own key path included); a command that has
 * the terminal keeps it; else wpe_paint_nobox_now decides.
 * Return: non-zero for now, zero for later.
 */
static int wpe_paint_whose_turn(void)
{
 int depth = wpe_paint_innermost_slot();
 PaintOwner owner = wpe_paint_owner_of(depth);

 if (wpe_paint_in_own_replay())
  return 1;
 if (owner == PAINT_OWNER_BOX)
  return 0;
 if (wpe_fd_waiting_for() != NULL)
  return 0;
 return wpe_paint_nobox_now(owner, depth);
}

/**
 * wpe_paint_asker - Who is asking for a paint, for the trace.
 *
 * A row that counts what a box now keeps reads this word: a callback of the
 * loop, work the loop does itself between keys, or the user's own key path.
 * Return: "a callback", "loop work" or "a key".
 */
static const char *wpe_paint_asker(void)
{
 if (paint_callbacks > 0)
  return "a callback";
 if (paint_loop_work > 0)
  return "loop work";
 return "a key";
}

/**
 * wpe_paint_show - Draw now or keep for the key loop, as the owner decides.
 * @fn: the paint; @data: its argument; @what: names it in the trace.
 *
 * For code that is reached from the user's key, from a callback and from a
 * replay (a message, a pane line, the end of a session).  A box drawn on the
 * screen keeps what arrives until it closes, whoever calls; a message said
 * from a menu's chosen action or from a program's run is drawn at once; a
 * paint asked for inside a replay at its level is drawn at once, so the lines
 * of one replay land in the order it wrote them.
 * Return: WPE_PAINT_NOW, WPE_PAINT_DEFERRED or WPE_PAINT_REFUSED.
 */
WpePaintVerdict wpe_paint_show(WpePaintReplay fn, void *data,
                               const char *what)
{
 if (!fn)
  return WPE_PAINT_REFUSED;
 if (!wpe_paint_whose_turn())
 {
  wpe_paint_trace("paint show kept %s from %s", wpe_paint_label(what),
                  wpe_paint_asker());
  return wpe_paint_keep(fn, data, what);
 }
 wpe_paint_trace("paint show now %s", wpe_paint_label(what));
 if (paint_running)
  fn(data);
 else
  wpe_paint_run_now(fn, data);
 return WPE_PAINT_NOW;
}

/**
 * wpe_paint_flush - Send what the editor drew to the screen.
 *
 * The one flush: e_refresh() expands to it, so every content flush of the
 * editor passes the owner, on the terminal, X11 and Wayland alike.  The
 * display's own refreshes (an expose, a frame) call the display directly.
 * Return: what the display's refresh returned, 0 when none is known.
 */
int wpe_paint_flush(void)
{
 if (!paint_desk_known || !paint_desk.flush)
  return 0;
 if (paint_flush_held > 0)
 {
  paint_flush_owed++;
  wpe_paint_trace("paint flush held");
  return 0;
 }
 wpe_paint_trace("paint flush");
 return paint_desk.flush();
}

/**
 * wpe_paint_flush_hold - Hold the flushes of a step that draws in parts, then send one.
 * @on: non-zero at the start of the step, zero at its end; it nests.
 *
 * What the user gets: a step that gives a place back and draws at another (a dialog moved over the windows)
 * is one picture on the screen and not one for each part, so nothing blinks.  The flushes asked for
 * meanwhile are counted, and one flush goes out when the last hold ends.
 */
void wpe_paint_flush_hold(int on)
{
 if (on)
 {
  paint_flush_held++;
  return;
 }
 if (paint_flush_held > 0 && --paint_flush_held == 0 && paint_flush_owed > 0)
 {
  wpe_paint_trace("paint flush owed %d, sent once", paint_flush_owed);
  paint_flush_owed = 0;
  wpe_paint_flush();
 }
}

/**
 * wpe_paint_activity - Cells written plus terminal bytes sent so far.
 */
static unsigned long wpe_paint_activity(void)
{
 return wpe_paint_cells + wpe_paint_writes;
}

/**
 * wpe_paint_owner_draws - The owner's own drawing starts (@on) or ends.
 * @on: non-zero at the start, zero at the end.
 *
 * The layout walk, a box's draw and a replay bracket what they write, so the
 * stray net does not take it for a paint that went round the box.  It nests.
 */
void wpe_paint_owner_draws(int on)
{
 if (on)
 {
  if (paint_owner_drawing++ == 0)
   paint_owner_start = wpe_paint_activity();
  return;
 }
 if (paint_owner_drawing == 0)
 {
  wpe_paint_trace("owner draws unbalanced");
  return;
 }
 if (--paint_owner_drawing == 0)
  paint_activity_excused += wpe_paint_activity() - paint_owner_start;
}

/**
 * wpe_paint_loop_work - The loop's own work that is no callback runs (@on)
 * or is over.
 * @on: non-zero at the start, zero at the end.
 */
void wpe_paint_loop_work(int on)
{
 if (on)
  paint_loop_work++;
 else if (paint_loop_work > 0)
  paint_loop_work--;
}

/** wpe_paint_work_begin - The loop's hook: its own work starts. */
static void wpe_paint_work_begin(void)
{
 wpe_paint_loop_work(1);
}

/** wpe_paint_work_end - The loop's hook: its own work is over. */
static void wpe_paint_work_end(void)
{
 wpe_paint_loop_work(0);
}

/**
 * wpe_paint_slot_drawn - A box's slot is drawn on the screen, or is not.
 * @slot: the depth the box took.
 * @drawn: non-zero for drawn; zero for a menu running its action or a box
 *         that no longer fits.
 *
 * The layout tells it in the same step it changes the box, so a message said
 * from the action a menu runs is not kept for the menu.
 */
void wpe_paint_slot_drawn(int slot, int drawn)
{
 if (slot < 1 || slot > paint_depth || slot > WPE_PAINT_DEPTH_MAX)
  return;
 paint_slot_hidden[slot] = !drawn;
}

/**
 * wpe_paint_stray_count - How many callbacks drew under a drawn box so far.
 *
 * For the unit tests and for a run that counts them from the trace.
 */
int wpe_paint_stray_count(void)
{
 return paint_strays;
}

/**
 * wpe_paint_replay_if_idle - Draw what waited behind a box.
 *
 * Called at the end of the outermost callback and by the key loop's turn.
 * The user then sees the build's end, the stop, the reply or the output that
 * came while the box was up.  It only draws: work that reads keys stays in
 * the queue for the turn.
 */
static void wpe_paint_replay_if_idle(void)
{
 PaintReplayMark before;

 if (paint_running || !wpe_paint_idle())
  return;
 before = wpe_paint_replay_begin();
 paint_running = 1;
 wpe_paint_drain();
 paint_running = 0;
 wpe_paint_replay_end(before);
}

/**
 * wpe_paint_turn_keys_wait - Is something typed that must be read before the turn's work?
 *
 * What the user gets: a key typed before the answer's box is handled first,
 * whole, and the box never swallows it.  Everything the display already has
 * typed (an Esc among it, kept as a key here and not as a stop) is taken into
 * the owner's queue of kept keys, which the editor's readers give back before
 * they ask the display.  The turn's work then waits for the next round.  A key
 * that has only half arrived (an Esc that may begin an arrow) was typed before
 * the box too: its end is awaited here, or its own short time, or the box
 * would open and drop the Esc that was to cancel the task.
 * Return: non-zero when keys are kept.
 */
static int wpe_paint_turn_keys_wait(void)
{
 if (paint_asking > 0)
  return 0;          /* what is kept waits for the window: the question's turn work goes on */
 if (wpe_paint_keys_kept() > 0)
  return 1;
 if (!paint_desk_known || !paint_desk.typed_take)
  return 0;
 paint_kept_take_display(PAINT_TAKE_ESC_IS_A_KEY);
 while (wpe_paint_keys_kept() == 0 && paint_await_half_key())
  paint_kept_take_display(PAINT_TAKE_ESC_IS_A_KEY);
 return wpe_paint_keys_kept() > 0;
}

/**
 * wpe_paint_turn_may_run - May the oldest kept turn entry run now?
 *
 * A turn entry runs with no callback and no loop work running (a nested key
 * loop reached from one would run it inside the callback) and with no key
 * waiting to be read first.
 * Return: non-zero when it may.
 */
static int wpe_paint_turn_may_run(void)
{
 if (paint_callbacks > 0 || paint_loop_work > 0)
 {
  wpe_paint_trace("paint turn refused in a callback");
  return 0;
 }
 if (wpe_paint_ask_stream())
 {
  wpe_paint_trace("paint turn waits for a paste");
  return 0;
 }
 if (wpe_paint_turn_keys_wait())
 {
  wpe_paint_trace("paint turn waits for keys");
  return 0;
 }
 return 1;
}

/**
 * paint_turn_entry_idle - May an entry of the turn's queue run now?
 * @needs_text: whether the work draws in a text window.
 *
 * Work that needs no text window runs at the turn of every key loop, so a
 * notice or what follows a build is not held until the user brings a text
 * window back on top.  Work that draws in one waits for it, as a paint does.
 * Return: non-zero when the entry may run.
 */
static int paint_turn_entry_idle(int needs_text)
{
 if (needs_text)
  return wpe_paint_idle();
 return wpe_paint_desk_idle();
}

/**
 * wpe_paint_turn_show_notice - Show the oldest notice kept, when the user has
 * stopped typing.
 *
 * An error a background task reported opens as the same box it would have
 * been, between two keys, in whatever window the user is in.  One notice per
 * round, and none while the user is typing.
 * Return: 1 when a notice was given to the desk, 0 when none is owed or it
 * must wait.
 */
static int wpe_paint_turn_show_notice(void)
{
 char text[WPE_PAINT_NOTICE_TEXT];
 int kind = WPE_PAINT_NOTICE_COUNT;

 if (paint_notice_n == 0 && paint_notice_dropped == 0)
  return 0;
 if (!paint_turn_entry_idle(0))
  return 0;
 if (!wpe_paint_turn_may_run())
 {
  /* A key or a paste is why: the pause starts again with it, and the timer
     must be there to end it. */
  if (!paint_notice_quiet_over())
   paint_notice_quiet_arm();
  return 0;
 }
 if (!paint_notice_quiet_over())
 {
  paint_notice_quiet_arm();
  return 0;
 }
 if (!paint_desk_known || !paint_desk.show_notice)
  return 0;
 if (!wpe_paint_notice_take(text, sizeof text, &kind))
  return 0;
 wpe_paint_trace("paint turn notice");
 paint_desk.show_notice(text, kind);
 return 1;
}

/**
 * wpe_paint_turn_run_first - Run the oldest kept entry whose need is met here.
 *
 * An entry whose need is not met (it wants a text window and none is on top)
 * is stepped over and keeps its place, so it never holds the work behind it.
 * The entry is taken off before it runs, so one that asks for itself is kept
 * again.  It runs outside the replay bracket, as the handling of the user's
 * own key does.
 * Return: 1 when an entry ran, 0 when none could: the queue is empty, the
 * first entry left is a paint, or it must wait.
 */
static int wpe_paint_turn_run_first(void)
{
 WpePaintEntry e;
 int at = 0;

 while (at < paint_queued && !paint_turn_entry_idle(paint_queue[at].needs_text))
  at++;
 if (at >= paint_queued || !paint_queue[at].at_turn)
  return 0;
 if (!wpe_paint_turn_may_run())
  return 0;
 wpe_paint_take_at(at, &e);
 wpe_paint_trace("paint turn %s", wpe_paint_label(e.what));
 e.fn(e.data);
 return 1;
}

/**
 * wpe_paint_turn - The key loop's turn: run what waits, oldest first.
 *
 * Called at the top of the text window's key round and by a panel's key read,
 * between two keys: no callback is running, no descriptor is busy and no box
 * owns the screen.  Paints that came behind a box are drawn, a notice a
 * background task reported is shown as its box, and work that reads keys is
 * run, in the order asked.  Work it must not run yet is left kept.  When it
 * ends it notes how many requests it has seen, so a display wait only ends
 * early for a request made after it.
 * Return: how many notices and entries ran.
 */
int wpe_paint_turn(void)
{
 int runs = 0;
 int ran;
 int total = 0;

 paint_turns_run++;
 if (!paint_turn_running && !paint_running)
 {
  paint_turn_running = 1;
  do
  {
   wpe_paint_replay_if_idle();
   if (runs++ >= WPE_PAINT_REPLAY_MAX)
   {
    wpe_paint_trace("paint replay bound reached");
    break;
   }
   ran = wpe_paint_turn_show_notice();
   if (wpe_paint_turn_run_first())
    ran++;
   total += ran;
  } while (ran);
  paint_turn_running = 0;
 }
 paint_turns_seen = paint_turns_asked;
 paint_turns_desk_seen = paint_turns_desk_asked;
 return total;
}

/**
 * wpe_paint_desk_work_waits - Is work that needs no text window waiting?
 *
 * A notice kept, a count of refused notices owed, or an entry asked for every
 * turn.  The menu bar of the empty desk asks before it reads a key.
 */
int wpe_paint_desk_work_waits(void)
{
 int i;

 if (paint_notice_n > 0 || paint_notice_dropped > 0)
  return 1;
 for (i = 0; i < paint_queued; i++)
 {
  if (paint_queue[i].at_turn && !paint_queue[i].needs_text)
   return 1;
 }
 return 0;
}

/**
 * wpe_paint_wait_begin - A display reader is about to wait: note what it has seen.
 *
 * Return: the mark to give wpe_paint_wait_notice after the wait.
 */
WpeWaitMark wpe_paint_wait_begin(void)
{
 WpeWaitMark mark;

 mark.top = wpe_paint_top_count();
 mark.turns = paint_turns_seen;
 mark.desk = paint_turns_desk_seen;
 return mark;
}

/**
 * paint_wait_round - Must the key loop go round for what happened during a wait?
 * @before: the mark wpe_paint_wait_begin gave.
 *
 * What the user gets: the window they were in is back when a build ends, an
 * answer's tooltip opens at once with no key pressed, and an error a
 * background task reported opens when they have stopped typing, in whatever
 * window they are in.  One rule for the three displays.  Only the editor's own
 * loop, at depth 0, is told, and a panel's read for work that needs no text
 * window; a box keeps both behind itself.  A request counts once, when it was
 * asked after the last turn, and only while the editor can serve it, so a
 * reader that is told cannot spin on an entry that stays kept.
 * Return: WPE_TOP_CHANGED, or 0.
 */
static int paint_wait_round(const WpeWaitMark *before)
{
 if (paint_depth != 0)
 {
  if (paint_depth == paint_told_depth && wpe_fd_waiting_for() == NULL &&
      paint_turns_desk_asked != before->desk)
  {
   wpe_paint_trace("wait notice desk work");
   return WPE_TOP_CHANGED;
  }
  return 0;
 }
 if (wpe_paint_top_count() != before->top)
  return WPE_TOP_CHANGED;
 if (paint_turns_desk_asked != before->desk && wpe_paint_desk_idle())
 {
  wpe_paint_trace("wait notice turn");
  return WPE_TOP_CHANGED;
 }
 if (paint_turns_asked != before->turns && wpe_paint_idle())
 {
  wpe_paint_trace("wait notice turn");
  return WPE_TOP_CHANGED;
 }
 return 0;
}

/**
 * wpe_paint_wait_notice - Did something happen during a display reader's wait
 * that ends it with no key from the display?
 * @before: the mark wpe_paint_wait_begin gave.
 *
 * What the user gets: a key typed while a callback saved a file or changed a
 * text is acted on at once.  A long work keeps the keys it finds typed, so the
 * display has none left to report and the wait would go on until the next key.
 * Any reader is told, a box's too: the key is the one it waits for.
 * Return: WPE_TOP_CHANGED when the loop goes round (see paint_wait_round),
 * WPE_KEYS_KEPT when a kept key can be read, or 0.
 */
int wpe_paint_wait_notice(const WpeWaitMark *before)
{
 int round = paint_wait_round(before);

 if (round)
  return round;
 if (paint_hold_depth == 0 && wpe_paint_keys_give_back())   /* a question reads no kept key */
 {
  wpe_paint_trace("wait notice kept key");
  return WPE_KEYS_KEPT;
 }
 return 0;
}

/**
 * paint_turn_work_kept - Is anything kept for the key loop's turn?
 *
 * A notice, a count of refused notices owed, or a turn entry of either kind.
 */
static int paint_turn_work_kept(void)
{
 int i;

 if (paint_notice_n > 0 || paint_notice_dropped > 0)
  return 1;
 for (i = 0; i < paint_queued; i++)
 {
  if (paint_queue[i].at_turn)
   return 1;
 }
 return 0;
}

/**
 * wpe_paint_read_gave_no_key - What was typed gave the reader no key: a paste
 * that ended, a click that is dropped.
 *
 * The turn does not run while a paste streams or something typed waits, so
 * work asked meanwhile is still kept and no key follows to bring the loop
 * round for it.  This asks for the round once, so the user need not type
 * another key.
 * Return: WPE_TOP_CHANGED when the reader is to go round, else 0.
 */
int wpe_paint_read_gave_no_key(void)
{
 WpeWaitMark mark = wpe_paint_wait_begin();

 if (!paint_turn_work_kept())
  return 0;
 paint_turns_asked++;
 paint_turns_desk_asked++;
 return wpe_paint_wait_notice(&mark);
}

/**
 * wpe_paint_stray_unowned - Activity nobody owned since the program began.
 */
static unsigned long wpe_paint_stray_unowned(void)
{
 return wpe_paint_activity() - paint_activity_excused;
}

/**
 * wpe_paint_stray_watch - A callback starts: note whether it runs under a
 * drawn box, and what has been written so far.
 *
 * Only a callback that started after the innermost box opened is watched; the
 * box's own callback (the one that opened it) is not under it.  Run before
 * anything is changed: the net only looks, in this pass nothing is dropped
 * or repaired.
 */
static void wpe_paint_stray_watch(void)
{
 int level = paint_callbacks - 1;
 int depth = wpe_paint_innermost_slot();

 if (level < 0 || level >= PAINT_CALLBACK_TRACK_MAX)
  return;
 paint_callback_tracked[level] = 0;
 if (depth == 0 || wpe_paint_owner_of(depth) != PAINT_OWNER_BOX)
  return;
 if (!wpe_paint_callback_under_slot(depth))
  return;
 paint_callback_tracked[level] = 1;
 paint_callback_mark[level] = wpe_paint_stray_unowned();
}

/**
 * wpe_paint_stray_check - A callback returns: say if it drew under a drawn
 * box.
 *
 * What the user would see: a callback (a debugger that ended, a reply) wrote
 * cells or sent bytes to the terminal while a box was on the screen, so the
 * box may no longer be whole.  The owner writes `paint stray under <box>` to
 * the trace and counts it; this pass does nothing else about it.
 */
static void wpe_paint_stray_check(void)
{
 int level = paint_callbacks - 1;
 unsigned long now;

 if (level < 0 || level >= PAINT_CALLBACK_TRACK_MAX)
  return;
 if (!paint_callback_tracked[level])
  return;
 paint_callback_tracked[level] = 0;
 now = wpe_paint_stray_unowned();
 if (now == paint_callback_mark[level])
  return;
 paint_strays++;
 paint_activity_excused += now - paint_callback_mark[level];
 wpe_paint_trace("paint stray under %s",
                 wpe_paint_label(paint_slot_what[wpe_paint_innermost_slot()]));
}

/**
 * wpe_paint_callback_enter - The loop starts a callback (a descriptor's or a
 * timer's).
 *
 * Until the matching leave, wpe_paint_in_callback says so, and the paints the
 * callback asks for while a box, a run or a command has the screen are kept.
 */
static void wpe_paint_callback_enter(void)
{
 paint_callbacks++;
 wpe_paint_stray_watch();
}

/**
 * wpe_paint_callback_leave - A callback of the loop has returned.
 *
 * When it was the outermost one and the editor is idle, what it (or an
 * earlier one) asked to draw while the screen was not the editor's is shown
 * now: the user sees the build's end or the reply the moment it can be
 * drawn, not at the next key.  A callback that ran inside a box's own key
 * wait leaves the paints kept: the key loop shows them when the box closes.
 */
static void wpe_paint_callback_leave(void)
{
 wpe_paint_stray_check();
 if (paint_callbacks > 0)
  paint_callbacks--;
 if (paint_callbacks > 0)
  return;
 wpe_paint_replay_if_idle();
}

/**
 * wpe_paint_in_callback - Is a callback of the loop running?
 *
 * A message said from a callback while a box owns the screen waits for the
 * box; the same message said from the user's own key is drawn at once.
 * Return: non-zero inside a callback.
 */
int wpe_paint_in_callback(void)
{
 return paint_callbacks > 0;
}

/**
 * wpe_paint_chrome_suppress - Keep the scrollbar overlay off (@on non-zero)
 * or let it draw again.
 *
 * The User Screen and a scrollbar drag own the whole window: the overlay
 * drawn over it would bleed onto the program's screen.
 */
void wpe_paint_chrome_suppress(int on)
{
 paint_chrome_off = on;
}

/** wpe_paint_chrome_suppressed - Is the scrollbar overlay kept off? */
int wpe_paint_chrome_suppressed(void)
{
 return paint_chrome_off;
}
