/*
 * kill_step_shim - end the editor before the Nth call that changes a disk.
 *
 * Preloaded under the editor.  It counts nothing until the file KILL_STEP_ARM
 * names exists, so a row brings the editor to the place it asks about first.
 * From then on each call that changes a disk is one step: its number, its name
 * and its file go to KILL_STEP_LOG, and before step KILL_STEP_AT the process
 * sends SIGKILL to itself.  With KILL_STEP_AT 0 or none it only counts.  With
 * KILL_STEP_TORN set, a write at that step puts down half of its bytes first.
 *
 * Only the process that loaded it first counts.  The library takes itself out
 * of the environment, so no program the editor starts has it, and a child that
 * is still the editor's own image has another process number.
 *
 * Build: cc -D_GNU_SOURCE -shared -fPIC -I<tests dir> -o kill_step_shim.so kill_step_shim.c -ldl
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "interpose.h"

#define PLACE_SIZE 4200
#define LOG_FAILED 97                /* the editor's exit code when the library itself could not write */
#define TRACE_END ".trace"          /* the rows' own logs are no part of the user's disk */
#define ROOMS      "/rooms/"         /* the editor's scratch folders for git: no text of anybody lies there alone */

/** The library's function behind @hook, looked up once. */
#define REAL(hook) \
 (__extension__ ({ static __typeof__(&(hook)) real_; if (!real_) real_ = WPE_REAL(hook); real_; }))

static pid_t owner;                  /* the editor's process; 0: this one counts nothing */
static char arm[PLACE_SIZE], log_at[PLACE_SIZE];
static long at, steps;
static int torn;

int open(const char *path, int flags, ...);
ssize_t write(int fd, const void *buf, size_t n);

/** kill_step_loaded - The first process to load the library is the one that counts. */
__attribute__((constructor)) static void kill_step_loaded(void)
{
 const char *file = getenv("KILL_STEP_ARM"), *log = getenv("KILL_STEP_LOG"), *n = getenv("KILL_STEP_AT");

 if (file && log)
 {
  snprintf(arm, sizeof arm, "%s", file);
  snprintf(log_at, sizeof log_at, "%s", log);
  at = n ? atol(n) : 0;
  torn = getenv("KILL_STEP_TORN") != NULL;
  owner = getpid();
 }
 unsetenv("LD_PRELOAD");
 unsetenv("KILL_STEP_ARM");
}

/** counts - Does a call of this process on @place make a step now?  errno stays. */
static int counts(const char *place)
{
 size_t n = strlen(place), end = strlen(TRACE_END);
 int was = errno, yes;

 if (!owner || getpid() != owner) return(0);
 if (n >= end && strcmp(place + n - end, TRACE_END) == 0) return(0);
 if (strncmp(place, "/dev/", 5) == 0 && strncmp(place, "/dev/shm/", 9) != 0) return(0);
 if (strstr(place, ROOMS)) return(0);
 yes = access(arm, F_OK) == 0;
 errno = was;
 return(yes);
}

/** step - Count one call and write it down.  Return: is it the one the editor dies before? */
static int step(const char *what, const char *place)
{
 char line[PLACE_SIZE + 64];
 int was = errno, fd, n;

 if (!counts(place)) return(0);
 n = snprintf(line, sizeof line, "%ld %s %s\n", ++steps, what, place);
 fd = REAL(open)(log_at, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
 if (fd < 0 || REAL(write)(fd, line, (size_t)n) != n) _exit(LOG_FAILED);
 close(fd);
 errno = was;
 return(steps == at);
}

/** die - The end the row asked for.  It is this very process and no other. */
static void die(void)
{
 kill(getpid(), SIGKILL);
 for (;;) pause();
}

/** before - One call that changes the disk is about to be made at @place. */
static void before(const char *what, const char *place)
{
 if (step(what, place)) die();
}

/** place_of - Where the open file @fd lies.  Return: 0 when it is no plain file. */
static int place_of(int fd, char *place, size_t size)
{
 char link[64];
 struct stat st;
 ssize_t n;
 int was = errno, plain = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);

 if (plain)
 {
  snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
  n = readlink(link, place, size - 1);
  if (n < 0) n = snprintf(place, size, "an open file");
  place[n] = '\0';
 }
 errno = was;
 return(plain);
}

/** before_fd - The same for a call that has a file open: only a plain file is a disk's. */
static void before_fd(const char *what, int fd)
{
 char place[PLACE_SIZE];

 if (owner && place_of(fd, place, sizeof place)) before(what, place);
}

/** before_at - The same for a name in an open folder. */
static void before_at(const char *what, int dirfd, const char *path)
{
 char link[64], place[PLACE_SIZE];
 ssize_t n = -1;
 int was = errno;

 if (!owner) return;
 if (dirfd != AT_FDCWD && path[0] != '/')
 {
  snprintf(link, sizeof link, "/proc/self/fd/%d", dirfd);
  n = readlink(link, place, sizeof place - 1);
 }
 if (n < 0) n = 0;
 snprintf(place + n, sizeof place - (size_t)n, "%s%s", n ? "/" : "", path);
 errno = was;
 before(what, place);
}

/** is_there - Does the name exist?  A mkdir of a folder that is there changes nothing.  errno stays. */
static int is_there(int dirfd, const char *path)
{
 struct stat st;
 int was = errno, yes = fstatat(dirfd, path, &st, AT_SYMLINK_NOFOLLOW) == 0;

 errno = was;
 return(yes);
}

/** before_stream -The same for a stream that can hold text back. */
static void before_stream(const char *what, FILE *f)
{
 int fd = f ? fileno(f) : -1, flags = fd < 0 ? -1 : fcntl(fd, F_GETFL);

 if (flags >= 0 && (flags & O_ACCMODE) != O_RDONLY) before_fd(what, fd);
}

/** mode_of - The third word of an open that makes a file. */
#define MODE_OF(mode, flags) \
 do { \
  va_list ap_; \
  va_start(ap_, flags); \
  mode = ((flags) & O_CREAT) ? (mode_t)va_arg(ap_, int) : 0; \
  va_end(ap_); \
 } while (0)

int open(const char *path, int flags, ...)
{
 mode_t mode;

 WPE_HOOK_GUARD(open);
 MODE_OF(mode, flags);
 if (flags & (O_CREAT | O_TRUNC)) before("open", path);
 return(REAL(open)(path, flags, mode));
}
WPE_HOOK_TWIN_OPEN

int openat(int dirfd, const char *path, int flags, ...)
{
 mode_t mode;

 WPE_HOOK_GUARD(openat);
 MODE_OF(mode, flags);
 if (flags & (O_CREAT | O_TRUNC)) before_at("openat", dirfd, path);
 return(REAL(openat)(dirfd, path, flags, mode));
}
WPE_HOOK_TWIN_OPENAT

FILE *fopen(const char *path, const char *mode)
{
 WPE_HOOK_GUARD(fopen);
 if (strpbrk(mode, "wa+")) before("fopen", path);
 return(REAL(fopen)(path, mode));
}

int fclose(FILE *f)
{
 WPE_HOOK_GUARD(fclose);
 before_stream("fclose", f);
 return(REAL(fclose)(f));
}

int fflush(FILE *f)
{
 WPE_HOOK_GUARD(fflush);
 before_stream("fflush", f);
 return(REAL(fflush)(f));
}

ssize_t write(int fd, const void *buf, size_t n)
{
 char place[PLACE_SIZE];

 WPE_HOOK_GUARD(write);
 if (owner && place_of(fd, place, sizeof place) && step("write", place))
 {
  if (torn && REAL(write)(fd, buf, n / 2) < 0) _exit(LOG_FAILED);
  die();
 }
 return(REAL(write)(fd, buf, n));
}

ssize_t pwrite(int fd, const void *buf, size_t n, off_t where)
{
 WPE_HOOK_GUARD(pwrite);
 before_fd("pwrite", fd);
 return(REAL(pwrite)(fd, buf, n, where));
}

int ftruncate(int fd, off_t size)
{
 WPE_HOOK_GUARD(ftruncate);
 before_fd("ftruncate", fd);
 return(REAL(ftruncate)(fd, size));
}

int rename(const char *from, const char *to)
{
 WPE_HOOK_GUARD(rename);
 before("rename", to);
 return(REAL(rename)(from, to));
}

int renameat(int fromfd, const char *from, int tofd, const char *to)
{
 WPE_HOOK_GUARD(renameat);
 before_at("renameat", tofd, to);
 return(REAL(renameat)(fromfd, from, tofd, to));
}

#ifdef __linux__
int renameat2(int fromfd, const char *from, int tofd, const char *to, unsigned int flags)
{
 WPE_HOOK_GUARD(renameat2);
 before_at("renameat2", tofd, to);
 return(REAL(renameat2)(fromfd, from, tofd, to, flags));
}
#endif

int unlink(const char *path)
{
 WPE_HOOK_GUARD(unlink);
 before("unlink", path);
 return(REAL(unlink)(path));
}

int unlinkat(int dirfd, const char *path, int flags)
{
 WPE_HOOK_GUARD(unlinkat);
 before_at("unlinkat", dirfd, path);
 return(REAL(unlinkat)(dirfd, path, flags));
}

int remove(const char *path)
{
 WPE_HOOK_GUARD(remove);
 before("remove", path);
 return(REAL(remove)(path));
}

int rmdir(const char *path)
{
 WPE_HOOK_GUARD(rmdir);
 before("rmdir", path);
 return(REAL(rmdir)(path));
}

int mkdir(const char *path, mode_t mode)
{
 WPE_HOOK_GUARD(mkdir);
 if (!is_there(AT_FDCWD, path)) before("mkdir", path);
 return(REAL(mkdir)(path, mode));
}

int mkdirat(int dirfd, const char *path, mode_t mode)
{
 WPE_HOOK_GUARD(mkdirat);
 if (!is_there(dirfd, path)) before_at("mkdirat", dirfd, path);
 return(REAL(mkdirat)(dirfd, path, mode));
}

char *mkdtemp(char *path)
{
 WPE_HOOK_GUARD(mkdtemp);
 before("mkdtemp", path);
 return(REAL(mkdtemp)(path));
}

int mkstemp(char *path)
{
 WPE_HOOK_GUARD(mkstemp);
 before("mkstemp", path);
 return(REAL(mkstemp)(path));
}

int mkostemp(char *path, int flags)
{
 WPE_HOOK_GUARD(mkostemp);
 before("mkostemp", path);
 return(REAL(mkostemp)(path, flags));
}

int link(const char *from, const char *to)
{
 WPE_HOOK_GUARD(link);
 before("link", to);
 return(REAL(link)(from, to));
}

int linkat(int fromfd, const char *from, int tofd, const char *to, int flags)
{
 WPE_HOOK_GUARD(linkat);
 before_at("linkat", tofd, to);
 return(REAL(linkat)(fromfd, from, tofd, to, flags));
}

int symlink(const char *text, const char *path)
{
 WPE_HOOK_GUARD(symlink);
 before("symlink", path);
 return(REAL(symlink)(text, path));
}

int symlinkat(const char *text, int dirfd, const char *path)
{
 WPE_HOOK_GUARD(symlinkat);
 before_at("symlinkat", dirfd, path);
 return(REAL(symlinkat)(text, dirfd, path));
}

int chmod(const char *path, mode_t mode)
{
 WPE_HOOK_GUARD(chmod);
 before("chmod", path);
 return(REAL(chmod)(path, mode));
}

int fchmod(int fd, mode_t mode)
{
 WPE_HOOK_GUARD(fchmod);
 before_fd("fchmod", fd);
 return(REAL(fchmod)(fd, mode));
}

int fchmodat(int dirfd, const char *path, mode_t mode, int flags)
{
 WPE_HOOK_GUARD(fchmodat);
 before_at("fchmodat", dirfd, path);
 return(REAL(fchmodat)(dirfd, path, mode, flags));
}
