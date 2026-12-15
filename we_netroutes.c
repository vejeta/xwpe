/* we_netroutes.c - this machine's addresses, networks and routes (we_netroutes.h). */
#define WPE_PLATFORM_WANTS_NETLINK
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>

#include "we_fmt.h"
#include "we_netroutes.h"
#include "we_platform.h"

#define NET_V4_BYTES      4
#define NET_V4_BITS       32
#define NET_V6_BITS       128
#define NET_BITS_PER_BYTE 8
#define NET_LIST_FIRST    16          /* room a list starts with */
#define NET_TEXT_MAX      (INET6_ADDRSTRLEN + 5)   /* an address, "/" and up to three digits */

/** net_family_bytes - The bytes an address of @family takes (0 for a family that is not read). */
static size_t net_family_bytes(int family)
{
 if (family == AF_INET)
  return NET_V4_BYTES;
 if (family == AF_INET6)
  return WPE_NET_ADDR_BYTES;
 return 0;
}

/** net_family_bits - The bits of a whole address of @family. */
static int net_family_bits(int family)
{
 return family == AF_INET ? NET_V4_BITS : NET_V6_BITS;
}

/** net_clear_host_bits - Zero every bit of the address past its prefix, so equal networks compare equal. */
static void net_clear_host_bits(WpeNetPrefix *p)
{
 size_t bytes = net_family_bytes(p->family), i;
 int bit;

 for (i = 0; i < bytes; i++) {
  bit = (int)i * NET_BITS_PER_BYTE;
  if (bit >= p->plen)
   p->addr[i] = 0;
  else if (p->plen - bit < NET_BITS_PER_BYTE)
   p->addr[i] &= (unsigned char)(0xffu << (NET_BITS_PER_BYTE - (p->plen - bit)));
 }
}

/** net_prefix_make - A prefix of @family from @bytes and a length, host bits cleared. */
static void net_prefix_make(WpeNetPrefix *p, int family, const unsigned char *bytes, int plen)
{
 memset(p, 0, sizeof *p);
 p->family = family;
 memcpy(p->addr, bytes, net_family_bytes(family));
 p->plen = plen;
 net_clear_host_bits(p);
}

int wpe_net_list_add(WpeNetList *l, const WpeNetPrefix *p)
{
 WpeNetPrefix *bigger;
 size_t room;

 if (l->n == l->cap) {
  room = l->cap ? l->cap * 2 : NET_LIST_FIRST;
  bigger = realloc(l->v, room * sizeof *bigger);
  if (!bigger)
   return -1;
  l->v = bigger;
  l->cap = room;
 }
 l->v[l->n++] = *p;
 return 0;
}

/** net_list_free - Free one list. */
static void net_list_free(WpeNetList *l)
{
 free(l->v);
 memset(l, 0, sizeof *l);
}

void wpe_net_facts_free(WpeNetFacts *f)
{
 net_list_free(&f->addrs);
 net_list_free(&f->nets);
 net_list_free(&f->routes);
}

/** net_bits_equal - Do the first @plen bits of @a and @b agree? */
static int net_bits_equal(const unsigned char *a, const unsigned char *b, int plen)
{
 int whole = plen / NET_BITS_PER_BYTE, rest = plen % NET_BITS_PER_BYTE;

 if (memcmp(a, b, (size_t)whole) != 0)
  return 0;
 if (rest == 0)
  return 1;
 return ((a[whole] ^ b[whole]) >> (NET_BITS_PER_BYTE - rest)) == 0;
}

int wpe_net_prefix_covers(const WpeNetPrefix *outer, const WpeNetPrefix *inner)
{
 return outer->family == inner->family && outer->plen <= inner->plen &&
        net_bits_equal(outer->addr, inner->addr, outer->plen);
}

int wpe_net_prefix_overlaps(const WpeNetPrefix *a, const WpeNetPrefix *b)
{
 return wpe_net_prefix_covers(a, b) || wpe_net_prefix_covers(b, a);
}

int wpe_net_prefix_parse(WpeNetPrefix *p, const char *text)
{
 char addr[INET6_ADDRSTRLEN];
 unsigned char bytes[WPE_NET_ADDR_BYTES];
 const char *slash = strchr(text, '/');
 char *end;
 long plen;
 int family;
 size_t len;

 if (!slash)
  return -1;
 len = (size_t)(slash - text);
 if (len == 0 || len >= sizeof addr)
  return -1;
 memcpy(addr, text, len);
 addr[len] = '\0';
 family = strchr(addr, ':') ? AF_INET6 : AF_INET;
 memset(bytes, 0, sizeof bytes);
 if (inet_pton(family, addr, bytes) != 1)
  return -1;
 plen = strtol(slash + 1, &end, 10);
 if (end == slash + 1 || *end != '\0' || plen < 0 || plen > net_family_bits(family))
  return -1;
 net_prefix_make(p, family, bytes, (int)plen);
 return 0;
}

int wpe_net_prefix_text(const WpeNetPrefix *p, char *buf, size_t n)
{
 char addr[INET6_ADDRSTRLEN];

 if (!inet_ntop(p->family, p->addr, addr, sizeof addr))
  return -1;
 return wpe_fmt_whole(buf, n, "%s/%d", addr, p->plen) == WPE_FMT_OK ? 0 : -1;
}

/** net_mask_bits - The length of a netmask given as @bytes (its leading one bits). */
static int net_mask_bits(const unsigned char *bytes, size_t count)
{
 int bits = 0;
 size_t i;
 unsigned char b;

 for (i = 0; i < count; i++) {
  for (b = 0x80; b; b >>= 1) {
   if (!(bytes[i] & b))
    return bits;
   bits++;
  }
 }
 return bits;
}

/** net_sockaddr_bytes - The address bytes of a socket address of @family, or NULL. */
static const unsigned char *net_sockaddr_bytes(const struct sockaddr *sa, int family)
{
 if (!sa || sa->sa_family != family)
  return NULL;
 if (family == AF_INET)
  return (const unsigned char *)&((const struct sockaddr_in *)(const void *)sa)->sin_addr;
 return (const unsigned char *)&((const struct sockaddr_in6 *)(const void *)sa)->sin6_addr;
}

/**
 * net_take_interface - Record one interface address and the network it sits on.
 * @f: the facts; @it: the interface entry; @family: the family being read.
 * Return: 0, or -1 out of memory.
 */
static int net_take_interface(WpeNetFacts *f, const struct ifaddrs *it, int family)
{
 const unsigned char *addr = net_sockaddr_bytes(it->ifa_addr, family);
 const unsigned char *mask = net_sockaddr_bytes(it->ifa_netmask, family);
 WpeNetPrefix p;

 if (!addr)
  return 0;
 net_prefix_make(&p, family, addr, net_family_bits(family));
 if (wpe_net_list_add(&f->addrs, &p) != 0)
  return -1;
 if (!mask)
  return 0;
 net_prefix_make(&p, family, addr, net_mask_bits(mask, net_family_bytes(family)));
 return wpe_net_list_add(&f->nets, &p);
}

/**
 * net_read_interfaces - Every address of every interface, in the families asked for.
 * Return: 0, or -1 with errno ENOMEM or EIO.
 */
static int net_read_interfaces(WpeNetFacts *f, int with_ipv6)
{
 struct ifaddrs *list, *it;
 int rc = 0;

 if (getifaddrs(&list) != 0) {
  errno = EIO;
  return -1;
 }
 for (it = list; it && rc == 0; it = it->ifa_next) {
  if (!it->ifa_addr)
   continue;
  if (it->ifa_addr->sa_family == AF_INET)
   rc = net_take_interface(f, it, AF_INET);
  else if (it->ifa_addr->sa_family == AF_INET6 && with_ipv6)
   rc = net_take_interface(f, it, AF_INET6);
 }
 freeifaddrs(list);
 if (rc != 0)
  errno = ENOMEM;
 return rc;
}

#if WPE_HAS_NETLINK_ROUTES

#define NET_DUMP_BUF    32768          /* what the kernel recommends a dump's reader holds */
#define NET_DUMP_TRIES  3              /* a dump the kernel says changed under it is read again */
#define NET_DUMP_SEQ    1

/** NetRequest - The one message that asks for a dump of a family's routes. */
typedef struct {
 struct nlmsghdr head;
 struct rtgenmsg family;
} NetRequest;

/**
 * net_route_take - Record one route of a dump when it is a route to a network of the main table.
 * @f: the facts; @nh: the message; @family: the family dumped.
 *
 * The default route and a route of another table (policy routing, the local table)
 * say nothing about which networks lie beside the machine; a cloned or special route
 * is no network of its own.
 * Return: 0, or -1 out of memory.
 */
static int net_route_take(WpeNetFacts *f, const struct nlmsghdr *nh, int family)
{
 const struct rtmsg *rtm = NLMSG_DATA(nh);
 const struct rtattr *rta;
 const unsigned char *dst = NULL;
 unsigned table = rtm->rtm_table;
 int len = (int)RTM_PAYLOAD(nh);
 WpeNetPrefix p;

 if (rtm->rtm_family != family || rtm->rtm_type != RTN_UNICAST || (rtm->rtm_flags & RTM_F_CLONED) ||
     rtm->rtm_dst_len == 0)
  return 0;
 for (rta = RTM_RTA(rtm); RTA_OK(rta, len); rta = RTA_NEXT(rta, len)) {
  if (rta->rta_type == RTA_TABLE && RTA_PAYLOAD(rta) == sizeof(unsigned))
   memcpy(&table, RTA_DATA(rta), sizeof table);
  else if (rta->rta_type == RTA_DST && RTA_PAYLOAD(rta) == net_family_bytes(family))
   dst = RTA_DATA(rta);
 }
 if (table != RT_TABLE_MAIN || !dst || rtm->rtm_dst_len > net_family_bits(family))
  return 0;
 net_prefix_make(&p, family, dst, rtm->rtm_dst_len);
 return wpe_net_list_add(&f->routes, &p);
}

/**
 * net_dump_messages - Take the routes out of one received buffer of a dump.
 * @f: the facts; @buf, @len: what was received; @family: the family dumped;
 * @done: set when the dump's last message was in the buffer; @changed: set
 * when the kernel says the table changed while it was read.
 * Return: 0, -1 out of memory, or -2 when the kernel answered with an error.
 */
static int net_dump_messages(WpeNetFacts *f, const void *buf, int len, int family, int *done, int *changed)
{
 const struct nlmsghdr *nh = buf;

 for (; NLMSG_OK(nh, (unsigned)len); nh = NLMSG_NEXT(nh, len)) {
  if (nh->nlmsg_flags & NLM_F_DUMP_INTR)
   *changed = 1;
  if (nh->nlmsg_type == NLMSG_DONE) {
   *done = 1;
   return 0;
  }
  if (nh->nlmsg_type == NLMSG_ERROR)
   return -2;
  if (nh->nlmsg_type == RTM_NEWROUTE && net_route_take(f, nh, family) != 0)
   return -1;
 }
 return 0;
}

/**
 * net_dump_once - Ask the kernel for every route of @family and read the answer.
 * @f: the facts; @fd: the netlink socket; @family: AF_INET or AF_INET6.
 * Return: 0 read whole, 1 changed while read (ask again), -1 out of memory, -2 the system would not say.
 */
static int net_dump_once(WpeNetFacts *f, int fd, int family)
{
 NetRequest req;
 char buf[NET_DUMP_BUF];
 ssize_t got;
 int done = 0, changed = 0, rc;

 memset(&req, 0, sizeof req);
 req.head.nlmsg_len = NLMSG_LENGTH(sizeof req.family);
 req.head.nlmsg_type = RTM_GETROUTE;
 req.head.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
 req.head.nlmsg_seq = NET_DUMP_SEQ;
 req.family.rtgen_family = (unsigned char)family;
 if (send(fd, &req, req.head.nlmsg_len, 0) < 0)
  return -2;
 while (!done) {
  got = recv(fd, buf, sizeof buf, 0);
  if (got < 0 && errno == EINTR)
   continue;
  if (got <= 0)
   return -2;
  rc = net_dump_messages(f, buf, (int)got, family, &done, &changed);
  if (rc != 0)
   return rc;
 }
 return changed;
}

/**
 * net_read_family_routes - Every route of the main table for @family, from one netlink dump.
 * @f: the facts; @family: AF_INET or AF_INET6.
 * Return: 0, or -1 with errno ENOMEM or EIO.
 */
static int net_read_family_routes(WpeNetFacts *f, int family)
{
 size_t before = f->routes.n;
 int fd, rc = 1, tries;

 fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
 if (fd < 0) {
  errno = EIO;
  return -1;
 }
 for (tries = 0; rc == 1 && tries < NET_DUMP_TRIES; tries++) {
  f->routes.n = before;
  rc = net_dump_once(f, fd, family);
 }
 close(fd);
 if (rc == 0)
  return 0;
 errno = rc == -1 ? ENOMEM : EIO;
 return -1;
}

/** net_read_routes - Every route of the main table in the families asked for. */
static int net_read_routes(WpeNetFacts *f, int with_ipv6)
{
 if (net_read_family_routes(f, AF_INET) != 0)
  return -1;
 return with_ipv6 ? net_read_family_routes(f, AF_INET6) : 0;
}

#else /* no netlink: the routes cannot be listed, so the sandbox's network is not made */

static int net_read_routes(WpeNetFacts *f, int with_ipv6)
{
 (void)f;
 (void)with_ipv6;
 errno = EIO;
 return -1;
}

#endif

int wpe_net_facts_read(WpeNetFacts *f, int with_ipv6)
{
 if (net_read_interfaces(f, with_ipv6) != 0 || net_read_routes(f, with_ipv6) != 0) {
  int saved = errno;

  wpe_net_facts_free(f);
  errno = saved;
  return -1;
 }
 return 0;
}
