/* test_sessend.c -- one owner of "this session has ended".
 *
 * A language server, a debug adapter or the build server can end while
 * requests are out to it, and each client used to handle a different subset
 * of the five ways it can end: a request then waited for its deadline (30 s,
 * 240 s for the build server) and the user read "waiting for X", then "gave
 * up", about a session that was gone the whole time.  we_sessend.[ch] owns
 * the end; these rows are its contract.
 *
 * Each row is red under the named mutation of its comment, and waits only
 * through test_loop_until: the bound is how long a red run takes, a green run
 * ends the moment its predicate holds.
 */
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#include "we_sessend.h"
#include "test_watchdog.h"
#include "test_loop_until.h"

#define ROW_BOUND_MS   2000L  /* how long a red row waits, before the scale */
#define ROW_PASSES     3      /* loop passes that show nothing more happens */
#define ORDER_MAX      8      /* the owner's calls a row follows, in order    */
#define ROWS_GUARD_S   60     /* all the rows, at most                        */
#define FILL_CHUNK     4096   /* what fills a pipe                            */
#define QUEUE_TEXT     "a message that has to wait\n"
#define QUEUE_WHAT     "the test's session"
#define QUEUE_ENDS     "the test ends it"

/* What the owner called, in every session: a row whose session was freed by
   its own close still reads these. */
static int drains_seen;
static int fails_seen;
static int tells_seen;
static int closes_seen;
static int busy_at_fail_seen;    /* wpe_sessend_busy inside the last fail_all  */
static int busy_at_told_seen;    /* wpe_sessend_busy inside the last told      */
static E_D_REQ_END fail_why_seen; /* what the last fail_all was told           */

/* One test session: what a client holds, and what the owner did to it. */
typedef struct test_session {
 WpeSessEnd end;
 int drain_calls;
 int fail_calls;
 int told_calls;
 int told_at;              /* the tell's place among the tells of the run */
 E_D_REQ_END fail_why;
 WpeSessEndCause told_cause;
 char order[ORDER_MAX];    /* "D" drain, "F" fail, "T" told, "C" closed     */
 int order_n;
 int drain_polls;          /* the drain runs this many nested loop passes   */
 int drain_writes;         /* the drain hands over a message that is lost   */
 int drain_write_result;   /* ... and this is what it answered              */
 int drain_reports_child;  /* the drain reports the child's end             */
 int drain_meets_eof;      /* the drain meets the end of the output         */
 int told_at_drain;        /* the tells seen when the drain ended           */
 int busy_at_fail;         /* wpe_sessend_busy inside fail_all              */
 int fail_closes;          /* fail_all asks to close the session            */
 int fail_polls;           /* fail_all runs this many nested loop passes    */
 int told_frees;           /* told reaps the session and frees it           */
 int drain_sends;          /* the drain hands over a message that is sent   */
 int drain_sent_result;    /* ... and this is what it answered              */
 int drain_over;           /* wpe_sessend_over inside the drain             */
} test_session;

/* A continuation of the table's failure may ask for the session's close:
   on_fail_all does, and this is what a client's close then does. */
static void session_close_asked(test_session *s);

/** note_order - One more of the owner's calls, in the order it came. */
static void note_order(test_session *s, char step)
{
 if (s->order_n < ORDER_MAX - 1)
  s->order[s->order_n++] = step;
 s->order[s->order_n] = '\0';
}

/** loop_passes_nested - @n passes of the fd loop, run from inside a callback
 * of the owner, as a continuation that opens a box runs them. */
static void loop_passes_nested(int n)
{
 int i;

 for (i = 0; i < n; i++)
  wpe_fd_poll(0);
}

/** on_drain - What a client's reader does at an end the loop brought: hand
 * over what the child already wrote.  The row's flags stand for the answers,
 * the end of the output and the lost reply a real dispatch can meet. */
static void on_drain(void *session)
{
 test_session *s = session;

 s->drain_calls++;
 drains_seen++;
 note_order(s, 'D');
 loop_passes_nested(s->drain_polls);
 s->drain_over = wpe_sessend_over(&s->end);
 if (s->drain_sends)
  s->drain_sent_result = wpe_sessend_wrote(&s->end, WPE_FD_WRITE_SENT);
 if (s->drain_writes)
  s->drain_write_result = wpe_sessend_wrote(&s->end, WPE_FD_WRITE_CLOSED);
 if (s->drain_reports_child)
  wpe_sessend_child_ended(&s->end);
 if (s->drain_meets_eof)
  wpe_sessend_output_ended(&s->end);
 s->told_at_drain = s->told_calls;
}

/** on_fail_all - The client's whole request table, failed at once. */
static void on_fail_all(void *session, E_D_REQ_END why)
{
 test_session *s = session;

 s->fail_calls++;
 fails_seen++;
 s->fail_why = why;
 fail_why_seen = why;
 note_order(s, 'F');
 s->busy_at_fail = wpe_sessend_busy(&s->end);
 busy_at_fail_seen = s->busy_at_fail;
 loop_passes_nested(s->fail_polls);
 if (s->fail_closes)
  session_close_asked(s);
}

/** on_told - The client's host, from the loop, with the cause. */
static void on_told(void *session, WpeSessEndCause cause)
{
 test_session *s = session;

 tells_seen++;
 s->told_calls++;
 s->told_at = tells_seen;
 s->told_cause = cause;
 note_order(s, 'T');
 busy_at_told_seen = wpe_sessend_busy(&s->end);
 if (s->told_frees)
 {
  /* A host that reaps the session in its tell: nothing of it is read after. */
  wpe_sessend_release(&s->end);
  free(s);
 }
}

/** on_closed - The session's memory goes back: a close asked inside one of
 * the session's own calls is finished here, and nowhere else. */
static void on_closed(void *session)
{
 test_session *s = session;

 closes_seen++;
 note_order(s, 'C');
 free(s);
}

static const WpeSessEndOps session_ops = {
 "the test session", E_D_REQ_GONE, on_drain, on_fail_all, on_told, on_closed
};

/* A client whose stop tells its requests "the user cancelled". */
static const WpeSessEndOps cancel_ops = {
 "the test session", E_D_REQ_CANCELLED, on_drain, on_fail_all, on_told, on_closed
};

/* A client whose host learns of the end through its own chain: no tell. */
static const WpeSessEndOps silent_ops = {
 "the test session", E_D_REQ_GONE, on_drain, on_fail_all, NULL, on_closed
};

/** session_new - A session of its own memory, as a client's is. */
static test_session *session_new(const WpeSessEndOps *ops)
{
 test_session *s = calloc(1, sizeof *s);

 if (!s)
  return NULL;
 if (wpe_sessend_init(&s->end, ops, s) != 0)
 {
  free(s);
  return NULL;
 }
 return s;
}

/** session_free - A row is done with a session it did not close. */
static void session_free(test_session *s)
{
 wpe_sessend_release(&s->end);
 free(s);
}

/** session_close_asked - What a client's close does when a continuation asks
 * for it: the host is muted, the session is stopped, and the memory goes back
 * only when no owner call is on the stack.  The loop finishes the rest. */
static void session_close_asked(test_session *s)
{
 wpe_sessend_mute(&s->end);
 wpe_sessend_stop(&s->end);
 if (wpe_sessend_busy(&s->end))
  return;
 wpe_sessend_release(&s->end);
 free(s);
}

/** counters_reset - A row counts the owner's calls itself. */
static void counters_reset(void)
{
 drains_seen = 0;
 fails_seen = 0;
 tells_seen = 0;
 closes_seen = 0;
 busy_at_fail_seen = -1;
 busy_at_told_seen = -1;
 fail_why_seen = E_D_REQ_CANCELLED;
}

static int told_once(void *ctx)
{
 return ((test_session *)ctx)->told_calls >= 1;
}

static int session_over(void *ctx)
{
 return wpe_sessend_over(&((test_session *)ctx)->end);
}

static int a_close_finished(void *ctx)
{
 (void)ctx;
 return closes_seen >= 1;
}

static int a_tell_came(void *ctx)
{
 (void)ctx;
 return tells_seen >= 1;
}

static int a_table_failed(void *ctx)
{
 (void)ctx;
 return fails_seen >= 1;
}

typedef struct {
 test_session *a;
 test_session *b;
} test_pair;

static int both_told(void *ctx)
{
 test_pair *p = ctx;

 return p->a->told_calls >= 1 && p->b->told_calls >= 1;
}

static int both_failed(void *ctx)
{
 test_pair *p = ctx;

 return p->a->fail_calls >= 1 && p->b->fail_calls >= 1;
}

/* --- a queue that has to wait, and then fails on the loop ----------------- */

static void set_nonblocking(int fd)
{
 fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

/** fill_until_full - Fill @fd (non-blocking) until it takes no more. */
static long fill_until_full(int fd)
{
 char chunk[FILL_CHUNK];
 long total = 0;
 ssize_t w;

 memset(chunk, 'f', sizeof chunk);
 while ((w = write(fd, chunk, sizeof chunk)) > 0)
  total += w;
 return total;
}

/** full_pipe - A pipe with both ends non-blocking and its pipe full. */
static long full_pipe(int p[2])
{
 if (pipe(p) != 0)
  return -1;
 set_nonblocking(p[0]);
 set_nonblocking(p[1]);
 return fill_until_full(p[1]);
}

/**
 * queue_on_a_full_pipe - A pipe whose reader is still open, full, with one
 * message waiting in the loop's queue behind the fill: what a session writes
 * to a child that stopped reading.
 * Return: 0, or -1.
 */
static int queue_on_a_full_pipe(int p[2])
{
 if (full_pipe(p) <= 0)
  return -1;
 if (wpe_fd_write(p[1], QUEUE_TEXT, strlen(QUEUE_TEXT), QUEUE_WHAT,
                  QUEUE_ENDS) != WPE_FD_WRITE_QUEUED)
  return -1;
 return 0;
}

static int queue_dropped(void *ctx)
{
 return wpe_fd_write_pending(*(int *)ctx) == 0;
}

/**
 * end_a_session_from_the_loop - @s watches a writer whose queue fails on the
 * loop, as a child that closed its input leaves it: the one end no client
 * handled before this owner existed.
 * Return: 0 when the session ended, -1 when the row's state could not be made.
 */
static int end_a_session_from_the_loop(test_session *s, int p[2])
{
 if (queue_on_a_full_pipe(p) != 0)
  return -1;
 if (wpe_sessend_watch_input(&s->end, p[1]) != 0)
  return -1;
 close(p[0]);
 p[0] = -1;
 if (!test_loop_until(session_over, s, ROW_BOUND_MS))
  return -1;
 return 0;
}

/** queue_cleanup - What a row leaves of its pipe. */
static void queue_cleanup(int p[2])
{
 if (p[0] >= 0)
  close(p[0]);
 if (p[1] >= 0)
  wpe_fd_close(p[1]);
 p[0] = -1;
 p[1] = -1;
}

/* S-10.  A session whose end the loop cannot owe is refused: its requests
   would wait for their deadlines and the user would read nothing.
   Breaks when: wpe_sessend_init does not read the answer of
   wpe_loop_owed_set, or takes no ops that cannot fail the table or drain.
   First of the rows: it needs the loop's owed call still unnamed. */
/* @scenario SC-session-end-20 */
static void another_owed_fn(void)
{
 /* A second owner of the loop's owed call: it is never run here. */
}

static int test_init_refuses_a_session_it_cannot_tell(void)
{
 pid_t pid;
 int status;

 pid = fork();
 if (pid < 0)
 {
  printf("FAIL: S-10: no child to ask in\n");
  return 1;
 }
 if (pid == 0)
 {
  test_session s;
  WpeSessEndOps no_fail = session_ops;
  WpeSessEndOps no_drain = session_ops;

  no_fail.fail_all = NULL;
  no_drain.drain = NULL;
  if (wpe_sessend_init(&s.end, NULL, &s) != -1)
   _exit(1);
  if (wpe_sessend_init(&s.end, &no_fail, &s) != -1)
   _exit(2);
  if (wpe_sessend_init(&s.end, &no_drain, &s) != -1)
   _exit(3);
  if (wpe_loop_owed_set(another_owed_fn) != 0)
   _exit(4);
  if (wpe_sessend_init(&s.end, &session_ops, &s) != -1)
   _exit(5);
  _exit(0);
 }
 status = test_wait_child(pid, ROW_BOUND_MS);
 if (status < 0)
 {
  printf("FAIL: S-10: the child did not end\n");
  return 1;
 }
 if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
 {
  printf("FAIL: S-10: init answered 0 where it must refuse (%d)\n",
         WEXITSTATUS(status));
  return 1;
 }
 return 0;
}

/* S-1.  Three signals on one session: the table is failed once, the host is
   told once, and the cause is the first signal's.
   Breaks when: sessend_first_signal does not test for a session that has
   ended. */
/* @scenario SC-session-end-21 */
static int test_three_signals_end_a_session_once(void)
{
 test_session *s = session_new(&session_ops);
 int rc = 0;

 counters_reset();
 if (!s)
 {
  printf("FAIL: S-1: no session\n");
  return 1;
 }
 wpe_sessend_output_ended(&s->end);
 wpe_sessend_child_ended(&s->end);
 if (wpe_sessend_wrote(&s->end, WPE_FD_WRITE_CLOSED) != -1)
 {
  printf("FAIL: S-1: a message to a session that ended was taken\n");
  rc = 1;
 }
 if (s->fail_calls != 1 || s->fail_why != E_D_REQ_GONE)
 {
  printf("FAIL: S-1: the table was failed %d times with %d, not once with GONE\n",
         s->fail_calls, (int)s->fail_why);
  rc = 1;
 }
 if (wpe_sessend_cause(&s->end) != WPE_SESSEND_OUTPUT_ENDED)
 {
  printf("FAIL: S-1: the cause is %d, not the first signal's\n",
         (int)wpe_sessend_cause(&s->end));
  rc = 1;
 }
 if (!test_loop_until(told_once, s, ROW_BOUND_MS))
 {
  printf("FAIL: S-1: the host was never told\n");
  rc = 1;
 }
 else if (s->told_calls != 1 || s->told_cause != WPE_SESSEND_OUTPUT_ENDED)
 {
  printf("FAIL: S-1: the host was told %d times with cause %d\n",
         s->told_calls, (int)s->told_cause);
  rc = 1;
 }
 test_loop_passes(ROW_PASSES);
 if (s->fail_calls != 1 || s->told_calls != 1)
 {
  printf("FAIL: S-1: after three more passes the table was failed %d times and "
         "the host told %d\n", s->fail_calls, s->told_calls);
  rc = 1;
 }
 session_free(s);
 return rc;
}

/* S-2.  The host is told from the loop, never inside the signal that ended
   the session, and two sessions that ended in one pass are each told once,
   in the order they ended.
   Breaks when: sessend_owe_tell calls the host instead of owing the call. */
/* @scenario SC-session-end-22 */
static int test_the_host_is_told_from_the_loop_not_inside_the_signal(void)
{
 test_session *a = session_new(&session_ops);
 test_session *b = session_new(&session_ops);
 test_pair pair;
 int rc = 0;

 counters_reset();
 if (!a || !b)
 {
  printf("FAIL: S-2: no session\n");
  if (a) session_free(a);
  if (b) session_free(b);
  return 1;
 }
 pair.a = a;
 pair.b = b;
 wpe_sessend_output_ended(&a->end);
 if (a->told_calls != 0)
 {
  printf("FAIL: S-2: the host was told inside the signal\n");
  rc = 1;
 }
 wpe_sessend_child_ended(&b->end);
 if (b->told_calls != 0)
 {
  printf("FAIL: S-2: the host was told inside the second signal\n");
  rc = 1;
 }
 if (!test_loop_until(both_told, &pair, ROW_BOUND_MS))
 {
  printf("FAIL: S-2: the loop told %d and %d sessions of two\n",
         a->told_calls, b->told_calls);
  rc = 1;
 }
 if (a->told_calls != 1 || b->told_calls != 1)
 {
  printf("FAIL: S-2: told %d and %d times, not once each\n",
         a->told_calls, b->told_calls);
  rc = 1;
 }
 if (a->told_at != 1 || b->told_at != 2)
 {
  printf("FAIL: S-2: told in the order %d, %d, not the order they ended\n",
         a->told_at, b->told_at);
  rc = 1;
 }
 if (a->told_cause != WPE_SESSEND_OUTPUT_ENDED || b->told_cause != WPE_SESSEND_EXITED)
 {
  printf("FAIL: S-2: told with the causes %d and %d\n",
         (int)a->told_cause, (int)b->told_cause);
  rc = 1;
 }
 session_free(a);
 session_free(b);
 return rc;
}

/* S-3.  A stop fails the table with the client's own "the user cancelled"
   and tells no host; a session the host gave up is not told either; a client
   with no tell ends cleanly.
   Breaks when: sessend_owe_tell does not read the mute. */
/* @scenario SC-session-end-23 */
static int test_a_stop_tells_no_host_and_a_muted_end_is_not_told(void)
{
 test_session *a = session_new(&cancel_ops);
 test_session *b = session_new(&session_ops);
 test_session *c = session_new(&silent_ops);
 int rc = 0;

 counters_reset();
 if (!a || !b || !c)
 {
  printf("FAIL: S-3: no session\n");
  if (a) session_free(a);
  if (b) session_free(b);
  if (c) session_free(c);
  return 1;
 }
 wpe_sessend_stop(&a->end);
 if (a->fail_calls != 1 || a->fail_why != E_D_REQ_CANCELLED)
 {
  printf("FAIL: S-3: a stop failed the table %d times with %d\n",
         a->fail_calls, (int)a->fail_why);
  rc = 1;
 }
 if (wpe_sessend_cause(&a->end) != WPE_SESSEND_STOPPED || !wpe_sessend_over(&a->end))
 {
  printf("FAIL: S-3: a stopped session reads as cause %d, over %d\n",
         (int)wpe_sessend_cause(&a->end), wpe_sessend_over(&a->end));
  rc = 1;
 }
 wpe_sessend_mute(&b->end);
 wpe_sessend_output_ended(&b->end);
 wpe_sessend_output_ended(&c->end);
 test_loop_passes(ROW_PASSES);
 if (a->told_calls != 0 || b->told_calls != 0)
 {
  printf("FAIL: S-3: a stop told its host %d times and a muted end %d\n",
         a->told_calls, b->told_calls);
  rc = 1;
 }
 if (b->fail_calls != 1 || b->fail_why != E_D_REQ_GONE)
 {
  printf("FAIL: S-3: a muted end failed the table %d times with %d\n",
         b->fail_calls, (int)b->fail_why);
  rc = 1;
 }
 if (c->fail_calls != 1 || tells_seen != 0)
 {
  printf("FAIL: S-3: a client with no tell failed its table %d times and saw "
         "%d tells\n", c->fail_calls, tells_seen);
  rc = 1;
 }
 session_free(a);
 session_free(b);
 session_free(c);
 return rc;
}

/* S-4.  An end the loop brought hands over what the child already wrote
   before the table is failed; an end that came from inside a send does not
   drain; a queue that fails on the loop ends its session drained.
   Breaks when: sessend_end fails the table before the drain. */
/* @scenario SC-session-end-24 */
static int test_an_end_the_loop_brought_drains_before_it_fails(void)
{
 test_session *a = session_new(&session_ops);
 test_session *c = session_new(&session_ops);
 test_session *d;
 int p[2];
 int rc = 0;

 counters_reset();
 p[0] = p[1] = -1;
 if (!a || !c)
 {
  printf("FAIL: S-4: no session\n");
  if (a) session_free(a);
  if (c) session_free(c);
  return 1;
 }
 wpe_sessend_child_ended(&a->end);
 if (strcmp(a->order, "DF") != 0)
 {
  printf("FAIL: S-4: the owner called \"%s\", not the drain and then the table\n",
         a->order);
  rc = 1;
 }
 if (!test_loop_until(told_once, a, ROW_BOUND_MS))
 {
  printf("FAIL: S-4: the host was never told\n");
  rc = 1;
 }
 else if (strcmp(a->order, "DFT") != 0)
 {
  printf("FAIL: S-4: the owner called \"%s\", not the drain, the table and the host\n",
         a->order);
  rc = 1;
 }
 if (wpe_sessend_wrote(&c->end, WPE_FD_WRITE_CLOSED) != -1)
 {
  printf("FAIL: S-4: a lost message was taken\n");
  rc = 1;
 }
 if (c->drain_calls != 0)
 {
  printf("FAIL: S-4: an end from inside a send drained (%d calls)\n", c->drain_calls);
  rc = 1;
 }
 if (!test_loop_until(told_once, c, ROW_BOUND_MS))
 {
  printf("FAIL: S-4: the host of a lost input was never told\n");
  rc = 1;
 }
 else if (c->fail_calls != 1 || strcmp(c->order, "DFT") != 0)   /* the loop reads first, then fails the table */
 {
  printf("FAIL: S-4: a lost input failed its table %d times and called \"%s\"\n",
         c->fail_calls, c->order);
  rc = 1;
 }
 session_free(a);
 session_free(c);
 d = session_new(&session_ops);
 if (!d)
 {
  printf("FAIL: S-4: no session for a queue that fails on the loop\n");
  queue_cleanup(p);
  return rc ? rc : 1;
 }
 if (end_a_session_from_the_loop(d, p) != 0)
 {
  printf("FAIL: S-4: a queue that failed on the loop never ended its session\n");
  rc = 1;
 }
 else
 {
  if (wpe_sessend_cause(&d->end) != WPE_SESSEND_INPUT_LOST)
  {
   printf("FAIL: S-4: a failed queue made the cause %d\n",
          (int)wpe_sessend_cause(&d->end));
   rc = 1;
  }
  if (d->drain_calls != 1 || d->fail_calls != 1 || d->fail_why != E_D_REQ_GONE)
  {
   printf("FAIL: S-4: a failed queue drained %d times and failed its table %d "
          "times with %d\n", d->drain_calls, d->fail_calls, (int)d->fail_why);
   rc = 1;
  }
  if (!test_loop_until(told_once, d, ROW_BOUND_MS))
  {
   printf("FAIL: S-4: the host of a failed queue was never told\n");
   rc = 1;
  }
 }
 session_free(d);
 queue_cleanup(p);
 return rc;
}

/* S-5.  A session released with a tell owed is never told, and its
   descriptor's owner entry goes with it: a queue that fails after the release
   reaches nobody.  The second half reads the miss through a session made
   after the first one was freed, which is where a stale owner entry lands.
   Breaks when: wpe_sessend_release leaves the entry on the owed list, or
   keeps the descriptor's owner. */
/* @scenario SC-session-end-25 */
static int test_a_released_session_is_never_told_and_owns_no_descriptor(void)
{
 test_session *freed;
 test_session *next;
 int p[2];
 int rc = 0;

 counters_reset();
 p[0] = p[1] = -1;
 freed = session_new(&session_ops);
 if (!freed)
 {
  printf("FAIL: S-5: no session\n");
  return 1;
 }
 wpe_sessend_output_ended(&freed->end);
 if (freed->fail_calls != 1)
 {
  printf("FAIL: S-5: the table was not failed before the release\n");
  rc = 1;
 }
 wpe_sessend_release(&freed->end);
 free(freed);
 test_loop_passes(ROW_PASSES);
 if (tells_seen != 0)
 {
  printf("FAIL: S-5: a released session was told (%d tells)\n", tells_seen);
  rc = 1;
 }
 next = session_new(&session_ops);
 if (!next)
 {
  printf("FAIL: S-5: no session for the descriptor\n");
  return rc ? rc : 1;
 }
 if (queue_on_a_full_pipe(p) != 0 || wpe_sessend_watch_input(&next->end, p[1]) != 0)
 {
  printf("FAIL: S-5: no full pipe with a watched writer\n");
  queue_cleanup(p);
  session_free(next);
  return rc ? rc : 1;
 }
 wpe_sessend_release(&next->end);
 free(next);
 next = session_new(&session_ops);
 if (!next)
 {
  printf("FAIL: S-5: no session after the released one\n");
  queue_cleanup(p);
  return rc ? rc : 1;
 }
 close(p[0]);
 p[0] = -1;
 if (!test_loop_until(queue_dropped, &p[1], ROW_BOUND_MS))
 {
  printf("FAIL: S-5: the queue of a released session was never dropped\n");
  rc = 1;
 }
 test_loop_passes(ROW_PASSES);
 if (next->fail_calls != 0 || wpe_sessend_over(&next->end))
 {
  printf("FAIL: S-5: a released session's descriptor ended the session made "
         "after it (%d failures, over %d)\n", next->fail_calls,
         wpe_sessend_over(&next->end));
  rc = 1;
 }
 session_free(next);
 queue_cleanup(p);
 return rc;
}

/* S-6.  What a write answers: a message on its way keeps the session, a
   message that was lost ends it, and a session that has ended takes no
   message, not even one the loop would have written.  A lost message fails
   its table from the loop, not inside the send: no continuation of a request
   told "the session is over" runs under the sender that lost the input.
   Breaks when: wpe_sessend_wrote ends a session only for a closed input, or
   fails the table inside the send. */
/* @scenario SC-session-end-26 */
static int test_wrote_ends_a_session_for_a_lost_message_only(void)
{
 test_session *refused = session_new(&session_ops);
 test_session *closed = session_new(&session_ops);
 test_pair pair;
 int rc = 0;

 counters_reset();
 if (!refused || !closed)
 {
  printf("FAIL: S-6: no session\n");
  if (refused) session_free(refused);
  if (closed) session_free(closed);
  return 1;
 }
 pair.a = refused;
 pair.b = closed;
 if (wpe_sessend_wrote(&refused->end, WPE_FD_WRITE_SENT) != 0 ||
     wpe_sessend_wrote(&refused->end, WPE_FD_WRITE_QUEUED) != 0)
 {
  printf("FAIL: S-6: a message on its way was not taken\n");
  rc = 1;
 }
 if (wpe_sessend_over(&refused->end))
 {
  printf("FAIL: S-6: a message on its way ended the session\n");
  rc = 1;
 }
 if (wpe_sessend_wrote(&refused->end, WPE_FD_WRITE_REFUSED) != -1)
 {
  printf("FAIL: S-6: a refused message was taken\n");
  rc = 1;
 }
 if (!wpe_sessend_over(&refused->end) ||
     wpe_sessend_cause(&refused->end) != WPE_SESSEND_INPUT_LOST)
 {
  printf("FAIL: S-6: a refused message left the session at cause %d, over %d\n",
         (int)wpe_sessend_cause(&refused->end), wpe_sessend_over(&refused->end));
  rc = 1;
 }
 if (wpe_sessend_wrote(&refused->end, WPE_FD_WRITE_SENT) != -1)
 {
  printf("FAIL: S-6: a session that ended took a message\n");
  rc = 1;
 }
 if (wpe_sessend_wrote(&closed->end, WPE_FD_WRITE_CLOSED) != -1 ||
     wpe_sessend_cause(&closed->end) != WPE_SESSEND_INPUT_LOST)
 {
  printf("FAIL: S-6: a closed input left the session at cause %d\n",
         (int)wpe_sessend_cause(&closed->end));
  rc = 1;
 }
 if (refused->fail_calls != 0 || closed->fail_calls != 0)
 {
  printf("FAIL: S-6: a lost message failed its table inside the send (%d and %d)\n",
         refused->fail_calls, closed->fail_calls);
  rc = 1;
 }
 if (!test_loop_until(both_failed, &pair, ROW_BOUND_MS))
 {
  printf("FAIL: S-6: the loop failed %d and %d tables of two\n",
         refused->fail_calls, closed->fail_calls);
  rc = 1;
 }
 if (refused->fail_calls != 1 || closed->fail_calls != 1 ||
     refused->fail_why != E_D_REQ_GONE)
 {
  printf("FAIL: S-6: the tables were failed %d and %d times with %d, not once "
         "each with GONE\n", refused->fail_calls, closed->fail_calls,
         (int)refused->fail_why);
  rc = 1;
 }
 if (!test_loop_until(told_once, refused, ROW_BOUND_MS))
 {
  printf("FAIL: S-6: the host was never told\n");
  rc = 1;
 }
 else if (strcmp(refused->order, "DFT") != 0)   /* the loop reads first, then fails the table */
 {
  printf("FAIL: S-6: the owner called \"%s\", not the table and then the host\n",
         refused->order);
  rc = 1;
 }
 session_free(refused);
 session_free(closed);
 return rc;
}

/* S-7.  A nested loop pass inside the drain does not deliver the tell of the
   end the drain belongs to: the host is told once, by a later pass, with no
   frame of the engine under it.
   Breaks when: sessend_end owes the tell before the drain. */
/* @scenario SC-session-end-27 */
static int test_a_nested_pass_in_the_drain_does_not_deliver_the_tell(void)
{
 test_session *s = session_new(&session_ops);
 int rc = 0;

 counters_reset();
 if (!s)
 {
  printf("FAIL: S-7: no session\n");
  return 1;
 }
 s->drain_polls = ROW_PASSES;
 wpe_sessend_child_ended(&s->end);
 if (s->told_at_drain != 0)
 {
  printf("FAIL: S-7: the drain's own loop passes told the host (%d tells)\n",
         s->told_at_drain);
  rc = 1;
 }
 if (s->told_calls != 0)
 {
  printf("FAIL: S-7: the host was told inside the signal\n");
  rc = 1;
 }
 if (!test_loop_until(told_once, s, ROW_BOUND_MS))
 {
  printf("FAIL: S-7: the host was never told\n");
  rc = 1;
 }
 else if (s->told_calls != 1 || s->told_cause != WPE_SESSEND_EXITED)
 {
  printf("FAIL: S-7: told %d times with cause %d\n",
         s->told_calls, (int)s->told_cause);
  rc = 1;
 }
 session_free(s);
 return rc;
}

/* S-8.  A signal that arrives while the drain runs is noted, not taken: a
   reply the drain itself lost answers -1 and leaves the cause alone, the end
   of the output the drain met wins, and a child's end reported inside the
   drain does not replace the cause the end was entered with.
   Breaks when: sessend_settle_cause keeps the entering cause whatever the
   drain met, or takes the nested one; and when wpe_sessend_wrote answers for
   a message the drain lost as it does for one on its way. */
/* @scenario SC-session-end-28 */
static int test_a_nested_signal_during_the_drain_keeps_its_precedence(void)
{
 test_session *lost = session_new(&session_ops);
 test_session *child = session_new(&session_ops);
 test_session *eof = session_new(&session_ops);
 int p[2];
 int rc = 0;

 counters_reset();
 p[0] = p[1] = -1;
 if (!lost || !child || !eof)
 {
  printf("FAIL: S-8: no session\n");
  if (lost) session_free(lost);
  if (child) session_free(child);
  if (eof) session_free(eof);
  return 1;
 }
 lost->drain_writes = 1;
 child->drain_reports_child = 1;
 eof->drain_meets_eof = 1;
 if (end_a_session_from_the_loop(lost, p) != 0)
 {
  printf("FAIL: S-8: a drain that lost its reply never ended its session\n");
  rc = 1;
 }
 else
 {
  if (lost->drain_write_result != -1)
  {
   printf("FAIL: S-8: a message the drain lost answered %d\n",
          lost->drain_write_result);
   rc = 1;
  }
  if (lost->fail_calls != 1)
  {
   printf("FAIL: S-8: a lost reply failed the table %d times\n", lost->fail_calls);
   rc = 1;
  }
  if (wpe_sessend_cause(&lost->end) != WPE_SESSEND_INPUT_LOST)
  {
   printf("FAIL: S-8: a lost reply made the cause %d\n",
          (int)wpe_sessend_cause(&lost->end));
   rc = 1;
  }
  session_free(lost);
 }
 queue_cleanup(p);
 p[0] = p[1] = -1;
 if (end_a_session_from_the_loop(child, p) != 0)
 {
  printf("FAIL: S-8: a drain that reported the child's end never ended its session\n");
  rc = 1;
 }
 else
 {
  if (wpe_sessend_cause(&child->end) != WPE_SESSEND_INPUT_LOST)
  {
   printf("FAIL: S-8: a child's end reported by the drain made the cause %d\n",
          (int)wpe_sessend_cause(&child->end));
   rc = 1;
  }
  session_free(child);
 }
 queue_cleanup(p);
 p[0] = p[1] = -1;
 if (end_a_session_from_the_loop(eof, p) != 0)
 {
  printf("FAIL: S-8: a drain that met the end of the output never ended its session\n");
  rc = 1;
 }
 else
 {
  if (wpe_sessend_cause(&eof->end) != WPE_SESSEND_OUTPUT_ENDED)
  {
   printf("FAIL: S-8: the end of the output the drain met made the cause %d\n",
          (int)wpe_sessend_cause(&eof->end));
   rc = 1;
  }
  if (eof->fail_calls != 1)
  {
   printf("FAIL: S-8: the end of the output failed the table %d times\n",
          eof->fail_calls);
   rc = 1;
  }
  session_free(eof);
 }
 queue_cleanup(p);
 return rc;
}

/* S-9.  A close asked by a continuation of the table's own failure waits for
   the loop: the session's memory stays while the engine call is on the
   stack, the table is failed once, the host is not told of a stop it is
   making, and the memory goes back from the loop.
   Breaks when: wpe_sessend_busy says no owner call is on the stack. */
/* @scenario SC-session-end-29 */
static int test_a_close_asked_inside_a_continuation_waits_for_the_loop(void)
{
 test_session *s = session_new(&session_ops);
 int rc = 0;

 counters_reset();
 if (!s)
 {
  printf("FAIL: S-9: no session\n");
  return 1;
 }
 s->fail_closes = 1;
 wpe_sessend_output_ended(&s->end);
 if (s->busy_at_fail != 1)
 {
  printf("FAIL: S-9: the table was failed with no owner call on the stack\n");
  rc = 1;
 }
 if (closes_seen != 0)
 {
  /* The memory is already back: nothing of the session may be read. */
  printf("FAIL: S-9: the session's memory went back inside its own call\n");
  return 1;
 }
 if (!wpe_sessend_over(&s->end))
 {
  printf("FAIL: S-9: a session asked to close reads as live\n");
  rc = 1;
 }
 if (!test_loop_until(a_close_finished, NULL, ROW_BOUND_MS))
 {
  printf("FAIL: S-9: the loop never finished the close\n");
  session_free(s);
  return 1;
 }
 if (closes_seen != 1)
 {
  printf("FAIL: S-9: the close was finished %d times\n", closes_seen);
  rc = 1;
 }
 if (fails_seen != 1)
 {
  printf("FAIL: S-9: the table was failed %d times, not once\n", fails_seen);
  rc = 1;
 }
 if (tells_seen != 0)
 {
  printf("FAIL: S-9: a host was told of the stop it made (%d tells)\n", tells_seen);
  rc = 1;
 }
 test_loop_passes(ROW_PASSES);
 if (closes_seen != 1 || tells_seen != 0)
 {
  printf("FAIL: S-9: after three more passes the close ran %d times and %d tells came\n",
         closes_seen, tells_seen);
  rc = 1;
 }
 return rc;
}

/* S-7b.  A loop pass run inside fail_all (a box a continuation opens) does
   not tell the host while the session's own call is on the stack: a host that
   reaps the session in its tell would free it under fail_all.  The tell comes
   from a later pass, with no owner call on the stack.
   Breaks when: sessend_tell_owed serves an end whose depth is above 0. */
/* @scenario SC-session-end-30 */
static int test_a_pass_inside_fail_all_does_not_tell_under_the_call(void)
{
 test_session *s = session_new(&session_ops);
 int rc = 0;

 counters_reset();
 if (!s)
 {
  printf("FAIL: S-7b: no session\n");
  return 1;
 }
 s->fail_polls = ROW_PASSES;
 s->told_frees = 1;
 wpe_sessend_child_ended(&s->end);
 if (tells_seen != 0)
 {
  /* The host reaped the session under the engine's own call. */
  printf("FAIL: S-7b: the host was told under fail_all (busy %d)\n",
         busy_at_told_seen);
  return 1;
 }
 if (!test_loop_until(a_tell_came, NULL, ROW_BOUND_MS))
 {
  printf("FAIL: S-7b: the host was never told\n");
  session_free(s);
  return 1;
 }
 if (busy_at_told_seen != 0 || tells_seen != 1 || fails_seen != 1)
 {
  printf("FAIL: S-7b: told %d times with busy %d, table failed %d times\n",
         tells_seen, busy_at_told_seen, fails_seen);
  rc = 1;
 }
 test_loop_passes(ROW_PASSES);
 if (tells_seen != 1 || fails_seen != 1)
 {
  printf("FAIL: S-7b: after three more passes %d tells and %d failures\n",
         tells_seen, fails_seen);
  rc = 1;
 }
 return rc;
}

/* S-11.  A stop or a release that comes after a lost message still fails the
   table the loop owed, once, with the cause it was owed with; a close the
   loop finishes does the same and not what a stop tells.
   Breaks when: wpe_sessend_stop, wpe_sessend_release or
   sessend_close_from_loop leaves an owed failure behind. */
/* @scenario SC-session-end-34 */
static int test_a_stop_or_release_fails_the_table_a_lost_message_owed(void)
{
 test_session *stopped = session_new(&session_ops);
 test_session *released = session_new(&session_ops);
 test_session *closed = session_new(&cancel_ops);
 int rc = 0;

 if (!stopped || !released || !closed)
 {
  printf("FAIL: S-11: no session\n");
  if (stopped) session_free(stopped);
  if (released) session_free(released);
  if (closed) session_free(closed);
  return 1;
 }
 counters_reset();
 wpe_sessend_wrote(&stopped->end, WPE_FD_WRITE_CLOSED);
 wpe_sessend_mute(&stopped->end);
 wpe_sessend_stop(&stopped->end);
 if (fails_seen != 1 || fail_why_seen != E_D_REQ_GONE)
 {
  printf("FAIL: S-11: a stop left the table a lost message owed unfailed (%d times, %d)\n",
         fails_seen, (int)fail_why_seen);
  rc = 1;
 }
 wpe_sessend_release(&stopped->end);
 test_loop_passes(ROW_PASSES);
 if (fails_seen != 1 || fail_why_seen != E_D_REQ_GONE)
 {
  printf("FAIL: S-11: a stop after a lost message failed the table %d times with %d\n",
         fails_seen, (int)fail_why_seen);
  rc = 1;
 }
 session_free(stopped);
 counters_reset();
 wpe_sessend_wrote(&released->end, WPE_FD_WRITE_CLOSED);
 wpe_sessend_release(&released->end);
 test_loop_passes(ROW_PASSES);
 if (fails_seen != 1 || fail_why_seen != E_D_REQ_GONE)
 {
  printf("FAIL: S-11: a release after a lost message failed the table %d times with %d\n",
         fails_seen, (int)fail_why_seen);
  rc = 1;
 }
 session_free(released);
 counters_reset();
 wpe_sessend_enter(&closed->end);
 wpe_sessend_wrote(&closed->end, WPE_FD_WRITE_CLOSED);
 session_close_asked(closed);
 wpe_sessend_leave(&closed->end);
 if (!test_loop_until(a_close_finished, NULL, ROW_BOUND_MS))
 {
  printf("FAIL: S-11: the loop never finished the close\n");
  session_free(closed);
  return 1;
 }
 if (fails_seen != 1 || fail_why_seen != E_D_REQ_GONE || tells_seen != 0)
 {
  printf("FAIL: S-11: a close after a lost message failed the table %d times with %d "
         "and %d tells came\n", fails_seen, (int)fail_why_seen, tells_seen);
  rc = 1;
 }
 return rc;
}

/* S-8b.  A message handed over while the drain runs is refused whatever the
   write answered, and the session reads as over: no request is registered on
   a session that is ending.
   Breaks when: wpe_sessend_over answers no during the drain, or
   wpe_sessend_wrote answers 0 for a message sent inside it. */
/* @scenario SC-session-end-31 */
static int test_the_drain_takes_no_new_message(void)
{
 test_session *s = session_new(&session_ops);
 int rc = 0;

 counters_reset();
 if (!s)
 {
  printf("FAIL: S-8b: no session\n");
  return 1;
 }
 s->drain_sends = 1;
 s->drain_sent_result = 0;
 wpe_sessend_child_ended(&s->end);
 if (s->drain_sent_result != -1)
 {
  printf("FAIL: S-8b: a message sent inside the drain answered %d\n",
         s->drain_sent_result);
  rc = 1;
 }
 if (!s->drain_over)
 {
  printf("FAIL: S-8b: the session read as live inside the drain\n");
  rc = 1;
 }
 if (!test_loop_until(told_once, s, ROW_BOUND_MS))
 {
  printf("FAIL: S-8b: the host was never told\n");
  rc = 1;
 }
 session_free(s);
 return rc;
}

/* S-9b.  A reader that dispatches outside an owner call brackets the dispatch
   with wpe_sessend_enter and wpe_sessend_leave: a close asked inside it waits,
   and the loop gives the memory back after the leave.
   Breaks when: wpe_sessend_enter does not raise the depth, or
   wpe_sessend_leave does not owe the deferred close. */
/* @scenario SC-session-end-32 */
static int test_a_close_asked_between_enter_and_leave_waits_for_the_loop(void)
{
 test_session *s = session_new(&session_ops);
 int rc = 0;

 counters_reset();
 if (!s)
 {
  printf("FAIL: S-9b: no session\n");
  return 1;
 }
 wpe_sessend_enter(&s->end);
 if (!wpe_sessend_busy(&s->end))
 {
  printf("FAIL: S-9b: a call between enter and leave reads as no call\n");
  rc = 1;
 }
 session_close_asked(s);
 wpe_sessend_leave(&s->end);
 if (closes_seen != 0)
 {
  printf("FAIL: S-9b: the memory went back inside the leave\n");
  return 1;
 }
 if (!test_loop_until(a_close_finished, NULL, ROW_BOUND_MS))
 {
  printf("FAIL: S-9b: the loop never finished the close\n");
  session_free(s);
  return 1;
 }
 if (closes_seen != 1 || fails_seen != 1 || tells_seen != 0)
 {
  printf("FAIL: S-9b: the close ran %d times, the table failed %d, %d tells\n",
         closes_seen, fails_seen, tells_seen);
  rc = 1;
 }
 return rc;
}

/* S-9c.  A table owed by a lost message is failed from the loop, and a
   continuation that asks to close the session there waits too: fail_all runs
   with an owner call on the stack, the close is finished once from the loop.
   Breaks when: sessend_fail_now does not raise the depth around fail_all. */
/* @scenario SC-session-end-33 */
static int test_a_close_asked_in_the_owed_failure_waits_for_the_loop(void)
{
 test_session *s = session_new(&session_ops);
 int rc = 0;

 counters_reset();
 if (!s)
 {
  printf("FAIL: S-9c: no session\n");
  return 1;
 }
 s->fail_closes = 1;
 if (wpe_sessend_wrote(&s->end, WPE_FD_WRITE_CLOSED) != -1)
 {
  printf("FAIL: S-9c: a lost message was taken\n");
  rc = 1;
 }
 if (!test_loop_until(a_table_failed, NULL, ROW_BOUND_MS))
 {
  printf("FAIL: S-9c: the loop never failed the table\n");
  session_free(s);
  return 1;
 }
 if (busy_at_fail_seen != 1)
 {
  /* The continuation's close freed the session inside fail_all. */
  printf("FAIL: S-9c: the owed failure ran with no owner call on the stack\n");
  return 1;
 }
 if (!test_loop_until(a_close_finished, NULL, ROW_BOUND_MS))
 {
  printf("FAIL: S-9c: the loop never finished the close\n");
  session_free(s);
  return 1;
 }
 test_loop_passes(ROW_PASSES);
 if (closes_seen != 1 || fails_seen != 1 || tells_seen != 0)
 {
  printf("FAIL: S-9c: the close ran %d times, the table failed %d, %d tells\n",
         closes_seen, fails_seen, tells_seen);
  rc = 1;
 }
 return rc;
}

int main(void)
{
 int rc = 0;

 /* A row writes to a pipe whose reader it closed: the loop must see the
    failure, not the process die. */
 signal(SIGPIPE, SIG_IGN);
 test_watchdog_case("test_sessend: the owner's rows", ROWS_GUARD_S);
 rc |= test_init_refuses_a_session_it_cannot_tell();
 rc |= test_three_signals_end_a_session_once();
 rc |= test_the_host_is_told_from_the_loop_not_inside_the_signal();
 rc |= test_a_stop_tells_no_host_and_a_muted_end_is_not_told();
 rc |= test_an_end_the_loop_brought_drains_before_it_fails();
 rc |= test_a_released_session_is_never_told_and_owns_no_descriptor();
 rc |= test_wrote_ends_a_session_for_a_lost_message_only();
 rc |= test_a_nested_pass_in_the_drain_does_not_deliver_the_tell();
 rc |= test_a_nested_signal_during_the_drain_keeps_its_precedence();
 rc |= test_a_close_asked_inside_a_continuation_waits_for_the_loop();
 rc |= test_a_pass_inside_fail_all_does_not_tell_under_the_call();
 rc |= test_a_stop_or_release_fails_the_table_a_lost_message_owed();
 rc |= test_the_drain_takes_no_new_message();
 rc |= test_a_close_asked_between_enter_and_leave_waits_for_the_loop();
 rc |= test_a_close_asked_in_the_owed_failure_waits_for_the_loop();
 test_watchdog_disarm();
 if (rc == 0)
  printf("test_sessend: OK\n");
 return rc;
}
