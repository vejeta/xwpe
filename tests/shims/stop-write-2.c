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
/* Another program takes the room at the moment a file is cut: VSET_STEAL is
   the ending of the file's name, VSET_THIEF the file that takes the room.
   VSET_CUT=die ends the process there instead. */
typedef int (*open_fn)(const char *, int, ...);
static open_fn real_open(void) { return (open_fn)dlsym(RTLD_NEXT, "open"); }

static int ends(const char *s)
{
 const char *want = getenv("VSET_STEAL");
 size_t n = strlen(s), k = want ? strlen(want) : 0;
 return k && n >= k && strcmp(s + n - k, want) == 0;
}

static void steal(void)
{
 static char block[4096];
 const char *cut = getenv("VSET_CUT"), *thief = getenv("VSET_THIEF");
 int fd, saved = errno;

 if (cut && strcmp(cut, "die") == 0) _exit(9);
 if (!thief) return;
 fd = real_open()(thief, O_WRONLY | O_CREAT | O_APPEND, 0600);
 while (fd >= 0 && write(fd, block, sizeof block) > 0) ;
 if (fd >= 0) close(fd);
 errno = saved;
}

static int any_open(const char *path, int flags, mode_t mode)
{
 int fd = real_open()(path, flags, mode);
 if (fd >= 0 && (flags & O_TRUNC) && ends(path)) steal();
 return fd;
}
int open(const char *path, int flags, ...)
{
 va_list ap; mode_t mode;
 va_start(ap, flags); mode = (flags & O_CREAT) ? va_arg(ap, int) : 0; va_end(ap);
 return any_open(path, flags, mode);
}
int open64(const char *path, int flags, ...)
{
 va_list ap; mode_t mode;
 va_start(ap, flags); mode = (flags & O_CREAT) ? va_arg(ap, int) : 0; va_end(ap);
 return any_open(path, flags, mode);
}
static int any_trunc(int fd, off64_t len)
{
 int (*real)(int, off64_t) = (int (*)(int, off64_t))dlsym(RTLD_NEXT, "ftruncate64");
 int rc = real(fd, len);
 char link[64], name[4096];
 ssize_t n;
 snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
 n = readlink(link, name, sizeof name - 1);
 if (rc == 0 && n > 0) { name[n] = '\0'; if (ends(name)) steal(); }
 return rc;
}
int ftruncate(int fd, off_t len) { return any_trunc(fd, len); }
int ftruncate64(int fd, off64_t len) { return any_trunc(fd, len); }
