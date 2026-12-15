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
 WpeNetList routes;                  /* every route of every table but the local one that is not a default route and
                                        does not go through its table's default gateway */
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
 * Return: 0, or -1 with errno ENOMEM (out of memory), E2BIG (more routes
 * than any table could list) or EIO (the system would not say).
 */
int wpe_net_facts_read(WpeNetFacts *f, int with_ipv6);

/* ---- the routing table's dump, with its seams ---------------------------------
   The editor reads the routes of every table but the local one in one netlink dump
   (RTM_GETROUTE), keeps each one that is not a default route, and leaves out a route
   that goes through the same gateway and interface as the default route of its table
   (it leads where the internet leads).  The parts below are public so a test can feed
   them messages no kernel would send. */
#define WPE_NET_DUMP_MEMORY (-1)     /* out of memory */
#define WPE_NET_DUMP_BAD    (-2)     /* a message that is malformed, an error answer, or no answer */
#define WPE_NET_DUMP_BIG    (-3)     /* more routes than a dump may hold */

typedef struct WpeNetDump WpeNetDump;

/** wpe_net_dump_new - A dump with no route in it; NULL out of memory. */
WpeNetDump *wpe_net_dump_new(void);
void wpe_net_dump_free(WpeNetDump *d);

/**
 * wpe_net_dump_feed - Take the routes out of one datagram of a dump.
 * @d: the dump; @buf, @len: what was received (every byte of it is bounds-checked: a message
 * shorter than its own header, a length that lies and a last message cut in two are errors);
 * @family: AF_INET or AF_INET6; @done: set when the dump's last message was in the datagram;
 * @changed: set when the kernel says the table changed while it was read.
 * Return: 0, or a WPE_NET_DUMP_* failure.
 */
int wpe_net_dump_feed(WpeNetDump *d, const void *buf, int len, int family, int *done, int *changed);

/** wpe_net_dump_take - Append the routes of @d that lead beside the machine (not through a default gateway). */
int wpe_net_dump_take(const WpeNetDump *d, WpeNetList *routes);

/** How a dump is sent and received: the socket in the editor, canned answers in a test. */
typedef struct {
 int (*send)(void *ctx, int family);          /* 0, or -1 */
 long (*recv)(void *ctx, void *buf, size_t n);/* the bytes of one datagram, or -1 (a datagram longer than @n is -1) */
 void *ctx;
} WpeNetDumpIo;

/**
 * wpe_net_dump_family - Read every route of @family into @routes, asking again when the table changed.
 * A dump that changed three times, an error answer and a malformed message are errors, never an
 * empty or a shorter list.
 * Return: 0, or -1 with errno ENOMEM, E2BIG or EIO.
 */
int wpe_net_dump_family(WpeNetList *routes, int family, const WpeNetDumpIo *io);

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
