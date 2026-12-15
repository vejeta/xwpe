/* we_netroutes.c - this machine's addresses, networks and routes (we_netroutes.h). */
#define WPE_PLATFORM_WANTS_NETLINK
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <netinet/in.h>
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
#define NET_DUMP_ROWS_MAX 65536        /* routes one dump may hold: more than any table the sandbox could list */
#define NET_DUMP_FIRST  64

/** NetRequest - The one message that asks for a dump of a family's routes. */
typedef struct {
 struct nlmsghdr head;
 struct rtgenmsg family;
} NetRequest;

/** NetRow - One route of a dump with what the same-gateway rule needs. */
typedef struct {
 WpeNetPrefix prefix;
 unsigned table;
 int oif;                        /* the interface it leaves by, 0 when it names none */
 int has_gw;
 unsigned char gw[WPE_NET_ADDR_BYTES];
 int is_default;
} NetRow;

struct WpeNetDump {
 NetRow *v;
 size_t n, cap;
};

WpeNetDump *wpe_net_dump_new(void)
{
 return calloc(1, sizeof(WpeNetDump));
}

void wpe_net_dump_free(WpeNetDump *d)
{
 if (!d)
  return;
 free(d->v);
 free(d);
}

/** net_row_add - Append one row.  Return: 0, WPE_NET_DUMP_MEMORY or WPE_NET_DUMP_BIG. */
static int net_row_add(WpeNetDump *d, const NetRow *row)
{
 NetRow *bigger;
 size_t room;

 if (d->n >= NET_DUMP_ROWS_MAX)
  return WPE_NET_DUMP_BIG;
 if (d->n == d->cap) {
  room = d->cap ? d->cap * 2 : NET_DUMP_FIRST;
  bigger = realloc(d->v, room * sizeof *bigger);
  if (!bigger)
   return WPE_NET_DUMP_MEMORY;
  d->v = bigger;
  d->cap = room;
 }
 d->v[d->n++] = *row;
 return 0;
}

/**
 * net_row_attributes - Read the attributes of a route message that matter: its table, destination,
 * gateway and interface.
 * @row: receives them; @rtm: the route header; @len: the bytes after it.
 * Return: 1 when the route has a destination or is a default route, 0 when it has no usable destination.
 */
static int net_row_attributes(NetRow *row, const struct rtmsg *rtm, int len, int family)
{
 const struct rtattr *rta;
 size_t bytes = net_family_bytes(family);
 const unsigned char *dst = NULL;

 row->table = rtm->rtm_table;
 for (rta = RTM_RTA(rtm); RTA_OK(rta, len); rta = RTA_NEXT(rta, len)) {
  if (rta->rta_type == RTA_TABLE && RTA_PAYLOAD(rta) == sizeof(unsigned))
   memcpy(&row->table, RTA_DATA(rta), sizeof row->table);
  else if (rta->rta_type == RTA_OIF && RTA_PAYLOAD(rta) == sizeof(int))
   memcpy(&row->oif, RTA_DATA(rta), sizeof row->oif);
  else if (rta->rta_type == RTA_GATEWAY && RTA_PAYLOAD(rta) == bytes) {
   memcpy(row->gw, RTA_DATA(rta), bytes);
   row->has_gw = 1;
  } else if (rta->rta_type == RTA_DST && RTA_PAYLOAD(rta) == bytes)
   dst = RTA_DATA(rta);
 }
 row->is_default = rtm->rtm_dst_len == 0;
 if (row->is_default)
  return 1;
 if (!dst || rtm->rtm_dst_len > net_family_bits(family))
  return 0;
 net_prefix_make(&row->prefix, family, dst, rtm->rtm_dst_len);
 return 1;
}

/**
 * net_route_row - Record one route message of a dump.
 * @d: the dump; @nh: the message (whole inside the datagram); @family: the family dumped.
 *
 * A message too short to hold a route header is an error and is never read.  A route that is not a
 * unicast one, a cloned one, one of the local table (the machine's own addresses and broadcast, which
 * the interfaces already give) or one with no usable destination says nothing about the networks around
 * the machine.
 * Return: 0, WPE_NET_DUMP_BAD for a malformed message, WPE_NET_DUMP_MEMORY or WPE_NET_DUMP_BIG.
 */
static int net_route_row(WpeNetDump *d, const struct nlmsghdr *nh, int family)
{
 const struct rtmsg *rtm = NLMSG_DATA(nh);
 NetRow row;

 if (nh->nlmsg_len < NLMSG_LENGTH(sizeof *rtm))
  return WPE_NET_DUMP_BAD;
 if (rtm->rtm_family != family || rtm->rtm_type != RTN_UNICAST || (rtm->rtm_flags & RTM_F_CLONED))
  return 0;
 memset(&row, 0, sizeof row);
 if (!net_row_attributes(&row, rtm, (int)RTM_PAYLOAD(nh), family) || row.table == RT_TABLE_LOCAL)
  return 0;
 return net_row_add(d, &row);
}

int wpe_net_dump_feed(WpeNetDump *d, const void *buf, int len, int family, int *done, int *changed)
{
 const struct nlmsghdr *nh = buf;
 int rc;

 for (; NLMSG_OK(nh, len); nh = NLMSG_NEXT(nh, len)) {
  if (nh->nlmsg_flags & NLM_F_DUMP_INTR)
   *changed = 1;
  if (nh->nlmsg_type == NLMSG_DONE) {
   *done = 1;
   return 0;
  }
  if (nh->nlmsg_type == NLMSG_ERROR)
   return WPE_NET_DUMP_BAD;
  if (nh->nlmsg_type != RTM_NEWROUTE)
   continue;
  rc = net_route_row(d, nh, family);
  if (rc != 0)
   return rc;
 }
 return 0;
}

/**
 * net_row_follows_default - Does a default route of the same table lead where this route leads?
 * @d: the dump; @row: a route that is not a default one.
 *
 * A route through the same gateway and interface as the table's default route (a VPN's list of
 * hosts to keep outside the tunnel, OpenVPN's route to its own server) goes where the internet
 * goes, so it is not a network beside the machine.
 */
static int net_row_follows_default(const WpeNetDump *d, const NetRow *row)
{
 size_t i, bytes = net_family_bytes(row->prefix.family);

 for (i = 0; i < d->n; i++) {
  const NetRow *def = &d->v[i];

  if (def->is_default && def->table == row->table && def->oif == row->oif &&
      def->has_gw == row->has_gw && (!def->has_gw || memcmp(def->gw, row->gw, bytes) == 0))
   return 1;
 }
 return 0;
}

int wpe_net_dump_take(const WpeNetDump *d, WpeNetList *routes)
{
 size_t i;

 for (i = 0; i < d->n; i++) {
  if (d->v[i].is_default || net_row_follows_default(d, &d->v[i]))
   continue;
  if (wpe_net_list_add(routes, &d->v[i].prefix) != 0)
   return WPE_NET_DUMP_MEMORY;
 }
 return 0;
}

/**
 * net_dump_once - Ask for every route of @family and read the answer.
 * @d: receives the rows; @io: how to send and receive; @family: AF_INET or AF_INET6.
 * Return: 0 read whole, 1 the table changed while it was read, or a WPE_NET_DUMP_* failure; a
 * failed send or receive is WPE_NET_DUMP_BAD.
 */
static int net_dump_once(WpeNetDump *d, const WpeNetDumpIo *io, int family)
{
 char buf[NET_DUMP_BUF];
 long got;
 int done = 0, changed = 0, rc;

 if (io->send(io->ctx, family) != 0)
  return WPE_NET_DUMP_BAD;
 while (!done) {
  got = io->recv(io->ctx, buf, sizeof buf);
  if (got <= 0 || got > (long)sizeof buf)
   return WPE_NET_DUMP_BAD;
  rc = wpe_net_dump_feed(d, buf, (int)got, family, &done, &changed);
  if (rc != 0)
   return rc;
 }
 return changed;
}

/** net_dump_errno - The errno a failed dump leaves. */
static int net_dump_errno(int rc)
{
 if (rc == WPE_NET_DUMP_MEMORY)
  return ENOMEM;
 if (rc == WPE_NET_DUMP_BIG)
  return E2BIG;
 return EIO;
}

int wpe_net_dump_family(WpeNetList *routes, int family, const WpeNetDumpIo *io)
{
 int tries, rc = 1;
 WpeNetDump *d;

 for (tries = 0; rc == 1 && tries < NET_DUMP_TRIES; tries++) {
  d = wpe_net_dump_new();
  if (!d) {
   errno = ENOMEM;
   return -1;
  }
  rc = net_dump_once(d, io, family);
  if (rc == 0)
   rc = wpe_net_dump_take(d, routes);
  wpe_net_dump_free(d);
 }
 if (rc == 0)
  return 0;
 errno = net_dump_errno(rc == 1 ? WPE_NET_DUMP_BAD : rc);
 return -1;
}

/** net_socket_send - Send the request for a dump of @family's routes on the netlink socket in @ctx. */
static int net_socket_send(void *ctx, int family)
{
 NetRequest req;

 memset(&req, 0, sizeof req);
 req.head.nlmsg_len = NLMSG_LENGTH(sizeof req.family);
 req.head.nlmsg_type = RTM_GETROUTE;
 req.head.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
 req.head.nlmsg_seq = NET_DUMP_SEQ;
 req.family.rtgen_family = (unsigned char)family;
 return send(*(int *)ctx, &req, req.head.nlmsg_len, 0) < 0 ? -1 : 0;
}

/**
 * net_socket_recv - Receive one datagram of the dump; a datagram longer than the buffer (cut by
 * the system) is an error and never half a message.
 */
static long net_socket_recv(void *ctx, void *buf, size_t n)
{
 ssize_t got;

 do
  got = recv(*(int *)ctx, buf, n, MSG_TRUNC);
 while (got < 0 && errno == EINTR);
 if (got > (ssize_t)n)
  return -1;
 return got;
}

/**
 * net_read_family_routes - Every route of every table but the local one for @family, from netlink dumps.
 * @f: the facts; @family: AF_INET or AF_INET6.
 * Return: 0, or -1 with errno ENOMEM, E2BIG or EIO.
 */
static int net_read_family_routes(WpeNetFacts *f, int family)
{
 WpeNetDumpIo io;
 int fd, rc, saved;

 fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
 if (fd < 0) {
  errno = EIO;
  return -1;
 }
 io.send = net_socket_send;
 io.recv = net_socket_recv;
 io.ctx = &fd;
 rc = wpe_net_dump_family(&f->routes, family, &io);
 saved = errno;
 close(fd);
 errno = saved;
 return rc;
}

/** net_read_routes - Every route of the tables in the families asked for. */
static int net_read_routes(WpeNetFacts *f, int with_ipv6)
{
 if (net_read_family_routes(f, AF_INET) != 0)
  return -1;
 return with_ipv6 ? net_read_family_routes(f, AF_INET6) : 0;
}

#else /* no netlink: the routes cannot be listed, so the sandbox's network is not made */

WpeNetDump *wpe_net_dump_new(void)
{
 return NULL;
}

void wpe_net_dump_free(WpeNetDump *d)
{
 (void)d;
}

int wpe_net_dump_feed(WpeNetDump *d, const void *buf, int len, int family, int *done, int *changed)
{
 (void)d; (void)buf; (void)len; (void)family; (void)done; (void)changed;
 return WPE_NET_DUMP_BAD;
}

int wpe_net_dump_take(const WpeNetDump *d, WpeNetList *routes)
{
 (void)d; (void)routes;
 return WPE_NET_DUMP_BAD;
}

int wpe_net_dump_family(WpeNetList *routes, int family, const WpeNetDumpIo *io)
{
 (void)routes; (void)family; (void)io;
 errno = EIO;
 return -1;
}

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
