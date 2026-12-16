/*
 * connect_late_shim - make every non-blocking loopback connect settle late.
 *
 * Preloaded under the editor, it lets the connect run and reports EINPROGRESS,
 * the way a loaded host settles a connect a moment after connect() returned,
 * and leaves the socket blocking.  The editor then takes the connect from its
 * event loop and runs the TLS handshake to its end in that same wake-up,
 * every time.
 *
 * Build: cc -D_GNU_SOURCE -shared -fPIC -I<tests dir> -o connect_late_shim.so connect_late_shim.c -ldl
 */
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "interpose.h"

/** Is @fd a non-blocking socket? */
static int is_nonblocking(int fd)
{
 int fl = fcntl(fd, F_GETFL);
 return fl >= 0 && (fl & O_NONBLOCK);
}

/** Is @sa an IPv4 loopback address? */
static int is_loopback_v4(const struct sockaddr *sa)
{
 const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
 return sa->sa_family == AF_INET && (ntohl(in->sin_addr.s_addr) >> 24) == 127;
}

/**
 * make_blocking - Let the handshake wait for the server's answer in one call.
 * @fd: the connected socket.
 *
 * The handshake then ends, with the server's alert, inside the very step
 * that took the connect, as it does when the answer is already there.
 */
static void make_blocking(int fd)
{
 fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
}

int connect(int fd, const struct sockaddr *sa, socklen_t len)
{
 int watched = is_nonblocking(fd) && is_loopback_v4(sa);
 int rc = WPE_REAL(connect)(fd, sa, len);
 if (watched && (rc == 0 || errno == EINPROGRESS)) {
  make_blocking(fd);
  errno = EINPROGRESS;
  return -1;
 }
 return rc;
}
