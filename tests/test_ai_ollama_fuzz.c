/* Unit test: the Ollama filter's request reader against hostile input (we_ai_egress.c).
 *
 * The filter reads bytes from a program that runs inside the sandbox, which is
 * the one program on the machine that must be assumed hostile, and it does so
 * in the editor's own process.  So its request reader and its endpoint judge
 * are fed what a hostile client would send: fixed requests that must be
 * refused and why, every prefix of a valid request, mutations of it, random
 * bytes and sizes at the limit.  Every input sits in a buffer of exactly its
 * own size, so a read past it is a fault for the sanitizer build, which is how
 * this unit is meant to be run as well.
 *
 * The check that matters most is an oracle written here and not borrowed from
 * the filter: whenever the reader says a request is allowed, the bytes are read
 * again by a plain scan that knows only the six paths and the rules of the
 * design, and must agree.  Nothing leaves the machine: no socket is opened.
 *
 * XWPE_FUZZ_SEED and XWPE_FUZZ_ITER set the generator's seed and how many
 * mutated inputs each row tries. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include "test_watchdog.h"
#include "we_ai_egress.h"

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

#define SEED_DEFAULT  0x9e3779b97f4a7c15ULL
#define ITER_DEFAULT  60000
#define PORT          41234
#define BODY_BOUND    1000000LL
#define CASE_SECS     90
#define REQUEST_BUF   (WPE_EGRESS_REQUEST_MAX * 2)

/* ---- the generator ---- */

static unsigned long long rng;

static unsigned rnd(unsigned n)
{
 rng ^= rng >> 12;
 rng ^= rng << 25;
 rng ^= rng >> 27;
 return (unsigned)((rng * 0x2545F4914F6CDD1DULL) >> 33) % (n ? n : 1);
}

static char *exact(const char *src, size_t n)
{
 char *p = malloc(n ? n : 1);
 if (n) memcpy(p, src, n);
 return p;
}

/* ---- the oracle: the design's rules, read straight from the bytes ---- */

static const char *const oracle_paths[] = {
 "/v1/chat/completions", "/v1/models", "/api/chat", "/api/generate", "/api/tags", "/api/show", NULL
};
static const char *const oracle_methods[] = { "POST", "GET", "POST", "POST", "GET", "POST", NULL };

/* The first CRLF in [p, end), or NULL. */
static const char *oracle_crlf(const char *p, const char *end)
{
 for (; p + 1 < end; p++)
  if (p[0] == '\r' && p[1] == '\n') return p;
 return NULL;
}

/* A character of a header name (RFC 9110 token). */
static int oracle_token(unsigned char c)
{
 return isalnum(c) || (c && strchr("!#$%&'*+-.^_`|~", c) != NULL);
}

/* The index of the byte after the first blank line, or 0. */
static size_t oracle_head_end(const char *b, size_t n)
{
 size_t i;
 for (i = 0; i + 3 < n; i++)
  if (!memcmp(b + i, "\r\n\r\n", 4)) return i + 4;
 return 0;
}

static int oracle_host_ok(const char *v, size_t n)
{
 static const char *const names[] = { "127.0.0.1", "localhost", "[::1]", NULL };
 char want[64];
 int i;
 for (i = 0; names[i]; i++) {
  snprintf(want, sizeof want, "%s:%d", names[i], PORT);
  if (strlen(want) == n && strncasecmp(v, want, n) == 0) return 1;
 }
 return 0;
}

/* 1 when the design says this request is relayed.  @len gets its Content-Length (or -1). */
static int oracle_allows(const char *b, size_t n, long long *len)
{
 size_t head = oracle_head_end(b, n), i, path_len, line_end;
 const char *sp1, *sp2, *p, *end;
 int route = -1, hosts = 0, host_ok = 0, lengths = 0, post;
 char method[16];

 *len = -1;
 if (!head) return 0;
 for (i = 0; i < head; i++) {
  unsigned char c = (unsigned char)b[i];
  if ((c < ' ' && c != '\t' && c != '\r' && c != '\n') || c == 0x7f) return 0;
  if (b[i] == '\r' && !(i + 1 < head && b[i + 1] == '\n')) return 0;
  if (b[i] == '\n' && !(i > 0 && b[i - 1] == '\r')) return 0;
 }
 sp1 = memchr(b, ' ', head);
 if (!sp1 || sp1 == b || sp1 - b > 7) return 0;
 for (p = b; p < sp1; p++)
  if (!isupper((unsigned char)*p)) return 0;
 sp2 = memchr(sp1 + 1, ' ', head - (size_t)(sp1 + 1 - b));
 if (!sp2 || sp2 == sp1 + 1) return 0;
 for (p = sp1 + 1; p < sp2; p++)
  if ((unsigned char)*p <= ' ' || (unsigned char)*p >= 0x7f || *p == '#') return 0;
 line_end = (size_t)(oracle_crlf(sp2, b + head) - b);
 if (line_end - (size_t)(sp2 + 1 - b) != 8 || memcmp(sp2 + 1, "HTTP/1.1", 8)) return 0;
 snprintf(method, sizeof method, "%.*s", (int)(sp1 - b), b);
 if (sp1[1] != '/' ) return 0;
 for (p = sp1 + 1; p < sp2 && *p != '?'; p++) {
  if (*p == '%' || *p == '\\' || *p == ';') return 0;
  if (*p == '.' && p + 1 < sp2 && p[1] == '.') return 0;
  if (*p == '/' && p + 1 < sp2 && p[1] == '/') return 0;
 }
 path_len = (size_t)(p - (sp1 + 1));
 for (i = 0; oracle_paths[i]; i++)
  if (strlen(oracle_paths[i]) == path_len && !memcmp(oracle_paths[i], sp1 + 1, path_len)) route = (int)i;
 if (route < 0 || strcmp(oracle_methods[route], method)) return 0;
 post = !strcmp(method, "POST");
 for (p = b + line_end + 2, end = b + head - 2; p < end; ) {
  const char *eol = oracle_crlf(p, b + head);
  const char *colon = eol ? memchr(p, ':', (size_t)(eol - p)) : NULL;
  size_t nl;
  if (!eol || *p == ' ' || *p == '\t' || !colon || colon == p) return 0;
  nl = (size_t)(colon - p);
  for (i = 0; i < nl; i++)
   if (!oracle_token((unsigned char)p[i])) return 0;
  if (nl == 4 && !strncasecmp(p, "host", 4)) {
   const char *v = colon + 1;
   while (v < eol && (*v == ' ' || *v == '\t')) v++;
   const char *e2 = eol;
   while (e2 > v && (e2[-1] == ' ' || e2[-1] == '\t')) e2--;
   hosts++;
   host_ok = oracle_host_ok(v, (size_t)(e2 - v));
  } else if (nl == 14 && !strncasecmp(p, "content-length", 14)) {
   const char *v = colon + 1;
   char *stop;
   while (v < eol && (*v == ' ' || *v == '\t')) v++;
   lengths++;
   if (v == eol || !isdigit((unsigned char)*v)) return 0;
   *len = strtoll(v, &stop, 10);
   while (stop < eol && (*stop == ' ' || *stop == '\t')) stop++;
   if (stop != eol) return 0;
  } else if (nl == 17 && !strncasecmp(p, "transfer-encoding", 17)) {
   return 0;
  }
  p = eol + 2;
 }
 if (hosts != 1 || !host_ok || lengths > 1) return 0;
 if (post && *len < 0) return 0;
 if (!post && *len > 0) return 0;
 if (*len > BODY_BOUND) return 0;
 return 1;
}

static long violations;
static char first_violation[200];

static char first_input[240];
static int capture_input;

/* Keep the first input that broke a rule, escaped, so a failure can be read and repeated. */
static void violation_input(const char *buf, size_t n)
{
 size_t i, o = 0;

 if (!capture_input)
  return;
 capture_input = 0;
 for (i = 0; i < n && o + 5 < sizeof first_input; i++) {
  unsigned char c = (unsigned char)buf[i];
  if (c >= ' ' && c < 0x7f) first_input[o++] = (char)c;
  else o += (size_t)snprintf(first_input + o, sizeof first_input - o, "\\x%02x", c);
 }
 first_input[o] = '\0';
 printf("first input that broke a rule (%s): %s\n", first_violation, first_input);
}

static void violate(const char *what)
{
 if (!violations++) {
  snprintf(first_violation, sizeof first_violation, "%s", what);
  capture_input = 1;
 }
}

/* Feed @n bytes in a buffer of exactly that size and hold the answer to the rules that must hold for any input. */
static int parse_once(const char *src, size_t n)
{
 WpeOllamaRequest a, b;
 int st_a, st_b;
 long long want_len;
 int allowed_by_oracle;
 char *buf = exact(src, n);

 st_a = wpe_ollama_parse(buf, n, PORT, BODY_BOUND, &a);
 st_b = wpe_ollama_parse(buf, n, PORT, BODY_BOUND, &b);
 if (st_a != st_b || a.reason != b.reason || a.head_len != b.head_len || strcmp(a.path, b.path) != 0)
  violate("the answer is not a function of the bytes");
 if (st_a != WPE_EGRESS_PARSE_MORE && st_a != WPE_EGRESS_PARSE_DONE && st_a != WPE_EGRESS_PARSE_BAD)
  violate("an answer that is none of MORE, DONE, BAD");
 if (st_a == WPE_EGRESS_PARSE_MORE && n >= WPE_EGRESS_REQUEST_MAX)
  violate("MORE is asked for at or past the size limit");
 if (st_a == WPE_EGRESS_PARSE_DONE) {
  if (a.head_len == 0 || a.head_len > n || memcmp(buf + a.head_len - 4, "\r\n\r\n", 4) != 0)
   violate("the head length is not the blank line's end");
  if (a.target_off + a.target_len > a.head_len)
   violate("the target lies outside the head");
  if (strnlen(a.path, sizeof a.path) >= sizeof a.path)
   violate("the path is not NUL ended");
 }
 allowed_by_oracle = oracle_allows(buf, n, &want_len);
 if (st_a == WPE_EGRESS_PARSE_DONE && a.reason == WPE_EGRESS_ALLOW) {
  if (!allowed_by_oracle) violate("a request is allowed that the design's rules refuse");
  else if (a.length != want_len) violate("the allowed request's length is not the header's");
 }
 if (st_a == WPE_EGRESS_PARSE_DONE && a.reason != WPE_EGRESS_ALLOW && allowed_by_oracle)
  violate("a request is refused that the design's rules allow");
 if (st_a == WPE_EGRESS_PARSE_BAD && allowed_by_oracle)
  violate("a request is called malformed that the design's rules allow");
 violation_input(buf, n);
 free(buf);
 return st_a;
}

/* ---- fixed requests ---- */

static const char GOOD_POST[] =
 "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Type: application/json\r\nContent-Length: 57\r\n\r\n";
static const char GOOD_GET[] = "GET /api/tags?x=1 HTTP/1.1\r\nHost: localhost:41234\r\n\r\n";

struct vector {
 const char *name;
 const char *bytes;
 int status;          /* the answer of the reader */
 int reason;          /* when DONE */
};

static const struct vector vectors[] = {
 { "a chat is allowed", GOOD_POST, WPE_EGRESS_PARSE_DONE, WPE_EGRESS_ALLOW },
 { "tags with a query is allowed", GOOD_GET, WPE_EGRESS_PARSE_DONE, WPE_EGRESS_ALLOW },
 { "completions is allowed", "POST /v1/chat/completions HTTP/1.1\r\nHost: [::1]:41234\r\nContent-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_ALLOW },
 { "a pull is not allowed", "POST /api/pull HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_NOT_ALLOWED },
 { "a delete is not allowed", "DELETE /api/delete HTTP/1.1\r\nHost: 127.0.0.1:41234\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_NOT_ALLOWED },
 { "copy, push and create are not allowed", "POST /api/push HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_NOT_ALLOWED },
 { "a prefix of a route is not the route", "POST /api/chatx HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_NOT_ALLOWED },
 { "a trailing slash is not the route", "POST /api/chat/ HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_NOT_ALLOWED },
 { "case is not folded", "POST /API/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_NOT_ALLOWED },
 { "dot dot", "POST /api/../api/pull HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PATH_TRICK },
 { "an encoded dot", "POST /api/%2e%2e/api/pull HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PATH_TRICK },
 { "an encoded slash", "POST /api%2Fpull HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PATH_TRICK },
 { "an encoded letter", "POST /api/%63hat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PATH_TRICK },
 { "a double slash", "POST /api//chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PATH_TRICK },
 { "a backslash", "POST /api\\chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PATH_TRICK },
 { "a path parameter", "POST /api/chat;x=/../pull HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PATH_TRICK },
 { "a whole URL to the filter", "POST http://127.0.0.1:41234/api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_ABSOLUTE },
 { "a whole URL to another host", "POST http://evil.test/api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_ABSOLUTE },
 { "a network-path reference", "POST //evil.test/api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_ABSOLUTE },
 { "another host", "POST /api/chat HTTP/1.1\r\nHost: evil.test\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_HOST_HEADER },
 { "the models port", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:11434\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_HOST_HEADER },
 { "no host", "POST /api/chat HTTP/1.1\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_HOST_HEADER },
 { "two hosts", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nHost: evil.test\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_HOST_HEADER },
 { "a get of a post route", "GET /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_METHOD },
 { "a post of a get route", "POST /api/tags HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 0\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_METHOD },
 { "a post with no length", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_LENGTH },
 { "a chunked post", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nTransfer-Encoding: chunked\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_LENGTH },
 { "a length that is not a number", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 5x\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_LENGTH },
 { "a negative length", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: -1\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_LENGTH },
 { "a body on a get", "GET /api/tags HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 5\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_LENGTH },
 { "a body past the bound", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 1000001\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_TOO_LARGE },
 { "a body at the bound", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 1000000\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_ALLOW },
 { "two lengths", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_BAD, 0 },
 { "a folded header", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\n Content-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_BAD, 0 },
 { "a space before the colon", "POST /api/chat HTTP/1.1\r\nHost : 127.0.0.1:41234\r\nContent-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_BAD, 0 },
 { "a bare line feed", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\nContent-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_BAD, 0 },
 { "http 1.0", "POST /api/chat HTTP/1.0\r\nHost: 127.0.0.1:41234\r\nContent-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_BAD, 0 },
 { "a lower case method", "post /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\nContent-Length: 2\r\n\r\n", WPE_EGRESS_PARSE_BAD, 0 },
 { "no target", "POST  HTTP/1.1\r\nHost: 127.0.0.1:41234\r\n\r\n", WPE_EGRESS_PARSE_BAD, 0 },
 { "a connect", "CONNECT evil.test:443 HTTP/1.1\r\nHost: evil.test:443\r\n\r\n", WPE_EGRESS_PARSE_DONE, WPE_EGRESS_BAD_REQUEST },
 { "an unfinished head", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:41234\r\n", WPE_EGRESS_PARSE_MORE, 0 }
};

/* @scenario SC-ai-contain-p4d-fuzz-parse */
static void test_the_fixed_requests_are_read_as_the_design_says(void)
{
 size_t i, bad = 0;
 test_watchdog_case("vectors", CASE_SECS);
 violations = 0;
 for (i = 0; i < sizeof vectors / sizeof vectors[0]; i++) {
  WpeOllamaRequest r;
  size_t n = strlen(vectors[i].bytes);
  char *buf = exact(vectors[i].bytes, n);
  int st = wpe_ollama_parse(buf, n, PORT, BODY_BOUND, &r);

  if (st != vectors[i].status || (st == WPE_EGRESS_PARSE_DONE && r.reason != vectors[i].reason)) {
   printf("FAIL: %s: status %d reason %d (want %d, %d)\n", vectors[i].name, st, r.reason,
          vectors[i].status, vectors[i].reason);
   bad++;
  }
  free(buf);
  parse_once(vectors[i].bytes, n);
 }
 check(bad == 0, "every fixed request is read with the status and the reason the design gives");
 check(violations == 0, first_violation[0] ? first_violation : "the oracle agreed on every fixed request");
}

static void test_the_head_and_the_target_are_located_exactly(void)
{
 WpeOllamaRequest r;
 char both[sizeof GOOD_POST + 16];
 size_t n = strlen(GOOD_POST);

 memcpy(both, GOOD_POST, n);
 memcpy(both + n, "{\"model\":\"m\"}", 13);
 test_watchdog_case("locate", CASE_SECS);
 check(wpe_ollama_parse(both, n + 13, PORT, BODY_BOUND, &r) == WPE_EGRESS_PARSE_DONE, "a head followed by body bytes is read");
 check(r.head_len == n, "the head ends at its blank line, the body bytes are not part of it");
 check(r.target_len == strlen("/api/chat") && memcmp(both + r.target_off, "/api/chat", r.target_len) == 0,
       "the target is located in the bytes read");
 check(strcmp(r.method, "POST") == 0 && strcmp(r.path, "/api/chat") == 0 && r.length == 57,
       "method, path and length are read");
 check(wpe_ollama_parse(GOOD_GET, strlen(GOOD_GET), PORT, BODY_BOUND, &r) == WPE_EGRESS_PARSE_DONE &&
       strcmp(r.path, "/api/tags") == 0 && r.target_len == strlen("/api/tags?x=1") && r.length == -1,
       "a query is part of the target and not of the path");
}

/* ---- the generator's rows ---- */

static void test_every_prefix_of_a_valid_request_is_more_until_the_blank_line(void)
{
 const char *corpus[] = { GOOD_POST, GOOD_GET };
 size_t c, n, len;
 int bad = 0;

 test_watchdog_case("prefixes", CASE_SECS);
 violations = 0;
 for (c = 0; c < 2; c++) {
  len = strlen(corpus[c]);
  for (n = 0; n <= len; n++) {
   int st = parse_once(corpus[c], n);
   if (n < len && st != WPE_EGRESS_PARSE_MORE) bad++;
   if (n == len && st != WPE_EGRESS_PARSE_DONE) bad++;
  }
 }
 check(bad == 0, "a prefix is MORE until the whole head is there, and the whole one is DONE");
 check(violations == 0, first_violation[0] ? first_violation : "the rules held for every prefix");
}

static void mutate(char *b, size_t *n, size_t cap)
{
 static const char special[] = "\r\n :[]\\\0\xff\x80\t/@%;.?#";
 unsigned how = rnd(9);
 size_t at = *n ? rnd((unsigned)*n) : 0, k;

 switch (how) {
 case 0: if (*n) b[at] = (char)rnd(256); break;
 case 1: if (*n) b[at] = special[rnd(sizeof special - 1)]; break;
 case 2: if (*n) { memmove(b + at, b + at + 1, *n - at - 1); (*n)--; } break;
 case 3: if (*n + 1 < cap) { memmove(b + at + 1, b + at, *n - at); b[at] = special[rnd(sizeof special - 1)]; (*n)++; } break;
 case 4: if (*n > 1) *n = 1 + rnd((unsigned)*n - 1); break;
 case 5: if (*n && *n + 8 < cap) { k = rnd(8) + 1; memmove(b + at + k, b + at, *n - at); memset(b + at, b[at], k); *n += k; } break;
 case 6: if (*n) { b[at] ^= (char)(1u << rnd(8)); } break;
 case 7: if (*n >= 4 && at + 4 < *n) memcpy(b + at, "\r\n\r\n", 4); break;
 default: if (*n && *n + 40 < cap) { memmove(b + at + 22, b + at, *n - at); memcpy(b + at, "Content-Length: 5\r\nX: ", 22); *n += 22; } break;
 }
}

static void test_mutations_of_valid_requests_never_break_the_rules(void)
{
 const char *s = getenv("XWPE_FUZZ_ITER");
 long iter = (s && atol(s) > 0) ? atol(s) : ITER_DEFAULT, i;
 char work[REQUEST_BUF];
 size_t n, m;
 long allowed = 0;

 test_watchdog_case("mutations", CASE_SECS);
 violations = 0;
 for (i = 0; i < iter; i++) {
  const char *src = (i & 1) ? GOOD_GET : GOOD_POST;
  n = strlen(src);
  memcpy(work, src, n);
  for (m = rnd(4) + 1; m > 0; m--)
   mutate(work, &n, sizeof work);
  if (parse_once(work, n) == WPE_EGRESS_PARSE_DONE) {
   WpeOllamaRequest r;
   char *buf = exact(work, n);
   if (wpe_ollama_parse(buf, n, PORT, BODY_BOUND, &r) == WPE_EGRESS_PARSE_DONE && r.reason == WPE_EGRESS_ALLOW)
    allowed++;
   free(buf);
  }
 }
 check(violations == 0, first_violation[0] ? first_violation : "no mutation broke a rule or fooled the oracle");
 check(allowed > 0, "some mutations are still allowed requests, so the oracle was tried on both answers");
}

static void test_random_bytes_never_break_the_rules(void)
{
 char work[REQUEST_BUF];
 long i;

 test_watchdog_case("random", CASE_SECS);
 violations = 0;
 for (i = 0; i < ITER_DEFAULT / 4; i++) {
  size_t n = rnd(600), k;
  for (k = 0; k < n; k++) work[k] = (char)rnd(256);
  if (n > 8 && (i & 1)) memcpy(work + n - 4, "\r\n\r\n", 4);
  parse_once(work, n);
 }
 check(violations == 0, first_violation[0] ? first_violation : "random bytes broke no rule");
}

static void test_the_size_limit_holds_on_both_sides(void)
{
 static char big[REQUEST_BUF];

 test_watchdog_case("limit", CASE_SECS);
 violations = 0;
 memset(big, 'a', sizeof big);
 check(parse_once(big, WPE_EGRESS_REQUEST_MAX) == WPE_EGRESS_PARSE_BAD, "a full buffer with no blank line is refused");
 check(parse_once(big, WPE_EGRESS_REQUEST_MAX - 1) == WPE_EGRESS_PARSE_MORE, "one byte under the limit with no blank line waits for more");
 check(parse_once(big, REQUEST_BUF) == WPE_EGRESS_PARSE_BAD, "far past the limit is refused");
 check(violations == 0, first_violation[0] ? first_violation : "the rules held at the limit");
}

/* ---- the endpoint judge ---- */

static int local(const char *url, char *host, int *port)
{
 char *copy = exact(url, strlen(url) + 1);
 int rc = wpe_ollama_endpoint_local(copy, host, 64, port);
 free(copy);
 return rc;
}

/* @scenario SC-ai-contain-p4d-fuzz-endpoint */
static void test_only_plain_http_on_this_machine_is_a_local_endpoint(void)
{
 static const char *const good[] = {
  "http://localhost:11434", "http://localhost", "http://LOCALHOST:11434/", "http://127.0.0.1:11434",
  "http://127.1.2.3:8080/v1", "http://[::1]:11434", "HTTP://127.0.0.1:1",
  /* A port written with leading zeros names the port it ends with, as the URL
     parser of the HTTP client reads it: one reader, one answer. */
  "http://[::1]:000000000000000000000000000000011434",
  /* A query or a fragment after the port ends the authority. */
  "http://127.0.0.1:11434?x=1", "http://[::1]:11434#top"
 };
 static const char *const bad[] = {
  "https://127.0.0.1:11434", "http://192.0.2.7:11434", "http://example.invalid:11434", "http://10.0.0.1:11434",
  "http://0.0.0.0:11434", "http://localhost.evil.test:11434", "http://127.0.0.1.evil.test:11434",
  "http://user@127.0.0.1:11434", "http://evil.test@127.0.0.1:11434", "http://127.0.0.1:0", "http://127.0.0.1:65536",
  "http://127.0.0.1:", "http://127.0.0.1:99x", "http://[::2]:11434", "http://[::1", "http://", "", "localhost:11434",
  "ftp://127.0.0.1", "http://[::ffff:127.0.0.1]:11434", "http://2130706433:11434", "http://0x7f.0.0.1:11434",
  /* Brackets hold an address: a name in them is no endpoint, whatever the
     name is. */
  "http://[localhost]:11434",
  /* The authority ends where the HTTP client's does, at the first '/': a '?'
     or a '#' in the host is part of the name the editor connects to, so it
     never cuts the name short to this machine. */
  "http://localhost#.example.com", "http://127.0.0.1?.evil.test", "http://127.0.0.1#@evil.test:11434"
 };
 char host[64];
 int port = 0;
 size_t i;
 int bad_n = 0;

 test_watchdog_case("endpoint", CASE_SECS);
 for (i = 0; i < sizeof good / sizeof good[0]; i++)
  if (!local(good[i], host, &port)) { printf("FAIL: %s is local\n", good[i]); bad_n++; }
 for (i = 0; i < sizeof bad / sizeof bad[0]; i++)
  if (local(bad[i], host, &port)) { printf("FAIL: %s is not local\n", bad[i]); bad_n++; }
 check(bad_n == 0, "every listed address is judged as the design says");
 check(local("http://localhost", host, &port) && port == 80 && strcmp(host, "localhost") == 0, "a missing port is 80");
 check(local("http://[::1]:5", host, &port) && port == 5 && strcmp(host, "::1") == 0, "an IPv6 host is given without brackets");
 check(!wpe_ollama_endpoint_local(NULL, host, sizeof host, &port), "no address is not local");
}

static void test_hostile_endpoints_never_break_the_judge(void)
{
 char work[300], host[64];
 long i;
 int port, bad_n = 0;

 test_watchdog_case("hostile", CASE_SECS);
 for (i = 0; i < ITER_DEFAULT / 4; i++) {
  size_t n = rnd(sizeof work - 1), k;
  char *copy;
  memcpy(work, "http://", 7);
  for (k = 7; k < n; k++) work[k] = (char)(rnd(4) ? "0123456789.:[]@/lh"[rnd(18)] : (char)rnd(256));
  work[n < 7 ? 7 : n] = '\0';
  copy = exact(work, strlen(work) + 1);
  if (wpe_ollama_endpoint_local(copy, host, sizeof host, &port)) {
   if (strnlen(host, sizeof host) >= sizeof host || port < 1 || port > 65535) bad_n++;
   if (strcasecmp(host, "localhost") != 0 && strchr(host, '@')) bad_n++;
  }
  free(copy);
 }
 check(bad_n == 0, "a hostile address is refused or read inside its buffers");
}

int main(void)
{
 const char *s = getenv("XWPE_FUZZ_SEED");
 rng = (s && atoll(s)) ? (unsigned long long)atoll(s) : SEED_DEFAULT;
 test_the_fixed_requests_are_read_as_the_design_says();
 test_the_head_and_the_target_are_located_exactly();
 test_every_prefix_of_a_valid_request_is_more_until_the_blank_line();
 test_mutations_of_valid_requests_never_break_the_rules();
 test_random_bytes_never_break_the_rules();
 test_the_size_limit_holds_on_both_sides();
 test_only_plain_http_on_this_machine_is_a_local_endpoint();
 test_hostile_endpoints_never_break_the_judge();
 test_watchdog_disarm();
 printf(fail ? "FAIL\n" : "ALL OK\n");
 return fail;
}
