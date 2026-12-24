#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
/* A write in place of a file named .../xwperc, stopped at one step.
   VSET_AT is a list of words: full (another program takes the room when the
   file is opened to be written), nofall (no posix_fallocate), halfdie (half the bytes, then
   the process ends), halffail (half the bytes, then every write fails),
   resdie (ends when the room is reserved), cutdie (ends before the cut). */
static int at(const char *w) { const char *e = getenv("VSET_AT"); return e && strstr(e, w) != NULL; }
static int ours(int fd)
{
 char link[64], name[4096];
 ssize_t n;
 snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
 n = readlink(link, name, sizeof name - 1);
 if (n < 7) return 0;
 name[n] = '\0';
 return strcmp(name + n - 7, "/xwperc") == 0;
}
static int go_open(const char *path, int flags, mode_t mode)
{
 int (*real)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open");
 int fd = real(path, flags, mode), t;
 size_t n = strlen(path);
 static char block[4096];
 if (fd >= 0 && at("full") && (flags & O_ACCMODE) != O_RDONLY && n > 7 && strcmp(path + n - 7, "/xwperc") == 0)
 {
  t = real(getenv("VSET_THIEF"), O_WRONLY | O_CREAT | O_APPEND, 0600);
  while (t >= 0 && write(t, block, sizeof block) > 0) ;
  if (t >= 0) close(t);
 }
 return fd;
}
int open(const char *path, int flags, ...)
{ va_list ap; mode_t m; va_start(ap, flags); m = (flags & O_CREAT) ? va_arg(ap, int) : 0; va_end(ap); return go_open(path, flags, m); }
int open64(const char *path, int flags, ...)
{ va_list ap; mode_t m; va_start(ap, flags); m = (flags & O_CREAT) ? va_arg(ap, int) : 0; va_end(ap); return go_open(path, flags, m); }

static int go_fall(int fd, off64_t a, off64_t n)
{
 int (*real)(int, off64_t, off64_t) = (int (*)(int, off64_t, off64_t))dlsym(RTLD_NEXT, "posix_fallocate64");
 int rc;
 if (ours(fd) && at("nofall")) return EOPNOTSUPP;
 rc = real(fd, a, n);
 if (ours(fd) && at("resdie")) _exit(9);
 return rc;
}
int posix_fallocate(int fd, off_t a, off_t n) { return go_fall(fd, a, n); }
int posix_fallocate64(int fd, off64_t a, off64_t n) { return go_fall(fd, a, n); }

static ssize_t go_pw(int fd, const void *b, size_t n, off64_t o)
{
 ssize_t (*real)(int, const void *, size_t, off64_t) = (ssize_t (*)(int, const void *, size_t, off64_t))dlsym(RTLD_NEXT, "pwrite64");
 static int broken;
 if (!ours(fd) || ((const char *)b)[0] == '\0') return real(fd, b, n, o);
 if (broken) { errno = EIO; return -1; }
 if (at("halfdie")) { (void)real(fd, b, n / 2, o); _exit(9); }
 if (at("halffail")) { broken = 1; return real(fd, b, n / 2, o); }
 return real(fd, b, n, o);
}
ssize_t pwrite(int fd, const void *b, size_t n, off_t o) { return go_pw(fd, b, n, o); }
ssize_t pwrite64(int fd, const void *b, size_t n, off64_t o) { return go_pw(fd, b, n, o); }

static int go_cut(int fd, off64_t n)
{
 int (*real)(int, off64_t) = (int (*)(int, off64_t))dlsym(RTLD_NEXT, "ftruncate64");
 if (ours(fd) && at("cutdie")) _exit(9);
 return real(fd, n);
}
int ftruncate(int fd, off_t n) { return go_cut(fd, n); }
int ftruncate64(int fd, off64_t n) { return go_cut(fd, n); }
