/* pty_queue.c -- how many bytes a terminal's input queue takes unread.
 *
 * A row that writes more than this to the master of a pty whose slave nobody
 * reads blocks in write().  Prints the bytes the queue took before write()
 * would block, with the slave in raw mode (what the editor sets) and in its
 * default mode.  It prints facts and always exits 0.
 */
#ifndef __APPLE__               /* Darwin hides cfmakeraw behind a feature macro */
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define CHUNK 256
#define LIMIT (1 << 22)         /* stop counting here: the queue is not bounded */

static long fill(int master)
{
 char buf[CHUNK];
 long total = 0;
 ssize_t n;

 memset(buf, 'x', sizeof buf);
 while (total < LIMIT) {
  n = write(master, buf, sizeof buf);
  if (n < 0)
   break;
  total += n;
 }
 return total;
}

static void one(const char *label, int raw)
{
 int master = posix_openpt(O_RDWR | O_NOCTTY), slave;
 struct termios t;
 long taken;

 if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0) {
  printf("%s: no pty (errno=%d)\n", label, errno);
  return;
 }
 slave = open(ptsname(master), O_RDWR | O_NOCTTY);
 if (slave < 0) {
  printf("%s: cannot open the slave (errno=%d)\n", label, errno);
  return;
 }
 if (raw && tcgetattr(slave, &t) == 0) {
  cfmakeraw(&t);
  tcsetattr(slave, TCSANOW, &t);
 }
 fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
 taken = fill(master);
 printf("%s: the unread queue took %ld bytes%s (stopped by errno=%d)\n", label, taken,
        taken >= LIMIT ? " and more" : "", errno);
 close(slave);
 close(master);
}

int main(void)
{
 one("slave raw", 1);
 one("slave default", 0);
 return 0;
}
