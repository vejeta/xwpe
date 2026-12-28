/* we_gitfront.c -- xwpe-contain under the name git.  See we_gitfront.h.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "we_fmt.h"
#include "we_gitfront.h"
#include "we_path.h"
#include "we_seen.h"

#define GF_NAME       "git"
#define GF_LINK_HEAD  "git-"
#define GF_SELF       "/proc/self/exe"
#define GF_NOT_RUN    126
#define GF_NOT_FOUND  127
#define GF_SAY_MAX    (WPE_PATH_SIZE + 128)

int wpe_gitfront_wanted(const char *argv0)
{
 const char *name;

 if (!argv0)
  return 0;
 name = strrchr(argv0, '/') ? strrchr(argv0, '/') + 1 : argv0;
 return strcmp(name, GF_NAME) == 0 || strncmp(name, GF_LINK_HEAD, strlen(GF_LINK_HEAD)) == 0;
}

/** gf_is_self - Is @path this very program, which would start itself for ever? */
static int gf_is_self(const char *path)
{
 struct stat mine, other;

 return stat(GF_SELF, &mine) == 0 && stat(path, &other) == 0 && wpe_seen_same_now(&mine, &other);
}

const char *wpe_gitfront_real(void)
{
 const char *named = getenv(WPE_GITFRONT_ENV_REAL);
 const char *real = named && named[0] == '/' ? named : WPE_GITFRONT_REAL;

 if (!gf_is_self(real))
  return real;
 errno = ELOOP;
 return NULL;
}

int wpe_gitfront_say_unstarted(const char *path)
{
 const int why = errno;
 char said[GF_SAY_MAX];

 WPE_FMT_SHOWN(said, "git: cannot start %s: %s\n", path ? path : GF_NAME, strerror(why));
 fputs(said, stderr);
 return why == ENOENT ? GF_NOT_FOUND : GF_NOT_RUN;
}
