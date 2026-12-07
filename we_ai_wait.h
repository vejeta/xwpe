/* we_ai_wait.h -- the one wait of the assistant for a command it ran for itself.

   The editor starts such a command on its loop and waits for its end in one
   place: this owner.  It serves the display and the loop, says in a box how
   long it has lasted, reads the box's keys (Esc stops the wait, every other
   key is dropped) and ends the wait by itself when the command is done or
   the editor must end.  The command's room, its line and what its answers
   mean stay with the caller. */
#ifndef WE_AI_WAIT_H
#define WE_AI_WAIT_H

#include <stddef.h>

#include "we_ai.h"

/** How a wait ended. */
enum {
 WPE_AI_WAIT_WHOLE,     /* the command's done ran */
 WPE_AI_WAIT_STOPPED,   /* Esc, or a loop with nothing left to wait on: the command was cancelled */
 WPE_AI_WAIT_LATE,      /* the command's own limit passed: its done ran with timed_out */
 WPE_AI_WAIT_ENDING     /* the editor must end: the command was cancelled */
};

/** The run's flags. */
#define WPE_AI_WAIT_VOICE_NOW 1   /* the box opens at once, at the first wait */

/** The words of a wait's box and of its trace lines. */
typedef struct {
 const char *what;     /* for the loop's wait: "the hooks" */
 const char *title;    /* the box's title */
 const char *words;    /* the body's words, before the seconds: "your hooks are running" */
 const char *keys;     /* the key row on the border */
 const char *trace;    /* the prefix of the trace lines: "changeset hooks" */
 const char *hold;     /* the name of the box's hold of the keys typed before it; a test's XWPE_UI_HOLD names it: "hooks-wait" */
} WpeAiWaitWords;

/** One command the editor waits for.  Prepare it with wpe_ai_wait_run_init, start the command with
 *  wpe_ai_wait_run_done as its done and the run as its ud, put the capture in @cap, then wait. */
typedef struct WpeAiWaitRun {
 struct FNST          *f;          /* a window of the editor, the box's anchor */
 const WpeAiWaitWords *words;
 int                   flags;
 long                  start_ms;   /* when the run began, from the monotonic clock */
 wpe_ai_capture       *cap;        /* the command; NULL once its done ran or it was cancelled */
 int                   done;       /* the capture's done ran */
 char                 *result;     /* what done handed over, malloc'd; the caller's once the wait is over */
 int                   status;
 int                   timed_out;
 size_t                dropped;    /* wpe_ai_capture_dropped() read inside done */
 int                   ignored;    /* keys taken and dropped (the owner's) */
 int                   empty_wakes;      /* input wakes in a row that gave no key (the owner's) */
 int                   woke_for_input;   /* the last wait ended because input was readable (the owner's) */
 int                   queued_esc;       /* the test seam's one Esc (the owner's) */
 struct WpeAiWaitRun  *under;      /* the wait below this one on the stack (the owner's) */
} WpeAiWaitRun;

/** wpe_ai_wait_run_init - Prepare @r, and start its clock. */
void wpe_ai_wait_run_init(WpeAiWaitRun *r, struct FNST *f, const WpeAiWaitWords *words, int flags);

/** wpe_ai_wait_run_done - The capture's done for a run that is waited for; @ud is the WpeAiWaitRun. */
void wpe_ai_wait_run_done(char *result, int status, int timed_out, void *ud);

/** wpe_ai_wait_run - Wait for @r: until its command is done, Esc, or the editor must end.
 *  Return: WPE_AI_WAIT_WHOLE, _LATE, _STOPPED or _ENDING.  After STOPPED and ENDING the command has
 *  been cancelled and its done will not come. */
int wpe_ai_wait_run(WpeAiWaitRun *r);

#endif
