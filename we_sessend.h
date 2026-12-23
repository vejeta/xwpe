/* we_sessend.h -- how a child session ends, and what its end tells.
 *
 * A language server, a debug adapter or the build server can end in five
 * ways: its output reaches end of file, its process exits while something
 * else holds its output open, a message could not be handed to it at the
 * call, a message queued for it fails later inside the fd loop, and the user
 * or the editor stops it.  Each of them is a signal to this owner.  The first
 * signal ends the session; its end fails the client's whole request table
 * once and tells the client's host once, from the loop.
 *
 * The user gets the reason a request did not answer as soon as the session is
 * gone, instead of a "waiting for X" line that runs to its deadline (30 s,
 * 240 s for the build server) for a server that ended at the first second.
 *
 * The state of an end is this file's: a client holds a WpeSessEnd inside its
 * session, calls the signals and the accessors, and reads nothing of the
 * struct itself (tests/check-session-end.sh, clause C1).  What a client does
 * at an end is its WpeSessEndOps.
 *
 * Pure C, no display header: the C tests link it with we_fdloop.c alone.
 */
#ifndef WE_SESSEND_H
#define WE_SESSEND_H

#include "we_debreq.h"   /* E_D_REQ_END: what a request out is told */
#include "we_fdloop.h"   /* WPE_FD_WRITE_*: what a write answers */

/* No descriptor watched: what a session keeps while it has no input, and
   what an end leaves behind, so a number reused later reaches nobody. */
#define WPE_SESSEND_NO_FD (-1)

/* How a session ended.  The first signal that reaches it writes it, and
   nothing clears it: a session ends once. */
typedef enum {
 WPE_SESSEND_LIVE = 0,        /* it has not ended                            */
 WPE_SESSEND_OUTPUT_ENDED,    /* its output reached end of file              */
 WPE_SESSEND_EXITED,          /* its process ended, its output still held    */
 WPE_SESSEND_INPUT_LOST,      /* a message could not be handed to it         */
 WPE_SESSEND_STOPPED          /* the user or the editor ended it             */
} WpeSessEndCause;

/* What a client does at the end of one of its sessions.  Every function is
   called with the client's own session pointer, from the owner and never
   from two places at once.  @drain and @fail_all must be set; @told and
   @closed may be NULL. */
typedef struct {
 const char *what;                                   /* "the language server" */
 E_D_REQ_END stopped_as;                             /* what a stop tells its
                                                          requests: GONE or
                                                          CANCELLED, as the
                                                          client does today */
 /* Hand over what the child already wrote: the client reads its output while
    it is readable and dispatches what it gets, so an answer that arrived
    before the end reaches its owner as DONE.  Bounded by the client (it
    reads at most its own chunk count), and it never blocks.  Called before
    the table is failed, and only for an end the loop brought. */
 void (*drain)(void *session);
 /* The client's request table, failed as a whole: the one place that fails
    every request out with @why.  A continuation it runs may ask to close the
    session; the owner defers that close until no engine call is on the stack
    (see wpe_sessend_busy), so the session's memory stays whole under it. */
 void (*fail_all)(void *session, E_D_REQ_END why);
 /* The client's host, once, from the loop, with the cause.  Never for a stop
    the host itself made.  It runs with no engine call on the stack, so it may
    reap the session and free it.  NULL for a client whose host learns of the
    end through its own chain (the build server's start). */
 void (*told)(void *session, WpeSessEndCause cause);
 /* The session's memory may be given back now: a close that was asked while
    an engine call was on the stack is finished here, from the loop, and not
    inside the call.  NULL for a client that never closes from inside one of
    its own continuations; a client that does must set it, or the session's
    memory is never given back. */
 void (*closed)(void *session);
} WpeSessEndOps;

/* The end of one session, held by its client.  Its members are the owner's
   (we_sessend.c) and carry its prefix: a client reads the state through
   wpe_sessend_over, wpe_sessend_cause and wpe_sessend_busy, and changes it
   through the signals below. */
typedef struct WpeSessEnd {
 WpeSessEndCause se_cause;       /* the first signal's: written once          */
 WpeSessEndCause se_nested;      /* a signal that came during the drain       */
 int se_taking;                  /* the drain runs: a nested signal is noted  */
 int se_muted;                   /* the host is ending it: it is not told     */
 int se_depth;                   /* owner calls on the stack                  */
 int se_closing;                 /* a close asked inside one: the loop finishes it */
 int se_failed;                  /* the table was failed: once                */
 int se_input_fd;                /* the writer watched, or WPE_SESSEND_NO_FD  */
 int se_job_fail;                /* owed: fail the table                      */
 int se_job_drain;               /* ... and read what the child wrote first   */
 int se_job_tell;                /* owed: tell the host                       */
 int se_job_close;               /* owed: finish a close asked inside a call  */
 int se_linked;                  /* it is on the owed list                    */
 E_D_REQ_END se_fail_why;        /* what the owed failure tells               */
 const WpeSessEndOps *se_ops;
 void *se_session;
 struct WpeSessEnd *se_next;     /* the list of ends the loop still owes      */
} WpeSessEnd;

/** wpe_sessend_init - @e is the end of @session, whose client does @ops.
 * Return: 0, or -1 when the loop's owed call is named by another owner: the
 * end of this session would then never be told, and its requests would wait
 * for their deadlines.  A client refuses a start it cannot tell the end of. */
int  wpe_sessend_init(WpeSessEnd *e, const WpeSessEndOps *ops, void *session);

/** wpe_sessend_renew - The session starts again on a new child: the end of
 * the first is over (its writer's watch and what the loop owed it go), and
 * the second begins live. */
void wpe_sessend_renew(WpeSessEnd *e);

/** wpe_sessend_watch_input - @fd is the writer the loop watches for this
 * session: a queue of @fd's that fails on the loop ends it, drained first.
 * A second call moves the watch.  Return: 0, or -1 when the loop cannot keep
 * the owner (no descriptor, or one the loop closes for its owner). */
int  wpe_sessend_watch_input(WpeSessEnd *e, int fd);

/** wpe_sessend_wrote - Signal 1: a message the client just handed to
 * wpe_fd_write answered @write_result.  REFUSED or CLOSED ends the session
 * (INPUT_LOST); a session that has ended takes no message.
 * Return: 0 when the message is on its way, -1 when it was lost. */
int  wpe_sessend_wrote(WpeSessEnd *e, int write_result);

/** wpe_sessend_child_ended - Signal 3: the session's process ended, from the
 * start's end callback.  Its output may still be held open by something the
 * child left behind, so no end of file ever comes: the drain hands over what
 * is already there and the requests out are told at once. */
void wpe_sessend_child_ended(WpeSessEnd *e);

/** wpe_sessend_output_ended - Signal 4: the session's output reached end of
 * file.  The client's reader calls it after it dispatched what came with the
 * end, as it does today. */
void wpe_sessend_output_ended(WpeSessEnd *e);

/** wpe_sessend_stop - Signal 5: the user or the editor ended the session.
 * The table is failed with the client's @stopped_as, as a close does today,
 * and the host is not told: it is making this end. */
void wpe_sessend_stop(WpeSessEnd *e);

/** wpe_sessend_mute - The host gave this session up: its end is not told.
 * A close mutes first, so a host is never told of an end it is making. */
void wpe_sessend_mute(WpeSessEnd *e);

/** wpe_sessend_release - Forget the session before its memory goes: the
 * descriptor's owner entry, and an end still owed to the loop.  A session
 * released with a tell owed is never told. */
void wpe_sessend_release(WpeSessEnd *e);

/** wpe_sessend_over - Has this session ended?  A client refuses a message, a
 * request and a start on the answer.  It also answers yes while the drain
 * runs, so a dispatch inside the drain writes nothing and registers no request
 * on a session that is ending: a drain must not read it to decide whether to
 * read. */
int  wpe_sessend_over(const WpeSessEnd *e);

/** wpe_sessend_enter - A client's own call into the session begins.  A reader
 * that dispatches continuations outside any call of the owner brackets the
 * dispatch with enter and leave: a close asked inside it waits for the loop,
 * and wpe_sessend_busy answers yes. */
void wpe_sessend_enter(WpeSessEnd *e);

/** wpe_sessend_leave - The call that began with wpe_sessend_enter returned.
 * The outermost leave finishes a close asked inside it from the loop, and
 * lets the loop serve what it owes the session. */
void wpe_sessend_leave(WpeSessEnd *e);

/** wpe_sessend_cause - How it ended, for the client's sentence. */
WpeSessEndCause wpe_sessend_cause(const WpeSessEnd *e);

/** wpe_sessend_busy - Is an engine call of this session on the stack?  While
 * it is, the session's memory must not be given back: a close asked inside a
 * continuation is marked, and the loop finishes it, so the frame that is
 * still running never reads freed memory. */
int  wpe_sessend_busy(const WpeSessEnd *e);

#endif /* WE_SESSEND_H */
