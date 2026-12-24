/* we_ai_authority.h -- the one reader of an endpoint's "host:port".
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Two places read the authority of an endpoint: the HTTP client, which parses
   the URL of a model server and decides whether an API key may cross to it,
   and the egress filter, which decides whether the configured server is plain
   HTTP on this machine and writes the Host header of the request it relays.
   Both read the same text of the same setting, so the reading lives here once
   and a filter can never relay to a server other than the one the endpoint
   names.  The writers of the text are here for the same reason: the server
   named in a message, in a Host header and in the address connected to is one
   name.

   The functions are static inline and do no allocation, no I/O and keep no
   state, so a unit links this header alone and runs the same statements the
   editor runs.  Only the C library and the formatted-text owner (we_fmt.h) are
   used.

   An authority is "host", "host:port", "[address]" or "[address]:port" as a URL
   writes it.  The brackets belong to the text and never to the host: the
   reader gives the address without them and the writer puts them back. */

#ifndef WE_AI_AUTHORITY_H
#define WE_AI_AUTHORITY_H

#ifdef WPE_AI

#include <ctype.h>
#include <stddef.h>
#include <string.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "we_fmt.h"

/* The brackets an IPv6 address carries in a URL and the ':' before a port. */
#define WPE_AUTHORITY_V6_OPEN     '['
#define WPE_AUTHORITY_V6_CLOSE    ']'
#define WPE_AUTHORITY_PORT_SEP    ':'
/* The port an endpoint names when it names none. */
#define WPE_AUTHORITY_PORT_HTTP   80
#define WPE_AUTHORITY_PORT_HTTPS  443
/* The most a port is, and the base its digits are read in. */
#define WPE_AUTHORITY_PORT_MAX    65535
#define WPE_AUTHORITY_PORT_RADIX  10
/* The port value that says no port was named. */
#define WPE_AUTHORITY_PORT_NONE   0
/* What may follow the port's digits inside an authority: the start of a query
   or of a fragment.  A URL is cut at its first '/', so a port can be followed
   by either, and the host judged is then the host connected to. */
#define WPE_AUTHORITY_PORT_TAIL   "?#"
/* Where the authority of a URL ends: its first '/'.  A '?' or a '#' before it
   is part of the host or follows the port (WPE_AUTHORITY_PORT_TAIL). */
#define WPE_AUTHORITY_END         "/"
/* Which endpoint an authority is: https takes the other default port. */
#define WPE_AUTHORITY_HTTPS       1
#define WPE_AUTHORITY_HTTP        0
/* The four shapes an endpoint's name is written in. */
#define WPE_AUTHORITY_FMT_V6_PORT      "[%s]:%d"
#define WPE_AUTHORITY_FMT_V6           "[%s]"
#define WPE_AUTHORITY_FMT_NAME_PORT    "%s:%d"
#define WPE_AUTHORITY_FMT_NAME         "%s"

/**
 * wpe_authority_read_port - Read the port that follows the host's ':'.
 * @text: the port, @n: the characters left in the authority; @port: receives it.
 *
 * Only decimal digits count, as curl and the browsers read a port: a sign, a
 * space or a second ':' makes the endpoint malformed instead of quietly naming
 * some other port, so the user sees the typo where the endpoint is typed.
 * Return: 0, or -1 for no digits, other text after them, zero, or more than 65535.
 */
static inline int wpe_authority_read_port(const char *text, size_t n, int *port)
{
 long v = 0;
 size_t i = 0;

 while (i < n && isdigit((unsigned char)text[i])) {
  v = v * WPE_AUTHORITY_PORT_RADIX + (text[i] - '0');
  if (v > WPE_AUTHORITY_PORT_MAX)
   return -1;
  i++;
 }
 if (i == 0 || v == WPE_AUTHORITY_PORT_NONE)
  return -1;
 if (i < n && strchr(WPE_AUTHORITY_PORT_TAIL, text[i]) == NULL)
  return -1;
 *port = (int)v;
 return 0;
}

/**
 * wpe_authority_read_v6_host - Read "[address]" at the start of an authority.
 * @auth: the authority, @n its length; @host, @hostsz: where the address goes
 * without brackets; @after: receives what follows the closing bracket.
 *
 * What the user gets: an endpoint in brackets reaches the address typed, and a
 * bracket that holds no address (a name, a zone id, a second bracket) is
 * refused where the endpoint is written instead of being connected to as if it
 * were a host name.
 * Return: 0, or -1 for no closing bracket, an empty or too long address, or
 * text that is not an IPv6 address (a zone id such as "%25eth0" included).
 */
static inline int wpe_authority_read_v6_host(const char *auth, size_t n, char *host,
                                             size_t hostsz, const char **after)
{
 unsigned char addr[sizeof(struct in6_addr)];
 const char *close = memchr(auth, WPE_AUTHORITY_V6_CLOSE, n);
 size_t len;

 if (!close)
  return -1;
 len = (size_t)(close - auth - 1);
 if (len == 0 || len >= hostsz)
  return -1;
 if (wpe_fmt_whole(host, hostsz, "%.*s", (int)len, auth + 1) != WPE_FMT_OK)
  return -1;
 if (inet_pton(AF_INET6, host, addr) != 1)
  return -1;
 *after = close + 1;
 return 0;
}

/**
 * wpe_authority_length - How long the authority at the start of @auth is.
 * @auth: the text after "scheme://".
 *
 * What the user gets: every reader of an endpoint ends its host where the
 * HTTP client does, so no reader cuts "localhost#.example.com" to "localhost"
 * while the editor connects to the whole name.
 * Return: the number of characters before the first '/', or the whole length.
 */
static inline size_t wpe_authority_length(const char *auth)
{
 return strcspn(auth, WPE_AUTHORITY_END);
}

/**
 * wpe_authority_path_at - Where the path of a URL begins: its first '/', or the
 * query or fragment that follows the port when no '/' stands before it.
 * @auth: the text after "scheme://".
 *
 * What the user gets: "http://box:8080?version=7" keeps its query.  The host is
 * not judged here and none is made shorter: a '?' or a '#' in a host with no
 * port before it is still part of that host (WPE_AUTHORITY_END).
 * Return: the characters before it, or the whole length when there is none.
 */
static inline size_t wpe_authority_path_at(const char *auth)
{
 size_t n = wpe_authority_length(auth), i = 0;
 const char *sep;

 if (*auth == WPE_AUTHORITY_V6_OPEN) {
  sep = memchr(auth, WPE_AUTHORITY_V6_CLOSE, n);
  if (!sep)
   return n;
  i = (size_t)(sep - auth);
 }
 sep = memchr(auth + i, WPE_AUTHORITY_PORT_SEP, n - i);
 if (!sep)
  return n;
 i = (size_t)(sep - auth) + 1;
 while (i < n && isdigit((unsigned char)auth[i]))
  i++;
 if (i < n && strchr(WPE_AUTHORITY_PORT_TAIL, auth[i]) != NULL)
  return i;
 return n;
}

/**
 * wpe_authority_read_from - Read the host and the port of an authority, with
 * the port it names when it names none.
 * @auth, @n: the authority; @default_port: the port of an authority without
 * one; @host, @hostsz: the host without brackets; @port: the port.
 * Return: as wpe_authority_read.
 */
static inline int wpe_authority_read_from(const char *auth, size_t n, int default_port,
                                          char *host, size_t hostsz, int *port)
{
 const char *colon, *after = NULL;
 size_t hlen;

 *port = default_port;
 if (memchr(auth, '\0', n) != NULL)
  return -1;                  /* a host is never cut short at a NUL byte */
 if (n && *auth == WPE_AUTHORITY_V6_OPEN) {
  if (wpe_authority_read_v6_host(auth, n, host, hostsz, &after) != 0)
   return -1;
  if (after == auth + n)
   return 0;
  if (*after != WPE_AUTHORITY_PORT_SEP)
   return -1;
  return wpe_authority_read_port(after + 1, (size_t)(auth + n - after - 1), port);
 }
 colon = memchr(auth, WPE_AUTHORITY_PORT_SEP, n);
 hlen  = colon ? (size_t)(colon - auth) : n;
 if (hlen == 0 || hlen >= hostsz)
  return -1;
 if (wpe_fmt_whole(host, hostsz, "%.*s", (int)hlen, auth) != WPE_FMT_OK)
  return -1;
 if (!colon)
  return 0;
 return wpe_authority_read_port(colon + 1, n - hlen - 1, port);
}

/**
 * wpe_authority_read - Read the host and the port of an authority.
 * @auth: the authority, @n: its length (wpe_authority_length); @https:
 * WPE_AUTHORITY_HTTPS to default to 443, WPE_AUTHORITY_HTTP for 80; @host,
 * @hostsz: the host without brackets; @port: the port.
 *
 * The one reader of "host", "host:port", "[v6]" and "[v6]:port".  The URL
 * parser, the rule that decides whether an API key may go to a URL and the
 * egress filter's judgement of the user's model server read an endpoint here,
 * so all three name the same host and the same port for it.
 * Return: 0, or -1 for an empty or too long host, a bracket that holds no
 * address, a bad port, or text after the closing bracket that is not a port.
 */
static inline int wpe_authority_read(const char *auth, size_t n, int https,
                                     char *host, size_t hostsz, int *port)
{
 int default_port = WPE_AUTHORITY_PORT_HTTP;

 if (https)
  default_port = WPE_AUTHORITY_PORT_HTTPS;
 return wpe_authority_read_from(auth, n, default_port, host, hostsz, port);
}

/**
 * wpe_authority_port_is_named - Does this port name one?  A port of
 * WPE_AUTHORITY_PORT_NONE or less names the host alone.
 */
static inline int wpe_authority_port_is_named(int port)
{
 return port > WPE_AUTHORITY_PORT_NONE;
}

/**
 * wpe_authority_has_tail - Does the authority hold the start of a query or of
 * a fragment (WPE_AUTHORITY_PORT_TAIL)?  @auth, @n: the authority.
 */
static inline int wpe_authority_has_tail(const char *auth, size_t n)
{
 const char *t;

 for (t = WPE_AUTHORITY_PORT_TAIL; *t; t++)
  if (memchr(auth, *t, n) != NULL)
   return 1;
 return 0;
}

/**
 * wpe_authority_read_named - Read "host:port" or "[v6]:port" whose port is
 * written, as the target of a tunnel ("CONNECT host:port") is.
 * @auth, @n: the authority; @host, @hostsz: the host without brackets; @port:
 * the port.
 *
 * What the user gets: a program that opens a tunnel reaches the host and port
 * an endpoint with the same text would name.  A tunnel has no scheme to take a
 * default port from and no query or fragment, so an authority without a port,
 * or with anything after it, is refused.
 * Return: 0, or -1 for what wpe_authority_read refuses, no port, or a tail.
 */
static inline int wpe_authority_read_named(const char *auth, size_t n, char *host,
                                           size_t hostsz, int *port)
{
 if (wpe_authority_has_tail(auth, n))
  return -1;
 if (wpe_authority_read_from(auth, n, WPE_AUTHORITY_PORT_NONE, host, hostsz, port) != 0)
  return -1;
 if (!wpe_authority_port_is_named(*port))
  return -1;
 return 0;
}

/**
 * wpe_authority_host_is_v6 - Does this host carry brackets in a URL: is it an
 * address with a ':' in it?  @host: the host as the reader gave it.
 */
static inline int wpe_authority_host_is_v6(const char *host)
{
 return strchr(host, WPE_AUTHORITY_PORT_SEP) != NULL;
}

/**
 * wpe_authority_text - Write an endpoint's "host:port" back, brackets around an
 * IPv6 host.
 * @out, @sz: where it goes; @host: the host as the reader gave it, without
 * brackets; @port: the port, or WPE_AUTHORITY_PORT_NONE to name the host alone.
 *
 * What the user gets: the server named in a message, in the Host header of a
 * request and in the address the editor connects to is one text, so an IPv6
 * endpoint is never sent as a host the server cannot read.
 * Return: what wpe_fmt_shown says -- 0 when the name is whole in @out, 1 when
 * it did not fit and was cut and marked, WPE_FMT_FAILED when nothing was
 * written.  A caller that sends the name as a protocol line refuses the request
 * instead of sending a cut one.
 */
static inline int wpe_authority_text(char *out, size_t sz, const char *host, int port)
{
 if (wpe_authority_host_is_v6(host)) {
  if (wpe_authority_port_is_named(port))
   return wpe_fmt_shown(out, sz, WPE_AUTHORITY_FMT_V6_PORT, host, port);
  return wpe_fmt_shown(out, sz, WPE_AUTHORITY_FMT_V6, host);
 }
 if (wpe_authority_port_is_named(port))
  return wpe_fmt_shown(out, sz, WPE_AUTHORITY_FMT_NAME_PORT, host, port);
 return wpe_fmt_shown(out, sz, WPE_AUTHORITY_FMT_NAME, host);
}

#endif /* WPE_AI */

#endif /* WE_AI_AUTHORITY_H */
