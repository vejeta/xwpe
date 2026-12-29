/* we_bsp.c -- Build Server Protocol bootstrap for JVM/Scala debugging.
 * See we_bsp.h for the why and the handshake overview. */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <time.h>
#include <dirent.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "we_bsp.h"
#include "we_fmt.h"
#include "we_child.h"
#include "we_startplan.h"        /* the server starts through its start plan */
#include "we_read.h"             /* the folder's .bsp is read through the read owner */
#include "we_dap_proto.h"        /* e_dap_reader: shared Content-Length framing */
#include "we_fdloop.h"           /* wpe_fd_write: the server's input, queued */
#include "we_sessend.h"          /* how the build server's session ends, and what its end tells */
#include "we_testseam.h"         /* the test hook that holds the first write back */

#define BSP_LAUNCHER_WHAT "the build server"   /* in the owner's lines */
#define BSP_NO_ID      (-1)
#define BSP_METHOD_MAX  64       /* "buildTarget/scalaMainClasses" fits */
#define BSP_ERR_MAX    256
#define BSP_HOST_MAX    64
#define BSP_CLASS_MAX  256
#define BSP_READ_CHUNK 4096
#define BSP_READS_MAX    64      /* reads per call, so a flood cannot hold the loop */
#define BSP_SAID_MAX   240       /* the end of the launcher's own words kept */
#define BSP_ENDED_FMT  "The build server ended before it answered: %s"
#define BSP_ENDED_BARE "The build server ended before it answered."
#define BSP_RESTART_LINE \
 "The build server ended before it answered; starting it once more."
/* One build server serves every session of the user.  When two start at the
   same moment one of them brings it up, and the launcher of the other waits
   for it and gives up after half a minute, long before a loaded machine has
   it ready.  So a launcher that lived for the silence hint before it ended
   was waiting, not failing: it is started again, until the start as a whole
   has taken BSP_SHARED_ACTS times the act figure. */
#define BSP_SHARED_ACTS 2
#define BSP_WAIT_ON_LINE \
 "The build server is not up yet; another start may hold it. Asking again."
/* The debug launch is quick when the build server is free: another session
   using the same server can hold it for minutes, and a loaded machine makes
   honest work slow.  So two moments, counted from the server's last word and
   not from the request: after BSP_LAUNCH_HINT_MS of silence the waiting line
   says why it may be waiting and goes on; after BSP_LAUNCH_ACT_MS the launch
   is asked once more on a fresh launcher, and a second such silence ends the
   start with the sentence below.  The same two moments hold for every
   request, the first compile (which may pull a toolchain and report on it for
   minutes) included: a server that keeps talking is never cut, and a request
   that never gets a word is ended, not asked again.  XWPE_BSP_LAUNCH_S names
   the second figure in seconds for a row; the first keeps its share of it. */
#define BSP_LAUNCH_METHOD "debugSession/start"
#define BSP_LAUNCH_HINT_MS 20000
#define BSP_LAUNCH_ACT_MS  90000
#define BSP_LAUNCH_ENV "XWPE_BSP_LAUNCH_S"
#define BSP_BUSY_SENTENCE \
 "The build server does not answer; another session may be using it."
#define BSP_ASK_AGAIN_LINE BSP_BUSY_SENTENCE " Asking once more."

struct e_bsp_session {
 WpeChild     launcher;       /* the BSP server's launcher (scala-cli bsp)  */
 int          in_fd;          /* write requests to the server's stdin      */
 int          out_fd;         /* read responses from the server's stdout   */
 int          said_fd;        /* its stderr, read without waiting, or -1   */
 e_dap_reader rd;             /* incoming frame reassembly (reused from DAP)*/
 int          id;             /* JSON-RPC id counter                       */
 WpeSessEnd   end;            /* how the session ended (we_sessend.c)      */
 struct json_object *program_args; /* the main class's arguments, or NULL */
 int          input_lost;     /* a message could not be handed to it       */
 int          eof;            /* its output has ended                      */
 /* The one request out, for the start's chain. */
 const E_D_REQ_IO *rio;       /* the host's clock, timers and lines, or NULL */
 int          out_id;         /* its id, or BSP_NO_ID                      */
 char         out_method[BSP_METHOD_MAX];
 long         sent_ms;
 long         word_ms;        /* when the server last said anything        */
 int          waiting_shown;
 e_d_answered_fn out_fn;
 void        *out_ctx;
 /* What the next step sends, kept here so a long argument goes out whole. */
 char         staged_cmd[BSP_METHOD_MAX];
 struct json_object *staged_args;
 /* What the start learns. */
 char         rootdir[WPE_PATH_SIZE];
 struct json_object *target;  /* the main build target's id               */
 char         mainclass[BSP_CLASS_MAX];
 char         host[BSP_HOST_MAX];
 int          port;
 char         err[BSP_ERR_MAX];
 int          failed;         /* a step found what it needed missing       */
 int          starting;       /* the chain runs                            */
 int          closing;        /* e_bsp_close gives the start up            */
 e_bsp_started_fn done;
 void        *done_ctx;
 /* A launcher that ends before its first answer is started once more, and
    again while it ends after a wait (bsp_may_start_again). */
 long         first_ms;       /* when the first launcher was asked         */
 long         launcher_ms;    /* when the one now running was asked        */
 WpeStartPlan *plan;          /* what started it, kept for the second start */
 int          answered;       /* the server has answered a request         */
 int          retried;        /* the launcher was started a second time    */
 int          stalled;        /* the debug launch got no answer in time    */
 char         said[BSP_SAID_MAX]; /* the end of what its error stream said */
};

static void bsp_drain_said(e_bsp_session *b);   /* (below) */

/* ---- transport --------------------------------------------------------- */

/* The longest the test hook waits for the launcher to have ended. */
#define BSP_TEST_GONE_WAIT_MS 5000

/* The session whose launcher bsp_test_gone_is_known asks about: the loop's predicate has no argument. */
static e_bsp_session *bsp_test_waited;

/** bsp_test_gone_is_known - The predicate of bsp_test_wait_launcher_gone. */
static int bsp_test_gone_is_known(void)
{
 int st = 0;

 return wpe_child_ended(&bsp_test_waited->launcher, &st) != WPE_CHILD_RUNS;
}

/**
 * bsp_test_wait_launcher_gone - Test hook: the first message is written after the launcher has ended.
 * @b: the session.
 *
 * Does nothing unless a test armed the seam (we_testseam.h), and then only before the first
 * message: a launcher that is gone before the editor writes is a thing of timing, and this makes it
 * an event the row can depend on.
 */
static void bsp_test_wait_launcher_gone(e_bsp_session *b)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_BSP_WRITE_AFTER_LAUNCHER_ENDS) == 0 || b->id > 1)
  return;
 bsp_test_waited = b;
 wpe_child_reap_install();
 wpe_fd_wait_for(bsp_test_gone_is_known, BSP_TEST_GONE_WAIT_MS, "the build server launcher's end");
 bsp_test_waited = NULL;
}

/**
 * bsp_write_all - Hand one whole message to the build server.
 * @b: the session; @buf, @n: the framed message.
 *
 * Written now as far as the server reads; the rest waits on the loop's queue,
 * so the editor never sits inside a write to a server that stopped reading.
 * A message it can no longer be given ends the start with "BSP send failed"
 * instead of an answer that cannot come.
 * Return: 0 when the message is on its way, else -1.
 */
static int bsp_write_all(e_bsp_session *b, const char *buf, size_t n)
{
 int r;

 if (wpe_sessend_over(&b->end))
  return -1;
 bsp_test_wait_launcher_gone(b);
 (void)wpe_sessend_watch_input(&b->end, b->in_fd);
 r = wpe_fd_write(b->in_fd, buf, n, BSP_LAUNCHER_WHAT, NULL);
 return wpe_sessend_wrote(&b->end, r);
}

/* Send a JSON-RPC message: id < 0 means a notification (no id field).  Takes
   ownership of `params` (may be NULL). */
static int bsp_send(e_bsp_session *b, int id, const char *method,
                    struct json_object *params)
{
 struct json_object *msg = json_object_new_object();
 const char *body;
 char *frame;
 size_t blen, flen;
 int rc;

 json_object_object_add(msg, "jsonrpc", json_object_new_string("2.0"));
 if (id >= 0)
  json_object_object_add(msg, "id", json_object_new_int(id));
 json_object_object_add(msg, "method", json_object_new_string(method));
 if (params)
  json_object_object_add(msg, "params", params);

 body = json_object_to_json_string_ext(msg, JSON_C_TO_STRING_PLAIN);
 blen = strlen(body);
 frame = wpe_fmt_dup("Content-Length: %zu\r\n\r\n%s", blen, body);
 if (!frame)
 {  json_object_put(msg);  return -1;  }
 flen = strlen(frame);
 rc = bsp_write_all(b, frame, flen);
 free(frame);
 json_object_put(msg);
 return rc;
}

static void bsp_notify(e_bsp_session *b, const char *method,
                       struct json_object *params)
{
 bsp_send(b, -1, method, params);
}

/* ---- the one request out ------------------------------------------------ *
 *
 * The start asks one thing at a time (each answer decides the next
 * request), so one slot holds the request out.  Its answer is read on the
 * loop; the host's timers show the waiting line and give it up at its
 * deadline; an answer to a request given up on is dropped by its id.
 */

/** bsp_now - The host's clock, or 0 when the host gave none. */
static long bsp_now(const e_bsp_session *b)
{
 if (!b->rio || !b->rio->now_ms)
  return 0;
 return b->rio->now_ms(b->rio->io);
}

/** bsp_arm - Ask the host for timer @which in @ms, or for none. */
static void bsp_arm(const e_bsp_session *b, int which, long ms)
{
 if (!b->rio || !b->rio->arm_timer)
  return;
 b->rio->arm_timer(which, ms, b->rio->io);
}

/** bsp_disarm_all - Take back every timer the request asked for. */
static void bsp_disarm_all(e_bsp_session *b)
{
 int which;

 for (which = 0; which < E_D_TIMERS; which++)
  bsp_arm(b, which, E_D_TIMER_OFF);
}

/** bsp_stage_clear - Forget what a step built and did not send. */
static void bsp_stage_clear(e_bsp_session *b)
{
 if (b->staged_args)
  json_object_put(b->staged_args);
 b->staged_args = NULL;
 b->staged_cmd[0] = '\0';
}

/**
 * bsp_stage - Keep @args for the request @method a step is about to make,
 * and write its name as the step's command.
 * @b: the session; @method: the BSP method; @args: its arguments (taken
 * over, may be NULL); @cmd, @n: the step's command buffer.
 * Return: 1 (the step sends).
 */
static int bsp_stage(e_bsp_session *b, const char *method,
                     struct json_object *args, char *cmd, size_t n)
{
 bsp_stage_clear(b);
 snprintf(b->staged_cmd, sizeof b->staged_cmd, "%s", method);
 b->staged_args = args;
 snprintf(cmd, n, "%s", method);
 return 1;
}

/**
 * bsp_out_take - Free the slot of the request out and hand back who is
 * told; an answer that still comes for it is dropped.
 */
static void bsp_out_take(e_bsp_session *b, e_d_answered_fn *fn, void **ctx)
{
 *fn = b->out_fn;
 *ctx = b->out_ctx;
 b->out_id = BSP_NO_ID;
 b->out_fn = NULL;
 b->out_ctx = NULL;
 b->waiting_shown = 0;
 bsp_disarm_all(b);
}

/**
 * bsp_out_end - End the request out without an answer: @why tells how, and
 * the reason the start says is kept.
 */
static void bsp_out_end(e_bsp_session *b, E_D_REQ_END why)
{
 e_d_answered_fn fn;
 void *ctx;
 E_D_ANSWER empty;

 if (b->out_id == BSP_NO_ID)
  return;
 if (!b->err[0])
  snprintf(b->err, sizeof b->err, "BSP timeout/EOF on %s", b->out_method);
 bsp_out_take(b, &fn, &ctx);
 memset(&empty, 0, sizeof empty);
 if (fn)
  fn(why, &empty, ctx);
}

/**
 * bsp_out_fill - Register the request that went out: the one write of the
 * session's request slot.
 * @b: the session; @id, @method: the request; @answered, @ctx: who is told.
 *
 * The slot is written only after the build server was handed the request,
 * so a send that fails leaves no request out and nobody can be told about
 * a request that never went.
 */
static void bsp_out_fill(e_bsp_session *b, int id, const char *method,
                         e_d_answered_fn answered, void *ctx)
{
 b->out_id = id;
 snprintf(b->out_method, sizeof b->out_method, "%s", method);
 b->out_fn = answered;
 b->out_ctx = ctx;
 b->sent_ms = bsp_now(b);
 b->word_ms = b->sent_ms;
 b->waiting_shown = 0;
}

/**
 * bsp_is_launch - Is @method the debug launch?
 */
static int bsp_is_launch(const char *method)
{
 return !strcmp(method, BSP_LAUNCH_METHOD);
}

/**
 * e_bsp_silence_act_ms - How long a build server may say nothing before the
 * editor acts (asks again, or ends the start).
 *
 * BSP_LAUNCH_ENV names the seconds for a row that cannot wait ninety.
 */
long e_bsp_silence_act_ms(void)
{
 const char *env = getenv(BSP_LAUNCH_ENV);
 long secs = env ? atol(env) : 0;

 return secs > 0 ? secs * E_D_REQ_SECOND_MS : BSP_LAUNCH_ACT_MS;
}

/**
 * e_bsp_silence_hint_ms - How long it may say nothing before the waiting
 * line says why it may be waiting: the share of the act figure the two
 * constants give, so a row's shorter act figure shortens this one too.
 */
long e_bsp_silence_hint_ms(void)
{
 return e_bsp_silence_act_ms() * BSP_LAUNCH_HINT_MS / BSP_LAUNCH_ACT_MS;
}

/**
 * bsp_deadline_ms - How long the server may say nothing while a request is
 * out before the editor acts; counted from its last word.
 */
static long bsp_deadline_ms(void)
{
 return e_bsp_silence_act_ms();
}

/**
 * bsp_heard - The build server or its launcher said something: the silence
 * of the request that is out begins again.
 * @b: the session.
 *
 * What the user gets: a server that logs or reports a task's progress, and a
 * launcher that reports a download on its error stream (the first start of a
 * Scala version does, before any answer), are busy and never cut.
 */
static void bsp_heard(e_bsp_session *b)
{
 if (b->out_id == BSP_NO_ID)
  return;
 b->word_ms = bsp_now(b);
 bsp_arm(b, E_D_TIMER_DEADLINE, bsp_deadline_ms());
}

/**
 * bsp_req_request - The chain's requester: send the staged request @cmd.
 * @engine: the session; @cmd: the method; @answered, @ctx: who is told.
 * Return: E_D_SEND_OK, or why it was not sent (then nobody is told).
 */
static int bsp_req_request(void *engine, const char *cmd,
                           e_d_answered_fn answered, void *ctx)
{
 e_bsp_session *b = engine;
 struct json_object *args = NULL;
 int id;

 if (b->staged_cmd[0] && !strcmp(b->staged_cmd, cmd))
 {
  args = b->staged_args;
  b->staged_args = NULL;
 }
 bsp_stage_clear(b);
 if (b->eof || b->input_lost || wpe_sessend_over(&b->end) || b->out_id != BSP_NO_ID)
 {
  if (args)
   json_object_put(args);
  return E_D_SEND_GONE;
 }
 id = ++b->id;
 if (bsp_send(b, id, cmd, args) != 0)
 {
  snprintf(b->err, sizeof b->err, "BSP send failed: %s", cmd);
  return E_D_SEND_GONE;
 }
 bsp_out_fill(b, id, cmd, answered, ctx);
 bsp_arm(b, E_D_TIMER_QUIET, E_D_REQ_QUIET_MS);
 bsp_arm(b, E_D_TIMER_DEADLINE, bsp_deadline_ms());
 return E_D_SEND_OK;
}

/**
 * bsp_error_of - Keep the reason a refused request gives.
 * @b: the session; @m: the response holding "error".
 */
static void bsp_error_of(e_bsp_session *b, struct json_object *m)
{
 struct json_object *jerr = NULL, *jmsg = NULL;

 if (!json_object_object_get_ex(m, "error", &jerr))
  return;
 json_object_object_get_ex(jerr, "message", &jmsg);
 snprintf(b->err, sizeof b->err, "BSP error on %s: %s", b->out_method,
          jmsg ? json_object_get_string(jmsg) : "?");
}

/**
 * bsp_answered - The response @m to the request out has come: hand its
 * text (the whole response) to who asked, with the error flag set for a
 * refusal.
 */
static void bsp_answered(e_bsp_session *b, struct json_object *m)
{
 const char *text = json_object_to_json_string_ext(m, JSON_C_TO_STRING_PLAIN);
 e_d_answered_fn fn;
 void *ctx;
 E_D_ANSWER ans;

 memset(&ans, 0, sizeof ans);
 ans.text = text ? strdup(text) : NULL;
 ans.len = ans.text ? strlen(ans.text) : 0;
 ans.error = json_object_object_get_ex(m, "error", NULL);
 b->answered = 1;
 if (ans.error)
  bsp_error_of(b, m);
 bsp_out_take(b, &fn, &ctx);
 if (fn)
  fn(E_D_REQ_DONE, &ans, ctx);
 free(ans.text);
}

/**
 * bsp_dispatch - One message from the build server: the answer to the
 * request out, or something nobody waits for (build/logMessage,
 * build/taskProgress, a late answer), dropped.
 */
static void bsp_dispatch(e_bsp_session *b, struct json_object *m)
{
 struct json_object *jid = NULL;

 if (json_object_object_get_ex(m, "method", NULL))
 {
  bsp_heard(b);
  return;
 }
 if (!json_object_object_get_ex(m, "id", &jid))
  return;
 if (b->out_id != BSP_NO_ID && json_object_get_int(jid) == b->out_id)
  bsp_answered(b, m);
}

/**
 * bsp_take_output - Read what the build server has written, without blocking,
 * and hand every complete message to its owner.
 * @b: the session.  Sets b->eof when the output reached its end.
 */
static void bsp_take_output(e_bsp_session *b)
{
 int reads = 0;

 while (!b->eof && reads++ < BSP_READS_MAX)
 {
  char buf[BSP_READ_CHUNK];
  ssize_t n;

  if (wpe_fd_readable_now(b->out_fd) != WPE_FD_READABLE)
   break;
  n = read(b->out_fd, buf, sizeof buf);
  if (n == 0)
   b->eof = 1;
  if (n <= 0)
   break;
  e_dap_reader_push(&b->rd, buf, (size_t)n);
 }
 for (;;)
 {
  int err = 0;
  struct json_object *m = e_dap_reader_pop(&b->rd, &err);

  if (!m)
   break;
  bsp_dispatch(b, m);
  json_object_put(m);
 }
}

/** bsp_end_drain - Hand over what the build server already wrote. */
static void bsp_end_drain(void *session)
{
 e_bsp_session *b = session;

 if (b->out_fd < 0)
  return;
 bsp_drain_said(b);
 bsp_take_output(b);
 if (b->eof)
  wpe_sessend_output_ended(&b->end);
}

/**
 * bsp_end_fail_all - The session ended: mark it, and end the request out.
 * @session: the session; @why: what the request out is told.
 *
 * The reason the start gives says which end it was; a request that was told
 * before keeps its own.  A stop (the host's close) marks nothing.
 */
static void bsp_end_fail_all(void *session, E_D_REQ_END why)
{
 e_bsp_session *b = session;
 WpeSessEndCause cause = wpe_sessend_cause(&b->end);

 if (cause == WPE_SESSEND_INPUT_LOST)
  b->input_lost = 1;
 if (cause == WPE_SESSEND_OUTPUT_ENDED || cause == WPE_SESSEND_EXITED)
  b->eof = 1;
 bsp_out_end(b, why);
}

/** bsp_end_closed - The loop finishes a close that was asked inside a call. */
static void bsp_end_closed(void *session);

static const WpeSessEndOps bsp_end_ops = {
 "the build server", E_D_REQ_CANCELLED, bsp_end_drain, bsp_end_fail_all, NULL, bsp_end_closed
};

int e_bsp_read_now(e_bsp_session *b)
{
 if (!b || b->out_fd < 0)
  return 0;
 bsp_drain_said(b);
 if (wpe_sessend_over(&b->end))
  return !b->eof;
 bsp_take_output(b);
 if (b->eof)
  wpe_sessend_output_ended(&b->end);
 return !b->eof;
}

/**
 * bsp_say_waiting - The waiting line for the request out.
 */
static void bsp_say_waiting(e_bsp_session *b)
{
 long secs = (bsp_now(b) - b->sent_ms) / E_D_REQ_SECOND_MS;
 long quiet = bsp_now(b) - b->word_ms;

 b->waiting_shown = 1;
 if (quiet >= e_bsp_silence_hint_ms() && b->rio->waiting_busy)
  b->rio->waiting_busy(b->out_method, secs, b->rio->io);
 else if (b->rio->waiting)
  b->rio->waiting(b->out_method, secs, b->rio->io);
 bsp_arm(b, E_D_TIMER_SECOND, E_D_REQ_SECOND_MS);
}

/**
 * bsp_say_given_up - The deadline's sentence on the status row.
 */
static void bsp_say_given_up(e_bsp_session *b)
{
 char msg[E_D_REQ_MSG_MAX];

 WPE_FMT_SHOWN(b->err, "%s", BSP_BUSY_SENTENCE);
 if (!b->rio->notice)
  return;
 snprintf(msg, sizeof msg, "%s", b->err);
 b->rio->notice(msg, b->rio->io);
}

void e_bsp_request_timer(e_bsp_session *b, int which)
{
 if (!b || !b->rio || b->out_id == BSP_NO_ID)
  return;                       /* a timer of a request that has ended */
 if (which == E_D_TIMER_QUIET)
  bsp_say_waiting(b);
 else if (which == E_D_TIMER_SECOND && b->waiting_shown)
  bsp_say_waiting(b);
 else if (which == E_D_TIMER_DEADLINE)
 {
  if (bsp_is_launch(b->out_method) && !b->retried)
   b->stalled = 1;              /* asked once more, before anything is said */
  else
   bsp_say_given_up(b);
  bsp_out_end(b, E_D_REQ_TIMED_OUT);
 }
}

/* ---- BSP connection descriptor (.bsp/<name>.json) ---------------------- */

/* Asked before a connection file's command starts (e_bsp_set_planner). */
static e_bsp_plan_fn bsp_planner;

/**
 * e_bsp_set_planner - Who plans, shows and asks about a build server's start.
 * @fn: the editor's planner, or NULL (the C tests).
 */
void e_bsp_set_planner(e_bsp_plan_fn fn)
{
 bsp_planner = fn;
}

/**
 * bsp_plan_of - The answered start plan of the server a .bsp file names.
 * @rootdir: the project; @file: the connection file; @argv: its command.
 *
 * The editor's planner shows a folder's command and asks; with no planner
 * (a C test) the command is the test's own and runs as named, in the
 * project.
 * Return: the plan (freed by the caller), or NULL when nothing may start.
 */
static WpeStartPlan *bsp_plan_of(const char *rootdir, const char *file, char **argv)
{
 WpeStartPlan *plan;

 if (bsp_planner)
  return bsp_planner(rootdir, file, argv);
 plan = wpe_startplan_fixed(WPE_START_BUILD_SERVER, file, argv);
 if (plan)
  wpe_startplan_set_cwd(plan, rootdir);
 return plan;
}

/* Read the first ".json" file in workdir/.bsp and return its "argv" array as a
   NULL-terminated, malloc'd char* vector (each string malloc'd).  NULL if none.
   @file/@filesz receive the connection file's name. */
/* The connection file scala-cli writes, read by name before any other. */
#define BSP_SCALA_CLI_FILE "scala-cli.json"
#define BSP_JSON_SUFFIX    ".json"
/* The noun the read owner's sentences use for what is read here. */
#define BSP_READ_WHAT      "connection file"

/**
 * bsp_connection_file - Which connection file of a project's .bsp is read.
 * @dir: the project's .bsp folder; @file/@filesz: receive the file's name.
 *
 * scala-cli's own file by name when it is there; else the first ".json" by
 * name, so the choice never depends on the order the folder lists them in.
 * What the user gains: a folder that came from a clone cannot stop the
 * editor by putting a pipe, a device or a folder where a connection file
 * belongs; only a regular file is a candidate, and none is opened here.
 * Return: 1 when one was found.
 */
static int bsp_connection_file(const char *dir, char *file, size_t filesz)
{
 char path[WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_CONFIG(BSP_READ_WHAT);
 WpeReadAsk folder = WPE_READ_ASK_FOLDER(BSP_READ_WHAT);
 WpeReadOutcome o;
 DIR *d;
 struct dirent *de;
 size_t l;

 file[0] = '\0';
 snprintf(path, sizeof(path), "%s/%s", dir, BSP_SCALA_CLI_FILE);
 if (wpe_read_name_ok(path, &ask, &o) == 0)
 {
  snprintf(file, filesz, "%s", BSP_SCALA_CLI_FILE);
  return 1;
 }
 d = wpe_read_folder(dir, &folder, &o);
 if (!d)
  return 0;
 while ((de = readdir(d)))
 {
  l = strlen(de->d_name);
  if (l <= strlen(BSP_JSON_SUFFIX) || strcmp(de->d_name + l - strlen(BSP_JSON_SUFFIX), BSP_JSON_SUFFIX))
   continue;
  if (wpe_read_entry_kind(d, de->d_name) != S_IFREG)
   continue;
  if (!file[0] || strcmp(de->d_name, file) < 0)
   snprintf(file, filesz, "%s", de->d_name);
 }
 closedir(d);
 return file[0] != '\0';
}

/**
 * bsp_parse_connection_file - Read one connection file through the read owner and parse it.
 * @jsonpath: the file; it is read whole to 1 MiB at most and refused over it.
 * Return: the parsed object (json_object_put it), or NULL when the file is
 * refused or is not JSON.
 */
static struct json_object *bsp_parse_connection_file(const char *jsonpath)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_CONFIG(BSP_READ_WHAT);
 WpeReadOutcome o;
 struct json_object *root;
 size_t len;
 char *text = wpe_read_text(jsonpath, &ask, &len, &o);

 if (!text)
  return NULL;
 root = json_tokener_parse(text);
 free(text);
 return root;
}

static char **bsp_read_connection_argv(const char *workdir, char *file, size_t filesz)
{
 char path[WPE_PATH_SIZE];
 char jsonpath[WPE_PATH_SIZE];
 struct json_object *root, *argv;
 char **av = NULL;
 int n, i;

 snprintf(path, sizeof(path), "%s/.bsp", workdir);
 if (!bsp_connection_file(path, file, filesz))
  return NULL;
 snprintf(jsonpath, sizeof(jsonpath), "%s/%s", path, file);
 root = bsp_parse_connection_file(jsonpath);
 if (!root)
  return NULL;
 if (!json_object_object_get_ex(root, "argv", &argv) ||
     !json_object_is_type(argv, json_type_array))
 {  json_object_put(root);  return NULL;  }
 n = json_object_array_length(argv);
 av = calloc(n + 1, sizeof(char *));
 if (av)
  for (i = 0; i < n; i++)
  {
   const char *word = json_object_get_string(json_object_array_get_idx(argv, i));
   if (!word)
    word = "";                            /* a null entry is an empty word */
   av[i] = strdup(word);
  }
 json_object_put(root);
 return av;
}

static void bsp_free_argv(char **av)
{
 int i;
 if (!av)
  return;
 for (i = 0; av[i]; i++)
  free(av[i]);
 free(av);
}

/**
 * e_bsp_connection_argv - The command a project's .bsp connection file names.
 * @workdir: the project; @file/@filesz: receive the connection file's name.
 *
 * The same file and words the start would use, so the editor can note
 * exactly what its own `scala-cli setup-ide` just wrote.
 * Return: the malloc'd argv (free with e_bsp_free_argv), or NULL.
 */
char **e_bsp_connection_argv(const char *workdir, char *file, size_t filesz)
{
 char rootdir[WPE_PATH_SIZE];

 if (!realpath(workdir, rootdir))
  snprintf(rootdir, sizeof(rootdir), "%s", workdir);
 return bsp_read_connection_argv(rootdir, file, filesz);
}

/** e_bsp_free_argv - Free what e_bsp_connection_argv gave. */
void e_bsp_free_argv(char **argv)
{
 bsp_free_argv(argv);
}

/**
 * bsp_launcher_ended - The owner of the children says the launcher is gone.
 * @c: the launcher's record; @data: the session.
 *
 * A process the launcher left behind may hold its output open, so no end of
 * file will say so: the end owner reads what was written last, then ends the
 * request out, so the start does not wait for its deadline.  An earlier
 * launcher's end (the start was made again) is not this session's.
 */
static void bsp_launcher_ended(WpeChild *c, int status, int how, void *data)
{
 e_bsp_session *b = data;

 (void)status;
 (void)how;
 if (c != &b->launcher)
  return;
 wpe_sessend_child_ended(&b->end);
}

/**
 * bsp_spawn - Start the BSP server's launcher (argv from the connection
 * file) on two pipes, in the project's directory.
 * @b: the session; @plan: the answered plan of its command line, its
 * working folder the project.
 *
 * Its stderr goes nowhere: scala-cli and Bloop are chatty there ("Starting
 * compilation server", compile progress), which would bleed onto the
 * terminal screen.  Signals reach the launcher alone, never its group: the
 * shared build server (Bloop) may be its child, and other editors and the
 * language server go on using it.
 * Return: 0, or -1 when it could not be started.
 */
static int bsp_spawn(e_bsp_session *b, WpeStartPlan *plan)
{
 WpeStartIo io;

 memset(&io, 0, sizeof io);
 io.io = WPE_CHILD_IO_PIPES;
 io.group = WPE_CHILD_OWN_SESSION;
 /* Its error stream is emptied by the loop (e_bsp_drain_said) whenever it is
    written; the launcher's own end stays blocking, so a launcher that
    reports a great deal waits for the loop and never fails on a full pipe. */
 io.signal_leader_only = 1;
 io.tty_fd = WPE_CHILD_NO_FD;
 io.side_pty_slave = WPE_CHILD_NO_FD;
 io.what = BSP_LAUNCHER_WHAT;
 if (wpe_startplan_start_words(plan, &io, &b->launcher, bsp_launcher_ended, b) != 0)
  return -1;
 b->in_fd = b->launcher.in_fd;
 b->out_fd = b->launcher.out_fd;
 b->said_fd = b->launcher.err_fd;
 b->said[0] = '\0';
 return 0;
}

/**
 * bsp_drain_said - Keep the end of what the launcher says on its error
 * stream, without waiting.
 * @b: the session.
 *
 * The launcher's own words are what the user needs when it ends before it
 * answers (a lock held by another editor, a missing cache folder).  Only
 * the last BSP_SAID_MAX bytes are kept, so a long progress report costs
 * nothing, and reading it keeps the launcher from filling the pipe.
 */
static void bsp_drain_said(e_bsp_session *b)
{
 char buf[BSP_READ_CHUNK];
 ssize_t n;
 size_t len, drop;

 if (b->said_fd < 0)
  return;
 while ((n = read(b->said_fd, buf, sizeof buf)) > 0)
 {
  bsp_heard(b);
  if ((size_t)n >= BSP_SAID_MAX)
  {
   memcpy(b->said, buf + n - (BSP_SAID_MAX - 1), BSP_SAID_MAX - 1);
   b->said[BSP_SAID_MAX - 1] = '\0';
   continue;
  }
  len = strlen(b->said);
  if (len + (size_t)n >= BSP_SAID_MAX)
  {
   drop = len + (size_t)n - (BSP_SAID_MAX - 1);
   memmove(b->said, b->said + drop, len - drop);
   len -= drop;
  }
  memcpy(b->said + len, buf, (size_t)n);
  b->said[len + (size_t)n] = '\0';
 }
 if (n == 0)
 {
  close(b->said_fd);            /* the launcher closed it: nothing more comes */
  b->said_fd = -1;
 }
}

/**
 * e_bsp_said_fd - The launcher's error stream, which the loop watches so
 * that it is emptied whenever the launcher writes (a launcher that reports
 * more than the pipe holds would otherwise stop on its own write).
 * Return: the descriptor, or -1.
 */
int e_bsp_said_fd(const e_bsp_session *b)
{
 return b ? b->said_fd : -1;
}

/** e_bsp_drain_said - Read what the launcher said, without waiting. */
void e_bsp_drain_said(e_bsp_session *b)
{
 if (b)
  bsp_drain_said(b);
}

/**
 * bsp_said_line - The last whole line the launcher said, trimmed.
 * @b: the session; @out, @n: receive it, empty when it said nothing.
 */
static void bsp_said_line(const e_bsp_session *b, char *out, size_t n)
{
 size_t end = strlen(b->said), start;

 while (end > 0 && (b->said[end - 1] == '\n' || b->said[end - 1] == '\r' ||
                    b->said[end - 1] == ' '))
  end--;
 start = end;
 while (start > 0 && b->said[start - 1] != '\n')
  start--;
 if (end - start >= n)
  start = end - (n - 1);
 memcpy(out, b->said + start, end - start);
 out[end - start] = '\0';
}

/* ---- handshake helpers ------------------------------------------------- */

/* From a workspace/buildTargets result, copy the id of the first NON-test
   target (a fresh reference the caller owns).  Bloop exposes a "<name>" and a
   "<name>-test" target; debugSession/start stalls if given the test target. */
static struct json_object *bsp_pick_main_target(struct json_object *result)
{
 struct json_object *targets = NULL, *t, *id, *uri;
 int n, i;

 if (!result || !json_object_object_get_ex(result, "targets", &targets))
  return NULL;
 n = json_object_array_length(targets);
 for (i = 0; i < n; i++)
 {
  t = json_object_array_get_idx(targets, i);
  if (!json_object_object_get_ex(t, "id", &id))
   continue;
  if (json_object_object_get_ex(id, "uri", &uri))
  {
   const char *u = json_object_get_string(uri);
   size_t l = u ? strlen(u) : 0;
   if (l >= 5 && !strcmp(u + l - 5, "-test"))
    continue;
  }
  return json_object_get(id);        /* own a reference to the id object */
 }
 return NULL;
}

/* Wrap a target id in a fresh {"targets":[id]} arguments object. */
static struct json_object *bsp_targets_arg(struct json_object *id)
{
 struct json_object *args = json_object_new_object();
 struct json_object *arr = json_object_new_array();
 json_object_array_add(arr, json_object_get(id));
 json_object_object_add(args, "targets", arr);
 return args;
}

/* From a buildTarget/scalaMainClasses result, copy the first main class name. */
static int bsp_first_main_class(struct json_object *result, char *out, size_t osz)
{
 struct json_object *items = NULL, *it, *classes, *c, *name;

 if (!result || !json_object_object_get_ex(result, "items", &items))
  return -1;
 if (json_object_array_length(items) == 0)
  return -1;
 it = json_object_array_get_idx(items, 0);
 if (!json_object_object_get_ex(it, "classes", &classes) ||
     json_object_array_length(classes) == 0)
  return -1;
 c = json_object_array_get_idx(classes, 0);
 if (!json_object_object_get_ex(c, "class", &name))
  return -1;
 snprintf(out, osz, "%s", json_object_get_string(name));
 return 0;
}

/* Parse "tcp://HOST:PORT" into host/port; map the wildcard 0.0.0.0 to loopback. */
static int bsp_parse_uri(const char *uri, char *host, size_t hsz, int *port)
{
 const char *p, *colon;
 size_t hlen;

 if (!uri || !(p = strstr(uri, "://")))
  return -1;
 p += 3;
 colon = strrchr(p, ':');
 if (!colon)
  return -1;
 hlen = (size_t)(colon - p);
 if (hlen == 0 || hlen >= hsz)
  return -1;
 memcpy(host, p, hlen);
 host[hlen] = '\0';
 if (!strcmp(host, "0.0.0.0"))
  snprintf(host, hsz, "127.0.0.1");
 *port = atoi(colon + 1);
 return (*port > 0) ? 0 : -1;
}

/**
 * e_bsp_needs_setup - Does the project still lack its BSP connection file?
 * @workdir: the project's directory.
 *
 * The first Scala debug session in a project needs `scala-cli setup-ide` to
 * write it; the editor runs that command as a child of its own, keeping its
 * keys, and starts the build server once it has ended.
 * Return: 1 when the file is missing.
 */
int e_bsp_needs_setup(const char *workdir)
{
 char rootdir[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 char **argv;

 if (!realpath(workdir, rootdir))
  snprintf(rootdir, sizeof(rootdir), "%s", workdir);
 argv = bsp_read_connection_argv(rootdir, file, sizeof file);
 if (!argv)
  return 1;
 bsp_free_argv(argv);
 return 0;
}

/* ---- the start's chain: one step per request ---------------------------- */

/**
 * bsp_answer_result - The "result" of a step's answer, as a new reference
 * the caller puts, or NULL for none.
 * @ans: the answer (the whole response's text).
 */
static struct json_object *bsp_answer_result(const E_D_ANSWER *ans)
{
 struct json_object *m, *res = NULL;

 if (!ans || !ans->text)
  return NULL;
 m = json_tokener_parse(ans->text);
 if (!m)
  return NULL;
 if (json_object_object_get_ex(m, "result", &res))
  json_object_get(res);
 json_object_put(m);
 return res;
}

/**
 * bsp_step_fails - A step found what it needed missing: the start ends
 * with @reason (unless the server's own refusal already said why).
 * Return: E_D_STEP_STOP.
 */
static int bsp_step_fails(e_bsp_session *b, const char *reason)
{
 b->failed = 1;
 if (!b->err[0])
  snprintf(b->err, sizeof b->err, "%s", reason);
 return E_D_STEP_STOP;
}

/** bsp_init_cmd - build/initialize, advertising scala and java. */
static int bsp_init_cmd(char *cmd, size_t n, void *ctx)
{
 e_bsp_session *b = ctx;
 struct json_object *args, *caps, *langs;
 char rooturi[WPE_PATH_SIZE + 8];

 args = json_object_new_object();
 json_object_object_add(args, "displayName", json_object_new_string("xwpe"));
 json_object_object_add(args, "version", json_object_new_string("1.0"));
 json_object_object_add(args, "bspVersion", json_object_new_string("2.1.1"));
 snprintf(rooturi, sizeof(rooturi), "file://%s", b->rootdir);
 json_object_object_add(args, "rootUri", json_object_new_string(rooturi));
 caps = json_object_new_object();
 langs = json_object_new_array();
 json_object_array_add(langs, json_object_new_string("scala"));
 json_object_array_add(langs, json_object_new_string("java"));
 json_object_object_add(caps, "languageIds", langs);
 json_object_object_add(args, "capabilities", caps);
 return bsp_stage(b, "build/initialize", args, cmd, n);
}

/** bsp_init_answered - Initialized: the build/initialized notification. */
static int bsp_init_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 e_bsp_session *b = ctx;

 (void)how;
 if (ans->error)
  return bsp_step_fails(b, "BSP error on build/initialize");
 bsp_notify(b, "build/initialized", NULL);
 return E_D_STEP_NEXT;
}

/** bsp_targets_cmd - workspace/buildTargets. */
static int bsp_targets_cmd(char *cmd, size_t n, void *ctx)
{
 return bsp_stage(ctx, "workspace/buildTargets", NULL, cmd, n);
}

/** bsp_targets_answered - Keep the first target that is not a test's. */
static int bsp_targets_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 e_bsp_session *b = ctx;
 struct json_object *res = bsp_answer_result(ans);

 (void)how;
 b->target = bsp_pick_main_target(res);
 if (res)
  json_object_put(res);
 if (!b->target)
  return bsp_step_fails(b, "no buildable target found");
 return E_D_STEP_NEXT;
}

/** bsp_compile_cmd - buildTarget/compile of the main target. */
static int bsp_compile_cmd(char *cmd, size_t n, void *ctx)
{
 e_bsp_session *b = ctx;

 return bsp_stage(b, "buildTarget/compile", bsp_targets_arg(b->target), cmd, n);
}

/**
 * bsp_compile_answered - The compile ended: the main classes are asked
 * whatever it said (a failed compile shows as no main class, with the
 * compiler's refusal as the reason).
 */
static int bsp_compile_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 (void)how;
 (void)ans;
 (void)ctx;
 return E_D_STEP_NEXT;
}

/** bsp_mains_cmd - buildTarget/scalaMainClasses of the main target. */
static int bsp_mains_cmd(char *cmd, size_t n, void *ctx)
{
 e_bsp_session *b = ctx;

 return bsp_stage(b, "buildTarget/scalaMainClasses", bsp_targets_arg(b->target),
                  cmd, n);
}

/** bsp_mains_answered - Keep the first main class. */
static int bsp_mains_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 e_bsp_session *b = ctx;
 struct json_object *res = bsp_answer_result(ans);
 int found;

 (void)how;
 found = (bsp_first_main_class(res, b->mainclass, sizeof b->mainclass) == 0);
 if (res)
  json_object_put(res);
 if (!found)
  return bsp_step_fails(b, "no main class found");
 return E_D_STEP_NEXT;
}

void e_bsp_set_arguments(e_bsp_session *b, char *const words[])
{
 int i;

 if (!b || !words || !words[0] || b->program_args)
  return;
 b->program_args = json_object_new_array();
 for (i = 0; words[i]; i++)
  json_object_array_add(b->program_args, json_object_new_string(words[i]));
}

/** bsp_debug_cmd - debugSession/start for the main class. */
static int bsp_debug_cmd(char *cmd, size_t n, void *ctx)
{
 e_bsp_session *b = ctx;
 struct json_object *args = bsp_targets_arg(b->target), *data;

 json_object_object_add(args, "dataKind", json_object_new_string("scala-main-class"));
 data = json_object_new_object();
 json_object_object_add(data, "class", json_object_new_string(b->mainclass));
 json_object_object_add(data, "arguments",
                        b->program_args ? json_object_get(b->program_args)
                                        : json_object_new_array());
 json_object_object_add(data, "jvmOptions", json_object_new_array());
 json_object_object_add(data, "environmentVariables", json_object_new_array());
 json_object_object_add(args, "data", data);
 return bsp_stage(b, "debugSession/start", args, cmd, n);
}

/** bsp_debug_answered - Keep the DAP endpoint the debug session listens on. */
static int bsp_debug_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 e_bsp_session *b = ctx;
 struct json_object *res = bsp_answer_result(ans), *uri = NULL;
 int ok;

 (void)how;
 ok = res && json_object_object_get_ex(res, "uri", &uri) &&
      bsp_parse_uri(json_object_get_string(uri), b->host, sizeof b->host,
                    &b->port) == 0;
 if (res)
  json_object_put(res);
 if (!ok)
  return bsp_step_fails(b, "no DAP endpoint from debugSession/start");
 return E_D_STEP_STOP;
}

/* The start: each answer decides the next request. */
static const E_D_STEP bsp_start_steps[] = {
 { bsp_init_cmd,    bsp_init_answered },
 { bsp_targets_cmd, bsp_targets_answered },
 { bsp_compile_cmd, bsp_compile_answered },
 { bsp_mains_cmd,   bsp_mains_answered },
 { bsp_debug_cmd,   bsp_debug_answered },
 { NULL, NULL }
};

static int bsp_restart(e_bsp_session *b);   /* (below) */

/**
 * bsp_ended_early - Did the launcher end before it ever answered?
 * @b: the session.
 * Return: 1 when its output closed and no request was answered.
 */
static int bsp_ended_early(const e_bsp_session *b)
{
 WpeSessEndCause cause = wpe_sessend_cause(&b->end);
 int ended = cause == WPE_SESSEND_INPUT_LOST || cause == WPE_SESSEND_OUTPUT_ENDED ||
             cause == WPE_SESSEND_EXITED;

 /* The owner's cause is asked, not the flags: an end at a failed write sets them later, from the loop. */
 return (b->eof || b->input_lost || ended) && !b->answered && !b->closing;
}

/**
 * bsp_launcher_waited - Did the launcher that ended live long enough to have
 * waited for a build server somebody else is starting?
 * @b: the session.
 * Return: 1 when it did, 0 for one that ended soon, which failed by itself.
 */
static int bsp_launcher_waited(const e_bsp_session *b)
{
 return bsp_now(b) - b->launcher_ms >= e_bsp_silence_hint_ms();
}

/**
 * bsp_may_start_again - Is a launcher that ended before its first answer
 * worth another start?
 * @b: the session.
 *
 * What the user gets: with two editors open, the second debug start waits for
 * the build server the first one brings up, as long as that takes within
 * reason.  A launcher that fails by itself is started once more and no
 * oftener.
 * Return: 1 or 0.
 */
static int bsp_may_start_again(const e_bsp_session *b)
{
 long taken = bsp_now(b) - b->first_ms;

 if (!b->retried)
  return 1;
 return bsp_launcher_waited(b) && taken < BSP_SHARED_ACTS * e_bsp_silence_act_ms();
}

/**
 * bsp_restart_line - What Messages says as the launcher is started again.
 * @b: the session, its last launcher's times still in it.
 */
static const char *bsp_restart_line(const e_bsp_session *b)
{
 if (b->stalled)
  return BSP_ASK_AGAIN_LINE;
 if (bsp_launcher_waited(b))
  return BSP_WAIT_ON_LINE;
 return BSP_RESTART_LINE;
}

/**
 * bsp_say_ended - Make the start's failure the launcher's end, with its own
 * last words when it said any.
 * @b: the session.
 */
static void bsp_say_ended(e_bsp_session *b)
{
 char line[BSP_SAID_MAX];

 bsp_drain_said(b);
 bsp_said_line(b, line, sizeof line);
 if (line[0])
  WPE_FMT_SHOWN(b->err, BSP_ENDED_FMT, line);
 else
  WPE_FMT_SHOWN(b->err, "%s", BSP_ENDED_BARE);
}

/**
 * bsp_start_finished - The chain ended: tell the owner, unless the start
 * was given up by e_bsp_close (then nobody waits for it any more).  A
 * launcher that ended before its first answer is started again first, when
 * that is worth it (bsp_may_start_again).
 */
static void bsp_start_finished(const E_D_CHAIN_END *end, void *ctx)
{
 e_bsp_session *b = ctx;
 int good = end->ok && !b->failed;

 if (!good && b->stalled && !b->retried && bsp_restart(b))
  return;                       /* asked once more on a fresh launcher */
 if (!good && bsp_ended_early(b))
 {
  if (bsp_may_start_again(b) && bsp_restart(b))
   return;                      /* the chain runs again on a new launcher */
  bsp_say_ended(b);
 }
 b->starting = 0;
 if (!good && !b->err[0])
  snprintf(b->err, sizeof b->err, "the build server did not start");
 if (b->closing || !b->done)
  return;
 b->done(good, b->done_ctx);
}

/**
 * bsp_run_chain - Run the start's requests on the launcher now running.
 * @b: the session.
 * Return: 1 while the chain runs, 0 when it ended at once.
 */
static int bsp_run_chain(e_bsp_session *b)
{
 E_D_REQUESTER via;

 b->starting = 1;
 b->launcher_ms = bsp_now(b);
 if (!b->retried)
  b->first_ms = b->launcher_ms;
 memset(&via, 0, sizeof via);   /* no notice: the server says its own b->err */
 via.request = bsp_req_request;
 via.name = BSP_LAUNCHER_WHAT;
 via.engine = b;
 e_d_chain_run(&via, bsp_start_steps, b, bsp_start_finished);
 return b->starting;
}

/**
 * bsp_restart - The launcher ended before its first answer: start it again,
 * and say so in Messages.
 * @b: the session.
 *
 * What the user gets: a launcher that lost a race (a lock another editor held
 * for a moment, a cache being filled) does not cost them the debug start.
 * Whether another start is worth it is bsp_start_finished's word.  The fresh launcher is started from the
 * plan the user already approved, so nothing is asked again.
 * Return: 1 when the start runs again, 0 when it cannot.
 */
static int bsp_restart(e_bsp_session *b)
{
 const char *line = bsp_restart_line(b);

 b->retried = 1;
 if (!b->plan)
  return 0;
 bsp_drain_said(b);
 wpe_sessend_renew(&b->end);    /* the first launcher's end is over: the second begins live */
 if (b->in_fd >= 0)
  wpe_fd_close(b->in_fd);
 if (b->out_fd >= 0)
  close(b->out_fd);
 if (b->said_fd >= 0)
  close(b->said_fd);
 wpe_child_end_detached(&b->launcher, SIGTERM);
 e_dap_reader_free(&b->rd);
 e_dap_reader_init(&b->rd);
 bsp_stage_clear(b);
 b->in_fd = b->out_fd = b->said_fd = -1;
 b->eof = b->input_lost = 0;
 b->out_id = BSP_NO_ID;
 b->failed = 0;
 b->err[0] = '\0';
 if (bsp_spawn(b, b->plan) != 0)
 {
  WPE_FMT_SHOWN(b->err, "%s", "could not start the BSP server");
  return 0;
 }
 if (b->rio && b->rio->message)
  b->rio->message(line, b->rio->io);
 b->stalled = 0;
 bsp_run_chain(b);    /* a chain that ends at once has told its owner */
 return 1;
}

/* Spawn the BSP server from its connection-file argv, cwd = rootdir. */
static e_bsp_session *bsp_session_spawn(const char *rootdir, char *errbuf, size_t errsz)
{
 e_bsp_session *b;
 WpeStartPlan *plan = NULL;
 char file[WPE_PATH_SIZE];
 char **argv;

 file[0] = '\0';
 argv = bsp_read_connection_argv(rootdir, file, sizeof file);
 if (!argv)
 {
  if (errbuf)
   snprintf(errbuf, errsz, "no .bsp connection file in %s", rootdir);
  return NULL;
 }
 if (argv[0])
  plan = bsp_plan_of(rootdir, file, argv);
 bsp_free_argv(argv);
 if (!plan || !wpe_startplan_running(plan))
 {
  wpe_startplan_free(plan);
  if (errbuf)
   snprintf(errbuf, errsz, "%s", E_BSP_NOT_APPROVED);
  return NULL;
 }
 b = calloc(1, sizeof(*b));
 if (!b)
 {  wpe_startplan_free(plan);  return NULL;  }
 if (wpe_sessend_init(&b->end, &bsp_end_ops, b) != 0)
 {
  free(b);
  wpe_startplan_free(plan);
  return NULL;
 }
 e_dap_reader_init(&b->rd);
 b->in_fd = b->out_fd = b->said_fd = -1;
 b->out_id = BSP_NO_ID;
 snprintf(b->rootdir, sizeof b->rootdir, "%s", rootdir);
 b->plan = plan;                /* kept: a second start needs it */
 if (bsp_spawn(b, plan) != 0)
 {
  if (errbuf) snprintf(errbuf, errsz, "could not start the BSP server");
  e_bsp_close(b);
  return NULL;
 }
 return b;
}

/* ---- public API -------------------------------------------------------- */

e_bsp_session *e_bsp_start_async(const char *workdir, const E_D_REQ_IO *io,
                                 e_bsp_started_fn done, void *ctx,
                                 char *errbuf, size_t errsz)
{
 e_bsp_session *b;
 char rootdir[WPE_PATH_SIZE];

 if (errbuf && errsz)
  errbuf[0] = '\0';
 if (!realpath(workdir, rootdir))
  snprintf(rootdir, sizeof(rootdir), "%s", workdir);
 b = bsp_session_spawn(rootdir, errbuf, errsz);
 if (!b)
  return NULL;
 b->rio = io;
 bsp_run_chain(b);
 if (!b->starting)
 {
  /* The first request could not even go out: the caller hears it here,
     not through a callback from inside this call. */
  if (errbuf)
   snprintf(errbuf, errsz, "%s", b->err);
  e_bsp_close(b);
  return NULL;
 }
 b->done = done;
 b->done_ctx = ctx;
 return b;
}

int e_bsp_fd(const e_bsp_session *b)
{
 return b ? b->out_fd : -1;
}

int e_bsp_starting(const e_bsp_session *b)
{
 return b && b->starting;
}

const char *e_bsp_request_waited(const e_bsp_session *b, long *secs)
{
 if (!b || b->out_id == BSP_NO_ID)
  return NULL;
 if (secs)
  *secs = (bsp_now(b) - b->sent_ms) / E_D_REQ_SECOND_MS;
 return b->out_method;
}

const char *e_bsp_endpoint(const e_bsp_session *b, int *port)
{
 if (!b || !b->host[0])
  return NULL;
 if (port)
  *port = b->port;
 return b->host;
}

const char *e_bsp_main_class(const e_bsp_session *b)
{
 return b ? b->mainclass : NULL;
}

const char *e_bsp_error(const e_bsp_session *b)
{
 return b ? b->err : NULL;
}

/* ---- the end of the build server --------------------------------------- */

/**
 * bsp_close_now - Give the session's descriptors, launcher and memory back.
 * @b: the session, its end finished (e_bsp_close, or the loop's finish of a
 * close that was asked inside a call).
 */
static void bsp_close_now(e_bsp_session *b)
{
 wpe_sessend_release(&b->end);
 bsp_stage_clear(b);
 bsp_disarm_all(b);
 if (b->target)
  json_object_put(b->target);
 if (b->in_fd >= 0)
  wpe_fd_close(b->in_fd);          /* what still waits for it goes too */
 if (b->out_fd >= 0)
  close(b->out_fd);
 if (b->said_fd >= 0)
  close(b->said_fd);
 wpe_child_end_detached(&b->launcher, SIGTERM);
 e_dap_reader_free(&b->rd);
 wpe_startplan_free(b->plan);
 if (b->program_args)
  json_object_put(b->program_args);
 free(b);
}

/** bsp_end_closed - The loop finishes a close that was asked inside a call. */
static void bsp_end_closed(void *session)
{
 bsp_close_now(session);
}

/**
 * e_bsp_close - End the build server's launcher and free the session,
 * without waiting.
 * @b: the session.
 *
 * Quit returns at once: the launcher gets SIGTERM, so it can close its
 * connection to the build server cleanly, and the owner of the editor's
 * children gives it the grace and then SIGKILL, on the loop.  Only the
 * launcher is signalled, never its group (see bsp_spawn).  The program being
 * debugged is not the launcher's: the adapter ends it on Quit's
 * `disconnect`, before this.  A start still running is given up, and its
 * owner is not told.
 */
void e_bsp_close(e_bsp_session *b)
{
 if (!b)
  return;
 b->closing = 1;
 wpe_sessend_stop(&b->end);        /* the request out is told it was cancelled */
 if (wpe_sessend_busy(&b->end))
  return;
 bsp_close_now(b);
}
