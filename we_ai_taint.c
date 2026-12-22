/* we_ai_taint.c -- text read in a conversation, and the hosts the user allowed after it.  See we_ai_taint.h. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "we_ai_taint.h"

static char *taint_user_text;                       /* what the user typed in this conversation */
static char *taint_source;                          /* the first thing read, NULL when none */
static char *taint_hosts[WPE_AI_TAINT_HOSTS_MAX];   /* the hosts allowed, letters folded */
static int taint_nhosts;

/* The ports a web address means when it names none, and the characters that end a word of the user's text
   or a web address inside it. */
#define TAINT_PORT_HTTP 80
#define TAINT_PORT_HTTPS 443
#define TAINT_PORT_MAX 65535
#define TAINT_WORD_ENDS " \t\r\n\"'<>()[]{}`,"
#define TAINT_TRAILING ".:;!?"
#define TAINT_SCHEME_SEP "://"

/** taint_dup_folded - A copy of @s with the host's letters folded (Evil.EXAMPLE is evil.example); NULL out of memory. */
static char *taint_dup_folded(const char *s)
{
 size_t len = strlen(s), i;
 char *copy = malloc(len + 1);

 if (!copy) return NULL;
 for (i = 0; i < len; i++) copy[i] = (char)tolower((unsigned char)s[i]);
 copy[len] = '\0';
 return copy;
}

void wpe_ai_taint_begin(const char *user_text)
{
 int i;

 free(taint_user_text);
 taint_user_text = user_text ? strdup(user_text) : NULL;
 free(taint_source);
 taint_source = NULL;
 for (i = 0; i < taint_nhosts; i++) free(taint_hosts[i]);
 taint_nhosts = 0;
}

void wpe_ai_taint_typed_add(const char *text)
{
 size_t have = taint_user_text ? strlen(taint_user_text) : 0;
 size_t room = have + strlen(text ? text : "") + 2;
 char *more;

 if (!text || !*text) return;
 more = realloc(taint_user_text, room);
 if (!more) return;
 taint_user_text = more;
 if (have) taint_user_text[have++] = '\n';
 snprintf(taint_user_text + have, room - have, "%s", text);
}

void wpe_ai_taint_read(const char *source)
{
 if (taint_source || !source || !*source) return;
 taint_source = strndup(source, strcspn(source, "\n"));
}

const char *wpe_ai_taint_source(void)
{
 return taint_source;
}

/* A web address taken apart in place: the parts point into the text it was read from. */
typedef struct {
 const char *scheme;  size_t scheme_len;   /* none for a bare host */
 const char *host;    size_t host_len;
 long port;                                /* -1 when none is named */
 const char *path;    size_t path_len;     /* from the first "/", "?" up to a "#"; empty is "/" */
} TaintUrl;

/** taint_scheme_is - Is the scheme of @u the web's @word? */
static int taint_scheme_is(const TaintUrl *u, const char *word)
{
 return u->scheme_len == strlen(word) && strncasecmp(u->scheme, word, u->scheme_len) == 0;
}

/** taint_port_of - The port @u means: the one it names, else the web's own for the scheme of @by. */
static long taint_port_of(const TaintUrl *u, const TaintUrl *by)
{
 if (u->port >= 0) return u->port;
 return taint_scheme_is(by, "https") ? TAINT_PORT_HTTPS : TAINT_PORT_HTTP;
}

/** taint_port_parse - The port of the digits [@s, @s + @len): -1 when they are no port. */
static long taint_port_parse(const char *s, size_t len)
{
 long port = 0;
 size_t i;

 if (len == 0) return -1;
 for (i = 0; i < len; i++) {
  if (!isdigit((unsigned char)s[i])) return -1;
  port = port * 10 + (s[i] - '0');
  if (port > TAINT_PORT_MAX) return -1;
 }
 return port;
}

/**
 * taint_parse - Take the word @t apart as a web address.
 * Return: 1 for http or https with a host (a bare host needs a dot), else 0.
 */
static int taint_parse(const char *t, TaintUrl *u)
{
 const char *sep = strstr(t, TAINT_SCHEME_SEP), *auth, *colon;
 size_t auth_len;

 memset(u, 0, sizeof *u);
 u->port = -1;
 if (sep) {
  u->scheme = t;
  u->scheme_len = (size_t)(sep - t);
  if (!taint_scheme_is(u, "http") && !taint_scheme_is(u, "https")) return 0;
  auth = sep + strlen(TAINT_SCHEME_SEP);
 } else {
  auth = t;
 }
 auth_len = strcspn(auth, "/?#");
 colon = memchr(auth, ':', auth_len);
 u->host = auth;
 u->host_len = colon ? (size_t)(colon - auth) : auth_len;
 if (u->host_len == 0 || (!sep && !memchr(auth, '.', u->host_len))) return 0;
 if (colon) {
  u->port = taint_port_parse(colon + 1, auth_len - u->host_len - 1);
  if (u->port < 0) return 0;
 }
 u->path = auth + auth_len;
 u->path_len = strcspn(u->path, "#");
 return 1;
}

/** taint_path_same - Are the paths of @a and @b the same: an empty path is "/", the rest letter for letter? */
static int taint_path_same(const TaintUrl *a, const TaintUrl *b)
{
 const char *pa = a->path_len ? a->path : "/", *pb = b->path_len ? b->path : "/";
 size_t la = a->path_len ? a->path_len : 1, lb = b->path_len ? b->path_len : 1;

 return la == lb && memcmp(pa, pb, la) == 0;
}

/**
 * taint_same - Does the address @typed, as the user wrote it, mean the address @wanted?
 * The host and the port are equal as wholes (h:419 is not h:41), the host without regard to case, the web's own port
 * the same as none, an empty path the same as "/"; a scheme the user typed must be the one wanted, and a bare host
 * means http and https of that host.  Another page of a typed host is another address.
 */
static int taint_same(const TaintUrl *wanted, const TaintUrl *typed)
{
 if (wanted->host_len != typed->host_len || strncasecmp(wanted->host, typed->host, wanted->host_len) != 0) return 0;
 if (typed->scheme_len && (wanted->scheme_len != typed->scheme_len ||
                           strncasecmp(wanted->scheme, typed->scheme, typed->scheme_len) != 0)) return 0;
 if (taint_port_of(typed, wanted) != taint_port_of(wanted, wanted)) return 0;
 return taint_path_same(wanted, typed);
}

/** taint_word_typed - Is the word [@word, @word + @len) of the user's text an address that means @wanted? */
static int taint_word_typed(const char *word, size_t len, const TaintUrl *wanted)
{
 TaintUrl typed;
 char *copy;
 int same;

 while (len > 0 && strchr(TAINT_TRAILING, word[len - 1])) len--;
 copy = strndup(word, len);
 if (!copy) return 0;
 same = taint_parse(copy, &typed) && taint_same(wanted, &typed);
 free(copy);
 return same;
}

/** taint_address_typed - Did the user write an address that means @wanted anywhere in his text? */
static int taint_address_typed(const TaintUrl *wanted)
{
 const char *p = taint_user_text;

 while (p && *p) {
  size_t skip = strspn(p, TAINT_WORD_ENDS), len;

  p += skip;
  len = strcspn(p, TAINT_WORD_ENDS);
  if (len && taint_word_typed(p, len, wanted)) return 1;
  p += len;
 }
 return 0;
}

int wpe_ai_taint_typed(const char *arg)
{
 TaintUrl wanted;

 if (!arg || !*arg || !taint_user_text) return 0;
 if (strstr(arg, TAINT_SCHEME_SEP) && !strpbrk(arg, " \t\n") && taint_parse(arg, &wanted))
  return taint_address_typed(&wanted);
 return strstr(taint_user_text, arg) != NULL;
}

/** Is @host allowed already? */
static int taint_host_allowed(const char *host)
{
 char *folded = taint_dup_folded(host);
 int i, found = 0;

 if (!folded) return 0;
 for (i = 0; i < taint_nhosts && !found; i++)
  found = strcmp(taint_hosts[i], folded) == 0;
 free(folded);
 return found;
}

int wpe_ai_taint_asks(const char *arg, const char *host, int whole)
{
 if (!taint_source) return 0;
 if (wpe_ai_taint_typed(arg)) return 0;
 return !whole || !taint_host_allowed(host);
}

int wpe_ai_taint_asks_command(const char *arg)
{
 return taint_source != NULL && !wpe_ai_taint_typed(arg);
}

void wpe_ai_taint_allow(const char *host)
{
 char *kept;

 if (taint_nhosts >= WPE_AI_TAINT_HOSTS_MAX || taint_host_allowed(host)) return;
 kept = taint_dup_folded(host);
 if (kept) taint_hosts[taint_nhosts++] = kept;
}
