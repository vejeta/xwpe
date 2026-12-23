/* test_wlsock.c -- unit test for the owner of reading the Wayland socket
 * (we_wlsock.c).  Links we_wlsock.c and the loop's file (we_fdloop.c); the
 * compositor is a socket pair this file writes wire messages into, so no
 * display is needed and the test always runs where Wayland is built.
 *
 * What the user would see go wrong if a rule broke: the editor closed by the
 * compositor while it worked on a big file with the mouse moving, typed keys
 * that vanish uncounted when the compositor ends, an editor that stands still
 * or spins after the compositor ended in the middle of a message, a keymap
 * that never arrives.
 *
 * The rows (W1 .. W10), each with and without the reader thread where the
 * rule holds for both:
 *   W1  a read returns at once beside a reader that waits for bytes
 *   W1b a read that brings only an event of another queue returns at once
 *       and leaves it queued
 *   W2  20000 events sent while the main thread is away are all taken from
 *       the socket and delivered in order
 *   W3a events, then a shutdown: all delivered, then the end
 *   W3b events, then a close with our requests unread: all delivered, then
 *       the end
 *   W3c an event and half a message, then a close: delivered, then the end
 *       within two turns
 *   W3d more than 4096 bytes of events, then a close: all delivered
 *   W4  a protocol error keeps its interface and code
 *   W5  a descriptor sent with the bytes (the keymap) arrives
 *   W6  at a small bound the sender is refused and the main thread's own
 *       read still works; after a take everything arrives
 *   W6b the bound released three times, then a flood: the reader still runs
 *   W7  an event of another queue read after the take wakes the wait
 *   W7b an event waiting in the default queue makes the read say "deliver"
 *   W8  the thread blocks all signals but the six faults; the caller's mask
 *       is back
 *   W9  stop in a flood, at the bound, after the end; twice; start again;
 *       no descriptor left and no slot in the loop's table
 *   W10 a start that fails, and a thread that ends by itself, leave the
 *       socket as the descriptor to read and to wait on
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <wayland-client.h>

#include "../we_wlsock.h"
#include "../we_fdloop.h"
#include "test_watchdog.h"

/* The owner of children makes a descriptor private; the unit has the same
   two fcntl calls, so the owner under test links alone. */
int wpe_child_fd_private(int fd)
{
	int fl = fcntl(fd, F_GETFL, 0);

	if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0)
		return -1;
	return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

#define EVENT_BYTES 24            /* one registry event on the wire */
#define FLOOD 20000
#define SMALL_BOUND 100
#define UNREAD_REQUESTS 4
#define BOUND_EVENTS 5           /* 120 bytes: past the small bound */
#define DEFAULT_BOUND (4L * 1024L * 1024L)
#define ROW_SECONDS 20
#define WAIT_TURNS 6000           /* of one millisecond */
#define STALL_MS 2000
#define SHORT_STALL_MS 20
#define DRAIN_TURNS 20000
#define HALF_MESSAGE_BYTES 10
#define KEYMAP_TEXT "KEYMAP"

static int fails;
static struct wl_display *d;
static struct wl_registry *reg;
static int srv, cli;
static long globals, misordered, refused;
static uint32_t next_name;
static int stall_ms = STALL_MS;

static void chk(int ok, const char *what)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		fails++;
	}
}

static void nap(void)
{
	struct timespec ts = { 0, 1000000L };

	nanosleep(&ts, NULL);
}

#define WAIT_FOR(cond) do { int k_; \
	for (k_ = 0; k_ < WAIT_TURNS && !(cond); k_++) nap(); } while (0)

/* ---- the fake compositor ---- */

static void on_global(void *data, struct wl_registry *r, uint32_t name,
                      const char *iface, uint32_t version)
{
	(void)data; (void)r; (void)iface; (void)version;
	if (name != next_name)
		misordered++;
	next_name = name + 1;
	globals++;
}

static void on_remove(void *data, struct wl_registry *r, uint32_t name)
{
	(void)data; (void)r; (void)name;
}

static const struct wl_registry_listener registry_listener = { on_global, on_remove };

static void fresh(void)
{
	int sv[2];

	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
		printf("FAIL: socketpair\n");
		exit(1);
	}
	cli = sv[0];
	srv = sv[1];
	fcntl(srv, F_SETFL, fcntl(srv, F_GETFL, 0) | O_NONBLOCK);
	d = wl_display_connect_to_fd(cli);
	reg = wl_display_get_registry(d);
	wl_registry_add_listener(reg, &registry_listener, NULL);
	wl_display_flush(d);
	globals = misordered = refused = 0;
	next_name = 0;
	stall_ms = STALL_MS;
}

static void finish(void)
{
	wl_registry_destroy(reg);
	wl_display_disconnect(d);
	if (srv >= 0)
		close(srv);
	d = NULL;
}

/* Write all of a message to the compositor's end, waiting stall_ms at most
   for room; -1 when the socket stayed full (the sender is refused). */
static int send_all(const void *p, size_t n)
{
	const char *c = p;

	while (n > 0) {
		ssize_t w = send(srv, c, n, MSG_NOSIGNAL);
		struct pollfd pf = { srv, POLLOUT, 0 };

		if (w > 0) {
			c += w;
			n -= (size_t)w;
		} else if (w < 0 && errno == EAGAIN) {
			refused++;
			if (poll(&pf, 1, stall_ms) <= 0)
				return -1;
		} else {
			return -1;
		}
	}
	return 0;
}

/* wl_registry.global to object @obj, with the name @name. */
static int send_global_to(uint32_t obj, uint32_t name)
{
	uint32_t m[6] = { obj, (EVENT_BYTES << 16) | 0u, name, 2, 0, 1 };

	memcpy(&m[4], "x\0\0\0", 4);
	return send_all(m, sizeof m);
}

/* Send @n events named @first ..; returns how many went. */
static long flood(long n, uint32_t first)
{
	long i;

	for (i = 0; i < n; i++)
		if (send_global_to(2, first + (uint32_t)i) != 0)
			break;
	return i;
}

/* wl_display.error: object 2 (the registry), code 7. */
static void send_error(void)
{
	uint32_t m[6] = { 1, (EVENT_BYTES << 16) | 0u, 2, 7, 2, 0 };

	memcpy(&m[5], "e\0\0\0", 4);
	send_all(m, sizeof m);
}

/* Requests of ours the compositor never reads: a close then ends in a reset. */
static void leave_requests_unread(void)
{
	struct wl_callback *cb[UNREAD_REQUESTS];
	int i;

	for (i = 0; i < UNREAD_REQUESTS; i++)
		cb[i] = wl_display_sync(d);
	wl_display_flush(d);
	for (i = 0; i < UNREAD_REQUESTS; i++)
		wl_callback_destroy(cb[i]);
}

/* Take, deliver, read, until the owner says the end; the turns it took, or
   -1 when it never said so.  What the read brought is delivered at the end. */
static int drain_to_end(void)
{
	int i;

	for (i = 0; i < DRAIN_TURNS; i++) {
		int rc;

		wpe_wlsock_take();
		if (wl_display_dispatch_pending(d) < 0)
			return i + 1;   /* a protocol error: the caller does not read on */
		rc = wpe_wlsock_read(d);
		if (rc == WPE_WLSOCK_READ_BROKEN) {
			wl_display_dispatch_pending(d);
			return i + 1;
		}
	}
	return -1;
}

static int deliver_pending(void)
{
	wpe_wlsock_take();
	return wl_display_dispatch_pending(d);
}

/* The reader's thread, or none. */
static int begin(int threaded)
{
	if (!threaded)
		return 0;
	return wpe_wlsock_start(d);
}

static void end(int threaded)
{
	if (threaded)
		wpe_wlsock_stop();
}

/* Nothing waits in the socket: the reader has taken what was sent.  Its own
   count is only a floor (one read can bring more than the look saw), so rows
   wait on the socket itself. */
static int socket_empty(void)
{
	int pending = 0;

	return ioctl(cli, FIONREAD, &pending) == 0 && pending == 0;
}

/* With the reader, wait until it has taken everything sent and its read is
   over: a close that lands while it reads can cost that one read (libwayland
   has no call that closes the window), and a row must not depend on the race.
   The socket is empty before the read returns, since the read looks once more
   for bytes.  libwayland holds the display's lock for the whole read, so a
   call that takes the lock comes back only after it. */
static void settle(int threaded)
{
	if (!threaded)
		return;
	WAIT_FOR(socket_empty());
	wl_display_get_error(d);
}

/* ---- rows ---- */

static long second_seen;

static void on_global_second(void *data, struct wl_registry *r, uint32_t name,
                             const char *iface, uint32_t version)
{
	(void)data; (void)r; (void)name; (void)iface; (void)version;
	second_seen++;
}

static const struct wl_registry_listener second_listener = { on_global_second, on_remove };

static void test_w1_a_read_returns_at_once(void)
{
	struct timespec t0, t1;
	long ms;
	int rc;

	fresh();
	chk(wpe_wlsock_start(d) == 0, "W1 the reader starts");
	send_global_to(2, 0);
	WAIT_FOR(wpe_wlsock_total() >= EVENT_BYTES);
	deliver_pending();
	chk(globals == 1, "W1 the reader took the event and it is delivered");
	test_watchdog_arm("W1 a read beside a reader that waits for bytes", 5);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	rc = wpe_wlsock_read(d);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	test_watchdog_disarm();
	ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
	chk(rc == WPE_WLSOCK_READ_OK, "W1 the read has nothing to do");
	chk(ms < 500, "W1 the read returned at once");
	wpe_wlsock_stop();
	finish();
}

/* A read that brings only an event of another queue (the frame owner's
   configure that comes alone) returns at once and leaves the event queued; the
   owner delivers it when it chooses.  With libwayland's own dispatch loop in
   its place the read polls for an event of the default queue that never comes,
   and the editor never answers the configure nor serves its end request. */
static void test_w1b_a_lone_event_of_another_queue(int threaded)
{
	struct wl_event_queue *q;
	struct wl_registry *lone;

	fresh();
	q = wl_display_create_queue(d);
	lone = wl_display_get_registry(d);
	wl_proxy_set_queue((struct wl_proxy *)lone, q);
	wl_registry_add_listener(lone, &second_listener, NULL);
	wl_display_flush(d);
	second_seen = 0;
	chk(begin(threaded) == 0, "W1b start");
	send_global_to(wl_proxy_get_id((struct wl_proxy *)lone), 0);
	test_watchdog_arm("W1b the read (it blocked in libwayland waiting for an "
	                  "event of the default queue)", 5);
	if (threaded)
		WAIT_FOR(socket_empty());
	else
		chk(wpe_wlsock_read(d) == WPE_WLSOCK_READ_OK, "W1b the read works");
	wl_display_dispatch_pending(d);
	test_watchdog_disarm();
	chk(second_seen == 0, "W1b the read left the event queued");
	wl_display_dispatch_queue_pending(d, q);
	chk(second_seen == 1, "W1b the event is delivered when its owner chooses");
	end(threaded);
	wl_registry_destroy(lone);
	wl_event_queue_destroy(q);
	finish();
}

static void test_w2_a_flood_while_away(void)
{
	long sent;

	fresh();
	chk(wpe_wlsock_start(d) == 0, "W2 the reader starts");
	sent = flood(FLOOD, 0);
	chk(sent == FLOOD, "W2 the compositor was never refused for good");
	WAIT_FOR(socket_empty());
	deliver_pending();
	chk(globals == FLOOD, "W2 all 20000 events are delivered");
	chk(misordered == 0, "W2 in the order they were sent");
	wpe_wlsock_stop();
	finish();
}

static void test_w3a_events_then_shutdown(int threaded)
{
	fresh();
	chk(begin(threaded) == 0, "W3a start");
	flood(5, 0);
	shutdown(srv, SHUT_RDWR);
	chk(drain_to_end() > 0, "W3a the end is told");
	chk(globals == 5, threaded ? "W3a all 5 delivered (reader)" : "W3a all 5 delivered");
	end(threaded);
	finish();
}

static void test_w3b_events_then_close_with_requests_unread(int threaded)
{
	fresh();
	leave_requests_unread();
	chk(begin(threaded) == 0, "W3b start");
	flood(5, 0);
	settle(threaded);
	close(srv);
	srv = -1;
	chk(drain_to_end() > 0, "W3b the end is told");
	chk(globals == 5, threaded ? "W3b all 5 delivered (reader)" : "W3b all 5 delivered");
	end(threaded);
	finish();
}

static void test_w3c_half_a_message_then_close(int threaded)
{
	uint32_t m[6] = { 2, (EVENT_BYTES << 16) | 0u, 0, 2, 0, 1 };
	int turns;

	fresh();
	chk(begin(threaded) == 0, "W3c start");
	memcpy(&m[4], "x\0\0\0", 4);
	send_all(m, sizeof m);
	m[2] = 1;
	send_all(m, HALF_MESSAGE_BYTES);
	shutdown(srv, SHUT_RDWR);
	test_watchdog_arm("W3c the end of a half message was never told", 10);
	turns = drain_to_end();
	test_watchdog_disarm();
	chk(globals == 1, "W3c the whole event is delivered");
	chk(turns > 0 && turns <= 3, "W3c the end is told within 3 turns");
	end(threaded);
	finish();
}

static void test_w3d_more_than_one_read_then_close(int threaded)
{
	long sent;

	fresh();
	stall_ms = SHORT_STALL_MS;
	leave_requests_unread();
	chk(begin(threaded) == 0, "W3d start");
	sent = flood(400, 0);
	chk(sent * EVENT_BYTES > 4096, "W3d more than one read of events was sent");
	settle(threaded);
	close(srv);
	srv = -1;
	chk(drain_to_end() > 0, "W3d the end is told");
	chk(globals == sent, threaded ? "W3d every event sent is delivered (reader)" : "W3d every event sent is delivered");
	chk(misordered == 0, "W3d in order");
	end(threaded);
	finish();
}

static void test_w4_a_protocol_error_keeps_its_code(int threaded)
{
	const struct wl_interface *iface = NULL;
	uint32_t id = 0, code;

	fresh();
	chk(begin(threaded) == 0, "W4 start");
	flood(2, 0);
	send_error();
	shutdown(srv, SHUT_RDWR);
	if (threaded)
		WAIT_FOR(socket_empty());
	chk(drain_to_end() > 0, "W4 the end is told");
	chk(wl_display_get_error(d) == EPROTO, "W4 the error is a protocol error");
	code = wl_display_get_protocol_error(d, &iface, &id);
	chk(code == 7 && id == 2 && iface && strcmp(iface->name, "wl_registry") == 0,
	    "W4 the interface and the code are kept");
	end(threaded);
	finish();
}

static char keymap_text[16];
static int keymap_seen;

static void on_keymap(void *data, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size)
{
	ssize_t n;

	(void)data; (void)k; (void)fmt; (void)size;
	n = read(fd, keymap_text, sizeof keymap_text - 1);
	if (n > 0)
		keymap_text[n] = 0;
	keymap_seen++;
	close(fd);
}

static const struct wl_keyboard_listener keyboard_listener = { .keymap = on_keymap };

static void send_keymap(uint32_t obj)
{
	uint32_t m[4] = { obj, (16u << 16) | 0u, 1, 8 };
	int p[2];
	char ctl[CMSG_SPACE(sizeof(int))];
	struct iovec iov = { m, sizeof m };
	struct msghdr mh;
	struct cmsghdr *c;

	if (pipe(p) != 0)
		return;
	if (write(p[1], KEYMAP_TEXT, strlen(KEYMAP_TEXT)) < 0)
		return;
	close(p[1]);
	memset(&mh, 0, sizeof mh);
	memset(ctl, 0, sizeof ctl);
	mh.msg_iov = &iov;
	mh.msg_iovlen = 1;
	mh.msg_control = ctl;
	mh.msg_controllen = sizeof ctl;
	c = CMSG_FIRSTHDR(&mh);
	c->cmsg_level = SOL_SOCKET;
	c->cmsg_type = SCM_RIGHTS;
	c->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(c), &p[0], sizeof(int));
	if (sendmsg(srv, &mh, MSG_NOSIGNAL) < 0)
		refused++;
	close(p[0]);
}

static void test_w5_a_descriptor_sent_with_the_bytes(int threaded)
{
	struct wl_seat *seat;
	struct wl_keyboard *kb;

	fresh();
	seat = wl_registry_bind(reg, 1, &wl_seat_interface, 5);
	kb = wl_seat_get_keyboard(seat);
	wl_keyboard_add_listener(kb, &keyboard_listener, NULL);
	wl_display_flush(d);
	keymap_seen = 0;
	keymap_text[0] = 0;
	chk(begin(threaded) == 0, "W5 start");
	send_keymap(wl_proxy_get_id((struct wl_proxy *)kb));
	if (threaded)
		WAIT_FOR(wpe_wlsock_total() >= 16);
	else
		wpe_wlsock_read(d);
	deliver_pending();
	chk(keymap_seen == 1, "W5 the keymap event arrives");
	chk(strcmp(keymap_text, KEYMAP_TEXT) == 0, "W5 its descriptor can be read");
	end(threaded);
	wl_keyboard_destroy(kb);
	wl_seat_destroy(seat);
	finish();
}

static void test_w6_the_bound(void)
{
	long sent, before;

	fresh();
	stall_ms = SHORT_STALL_MS;
	wpe_wlsock_test_bound(SMALL_BOUND);
	chk(wpe_wlsock_start(d) == 0, "W6 the reader starts");
	sent = flood(BOUND_EVENTS, 0);                 /* the reader parks after this */
	WAIT_FOR(wpe_wlsock_total() >= SMALL_BOUND);
	sent += flood(FLOOD - sent, (uint32_t)sent);
	chk(sent < FLOOD, "W6 at the bound the sender is refused");
	test_watchdog_arm("W6 the main thread's read beside a reader parked at the bound", 5);
	wl_display_dispatch_pending(d);   /* what the reader queued; no take, so it stays parked */
	before = globals;
	chk(wpe_wlsock_read(d) == WPE_WLSOCK_READ_OK, "W6 the main thread's own read works");
	test_watchdog_disarm();
	wl_display_dispatch_pending(d);
	chk(globals > before, "W6 the read brought events");
	{
		int turn;

		for (turn = 0; turn < DRAIN_TURNS && (globals < FLOOD || sent < FLOOD); turn++) {
			if (sent < FLOOD)
				sent += flood(FLOOD - sent, (uint32_t)sent);
			deliver_pending();
			wpe_wlsock_read(d);
		}
	}
	wl_display_dispatch_pending(d);
	chk(sent == FLOOD, "W6 after a take everything is sent");
	chk(globals == FLOOD, "W6 and everything arrives");
	chk(misordered == 0, "W6 in order");
	wpe_wlsock_stop();
	wpe_wlsock_test_bound(DEFAULT_BOUND);
	finish();
}

static void test_w6b_released_three_times_then_a_flood(void)
{
	long sent;

	fresh();
	wpe_wlsock_test_bound(SMALL_BOUND);
	chk(wpe_wlsock_start(d) == 0, "W6b the reader starts");
	flood(5, 0);
	WAIT_FOR(wpe_wlsock_total() >= 5 * EVENT_BYTES);
	deliver_pending();
	wpe_wlsock_take();
	wpe_wlsock_take();
	wpe_wlsock_test_bound(DEFAULT_BOUND);
	sent = flood(FLOOD, 5);
	chk(sent == FLOOD, "W6b the reader still takes a flood after three takes");
	WAIT_FOR(socket_empty());
	deliver_pending();
	chk(globals == FLOOD + 5, "W6b everything is delivered");
	wpe_wlsock_stop();
	finish();
}

/* ---- W7: the wait wakes for an event of another queue ---- */

static struct wl_registry *reg2;
static struct wl_event_queue *queue2;
static long total_at_send;

/* A listener of the default queue that makes the compositor send an event of
   the second queue, and waits until the reader has queued it. */
static void on_global_cause(void *data, struct wl_registry *r, uint32_t name,
                            const char *iface, uint32_t version)
{
	(void)data; (void)r; (void)name; (void)iface; (void)version;
	send_global_to(wl_proxy_get_id((struct wl_proxy *)reg2), 0);
	WAIT_FOR(wpe_wlsock_total() >= total_at_send + EVENT_BYTES);
}

static const struct wl_registry_listener cause_listener = { on_global_cause, on_remove };

static void test_w7_an_event_of_another_queue_wakes_the_wait(void)
{
	struct pollfd pf;

	fresh();
	wl_registry_destroy(reg);
	reg = wl_display_get_registry(d);                  /* id 3: the cause */
	wl_registry_add_listener(reg, &cause_listener, NULL);
	reg2 = wl_display_get_registry(d);                 /* id 4: the other queue */
	queue2 = wl_display_create_queue(d);
	wl_proxy_set_queue((struct wl_proxy *)reg2, queue2);
	wl_registry_add_listener(reg2, &second_listener, NULL);
	wl_display_flush(d);
	second_seen = 0;
	chk(wpe_wlsock_start(d) == 0, "W7 the reader starts");
	send_global_to(wl_proxy_get_id((struct wl_proxy *)reg), 0);
	WAIT_FOR(wpe_wlsock_total() >= EVENT_BYTES);
	total_at_send = wpe_wlsock_total();
	wpe_wlsock_take();
	wl_display_dispatch_pending(d);
	pf.fd = wpe_wlsock_wait_fd(d);
	pf.events = POLLIN;
	chk(poll(&pf, 1, 0) == 1, "W7 the wait wakes for an event read during the delivery");
	wl_display_dispatch_queue_pending(d, queue2);
	chk(second_seen == 1, "W7 the event is in its own queue");
	wpe_wlsock_stop();
	wl_registry_destroy(reg2);
	wl_event_queue_destroy(queue2);
	finish();
}

static void test_w7b_an_event_waiting_means_deliver_first(void)
{
	fresh();
	chk(wpe_wlsock_start(d) == 0, "W7b the reader starts");
	send_global_to(2, 0);
	WAIT_FOR(wpe_wlsock_total() >= EVENT_BYTES);
	chk(wpe_wlsock_read(d) == WPE_WLSOCK_READ_DELIVER,
	    "W7b a read with an event waiting says: deliver first");
	deliver_pending();
	chk(globals == 1, "W7b the event is delivered");
	chk(wpe_wlsock_read(d) == WPE_WLSOCK_READ_OK, "W7b and the read works again");
	wpe_wlsock_stop();
	finish();
}

/* ---- W8: the thread's signal mask ---- */

/* The mask the reader thread runs under, read from the system, or 0 when the
   system shows none (no /proc). */
static int reader_blocked_mask(unsigned long long *mask)
{
	DIR *dir = opendir("/proc/self/task");
	struct dirent *e;
	int found = 0;

	if (!dir)
		return 0;
	while (!found && (e = readdir(dir)) != NULL) {
		char path[320], comm[64] = "", line[256];
		FILE *f;

		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "/proc/self/task/%s/comm", e->d_name);
		f = fopen(path, "r");
		if (!f)
			continue;
		if (fgets(comm, sizeof comm, f) == NULL)
			comm[0] = 0;
		fclose(f);
		comm[strcspn(comm, "\n")] = 0;
		if (strcmp(comm, "wl-reader") != 0)
			continue;
		snprintf(path, sizeof path, "/proc/self/task/%s/status", e->d_name);
		f = fopen(path, "r");
		while (f && fgets(line, sizeof line, f))
			if (strncmp(line, "SigBlk:", 7) == 0) {
				*mask = strtoull(line + 7, NULL, 16);
				found = 1;
			}
		if (f)
			fclose(f);
	}
	closedir(dir);
	return found;
}

static int blocked(unsigned long long mask, int sig)
{
	return (mask >> (sig - 1)) & 1ULL;
}

static void test_w8_the_mask(void)
{
	static const int kept[] = { SIGHUP, SIGINT, SIGTERM, SIGCHLD, SIGUSR1, SIGUSR2, SIGPIPE };
	static const int open_[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP };
	sigset_t before, after, one;
	unsigned long long mask = 0;
	size_t i;
	int sig, same = 1;

	fresh();
	sigemptyset(&one);
	sigaddset(&one, SIGUSR2);
	pthread_sigmask(SIG_BLOCK, &one, NULL);
	pthread_sigmask(SIG_SETMASK, NULL, &before);
	/* The reader of the row before is joined, but the system can still list
	   it for a moment, with every signal blocked: its mask is not the one
	   this row judges. */
	WAIT_FOR(!reader_blocked_mask(&mask));
	chk(wpe_wlsock_start(d) == 0, "W8 the reader starts");
	pthread_sigmask(SIG_SETMASK, NULL, &after);
	for (sig = 1; sig < NSIG; sig++)
		if (sigismember(&before, sig) != sigismember(&after, sig))
			same = 0;
	chk(same, "W8 the caller's mask is back");
	WAIT_FOR(reader_blocked_mask(&mask));   /* the thread names itself first */
	if (!reader_blocked_mask(&mask)) {
		printf("SKIP: W8 the system does not show the thread's mask\n");
	} else {
		for (i = 0; i < sizeof kept / sizeof kept[0]; i++)
			chk(blocked(mask, kept[i]), "W8 a signal of the editor stays off the reader");
		for (i = 0; i < sizeof open_ / sizeof open_[0]; i++)
			chk(!blocked(mask, open_[i]), "W8 a fault is left open");
	}
	wpe_wlsock_stop();
	pthread_sigmask(SIG_UNBLOCK, &one, NULL);
	finish();
}

/* ---- W9: stop ---- */

static int slot_hits;

static void slot_cb(int fd, void *data)
{
	char b;

	(void)data;
	if (read(fd, &b, 1) < 0)
		return;
	slot_hits++;
}

static int open_fds(void)
{
	DIR *dir = opendir("/proc/self/fd");
	int n = 0;

	if (!dir)
		return -1;
	while (readdir(dir) != NULL)
		n++;
	closedir(dir);
	return n;
}

static void test_w9_stop(void)
{
	int n0, n1, wait_fd, p[2];

	fresh();
	n0 = open_fds();
	test_watchdog_arm("W9 stop (the reader never left)", 10);
	chk(wpe_wlsock_start(d) == 0, "W9 start");
	flood(5000, 0);
	wpe_wlsock_stop();
	wpe_wlsock_test_bound(SMALL_BOUND);
	chk(wpe_wlsock_start(d) == 0, "W9 start at a small bound");
	stall_ms = SHORT_STALL_MS;
	flood(100, 0);
	WAIT_FOR(wpe_wlsock_total() > 0);
	wpe_wlsock_stop();
	wpe_wlsock_test_bound(DEFAULT_BOUND);
	chk(wpe_wlsock_start(d) == 0, "W9 start again");
	wait_fd = wpe_wlsock_wait_fd(d);
	wpe_fd_add(wait_fd, POLLIN, slot_cb, NULL);
	shutdown(srv, SHUT_RDWR);
	{
		struct pollfd pf = { wait_fd, POLLIN, 0 };

		WAIT_FOR(poll(&pf, 1, 0) == 1);
	}
	wpe_wlsock_stop();
	wpe_wlsock_stop();
	chk(wpe_wlsock_start(d) == 0, "W9 start after the end");
	wpe_wlsock_stop();
	test_watchdog_disarm();
	n1 = open_fds();
	chk(n0 == n1, "W9 no descriptor is left");
	if (pipe(p) == 0) {
		dup2(p[0], wait_fd);
		slot_hits = 0;
		if (write(p[1], "x", 1) == 1)
			wpe_fd_poll(0);
		chk(slot_hits == 0, "W9 the loop has no slot for the closed wake pipe");
		close(p[0]);
		close(p[1]);
		wpe_fd_del(wait_fd);
		close(wait_fd);
	}
	finish();
}

/* ---- W10: no thread ---- */

static int highest_fd(void)
{
	DIR *dir = opendir("/proc/self/fd");
	struct dirent *e;
	int top = 0;

	if (!dir)
		return -1;
	while ((e = readdir(dir)) != NULL)
		if (e->d_name[0] != '.' && atoi(e->d_name) > top)
			top = atoi(e->d_name);
	closedir(dir);
	return top;
}

static void test_w10_no_thread(void)
{
	struct rlimit lim, saved;
	int top, rc, spare, fill[64], nfill = 0;

	fresh();
	top = highest_fd();
	getrlimit(RLIMIT_NOFILE, &saved);
	lim = saved;
	lim.rlim_cur = (rlim_t)top + 1;
	setrlimit(RLIMIT_NOFILE, &lim);
	while (nfill < 64 && (fill[nfill] = open("/dev/null", O_RDONLY)) >= 0)
		nfill++;
	rc = wpe_wlsock_start(d);
	while (nfill > 0)
		close(fill[--nfill]);
	setrlimit(RLIMIT_NOFILE, &saved);
	chk(rc == -1, "W10 a start that cannot make its pipes is refused");
	chk(wpe_wlsock_wait_fd(d) == cli, "W10 the wait descriptor is the socket's");
	send_global_to(2, 0);
	chk(wpe_wlsock_read(d) == WPE_WLSOCK_READ_OK, "W10 the main thread reads alone");
	wl_display_dispatch_pending(d);
	chk(globals == 1, "W10 and delivers");
	finish();

	fresh();
	wpe_wlsock_test_bound(1);
	chk(wpe_wlsock_start(d) == 0, "W10 the reader starts");
	chk(wpe_wlsock_wait_fd(d) != cli, "W10 with the reader the wait is the pipe");
	send_global_to(2, 0);
	WAIT_FOR(wpe_wlsock_total() >= EVENT_BYTES);
	spare = dup(cli);
	close(cli);
	wpe_wlsock_take();
	WAIT_FOR(wpe_wlsock_wait_fd(d) == cli);
	chk(wpe_wlsock_wait_fd(d) == cli, "W10 a reader that ended by itself leaves the socket to watch");
	dup2(spare, cli);
	close(spare);
	wpe_wlsock_stop();
	wpe_wlsock_test_bound(DEFAULT_BOUND);
	finish();
}

int main(void)
{
	int threaded;

	test_watchdog_arm("test_wlsock", ROW_SECONDS * 6);
	signal(SIGPIPE, SIG_IGN);
	test_w1_a_read_returns_at_once();
	test_w2_a_flood_while_away();
	for (threaded = 0; threaded <= 1; threaded++) {
		test_w1b_a_lone_event_of_another_queue(threaded);
		test_w3a_events_then_shutdown(threaded);
		test_w3b_events_then_close_with_requests_unread(threaded);
		test_w3c_half_a_message_then_close(threaded);
		test_w3d_more_than_one_read_then_close(threaded);
		test_w4_a_protocol_error_keeps_its_code(threaded);
		test_w5_a_descriptor_sent_with_the_bytes(threaded);
	}
	test_w6_the_bound();
	test_w6b_released_three_times_then_a_flood();
	test_w7_an_event_of_another_queue_wakes_the_wait();
	test_w7b_an_event_waiting_means_deliver_first();
	test_w8_the_mask();
	test_w9_stop();
	test_w10_no_thread();
	test_watchdog_disarm();
	if (fails)
		printf("test_wlsock: %d failures\n", fails);
	else
		printf("test_wlsock: ok\n");
	return fails ? 1 : 0;
}
