/* pty_select.c -- how late select() on a pty master returns.
 *
 * The harness reads the editor's terminal with select() on the master and a
 * timeout; a row that counts how many looks it made in a second needs the
 * timeout to be the one asked for.  Prints, for several timeouts, the time
 * select() took with nothing to read, and the time it took to see a byte
 * written to the slave 20 ms after the call began.  It prints facts and
 * always exits 0.
 */
#ifndef __APPLE__               /* Darwin hides cfmakeraw behind a feature macro */
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define SAMPLES 20
#define WRITE_AFTER_MS 20

static int slave_fd;

static double now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void *writer(void *arg)
{
 struct timespec d = { 0, WRITE_AFTER_MS * 1000000L };

 (void)arg;
 nanosleep(&d, NULL);
 if (write(slave_fd, "x", 1) < 0)
  return NULL;
 return NULL;
}

static double select_ms(int master, int timeout_ms, int *ready)
{
 fd_set fds;
 struct timeval tv;
 double t0 = now_ms();

 FD_ZERO(&fds);
 FD_SET(master, &fds);
 tv.tv_sec = timeout_ms / 1000;
 tv.tv_usec = (timeout_ms % 1000) * 1000;
 *ready = select(master + 1, &fds, NULL, NULL, &tv);
 return now_ms() - t0;
}

static void idle_timeouts(int master)
{
 static const int asked[] = { 5, 50, 100, 250 };
 unsigned i;
 int s, ready;
 double sum;

 for (i = 0; i < sizeof asked / sizeof asked[0]; i++) {
  sum = 0;
  for (s = 0; s < SAMPLES; s++)
   sum += select_ms(master, asked[i], &ready);
  printf("nothing to read, asked %3d ms: mean %.1f ms over %d looks\n", asked[i], sum / SAMPLES,
         SAMPLES);
 }
}

static void byte_arrives(int master)
{
 pthread_t th;
 char c;
 int ready, s;
 double sum = 0;

 for (s = 0; s < SAMPLES; s++) {
  pthread_create(&th, NULL, writer, NULL);
  sum += select_ms(master, 1000, &ready);
  pthread_join(th, NULL);
  if (read(master, &c, 1) < 0)
   break;
 }
 printf("a byte written %d ms after the call: select saw it after a mean of %.1f ms\n",
        WRITE_AFTER_MS, sum / SAMPLES);
}

int main(void)
{
 int master = posix_openpt(O_RDWR | O_NOCTTY);
 struct termios t;

 if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0) {
  printf("no pty (errno=%d)\n", errno);
  return 0;
 }
 slave_fd = open(ptsname(master), O_RDWR | O_NOCTTY);
 if (slave_fd < 0)
  return 0;
 if (tcgetattr(slave_fd, &t) == 0) {
  cfmakeraw(&t);
  tcsetattr(slave_fd, TCSANOW, &t);
 }
 idle_timeouts(master);
 byte_arrives(master);
 return 0;
}
