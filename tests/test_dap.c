/* test_dap.c -- unit tests for the DAP transport core (we_dap_proto.c) and
 * the session start machine (we_dap.c).
 *
 * Offline: no adapter and no xwpe UI.  Exercises the frame builder and the
 * streaming reader (whole frame, split frame, back-to-back frames, and a
 * malformed frame that must resync), then plays an adapter on a loopback
 * socket to drive the start one read at a time. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#include "../we_dap_proto.h"
#include "../we_dap.h"
#include "../we_fdloop.h"
#define TEST_WANT_CHILD_STATE   /* the process table, for "has it ended" and "is it reaped" */
#include "test_watchdog.h"

static int failures = 0;

/* Every case runs under the watchdog with its own name, so a wait that never
   ends fails naming the case within CASE_GUARD_S (scaled by
   XWPE_TEST_WAIT_SCALE) instead of sitting until a CI step limit. */
#define CASE_GUARD_S 60
#define RUN(c) do { test_watchdog_case(#c, CASE_GUARD_S); c(); } while (0)

#define CHECK(cond, msg) do {                                           \
  if (!(cond)) { printf("FAIL: %s\n", msg); failures++; }               \
 } while (0)

/* Wrap a JSON body in a DAP frame into `dst` (must be big enough). */
static size_t frame(char *dst, const char *body)
{
 int h = sprintf(dst, "Content-Length: %zu\r\n\r\n", strlen(body));
 strcpy(dst + h, body);
 return (size_t)h + strlen(body);
}

static const char *str_field(struct json_object *o, const char *k)
{
 struct json_object *v = NULL;
 if (!json_object_object_get_ex(o, k, &v))
  return NULL;
 return json_object_get_string(v);
}

static void test_build(void)
{
 struct json_object *args = json_object_new_object();
 size_t len = 0;
 char *req;
 struct json_object *parsed, *seq, *a, *prog;
 struct json_tokener *tok;
 const char *body;

 json_object_object_add(args, "program", json_object_new_string("/tmp/x"));
 req = e_dap_build_request(7, "launch", args, &len);
 CHECK(req != NULL, "build_request returned NULL");
 if (!req) { json_object_put(args); return; }

 CHECK(strncmp(req, "Content-Length: ", 16) == 0, "request lacks Content-Length header");
 CHECK(strstr(req, "\r\n\r\n") != NULL, "request lacks header/body separator");
 CHECK(len == strlen(req), "out_len does not match string length");

 body = strstr(req, "\r\n\r\n") + 4;
 tok = json_tokener_new();
 parsed = json_tokener_parse_ex(tok, body, (int)strlen(body));
 json_tokener_free(tok);
 CHECK(parsed != NULL, "request body is not valid JSON");
 if (parsed)
 {
  CHECK(strcmp(str_field(parsed, "type"), "request") == 0, "type != request");
  CHECK(strcmp(str_field(parsed, "command"), "launch") == 0, "command != launch");
  CHECK(json_object_object_get_ex(parsed, "seq", &seq) &&
        json_object_get_int(seq) == 7, "seq != 7");
  CHECK(json_object_object_get_ex(parsed, "arguments", &a) &&
        (prog = NULL, json_object_object_get_ex(a, "program", &prog)) &&
        strcmp(json_object_get_string(prog), "/tmp/x") == 0,
        "arguments.program not preserved");
  json_object_put(parsed);
 }
 free(req);
 /* caller still owns args (build must not consume it) */
 CHECK(str_field(args, "program") != NULL, "build_request consumed caller's args");
 json_object_put(args);
}

static void test_whole_frame(void)
{
 e_dap_reader r;
 char buf[256];
 size_t n;
 int err = 99;
 struct json_object *m;

 e_dap_reader_init(&r);
 n = frame(buf, "{\"seq\":1,\"type\":\"event\",\"event\":\"stopped\"}");
 e_dap_reader_push(&r, buf, n);
 m = e_dap_reader_pop(&r, &err);
 CHECK(err == 0, "whole frame reported error");
 CHECK(m != NULL, "whole frame not popped");
 if (m)
 {
  CHECK(strcmp(str_field(m, "event"), "stopped") == 0, "event != stopped");
  json_object_put(m);
 }
 CHECK(e_dap_reader_pop(&r, &err) == NULL, "extra message after single frame");
 e_dap_reader_free(&r);
}

static void test_split_frame(void)
{
 e_dap_reader r;
 char buf[256];
 size_t n, half;
 int err = 0;
 struct json_object *m;

 e_dap_reader_init(&r);
 n = frame(buf, "{\"seq\":2,\"type\":\"response\",\"command\":\"next\"}");
 half = n / 2;
 e_dap_reader_push(&r, buf, half);
 CHECK(e_dap_reader_pop(&r, &err) == NULL, "popped an incomplete frame");
 e_dap_reader_push(&r, buf + half, n - half);
 m = e_dap_reader_pop(&r, &err);
 CHECK(m != NULL, "split frame not reassembled");
 if (m)
 {
  CHECK(strcmp(str_field(m, "command"), "next") == 0, "command != next");
  json_object_put(m);
 }
 e_dap_reader_free(&r);
}

static void test_two_frames(void)
{
 e_dap_reader r;
 char buf[512];
 size_t n;
 int err = 0;
 struct json_object *m1, *m2;

 e_dap_reader_init(&r);
 n = frame(buf, "{\"seq\":1,\"event\":\"output\"}");
 n += frame(buf + n, "{\"seq\":2,\"event\":\"terminated\"}");
 e_dap_reader_push(&r, buf, n);
 m1 = e_dap_reader_pop(&r, &err);
 m2 = e_dap_reader_pop(&r, &err);
 CHECK(m1 && strcmp(str_field(m1, "event"), "output") == 0, "first of two frames wrong");
 CHECK(m2 && strcmp(str_field(m2, "event"), "terminated") == 0, "second of two frames wrong");
 CHECK(e_dap_reader_pop(&r, &err) == NULL, "third message from two frames");
 if (m1) json_object_put(m1);
 if (m2) json_object_put(m2);
 e_dap_reader_free(&r);
}

static void test_malformed_resyncs(void)
{
 e_dap_reader r;
 char buf[256];
 size_t n;
 int err = 0;
 struct json_object *m;

 e_dap_reader_init(&r);
 /* A header block with no Content-Length, then a valid frame after it. */
 e_dap_reader_push(&r, "X-Bad: 1\r\n\r\n", 12);
 m = e_dap_reader_pop(&r, &err);
 CHECK(m == NULL && err == 1, "malformed header not flagged");
 n = frame(buf, "{\"seq\":9,\"event\":\"initialized\"}");
 e_dap_reader_push(&r, buf, n);
 err = 0;
 m = e_dap_reader_pop(&r, &err);
 CHECK(m != NULL && err == 0, "did not resync after malformed header");
 if (m)
 {
  CHECK(strcmp(str_field(m, "event"), "initialized") == 0, "resync event wrong");
  json_object_put(m);
 }
 e_dap_reader_free(&r);
}

/* ---- the start machine (we_dap.c), fed one read at a time ---------------
 *
 * The test plays the adapter on a local socket: the engine connects with
 * e_dap_start_tcp, the test answers each request and calls e_dap_start_pump
 * once per write, as an editor's event loop would.
 */

#define ADAPTER_BUF 4096
#define SPLIT_AT    10          /* bytes of the first half of a split frame */

/* Listen on 127.0.0.1 at a free port. */
static int listen_local(int *port)
{
 struct sockaddr_in a;
 socklen_t al = sizeof(a);
 int fd = socket(AF_INET, SOCK_STREAM, 0);

 memset(&a, 0, sizeof(a));
 a.sin_family = AF_INET;
 a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 ||
     listen(fd, 1) < 0 || getsockname(fd, (struct sockaddr *)&a, &al) < 0)
  return -1;
 *port = ntohs(a.sin_port);
 return fd;
}

/* Read the engine's next request; NULL on end of file. */
static struct json_object *next_request(int fd, e_dap_reader *rd)
{
 char buf[ADAPTER_BUF];
 int err = 0;

 for (;;)
 {
  struct json_object *m = e_dap_reader_pop(rd, &err);
  ssize_t n;

  if (m)
   return m;
  n = read(fd, buf, sizeof buf);
  /* A read with SO_RCVTIMEO is not restarted after a late writer's
     SIGCHLD, whatever SA_RESTART says: read again. */
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
   return NULL;
  e_dap_reader_push(rd, buf, (size_t)n);
 }
}

/* Read the next request, check its command, and return its seq (or -1). */
static int expect_request(int fd, e_dap_reader *rd, const char *command)
{
 struct json_object *m = next_request(fd, rd), *v = NULL;
 int seq = -1;

 CHECK(m != NULL, "the engine sent no request");
 if (!m)
  return -1;
 CHECK(str_field(m, "command") && !strcmp(str_field(m, "command"), command),
       command);
 if (json_object_object_get_ex(m, "seq", &v))
  seq = json_object_get_int(v);
 json_object_put(m);
 return seq;
}

/* Frame a response to request @seq into @dst; return its length. */
static size_t response(char *dst, int seq, const char *command, int success,
                       const char *message)
{
 char body[512];

 snprintf(body, sizeof body,
          "{\"seq\":1,\"type\":\"response\",\"request_seq\":%d,"
          "\"command\":\"%s\",\"success\":%s,\"message\":\"%s\"}",
          seq, command, success ? "true" : "false", message);
 return frame(dst, body);
}

/* A slow wire, to prove a row does not rely on the loopback delivering a
   write at once (which macOS and the BSDs do not promise): while
   wire_delay_ms is above 0, what put() writes reaches the engine that many
   milliseconds later, written by a short-lived child of the test. */
#define LATE_WRITERS_MAX 32
#define LATE_WRITER_WAIT_MS 5000
static int wire_delay_ms;
static pid_t late_writers[LATE_WRITERS_MAX];
static int late_writers_n;

static void put_late(int fd, const char *buf, size_t n)
{
 pid_t pid;

 if (late_writers_n >= LATE_WRITERS_MAX)
 {
  CHECK(0, "too many late writes in one row");
  return;
 }
 pid = fork();
 if (pid == 0)
 {
  test_sleep_ms(wire_delay_ms);
  _exit(write(fd, buf, n) == (ssize_t)n ? 0 : 1);
 }
 CHECK(pid > 0, "cannot start a late writer");
 if (pid > 0)
  late_writers[late_writers_n++] = pid;
}

/* The late writers have all written and ended. */
static void wait_for_late_writers(void)
{
 while (late_writers_n > 0)
 {
  int st = test_wait_child(late_writers[--late_writers_n],
                           LATE_WRITER_WAIT_MS);

  CHECK(st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0,
        "a late write did not reach the engine");
 }
}

static void put(int fd, const char *buf, size_t n)
{
 if (wire_delay_ms > 0)
 {
  put_late(fd, buf, n);
  return;
 }
 CHECK(write(fd, buf, n) == (ssize_t)n, "short write to the engine");
}

/* A loopback write can reach the reader a moment after write() returns (on
   macOS and the BSDs the loopback hands the bytes on through a queue the
   kernel serves later), and the engine's pumps read once and never block.
   So a pump here waits for its descriptor first, as the editor's loop does,
   and pumps anyway after PUMP_WAIT_MS: it answers what was already read.
   Pumping at once, as the start machine's rows once did, found nothing to
   read on those systems: the engine never saw the answer, never sent the
   next request, and the row waited for it for ever. */
#define PUMP_WAIT_MS 2000
static void wait_readable(int fd)
{
 struct pollfd p;
 struct timespec t0, t;
 long budget = test_scaled_ms(PUMP_WAIT_MS), left = budget;

 if (fd < 0)
  return;
 p.fd = fd;
 p.events = POLLIN;
 /* A late writer's SIGCHLD cuts poll() short with EINTR (SA_RESTART never
    restarts poll); wait again on what is left, or the pump reads nothing. */
 clock_gettime(CLOCK_MONOTONIC, &t0);
 for (;;)
 {
  p.revents = 0;
  if (poll(&p, 1, (int)left) >= 0 || errno != EINTR)
   return;
  clock_gettime(CLOCK_MONOTONIC, &t);
  left = budget - ((t.tv_sec - t0.tv_sec) * 1000L +
                   (t.tv_nsec - t0.tv_nsec) / 1000000L);
  if (left <= 0)
   return;
 }
}

/* One pump of the start machine, once the start's descriptor is readable. */
static int pump_start_when_readable(e_dap_session *s)
{
 wait_readable(e_dap_start_fd(s));
 return e_dap_start_pump(s);
}

/* The engine's next request must not be waited for for ever: a request that
   never comes fails the row (a read that times out is "no request"). */
#define ENGINE_REQUEST_WAIT_MS 10000

/* Accept the engine's connection on @lfd; its reads are bounded. */
static int accept_engine(int lfd)
{
 struct timeval tv;
 long ms = test_scaled_ms(ENGINE_REQUEST_WAIT_MS);
 int fd = accept(lfd, NULL, NULL);

 if (fd < 0)
  return fd;
 tv.tv_sec = ms / 1000;
 tv.tv_usec = (ms % 1000) * 1000;
 setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
 return fd;
}

/* Connect a Scala-style session (launch, then wait `initialized`). */
static e_dap_session *start_session(int *conn, int *lfd)
{
 int port = 0;
 e_dap_session *s;

 *lfd = listen_local(&port);
 CHECK(*lfd >= 0, "cannot listen on 127.0.0.1");
 if (*lfd < 0)
  return NULL;
 s = e_dap_start_tcp("127.0.0.1", port, "/tmp/p", NULL, NULL);
 CHECK(s != NULL, "e_dap_start_tcp returned NULL");
 *conn = accept_engine(*lfd);
 CHECK(*conn >= 0, "accept failed");
 return s;
}

static void test_start_machine(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq, at_once = 0;
 socklen_t size = sizeof at_once;
 size_t n, m;

 e_dap_reader_init(&rd);
 s = start_session(&conn, &lfd);
 if (!s || conn < 0)
  return;
 CHECK(getsockopt(e_dap_fd(s), IPPROTO_TCP, TCP_NODELAY, &at_once, &size) == 0 && at_once,
       "a request behind an unanswered one waits for the adapter's delayed acknowledgement");
 e_dap_add_breakpoint(s, "/tmp/p/Main.scala", 6);

 /* initialize answered in two reads */
 seq = expect_request(conn, &rd, "initialize");
 n = response(buf, seq, "initialize", 1, "");
 put(conn, buf, SPLIT_AT);
 CHECK(pump_start_when_readable(s) == E_DAP_START_WAITING, "half a frame finished the start");
 CHECK(!e_dap_start_answered(s), "half a frame counted as the answer");
 put(conn, buf + SPLIT_AT, n - SPLIT_AT);
 CHECK(pump_start_when_readable(s) == E_DAP_START_WAITING, "start should wait for launch");
 CHECK(e_dap_start_answered(s), "the split initialize answer was not taken");
 CHECK(!strcmp(e_dap_start_waits_for(s), "launching"), "should wait on launch");

 /* the launch answer and, after it, `initialized`, in one read */
 seq = expect_request(conn, &rd, "launch");
 n = response(buf, seq, "launch", 1, "");
 m = frame(buf + n, "{\"seq\":2,\"type\":\"event\",\"event\":\"initialized\"}");
 put(conn, buf, n + m);
 CHECK(pump_start_when_readable(s) == E_DAP_START_WAITING, "start should wait for breakpoints");
 CHECK(!strcmp(e_dap_start_waits_for(s), "configuring"), "two frames: initialized lost");

 seq = expect_request(conn, &rd, "setBreakpoints");
 n = response(buf, seq, "setBreakpoints", 1, "");
 put(conn, buf, n);
 CHECK(pump_start_when_readable(s) == E_DAP_START_WAITING, "start should wait for configurationDone");

 seq = expect_request(conn, &rd, "configurationDone");
 n = response(buf, seq, "configurationDone", 1, "");
 put(conn, buf, n);
 CHECK(pump_start_when_readable(s) == E_DAP_START_READY, "configurationDone did not finish the start");

 e_dap_close(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

static void test_start_refused(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;
 size_t n;

 e_dap_reader_init(&rd);
 s = start_session(&conn, &lfd);
 if (!s || conn < 0)
  return;
 seq = expect_request(conn, &rd, "initialize");
 n = response(buf, seq, "initialize", 0, "adapter says no");
 put(conn, buf, n);
 CHECK(pump_start_when_readable(s) == E_DAP_START_FAILED, "a refusal did not end the start");
 CHECK(e_dap_start_error(s) && !strcmp(e_dap_start_error(s), "adapter says no"),
       "the adapter's reason was not kept");
 e_dap_close(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* ---- the run: pumped one read at a time, as the editor's loop does -----
 *
 * The test plays the adapter again.  Every message it writes is complete
 * before the engine is asked to read, so a read never blocks; where a
 * synchronous call is driven, the answers are written first, under the seq
 * the engine will give its request (the engine numbers them one by one).
 */

#define TEST_FILE    "/xwpe-test-none/Main.scala"   /* realpath() leaves it */
#define BP_SEEN_MAX  8
#define TEXT_MAX     256
#define FAKE_FLAG    "--fake-adapter"
#define FAKE_ANSWERS "answers"     /* answers disconnect late, exits on EOF */
#define FAKE_SILENT  "silent"      /* never answers, ignores SIGTERM        */
#define FAKE_ANSWER_DELAY_MS 300
#define QUIT_DEADLINE_MS     2000  /* the engine's wait for disconnect      */
#define QUIT_TERM_MS         1000  /* its wait after SIGTERM                */
#define QUIT_SLACK_MS        1000
#define FAKE_EXIT_DELAY_MS   100   /* exits a moment after its input ends  */
#define FAKE_TERM    "term"        /* closes its pipes, cleans up on SIGTERM */
#define FAKE_TERM_CLEANUP_MS 200   /* well inside the engine's grace        */
#define FAKE_LINGER  "linger"      /* answers disconnect, closes its pipes, stays */
#define FAKE_EOF     "eof"         /* never answers, ignores SIGTERM, ends at its input's end */
#define QUIT_CPU_MAX_MS      50    /* CPU a Quit may use while it waits     */

/** cpu_ms - The CPU time this process has used so far, in milliseconds. */
static long cpu_ms(void)
{
 struct rusage ru;

 getrusage(RUSAGE_SELF, &ru);
 return (ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * 1000L +
        (ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1000L;
}
#define PUMP_BLOCK_GUARD_S   2     /* a pump that blocks is a failure       */
#define FAKE_MUTE    "mute"        /* reads its input, never writes, keeps stdout open */
#define FAKE_LIFETIME_S      30    /* a fake ends by itself after this      */
#define FAKE_ENDWORDS "endwords"   /* the program ends; an output follows the disconnect answer; it then ends */
#define FAKE_ENDHANG  "endhang"    /* the program ends; it answers disconnect and never ends */
#define FAKE_ENDBURST "endburst"   /* a burst of output after the answer, then it leaves */
#define FAKE_ENDHOLD  "endhold"    /* the same, a process of its own keeps its stdout open */
#define FAKE_CLOSEEXIT "closeexit" /* closes its output, exits FAKE_CLOSE_STATUS a moment later */
#define FAKE_CLOSEHANG "closehang" /* closes its output and lives on */
#define FAKE_CLOSE_STATUS   100
#define FAKE_CLOSE_EXIT_MS  100
#define FAKE_BURST_OUTPUTS 400
#define FAKE_REAP_MS         5000  /* wait for a fake that was killed       */
#define FAKE_DIE     "die"         /* reads initialize and leaves, status 3 */
#define FAKE_HOLDER  "holder"      /* the same, a process keeps its stdout  */
#define FAKE_LEAVE_STATUS    3
#define FAKE_STALL_CLOSE "stall-close" /* answers initialize, reads nothing a while, closes its input, stays */
#define FAKE_EXIT_HOLD   "exit-hold"   /* answers initialize, exits at the next request, a child holds stdout */
#define FAKE_STALL_MS        1000      /* how long it reads nothing before it closes its input */
#define FAKE_ANSWER_CLOSE "answer-close" /* answers the first request after initialize, then closes its input at once */
#define FAKE_HOLDER_LIFETIME_S 5   /* the holder's own end                  */
#define FAKE_SLOWREAD "slowread"   /* answers initialize, reads late, answers evaluate */
#define FAKE_SLOW_READ_MS    600   /* how long it does not read             */
#define BIG_REQUEST_BYTES    (256 * 1024)   /* more than a pipe holds       */
#define FAKE_FLOOD  "flood"       /* never answers, writes output for ever */
#define FLOOD_GUARD_S        15    /* a Quit that never ends is a failure   */
/* An answered Quit: the owner's SIGCHLD reaper reports the adapter as it
   exits, well inside the answer wait. */
#define ANSWERED_QUIT_BOUND_MS QUIT_DEADLINE_MS
/* An adapter that never answers: since Quit runs on the owner's ladder (the
   editor's own, we_child.h) the documented bound is the editor's, the wait
   for `disconnect`, the grace after SIGTERM and the kill grace, plus slack
   (E_DAP_CLOSE_MAX_MS).  The earlier private bound, 4 s, is not kept: the
   ladder waits the whole grace after SIGTERM before SIGKILL.  The wait for
   `disconnect` follows XWPE_TEST_WAIT_SCALE (we_dap_sync.c); the ladder's
   own graces are not scaled. */
#define UNANSWERED_QUIT_BOUND_MS \
 (test_scaled_ms(E_DAP_DISCONNECT_MS) + WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS + QUIT_SLACK_MS)

static char self_path[PATH_MAX];   /* this program: the fake adapter */

/* What the host was told. */
struct seen {
 int  stops;
 int  line;
 char file[TEXT_MAX];
 char reason[32];
 int  ended;
 char out[TEXT_MAX];
 int  bp_calls;
 int  bp_n;
 char bp_file[TEXT_MAX];
 int  bp_line[BP_SEEN_MAX];
 int  bp_verified[BP_SEEN_MAX];
 char bp_msg[BP_SEEN_MAX][64];
};

static const char *or_empty(const char *text)
{
 if (!text)
  return "";
 return text;
}

static const char *bool_text(int b)
{
 if (b)
  return "true";
 return "false";
}

/* A message's own seq, or -1. */
static int req_seq(struct json_object *m)
{
 struct json_object *v = NULL;

 if (!m || !json_object_object_get_ex(m, "seq", &v))
  return -1;
 return json_object_get_int(v);
}

static void seen_stopped(const char *file, int line, const char *reason,
                         void *ud)
{
 struct seen *r = ud;

 r->stops++;
 r->line = line;
 snprintf(r->file, sizeof r->file, "%s", or_empty(file));
 snprintf(r->reason, sizeof r->reason, "%s", or_empty(reason));
}

static void seen_output(const char *text, void *ud)
{
 struct seen *r = ud;
 size_t have = strlen(r->out);

 snprintf(r->out + have, sizeof r->out - have, "%s", text);
}

static void seen_terminated(void *ud)
{
 ((struct seen *)ud)->ended = 1;
}

static void seen_breakpoints(const char *file, const int *line,
                             const int *verified, const char *const *message,
                             int n, void *ud)
{
 struct seen *r = ud;
 int i;

 r->bp_calls++;
 r->bp_n = n;
 snprintf(r->bp_file, sizeof r->bp_file, "%s", file);
 for (i = 0; i < n && i < BP_SEEN_MAX; i++)
 {
  r->bp_line[i] = line[i];
  r->bp_verified[i] = verified[i];
  snprintf(r->bp_msg[i], sizeof r->bp_msg[i], "%s", or_empty(message[i]));
 }
}

static void seen_host(e_dap_host *h, struct seen *r)
{
 memset(r, 0, sizeof(*r));
 memset(h, 0, sizeof(*h));
 h->on_stopped = seen_stopped;
 h->on_output = seen_output;
 h->on_terminated = seen_terminated;
 h->on_breakpoints = seen_breakpoints;
 h->ud = r;
}

/* Pump the run as the editor's loop does: once the transport is readable
   (see wait_readable). */
static int pump_when_readable(e_dap_session *s)
{
 wait_readable(e_dap_fd(s));
 return e_dap_run_pump(s);
}

/* Write one framed message. */
static void put_msg(int fd, const char *body)
{
 char buf[ADAPTER_BUF];
 size_t n = frame(buf, body);

 put(fd, buf, n);
}

/* Write two framed messages in one write, so one read takes both. */
static void put_two(int fd, const char *first, const char *second)
{
 char buf[ADAPTER_BUF];
 size_t n = frame(buf, first);

 n += frame(buf + n, second);
 put(fd, buf, n);
}

/* A successful response to @seq with @body (JSON object text). */
static void answer_body(char *dst, size_t sz, int seq, const char *command,
                        const char *body)
{
 snprintf(dst, sz,
          "{\"seq\":1,\"type\":\"response\",\"request_seq\":%d,"
          "\"command\":\"%s\",\"success\":true,\"body\":%s}",
          seq, command, body);
}

/* A plain response to @seq. */
static void answer_plain(char *dst, size_t sz, int seq, const char *command,
                         int success)
{
 snprintf(dst, sz,
          "{\"seq\":1,\"type\":\"response\",\"request_seq\":%d,"
          "\"command\":\"%s\",\"success\":%s}",
          seq, command, bool_text(success));
}

/* The stackTrace answer: the top frame at @line of TEST_FILE. */
static void answer_stack(char *dst, size_t sz, int seq, int line)
{
 char body[ADAPTER_BUF / 4];

 snprintf(body, sizeof body,
          "{\"stackFrames\":[{\"id\":7,\"name\":\"main\",\"line\":%d,"
          "\"source\":{\"path\":\"" TEST_FILE "\"}},"
          "{\"id\":8,\"name\":\"outer\",\"line\":3,"
          "\"source\":{\"path\":\"" TEST_FILE "\"}}]}", line);
 answer_body(dst, sz, seq, "stackTrace", body);
}

/* A `stopped` event; @thread < 0 leaves threadId out (dlv's pause). */
static void stopped_event(char *dst, size_t sz, const char *reason, int thread)
{
 if (thread < 0)
  snprintf(dst, sz, "{\"seq\":1,\"type\":\"event\",\"event\":\"stopped\","
           "\"body\":{\"reason\":\"%s\"}}", reason);
 else
  snprintf(dst, sz, "{\"seq\":1,\"type\":\"event\",\"event\":\"stopped\","
           "\"body\":{\"reason\":\"%s\",\"threadId\":%d}}", reason, thread);
}

/* Read the next request, check its command, return it (caller frees). */
static struct json_object *take_request(int fd, e_dap_reader *rd,
                                        const char *command)
{
 struct json_object *m = next_request(fd, rd);

 CHECK(m != NULL, "the engine sent no request");
 if (m)
  CHECK(str_field(m, "command") && !strcmp(str_field(m, "command"), command),
        command);
 return m;
}

/* An int field of a request's arguments, or -1. */
static int arg_int(struct json_object *m, const char *k)
{
 struct json_object *a = NULL, *v = NULL;

 if (!m || !json_object_object_get_ex(m, "arguments", &a))
  return -1;
 if (!json_object_object_get_ex(a, k, &v))
  return -1;
 return json_object_get_int(v);
}

#define INITIALIZED_EVENT \
 "{\"seq\":2,\"type\":\"event\",\"event\":\"initialized\"}"

/* Where a stop is written with the start's last answer, if at all. */
#define STOP_NONE   0
#define STOP_BEFORE 1    /* the stop, then the configurationDone answer */
#define STOP_AFTER  2    /* the configurationDone answer, then the stop */

/* Connect a session with @host and run its start up to configurationDone
   (no breakpoints: initialize, launch + initialized).  Returns the session
   with *cd_seq set to configurationDone's seq, or NULL. */
static e_dap_session *configuring_session(const e_dap_host *host, int *conn,
                                          int *lfd, e_dap_reader *rd,
                                          int *cd_seq)
{
 char buf[ADAPTER_BUF];
 int port = 0, seq;
 size_t n;
 e_dap_session *s;

 *lfd = listen_local(&port);
 CHECK(*lfd >= 0, "cannot listen on 127.0.0.1");
 if (*lfd < 0)
  return NULL;
 s = e_dap_start_tcp("127.0.0.1", port, "/tmp/p", NULL, host);
 *conn = accept_engine(*lfd);
 CHECK(s != NULL && *conn >= 0, "loopback session not connected");
 if (!s || *conn < 0)
  return NULL;
 seq = expect_request(*conn, rd, "initialize");
 put(*conn, buf, response(buf, seq, "initialize", 1, ""));
 pump_start_when_readable(s);
 seq = expect_request(*conn, rd, "launch");
 n = response(buf, seq, "launch", 1, "");
 n += frame(buf + n, INITIALIZED_EVENT);
 put(*conn, buf, n);
 pump_start_when_readable(s);
 *cd_seq = expect_request(*conn, rd, "configurationDone");
 return s;
}

/* Answer configurationDone, with a stop in the same write as @stop says,
   and take the start to ready.  The program then runs (or has stopped). */
static void answer_configuration(e_dap_session *s, int conn, int cd_seq,
                                 int stop)
{
 char buf[ADAPTER_BUF], ev[ADAPTER_BUF / 4], ans[ADAPTER_BUF / 4];

 stopped_event(ev, sizeof ev, "breakpoint", 1);
 answer_plain(ans, sizeof ans, cd_seq, "configurationDone", 1);
 if (stop == STOP_BEFORE)
  put_two(conn, ev, ans);
 else if (stop == STOP_AFTER)
  put_two(conn, ans, ev);
 else
  put(conn, buf, frame(buf, ans));
 CHECK(pump_start_when_readable(s) == E_DAP_START_READY, "start not ready");
}

/* A session whose start is ready and whose program runs.  NULL on error. */
static e_dap_session *ready_session(const e_dap_host *host, int *conn,
                                    int *lfd, e_dap_reader *rd)
{
 int cd_seq = -1;
 e_dap_session *s = configuring_session(host, conn, lfd, rd, &cd_seq);

 if (s)
  answer_configuration(s, *conn, cd_seq, STOP_NONE);
 return s;
}

/* Did the engine send anything within @ms?  Never a blocked test. */
static int sent_within(int fd, const e_dap_reader *rd, int ms)
{
 struct pollfd p;

 p.fd = fd;
 p.events = POLLIN;
 p.revents = 0;
 return rd->len != 0 || poll(&p, 1, ms) > 0;
}

/* Did the engine send a request within @ms?  It is a CHECK failure when it
   sent none. */
static int request_came(int fd, const e_dap_reader *rd, int ms, const char *command)
{
 if (sent_within(fd, rd, ms))
  return 1;
 printf("FAIL: the engine sent no %s request\n", command);
 failures++;
 return 0;
}

/* The engine's next request, if it sent one within @ms.  Returns its seq,
   or -1 (a CHECK failure) when it sent none. */
static int request_within(int fd, e_dap_reader *rd, int ms,
                          const char *command)
{
 if (!request_came(fd, rd, ms, command))
  return -1;
 return expect_request(fd, rd, command);
}

/* The running program stops at @line: the stop, then its location, one
   pump each.  Returns the pump's answer to the location. */
static int stop_at(int conn, e_dap_reader *rd, e_dap_session *s, int line,
                   const char *reason, int thread)
{
 char buf[ADAPTER_BUF];
 int seq;

 stopped_event(buf, sizeof buf, reason, thread);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "a stop is told only once it is located");
 seq = expect_request(conn, rd, "stackTrace");
 answer_stack(buf, sizeof buf, seq, line);
 put_msg(conn, buf);
 return pump_when_readable(s);
}

/* Resume and take the adapter's plain answer.  Returns the resume's seq. */
static int resume(int conn, e_dap_reader *rd, e_dap_session *s,
                  const char *verb)
{
 char buf[ADAPTER_BUF];
 int seq;

 CHECK(e_dap_resume(s, verb) == 0, "resume at a stop refused");
 seq = expect_request(conn, rd, verb);
 answer_plain(buf, sizeof buf, seq, verb, 1);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "a resumed program is not going");
 return seq;
}

/* End a loopback session without making close wait for an answer: the
   adapter's side stops writing, so the engine reads the end at once. */
static void end_session(e_dap_session *s, int conn, int lfd, e_dap_reader *rd)
{
 shutdown(conn, SHUT_WR);
 e_dap_close(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(rd);
}

/* The program's end is told once the adapter can send no more: the engine
   asks `disconnect` and the end comes with its answer. */
static void adapter_answers_the_end(int conn, e_dap_reader *rd,
                                    e_dap_session *s, struct seen *r)
{
 char buf[ADAPTER_BUF];
 int seq;

 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "the end was told before the adapter could send no more");
 CHECK(!r->ended, "the end was told before the adapter's last word");
 seq = expect_request(conn, rd, "disconnect");
 answer_plain(buf, sizeof buf, seq, "disconnect", 1);
 put_msg(conn, buf);
}

/* @scenario SC-debug-05 */
static void test_pump_going_stopped_ended(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_fd(s) >= 0, "a ready session has no descriptor to watch");
 CHECK(e_dap_running(s), "the program runs once the start is done");
 put_msg(conn, "{\"seq\":3,\"type\":\"event\",\"event\":\"output\","
               "\"body\":{\"category\":\"stdout\",\"output\":\"x\"}}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "output ended the run");
 CHECK(e_dap_resume(s, "continue") == -1, "resumed a running program");
 CHECK(stop_at(conn, &rd, s, 6, "breakpoint", 1) == E_DAP_RUN_STOPPED,
       "pump did not answer STOPPED at the stop");
 CHECK(r.stops == 1 && r.line == 6 && !strcmp(r.reason, "breakpoint"),
       "on_stopped did not get line 6, reason breakpoint");
 CHECK(!strcmp(r.file, TEST_FILE), "on_stopped did not get the file");
 CHECK(!e_dap_running(s), "a stopped program counted as running");
 CHECK(e_dap_pause(s) == -1, "paused a stopped program");
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_running(s), "a resumed program is not running");
 put_msg(conn, "{\"seq\":4,\"type\":\"event\",\"event\":\"output\","
               "\"body\":{\"category\":\"stdout\",\"output\":\"tick\\n\"}}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "output while running");
 CHECK(strstr(r.out, "tick") != NULL, "program output was not passed on");
 snprintf(buf, sizeof buf,
          "{\"seq\":5,\"type\":\"event\",\"event\":\"terminated\"}");
 put_msg(conn, buf);
 adapter_answers_the_end(conn, &rd, s, &r);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "pump did not answer ENDED");
 CHECK(r.ended && e_dap_ended(s), "the end was not told");
 end_session(s, conn, lfd, &rd);
}

/* The order the host was told things in, for the end-after-output row. */
static char told_order[64];

static void order_output(const char *text, void *ud)
{
 (void)ud;
 if (strstr(text, "late"))
  strncat(told_order, "output ", sizeof told_order - strlen(told_order) - 1);
}

static void order_terminated(void *ud)
{
 (void)ud;
 strncat(told_order, "end", sizeof told_order - strlen(told_order) - 1);
}

/* gdb's adapter sends `exited` and `terminated` from one thread and the
   program's output from another, so an `output` event may come after them.
   The host is told the output first, and the end after it, when the
   adapter answers `disconnect`.  @scenario SC-debug-05 */
static void test_output_after_the_end_events_reaches_the_host_first(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 host.on_output = order_output;
 host.on_terminated = order_terminated;
 told_order[0] = '\0';
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 put_msg(conn, "{\"seq\":3,\"type\":\"event\",\"event\":\"process\","
               "\"body\":{\"name\":\"p\",\"isLocalProcess\":false}}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a process event ended the run");
 put_two(conn, "{\"seq\":4,\"type\":\"event\",\"event\":\"exited\","
               "\"body\":{\"exitCode\":0}}",
         "{\"seq\":5,\"type\":\"event\",\"event\":\"terminated\"}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "the end was told before the adapter could send no more");
 seq = expect_request(conn, &rd, "disconnect");
 put_msg(conn, "{\"seq\":6,\"type\":\"event\",\"event\":\"output\","
               "\"body\":{\"category\":\"stdout\",\"output\":\"late\\n\"}}");
 answer_plain(buf, sizeof buf, seq, "disconnect", 1);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING ||
       e_dap_ended(s), "the output was not read");
 while (!e_dap_ended(s))
  CHECK(pump_when_readable(s) != E_DAP_RUN_STOPPED, "a stop at the end");
 CHECK(!strcmp(told_order, "output end"),
       "the host must be told the output, then the end");
 end_session(s, conn, lfd, &rd);
}

/* Process numbers the fake `process` events name; never signalled here. */
#define PID_ATTACHED  4242
#define PID_REMOTE    4243
#define PID_LAUNCHED  4244

/* Send one `process` event and pump it. */
static void process_event(int conn, e_dap_session *s, const char *body)
{
 char buf[ADAPTER_BUF];

 snprintf(buf, sizeof buf,
          "{\"seq\":3,\"type\":\"event\",\"event\":\"process\",\"body\":%s}",
          body);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a process event ended the run");
}

/* Quit may end only the program the session started on this machine: a
 * process the adapter attached to is the user's own and outlives the
 * session, a remote one is not this machine's, and once the program has
 * ended its number may be another process's. */
static void test_only_a_launched_local_program_is_named(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_program_mark(s).pid == 0, "a program was named before any event");
 snprintf(buf, sizeof buf, "{\"name\":\"p\",\"systemProcessId\":%d,"
          "\"isLocalProcess\":true,\"startMethod\":\"attach\"}", PID_ATTACHED);
 process_event(conn, s, buf);
 CHECK(e_dap_program_mark(s).pid == 0, "an attached process was taken as the program");
 snprintf(buf, sizeof buf, "{\"name\":\"p\",\"systemProcessId\":%d,"
          "\"isLocalProcess\":false,\"startMethod\":\"launch\"}", PID_REMOTE);
 process_event(conn, s, buf);
 CHECK(e_dap_program_mark(s).pid == 0, "a remote process was taken as the program");
 snprintf(buf, sizeof buf, "{\"name\":\"p\",\"systemProcessId\":%d,"
          "\"isLocalProcess\":true,\"startMethod\":\"launch\"}", PID_LAUNCHED);
 process_event(conn, s, buf);
 CHECK(e_dap_program_mark(s).pid == PID_LAUNCHED, "the launched program was not named");
 put_msg(conn, "{\"seq\":4,\"type\":\"event\",\"event\":\"terminated\"}");
 adapter_answers_the_end(conn, &rd, s, &r);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "pump did not answer ENDED");
 CHECK(e_dap_program_mark(s).pid == 0, "an ended program is still named");
 end_session(s, conn, lfd, &rd);
}

/* Send one `output` event of @category carrying @text (JSON text: the
   caller escapes it), and pump it as the editor's loop does. */
static void output_event(int conn, e_dap_session *s, const char *category,
                         const char *text)
{
 char buf[ADAPTER_BUF];

 snprintf(buf, sizeof buf,
          "{\"seq\":3,\"type\":\"event\",\"event\":\"output\","
          "\"body\":{\"category\":\"%s\",\"output\":\"%s\"}}", category, text);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "an output event ended the run");
}

/* An adapter says its own words under the program's categories while it
 * starts (gdb's banner and its pending mark, dlv's word for the build it
 * began), and names the debuggee when it starts it.  That event, not the
 * first stop, tells the two apart, so what a program prints on its way to
 * its first breakpoint reaches the user, and the adapter's start-up words
 * stay out.  The adapters' order was measured on the wire: gdb, lldb-dap and
 * dlv all send the event after their own words and before the program's. */
static void test_program_output_starts_at_the_process_event(void)
{
 char body[ADAPTER_BUF / 4];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 output_event(conn, s, "stdout", "banner\\n");
 CHECK(r.out[0] == '\0', "an adapter's own word, sent before it said the "
                         "debuggee runs, was taken for the program's");
 snprintf(body, sizeof body,
          "{\"name\":\"p\",\"systemProcessId\":%d,"
          "\"isLocalProcess\":true,\"startMethod\":\"launch\"}", PID_LAUNCHED);
 process_event(conn, s, body);
 output_event(conn, s, "stdout", "early\\n");
 CHECK(strstr(r.out, "early") != NULL, "what a program printed before its "
                                       "first stop was dropped");
 output_event(conn, s, "console", "chatter\\n");
 CHECK(strstr(r.out, "chatter") == NULL, "an adapter's word under its own "
                                         "category was taken for output");
 end_session(s, conn, lfd, &rd);
}

/* A program with a terminal of its own writes there: what such an adapter
 * says under "stdout" is its own and stays out, and what it says under
 * "stderr" still reaches the user. */
static void test_a_program_with_a_terminal_keeps_the_adapters_stdout_out(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_program_terminal(s, "/dev/pts/none");
 process_event(conn, s, "{\"name\":\"p\",\"isLocalProcess\":false}");
 output_event(conn, s, "stdout", "own word\\n");
 CHECK(strstr(r.out, "own word") == NULL, "an adapter's own word was shown "
                                          "as the program's");
 output_event(conn, s, "stderr", "warning\\n");
 CHECK(strstr(r.out, "warning") != NULL, "what the adapter said under stderr "
                                         "was dropped");
 end_session(s, conn, lfd, &rd);
}

/* gdb's session, its program ended with no terminal: the engine asks gdb to
   end the program's last line. Return: the question's seq. */
static int end_of_a_gdb_program(int conn, e_dap_reader *rd, e_dap_session *s)
{
 e_dap_set_exit_query(s, "p $_exitsignal");
 process_event(conn, s, "{\"name\":\"p\",\"isLocalProcess\":false}");
 put_msg(conn, "{\"seq\":4,\"type\":\"event\",\"event\":\"terminated\"}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "the end was told before the last line was asked for");
 return expect_request(conn, rd, "evaluate");
}

/* The mark gdb writes brings the last text with it: the host gets the text
 * without the mark, and only then is the adapter disconnected.
 * @scenario SC-debug-05 */
static void test_the_last_line_comes_before_the_disconnect(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 seq = end_of_a_gdb_program(conn, &rd, s);
 answer_plain(buf, sizeof buf, seq, "evaluate", 1);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the answer ended the run");
 put_msg(conn, "{\"seq\":6,\"type\":\"event\",\"event\":\"output\","
               "\"body\":{\"category\":\"stdout\","
               "\"output\":\"tail\\u001e\\u001f\\n\"}}");
 adapter_answers_the_end(conn, &rd, s, &r);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "pump did not answer ENDED");
 CHECK(!strcmp(r.out, "tail"), "the last text, and it alone, must be shown");
 end_session(s, conn, lfd, &rd);
}

/* A gdb that cannot run the question (no Python in it) holds nothing up. */
static void test_a_refused_last_line_question_ends_the_program(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 seq = end_of_a_gdb_program(conn, &rd, s);
 answer_plain(buf, sizeof buf, seq, "evaluate", 0);
 put_msg(conn, buf);
 adapter_answers_the_end(conn, &rd, s, &r);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "pump did not answer ENDED");
 end_session(s, conn, lfd, &rd);
}

/* A gdb session with no terminal for its program, stopped at line 6; the
   engine has asked gdb to end the program's line.  Return: the session, the
   question's seq in *@asked. */
static e_dap_session *gdb_stopped_session(const e_dap_host *host, int *conn,
                                          int *lfd, e_dap_reader *rd, int *asked)
{
 e_dap_session *s = ready_session(host, conn, lfd, rd);

 if (!s)
  return NULL;
 e_dap_set_exit_query(s, "p $_exitsignal");
 CHECK(stop_at(*conn, rd, s, 6, "breakpoint", 1) == E_DAP_RUN_STOPPED,
       "the stop was not told before the line was asked for");
 *asked = request_within(*conn, rd, PUMP_WAIT_MS, "evaluate");
 return s;
}

/* A gdb that never answers the question at a stop holds nothing: the stop is
 * told, no key waits for it, the program is stepped, and it is not asked
 * again while the question is out.
 * @scenario SC-debug-05 */
static void test_an_unanswered_line_question_holds_no_key(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, asked = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = gdb_stopped_session(&host, &conn, &lfd, &rd, &asked);
 if (!s)
  return;
 CHECK(r.stops == 1, "the stop was not shown at once");
 CHECK(!e_dap_answers_owed(s) && !e_dap_requests_pending(s),
       "the question holds the keys");
 resume(conn, &rd, s, "next");
 CHECK(stop_at(conn, &rd, s, 9, "step", 1) == E_DAP_RUN_STOPPED,
       "the step did not end");
 resume(conn, &rd, s, "next");
 end_session(s, conn, lfd, &rd);
}

/* A program with a terminal of its own is never asked about. */
static void test_a_program_with_a_terminal_is_never_asked_for_its_line(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_exit_query(s, "p $_exitsignal");
 e_dap_set_program_terminal(s, "/dev/pts/none");
 CHECK(stop_at(conn, &rd, s, 6, "breakpoint", 1) == E_DAP_RUN_STOPPED,
       "the stop was not reached");
 resume(conn, &rd, s, "next");     /* the next request is the step */
 end_session(s, conn, lfd, &rd);
}

/* One "stdout" event of gdb's, and what the host is given of it. */
static void gdb_writes(int conn, e_dap_session *s, struct seen *r,
                       const char *json_text)
{
 char buf[ADAPTER_BUF];

 r->out[0] = '\0';
 snprintf(buf, sizeof buf,
          "{\"seq\":9,\"type\":\"event\",\"event\":\"output\",\"body\":"
          "{\"category\":\"stdout\",\"output\":\"%s\"}}", json_text);
 put_msg(conn, buf);
 pump_when_readable(s);
}

/* A breakpoint list of one, at @line of p.c, sent and answered with @id. */
static void mark_set(int conn, e_dap_reader *rd, e_dap_session *s, int line,
                     int id, int verified)
{
 char buf[ADAPTER_BUF];
 int lines[1];
 int seq;

 lines[0] = line;
 CHECK(e_dap_set_file_breakpoints_async(s, "/xwpe-test-none/p.c", lines, 1) == 0,
       "setBreakpoints refused");
 seq = expect_request(conn, rd, "setBreakpoints");
 snprintf(buf, sizeof buf,
          "{\"seq\":8,\"type\":\"response\",\"request_seq\":%d,"
          "\"command\":\"setBreakpoints\",\"success\":true,\"body\":"
          "{\"breakpoints\":[{\"id\":%d,\"verified\":%s,\"line\":%d,"
          "\"instructionReference\":\"0x1189\"}]}}",
          seq, id, verified ? "true" : "false", line);
 put_msg(conn, buf);
 pump_when_readable(s);
}

/* Is what the program wrote, @text as JSON has it, given to the host whole? */
static int gdb_passes_on(int conn, e_dap_session *s, struct seen *r,
                         const char *json_text, const char *text)
{
 gdb_writes(conn, s, r, json_text);
 return !strcmp(r->out, text);
}

#define MARK_AT_8  "Breakpoint 2 at 0x1189: file p.c, line 8."

/* A line of the program that has gdb's shape is its own while no answer has
 * given a number whose word is still to come, and when the number, the file
 * or the line is not the answer's.
 * @scenario SC-debug-05 */
static void test_a_programs_line_shaped_as_gdbs_word_is_shown(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, asked = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = gdb_stopped_session(&host, &conn, &lfd, &rd, &asked);
 if (!s)
  return;
 CHECK(gdb_passes_on(conn, s, &r, MARK_AT_8 "\\n", MARK_AT_8 "\n"),
       "a whole line was swallowed with no request due");
 CHECK(gdb_passes_on(conn, s, &r, "see " MARK_AT_8 "\\n", "see " MARK_AT_8 "\n"),
       "a line was cut with no request due");
 mark_set(conn, &rd, s, 8, 2, 1);
 CHECK(gdb_passes_on(conn, s, &r, "Breakpoint 7 at 0x10: file p.c, line 8.\\n",
                     "Breakpoint 7 at 0x10: file p.c, line 8.\n"),
       "another number was taken for gdb's");
 CHECK(gdb_passes_on(conn, s, &r, "Breakpoint 2 at 0x10: file x.c, line 8.\\n",
                     "Breakpoint 2 at 0x10: file x.c, line 8.\n"),
       "another file was taken for gdb's");
 CHECK(gdb_passes_on(conn, s, &r, "Breakpoint 2 at 0x10: file p.c, line 9.\\n",
                     "Breakpoint 2 at 0x10: file p.c, line 9.\n"),
       "another line was taken for gdb's");
 CHECK(gdb_passes_on(conn, s, &r, "Breakpoint 2 at 0x10: mine\\n",
                     "Breakpoint 2 at 0x10: mine\n"),
       "a line with no place was taken for gdb's");
 CHECK(gdb_passes_on(conn, s, &r, "Breakpoint 2 at 0xaaa5: file p.c, line 8.\\n",
                     "Breakpoint 2 at 0xaaa5: file p.c, line 8.\n"),
       "another address was taken for gdb's");
 end_session(s, conn, lfd, &rd);
}

/* With no terminal the program's unfinished line and gdb's word for a mark it
 * set share one pipe and come as one line: the program's text is shown, gdb's
 * word is not, once for each number an answer gave.
 * @scenario SC-debug-05 */
static void test_gdbs_word_glued_to_an_unfinished_line_is_cut_off(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, asked = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = gdb_stopped_session(&host, &conn, &lfd, &rd, &asked);
 if (!s)
  return;
 mark_set(conn, &rd, s, 8, 2, 1);
 CHECK(gdb_passes_on(conn, s, &r, "start" MARK_AT_8 "\\n", "start"),
       "gdb's word for a mark it set is glued on");
 CHECK(gdb_passes_on(conn, s, &r, MARK_AT_8 "\\n", MARK_AT_8 "\n"),
       "the same number was taken twice");
 mark_set(conn, &rd, s, 9, 3, 0);
 CHECK(gdb_passes_on(conn, s, &r, "name? "
                     "Breakpoint 3 (-source /xwpe-test-none/p.c -line 9) pending.\\n",
                     "name? "), "gdb's word for a pending mark is glued on");
 CHECK(gdb_passes_on(conn, s, &r, "age? \\u26a0\\ufe0f No compiled code for "
                     "line 9 in file p.c.\\n", "age? "),
       "gdb's word for a line with no code is glued on");
 end_session(s, conn, lfd, &rd);
}

/* The same word for a mark set while the program runs on.
 * @scenario SC-debug-05 */
static void test_gdbs_word_for_a_mark_set_while_it_runs_is_not_shown(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, asked = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = gdb_stopped_session(&host, &conn, &lfd, &rd, &asked);
 if (!s)
  return;
 resume(conn, &rd, s, "continue");
 mark_set(conn, &rd, s, 8, 2, 1);
 CHECK(gdb_passes_on(conn, s, &r, "start" MARK_AT_8 "\\n", "start"),
       "gdb's word came through while the program runs");
 end_session(s, conn, lfd, &rd);
}

/* A number whose word never came is dropped once the line asked for after its
 * answer is back: gdb wrote before that, or not at all.  A NUL byte in what
 * the program wrote neither cuts it short nor hides that line's mark.
 * @scenario SC-debug-05 */
static void test_a_word_that_never_came_is_not_waited_for_for_ever(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 char buf[ADAPTER_BUF];
 int conn = -1, lfd = -1, asked = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = gdb_stopped_session(&host, &conn, &lfd, &rd, &asked);
 if (!s)
  return;
 answer_plain(buf, sizeof buf, asked, "evaluate", 1);
 put_msg(conn, buf);
 pump_when_readable(s);
 CHECK(gdb_passes_on(conn, s, &r, "x\\u0000name? \\u001e\\u001f\\n", "xname? "),
       "a NUL byte cut the program's text and its mark");
 mark_set(conn, &rd, s, 8, 2, 1);
 resume(conn, &rd, s, "next");
 CHECK(stop_at(conn, &rd, s, 9, "step", 1) == E_DAP_RUN_STOPPED,
       "the step did not end");
 (void)expect_request(conn, &rd, "evaluate");
 gdb_writes(conn, s, &r, "\\u001e\\u001f\\n");
 CHECK(gdb_passes_on(conn, s, &r, MARK_AT_8 "\\n", MARK_AT_8 "\n"),
       "a number stayed due past the line asked for after it");
 end_session(s, conn, lfd, &rd);
}

#define LONG_LINE_BYTES  1000000
#define LONG_LINE_CPU_S  3           /* a pass per byte of it takes over ten */
#define LONG_LINE_PUMPS  100000

static size_t long_line_given;

static void count_output(const char *text, void *ud)
{
 (void)ud;
 long_line_given += strlen(text);
}

/* One output event of LONG_LINE_BYTES, written by a child so that the engine
   can read it while it is written. */
static pid_t write_long_line(int conn)
{
 static const char head[] = "{\"seq\":9,\"type\":\"event\",\"event\":\"output\","
                            "\"body\":{\"category\":\"stdout\",\"output\":\"";
 static const char tail[] = "\\n\"}}";
 size_t body = strlen(head) + LONG_LINE_BYTES + strlen(tail);
 size_t at, sent = 0;
 char *msg = malloc(body + 64);
 ssize_t n;
 pid_t pid;

 if (!msg)
  return -1;
 at = (size_t)sprintf(msg, "Content-Length: %zu\r\n\r\n%s", body, head);
 memset(msg + at, 'x', LONG_LINE_BYTES);
 strcpy(msg + at + LONG_LINE_BYTES, tail);
 at += LONG_LINE_BYTES + strlen(tail);
 pid = fork();
 if (pid == 0)
 {
  while (sent < at && (n = write(conn, msg + sent, at - sent)) > 0)
   sent += (size_t)n;
  _exit(sent == at ? 0 : 1);
 }
 free(msg);
 return pid;
}

/* A long line of the program costs no more than its length while a word of
 * gdb's is due.
 * @scenario SC-debug-05 */
static void test_a_long_line_is_searched_once(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 clock_t before;
 pid_t writer;
 int conn = -1, lfd = -1, asked = -1, i;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 host.on_output = count_output;
 long_line_given = 0;
 s = gdb_stopped_session(&host, &conn, &lfd, &rd, &asked);
 if (!s)
  return;
 mark_set(conn, &rd, s, 8, 2, 1);
 before = clock();
 writer = write_long_line(conn);
 CHECK(writer > 0, "the long line was not written");
 for (i = 0; writer > 0 && !long_line_given && i < LONG_LINE_PUMPS; i++)
  pump_when_readable(s);
 CHECK(long_line_given == LONG_LINE_BYTES + 1, "the long line did not come whole");
 CHECK(clock() - before < (clock_t)LONG_LINE_CPU_S * CLOCKS_PER_SEC,
       "a long line cost far more than its length");
 end_session(s, conn, lfd, &rd);
 if (writer > 0 && late_writers_n < LATE_WRITERS_MAX)
  late_writers[late_writers_n++] = writer;
 wait_for_late_writers();
}

/* gdb writes that word while the stop is still being located.
 * @scenario SC-debug-05 */
static void test_gdbs_word_before_the_stop_is_located_is_not_shown(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_exit_query(s, "p $_exitsignal");
 e_dap_forward_output(s);       /* the program has run since its start */
 stopped_event(buf, sizeof buf, "step", 1);
 put_msg(conn, buf);
 pump_when_readable(s);
 (void)expect_request(conn, &rd, "stackTrace");
 mark_set(conn, &rd, s, 8, 2, 1);
 CHECK(gdb_passes_on(conn, s, &r, "start" MARK_AT_8 "\\n", "start"),
       "gdb's word came through before the place did");
 end_session(s, conn, lfd, &rd);
}

#define NOTHING_SENT_MS 200     /* a look for a request that must not come */

/* A mark still out from a stop is not taken for the end's: the disconnect
 * waits for the mark asked at the end.
 * @scenario SC-debug-05 */
static void test_the_end_waits_for_its_own_line_mark(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, at_stop = -1, at_end;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = gdb_stopped_session(&host, &conn, &lfd, &rd, &at_stop);
 if (!s)
  return;
 resume(conn, &rd, s, "continue");
 put_msg(conn, "{\"seq\":4,\"type\":\"event\",\"event\":\"terminated\"}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the end was told at once");
 at_end = request_within(conn, &rd, PUMP_WAIT_MS, "evaluate");
 answer_plain(buf, sizeof buf, at_stop, "evaluate", 1);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the answer ended the run");
 put_msg(conn, "{\"seq\":6,\"type\":\"event\",\"event\":\"output\","
               "\"body\":{\"category\":\"stdout\","
               "\"output\":\"name? \\u001e\\u001f\\n\"}}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the first mark ended the run");
 CHECK(!sent_within(conn, &rd, NOTHING_SENT_MS),
       "disconnected before the end's own mark");
 answer_plain(buf, sizeof buf, at_end, "evaluate", 1);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the answer ended the run");
 put_msg(conn, "{\"seq\":7,\"type\":\"event\",\"event\":\"output\","
               "\"body\":{\"category\":\"stdout\","
               "\"output\":\"bye\\u001e\\u001f\\n\"}}");
 adapter_answers_the_end(conn, &rd, s, &r);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "pump did not answer ENDED");
 CHECK(!strcmp(r.out, "name? bye"), "both texts, without their marks");
 end_session(s, conn, lfd, &rd);
}

/* The breakpoint answer of TEST_FILE lines 6 (pending) and 9 (verified). */
static void answer_breakpoints_pending(char *dst, size_t sz, int seq)
{
 answer_body(dst, sz, seq, "setBreakpoints",
             "{\"breakpoints\":[{\"id\":1,\"verified\":false,"
             "\"reason\":\"pending\"},{\"id\":2,\"verified\":true,"
             "\"line\":9}]}");
}

/* A session stopped at line 6, reached through the pump. */
static e_dap_session *stopped_session(const e_dap_host *host, int *conn,
                                      int *lfd, e_dap_reader *rd)
{
 e_dap_session *s = ready_session(host, conn, lfd, rd);

 if (!s)
  return NULL;
 CHECK(stop_at(*conn, rd, s, 6, "breakpoint", 1) == E_DAP_RUN_STOPPED,
       "the first stop was not reached");
 return s;
}

/* @scenario SC-debug-08 */
static void test_late_breakpoints_during_stack_trace(void)
{
 static const int lines[] = { 6, 9 };
 char a1[ADAPTER_BUF / 2], a2[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_frame frames[BP_SEEN_MAX];
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 2) == 0,
       "async setBreakpoints refused at a stop");
 seq = expect_request(conn, &rd, "setBreakpoints");
 CHECK(r.bp_calls == 0, "breakpoints told before the adapter answered");
 /* The answer comes while the Stack window's stackTrace is waited for. */
 answer_breakpoints_pending(a1, sizeof a1, seq);
 answer_stack(a2, sizeof a2, seq + 1, 6);
 put_two(conn, a1, a2);
 CHECK(e_dap_stack_trace(s, frames, BP_SEEN_MAX) == 2,
       "stackTrace lost its own answer");
 m = take_request(conn, &rd, "stackTrace");
 CHECK(req_seq(m) == seq + 1, "stackTrace was not the next request");
 if (m)
  json_object_put(m);
 CHECK(r.bp_calls == 1, "the late setBreakpoints answer was dropped");
 CHECK(r.bp_n == 2 && r.bp_line[0] == 6 && r.bp_line[1] == 9,
       "the answer did not name the lines asked for");
 CHECK(!r.bp_verified[0] && r.bp_verified[1], "verified flags wrong");
 CHECK(!strcmp(r.bp_msg[0], "pending"), "the pending reason was not given");
 CHECK(!strcmp(r.bp_file, TEST_FILE), "the answer did not name the file");
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-debug-07 */
/* The Scala adapter answers a breakpoint in a comment with "verified":false
   and an empty "message", no "reason": the user is told the debugger gave
   none, so the hollow mark is not left unexplained. */
static void test_a_breakpoint_not_taken_with_no_words_says_so(void)
{
 static const int lines[] = { 6 };
 char a1[ADAPTER_BUF / 2], a2[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_frame frames[BP_SEEN_MAX];
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 1) == 0,
       "async setBreakpoints refused at a stop");
 seq = expect_request(conn, &rd, "setBreakpoints");
 answer_body(a1, sizeof a1, seq, "setBreakpoints",
             "{\"breakpoints\":[{\"id\":1,\"verified\":false,"
             "\"line\":6,\"message\":\"\"}]}");
 answer_stack(a2, sizeof a2, seq + 1, 6);
 put_two(conn, a1, a2);
 CHECK(e_dap_stack_trace(s, frames, BP_SEEN_MAX) == 2,
       "stackTrace lost its own answer");
 m = take_request(conn, &rd, "stackTrace");
 if (m)
  json_object_put(m);
 CHECK(r.bp_calls == 1 && !r.bp_verified[0], "the answer was not told");
 CHECK(!strcmp(r.bp_msg[0], "the debugger gave no reason"),
       "an answer with no words was told with none");
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-path-debug-08 */
/* The source path of a frame is a path, kept at its own length: one of 1100
   bytes (over the 1023 the frame's array held) comes back whole from the Stack
   window's stackTrace, not as the prefix of itself that names another file. */
#define LONG_FRAME_PATH_BYTES 1100
static void test_frame_path_longer_than_1023_is_kept_whole(void)
{
 static const int lines[] = { 6, 9 };
 char a1[ADAPTER_BUF / 2], a2[ADAPTER_BUF], body[ADAPTER_BUF - 256];
 char path[LONG_FRAME_PATH_BYTES + 1];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_frame frames[BP_SEEN_MAX];
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1, seq, i;

 path[0] = '/';
 for (i = 1; i < LONG_FRAME_PATH_BYTES; i++)
  path[i] = 'p';
 path[LONG_FRAME_PATH_BYTES] = '\0';
 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 2) == 0,
       "async setBreakpoints refused at a stop");
 seq = expect_request(conn, &rd, "setBreakpoints");
 answer_breakpoints_pending(a1, sizeof a1, seq);
 snprintf(body, sizeof body,
          "{\"stackFrames\":[{\"id\":7,\"name\":\"main\",\"line\":6,"
          "\"source\":{\"path\":\"%s\"}},"
          "{\"id\":8,\"name\":\"outer\",\"line\":3,"
          "\"source\":{\"path\":\"" TEST_FILE "\"}}]}", path);
 answer_body(a2, sizeof a2, seq + 1, "stackTrace", body);
 put_two(conn, a1, a2);
 memset(frames, 0, sizeof frames);
 CHECK(e_dap_stack_trace(s, frames, BP_SEEN_MAX) == 2,
       "stackTrace lost its own answer");
 CHECK(!strcmp(frames[0].path, path),
       "a frame's path of 1100 bytes was not kept whole");
 CHECK(!strcmp(frames[1].path, TEST_FILE), "the short path was changed");
 m = take_request(conn, &rd, "stackTrace");
 if (m)
  json_object_put(m);
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-debug-12 */
static void test_events_during_evaluate_are_delivered(void)
{
 static const int lines[] = { 6, 9 };
 char buf[ADAPTER_BUF], ev[ADAPTER_BUF / 4];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 char *val;
 int conn = -1, lfd = -1, seq;
 size_t n;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 2) == 0,
       "async setBreakpoints refused");
 seq = expect_request(conn, &rd, "setBreakpoints");
 answer_breakpoints_pending(buf, sizeof buf, seq);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "an answer at a stop is no stop");
 CHECK(r.bp_calls == 1, "setBreakpoints answer not told at a stop");
 /* gdb: output, then the pending breakpoint turns verified (the event names
    only its id), then the watch's value. */
 n = frame(buf, "{\"seq\":3,\"type\":\"event\",\"event\":\"output\","
                "\"body\":{\"category\":\"stdout\",\"output\":\"during\"}}");
 n += frame(buf + n, "{\"seq\":4,\"type\":\"event\",\"event\":\"breakpoint\","
                     "\"body\":{\"reason\":\"changed\",\"breakpoint\":"
                     "{\"id\":1,\"verified\":true}}}");
 answer_body(ev, sizeof ev, seq + 1, "evaluate", "{\"result\":\"42\"}");
 n += frame(buf + n, ev);
 put(conn, buf, n);
 val = e_dap_evaluate(s, "x");
 CHECK(val && !strcmp(val, "42"), "evaluate lost its answer");
 free(val);
 CHECK(strstr(r.out, "during") != NULL, "output during a wait was lost");
 CHECK(r.bp_calls == 2, "the breakpoint event during a wait was lost");
 CHECK(r.bp_n == 1 && r.bp_line[0] == 6 && r.bp_verified[0],
       "the event did not turn line 6 verified");
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-debug-08 */
static void test_late_breakpoints_during_the_stops_location(void)
{
 static const int lines[] = { 12 };
 char a1[ADAPTER_BUF / 2], a2[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, bseq, tseq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 1) == 0,
       "async setBreakpoints refused while running");
 bseq = expect_request(conn, &rd, "setBreakpoints");
 stopped_event(a1, sizeof a1, "breakpoint", 1);
 put_msg(conn, a1);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "stop told before located");
 tseq = expect_request(conn, &rd, "stackTrace");
 answer_stack(a1, sizeof a1, tseq, 12);
 answer_body(a2, sizeof a2, bseq, "setBreakpoints",
             "{\"breakpoints\":[{\"id\":5,\"verified\":true,\"line\":12}]}");
 put_two(conn, a1, a2);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED, "the stop was not told");
 CHECK(r.line == 12, "the stop was not at line 12");
 CHECK(r.bp_calls == 1 && r.bp_n == 1 && r.bp_line[0] == 12 &&
       r.bp_verified[0], "the answer after the stop's location was lost");
 end_session(s, conn, lfd, &rd);
}

/* Write a stop, the continue answer after it and the stop's location, then
   the end, before e_dap_step reads any of it. */
static void put_stop_before_resume_answer(int conn, int resume_seq, int line)
{
 char buf[ADAPTER_BUF], m[ADAPTER_BUF / 2];
 size_t n;

 stopped_event(m, sizeof m, "breakpoint", 1);
 n = frame(buf, m);
 answer_plain(m, sizeof m, resume_seq, "continue", 1);
 n += frame(buf + n, m);
 answer_stack(m, sizeof m, resume_seq + 1, line);
 n += frame(buf + n, m);
 n += frame(buf + n, "{\"seq\":9,\"type\":\"event\",\"event\":\"terminated\"}");
 /* The engine asks `disconnect` at the end: the third request after the
    continue (the stack of the stop is the second). */
 answer_plain(m, sizeof m, resume_seq + 2, "disconnect", 1);
 n += frame(buf + n, m);
 put(conn, buf, n);
}

/* dlv sends a stop before its answer to the request that caused it.
   @scenario SC-debug-05 */
static void test_stop_before_the_resume_answer_is_the_stop(void)
{
 char buf[ADAPTER_BUF], m[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;
 size_t n;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 /* The first stop, through the synchronous API. */
 stopped_event(m, sizeof m, "breakpoint", 1);
 n = frame(buf, m);
 put(conn, buf, n);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "stop told before located");
 seq = expect_request(conn, &rd, "stackTrace");
 answer_stack(buf, sizeof buf, seq, 6);
 put_msg(conn, buf);
 CHECK(e_dap_run_to_first_stop(s) == 0 && r.line == 6, "first stop lost");
 put_stop_before_resume_answer(conn, seq + 1, 12);
 e_dap_step(s, "continue");
 CHECK(r.stops == 2 && r.line == 12,
       "a stop that came before the continue answer was lost");
 CHECK(r.ended && e_dap_ended(s),
       "the end read after the stop was left queued by e_dap_step");
 end_session(s, conn, lfd, &rd);
}

/* Pause the running program and take the stop the adapter sends for it.
   Returns the pump's answer to the stop's location. */
static int pause_and_stop(int conn, e_dap_reader *rd, e_dap_session *s,
                          const char *stop_body, int answer_first,
                          int *thread_asked)
{
 char a1[ADAPTER_BUF / 2], a2[ADAPTER_BUF / 2];
 struct json_object *m;
 int pseq;

 CHECK(e_dap_pause(s) == 0, "pause refused while running");
 pseq = expect_request(conn, rd, "pause");
 answer_plain(a1, sizeof a1, pseq, "pause", 1);
 if (answer_first)
  put_two(conn, a1, stop_body);
 else
  put_msg(conn, stop_body);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "pause stop told unlocated");
 m = take_request(conn, rd, "stackTrace");
 *thread_asked = arg_int(m, "threadId");
 answer_stack(a2, sizeof a2, req_seq(m), 20);
 if (m)
  json_object_put(m);
 if (answer_first)
  put_msg(conn, a2);
 else
  put_two(conn, a1, a2);
 return pump_when_readable(s);
}

/* The adapter answers the Pause that is out, with @success. */
static void answer_the_pause(int conn, e_dap_reader *rd, e_dap_session *s, int success)
{
 char buf[ADAPTER_BUF];
 int seq = expect_request(conn, rd, "pause");

 answer_plain(buf, sizeof buf, seq, "pause", success);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a pause's answer is no stop");
}

/* A Pause that stopped nothing is asked for again, answered or refused; one
   the adapter has not answered is not, and none is after the stop. */
static void test_a_pause_that_stopped_nothing_is_asked_again(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(stop_at(conn, &rd, s, 6, "breakpoint", 3) == E_DAP_RUN_STOPPED, "first stop");
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_pause_pending(s) == 0, "a Pause nobody asked for is waited for");
 CHECK(e_dap_pause_lost_again(s) == -1, "a Pause nobody asked for was sent");
 CHECK(e_dap_pause(s) == 0, "pause refused while running");
 CHECK(e_dap_pause_pending(s) == E_DAP_PAUSE_UNANSWERED, "the Pause just sent");
 CHECK(e_dap_pause_lost_again(s) == -1, "repeated to an adapter that has not answered");
 answer_the_pause(conn, &rd, s, 1);
 CHECK(e_dap_pause_pending(s) == E_DAP_PAUSE_LOST, "answered, and the program runs");
 CHECK(e_dap_pause_lost_again(s) == 0, "a lost Pause was not sent again");
 answer_the_pause(conn, &rd, s, 0);
 CHECK(e_dap_pause_pending(s) == E_DAP_PAUSE_LOST, "refused: he still waits");
 CHECK(e_dap_pause_lost_again(s) == 0, "a refused Pause was not sent again");
 answer_the_pause(conn, &rd, s, 1);
 CHECK(stop_at(conn, &rd, s, 9, "exception", 3) == E_DAP_RUN_STOPPED, "the Pause's stop");
 CHECK(!strcmp(r.reason, "pause"), "the stop of a Pause sent again is the Pause's");
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_pause_pending(s) == 0, "waited for after its stop");
 CHECK(e_dap_pause_lost_again(s) == -1, "sent again after its stop");
 end_session(s, conn, lfd, &rd);
}

/* A Pause that met a breakpoint on its way: the first stop after it, and no
   later one, may be its interrupt.  After a stop the adapter calls a pause
   none is left. */
static void test_a_pause_that_met_a_breakpoint_may_come_in_the_next_run(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(stop_at(conn, &rd, s, 6, "breakpoint", 3) == E_DAP_RUN_STOPPED, "first stop");
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_pause(s) == 0, "pause refused while running");
 answer_the_pause(conn, &rd, s, 1);
 CHECK(stop_at(conn, &rd, s, 9, "breakpoint", 3) == E_DAP_RUN_STOPPED, "the program's own stop");
 CHECK(!e_dap_stop_may_be_an_old_pause(s), "the stop the Pause met is no old Pause");
 resume(conn, &rd, s, "continue");
 CHECK(stop_at(conn, &rd, s, 9, "signal", 3) == E_DAP_RUN_STOPPED, "the interrupt");
 CHECK(e_dap_stop_may_be_an_old_pause(s), "the interrupt is not known for the old Pause's");
 resume(conn, &rd, s, "continue");
 CHECK(stop_at(conn, &rd, s, 9, "signal", 3) == E_DAP_RUN_STOPPED, "a signal of the program");
 CHECK(!e_dap_stop_may_be_an_old_pause(s), "a later signal is the program's own");
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_pause(s) == 0, "pause refused while running");
 answer_the_pause(conn, &rd, s, 1);
 CHECK(stop_at(conn, &rd, s, 9, "pause", 3) == E_DAP_RUN_STOPPED, "the Pause's stop");
 resume(conn, &rd, s, "continue");
 CHECK(stop_at(conn, &rd, s, 9, "signal", 3) == E_DAP_RUN_STOPPED, "a signal of the program");
 CHECK(!e_dap_stop_may_be_an_old_pause(s), "the Pause's own stop used it up");
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-debug-05 */
static void test_pause_stop_whatever_its_reason(void)
{
 char ev[ADAPTER_BUF / 2], buf[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, thread = 0, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(stop_at(conn, &rd, s, 6, "breakpoint", 3) == E_DAP_RUN_STOPPED,
       "first stop");
 /* lldb-dap: the pause stops with reason "exception" (SIGSTOP). */
 resume(conn, &rd, s, "continue");
 snprintf(ev, sizeof ev, "{\"seq\":3,\"type\":\"event\",\"event\":"
          "\"stopped\",\"body\":{\"reason\":\"exception\",\"description\":"
          "\"signal SIGSTOP\",\"threadId\":3}}");
 CHECK(pause_and_stop(conn, &rd, s, ev, 1, &thread) == E_DAP_RUN_STOPPED,
       "the pause stop was not told");
 CHECK(!strcmp(r.reason, "pause"), "an exception stop after pause not pause");
 /* dlv: reason pause, no threadId, before the pause answer. */
 resume(conn, &rd, s, "continue");
 stopped_event(ev, sizeof ev, "pause", -1);
 CHECK(pause_and_stop(conn, &rd, s, ev, 0, &thread) == E_DAP_RUN_STOPPED,
       "dlv's pause stop was not told");
 CHECK(!strcmp(r.reason, "pause"), "dlv's pause stop not pause");
 CHECK(thread == 3, "a stop without threadId lost the stopped thread");
 /* A refused pause is forgotten: the next stop keeps its own reason. */
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_pause(s) == 0, "pause refused while running");
 seq = expect_request(conn, &rd, "pause");
 answer_plain(buf, sizeof buf, seq, "pause", 0);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a refused pause is no stop");
 CHECK(stop_at(conn, &rd, s, 9, "breakpoint", 3) == E_DAP_RUN_STOPPED,
       "the stop after a refused pause");
 CHECK(!strcmp(r.reason, "breakpoint"), "a refused pause still renamed");
 /* dlv halted the program for a breakpoint list just as it reached one. */
 resume(conn, &rd, s, "continue");
 CHECK(stop_at(conn, &rd, s, 12, "pause", 3) == E_DAP_RUN_STOPPED,
       "a stop called pause that nobody asked for was not told");
 CHECK(!strcmp(r.reason, "breakpoint"), "a pause nobody asked for told as his");
 end_session(s, conn, lfd, &rd);
}

/* What the way out's evaluate requests are answered with. */
#define OUT_SP     "0x00007fffffffd0a0"
#define OUT_PC     "0x000055555555d0a0"
#define OUT_CALLER 72
#define OUT_HERE   71
#define OUT_WHEN   "$sp >= " OUT_SP
/* A function put into its caller has both.  With $sp alone a function that
   keeps nothing on the stack looks like one on arm64; with $pc alone one that
   calls itself does, as soon as a deeper call has returned into it. */
#define OUT_SHARED "$sp == " OUT_SP " && $pc == " OUT_PC

#define OUT_ASK_WAIT_MS 2000

/* The engine's next request on a way out, or NULL (a CHECK failure) when it
   sends none. */
static struct json_object *take_out_request(int fd, e_dap_reader *rd,
                                            const char *command)
{
 if (!request_came(fd, rd, OUT_ASK_WAIT_MS, command))
  return NULL;
 return take_request(fd, rd, command);
}

/* The engine's next request is an evaluate of @what in frame @frame: answer
   it with @result. */
static void answer_evaluate(int conn, e_dap_reader *rd, e_dap_session *s,
                            int frame, const char *what, const char *result)
{
 char body[ADAPTER_BUF / 4], buf[ADAPTER_BUF / 2];
 struct json_object *m = take_out_request(conn, rd, "evaluate"), *a = NULL;
 const char *said;

 if (!m)
  return;
 json_object_object_get_ex(m, "arguments", &a);
 said = str_field(a, "expression");
 CHECK(said && !strcmp(said, what), what);
 CHECK(arg_int(m, "frameId") == frame, "asked in another frame");
 snprintf(body, sizeof body, "{\"result\":\"%s\",\"variablesReference\":0}", result);
 answer_body(buf, sizeof buf, req_seq(m), "evaluate", body);
 json_object_put(m);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the way out is not going");
}

/* The engine's next request sets one instruction breakpoint at OUT_PC, under
   @when, or for every call that gets there when @when is NULL.  Returns its
   seq. */
static int expect_out_break(int conn, e_dap_reader *rd, const char *when)
{
 struct json_object *m = take_out_request(conn, rd, "setInstructionBreakpoints");
 struct json_object *a = NULL, *list = NULL, *bp = NULL;
 const char *at = NULL, *cond = NULL;
 int seq = m ? req_seq(m) : -1;

 if (m && json_object_object_get_ex(m, "arguments", &a) &&
     json_object_object_get_ex(a, "breakpoints", &list))
  bp = json_object_array_get_idx(list, 0);
 if (bp)
 {
  at = str_field(bp, "instructionReference");
  cond = str_field(bp, "condition");
 }
 CHECK(at && !strcmp(at, OUT_PC), "not the caller's instruction");
 if (when)
  CHECK(cond && !strcmp(cond, when), "the breakpoint would stop in a deeper call");
 else
  CHECK(bp && !cond, "a deeper call would not stop for the Pause");
 if (m)
  json_object_put(m);
 return seq;
}

/* A way out under lldb-dap, up to the answer whether the function is a part
   of its caller. */
static e_dap_session *way_out_session(const e_dap_host *host, int *conn, int *lfd,
                                      e_dap_reader *rd, const char *shared)
{
 e_dap_session *s = stopped_session(host, conn, lfd, rd);

 if (!s)
  return NULL;
 e_dap_set_lldb(s);
 CHECK(e_dap_run_out_to(s, OUT_CALLER, OUT_HERE) == 0, "a way out at a stop refused");
 answer_evaluate(*conn, rd, s, OUT_CALLER, "$sp", OUT_SP);
 answer_evaluate(*conn, rd, s, OUT_CALLER, "$pc", OUT_PC);
 answer_evaluate(*conn, rd, s, OUT_HERE, OUT_SHARED, shared);
 return s;
}

/* A Pause while lldb passes deeper calls by itself: the breakpoint loses its
   condition before the pause goes out, so the next such call stops.  A pause
   the adapter refuses gives the condition back: the way out ends where it was
   to end.
   @scenario SC-debug-181 */
static void test_pause_on_a_way_out_stops_at_the_next_call(void)
{
 char buf[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = way_out_session(&host, &conn, &lfd, &rd, "false");
 if (!s)
  return;
 seq = expect_out_break(conn, &rd, OUT_WHEN);
 answer_body(buf, sizeof buf, seq, "setInstructionBreakpoints",
             "{\"breakpoints\":[{\"id\":4,\"verified\":true}]}");
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the way out is not going");
 request_within(conn, &rd, OUT_ASK_WAIT_MS, "continue");
 CHECK(e_dap_pause(s) == 0, "pause refused on a way out");
 expect_out_break(conn, &rd, NULL);
 seq = request_within(conn, &rd, OUT_ASK_WAIT_MS, "pause");
 answer_plain(buf, sizeof buf, seq, "pause", 0);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a refused pause is no stop");
 expect_out_break(conn, &rd, OUT_WHEN);
 end_session(s, conn, lfd, &rd);
}

/* A function put into its caller is left by the adapter's own step.
   @scenario SC-debug-181 */
static void test_a_function_in_its_caller_is_left_by_the_adapters_step(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = way_out_session(&host, &conn, &lfd, &rd, "true");
 if (!s)
  return;
 request_within(conn, &rd, OUT_ASK_WAIT_MS, "stepOut");
 end_session(s, conn, lfd, &rd);
}

#define REQUEST_WAIT_MS 2000

/* lldb-dap's stopped event: one per thread, those beside the focus marked. */
static void lldb_stopped(char *dst, size_t sz, const char *reason, int thread,
                         int beside)
{
 snprintf(dst, sz, "{\"seq\":1,\"type\":\"event\",\"event\":\"stopped\","
          "\"body\":{\"reason\":\"%s\",\"threadId\":%d,"
          "\"preserveFocusHint\":%s}}", reason, thread, bool_text(beside));
}

/* The stackTrace request the engine sent before this call, or NULL when it
   sent none (the caller frees it).  A look at the socket cannot say "none":
   the loopback of FreeBSD and NetBSD delivers a moment after write()
   returned.  So the engine is made to send a breakpoint list behind it: the
   wire keeps the order, and what came before the list is all there was. */
static struct json_object *stack_asked_by_now(int conn, e_dap_reader *rd,
                                              e_dap_session *s)
{
 static const int lines[2] = { 9, 17 };      /* those of set_hit_breakpoints: none is taken off */
 struct json_object *m, *asked = NULL;

 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 2) == 0,
       "async setBreakpoints refused");
 m = next_request(conn, rd);
 if (m && str_field(m, "command") && !strcmp(str_field(m, "command"), "stackTrace"))
 {
  asked = m;
  m = next_request(conn, rd);
 }
 CHECK(m && str_field(m, "command") && !strcmp(str_field(m, "command"), "setBreakpoints"),
       "the breakpoint list did not come next");
 if (m)
  json_object_put(m);
 return asked;
}

/* The two events of one stop, a pump each, then the location of the thread
   asked last.  Returns that thread, or -1 when no stack was asked. */
static int stop_of_two(int conn, e_dap_reader *rd, e_dap_session *s,
                       const char *first, const char *second, int line)
{
 char buf[ADAPTER_BUF];
 struct json_object *m;
 int thread, seq;

 put_msg(conn, first);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a stop told unlocated");
 m = take_request(conn, rd, "stackTrace");
 if (!m)
  return -1;
 thread = arg_int(m, "threadId");
 seq = req_seq(m);
 json_object_put(m);
 put_msg(conn, second);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a stop told unlocated");
 m = stack_asked_by_now(conn, rd, s);
 if (m)                                      /* the second event took its place */
 {
  thread = arg_int(m, "threadId");
  seq = req_seq(m);
  json_object_put(m);
 }
 answer_stack(buf, sizeof buf, seq, line);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED, "the stop was not told");
 return thread;
}

/* A thread's `stopped` event at a breakpoint, as lldb-dap sends it. */
static void lldb_hit(char *dst, size_t sz, int thread, int beside, int id)
{
 snprintf(dst, sz, "{\"seq\":1,\"type\":\"event\",\"event\":\"stopped\","
          "\"body\":{\"reason\":\"breakpoint\",\"threadId\":%d,"
          "\"preserveFocusHint\":%s,\"hitBreakpointIds\":[%d]}}",
          thread, bool_text(beside), id);
}

/* The user's two breakpoints, ids 1 (line 9) and 2 (line 17); with
   @first_gone only the second is left. */
static void set_hit_breakpoints(int conn, e_dap_reader *rd, e_dap_session *s,
                                int first_gone)
{
 static const int lines[2] = { 9, 17 };
 char buf[ADAPTER_BUF];
 int seq;

 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines + first_gone,
                                        2 - first_gone) == 0,
       "async setBreakpoints refused");
 seq = expect_request(conn, rd, "setBreakpoints");
 answer_body(buf, sizeof buf, seq, "setBreakpoints", first_gone
             ? "{\"breakpoints\":[{\"id\":2,\"verified\":true,\"line\":17}]}"
             : "{\"breakpoints\":[{\"id\":1,\"verified\":true,\"line\":9},"
               "{\"id\":2,\"verified\":true,\"line\":17}]}");
 put_msg(conn, buf);
 (void)pump_when_readable(s);
 CHECK(!e_dap_running(s), "the list ran the program");
}

/* Run at a stop where a hit is still to be shown: nothing goes on, the stack
   of @thread is asked and told as a breakpoint.  Returns 1 when it was. */
static int run_shows_kept_hit(int conn, e_dap_reader *rd, e_dap_session *s,
                              const struct seen *r, int thread)
{
 char buf[ADAPTER_BUF];
 struct json_object *m;
 int seq;

 CHECK(e_dap_resume(s, "continue") == 0, "Run at a stop refused");
 m = take_request(conn, rd, "stackTrace");
 if (!m || strcmp(str_field(m, "command"), "stackTrace"))
 {
  if (m)
   json_object_put(m);
  return 0;
 }
 CHECK(arg_int(m, "threadId") == thread, "the wrong thread's hit was shown");
 seq = req_seq(m);
 json_object_put(m);
 answer_stack(buf, sizeof buf, seq, 9);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED, "the kept hit was not told");
 CHECK(!strcmp(r->reason, "breakpoint"), "it was not told as a breakpoint");
 CHECK(e_dap_thread(s) == thread, "a step would go to the thread not shown");
 return 1;
}

/* Two threads come to breakpoints in one stop: the one not shown is shown by
   the next Run, also after a step, and not once its breakpoint is gone.
   @scenario SC-debug-05 */
static void test_lldb_second_hit_of_a_stop_is_shown_by_the_next_run(void)
{
 char one[ADAPTER_BUF / 4], two[ADAPTER_BUF / 4];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_lldb(s);
 set_hit_breakpoints(conn, &rd, s, 0);
 resume(conn, &rd, s, "continue");
 lldb_hit(one, sizeof one, 1, 0, 1);
 lldb_hit(two, sizeof two, 2, 1, 2);
 CHECK(stop_of_two(conn, &rd, s, one, two, 17) == 2, "the first of the two");
 CHECK(run_shows_kept_hit(conn, &rd, s, &r, 1),
       "Run went on past a hit never shown");
 resume(conn, &rd, s, "next");                    /* shown once: a step goes on */
 lldb_stopped(one, sizeof one, "step", 1, 0);
 lldb_hit(two, sizeof two, 2, 1, 2);
 CHECK(stop_of_two(conn, &rd, s, one, two, 10) == 1, "the step left its thread");
 resume(conn, &rd, s, "continue");                /* told again, not shown again */
 lldb_hit(one, sizeof one, 1, 0, 1);
 lldb_hit(two, sizeof two, 2, 1, 2);
 CHECK(stop_of_two(conn, &rd, s, one, two, 17) == 2, "the next two");
 set_hit_breakpoints(conn, &rd, s, 1);            /* thread 1's mark is taken off */
 resume(conn, &rd, s, "continue");
 end_session(s, conn, lfd, &rd);
}

/* A thread told at another breakpoint than the one it stood at has come to
   it: that is a new hit.
   @scenario SC-debug-05 */
static void test_lldb_another_breakpoint_of_a_thread_is_a_new_hit(void)
{
 char one[ADAPTER_BUF / 4], two[ADAPTER_BUF / 4];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_lldb(s);
 set_hit_breakpoints(conn, &rd, s, 0);
 resume(conn, &rd, s, "continue");
 lldb_hit(one, sizeof one, 2, 0, 2);
 lldb_hit(two, sizeof two, 1, 1, 1);
 CHECK(stop_of_two(conn, &rd, s, one, two, 9) == 1, "the first stop of two");
 CHECK(run_shows_kept_hit(conn, &rd, s, &r, 2), "Run went on past a hit never shown");
 resume(conn, &rd, s, "next");
 lldb_stopped(one, sizeof one, "step", 2, 0);
 lldb_hit(two, sizeof two, 1, 1, 2);               /* gone from 1 to 2 */
 CHECK(stop_of_two(conn, &rd, s, one, two, 17) == 1,
       "a hit at another breakpoint was dropped as an old one");
 end_session(s, conn, lfd, &rd);
}

/* lldb keeps a step a breakpoint cut short and ends it during the next Run:
   that end is no stop of the Run, which goes on.
   @scenario SC-debug-181 */
static void test_lldb_run_goes_on_past_the_end_of_a_cut_step(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq, stops;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_lldb(s);
 resume(conn, &rd, s, "stepOut");
 CHECK(stop_at(conn, &rd, s, 2, "breakpoint", 1) == E_DAP_RUN_STOPPED,
       "the breakpoint on the way");
 resume(conn, &rd, s, "continue");
 stops = r.stops;
 stopped_event(buf, sizeof buf, "step", 1);
 put_msg(conn, buf);
 (void)pump_when_readable(s);
 seq = expect_request(conn, &rd, "stackTrace");
 answer_stack(buf, sizeof buf, seq, 13);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "Run stopped where no breakpoint is");
 CHECK(r.stops == stops, "the step's end was told as a stop");
 if (r.stops == stops)
 {
  seq = expect_request(conn, &rd, "continue");
  answer_plain(buf, sizeof buf, seq, "continue", 1);
  put_msg(conn, buf);
  (void)pump_when_readable(s);
 }
 end_session(s, conn, lfd, &rd);
}

/* A stopped lldb session with the user's two breakpoints, at the first of
   them in thread 1. */
static e_dap_session *lldb_session(const e_dap_host *host, int *conn, int *lfd,
                                   e_dap_reader *rd)
{
 e_dap_session *s = stopped_session(host, conn, lfd, rd);

 if (!s)
  return NULL;
 e_dap_set_lldb(s);
 set_hit_breakpoints(*conn, rd, s, 0);
 return s;
}

/* The adapter tells @event and has the stack of it asked: that request's seq. */
static int stack_asked_for(int conn, e_dap_reader *rd, e_dap_session *s,
                           const char *event)
{
 put_msg(conn, event);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a stop told unlocated");
 return expect_request(conn, rd, "stackTrace");
}

/* The adapter ends an old step in thread 1: @answer the stack, and the
   program is to be sent on without a stop told.  Returns 1 when it was. */
static int old_step_is_passed(int conn, e_dap_reader *rd, e_dap_session *s,
                              const struct seen *r)
{
 char buf[ADAPTER_BUF];
 int seq, stops = r->stops;

 lldb_stopped(buf, sizeof buf, "step", 1, 0);
 seq = stack_asked_for(conn, rd, s, buf);
 answer_stack(buf, sizeof buf, seq, 13);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the end of an old step was told as a stop");
 if (r->stops != stops)
  return 0;
 seq = expect_request(conn, rd, "continue");
 answer_plain(buf, sizeof buf, seq, "continue", 1);
 put_msg(conn, buf);
 (void)pump_when_readable(s);
 return 1;
}

/* The user steps thread 2 while thread 1 still has a step a breakpoint cut
   short: that one's end is passed, also twice, and the step's own is shown.
   @scenario SC-debug-181 */
static void test_lldb_step_goes_on_past_another_threads_old_step(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = lldb_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 resume(conn, &rd, s, "next");
 CHECK(stop_at(conn, &rd, s, 17, "breakpoint", 2) == E_DAP_RUN_STOPPED, "the breakpoint on the way");
 resume(conn, &rd, s, "next");
 if (old_step_is_passed(conn, &rd, s, &r) && old_step_is_passed(conn, &rd, s, &r))
 {
  CHECK(stop_at(conn, &rd, s, 18, "step", 2) == E_DAP_RUN_STOPPED, "his own step never ended");
  CHECK(e_dap_thread(s) == 2 && r.line == 18, "his step's end was not shown");
 }
 end_session(s, conn, lfd, &rd);
}

/* His own step ends in the same stop as another thread's old one, which the
   adapter puts in focus: his is shown.
   @scenario SC-debug-181 */
static void test_lldb_own_step_beside_an_old_one_is_shown(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = lldb_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 resume(conn, &rd, s, "next");
 CHECK(stop_at(conn, &rd, s, 17, "breakpoint", 2) == E_DAP_RUN_STOPPED, "the breakpoint on the way");
 resume(conn, &rd, s, "next");
 lldb_stopped(buf, sizeof buf, "step", 1, 0);
 seq = stack_asked_for(conn, &rd, s, buf);
 lldb_stopped(buf, sizeof buf, "step", 2, 1);
 put_msg(conn, buf);
 (void)pump_when_readable(s);
 answer_stack(buf, sizeof buf, seq, 13);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the end of an old step was told as a stop");
 if (e_dap_running(s))
 {
  m = take_request(conn, &rd, "stackTrace");
  CHECK(m && arg_int(m, "threadId") == 2, "his thread was not looked at");
  answer_stack(buf, sizeof buf, m ? req_seq(m) : 0, 18);
  if (m)
   json_object_put(m);
  put_msg(conn, buf);
  CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED && r.line == 18, "his step's end was not shown");
 }
 end_session(s, conn, lfd, &rd);
}

/* Pause as the end of an old step is looked at: that place is the Pause's,
   and the program does not run on.
   @scenario SC-debug-172 */
static void test_lldb_pause_at_the_end_of_an_old_step_is_kept(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = lldb_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 resume(conn, &rd, s, "next");
 CHECK(stop_at(conn, &rd, s, 17, "breakpoint", 2) == E_DAP_RUN_STOPPED, "the breakpoint on the way");
 resume(conn, &rd, s, "continue");
 lldb_stopped(buf, sizeof buf, "step", 1, 0);
 seq = stack_asked_for(conn, &rd, s, buf);
 CHECK(e_dap_pause(s) == 0, "Pause refused while the program is to go on");
 answer_stack(buf, sizeof buf, seq, 13);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED, "the program ran on after Pause");
 CHECK(!strcmp(r.reason, "pause"), "the stop was not told as the Pause's");
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_pause_again(s) == 0, "the second question for a Pause refused");
 (void)expect_request(conn, &rd, "pause");
 CHECK(stop_at(conn, &rd, s, 13, "step", 1) == E_DAP_RUN_STOPPED,
       "the program ran on past a Pause asked again");
 CHECK(!strcmp(r.reason, "pause"), "the stop was not told as the Pause's");
 end_session(s, conn, lfd, &rd);
}

/* Finish lets every thread run, as Run does: a hit not shown yet comes first.
   @scenario SC-debug-181 */
static void test_lldb_finish_shows_a_kept_hit_first(void)
{
 char one[ADAPTER_BUF / 4], two[ADAPTER_BUF / 4], buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1, out, seq;

 for (out = 0; out < 2; out++)
 {
  e_dap_reader_init(&rd);
  seen_host(&host, &r);
  s = lldb_session(&host, &conn, &lfd, &rd);
  if (!s)
   return;
  resume(conn, &rd, s, "continue");
  lldb_hit(one, sizeof one, 1, 0, 1);
  lldb_hit(two, sizeof two, 2, 1, 2);
  CHECK(stop_of_two(conn, &rd, s, one, two, 17) == 2, "the first of the two");
  CHECK((out ? e_dap_run_out_to(s, OUT_CALLER, OUT_HERE) : e_dap_resume(s, "stepOut")) == 0,
        "Finish at a stop refused");
  m = take_request(conn, &rd, "stackTrace");
  CHECK(m && arg_int(m, "threadId") == 1, "Finish ran on past a hit never shown");
  seq = m ? req_seq(m) : 0;
  if (m)
   json_object_put(m);
  answer_stack(buf, sizeof buf, seq, 9);
  put_msg(conn, buf);
  (void)pump_when_readable(s);
  CHECK(!strcmp(r.reason, "breakpoint") && e_dap_thread(s) == 1, "the kept hit was not told");
  end_session(s, conn, lfd, &rd);
 }
}

/* An lldb session at a stop of two hits: thread 2's is shown (line 17),
   thread 1's, at the breakpoints @ids (1 is line 9), is kept. */
static e_dap_session *kept_hit_session(const e_dap_host *host, int *conn, int *lfd,
                                       e_dap_reader *rd, const char *ids)
{
 char one[ADAPTER_BUF / 4], two[ADAPTER_BUF / 4];
 e_dap_session *s = lldb_session(host, conn, lfd, rd);

 if (!s)
  return NULL;
 resume(*conn, rd, s, "continue");
 snprintf(one, sizeof one, "{\"seq\":1,\"type\":\"event\",\"event\":\"stopped\","
          "\"body\":{\"reason\":\"breakpoint\",\"threadId\":1,"
          "\"hitBreakpointIds\":[%s]}}", ids);
 lldb_hit(two, sizeof two, 2, 1, 2);
 CHECK(stop_of_two(*conn, rd, s, one, two, 17) == 2, "the first of the two");
 return s;
}

/* The command @verb at a stop: does the engine ask for thread 1's stack, and
   send the program nowhere?  Answers it, so the kept hit is told. */
static int shows_thread_one(int conn, e_dap_reader *rd, e_dap_session *s,
                            const char *verb)
{
 char buf[ADAPTER_BUF];
 struct json_object *m;
 int seq, asked;

 CHECK(e_dap_resume(s, verb) == 0, "a command at a stop refused");
 m = next_request(conn, rd);
 asked = m && !strcmp(str_field(m, "command"), "stackTrace") && arg_int(m, "threadId") == 1;
 seq = m ? req_seq(m) : 0;
 if (m)
  json_object_put(m);
 if (!asked)
  return 0;
 answer_stack(buf, sizeof buf, seq, 9);
 put_msg(conn, buf);
 return pump_when_readable(s) == E_DAP_RUN_STOPPED;
}

/* F8 and F7 let the other threads run over a call: a hit not shown yet comes
   first, and the same key then steps.
   @scenario SC-debug-181 */
static void test_lldb_a_step_shows_a_kept_hit_first(void)
{
 static const char *const verbs[] = { "next", "stepIn" };
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;
 size_t i;

 for (i = 0; i < sizeof verbs / sizeof verbs[0]; i++)
 {
  e_dap_reader_init(&rd);
  seen_host(&host, &r);
  s = kept_hit_session(&host, &conn, &lfd, &rd, "1");
  if (!s)
   return;
  if (shows_thread_one(conn, &rd, s, verbs[i]))
  {
   CHECK(!strcmp(r.reason, "breakpoint") && e_dap_thread(s) == 1, "the kept hit was not told");
   resume(conn, &rd, s, verbs[i]);
  }
  else
   CHECK(0, "a step ran on past a hit never shown");
  end_session(s, conn, lfd, &rd);
 }
}

/* Tell the adapter the file's breakpoints; it has not answered yet. */
static void send_marks(int conn, e_dap_reader *rd, e_dap_session *s,
                       const int *lines, int n)
{
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, n) == 0,
       "async setBreakpoints refused");
 (void)expect_request(conn, rd, "setBreakpoints");
}

/* Run pressed right after a breakpoint was changed: a hit on the one taken off
   does not stop him, though the adapter has not answered; one taken off and
   set again is still shown, and so is one behind four others.
   @scenario SC-debug-05 */
static void test_lldb_a_kept_hit_follows_the_users_marks(void)
{
 static const int both[] = { 9, 17 };
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = kept_hit_session(&host, &conn, &lfd, &rd, "1");
 if (!s)
  return;
 send_marks(conn, &rd, s, both + 1, 1);
 CHECK(!shows_thread_one(conn, &rd, s, "continue"), "stopped at a breakpoint he took off");
 end_session(s, conn, lfd, &rd);
 e_dap_reader_init(&rd);
 s = kept_hit_session(&host, &conn, &lfd, &rd, "1");
 if (!s)
  return;
 set_hit_breakpoints(conn, &rd, s, 1);
 send_marks(conn, &rd, s, both, 2);
 CHECK(shows_thread_one(conn, &rd, s, "continue"), "the hit of a breakpoint set again was passed by");
 end_session(s, conn, lfd, &rd);
 e_dap_reader_init(&rd);
 s = kept_hit_session(&host, &conn, &lfd, &rd, "31,32,33,34,1");
 if (!s)
  return;
 CHECK(shows_thread_one(conn, &rd, s, "continue"), "the hit of a fifth breakpoint was passed by");
 end_session(s, conn, lfd, &rd);
}

/* A step has ended before, and the adapter then refuses Run: that is told, and
   not taken for the end of an old step and sent again without end.
   @scenario SC-debug-181 */
static void test_lldb_a_refused_run_after_a_step_is_told(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = lldb_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 resume(conn, &rd, s, "next");
 CHECK(stop_at(conn, &rd, s, 10, "step", 1) == E_DAP_RUN_STOPPED, "the step's end");
 CHECK(e_dap_resume(s, "continue") == 0, "Run at a stop refused");
 seq = expect_request(conn, &rd, "continue");
 answer_plain(buf, sizeof buf, seq, "continue", 0);
 seq = stack_asked_for(conn, &rd, s, buf);
 answer_stack(buf, sizeof buf, seq, 10);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED, "a refused Run was sent again");
 end_session(s, conn, lfd, &rd);
}

/* The adapter calls the program's first stop a step's end: he made no step
   yet, so it is no old one and is shown.
   @scenario SC-debug-181 */
static void test_lldb_a_first_stop_called_a_step_is_told(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_lldb(s);
 CHECK(stop_at(conn, &rd, s, 6, "step", 1) == E_DAP_RUN_STOPPED, "the first stop was run past");
 end_session(s, conn, lfd, &rd);
}

/* Finish comes to its end in the stop where another thread's old step ends,
   which the adapter puts in focus: Finish's end is shown.
   @scenario SC-debug-181 */
static void test_lldb_finish_ending_beside_an_old_step_is_shown(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = lldb_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 resume(conn, &rd, s, "next");
 CHECK(stop_at(conn, &rd, s, 17, "breakpoint", 2) == E_DAP_RUN_STOPPED, "the breakpoint on the way");
 CHECK(e_dap_run_out_to(s, OUT_CALLER, OUT_HERE) == 0, "a way out at a stop refused");
 answer_evaluate(conn, &rd, s, OUT_CALLER, "$sp", OUT_SP);
 answer_evaluate(conn, &rd, s, OUT_CALLER, "$pc", OUT_PC);
 answer_evaluate(conn, &rd, s, OUT_HERE, OUT_SHARED, "false");
 seq = expect_out_break(conn, &rd, OUT_WHEN);
 answer_body(buf, sizeof buf, seq, "setInstructionBreakpoints",
             "{\"breakpoints\":[{\"id\":4,\"verified\":true}]}");
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the way out is not going");
 request_within(conn, &rd, OUT_ASK_WAIT_MS, "continue");
 lldb_stopped(buf, sizeof buf, "step", 1, 0);
 seq = stack_asked_for(conn, &rd, s, buf);
 lldb_stopped(buf, sizeof buf, "instruction breakpoint", 2, 1);
 put_msg(conn, buf);
 (void)pump_when_readable(s);
 answer_stack(buf, sizeof buf, seq, 13);
 put_msg(conn, buf);
 (void)pump_when_readable(s);
 m = next_request(conn, &rd);
 CHECK(m && !strcmp(str_field(m, "command"), "stackTrace") && arg_int(m, "threadId") == 2,
       "the program ran on from the end of Finish");
 if (m)
  json_object_put(m);
 end_session(s, conn, lfd, &rd);
}

#define MANY_THREADS 40

/* As many threads as one likes come to a breakpoint in one stop: Run shows
   each of them once.
   @scenario SC-debug-05 */
static void test_lldb_run_shows_the_hit_of_each_of_many_threads(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq, t;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = lldb_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 resume(conn, &rd, s, "continue");
 lldb_hit(buf, sizeof buf, 1, 0, 1);
 seq = stack_asked_for(conn, &rd, s, buf);
 for (t = 2; t <= MANY_THREADS; t++)
 {
  lldb_hit(buf, sizeof buf, t, 1, 1);
  put_msg(conn, buf);
  (void)pump_when_readable(s);
  if (t == 2)
   seq = expect_request(conn, &rd, "stackTrace");      /* the first beside the focus is shown */
 }
 answer_stack(buf, sizeof buf, seq, 9);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED && e_dap_thread(s) == 2, "the first of the many");
 for (t = 1; t <= MANY_THREADS; t++)
  if (t != 2 && !run_shows_kept_hit(conn, &rd, s, &r, t))
  {
   printf("FAIL: the hit of thread %d was never shown\n", t);
   failures++;
   break;
  }
 if (t > MANY_THREADS)
  resume(conn, &rd, s, "continue");
 end_session(s, conn, lfd, &rd);
}

/* A step or a continue under lldb that ends with two threads' events: which
   thread is shown.  The pairs are those lldb-dap sends. */
/* @scenario SC-debug-05 */
static void test_lldb_stop_of_two_threads(void)
{
 char one[ADAPTER_BUF / 4], two[ADAPTER_BUF / 4], a[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, pseq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_set_lldb(s);
 CHECK(stop_at(conn, &rd, s, 9, "breakpoint", 1) == E_DAP_RUN_STOPPED,
       "first stop");
 /* a step ends as another thread comes to a breakpoint */
 resume(conn, &rd, s, "next");
 lldb_stopped(one, sizeof one, "step", 1, 0);
 lldb_stopped(two, sizeof two, "breakpoint", 2, 1);
 CHECK(stop_of_two(conn, &rd, s, one, two, 17) == 2,
       "the breakpoint beside a step was not shown");
 CHECK(!strcmp(r.reason, "breakpoint"), "it was not told as a breakpoint");
 /* thread 2 still stands there as the step cut short in thread 1 ends: told
    again, not met again, and the step of thread 2 goes on to its own end */
 resume(conn, &rd, s, "next");
 pseq = stack_asked_for(conn, &rd, s, one);
 put_msg(conn, two);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "a stop told unlocated");
 CHECK(stack_asked_by_now(conn, &rd, s) == NULL,
       "a thread told again was taken for a new hit");
 answer_stack(a, sizeof a, pseq, 10);
 put_msg(conn, a);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the step cut short was shown");
 pseq = expect_request(conn, &rd, "continue");
 answer_plain(a, sizeof a, pseq, "continue", 1);
 put_msg(conn, a);
 (void)pump_when_readable(s);
 CHECK(stop_at(conn, &rd, s, 18, "step", 2) == E_DAP_RUN_STOPPED && r.line == 18,
       "the step of thread 2 was not shown");
 /* gone on from by Continue, the same thread's hit is a new one */
 resume(conn, &rd, s, "continue");
 lldb_stopped(one, sizeof one, "breakpoint", 1, 0);
 CHECK(stop_of_two(conn, &rd, s, one, two, 9) == 2,
       "a hit after Continue was taken for an old one");
 /* the breakpoint's event first: the focus event behind it is left */
 resume(conn, &rd, s, "continue");
 lldb_stopped(one, sizeof one, "breakpoint", 2, 1);
 lldb_stopped(two, sizeof two, "exception", 1, 0);
 CHECK(stop_of_two(conn, &rd, s, one, two, 9) == 2,
       "the focus event took the breakpoint's place");
 CHECK(e_dap_thread(s) == 2, "a step would go to the thread not shown");
 /* a Pause stops the program as another thread comes to a breakpoint */
 resume(conn, &rd, s, "continue");
 CHECK(e_dap_pause(s) == 0, "pause refused while running");
 pseq = expect_request(conn, &rd, "pause");
 answer_plain(a, sizeof a, pseq, "pause", 1);
 put_msg(conn, a);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "the answer is no stop");
 lldb_stopped(one, sizeof one, "exception", 1, 0);
 lldb_stopped(two, sizeof two, "breakpoint", 2, 1);
 CHECK(stop_of_two(conn, &rd, s, one, two, 9) == 2,
       "the breakpoint met with a Pause was dropped");
 end_session(s, conn, lfd, &rd);
}

/* A stop read in the same chunk as the start's last answer, before or
   after it, reaches the host without the adapter writing again.
   @scenario SC-debug-05 */
static void stop_with_the_starts_last_answer(int stop, const char *why)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, cd_seq = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = configuring_session(&host, &conn, &lfd, &rd, &cd_seq);
 if (!s)
  return;
 answer_configuration(s, conn, cd_seq, stop);
 /* The start already passed the stop on: its location was asked for. */
 seq = request_within(conn, &rd, REQUEST_WAIT_MS, "stackTrace");
 if (seq < 0)
  printf("  (%s)\n", why);
 /* The host's one pump after READY never blocks, readable or not. */
 CHECK(e_dap_run_pump(s) == E_DAP_RUN_GOING, "stop told before located");
 answer_stack(buf, sizeof buf, seq, 6);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED && r.line == 6,
       why);
 end_session(s, conn, lfd, &rd);
}

static void test_stop_read_with_the_starts_last_answer(void)
{
 stop_with_the_starts_last_answer(STOP_AFTER,
  "a stop read with the configurationDone answer was left queued");
 stop_with_the_starts_last_answer(STOP_BEFORE,
  "a stop before the configurationDone answer was not located");
}

/* An answer read together with the answer a synchronous call waited for
   is passed on before the call returns.
   @scenario SC-debug-08 */
static void test_answer_read_with_an_evaluate_answer(void)
{
 static const int lines[] = { 6, 9 };
 char a1[ADAPTER_BUF / 2], a2[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 char *val;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 2) == 0,
       "async setBreakpoints refused");
 seq = expect_request(conn, &rd, "setBreakpoints");
 answer_body(a1, sizeof a1, seq + 1, "evaluate", "{\"result\":\"42\"}");
 answer_breakpoints_pending(a2, sizeof a2, seq);
 put_two(conn, a1, a2);
 val = e_dap_evaluate(s, "x");
 CHECK(val && !strcmp(val, "42"), "evaluate lost its answer");
 free(val);
 CHECK(r.bp_calls == 1,
       "a setBreakpoints answer read after the evaluate answer was left "
       "queued");
 end_session(s, conn, lfd, &rd);
}

/* An adapter that refuses to continue leaves the program where it was;
   that is told as a stop there, not waited for.
   @scenario SC-debug-05 */
static void test_refused_continue_is_a_stop_where_it_was(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_resume(s, "continue") == 0, "resume at a stop refused");
 seq = expect_request(conn, &rd, "continue");
 snprintf(buf, sizeof buf,
          "{\"seq\":1,\"type\":\"response\",\"request_seq\":%d,"
          "\"command\":\"continue\",\"success\":false,"
          "\"message\":\"not stopped\"}", seq);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "refusal told unlocated");
 seq = request_within(conn, &rd, REQUEST_WAIT_MS, "stackTrace");
 answer_stack(buf, sizeof buf, seq, 6);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_STOPPED,
       "a refused continue was waited for as a run");
 CHECK(r.stops == 2 && r.line == 6 && !strcmp(r.reason, "refused"),
       "a refused continue was not told as a stop where it was");
 end_session(s, conn, lfd, &rd);
}

/**
 * transport_would_block - Make the session's transport blocking, so the
 * loop's writer refuses every request for it, as it does for an adapter
 * whose queue is full.
 */
static void transport_would_block(e_dap_session *s)
{
 int fd = e_dap_fd(s);

 fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
}

/* A request the adapter could not be given is never taken for one it got:
   the run does not start, the breakpoints are not waited for, nothing is
   left in the table.  @scenario SC-debug-78 */
static void test_a_request_the_adapter_cannot_take_is_not_sent(void)
{
 static const int lines[] = { 6 };
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 transport_would_block(s);
 CHECK(e_dap_resume(s, "continue") == -1,
       "a continue the adapter could not take was reported sent");
 CHECK(!e_dap_running(s), "the program counts as running on an unsent continue");
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 1) == -1,
       "breakpoints the adapter could not take were reported sent");
 CHECK(e_dap_pause(s) == -1, "a pause was sent to a stopped program");
 end_session(s, conn, lfd, &rd);
}

/* A watch is evaluated in the frame the stop was located in, not frame 0.
   @scenario SC-debug-10 */
static void test_evaluate_names_the_stopped_frame(void)
{
 static const int lines[] = { 6 };
 char a1[ADAPTER_BUF / 2], a2[ADAPTER_BUF / 2];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 struct json_object *m;
 char *val;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 1) == 0,
       "async setBreakpoints refused");
 seq = expect_request(conn, &rd, "setBreakpoints");
 answer_breakpoints_pending(a1, sizeof a1, seq);
 answer_body(a2, sizeof a2, seq + 1, "evaluate", "{\"result\":\"42\"}");
 put_two(conn, a1, a2);
 val = e_dap_evaluate(s, "x");
 free(val);
 m = take_request(conn, &rd, "evaluate");
 CHECK(arg_int(m, "frameId") == 7,
       "evaluate did not name the frame the stop was located in");
 if (m)
  json_object_put(m);
 end_session(s, conn, lfd, &rd);
}

/* The editor may pump at any time; before the adapter has answered
   anything, the pump must not wait for it.
   @scenario SC-debug-17 */
static void test_pump_before_the_start_is_ready_never_blocks(void)
{
 e_dap_reader rd;
 e_dap_session *s;
 int port = 0, lfd, conn;

 e_dap_reader_init(&rd);
 lfd = listen_local(&port);
 s = e_dap_start_tcp("127.0.0.1", port, "/tmp/p", NULL, NULL);
 conn = accept_engine(lfd);
 CHECK(s != NULL && conn >= 0, "loopback session not connected");
 if (!s || conn < 0)
  return;
 expect_request(conn, &rd, "initialize");   /* and never answered */
 /* A pump that blocked would leave the editor without keys: fail at once,
    naming the pump, then go back to the case's own guard. */
 test_watchdog_arm("test_pump_before_the_start_is_ready_never_blocks: "
                   "the run pump blocked before the start was ready",
                   PUMP_BLOCK_GUARD_S);
 CHECK(e_dap_run_pump(s) == E_DAP_RUN_GOING,
       "a pump with nothing to read did not answer GOING");
 test_watchdog_rearm_case();
 close(conn);
 e_dap_close(s);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* @scenario SC-debug-15 */
static void test_eof_in_the_middle_of_a_message_ends_the_pump(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;
 size_t n;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 n = frame(buf, "{\"seq\":3,\"type\":\"event\",\"event\":\"output\","
                "\"body\":{\"category\":\"stdout\",\"output\":\"half\"}}");
 put(conn, buf, n / 2);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "half a message ended the run");
 close(conn);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED,
       "the adapter's end in mid-message did not end the run");
 CHECK(e_dap_ended(s) && e_dap_fd(s) < 0,
       "an ended transport is still offered for watching");
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "a second pump read again");
 e_dap_close(s);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* @scenario SC-debug-18 */
static void test_disconnect_answered_through_the_pump(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_disconnect(s) == 0, "disconnect not sent while running");
 m = take_request(conn, &rd, "disconnect");
 CHECK(m && arg_int(m, "terminateDebuggee") == 1,
       "disconnect does not end the program");
 put_msg(conn, "{\"seq\":3,\"type\":\"event\",\"event\":\"output\","
               "\"body\":{\"category\":\"stdout\",\"output\":\"x\"}}");
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "quit done before its answer");
 answer_plain(buf, sizeof buf, req_seq(m), "disconnect", 1);
 if (m)
  json_object_put(m);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "the answered quit not ENDED");
 e_dap_close(s);
 CHECK(next_request(conn, &rd) == NULL, "close sent a second request");
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* A stop's location answered after Quit began is not a stop: Quit goes on
   waiting for its own answer instead of ending as if stopped.
   @scenario SC-debug-18 */
static void test_late_location_during_quit_does_not_stop_it(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 struct json_object *m;
 int conn = -1, lfd = -1, tseq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 stopped_event(buf, sizeof buf, "breakpoint", 1);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING, "stop told unlocated");
 tseq = expect_request(conn, &rd, "stackTrace");
 CHECK(e_dap_disconnect(s) == 0, "disconnect not sent while locating");
 m = take_request(conn, &rd, "disconnect");
 answer_stack(buf, sizeof buf, tseq, 6);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_GOING,
       "a late stackTrace answer ended Quit as a stop");
 CHECK(r.stops == 0, "a stop was told after Quit began");
 answer_plain(buf, sizeof buf, req_seq(m), "disconnect", 1);
 if (m)
  json_object_put(m);
 put_msg(conn, buf);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED, "the answered quit not ENDED");
 e_dap_close(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* ---- Quit against a real child: this program, playing an adapter ------- */

/* The fake adapter answers Quit's disconnect @mode's way; on a clean exit
   it leaves @marker behind. */
static void fake_reply(int seq, const char *command)
{
 char buf[ADAPTER_BUF], body[ADAPTER_BUF / 2];
 size_t n;

 answer_plain(body, sizeof body, seq, command, 1);
 n = frame(buf, body);
 if (write(STDOUT_FILENO, buf, n) != (ssize_t)n)
  _exit(2);
}

static void fake_mark(const char *marker)
{
 FILE *f = fopen(marker, "w");

 if (f)
  fclose(f);
}

static volatile sig_atomic_t fake_termed = 0;

static void fake_on_term(int sig)
{
 (void)sig;
 fake_termed = 1;
}

/* FAKE_TERM: never answer, close both pipes, and wait for SIGTERM; then
   clean up for a moment, leave the marker and exit.  An adapter killed
   without SIGTERM, or with no time after it, leaves no marker. */
static int fake_wait_for_term(const char *marker)
{
 sigset_t term, old;

 close(STDIN_FILENO);
 close(STDOUT_FILENO);
 sigemptyset(&term);
 sigaddset(&term, SIGTERM);
 sigprocmask(SIG_BLOCK, &term, &old);
 while (!fake_termed)
  sigsuspend(&old);
 test_sleep_ms(FAKE_TERM_CLEANUP_MS);
 fake_mark(marker);
 return 0;
}

/* FAKE_FLOOD: never answer Quit; write program output in big batches, so
   the pipe is never empty for the reader, until the engine kills it or the
   pipe is gone. */
#define FLOOD_BATCH (64 * 1024)
static int fake_flood(void)
{
 static char batch[FLOOD_BATCH];
 char one[ADAPTER_BUF];
 size_t n = frame(one, "{\"seq\":9,\"type\":\"event\",\"event\":\"output\","
                       "\"body\":{\"category\":\"stdout\","
                       "\"output\":\"flooding output line\\n\"}}");
 size_t len = 0;

 while (len + n <= sizeof batch)
 {
  memcpy(batch + len, one, n);
  len += n;
 }
 while (write(STDOUT_FILENO, batch, len) > 0)
  ;
 return 0;
}

static int fake_disconnect(const char *mode, int seq, const char *marker,
                           e_dap_reader *rd)
{
 struct json_object *m;

 if (!strcmp(mode, FAKE_SILENT))
  for (;;)
   pause();
 if (!strcmp(mode, FAKE_TERM))
 {
  e_dap_reader_free(rd);
  return fake_wait_for_term(marker);
 }
 if (!strcmp(mode, FAKE_FLOOD))
 {
  e_dap_reader_free(rd);
  return fake_flood();
 }
 if (!strcmp(mode, FAKE_EOF))
 {
  /* Never answers and ignores SIGTERM: only the end of its input ends it
     cleanly, the marker saying so. */
  while ((m = next_request(STDIN_FILENO, rd)) != NULL)
   json_object_put(m);
  e_dap_reader_free(rd);
  fake_mark(marker);
  return 0;
 }
 test_sleep_ms(FAKE_ANSWER_DELAY_MS);   /* an adapter that takes its time */
 fake_reply(seq, "disconnect");
 if (!strcmp(mode, FAKE_LINGER))
 {
  /* Answered, then both pipes closed, and it stays: only the owner's
     ladder (SIGKILL after the grace) ends it. */
  e_dap_reader_free(rd);
  close(STDIN_FILENO);
  close(STDOUT_FILENO);
  for (;;)
   pause();
 }
 while ((m = next_request(STDIN_FILENO, rd)) != NULL)
  json_object_put(m);
 e_dap_reader_free(rd);
 /* Like a real adapter, it cleans up for a moment after its input ends:
    a close that kills it as soon as it answered leaves no marker. */
 test_sleep_ms(FAKE_EXIT_DELAY_MS);
 fake_mark(marker);
 return 0;
}

/* A response with a body, written to the engine. */
static void fake_reply_body(int seq, const char *command, const char *body)
{
 char buf[ADAPTER_BUF], msg[ADAPTER_BUF / 2];
 size_t n;

 answer_body(msg, sizeof msg, seq, command, body);
 n = frame(buf, msg);
 if (write(STDOUT_FILENO, buf, n) != (ssize_t)n)
  _exit(2);
}

/* Reads the first request (initialize) and leaves with FAKE_LEAVE_STATUS
   without answering.  The holder variant first starts a process that keeps
   the adapter's stdout open, so the engine never reads an end of file: only
   the adapter's death can tell it. */
static int fake_leave(const char *mode, e_dap_reader *rd)
{
 struct json_object *m = next_request(STDIN_FILENO, rd);

 if (m)
  json_object_put(m);
 if (!strcmp(mode, FAKE_HOLDER) && fork() == 0)
 {
  test_lifetime_arm(FAKE_HOLDER_LIFETIME_S);
  for (;;)
   pause();
 }
 _exit(FAKE_LEAVE_STATUS);
}

/* Answers initialize, then does not read for FAKE_SLOW_READ_MS, so a request
   bigger than the pipe cannot go in whole meanwhile; then reads, answers
   evaluate with "ok" and ends with disconnect. */
static int fake_slow_reader(e_dap_reader *rd)
{
 struct json_object *m = next_request(STDIN_FILENO, rd);
 const char *cmd;

 if (!m)
  return 1;
 fake_reply(req_seq(m), "initialize");
 json_object_put(m);
 test_sleep_ms(FAKE_SLOW_READ_MS);
 while ((m = next_request(STDIN_FILENO, rd)) != NULL)
 {
  cmd = str_field(m, "command");
  if (cmd && !strcmp(cmd, "evaluate"))
   fake_reply_body(req_seq(m), cmd, "{\"result\":\"ok\"}");
  if (cmd && !strcmp(cmd, "disconnect"))
  {
   fake_reply(req_seq(m), cmd);
   json_object_put(m);
   break;
  }
  json_object_put(m);
 }
 e_dap_reader_free(rd);
 return 0;
}

/* Write one framed message of the fake's own. */
static void fake_event_say(const char *body)
{
 char buf[ADAPTER_BUF];
 size_t n = frame(buf, body);

 if (write(STDOUT_FILENO, buf, n) != (ssize_t)n)
  _exit(2);
}

/* A stdio adapter whose program ends at once: after configurationDone it
   names the process and says `exited` and `terminated`.  Asked to
   disconnect it answers; ENDWORDS then writes one more output, as gdb's
   output thread can after the answer, and ends (its output closes);
   ENDHANG never ends. */
static int fake_end_words(const char *mode, e_dap_reader *rd)
{
 struct json_object *m;
 const char *cmd;
 int seq;

 while ((m = next_request(STDIN_FILENO, rd)) != NULL)
 {
  cmd = str_field(m, "command");
  seq = req_seq(m);
  fake_reply(seq, cmd);
  if (!strcmp(cmd, "configurationDone"))
  {
   fake_event_say("{\"seq\":2,\"type\":\"event\",\"event\":\"process\","
            "\"body\":{\"name\":\"p\",\"isLocalProcess\":false}}");
   fake_event_say("{\"seq\":3,\"type\":\"event\",\"event\":\"exited\","
            "\"body\":{\"exitCode\":0}}");
   fake_event_say("{\"seq\":4,\"type\":\"event\",\"event\":\"terminated\"}");
  }
  if (!strcmp(cmd, "disconnect"))
  {
   json_object_put(m);
   break;
  }
  json_object_put(m);
 }
 if (!strcmp(mode, FAKE_ENDBURST) || !strcmp(mode, FAKE_ENDHOLD))
 {
  int i;

  if (!strcmp(mode, FAKE_ENDHOLD) && fork() == 0)
  {
   test_lifetime_arm(FAKE_HOLDER_LIFETIME_S);   /* keeps the pipe open */
   for (;;)
    pause();
  }
  for (i = 0; i < FAKE_BURST_OUTPUTS; i++)
   fake_event_say("{\"seq\":5,\"type\":\"event\",\"event\":\"output\","
            "\"body\":{\"category\":\"stdout\",\"output\":\"line\\n\"}}");
 }
 if (!strcmp(mode, FAKE_ENDWORDS) || !strcmp(mode, FAKE_ENDBURST) ||
     !strcmp(mode, FAKE_ENDHOLD))
 {
  fake_event_say("{\"seq\":5,\"type\":\"event\",\"event\":\"output\","
           "\"body\":{\"category\":\"stdout\",\"output\":\"late\\n\"}}");
  e_dap_reader_free(rd);
  if (!strcmp(mode, FAKE_ENDWORDS))
   return 0;
  _exit(0);
 }
 for (;;)
  pause();
}

/* Answers initialize, closes its output, and then exits with a status a
   moment later (CLOSEEXIT) or lives on (CLOSEHANG): its output closes
   before the report of its end. */
static int fake_close_output(const char *mode, e_dap_reader *rd)
{
 struct json_object *m = next_request(STDIN_FILENO, rd);

 if (m)
 {
  fake_reply(req_seq(m), "initialize");
  json_object_put(m);
 }
 close(STDOUT_FILENO);
 if (!strcmp(mode, FAKE_CLOSEEXIT))
 {
  test_sleep_ms(FAKE_CLOSE_EXIT_MS);
  _exit(FAKE_CLOSE_STATUS);
 }
 for (;;)
  pause();
}

/* Answers initialize, then reads nothing for FAKE_STALL_MS and closes its
   input, and stays.  A request that came before is out and unanswered; one
   that comes after meets a closed input. */
static int fake_stall_close(e_dap_reader *rd)
{
 struct json_object *m;
 const char *cmd;
 int seq;

 while ((m = next_request(STDIN_FILENO, rd)) != NULL)
 {
  cmd = str_field(m, "command");
  seq = req_seq(m);
  if (cmd && !strcmp(cmd, "initialize"))
  {
   fake_reply(seq, cmd);
   json_object_put(m);
   break;
  }
  json_object_put(m);
 }
 test_sleep_ms(FAKE_STALL_MS);
 close(STDIN_FILENO);
 for (;;)
  pause();
}

/* Answers initialize, then the first request after it, and closes its input
   at once.  What it did not read (a request bigger than a pipe) never will be. */
static int fake_answer_close(e_dap_reader *rd)
{
 struct json_object *m;
 int answered = 0;

 while ((m = next_request(STDIN_FILENO, rd)) != NULL)
 {
  const char *cmd = str_field(m, "command");

  fake_reply(req_seq(m), cmd);
  json_object_put(m);
  if (++answered == 2)
   break;
 }
 close(STDIN_FILENO);
 for (;;)
  pause();
}

/* Answers initialize and leaves at the next request, with a process left
   behind that keeps its stdout open: no end of file ever comes. */
static int fake_exit_hold(e_dap_reader *rd)
{
 struct json_object *m = next_request(STDIN_FILENO, rd);

 if (m)
 {
  fake_reply(req_seq(m), "initialize");
  json_object_put(m);
 }
 if (fork() == 0)
 {
  test_lifetime_arm(FAKE_HOLDER_LIFETIME_S);
  for (;;)
   pause();
 }
 m = next_request(STDIN_FILENO, rd);
 _exit(FAKE_LEAVE_STATUS);
}

static int fake_adapter(const char *mode, const char *marker)
{
 e_dap_reader rd;
 struct json_object *m;
 const char *cmd;
 int seq;

 test_lifetime_arm(FAKE_LIFETIME_S);   /* a child's own guard */
 if (!strcmp(mode, FAKE_SILENT) || !strcmp(mode, FAKE_EOF))
  signal(SIGTERM, SIG_IGN);
 if (!strcmp(mode, FAKE_TERM))
  signal(SIGTERM, fake_on_term);
 e_dap_reader_init(&rd);
 if (!strcmp(mode, FAKE_MUTE))
 {
  /* Reads every request, answers none, and keeps its stdout open until
     its input ends: no answer and no end of file for the engine. */
  while ((m = next_request(STDIN_FILENO, &rd)) != NULL)
   json_object_put(m);
  e_dap_reader_free(&rd);
  return 1;
 }
 if (!strcmp(mode, FAKE_CLOSEEXIT) || !strcmp(mode, FAKE_CLOSEHANG))
  return fake_close_output(mode, &rd);
 if (!strcmp(mode, FAKE_ENDWORDS) || !strcmp(mode, FAKE_ENDHANG) ||
     !strcmp(mode, FAKE_ENDBURST) || !strcmp(mode, FAKE_ENDHOLD))
  return fake_end_words(mode, &rd);
 if (!strcmp(mode, FAKE_DIE) || !strcmp(mode, FAKE_HOLDER))
  return fake_leave(mode, &rd);
 if (!strcmp(mode, FAKE_STALL_CLOSE))
  return fake_stall_close(&rd);
 if (!strcmp(mode, FAKE_ANSWER_CLOSE))
  return fake_answer_close(&rd);
 if (!strcmp(mode, FAKE_EXIT_HOLD))
  return fake_exit_hold(&rd);
 if (!strcmp(mode, FAKE_SLOWREAD))
  return fake_slow_reader(&rd);
 while ((m = next_request(STDIN_FILENO, &rd)) != NULL)
 {
  cmd = str_field(m, "command");
  seq = req_seq(m);
  if (cmd && !strcmp(cmd, "initialize"))
   fake_reply(seq, cmd);
  if (cmd && !strcmp(cmd, "disconnect"))
   break;
  json_object_put(m);
 }
 if (!m)
 {
  e_dap_reader_free(&rd);
  return 1;
 }
 json_object_put(m);
 return fake_disconnect(mode, seq, marker, &rd);
}

static long ms_now(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* Open a session on the fake adapter; NULL when it did not answer. */
static e_dap_session *fake_session(const char *mode, const char *marker)
{
 char *argv[5];

 argv[0] = self_path;
 argv[1] = FAKE_FLAG;
 argv[2] = (char *)mode;
 argv[3] = (char *)marker;
 argv[4] = NULL;
 return e_dap_open_stdio(argv, "/tmp/p", NULL, NULL, NULL);
}

/* Open a session on the fake adapter with a host; NULL when it did not
   answer. */
static e_dap_session *fake_session_host(const char *mode, const e_dap_host *h)
{
 char *argv[5];

 argv[0] = self_path;
 argv[1] = FAKE_FLAG;
 argv[2] = (char *)mode;
 argv[3] = "-";
 argv[4] = NULL;
 return e_dap_open_stdio(argv, "/tmp/p", NULL, NULL, h);
}

/* A stdio adapter (gdb's, lldb-dap) ends after it answers `disconnect`, and
   what its other threads queued is still written after the answer: the
   program's last output comes after the answer and before the adapter's
   end.  The host is told the output, then the end, once.
   @scenario SC-debug-05 */
static void test_stdio_end_is_told_at_the_adapters_end(void)
{
 e_dap_host host;
 e_dap_session *s;

 memset(&host, 0, sizeof host);
 host.on_output = order_output;
 host.on_terminated = order_terminated;
 told_order[0] = '\0';
 s = fake_session_host(FAKE_ENDWORDS, &host);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 CHECK(e_dap_run(s) == 0, "the run did not end with the program");
 CHECK(!strcmp(told_order, "output end"),
       "the output after the answer, then the end, once");
 CHECK(e_dap_ended(s), "the session did not end");
 e_dap_close(s);
}

/* An adapter that leaves after a burst of output, or leaves while a process
   of its own keeps its output open: the last line comes, then the end, once,
   whatever the adapter's exit and the burst's size. @scenario SC-debug-05 */
static void run_the_end_after_a_burst(const char *mode)
{
 e_dap_host host;
 e_dap_session *s;

 memset(&host, 0, sizeof host);
 host.on_output = order_output;
 host.on_terminated = order_terminated;
 told_order[0] = '\0';
 s = fake_session_host(mode, &host);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 CHECK(e_dap_run(s) == 0, "the run did not end with the program");
 CHECK(!strcmp(told_order, "output end"),
       "the last output, then the end, once");
 e_dap_close(s);
}

static void test_the_end_follows_a_burst_of_output(void)
{
 run_the_end_after_a_burst(FAKE_ENDBURST);
}

static void test_the_end_is_told_when_a_process_holds_the_output(void)
{
 run_the_end_after_a_burst(FAKE_ENDHOLD);
}

#define PUMP_LIMIT 50      /* reads before the closed output must have shown */

/* Read the session until its output has closed. */
static void read_to_the_end_of_the_output(e_dap_session *s)
{
 int i;

 for (i = 0; i < PUMP_LIMIT && e_dap_read_now(s); i++)
  wait_readable(e_dap_fd(s));
}

/* An adapter whose output closes before the report of its end: the line
   that says how it ended waits for the report (on the loop, bounded), so it
   names the status.  @scenario SC-debug-73 */
static void test_an_adapter_that_closes_its_output_then_exits_has_its_status(void)
{
 e_dap_session *s = fake_session(FAKE_CLOSEEXIT, "-");
 int status = 0;

 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 read_to_the_end_of_the_output(s);
 CHECK(e_dap_ended(s), "the closed output did not end the session");
 e_dap_learn_adapter_exit(s);
 CHECK(e_dap_adapter_end_status(s, &status) && WIFEXITED(status) &&
       WEXITSTATUS(status) == FAKE_CLOSE_STATUS,
       "the adapter's status was lost to the report coming second");
 e_dap_close(s);
}

/* One that closes its output and lives on: the wait ends at its bound, the
   owner ends the adapter, and no status is told. */
static void test_an_adapter_that_closes_its_output_and_lives_on_is_ended(void)
{
 e_dap_session *s = fake_session(FAKE_CLOSEHANG, "-");
 long began, took;
 int status = 0;

 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 read_to_the_end_of_the_output(s);
 began = ms_now();
 e_dap_learn_adapter_exit(s);
 took = ms_now() - began;
 CHECK(took >= E_DAP_EXIT_REPORT_MS - QUIT_SLACK_MS &&
       took <= E_DAP_EXIT_REPORT_MS + QUIT_SLACK_MS,
       "the wait ends at its bound");
 CHECK(!e_dap_adapter_end_status(s, &status) ||
       (WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM),
       "no exit status of its own is told for an adapter that was ended");
 e_dap_close(s);
}

/* An adapter that has gone already is not waited for. */
static void test_an_adapter_known_gone_is_not_waited_for(void)
{
 e_dap_session *s = fake_session(FAKE_CLOSEEXIT, "-");
 long began;

 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 read_to_the_end_of_the_output(s);
 e_dap_learn_adapter_exit(s);
 began = ms_now();
 e_dap_learn_adapter_exit(s);
 CHECK(ms_now() - began < QUIT_SLACK_MS, "a second wait for a known end");
 e_dap_close(s);
}

/* An adapter that answers `disconnect` and never ends: the program's end is
   told at the bound (E_DAP_DISCONNECT_MS), once. @scenario SC-debug-05 */
static void test_stdio_end_is_told_within_the_bound(void)
{
 e_dap_host host;
 e_dap_session *s;
 long began, took, bound;

 memset(&host, 0, sizeof host);
 host.on_output = order_output;
 host.on_terminated = order_terminated;
 told_order[0] = '\0';
 s = fake_session_host(FAKE_ENDHANG, &host);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 began = ms_now();
 CHECK(e_dap_run(s) == 0, "the run did not end with the program");
 took = ms_now() - began;
 CHECK(!strcmp(told_order, "end"), "the end is told once");
 bound = test_scaled_ms(E_DAP_DISCONNECT_MS);
 CHECK(took >= bound - QUIT_SLACK_MS &&
       took <= bound + QUIT_SLACK_MS * 2,
       "the end is told at the bound");
 e_dap_close(s);
}

/* Never leave the fake behind, whatever the engine did. */
static void fake_gone_or_killed(pid_t pid)
{
 if (pid <= 0 || child_pid_reaped(pid))
  return;
 kill(pid, SIGKILL);
 test_wait_child(pid, FAKE_REAP_MS);
}

/* @scenario SC-debug-18 */
static void test_close_waits_for_the_disconnect_answer(void)
{
 char dir[] = "/tmp/xwpe-dapquit-XXXXXX", marker[PATH_MAX];
 e_dap_session *s;
 pid_t pid;
 long t0, took;

 CHECK(mkdtemp(dir) != NULL, "mkdtemp");
 snprintf(marker, sizeof marker, "%s/exited-cleanly", dir);
 s = fake_session(FAKE_ANSWERS, marker);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 pid = e_dap_adapter_pid(s);
 t0 = ms_now();
 e_dap_close(s);
 took = ms_now() - t0;
 CHECK(access(marker, F_OK) == 0,
       "the adapter was killed before it answered disconnect and exited");
 CHECK(took < ANSWERED_QUIT_BOUND_MS, "close waited past its bound");
 CHECK(child_pid_reaped(pid), "the adapter was not reaped");
 fake_gone_or_killed(pid);
 unlink(marker);
 rmdir(dir);
}

/* An adapter still there after Quit gets SIGTERM and time to end its
   program before SIGKILL, also when it has closed every descriptor (only
   the owner's SIGCHLD reaper then tells Quit it has gone).
   @scenario SC-debug-18 */
static void test_close_terms_before_it_kills(void)
{
 char dir[] = "/tmp/xwpe-dapterm-XXXXXX", marker[PATH_MAX];
 e_dap_session *s;
 pid_t pid;
 long t0, took;

 CHECK(mkdtemp(dir) != NULL, "mkdtemp");
 snprintf(marker, sizeof marker, "%s/ended-on-sigterm", dir);
 s = fake_session(FAKE_TERM, marker);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 pid = e_dap_adapter_pid(s);
 t0 = ms_now();
 e_dap_close(s);
 took = ms_now() - t0;
 CHECK(access(marker, F_OK) == 0,
       "the adapter was killed without SIGTERM and time to end");
 CHECK(took < QUIT_TERM_MS + QUIT_SLACK_MS, "close waited too long");
 CHECK(child_pid_reaped(pid), "the adapter was not reaped");
 fake_gone_or_killed(pid);
 unlink(marker);
 rmdir(dir);
}


/* An adapter that answered Quit, closed every pipe and stays is ended by the
   owner's ladder (SIGKILL after the grace).  Its pipes hang up at once: Quit
   must leave the transport at the end of file and sleep until the ladder is
   done, not spin on the hang-up for the whole grace.
   @scenario SC-debug-18 */
static void test_close_does_not_spin_on_an_adapter_that_closed_its_pipes(void)
{
 e_dap_session *s;
 pid_t pid;
 long t0, took, cpu0, cpu;

 s = fake_session(FAKE_LINGER, "/nonexistent");
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 pid = e_dap_adapter_pid(s);
 t0 = ms_now();
 cpu0 = cpu_ms();
 e_dap_close(s);
 cpu = cpu_ms() - cpu0;
 took = ms_now() - t0;
 CHECK(cpu < QUIT_CPU_MAX_MS, "Quit spun on the closed pipes while it waited");
 CHECK(took < UNANSWERED_QUIT_BOUND_MS, "close went past the ladder's bound");
 CHECK(child_pid_reaped(pid),
       "the lingering adapter was left running or unreaped");
 fake_gone_or_killed(pid);
}

/* An adapter that never answers Quit and ignores SIGTERM but ends at the
   end of its input: Quit closes its input before the ladder, so it ends
   cleanly instead of by SIGKILL after the grace.
   @scenario SC-debug-18 */
static void test_close_hangs_up_before_the_ladder(void)
{
 char dir[] = "/tmp/xwpe-dapeof-XXXXXX", marker[PATH_MAX];
 e_dap_session *s;
 pid_t pid;

 CHECK(mkdtemp(dir) != NULL, "mkdtemp");
 snprintf(marker, sizeof marker, "%s/ended-at-eof", dir);
 s = fake_session(FAKE_EOF, marker);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 pid = e_dap_adapter_pid(s);
 e_dap_close(s);
 CHECK(access(marker, F_OK) == 0,
       "Quit did not close the adapter's input before ending it");
 CHECK(child_pid_reaped(pid), "the adapter was not reaped");
 fake_gone_or_killed(pid);
 unlink(marker);
 rmdir(dir);
}

/* A session with no adapter of its own (a socket peer that stays connected
   and does not answer) is not waited for: Quit is over at the wait for
   `disconnect`, not after the exit wait's bound as well.
   @scenario SC-debug-18 */
#define PEER_QUIT_MAX_MS (test_scaled_ms(E_DAP_DISCONNECT_MS) + QUIT_SLACK_MS)
static void test_close_does_not_wait_for_a_peer_it_did_not_start(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 int conn = -1, lfd = -1;
 long t0, took;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_adapter_pid(s) <= 0, "a socket peer counted as the session's own");
 t0 = ms_now();
 e_dap_close(s);
 took = ms_now() - t0;
 CHECK(took < PEER_QUIT_MAX_MS,
       "Quit waited for the exit of an adapter it did not start");
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* An adapter that never answers Quit and writes output without end cannot
   hold Quit past its bound: the deadline holds while data keeps coming.
   @scenario SC-debug-18 */
static void test_close_ends_under_an_adapter_that_floods(void)
{
 e_dap_session *s;
 pid_t pid;
 long t0, took;

 s = fake_session(FAKE_FLOOD, "/nonexistent");
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 pid = e_dap_adapter_pid(s);
 /* A Quit that never ended would leave the editor hung: fail at once,
    naming the case, then go back to the case's own guard. */
 test_watchdog_arm("test_close_ends_under_an_adapter_that_floods: Quit did "
                   "not end under an adapter that floods its output",
                   FLOOD_GUARD_S);
 t0 = ms_now();
 e_dap_close(s);
 took = ms_now() - t0;
 test_watchdog_rearm_case();
 CHECK(took < UNANSWERED_QUIT_BOUND_MS,
       "Quit under a flooding adapter went past its bound");
 CHECK(child_pid_reaped(pid), "the adapter was not reaped");
 fake_gone_or_killed(pid);
}

/* @scenario SC-debug-18 */
static void test_close_kills_an_adapter_that_never_answers(void)
{
 e_dap_session *s;
 pid_t pid;
 long t0, took;

 s = fake_session(FAKE_SILENT, "/nonexistent");
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 pid = e_dap_adapter_pid(s);
 t0 = ms_now();
 e_dap_close(s);
 took = ms_now() - t0;
 CHECK(took < UNANSWERED_QUIT_BOUND_MS,
       "close did not give up on a silent adapter");
 CHECK(child_pid_reaped(pid),
       "a silent adapter was left running or unreaped");
 fake_gone_or_killed(pid);
}

/* The SIGCHLD handler the editor installs (WpeSignalChild), in its
   essentials: it reaps, and the owner of the children keeps the status. */
static void reap_as_the_editor(int sig)
{
 (void)sig;
 wpe_child_reap_now();
}

/* An adapter killed from outside, reaped by the editor's handler, its end
   not reported yet (the loop has not run): the session already knows it is
   gone and how it ended, so a Quit read in that moment still says the
   adapter died, with its exit status, before it lets the adapter go.
   @scenario SC-debug-74 */
static void test_an_adapter_reaped_but_not_reported_is_known_gone_with_its_status(void)
{
 struct sigaction act, old;
 sigset_t chld, saved;
 siginfo_t info;
 e_dap_session *s;
 pid_t pid;
 int st = 0;

 s = fake_session(FAKE_SILENT, "/nonexistent");
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 pid = e_dap_adapter_pid(s);
 memset(&act, 0, sizeof act);
 act.sa_handler = reap_as_the_editor;
 sigemptyset(&act.sa_mask);
 act.sa_flags = SA_RESTART;
 sigaction(SIGCHLD, &act, &old);
 sigemptyset(&chld);
 sigaddset(&chld, SIGCHLD);
 sigprocmask(SIG_BLOCK, &chld, &saved);
 kill(pid, SIGKILL);
 while (waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT) < 0 &&
        errno == EINTR)
  ;
 CHECK(!e_dap_adapter_gone(s), "gone before the handler reaped it");
 sigprocmask(SIG_SETMASK, &saved, NULL);   /* the handler reaps it here */
 CHECK(child_pid_reaped(pid), "the handler did not reap it");
 CHECK(e_dap_adapter_gone(s), "not known gone before its end is reported");
 CHECK(e_dap_adapter_end_status(s, &st) == 1 && WIFSIGNALED(st) &&
       WTERMSIG(st) == SIGKILL,
       "its exit status is not known before its end is reported");
 e_dap_free(s);
 sigaction(SIGCHLD, &old, NULL);
}

/* ---- requests answered by callback (e_dap_request) ---------------------- */

#define CALL_CMD_MAX      64
#define CALL_DEADLINE_S   7
#define CALL_DEADLINE_TXT "7"
#define CALL_NOTICE_MAX   256

/* What a callback was told. */
struct told {
 int  calls;
 E_D_REQ_END how;
 char text[ADAPTER_BUF];
 int  error;
};

static int told_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 struct told *t = ctx;

 t->calls++;
 t->how = how;
 t->error = ans ? ans->error : 0;
 snprintf(t->text, sizeof t->text, "%s", ans && ans->text ? ans->text : "");
 return E_D_STEP_STOP;
}

/* A breakpoint list the adapter cannot take, sent through the requester, is
   refused at once and leaves nothing behind: its owner is never told (the
   refusal is the only answer), no request is counted as out, and ending the
   session tells nobody about it later.  The list's file and lines are
   freed once (a leak or a double free is named by the sanitizer build).
   @scenario SC-debug-78 */
static void test_a_failed_send_by_callback_registers_nothing(void)
{
 static const int lines[] = { 6, 9 };
 char cmd[CALL_CMD_MAX];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct told t;
 e_dap_session *s;
 long secs = 0;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 memset(&t, 0, sizeof t);
 CHECK(e_dap_stage_breakpoints(s, TEST_FILE, lines, 2, cmd, sizeof cmd) == 1,
       "setBreakpoints could not be staged");
 transport_would_block(s);
 CHECK(e_dap_req_request(s, cmd, told_answered, &t) == E_D_SEND_GONE,
       "a request the adapter could not take was not refused as gone");
 CHECK(t.calls == 0, "a refused request was also told to its owner");
 CHECK(!e_dap_requests_pending(s), "a refused request is counted as out");
 CHECK(e_dap_request_waited(s, &secs) == NULL,
       "a refused request is shown as waited for");
 end_session(s, conn, lfd, &rd);
 CHECK(t.calls == 0, "ending the session told the owner of a refused request");
}

/* Read what the adapter wrote, as the editor's loop does at a stop: once
   the transport is readable, without taking the run's answer. */
static void read_when_readable(e_dap_session *s)
{
 struct pollfd p;

 p.fd = e_dap_fd(s);
 p.events = POLLIN;
 p.revents = 0;
 if (p.fd >= 0)
  poll(&p, 1, PUMP_WAIT_MS);
 e_dap_read_now(s);
}

/* The host's world for the deadline: a clock the test moves and the
   timers the engine asks for. */
static long fake_clock_ms = 0;
static long fake_timer_ms[E_D_TIMERS];
static char fake_notice[CALL_NOTICE_MAX];
static char fake_waiting[CALL_NOTICE_MAX];

static long fake_now(void *io)
{
 (void)io;
 return fake_clock_ms;
}

static void fake_arm(int which, long ms, void *io)
{
 (void)io;
 fake_timer_ms[which] = ms;
}

static void fake_say(const char *msg, void *io)
{
 (void)io;
 snprintf(fake_notice, sizeof fake_notice, "%s", msg);
}

static void fake_wait_line(const char *cmd, long secs, void *io)
{
 (void)io;
 snprintf(fake_waiting, sizeof fake_waiting, "%s %ld", cmd, secs);
}

static void fake_world(E_D_REQ_IO *io)
{
 int i;

 memset(io, 0, sizeof(*io));
 io->now_ms = fake_now;
 io->arm_timer = fake_arm;
 io->notice = fake_say;
 io->waiting = fake_wait_line;
 io->name = "dlv";
 fake_clock_ms = 0;
 fake_notice[0] = fake_waiting[0] = '\0';
 for (i = 0; i < E_D_TIMERS; i++)
  fake_timer_ms[i] = E_D_TIMER_OFF;
}

/* Send a watch's evaluate through the requester; returns its seq. */
static int evaluate_by_callback(e_dap_session *s, int conn, e_dap_reader *rd,
                                const char *expr, struct told *t)
{
 char cmd[CALL_CMD_MAX];

 memset(t, 0, sizeof(*t));
 CHECK(e_dap_stage_evaluate(s, expr, cmd, sizeof cmd) == 1,
       "evaluate could not be built");
 CHECK(e_dap_req_request(s, cmd, told_answered, t) == E_D_SEND_OK,
       "evaluate was not sent");
 return expect_request(conn, rd, "evaluate");
}

/* @scenario SC-debug-69 */
static void test_evaluate_answered_by_callback_while_events_come(void)
{
 static const int lines[] = { 6, 9 };
 char buf[ADAPTER_BUF], ev[ADAPTER_BUF / 4];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct told t;
 E_D_ANSWER a;
 e_dap_session *s;
 char *val;
 int conn = -1, lfd = -1, bseq, eseq;
 size_t n;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, TEST_FILE, lines, 2) == 0,
       "async setBreakpoints refused at a stop");
 bseq = expect_request(conn, &rd, "setBreakpoints");
 eseq = evaluate_by_callback(s, conn, &rd, "x", &t);
 CHECK(e_dap_requests_pending(s), "the evaluate is not counted as out");
 CHECK(t.calls == 0, "the callback came before any answer");
 /* The breakpoint list's answer, output, a breakpoint event and only then
    the evaluate's answer, in one read. */
 answer_breakpoints_pending(ev, sizeof ev, bseq);
 n = frame(buf, ev);
 n += frame(buf + n, "{\"seq\":3,\"type\":\"event\",\"event\":\"output\","
                     "\"body\":{\"category\":\"stdout\",\"output\":\"during\"}}");
 n += frame(buf + n, "{\"seq\":4,\"type\":\"event\",\"event\":\"breakpoint\","
                     "\"body\":{\"reason\":\"changed\",\"breakpoint\":"
                     "{\"id\":1,\"verified\":true}}}");
 CHECK(t.calls == 0, "an event was taken for the evaluate's answer");
 answer_body(ev, sizeof ev, eseq, "evaluate", "{\"result\":\"42\"}");
 n += frame(buf + n, ev);
 put(conn, buf, n);
 read_when_readable(s);
 CHECK(t.calls == 1 && t.how == E_D_REQ_DONE,
       "the evaluate's answer did not reach its callback once");
 a.text = t.text;
 a.len = strlen(t.text);
 a.size = 0;
 a.error = t.error;
 val = e_dap_answer_result(&a);
 CHECK(val && !strcmp(val, "42"), "the callback did not get the value");
 free(val);
 CHECK(r.bp_calls == 2, "the breakpoint answer and event were not told");
 CHECK(r.bp_n == 1 && r.bp_line[0] == 6 && r.bp_verified[0],
       "the breakpoint event did not turn line 6 verified");
 CHECK(strstr(r.out, "during") != NULL, "output during the answer was lost");
 CHECK(!e_dap_requests_pending(s), "the answered evaluate is still out");
 CHECK(e_dap_run_pump(s) != E_DAP_RUN_STOPPED,
       "an answer at a stop was taken for a stop");
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-debug-69 */
static void test_answer_for_a_request_given_up_is_dropped(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct told t, t2;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq, seq2;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 seq = evaluate_by_callback(s, conn, &rd, "x", &t);
 e_dap_requests_cancel(s, E_D_REQ_CANCELLED);
 CHECK(t.calls == 1 && t.how == E_D_REQ_CANCELLED,
       "the cancel was not told to the request");
 CHECK(!e_dap_requests_pending(s), "a cancelled request is still out");
 seq2 = evaluate_by_callback(s, conn, &rd, "y", &t2);
 /* The late answer to the first comes, then the second's own. */
 answer_body(buf, sizeof buf, seq, "evaluate", "{\"result\":\"late\"}");
 put_msg(conn, buf);
 answer_body(buf, sizeof buf, seq2, "evaluate", "{\"result\":\"own\"}");
 put_msg(conn, buf);
 read_when_readable(s);
 if (t2.calls == 0)
  read_when_readable(s);
 CHECK(t.calls == 1, "the given-up request was called again");
 CHECK(t2.calls == 1 && t2.how == E_D_REQ_DONE,
       "the next request lost its answer");
 CHECK(strstr(t2.text, "own") && !strstr(t2.text, "late"),
       "the late answer was taken for the next request's");
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-debug-69 */
static void test_deadline_ends_a_request(void)
{
 E_D_REQ_IO io;
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct told t;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 fake_world(&io);
 e_dap_requests_init(s, &io, CALL_DEADLINE_TXT);
 evaluate_by_callback(s, conn, &rd, "x", &t);
 CHECK(fake_timer_ms[E_D_TIMER_QUIET] == E_D_REQ_QUIET_MS,
       "no waiting line was asked for after a quiet second");
 CHECK(fake_timer_ms[E_D_TIMER_DEADLINE] ==
       (long)CALL_DEADLINE_S * E_D_REQ_SECOND_MS,
       "the deadline was not the user's");
 fake_clock_ms = E_D_REQ_QUIET_MS;
 e_dap_request_timer(s, E_D_TIMER_QUIET);
 CHECK(!strcmp(fake_waiting, "evaluate 1"),
       "the waiting line did not name the request and its second");
 fake_clock_ms = (long)CALL_DEADLINE_S * E_D_REQ_SECOND_MS;
 e_dap_request_timer(s, E_D_TIMER_DEADLINE);
 CHECK(t.calls == 1 && t.how == E_D_REQ_TIMED_OUT,
       "the deadline did not end the request");
 CHECK(strstr(fake_notice, "dlv did not answer `evaluate` within 7 s") != NULL,
       "the deadline's line did not say what was given up");
 CHECK(fake_timer_ms[E_D_TIMER_QUIET] == E_D_TIMER_OFF &&
       fake_timer_ms[E_D_TIMER_DEADLINE] == E_D_TIMER_OFF &&
       fake_timer_ms[E_D_TIMER_SECOND] == E_D_TIMER_OFF,
       "timers were left armed with nothing out");
 e_dap_request_timer(s, E_D_TIMER_DEADLINE);
 CHECK(t.calls == 1, "a stale deadline called the request again");
 e_dap_requests_init(s, NULL, NULL);
 end_session(s, conn, lfd, &rd);
}

#define CALL_SECOND_SENT_MS  3000   /* the second request goes out later */
#define CALL_FIRST_DONE_MS   4000   /* the first is answered after that */

/* @scenario SC-debug-69 */
static void test_next_deadline_counts_from_its_own_send(void)
{
 char buf[ADAPTER_BUF];
 E_D_REQ_IO io;
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct told t, t2;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 fake_world(&io);
 e_dap_requests_init(s, &io, CALL_DEADLINE_TXT);
 seq = evaluate_by_callback(s, conn, &rd, "x", &t);
 fake_clock_ms = CALL_SECOND_SENT_MS;
 evaluate_by_callback(s, conn, &rd, "y", &t2);
 CHECK(fake_timer_ms[E_D_TIMER_DEADLINE] ==
       (long)CALL_DEADLINE_S * E_D_REQ_SECOND_MS,
       "the second request moved the first one's deadline");
 fake_clock_ms = CALL_FIRST_DONE_MS;
 answer_body(buf, sizeof buf, seq, "evaluate", "{\"result\":\"1\"}");
 put_msg(conn, buf);
 read_when_readable(s);
 CHECK(t.calls == 1 && t.how == E_D_REQ_DONE, "the first was not answered");
 CHECK(fake_timer_ms[E_D_TIMER_DEADLINE] ==
       CALL_SECOND_SENT_MS + (long)CALL_DEADLINE_S * E_D_REQ_SECOND_MS -
       CALL_FIRST_DONE_MS,
       "the next request's deadline is not counted from its own send");
 e_dap_requests_cancel(s, E_D_REQ_GONE);
 CHECK(t2.calls == 1 && t2.how == E_D_REQ_GONE, "the second was not ended");
 e_dap_requests_init(s, NULL, NULL);
 end_session(s, conn, lfd, &rd);
}

#define CALL_NEXT_SESSION_MS 12345  /* a timer the next session armed */

/* Quit hands the session to the background and the user starts the next
   one: what the old session's end does must not touch the editor's timers,
   which belong to the new session's requests by then.
   @scenario SC-debug-70 */
static void test_forgotten_session_leaves_the_hosts_timers_alone(void)
{
 E_D_REQ_IO io;
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct told t;
 e_dap_session *s;
 int conn = -1, lfd = -1, i, kept = 1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 fake_world(&io);
 e_dap_requests_init(s, &io, CALL_DEADLINE_TXT);
 evaluate_by_callback(s, conn, &rd, "x", &t);
 e_dap_requests_cancel(s, E_D_REQ_GONE);
 e_dap_host_forget(s);
 for (i = 0; i < E_D_TIMERS; i++)
  fake_timer_ms[i] = CALL_NEXT_SESSION_MS;
 end_session(s, conn, lfd, &rd);
 for (i = 0; i < E_D_TIMERS; i++)
  if (fake_timer_ms[i] != CALL_NEXT_SESSION_MS)
   kept = 0;
 CHECK(kept, "a session given up by Quit took back the editor's timers");
}

/* Quit during the start, before the adapter answered launch: the answer
   that comes with the one to `disconnect` does not take the start on, so
   nothing more is asked of an adapter that is going, and the answer to
   `disconnect` ends the wait.
   @scenario SC-debug-70 */
static void test_quit_during_the_start_asks_nothing_more(void)
{
 char buf[ADAPTER_BUF], la[ADAPTER_BUF / 4], da[ADAPTER_BUF / 4];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct json_object *m, *more;
 e_dap_session *s;
 int port = 0, conn = -1, lfd, seq;
 size_t n;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 lfd = listen_local(&port);
 CHECK(lfd >= 0, "cannot listen on 127.0.0.1");
 if (lfd < 0)
  return;
 s = e_dap_start_tcp("127.0.0.1", port, "/tmp/p", NULL, &host);
 conn = accept_engine(lfd);
 CHECK(s != NULL && conn >= 0, "loopback session not connected");
 if (!s || conn < 0)
  return;
 seq = expect_request(conn, &rd, "initialize");
 put(conn, buf, response(buf, seq, "initialize", 1, ""));
 pump_start_when_readable(s);
 seq = expect_request(conn, &rd, "launch");
 CHECK(e_dap_disconnect(s) == 0, "disconnect not sent during the start");
 m = take_request(conn, &rd, "disconnect");
 answer_plain(la, sizeof la, seq, "launch", 1);
 answer_plain(da, sizeof da, req_seq(m), "disconnect", 1);
 if (m)
  json_object_put(m);
 n = frame(buf, la);
 n += frame(buf + n, INITIALIZED_EVENT);
 n += frame(buf + n, da);
 put(conn, buf, n);
 CHECK(pump_when_readable(s) == E_DAP_RUN_ENDED,
       "the answered disconnect did not end Quit during the start");
 more = next_request(conn, &rd);
 CHECK(more == NULL, "the start went on asking after disconnect");
 if (more)
  json_object_put(more);
 e_dap_free(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* A two-step chain: the stack, then a watch in the frame it names. */
struct chain_seen {
 int frames;
 int frame_id;
 char value[TEXT_MAX];
 int finished;
 int ok;
};

static int chain_stack_cmd(char *cmd, size_t n, void *ctx)
{
 (void)cmd;
 (void)n;
 (void)ctx;
 return 0;
}

static e_dap_session *chain_session;

static int chain_frames_cmd(char *cmd, size_t n, void *ctx)
{
 (void)ctx;
 return e_dap_stage_stack_trace(chain_session, BP_SEEN_MAX, cmd, n);
}

static int chain_frames_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 struct chain_seen *c = ctx;
 e_dap_frame frames[BP_SEEN_MAX];

 (void)how;
 c->frames = e_dap_answer_frames(ans, frames, BP_SEEN_MAX);
 if (c->frames > 1)
  e_dap_select_frame(chain_session, frames[1].id);
 return E_D_STEP_NEXT;
}

static int chain_watch_cmd(char *cmd, size_t n, void *ctx)
{
 (void)ctx;
 return e_dap_stage_evaluate(chain_session, "x", cmd, n);
}

static int chain_watch_answered(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 struct chain_seen *c = ctx;
 char *v = e_dap_answer_result(ans);

 (void)how;
 snprintf(c->value, sizeof c->value, "%s", v ? v : "");
 free(v);
 return E_D_STEP_NEXT;
}

static void chain_finished(const E_D_CHAIN_END *end, void *ctx)
{
 struct chain_seen *c = ctx;

 c->finished++;
 c->ok = end->ok;
}

static const E_D_STEP chain_steps[] = {
 { chain_stack_cmd, NULL },          /* nothing to send: skipped */
 { chain_frames_cmd, chain_frames_answered },
 { chain_watch_cmd, chain_watch_answered },
 { NULL, NULL }
};

/* @scenario SC-debug-69 */
static void test_requester_runs_a_two_step_chain(void)
{
 char buf[ADAPTER_BUF];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct chain_seen c;
 struct json_object *m;
 E_D_REQUESTER via;
 e_dap_session *s;
 int conn = -1, lfd = -1, seq;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 memset(&c, 0, sizeof c);
 chain_session = s;
 memset(&via, 0, sizeof via);
 via.request = e_dap_req_request;
 via.engine = s;
 CHECK(e_d_chain_run(&via, chain_steps, &c, chain_finished) == 1,
       "the chain did not start");
 seq = expect_request(conn, &rd, "stackTrace");
 CHECK(c.finished == 0, "the chain ended before its first answer");
 answer_stack(buf, sizeof buf, seq, 6);
 put_msg(conn, buf);
 read_when_readable(s);
 CHECK(c.frames == 2, "the first step did not read the stack");
 m = take_request(conn, &rd, "evaluate");
 CHECK(arg_int(m, "frameId") == 8,
       "the second step did not ask in the frame the first chose");
 seq = req_seq(m);
 if (m)
  json_object_put(m);
 answer_body(buf, sizeof buf, seq, "evaluate", "{\"result\":\"7\"}");
 put_msg(conn, buf);
 read_when_readable(s);
 CHECK(c.finished == 1 && c.ok == 1, "the chain did not end well once");
 CHECK(!strcmp(c.value, "7"), "the second step did not read its answer");
 end_session(s, conn, lfd, &rd);
}

/* @scenario SC-debug-69 */
static void test_long_watch_expression_goes_out_whole(void)
{
 char expr[ADAPTER_BUF / 2], cmd[CALL_CMD_MAX];
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 struct told t;
 struct json_object *m, *a = NULL, *v = NULL;
 e_dap_session *s;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 memset(expr, 'a', sizeof expr - 1);
 expr[sizeof expr - 1] = '\0';
 memset(&t, 0, sizeof t);
 CHECK(e_dap_stage_evaluate(s, expr, cmd, sizeof cmd) == 1,
       "a long expression could not be built");
 CHECK(e_dap_req_request(s, cmd, told_answered, &t) == E_D_SEND_OK,
       "a long expression was not sent");
 m = take_request(conn, &rd, "evaluate");
 if (m && json_object_object_get_ex(m, "arguments", &a))
  json_object_object_get_ex(a, "expression", &v);
 CHECK(v && strlen(json_object_get_string(v)) == strlen(expr),
       "the expression was cut");
 if (m)
  json_object_put(m);
 e_dap_requests_cancel(s, E_D_REQ_GONE);
 CHECK(t.calls == 1 && t.how == E_D_REQ_GONE, "the end was not told");
 end_session(s, conn, lfd, &rd);
}

/* ---- the waits of the sync layer have budgets (SC-child-wait) -----------
 *
 * Every call that waits for an adapter returns within its budget, with the
 * reason in e_dap_sync_last_wait(), and the adapter's end ends the wait at
 * once.  A budget a row sets is put back before the row returns.  The rows
 * compare against the budget the layer really used, which
 * XWPE_TEST_WAIT_SCALE multiplies.
 */
#define ROW_START_BUDGET_MS   2000
#define ROW_REQUEST_BUDGET_MS 1000
#define ROW_RUN_BUDGET_MS     1000
#define ROW_SLACK_MS          1500   /* a loaded machine's slack          */
#define ROW_DEAD_BOUND_MS     500    /* a death is noticed at once        */
#define ROW_EARLY_MS          200    /* a wait may not end this early     */
#define WIRE_DELAY_MS         100    /* the slow wire's late delivery     */
#define BIG_REQUEST_BUDGET_MS 10000  /* the flushed request's answer      */

/* Did @took reach the budget and end within it plus @extra and the slack? */
static void check_at_the_budget(const char *what, long took, long budget_ms,
                                long extra_ms)
{
 long scaled = test_scaled_ms(budget_ms);

 if (took < scaled - ROW_EARLY_MS)
 {
  printf("FAIL: %s ended after %ld ms, before its budget of %ld ms\n", what,
         took, scaled);
  failures++;
 }
 if (took > scaled + extra_ms + ROW_SLACK_MS)
 {
  printf("FAIL: %s took %ld ms, past its budget of %ld ms\n", what, took,
         scaled);
  failures++;
 }
}

/* The start of a session whose adapter reads and never answers must end at
   the start's budget, and say what it waited for.
   @scenario SC-child-wait-01 */
static void test_open_fails_within_the_budget_when_the_adapter_never_answers(void)
{
 e_dap_session *s;
 long t0, took;

 e_dap_sync_budget_set(E_DAP_SYNC_START, ROW_START_BUDGET_MS);
 t0 = ms_now();
 s = fake_session(FAKE_MUTE, "/nonexistent");
 took = ms_now() - t0;
 e_dap_sync_budget_set(E_DAP_SYNC_START, 0);
 CHECK(s == NULL, "an adapter that never answers was taken as started");
 if (s)
  e_dap_close(s);
 check_at_the_budget("the start", took, ROW_START_BUDGET_MS,
                     E_DAP_CLOSE_MAX_MS);
 CHECK(!strncmp(e_dap_sync_last_wait(), "initialize: no answer within ", 29),
       e_dap_sync_last_wait());
 CHECK(strstr(e_dap_sync_last_wait(), "adapter alive") != NULL,
       "the failure line does not say the adapter was alive");
}

/* An adapter that dies before it answers ends the start at once.
   @scenario SC-child-wait-02 */
static void test_open_fails_at_once_when_the_adapter_dies_before_answering(void)
{
 e_dap_session *s;
 long t0, took;

 t0 = ms_now();
 s = fake_session(FAKE_DIE, "/nonexistent");
 took = ms_now() - t0;
 CHECK(s == NULL, "an adapter that died was taken as started");
 if (s)
  e_dap_close(s);
 CHECK(took < test_scaled_ms(ROW_DEAD_BOUND_MS) + ROW_SLACK_MS,
       "the start did not end at the adapter's death");
 CHECK(strstr(e_dap_sync_last_wait(), "(adapter exited, status 3)") != NULL,
       e_dap_sync_last_wait());
}

/* The same when a process the adapter left behind keeps its stdout open, so
   the engine never reads an end of file: only the adapter's death, told by
   the owner's SIGCHLD reaper, ends the wait.
   @scenario SC-child-wait-02 */
static void test_open_fails_at_once_when_a_process_keeps_the_dead_adapters_pipe(void)
{
 e_dap_session *s;
 long t0, took;

 e_dap_sync_budget_set(E_DAP_SYNC_START, ROW_START_BUDGET_MS);
 t0 = ms_now();
 s = fake_session(FAKE_HOLDER, "/nonexistent");
 took = ms_now() - t0;
 e_dap_sync_budget_set(E_DAP_SYNC_START, 0);
 CHECK(s == NULL, "an adapter that died was taken as started");
 if (s)
  e_dap_close(s);
 CHECK(took < test_scaled_ms(ROW_START_BUDGET_MS) - ROW_EARLY_MS,
       "the start sat out its budget instead of ending at the death");
 CHECK(strstr(e_dap_sync_last_wait(), "(adapter exited, status 3)") != NULL,
       e_dap_sync_last_wait());
}

/* Runs the editor's loop for @ms, as the editor does between keys: it
   flushes the writers' queues, reaps the adapter and serves what is readable. */
static void loop_for_ms(long ms)
{
 long end = ms_now() + test_scaled_ms(ms);

 while (ms_now() < end)
  wpe_fd_poll(20);
}

/* The adapter closes its input while a request is out: the next request meets
   the closed input, and the one already out is told the adapter is gone at
   once, not at its deadline.  Nothing is left out. */
static void test_a_write_that_fails_tells_the_request_out(void)
{
 e_dap_session *s = fake_session(FAKE_STALL_CLOSE, "/nonexistent");
 struct told a, b;

 memset(&a, 0, sizeof a);
 memset(&b, 0, sizeof b);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 CHECK(e_dap_request(s, "evaluate", NULL, told_answered, &a) == E_D_SEND_OK,
       "the first request goes out");
 loop_for_ms(FAKE_STALL_MS * 2);
 CHECK(e_dap_request(s, "threads", NULL, told_answered, &b) == E_D_SEND_GONE,
       "the second is refused: the adapter closed its input");
 loop_for_ms(100);       /* the requests out are told from the loop, not under the sender */
 CHECK(a.calls == 1 && a.how == E_D_REQ_GONE, "the request already out is told the adapter is gone");
 CHECK(!e_dap_requests_pending(s), "nothing is left out");
 e_dap_close(s);
}

/* A request bigger than the pipe queues behind the first, and the queue fails
   later, inside the loop: both are told the adapter is gone. */
static void test_a_queued_write_that_fails_tells_the_requests(void)
{
 e_dap_session *s = fake_session(FAKE_STALL_CLOSE, "/nonexistent");
 struct told a, b;
 struct json_object *args;
 char *big;

 memset(&a, 0, sizeof a);
 memset(&b, 0, sizeof b);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 CHECK(e_dap_request(s, "evaluate", NULL, told_answered, &a) == E_D_SEND_OK,
       "the first request goes out");
 big = malloc(BIG_REQUEST_BYTES + 1);
 memset(big, 'a', BIG_REQUEST_BYTES);
 big[BIG_REQUEST_BYTES] = '\0';
 args = json_object_new_object();
 json_object_object_add(args, "expression", json_object_new_string(big));
 free(big);
 e_dap_request(s, "evaluate", args, told_answered, &b);
 loop_for_ms(FAKE_STALL_MS * 3);
 CHECK(a.calls == 1 && a.how == E_D_REQ_GONE,
       "the first request is told the adapter is gone when the queue fails");
 CHECK(b.calls == 1 && b.how == E_D_REQ_GONE, "so is the one that was queued");
 CHECK(!e_dap_requests_pending(s), "nothing is left out");
 e_dap_close(s);
}

/* The adapter answers the request out and closes its input while a bigger
   request waits in the queue: the queue fails before the answer is read, and
   the answer is read before the input is called lost, so it is an answer. */
static void test_a_right_answer_in_the_pipe_is_not_lost_with_the_queue(void)
{
 e_dap_session *s = fake_session(FAKE_ANSWER_CLOSE, "/nonexistent");
 struct told a, b;
 struct json_object *args;
 char *big;
 int second;

 memset(&a, 0, sizeof a);
 memset(&b, 0, sizeof b);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 CHECK(e_dap_request(s, "evaluate", NULL, told_answered, &a) == E_D_SEND_OK,
       "the first request goes out");
 big = malloc(BIG_REQUEST_BYTES + 1);
 memset(big, 'a', BIG_REQUEST_BYTES);
 big[BIG_REQUEST_BYTES] = '\0';
 args = json_object_new_object();
 json_object_object_add(args, "expression", json_object_new_string(big));
 free(big);
 second =e_dap_request(s, "evaluate", args, told_answered, &b);
 loop_for_ms(FAKE_STALL_MS * 3);
 CHECK(a.calls == 1 && a.how == E_D_REQ_DONE,
       "the answer already in the pipe is an answer, not gone");
 /* Refused at the call when the adapter had closed its input already, and told
    gone from the loop when it closed it after: never both, never neither. */
 CHECK(second == E_D_SEND_GONE ? b.calls == 0 : (b.calls == 1 && b.how == E_D_REQ_GONE),
       "the second request is refused, or told gone, once");
 e_dap_close(s);
}

/* What a request sent from the callback of one told gone meets: the session
   takes no request after its adapter ended, so it is refused and nothing is
   left to wait for its deadline. */
static e_dap_session *g_callback_session;
static int g_callback_rc = -1;

static int told_then_asks(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 struct told *t = ctx;

 (void)ans;
 t->calls++;
 t->how = how;
 g_callback_rc = e_dap_request(g_callback_session, "threads", NULL, told_answered, t);
 return E_D_STEP_STOP;
}

static void test_a_request_sent_from_the_callback_after_the_end_is_refused(void)
{
 e_dap_session *s = fake_session(FAKE_EXIT_HOLD, "/nonexistent");
 struct told a;

 memset(&a, 0, sizeof a);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 g_callback_session = s;
 g_callback_rc = -1;
 CHECK(e_dap_request(s, "evaluate", NULL, told_then_asks, &a) == E_D_SEND_OK,
       "the request goes out");
 loop_for_ms(2500);
 CHECK(a.calls == 1 && a.how == E_D_REQ_GONE, "the request out is told the adapter is gone");
 CHECK(g_callback_rc == E_D_SEND_GONE, "the request sent from that callback is refused");
 CHECK(!e_dap_requests_pending(s), "nothing is left to wait for its deadline");
 e_dap_close(s);
}

/* A callback told gone closes the session itself: the close waits for the
   loop, and nothing of the session is read after it is freed (the sanitizer
   build names a use after free). */
static int told_then_closes(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx)
{
 struct told *t = ctx;

 (void)ans;
 t->calls++;
 t->how = how;
 e_dap_close(g_callback_session);
 return E_D_STEP_STOP;
}

static void test_a_callback_that_closes_the_session_does_not_free_it_under_the_end(void)
{
 e_dap_session *s = fake_session(FAKE_EXIT_HOLD, "/nonexistent");
 struct told a;

 memset(&a, 0, sizeof a);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 g_callback_session = s;
 CHECK(e_dap_request(s, "evaluate", NULL, told_then_closes, &a) == E_D_SEND_OK,
       "the request goes out");
 loop_for_ms(2500);
 CHECK(a.calls == 1 && a.how == E_D_REQ_GONE, "the request out is told the adapter is gone");
}

/* The answer already in the pipe is read by the owner when the input was lost
   at a later send, and its callback closes the session: the close waits, and
   nothing is read after the session is freed (the sanitizer build names it). */
static void test_a_late_answer_that_closes_the_session_does_not_free_it_under_the_read(void)
{
 e_dap_session *s = fake_session(FAKE_ANSWER_CLOSE, "/nonexistent");
 struct told a, b;
 struct json_object *args;
 char *big;

 memset(&a, 0, sizeof a);
 memset(&b, 0, sizeof b);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 g_callback_session = s;
 CHECK(e_dap_request(s, "evaluate", NULL, told_then_closes, &a) == E_D_SEND_OK,
       "the first request goes out");
 big = malloc(BIG_REQUEST_BYTES + 1);
 memset(big, 'a', BIG_REQUEST_BYTES);
 big[BIG_REQUEST_BYTES] = '\0';
 args = json_object_new_object();
 json_object_object_add(args, "expression", json_object_new_string(big));
 free(big);
 (void)e_dap_request(s, "evaluate", args, told_answered, &b);
 loop_for_ms(FAKE_STALL_MS * 3);
 CHECK(a.calls == 1, "the answer in the pipe reached its owner once");
}

/* The adapter exits and a process it left behind keeps its output open: no
   end of file comes, and the request out is told at once all the same. */
static void test_an_adapter_that_exits_tells_the_request_out(void)
{
 e_dap_session *s = fake_session(FAKE_EXIT_HOLD, "/nonexistent");
 struct told a;

 memset(&a, 0, sizeof a);
 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 CHECK(e_dap_request(s, "evaluate", NULL, told_answered, &a) == E_D_SEND_OK,
       "the request goes out");
 loop_for_ms(2500);
 CHECK(e_dap_adapter_gone(s), "the adapter has exited");
 CHECK(a.calls == 1 && a.how == E_D_REQ_GONE, "the request out is told the adapter is gone");
 e_dap_close(s);
}

/* A request the adapter never answers ends at its budget, and the session
   is still open.
   @scenario SC-child-wait-03 */
static void test_a_request_ends_at_its_budget(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 char *val;
 long t0, took;
 int conn = -1, lfd = -1;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = stopped_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 e_dap_sync_budget_set(E_DAP_SYNC_REQUEST, ROW_REQUEST_BUDGET_MS);
 t0 = ms_now();
 val = e_dap_evaluate(s, "x");
 took = ms_now() - t0;
 e_dap_sync_budget_set(E_DAP_SYNC_REQUEST, 0);
 CHECK(val == NULL, "an evaluate nobody answered returned a value");
 free(val);
 check_at_the_budget("the request", took, ROW_REQUEST_BUDGET_MS, 0);
 CHECK(!strncmp(e_dap_sync_last_wait(), "evaluate: no answer within ", 27),
       e_dap_sync_last_wait());
 CHECK(!e_dap_ended(s), "a request that timed out ended the session");
 end_session(s, conn, lfd, &rd);
}

/* A run that does not stop within its budget answers "still going", and the
   session stays open.
   @scenario SC-child-wait-04 */
static void test_the_run_wait_ends_at_its_budget(void)
{
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;
 long t0, took;
 int conn = -1, lfd = -1, st;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 t0 = ms_now();
 st = e_dap_wait_stop(s, ROW_RUN_BUDGET_MS);
 took = ms_now() - t0;
 CHECK(st == E_DAP_RUN_GOING, "a run that did not stop was not going");
 check_at_the_budget("the run wait", took, ROW_RUN_BUDGET_MS, 0);
 CHECK(!strncmp(e_dap_sync_last_wait(), "run to a stop: no answer within ", 32),
       e_dap_sync_last_wait());
 CHECK(!e_dap_ended(s), "a run wait that timed out ended the session");
 end_session(s, conn, lfd, &rd);
}

/* ---- breakpoints in several files at the start ------------------------
 *
 * One setBreakpoints per source file, each before configurationDone, and
 * each answer told under its own file.
 */

#define START_FILES_MAX  4
#define LINES_SEEN_MAX   128    /* lines of one request the helper copies */
#define FIRST_SOURCE     "/xwpe-test-none/a.go"
#define SECOND_SOURCE    "/xwpe-test-none/b.go"
#define SECOND_REFUSED_LINE 40
#define SECOND_TAKEN_LINE   30

struct told_file {
 int  calls;
 char file[START_FILES_MAX][TEXT_MAX];
 int  n[START_FILES_MAX];
 int  line[START_FILES_MAX][BP_SEEN_MAX];
 int  verified[START_FILES_MAX][BP_SEEN_MAX];
};

static void told_breakpoints(const char *file, const int *line,
                             const int *verified, const char *const *message,
                             int n, void *ud)
{
 struct told_file *t = ud;
 int c = t->calls++, i;

 (void)message;
 if (c >= START_FILES_MAX)
  return;
 snprintf(t->file[c], TEXT_MAX, "%s", file);
 t->n[c] = n;
 for (i = 0; i < n && i < BP_SEEN_MAX; i++)
 {
  t->line[c][i] = line[i];
  t->verified[c][i] = verified[i];
 }
}

/* The next request must be a setBreakpoints: copy its file and lines out,
   return its seq (or -1). */
static int expect_set_breakpoints(int fd, e_dap_reader *rd, char *path,
                                  int *lines, int *n)
{
 struct json_object *m = next_request(fd, rd), *args, *src, *p, *list, *v;
 int seq = -1, i;

 *n = 0;
 path[0] = '\0';
 CHECK(m != NULL, "the engine sent no setBreakpoints");
 if (!m)
  return -1;
 CHECK(!strcmp(str_field(m, "command"), "setBreakpoints"),
       "a setBreakpoints was expected");
 if (json_object_object_get_ex(m, "seq", &v))
  seq = json_object_get_int(v);
 if (json_object_object_get_ex(m, "arguments", &args) &&
     json_object_object_get_ex(args, "source", &src) &&
     json_object_object_get_ex(src, "path", &p))
  snprintf(path, TEXT_MAX, "%s", json_object_get_string(p));
 if (json_object_object_get_ex(m, "arguments", &args) &&
     json_object_object_get_ex(args, "breakpoints", &list))
  for (i = 0; i < (int)json_object_array_length(list) && i < LINES_SEEN_MAX;
       i++)
  {
   struct json_object *b = json_object_array_get_idx(list, i), *l;

   if (json_object_object_get_ex(b, "line", &l))
    lines[(*n)++] = json_object_get_int(l);
  }
 json_object_put(m);
 return seq;
}

/* A setBreakpoints answer that takes every line but @refused (0: none). */
static size_t answer_taken_but(char *dst, int seq, int n, int refused,
                               const int *lines)
{
 char body[ADAPTER_BUF / 2] = "{\"breakpoints\":[", item[96], ans[ADAPTER_BUF];
 int i;

 for (i = 0; i < n; i++)
 {
  snprintf(item, sizeof item, "%s{\"verified\":%s,\"message\":\"no code\"}",
           i ? "," : "", bool_text(lines[i] != refused));
  strncat(body, item, sizeof body - strlen(body) - 1);
 }
 strncat(body, "]}", sizeof body - strlen(body) - 1);
 answer_body(ans, sizeof ans, seq, "setBreakpoints", body);
 return frame(dst, ans);
}

/* Breakpoints set in two files before Run go out as one setBreakpoints
   each, every one before configurationDone, and each answer is told under
   its own file: a refused line of the second file is the second file's. */
static void test_start_sends_one_setbreakpoints_per_file(void)
{
 char buf[ADAPTER_BUF], path[TEXT_MAX];
 int lines[LINES_SEEN_MAX], n, seq, port = 0, lfd, conn;
 struct told_file told;
 e_dap_host host;
 e_dap_reader rd;
 e_dap_session *s;

 memset(&told, 0, sizeof told);
 memset(&host, 0, sizeof host);
 host.on_breakpoints = told_breakpoints;
 host.ud = &told;
 e_dap_reader_init(&rd);
 lfd = listen_local(&port);
 CHECK(lfd >= 0, "cannot listen on 127.0.0.1");
 s = e_dap_start_tcp("127.0.0.1", port, "/tmp/p", NULL, &host);
 conn = accept_engine(lfd);
 CHECK(s != NULL && conn >= 0, "loopback session not connected");
 if (!s || conn < 0)
  return;
 e_dap_add_breakpoint(s, FIRST_SOURCE, 5);
 e_dap_add_breakpoint(s, SECOND_SOURCE, SECOND_TAKEN_LINE);
 e_dap_add_breakpoint(s, FIRST_SOURCE, 9);
 e_dap_add_breakpoint(s, SECOND_SOURCE, SECOND_REFUSED_LINE);

 seq = expect_request(conn, &rd, "initialize");
 put(conn, buf, response(buf, seq, "initialize", 1, ""));
 pump_start_when_readable(s);
 seq = expect_request(conn, &rd, "launch");
 n = (int)response(buf, seq, "launch", 1, "");
 n += (int)frame(buf + n, INITIALIZED_EVENT);
 put(conn, buf, (size_t)n);
 pump_start_when_readable(s);

 seq = expect_set_breakpoints(conn, &rd, path, lines, &n);
 CHECK(!strcmp(path, FIRST_SOURCE) && n == 2 && lines[0] == 5 &&
       lines[1] == 9, "the first file's request is not its own list");
 put(conn, buf, answer_taken_but(buf, seq, n, 0, lines));
 pump_start_when_readable(s);

 seq = expect_set_breakpoints(conn, &rd, path, lines, &n);
 CHECK(!strcmp(path, SECOND_SOURCE) && n == 2 &&
       lines[0] == SECOND_TAKEN_LINE && lines[1] == SECOND_REFUSED_LINE,
       "the second file's request is not its own list");
 put(conn, buf, answer_taken_but(buf, seq, n, SECOND_REFUSED_LINE, lines));
 pump_start_when_readable(s);

 seq = expect_request(conn, &rd, "configurationDone");
 put(conn, buf, response(buf, seq, "configurationDone", 1, ""));
 CHECK(pump_start_when_readable(s) == E_DAP_START_READY, "start not ready");

 CHECK(told.calls == 2, "each file's answer is told once");
 CHECK(!strcmp(told.file[0], FIRST_SOURCE) && told.n[0] == 2 &&
       told.verified[0][0] && told.verified[0][1],
       "the first file's answer is told under its own name");
 CHECK(!strcmp(told.file[1], SECOND_SOURCE) && told.n[1] == 2 &&
       told.line[1][1] == SECOND_REFUSED_LINE && told.verified[1][0] &&
       !told.verified[1][1],
       "the second file's refused line is told under the second file");
 e_dap_close(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

#define MANY_LINES_IN_ONE_FILE 70   /* more than any fixed list held */
#define MANY_FILES             40

/* Seventy breakpoints in one file and one in each of forty others: every
   line goes out, and a file that already holds seventy takes a line more
   while the session runs. */
static void test_start_holds_more_breakpoints_than_any_bound(void)
{
 char buf[ADAPTER_BUF], path[TEXT_MAX], want[TEXT_MAX];
 int lines[LINES_SEEN_MAX], n, seq, i, port = 0, lfd, conn, again[MANY_LINES_IN_ONE_FILE + 1];
 e_dap_reader rd;
 e_dap_session *s;
 int big_seen = 0, others_seen = 0;

 e_dap_reader_init(&rd);
 lfd = listen_local(&port);
 CHECK(lfd >= 0, "cannot listen on 127.0.0.1");
 s = e_dap_start_tcp("127.0.0.1", port, "/tmp/p", NULL, NULL);
 conn = accept_engine(lfd);
 CHECK(s != NULL && conn >= 0, "loopback session not connected");
 if (!s || conn < 0)
  return;
 for (i = 1; i <= MANY_LINES_IN_ONE_FILE; i++)
  CHECK(e_dap_add_breakpoint(s, FIRST_SOURCE, i) == 0,
        "a breakpoint of the long list was refused");
 for (i = 0; i < MANY_FILES; i++)
 {
  snprintf(want, sizeof want, "/xwpe-test-none/many%d.go", i);
  CHECK(e_dap_add_breakpoint(s, want, 3) == 0,
        "a file's breakpoint was refused");
 }
 seq = expect_request(conn, &rd, "initialize");
 put(conn, buf, response(buf, seq, "initialize", 1, ""));
 pump_start_when_readable(s);
 seq = expect_request(conn, &rd, "launch");
 n = (int)response(buf, seq, "launch", 1, "");
 n += (int)frame(buf + n, INITIALIZED_EVENT);
 put(conn, buf, (size_t)n);
 pump_start_when_readable(s);
 for (i = 0; i < 1 + MANY_FILES; i++)
 {
  seq = expect_set_breakpoints(conn, &rd, path, lines, &n);
  if (!strcmp(path, FIRST_SOURCE))
   big_seen = (n == MANY_LINES_IN_ONE_FILE && lines[n - 1] == n);
  else if (n == 1 && lines[0] == 3)
   others_seen++;
  put(conn, buf, response(buf, seq, "setBreakpoints", 1, ""));
  pump_start_when_readable(s);
 }
 CHECK(big_seen, "the seventy lines of one file did not go out whole");
 CHECK(others_seen == MANY_FILES, "a file of the forty lost its line");
 seq = expect_request(conn, &rd, "configurationDone");
 put(conn, buf, response(buf, seq, "configurationDone", 1, ""));
 CHECK(pump_start_when_readable(s) == E_DAP_START_READY, "start not ready");
 for (i = 0; i <= MANY_LINES_IN_ONE_FILE; i++)
  again[i] = i + 1;
 CHECK(e_dap_set_file_breakpoints_async(s, FIRST_SOURCE, again,
                                        MANY_LINES_IN_ONE_FILE + 1) == 0,
       "a list past seventy was refused while the session runs");
 seq = expect_set_breakpoints(conn, &rd, path, lines, &n);
 CHECK(n == MANY_LINES_IN_ONE_FILE + 1, "the live list lost a line");
 (void)seq;
 e_dap_close(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* Taking off a file's last breakpoint empties the file's list at the
   adapter: the ids it gave that file are forgotten with it, so a later
   `breakpoint` event that reuses an id is told under the place it names. */
static void test_the_last_breakpoint_of_a_file_forgets_its_ids(void)
{
 char buf[ADAPTER_BUF], path[TEXT_MAX];
 int lines[LINES_SEEN_MAX], n, seq, conn = -1, lfd = -1;
 int eight[1] = { 8 };
 e_dap_reader rd;
 e_dap_host host;
 struct seen r;
 e_dap_session *s;

 e_dap_reader_init(&rd);
 seen_host(&host, &r);
 s = ready_session(&host, &conn, &lfd, &rd);
 if (!s)
  return;
 CHECK(e_dap_set_file_breakpoints_async(s, FIRST_SOURCE, eight, 1) == 0,
       "the list was not sent");
 seq = expect_set_breakpoints(conn, &rd, path, lines, &n);
 answer_body(buf, sizeof buf, seq, "setBreakpoints",
             "{\"breakpoints\":[{\"id\":5,\"verified\":true}]}");
 put_msg(conn, buf);
 pump_when_readable(s);
 CHECK(e_dap_set_file_breakpoints_async(s, FIRST_SOURCE, NULL, 0) == 0,
       "the empty list was not sent");
 seq = expect_set_breakpoints(conn, &rd, path, lines, &n);
 answer_plain(buf, sizeof buf, seq, "setBreakpoints", 1);
 put_msg(conn, buf);
 pump_when_readable(s);
 put_msg(conn, "{\"seq\":9,\"type\":\"event\",\"event\":\"breakpoint\","
               "\"body\":{\"reason\":\"changed\",\"breakpoint\":{\"id\":5,"
               "\"verified\":true,\"line\":3,\"source\":{\"path\":"
               "\"" SECOND_SOURCE "\"}}}}");
 pump_when_readable(s);
 CHECK(!strcmp(r.bp_file, SECOND_SOURCE) && r.bp_line[0] == 3,
       "an id of a file that has no breakpoint left was still its");
 end_session(s, conn, lfd, &rd);
}

/* A start with breakpoints in no file asks for none: the entry stop, then
   configurationDone. */
static void test_start_without_breakpoints_sends_no_setbreakpoints(void)
{
 char buf[ADAPTER_BUF];
 int seq, port = 0, lfd, conn;
 e_dap_reader rd;
 e_dap_session *s;

 e_dap_reader_init(&rd);
 lfd = listen_local(&port);
 CHECK(lfd >= 0, "cannot listen on 127.0.0.1");
 s = e_dap_start_tcp("127.0.0.1", port, "/tmp/p", NULL, NULL);
 conn = accept_engine(lfd);
 CHECK(s != NULL && conn >= 0, "loopback session not connected");
 if (!s || conn < 0)
  return;
 seq = expect_request(conn, &rd, "initialize");
 put(conn, buf, response(buf, seq, "initialize", 1, ""));
 pump_start_when_readable(s);
 seq = expect_request(conn, &rd, "launch");
 put(conn, buf, response(buf, seq, "launch", 1, ""));
 pump_start_when_readable(s);
 put(conn, buf, frame(buf, INITIALIZED_EVENT));
 pump_start_when_readable(s);
 seq = expect_request(conn, &rd, "configurationDone");
 put(conn, buf, response(buf, seq, "configurationDone", 1, ""));
 CHECK(pump_start_when_readable(s) == E_DAP_START_READY, "start not ready");
 e_dap_close(s);
 close(conn);
 close(lfd);
 e_dap_reader_free(&rd);
}

/* The start machine's rows hold on a wire that delivers late.
   @scenario SC-child-wait-09 */
static void test_the_start_machine_holds_on_a_slow_wire(void)
{
 wire_delay_ms = WIRE_DELAY_MS;
 test_start_machine();
 wait_for_late_writers();
 wire_delay_ms = 0;
}

/* @scenario SC-child-wait-14 */
/* The end request (a SIGTERM or SIGHUP the caller turned into a readable
   descriptor) gives up a start whose adapter never answers at once, not at
   the start's budget. */
static int end_was_requested;

static int end_requested_now(void)
{
 return end_was_requested;
}

static void test_the_end_request_gives_up_the_start_at_once(void)
{
 e_dap_session *s;
 int endp[2];
 long t0, took;

 CHECK(pipe(endp) == 0, "pipe for the end request");
 CHECK(write(endp[1], "x", 1) == 1, "raise the end request");
 end_was_requested = 1;
 e_dap_set_end_watch(endp[0], end_requested_now, NULL);
 e_dap_sync_budget_set(E_DAP_SYNC_START, ROW_START_BUDGET_MS);
 t0 = ms_now();
 s = fake_session(FAKE_MUTE, "/nonexistent");
 took = ms_now() - t0;
 e_dap_sync_budget_set(E_DAP_SYNC_START, 0);
 e_dap_set_end_watch(-1, NULL, NULL);
 end_was_requested = 0;
 close(endp[0]);
 close(endp[1]);
 CHECK(s == NULL, "a start given up by the end request was taken as started");
 if (s)
  e_dap_close(s);
 CHECK(took < test_scaled_ms(ROW_START_BUDGET_MS) - ROW_EARLY_MS,
       "the end request did not give the start up before its budget");
 CHECK(strstr(e_dap_sync_last_wait(), "the end was requested") != NULL,
       e_dap_sync_last_wait());
}

/* A request bigger than the adapter's pipe, sent while the adapter is not
   reading, is flushed by the wait and answered: the engine queues what the
   pipe did not take, and only a wait on the loop writes it out.
   @scenario SC-child-wait-13 */
static void test_a_request_bigger_than_the_pipe_is_flushed_by_the_wait(void)
{
 e_dap_session *s = fake_session(FAKE_SLOWREAD, "/nonexistent");
 char *expr, *val;

 CHECK(s != NULL, "the fake adapter did not answer initialize");
 if (!s)
  return;
 expr = malloc(BIG_REQUEST_BYTES + 1);
 if (!expr)
 {
  e_dap_close(s);
  return;
 }
 memset(expr, 'a', BIG_REQUEST_BYTES);
 expr[BIG_REQUEST_BYTES] = '\0';
 e_dap_sync_budget_set(E_DAP_SYNC_REQUEST, BIG_REQUEST_BUDGET_MS);
 val = e_dap_evaluate(s, expr);
 e_dap_sync_budget_set(E_DAP_SYNC_REQUEST, 0);
 CHECK(val && !strcmp(val, "ok"), "the big request was not flushed and "
       "answered");
 free(val);
 free(expr);
 e_dap_close(s);
}

int main(int argc, char **argv)
{
 if (argc >= 4 && !strcmp(argv[1], FAKE_FLAG))
  return fake_adapter(argv[2], argv[3]);
 if (!realpath(argv[0], self_path))
  snprintf(self_path, sizeof self_path, "%s", argv[0]);
 signal(SIGPIPE, SIG_IGN);
 RUN(test_build);
 RUN(test_whole_frame);
 RUN(test_split_frame);
 RUN(test_two_frames);
 RUN(test_malformed_resyncs);
 RUN(test_start_machine);
 RUN(test_start_refused);
 RUN(test_pump_going_stopped_ended);
 RUN(test_only_a_launched_local_program_is_named);
 RUN(test_program_output_starts_at_the_process_event);
 RUN(test_a_program_with_a_terminal_keeps_the_adapters_stdout_out);
 RUN(test_the_last_line_comes_before_the_disconnect);
 RUN(test_a_refused_last_line_question_ends_the_program);
 RUN(test_an_unanswered_line_question_holds_no_key);
 RUN(test_a_program_with_a_terminal_is_never_asked_for_its_line);
 RUN(test_the_end_waits_for_its_own_line_mark);
 RUN(test_a_programs_line_shaped_as_gdbs_word_is_shown);
 RUN(test_gdbs_word_glued_to_an_unfinished_line_is_cut_off);
 RUN(test_gdbs_word_for_a_mark_set_while_it_runs_is_not_shown);
 RUN(test_a_word_that_never_came_is_not_waited_for_for_ever);
 RUN(test_a_long_line_is_searched_once);
 RUN(test_gdbs_word_before_the_stop_is_located_is_not_shown);
 RUN(test_late_breakpoints_during_stack_trace);
 RUN(test_a_breakpoint_not_taken_with_no_words_says_so);
 RUN(test_frame_path_longer_than_1023_is_kept_whole);
 RUN(test_events_during_evaluate_are_delivered);
 RUN(test_late_breakpoints_during_the_stops_location);
 RUN(test_stop_before_the_resume_answer_is_the_stop);
 RUN(test_a_pause_that_stopped_nothing_is_asked_again);
 RUN(test_a_pause_that_met_a_breakpoint_may_come_in_the_next_run);
 RUN(test_pause_stop_whatever_its_reason);
 RUN(test_lldb_stop_of_two_threads);
 RUN(test_lldb_second_hit_of_a_stop_is_shown_by_the_next_run);
 RUN(test_lldb_another_breakpoint_of_a_thread_is_a_new_hit);
 RUN(test_lldb_run_goes_on_past_the_end_of_a_cut_step);
 RUN(test_lldb_step_goes_on_past_another_threads_old_step);
 RUN(test_lldb_own_step_beside_an_old_one_is_shown);
 RUN(test_lldb_pause_at_the_end_of_an_old_step_is_kept);
 RUN(test_lldb_finish_shows_a_kept_hit_first);
 RUN(test_lldb_run_shows_the_hit_of_each_of_many_threads);
 RUN(test_lldb_a_step_shows_a_kept_hit_first);
 RUN(test_lldb_a_kept_hit_follows_the_users_marks);
 RUN(test_lldb_a_refused_run_after_a_step_is_told);
 RUN(test_lldb_a_first_stop_called_a_step_is_told);
 RUN(test_lldb_finish_ending_beside_an_old_step_is_shown);
 RUN(test_pause_on_a_way_out_stops_at_the_next_call);
 RUN(test_a_function_in_its_caller_is_left_by_the_adapters_step);
 RUN(test_stop_read_with_the_starts_last_answer);
 RUN(test_answer_read_with_an_evaluate_answer);
 RUN(test_refused_continue_is_a_stop_where_it_was);
 RUN(test_a_request_the_adapter_cannot_take_is_not_sent);
 RUN(test_a_failed_send_by_callback_registers_nothing);
 RUN(test_evaluate_names_the_stopped_frame);
 RUN(test_pump_before_the_start_is_ready_never_blocks);
 RUN(test_eof_in_the_middle_of_a_message_ends_the_pump);
 RUN(test_disconnect_answered_through_the_pump);
 RUN(test_late_location_during_quit_does_not_stop_it);
 RUN(test_close_waits_for_the_disconnect_answer);
 RUN(test_close_kills_an_adapter_that_never_answers);
 RUN(test_close_terms_before_it_kills);
 RUN(test_close_does_not_spin_on_an_adapter_that_closed_its_pipes);
 RUN(test_close_hangs_up_before_the_ladder);
 RUN(test_close_does_not_wait_for_a_peer_it_did_not_start);
 RUN(test_close_ends_under_an_adapter_that_floods);
 RUN(test_an_adapter_reaped_but_not_reported_is_known_gone_with_its_status);
 RUN(test_evaluate_answered_by_callback_while_events_come);
 RUN(test_answer_for_a_request_given_up_is_dropped);
 RUN(test_deadline_ends_a_request);
 RUN(test_next_deadline_counts_from_its_own_send);
 RUN(test_forgotten_session_leaves_the_hosts_timers_alone);
 RUN(test_quit_during_the_start_asks_nothing_more);
 RUN(test_requester_runs_a_two_step_chain);
 RUN(test_long_watch_expression_goes_out_whole);
 RUN(test_open_fails_within_the_budget_when_the_adapter_never_answers);
 RUN(test_open_fails_at_once_when_the_adapter_dies_before_answering);
 RUN(test_open_fails_at_once_when_a_process_keeps_the_dead_adapters_pipe);
 RUN(test_a_right_answer_in_the_pipe_is_not_lost_with_the_queue);
 RUN(test_a_late_answer_that_closes_the_session_does_not_free_it_under_the_read);
 RUN(test_a_request_sent_from_the_callback_after_the_end_is_refused);
 RUN(test_a_callback_that_closes_the_session_does_not_free_it_under_the_end);
 RUN(test_a_write_that_fails_tells_the_request_out);
 RUN(test_a_queued_write_that_fails_tells_the_requests);
 RUN(test_an_adapter_that_exits_tells_the_request_out);
 RUN(test_a_request_ends_at_its_budget);
 RUN(test_the_run_wait_ends_at_its_budget);
 RUN(test_the_start_machine_holds_on_a_slow_wire);
 RUN(test_output_after_the_end_events_reaches_the_host_first);
 RUN(test_stdio_end_is_told_at_the_adapters_end);
 RUN(test_stdio_end_is_told_within_the_bound);
 RUN(test_the_end_follows_a_burst_of_output);
 RUN(test_the_end_is_told_when_a_process_holds_the_output);
 RUN(test_an_adapter_that_closes_its_output_then_exits_has_its_status);
 RUN(test_an_adapter_that_closes_its_output_and_lives_on_is_ended);
 RUN(test_an_adapter_known_gone_is_not_waited_for);
 RUN(test_start_sends_one_setbreakpoints_per_file);
 RUN(test_start_holds_more_breakpoints_than_any_bound);
 RUN(test_the_last_breakpoint_of_a_file_forgets_its_ids);
 RUN(test_start_without_breakpoints_sends_no_setbreakpoints);
 RUN(test_a_request_bigger_than_the_pipe_is_flushed_by_the_wait);
 RUN(test_the_end_request_gives_up_the_start_at_once);
 test_watchdog_disarm();
 if (failures)
 {
  printf("test_dap: %d FAILURE(S)\n", failures);
  return 1;
 }
 printf("PASS: DAP transport (build + whole/split/two/malformed frames), "
        "start machine (split, two frames, initialized after launch, "
        "refusal), run pump (going/stopped/ended, late breakpoint answers, "
        "events during waits, stop before its resume answer, pause, stops "
        "read with the start's last answer, an answer read with evaluate's, "
        "refused continue, evaluate's frame, no block before ready, end in "
        "mid-message, the program named only when launched here, its output "
        "from the event that names it), quit (answered, silent, SIGTERM before SIGKILL, "
        "a late stop location, an adapter that floods, during the start, "
        "a forgotten session's timers) and requests by callback (an answer "
        "among events, a late answer dropped, the deadline, the next one's "
        "deadline, a two-step chain, a long expression whole)\n");
 return 0;
}
