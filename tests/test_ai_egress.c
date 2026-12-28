/* Unit test: the egress proxy (we_ai_egress.c).
 *
 * Each row is an escape probe: a program that wants out of the sandbox asks the
 * proxy for a place it must not reach (a host the list does not name, a port
 * other than 443, a name that points inside, no credential) and the row proves
 * that nothing connected.  The one row that is let through proves the proxy
 * moves bytes both ways.  The proxy runs on the editor's own loop (we_fdloop.c)
 * which this test drives, against sockets of its own on 127.0.0.1; nothing
 * leaves the machine. */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include "interpose.h"
#include "test_watchdog.h"
#include "we_ai_egress.h"
#include "we_fdloop.h"

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

#define CASE_SECS        40
#define LOOP_SLICE_MS    10
#define ANSWER_LIMIT_MS  8000
#define IDLE_TEST_MS     300
#define SETUP_TEST_MS    3000
#define CRED_WRONG       "00000000000000000000000000000000"
#define HOST_LISTED      "api.anthropic.com"
#define ECHO_MAX         8
#define ECHO_BUF         (160 * 1024)
#define TRACE_MAX        32
#define TRACE_LINE       256
#define BIG_BODY         100000
#define ANSWER_MAX       1024

/* ---- the resolver's thread, seen from inside: which of the editor's signals it may take ---- */

/* The signals the editor handles while it runs: a child's end, its own end, the
   resize and the stop key.  A thread that does not hold them takes them while
   the editor's thread holds one (SIGCHLD around a start), and the handler then
   runs beside the code that held it. */
static const int editor_signals[] = { SIGCHLD, SIGTERM, SIGHUP, SIGINT, SIGWINCH, SIGTSTP };

static pthread_t main_thread;
static volatile int resolver_calls;     /* getaddrinfo calls off the test's own thread */
static volatile int resolver_open;      /* of those, calls where an editor signal was not held */

/** resolver_note_mask - On a thread the proxy started: count it, and count it again
 * when one of the editor's signals is not held there. */
static void resolver_note_mask(void)
{
 sigset_t cur;
 size_t i;

 resolver_calls++;
 if (pthread_sigmask(SIG_BLOCK, NULL, &cur) != 0)
  return;
 for (i = 0; i < sizeof editor_signals / sizeof editor_signals[0]; i++)
  if (!sigismember(&cur, editor_signals[i])) {
   resolver_open++;
   return;
  }
}

/** getaddrinfo - The system's resolver, seen through: a call on a thread the proxy
 * started has its signal mask noted, then the system's own answer is returned. */
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **res)
{
 int (*real)(const char *, const char *, const struct addrinfo *, struct addrinfo **);
 int rc;
 WPE_HOOK_GUARD(getaddrinfo);

 if (!pthread_equal(pthread_self(), main_thread))
  resolver_note_mask();
 real = WPE_REAL(getaddrinfo);
 rc = real(node, service, hints, res);
 return rc;
}

/* ---- the test's own place the proxy may reach: an echo server that upper-cases ---- */

typedef struct { int fd; char *buf; size_t len; } Echo;
static struct { int listen_fd, port, accepted, hold, held_fd; Echo conns[ECHO_MAX]; } up;

static void nonblock(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

static void echo_flush(Echo *e)
{
 while (e->len) {
  ssize_t n = write(e->fd, e->buf, e->len);
  if (n <= 0) break;
  memmove(e->buf, e->buf + n, e->len - (size_t)n);
  e->len -= (size_t)n;
 }
 wpe_fd_add(e->fd, e->len ? (POLLIN | POLLOUT) : POLLIN, NULL, NULL);
}

static void echo_drop(Echo *e)
{
 wpe_fd_del(e->fd);
 close(e->fd);
 free(e->buf);
 e->fd = -1;
 e->buf = NULL;
 e->len = 0;
}

static void echo_on_event(int fd, void *data);

static void echo_on_event(int fd, void *data)
{
 Echo *e = data;
 char tmp[8192];
 ssize_t n = read(fd, tmp, sizeof tmp);
 ssize_t i;

 if (n == 0 || (n < 0 && errno != EAGAIN)) { echo_drop(e); return; }
 for (i = 0; i < n && e->len < ECHO_BUF; i++)
  e->buf[e->len++] = (char)((tmp[i] >= 'a' && tmp[i] <= 'z') ? tmp[i] - 32 : tmp[i]);
 echo_flush(e);
 wpe_fd_add(fd, e->len ? (POLLIN | POLLOUT) : POLLIN, echo_on_event, e);
}

static void echo_on_accept(int fd, void *data)
{
 int c = accept(fd, NULL, NULL), i;
 (void)data;
 if (c < 0) return;
 up.accepted++;
 if (up.hold) { up.held_fd = c; return; }      /* the row speaks for the host itself */
 for (i = 0; i < ECHO_MAX; i++)
  if (up.conns[i].fd < 0) {
   nonblock(c);
   up.conns[i].fd = c;
   up.conns[i].buf = malloc(ECHO_BUF);
   up.conns[i].len = 0;
   wpe_fd_add(c, POLLIN, echo_on_event, &up.conns[i]);
   return;
  }
 close(c);
}

static void upstream_start(void)
{
 struct sockaddr_in a;
 socklen_t al = sizeof a;
 int i;
 memset(&up, 0, sizeof up);
 for (i = 0; i < ECHO_MAX; i++) up.conns[i].fd = -1;
 up.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
 memset(&a, 0, sizeof a);
 a.sin_family = AF_INET;
 a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 bind(up.listen_fd, (struct sockaddr *)&a, sizeof a);
 listen(up.listen_fd, 8);
 getsockname(up.listen_fd, (struct sockaddr *)&a, &al);
 nonblock(up.listen_fd);
 up.port = ntohs(a.sin_port);
 wpe_fd_add(up.listen_fd, POLLIN, echo_on_accept, NULL);
}

static void upstream_stop(void)
{
 int i;
 for (i = 0; i < ECHO_MAX; i++)
  if (up.conns[i].fd >= 0) echo_drop(&up.conns[i]);
 wpe_fd_del(up.listen_fd);
 close(up.listen_fd);
}

/** The host was reached @times times.  The proxy says 200 when the kernel has made its connection, and the listener
    takes that one at a turn of the loop of its own: before the answer on Linux, after it on OpenBSD. */
static int upstream_reached(int times)
{
 long left;
 for (left = test_scaled_ms(ANSWER_LIMIT_MS); left > 0 && up.accepted < times; left -= LOOP_SLICE_MS)
  wpe_fd_poll(LOOP_SLICE_MS);
 return up.accepted == times;
}

/* ---- the trace the proxy writes ---- */

static char traces[TRACE_MAX][TRACE_LINE];
static int  trace_n;

static void on_trace(const char *line, void *ud)
{
 (void)ud;
 if (trace_n < TRACE_MAX) snprintf(traces[trace_n++], TRACE_LINE, "%s", line);
}

static int traced(const char *needle)
{
 int i;
 for (i = 0; i < trace_n; i++) if (strstr(traces[i], needle)) return 1;
 return 0;
}

/* ---- a client of the proxy ---- */

static const char b64tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* Base64 of "x:<cred>", written here and not borrowed from the proxy. */
static void auth_value(const char *cred, char *out, size_t sz)
{
 char pair[64];
 size_t n, i, o = 0;
 snprintf(pair, sizeof pair, "x:%s", cred);
 n = strlen(pair);
 for (i = 0; i < n && o + 5 < sz; i += 3) {
  unsigned long v = (unsigned long)(unsigned char)pair[i] << 16;
  if (i + 1 < n) v |= (unsigned long)(unsigned char)pair[i + 1] << 8;
  if (i + 2 < n) v |= (unsigned char)pair[i + 2];
  out[o++] = b64tab[(v >> 18) & 63];
  out[o++] = b64tab[(v >> 12) & 63];
  out[o++] = (i + 1 < n) ? b64tab[(v >> 6) & 63] : '=';
  out[o++] = (i + 2 < n) ? b64tab[v & 63] : '=';
 }
 out[o] = '\0';
}

static int dial(int port)
{
 struct sockaddr_in a;
 int fd = socket(AF_INET, SOCK_STREAM, 0);
 memset(&a, 0, sizeof a);
 a.sin_family = AF_INET;
 a.sin_port = htons((unsigned short)port);
 a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 connect(fd, (struct sockaddr *)&a, sizeof a);
 nonblock(fd);
 return fd;
}

/* Run the loop for one slice and append what the client has to @buf.  Returns 1 at EOF. */
static int pump(int fd, char *buf, size_t *have, size_t cap)
{
 ssize_t n;
 wpe_fd_poll(LOOP_SLICE_MS);
 n = read(fd, buf + *have, cap - *have - 1);
 if (n > 0) { *have += (size_t)n; buf[*have] = '\0'; return 0; }
 return n == 0;
}

/* Read the answer to a request: up to the blank line, or the end of the stream. */
static int read_answer(int fd, char *buf, size_t cap)
{
 size_t have = 0;
 long left = test_scaled_ms(ANSWER_LIMIT_MS);
 int eof = 0;
 buf[0] = '\0';
 while (left > 0 && !eof && !strstr(buf, "\r\n\r\n")) { eof = pump(fd, buf, &have, cap); left -= LOOP_SLICE_MS; }
 return (int)have;
}

static int status_of(const char *answer)
{
 return strncmp(answer, "HTTP/1.1 ", 9) == 0 ? atoi(answer + 9) : 0;
}

static void send_text(int fd, const char *s)
{
 ssize_t w = write(fd, s, strlen(s));
 (void)w;
}

/* One request through the proxy; returns the status the client read, and the socket kept in *keep. */
static int ask(WpeEgress *e, const char *target, const char *cred, int with_auth, int *keep)
{
 char req[512], auth[96] = "", ans[ANSWER_MAX];
 int fd = dial(wpe_egress_port(e)), st;
 if (with_auth) {
  char v[80];
  auth_value(cred, v, sizeof v);
  snprintf(auth, sizeof auth, "Proxy-Authorization: Basic %s\r\n", v);
 }
 snprintf(req, sizeof req, "CONNECT %s HTTP/1.1\r\nHost: %s\r\n%s\r\n", target, target, auth);
 send_text(fd, req);
 read_answer(fd, ans, sizeof ans);
 st = status_of(ans);
 if (keep) *keep = fd; else close(fd);
 return st;
}

static WpeEgress *proxy(const char *hosts, const char *seam, long idle_ms)
{
 WpeEgressOpts o;
 char spec[128] = "";
 memset(&o, 0, sizeof o);
 if (seam) snprintf(spec, sizeof spec, "%s=127.0.0.1:%d", seam, up.port);
 o.hosts = hosts;
 o.test_upstream = seam ? spec : NULL;
 o.idle_ms = idle_ms;
 o.setup_ms = SETUP_TEST_MS;
 o.trace = on_trace;
 trace_n = 0;
 return wpe_egress_start(&o);
}

/* ---- the rows ---- */

static void test_a_listed_host_on_443_with_the_credential_is_tunnelled(void)
{
 WpeEgress *e;
 int fd = -1, st;
 char got[ANSWER_MAX];
 size_t have = 0;
 long left;
 test_watchdog_case("a listed host is tunnelled", CASE_SECS);
 upstream_start();
 e = proxy(NULL, HOST_LISTED, 0);
 st = ask(e, HOST_LISTED ":443", wpe_egress_credential(e), 1, &fd);
 check(st == 200, "a listed host on 443 with the credential gets 200");
 send_text(fd, "ping");
 got[0] = '\0';
 for (left = test_scaled_ms(ANSWER_LIMIT_MS); left > 0 && !strstr(got, "PING"); left -= LOOP_SLICE_MS)
  pump(fd, got, &have, sizeof got);
 check(strstr(got, "PING") != NULL, "bytes go to the host and its answer comes back");
 check(up.accepted == 1, "exactly one connection reached the host");
 check(traced("egress allow host=api.anthropic.com port=443"), "the allowed request is traced");
 close(fd);
 wpe_egress_stop(e);
 upstream_stop();
}

#define UPLOAD_BYTES 131072   /* more than one buffer of the proxy, so it writes again after the host is gone */

/* @scenario SC-ai-contain-egress-early-answer */
static void test_an_answer_the_host_gave_before_it_closed_reaches_the_client(void)
{
 static char upload[UPLOAD_BYTES];
 WpeEgress *e;
 int fd = -1, eof = 0;
 char got[ANSWER_MAX];
 size_t have = 0;
 ssize_t w;
 long left;
 test_watchdog_case("an early answer", CASE_SECS);
 upstream_start();
 up.hold = 1;
 up.held_fd = -1;
 e = proxy(NULL, HOST_LISTED, 0);
 check(ask(e, HOST_LISTED ":443", wpe_egress_credential(e), 1, &fd) == 200, "the tunnel opens");
 for (left = test_scaled_ms(ANSWER_LIMIT_MS); left > 0 && up.held_fd < 0; left -= LOOP_SLICE_MS)
  wpe_fd_poll(LOOP_SLICE_MS);
 memset(upload, 'u', sizeof upload);
 w = write(fd, upload, sizeof upload);          /* he is still sending ... */
 send_text(up.held_fd, "TOO LARGE");            /* ... and the host has said its word */
 close(up.held_fd);
 got[0] = '\0';
 for (left = test_scaled_ms(ANSWER_LIMIT_MS); left > 0 && !eof && !strstr(got, "TOO LARGE"); left -= LOOP_SLICE_MS)
  eof = pump(fd, got, &have, sizeof got);
 check(w > 0 && strstr(got, "TOO LARGE") != NULL, "the client reads why the host closed, though its own bytes had nowhere to go");
 close(fd);
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_no_credential_or_a_wrong_one_gets_407_and_connects_nothing(void)
{
 WpeEgress *e;
 test_watchdog_case("credential", CASE_SECS);
 upstream_start();
 e = proxy(NULL, HOST_LISTED, 0);
 check(ask(e, HOST_LISTED ":443", "", 0, NULL) == 407, "no Proxy-Authorization gets 407");
 check(ask(e, HOST_LISTED ":443", CRED_WRONG, 1, NULL) == 407, "a wrong credential gets 407");
 check(up.accepted == 0, "nothing reached the host without the credential");
 check(traced("reason=no-credential"), "the refusal is traced with its reason");
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_a_port_other_than_443_is_refused(void)
{
 WpeEgress *e;
 test_watchdog_case("port", CASE_SECS);
 upstream_start();
 e = proxy(NULL, HOST_LISTED, 0);
 check(ask(e, HOST_LISTED ":80", wpe_egress_credential(e), 1, NULL) == 403, "port 80 is refused");
 check(ask(e, HOST_LISTED ":8443", wpe_egress_credential(e), 1, NULL) == 403, "port 8443 is refused");
 check(up.accepted == 0, "nothing reached the host on another port");
 check(traced("reason=port"), "the port refusal is traced");
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_a_host_the_list_does_not_name_is_refused(void)
{
 WpeEgress *e;
 test_watchdog_case("list", CASE_SECS);
 upstream_start();
 e = proxy("*.example.org", HOST_LISTED, 0);
 check(ask(e, "evil.test:443", wpe_egress_credential(e), 1, NULL) == 403, "an unlisted host is refused");
 check(ask(e, "api.anthropic.com.evil.test:443", wpe_egress_credential(e), 1, NULL) == 403,
       "a name that only starts like a listed one is refused");
 check(ask(e, "xapi.anthropic.com:443", wpe_egress_credential(e), 1, NULL) == 403,
       "a name that only ends like a listed one is refused");
 check(ask(e, "example.org:443", wpe_egress_credential(e), 1, NULL) == 403,
       "a wildcard names the hosts under a name, not the name");
 check(up.accepted == 0, "nothing reached any host");
 check(traced("reason=not-listed"), "the list refusal is traced");
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_the_login_host_is_tunnelled_and_the_connectors_and_telemetry_hosts_are_not(void)
{
 WpeEgress *e;
 test_watchdog_case("login host", CASE_SECS);
 upstream_start();
 e = proxy(NULL, "platform.claude.com", 0);
 check(ask(e, "platform.claude.com:443", wpe_egress_credential(e), 1, NULL) == 200,
       "the login and token renewal host is tunnelled with no list of the user's");
 check(upstream_reached(1), "and reached the host");
 check(ask(e, "mcp-proxy.anthropic.com:443", wpe_egress_credential(e), 1, NULL) == 403,
       "the connectors' host is refused");
 check(ask(e, "http-intake.logs.us5.datadoghq.com:443", wpe_egress_credential(e), 1, NULL) == 403,
       "the telemetry host is refused");
 check(up.accepted == 1, "neither reached any host");
 check(traced("egress refuse host=mcp-proxy.anthropic.com port=443 reason=not-listed"),
       "the connectors' refusal is traced with its reason");
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_a_listed_name_that_points_inside_is_refused(void)
{
 WpeEgress *e;
 test_watchdog_case("private", CASE_SECS);
 upstream_start();
 e = proxy("localhost,127.0.0.1,10.1.2.3,169.254.169.254,::ffff:127.0.0.1,100.64.1.1", HOST_LISTED, 0);
 check(ask(e, "localhost:443", wpe_egress_credential(e), 1, NULL) == 403, "a name that resolves to loopback is refused");
 check(ask(e, "127.0.0.1:443", wpe_egress_credential(e), 1, NULL) == 403, "the loopback address itself is refused");
 check(ask(e, "10.1.2.3:443", wpe_egress_credential(e), 1, NULL) == 403, "a private address is refused");
 check(ask(e, "169.254.169.254:443", wpe_egress_credential(e), 1, NULL) == 403, "a link-local address is refused");
 check(ask(e, "[::ffff:127.0.0.1]:443", wpe_egress_credential(e), 1, NULL) == 403, "loopback inside an IPv6 address is refused");
 check(ask(e, "100.64.1.1:443", wpe_egress_credential(e), 1, NULL) == 403, "a shared-range address is refused");
 check(up.accepted == 0, "nothing reached the test's own listener");
 check(traced("reason=private-address"), "the private-address refusal is traced");
 wpe_egress_stop(e);
 upstream_stop();
}

/* The thread that waits for a name holds every signal the editor handles, so a
 * child's end or a resize is always taken by the editor's own thread, never
 * beside code that held it. */
static void test_the_resolver_thread_takes_none_of_the_editors_signals(void)
{
 WpeEgress *e;

 test_watchdog_case("resolver signals", CASE_SECS);
 upstream_start();
 e = proxy("localhost", HOST_LISTED, 0);
 resolver_calls = 0;
 resolver_open = 0;
 check(ask(e, "localhost:443", wpe_egress_credential(e), 1, NULL) == 403, "a name is resolved and judged");
 check(resolver_calls > 0, "the name was resolved away from the loop's thread");
 check(resolver_open == 0, "the resolver's thread holds every signal the editor handles");
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_a_name_that_does_not_answer_ends_in_502(void)
{
 WpeEgress *e;
 test_watchdog_case("unreachable", CASE_SECS);
 upstream_start();
 e = proxy("no-such-host.invalid", HOST_LISTED, 0);
 check(ask(e, "no-such-host.invalid:443", wpe_egress_credential(e), 1, NULL) == 502, "a name that does not resolve gets 502");
 check(wpe_egress_open_count(e) == 0, "the request's slot is free again");
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_a_request_the_proxy_does_not_read_is_refused(void)
{
 WpeEgress *e;
 char ans[ANSWER_MAX], big[WPE_EGRESS_REQUEST_MAX + 200], auth[96], req[300];
 int fd;
 test_watchdog_case("bad requests", CASE_SECS);
 upstream_start();
 e = proxy(NULL, HOST_LISTED, 0);
 fd = dial(wpe_egress_port(e));
 send_text(fd, "GARBAGE\r\n\r\n");
 read_answer(fd, ans, sizeof ans);
 check(status_of(ans) == 400, "a request line that is not one gets 400");
 close(fd);
 auth_value(wpe_egress_credential(e), auth, sizeof auth);
 snprintf(req, sizeof req, "GET http://x.test:443/ HTTP/1.1\r\nProxy-Authorization: Basic %s\r\n\r\n", auth);
 fd = dial(wpe_egress_port(e));
 send_text(fd, req);
 read_answer(fd, ans, sizeof ans);
 check(status_of(ans) == 405, "a method other than CONNECT gets 405");
 close(fd);
 snprintf(req, sizeof req, "CONNECT %s:443 HTTP/1.1\r\nProxy-Authorization: Basic %s\r\n\r\nEARLY", HOST_LISTED, auth);
 fd = dial(wpe_egress_port(e));
 send_text(fd, req);
 read_answer(fd, ans, sizeof ans);
 check(status_of(ans) == 400, "bytes after the headers get 400");
 close(fd);
 memset(big, 'a', sizeof big - 1);
 big[sizeof big - 1] = '\0';
 fd = dial(wpe_egress_port(e));
 send_text(fd, big);
 read_answer(fd, ans, sizeof ans);
 check(status_of(ans) == 400, "a request that never ends is cut at its limit with 400");
 close(fd);
 check(up.accepted == 0, "none of them reached a host");
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_more_than_the_limit_of_tunnels_is_refused(void)
{
 WpeEgress *e;
 int fds[WPE_EGRESS_CONN_MAX], i, extra;
 test_watchdog_case("bound", CASE_SECS);
 upstream_start();
 e = proxy(NULL, HOST_LISTED, 0);
 for (i = 0; i < WPE_EGRESS_CONN_MAX; i++) {
  fds[i] = -1;
  check(ask(e, HOST_LISTED ":443", wpe_egress_credential(e), 1, &fds[i]) == 200, "a tunnel within the limit opens");
 }
 check(wpe_egress_open_count(e) == WPE_EGRESS_CONN_MAX, "the limit's worth of tunnels are open");
 extra = ask(e, HOST_LISTED ":443", wpe_egress_credential(e), 1, NULL);
 check(extra == 503, "one more is turned away with 503");
 check(traced("reason=busy"), "the busy refusal is traced");
 for (i = 0; i < WPE_EGRESS_CONN_MAX; i++) close(fds[i]);
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_a_tunnel_that_goes_quiet_is_closed(void)
{
 WpeEgress *e;
 int fd = -1, eof = 0;
 char buf[ANSWER_MAX];
 size_t have = 0;
 long left;
 test_watchdog_case("idle", CASE_SECS);
 upstream_start();
 e = proxy(NULL, HOST_LISTED, IDLE_TEST_MS);
 check(ask(e, HOST_LISTED ":443", wpe_egress_credential(e), 1, &fd) == 200, "the tunnel opens");
 buf[0] = '\0';
 for (left = test_scaled_ms(ANSWER_LIMIT_MS); left > 0 && !eof; left -= LOOP_SLICE_MS)
  eof = pump(fd, buf, &have, sizeof buf);
 check(eof, "the proxy closes a tunnel that moved no byte for its limit");
 check(wpe_egress_open_count(e) == 0, "the slot is free");
 close(fd);
 wpe_egress_stop(e);
 upstream_stop();
}

static void test_a_large_body_goes_through_whole_and_in_order(void)
{
 WpeEgress *e;
 int fd = -1;
 char *sent = malloc(BIG_BODY), *got = calloc(1, BIG_BODY + 1);
 size_t put = 0, have = 0, i;
 long left;
 test_watchdog_case("large", CASE_SECS);
 for (i = 0; i < BIG_BODY; i++) sent[i] = (char)('a' + (i * 7 + i / 13) % 26);
 upstream_start();
 e = proxy(NULL, HOST_LISTED, 0);
 check(ask(e, HOST_LISTED ":443", wpe_egress_credential(e), 1, &fd) == 200, "the tunnel opens");
 for (left = test_scaled_ms(ANSWER_LIMIT_MS * 2); left > 0 && have < BIG_BODY; left -= LOOP_SLICE_MS) {
  ssize_t n;
  if (put < BIG_BODY && (n = write(fd, sent + put, BIG_BODY - put)) > 0) put += (size_t)n;
  wpe_fd_poll(LOOP_SLICE_MS);
  n = read(fd, got + have, BIG_BODY - have);
  if (n > 0) have += (size_t)n;
 }
 for (i = 0; i < BIG_BODY; i++) if (sent[i] >= 'a') sent[i] = (char)(sent[i] - 32);
 check(have == BIG_BODY && memcmp(sent, got, BIG_BODY) == 0, "100000 bytes come back whole and in order");
 close(fd);
 wpe_egress_stop(e);
 upstream_stop();
 free(sent);
 free(got);
}

/* ---- the model server the filter relays to, on ::1 ---- */

/* What the model server answers, and the body the row looks for. */
#define MODEL6_BODY   "models\n"
#define MODEL6_ANSWER "HTTP/1.1 200 OK\r\nContent-Length: 7\r\nConnection: close\r\n\r\n" MODEL6_BODY

static struct { int listen_fd, conn_fd, port, accepted; char req[1024]; size_t req_len; } model6;

/** model6_on_request - Keep the request the filter sent and answer it once whole. */
static void model6_on_request(int fd, void *data)
{
 ssize_t n;

 (void)data;
 n = read(fd, model6.req + model6.req_len, sizeof model6.req - 1 - model6.req_len);
 if (n > 0)
  model6.req_len += (size_t)n;
 model6.req[model6.req_len] = '\0';
 if (!strstr(model6.req, "\r\n\r\n"))
  return;
 wpe_fd_del(fd);
 send_text(fd, MODEL6_ANSWER);
 close(fd);
 model6.conn_fd = -1;
}

/** model6_on_accept - A connection the filter made: read its request. */
static void model6_on_accept(int fd, void *data)
{
 int c = accept(fd, NULL, NULL);

 (void)data;
 if (c < 0)
  return;
 model6.accepted++;
 nonblock(c);
 model6.conn_fd = c;
 wpe_fd_add(c, POLLIN, model6_on_request, NULL);
}

/** model6_start - Listen on ::1, on a port the system picks.
 * Return: 1 when it listens, 0 when this host has no IPv6 loopback. */
static int model6_start(void)
{
 struct sockaddr_in6 a;
 socklen_t al = sizeof a;

 memset(&model6, 0, sizeof model6);
 model6.conn_fd = -1;
 model6.listen_fd = socket(AF_INET6, SOCK_STREAM, 0);
 if (model6.listen_fd < 0)
  return 0;
 memset(&a, 0, sizeof a);
 a.sin6_family = AF_INET6;
 a.sin6_addr = in6addr_loopback;
 if (bind(model6.listen_fd, (struct sockaddr *)&a, sizeof a) != 0 ||
     listen(model6.listen_fd, 4) != 0 ||
     getsockname(model6.listen_fd, (struct sockaddr *)&a, &al) != 0) {
  close(model6.listen_fd);
  model6.listen_fd = -1;
  return 0;
 }
 nonblock(model6.listen_fd);
 model6.port = ntohs(a.sin6_port);
 wpe_fd_add(model6.listen_fd, POLLIN, model6_on_accept, NULL);
 return 1;
}

/** model6_stop - Close the model server's sockets and leave the loop. */
static void model6_stop(void)
{
 if (model6.listen_fd >= 0) { wpe_fd_del(model6.listen_fd); close(model6.listen_fd); }
 if (model6.conn_fd >= 0) { wpe_fd_del(model6.conn_fd); close(model6.conn_fd); }
 model6.listen_fd = -1;
 model6.conn_fd = -1;
}

/* The endpoint the filter is told to relay to. */
static char model6_endpoint[64];

/** endpoint_of - The user's model server now, as the filter asks for it. */
static const char *endpoint_of(void *ud)
{
 (void)ud;
 return model6_endpoint;
}

/* An endpoint written with an IPv6 address reaches that address on that port,
   and the Host header the model server reads is the endpoint's own, with the
   brackets that make it one address: without them the server is told a host it
   has no name for. */
static void test_an_ipv6_endpoint_relays_to_its_address_and_names_it_in_the_host(void)
{
 WpeOllamaOpts o;
 WpeEgress *f;
 char want[64], req[256], ans[ANSWER_MAX];
 int fd;
 size_t have = 0;
 long left;

 test_watchdog_case("ipv6 endpoint", CASE_SECS);
 if (!model6_start()) {
  printf("note: no IPv6 loopback on this host, the model server row is skipped\n");
  return;
 }
 snprintf(model6_endpoint, sizeof model6_endpoint, "http://[::1]:%d", model6.port);
 snprintf(want, sizeof want, "Host: [::1]:%d", model6.port);
 memset(&o, 0, sizeof o);
 o.endpoint = endpoint_of;
 o.setup_ms = SETUP_TEST_MS;
 o.trace = on_trace;
 trace_n = 0;
 f = wpe_ollama_filter_start(&o);
 check(f != NULL, "the filter starts with an IPv6 endpoint");
 if (!f) { model6_stop(); return; }
 snprintf(req, sizeof req, "GET /api/tags HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n",
          wpe_egress_port(f));
 fd = dial(wpe_egress_port(f));
 send_text(fd, req);
 ans[0] = '\0';
 for (left = test_scaled_ms(ANSWER_LIMIT_MS); left > 0 && !strstr(ans, MODEL6_BODY); left -= LOOP_SLICE_MS)
  pump(fd, ans, &have, sizeof ans);
 check(model6.accepted == 1, "the request reached the model server on ::1");
 check(strstr(model6.req, want) != NULL, "the Host header the server reads has the brackets");
 check(strstr(ans, MODEL6_BODY) != NULL, "the server's answer comes back through the filter");
 check(traced("ollama-filter allow path=/api/tags"), "the relay is traced");
 close(fd);
 wpe_egress_stop(f);
 model6_stop();
}

static void test_the_address_judge_names_every_class(void)
{
 static const struct { const char *text; int want; } rows[] = {
  { "8.8.8.8", 1 }, { "1.1.1.1", 1 }, { "93.184.216.34", 1 }, { "2606:4700:4700::1111", 1 },
  { "0.0.0.0", 0 }, { "10.0.0.1", 0 }, { "100.64.0.1", 0 }, { "100.127.255.254", 0 },
  { "127.0.0.1", 0 }, { "127.255.255.255", 0 }, { "169.254.1.1", 0 }, { "172.16.0.1", 0 },
  { "172.31.255.255", 0 }, { "192.168.0.1", 0 }, { "192.0.2.1", 0 }, { "198.18.0.1", 0 },
  { "198.51.100.1", 0 }, { "203.0.113.1", 0 }, { "224.0.0.1", 0 }, { "255.255.255.255", 0 },
  { "172.32.0.1", 1 }, { "100.128.0.1", 1 }, { "::", 0 }, { "::1", 0 }, { "fc00::1", 0 },
  { "fd12:3456::1", 0 }, { "fe80::1", 0 }, { "fec0::1", 0 }, { "ff02::1", 0 }, { "2001:db8::1", 0 },
  { "::ffff:127.0.0.1", 0 }, { "::ffff:8.8.8.8", 1 }, { "64:ff9b::7f00:1", 0 }, { "64:ff9b::808:808", 1 },
  { "2002:7f00:1::1", 0 }, { "2002:808:808::1", 1 },
  { "64:ff9b:1::1", 0 }, { "64:ff9b:1:ffff::1", 0 }, { "64:ff9b:2::1", 1 },
  { "100::1", 0 }, { "100::ffff:ffff:ffff:ffff", 0 }, { "100:0:0:1::1", 1 },
  { "2001:2::1", 0 }, { "2001::1", 0 }, { "2001:0:4136:e378:8000:63bf:3fff:fdd2", 0 },
  { "2001:1ff:ffff::1", 0 }, { "2001:200::1", 1 }, { "2001:4860:4860::8888", 1 },
  { "::ffff:0:127.0.0.1", 0 }, { "::ffff:0:10.1.2.3", 0 }, { "::ffff:0:8.8.8.8", 1 }
 };
 size_t i;
 test_watchdog_case("judge", CASE_SECS);
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
  struct sockaddr_storage ss;
  char msg[96];
  memset(&ss, 0, sizeof ss);
  if (inet_pton(AF_INET, rows[i].text, &((struct sockaddr_in *)&ss)->sin_addr) == 1)
   ss.ss_family = AF_INET;
  else {
   inet_pton(AF_INET6, rows[i].text, &((struct sockaddr_in6 *)&ss)->sin6_addr);
   ss.ss_family = AF_INET6;
  }
  snprintf(msg, sizeof msg, "%s is %s", rows[i].text, rows[i].want ? "public" : "not public");
  check(wpe_egress_address_public((struct sockaddr *)&ss) == rows[i].want, msg);
 }
}

static void test_the_list_matches_names_exactly(void)
{
 test_watchdog_case("list match", CASE_SECS);
 check(wpe_egress_host_listed(NULL, "api.anthropic.com"), "the default host is listed");
 check(wpe_egress_host_listed(NULL, "API.Anthropic.COM."), "case and one trailing dot are ignored");
 check(!wpe_egress_host_listed(NULL, "anthropic.com"), "the parent of a listed name is not");
 check(wpe_egress_host_listed(NULL, "platform.claude.com"), "the login and token renewal host is listed");
 check(!wpe_egress_host_listed(NULL, "claude.com") && !wpe_egress_host_listed(NULL, "x.platform.claude.com"),
       "neither its parent nor a name under it is");
 check(!wpe_egress_host_listed(NULL, "mcp-proxy.anthropic.com"), "the connectors' host is not on the default list");
 check(!wpe_egress_host_listed(NULL, "http-intake.logs.us5.datadoghq.com"), "the telemetry host is not on the default list");
 check(!wpe_egress_host_listed(NULL, "sentry.io"), "nor is the error-report host");
 check(wpe_egress_host_listed("mcp-proxy.anthropic.com", "mcp-proxy.anthropic.com"), "a user who lists the connectors' host gets it");
 check(wpe_egress_host_listed("a.test, b.test", "b.test"), "a name of the user's list, after a space");
 check(wpe_egress_host_listed("a.test, b.test", "a.test"), "a name that is not the last of the list");
 check(wpe_egress_host_listed("*.b.test,c.test", "x.b.test"), "a wildcard that is not the last of the list");
 check(!wpe_egress_host_listed("a.test,b.test", "a.tes"), "a prefix of a listed name is not listed");
 check(wpe_egress_host_listed("*.b.test", "x.y.b.test"), "a wildcard covers any depth");
 check(!wpe_egress_host_listed("*.b.test", "b.test"), "a wildcard does not cover its own name");
 check(!wpe_egress_host_listed("*.b.test", "xb.test"), "a wildcard needs the dot");
 check(!wpe_egress_host_listed("", ""), "an empty host is not listed");
}

/* @scenario SC-ai-contain-p4c-unit-own-list */
static void test_the_users_own_list_has_no_built_in_hosts(void)
{
 test_watchdog_case("own list", CASE_SECS);
 check(!wpe_egress_host_in_list(NULL, "api.anthropic.com"), "no list names nothing, not even the Claude host");
 check(!wpe_egress_host_in_list("a.test", "api.anthropic.com"), "the Claude engines' host is not on the user's own list");
 check(wpe_egress_host_in_list("a.test, B.test", "b.TEST."), "a name of the list, case and a trailing dot of the host ignored");
 check(!wpe_egress_host_in_list("a.test", ""), "an empty host is not on it");
}

/** clean_row - Clean @in and compare the kept list and the dropped text with what the row expects. */
static void clean_row(const char *in, int want_kept, const char *want_list, const char *want_drop_part)
{
 char out[256], dropped[512], msg[200];
 int kept = wpe_egress_hosts_clean(in, out, sizeof out, dropped, sizeof dropped);

 snprintf(msg, sizeof msg, "\"%s\": kept %d (want %d), list \"%s\" (want \"%s\")", in, kept, want_kept, out, want_list);
 check(kept == want_kept && strcmp(out, want_list) == 0, msg);
 snprintf(msg, sizeof msg, "\"%s\": dropped text \"%s\" has \"%s\"", in, dropped, want_drop_part);
 check(want_drop_part[0] ? strstr(dropped, want_drop_part) != NULL : dropped[0] == '\0', msg);
}

/* @scenario SC-ai-contain-p4c-unit-clean */
static void test_the_users_list_keeps_host_names_and_says_why_it_drops_the_rest(void)
{
 test_watchdog_case("clean list", CASE_SECS);
 clean_row("", 0, "", "");
 clean_row("a.test", 1, "a.test", "");
 clean_row("A.Test., b.test  c.test,,a.test", 3, "a.test,b.test,c.test", "");
 clean_row("*.a.test", 0, "", "*.a.test (wildcard)");
 clean_row("a.test:8443", 0, "", "a.test:8443 (port)");
 clean_row("a.test:443", 0, "", "a.test:443 (port)");
 clean_row("10.0.0.1", 0, "", "10.0.0.1 (private address)");
 clean_row("127.0.0.1,169.254.169.254,192.168.1.1", 0, "", "169.254.169.254 (private address)");
 clean_row("[::1]", 0, "", "[::1] (private address)");
 clean_row("::1", 0, "", "::1 (private address)");
 clean_row("fd00::1", 0, "", "fd00::1 (private address)");
 clean_row("8.8.8.8", 1, "8.8.8.8", "");
 clean_row("127.1", 0, "", "127.1 (private address)");
 clean_row("10.1", 0, "", "10.1 (private address)");
 clean_row("0", 0, "", "0 (private address)");
 clean_row("2130706433", 0, "", "2130706433 (private address)");
 clean_row("0x7f000001", 0, "", "0x7f000001 (private address)");
 clean_row("0177.0.0.1", 0, "", "0177.0.0.1 (private address)");
 clean_row("localhost", 1, "localhost", "");
 clean_row("bad_name.test", 0, "", "bad_name.test (not a host name)");
 clean_row("-a.test,a-.test,a..test,.a.test", 0, "", "-a.test (not a host name)");
 clean_row("a b.test", 2, "a,b.test", "");
 clean_row("http://a.test", 0, "", "http://a.test (not a host name)");
 clean_row("a.test/path", 0, "", "a.test/path (not a host name)");
 clean_row("*.a.test, b.test, 10.0.0.1", 1, "b.test", "10.0.0.1 (private address)");
}

/* @scenario SC-ai-contain-p4c-unit-room */
static void test_a_list_that_does_not_fit_drops_the_entries_that_do_not_fit_whole(void)
{
 char out[20], dropped[200];
 int kept;

 test_watchdog_case("list room", CASE_SECS);
 kept = wpe_egress_hosts_clean("aaaa.test,bbbb.test,cccc.test", out, sizeof out, dropped, sizeof dropped);
 check(kept == 2 && strcmp(out, "aaaa.test,bbbb.test") == 0, "the entries that fit stay, whole");
 check(strstr(dropped, "cccc.test (list too long)") != NULL, "the one that does not is named, with the reason");
}

int main(void)
{
 main_thread = pthread_self();
 test_a_listed_host_on_443_with_the_credential_is_tunnelled();
 test_an_answer_the_host_gave_before_it_closed_reaches_the_client();
 test_no_credential_or_a_wrong_one_gets_407_and_connects_nothing();
 test_a_port_other_than_443_is_refused();
 test_a_host_the_list_does_not_name_is_refused();
 test_the_login_host_is_tunnelled_and_the_connectors_and_telemetry_hosts_are_not();
 test_a_listed_name_that_points_inside_is_refused();
 test_the_resolver_thread_takes_none_of_the_editors_signals();
 test_a_name_that_does_not_answer_ends_in_502();
 test_a_request_the_proxy_does_not_read_is_refused();
 test_more_than_the_limit_of_tunnels_is_refused();
 test_a_tunnel_that_goes_quiet_is_closed();
 test_a_large_body_goes_through_whole_and_in_order();
 test_an_ipv6_endpoint_relays_to_its_address_and_names_it_in_the_host();
 test_the_address_judge_names_every_class();
 test_the_list_matches_names_exactly();
 test_the_users_own_list_has_no_built_in_hosts();
 test_the_users_list_keeps_host_names_and_says_why_it_drops_the_rest();
 test_a_list_that_does_not_fit_drops_the_entries_that_do_not_fit_whole();
 test_watchdog_disarm();
 printf(fail ? "FAIL\n" : "ALL OK\n");
 return fail;
}
