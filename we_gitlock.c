/* we_gitlock.c -- see we_gitlock.h.
 *
 * Between the fork and its _exit the holder makes only calls that take no lock
 * and allocate nothing, since the graphical editor has library threads
 * (tests/check-child-exec.sh reads the compiled path).  It holds no terminal
 * and no display, and is in a session of its own, so what ends the editor's
 * terminal or its process group does not end it.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/wait.h>

#include "we_child.h"
#include "we_fmt.h"
#include "we_gitlock.h"

#define GITLOCK_TAIL   ".lock"     /* git's own rule: who writes a file holds this name beside it */
#define GITLOCK_MODE   0600
#define GITLOCK_CHUNK  4096
#define GITLOCK_DRAIN  16          /* nothing is ever said on the pipe: only its end counts */

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS  MAP_ANON    /* the older name, all some systems have */
#endif

/** What the editor and the holder both see. */
typedef struct {
 int writing;                      /* the file's bytes are being changed */
 WpeWriteAside aside;              /* the side file of the write */
} GitlockShared;

struct WpeGitlock {
 GitlockShared *shared;
 char lock[WPE_PATH_SIZE];
 pid_t pid;                        /* the holder */
 int hold;                         /* its pipe: it lets go when this end is closed, by us or by our end */
};

/** gitlock_same - Does the file @fd hold exactly the @len bytes of @text? */
static int gitlock_same(int fd, const char *text, size_t len)
{
 char part[GITLOCK_CHUNK];
 size_t at = 0;
 ssize_t n;

 while ((n = pread(fd, part, sizeof part, (off_t)at)) > 0) {
  if ((size_t)n > len - at || memcmp(part, text + at, (size_t)n) != 0)
   return 0;
  at += (size_t)n;
 }
 return n == 0 && at == len;
}

/** gitlock_finish - In the holder: the editor went away in the middle of the write.  A file that is still the
 *  old text stays; one that is neither gets the whole new text. */
static void gitlock_finish(const char *path, const char *from, const char *to)
{
 const size_t len = strlen(to);
 const int fd = open(path, O_RDWR | O_NOFOLLOW);
 size_t at = 0;
 ssize_t n = 1;

 if (fd < 0)
  return;
 if (!gitlock_same(fd, from, strlen(from))) {
  while (at < len && (n = pwrite(fd, to + at, len - at, (off_t)at)) > 0)
   at += (size_t)n;
  if (at == len && ftruncate(fd, (off_t)len) == 0)
   (void)fsync(fd);
 }
 close(fd);
}

static void gitlock_holder(const char *path, const char *lock, const char *from, const char *to,
                           const GitlockShared *shared, int rd, int wr) __attribute__((noinline));

/**
 * gitlock_holder - In the child: take the lock, say so, and give it back when the editor lets go or is gone.
 * @rd: ends when the editor closes its end; @wr: takes the errno of the lock, 0 when it is ours.
 *
 * Entered with every signal held, and they stay so: only an end that nobody can hold off ends it early.
 */
static void gitlock_holder(const char *path, const char *lock, const char *from, const char *to,
                           const GitlockShared *shared, int rd, int wr)
{
 char none[GITLOCK_DRAIN];
 int fd, err;

 (void)setsid();
 if (dup2(rd, 0) < 0 || dup2(wr, 1) < 0)
  _exit(1);
 wpe_child_close_from(2);
 fd = open(lock, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, GITLOCK_MODE);
 err = fd >= 0 ? 0 : errno;
 if (write(1, &err, sizeof err) != (ssize_t)sizeof err || err) {
  if (!err)
   unlink(lock);
  _exit(err ? 0 : 1);
 }
 while (read(0, none, sizeof none) > 0)
  ;
 if (shared->writing)
  gitlock_finish(path, from, to);
 if (shared->aside.made)
  unlink(shared->aside.aside);
 _exit(unlink(lock) == 0 ? 0 : 1);
}

/** gitlock_fork - Start the holder.  Return: its number, or -1. */
static pid_t gitlock_fork(const char *path, const char *lock, const char *from, const char *to,
                          const GitlockShared *shared, int rd, int wr)
{
 sigset_t all, held;
 pid_t pid;

 sigfillset(&all);
 pthread_sigmask(SIG_BLOCK, &all, &held);
 pid = fork();
 if (pid == 0)
  gitlock_holder(path, lock, from, to, shared, rd, wr);
 pthread_sigmask(SIG_SETMASK, &held, NULL);
 return pid;
}

/** gitlock_pipe - A pipe that waits, and that no program the editor starts gets a hold of.  Return: 0, or -1. */
static int gitlock_pipe(int p[2])
{
 if (pipe(p) != 0)
  return -1;
 if (fcntl(p[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(p[1], F_SETFD, FD_CLOEXEC) == 0)
  return 0;
 close(p[0]);
 close(p[1]);
 return -1;
}

/** gitlock_start - Start the holder of @l and hear whether it has the lock.  Return: 0, or the reason. */
static int gitlock_start(WpeGitlock *l, const char *path, const char *from, const char *to)
{
 int hold[2], said[2], err = 0;
 ssize_t n;

 if (gitlock_pipe(hold) != 0)
  return errno;
 if (gitlock_pipe(said) != 0) {
  err = errno;
  close(hold[0]);
  close(hold[1]);
  return err;
 }
 l->pid = gitlock_fork(path, l->lock, from, to, l->shared, hold[0], said[1]);
 if (l->pid < 0)
  err = errno;
 close(hold[0]);
 close(said[1]);
 l->hold = hold[1];
 while (!err && (n = read(said[0], &err, sizeof err)) != (ssize_t)sizeof err)
  if (n >= 0 || errno != EINTR)
   err = EIO;                      /* the holder is gone without a word */
 close(said[0]);
 return err;
}

/** gitlock_end - Let the holder go and wait for its end.  Return: 1 when it tidied up itself. */
static int gitlock_end(WpeGitlock *l)
{
 sigset_t saved;
 pid_t got;
 int status = 0;

 if (l->hold >= 0)
  close(l->hold);
 l->hold = -1;
 if (l->pid <= 0)
  return 1;
 WpeChildSignalBlock(&saved);
 do
  got = waitpid(l->pid, &status, 0);
 while (got < 0 && errno == EINTR);
 WpeChildSignalRestore(&saved);
 l->pid = 0;
 return got < 0 || (WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/** gitlock_forget - Give back the memory of @l. */
static void gitlock_forget(WpeGitlock *l)
{
 if (l->shared != MAP_FAILED)
  (void)munmap(l->shared, sizeof *l->shared);
 free(l);
}

WpeGitlock *wpe_gitlock_take(const char *path, const char *from, const char *to, int *err)
{
 WpeGitlock *l = calloc(1, sizeof *l);

 if (!l) {
  *err = ENOMEM;
  return NULL;
 }
 l->hold = -1;
 l->shared = mmap(NULL, sizeof *l->shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
 if (l->shared == MAP_FAILED)
  *err = errno;
 else if (WPE_FMT_WHOLE(l->lock, "%s" GITLOCK_TAIL, path) != WPE_FMT_OK)
  *err = ENAMETOOLONG;
 else
  *err = gitlock_start(l, path, from, to);
 if (!*err)
  return l;
 (void)gitlock_end(l);
 gitlock_forget(l);
 return NULL;
}

WpeWriteAside *wpe_gitlock_aside(WpeGitlock *l)
{
 return &l->shared->aside;
}

void wpe_gitlock_writing(WpeGitlock *l, int on)
{
 l->shared->writing = on;
}

void wpe_gitlock_free(WpeGitlock *l)
{
 if (!gitlock_end(l))
  unlink(l->lock);                 /* the holder was ended before it could */
 gitlock_forget(l);
}
