#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* The nth rename over an xwperc ends the process, or fails. */
int rename(const char *a, const char *b)
{
 static int n;
 int (*real)(const char *, const char *) = (int (*)(const char *, const char *))dlsym(RTLD_NEXT, "rename");
 const char *nth = getenv("VSET_NTH"), *how = getenv("VSET_HOW");
 size_t len = strlen(b);

 if (nth && how && len >= 6 && strcmp(b + len - 6, "xwperc") == 0 && ++n == atoi(nth))
 {
  if (strcmp(how, "die") == 0) _exit(9);
  errno = EIO;
  return -1;
 }
 return real(a, b);
}
