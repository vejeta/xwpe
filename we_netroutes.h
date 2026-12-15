/* we_netroutes.h - what this machine's network is: its addresses, the
 * networks they sit on and every route of its main routing table.
 *
 * The sandbox's open network may reach the internet and nothing of the
 * machine or of the networks around it.  To refuse those, the editor first
 * has to know them all: an interface address says only its own network, and
 * a VPN or a bridge adds routes that no address covers.  This file reads
 * them, with the system's own interfaces (getifaddrs) and, on Linux, one
 * netlink dump of the routing table.  What to do with them (which are
 * refused, how they become route lines) is we_contain.c's.
 */
#ifndef WE_NETROUTES_H
#define WE_NETROUTES_H

#include <stddef.h>

#define WPE_NET_ADDR_BYTES 16        /* room for an IPv6 address; an IPv4 one uses the first four */

/* One network: an address, kept with its host bits cleared, and the length of its prefix. */
typedef struct {
 int family;                         /* AF_INET or AF_INET6 */
 unsigned char addr[WPE_NET_ADDR_BYTES];
 int plen;                           /* bits of the prefix: 0 to 32 or 128 */
} WpeNetPrefix;

/* A growing list of them. */
typedef struct {
 WpeNetPrefix *v;
 size_t n, cap;
} WpeNetList;

/* What the machine's network is. */
typedef struct {
 WpeNetList addrs;                   /* every address of every interface, as a prefix of its whole length */
 WpeNetList nets;                    /* the same addresses with their masks: the network each one sits on */
 WpeNetList routes;                  /* every route of the main table that is not the default one */
} WpeNetFacts;

/** wpe_net_list_add - Append a copy of @p.  Return: 0, or -1 out of memory. */
int wpe_net_list_add(WpeNetList *l, const WpeNetPrefix *p);

/** wpe_net_facts_free - Free the three lists. */
void wpe_net_facts_free(WpeNetFacts *f);

/**
 * wpe_net_facts_read - Read this machine's addresses, networks and routes.
 * @f: receives them (zero it first; free it with wpe_net_facts_free);
 * @with_ipv6: read the IPv6 ones too.
 *
 * What the user gets: the sandbox's route table is built from what the
 * machine has now, not from a list that went out of date.  A machine whose
 * routes cannot be read is an error and never a shorter list, so a network
 * that was not listed is never taken for one that is not there.
 * Return: 0, or -1 with errno ENOMEM (out of memory) or EIO (the system
 * would not say).
 */
int wpe_net_facts_read(WpeNetFacts *f, int with_ipv6);

/**
 * wpe_net_prefix_parse - Read "a.b.c.d/n" or "x::y/n" into @p (host bits cleared).
 * Return: 0, or -1 for text that is not a prefix.
 */
int wpe_net_prefix_parse(WpeNetPrefix *p, const char *text);

/**
 * wpe_net_prefix_text - Write @p as "a.b.c.d/n" or "x::y/n".
 * Return: 0, or -1 when @n bytes are too few.
 */
int wpe_net_prefix_text(const WpeNetPrefix *p, char *buf, size_t n);

/** wpe_net_prefix_covers - 1 when @outer holds every address of @inner (the same family). */
int wpe_net_prefix_covers(const WpeNetPrefix *outer, const WpeNetPrefix *inner);

/** wpe_net_prefix_overlaps - 1 when the two share an address. */
int wpe_net_prefix_overlaps(const WpeNetPrefix *a, const WpeNetPrefix *b);

#endif
