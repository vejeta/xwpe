/* we_wlsock.c -- the one owner of reading the Wayland socket.
 *
 * See we_wlsock.h.  Two readers share the socket and keep libwayland's rule
 * for several readers: prepare, then look, then poll, then read or cancel.
 * After a prepare nobody else can take the bytes, so a poll made then stays
 * true.  The reader thread prepares on a queue of its own that no object
 * uses, so its prepare never answers "events wait"; events still go to the
 * queue of their object.
 *
 * The reader never reads the end of the connection.  Once libwayland has met
 * the end it delivers nothing more, and the keys read before it would vanish
 * uncounted.  It looks first (how many bytes wait) and leaves an end, an
 * error or a half message to the main thread, which delivers before it reads
 * and so meets the end with everything delivered.  The look is FIONREAD: it
 * copies nothing and never touches a descriptor passed with the bytes (the
 * keymap).  A close that lands between the look and the read can still lose
 * that one read: libwayland's interface has no call that closes the window.
 *
 * The bytes the reader holds for the main thread are bounded
 * (WLSOCK_HELD_MAX of wire bytes since the last take, about 150,000 pointer
 * moves, 2.5 minutes of a 1000 Hz mouse and 68 MiB, 180 at worst because the
 * count is a floor).  The memory stays with the process after the delivery.
 * At the bound the reader parks, the compositor's buffer fills and it may end
 * the connection, with the editor's usual rescue.
 *
 * The thread runs with every signal blocked but the six faults, so the
 * editor's handlers (SIGCHLD, SIGTERM, SIGHUP, SIGALRM) never run on it, and
 * a fault in it still reaches the crash handler.  That handler reads the
 * children's table and calls backtrace, which can allocate: run beside a
 * live main thread it can stand still, as it can today when the fault is
 * inside malloc on the main thread.  Do not add a save there.
 */

#ifdef HAVE_WAYLAND

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include "we_child.h"        /* wpe_child_fd_private */
#include "we_fdloop.h"       /* wpe_fd_del */
#include "we_platform.h"     /* wpe_platform_name_thread */
#include "we_wlsock.h"

#define WLSOCK_READ_MAX 4096                    /* one read takes no more */
#define WLSOCK_HELD_MAX (4L * 1024L * 1024L)
#define WLSOCK_THREAD_NAME "wl-reader"
#define WLSOCK_GO 1
#define WLSOCK_LEAVE 0
#define WLSOCK_PIPE_READ 0
#define WLSOCK_PIPE_WRITE 1

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static long g_bound = WLSOCK_HELD_MAX;

/* The owner's state.  What the thread and the main thread share is under
   g_lock: the flags, the byte counts and the writing of the wake pipe. */
static struct {
 struct wl_display *display;
 struct wl_event_queue *queue;
 pthread_t thread;
 int fd;                     /* the socket */
 int wake[2];                /* the reader tells the loop there are bytes */
 int nudge[2];               /* the main thread asks the reader to look at its flags */
 int running;                /* main thread only */
 int stop, ended, parked_bound, parked_end, wake_waiting;
 long held, total;
} S = { .wake = { -1, -1 }, .nudge = { -1, -1 } };

/** wlsock_poll - poll that asks again when a signal cut it short. */
static int wlsock_poll(struct pollfd *p, int n, int ms)
{
 int rc;

 do
  rc = poll(p, n, ms);
 while (rc < 0 && errno == EINTR);
 return rc;
}

/** wlsock_empty - Take every byte out of a non-blocking pipe. */
static void wlsock_empty(int fd)
{
 char b[64];

 while (read(fd, b, sizeof b) > 0)
  ;
}

/** wlsock_nudge - Put one byte in a pipe; a full pipe already says it. */
static void wlsock_nudge(int fd)
{
 char b = 0;

 if (write(fd, &b, 1) < 0)
  return;
}

/**
 * wlsock_look - How many bytes the socket holds, 0 at the end or an error.
 *
 * A compositor that dies with requests of ours unread leaves the bytes it
 * sent and, after them, a pending ECONNRESET; one read meets both and
 * libwayland drops everything.  The pending error is cleared first when the
 * poll said error or hang-up, so the bytes are read and the end follows as
 * an end of file.  At most WLSOCK_READ_MAX: one read takes no more.
 */
static int wlsock_look(int fd, short revents)
{
 int bytes = 0, err;
 socklen_t len = sizeof err;

 if (revents & (POLLERR | POLLHUP))
  getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
 if (ioctl(fd, FIONREAD, &bytes) < 0)
  return 0;
 if (bytes > WLSOCK_READ_MAX)
  return WLSOCK_READ_MAX;
 return bytes;
}

/** wlsock_wake_locked - Tell the loop there is something; one byte until it takes. */
static void wlsock_wake_locked(void)
{
 if (S.wake_waiting)
  return;
 S.wake_waiting = 1;
 wlsock_nudge(S.wake[WLSOCK_PIPE_WRITE]);
}

/** wlsock_note - The reader took @bytes: count them, wake the loop, park at the bound. */
static void wlsock_note(int bytes)
{
 pthread_mutex_lock(&g_lock);
 S.held += bytes;
 S.total += bytes;
 if (S.held >= g_bound)
  S.parked_bound = 1;
 wlsock_wake_locked();
 pthread_mutex_unlock(&g_lock);
}

/** wlsock_note_end - The reader met an end or an error: leave it to the main thread. */
static void wlsock_note_end(void)
{
 pthread_mutex_lock(&g_lock);
 S.parked_end = 1;
 wlsock_wake_locked();
 pthread_mutex_unlock(&g_lock);
}

/** wlsock_stopping - Has the main thread asked the reader to leave? */
static int wlsock_stopping(void)
{
 int stop;

 pthread_mutex_lock(&g_lock);
 stop = S.stop;
 pthread_mutex_unlock(&g_lock);
 return stop;
}

/**
 * wlsock_park - Wait, holding no prepared read, until stop or release.
 *
 * A held prepared read would stop the main thread's own read.  The pipe only
 * nudges: the thread empties it, then reads the flags.  The end stays parked
 * until stop; the bound is released by wpe_wlsock_take.
 * Return: WLSOCK_GO to read again, WLSOCK_LEAVE on stop or when poll fails.
 */
static int wlsock_park(void)
{
 struct pollfd p;
 int go = WLSOCK_GO;

 p.fd = S.nudge[WLSOCK_PIPE_READ];
 p.events = POLLIN;
 pthread_mutex_lock(&g_lock);
 while (!S.stop && (S.parked_bound || S.parked_end) && go == WLSOCK_GO)
 {
  pthread_mutex_unlock(&g_lock);
  if (wlsock_poll(&p, 1, -1) < 0)
   go = WLSOCK_LEAVE;
  wlsock_empty(S.nudge[WLSOCK_PIPE_READ]);
  pthread_mutex_lock(&g_lock);
 }
 if (S.stop)
  go = WLSOCK_LEAVE;
 pthread_mutex_unlock(&g_lock);
 return go;
}

/**
 * wlsock_turn - One turn of the reader: prepare, poll, look, read or cancel.
 * Return: WLSOCK_GO for another turn, WLSOCK_LEAVE when the thread ends.
 */
static int wlsock_turn(void)
{
 struct pollfd p[2];
 int bytes;

 if (wl_display_prepare_read_queue(S.display, S.queue) != 0)
  return WLSOCK_LEAVE;
 p[0].fd = S.fd;
 p[0].events = POLLIN;
 p[1].fd = S.nudge[WLSOCK_PIPE_READ];
 p[1].events = POLLIN;
 if (wlsock_poll(p, 2, -1) < 0 || (p[0].revents & POLLNVAL))
 {
  wl_display_cancel_read(S.display);
  return WLSOCK_LEAVE;
 }
 wlsock_empty(S.nudge[WLSOCK_PIPE_READ]);
 if (wlsock_stopping() || !p[0].revents)
 {
  wl_display_cancel_read(S.display);
  return wlsock_stopping() ? WLSOCK_LEAVE : WLSOCK_GO;
 }
 bytes = wlsock_look(S.fd, p[0].revents);
 if (bytes == 0)
 {
  wl_display_cancel_read(S.display);
  wlsock_note_end();
  return wlsock_park();
 }
 if (wl_display_read_events(S.display) < 0)
 {
  wlsock_note_end();
  return wlsock_park();
 }
 wlsock_note(bytes);
 return wlsock_park();
}

/** wlsock_thread - The reader thread: turns until stop, or until it cannot go on. */
static void *wlsock_thread(void *arg)
{
 int stopped;

 (void)arg;
 wpe_platform_name_thread(WLSOCK_THREAD_NAME);
 while (wlsock_turn() == WLSOCK_GO)
  ;
 stopped = wlsock_stopping();
 pthread_mutex_lock(&g_lock);
 if (!stopped)
  S.ended = 1;
 wlsock_wake_locked();
 pthread_mutex_unlock(&g_lock);
 return NULL;
}

/**
 * wlsock_thread_start - Start the reader with every signal blocked but the faults.
 *
 * The thread inherits the mask it is made under; the caller's is given back.
 * A blocked fault would end the process without its handler.
 * Return: pthread_create's answer, 0 when the thread runs.
 */
static int wlsock_thread_start(void)
{
 sigset_t all, held;
 int rc;

 sigfillset(&all);
 sigdelset(&all, SIGSEGV);
 sigdelset(&all, SIGBUS);
 sigdelset(&all, SIGILL);
 sigdelset(&all, SIGFPE);
 sigdelset(&all, SIGABRT);
 sigdelset(&all, SIGTRAP);
 pthread_sigmask(SIG_SETMASK, &all, &held);
 rc = pthread_create(&S.thread, NULL, wlsock_thread, NULL);
 pthread_sigmask(SIG_SETMASK, &held, NULL);
 return rc;
}

/** wlsock_pipe - Open a pipe, non-blocking and closed on exec. */
static int wlsock_pipe(int fds[2])
{
 if (pipe(fds) < 0)
  return -1;
 if (wpe_child_fd_private(fds[0]) < 0 || wpe_child_fd_private(fds[1]) < 0)
 {
  close(fds[0]);
  close(fds[1]);
  fds[0] = fds[1] = -1;
  return -1;
 }
 return 0;
}

/** wlsock_release - Close what start made; the loop forgets the wake pipe first. */
static void wlsock_release(void)
{
 int i;

 if (S.wake[WLSOCK_PIPE_READ] >= 0)
  wpe_fd_del(S.wake[WLSOCK_PIPE_READ]);
 for (i = 0; i < 2; i++)
 {
  if (S.wake[i] >= 0)
   close(S.wake[i]);
  if (S.nudge[i] >= 0)
   close(S.nudge[i]);
  S.wake[i] = S.nudge[i] = -1;
 }
 if (S.queue)
  wl_event_queue_destroy(S.queue);
 S.queue = NULL;
 S.running = 0;
}

/**
 * wpe_wlsock_start - Start the reader thread on @d's socket.
 *
 * What the user gets: the compositor's events are taken from the socket while
 * the editor works on something long.  Called once, when the window is
 * published, before any object is moved to another queue.  Starting again
 * after wpe_wlsock_stop works.
 * Return: 0, or -1 with nothing left open: the main thread is then the only
 * reader, as it was before.
 */
int wpe_wlsock_start(struct wl_display *d)
{
 if (S.running)
  return 0;
 S.stop = S.ended = S.parked_bound = S.parked_end = S.wake_waiting = 0;
 S.held = S.total = 0;
 S.display = d;
 S.fd = wl_display_get_fd(d);
 S.queue = wl_display_create_queue(d);
 if (!S.queue || wlsock_pipe(S.wake) < 0 || wlsock_pipe(S.nudge) < 0
   || wlsock_thread_start() != 0)
 {
  wlsock_release();
  return -1;
 }
 S.running = 1;
 return 0;
}

/**
 * wpe_wlsock_stop - Stop the reader, join it and close what it used.
 *
 * Before the display is disconnected.  Harmless when none runs, and when
 * called twice.
 */
void wpe_wlsock_stop(void)
{
 if (!S.running)
  return;
 pthread_mutex_lock(&g_lock);
 S.stop = 1;
 pthread_mutex_unlock(&g_lock);
 wlsock_nudge(S.nudge[WLSOCK_PIPE_WRITE]);
 pthread_join(S.thread, NULL);
 wlsock_release();
}

/**
 * wpe_wlsock_wait_fd - What a wait of the loop watches for the compositor.
 *
 * The wake pipe while the reader runs (it says there are bytes or an end),
 * else the socket: with no thread, or one that ended by itself, the main
 * thread is the only reader and the socket is what to watch.
 */
int wpe_wlsock_wait_fd(struct wl_display *d)
{
 int ended;

 if (!S.running)
  return wl_display_get_fd(d);
 pthread_mutex_lock(&g_lock);
 ended = S.ended;
 pthread_mutex_unlock(&g_lock);
 if (ended)
  return wl_display_get_fd(d);
 return S.wake[WLSOCK_PIPE_READ];
}

/**
 * wpe_wlsock_take - The main thread says: I deliver now.
 *
 * Empties the wake pipe, forgets the held count and lets a reader parked at
 * the bound go on.  Called BEFORE the delivery: an event read after it writes
 * the pipe again, so the worst case is one empty turn, never a sleep over a
 * waiting event.  A reader parked at the end stays parked.
 * Return: the wire bytes the reader held since the last take (a floor), 0
 * when no reader runs.
 */
long wpe_wlsock_take(void)
{
 int released;
 long held;

 if (!S.running)
  return 0;
 pthread_mutex_lock(&g_lock);
 wlsock_empty(S.wake[WLSOCK_PIPE_READ]);
 S.wake_waiting = 0;
 held = S.held;
 S.held = 0;
 released = S.parked_bound;
 S.parked_bound = 0;
 pthread_mutex_unlock(&g_lock);
 if (released)
  wlsock_nudge(S.nudge[WLSOCK_PIPE_WRITE]);
 return held;
}

/**
 * wpe_wlsock_read - Read the connection once, never waiting for an event.
 * @d: the display.
 *
 * What the user gets: every event the compositor sent reaches the editor,
 * and a connection that ended is reported after the events before it.
 * Prepare on the default queue first: with events waiting there it answers
 * "deliver first" and the caller delivers and asks again (libwayland's own
 * form).  Then poll with no wait, look, and read or cancel.  After a
 * successful prepare, a readable socket with no bytes is the end, whether it
 * is the end of the file, an error or half a message left behind: libwayland
 * itself never reports the half message, so the owner does.
 * Return: WPE_WLSOCK_READ_OK, WPE_WLSOCK_READ_BROKEN (errno EPIPE or the
 * error) or WPE_WLSOCK_READ_DELIVER.
 */
int wpe_wlsock_read(struct wl_display *d)
{
 struct pollfd p;
 int fd = wl_display_get_fd(d), polled, bytes;

 if (wl_display_prepare_read(d) != 0)
  return WPE_WLSOCK_READ_DELIVER;
 p.fd = fd;
 p.events = POLLIN;
 polled = wlsock_poll(&p, 1, 0);
 if (polled < 0 || (p.revents & POLLNVAL))
 {
  wl_display_cancel_read(d);
  return WPE_WLSOCK_READ_BROKEN;
 }
 if (polled == 0)
 {
  wl_display_cancel_read(d);
  return WPE_WLSOCK_READ_OK;
 }
 bytes = wlsock_look(fd, p.revents);
 if (bytes == 0)
 {
  (void)wl_display_read_events(d);
  errno = EPIPE;
  return WPE_WLSOCK_READ_BROKEN;
 }
 if (wl_display_read_events(d) < 0)
  return WPE_WLSOCK_READ_BROKEN;
 return WPE_WLSOCK_READ_OK;
}

/** wpe_wlsock_total - Wire bytes the reader thread has taken since start. */
long wpe_wlsock_total(void)
{
 long total;

 pthread_mutex_lock(&g_lock);
 total = S.total;
 pthread_mutex_unlock(&g_lock);
 return total;
}

#ifdef WPE_WLSOCK_TEST_ENTRY
/** wpe_wlsock_test_bound - A small bound, so a unit can reach it with a few events. */
void wpe_wlsock_test_bound(long bytes)
{
 pthread_mutex_lock(&g_lock);
 g_bound = bytes;
 pthread_mutex_unlock(&g_lock);
}
#endif

#endif /* HAVE_WAYLAND */
