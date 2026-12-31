/* we_cancel.c -- the one owner of the key that ends a running activity.
   See we_cancel.h for what the user gets from it.

   Copyright (C) 2026 Juan Manuel Méndez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later. */

#include "messages.h"
#include "edit.h"
#include "we_cancel.h"
#include "we_rowkey.h"
#include "we_fdloop.h"    /* wpe_clock_ms */
#include "we_ai.h"       /* the assistant's claims (guarded by WPE_AI) */

/* How the trace names the key that arrived: what the user pressed, and the
   Esc that a click on the bottom row comes back as. */
#define E_CANCEL_KEY_ESC      "esc"
#define E_CANCEL_KEY_CTRL_C   "ctrl-c"
#define E_CANCEL_KEY_CLICK    "esc-click"
/* What the trace adds when the key ended nothing: the claim's end was
   already on its way, or its cancel delivered a result that had ended
   behind a box instead of cancelling. */
#define E_CANCEL_STATE_ENDING "ending"
#define E_CANCEL_STATE_HELD   "held"
/* How many claims the table holds. */
#define E_CANCEL_CLAIM_COUNT  (sizeof wpe_cancel_claims / sizeof wpe_cancel_claims[0])

/* What the cancel just called did, for the trace line that follows it.  Two
   claims (the build and the debugger start) can find their result waiting
   behind a box: their cancel then delivers that result instead of ending
   anything, and their adapter says so here.  Written and read inside one
   call of e_cancel_key, in the editor's key loop. */
static int e_cancel_delivered_held;

/**
 * e_cancel_build - End the build the user is waiting for.
 * @top: the window on top; the build writes its own.
 */
static void e_cancel_build(FENSTER *top)
{
 (void)top;
 e_cancel_delivered_held = e_build_result_held();
 e_build_cancel();
}

/**
 * e_cancel_debugger_start - End a debugger that has not answered.
 * @top: the window on top; the start writes its own.
 */
static void e_cancel_debugger_start(FENSTER *top)
{
 (void)top;
 e_cancel_delivered_held = e_d_start_result_held();
 e_d_start_cancel();
}

/**
 * e_cancel_scala_setup - End the scala-cli setup that runs before Metals or
 * a Scala debug session.  One claim, two setups: the language server's and
 * the debugger's both go, as they did before the table.
 * @top: the window on top; the setup writes its own.
 */
static void e_cancel_scala_setup(FENSTER *top)
{
 (void)top;
 e_scala_setup_cancel();
}

/**
 * e_cancel_build_server - Give up on the Scala build server's answer.
 * @top: the window on top; the build server writes its own.
 */
static void e_cancel_build_server(FENSTER *top)
{
 (void)top;
 e_d_bsp_cancel();
}

/**
 * e_cancel_language_server - Give up on the answer a language server owes.
 * @top: the window on top; the answer was asked from another one.
 */
static void e_cancel_language_server(FENSTER *top)
{
 (void)top;
 e_lsp_answer_cancel();
}

/**
 * e_cancel_compile_for_debug - End the compile that a debug session waits for.
 * @top: the window on top; the compile writes its own.
 */
static void e_cancel_compile_for_debug(FENSTER *top)
{
 (void)top;
 e_d_compile_cancel();
}

/**
 * e_cancel_debugger_answer - Give up on the debugger's answer at a stop.
 * @top: the window on top; the answer was asked from another one.
 */
static void e_cancel_debugger_answer(FENSTER *top)
{
 (void)top;
 e_d_answer_cancel();
}

#ifdef WPE_AI
/**
 * e_cancel_assistant_task - End the assistant's background task.
 * @top: the window on top, which the task may have locked.
 */
static void e_cancel_assistant_task(FENSTER *top)
{
 (void)top;
 wpe_ai_cancel();
}

/**
 * e_cancel_assistant_turn - Ask the hosted engine to stop its turn, keeping
 * the session alive for the next task.
 * @top: the window on top; the turn writes to its pane.
 */
static void e_cancel_assistant_turn(FENSTER *top)
{
 (void)top;
 wpe_ai_host_interrupt();
}
#endif

/**
 * e_cancel_always - The claim is always part of a debug start.
 */
static int e_cancel_always(void)
{
 return(1);
}

/**
 * e_cancel_build_is_for_session - Does the build that runs lead to a debug
 * session?  A build the debugger asked for does; F9 and Alt-C do not.
 */
static int e_cancel_build_is_for_session(void)
{
#ifdef DEBUGGER
 return(e_d_build_starts_session());
#else
 return(0);
#endif
}

/* The claims, in the order one key walks them.  A row sits under the guard
   of the module that owns the activity, so a build without a feature has no
   claim it could not answer.  The fields say what the user sees: what names
   the activity in its lines and in the trace, row_wait a waiting line that
   ticks on the bottom row, front_only a claim that answers a key typed in
   its own window only. */
static const WpeCancelClaim wpe_cancel_claims[] = {
#ifdef PROG
 { "the build", WPE_CANCEL_ESC, 0, 0,
   e_build_busy, e_build_ending, e_messages_window_on_top, e_cancel_build,
   e_cancel_build_is_for_session },
#endif
#ifdef DEBUGGER
 { "the debugger start", WPE_CANCEL_ESC, 0, 0,
   e_d_start_busy, e_d_start_ending, e_messages_window_on_top,
   e_cancel_debugger_start, e_cancel_always },
 { "scala-cli setup", WPE_CANCEL_ESC, 0, 0,
   e_scala_setup_busy_any, NULL, e_messages_window_on_top,
   e_cancel_scala_setup, e_cancel_always },
 { "the build server", WPE_CANCEL_ESC, 1, 0,
   e_d_bsp_busy, NULL, NULL, e_cancel_build_server, e_cancel_always },
 { "the language server", WPE_CANCEL_ESC, 1, 0,
   e_lsp_answer_busy, NULL, NULL, e_cancel_language_server },
 { "the compile for debug", WPE_CANCEL_ESC, 0, 0,
   e_d_compile_busy, NULL, e_messages_window_on_top,
   e_cancel_compile_for_debug, e_cancel_always },
 { "the debugger's answer", WPE_CANCEL_ESC | WPE_CANCEL_CTRL_C, 1, 0,
   e_d_answer_busy, NULL, NULL, e_cancel_debugger_answer },
#endif
#ifdef WPE_AI
 { "the assistant's task", WPE_CANCEL_ESC, 0, 0,
   wpe_ai_cancellable, NULL, wpe_ai_task_in_front, e_cancel_assistant_task },
 { "the assistant's turn", WPE_CANCEL_ESC, 0, 0,
   wpe_ai_host_turn_active, wpe_ai_host_interrupt_pending,
   wpe_ai_chat_pane_in_front, e_cancel_assistant_turn },
 { "the chat pane", WPE_CANCEL_ESC, 0, 1,
   wpe_ai_chat_pane_open, NULL, wpe_ai_chat_pane_in_front,
   wpe_ai_chat_pane_close },
#endif
};

/**
 * e_cancel_debug_start - End the start of the debugger that waits, as Esc
 * does, from Debug > Quit and its keys.
 * @top: the window on top.
 *
 * What the user gets: Quit during a start (the debugger's, scala-cli's, the
 * build server's or the compile's) gives it up and Messages says it was
 * cancelled, whichever step of the start the wait is in.
 * Return: 1 when a start was ended or released, else 0.
 */
int e_cancel_debug_start(FENSTER *top)
{
 unsigned i;

 for (i = 0; i < E_CANCEL_CLAIM_COUNT; i++)
 {
  const WpeCancelClaim *c = &wpe_cancel_claims[i];

  if (!c->debug_start || !c->debug_start() || !c->busy())
   continue;
  if (c->ending && c->ending())
   return(1);
  c->cancel(top);
  return(1);
 }
 return(0);
}

/**
 * e_cancel_key_bit - The bit of @c in the table's key masks.
 * @c: the key the reader returned.
 * Return: WPE_CANCEL_ESC, WPE_CANCEL_CTRL_C, or 0 for a key no claim lists.
 */
static unsigned e_cancel_key_bit(int c)
{
 if (c == WPE_ESC)
  return(WPE_CANCEL_ESC);
 if (c == CtrlC)
  return(WPE_CANCEL_CTRL_C);
 return(0);
}

/**
 * e_cancel_key_name - How the trace names the key that arrived.
 * @bit: the key's bit; @by_click: this Esc is a click on the bottom row,
 * which the display's reader reports as one.
 * Return: the trace's word for it.
 */
static const char *e_cancel_key_name(unsigned bit, int by_click)
{
 if (bit == WPE_CANCEL_CTRL_C)
  return(E_CANCEL_KEY_CTRL_C);
 return(by_click ? E_CANCEL_KEY_CLICK : E_CANCEL_KEY_ESC);
}

/**
 * e_cancel_claim_in_front - Is this claim's promise in the window on top?
 * @claim: the claim; @top: the window on top.
 * Return: 1 when the claim says where its promise is and the user sees it.
 */
static int e_cancel_claim_in_front(const WpeCancelClaim *claim,
                                   const FENSTER *top)
{
 return(claim->in_front != NULL && claim->in_front(top));
}

/**
 * e_cancel_claim_takes - Does this claim answer the key?
 * @claim: the claim; @top: the window on top; @bit: the key's bit.
 *
 * A claim answers when it lists the key and has something to end.  One that
 * is only for its own window answers there alone: from any other window the
 * key goes on to the next claim, so Esc in a file never closes a pane the
 * user is not looking at.
 * Return: 1 when this claim takes the key.
 */
static int e_cancel_claim_takes(const WpeCancelClaim *claim,
                                const FENSTER *top, unsigned bit)
{
 if ((claim->keys & bit) == 0)
  return(0);
 if (claim->busy == NULL || !claim->busy())
  return(0);
 if (claim->front_only && !e_cancel_claim_in_front(claim, top))
  return(0);
 return(1);
}

/**
 * e_cancel_next - The claim this key ends.
 * @top: the window on top; @c: the key the reader returned.
 *
 * The walk is the table's order: the first claim that lists the key and has
 * something to end.  Nothing a claim owns is read by another, so the order
 * in the table is the whole answer to "which of two running activities does
 * Esc end".
 * Return: the claim, or NULL when the key is the editor's.
 */
const WpeCancelClaim *e_cancel_next(const FENSTER *top, int c)
{
 unsigned bit = e_cancel_key_bit(c);
 size_t i;

 if (bit == 0)
  return(NULL);
 for (i = 0; i < E_CANCEL_CLAIM_COUNT; i++)
 {
  if (e_cancel_claim_takes(&wpe_cancel_claims[i], top, bit))
   return(&wpe_cancel_claims[i]);
 }
 return(NULL);
}

/**
 * e_cancel_is_next - Would Esc end the claim named @what before any other?
 * @top: the window on top; @what: a claim's name as the table spells it.
 *
 * A line that promises the key asks this first, so what the bottom row says
 * and what Esc does cannot drift apart.
 * Return: 1 when Esc ends @what now.
 */
int e_cancel_is_next(const FENSTER *top, const char *what)
{
 const WpeCancelClaim *claim = e_cancel_next(top, WPE_ESC);

 return(claim != NULL && strcmp(claim->what, what) == 0);
}

/**
 * e_cancel_rank - Where the claim named @what stands in the order Esc walks.
 * @what: a claim's name as the table spells it.
 *
 * Messages shows the waiting lines in this order, so the bottom line is the
 * one the next Esc ends.  The table stays the only order: this only reads it.
 * Return: 0 for the first claim, 1 for the next, and so on; WPE_CANCEL_NO_RANK
 * when the table has no such claim (a build without that module).
 */
int e_cancel_rank(const char *what)
{
 size_t i;

 for (i = 0; i < E_CANCEL_CLAIM_COUNT; i++)
  if (strcmp(wpe_cancel_claims[i].what, what) == 0)
   return((int)i);
 return(WPE_CANCEL_NO_RANK);
}

/**
 * e_cancel_trace - Say in the trace which claim took the key.
 * @claim: the claim; @key_name: the trace's word for the key; @state: what
 * the key did not do, or NULL for a cancel that was asked of the module.
 *
 * Written only while XWPE_UI_TRACE names a file, as every trace line of the
 * editor is.  A row reads there which of two running activities the key
 * ended; a user chasing "why did nothing happen" reads that the end was
 * already on its way.
 */
static void e_cancel_trace(const WpeCancelClaim *claim, const char *key_name,
                           const char *state)
{
 if (state == NULL)
  wpe_ui_trace("e_cancel_key what=%s key=%s", claim->what, key_name);
 else
  wpe_ui_trace("e_cancel_key what=%s key=%s %s", claim->what, key_name, state);
}

/**
 * e_cancel_key - One key the editor read: does it end a running activity?
 * @top: the window on top; @c: the key; @by_click: this Esc is a click on
 * the bottom row past the last hint, which the display's reader reports as
 * an Esc.
 *
 * The one place a key ends something the user started.  A claim whose end is
 * already on its way keeps the key and does nothing: the user asked for that
 * end once, and answering a second ask would end an activity he can still
 * see running.  A key no claim takes is the editor's, and goes on to the
 * text, to a menu or to the walk out of the loop.
 * Return: 1 when the key was taken.
 */
int e_cancel_key(FENSTER *top, int c, int by_click)
{
 const WpeCancelClaim *claim = e_cancel_next(top, c);
 const char *key_name;
 int held;

 if (claim == NULL)
  return(0);
 key_name = e_cancel_key_name(e_cancel_key_bit(c), by_click);
 if (claim->ending != NULL && claim->ending())
 {
  e_cancel_trace(claim, key_name, E_CANCEL_STATE_ENDING);
  return(1);
 }
 e_cancel_delivered_held = 0;
 claim->cancel(top);
 held = e_cancel_delivered_held;
 e_cancel_trace(claim, key_name, held ? E_CANCEL_STATE_HELD : NULL);
 return(1);
}

/* ---- work that holds the key loop ---- */

/* How often an ask looks at the keys: under the decoder's deadline for a
   lone Esc (25 ms), so an Esc and the letter after it are not one Alt key.
   The bottom row stays quiet for the first WORK_QUIET_MS, then turns once a
   second. */
#define WORK_LOOK_MS   20
#define WORK_QUIET_MS  300
#define WORK_SAY_MS    1000
#define WORK_MS_PER_S  1000
/* The test hold of a work: $XWPE_UI_HOLD="work <what>=<fifo>". */
#define WORK_HOLD_FMT  "work %s"
#define WORK_HOLDS     2
/* The bottom row of a work: its name, the seconds, and the key that stops it. */
#define WORK_ROW_FMT   "%s, %ld s%s"
#define WORK_ROW_ESC   ". Esc stops it"
/* What the screen's owner calls the key hints drawn after a work, in its trace. */
#define WORK_HINTS_WHAT "the key hints"

/* The innermost open work, and what the user asked of the outermost one: a
   stop lasts until its end. */
static WpeWork *e_work_top;
static int e_work_stopped;
static int e_work_dropped;
static int e_work_last_dropped;      /* what the last outermost work dropped, for its command's line */
static int e_work_carried;           /* and what the works before it in the same command did */
static int e_work_closed;
static int e_work_slow_place;        /* the last File Manager work had a step that blocked: the next says its row at once */

/** e_work_clock - The clock of the asks, in milliseconds. */
static long e_work_clock(void)
{
 return((long)wpe_clock_ms());
}

/** e_work_note_step - A step of the work @o ended at @now: note whether it held the editor for long. */
static void e_work_note_step(WpeWork *o, long now)
{
 if (now - o->asked_ms >= WORK_QUIET_MS)
  o->blocked = 1;
}

/**
 * e_work_shielded - Does something around the ask make it answer 0?
 * @w: the innermost work.
 * Return: 1 inside a WHOLE level or one that is finished, however far out.
 */
static int e_work_shielded(const WpeWork *w)
{
 for (; w != NULL; w = w->outer)
 {
  if ((w->flags & WPE_WORK_WHOLE) || w->finished)
   return(1);
 }
 return(0);
}

/**
 * e_work_outermost - The work that owns the bottom row, the looks and the stop.
 * @w: the innermost work.  An inner work only asks.
 */
static WpeWork *e_work_outermost(WpeWork *w)
{
 while (w->outer != NULL)
  w = w->outer;
 return(w);
}

/**
 * e_work_say - Say on the bottom row that the work runs and for how long.
 * @w: the work; @now: the clock.
 *
 * The user sees a long work is alive, and which key stops it.
 */
static void e_work_say(WpeWork *w, long now, int shielded)
{
 static const WpeRowKey stops = { "Esc", WPE_ESC, 0 };
 char line[160];
 long secs = (now - w->begun_ms) / WORK_MS_PER_S;

 if (!WpeEditor || !WpeEditor->fb)
  return;
 w->said_ms = now;
 if (e_status_holds() && !e_status_held_is(w->row))
  return;                            /* a line another part of the editor said stays */
 w->said = 1;
 WPE_FMT_SHOWN(line, WORK_ROW_FMT, w->what, secs,
               shielded ? "" : WORK_ROW_ESC);
 WPE_FMT_SHOWN(w->row, "%s", line);
 if (!shielded)
  e_row_keys(line, &stops, 1);
 e_status_say_when_free(line);      /* the screen's owner draws it now or when the screen is free */
}

/**
 * e_work_hints_back - Draw the key hints on the bottom row again.
 * @data: unused.  Run by the screen's owner (wpe_paint_show), never called
 * from the work, which may run inside a callback.
 */
static void e_work_hints_back(void *data)
{
 (void)data;
 if (!WpeEditor || !WpeEditor->fb)
  return;
 e_pr_uul(WpeEditor->fb);
 e_refresh();
}

/**
 * e_work_look - Look at the keys, and take the stop if the user gave it.
 * @w: the innermost work; @now: the clock; @esc_stops: this level may stop.
 *
 * An Esc found while the work is not armed is a key like any other: the first
 * look that finds none arms it.  The @last look has the key that is arriving whole.
 */
static void e_work_look(WpeWork *w, long now, int esc_stops, int last)
{
 int dropped = 0, esc, mode;

 w->looked_ms = now;
 if (w->held > 0)
 {
  w->held--;
  wpe_paint_test_hold_again(w->hold);
 }
 mode = 0;
 if (esc_stops && w->armed)
  mode = (w->flags & WPE_WORK_DROPS_KEYS) ? WPE_LOOK_ESC_OR_CTRL_C : WPE_LOOK_ESC_ONLY;
 if (last)
  esc = wpe_paint_keys_look_whole(mode, &dropped);
 else
  esc = wpe_paint_keys_look(mode, &dropped);
 if (!esc)
  w->armed = 1;
 if (esc && esc_stops && w->armed && !e_work_stopped)
 {
  e_work_stopped = 1;
  e_work_dropped = dropped;
  wpe_ui_trace("work stopped %s ms=%ld", w->what, now - w->begun_ms);
 }
}

/**
 * e_work_take_ahead - Keep what was typed before the outermost work began.
 * @w: the work, not yet open.
 *
 * An Esc among it never stops the work.  A Ctrl-C that a folder operation
 * finds there does, as it always did: the copy ends before its first entry.
 */
static void e_work_take_ahead(WpeWork *w)
{
 int ahead = wpe_paint_keys_take_ahead();

 w->armed = !(ahead & WPE_AHEAD_ESC);
 if ((ahead & WPE_AHEAD_CTRL_C) && (w->flags & WPE_WORK_DROPS_KEYS))
  e_work_stopped = 1;
}

/**
 * e_work_begin - A work that holds the key loop starts.
 * @w: its record, on the caller's stack; @what: its name in the user's words;
 * @flags: WPE_WORK_*.
 *
 * What was typed before it is kept for the editor: an Esc among it never
 * stops the work, so Ctrl-U then Esc typed together, or an Esc held down
 * since before, cannot cut the Undo.
 *
 * A call into a slow folder cannot be looked into, so nothing is said until it
 * returns.  A command of the File Manager that follows one held up that way
 * therefore says its row before its first call.
 */
void e_work_begin(WpeWork *w, const char *what, unsigned flags)
{
 memset(w, 0, sizeof *w);
 w->what = what;
 w->flags = flags;
 if (e_work_closed)
 {
  w->inert = 1;
  return;
 }
 w->outer = e_work_top;
 w->begun_ms = e_work_clock();
 w->looked_ms = w->begun_ms - WORK_LOOK_MS;   /* the first ask looks */
 if (w->outer != NULL)
  w->armed = w->outer->armed;
 else
  e_work_take_ahead(w);             /* a line the last command kept stays until a key is read: the key loop drops it then */
 WPE_FMT_SHOWN(w->hold, WORK_HOLD_FMT, what);
 w->held = wpe_paint_test_hold_named(w->hold) ? WORK_HOLDS : 0;   /* the first look and the last */
 if (w->held && (flags & WPE_WORK_WHOLE))
  w->held = 1;                       /* a work that never finishes has no last look */
 e_work_top = w;
 w->asked_ms = w->begun_ms;
 if (w->outer == NULL && (flags & WPE_WORK_DROPS_KEYS) && !(flags & WPE_WORK_OWN_ROW) && e_work_slow_place)
  e_work_say(w, w->begun_ms, e_work_shielded(w));
}

/**
 * e_work_stop - Has the user asked to stop the work?
 *
 * Asked once per row, record, file or block, never per byte: about 40 ns when
 * it only reads the clock.  A stop stays until the outermost end; a level
 * that is WHOLE or finished answers 0 even then.
 * Return: 1 to give up; 0 to go on.
 */
int e_work_stop(void)
{
 WpeWork *w = e_work_top, *o;
 int shield;
 long now;

 if (w == NULL)
  return(0);
 w->asks++;
 o = e_work_outermost(w);
 shield = e_work_shielded(w);
 if (!shield && wpe_end_requested())
  e_work_stopped = 1;
 now = e_work_clock();
 e_work_note_step(o, now);
 if (!e_work_stopped && now - o->looked_ms >= WORK_LOOK_MS)
 {
  e_work_look(o, now, !shield, 0);
  now = e_work_clock();             /* a test's hold may have lasted */
 }
 o->asked_ms = now;
 if (e_work_stopped && !shield)
  return(1);
 if (!(o->flags & WPE_WORK_OWN_ROW) && now - o->begun_ms >= WORK_QUIET_MS &&
     now - o->said_ms >= WORK_SAY_MS)
  e_work_say(o, now, shield);
 return(0);
}

/**
 * e_work_step - e_work_stop between two single calls into a folder.
 *
 * Nothing is looked at while the calls are quick, as on a local disk; once the
 * quiet time has gone by without a look the folder is slow, and this is one.
 * Return: as e_work_stop.
 */
int e_work_step(void)
{
 if (e_work_top == NULL)
  return(0);
 if (!e_work_stopped && e_work_clock() - e_work_outermost(e_work_top)->looked_ms < WORK_QUIET_MS)
  return(0);
 return(e_work_stop());
}

/**
 * e_work_finish - The last ask: the change is about to be made.
 *
 * The keys are looked at once more, so an Esc typed since the last ask still
 * stops the work.  Answered 0, the work is whole from here to its end.
 * Return: 1 when it was stopped (change nothing), else 0.
 */
int e_work_finish(void)
{
 WpeWork *w = e_work_top;

 if (w == NULL)
  return(0);
 if (!e_work_shielded(w))
 {
  if (wpe_end_requested())
   e_work_stopped = 1;
  if (!e_work_stopped)
   e_work_look(e_work_outermost(w), e_work_clock(), 1, 1);
  if (e_work_stopped)
   return(1);
 }
 w->finished = 1;
 return(0);
}

/**
 * e_work_end - The work is over, stopped or not.
 * @w: the record given to e_work_begin.
 *
 * The bottom row gets its key hints back.  After a stop every Esc still kept
 * is used up with the one that stopped it.
 * Return: 1 when the work was stopped (nothing changed, say so), else 0.
 */
int e_work_end(WpeWork *w)
{
 int stopped, late;

 if (w->inert || e_work_top != w)
  return(0);
 stopped = e_work_stopped && !w->finished && !(w->flags & WPE_WORK_WHOLE);
 e_work_top = w->outer;
 wpe_ui_trace("work end %s stopped=%d asks=%d dropped=%d whole=%d ms=%ld", w->what, stopped,
              w->asks, e_work_dropped, (w->flags & WPE_WORK_WHOLE) != 0,
              e_work_clock() - w->begun_ms);
 if (w->outer != NULL)
  return(stopped);
 if (w->flags & WPE_WORK_DROPS_KEYS)
 {
  e_work_note_step(w, e_work_clock());
  e_work_slow_place = w->blocked;
 }
 if (w->said && e_status_drop_held_line(w->row))
  wpe_paint_show(e_work_hints_back, NULL, WORK_HINTS_WHAT);   /* only the work's own line goes */
 e_work_last_dropped = e_work_dropped + e_work_carried;
 e_work_carried = 0;
 /* The rule: the keys waiting when the work began are the user's and are kept, always.  The
    keys that came while the work's row was shown are dropped and told (a key replayed into a
    list the user has not seen could remove a file); with no row shown, all are kept.  A work
    that drops keys drops them also when it was stopped, row shown or not: the list it leaves
    is one the user has not seen either, and a key typed just after the Esc would act on it. */
 if ((w->flags & WPE_WORK_DROPS_KEYS) && (w->said || stopped))
 {
  late = wpe_paint_keys_hand_back(1);
  e_work_last_dropped += late;
  wpe_ui_trace("work end %s keys dropped=%d", w->what, late);
 }
 else if (e_work_stopped)
  wpe_paint_keys_hand_back(0);
 e_work_stopped = 0;
 e_work_dropped = 0;
 return(stopped);
}

/**
 * e_work_keys_carry - The command goes on with another work: its line tells the keys this one dropped.
 *
 * What the user gets: one line at the end of what he asked for, and not one now that would hide the row
 * of the work that follows.
 */
void e_work_keys_carry(void)
{
 e_work_carried = e_work_last_dropped;
}

/** e_work_row_shown - The command of the running work says its own row. */
void e_work_row_shown(void)
{
 WpeWork *o;

 if (e_work_top == NULL)
  return;
 o = e_work_outermost(e_work_top);
 o->said = 1;
 o->flags |= WPE_WORK_OWN_ROW;        /* and from now on nobody paints over it */
}

/**
 * e_work_pause - A question is asked inside the work.
 *
 * The work's row goes, so the question is read on a clean row, and what the
 * user types with the answer is the question's and nobody's to drop.
 */
void e_work_pause(void)
{
 WpeWork *o = e_work_top;

 if (o == NULL)
  return;
 o = e_work_outermost(o);
 if (o->said && o->row[0] != '\0' && e_status_drop_held_line(o->row))
  wpe_paint_show(e_work_hints_back, NULL, WORK_HINTS_WHAT);
 o->said = 0;
 o->row[0] = '\0';
}

/**
 * e_work_resume - The question is answered: the work goes on, and its time
 * starts again, so a work that asked is not taken for a long one by the
 * time the user spent answering.  Every key waiting now is the user's.
 */
void e_work_resume(void)
{
 WpeWork *o = e_work_top;

 if (o == NULL)
  return;
 o = e_work_outermost(o);
 o->begun_ms = e_work_clock();
 o->asked_ms = o->begun_ms;
 o->said_ms = 0;
 o->said = 0;
 if (!e_work_stopped)
  e_work_take_ahead(o);
}

/** e_work_keys_dropped - How many keys the last outermost work dropped. */
int e_work_keys_dropped(void)
{
 return(e_work_last_dropped);
}

/**
 * e_work_keys_dropped_line - The one sentence that tells a dropped key.
 * @out, @n: where it goes; @count: how many keys; @during: the operation.
 */
void e_work_keys_dropped_line(char *out, size_t n, int count)
{
 if (count == 1)
  wpe_fmt_shown(out, n, "1 key not used.");
 else
  wpe_fmt_shown(out, n, "%d keys not used.", count);
}

/**
 * e_work_say_end - The line a command says after its work, if it has one.
 * @f: the window it is said over; @stopped: what e_work_end returned;
 * @said: the command's sentence of a stop.
 *
 * What the user gets: a stop is told in the command's own words, and keys that
 * were dropped without a stop (typed while the row showed the work) are told
 * too, so no key vanishes without a word.
 */
void e_work_say_end(struct FNST *f, int stopped, const char *said)
{
 char text[E_SAY_STOPPED_ROOM];

 if (e_work_top != NULL || e_emergency_save_running())
  return;
 if (stopped)
  e_work_stopped_line(text, sizeof text, said);
 else if (e_work_last_dropped > 0)
  e_work_keys_dropped_line(text, sizeof text, e_work_last_dropped);
 else
  return;
 e_status_say_until_key(f, text);
}

/**
 * e_work_stopped_line - What a command says when its work was stopped: its own
 * words, and the keys that were dropped, once.
 * @out, @n: where it goes; @said: the command's sentence ("Undo stopped: the
 * text is unchanged"); @during: the operation in words ("Undo").
 */
void e_work_stopped_line(char *out, size_t n, const char *said)
{
 char keys[E_WORK_KEYS_LINE_MAX];
 size_t used;

 wpe_fmt_shown(out, n, "%s", said);
 used = strlen(out);
 if (e_work_last_dropped <= 0)
  return;
 e_work_keys_dropped_line(keys, sizeof keys, e_work_last_dropped);
 if (used + 1 + strlen(keys) > (size_t)e_status_room() || used + 1 + strlen(keys) >= n)
  return;                            /* the sentence of the stop comes first and whole: the count gives way */
 out[used++] = ' ';
 wpe_fmt_shown(out + used, n - used, "%s", keys);
}

/** e_work_open - Is a work open? */
int e_work_open(void)
{
 return(e_work_top != NULL);
}

/**
 * e_work_close_all - The editor's end began: close every work.
 *
 * The files of the user are written next and nothing looks at the keys or
 * paints again, so a long Undo or search cannot hold the end.
 */
void e_work_close_all(void)
{
 e_work_top = NULL;
 e_work_stopped = 0;
 e_work_closed = 1;
}

