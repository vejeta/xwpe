/* Unit test: the AI HTTP client (we_ai_http.c).  The framer needs no socket:
 * raw response bytes are pushed and decoded body lines pulled.  The send and
 * the GET run against a socketpair and a listening socket on 127.0.0.1, the
 * GET on the editor's own loop (we_fdloop.c), which the test drives. */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include "interpose.h"
#include "we_ai_http.h"
#include "we_ai_egress.h"
#include "we_fdloop.h"

/* The extra CA file is owned by the configuration layer (we_ai.c), which
 * this test does not link; the framer only ever reads it when a TLS
 * connection is opened, so an empty stand-in keeps the test self-contained. */
char *e_ai_cafile = NULL;

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

/* ---- the resolver's answer, seen from inside ---- */

/* The name whose answer holds no address. */
#define NO_ADDRESS_HOST "no-address.test"
/* Whether the hook gives that answer instead of the system's own. */
static int resolver_gives_no_address;

/** getaddrinfo - The system's resolver, seen through: one name gets a success
 * with no address in it, as a resolver that has no address of the family asked
 * for answers, and every other name gets the system's own answer. */
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **res)
{
 int (*real)(const char *, const char *, const struct addrinfo *, struct addrinfo **);
 WPE_HOOK_GUARD(getaddrinfo);

 real = WPE_REAL(getaddrinfo);
 if (!resolver_gives_no_address || !node || strcmp(node, NO_ADDRESS_HOST) != 0)
  return real(node, service, hints, res);
 *res = NULL;
 return 0;
}

/* A request body larger than any socket buffer between the two ends. */
#define BIG_BODY        (4 * 1024 * 1024)
/* The send buffer the test asks for, so the socket fills at once. */
#define SMALL_SNDBUF    4096
/* How long the loop is driven before a case gives up waiting. */
#define LOOP_LIMIT_MS   4000
#define LOOP_SLICE_MS   50
/* The GET deadline of the case that waits for it. */
#define GET_DEADLINE_MS 1000

static void nonblocking(int fd)
{
 fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

/* Read what the peer has now; returns the bytes read (appended to buf). */
static size_t drain(int fd, char *buf, size_t have, size_t cap)
{
 for (;;) {
  ssize_t r = read(fd, buf + have, cap - have);
  if (r <= 0) return have;
  have += (size_t)r;
 }
}

static void test_send_waits_for_a_full_socket_and_sends_it_all_in_order(void)
{
 int sv[2], sz = SMALL_SNDBUF, rc = WPE_HTTP_SEND_PENDING, rounds = 0, first;
 wpe_http_conn c;
 char *body = malloc(BIG_BODY + 1), *got = malloc(2 * BIG_BODY);
 const char *hdrs[] = { "X-Test: 1", NULL };
 size_t have = 0, want;
 socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
 nonblocking(sv[0]); nonblocking(sv[1]);
 setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);
 memset(body, 'b', BIG_BODY); body[BIG_BODY] = '\0';
 body[BIG_BODY - 1] = 'Z';
 memset(&c, 0, sizeof c);
 c.fd = sv[0];
 strcpy(c.host, "test");
 c.port = 1;
 check(wpe_http_send_begin(&c, "POST", "/p", hdrs, body) == 0, "send: begin builds the request");
 want = c.out_len;
 first = wpe_http_send_step(&c);
 check(first == WPE_HTTP_SEND_PENDING, "send: a full socket leaves it pending");
 check(c.want == POLLOUT, "send: pending waits for the socket to be writable");
 while (rc == WPE_HTTP_SEND_PENDING && rounds++ < 100000) {
  have = drain(sv[1], got, have, 2 * BIG_BODY);
  rc = wpe_http_send_step(&c);
 }
 have = drain(sv[1], got, have, 2 * BIG_BODY);
 check(rc == WPE_HTTP_SEND_DONE, "send: done once the peer has read");
 check(have == want, "send: every byte arrived");
 check(!strncmp(got, "POST /p HTTP/1.1\r\n", 18), "send: the request line comes first");
 check(have > 0 && got[have - 1] == 'Z', "send: the body's last byte comes last");
 check(c.want == POLLIN, "send: after the send the answer is waited for");
 wpe_http_close(&c);
 close(sv[1]);
 free(body);
 free(got);
}

static void test_send_stall_is_told_after_its_bound(void)
{
 int sv[2], sz = SMALL_SNDBUF;
 wpe_http_conn c;
 char *body = malloc(BIG_BODY + 1);
 socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
 nonblocking(sv[0]);
 setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);
 memset(body, 'b', BIG_BODY); body[BIG_BODY] = '\0';
 memset(&c, 0, sizeof c);
 c.fd = sv[0];
 strcpy(c.host, "test");
 c.port = 1;
 wpe_http_send_begin(&c, "POST", "/p", NULL, body);
 wpe_http_send_step(&c);
 check(!wpe_http_send_stalled(&c, c.out_moved), "stall: not before its bound");
 check(wpe_http_send_stalled(&c, c.out_moved + WPE_HTTP_SEND_STALL_MS),
       "stall: told once the socket took nothing for the bound");
 wpe_http_close(&c);
 close(sv[1]);
 free(body);
}

/* ---- a GET against a server on 127.0.0.1, on the loop ---- */

/* What the test's server does with a connection. */
enum { SRV_ANSWER, SRV_SILENT, SRV_HANGS_UP };

static struct {
 int  listen_fd, conn_fd, mode;
 char req[2048];
 size_t req_len;
} srv;

static struct {
 int  called, how, status;
 char body[256], why[400];
} got_answer;

static void on_answer(const wpe_http_got *g, void *ud)
{
 (void)ud;
 got_answer.called++;
 got_answer.how = g->how;
 got_answer.status = g->status;
 snprintf(got_answer.body, sizeof got_answer.body, "%s", g->body);
 snprintf(got_answer.why, sizeof got_answer.why, "%s", g->why ? g->why : "");
}

static void srv_on_request(int fd, void *data)
{
 static const char resp[] =
   "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
 ssize_t w;
 (void)data;
 srv.req_len = drain(fd, srv.req, srv.req_len, sizeof srv.req - 1);
 srv.req[srv.req_len] = '\0';
 if (!strstr(srv.req, "\r\n\r\n") || srv.mode == SRV_SILENT)
  return;
 wpe_fd_del(fd);
 if (srv.mode == SRV_HANGS_UP) {
  close(fd);
  srv.conn_fd = -1;
  return;
 }
 w = write(fd, resp, sizeof resp - 1);
 (void)w;
}

static void srv_on_accept(int fd, void *data)
{
 int c = accept(fd, NULL, NULL);
 (void)data;
 if (c < 0) return;
 nonblocking(c);
 srv.conn_fd = c;
 wpe_fd_add(c, POLLIN, srv_on_request, NULL);
}

static int srv_start(int mode, char *url, size_t urlsz)
{
 struct sockaddr_in a;
 socklen_t al = sizeof a;
 memset(&srv, 0, sizeof srv);
 srv.conn_fd = -1;
 srv.mode = mode;
 srv.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
 memset(&a, 0, sizeof a);
 a.sin_family = AF_INET;
 a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 bind(srv.listen_fd, (struct sockaddr *)&a, sizeof a);
 listen(srv.listen_fd, 4);
 getsockname(srv.listen_fd, (struct sockaddr *)&a, &al);
 nonblocking(srv.listen_fd);
 wpe_fd_add(srv.listen_fd, POLLIN, srv_on_accept, NULL);
 snprintf(url, urlsz, "http://127.0.0.1:%d", ntohs(a.sin_port));
 return ntohs(a.sin_port);
}

static void srv_stop(void)
{
 wpe_fd_del(srv.listen_fd);
 close(srv.listen_fd);
 if (srv.conn_fd >= 0) { wpe_fd_del(srv.conn_fd); close(srv.conn_fd); }
}

/* Drive the loop until the GET's owner is told, or the limit. */
static void run_loop_until_answer(int limit_ms)
{
 int waited = 0;
 while (!got_answer.called && waited < limit_ms) {
  wpe_fd_poll(LOOP_SLICE_MS);
  waited += LOOP_SLICE_MS;
 }
}

static void test_get_reads_the_whole_answer_on_the_loop(void)
{
 char url[64], err[200];
 const char *hdrs[] = { "Authorization: Bearer k", NULL };
 wpe_http_get *g;
 memset(&got_answer, 0, sizeof got_answer);
 srv_start(SRV_ANSWER, url, sizeof url);
 g = wpe_http_get_start(url, "/api/tags", hdrs, LOOP_LIMIT_MS, 0, on_answer, NULL,
                        err, sizeof err);
 check(g != NULL, "get: starts");
 check(got_answer.called == 0, "get: the owner is told from the loop, not from the start");
 run_loop_until_answer(LOOP_LIMIT_MS);
 check(got_answer.called == 1, "get: the owner is told once");
 check(got_answer.how == WPE_HTTP_GOT_DONE, "get: done");
 check(got_answer.status == 200, "get: status 200");
 check(!strcmp(got_answer.body, "hello"), "get: the whole body");
 check(strstr(srv.req, "GET /api/tags HTTP/1.1\r\n") != NULL, "get: the path asked");
 check(strstr(srv.req, "Authorization: Bearer k\r\n") != NULL, "get: the caller's header sent");
 srv_stop();
}

static void test_get_ends_at_its_deadline_with_host_and_port(void)
{
 char url[64], err[200], where[64];
 int port;
 memset(&got_answer, 0, sizeof got_answer);
 port = srv_start(SRV_SILENT, url, sizeof url);
 wpe_http_get_start(url, "/x", NULL, GET_DEADLINE_MS, 0, on_answer, NULL, err, sizeof err);
 run_loop_until_answer(LOOP_LIMIT_MS);
 snprintf(where, sizeof where, "no answer from 127.0.0.1:%d within 1 s", port);
 check(got_answer.called == 1, "deadline: the owner is told once");
 check(got_answer.how == WPE_HTTP_GOT_TIMED_OUT, "deadline: timed out");
 check(strstr(got_answer.why, where) != NULL, "deadline: the reason names host and port");
 srv_stop();
}

static void test_get_cancelled_never_calls_its_owner(void)
{
 char url[64], err[200];
 wpe_http_get *g;
 memset(&got_answer, 0, sizeof got_answer);
 srv_start(SRV_ANSWER, url, sizeof url);
 g = wpe_http_get_start(url, "/x", NULL, GET_DEADLINE_MS, 0, on_answer, NULL, err, sizeof err);
 wpe_http_get_cancel(g);
 run_loop_until_answer(GET_DEADLINE_MS + 500);
 check(got_answer.called == 0, "cancel: the owner is never told, the deadline neither");
 srv_stop();
}

static void test_get_peer_hangs_up_ends_it_once_and_leaves_no_timer(void)
{
 char url[64], err[200];
 memset(&got_answer, 0, sizeof got_answer);
 srv_start(SRV_HANGS_UP, url, sizeof url);
 wpe_http_get_start(url, "/x", NULL, GET_DEADLINE_MS, 0, on_answer, NULL, err, sizeof err);
 run_loop_until_answer(LOOP_LIMIT_MS);
 check(got_answer.called == 1, "hang-up: the owner is told once");
 check(got_answer.how == WPE_HTTP_GOT_FAILED, "hang-up: failed, not timed out");
 check(strstr(got_answer.why, "no response") != NULL, "hang-up: the reason says no response");
 got_answer.called = 0;
 run_loop_until_answer(GET_DEADLINE_MS + 500);
 check(got_answer.called == 0, "hang-up: the deadline left the loop with the GET");
 srv_stop();
}

static void test_get_refused_says_where(void)
{
 char url[64], err[200], where[64];
 int port, s;
 wpe_http_get *g;
 memset(&got_answer, 0, sizeof got_answer);
 port = srv_start(SRV_ANSWER, url, sizeof url);
 srv_stop();                                   /* nothing listens there any more */
 snprintf(where, sizeof where, "cannot connect to 127.0.0.1:%d", port);
 err[0] = '\0';
 g = wpe_http_get_start(url, "/x", NULL, GET_DEADLINE_MS, 0, on_answer, NULL, err, sizeof err);
 if (g)
  run_loop_until_answer(LOOP_LIMIT_MS);
 s = (!g && strstr(err, where)) ||
     (g && got_answer.how == WPE_HTTP_GOT_FAILED && strstr(got_answer.why, where));
 check(s, "refused: the reason names host and port");
}

static struct { int called, ok; char why[400]; } reached;

static void on_reached(int ok, const char *why, void *ud)
{
 (void)ud;
 reached.called++;
 reached.ok = ok;
 snprintf(reached.why, sizeof reached.why, "%s", why ? why : "");
}

/* Start a reachability check and drive the loop until it is told. */
static int reach_and_wait(const char *url, char *err, size_t errsz)
{
 wpe_http_reach *r;
 int rc, waited = 0;
 memset(&reached, 0, sizeof reached);
 rc = wpe_http_reach_start(url, GET_DEADLINE_MS, on_reached, NULL, &r, err, errsz);
 while (rc == WPE_HTTP_OPEN_PENDING && !reached.called && waited < LOOP_LIMIT_MS) {
  wpe_fd_poll(LOOP_SLICE_MS);
  waited += LOOP_SLICE_MS;
 }
 return rc;
}

static void test_reach_tells_a_listening_and_a_refusing_port_apart(void)
{
 char url[64], err[200], where[64];
 int port, rc;
 port = srv_start(SRV_SILENT, url, sizeof url);
 err[0] = '\0';
 rc = reach_and_wait(url, err, sizeof err);
 check(rc == WPE_HTTP_OPEN_READY || (reached.called == 1 && reached.ok),
       "reach: a listening port is reachable");
 srv_stop();
 snprintf(where, sizeof where, "cannot connect to 127.0.0.1:%d", port);
 err[0] = '\0';
 rc = reach_and_wait(url, err, sizeof err);
 check((rc == WPE_HTTP_OPEN_FAILED && strstr(err, where)) ||
       (reached.called == 1 && !reached.ok && strstr(reached.why, where)),
       "reach: a refusing port is told, with host and port");
}

/* The room the request's header gets in the editor, and the guard after it.
 * The guard is wide: the defect wrote at the offset the request line needed
 * (the path's length), not right behind the room. */
#define HDR_ROOM 8192
#define HDR_GUARD 2048
#define HDR_GUARD_BYTE 0x55

/* The bytes of @mem past its first @n were not written. */
static int guard_intact(const unsigned char *mem, size_t n)
{
 size_t i;
 for (i = n; i < n + HDR_GUARD; i++)
  if (mem[i] != HDR_GUARD_BYTE)
   return 0;
 return 1;
}

/* H1: a request line or a header that does not fit the header's room is
 * refused (0), and nothing is written past the room: the guard after the
 * storage keeps its bytes.  A request that fits is built whole. */
static void test_header_text_bounds(void)
{
 static unsigned char mem[HDR_ROOM + HDR_GUARD];
 static char path[9001];
 static char big_header[HDR_ROOM];
 const char *hdrs[2];
 wpe_http_conn c;
 size_t n;

 memset(&c, 0, sizeof c);
 strcpy(c.host, "localhost");
 c.port = 8080;

 memset(path, 'a', sizeof path - 1);
 path[0] = '/';
 path[sizeof path - 1] = '\0';
 memset(mem, HDR_GUARD_BYTE, sizeof mem);
 n = wpe_http_header_text((char *) mem, HDR_ROOM, &c, "GET", path, NULL, NULL);
 check(n == 0, "H1: a 9000 byte path is refused");
 check(guard_intact(mem, HDR_ROOM), "H1: nothing written past the room (path)");

 memset(mem, HDR_GUARD_BYTE, sizeof mem);
 n = wpe_http_header_text((char *) mem, HDR_ROOM, &c, "GET", "/v1/x", NULL, NULL);
 check(n > 0 && n < HDR_ROOM, "H1: a short request is built");
 check(!strncmp((char *) mem, "GET /v1/x HTTP/1.1\r\nHost: localhost:8080\r\n", 42),
       "H1: its first lines");
 check(n >= 4 && !strcmp((char *) mem + n - 4, "\r\n\r\n"), "H1: it ends with the blank line");
 check(guard_intact(mem, HDR_ROOM), "H1: nothing written past the room (short)");

 /* The request line fits; a header does not. */
 memset(big_header, 'h', sizeof big_header - 1);
 big_header[sizeof big_header - 1] = '\0';
 hdrs[0] = big_header;
 hdrs[1] = NULL;
 memset(mem, HDR_GUARD_BYTE, sizeof mem);
 n = wpe_http_header_text((char *) mem, HDR_ROOM, &c, "POST", "/v1/x", hdrs, "{}");
 check(n == 0, "H1: a header that does not fit refuses the request");
 check(guard_intact(mem, HDR_ROOM), "H1: nothing written past the room (header)");
}

/* A connect reason means the server is gone only when the other end refused
 * it: a descriptor that could not be made, a hang-up with no answer, or no
 * reason at all says nothing about the server. */
static void test_only_a_refused_connect_is_refused(void)
{
 char why[256];

 snprintf(why, sizeof why, WPE_HTTP_UNREACHABLE_HEAD " h:1 (%s)", strerror(ECONNREFUSED));
 check(wpe_http_reason_is_refused(why) == 1, "refused: a refused connect");
 snprintf(why, sizeof why, WPE_HTTP_UNREACHABLE_HEAD " h:1 (%s)", strerror(EMFILE));
 check(wpe_http_reason_is_refused(why) == 0, "refused: no descriptor left is not refused");
 check(wpe_http_reason_is_refused("no answer from h:1: nothing came back") == 0,
       "refused: a hang-up with no answer is not refused");
 check(wpe_http_reason_is_refused(NULL) == 0, "refused: no reason is not refused");
}

/* What the keepalive of a stream socket must be set to (we_ai_http.c): the
 * kernel asks after 30 s of silence, every 10 s, and gives up after 3. */
#define KEEPALIVE_IDLE_S     30
#define KEEPALIVE_INTERVAL_S 10
#define KEEPALIVE_COUNT      3

/* One socket option of fd as the kernel holds it; -1 when it cannot be read. */
static int sock_option(int fd, int level, int name)
{
 int v = -1;
 socklen_t n = sizeof v;
 if (getsockopt(fd, level, name, &v, &n) != 0)
  return -1;
 return v;
}

/** One endpoint and whether a key may cross to it. */
struct key_case { const char *url; int allowed; };

static void test_key_goes_clear_only_to_this_machine_or_a_private_network(void)
{
 static const struct key_case cases[] = {
  { "https://api.example.com/v1", 1 },
  { "https://203.0.113.9/v1", 1 },
  { "http://localhost:8080/v1", 1 },
  { "http://LOCALHOST:8080/v1", 1 },
  { "http://localhost.evil.com/v1", 0 },
  { "http://127.0.0.1:11434/v1", 1 },
  { "http://127.255.255.254/v1", 1 },
  { "http://126.255.255.255/v1", 0 },
  { "http://128.0.0.1/v1", 0 },
  { "http://127.0.0.1.nip.io/v1", 0 },
  { "http://10.0.0.1/v1", 1 },
  { "http://11.0.0.1/v1", 0 },
  { "http://172.15.255.255/v1", 0 },
  { "http://172.16.0.1/v1", 1 },
  { "http://172.31.255.255/v1", 1 },
  { "http://172.32.0.1/v1", 0 },
  { "http://192.168.1.5:8000/v1", 1 },
  { "http://192.169.0.1/v1", 0 },
  { "http://192.167.255.255/v1", 0 },
  { "http://100.63.255.255/v1", 0 },
  { "http://100.64.0.1/v1", 1 },
  { "http://100.127.255.255/v1", 1 },
  { "http://100.128.0.1/v1", 0 },
  { "http://[::1]:8080/v1", 1 },
  { "http://[::2]:8080/v1", 0 },
  { "http://[fc00::1]/v1", 1 },
  { "http://[fdff::1]/v1", 1 },
  { "http://[fe00::1]/v1", 0 },
  { "http://[fe80::1]/v1", 1 },
  { "http://[febf::1]/v1", 1 },
  { "http://[fec0::1]/v1", 0 },
  { "http://[2001:db8::1]/v1", 0 },
  { "http://[::1/v1", 0 },
  { "http://box.local/v1", 1 },
  { "http://BOX.LOCAL:9000/v1", 1 },
  { "http://.local/v1", 0 },
  { "http://box.local.evil.com/v1", 0 },
  { "http://example.com/v1", 0 },
  { "http://user@10.0.0.1/v1", 0 },
  { "http://user:pw@localhost/v1", 0 },
  { "http://", 0 },
  { "http:///v1", 0 },
  { "ftp://localhost/", 0 },
  { "localhost:8080", 0 },
  { "", 0 },
  { NULL, 0 },
  /* The host judged is the one the client connects to: it ends at the
     first '/', as in wpe_http_parse_url, so '?' or '#' cannot hide the rest
     of the name from the rule. */
  { "http://localhost#.evil.example/v1", 0 },
  { "http://localhost?.evil.example/v1", 0 },
  { "http://127.0.0.1#@evil.example/v1", 0 },
  { "http://10.0.0.1?x/v1", 0 },
  { "http://box.local#.evil.example/v1", 0 },
  { "http://localhost:8080?x/v1", 1 },
  { "http://127.0.0.1:80#.evil.example/v1", 1 },
  /* Address spellings other than the dotted quad are not judged as private
     (010.0.0.1 is 8.0.0.1 to most resolvers, 10.0.0.1 to OpenBSD's). */
  { "http://127.1/v1", 0 },
  { "http://2130706433/v1", 0 },
  { "http://0x7f.1/v1", 0 },
  { "http://010.0.0.1/v1", 0 },
  { "http://0127.0.0.1/v1", 0 },
  { "http://10.0.0.01/v1", 0 },
  { "http://[::ffff:8.8.8.8]/v1", 0 },
  { "http://[::ffff:10.0.0.1]/v1", 0 },
  { "http://localhost./v1", 0 },
  { "http://box.local./v1", 0 },
  { "http://%6cocalhost/v1", 0 },
  { "http://evil.example\\@127.0.0.1/v1", 0 },
  { "http://127.0.0.1\\@evil.example/v1", 0 },
  { "http://localhost:8080@evil.example/v1", 0 },
  { "http://:8080/v1", 0 },
  { "http://[]/v1", 0 },
  /* Bracket forms: the rule and the parser read one host, and a form the
     parser refuses is never allowed. */
  { "http://[::1]/v1", 1 },
  { "http://[::1]", 1 },
  { "http://[::1]:11434", 1 },
  { "http://[::1]x/v1", 0 },
  { "http://[::1]:/v1", 0 },
  { "http://[::1]:0/v1", 0 },
  { "http://[::1]:99999/v1", 0 },
  { "http://[::1]:8080@evil.example/v1", 0 },
  { "http://[fe80::1%25eth0]/v1", 0 },
  { "http://[fe80::1%eth0]/v1", 0 },
  { "http://[localhost]/v1", 0 },
  { "http://[2001:db8::1]:443/v1", 0 },
  { "https://[2001:db8::1]/v1", 1 },
  { "https://[2001:db8::1]:8443/v1", 1 },
  { "https://[::1/v1", 0 },
  { "https://[]/v1", 0 },
  { "http://localhost:99999/v1", 0 },
  /* Hostile authorities: a port is decimal digits and nothing else, '@'
     inside brackets is still user information, nested brackets are no
     address, and a long or upper-case form reads as the same host. */
  { "http://localhost:+80/v1", 0 },
  { "http://localhost:-80/v1", 0 },
  { "http://localhost: 80/v1", 0 },
  { "http://localhost:80 /v1", 0 },
  { "http://127.0.0.1:80:90/v1", 0 },
  { "http://[::1]:+80/v1", 0 },
  { "http://[::1]: 80/v1", 0 },
  { "http://[::1]:80:90/v1", 0 },
  { "http://[::1]:8x/v1", 0 },
  { "http://localhost:0080/v1", 1 },
  { "http://[::1]:000000000000000000000000000000011434/v1", 1 },
  { "http://localhost:99999999999999999999999/v1", 0 },
  { "http://[::1@evil.example]/v1", 0 },
  { "http://[evil.example@::1]/v1", 0 },
  { "http://[[::1]]/v1", 0 },
  { "http://[::1]]/v1", 0 },
  { "http://[[::1]/v1", 0 },
  { "http://[FE80::1]/v1", 1 },
  { "http://[FD00::AB]:8080/v1", 1 },
  { "http://[0:0:0:0:0:0:0:1]/v1", 1 },
  { "http://[::ffff:127.0.0.1]/v1", 0 },
  { "http://[2001:DB8::1]/v1", 0 },
  { "http://127.0.0.1%2e.evil.example/v1", 0 },
  { "http://local%68ost/v1", 0 },
  { "http://[::1%25lo]/v1", 0 },
 };
 char host[64], parsed[256], path[256];
 size_t i;
 for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
  char msg[160];
  int port, https;
  int got = wpe_http_endpoint_may_carry_key(cases[i].url, host, sizeof host);
  snprintf(msg, sizeof msg, "key to %s: %s", cases[i].url ? cases[i].url : "(null)",
           cases[i].allowed ? "allowed" : "refused");
  check(got == cases[i].allowed, msg);
  if (got) {
   snprintf(msg, sizeof msg, "key to %s: the host judged is the host connected", cases[i].url);
   check(wpe_http_parse_url(cases[i].url, parsed, sizeof parsed, &port, &https,
                            path, sizeof path) == 0 && !strcmp(parsed, host), msg);
  }
 }
 check(wpe_http_endpoint_may_carry_key("http://api.example.com:8080/v1", host, sizeof host) == 0
       && !strcmp(host, "api.example.com"), "refused host is named without its port");
 check(wpe_http_endpoint_may_carry_key("http://[fe80::1]:9/v1", host, sizeof host) == 1
       && !strcmp(host, "fe80::1"), "an IPv6 host is named without brackets");
}

/** test_a_server_near_is_judged_by_the_hosts_own_judge - Near by the key's judge, never by the start of the text. */
static void test_a_server_near_is_judged_by_the_hosts_own_judge(void)
{
 static const struct { const char *url; int near; } cases[] = {
  { "http://localhost:8080/v1", 1 }, { "http://LOCALHOST:8080/v1", 1 }, { "http://127.0.0.1/v1", 1 },
  { "http://[::1]:11434", 1 }, { "http://[fd00::5]:8080/v1", 1 }, { "http://100.70.1.2:8080/v1", 1 },
  { "http://10.0.0.7/v1", 1 }, { "http://172.17.0.1:8089/v1", 1 }, { "http://192.168.1.20:8080/v1", 1 },
  { "http://nas.local:8080/v1", 1 }, { "http://NAS.LOCAL/v1", 1 }, { "http://nas:8080/v1", 1 },
  { "https://nas/v1", 1 },
  { "http://10.example.com/v1", 0 }, { "http://api.example.com/v1", 0 }, { "https://api.openai.com/v1", 0 },
  { "http://8.8.8.8/v1", 0 }, { "http://172.32.0.1/v1", 0 }, { "http://[2001:db8::1]/v1", 0 },
  { "http://user@localhost/v1", 0 }, { "ftp://localhost/v1", 0 }, { "localhost:8080", 0 }, { NULL, 0 },
 };
 size_t i;
 for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
  char msg[160];
  snprintf(msg, sizeof msg, "%s is %s", cases[i].url ? cases[i].url : "(null)",
           cases[i].near ? "near" : "far");
  check(wpe_http_endpoint_is_near(cases[i].url) == cases[i].near, msg);
 }
}

/* The spellings of an IPv4 address the resolver row writes: each octet in
   decimal, zero-padded decimal, octal and hex; then the address as one,
   two and three numbers; each with nothing, a trailing dot, a leading or a
   trailing blank around it. */
#define SPELL_OCTET_FORMS 4
#define SPELL_SHORT_FORMS 3
#define SPELL_WRAPS       4
#define SPELL_TEXT_MAX    96
#define SPELL_FAILS_SHOWN 8

/** Is an IPv4 address, first octet highest, this machine or a private network (the documented ranges)? */
static int spelled_v4_private(unsigned long a)
{
 unsigned a0 = (unsigned)(a >> 24) & 0xffu, a1 = (unsigned)(a >> 16) & 0xffu;
 if (a0 == 127 || a0 == 10) return 1;
 if (a0 == 172 && a1 >= 16 && a1 <= 31) return 1;
 if (a0 == 192 && a1 == 168) return 1;
 return a0 == 100 && a1 >= 64 && a1 <= 127;
}

/** Does this system's resolver read @host as numbers that are all this machine or a private network? */
static int resolver_reads_private(const char *host)
{
 struct addrinfo hints, *res = NULL, *p;
 int all_private = 1;
 memset(&hints, 0, sizeof hints);
 hints.ai_family = AF_UNSPEC;
 hints.ai_socktype = SOCK_STREAM;
 hints.ai_flags = AI_NUMERICHOST;
 if (getaddrinfo(host, NULL, &hints, &res) != 0) return 0;
 for (p = res; p; p = p->ai_next) {
  if (p->ai_family != AF_INET) { all_private = 0; continue; }
  if (!spelled_v4_private(ntohl(((struct sockaddr_in *)p->ai_addr)->sin_addr.s_addr)))
   all_private = 0;
 }
 freeaddrinfo(res);
 return all_private;
}

/** Write octet @v in form @form: decimal, zero-padded, octal or hex. */
static void spell_octet(char *out, size_t sz, unsigned v, int form)
{
 static const char *fmt[SPELL_OCTET_FORMS] = { "%u", "%03u", "0%o", "0x%x" };
 snprintf(out, sz, fmt[form], v);
}

/** Write the address @a as @parts numbers (1 to 3), the last one holding the rest, in @form. */
static void spell_short(char *out, size_t sz, unsigned long a, int parts, int form)
{
 static const char *fmt[SPELL_OCTET_FORMS] = { "%lu", "%03lu", "0%lo", "0x%lx" };
 char first[16], second[16], rest[24];
 spell_octet(first, sizeof first, (unsigned)(a >> 24) & 0xffu, form);
 spell_octet(second, sizeof second, (unsigned)(a >> 16) & 0xffu, form);
 if (parts == 1) snprintf(out, sz, fmt[form], a);
 else if (parts == 2) { snprintf(rest, sizeof rest, fmt[form], a & 0xffffffUL); snprintf(out, sz, "%s.%s", first, rest); }
 else { snprintf(rest, sizeof rest, fmt[form], a & 0xffffUL); snprintf(out, sz, "%s.%s.%s", first, second, rest); }
}

/** Judge one spelling: a key the rule lets go in clear must reach only what the resolver reads as private. */
static void judge_spelling(const char *spelled, int *judged, int *wrong)
{
 static const char *wrap[SPELL_WRAPS] = { "%s", "%s.", " %s", "%s " };
 char host[SPELL_TEXT_MAX], url[SPELL_TEXT_MAX + 16], shown[SPELL_TEXT_MAX];
 int w;
 for (w = 0; w < SPELL_WRAPS; w++) {
  snprintf(host, sizeof host, wrap[w], spelled);
  snprintf(url, sizeof url, "http://%s/v1", host);
  (*judged)++;
  if (!wpe_http_endpoint_may_carry_key(url, shown, sizeof shown)) continue;
  if (resolver_reads_private(host)) continue;
  if (++*wrong <= SPELL_FAILS_SHOWN)
   printf("FAIL: key to \"%s\": allowed, but this system's resolver does not read a private address\n", url);
  fail = 1;
 }
}

/**
 * The rule that keeps a key off a public address in clear reads each
 * spelling of an address as this system's resolver does, or refuses it.
 * Systems differ (010.0.0.1 is 8.0.0.1 to glibc, FreeBSD and NetBSD, and
 * 10.0.0.1 to OpenBSD; NetBSD's inet_pton takes a trailing blank the
 * resolver refuses), so the row asks the resolver of the system it runs on.
 */
static void test_key_rule_reads_an_address_as_the_resolver_does(void)
{
 static const char *addrs[] = { "10.0.0.1", "127.0.0.1", "172.16.0.1", "192.168.1.1",
  "100.64.0.1", "8.0.0.1", "8.8.8.8", "12.0.0.1", "87.0.0.1", "11.0.0.1" };
 size_t i;
 int f0, f1, f2, f3, parts, judged = 0, wrong = 0;
 char msg[120];
 for (i = 0; i < sizeof addrs / sizeof addrs[0]; i++) {
  struct in_addr in;
  unsigned long a;
  unsigned b[4];
  char o[4][16], spelled[SPELL_TEXT_MAX];
  if (inet_pton(AF_INET, addrs[i], &in) != 1) continue;
  a = ntohl(in.s_addr);
  b[0] = (unsigned)(a >> 24) & 0xffu; b[1] = (unsigned)(a >> 16) & 0xffu;
  b[2] = (unsigned)(a >> 8) & 0xffu;  b[3] = (unsigned)a & 0xffu;
  for (f0 = 0; f0 < SPELL_OCTET_FORMS; f0++)
   for (f1 = 0; f1 < SPELL_OCTET_FORMS; f1++)
    for (f2 = 0; f2 < SPELL_OCTET_FORMS; f2++)
     for (f3 = 0; f3 < SPELL_OCTET_FORMS; f3++) {
      spell_octet(o[0], sizeof o[0], b[0], f0); spell_octet(o[1], sizeof o[1], b[1], f1);
      spell_octet(o[2], sizeof o[2], b[2], f2); spell_octet(o[3], sizeof o[3], b[3], f3);
      snprintf(spelled, sizeof spelled, "%s.%s.%s.%s", o[0], o[1], o[2], o[3]);
      judge_spelling(spelled, &judged, &wrong);
     }
  for (parts = 1; parts <= SPELL_SHORT_FORMS; parts++)
   for (f0 = 0; f0 < SPELL_OCTET_FORMS; f0++) {
    spell_short(spelled, sizeof spelled, a, parts, f0);
    judge_spelling(spelled, &judged, &wrong);
   }
 }
 snprintf(msg, sizeof msg, "key rule and this system's resolver agree on %d address spellings (%d not)",
          judged, wrong);
 check(wrong == 0, msg);
}

/** One URL, whether the parser takes it, and what it reads from it. */
struct parse_case { const char *url; int ok; const char *host; int port; int https; const char *path; };

static void test_an_ipv6_literal_endpoint_is_read_and_written_back(void)
{
 static const struct parse_case cases[] = {
  { "http://[::1]", 1, "::1", 80, 0, "" },
  { "http://[::1]/", 1, "::1", 80, 0, "/" },
  { "http://[::1]:8080", 1, "::1", 8080, 0, "" },
  { "http://[::1]:11434/v1", 1, "::1", 11434, 0, "/v1" },
  { "http://[fe80::1]", 1, "fe80::1", 80, 0, "" },
  { "http://[2001:db8::1]:443/v1", 1, "2001:db8::1", 443, 0, "/v1" },
  { "https://[2001:db8::1]/v1", 1, "2001:db8::1", 443, 1, "/v1" },
  { "http://[::1", 0, "", 0, 0, "" },
  { "http://[::1/v1", 0, "", 0, 0, "" },
  { "http://[]", 0, "", 0, 0, "" },
  { "http://[]:80/v1", 0, "", 0, 0, "" },
  { "http://[::1]x", 0, "", 0, 0, "" },
  { "http://[::1]:", 0, "", 0, 0, "" },
  { "http://[::1]:0", 0, "", 0, 0, "" },
  { "http://[::1]:99999", 0, "", 0, 0, "" },
  { "http://[::1]:65535", 1, "::1", 65535, 0, "" },
  { "http://[::1]:65536", 0, "", 0, 0, "" },
  { "http://[fe80::1%25eth0]:80/v1", 0, "", 0, 0, "" },
  { "http://[not-an-address]/v1", 0, "", 0, 0, "" },
  { "http://localhost:99999", 0, "", 0, 0, "" },
  { "http://localhost:8080/v1", 1, "localhost", 8080, 0, "/v1" },
  { "http://localhost:+80/v1", 0, "", 0, 0, "" },
  { "http://localhost: 80/v1", 0, "", 0, 0, "" },
  { "http://example.com:80:90/v1", 0, "", 0, 0, "" },
  { "http://[::1]:80:90/v1", 0, "", 0, 0, "" },
  { "http://[::1]:-1/v1", 0, "", 0, 0, "" },
  { "http://[::1]:0080/v1", 1, "::1", 80, 0, "/v1" },
  { "http://localhost:99999999999999999999999/v1", 0, "", 0, 0, "" },
  { "http://[FE80::1]:9/v1", 1, "FE80::1", 9, 0, "/v1" },
  { "http://[[::1]]/v1", 0, "", 0, 0, "" },
  { "http://[::1@evil.example]/v1", 0, "", 0, 0, "" },
 };
 char host[64], path[64], at[64], hdr[512];
 wpe_http_conn c;
 size_t i;
 for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
  char msg[200];
  int port = -1, https = -1;
  int rc = wpe_http_parse_url(cases[i].url, host, sizeof host, &port, &https, path, sizeof path);
  snprintf(msg, sizeof msg, "parse %s: %s", cases[i].url, cases[i].ok ? "read" : "refused");
  check((rc == 0) == cases[i].ok, msg);
  if (!cases[i].ok || rc != 0)
   continue;
  snprintf(msg, sizeof msg, "parse %s: host %s port %d path %s", cases[i].url,
           cases[i].host, cases[i].port, cases[i].path);
  check(!strcmp(host, cases[i].host) && port == cases[i].port
        && https == cases[i].https && !strcmp(path, cases[i].path), msg);
 }
 wpe_http_hostport(at, sizeof at, "::1", 11434);
 check(!strcmp(at, "[::1]:11434"), "an IPv6 host is written with brackets");
 wpe_http_hostport(at, sizeof at, "localhost", 11434);
 check(!strcmp(at, "localhost:11434"), "a name is written without brackets");
 wpe_http_hostport(at, sizeof at, "10.0.0.1", 80);
 check(!strcmp(at, "10.0.0.1:80"), "an IPv4 address is written without brackets");
 memset(&c, 0, sizeof c);
 strcpy(c.host, "2001:db8::1");
 c.port = 443;
 check(wpe_http_header_text(hdr, sizeof hdr, &c, "GET", "/v1", NULL, NULL) > 0
       && strstr(hdr, "\r\nHost: [2001:db8::1]:443\r\n") != NULL,
       "the Host header of an IPv6 server has its brackets");
}

/* One endpoint as its authority is written in a URL, what both readers of an
   authority must make of it (1 read, 0 refused), and the host and port read.
   Every authority here names this machine, so the filter's answer tells a
   refusal of its reader from a host that is not local. */
struct authority_case { const char *authority; int read; const char *host; int port; };

/* The request a contained program sends to open a tunnel through the filter. */
#define CONNECT_FMT "CONNECT %s HTTP/1.1\r\n\r\n"

/** authority_names_port - Does this authority write a port after its host? */
static int authority_names_port(const char *authority)
{
 const char *colon = strrchr(authority, ':');
 const char *close = strrchr(authority, ']');

 return colon && (!close || colon > close);
}

/* The target of a tunnel ("CONNECT host:port") is the third reader of an
   authority.  It reads what the endpoint reader reads, with the one thing a
   tunnel adds: the port is named, because a proxy has no scheme to take a
   default from.  So a tunnel opens to the host and port the endpoint reader
   gives, and refuses every authority that reader refuses. */
static void check_connect_target(const struct authority_case *c)
{
 char req[256], msg[224];
 WpeEgressRequest r;
 int ok = -1, st, want = c->read && authority_names_port(c->authority);

 snprintf(req, sizeof req, CONNECT_FMT, c->authority);
 st = wpe_egress_parse(req, strlen(req), "cred", &r, &ok);
 snprintf(msg, sizeof msg, "\"%s\": the tunnel target is %s", c->authority,
          want ? "read" : "refused");
 check((st == WPE_EGRESS_PARSE_DONE) == want, msg);
 if (!want)
  return;
 snprintf(msg, sizeof msg, "\"%s\": the tunnel opens to %s port %d", c->authority,
          c->host, c->port);
 check(strcmp(r.host, c->host) == 0 && r.port == c->port, msg);
}

/* Hostile endpoints whose authority holds a '?', a '#' or an '@'. */
static const char *const hostile_authorities[] = {
 "localhost#.example.com", "localhost?x", "127.0.0.1#@evil.test:11434",
 "127.0.0.1?@evil.test", "127.0.0.1:11434?x=1", "localhost:11434#top",
 "[::1]:11434?x", "[::1]#.example.com",
};

/* The filter relays only to the host the URL reader names: an endpoint's
   authority ends where the HTTP client's does, so a '?' or a '#' in the host
   cannot cut "localhost#.example.com" to "localhost" for the filter while the
   editor itself connects to the whole name. */
static void test_the_filter_relays_only_to_the_host_the_url_names(void)
{
 char url[192], host_url[64], host_filter[64], path[64], msg[224];
 int tail_port = -1;
 size_t i;

 for (i = 0; i < sizeof hostile_authorities / sizeof hostile_authorities[0]; i++) {
  int port_url = -1, port_filter = -1, https = -1, read_url, local;
  snprintf(url, sizeof url, "http://%s", hostile_authorities[i]);
  read_url = wpe_http_parse_url(url, host_url, sizeof host_url, &port_url, &https,
                                path, sizeof path) == 0;
  local = wpe_ollama_endpoint_local(url, host_filter, sizeof host_filter, &port_filter);
  snprintf(msg, sizeof msg, "\"%s\": the filter relays to the host and port the URL names",
           hostile_authorities[i]);
  check(!local || (read_url && strcmp(host_url, host_filter) == 0
                   && port_url == port_filter), msg);
 }
 check(wpe_ollama_endpoint_local("http://127.0.0.1:11434?x=1", host_filter,
                                 sizeof host_filter, &tail_port) && tail_port == 11434,
       "a query after the port still names the local server and its port");
}

/* The endpoint's "host:port" has one reader: the URL parser of the HTTP client
   and the judge that decides whether the filter's model server is plain HTTP
   on this machine read the same text of the same setting.  Two copies of the
   reader are how a filter comes to relay to a server other than the one the
   endpoint names, so both are held to one host, one port and one refusal over
   every shape of an authority. */
static void test_the_filter_and_the_url_reader_name_one_endpoint(void)
{
 static const struct authority_case cases[] = {
  { "127.0.0.1", 1, "127.0.0.1", 80 },
  { "127.0.0.1:11434", 1, "127.0.0.1", 11434 },
  { "localhost", 1, "localhost", 80 },
  { "localhost:8080", 1, "localhost", 8080 },
  { "localhost:0080", 1, "localhost", 80 },
  { "[::1]", 1, "::1", 80 },
  { "[::1]:11434", 1, "::1", 11434 },
  { "[::1]:65535", 1, "::1", 65535 },
  { "[::1]:000000000000000000000000000000011434", 1, "::1", 11434 },
  { "", 0, "", 0 },
  { "012345678901234567890123456789012345678901234567890123456789abcde", 0, "", 0 },
  { "127.0.0.1:", 0, "", 0 },
  { "127.0.0.1:0", 0, "", 0 },
  { "127.0.0.1:65536", 0, "", 0 },
  { "127.0.0.1:99999999999999999999999", 0, "", 0 },
  { "127.0.0.1:+80", 0, "", 0 },
  { "127.0.0.1:8x", 0, "", 0 },
  { "127.0.0.1:80:90", 0, "", 0 },
  { "[::1]x", 0, "", 0 },
  { "[::1", 0, "", 0 },
  { "[]", 0, "", 0 },
  { "[::1]:", 0, "", 0 },
  { "[::1]:0", 0, "", 0 },
  { "[localhost]:80", 0, "", 0 },
  { "[fe80::1%25eth0]:80", 0, "", 0 },
 };
 char url[192], host_url[64], host_filter[64], path[64], msg[224];
 size_t i;

 for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
  int port_url = -1, port_filter = -1, https = -1, read_url, read_filter;
  check_connect_target(&cases[i]);
  snprintf(url, sizeof url, "http://%s/v1", cases[i].authority);
  read_url = wpe_http_parse_url(url, host_url, sizeof host_url, &port_url, &https,
                                path, sizeof path) == 0;
  read_filter = wpe_ollama_endpoint_local(url, host_filter, sizeof host_filter,
                                          &port_filter);
  snprintf(msg, sizeof msg, "\"%s\": both readers %s it", cases[i].authority,
           cases[i].read ? "read" : "refuse");
  check(read_url == cases[i].read && read_filter == cases[i].read, msg);
  if (!cases[i].read)
   continue;
  snprintf(msg, sizeof msg, "\"%s\": both read the host %s and the port %d",
           cases[i].authority, cases[i].host, cases[i].port);
  check(strcmp(host_url, host_filter) == 0 && port_url == port_filter
        && strcmp(host_url, cases[i].host) == 0 && port_url == cases[i].port, msg);
 }
}

/* A name the resolver answers with no address is told as that, and never as a
   connect the server refused: nothing was connected, so the question of
   whether the server is gone must not read this answer as gone. */
static void test_an_endpoint_whose_name_has_no_address_is_not_told_as_refused(void)
{
 char url[64], err[200];
 wpe_http_conn c;
 int rc;

 memset(&c, 0, sizeof c);
 c.fd = -1;
 snprintf(url, sizeof url, "http://%s:11434/v1", NO_ADDRESS_HOST);
 resolver_gives_no_address = 1;
 err[0] = '\0';
 rc = wpe_http_open_begin(url, &c, err, sizeof err);
 resolver_gives_no_address = 0;
 check(rc == WPE_HTTP_OPEN_FAILED, "no address: the open fails");
 check(err[0] != '\0', "no address: the reason is told");
 check(strstr(err, "no address") != NULL && strstr(err, NO_ADDRESS_HOST) != NULL,
       "no address: the reason says the name gave no address, and names it");
 check(strstr(err, strerror(ECONNREFUSED)) == NULL,
       "no address: the reason is not the refusal of a connect");
 check(wpe_http_reason_is_refused(err) == 0, "no address: the server is not said to be gone");
 check(c.last_errno == 0, "no address: no connect failure is kept, none was tried");
 wpe_http_close(&c);
}

/* @scenario SC-ai-runtime-56 */
static void test_a_connection_to_the_server_carries_keepalive(void)
{
 char url[64], err[200];
 wpe_http_conn c;
 int fd;
 memset(&c, 0, sizeof c);
 c.fd = -1;
 srv_start(SRV_SILENT, url, sizeof url);
 wpe_http_open_begin(url, &c, err, sizeof err);
 fd = wpe_http_fd(&c);
 check(fd >= 0, "keepalive: a connection has a socket");
 check(sock_option(fd, SOL_SOCKET, SO_KEEPALIVE) > 0, "keepalive: SO_KEEPALIVE is on");
#ifdef TCP_KEEPIDLE
 check(sock_option(fd, IPPROTO_TCP, TCP_KEEPIDLE) == KEEPALIVE_IDLE_S, "keepalive: idle 30 s");
#elif defined(TCP_KEEPALIVE)
 check(sock_option(fd, IPPROTO_TCP, TCP_KEEPALIVE) == KEEPALIVE_IDLE_S, "keepalive: idle 30 s");
#endif
#ifdef TCP_KEEPINTVL
 check(sock_option(fd, IPPROTO_TCP, TCP_KEEPINTVL) == KEEPALIVE_INTERVAL_S, "keepalive: interval 10 s");
#endif
#ifdef TCP_KEEPCNT
 check(sock_option(fd, IPPROTO_TCP, TCP_KEEPCNT) == KEEPALIVE_COUNT, "keepalive: three asks");
#endif
 wpe_http_close(&c);
 srv_stop();
}

/* The fragment of an address is for the reader of the page: the request's path never holds it. */
static void test_the_fragment_is_never_part_of_the_request_path(void)
{
 static const struct { const char *url, *path; } cases[] = {
  { "http://h.example/p#secret", "/p" },
  { "http://h.example/p?q=1#secret", "/p?q=1" },
  { "https://h.example/#top", "/" },
  { "http://h.example/a/b#x#y", "/a/b" },
  { "http://h.example/plain", "/plain" },
 };
 char host[128], path[256];
 int port = 0, https = 0;
 size_t i;

 for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
  path[0] = '\0';
  check(wpe_http_parse_url(cases[i].url, host, sizeof host, &port, &https, path, sizeof path) == 0 &&
        strcmp(path, cases[i].path) == 0, cases[i].url);
 }
}

/* A path of any length is read whole by wpe_http_path_dup, and a caller that does not want the path
   (NULL) is not refused for the length of one. */
static void test_a_long_path_is_read_whole_and_one_not_wanted_is_not_refused(void)
{
 enum { PATH_BYTES = 5000 };
 static char url[PATH_BYTES + 64];
 char host[128], *path;
 int port = 0, https = 0;
 size_t head;

 snprintf(url, sizeof url, "http://h.example:8080/");
 head = strlen(url);
 memset(url + head, 'p', PATH_BYTES);
 snprintf(url + head + PATH_BYTES, sizeof url - head - PATH_BYTES, "?q=1#frag");
 check(wpe_http_parse_url(url, host, sizeof host, &port, &https, NULL, 0) == 0 &&
       strcmp(host, "h.example") == 0 && port == 8080, "the url without its path wanted");
 path = wpe_http_path_dup(url);
 check(path && strlen(path) == (size_t)PATH_BYTES + 1 + strlen("?q=1") && path[0] == '/' &&
       strcmp(path + strlen(path) - strlen("p?q=1"), "p?q=1") == 0, "a 5000-byte path whole, no fragment");
 free(path);
 path = wpe_http_path_dup("https://h.example");
 check(path && !*path, "a url with no path has an empty one");
 free(path);
}

int main(void)
{
 char *line;
 size_t len;
 int got;

 test_a_long_path_is_read_whole_and_one_not_wanted_is_not_refused();
 test_the_fragment_is_never_part_of_the_request_path();
 test_header_text_bounds();
 test_a_server_near_is_judged_by_the_hosts_own_judge();
 test_only_a_refused_connect_is_refused();

 /* --- non-chunked NDJSON, pushed in two fragments (reassembly) --- */
 {
  wpe_http_stream s;
  const char *resp =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/x-ndjson\r\n"
    "\r\n"
    "{\"x\":1}\n{\"y\":2}\n";
  size_t rl = strlen(resp);
  wpe_http_stream_init(&s);
  wpe_http_stream_push(&s, resp, 20);          /* split mid-headers/body */
  wpe_http_stream_push(&s, resp + 20, rl - 20);
  wpe_http_stream_eof(&s);                      /* connection closed */
  check(wpe_http_stream_status(&s) == 200, "plain: status 200");
  got = 0;
  while (wpe_http_stream_next_line(&s, &line, &len)) {
   if (got == 0) check(!strcmp(line, "{\"x\":1}"), "plain: line 0");
   if (got == 1) check(!strcmp(line, "{\"y\":2}"), "plain: line 1");
   got++;
  }
  check(got == 2, "plain: two lines");
  wpe_http_stream_free(&s);
 }

 /* --- chunked transfer encoding --- */
 {
  wpe_http_stream s;
  const char *cr =
    "HTTP/1.1 200 OK\r\n"
    "Transfer-Encoding: chunked\r\n"
    "\r\n"
    "8\r\n{\"z\":3}\n\r\n"     /* one 8-byte chunk: {"z":3}\n */
    "0\r\n\r\n";               /* terminating chunk */
  wpe_http_stream_init(&s);
  wpe_http_stream_push(&s, cr, strlen(cr));
  check(wpe_http_stream_done(&s), "chunked: complete");
  got = 0;
  while (wpe_http_stream_next_line(&s, &line, &len)) {
   if (got == 0) check(!strcmp(line, "{\"z\":3}"), "chunked: line 0");
   got++;
  }
  check(got == 1, "chunked: one line");
  wpe_http_stream_free(&s);
 }

 test_send_waits_for_a_full_socket_and_sends_it_all_in_order();
 test_send_stall_is_told_after_its_bound();
 test_get_reads_the_whole_answer_on_the_loop();
 test_get_ends_at_its_deadline_with_host_and_port();
 test_get_cancelled_never_calls_its_owner();
 test_get_peer_hangs_up_ends_it_once_and_leaves_no_timer();
 test_get_refused_says_where();
 test_reach_tells_a_listening_and_a_refusing_port_apart();
 test_a_connection_to_the_server_carries_keepalive();
 test_key_goes_clear_only_to_this_machine_or_a_private_network();
 test_key_rule_reads_an_address_as_the_resolver_does();
 test_an_ipv6_literal_endpoint_is_read_and_written_back();
 test_the_filter_and_the_url_reader_name_one_endpoint();
 test_the_filter_relays_only_to_the_host_the_url_names();
 test_an_endpoint_whose_name_has_no_address_is_not_told_as_refused();

 printf(fail ? "SOME TESTS FAILED\n" : "ALL OK\n");
 return fail;
}
