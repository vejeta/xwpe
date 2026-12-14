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
} EgressDir;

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
 int              exempt;       /* the test seam: this host goes to its address, once */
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
 long         idle_ms, setup_ms;
 wpe_egress_trace_fn trace;
 void        *trace_ud;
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
 * @text: the entry without brackets.
 * Return: -1 when @text is not an address, else 1 when it is public and 0 when it is not.
 */
static int egress_literal_public(const char *text)
{
 struct sockaddr_in a4;
 struct sockaddr_in6 a6;

 memset(&a4, 0, sizeof a4);
 memset(&a6, 0, sizeof a6);
 if (inet_pton(AF_INET, text, &a4.sin_addr) == 1) {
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
 * egress_split_target - Read "host:port" or "[v6]:port" of the request line.
 * @t: the target; @n: its length; @host, @hostsz: receive the host; @port: the port.
 * Return: 0, or -1 when it is none of those.
 */
static int egress_split_target(const char *t, size_t n, char *host, size_t hostsz, int *port)
{
 const char *colon, *h;
 size_t hn;
 char num[8];
 size_t i;

 if (n && t[0] == '[') {
  const char *close = memchr(t, ']', n);

  if (!close || close + 1 >= t + n || close[1] != ':')
   return -1;
  h = t + 1;
  hn = (size_t)(close - h);
  colon = close + 1;
 } else {
  colon = memchr(t, ':', n);
  if (!colon || memchr(colon + 1, ':', (size_t)(t + n - colon - 1)))
   return -1;
  h = t;
  hn = (size_t)(colon - t);
 }
 if (!hn || hn >= hostsz)
  return -1;
 for (i = 0; i < hn; i++) {
  unsigned char ch = (unsigned char)h[i];

  if (!egress_host_char(ch))
   return -1;
 }
 n = (size_t)(t + n - colon - 1);
 if (!n || n >= sizeof num)
  return -1;
 memcpy(num, colon + 1, n);
 num[n] = '\0';
 for (i = 0; i < n; i++)
  if (!isdigit((unsigned char)num[i]))
   return -1;
 *port = atoi(num);
 if (*port < 1 || *port > 65535)
  return -1;
 memcpy(host, h, hn);
 host[hn] = '\0';
 return 0;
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
 * egress_trace - Say one allowed or refused request.
 * @e: the proxy; @c: the request's connection; @reason: WPE_EGRESS_*.
 *
 * The host comes from a program that may be hostile, so only the characters a
 * host name has are shown and the rest is cut.
 */
static void egress_trace(struct wpe_egress *e, const EgressConn *c, int reason)
{
 char line[EGRESS_LINE_MAX];
 WpeFmtText text;

 if (!e->trace)
  return;
 wpe_fmt_begin_shown(&text, line, sizeof line);
 wpe_fmt_add(&text, reason == WPE_EGRESS_ALLOW ? "egress allow host=" : "egress refuse host=");
 egress_trace_add_host(&text, c->host);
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

/** egress_refuse - End a request that is not served: trace it, tell the client, close. */
static void egress_refuse(EgressConn *c, int reason)
{
 egress_trace(c->srv, c, reason);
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
 * egress_resolve_begin - Start resolving the request's host without waiting for it.
 * @c: the connection.
 * Return: 0 when the thread runs and its pair is watched, -1 when it cannot start.
 */
static int egress_resolve_begin(EgressConn *c)
{
 EgressResolve *r;
 pthread_t th;
 pthread_attr_t at;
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
 pthread_attr_init(&at);
 pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
 rc = pthread_create(&th, &at, egress_resolve_thread, r);
 pthread_attr_destroy(&at);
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
 * egress_free_seam_addrs - Free what egress_seam_addrs made.
 * @a: the list.  Its records are not the resolver's, so freeaddrinfo is not used.
 */
static void egress_free_seam_addrs(struct addrinfo *a)
{
 if (!a)
  return;
 free(a->ai_addr);
 free(a);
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

 if (d->eof || d->len > 0)
  return 0;                        /* nothing more until what is held is written */
 n = read(from, d->buf, sizeof d->buf);
 if (n > 0) {
  d->len = (size_t)n;
  d->off = 0;
  return 1;
 }
 if (n == 0) {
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
  if (got < 0)
   return -1;
  moved = egress_drain(d, to);
  if (moved < 0)
   return -1;
  if (moved > 0 || got > 0)
   egress_touch(c);
  if (d->len > 0 || (!got && moved == 0))
   break;
 }
 if (d->eof && d->len == 0 && !d->shut) {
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
 ssize_t w = send(c->cfd, EGRESS_OK_LINE, sizeof EGRESS_OK_LINE - 1, MSG_NOSIGNAL);

 if (w != (ssize_t)(sizeof EGRESS_OK_LINE - 1)) {
  egress_conn_close(c);
  return;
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

/** wpe_egress_start - See we_ai_egress.h. */
WpeEgress *wpe_egress_start(const WpeEgressOpts *o)
{
 struct wpe_egress *e = calloc(1, sizeof *e);
 int i;

 if (!e)
  return NULL;
 e->listen_fd = -1;
 for (i = 0; i < WPE_EGRESS_CONN_MAX; i++)
  e->conns[i].cfd = e->conns[i].ufd = e->conns[i].rfd = -1;
 e->idle_ms = (o && o->idle_ms > 0) ? o->idle_ms : WPE_EGRESS_IDLE_MS;
 e->setup_ms = (o && o->setup_ms > 0) ? o->setup_ms : WPE_EGRESS_SETUP_MS;
 if (o) {
  e->trace = o->trace;
  e->trace_ud = o->trace_ud;
  if (o->hosts && WPE_FMT_WHOLE(e->hosts, "%s", o->hosts) != WPE_FMT_OK) {
   free(e);                 /* a list that does not fit is refused, never cut to a shorter one */
   return NULL;
  }
  e->own_list_only = o->own_list_only;
  egress_seam_read(e, o->test_upstream);
 }
 if (egress_credential_make(e->cred) != 0 || egress_listen(e) != 0 ||
     wpe_fd_add(e->listen_fd, POLLIN, egress_on_accept, e) != 0) {
  if (e->listen_fd >= 0)
   close(e->listen_fd);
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
