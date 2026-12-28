/* we_far.c -- see we_far.h.
 *
 * Between the fork and its _exit the child makes only calls that take no lock
 * and allocate nothing, since the graphical editor has library threads
 * (tests/check-child-exec.sh reads the compiled path).  It holds no terminal
 * and no display, and a folder of its own that blocks no unmount.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <sys/wait.h>

#include "we_child.h"
#include "we_far.h"

/** One question on its way: the folder, the child that asks and where its byte comes. */
typedef struct {
 char *path;                     /* owned copy; NULL: no child to wait for */
 pid_t pid;
 int rd;
 long sent;                      /* when the child was sent, by far_clock_ms */
 long mount;                     /* the mount the folder was on then (far_mount_of) */
} far_ask_t;

/* The children that did not answer in time.  Such a child is no proof about its
   folder, so the next question sends another, FAR_PER_FOLDER of them on one mount
   at most; past that the newest is waited for.  A folder mounted anew since is on
   another mount and is asked afresh. */
#define FAR_STUCK_MAX   64
#define FAR_PER_FOLDER  3
static far_ask_t far_stuck[FAR_STUCK_MAX];

/* The table of mounts, and the longest of its lines that is read whole. */
#define FAR_MOUNTS      "/proc/self/mountinfo"
#define FAR_MOUNT_LINE  8192

/** What sends the signal to a child that did not answer. */
static int (*far_send)(pid_t pid, int sig) = kill;

/** What tells that a wait has to be given up (wpe_far_set_end). */
static int (*far_end_fd)(void);

void wpe_far_set_end(int (*fd)(void))
{
 far_end_fd = fd;
}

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

/** far_fork - Fork the child that asks about @path, its byte coming on @wr.  Return: its number, or -1. */
static pid_t far_fork(const char *path, int wr)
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

/** far_is_over - Has the child of @a said its byte or gone, without waiting? */
static int far_is_over(const far_ask_t *a)
{
 struct pollfd w;

 w.fd = a->rd;
 w.events = POLLIN;
 return(poll(&w, 1, 0) > 0);
}

/** far_forget - Give back the pipe and the name of a question that is over. */
static void far_forget(far_ask_t *a)
{
 close(a->rd);
 free(a->path);
 a->path = NULL;
}

/** far_unescape - Read the \ooo of a name in the table of mounts, in place.  Return: its length. */
static size_t far_unescape(char *name)
{
 const char *from = name;
 char *to = name;

 while (*from != '\0')
  if (from[0] == '\\' && from[1] != '\0' && from[2] != '\0' && from[3] != '\0')
  {
   *to++ = (char)((from[1] - '0') * 64 + (from[2] - '0') * 8 + (from[3] - '0'));
   from += 4;
  }
  else
   *to++ = *from++;
 *to = '\0';
 return((size_t)(to - name));
}

/** far_is_below - Is @path the folder @at, of @n bytes, or inside it? */
static int far_is_below(const char *path, const char *at, size_t n)
{
 return(strncmp(path, at, n) == 0 && (n == 1 || path[n] == '\0' || path[n] == '/'));
}

/**
 * far_mount_of - Which mount the folder @path is on: read from the table of
 * mounts, never from the folder.  Return: its number, 0 where there is no table.
 */
static long far_mount_of(const char *path)
{
 char line[FAR_MOUNT_LINE], at[FAR_MOUNT_LINE];
 long id, found = 0;
 size_t n, deepest = 0;
 FILE *fp = fopen(FAR_MOUNTS, "re");

 if (fp == NULL)
  return(0);
 while (fgets(line, sizeof line, fp) != NULL)
 {
  if (sscanf(line, "%ld %*d %*s %*s %8191s", &id, at) != 2)
   continue;
  n = far_unescape(at);
  if (n >= deepest && far_is_below(path, at, n))      /* a later one lies over an earlier */
  {
   deepest = n;
   found = id;
  }
 }
 fclose(fp);
 return(found);
}

/** far_take_stuck - When @path on @mount has all the asking children it may have,
 * move the newest into @a to be waited for again.  Return: 1 when it did, 0 to send one. */
static int far_take_stuck(const char *path, long mount, far_ask_t *a)
{
 int i, held = 0, newest = -1;

 for (i = 0; i < FAR_STUCK_MAX; i++)
 {
  if (far_stuck[i].path == NULL)
   continue;
  if (far_is_over(&far_stuck[i]))
  {
   far_forget(&far_stuck[i]);              /* it woke: what it found is old */
   continue;
  }
  if (far_stuck[i].mount != mount || strcmp(far_stuck[i].path, path) != 0)
   continue;
  held++;
  if (newest < 0 || far_stuck[i].sent > far_stuck[newest].sent)
   newest = i;
 }
 if (held < FAR_PER_FOLDER)
  return(0);
 *a = far_stuck[newest];
 far_stuck[newest].path = NULL;
 return(1);
}

/** far_ask_begin - Have a child asking about @path.  Return: 0 when nobody could be sent. */
static int far_ask_begin(const char *path, far_ask_t *a)
{
 long mount = far_mount_of(path);
 int p[2];

 if (far_take_stuck(path, mount, a))
  return(1);
 if (pipe(p) != 0)
  return(0);
 (void)fcntl(p[0], F_SETFD, FD_CLOEXEC);   /* it may be kept: no program run later holds it */
 a->path = strdup(path);
 a->pid = (a->path != NULL ? far_fork(path, p[1]) : -1);
 a->rd = p[0];
 a->sent = far_clock_ms();
 a->mount = mount;
 close(p[1]);
 if (a->pid >= 0)
  return(1);
 far_forget(a);
 return(0);
}

/** far_hear - Read what came from the child of @a.  Return: 1 for its byte, 0 when it died without one. */
static int far_hear(const far_ask_t *a)
{
 char said[2];                /* the whole answer is one byte */
 ssize_t got;

 do
 {
  got = read(a->rd, said, sizeof said);
 } while (got < 0 && errno == EINTR);
 return(got == 1);
}

/** far_collect - Wait at most @ms in all for the children of @a; each that
 * ends is forgotten and, when it said its byte, marked in @answered.  The wait
 * is given up when an end of the editor is asked for, or when @heard, called as
 * answers come, says that nothing more is waited for. */
static void far_collect(far_ask_t *a, int n, int ms, char *answered,
                        int (*heard)(void *data), void *data)
{
 struct pollfd w[WPE_FAR_ASK_MAX + 1];
 long end = far_clock_ms() + ms, left;
 int i, waiting, got;

 for (;;)
 {
  for (i = 0, waiting = 0; i < n; i++)
  {
   w[i].fd = (a[i].path != NULL ? a[i].rd : -1);
   w[i].events = POLLIN;
   w[i].revents = 0;
   waiting += (a[i].path != NULL);
  }
  left = end - far_clock_ms();
  if (waiting == 0)
   return;
  w[n].fd = (far_end_fd != NULL ? (*far_end_fd)() : -1);
  w[n].events = POLLIN;
  w[n].revents = 0;
  got = poll(w, (nfds_t)n + 1, left > 0 ? (int)left : 0);
  if (got < 0 && errno == EINTR)
   continue;
  if (got <= 0 || w[n].revents != 0)
   return;
  for (i = 0; i < n; i++)
   if (w[i].revents != 0)
   {
    answered[i] = (char)far_hear(&a[i]);
    far_forget(&a[i]);
   }
  if (heard != NULL && !(*heard)(data))
   return;
 }
}

/** far_leave - End the child of @a, which did not answer, and remember it for the next question. */
static void far_leave(far_ask_t *a)
{
 int i, at = 0;

 wpe_far_end(a->pid);
 for (i = 0; i < FAR_STUCK_MAX; i++)
 {
  if (far_stuck[i].path == NULL)
  {
   at = i;
   break;
  }
  if (far_stuck[i].sent < far_stuck[at].sent)
   at = i;
 }
 if (far_stuck[at].path != NULL)
  far_forget(&far_stuck[at]);               /* full: the oldest is let go */
 far_stuck[at] = *a;
 a->path = NULL;
}

void wpe_far_answers_as_heard(const char *const *path, int n, int ms, char *answered,
                              int (*heard)(void *data), void *data)
{
 far_ask_t a[WPE_FAR_ASK_MAX];
 int i;

 if (n > WPE_FAR_ASK_MAX)
 {
  wpe_far_answers_as_heard(path + WPE_FAR_ASK_MAX, n - WPE_FAR_ASK_MAX, ms,
                           answered + WPE_FAR_ASK_MAX, NULL, NULL);
  n = WPE_FAR_ASK_MAX;
 }
 for (i = 0; i < n; i++)
 {
  answered[i] = 0;
  a[i].path = NULL;
  if (ms > 0 && !far_ask_begin(path[i], &a[i]))
   answered[i] = 1;
 }
 if (heard == NULL || (*heard)(data))          /* those nobody could be sent for */
  far_collect(a, n, ms, answered, heard, data);
 for (i = 0; i < n; i++)
  if (a[i].path != NULL)
   far_leave(&a[i]);
}

void wpe_far_answers_each(const char *const *path, int n, int ms, char *answered)
{
 wpe_far_answers_as_heard(path, n, ms, answered, NULL, NULL);
}

int wpe_far_answers(const char *path, int ms)
{
 char yes;

 wpe_far_answers_each(&path, 1, ms, &yes);
 return(yes);
}
