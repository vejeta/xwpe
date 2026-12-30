/* we_ai_wait.h -- the one wait of the assistant for a command it ran for itself.

   The editor starts such a command on its loop and waits for its end in one
   place: this owner.  It serves the display and the loop, says in a box how
   long it has lasted, reads the box's keys (Esc stops the wait, every other
   key is kept for the window the user types in) and ends the wait by itself
   when the command is done or the editor must end.  The command's room, its line and what its answers
   mean stay with the caller.

   A family of commands the user waits for as one thing (a review's round, a
   commit's staging, the look after a command) is a scope: a level on a stack.
   The box, the clock and the stop belong to the family, not to one command.
   Esc stops every open level; a time limit stops only the level of the
   command that ran out of time; the editor's end stops them all. */
#ifndef WE_AI_WAIT_H
#define WE_AI_WAIT_H

#include <stddef.h>

#include "we_ai.h"

#ifdef WPE_AI

/** How a wait, or a level, ended. */
enum {
 WPE_AI_WAIT_WHOLE,     /* nobody stopped it: the command's done ran */
 WPE_AI_WAIT_STOPPED,   /* Esc, or a loop with nothing left to wait on: the command was cancelled */
 WPE_AI_WAIT_LATE,      /* the command's own limit passed: its done ran with timed_out */
 WPE_AI_WAIT_ENDING     /* the editor must end: the command was cancelled */
};

/** A level's flags. */
#define WPE_AI_WAIT_VOICE_NOW 1   /* the box opens at once, at the first wait: the commit hooks */
#define WPE_AI_WAIT_HOLD_STOP 2   /* Esc is not read while this level is open: the stretch is whole or not made */
#define WPE_AI_WAIT_LOOK      4   /* entered by the containment layer's waiter: the check of a command's leavings */
#define WPE_AI_WAIT_SILENT    8   /* opens no box, reads no key of its own and lends its words to no box: the check made while the editor leaves */
#define WPE_AI_WAIT_ROW       16  /* with SILENT: after the quiet time the words and the seconds are on the status row, since the editor draws nothing he types until it ends */
#define WPE_AI_WAIT_LEAVE_AFTER 32 /* it begins work he asked for: the wish to leave stops nothing, the quit's question comes when the level is over and names that work; a second wish stops it */

/** The quiet time: a wait shorter than this says nothing and reads no key. */
#define WPE_AI_WAIT_QUIET_MS 1000

/** The words of a wait's box and of its trace lines. */
typedef struct {
 const char *what;     /* for the loop's wait: "the hooks" */
 const char *title;    /* the box's title */
 const char *words;    /* the body's words, before the seconds: "your hooks are running" */
 const char *keys;     /* the key row on the border */
 const char *trace;    /* the prefix of the trace lines: "changeset hooks" */
 const char *hold;     /* the name of the box's hold of the keys typed before it; a test's XWPE_UI_HOLD names it: "hooks-wait" */
} WpeAiWaitWords;

/** One family of commands the user waits for as one thing.  On the caller's stack, or the look's own array. */
typedef struct WpeAiWaitLevel {
 const WpeAiWaitWords      *words;      /* what the box says while this is the innermost level that speaks */
 int                        flags;      /* WPE_AI_WAIT_* */
 int                        outcome;    /* WPE_AI_WAIT_WHOLE until something stops it (the owner's) */
 int                        depth;      /* the waits on the stack when it was entered (the owner's) */
 long                       start_ms;   /* when it was entered (the owner's) */
 struct WpeAiWaitLevel     *under;      /* the level below it (the owner's) */
 int (*read_hook_under)(void);          /* a reading level: the read owner's hook it took the place of (the owner's) */
} WpeAiWaitScope;

/** One command the editor waits for.  Prepare it with wpe_ai_wait_run_init, start the command with
 *  wpe_ai_wait_run_done as its done and the run as its ud, put the capture in @cap, then wait. */
typedef struct WpeAiWaitRun {
 wpe_ai_capture       *cap;        /* the command; NULL once its done ran or it was cancelled */
 int                   done;       /* the capture's done ran */
 char                 *result;     /* what done handed over, malloc'd; the caller's once the wait is over */
 int                   status;
 int                   timed_out;
 size_t                dropped;    /* wpe_ai_capture_dropped() read inside done */
 int                   ignored;    /* keys taken and dropped (the owner's) */
 int                   empty_wakes;      /* input wakes in a row that gave no key (the owner's) */
 int                   woke_for_input;   /* the last wait ended because input was readable (the owner's) */
 int                   stopped;          /* Esc or the editor's end marked it: it returns at its next turn (the owner's) */
 WpeAiWaitScope       *level;     /* the level it was started in, or NULL outside every scope (the owner's) */
 struct WpeAiWaitRun  *under;      /* the wait below this one on the stack (the owner's) */
} WpeAiWaitRun;

/**
 * wpe_ai_wait_scope_enter - Open a level: from here the commands the caller starts are one family.
 * @s: the level; @words: what the box says; @flags: WPE_AI_WAIT_*.
 */
void wpe_ai_wait_scope_enter(WpeAiWaitScope *s, const WpeAiWaitWords *words, int flags);

/** wpe_ai_wait_scope_leave - Close the innermost level.  Return: how it ended, WPE_AI_WAIT_*. */
int wpe_ai_wait_scope_leave(WpeAiWaitScope *s);

/** wpe_ai_wait_work_begins - Is the quit's question asked between a level that begins work (LEAVE_AFTER) and that work? */
int wpe_ai_wait_work_begins(void);

/** wpe_ai_wait_leave_insists - Does he leave by a second wish, which stopped the level that begins work?  He is not asked about that work. */
int wpe_ai_wait_leave_insists(void);

/**
 * wpe_ai_wait_late_ends - Does a command that runs out of its time end the family it belongs to?
 * @ends: 0 before a command whose caller asks again in smaller parts; 1 after it, as it always is.
 *
 * What the user gets: his task begins although one start was too big for the machine of now.  Esc ends the family
 * in any case.
 */
void wpe_ai_wait_late_ends(int ends);

/**
 * wpe_ai_wait_part - Say what a long family is at now, in place of its words, until NULL or its end.
 * @words: such as "looking at project 64 of 400"; it stands before the seconds.
 *
 * What the user gets: a wait that depends on how much he has says how much is left, so he can choose
 * between waiting and Esc.
 */
void wpe_ai_wait_part(const char *words);

/** wpe_ai_wait_scope_over - Is the level a start made now belongs to over (stopped, late or ending)? */
int wpe_ai_wait_scope_over(void);

/** wpe_ai_wait_scope_stopped_by_key - Did the user stop the level a start made now belongs to (Esc, not the limit or the end)? */
int wpe_ai_wait_scope_stopped_by_key(void);

/** wpe_ai_wait_start_refused -wpe_ai_wait_scope_over, traced: asked at the doors that start a command. */
int wpe_ai_wait_start_refused(void);

/**
 * wpe_ai_wait_start_family - The family a command started now belongs to, as the test hold names it.
 * @waited: 1 when the caller waits for the command in the one wait, 0 for a command nobody waits for.
 *
 * What a test reads in the trace before each start: the hold word of the level the start belongs to
 * ("round-wait"), "kept-wait" for a waited start outside every level, and "unscoped" for a start nobody
 * waits for and no level owns (the assistant's own tool command).  The same judge as the door's.
 * Return: the word, never NULL.
 */
const char *wpe_ai_wait_start_family(int waited);

/**
 * wpe_ai_wait_scope_work - Work of a family that runs no command (the copy of a large file) looks up.
 *
 * What the user gets: the same box with its seconds, and the same Esc, as while a command runs.  Asked before each
 * part of the work; it reads the keys now and then and waits for nothing.  Outside every level it does nothing.
 * Return: 1 when the family is over and the work has to give up, else 0.
 */
int wpe_ai_wait_scope_work(void);
/**
 * wpe_ai_wait_reading_enter - Open a level for work that is many reads of files, made by the editor itself.
 * @s: the level; @words: what the box says; @flags: WPE_AI_WAIT_*.
 *
 * What the user gets: on a folder that is slow to answer, the box with its seconds after the quiet time, and Esc
 * read between two calls on the disk.  Once stopped, every further read is refused until the level is left.
 */
void wpe_ai_wait_reading_enter(WpeAiWaitScope *s, const WpeAiWaitWords *words, int flags);
/** wpe_ai_wait_reading_leave - Put the read owner's hook back and close the level.  Return: how it ended, WPE_AI_WAIT_*. */
int wpe_ai_wait_reading_leave(WpeAiWaitScope *s);

/** wpe_ai_wait_depth - The waits on the stack now. */
int wpe_ai_wait_depth(void);

/** wpe_ai_wait_in_look - Is the start being made now a question of the innermost look? */
int wpe_ai_wait_in_look(void);

/** wpe_ai_wait_look_outcome - How the innermost level that is a look stands now, WPE_AI_WAIT_*. */
int wpe_ai_wait_look_outcome(void);

/** wpe_ai_wait_run_init - Prepare @r. */
void wpe_ai_wait_run_init(WpeAiWaitRun *r);

/** wpe_ai_wait_run_done - The capture's done for a run that is waited for; @ud is the WpeAiWaitRun. */
void wpe_ai_wait_run_done(char *result, int status, int timed_out, void *ud);

/** wpe_ai_wait_run - Wait for @r: until its command is done, Esc, or the editor must end.
 *  Return: WPE_AI_WAIT_WHOLE, _LATE, _STOPPED or _ENDING.  After STOPPED and ENDING the command has
 *  been cancelled and its done will not come.  A run whose level is over returns at once, and is cancelled. */
int wpe_ai_wait_run(WpeAiWaitRun *r);

#endif /* WPE_AI */
#endif
