/* fifo_poll.c -- what poll() says about a fifo opened for reading.
 *
 * The test backend holds the editor on a fifo until the test writes into it
 * (we_ai.c, wpe_ai_mock_hold).  Whether poll() on a fifo with no writer, with
 * a writer, and after the writer closed reports POLLIN, POLLHUP or nothing
 * differs between systems, so this prints what this system reports, for the
 * fifo opened for reading alone and for reading and writing.  It prints
 * facts and always exits 0.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define LOOK_MS 300             /* how long one look waits for an event */
#define NAME_SIZE 256

static void look(const char *what, int fd)
{
 struct pollfd p;
 char c;
 ssize_t n;
 int rc;

 p.fd = fd;
 p.events = POLLIN;
 p.revents = 0;
 rc = poll(&p, 1, LOOK_MS);
 printf("  %-34s poll=%d revents=%#x (IN=%d HUP=%d ERR=%d NVAL=%d)", what, rc, p.revents,
        !!(p.revents & POLLIN), !!(p.revents & POLLHUP), !!(p.revents & POLLERR),
        !!(p.revents & POLLNVAL));
 n = read(fd, &c, 1);
 printf(" read=%zd errno=%d\n", n, n < 0 ? errno : 0);
}

/* The child opens the fifo for writing, tells the parent, and closes on a byte. */
static void writer_child(const char *path, int tell, int go)
{
 char c = 'w';
 int w = open(path, O_WRONLY);

 if (write(tell, &c, 1) < 0)
  _exit(1);
 if (read(go, &c, 1) < 0)
  _exit(1);
 close(w);
 _exit(0);
}

static void one_mode(const char *path, int flags, const char *label)
{
 int up[2], down[2], fd;
 char c = 'g';
 pid_t pid;

 printf("fifo opened %s\n", label);
 fd = open(path, flags);
 if (fd < 0) {
  printf("  open failed: errno=%d\n", errno);
  return;
 }
 look("no writer yet", fd);
 if (pipe(up) < 0 || pipe(down) < 0)
  return;
 pid = fork();
 if (pid == 0)
  writer_child(path, up[1], down[0]);
 if (read(up[0], &c, 1) < 0)
  return;
 look("a writer has it open", fd);
 c = 'g';
 if (write(down[1], &c, 1) < 0)
  return;
 waitpid(pid, NULL, 0);
 look("the writer has closed it", fd);
 close(fd);
 close(up[0]); close(up[1]); close(down[0]); close(down[1]);
}

int main(int argc, char **argv)
{
 char path[NAME_SIZE];
 const char *dir = argc > 1 ? argv[1] : ".";

 snprintf(path, sizeof path, "%s/probe-fifo-%d", dir, (int)getpid());
 if (mkfifo(path, 0600) < 0) {
  printf("mkfifo failed: errno=%d\n", errno);
  return 0;
 }
 one_mode(path, O_RDONLY | O_NONBLOCK, "O_RDONLY|O_NONBLOCK");
 one_mode(path, O_RDWR | O_NONBLOCK, "O_RDWR|O_NONBLOCK");
 unlink(path);
 return 0;
}
