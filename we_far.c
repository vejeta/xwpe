/* we_far.c -- see we_far.h.
 *
 * Between the fork and its _exit the child makes only calls that take no lock
 * and allocate nothing, since the graphical editor has library threads
 * (tests/check-child-exec.sh reads the compiled path).  It holds no terminal
 * and no display, and a folder of its own that blocks no unmount.
 */
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <sys/wait.h>

#include "we_child.h"
#include "we_far.h"

/** What sends the signal to a child that did not answer. */
static int (*far_send)(pid_t pid, int sig) = kill;

void wpe_far_kill_set(int (*send)(pid_t pid, int sig))
{
 far_send = (send != NULL ? send : kill);
}

/**
 * wpe_far_child - In the child: ask the file system of @path, then say one byte.
 * @path: the folder; @wr: where the byte goes.
 *
 * Entered with every signal held: the editor's handlers are taken away first,
 * so none of them runs in here.
 */
static __attribute__((noinline)) void wpe_far_child(const char *path, int wr)
{
 struct statvfs v;
 sigset_t none;
 int sig;

 for (sig = 1; sig < NSIG; sig++)
  (void)signal(sig, SIG_DFL);
 sigemptyset(&none);
 sigprocmask(SIG_SETMASK, &none, NULL);
 if (dup2(wr, 0) < 0)
  _exit(1);
 wpe_child_close_from(1);
 if (path[0] == '/' && chdir("/") != 0)
  _exit(1);
 (void)statvfs(path, &v);                  /* the call that may never return */
 if (write(0, "a", 1) != 1)
  _exit(1);
 _exit(0);
}

/** far_clock_ms - The monotonic clock in milliseconds. */
static long far_clock_ms(void)
{
 struct timespec t;

 clock_gettime(CLOCK_MONOTONIC, &t);
 return(t.tv_sec * 1000L + t.tv_nsec / 1000000L);
}

/** far_heard_within - Wait at most @ms for the child.  Return: 0 when the time ran out, else 1. */
static int far_heard_within(int rd, int ms)
{
 struct pollfd w;
 long end = far_clock_ms() + ms, left;
 int got;

 w.fd = rd;
 w.events = POLLIN;
 do
 {
  left = end - far_clock_ms();
  got = poll(&w, 1, left > 0 ? (int)left : 0);
 } while (got < 0 && errno == EINTR);
 return(got != 0);
}

/** far_start - Fork the child that asks about @path, its byte coming on @wr.  Return: its number, or -1. */
static pid_t far_start(const char *path, int wr)
{
 sigset_t all, held;
 pid_t pid;

 sigfillset(&all);
 pthread_sigmask(SIG_BLOCK, &all, &held);
 pid = fork();
 if (pid == 0)
  wpe_far_child(path, wr);
 pthread_sigmask(SIG_SETMASK, &held, NULL);
 return(pid);
}

void wpe_far_end(pid_t pid)
{
 sigset_t saved;

 WpeChildSignalBlock(&saved);
 if (waitpid(pid, NULL, WNOHANG) == 0)
  (void)(*far_send)(pid, SIGKILL);         /* never waited for: it may sleep until the mount lets go */
 WpeChildSignalRestore(&saved);
}

int wpe_far_answers(const char *path, int ms)
{
 int p[2], yes;
 pid_t pid;

 if (ms <= 0)
  return(0);
 if (pipe(p) != 0)
  return(1);
 pid = far_start(path, p[1]);
 close(p[1]);
 yes = (pid < 0 || far_heard_within(p[0], ms));
 close(p[0]);
 if (!yes)
  wpe_far_end(pid);
 return(yes);
}
