/* we_ai_egress.h - the egress proxy: the one way out of a sandbox whose
 * network is "endpoint".
 *
 * An HTTP CONNECT-only proxy on 127.0.0.1, on the editor's own fd loop
 * (we_fdloop.c), for an engine that must reach its provider and nothing else.
 * A sandboxed program that sends its HTTPS traffic through it reaches the
 * hosts the user listed, on port 443, and only with the session's credential;
 * the proxy never tunnels to a loopback, private, link-local or shared
 * address, whatever a name says.  Nothing is decrypted or read: it moves bytes.
 *
 * This file is the proxy and nothing else.  The sandbox's network mode, the
 * AIEgressHosts key and the Options field that name its list come in the
 * passes after it.
 *
 * Compiled only under --enable-ai (WPE_AI). */
#ifndef WE_AI_EGRESS_H
#define WE_AI_EGRESS_H

#ifdef WPE_AI

#include <stddef.h>
#include <sys/socket.h>

/* The one port the proxy tunnels to. */
#define WPE_EGRESS_TUNNEL_PORT   443
/* The hosts every session may reach: the model host of the Claude engines and the one host
   of their login and token renewal (a subscription session stops working when its token
   renews without it).  Not the connectors' host (mcp-proxy.anthropic.com, which would let
   a contained engine reach the user's mail and drive) and no telemetry host: a user who
   wants more lists it.  The user's own list (AIEgressHosts) is added to this one, never
   replaces it. */
#define WPE_EGRESS_DEFAULT_HOSTS "api.anthropic.com,platform.claude.com"
/* How many tunnels are open at once; more are refused.  Each holds two
   descriptors of the editor's loop, which has 32 for everything. */
#define WPE_EGRESS_CONN_MAX      6
/* A tunnel that moves no byte for this long is closed. */
#define WPE_EGRESS_IDLE_MS       120000L
/* A name that does not resolve, or a host that does not answer, within this. */
#define WPE_EGRESS_SETUP_MS      15000L
/* The longest request the proxy reads (the line and its headers). */
#define WPE_EGRESS_REQUEST_MAX   4096
/* The credential: this many random hex characters. */
#define WPE_EGRESS_CRED_LEN      32

/* Why a request was not served (WPE_EGRESS_ALLOW when it was). */
enum {
 WPE_EGRESS_ALLOW = 0,
 WPE_EGRESS_NO_CREDENTIAL,   /* no Proxy-Authorization, or not the session's */
 WPE_EGRESS_BAD_REQUEST,     /* not a request this proxy reads */
 WPE_EGRESS_METHOD,          /* anything but CONNECT */
 WPE_EGRESS_PORT,            /* a port other than 443 */
 WPE_EGRESS_NOT_LISTED,      /* a host the list does not name */
 WPE_EGRESS_PRIVATE,         /* a name that resolves to a place that is not public */
 WPE_EGRESS_BUSY,            /* WPE_EGRESS_CONN_MAX tunnels are open */
 WPE_EGRESS_UNREACHABLE,     /* the host did not resolve or did not answer */
 /* The reasons only the Ollama filter gives (see below). */
 WPE_EGRESS_PATH_TRICK,      /* a path written to look like another: "..", "%", "\", ";", "//" */
 WPE_EGRESS_ABSOLUTE,        /* a request for a whole URL: the filter serves its own address only */
 WPE_EGRESS_HOST_HEADER,     /* a Host that is not the filter's own address, or none, or two */
 WPE_EGRESS_NOT_ALLOWED,     /* a path that is not one of the inference requests */
 WPE_EGRESS_LENGTH,          /* a body of no known length, or a length that does not read */
 WPE_EGRESS_TOO_LARGE,       /* a body past WPE_OLLAMA_BODY_MAX */
 WPE_EGRESS_ENDPOINT         /* the user's model server is not plain HTTP on this machine */
};
const char *wpe_egress_reason_name(int reason);

/* ---- the judgements, with no socket (the unit test's rows) ---- */

/* 1 when @sa is an address a tunnel may go to: not loopback, private, shared
   (100.64/10), link-local, unique-local, multicast, reserved, documentation
   or unspecified, and, for an IPv4 address carried in an IPv6 one (mapped,
   NAT64, 6to4), judged as the IPv4 address it carries. */
int wpe_egress_address_public(const struct sockaddr *sa);

/* 1 when @host is on the list: WPE_EGRESS_DEFAULT_HOSTS or a name of @extra
   (comma separated; "*.example.com" names every host under example.com, not
   example.com itself).  Case is ignored and one trailing dot is. */
int wpe_egress_host_listed(const char *extra, const char *host);

/* 1 when @host is a name of @list alone (comma separated), with no built-in host: the list
   of an engine whose hosts only the user knows.  Case and one trailing dot are ignored. */
int wpe_egress_host_in_list(const char *list, const char *host);

/* How many entries of AIEgressHosts one proxy keeps, in bytes of the cleaned list. */
#define WPE_EGRESS_HOSTS_MAX 1024

/* Read the user's AIEgressHosts (@in: names separated by commas or spaces) into @out as a
   cleaned list: lower case, no trailing dot, no duplicate, comma separated.  An entry that
   would let through more than one host name is dropped, never repaired: a wildcard, a
   port, an address that is not public (loopback, private, link-local, shared, ...) or
   anything that is not a host name.  @dropped receives "entry (reason), entry (reason)"
   for what was dropped (empty when nothing was), so the user can be told.
   Return: how many entries were kept.  @out and @dropped are always NUL ended. */
int wpe_egress_hosts_clean(const char *in, char *out, size_t outsz, char *dropped, size_t dropsz);

/* What a request is, read from the bytes the client sent. */
typedef struct {
 char host[256];
 int  port;
 int  credential;   /* 1 when the Proxy-Authorization is the session's */
} WpeEgressRequest;

enum { WPE_EGRESS_PARSE_MORE, WPE_EGRESS_PARSE_DONE, WPE_EGRESS_PARSE_BAD };
/* Read @n bytes of a request.  PARSE_MORE until the blank line ends the headers;
   PARSE_BAD for a line that is not CONNECT host:port, a header block over
   WPE_EGRESS_REQUEST_MAX, or bytes after the blank line.  @method_ok is set 0
   when the line was well formed but not a CONNECT. */
int wpe_egress_parse(const char *buf, size_t n, const char *credential,
                     WpeEgressRequest *req, int *method_ok);

/* ---- the proxy ---- */

typedef void (*wpe_egress_trace_fn)(const char *line, void *ud);

/* A request of the engine itself (it had the credential) that the list or the port rule refused.  @host holds
   only the characters a host name has, whatever the engine sent. */
typedef void (*wpe_egress_refused_fn)(const char *host, int port, int reason, void *ud);

typedef struct {
 const char *hosts;          /* the user's list (AIEgressHosts, cleaned), or NULL */
 int         own_list_only;  /* 1: no built-in host, only @hosts (an engine whose hosts only the user knows) */
 const char *test_upstream;  /* "<host>=127.0.0.1:<port>", tests only: that one name goes there */
 long        idle_ms;        /* 0 for WPE_EGRESS_IDLE_MS */
 long        setup_ms;       /* 0 for WPE_EGRESS_SETUP_MS */
 wpe_egress_trace_fn trace;  /* one line per allowed or refused request, or NULL */
 void       *trace_ud;
 wpe_egress_refused_fn refused;   /* told of every WPE_EGRESS_NOT_LISTED and WPE_EGRESS_PORT, or NULL */
} WpeEgressOpts;

typedef struct wpe_egress WpeEgress;

/* Start the proxy on 127.0.0.1, on a port the system picks, with a credential
   of its own.  Return: the proxy, or NULL when the loop or the system cannot
   give it a socket or a random credential. */
WpeEgress *wpe_egress_start(const WpeEgressOpts *opts);
/* End it: every tunnel is closed.  @e may be NULL. */
void wpe_egress_stop(WpeEgress *e);
/* Replace the user's list of a running proxy (tunnels already open stay).  Return: 0, or -1
   when the list does not fit (the old one then stays).  @e may be NULL (nothing to do). */
int wpe_egress_set_hosts(WpeEgress *e, const char *hosts);
int         wpe_egress_port(const WpeEgress *e);
const char *wpe_egress_credential(const WpeEgress *e);
/* The tunnels and requests in progress. */
int         wpe_egress_open_count(const WpeEgress *e);

/* ---- the Ollama filter ----
 *
 * The other way out of a sandbox whose network is "endpoint": for an engine
 * that talks to a model server on this machine (Ollama, or anything that
 * speaks its API), the one port the sandbox reaches is the editor's filter,
 * not the server.  It is a plain HTTP reverse proxy on 127.0.0.1, on the same
 * loop and with the same bounds as the proxy above, and it relays only the
 * six inference requests below to the user's configured model server.  A
 * request that would let code inside reach the network through the server (a
 * pull) or destroy the user's models (a delete) never reaches it.  The engine
 * needs no secret, so the filter asks for none.
 *
 * Exactly one request is relayed per connection: the filter writes its own
 * rewritten request head with "Connection: close" and as many body bytes as
 * the Content-Length says, so a second request behind the first has no way to
 * the server. */

/* The server the editor talks to when none is configured. */
#define WPE_OLLAMA_DEFAULT_ENDPOINT "http://localhost:11434"
/* The longest request body the filter relays.  A chat with a long context and
   a few images is a few megabytes; more than this is not a chat. */
#define WPE_OLLAMA_BODY_MAX      (16L * 1024 * 1024)
/* A model that is loading or reading a long prompt says nothing for minutes,
   so a connection of the filter may be silent for longer than a tunnel. */
#define WPE_OLLAMA_IDLE_MS       600000L

/* What a request is, read from the bytes the client sent. */
typedef struct {
 char      method[8];
 char      path[96];       /* the target up to its query, cut when longer */
 size_t    target_off;     /* where the whole target (path and query) lies in the bytes read */
 size_t    target_len;
 size_t    head_len;       /* the request line and headers, up to and with the blank line */
 long long length;         /* Content-Length, or -1 when the request has none */
 int       reason;         /* WPE_EGRESS_ALLOW, or why the request is not relayed */
} WpeOllamaRequest;

/* Read @n bytes of a request.  PARSE_MORE until the blank line ends the headers;
   PARSE_BAD for anything that is not a well formed HTTP/1.1 request, a header
   block over WPE_EGRESS_REQUEST_MAX, or a header that could make two readers
   read one request as two (a folded line, a space before a colon, a second
   Content-Length).  PARSE_DONE otherwise, with @req->reason the verdict:
   WPE_EGRESS_ALLOW only for one of the six requests, to the filter's own
   @listen_port, with a body of at most @body_max bytes. */
int wpe_ollama_parse(const char *buf, size_t n, int listen_port, long long body_max,
                     WpeOllamaRequest *req);

/* 1 when @url is plain HTTP to this machine: "localhost", a 127.x.x.x address
   or "[::1]", with an optional port (80 when none).  @host receives the host
   as written and @port the port. */
int wpe_ollama_endpoint_local(const char *url, char *host, size_t hostsz, int *port);

typedef const char *(*wpe_ollama_endpoint_fn)(void *ud);

typedef struct {
 wpe_ollama_endpoint_fn endpoint;     /* the user's model server now, or NULL for WPE_OLLAMA_DEFAULT_ENDPOINT */
 void       *endpoint_ud;
 long long   body_max;                /* 0 for WPE_OLLAMA_BODY_MAX */
 long        idle_ms;                 /* 0 for WPE_OLLAMA_IDLE_MS */
 long        setup_ms;                /* 0 for WPE_EGRESS_SETUP_MS */
 wpe_egress_trace_fn trace;           /* "ollama-filter allow path=..." or "... refuse path=... reason=...", or NULL */
 void       *trace_ud;
} WpeOllamaOpts;

/* Start the filter on 127.0.0.1, on a port the system picks.  Stop it with
   wpe_egress_stop.  Return: the filter, or NULL when the loop or the system
   cannot give it a socket. */
WpeEgress *wpe_ollama_filter_start(const WpeOllamaOpts *opts);

#endif /* WPE_AI */
#endif /* WE_AI_EGRESS_H */
