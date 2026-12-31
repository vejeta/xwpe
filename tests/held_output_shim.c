/* held_output_shim.c -- the stopped terminal of macOS on Linux.
 *
 * On Linux a write to a terminal whose output is stopped sleeps, and the end
 * of a process waits for no terminal.  The BSD terminal code, which macOS has,
 * takes the bytes into the terminal's own queue, so the write returns; what
 * waits for the queue is tcdrain, tcsetattr with TCSADRAIN or TCSAFLUSH, and
 * the end of the process that leads the terminal's session, which no signal
 * reaches any more.  Put in front of the editor (LD_PRELOAD), this library
 * answers so.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <termios.h>
#include <unistd.h>

#include "interpose.h"

#define LOOK_AGAIN_MS 50

/* Bytes the stopped terminal's queue holds. */
static volatile sig_atomic_t held;

static __typeof__(&write) real_write;
static __typeof__(&poll) real_poll;
static __typeof__(&tcdrain) real_tcdrain;
static __typeof__(&tcflush) real_tcflush;
static __typeof__(&tcsetattr) real_tcsetattr;
static __typeof__(&raise) real_raise;
static __typeof__(&_exit) real_exit;

/* Looked up before the editor runs: a signal handler may not ask the linker. */
static void __attribute__((constructor)) find_real(void)
{
	real_write = WPE_REAL(write);
	real_poll = WPE_REAL(poll);
	real_tcdrain = WPE_REAL(tcdrain);
	real_tcflush = WPE_REAL(tcflush);
	real_tcsetattr = WPE_REAL(tcsetattr);
	real_raise = WPE_REAL(raise);
	real_exit = WPE_REAL(_exit);
}

static int is_stopped(int fd)
{
	struct pollfd out = { fd, POLLOUT, 0 };

	return isatty(fd) && real_poll(&out, 1, 0) == 0;
}

/* Waits as ttywait does: until the queue is empty, or a signal comes. */
static int wait_for_queue(int fd)
{
	while (held > 0 && is_stopped(fd))
		if (real_poll(NULL, 0, LOOK_AGAIN_MS) < 0 && errno == EINTR)
			return -1;
	return 0;
}

/* The leader of a terminal's session waits for its queue in the kernel's
   part of the end, where no signal is taken. */
static void end_of_process(void)
{
	sigset_t all;
	int line;

	if (held == 0 || getsid(0) != getpid())
		return;
	line = open("/dev/tty", O_RDWR | O_NOCTTY);
	if (line < 0)
		return;
	sigfillset(&all);
	pthread_sigmask(SIG_BLOCK, &all, NULL);
	(void)wait_for_queue(line);
}

ssize_t write(int fd, const void *buf, size_t n)
{
	if (n == 0 || !is_stopped(fd))
		return real_write(fd, buf, n);
	held += (sig_atomic_t)n;
	return (ssize_t)n;
}

int poll(struct pollfd *fds, nfds_t n, int timeout)
{
	if (n == 1 && fds[0].events == POLLOUT && is_stopped(fds[0].fd)) {
		fds[0].revents = POLLOUT;
		return 1;
	}
	return real_poll(fds, n, timeout);
}

int tcdrain(int fd)
{
	return wait_for_queue(fd) < 0 ? -1 : real_tcdrain(fd);
}

int tcflush(int fd, int which)
{
	if (which != TCIFLUSH && isatty(fd))
		held = 0;
	return real_tcflush(fd, which);
}

int tcsetattr(int fd, int when, const struct termios *to)
{
	if (when != TCSANOW && wait_for_queue(fd) < 0)
		return -1;
	return real_tcsetattr(fd, when, to);
}

int raise(int sig)
{
	end_of_process();
	return real_raise(sig);
}

void _exit(int code)
{
	end_of_process();
	real_exit(code);
	__builtin_unreachable();
}
