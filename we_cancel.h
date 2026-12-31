/* we_cancel.h -- one owner of the key that ends a running activity.
   Copyright (C) 2026 Juan Manuel Méndez Rey
   This is free software; see the file COPYING.

   A build, a debugger that starts, a language server's answer, an
   assistant's task and the chat pane all promise the user the same key:
   Esc ends me.  Which of them one Esc ended was a chain of tests in the
   editor's key loop, so an activity had to add itself to the chain to be
   reachable at all, and nothing but the chain's order said which of two
   running activities the key would end.

   What the user gets from this owner:

   * one Esc ends exactly one activity, the first claim the stated order
     reaches, and a key it takes never reaches the text;
   * an activity whose end is already on its way keeps the key until it is
     gone, so a nervous second Esc ends nothing else;
   * a box, a menu or the chat pane keeps its own Esc: it closes what the
     user is looking at and ends no activity behind it;
   * an activity that promises the key without a claim of its own, or a
     claim whose promise is gone, is named by tests/check-esc-owner.sh.

   The claims are one static table: the order is the point, and a table is
   the order written in one place.  Each activity keeps its own cancel; the
   table only names it. */

#ifndef WE_CANCEL_H
#define WE_CANCEL_H

#include <stddef.h>

struct FNST;

/* The keys a claim may list.  Esc is every claim's; Ctrl-C is the one
   debugger wait that answers with it (elsewhere Ctrl-C is Copy). */
#define WPE_CANCEL_ESC     1u
#define WPE_CANCEL_CTRL_C  2u

/* One claim on the key: one activity the user can end with it. */
typedef struct
{
 const char *what;        /* "the build": its lines and the trace name it */
 unsigned    keys;        /* WPE_CANCEL_ESC, or with WPE_CANCEL_CTRL_C    */
 int         row_wait;    /* its waiting line ticks on the bottom row     */
 int         front_only;  /* it claims the key in its own window only     */
 int       (*busy)(void); /* is there something to end                    */
 /* Its cancel was asked and the end is not over yet, or NULL for a claim
    that is gone as soon as its cancel returns. */
 int       (*ending)(void);
 /* Its promise is in the window on top, or NULL for a claim that is
    reached from any window. */
 int       (*in_front)(const struct FNST *top);
 void      (*cancel)(struct FNST *top);
 /* Debug > Quit ends it too when this says it is part of the start of a
    debug session that waits (the debugger's, scala-cli's, the build
    server's, the compile's, the build the session waits for), or NULL. */
 int       (*debug_start)(void);
} WpeCancelClaim;

/* End whatever debugger start waits, as Esc does; Debug > Quit and its keys
   call it so that the user who quits a start reads that it was cancelled.
   Return: 1 when a start was ended or released, else 0. */
int e_cancel_debug_start(struct FNST *top);

/* The one place a key ends a running activity.  @top: the window on top;
   @c: the key; @by_click: the Esc is a click on the bottom row, which the
   display's reader reports as one.  Return: 1 when the key was taken. */
int e_cancel_key(struct FNST *top, int c, int by_click);
/* The claim the key would end now, or NULL.  For lines and for rows. */
const WpeCancelClaim *e_cancel_next(const struct FNST *top, int c);
/* Would Esc end the claim named @what first? */
int e_cancel_is_next(const struct FNST *top, const char *what);
/* Where the claim named @what stands in the table: 0 is the first one a key
   walks, so a lower number is ended sooner.  WPE_CANCEL_NO_RANK for a name the
   table does not have.  Read only: the table stays the one order. */
#define WPE_CANCEL_NO_RANK (-1)
int e_cancel_rank(const char *what);

/* ---- work that holds the key loop ----

   An action that runs longer than a blink (Undo of a big step, Change All on
   a huge text) cannot be reached by a claim: the key loop is not running.
   It says so here and asks now and then whether the user pressed Esc:

   * an Esc typed before the work began, or held down since, never stops it;
   * Esc stops the work, and a stop takes the keys typed before it: the text
     is not what they were typed for, so they go, counted and told.  The keys
     after it are kept, and every other Esc typed meanwhile is used up with
     it, so a second Esc ends nothing else;
   * the keys waiting when a work starts are the user's and are kept, always
     (a stop excepted, see above); the keys that come while the work's row is
     shown are dropped and told when the work is WPE_WORK_DROPS_KEYS; with no
     row shown, all are kept.  A question inside the work (e_work_pause) is not
     the work: what is typed with its answer is kept;
   * a half arrived arrow or function key is never an Esc;
   * a Save is WHOLE: it only says it is working and is never cut, not even
     inside a work that was stopped;
   * the last ask is e_work_finish, before the change is made: from there
     the work is whole;
   * the editor's own end closes every work.

   The words that say what was stopped are the command's, said after the end. */
#define WPE_WORK_WHOLE  1u   /* never stops: a Save, a rescue copy */
#define WPE_WORK_DROPS_KEYS 2u /* the keys that come while its row is shown are dropped and told: a key
                                  replayed into a list the user has not seen could remove a file */
#define WPE_WORK_OWN_ROW 4u  /* the command says its own row, the owner paints none */

typedef struct WpeWork
{
 const char     *what;          /* in the user's words: "Undo" */
 unsigned        flags;
 struct WpeWork *outer;         /* the work this one began inside */
 long            begun_ms, looked_ms, said_ms, asked_ms;
 int             blocked;       /* one step of it held the editor for longer than the quiet time */
 int             armed;         /* an Esc may stop it: a look found none first */
 int             finished;      /* e_work_finish answered 0 */
 int             held;          /* a test holds the first look */
 int             said;          /* the bottom row names it */
 int             inert;         /* begun after the editor's end began */
 int             asks;
 char            hold[48];
 char            row[160];      /* the line this work said on the bottom row */
} WpeWork;

/* Work starts.  Keys typed before it are kept in order.  A work begun inside
   another joins it: the outer words stay. */
void e_work_begin(WpeWork *w, const char *what, unsigned flags);
/* May the work go on?  1: the user asked to stop it (or the editor must end),
   give up.  With no work open it is 0 after one comparison. */
int e_work_stop(void);
/* The same between two single calls into a folder: it looks only when they are slow. */
int e_work_step(void);
/* The last ask, just before the change is made.  1: stopped, give up and
   change nothing.  0: from here the answer is 0 until the end. */
int e_work_finish(void);
/* The work is over.  Return: 1 when it was stopped. */
int e_work_end(WpeWork *w);
/* How many keys the last outermost work dropped (the ones typed before its stop and
   the ones kept for it), so its command tells the user once.  The line, for
   @count keys and the work in words ("copy"): "2 keys typed during the copy
   were not used."  Room for it: E_WORK_KEYS_LINE_MAX. */
#define E_WORK_KEYS_LINE_MAX 160
int e_work_keys_dropped(void);
void e_work_keys_dropped_line(char *out, size_t n, int count);
/* The command goes on with another work, whose line tells these keys too. */
void e_work_keys_carry(void);
/* The command's sentence of a stop, whole, and "N keys not used." after it when it fits the row. */
void e_work_stopped_line(char *out, size_t n, const char *said);
/* The command says its own row (WPE_WORK_OWN_ROW): the work counts as showing it from now.  Keys
   that come while a row is shown are dropped and told; with none shown, all are kept. */
void e_work_row_shown(void);
/* A question inside the work (Replace it?) is not the work: the row goes, what was typed with the
   answer is kept, and the work's time starts again after it. */
void e_work_pause(void);
void e_work_resume(void);
/* Is a work open?  The terminal then notes a new size and lays it out later. */
int e_work_open(void);
/* The editor's end began: every work is closed and none looks again. */
void e_work_close_all(void);
/* The one line a command says after its work ended: its sentence of a stop
   (@said, with the count of dropped keys when it fits) when @stopped, else the
   count of the keys the work dropped when it dropped any, else nothing.  Said
   until a key is read, over the window @f.  Nothing while a work is still open
   (the work was inside another) or while the editor ends. */
void e_work_say_end(struct FNST *f, int stopped, const char *said);

#endif /* WE_CANCEL_H */
