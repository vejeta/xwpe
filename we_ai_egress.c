/* we_ai_egress.c - the egress proxy (see we_ai_egress.h).
 *
 * One listener and a few tunnels, all on the editor's fd loop; the only
 * thread is the one that waits for a name to resolve, so a slow resolver never
 * freezes the editor.  Compiled only under --enable-ai (WPE_AI). */
#ifdef HAVE_CONFIG_H
# include <config.h>
#endif

#ifdef WPE_AI

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef HAVE_SYS_RANDOM_H
# include <sys/random.h>
#endif
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_ai_egress.h"
#include "we_ai_authority.h"
#include "we_fdloop.h"
#include "we_fmt.h"

/* ---- numbers and words ---------------------------------------------------- */

#define EGRESS_RELAY_BUF     16384   /* bytes held for one direction of a tunnel */
#define EGRESS_LISTEN_BACKLOG 8
#define EGRESS_B64_MAX       64
#define EGRESS_USER          "x"     /* the name in the proxy URL: x:<credential>@ */
#define EGRESS_HOST_SHOWN    80      /* a host as the trace line shows it */
#define EGRESS_LINE_MAX      200
#define EGRESS_ANSWER_MAX    256
#define EGRESS_SEAM_ADDR     "127.0.0.1"
#define EGRESS_LIST_MAX      WPE_EGRESS_HOSTS_MAX
#define EGRESS_HOST_LEN_MAX  253     /* the longest host name */
#define EGRESS_LABEL_MAX     63      /* the longest part of a host name between dots */

/* How a request ended, what the client is told. */
#define EGRESS_OK_LINE   "HTTP/1.1 200 Connection established\r\n\r\n"
#define EGRESS_ANSWER_FMT "HTTP/1.1 %d %s\r\nContent-Length: 0\r\nConnection: close\r\n%s\r\n"
#define EGRESS_AUTH_HDR  "Proxy-Authenticate: Basic realm=\"xwpe\"\r\n"

enum {
 EGRESS_READING,     /* the request is being read */
 EGRESS_RESOLVING,   /* the name is with the resolver thread */
 EGRESS_CONNECTING,  /* a connection to the host is being made */
 EGRESS_RELAYING     /* the tunnel is open */
};

typedef struct {
 char   buf[EGRESS_RELAY_BUF];
 size_t len, off;
 int    eof;         /* the source said it has no more */
 int    shut;        /* the destination was told */
 int    sink;        /* the destination takes no more: what the source still sends is dropped */
 int    bounded;     /* only @left more bytes are read from the source (a request body) */
 long long left;
 int    keep_open;   /* the end of this direction is not sent on: a server that sees the
                        request side close may take the request for abandoned */
} EgressDir;

/* What a listener serves. */
enum {
 EGRESS_KIND_TUNNEL,   /* the CONNECT proxy */
 EGRESS_KIND_OLLAMA    /* the filter in front of the user's model server */
};

/* What the resolver thread and the loop share.  Whoever lets go second frees it. */
typedef struct {
 atomic_int       refs;
 atomic_int       done;        /* 1 once res and rc are set; the thread's end then closes */
 int              wake_fd;     /* the thread's end of the pair */
 char             host[256];
 struct addrinfo *res;
 int              rc;
} EgressResolve;

typedef struct egress_conn {
 struct wpe_egress *srv;
 int              used;
 int              state;
 int              cfd, ufd;     /* the client's socket, the host's */
 int              rfd;          /* the loop's end of the resolver pair, or -1 */
 int              timer;
 long long        last_ms;      /* the last byte moved, or the last step */
 long             limit_ms;     /* how long a silence may last in this state */
 char             req[WPE_EGRESS_REQUEST_MAX + 1];
 size_t           req_len;
 char             host[256];
 int              port;
 int              exempt;       /* the address is one the proxy chose itself, so the public-address judge does not
                                  apply: the test seam's host (egress_host_is_seam) or the user's local model
                                  server (wpe_ollama_endpoint_local) */
 EgressResolve   *resolve;
 struct addrinfo *addrs, *next;
 EgressDir        up, down;    /* client -> host, host -> client */
} EgressConn;

struct wpe_egress {
 int          listen_fd;
 int          port;
 char         cred[WPE_EGRESS_CRED_LEN + 1];
 char         hosts[EGRESS_LIST_MAX];
 int          own_list_only;   /* the built-in hosts do not apply to this proxy */
 char         seam_host[256];
 struct sockaddr_in seam_addr;
 int          seam_set;
 int          kind;                 /* EGRESS_KIND_* */
 wpe_ollama_endpoint_fn endpoint;   /* the filter's: the model server now */
 void        *endpoint_ud;
 long long    body_max;
 long         idle_ms, setup_ms;
 wpe_egress_trace_fn trace;
 void        *trace_ud;
 wpe_egress_refused_fn refused;
 EgressConn   conns[WPE_EGRESS_CONN_MAX];
};

static void egress_on_client(int fd, void *data);
static void egress_on_upstream(int fd, void *data);
static void egress_conn_close(EgressConn *c);
static void egress_timer_fired(void *data);
static void egress_free_seam_addrs(struct addrinfo *a);

/* ---- reasons --------------------------------------------------------------- */

const char *wpe_egress_reason_name(int reason)
{
 switch (reason) {
 case WPE_EGRESS_ALLOW:         return "allow";
 case WPE_EGRESS_NO_CREDENTIAL: return "no-credential";
 case WPE_EGRESS_BAD_REQUEST:   return "bad-request";
 case WPE_EGRESS_METHOD:        return "method";
 case WPE_EGRESS_PORT:          return "port";
 case WPE_EGRESS_NOT_LISTED:    return "not-listed";
 case WPE_EGRESS_PRIVATE:       return "private-address";
 case WPE_EGRESS_BUSY:          return "busy";
 case WPE_EGRESS_PATH_TRICK:    return "path-trick";
 case WPE_EGRESS_ABSOLUTE:      return "absolute-uri";
 case WPE_EGRESS_HOST_HEADER:   return "host-header";
 case WPE_EGRESS_NOT_ALLOWED:   return "not-allowed";
 case WPE_EGRESS_LENGTH:        return "length";
 case WPE_EGRESS_TOO_LARGE:     return "too-large";
 case WPE_EGRESS_ENDPOINT:      return "endpoint-not-local";
 default:                       return "unreachable";
 }
}

/* ---- the address judge ------------------------------------------------------ */

/**
 * egress_v4_public - Is an IPv4 address (host order) one a tunnel may go to?
 * @a: the address.
 *
 * Refuses the ranges that are not the public internet: this host and network,
 * private, shared (carrier-grade NAT), loopback, link-local, protocol and
 * documentation blocks, benchmarking, multicast and everything reserved.
 */
static int egress_v4_public(unsigned long a)
{
 unsigned b0 = (unsigned)(a >> 24) & 0xff, b1 = (unsigned)(a >> 16) & 0xff;
 unsigned b2 = (unsigned)(a >> 8) & 0xff;

 if (b0 == 0 || b0 == 10 || b0 == 127 || b0 >= 224)
  return 0;
 if (b0 == 100 && b1 >= 64 && b1 <= 127)
  return 0;
 if (b0 == 169 && b1 == 254)
  return 0;
 if (b0 == 172 && b1 >= 16 && b1 <= 31)
  return 0;
 if (b0 == 192 && b1 == 0 && (b2 == 0 || b2 == 2))
  return 0;
 if (b0 == 192 && b1 == 168)
  return 0;
 if (b0 == 198 && (b1 == 18 || b1 == 19))
  return 0;
 if (b0 == 198 && b1 == 51 && b2 == 100)
  return 0;
 if (b0 == 203 && b1 == 0 && b2 == 113)
  return 0;
 return 1;
}

/**
 * egress_v6_embedded - The IPv4 address an IPv6 one carries, when it carries one.
 * @a: the 16 bytes; @v4: receives it (host order).
 * Return: 1 for a mapped (::ffff:a.b.c.d), SIIT (::ffff:0:a.b.c.d), NAT64
 * (64:ff9b::/96), 6to4 (2002::/16) or deprecated compatible (::a.b.c.d)
 * address, else 0.
 */
static int egress_v6_embedded(const unsigned char *a, unsigned long *v4)
{
 static const unsigned char mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
 static const unsigned char nat64[12]  = { 0, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0 };
 static const unsigned char siit[12]   = { 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0 };
 static const unsigned char zeros[12]  = { 0 };
 int off = -1;

 if (!memcmp(a, mapped, 12) || !memcmp(a, nat64, 12) || !memcmp(a, siit, 12) ||
     !memcmp(a, zeros, 12))
  off = 12;
 else if (a[0] == 0x20 && a[1] == 0x02)
  off = 2;
 if (off < 0)
  return 0;
 *v4 = ((unsigned long)a[off] << 24) | ((unsigned long)a[off + 1] << 16) |
       ((unsigned long)a[off + 2] << 8) | (unsigned long)a[off + 3];
 return 1;
}

/** One IPv6 prefix a tunnel never goes to: its leading bytes and its length in bits. */
struct egress_v6_prefix
{
 unsigned char bytes[8];
 int bits;
};

/* Special-use ranges that no public host answers from: local-use NAT64
   (64:ff9b:1::/48), the discard-only block (100::/64), and the IETF protocol
   block (2001::/23), which holds Teredo (2001::/32), benchmarking
   (2001:2::/48) and the other protocol anycast ranges. */
static const struct egress_v6_prefix egress_v6_special[] = {
 { { 0x00, 0x64, 0xff, 0x9b, 0x00, 0x01, 0, 0 }, 48 },
 { { 0x01, 0, 0, 0, 0, 0, 0, 0 }, 64 },
 { { 0x20, 0x01, 0, 0, 0, 0, 0, 0 }, 23 },
 { { 0x20, 0x01, 0x00, 0x02, 0, 0, 0, 0 }, 48 }
};

/**
 * egress_v6_in_prefix - Does an IPv6 address begin with a prefix?
 * @a: the 16 bytes; @p: the prefix (at most 64 bits long).
 */
static int egress_v6_in_prefix(const unsigned char *a, const struct egress_v6_prefix *p)
{
 int whole = p->bits / 8, rest = p->bits % 8;

 if (memcmp(a, p->bytes, (size_t)whole))
  return 0;
 if (rest == 0)
  return 1;
 return ((a[whole] ^ p->bytes[whole]) >> (8 - rest)) == 0;
}

/** egress_v6_is_special - Is an IPv6 address in one of the special-use ranges above? */
static int egress_v6_is_special(const unsigned char *a)
{
 size_t i;

 for (i = 0; i < sizeof egress_v6_special / sizeof egress_v6_special[0]; i++)
  if (egress_v6_in_prefix(a, &egress_v6_special[i]))
   return 1;
 return 0;
}

/**
 * egress_v6_public - Is an IPv6 address one a tunnel may go to?
 * @a: the 16 bytes.
 */
static int egress_v6_public(const unsigned char *a)
{
 unsigned long v4;

 if (egress_v6_embedded(a, &v4))
  return egress_v4_public(v4);
 if (egress_v6_is_special(a))
  return 0;
 if ((a[0] & 0xfe) == 0xfc)                       /* fc00::/7 unique-local */
  return 0;
 if (a[0] == 0xfe && (a[1] & 0xc0) >= 0x80)       /* fe80::/10 link-local, fec0::/10 site-local */
  return 0;
 if (a[0] == 0xff)                                /* multicast */
  return 0;
 if (a[0] == 0x20 && a[1] == 0x01 && a[2] == 0x0d && a[3] == 0xb8)   /* documentation */
  return 0;
 if (a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0 && a[4] == 0 && a[5] == 0 &&
     a[6] == 0 && a[7] == 0 && a[8] == 0 && a[9] == 0 && a[10] == 0 && a[11] == 0 &&
     a[12] == 0 && a[13] == 0 && a[14] == 0)      /* :: and ::1 */
  return 0;
 return 1;
}

/** wpe_egress_address_public - See we_ai_egress.h.  The one judge of where a tunnel may end. */
int wpe_egress_address_public(const struct sockaddr *sa)
{
 if (!sa)
  return 0;
 if (sa->sa_family == AF_INET)
  return egress_v4_public(ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr));
 if (sa->sa_family == AF_INET6)
  return egress_v6_public(((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr);
 return 0;
}

/* ---- the host list ------------------------------------------------------------ */

/** egress_name_eq - Equal names, ignoring case: @an bytes of @a and @bn bytes of @b (neither is NUL ended here). */
static int egress_name_eq(const char *a, size_t an, const char *b, size_t bn)
{
 size_t i;

 if (an != bn)
  return 0;
 for (i = 0; i < an; i++)
  if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
   return 0;
 return 1;
}

/** egress_entry_matches - Does one list entry (@e, @n bytes) name @host (@hn bytes)? */
static int egress_entry_matches(const char *e, size_t n, const char *host, size_t hn)
{
 size_t suffix;

 if (n > 2 && e[0] == '*' && e[1] == '.') {
  suffix = n - 1;                      /* ".example.com" */
  if (hn <= suffix)
   return 0;
  return egress_name_eq(host + hn - suffix, suffix, e + 1, suffix);
 }
 return egress_name_eq(host, hn, e, n);
}

/** egress_list_has - Does the comma separated @list name @host (@hn bytes)? */
static int egress_list_has(const char *list, const char *host, size_t hn)
{
 const char *p = list;

 while (p && *p) {
  size_t n;

  while (*p == ',' || *p == ' ')
   p++;
  n = strcspn(p, ", ");
  if (n && egress_entry_matches(p, n, host, hn))
   return 1;
  p += n;
 }
 return 0;
}

/** egress_host_length - The length of @host without one trailing dot; 0 for no host. */
static size_t egress_host_length(const char *host)
{
 size_t hn;

 if (!host || !*host)
  return 0;
 hn = strlen(host);
 if (hn > 1 && host[hn - 1] == '.')
  hn--;
 return hn;
}

/** wpe_egress_host_listed - See we_ai_egress.h. */
int wpe_egress_host_listed(const char *extra, const char *host)
{
 size_t hn = egress_host_length(host);

 if (!hn)
  return 0;
 return egress_list_has(WPE_EGRESS_DEFAULT_HOSTS, host, hn) || egress_list_has(extra, host, hn);
}

/** wpe_egress_host_in_list - See we_ai_egress.h. */
int wpe_egress_host_in_list(const char *list, const char *host)
{
 size_t hn = egress_host_length(host);

 return hn && egress_list_has(list, host, hn);
}

/* ---- the user's list: what an entry may be ------------------------------------------ */

/* Why an entry of the user's list is dropped, as the user reads it. */
#define EGRESS_WHY_WILDCARD "wildcard"
#define EGRESS_WHY_PORT     "port"
#define EGRESS_WHY_ADDRESS  "private address"
#define EGRESS_WHY_NAME     "not a host name"
#define EGRESS_WHY_ROOM     "list too long"
/* What separates the entries of the list. */
#define EGRESS_ENTRY_SEPARATORS ", \t\r\n"
/* The longest entry looked at; a longer one is not a host name whatever it says. */
#define EGRESS_ENTRY_MAX 300

/** egress_label_char - May @ch stand in a label of a host name: an ASCII letter, a digit or a hyphen? */
static int egress_label_char(char ch)
{
 return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-';
}

/**
 * egress_label_ok -Is the part of a host name from @s (@n bytes) a label?
 * @s: its first byte; @n: its length.
 * Return: 1 for letters, digits and hyphens, not starting or ending with a hyphen,
 * not empty and not over EGRESS_LABEL_MAX.
 */
static int egress_label_ok(const char *s, size_t n)
{
 size_t i;

 if (n == 0 || n > EGRESS_LABEL_MAX || s[0] == '-' || s[n - 1] == '-')
  return 0;
 for (i = 0; i < n; i++)
  if (!egress_label_char(s[i]))
   return 0;
 return 1;
}

/**
 * egress_name_ok - Is @name (@n bytes, no trailing dot) a host name?
 * Return: 1 when every dot separated part is a label and the whole is not over EGRESS_HOST_LEN_MAX.
 */
static int egress_name_ok(const char *name, size_t n)
{
 size_t start = 0, i;

 if (n == 0 || n > EGRESS_HOST_LEN_MAX)
  return 0;
 for (i = 0; i <= n; i++) {
  if (i < n && name[i] != '.')
   continue;
  if (!egress_label_ok(name + start, i - start))
   return 0;
  start = i + 1;
 }
 return 1;
}

/**
 * egress_literal_public - Is @text an IP address, and is it one a tunnel may go to?
 * @text: the entry without brackets.  An IPv4 address may be written in any form inet_aton reads
 * (fewer than four parts, hexadecimal, octal, one number), so none of them passes as a name.
 * Return: -1 when @text is not an address, else 1 when it is public and 0 when it is not.
 */
static int egress_literal_public(const char *text)
{
 struct sockaddr_in a4;
 struct sockaddr_in6 a6;

 memset(&a4, 0, sizeof a4);
 memset(&a6, 0, sizeof a6);
 if (inet_aton(text, &a4.sin_addr) != 0) {          /* every spelling a resolver reads as an address: 127.1, 0x7f000001, 017700000001 */
  a4.sin_family = AF_INET;
  return wpe_egress_address_public((struct sockaddr *)&a4) ? 1 : 0;
 }
 if (inet_pton(AF_INET6, text, &a6.sin6_addr) == 1) {
  a6.sin6_family = AF_INET6;
  return wpe_egress_address_public((struct sockaddr *)&a6) ? 1 : 0;
 }
 return -1;
}

/**
 * egress_name_has_port - Is @entry a host name followed by ":<digits>"?
 * Return: 1 when it is (the user wrote a port, which the proxy never takes from a list).
 */
static int egress_name_has_port(const char *entry)
{
 const char *colon = strchr(entry, ':');

 if (!colon || colon[1] == '\0' || strchr(colon + 1, ':'))
  return 0;
 if (colon[1 + strspn(colon + 1, "0123456789")] != '\0')
  return 0;
 return egress_name_ok(entry, (size_t)(colon - entry));
}

/**
 * egress_entry_refusal - Why an entry of the user's list cannot be kept.
 * @entry: the entry, lower case, no trailing dot.
 * Return: NULL when it is a host name or a public address, else the reason in the user's words.
 *
 * A wildcard names hosts the user never saw, a port is not the proxy's to widen (443 only),
 * and an address of the machine, the LAN or a special range is refused whoever lists it.
 */
static const char *egress_entry_refusal(const char *entry)
{
 char bare[EGRESS_ENTRY_MAX + 1];
 size_t n = strlen(entry);
 int pub, filled;

 if (strchr(entry, '*'))
  return EGRESS_WHY_WILDCARD;
 if (entry[0] == '[' && n > 2 && entry[n - 1] == ']')
  filled = WPE_FMT_WHOLE(bare, "%.*s", (int)(n - 2), entry + 1);   /* [v6] as the brackets of a URL write it */
 else
  filled = WPE_FMT_WHOLE(bare, "%s", entry);
 if (filled != WPE_FMT_OK)
  return EGRESS_WHY_NAME;
 pub = egress_literal_public(bare);
 if (pub == 0)
  return EGRESS_WHY_ADDRESS;
 if (pub == 1)
  return NULL;
 if (egress_name_has_port(entry))
  return EGRESS_WHY_PORT;
 return egress_name_ok(entry, n) ? NULL : EGRESS_WHY_NAME;
}

/**
 * egress_dropped_add - Say that @entry was dropped, and why, in the text for the user.
 * Return: 0, or -1 when the text could not be written (the user then hears less, never a wrong entry).
 */
static int egress_dropped_add(char *dropped, size_t dropsz, const char *entry, const char *why)
{
 WpeFmtText text;

 wpe_fmt_resume_shown(&text, dropped, dropsz);   /* a long list ends in "...", never a half entry */
 if (wpe_fmt_len(&text) > 0)
  wpe_fmt_add(&text, ", ");
 wpe_fmt_add(&text, "%s (%s)", entry, why);
 return wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED ? -1 : 0;
}

/**
 * egress_list_add - Add @entry to the cleaned list, whole, unless it is there or does not fit.
 * @out, @outsz: the list; @entry: the entry.
 * Return: 1 added, 0 already there, -1 no room.
 */
static int egress_list_add(char *out, size_t outsz, const char *entry)
{
 char next[EGRESS_LIST_MAX + EGRESS_ENTRY_MAX + 2];

 if (egress_list_has(out, entry, strlen(entry)))
  return 0;
 if (WPE_FMT_WHOLE(next, "%s%s%s", out, out[0] ? "," : "", entry) != WPE_FMT_OK || strlen(next) >= outsz)
  return -1;                  /* the list stays as it was: an entry is added whole or not at all */
 return wpe_fmt_whole(out, outsz, "%s", next) == WPE_FMT_OK ? 1 : -1;
}

/**
 * egress_entry_take - Read one entry of the user's list: lower case, one trailing dot gone.
 * @p: its first byte; @n: its length; @entry, @entrysz: receive it (one too long ends in "...").
 * Return: 0, or -1 when it could not be written.
 */
static int egress_entry_take(const char *p, size_t n, char *entry, size_t entrysz)
{
 WpeFmtText text;
 size_t i;

 if (n > 1 && p[n - 1] == '.')
  n--;
 wpe_fmt_begin_shown(&text, entry, entrysz);
 for (i = 0; i < n; i++)
  wpe_fmt_add(&text, "%c", tolower((unsigned char)p[i]));
 return wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED ? -1 : 0;
}

/** wpe_egress_hosts_clean - See we_ai_egress.h. */
int wpe_egress_hosts_clean(const char *in, char *out, size_t outsz, char *dropped, size_t dropsz)
{
 const char *p = in;
 char entry[EGRESS_ENTRY_MAX + 1];
 int kept = 0;

 if (wpe_fmt_whole(out, outsz, "%s", "") != WPE_FMT_OK || wpe_fmt_whole(dropped, dropsz, "%s", "") != WPE_FMT_OK)
  return 0;
 while (p && *p) {
  const char *why;
  size_t n;
  int added;

  p += strspn(p, EGRESS_ENTRY_SEPARATORS);
  n = strcspn(p, EGRESS_ENTRY_SEPARATORS);
  if (n == 0)
   break;
  if (egress_entry_take(p, n, entry, sizeof entry) != 0)
   return kept;
  p += n;
  why = n > EGRESS_ENTRY_MAX ? EGRESS_WHY_NAME : egress_entry_refusal(entry);
  if (why) {
   egress_dropped_add(dropped, dropsz, entry, why);
   continue;
  }
  added = egress_list_add(out, outsz, entry);
  if (added < 0)
   egress_dropped_add(dropped, dropsz, entry, EGRESS_WHY_ROOM);
  kept += added > 0;
 }
 return kept;
}

/* ---- the request ----------------------------------------------------------------- */

/**
 * egress_b64 - Base64 of @n bytes of @in into @out (@outsz bytes), NUL ended.
 *
 * The text is built whole or not at all: when it does not fit, @out is "" and
 * no header value is ever made from a cut credential.
 */
static void egress_b64(const unsigned char *in, size_t n, char *out, size_t outsz)
{
 static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
 WpeFmtText text;
 size_t i;

 wpe_fmt_begin_whole(&text, out, outsz);
 for (i = 0; i < n; i += 3) {
  unsigned long v = (unsigned long)in[i] << 16;

  if (i + 1 < n)
   v |= (unsigned long)in[i + 1] << 8;
  if (i + 2 < n)
   v |= in[i + 2];
  wpe_fmt_add(&text, "%c%c%c%c", tab[(v >> 18) & 63], tab[(v >> 12) & 63],
              (i + 1 < n) ? tab[(v >> 6) & 63] : '=', (i + 2 < n) ? tab[v & 63] : '=');
 }
 if (wpe_fmt_end(&text, NULL) != WPE_FMT_OK)
  return;
}

/** egress_same_bytes - Compare @n bytes without stopping at the first difference. */
static int egress_same_bytes(const char *a, const char *b, size_t n)
{
 unsigned char diff = 0;
 size_t i;

 for (i = 0; i < n; i++)
  diff |= (unsigned char)(a[i] ^ b[i]);
 return diff == 0;
}

/**
 * egress_credential_ok - Is a Proxy-Authorization header value the session's?
 * @value: what follows the header's colon; @n: its length; @expected: base64
 * of "x:<credential>".
 */
static int egress_credential_ok(const char *value, size_t n, const char *expected)
{
 size_t want = strlen(expected);

 if (!want)
  return 0;                 /* no value to compare with: nothing is accepted */
 while (n && (*value == ' ' || *value == '\t')) {
  value++;
  n--;
 }
 if (n < 6 || strncasecmp(value, "basic ", 6) != 0)
  return 0;
 value += 6;
 n -= 6;
 while (n && value[n - 1] == ' ')
  n--;
 while (n && *value == ' ') {
  value++;
  n--;
 }
 return n == want && egress_same_bytes(value, expected, want);
}

/**
 * egress_host_char - Is @ch a character a host name or an address has?
 * @ch: the byte.
 * Return: 1 for a letter, a digit, '.', '-', '_' and ':' (an IPv6 address).
 */
static int egress_host_char(unsigned char ch)
{
 return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
        ch == '.' || ch == '-' || ch == '_' || ch == ':';
}

/**
 * egress_host_text - Is every character of @host one a host name or an address has?
 */
static int egress_host_text(const char *host)
{
 size_t i;

 for (i = 0; host[i]; i++)
  if (!egress_host_char((unsigned char)host[i]))
   return 0;
 return 1;
}

/**
 * egress_split_target - Read "host:port" or "[v6]:port" of the request line.
 * @t: the target; @n: its length; @host, @hostsz: receive the host; @port: the port.
 *
 * What the user gets: a contained program's tunnel opens to the host and port
 * the endpoint reader (we_ai_authority.h) gives for the same text, so a tunnel
 * and an endpoint never read one authority two ways.  A tunnel names its port,
 * and its host holds only the characters a name or an address has.
 * Return: 0, or -1 when it is none of those, with @host left empty.
 */
static int egress_split_target(const char *t, size_t n, char *host, size_t hostsz, int *port)
{
 if (wpe_authority_read_named(t, n, host, hostsz, port) == 0 && egress_host_text(host))
  return 0;
 host[0] = '\0';
 return -1;
}

/**
 * egress_read_headers - Look for the session's credential in the header lines.
 * @p: the first header line; @end: the end of the block; @expected: the base64.
 * Return: 1 when a Proxy-Authorization line holds it.
 */
static int egress_read_headers(const char *p, const char *end, const char *expected)
{
 static const char name[] = "proxy-authorization:";
 int found = 0;

 while (p < end) {
  const char *eol = memchr(p, '\n', (size_t)(end - p));
  size_t n = eol ? (size_t)(eol - p) : (size_t)(end - p);

  if (n && p[n - 1] == '\r')
   n--;
  if (n > sizeof name - 1 && strncasecmp(p, name, sizeof name - 1) == 0 &&
      egress_credential_ok(p + sizeof name - 1, n - (sizeof name - 1), expected))
   found = 1;
  p = eol ? eol + 1 : end;
 }
 return found;
}

/**
 * egress_expected_b64 - The header value for @credential: base64 of "x:<credential>".
 *
 * @out must hold "" on entry: a pair that does not fit leaves it so, and an
 * empty value matches no credential (egress_credential_ok refuses it).
 */
static void egress_expected_b64(const char *credential, char *out, size_t outsz)
{
 char pair[WPE_EGRESS_CRED_LEN + 8];

 if (WPE_FMT_WHOLE(pair, "%s:%s", EGRESS_USER, credential ? credential : "") != WPE_FMT_OK)
  return;
 egress_b64((const unsigned char *)pair, strlen(pair), out, outsz);
}

/** wpe_egress_parse - See we_ai_egress.h. */
int wpe_egress_parse(const char *buf, size_t n, const char *credential,
                     WpeEgressRequest *req, int *method_ok)
{
 const char *blank = NULL, *eol, *sp1, *sp2;
 char expected[EGRESS_B64_MAX] = "";
 size_t i;

 memset(req, 0, sizeof *req);
 *method_ok = 1;
 for (i = 0; i + 3 < n; i++)
  if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
   blank = buf + i;
   break;
  }
 if (!blank)
  return n >= WPE_EGRESS_REQUEST_MAX ? WPE_EGRESS_PARSE_BAD : WPE_EGRESS_PARSE_MORE;
 if ((size_t)(blank + 4 - buf) != n)
  return WPE_EGRESS_PARSE_BAD;          /* bytes after the headers: nothing is sent before the 200 */
 eol = memchr(buf, '\r', n);
 sp1 = memchr(buf, ' ', (size_t)(eol - buf));
 if (!sp1)
  return WPE_EGRESS_PARSE_BAD;
 sp2 = memchr(sp1 + 1, ' ', (size_t)(eol - sp1 - 1));
 if (!sp2 || strncmp(sp2 + 1, "HTTP/1.", 7) != 0)
  return WPE_EGRESS_PARSE_BAD;
 egress_expected_b64(credential, expected, sizeof expected);
 req->credential = egress_read_headers(eol + 2, blank + 2, expected);
 if ((size_t)(sp1 - buf) != 7 || strncmp(buf, "CONNECT", 7) != 0)
  *method_ok = 0;
 if (egress_split_target(sp1 + 1, (size_t)(sp2 - sp1 - 1), req->host, sizeof req->host, &req->port) != 0)
  return *method_ok ? WPE_EGRESS_PARSE_BAD : WPE_EGRESS_PARSE_DONE;
 return WPE_EGRESS_PARSE_DONE;
}

/* ---- the trace and the answers ------------------------------------------------------ */

/**
 * egress_trace_add_host - Add the host of a request to a trace line, safe to show.
 * @text: the line being built; @host: the host as the client sent it.
 *
 * What a person reading the trace gets: at most EGRESS_HOST_SHOWN characters
 * of the host, each one a character a host name has, or "?" in its place.
 */
static void egress_trace_add_host(WpeFmtText *text, const char *host)
{
 size_t i;

 for (i = 0; host[i] && i < EGRESS_HOST_SHOWN; i++) {
  unsigned char ch = (unsigned char)host[i];

  wpe_fmt_add(text, "%c", egress_host_char(ch) ? (char)ch : '?');
 }
}

/**
 * egress_trace_add_path - Add the path of a request to a trace line, safe to show.
 * @text: the line being built; @path: the path as the client sent it.
 *
 * At most EGRESS_HOST_SHOWN characters, each one a character a path of the
 * filter's six requests has (letters, digits, '/', '.', '-', '_', ':'), or "?".
 */
static void egress_trace_add_path(WpeFmtText *text, const char *path)
{
 size_t i;

 for (i = 0; path[i] && i < EGRESS_HOST_SHOWN; i++) {
  unsigned char ch = (unsigned char)path[i];

  wpe_fmt_add(text, "%c", (egress_host_char(ch) || ch == '/') ? (char)ch : '?');
 }
}

/**
 * egress_trace - Say one allowed or refused request.
 * @e: the proxy or the filter; @c: the request's connection; @reason: WPE_EGRESS_*.
 *
 * The host (or, for the filter, the path) comes from a program that may be
 * hostile, so only the characters a host name or a path has are shown and the
 * rest is cut.  The proxy says `egress allow host=H port=P`, the filter
 * `ollama-filter allow path=P`, and both add `reason=R` to a refusal.
 */
static void egress_trace(struct wpe_egress *e, const EgressConn *c, int reason)
{
 char line[EGRESS_LINE_MAX];
 WpeFmtText text;
 int filter = e->kind == EGRESS_KIND_OLLAMA;

 if (!e->trace)
  return;
 wpe_fmt_begin_shown(&text, line, sizeof line);
 if (filter)
  wpe_fmt_add(&text, reason == WPE_EGRESS_ALLOW ? "ollama-filter allow path=" : "ollama-filter refuse path=");
 else
  wpe_fmt_add(&text, reason == WPE_EGRESS_ALLOW ? "egress allow host=" : "egress refuse host=");
 if (filter)
  egress_trace_add_path(&text, c->host);
 else
  egress_trace_add_host(&text, c->host);
 if (!filter)
  wpe_fmt_add(&text, " port=%d", c->port);
 if (reason != WPE_EGRESS_ALLOW)
  wpe_fmt_add(&text, " reason=%s", wpe_egress_reason_name(reason));
 if (wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED)
  return;
 e->trace(line, e->trace_ud);
}

/**
 * egress_answer - Tell the client why its request was not served.
 * @c: the connection; @reason: WPE_EGRESS_*.
 *
 * The answer is a few dozen bytes into an empty socket, so one write takes it
 * whole; a client that does not read it is closed all the same.
 */
static void egress_answer(const EgressConn *c, int reason)
{
 char out[EGRESS_ANSWER_MAX];
 const char *text = "Forbidden", *extra = "";
 int status = 403;
 ssize_t w;

 if (reason == WPE_EGRESS_NO_CREDENTIAL) {
  status = 407;
  text = "Proxy Authentication Required";
  extra = EGRESS_AUTH_HDR;
 } else if (reason == WPE_EGRESS_BAD_REQUEST) {
  status = 400;
  text = "Bad Request";
 } else if (reason == WPE_EGRESS_METHOD) {
  status = 405;
  text = "Method Not Allowed";
 } else if (reason == WPE_EGRESS_LENGTH) {
  status = 411;
  text = "Length Required";
 } else if (reason == WPE_EGRESS_TOO_LARGE) {
  status = 413;
  text = "Payload Too Large";
 } else if (reason == WPE_EGRESS_BUSY) {
  status = 503;
  text = "Service Unavailable";
 } else if (reason == WPE_EGRESS_UNREACHABLE) {
  status = 502;
  text = "Bad Gateway";
 }
 if (WPE_FMT_WHOLE(out, EGRESS_ANSWER_FMT, status, text, extra) != WPE_FMT_OK)
  return;                   /* a few dozen bytes always fit; none is sent otherwise */
 w = send(c->cfd, out, strlen(out), MSG_NOSIGNAL);
 (void)w;
}

/* ---- the loop's side of a connection -------------------------------------------------- */

/** egress_fd_nonblock - Make @fd non-blocking and close-on-exec. */
static int egress_fd_nonblock(int fd)
{
 int fl = fcntl(fd, F_GETFL, 0);

 if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0)
  return -1;
 return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

/** egress_timer_arm - Wait @ms more for a step of @c; the timer judges the silence when it fires. */
static void egress_timer_arm(EgressConn *c, long ms)
{
 if (c->timer > 0)
  wpe_timer_del(c->timer);
 c->limit_ms = ms;
 c->last_ms = wpe_clock_ms();
 c->timer = wpe_timer_add(ms, 0, egress_timer_fired, c);
}

/** egress_touch - Note that bytes moved, so the silence starts again. */
static void egress_touch(EgressConn *c)
{
 c->last_ms = wpe_clock_ms();
}

/**
 * egress_timer_fired - The silence limit of a connection came.
 * @data: the connection.
 *
 * A connection that moved bytes since the timer was set waits for the rest of
 * the limit; one that did not is closed, and told when it had no answer yet.
 */
static void egress_timer_fired(void *data)
{
 EgressConn *c = data;
 long long waited = wpe_clock_ms() - c->last_ms;

 c->timer = 0;
 if (waited < c->limit_ms) {
  c->timer = wpe_timer_add(c->limit_ms - (long)waited, 0, egress_timer_fired, c);
  return;
 }
 if (c->state != EGRESS_RELAYING) {
  egress_trace(c->srv, c, WPE_EGRESS_UNREACHABLE);
  egress_answer(c, WPE_EGRESS_UNREACHABLE);
 }
 egress_conn_close(c);
}

/** egress_resolve_release - One side lets go of the resolver's shared record. */
static void egress_resolve_release(EgressResolve *r)
{
 if (atomic_fetch_sub(&r->refs, 1) != 1)
  return;
 if (r->res)
  freeaddrinfo(r->res);
 free(r);
}

/** egress_conn_close - Close every descriptor and timer of a connection and free its slot. */
static void egress_conn_close(EgressConn *c)
{
 if (!c->used)
  return;
 if (c->timer > 0)
  wpe_timer_del(c->timer);
 if (c->cfd >= 0) {
  wpe_fd_del(c->cfd);
  close(c->cfd);
 }
 if (c->ufd >= 0) {
  wpe_fd_del(c->ufd);
  close(c->ufd);
 }
 if (c->rfd >= 0) {
  wpe_fd_del(c->rfd);
  close(c->rfd);
 }
 if (c->resolve)
  egress_resolve_release(c->resolve);
 if (c->addrs && c->exempt)
  egress_free_seam_addrs(c->addrs);
 else if (c->addrs)
  freeaddrinfo(c->addrs);
 memset(c, 0, sizeof *c);
 c->cfd = c->ufd = c->rfd = -1;
}

/**
 * egress_tell_refused - Tell the editor which host its list, or the port rule, kept the engine from.
 * @c: the request's connection; @reason: WPE_EGRESS_*.
 *
 * What the user gets: a line of the pane can name the host, instead of the engine's own connection error.
 */
static void egress_tell_refused(const EgressConn *c, int reason)
{
 const struct wpe_egress *e = c->srv;
 char host[EGRESS_HOST_SHOWN + 1];
 WpeFmtText text;

 if (!e->refused || (reason != WPE_EGRESS_NOT_LISTED && reason != WPE_EGRESS_PORT))
  return;
 wpe_fmt_begin_shown(&text, host, sizeof host);
 egress_trace_add_host(&text, c->host);
 if (wpe_fmt_end(&text, NULL) != WPE_FMT_FAILED)
  e->refused(host, c->port, reason, e->trace_ud);
}

/** egress_refuse - End a request that is not served: trace it, tell the editor and the client, close. */
static void egress_refuse(EgressConn *c, int reason)
{
 egress_trace(c->srv, c, reason);
 egress_tell_refused(c, reason);
 egress_answer(c, reason);
 egress_conn_close(c);
}

/* ---- naming the host -------------------------------------------------------------------- */

/**
 * egress_resolve_thread - Resolve a name away from the loop.
 * @arg: the shared EgressResolve.
 *
 * The result goes into the record, which is marked done, and closing the
 * thread's end of the pair wakes the loop with a hang-up: no byte is read, so
 * the loop's side reads nothing.  The loop's end may be closed by then (the
 * request was given up); the record then goes with the last one to let go.
 */
static void *egress_resolve_thread(void *arg)
{
 EgressResolve *r = arg;
 struct addrinfo hints;

 memset(&hints, 0, sizeof hints);
 hints.ai_family = AF_UNSPEC;
 hints.ai_socktype = SOCK_STREAM;
 r->rc = getaddrinfo(r->host, NULL, &hints, &r->res);
 atomic_store_explicit(&r->done, 1, memory_order_release);
 close(r->wake_fd);
 egress_resolve_release(r);
 return NULL;
}

/**
 * egress_resolve_thread_start - Start the resolver's thread holding every signal.
 * @r: the shared record the thread answers in.
 *
 * What the user gets: a program ending, a resize or Ctrl-C while a name is being
 * resolved is taken by the editor's own thread, as at any other time.  A thread
 * that took them would run the editor's handler beside code that held the signal
 * on purpose (the owner of children holds SIGCHLD while it changes its table).
 * The thread inherits the mask it is created under; the caller's is given back.
 * Return: pthread_create's answer, 0 when the thread runs.
 */
static int egress_resolve_thread_start(EgressResolve *r)
{
 pthread_t th;
 pthread_attr_t at;
 sigset_t all, held;
 int rc;

 sigfillset(&all);
 pthread_sigmask(SIG_SETMASK, &all, &held);
 pthread_attr_init(&at);
 pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
 rc = pthread_create(&th, &at, egress_resolve_thread, r);
 pthread_attr_destroy(&at);
 pthread_sigmask(SIG_SETMASK, &held, NULL);
 return rc;
}

/**
 * egress_resolve_begin - Start resolving the request's host without waiting for it.
 * @c: the connection.
 * Return: 0 when the thread runs and its pair is watched, -1 when it cannot start.
 */
static int egress_resolve_begin(EgressConn *c)
{
 EgressResolve *r;
 int sv[2], rc;

 if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0)
  return -1;
 r = calloc(1, sizeof *r);
 if (!r) {
  close(sv[0]);
  close(sv[1]);
  return -1;
 }
 atomic_init(&r->refs, 2);
 WPE_FMT_SHOWN(r->host, "%s", c->host);
 r->wake_fd = sv[1];
 rc = egress_resolve_thread_start(r);
 if (rc != 0) {
  close(sv[0]);
  close(sv[1]);
  free(r);
  return -1;
 }
 egress_fd_nonblock(sv[0]);
 c->rfd = sv[0];
 c->resolve = r;
 if (wpe_fd_add(c->rfd, POLLIN, egress_on_client, c) != 0) {
  /* the thread still owns its half; the loop's half is given up */
  close(c->rfd);
  c->rfd = -1;
  egress_resolve_release(r);
  c->resolve = NULL;
  return -1;
 }
 return 0;
}

/**
 * egress_addrs_public - Is every address of a list one a tunnel may go to?
 * @list: the resolver's answer.
 *
 * One address that is not public refuses the host: a name that also points
 * inside must not be tried for the address that points outside.
 */
static int egress_addrs_public(const struct addrinfo *list)
{
 const struct addrinfo *a;

 for (a = list; a; a = a->ai_next)
  if (!wpe_egress_address_public(a->ai_addr))
   return 0;
 return list != NULL;
}

/** egress_set_port - Put @port into the address of an address-info record. */
static void egress_set_port(struct sockaddr *sa, int port)
{
 if (sa->sa_family == AF_INET)
  ((struct sockaddr_in *)sa)->sin_port = htons((unsigned short)port);
 else if (sa->sa_family == AF_INET6)
  ((struct sockaddr_in6 *)sa)->sin6_port = htons((unsigned short)port);
}

/**
 * egress_connect_next - Open a connection to the next address of the host.
 * @c: the connection, with its address list.
 * Return: 1 while a connection is under way, 0 when no address is left.
 *
 * The only place the proxy connects.  Every address of the list was judged
 * (egress_addrs_public) or is the one the test seam names, before this runs.
 */
static int egress_connect_next(EgressConn *c)
{
 while (c->next) {
  struct addrinfo *a = c->next;
  int fd, rc;

  c->next = a->ai_next;
  fd = socket(a->ai_family, SOCK_STREAM, 0);
  if (fd < 0)
   continue;
  if (egress_fd_nonblock(fd) != 0) {
   close(fd);
   continue;
  }
  if (!c->exempt)
   egress_set_port(a->ai_addr, c->port);       /* the seam's address carries its own port */
  rc = connect(fd, a->ai_addr, a->ai_addrlen);
  if (rc != 0 && errno != EINPROGRESS) {
   close(fd);
   continue;
  }
  c->ufd = fd;
  c->state = EGRESS_CONNECTING;
  if (wpe_fd_add(fd, POLLOUT, egress_on_upstream, c) != 0) {
   close(fd);
   c->ufd = -1;
   return 0;
  }
  return 1;
 }
 return 0;
}

/** egress_seam_addrs - The one address the test seam gives its host, as an address list. */
static struct addrinfo *egress_seam_addrs(const struct wpe_egress *e)
{
 struct addrinfo *a = calloc(1, sizeof *a);
 struct sockaddr_in *sin = calloc(1, sizeof *sin);

 if (!a || !sin) {
  free(a);
  free(sin);
  return NULL;
 }
 *sin = e->seam_addr;
 a->ai_family = AF_INET;
 a->ai_socktype = SOCK_STREAM;
 a->ai_addrlen = sizeof *sin;
 a->ai_addr = (struct sockaddr *)sin;
 return a;
}

/**
 * egress_free_seam_addrs - Free what egress_seam_addrs or ollama_endpoint_addrs made.
 * @a: the list.  Its records are not the resolver's, so freeaddrinfo is not used.
 */
static void egress_free_seam_addrs(struct addrinfo *a)
{
 while (a) {
  struct addrinfo *next = a->ai_next;

  free(a->ai_addr);
  free(a);
  a = next;
 }
}

/**
 * egress_have_addresses - The host's addresses are known: judge them and connect.
 * @c: the connection; @list: the resolver's answer, or NULL when the name did not resolve.
 *
 * The caller's @list stays the connection's; the connection frees it.  A
 * seam address is a record of the proxy's own and is told apart by @c->exempt.
 */
static void egress_have_addresses(EgressConn *c, struct addrinfo *list)
{
 if (!list) {
  egress_refuse(c, WPE_EGRESS_UNREACHABLE);
  return;
 }
 c->addrs = list;
 c->next = list;
 if (!c->exempt && !egress_addrs_public(list)) {
  egress_refuse(c, WPE_EGRESS_PRIVATE);
  return;
 }
 egress_timer_arm(c, c->srv->setup_ms);
 if (!egress_connect_next(c))
  egress_refuse(c, WPE_EGRESS_UNREACHABLE);
}

/** egress_host_is_seam - Is this the one name the test seam redirects? */
static int egress_host_is_seam(const struct wpe_egress *e, const char *host)
{
 return e->seam_set && egress_name_eq(host, strlen(host), e->seam_host, strlen(e->seam_host));
}

/**
 * egress_host_allowed - Is @host one this proxy tunnels to?
 * @e: the proxy; @host: the name asked for.
 * Return: 1 for a built-in host or a host of the user's list; for a proxy of an engine whose hosts
 * only the user knows, a host of the user's list alone.
 */
static int egress_host_allowed(const struct wpe_egress *e, const char *host)
{
 if (e->own_list_only)
  return wpe_egress_host_in_list(e->hosts, host);
 return wpe_egress_host_listed(e->hosts, host);
}

/**
 * egress_decide - Judge a request before any name is looked up.
 * @e: the proxy; @req: what was read; @method_ok: 0 for a method other than CONNECT.
 * Return: WPE_EGRESS_ALLOW, or the first reason that fails, in this order:
 * the credential, the method, the port, the list.
 */
static int egress_decide(const struct wpe_egress *e, const WpeEgressRequest *req, int method_ok)
{
 if (!req->credential)
  return WPE_EGRESS_NO_CREDENTIAL;
 if (!method_ok)
  return WPE_EGRESS_METHOD;
 if (req->port != WPE_EGRESS_TUNNEL_PORT)
  return WPE_EGRESS_PORT;
 if (!egress_host_allowed(e, req->host))
  return WPE_EGRESS_NOT_LISTED;
 return WPE_EGRESS_ALLOW;
}

/**
 * egress_begin_tunnel - A request was read: decide it, then name the host.
 * @c: the connection; @req: what was read; @method_ok: 0 for a method other than CONNECT.
 *
 * Only a request that passed egress_decide has its name looked up, and the
 * addresses are judged before any connect.
 */
static void egress_begin_tunnel(EgressConn *c, const WpeEgressRequest *req, int method_ok)
{
 struct wpe_egress *e = c->srv;
 struct addrinfo hints, *numeric = NULL;
 int verdict;

 WPE_FMT_SHOWN(c->host, "%s", req->host);
 c->port = req->port;
 verdict = egress_decide(e, req, method_ok);
 if (verdict != WPE_EGRESS_ALLOW) {
  egress_refuse(c, verdict);
  return;
 }
 egress_trace(e, c, WPE_EGRESS_ALLOW);
 if (egress_host_is_seam(e, req->host)) {
  c->exempt = 1;
  egress_have_addresses(c, egress_seam_addrs(e));
  return;
 }
 memset(&hints, 0, sizeof hints);
 hints.ai_family = AF_UNSPEC;
 hints.ai_socktype = SOCK_STREAM;
 hints.ai_flags = AI_NUMERICHOST;
 if (getaddrinfo(req->host, NULL, &hints, &numeric) == 0) {
  egress_have_addresses(c, numeric);
  return;
 }
 c->state = EGRESS_RESOLVING;
 egress_timer_arm(c, e->setup_ms);
 if (egress_resolve_begin(c) != 0)
  egress_refuse(c, WPE_EGRESS_UNREACHABLE);
}

/**
 * egress_resolved - The resolver thread answered: take its list and go on.
 * @c: the connection.
 */
static void egress_resolved(EgressConn *c)
{
 EgressResolve *r = c->resolve;
 struct addrinfo *list;
 int answered = atomic_load_explicit(&r->done, memory_order_acquire);

 wpe_fd_del(c->rfd);
 close(c->rfd);
 c->rfd = -1;
 list = (answered && r->rc == 0) ? r->res : NULL;
 if (list)
  r->res = NULL;                   /* the connection frees the list now */
 c->resolve = NULL;
 egress_resolve_release(r);
 egress_have_addresses(c, list);
}

/* ---- the tunnel ------------------------------------------------------------------------------ */

/**
 * egress_fill - Read what @from has for the buffer of one direction.
 * @d: the direction; @from: the source socket.
 * Return: 0, or -1 when the read failed.
 */
static int egress_fill(EgressDir *d, int from)
{
 ssize_t n;

 size_t want = sizeof d->buf;

 if (d->eof || d->len > 0)
  return 0;                        /* nothing more until what is held is written */
 if (d->bounded && d->left <= 0) {
  d->eof = 1;                      /* the whole body was read: nothing behind it is */
  return 0;
 }
 if (d->bounded && (long long)want > d->left)
  want = (size_t)d->left;
 n = read(from, d->buf, want);
 if (n > 0) {
  d->len = (size_t)n;
  d->off = 0;
  if (d->bounded)
   d->left -= n;
  return 1;
 }
 if (n == 0) {
  if (d->bounded && d->left > 0)
   return -1;                      /* the client ended before its body did */
  d->eof = 1;
  return 0;
 }
 return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
}

/**
 * egress_drain - Write what one direction holds to its destination.
 * @d: the direction; @to: the destination socket.
 * Return: bytes written, or -1 when the write failed.
 */
static long egress_drain(EgressDir *d, int to)
{
 long moved = 0;

 if (d->sink) {
  moved = (long)(d->len - d->off);
  d->off = d->len;
 }
 while (d->off < d->len) {
  ssize_t n = send(to, d->buf + d->off, d->len - d->off, MSG_NOSIGNAL);

  if (n < 0) {
   if (errno == EAGAIN || errno == EINTR)
    break;
   return -1;
  }
  d->off += (size_t)n;
  moved += n;
 }
 if (d->off >= d->len)
  d->len = d->off = 0;
 return moved;
}

/**
 * egress_host_takes_no_more - The host closed while the client still sends.
 * @c: the tunnel; @d: the direction whose write failed.
 * Return: 1 when the tunnel goes on without that direction, 0 when it must close.
 *
 * What the user gets: a host that refuses an upload says why and closes.  The client's further bytes are read and
 * dropped, and the answer still reaches it, so the engine reports the host's reason and not a broken connection.
 */
static int egress_host_takes_no_more(const EgressConn *c, EgressDir *d)
{
 if (d != &c->up)
  return 0;                        /* the client is gone: nobody is left to hear anything */
 d->sink = 1;
 d->len = d->off = 0;
 return 1;
}

/**
 * egress_pump_dir - Move one direction as far as the sockets allow.
 * @d: the direction; @from, @to: its source and destination.
 * Return: 0, or -1 when the tunnel must close.
 */
static int egress_pump_dir(EgressConn *c, EgressDir *d, int from, int to)
{
 int rounds;

 for (rounds = 0; rounds < 4; rounds++) {
  long moved;
  int got;

  got = egress_fill(d, from);
  if (got < 0 && d == &c->down && c->up.sink) {
   d->eof = 1;                     /* the host's reset after its last word is the end of its answer */
   got = 0;
  }
  if (got < 0)
   return -1;
  moved = egress_drain(d, to);
  if (moved < 0 && egress_host_takes_no_more(c, d))
   moved = 0;
  if (moved < 0)
   return -1;
  if (moved > 0 || got > 0)
   egress_touch(c);
  if (d->len > 0 || (!got && moved == 0))
   break;
 }
 if (d->eof && d->len == 0 && !d->shut) {
  if (!d->keep_open)
   shutdown(to, SHUT_WR);
  d->shut = 1;
 }
 return 0;
}

/**
 * egress_watch_one - Watch a socket for @events, or not at all when it waits for nothing.
 * @fd: the socket; @events: poll events; @cb, @data: what runs when it wakes.
 *
 * A socket watched for no event still wakes the loop for a hang-up, and the
 * callback has nothing to consume then, so the loop would not sleep.  It is
 * left out of the loop until a direction wants it again.
 */
static void egress_watch_one(int fd, int events, wpe_fd_callback cb, void *data)
{
 if (events)
  wpe_fd_add(fd, events, cb, data);
 else
  wpe_fd_del(fd);
}

/**
 * egress_watch - Tell the loop what each side of a tunnel waits for now.
 * @c: the tunnel.
 *
 * A side is read while its buffer has room and written while the other
 * direction holds bytes for it, so a peer that stops reading stops the other
 * peer's reads, and the proxy never holds more than two buffers per tunnel.
 */
static void egress_watch(EgressConn *c)
{
 int cev = 0, uev = 0;

 if (!c->up.eof && c->up.len == 0)
  cev |= POLLIN;
 if (c->down.len > 0)
  cev |= POLLOUT;
 if (!c->down.eof && c->down.len == 0)
  uev |= POLLIN;
 if (c->up.len > 0)
  uev |= POLLOUT;
 egress_watch_one(c->cfd, cev, egress_on_client, c);
 egress_watch_one(c->ufd, uev, egress_on_upstream, c);
}

/**
 * egress_relay_step - Move bytes both ways, then close the tunnel or watch it again.
 * @c: the tunnel.
 */
static void egress_relay_step(EgressConn *c)
{
 if (egress_pump_dir(c, &c->up, c->cfd, c->ufd) != 0 ||
     egress_pump_dir(c, &c->down, c->ufd, c->cfd) != 0) {
  egress_conn_close(c);
  return;
 }
 if (c->up.shut && c->down.shut) {
  egress_conn_close(c);
  return;
 }
 egress_watch(c);
}

/**
 * egress_tunnel_open - The host answered: tell the client and start the relay.
 * @c: the connection.
 */
static void egress_tunnel_open(EgressConn *c)
{
 ssize_t w;

 if (c->srv->kind == EGRESS_KIND_TUNNEL) {
  w = send(c->cfd, EGRESS_OK_LINE, sizeof EGRESS_OK_LINE - 1, MSG_NOSIGNAL);
  if (w != (ssize_t)(sizeof EGRESS_OK_LINE - 1)) {
   egress_conn_close(c);
   return;
  }
 }
 c->state = EGRESS_RELAYING;
 egress_timer_arm(c, c->srv->idle_ms);
 egress_relay_step(c);
}

/**
 * egress_on_upstream - The host's socket woke: finish the connect, or move bytes.
 * @fd: the socket; @data: the connection.
 */
static void egress_on_upstream(int fd, void *data)
{
 EgressConn *c = data;
 int err = 0;
 socklen_t el = sizeof err;

 (void)fd;
 if (c->state == EGRESS_CONNECTING) {
  if (getsockopt(c->ufd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) {
   wpe_fd_del(c->ufd);
   close(c->ufd);
   c->ufd = -1;
   if (!egress_connect_next(c))
    egress_refuse(c, WPE_EGRESS_UNREACHABLE);
   return;
  }
  egress_tunnel_open(c);
  return;
 }
 egress_relay_step(c);
}

/* ---- the Ollama filter ------------------------------------------------------------------------- */

#define OLLAMA_SCHEME        "http://"
#define OLLAMA_LOCALHOST     "localhost"
#define OLLAMA_HOST_MAX      64
#define OLLAMA_LENGTH_DIGITS 18       /* a Content-Length longer than this does not fit a long long */
#define OLLAMA_VERSION       "HTTP/1.1"
#define OLLAMA_HEAD_FMT      "%s %.*s " OLLAMA_VERSION "\r\nHost: %s\r\nConnection: close\r\n"

/** One inference request the filter relays: an exact path, and the one method it takes. */
struct ollama_route {
 const char *path;
 const char *method;
};

/* The six requests of an engine that talks to a model.  Everything else (pull, push, create,
   delete, copy, blobs, version, embeddings) is refused by being absent: the list is the only
   way in, so a request nobody thought of is refused too. */
static const struct ollama_route ollama_routes[] = {
 { "/v1/chat/completions", "POST" },
 { "/v1/models",           "GET"  },
 { "/api/chat",            "POST" },
 { "/api/generate",        "POST" },
 { "/api/tags",            "GET"  },
 { "/api/show",            "POST" }
};

/* The request headers the model server is given.  The others (credentials, cookies, a proxy's
   own, anything that changes how the connection is framed) stay with the filter. */
static const char *const ollama_forwarded[] = {
 "content-type", "accept", "accept-encoding", "user-agent", NULL
};

/** One header line of a request: where its name and its value lie, trimmed. */
typedef struct {
 const char *name;  size_t name_len;
 const char *value; size_t value_len;
} OllamaHeader;

/** What the headers of a request said that the verdict needs. */
typedef struct {
 int       hosts;        /* how many Host headers */
 int       host_ok;      /* the Host is the filter's own address */
 int       lengths;      /* how many Content-Length headers */
 int       length_bad;   /* one of them is not a plain number */
 long long length;
 int       framed;       /* a Transfer-Encoding header: the body has no length the filter reads */
} OllamaHeaders;

/** ollama_token_char - Is @ch a character a header name has (RFC 9110 token)? */
static int ollama_token_char(unsigned char ch)
{
 return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
        (ch && strchr("!#$%&'*+-.^_`|~", ch) != NULL);
}

/** ollama_head_end - The length of the request line and headers in @n bytes, or 0 while the blank line has not come. */
static size_t ollama_head_end(const char *buf, size_t n)
{
 size_t i;

 for (i = 0; i + 3 < n; i++)
  if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
   return i + 4;
 return 0;
}

/**
 * ollama_target_char - Is @ch allowed in a request target?
 * Return: 1 for a visible ASCII character that is not '#' (a fragment is never sent).
 */
static int ollama_target_char(unsigned char ch)
{
 return ch > ' ' && ch < 0x7f && ch != '#';
}

/**
 * ollama_read_line - Read the request line: "METHOD target HTTP/1.1".
 * @buf: the bytes; @head_len: the head's length; @req: receives method and target.
 * Return: the offset of the first header line, or 0 when the line is not one.
 */
static size_t ollama_read_line(const char *buf, size_t head_len, WpeOllamaRequest *req)
{
 const char *eol = memchr(buf, '\r', head_len);
 const char *sp1, *sp2;
 size_t mlen, i;

 if (!eol || eol + 1 >= buf + head_len || eol[1] != '\n')
  return 0;                        /* the line ends with CR LF, never a CR alone */
 sp1 = memchr(buf, ' ', (size_t)(eol - buf));
 if (!sp1)
  return 0;
 sp2 = memchr(sp1 + 1, ' ', (size_t)(eol - sp1 - 1));
 if (!sp2 || (size_t)(eol - sp2 - 1) != sizeof OLLAMA_VERSION - 1 ||
     memcmp(sp2 + 1, OLLAMA_VERSION, sizeof OLLAMA_VERSION - 1) != 0)
  return 0;
 mlen = (size_t)(sp1 - buf);
 if (mlen == 0 || mlen >= sizeof req->method || sp2 == sp1 + 1)
  return 0;
 for (i = 0; i < mlen; i++)
  if (!isupper((unsigned char)buf[i]))
   return 0;
 for (i = 1; sp1 + i < sp2; i++)
  if (!ollama_target_char((unsigned char)sp1[i]))
   return 0;
 memcpy(req->method, buf, mlen);
 req->method[mlen] = '\0';
 req->target_off = (size_t)(sp1 + 1 - buf);
 req->target_len = (size_t)(sp2 - sp1 - 1);
 return (size_t)(eol - buf) + 2;
}

/**
 * ollama_next_header - Read the next header line of a request head.
 * @p: where the line starts, moved past it; @end: the end of the header lines; @h: receives it.
 * Return: 1 for a header, 0 at the end, -1 for a line that is not one: a folded line, a bare
 * CR or LF, a name that is not a token (a space before the colon is one), or a control character
 * in the value.  Two readers that differ on any of these read one request as two.
 */
static int ollama_next_header(const char **p, const char *end, OllamaHeader *h)
{
 const char *line = *p, *colon, *eol = line, *vs, *ve;
 size_t i;

 if (line >= end)
  return 0;
 while (eol < end && !(eol[0] == '\r' && eol[1] == '\n')) {
  if (*eol == '\n' || *eol == '\r' || *eol == '\0')
   return -1;
  eol++;
 }
 if (eol >= end)
  return -1;
 if (line[0] == ' ' || line[0] == '\t')
  return -1;
 colon = memchr(line, ':', (size_t)(eol - line));
 if (!colon || colon == line)
  return -1;
 for (i = 0; line + i < colon; i++)
  if (!ollama_token_char((unsigned char)line[i]))
   return -1;
 vs = colon + 1;
 ve = eol;
 while (vs < ve && (*vs == ' ' || *vs == '\t'))
  vs++;
 while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t'))
  ve--;
 for (i = 0; vs + i < ve; i++)
  if (((unsigned char)vs[i] < ' ' && vs[i] != '\t') || vs[i] == 0x7f)
   return -1;
 h->name = line;
 h->name_len = (size_t)(colon - line);
 h->value = vs;
 h->value_len = (size_t)(ve - vs);
 *p = eol + 2;
 return 1;
}

/** ollama_name_is - Does the header's name equal @name (lower case), ignoring case? */
static int ollama_name_is(const OllamaHeader *h, const char *name)
{
 return egress_name_eq(h->name, h->name_len, name, strlen(name));
}

/**
 * ollama_host_is_ours - Is a Host header value the filter's own address?
 * @h: the header; @port: the filter's port.
 *
 * The only names a program inside the sandbox has for the filter are the loopback ones, with
 * its port.  Any other Host is a request meant for somebody else (or a name made to point
 * here), and is refused.
 */
static int ollama_host_is_ours(const OllamaHeader *h, int port)
{
 char want[OLLAMA_HOST_MAX];
 static const char *const names[] = { "127.0.0.1", OLLAMA_LOCALHOST, "[::1]", NULL };
 size_t i;

 for (i = 0; names[i]; i++)
  if (WPE_FMT_WHOLE(want, "%s:%d", names[i], port) == WPE_FMT_OK &&
      egress_name_eq(h->value, h->value_len, want, strlen(want)))
   return 1;
 return 0;
}

/**
 * ollama_read_length - Read a Content-Length value into the headers' record.
 * @h: the header; @out: the record.
 */
static void ollama_read_length(const OllamaHeader *h, OllamaHeaders *out)
{
 long long v = 0;
 size_t i;

 out->lengths++;
 if (h->value_len == 0 || h->value_len > OLLAMA_LENGTH_DIGITS) {
  out->length_bad = 1;
  return;
 }
 for (i = 0; i < h->value_len; i++) {
  if (!isdigit((unsigned char)h->value[i])) {
   out->length_bad = 1;
   return;
  }
  v = v * 10 + (h->value[i] - '0');
 }
 out->length = v;
}

/**
 * ollama_read_headers - Read the header lines the verdict depends on.
 * @buf: the bytes; @from: where the header lines start; @head_len: the head's length;
 * @port: the filter's port; @out: receives what they said.
 * Return: 0, or -1 for a head that two readers could read differently (see ollama_next_header,
 * and a second Content-Length).
 */
static int ollama_read_headers(const char *buf, size_t from, size_t head_len, int port, OllamaHeaders *out)
{
 const char *p = buf + from, *end = buf + head_len - 2;
 OllamaHeader h;
 int rc;

 memset(out, 0, sizeof *out);
 out->length = -1;
 while ((rc = ollama_next_header(&p, end, &h)) > 0) {
  if (ollama_name_is(&h, "host")) {
   out->hosts++;
   out->host_ok = ollama_host_is_ours(&h, port);
  } else if (ollama_name_is(&h, "content-length")) {
   ollama_read_length(&h, out);
  } else if (ollama_name_is(&h, "transfer-encoding")) {
   out->framed = 1;
  }
 }
 return (rc < 0 || out->lengths > 1) ? -1 : 0;
}

/** ollama_path_tricked - Is a path written to look like another one? */
static int ollama_path_tricked(const char *path, size_t n)
{
 size_t i;

 for (i = 0; i < n; i++) {
  if (path[i] == '%' || path[i] == '\\' || path[i] == ';')
   return 1;
  if (path[i] == '.' && i + 1 < n && path[i + 1] == '.')
   return 1;
  if (path[i] == '/' && i + 1 < n && path[i + 1] == '/')
   return 1;
 }
 return 0;
}

/** ollama_path_len - The length of the path in a target of @n bytes: what comes before its query. */
static size_t ollama_path_len(const char *target, size_t n)
{
 const char *query = memchr(target, '?', n);

 return query ? (size_t)(query - target) : n;
}

/** ollama_target_is_url - Does a target name a whole URL (http://host/...) rather than a path? */
static int ollama_target_is_url(const char *t, size_t n)
{
 size_t i;

 if (n >= 2 && t[0] == '/' && t[1] == '/')
  return 1;
 if (n == 0 || t[0] == '/')
  return 0;
 for (i = 0; i + 2 < n; i++)
  if (t[i] == ':' && t[i + 1] == '/' && t[i + 2] == '/')
   return 1;
 return 0;
}

/**
 * ollama_route_of - The inference request whose path is @path (@n bytes), or NULL.
 * The match is the whole path and nothing less: no prefix, no case folding, no trailing slash.
 */
static const struct ollama_route *ollama_route_of(const char *path, size_t n)
{
 size_t i;

 for (i = 0; i < sizeof ollama_routes / sizeof ollama_routes[0]; i++)
  if (strlen(ollama_routes[i].path) == n && memcmp(ollama_routes[i].path, path, n) == 0)
   return &ollama_routes[i];
 return NULL;
}

/**
 * ollama_body_verdict - Is the body of a request one the filter relays?
 * @req: the request with its method; @hdr: its headers; @body_max: the bound.
 * Return: WPE_EGRESS_ALLOW, WPE_EGRESS_LENGTH or WPE_EGRESS_TOO_LARGE.
 *
 * A body is relayed only when its length is known before it is read, so the filter writes
 * exactly that many bytes and nothing behind them reaches the server.
 */
static int ollama_body_verdict(const WpeOllamaRequest *req, const OllamaHeaders *hdr, long long body_max)
{
 int posts = strcmp(req->method, "POST") == 0;

 if (hdr->framed || hdr->length_bad)
  return WPE_EGRESS_LENGTH;
 if (posts && hdr->length < 0)
  return WPE_EGRESS_LENGTH;
 if (!posts && hdr->length > 0)
  return WPE_EGRESS_LENGTH;
 if (hdr->length > body_max)
  return WPE_EGRESS_TOO_LARGE;
 return WPE_EGRESS_ALLOW;
}

/**
 * ollama_verdict - Decide a parsed request, before anything is connected.
 * @buf: the bytes; @req: the request line read; @hdr: the headers read; @body_max: the bound.
 * Return: WPE_EGRESS_ALLOW, or the first reason that fails, in this order: a whole URL, the
 * Host, a path trick, the path, the method, the body.
 */
static int ollama_verdict(const char *buf, const WpeOllamaRequest *req, const OllamaHeaders *hdr,
                          long long body_max)
{
 const char *t = buf + req->target_off;
 const struct ollama_route *route;
 size_t path_len;

 if (ollama_target_is_url(t, req->target_len))
  return WPE_EGRESS_ABSOLUTE;
 if (t[0] != '/')
  return WPE_EGRESS_BAD_REQUEST;
 if (hdr->hosts != 1 || !hdr->host_ok)
  return WPE_EGRESS_HOST_HEADER;
 path_len = ollama_path_len(t, req->target_len);
 if (ollama_path_tricked(t, path_len))
  return WPE_EGRESS_PATH_TRICK;
 route = ollama_route_of(t, path_len);
 if (!route)
  return WPE_EGRESS_NOT_ALLOWED;
 if (strcmp(route->method, req->method) != 0)
  return WPE_EGRESS_METHOD;
 return ollama_body_verdict(req, hdr, body_max);
}

/** ollama_note_path - Keep the path of a request (cut when long) for the trace line. */
static void ollama_note_path(const char *buf, WpeOllamaRequest *req)
{
 const char *t = buf + req->target_off;
 size_t n = ollama_path_len(t, req->target_len);

 if (n >= sizeof req->path)
  n = sizeof req->path - 1;
 memcpy(req->path, t, n);
 req->path[n] = '\0';
}

/** wpe_ollama_parse - See we_ai_egress.h. */
int wpe_ollama_parse(const char *buf, size_t n, int listen_port, long long body_max,
                     WpeOllamaRequest *req)
{
 OllamaHeaders hdr;
 size_t head_len, from;

 memset(req, 0, sizeof *req);
 req->length = -1;
 head_len = ollama_head_end(buf, n);
 if (!head_len)
  return n >= WPE_EGRESS_REQUEST_MAX ? WPE_EGRESS_PARSE_BAD : WPE_EGRESS_PARSE_MORE;
 req->head_len = head_len;
 from = ollama_read_line(buf, head_len, req);
 if (!from || ollama_read_headers(buf, from, head_len, listen_port, &hdr) != 0)
  return WPE_EGRESS_PARSE_BAD;
 req->length = hdr.length;
 ollama_note_path(buf, req);
 req->reason = ollama_verdict(buf, req, &hdr, body_max);
 return WPE_EGRESS_PARSE_DONE;
}

/* ---- the model server the filter relays to ---- */

/** ollama_host_is_local - Is @host this machine: "localhost", a 127.x.x.x address or ::1? */
static int ollama_host_is_local(const char *host)
{
 struct in_addr v4;
 struct in6_addr v6;

 if (strcasecmp(host, OLLAMA_LOCALHOST) == 0)
  return 1;
 if (inet_pton(AF_INET, host, &v4) == 1)
  return (ntohl(v4.s_addr) >> 24) == 127;
 if (inet_pton(AF_INET6, host, &v6) == 1)
  return memcmp(&v6, &in6addr_loopback, sizeof v6) == 0;
 return 0;
}

/**
 * wpe_ollama_endpoint_local - See we_ai_egress.h.
 *
 * The authority is read by the reader the HTTP client parses a URL with
 * (we_ai_authority.h), so the server the filter relays to is the server the
 * endpoint names: two readers of one setting are how the two come apart.
 */
int wpe_ollama_endpoint_local(const char *url, char *host, size_t hostsz, int *port)
{
 const char *auth;
 size_t n;

 if (!url || strncasecmp(url, OLLAMA_SCHEME, sizeof OLLAMA_SCHEME - 1) != 0)
  return 0;
 auth = url + sizeof OLLAMA_SCHEME - 1;
 n = wpe_authority_length(auth);
 if (memchr(auth, '@', n))
  return 0;
 if (wpe_authority_read(auth, n, WPE_AUTHORITY_HTTP, host, hostsz, port) != 0)
  return 0;
 return ollama_host_is_local(host);
}

/**
 * ollama_addr_node - A one-address list node of the filter's own making.
 * @family: AF_INET or AF_INET6; @addr: its address (struct in_addr or struct in6_addr); @port: the port.
 * Return: the node (freed by egress_free_seam_addrs), or NULL out of memory.
 */
static struct addrinfo *ollama_addr_node(int family, const void *addr, int port)
{
 struct addrinfo *a = calloc(1, sizeof *a);
 struct sockaddr_in *s4 = NULL;
 struct sockaddr_in6 *s6 = NULL;

 if (!a)
  return NULL;
 a->ai_family = family;
 a->ai_socktype = SOCK_STREAM;
 if (family == AF_INET) {
  s4 = calloc(1, sizeof *s4);
  if (!s4)
   goto fail;
  s4->sin_family = AF_INET;
  s4->sin_port = htons((unsigned short)port);
  memcpy(&s4->sin_addr, addr, sizeof s4->sin_addr);
  a->ai_addr = (struct sockaddr *)s4;
  a->ai_addrlen = sizeof *s4;
  return a;
 }
 s6 = calloc(1, sizeof *s6);
 if (!s6)
  goto fail;
 s6->sin6_family = AF_INET6;
 s6->sin6_port = htons((unsigned short)port);
 memcpy(&s6->sin6_addr, addr, sizeof s6->sin6_addr);
 a->ai_addr = (struct sockaddr *)s6;
 a->ai_addrlen = sizeof *s6;
 return a;
fail:
 free(a);
 return NULL;
}

/**
 * ollama_endpoint_addrs - The addresses to try for a local endpoint, with no lookup.
 * @host: "localhost", a 127.x.x.x address or "::1"; @port: its port.
 * Return: the list (127.0.0.1 then ::1 for "localhost"), or NULL out of memory.
 *
 * Nothing here asks a resolver: a name that is not literally this machine was refused before.
 */
static struct addrinfo *ollama_endpoint_addrs(const char *host, int port)
{
 struct in_addr v4;
 struct in6_addr v6;
 struct addrinfo *first, *second;

 if (strcasecmp(host, OLLAMA_LOCALHOST) == 0) {
  v4.s_addr = htonl(INADDR_LOOPBACK);
  first = ollama_addr_node(AF_INET, &v4, port);
  second = ollama_addr_node(AF_INET6, &in6addr_loopback, port);
  if (first)
   first->ai_next = second;
  else
   egress_free_seam_addrs(second);
  return first;
 }
 if (inet_pton(AF_INET, host, &v4) == 1)
  return ollama_addr_node(AF_INET, &v4, port);
 if (inet_pton(AF_INET6, host, &v6) == 1)
  return ollama_addr_node(AF_INET6, &v6, port);
 return NULL;
}

/**
 * ollama_endpoint_of - The user's model server now.
 * @e: the filter.  Return: its address, or the default when none is configured.
 */
static const char *ollama_endpoint_of(const struct wpe_egress *e)
{
 const char *url = e->endpoint ? e->endpoint(e->endpoint_ud) : NULL;

 return (url && *url) ? url : WPE_OLLAMA_DEFAULT_ENDPOINT;
}

/* ---- the request the model server is sent ---- */

/** ollama_is_forwarded - Is this one of the headers the model server is given? */
static int ollama_is_forwarded(const OllamaHeader *h)
{
 size_t i;

 for (i = 0; ollama_forwarded[i]; i++)
  if (ollama_name_is(h, ollama_forwarded[i]))
   return 1;
 return 0;
}

/**
 * ollama_stage_head - Build the request the model server is sent, in the buffer of the way up.
 * @c: the connection; @req: the request read; @host, @port: the model server.
 * Return: 0, or -1 when it does not fit.
 *
 * The request line as the client wrote it, a Host of the model server's own, Connection: close,
 * the few headers of ollama_forwarded and the Content-Length.  The Host is written by the one
 * writer of an endpoint's name (we_ai_authority.h), so an IPv6 server is told the address it
 * has, in brackets.  The client's other headers, and its idea of how the connection goes on,
 * do not reach the server.
 */
static int ollama_stage_head(EgressConn *c, const WpeOllamaRequest *req, const char *host, int port)
{
 const char *p, *end = c->req + req->head_len - 2;
 char authority[OLLAMA_HOST_MAX + 8];
 WpeFmtText text;
 OllamaHeader h;
 size_t len;

 if (wpe_authority_text(authority, sizeof authority, host, port) != WPE_FMT_OK)
  return -1;
 wpe_fmt_begin_whole(&text, c->up.buf, sizeof c->up.buf);
 wpe_fmt_add(&text, OLLAMA_HEAD_FMT, req->method, (int)req->target_len, c->req + req->target_off, authority);
 p = (const char *)memchr(c->req, '\r', req->head_len) + 2;
 while (ollama_next_header(&p, end, &h) > 0)
  if (ollama_is_forwarded(&h))
   wpe_fmt_add(&text, "%.*s: %.*s\r\n", (int)h.name_len, h.name, (int)h.value_len, h.value);
 if (req->length >= 0)
  wpe_fmt_add(&text, "Content-Length: %lld\r\n", req->length);
 wpe_fmt_add(&text, "\r\n");
 if (wpe_fmt_end(&text, &len) != WPE_FMT_OK)
  return -1;
 c->up.len = len;
 return 0;
}

/**
 * ollama_stage_body - Put the body bytes that came with the head after it, and bound the rest.
 * @c: the connection, its head staged; @req: the request read.
 *
 * The way up then carries exactly the Content-Length bytes; what the client sent beyond them,
 * here or later, is never read.
 * Return: 0, or -1 when the bytes do not fit the way up (never cut: the request is refused).
 */
static int ollama_stage_body(EgressConn *c, const WpeOllamaRequest *req)
{
 size_t have = c->req_len - req->head_len;
 long long want = req->length > 0 ? req->length : 0;
 size_t take = (long long)have > want ? (size_t)want : have;

 if (take > sizeof c->up.buf - c->up.len)
  return -1;
 memcpy(c->up.buf + c->up.len, c->req + req->head_len, take);
 c->up.len += take;
 c->up.bounded = 1;
 c->up.left = want - (long long)take;
 c->up.keep_open = 1;
 return 0;
}

/**
 * ollama_begin - A request was read: decide it, then connect to the model server.
 * @c: the connection; @req: what was read.
 *
 * A refused request is answered and traced and goes no further: nothing is connected for it.
 * An allowed one goes to the user's configured server only when that is plain HTTP on this
 * machine, whatever the editor's setting says.
 */
static void ollama_begin(EgressConn *c, const WpeOllamaRequest *req)
{
 char host[OLLAMA_HOST_MAX];
 struct addrinfo *list;
 int port;

 WPE_FMT_SHOWN(c->host, "%s", req->path);
 if (req->reason != WPE_EGRESS_ALLOW) {
  egress_refuse(c, req->reason);
  return;
 }
 if (!wpe_ollama_endpoint_local(ollama_endpoint_of(c->srv), host, sizeof host, &port)) {
  egress_refuse(c, WPE_EGRESS_ENDPOINT);
  return;
 }
 list = ollama_endpoint_addrs(host, port);
 if (!list) {
  egress_refuse(c, WPE_EGRESS_UNREACHABLE);
  return;
 }
 if (ollama_stage_head(c, req, host, port) != 0 || ollama_stage_body(c, req) != 0) {
  egress_free_seam_addrs(list);
  egress_refuse(c, WPE_EGRESS_BAD_REQUEST);
  return;
 }
 egress_trace(c->srv, c, WPE_EGRESS_ALLOW);
 c->exempt = 1;
 egress_have_addresses(c, list);
}

/**
 * ollama_request_bytes - The filter's client sent more of its request: act when it is whole.
 * @c: the connection, with the bytes read so far in its request buffer.
 */
static void ollama_request_bytes(EgressConn *c)
{
 WpeOllamaRequest req;
 int st = wpe_ollama_parse(c->req, c->req_len, c->srv->port, c->srv->body_max, &req);

 if (st == WPE_EGRESS_PARSE_MORE)
  return;
 if (st == WPE_EGRESS_PARSE_BAD) {
  egress_refuse(c, WPE_EGRESS_BAD_REQUEST);
  return;
 }
 wpe_fd_del(c->cfd);                  /* nothing more is read until the model server answers */
 ollama_begin(c, &req);
}

/**
 * egress_read_request - Read more of the client's request and act when it is whole.
 * @c: the connection.
 */
static void egress_read_request(EgressConn *c)
{
 WpeEgressRequest req;
 int method_ok, st;
 ssize_t n = read(c->cfd, c->req + c->req_len, WPE_EGRESS_REQUEST_MAX - c->req_len);

 if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
  egress_conn_close(c);
  return;
 }
 if (n < 0)
  return;
 c->req_len += (size_t)n;
 if (c->srv->kind == EGRESS_KIND_OLLAMA) {
  ollama_request_bytes(c);
  return;
 }
 st = wpe_egress_parse(c->req, c->req_len, c->srv->cred, &req, &method_ok);
 if (st == WPE_EGRESS_PARSE_MORE)
  return;
 if (st == WPE_EGRESS_PARSE_BAD) {
  egress_refuse(c, WPE_EGRESS_BAD_REQUEST);
  return;
 }
 wpe_fd_del(c->cfd);                  /* nothing more is read until the tunnel opens */
 egress_begin_tunnel(c, &req, method_ok);
}

/**
 * egress_on_client - The client's socket (or the resolver's pair) woke.
 * @fd: the descriptor; @data: the connection.
 */
static void egress_on_client(int fd, void *data)
{
 EgressConn *c = data;

 if (c->state == EGRESS_RESOLVING && fd == c->rfd) {
  egress_resolved(c);
  return;
 }
 if (c->state == EGRESS_READING) {
  egress_read_request(c);
  return;
 }
 if (c->state == EGRESS_RELAYING) {
  egress_relay_step(c);
  return;
 }
 /* The client's socket woke while the host is being found or reached: it
    hung up, or sent bytes before the 200, which a client never does. */
 egress_conn_close(c);
}

/* ---- the listener ------------------------------------------------------------------------------ */

/** egress_slot - A free connection record, or NULL when WPE_EGRESS_CONN_MAX are in use. */
static EgressConn *egress_slot(struct wpe_egress *e)
{
 int i;

 for (i = 0; i < WPE_EGRESS_CONN_MAX; i++)
  if (!e->conns[i].used)
   return &e->conns[i];
 return NULL;
}

/**
 * egress_refuse_busy - Turn away a client when every tunnel is in use.
 * @e: the proxy; @cfd: the accepted socket, closed here.
 */
static void egress_refuse_busy(struct wpe_egress *e, int cfd)
{
 EgressConn busy;

 memset(&busy, 0, sizeof busy);
 busy.srv = e;
 busy.cfd = cfd;
 egress_trace(e, &busy, WPE_EGRESS_BUSY);
 egress_answer(&busy, WPE_EGRESS_BUSY);
 close(cfd);
}

/**
 * egress_on_accept - A program inside the sandbox connected.
 * @fd: the listener; @data: the proxy.
 */
static void egress_on_accept(int fd, void *data)
{
 struct wpe_egress *e = data;
 EgressConn *c;
 int cfd = accept(fd, NULL, NULL);

 if (cfd < 0)
  return;
 c = egress_slot(e);
 if (!c) {
  egress_refuse_busy(e, cfd);
  return;
 }
 if (egress_fd_nonblock(cfd) != 0) {
  close(cfd);
  return;
 }
 memset(c, 0, sizeof *c);
 c->srv = e;
 c->used = 1;
 c->state = EGRESS_READING;
 c->cfd = cfd;
 c->ufd = c->rfd = -1;
 if (wpe_fd_add(cfd, POLLIN, egress_on_client, c) != 0) {
  close(cfd);
  c->cfd = -1;
  c->used = 0;
  return;
 }
 egress_timer_arm(c, e->setup_ms);
}

/**
 * egress_credential_make - Fill @out with WPE_EGRESS_CRED_LEN random hex characters.
 * @out: WPE_EGRESS_CRED_LEN + 1 bytes.
 *
 * The bytes come from the system's entropy call, not from a device file
 * opened by name, so the session's credential cannot be a file an attacker
 * put in its place.
 * Return: 0, or -1 when no random bytes could be had.
 */
static int egress_credential_make(char *out)
{
 unsigned char raw[WPE_EGRESS_CRED_LEN / 2];
 WpeFmtText text;
 size_t i;

 if (getentropy(raw, sizeof raw) != 0)
  return -1;
 wpe_fmt_begin_whole(&text, out, WPE_EGRESS_CRED_LEN + 1);
 for (i = 0; i < sizeof raw; i++)
  wpe_fmt_add(&text, "%02x", raw[i]);
 memset(raw, 0, sizeof raw);
 return wpe_fmt_end(&text, NULL) == WPE_FMT_OK ? 0 : -1;
}

/**
 * egress_seam_read - Read the test seam "<host>=127.0.0.1:<port>".
 * @e: the proxy; @spec: the text, or NULL.
 *
 * Only the loopback IPv4 address is taken: the seam can send one listed name
 * to a listener of the test's own and nowhere else.
 */
static void egress_seam_read(struct wpe_egress *e, const char *spec)
{
 const char *eq, *colon;
 size_t hn;
 int port;

 if (!spec || !*spec)
  return;
 eq = strchr(spec, '=');
 if (!eq)
  return;
 hn = (size_t)(eq - spec);
 colon = strrchr(eq, ':');
 if (!hn || hn >= sizeof e->seam_host || !colon || (size_t)(colon - eq - 1) != strlen(EGRESS_SEAM_ADDR) ||
     strncmp(eq + 1, EGRESS_SEAM_ADDR, strlen(EGRESS_SEAM_ADDR)) != 0)
  return;
 port = atoi(colon + 1);
 if (port < 1 || port > 65535)
  return;
 memcpy(e->seam_host, spec, hn);
 e->seam_host[hn] = '\0';
 memset(&e->seam_addr, 0, sizeof e->seam_addr);
 e->seam_addr.sin_family = AF_INET;
 e->seam_addr.sin_port = htons((unsigned short)port);
 inet_pton(AF_INET, EGRESS_SEAM_ADDR, &e->seam_addr.sin_addr);
 e->seam_set = 1;
}

/**
 * egress_listen - Open the listener on 127.0.0.1 and learn its port.
 * @e: the proxy.
 * Return: 0, or -1.
 */
static int egress_listen(struct wpe_egress *e)
{
 struct sockaddr_in a;
 socklen_t al = sizeof a;

 e->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
 if (e->listen_fd < 0)
  return -1;
 memset(&a, 0, sizeof a);
 a.sin_family = AF_INET;
 a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 if (egress_fd_nonblock(e->listen_fd) != 0 ||
     bind(e->listen_fd, (struct sockaddr *)&a, sizeof a) != 0 ||
     listen(e->listen_fd, EGRESS_LISTEN_BACKLOG) != 0 ||
     getsockname(e->listen_fd, (struct sockaddr *)&a, &al) != 0)
  return -1;
 e->port = ntohs(a.sin_port);
 return 0;
}

/**
 * egress_open_listener - Open the listener and put it on the editor's loop.
 * @e: the proxy or the filter.  Return: 0, or -1 with no descriptor left open.
 */
static int egress_open_listener(struct wpe_egress *e)
{
 if (egress_listen(e) == 0 && wpe_fd_add(e->listen_fd, POLLIN, egress_on_accept, e) == 0)
  return 0;
 if (e->listen_fd >= 0)
  close(e->listen_fd);
 e->listen_fd = -1;
 return -1;
}

/**
 * egress_new - A server record with no connection open, ready for its listener.
 * @kind: EGRESS_KIND_*; @idle_ms, @setup_ms: the limits asked for (0 or less: the default of the kind).
 * Return: the record, or NULL out of memory.
 *
 * The proxy and the Ollama filter start from the same state, so the engine's tunnels and the
 * model server's relays obey the same descriptor and timer rules; only the defaults differ.
 */
static struct wpe_egress *egress_new(int kind, long idle_ms, long idle_default, long setup_ms)
{
 struct wpe_egress *e = calloc(1, sizeof *e);
 int i;

 if (!e)
  return NULL;
 e->listen_fd = -1;
 e->kind = kind;
 for (i = 0; i < WPE_EGRESS_CONN_MAX; i++)
  e->conns[i].cfd = e->conns[i].ufd = e->conns[i].rfd = -1;
 e->idle_ms = idle_ms > 0 ? idle_ms : idle_default;
 e->setup_ms = setup_ms > 0 ? setup_ms : WPE_EGRESS_SETUP_MS;
 return e;
}

/** wpe_egress_start - See we_ai_egress.h. */
WpeEgress *wpe_egress_start(const WpeEgressOpts *o)
{
 struct wpe_egress *e = egress_new(EGRESS_KIND_TUNNEL,o ? o->idle_ms : 0, WPE_EGRESS_IDLE_MS,
                                   o ? o->setup_ms : 0);

 if (!e)
  return NULL;
 if (o) {
  e->trace = o->trace;
  e->trace_ud = o->trace_ud;
  e->refused = o->refused;
  if (o->hosts && WPE_FMT_WHOLE(e->hosts, "%s", o->hosts) != WPE_FMT_OK) {
   free(e);                 /* a list that does not fit is refused, never cut to a shorter one */
   return NULL;
  }
  e->own_list_only = o->own_list_only;
  egress_seam_read(e, o->test_upstream);
 }
 if (egress_credential_make(e->cred) != 0 || egress_open_listener(e) != 0) {
  free(e);
  return NULL;
 }
 return e;
}

/**
 * wpe_ollama_filter_start - See we_ai_egress.h.
 *
 * The same listener, connection records, limits and relay as the proxy, serving
 * EGRESS_KIND_OLLAMA: no credential (the engine has no secret to carry), and a
 * longer silence allowed, because a model that is loading says nothing for a while.
 */
WpeEgress *wpe_ollama_filter_start(const WpeOllamaOpts *o)
{
 struct wpe_egress *e = egress_new(EGRESS_KIND_OLLAMA, o ? o->idle_ms : 0, WPE_OLLAMA_IDLE_MS,
                                   o ? o->setup_ms : 0);

 if (!e)
  return NULL;
 e->body_max = (o && o->body_max > 0) ? o->body_max : WPE_OLLAMA_BODY_MAX;
 if (o) {
  e->endpoint = o->endpoint;
  e->endpoint_ud = o->endpoint_ud;
  e->trace = o->trace;
  e->trace_ud = o->trace_ud;
 }
 if (egress_open_listener(e) != 0) {
  free(e);
  return NULL;
 }
 return e;
}

/** wpe_egress_set_hosts - See we_ai_egress.h. */
int wpe_egress_set_hosts(WpeEgress *e, const char *hosts)
{
 if (!e)
  return 0;
 if (hosts && strlen(hosts) >= sizeof e->hosts)
  return -1;                      /* the old list stays: never a shorter one cut from the new */
 return WPE_FMT_WHOLE(e->hosts, "%s", hosts ? hosts : "") == WPE_FMT_OK ? 0 : -1;
}

/** wpe_egress_stop - See we_ai_egress.h. */
void wpe_egress_stop(WpeEgress *e)
{
 int i;

 if (!e)
  return;
 for (i = 0; i < WPE_EGRESS_CONN_MAX; i++)
  egress_conn_close(&e->conns[i]);
 wpe_fd_del(e->listen_fd);
 close(e->listen_fd);
 memset(e->cred, 0, sizeof e->cred);
 free(e);
}

int wpe_egress_port(const WpeEgress *e)
{
 return e ? e->port : 0;
}

const char *wpe_egress_credential(const WpeEgress *e)
{
 return e ? e->cred : "";
}

int wpe_egress_open_count(const WpeEgress *e)
{
 int i, n = 0;

 for (i = 0; e && i < WPE_EGRESS_CONN_MAX; i++)
  if (e->conns[i].used)
   n++;
 return n;
}

#endif /* WPE_AI */
