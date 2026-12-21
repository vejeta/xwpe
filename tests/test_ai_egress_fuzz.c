/* Unit test: the egress proxy against hostile input (we_ai_egress.c).
 *
 * The proxy reads bytes from a program that runs inside the sandbox, which is
 * the one program on the machine that must be assumed hostile, and it does so
 * in the editor's own process.  So its request parser, its list and its
 * address judge are fed what a hostile client would send: every prefix of a
 * valid request, mutations of it, random bytes, headers on and around the
 * size limit, lists and names built from hostile bytes.  Every input sits in
 * a buffer of exactly its own size, so a read past it is a fault for the
 * sanitizer build, which is how this unit is meant to be run as well.
 *
 * The second half runs a live proxy on the editor's loop (we_fdloop.c) and
 * sends it garbage and requests dribbled one byte at a time: each such client
 * is closed by the proxy's own limit, a client that arrives meanwhile is
 * answered, and the proxy's bound on open requests holds.  Nothing leaves
 * the machine: every socket is on 127.0.0.1.
 *
 * XWPE_FUZZ_SEED and XWPE_FUZZ_ITER set the generator's seed and how many
 * mutated inputs each row tries. */
#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "test_watchdog.h"
#include "we_ai_egress.h"
#include "we_fdloop.h"

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

#define CRED          "0123456789abcdef0123456789abcdef"
#define SEED_DEFAULT  0x9e3779b97f4a7c15ULL
#define ITER_DEFAULT  60000
#define REQUEST_BUF   (WPE_EGRESS_REQUEST_MAX * 2)
#define CASE_SECS     90
#define LOOP_SLICE_MS 10
#define SETUP_TEST_MS 400
#define DRIBBLE_MS    50
#define SLACK_MS      test_scaled_ms(1500)     /* a loaded machine is given more room, never the proxy's own limit */
#define DRIBBLERS     4

/* ---- the generator ---- */

static unsigned long long rng;

static unsigned rnd(unsigned n)
{
 rng ^= rng >> 12;
 rng ^= rng << 25;
 rng ^= rng >> 27;
 return (unsigned)((rng * 0x2545F4914F6CDD1DULL) >> 33) % (n ? n : 1);
}

/* ---- inputs of exactly their own size ---- */

static char *exact(const char *src, size_t n)
{
 char *p = malloc(n ? n : 1);
 if (n) memcpy(p, src, n);
 return p;
}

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

#define CORPUS_MAX 8
static char corpus[CORPUS_MAX][600];
static int  corpus_n;

static void corpus_add(const char *target, int with_auth, const char *extra_header)
{
 char v[80], auth[120] = "";
 if (with_auth) {
  auth_value(CRED, v, sizeof v);
  snprintf(auth, sizeof auth, "Proxy-Authorization: Basic %s\r\n", v);
 }
 snprintf(corpus[corpus_n++], sizeof corpus[0], "CONNECT %s HTTP/1.1\r\nHost: %s\r\n%s%s\r\n",
          target, target, auth, extra_header);
}

static void corpus_make(void)
{
 corpus_add("api.anthropic.com:443", 1, "");
 corpus_add("api.anthropic.com:443", 0, "");
 corpus_add("[2001:db8::1]:443", 1, "User-Agent: probe\r\nAccept: */*\r\n");
 corpus_add("10.1.2.3:443", 1, "X-Pad: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\r\n");
 corpus_add("evil.test:8443", 1, "");
 corpus_add("a:1", 1, "");
}

/* ---- what the parser must say, whatever the bytes ---- */

static int host_chars_only(const char *h)
{
 size_t i, n = strnlen(h, sizeof ((WpeEgressRequest *)0)->host);
 if (n == 0 || n >= sizeof ((WpeEgressRequest *)0)->host) return 0;
 for (i = 0; i < n; i++) {
  unsigned char c = (unsigned char)h[i];
  if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '.' || c == '-' || c == '_' || c == ':'))
   return 0;
 }
 return 1;
}

static long violations;
static char first_violation[160];

static void violate(const char *what)
{
 if (!violations++) snprintf(first_violation, sizeof first_violation, "%s", what);
}

/* Feed @n bytes (in a buffer of that exact size) and hold the answer to the rules that must hold for any input. */
static int parse_once(const char *src, size_t n)
{
 WpeEgressRequest a, b;
 int ok_a = -1, ok_b = -1, st_a, st_b;
 char *buf = exact(src, n);

 st_a = wpe_egress_parse(buf, n, CRED, &a, &ok_a);
 st_b = wpe_egress_parse(buf, n, CRED, &b, &ok_b);
 if (st_a != st_b || ok_a != ok_b || strcmp(a.host, b.host) != 0 || a.port != b.port || a.credential != b.credential)
  violate("the answer is not a function of the bytes");
 if (st_a != WPE_EGRESS_PARSE_MORE && st_a != WPE_EGRESS_PARSE_DONE && st_a != WPE_EGRESS_PARSE_BAD)
  violate("an answer that is none of MORE, DONE, BAD");
 if (ok_a != 0 && ok_a != 1)
  violate("method_ok is neither 0 nor 1");
 if (a.credential != 0 && a.credential != 1)
  violate("credential is neither 0 nor 1");
 if (st_a == WPE_EGRESS_PARSE_DONE && ok_a == 1) {
  if (!host_chars_only(a.host)) violate("a served request has a host with a byte no host name has");
  if (a.port < 1 || a.port > 65535) violate("a served request has a port outside 1..65535");
 }
 if (st_a == WPE_EGRESS_PARSE_MORE && n >= WPE_EGRESS_REQUEST_MAX)
  violate("MORE is asked for at or past the size limit");
 if (st_a == WPE_EGRESS_PARSE_DONE && n > WPE_EGRESS_REQUEST_MAX + 4)
  violate("a request past the size limit was accepted");
 free(buf);
 return st_a;
}

/* ---- rows: the parser ---- */

/* @scenario SC-ai-contain-p4b-fuzz-parse */
static void test_every_prefix_of_a_valid_request_is_more_until_the_blank_line(void)
{
 int c, bad = 0;
 size_t n, len;
 test_watchdog_case("prefixes", CASE_SECS);
 violations = 0;
 for (c = 0; c < corpus_n; c++) {
  len = strlen(corpus[c]);
  for (n = 0; n <= len; n++) {
   int st = parse_once(corpus[c], n);
   if (n < len && st != WPE_EGRESS_PARSE_MORE) bad++;
   if (n == len && st != WPE_EGRESS_PARSE_DONE) bad++;
  }
 }
 check(bad == 0, "a prefix is MORE until the whole request is there, and the whole one is DONE");
 check(violations == 0, first_violation[0] ? first_violation : "the rules held for every prefix");
}

static void mutate(char *b, size_t *n, size_t cap)
{
 unsigned how = rnd(9);
 size_t at = *n ? rnd((unsigned)*n) : 0, k;
 static const char special[] = "\r\n :[]\\0\xff\x80\t/@";

 switch (how) {
 case 0: if (*n) b[at] = (char)rnd(256); break;
 case 1: if (*n) b[at] ^= (char)(1u << rnd(8)); break;
 case 2: if (*n < cap) { memmove(b + at + 1, b + at, *n - at); b[at] = special[rnd(sizeof special - 1)]; (*n)++; } break;
 case 3: if (*n) { memmove(b + at, b + at + 1, *n - at - 1); (*n)--; } break;
 case 4: *n = at; break;
 case 5: if (*n) b[at] = special[rnd(sizeof special - 1)]; break;
 case 6:
  k = rnd(64);
  if (*n + k <= cap && *n) { size_t from = rnd((unsigned)*n); if (from + k > *n) k = *n - from; memmove(b + at + k, b + at, *n - at); memmove(b + at, b + from + (from >= at ? k : 0), k); *n += k; }
  break;
 case 7: if (*n + 4 <= cap) { memcpy(b + *n, "\r\n\r\n", 4); *n += 4; } break;
 default: if (*n) { b[at] = '\r'; if (at + 1 < *n) b[at + 1] = '\n'; } break;
 }
}

static void test_mutations_of_valid_requests_never_break_the_rules(void)
{
 static char work[REQUEST_BUF];
 const char *e = getenv("XWPE_FUZZ_ITER");
 long iter = (e && atol(e) > 0) ? atol(e) : ITER_DEFAULT, i, served = 0, refused = 0;
 test_watchdog_case("mutations", CASE_SECS);
 violations = 0;
 for (i = 0; i < iter; i++) {
  size_t n, m, muts = 1 + rnd(8);
  const char *src = corpus[rnd((unsigned)corpus_n)];
  int st;
  n = strlen(src);
  memcpy(work, src, n);
  for (m = 0; m < muts; m++) mutate(work, &n, sizeof work);
  st = parse_once(work, n);
  if (st == WPE_EGRESS_PARSE_DONE) served++;
  if (st == WPE_EGRESS_PARSE_BAD) refused++;
 }
 printf("   %ld inputs: %ld read as a request, %ld refused as one\n", iter, served, refused);
 check(violations == 0, first_violation[0] ? first_violation : "the rules held for every mutation");
 check(served > 0 && refused > 0, "the mutations reach both outcomes (a fuzz that cannot tell them apart is blind)");
}

static void test_random_bytes_never_break_the_rules(void)
{
 static char work[REQUEST_BUF];
 const char *e = getenv("XWPE_FUZZ_ITER");
 long iter = (e && atol(e) > 0) ? atol(e) : ITER_DEFAULT, i;
 test_watchdog_case("random", CASE_SECS);
 violations = 0;
 for (i = 0; i < iter; i++) {
  size_t n = rnd(i % 7 == 0 ? REQUEST_BUF : 300), k;
  int sparse = rnd(2);
  for (k = 0; k < n; k++) work[k] = sparse ? "\r\n :CONNECT/1.HTP"[rnd(17)] : (char)rnd(256);
  parse_once(work, n);
 }
 check(violations == 0, first_violation[0] ? first_violation : "the rules held for random bytes");
}

static void test_the_size_limit_holds_on_both_sides(void)
{
 static char big[REQUEST_BUF];
 size_t pad, n, base;
 int st_before = -1, st_at = -1, st_over = -1;
 test_watchdog_case("limit", CASE_SECS);
 violations = 0;
 snprintf(big, sizeof big, "CONNECT api.anthropic.com:443 HTTP/1.1\r\nX: ");
 base = strlen(big);
 /* a header block of exactly the limit with its blank line, one under, one over */
 for (pad = 0; base + pad + 4 < WPE_EGRESS_REQUEST_MAX - 1; pad++) big[base + pad] = 'a';
 memcpy(big + base + pad, "\r\n\r\n", 4);
 n = base + pad + 4;
 st_before = parse_once(big, n);
 for (; n < WPE_EGRESS_REQUEST_MAX + 8; ) { big[base + pad++] = 'a'; memcpy(big + base + pad, "\r\n\r\n", 4); n = base + pad + 4; if (n == WPE_EGRESS_REQUEST_MAX) st_at = parse_once(big, n); if (n == WPE_EGRESS_REQUEST_MAX + 3) st_over = parse_once(big, n); }
 check(st_before == WPE_EGRESS_PARSE_DONE, "a header block just under the limit is read");
 check(st_at != WPE_EGRESS_PARSE_MORE && st_over != WPE_EGRESS_PARSE_MORE, "at and past the limit the parser does not ask for more");
 memset(big, 'a', sizeof big);
 check(parse_once(big, WPE_EGRESS_REQUEST_MAX) == WPE_EGRESS_PARSE_BAD, "a full buffer with no blank line is refused");
 check(parse_once(big, WPE_EGRESS_REQUEST_MAX - 1) == WPE_EGRESS_PARSE_MORE, "one byte under the limit with no blank line waits for more");
 check(parse_once(big, REQUEST_BUF) == WPE_EGRESS_PARSE_BAD, "far past the limit is refused");
 check(violations == 0, first_violation[0] ? first_violation : "the rules held at the limit");
}

static void test_a_host_and_a_port_at_the_edge_of_their_buffers_are_read_whole_or_refused(void)
{
 static char req[WPE_EGRESS_REQUEST_MAX];
 /* A port is read as the endpoint reader reads it (leading zeros name the port
    they end with), and a tunnel's target ends with its port: a query or a
    fragment after it is no target. */
 static const char *const ports[] = { "443", "0", "65535", "65536", "-1", "+443", "4 43", "0443", "99999999999999999999", "",
                                      "00000000443", "443?x", "443#x", "443/", "443:", NULL };
 static const int want_done[] = { 1, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0 };
 size_t n, i;
 int bad = 0, wrong_port = 0;
 test_watchdog_case("edges", CASE_SECS);
 violations = 0;
 for (n = 240; n < 280; n++) {
  char host[400];
  WpeEgressRequest r;
  int ok = -1, st;
  char *buf;
  size_t len;

  memset(host, 'a', n);
  host[n] = '\0';
  len = (size_t)snprintf(req, sizeof req, "CONNECT %s:443 HTTP/1.1\r\n\r\n", host);
  buf = exact(req, len);
  st = wpe_egress_parse(buf, len, CRED, &r, &ok);
  free(buf);
  if (n < sizeof r.host && !(st == WPE_EGRESS_PARSE_DONE && strlen(r.host) == n)) bad++;
  if (n >= sizeof r.host && st != WPE_EGRESS_PARSE_BAD) bad++;
  memset(host, ':', n);
  len = (size_t)snprintf(req, sizeof req, "CONNECT [%s]:443 HTTP/1.1\r\n\r\n", host);
  buf = exact(req, len);
  st = wpe_egress_parse(buf, len, CRED, &r, &ok);
  free(buf);
  if (n >= sizeof r.host && st != WPE_EGRESS_PARSE_BAD) bad++;
 }
 for (i = 0; ports[i]; i++) {
  WpeEgressRequest r;
  int ok = -1, st;
  size_t len = (size_t)snprintf(req, sizeof req, "CONNECT a.test:%s HTTP/1.1\r\n\r\n", ports[i]);
  char *buf = exact(req, len);
  st = wpe_egress_parse(buf, len, CRED, &r, &ok);
  free(buf);
  if ((st == WPE_EGRESS_PARSE_DONE) != want_done[i]) wrong_port++;
 }
 check(bad == 0, "a host of 255 bytes is read whole and one of 256 or more is refused, plain or in brackets");
 check(wrong_port == 0, "a port is 1 to 65535 in digits and nothing else");
}

/* A NUL byte inside a tunnel's host makes no target: the host is never read as
   the name before the NUL ("a.test\0.evil" as "a.test"), plain or in brackets. */
static void test_a_nul_inside_the_host_of_a_tunnel_is_refused(void)
{
 static const char plain[] = "CONNECT a.test\0.evil:443 HTTP/1.1\r\n\r\n";
 static const char v6[] = "CONNECT [::1\0x]:443 HTTP/1.1\r\n\r\n";
 WpeEgressRequest r;
 int ok = -1;
 char *buf;

 test_watchdog_case("nul host", CASE_SECS);
 buf = exact(plain, sizeof plain - 1);
 check(wpe_egress_parse(buf, sizeof plain - 1, CRED, &r, &ok) == WPE_EGRESS_PARSE_BAD,
       "a NUL inside a tunnel's host name is refused");
 free(buf);
 buf = exact(v6, sizeof v6 - 1);
 check(wpe_egress_parse(buf, sizeof v6 - 1, CRED, &r, &ok) == WPE_EGRESS_PARSE_BAD,
       "a NUL inside a tunnel's bracketed address is refused");
 free(buf);
}

/* ---- rows: the list and the address judge ---- */

static void test_hostile_lists_and_names_never_break_the_judges(void)
{
 const char *e = getenv("XWPE_FUZZ_ITER");
 long iter = (e && atol(e) > 0) ? atol(e) : ITER_DEFAULT, i;
 int bad = 0;
 test_watchdog_case("judges", CASE_SECS);
 for (i = 0; i < iter; i++) {
  size_t ln = rnd(80), hn = rnd(40), k;
  char *list = malloc(ln + 1), *host = malloc(hn + 1);
  for (k = 0; k < ln; k++) list[k] = (char)(rnd(3) ? "*.,:ab. \xff-"[rnd(11)] : (char)(1 + rnd(255)));
  for (k = 0; k < hn; k++) host[k] = (char)(rnd(3) ? "ab.c-:*"[rnd(7)] : (char)(1 + rnd(255)));
  list[ln] = host[hn] = '\0';
  (void) wpe_egress_host_listed(list, host);
  if (!wpe_egress_host_listed(NULL, "API.Anthropic.COM") || !wpe_egress_host_listed(list, "api.anthropic.com."))
   bad++;
  if (wpe_egress_host_listed("*.anthropic.com", "anthropic.com")) bad++;
  free(list);
  free(host);
 }
 check(bad == 0, "the default host is listed in any case and with a trailing dot, and a wildcard never names its own base");
}

static void test_the_address_judge_reads_any_bytes_and_agrees_with_itself(void)
{
 const char *e = getenv("XWPE_FUZZ_ITER");
 long iter = (e && atol(e) > 0) ? atol(e) : ITER_DEFAULT, i;
 int bad = 0;
 test_watchdog_case("addresses", CASE_SECS);
 for (i = 0; i < iter; i++) {
  struct sockaddr_in6 s6;
  struct sockaddr_in s4;
  unsigned char *a = (unsigned char *)&s6.sin6_addr;
  size_t k;
  memset(&s6, 0, sizeof s6);
  s6.sin6_family = AF_INET6;
  for (k = 0; k < 16; k++) a[k] = (unsigned char)rnd(256);
  if (rnd(2)) { memset(a, 0, 10); a[10] = a[11] = 0xff; }     /* an IPv4 address in an IPv6 one */
  (void) wpe_egress_address_public((struct sockaddr *)&s6);
  if (a[10] == 0xff && a[11] == 0xff && !memcmp(a, "\0\0\0\0\0\0\0\0\0\0", 10)) {
   memset(&s4, 0, sizeof s4);
   s4.sin_family = AF_INET;
   memcpy(&s4.sin_addr, a + 12, 4);
   if (wpe_egress_address_public((struct sockaddr *)&s6) != wpe_egress_address_public((struct sockaddr *)&s4))
    bad++;
  }
 }
 check(bad == 0, "an IPv4 address carried in an IPv6 one is judged as the IPv4 address");
 {
  struct sockaddr sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_family = AF_UNIX;
  check(wpe_egress_address_public(&sa) == 0, "a family that is not IP is never public");
 }
}

/* ---- rows: a live proxy under garbage and under a slow client ---- */

typedef struct { int fd; int dribble; size_t sent; int closed; long long closed_at; char got[256]; size_t have; } Client;

static void nonblock(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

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

/* The proxy's upstream for the one live request: a listener that never accepts, which a connect still reaches. */
static int quiet_listener(int *port)
{
 struct sockaddr_in a;
 socklen_t al = sizeof a;
 int fd = socket(AF_INET, SOCK_STREAM, 0);
 memset(&a, 0, sizeof a);
 a.sin_family = AF_INET;
 a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 bind(fd, (struct sockaddr *)&a, sizeof a);
 listen(fd, 16);
 getsockname(fd, (struct sockaddr *)&a, &al);
 *port = ntohs(a.sin_port);
 return fd;
}

static void client_service(Client *c, const char *dribble_text, long long now)
{
 ssize_t n;
 if (c->closed) return;
 if (c->dribble && c->sent < strlen(dribble_text)) {
  ssize_t w = write(c->fd, dribble_text + c->sent, 1);
  if (w == 1) c->sent++;
 }
 n = read(c->fd, c->got + c->have, sizeof c->got - c->have - 1);
 if (n > 0) c->have += (size_t)n;
 if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) { c->closed = 1; c->closed_at = now; }
 c->got[c->have] = '\0';
}

/* @scenario SC-ai-contain-p4b-fuzz-live */
static void test_a_live_proxy_closes_garbage_and_dribbled_requests_by_its_own_limit(void)
{
 static const char *dribble_text = "CONNECT api.anthropic.com:443 HTTP/1.1\r\nHost: x\r\n";
 Client dribblers[DRIBBLERS], legit, filler[WPE_EGRESS_CONN_MAX + 2];
 WpeEgressOpts o;
 WpeEgress *e;
 char spec[96], req[400], v[80];
 int up_port, up_fd, i, all_closed, legit_sent = 0;
 long long start, now;

 test_watchdog_case("a live proxy", CASE_SECS);
 up_fd = quiet_listener(&up_port);
 memset(&o, 0, sizeof o);
 snprintf(spec, sizeof spec, "api.anthropic.com=127.0.0.1:%d", up_port);
 o.test_upstream = spec;
 o.setup_ms = SETUP_TEST_MS;
 o.idle_ms = SETUP_TEST_MS;       /* the one tunnel this test opens has an upstream that never answers or closes */
 e = wpe_egress_start(&o);
 check(e != NULL, "the proxy starts");
 if (!e) return;
 memset(dribblers, 0, sizeof dribblers);
 memset(&legit, 0, sizeof legit);
 for (i = 0; i < DRIBBLERS; i++) { dribblers[i].fd = dial(wpe_egress_port(e)); dribblers[i].dribble = 1; }
 legit.fd = -1;
 start = wpe_clock_ms();
 for (now = start; now - start < SETUP_TEST_MS + SLACK_MS + 1500; now = wpe_clock_ms()) {
  wpe_fd_poll(LOOP_SLICE_MS);
  if (!legit_sent && now - start > 100) {
   auth_value(wpe_egress_credential(e), v, sizeof v);
   snprintf(req, sizeof req, "CONNECT api.anthropic.com:443 HTTP/1.1\r\nHost: x\r\nProxy-Authorization: Basic %s\r\n\r\n", v);
   legit.fd = dial(wpe_egress_port(e));
   { ssize_t w = write(legit.fd, req, strlen(req)); (void)w; }
   legit_sent = 1;
  }
  for (i = 0; i < DRIBBLERS; i++)
   client_service(&dribblers[i], dribble_text, now);
  if (legit_sent) client_service(&legit, "", now);
  all_closed = 1;
  for (i = 0; i < DRIBBLERS; i++) if (!dribblers[i].closed) all_closed = 0;
  if (all_closed && legit.have >= 12) break;
 }
 check(legit.have >= 12 && strncmp(legit.got, "HTTP/1.1 200", 12) == 0,
       "a request that arrives while others are being dribbled is answered 200");
 check(all_closed, "every dribbled request is closed by the proxy");
 for (i = 0; i < DRIBBLERS; i++)
  if (dribblers[i].closed && dribblers[i].closed_at - start > SETUP_TEST_MS + SLACK_MS) { all_closed = 0; break; }
 check(all_closed, "each was closed within the setup limit and a margin, not left to run on");
 for (i = 0; i < DRIBBLERS; i++) close(dribblers[i].fd);
 if (legit.fd >= 0) close(legit.fd);

 /* The bound: past WPE_EGRESS_CONN_MAX open requests the next is refused at once, and the places come back. */
 memset(filler, 0, sizeof filler);
 for (i = 0; i < WPE_EGRESS_CONN_MAX + 2; i++) { filler[i].fd = dial(wpe_egress_port(e)); filler[i].dribble = 1; }
 start = wpe_clock_ms();
 for (now = start; now - start < SETUP_TEST_MS + SLACK_MS + 1000; now = wpe_clock_ms()) {
  wpe_fd_poll(LOOP_SLICE_MS);
  for (i = 0; i < WPE_EGRESS_CONN_MAX + 2; i++) client_service(&filler[i], dribble_text, now);
  if (wpe_egress_open_count(e) == 0 && now - start > SETUP_TEST_MS) break;
 }
 {
  int refused_busy = 0;
  for (i = 0; i < WPE_EGRESS_CONN_MAX + 2; i++) if (strncmp(filler[i].got, "HTTP/1.1 503", 12) == 0) refused_busy++;
  check(refused_busy >= 2, "requests past the bound are refused with 503 while the places are held");
 }
 check(wpe_egress_open_count(e) == 0, "every place is free again once the clients are gone or timed out");
 for (i = 0; i < WPE_EGRESS_CONN_MAX + 2; i++) close(filler[i].fd);
 wpe_egress_stop(e);
 close(up_fd);
}

int main(void)
{
 const char *s = getenv("XWPE_FUZZ_SEED");
 signal(SIGPIPE, SIG_IGN);       /* this test's own clients write to sockets the proxy has closed */
 rng = (s && atoll(s)) ? (unsigned long long)atoll(s) : SEED_DEFAULT;
 corpus_make();
 test_every_prefix_of_a_valid_request_is_more_until_the_blank_line();
 test_mutations_of_valid_requests_never_break_the_rules();
 test_random_bytes_never_break_the_rules();
 test_the_size_limit_holds_on_both_sides();
 test_a_host_and_a_port_at_the_edge_of_their_buffers_are_read_whole_or_refused();
 test_a_nul_inside_the_host_of_a_tunnel_is_refused();
 test_hostile_lists_and_names_never_break_the_judges();
 test_the_address_judge_reads_any_bytes_and_agrees_with_itself();
 test_a_live_proxy_closes_garbage_and_dribbled_requests_by_its_own_limit();
 test_watchdog_disarm();
 printf(fail ? "FAIL\n" : "ALL OK\n");
 return fail;
}
