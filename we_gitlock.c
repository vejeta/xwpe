/* we_gitlock.c -- see we_gitlock.h.
 *
 * Between the fork and its _exit the holder makes only calls that take no lock
 * and allocate nothing, since the graphical editor has library threads
 * (tests/check-child-exec.sh reads the compiled path).  It holds no terminal
 * and no display, and is in a session of its own, so what ends the editor's
 * terminal or its process group does not end it.
 *
 * A folder can stop answering at any call.  The holder then sleeps in it and
 * the editor goes on: it waits for the holder's word and for its end, each for
 * a limited time, and never touches the folder itself after such a silence.
 * The holder is not killed for it, since its call may still make the lock: it
 * takes the lock away as soon as the folder answers.
 *
 * Nobody waits for the holder by its number: the editor's SIGCHLD handler
 * reaps every child and may have done so already.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "we_child.h"
#include "we_far.h"
#include "we_fmt.h"
#include "we_gitlock.h"
#include "we_platform.h"
#include "we_seen.h"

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
 int made;                         /* the lock was made, and is the file of @own */
 struct stat own;
} GitlockShared;

struct WpeGitlock {
 GitlockShared *shared;
 char lock[WPE_PATH_SIZE];
 int hold;                         /* the holder's pipe: it lets go when this end is closed, by us or by our end */
 int said;                         /* its word whether it has the lock, and then its end; -1: it is not waited for */
};

/** gitlock_drop - In the holder: take the lock @lock away when it is still the one made here, whose descriptor is
 *  open yet; another git's stays. */
static void gitlock_drop(const char *lock, const GitlockShared *shared)
{
 struct stat st;

 if (shared->made && lstat(lock, &st) == 0 && wpe_seen_same_now(&st, &shared->own))
  unlink(lock);
}

/** gitlock_drop_left - In the editor: the same for the lock of a holder that was ended before it could. */
static void gitlock_drop_left(const char *lock, const GitlockShared *shared)
{
 WpeSeen then, now;
 struct stat st;

 if (!shared->made || lstat(lock, &st) != 0)
  return;
 wpe_seen_from_stat(&then, &shared->own);
 wpe_seen_from_stat(&now, &st);
 if (wpe_seen_judge(&then, &now) == WPE_SEEN_SAME)
  unlink(lock);
}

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
 *  old text stays; one that is not gets the whole new text. */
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
   (void)wpe_platform_fsync(fd);
 }
 close(fd);
}

/** gitlock_make - In the holder: make the lock @lock, and note which file it is.  Its descriptor stays open to the
 *  holder's end, so no other file gets its number.  Return: 0, or the reason. */
static int gitlock_make(const char *lock, GitlockShared *shared)
{
 const int fd = open(lock, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, GITLOCK_MODE);
 int err = 0;

 if (fd < 0)
  return errno;
 if (fstat(fd, &shared->own) == 0) {
  shared->made = 1;
 } else {
  err = errno;
  unlink(lock);
 }
 return err;
}

static void gitlock_holder(const char *path, const char *lock, const char *from, const char *to,
                           GitlockShared *shared, int rd, int wr) __attribute__((noinline));

/**
 * gitlock_holder - In the child: take the lock, say so, and give it back when the editor lets go or is gone.
 * @rd: ends when the editor closes its end; @wr: takes the errno of the lock, 0 when it is ours.
 *
 * Entered with every signal held, and they stay so: only an end that nobody can hold off ends it early.
 */
static void gitlock_holder(const char *path, const char *lock, const char *from, const char *to,
                           GitlockShared *shared, int rd, int wr)
{
 char none[GITLOCK_DRAIN];
 int err;

 (void)setsid();
 if (dup2(rd, 0) < 0 || dup2(wr, 1) < 0)
  _exit(1);
 wpe_child_close_from(2);
 err = gitlock_make(lock, shared);
 if (write(1, &err, sizeof err) == (ssize_t)sizeof err && !err)
  while (read(0, none, sizeof none) > 0)
   ;
 if (shared->writing)
  gitlock_finish(path, from, to);
 if (shared->aside.made)
  unlink(shared->aside.aside);
 gitlock_drop(lock, shared);
 _exit(0);
}

/** gitlock_fork - Start the holder.  Return: its number, or -1. */
static pid_t gitlock_fork(const char *path, const char *lock, const char *from, const char *to,
                          GitlockShared *shared, int rd, int wr)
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

/** gitlock_clock_ms - The monotonic clock in milliseconds. */
static long gitlock_clock_ms(void)
{
 struct timespec t;

 clock_gettime(CLOCK_MONOTONIC, &t);
 return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/** gitlock_hear - Wait for the holder of @l to say something or to end, as long as a folder is waited for.
 *  Return: 1, or 0 when it is silent: the folder does not answer it. */
static int gitlock_hear(const WpeGitlock *l)
{
 const long until = gitlock_clock_ms() + WPE_FAR_ANSWER_MS;
 struct pollfd w = { l->said, POLLIN, 0 };
 long left = WPE_FAR_ANSWER_MS;
 int got;

 do {
  got = poll(&w, 1, left > 0 ? (int)left : 0);
  left = until - gitlock_clock_ms();
 } while (got < 0 && errno == EINTR);
 return got > 0;
}

/** gitlock_leave - The folder of @l is silent: its holder is not waited for any more, and tidies up by itself. */
static void gitlock_leave(WpeGitlock *l)
{
 close(l->said);
 l->said = -1;
}

/** gitlock_word - Hear whether the holder of @l has the lock.  Return: 0, or the reason. */
static int gitlock_word(WpeGitlock *l)
{
 int err = 0;
 ssize_t n;

 if (!gitlock_hear(l)) {
  gitlock_leave(l);
  return ETIMEDOUT;
 }
 while ((n = read(l->said, &err, sizeof err)) != (ssize_t)sizeof err)
  if (n >= 0 || errno != EINTR)
   return EIO;                     /* the holder is gone without a word */
 return err;
}

/** gitlock_start - Start the holder of @l and hear whether it has the lock.  Return: 0, or the reason. */
static int gitlock_start(WpeGitlock *l, const char *path, const char *from, const char *to)
{
 int hold[2], said[2], err = 0;

 if (gitlock_pipe(hold) != 0)
  return errno;
 if (gitlock_pipe(said) != 0) {
  err = errno;
  close(hold[0]);
  close(hold[1]);
  return err;
 }
 if (gitlock_fork(path, l->lock, from, to, l->shared, hold[0], said[1]) < 0)
  err = errno;
 close(hold[0]);
 close(said[1]);
 l->hold = hold[1];
 l->said = said[0];
 return err ? err : gitlock_word(l);
}

/** gitlock_end - Let the holder go, wait for its end, and do what it could not when it was killed. */
static void gitlock_end(WpeGitlock *l)
{
 if (l->hold >= 0)
  close(l->hold);
 l->hold = -1;
 if (l->said < 0)
  return;
 if (gitlock_hear(l))              /* nothing more is said: only the pipe's end is heard here */
  gitlock_drop_left(l->lock, l->shared);
 gitlock_leave(l);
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
 l->hold = l->said = -1;
 l->shared = mmap(NULL, sizeof *l->shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
 if (l->shared == MAP_FAILED)
  *err = errno;
 else if (WPE_FMT_WHOLE(l->lock, "%s" GITLOCK_TAIL, path) != WPE_FMT_OK)
  *err = ENAMETOOLONG;
 else
  *err = gitlock_start(l, path, from, to);
 if (!*err)
  return l;
 gitlock_end(l);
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
 gitlock_end(l);
 gitlock_forget(l);
}
