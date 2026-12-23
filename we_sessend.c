/* we_sessend.c -- one owner of "this session has ended".
 *
 * Every way a child session can end is a signal here, the first signal wins,
 * and its end does three things in a fixed order: hand over what the child
 * already wrote, fail the client's request table once, and tell the client's
 * host once from the loop.  A client keeps no end flag of its own, so no
 * request can be told twice or left to its deadline.
 */
#include "we_sessend.h"

#include <stddef.h>

/* An end the loop brought (a queue that failed, a child that ended): what the
   child wrote is still in the pipe, so the drain hands it over first and an
   answer that already arrived reaches its owner as DONE. */
#define SESSEND_DRAIN_FIRST 1
#define SESSEND_NO_DRAIN    0

/* Where the signal came from.  One that came from inside a client's send
   fails the table from the loop instead: a continuation told GONE would
   otherwise run under the sender, with the sender's frame still live. */
#define SESSEND_FROM_LOOP   0
#define SESSEND_AT_A_CALL   1

/* The ends the loop still owes: a table to fail, a host to tell, a close to
   finish.  Each entry is a session's own WpeSessEnd, so the list is as long
   as the sessions that ended in one pass and no slot can run out. */
static WpeSessEnd *sessend_owed;

/* The loop's owed call is named once, by the first session (see
   wpe_sessend_init): there is one call for the whole list. */
static int sessend_owed_named;

/** sessend_owed_tail - Where the next owed end goes: the list's end, so the
 * ends are served in the order they happened. */
static WpeSessEnd **sessend_owed_tail(void)
{
 WpeSessEnd **at = &sessend_owed;

 while (*at)
  at = &(*at)->se_next;
 return at;
}

/** sessend_link - @e has work the loop owes: put it on the list and ask.
 * The user gets the end of a session at the top of the next pass, never
 * inside the call that signalled it. */
static void sessend_link(WpeSessEnd *e)
{
 if (!e->se_linked)
 {
  *sessend_owed_tail() = e;
  e->se_next = NULL;
  e->se_linked = 1;
 }
 wpe_loop_owe();
}

/** sessend_unlink - @e is off the list: nothing the loop owes reaches it any
 * more, so its client may give the memory back. */
static void sessend_unlink(WpeSessEnd *e)
{
 WpeSessEnd **at;

 if (!e->se_linked)
  return;
 for (at = &sessend_owed; *at; at = &(*at)->se_next)
  if (*at == e)
  {
   *at = e->se_next;
   break;
  }
 e->se_next = NULL;
 e->se_linked = 0;
}

/** sessend_owe_close - The loop finishes a close that was asked inside an
 * engine call, once no frame of the session is live any more. */
static void sessend_owe_close(WpeSessEnd *e)
{
 e->se_job_close = 1;
 sessend_link(e);
}

/** sessend_depth_enter - An owner call of @e begins: while it runs, the
 * session's memory stays, and a close asked inside it waits for the loop. */
static void sessend_depth_enter(WpeSessEnd *e)
{
 e->se_depth++;
}

/** sessend_depth_leave - The outermost owner call of @e returned.  A close
 * asked inside it is finished from the loop, not here: the caller's own frame
 * still reads the session. */
static void sessend_depth_leave(WpeSessEnd *e)
{
 if (e->se_depth > 0)
  e->se_depth--;
 if (e->se_depth != 0)
  return;
 if (e->se_closing)
  sessend_owe_close(e);
 else if (e->se_linked)
  wpe_loop_owe();
}

/** sessend_note_nested - A signal that came while the drain ran.  The end of
 * the output is what the drain met, and it wins; any other cause is noted only
 * while nothing is, because the cause the drain was entered with explains the
 * end better than what its own dispatch lost. */
static void sessend_note_nested(WpeSessEnd *e, WpeSessEndCause cause)
{
 if (cause == WPE_SESSEND_OUTPUT_ENDED)
  e->se_nested = WPE_SESSEND_OUTPUT_ENDED;
 else if (e->se_nested == WPE_SESSEND_LIVE)
  e->se_nested = cause;
}

/** sessend_first_signal - May @cause end this session?
 * Return: 1 for the first signal, 0 when the session had already ended (the
 * first cause is the one the user is told) or when the drain is running (the
 * signal is noted for the drain to settle). */
static int sessend_first_signal(WpeSessEnd *e, WpeSessEndCause cause)
{
 if (e->se_cause != WPE_SESSEND_LIVE)
  return 0;
 if (e->se_taking)
 {
  sessend_note_nested(e, cause);
  return 0;
 }
 return 1;
}

/** sessend_drain_first - Hand over what the child already wrote.
 * A child's exit can be reported before its last answer is read, and the loop
 * flushes writers before it serves readers: without the drain, an answer that
 * is already in the pipe would be told "the session is over". */
static void sessend_drain_first(WpeSessEnd *e)
{
 e->se_taking = 1;
 e->se_ops->drain(e->se_session);
 e->se_taking = 0;
}

/** sessend_settle_cause - The cause the user is told: the end of the output
 * the drain met, else the one the end was entered with. */
static WpeSessEndCause sessend_settle_cause(WpeSessEnd *e, WpeSessEndCause entered)
{
 WpeSessEndCause nested = e->se_nested;

 e->se_nested = WPE_SESSEND_LIVE;
 if (nested == WPE_SESSEND_OUTPUT_ENDED)
  return WPE_SESSEND_OUTPUT_ENDED;
 return entered;
}

/** sessend_unwatch_input - The loop's owner entry of the writer goes, so a
 * queue that fails after the end reaches nobody and a number reused later is
 * not told to this session. */
static void sessend_unwatch_input(WpeSessEnd *e)
{
 if (e->se_input_fd == WPE_SESSEND_NO_FD)
  return;
 wpe_fd_write_failed_forget(e->se_input_fd);
 e->se_input_fd = WPE_SESSEND_NO_FD;
}

/** sessend_owe_tell - The host is told from the loop, once, with the cause.
 * A stop the host is making, and a session it gave up, are not told: it knows. */
static void sessend_owe_tell(WpeSessEnd *e)
{
 if (e->se_muted || e->se_cause == WPE_SESSEND_STOPPED || !e->se_ops->told)
  return;
 e->se_job_tell = 1;
 sessend_link(e);
}

/** sessend_owe_fail - The table is failed from the loop: no continuation of
 * a request told GONE runs under the sender that lost the input. */
static void sessend_owe_fail(WpeSessEnd *e, E_D_REQ_END why)
{
 e->se_fail_why = why;
 e->se_job_fail = 1;
 e->se_job_drain = 1;           /* from the loop, no frame of the sender is under it */
 sessend_link(e);
}

/** sessend_fail_why - What the requests out are told: what a stop of this
 * client tells today, and "the session is over" for every other end. */
static E_D_REQ_END sessend_fail_why(const WpeSessEnd *e)
{
 if (e->se_cause == WPE_SESSEND_STOPPED)
  return e->se_ops->stopped_as;
 return E_D_REQ_GONE;
}

/** sessend_fail_now - Fail the client's table, once.
 * The call runs with the depth raised, so a continuation that asks to close
 * the session waits for the loop instead of freeing it under the caller. */
static void sessend_fail_now(WpeSessEnd *e, E_D_REQ_END why)
{
 const WpeSessEndOps *ops = e->se_ops;
 void *session = e->se_session;

 e->se_failed = 1;
 sessend_depth_enter(e);
 ops->fail_all(session, why);
 sessend_depth_leave(e);
}

/** sessend_fail_owed - A table whose failure the loop still owes is failed
 * now, with what the end owed it.  A session that is closed before the loop
 * came round must not leave its requests untold. */
static void sessend_fail_owed(WpeSessEnd *e)
{
 if (!e->se_job_fail)
  return;
 e->se_job_fail = 0;
 sessend_fail_now(e, e->se_fail_why);
}

/** sessend_stop_for_close - A close ends a session that is still live: the
 * table is failed with what a stop of this client tells. */
static void sessend_stop_for_close(WpeSessEnd *e)
{
 if (e->se_cause == WPE_SESSEND_LIVE)
  e->se_cause = WPE_SESSEND_STOPPED;
 sessend_unwatch_input(e);
 sessend_fail_now(e, e->se_ops->stopped_as);
}

/** sessend_close_from_loop - Finish a close that was asked inside an engine
 * call: the table, then the session's memory.  The tell is dropped with it,
 * since a host is never told of an end it is making. */
static void sessend_close_from_loop(WpeSessEnd *e)
{
 const WpeSessEndOps *ops = e->se_ops;
 void *session = e->se_session;

 e->se_job_close = 0;
 e->se_job_tell = 0;
 e->se_closing = 0;
 if (e->se_job_fail)
  sessend_fail_owed(e);
 else if (!e->se_failed)
  sessend_stop_for_close(e);
 sessend_unlink(e);
 /* Nothing of @e is read after this: the client gives its memory back. */
 if (ops->closed)
  ops->closed(session);
}

/** sessend_fail_from_loop - Fail a table whose end came from inside a send. */
static void sessend_fail_from_loop(WpeSessEnd *e)
{
 /* What the child wrote before the loss reaches its owners first: the answer
    already in the pipe is an answer, not "the session is over". */
 sessend_depth_enter(e);
 if (e->se_job_drain)
 {
  e->se_job_drain = 0;
  sessend_drain_first(e);
 }
 sessend_fail_owed(e);
 sessend_depth_leave(e);
}

/** sessend_tell_from_loop - Tell the host, once, with no engine frame under
 * it: a host that reaps the session frees it here. */
static void sessend_tell_from_loop(WpeSessEnd *e)
{
 const WpeSessEndOps *ops = e->se_ops;
 void *session = e->se_session;
 WpeSessEndCause cause = e->se_cause;

 e->se_job_tell = 0;
 sessend_unlink(e);
 /* Nothing of @e is read after this. */
 ops->told(session, cause);
}

/** sessend_next_served - The first owed end with no owner call on the stack:
 * what is owed to a session that is still inside one of its own calls waits,
 * and its call asks the loop again when it returns. */
static WpeSessEnd *sessend_next_served(void)
{
 WpeSessEnd *e;

 for (e = sessend_owed; e; e = e->se_next)
  if (e->se_depth == 0)
   return e;
 return NULL;
}

/** sessend_tell_owed - The loop's owed call: what every ended session still
 * owes, one job at a time, in the order the ends happened.  A job may end
 * another session or close this one, so the list is read again after each.
 * No job runs under a call of its own session, so a host that reaps the
 * session in its tell never frees it under the engine. */
static void sessend_tell_owed(void)
{
 WpeSessEnd *e;

 while ((e = sessend_next_served()) != NULL)
 {
  if (e->se_job_close)
   sessend_close_from_loop(e);
  else if (e->se_job_fail)
   sessend_fail_from_loop(e);
  else if (e->se_job_tell)
   sessend_tell_from_loop(e);
  else
   sessend_unlink(e);
 }
}

/** sessend_end - End @e with @cause: the one routine every signal reaches.
 * The cause is written, the descriptor's owner entry goes, the host is owed
 * its tell, and the table is failed last, since an owner told "the session is
 * over" may close the session and free it. */
static void sessend_end(WpeSessEnd *e, WpeSessEndCause cause, int drain_first,
                        int at_a_call)
{
 E_D_REQ_END why;

 if (!sessend_first_signal(e, cause))
  return;
 if (drain_first)
  sessend_drain_first(e);
 e->se_cause = sessend_settle_cause(e, cause);
 sessend_unwatch_input(e);
 sessend_owe_tell(e);
 why = sessend_fail_why(e);
 if (at_a_call)
  sessend_owe_fail(e, why);
 else
  sessend_fail_now(e, why);
}

/** sessend_signal - One signal, with the depth that keeps the session's
 * memory whole while it runs. */
static void sessend_signal(WpeSessEnd *e, WpeSessEndCause cause, int drain_first,
                           int at_a_call)
{
 sessend_depth_enter(e);
 sessend_end(e, cause, drain_first, at_a_call);
 sessend_depth_leave(e);
}

/** sessend_on_write_failed - Signal 2: the loop dropped a queue of this
 * session's writer.  @how says whether the child closed its input or the
 * number went away; both mean the session cannot be handed a message, and
 * what was queued is gone, so the requests out are told at once. */
static void sessend_on_write_failed(int fd, int how, void *data)
{
 WpeSessEnd *e = data;

 (void)fd;
 (void)how;
 sessend_signal(e, WPE_SESSEND_INPUT_LOST, SESSEND_DRAIN_FIRST, SESSEND_FROM_LOOP);
}

/**
 * wpe_sessend_init - @e is the end of @session, whose client does @ops.
 *
 * The loop's owed call is named here, by the first session: the ends of every
 * client are told by one call, so no slot of the loop's can run out and no
 * second user of the hook can appear (tests/check-session-end.sh, clause C8).
 * Return: 0, or -1 when @ops has no way to fail the table or to drain, or
 * when the loop's owed call is named by another owner: the end of this
 * session would then never be told, and its requests would wait for their
 * deadlines.
 */
int wpe_sessend_init(WpeSessEnd *e, const WpeSessEndOps *ops, void *session)
{
 if (!e || !ops || !ops->fail_all || !ops->drain)
  return -1;
 if (!sessend_owed_named)
 {
  if (wpe_loop_owed_set(sessend_tell_owed) != 0)
   return -1;
  sessend_owed_named = 1;
 }
 e->se_cause = WPE_SESSEND_LIVE;
 e->se_nested = WPE_SESSEND_LIVE;
 e->se_taking = 0;
 e->se_muted = 0;
 e->se_depth = 0;
 e->se_closing = 0;
 e->se_failed = 0;
 e->se_input_fd = WPE_SESSEND_NO_FD;
 e->se_job_fail = 0;
 e->se_job_drain = 0;
 e->se_job_tell = 0;
 e->se_job_close = 0;
 e->se_linked = 0;
 e->se_fail_why = E_D_REQ_GONE;
 e->se_ops = ops;
 e->se_session = session;
 e->se_next = NULL;
 return 0;
}

/**
 * wpe_sessend_renew - The session starts again on a new child: the end of the
 * first is over, and the second begins live.
 * @e: the end of the session.
 *
 * What the user gets: a build server whose launcher is started once more is
 * not ended by the first launcher's end, nor by a writer of the first: the
 * writer's watch goes, and whatever the loop still owed the first end goes
 * with it.  The calls of the owner that are on the stack stay counted, and a
 * close asked meanwhile is still asked.
 */
void wpe_sessend_renew(WpeSessEnd *e)
{
 int depth = e->se_depth, closing = e->se_closing, muted = e->se_muted;

 sessend_unwatch_input(e);
 sessend_unlink(e);
 e->se_cause = WPE_SESSEND_LIVE;
 e->se_nested = WPE_SESSEND_LIVE;
 e->se_taking = 0;
 e->se_muted = muted;
 e->se_depth = depth;
 e->se_closing = closing;
 e->se_failed = 0;
 e->se_job_fail = 0;
 e->se_job_drain = 0;
 e->se_job_tell = 0;
 e->se_job_close = 0;
 e->se_fail_why = E_D_REQ_GONE;
}

/**
 * wpe_sessend_watch_input - @fd is the writer the loop watches for @e.
 *
 * A queue of @fd that fails on the loop ends the session: the user reads why
 * a request did not answer at once, instead of after the deadline of a server
 * that stopped reading its input a minute ago.  A second call moves the watch,
 * so the first number's entry never reaches this session again.
 * Return: 0, or -1 when the loop cannot keep the owner.
 */
int wpe_sessend_watch_input(WpeSessEnd *e, int fd)
{
 if (fd < 0)
  return -1;
 if (e->se_input_fd != WPE_SESSEND_NO_FD && e->se_input_fd != fd)
  sessend_unwatch_input(e);
 if (wpe_fd_write_failed_set(fd, sessend_on_write_failed, e) != 0)
  return -1;
 e->se_input_fd = fd;
 return 0;
}

/**
 * wpe_sessend_wrote - Signal 1: a message handed to wpe_fd_write answered
 * @write_result.
 *
 * A message that could not be handed over ends the session, because the two
 * ends of the stream no longer hold the same messages: every request out is
 * told, and the next one is refused at once.  A session that has ended takes
 * no message, and a reply the drain itself lost does not settle the cause
 * (the drain does).
 * Return: 0 when the message is on its way, -1 when it was lost.
 */
int wpe_sessend_wrote(WpeSessEnd *e, int write_result)
{
 if (wpe_sessend_over(e))
  return -1;
 if (write_result == WPE_FD_WRITE_SENT || write_result == WPE_FD_WRITE_QUEUED)
  return 0;
 sessend_signal(e, WPE_SESSEND_INPUT_LOST, SESSEND_NO_DRAIN, SESSEND_AT_A_CALL);
 return -1;
}

/**
 * wpe_sessend_child_ended - Signal 3: the session's process ended.
 *
 * Something the child left behind may hold its output open, so no end of file
 * ever comes and the requests out would wait for their deadline.  The drain
 * hands over what the child already wrote, then the table is failed and the
 * host is told that it exited.
 */
void wpe_sessend_child_ended(WpeSessEnd *e)
{
 sessend_signal(e, WPE_SESSEND_EXITED, SESSEND_DRAIN_FIRST, SESSEND_FROM_LOOP);
}

/**
 * wpe_sessend_output_ended - Signal 4: the session's output reached end of
 * file.  The client's reader calls it after it dispatched what came with the
 * end, so an answer that arrived with the end of file still reaches its owner.
 */
void wpe_sessend_output_ended(WpeSessEnd *e)
{
 sessend_signal(e, WPE_SESSEND_OUTPUT_ENDED, SESSEND_NO_DRAIN, SESSEND_FROM_LOOP);
}

/**
 * wpe_sessend_stop - Signal 5: the user or the editor ended the session.
 *
 * The host is muted first, so it is never told of an end it is making, and
 * the table is failed with the client's own stopped_as, as a close does
 * today.  A stop asked inside one of the session's own calls is finished by
 * the loop: the frame that is still running reads the session.
 */
void wpe_sessend_stop(WpeSessEnd *e)
{
 e->se_muted = 1;
 sessend_depth_enter(e);
 if (e->se_depth > 1)
  e->se_closing = 1;
 else
 {
  sessend_end(e, WPE_SESSEND_STOPPED, SESSEND_NO_DRAIN, SESSEND_FROM_LOOP);
  sessend_fail_owed(e);
 }
 sessend_depth_leave(e);
}

/** wpe_sessend_mute - The host gave this session up: its end is not told. */
void wpe_sessend_mute(WpeSessEnd *e)
{
 e->se_muted = 1;
}

/**
 * wpe_sessend_release - Forget @e before its memory goes.
 *
 * A session released with a tell owed is never told, and its descriptor's
 * entry goes with it, so a queue that fails afterwards reaches nobody and a
 * number the system reuses is not read as this session's.  A release asked
 * inside one of the session's own calls is finished by the loop, like a stop.
 */
void wpe_sessend_release(WpeSessEnd *e)
{
 if (e->se_depth > 0)
 {
  e->se_closing = 1;
  return;
 }
 sessend_unwatch_input(e);
 sessend_depth_enter(e);
 sessend_fail_owed(e);
 sessend_depth_leave(e);
 sessend_unlink(e);
}

/**
 * wpe_sessend_enter - A client's own call into the session begins: until the
 * matching wpe_sessend_leave, a close asked from anywhere waits for the loop.
 * A reader that dispatches continuations outside any owner call (a DONE from
 * what it just read) brackets the dispatch with this pair, so a continuation
 * that closes the session never frees it under the reader.
 */
void wpe_sessend_enter(WpeSessEnd *e)
{
 sessend_depth_enter(e);
}

/**
 * wpe_sessend_leave - The call that began with wpe_sessend_enter returned.
 * A close asked inside it, and whatever the loop owes the session, is served
 * from the loop once the outermost call has returned.
 */
void wpe_sessend_leave(WpeSessEnd *e)
{
 sessend_depth_leave(e);
}

/** wpe_sessend_over - Has this session ended?  A close it asked for and the
 * loop has not finished counts, and so does the drain: no message, request or
 * start goes to a session that is ending. */
int wpe_sessend_over(const WpeSessEnd *e)
{
 return e->se_cause != WPE_SESSEND_LIVE || e->se_closing || e->se_taking;
}

/** wpe_sessend_cause - How it ended, for the client's sentence. */
WpeSessEndCause wpe_sessend_cause(const WpeSessEnd *e)
{
 return e->se_cause;
}

/** wpe_sessend_busy - Is an owner call of this session on the stack?  While
 * it is, a close is marked and the loop finishes it, so the frame still
 * running never reads the session's freed memory. */
int wpe_sessend_busy(const WpeSessEnd *e)
{
 return e->se_depth > 0;
}
