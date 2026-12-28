/* we_gitfront.c -- xwpe-contain under the name git.  See we_gitfront.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_gitacts.h"
#include "we_gitdoor.h"
#include "we_gitfront.h"
#include "we_path.h"
#include "we_seen.h"

#define GF_NAME       "git"
#define GF_LINK_HEAD  "git-"
#define GF_SELF       "/proc/self/exe"
#define GF_NULL       "/dev/null"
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

/* The line's own options, which every question to the real git is asked under. */
typedef struct {
 const char *real;
 int options;                     /* how many words before the command word, argv[0] not counted */
 char *const *argv;
} GfLine;

/** gf_child - In the child: the real git with its first line to @to and nothing else heard. */
static void gf_child(const char *real, char **words, int to)
{
 int none = open(GF_NULL, O_RDWR);

 if (none >= 0 && dup2(none, 0) >= 0 && dup2(to, 1) >= 0 && dup2(none, 2) >= 0)
  execv(real, words);
 _exit(GF_NOT_FOUND);
}

/** gf_first_line - The first line read from @from into @out; the rest is read and dropped. */
static void gf_first_line(int from, char *out, size_t n)
{
 char drop[256], *end;
 size_t used = 0;

 for (;;) {
  int room = used + 1 < n;
  ssize_t got = read(from, room ? out + used : drop, room ? n - used - 1 : sizeof drop);

  if (got < 0 && errno == EINTR)
   continue;
  if (got <= 0)
   break;
  if (room)
   used += (size_t)got;
 }
 out[used] = '\0';
 if ((end = strchr(out, '\n')) != NULL)
  *end = '\0';
}

/** gf_git - WpeGitAsk's git: run the real one under the line's options.  Return: its status, -1 when not run. */
static int gf_git(void *data, const char *const *words, char *out, size_t n)
{
 const GfLine *l = data;
 char *all[WPE_GITACT_WORDS + 8];
 int ends[2], count = 0, i, status = 0;
 pid_t child;

 out[0] = '\0';
 for (i = 0; i <= l->options; i++)
  all[count++] = l->argv[i];
 for (i = 0; words[i]; i++)
  all[count++] = (char *)words[i];
 all[count] = NULL;
 if (pipe(ends) != 0)
  return -1;
 child = fork();
 if (child == 0) {
  close(ends[0]);
  gf_child(l->real, all, ends[1]);
 }
 close(ends[1]);
 if (child > 0)
  gf_first_line(ends[0], out, n);
 close(ends[0]);
 if (child < 0)
  return -1;
 while (waitpid(child, &status, 0) < 0)
  if (errno != EINTR)
   return -1;
 return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/** gf_held - WpeGitAsk's held: is the folder of the worktree named by the word @name read-only here? */
static int gf_held(void *data, const char *name)
{
 static const char *const words[] = { "rev-parse", "--git-common-dir", NULL };
 const char *slash = strrchr(name, '/'), *leaf = slash ? slash + 1 : name;
 char common[WPE_PATH_SIZE], folder[WPE_PATH_SIZE];

 return gf_git(data, words, common, sizeof common) == 0 &&
        WPE_FMT_WHOLE(folder, "%s/worktrees/%s", common, leaf) == 0 &&
        access(folder, W_OK) != 0 && errno == EROFS;
}

/** gf_settings_held - Are the settings of the line's repository read-only here? */
static int gf_settings_held(GfLine *l)
{
 static const char *const words[] = { "rev-parse", "--git-common-dir", NULL };
 char common[WPE_PATH_SIZE], file[WPE_PATH_SIZE], at[WPE_PATH_SIZE];
 int i;

 if (gf_git(l, words, common, sizeof common) != 0 || WPE_FMT_WHOLE(file, "%s/config", common) != 0)
  return 0;
 /* git answers from the folder "-C" leads to */
 at[0] = '\0';
 for (i = 1; i < l->options; i++)
  if (strcmp(l->argv[i], "-C") == 0) {
   const char *to = l->argv[++i];
   char joined[WPE_PATH_SIZE];

   if (to[0] == '/' || !at[0] ? WPE_FMT_WHOLE(joined, "%s", to) : WPE_FMT_WHOLE(joined, "%s/%s", at, to))
    return 0;
   memcpy(at, joined, sizeof at);
  }
 if (at[0] && file[0] != '/') {
  char joined[WPE_PATH_SIZE];

  if (WPE_FMT_WHOLE(joined, "%s/%s", at, file) != 0)
   return 0;
  memcpy(file, joined, sizeof file);
 }
 return access(file, W_OK) != 0 && errno == EROFS;
}

/** gf_elsewhere - Is git told by its environment to work somewhere the editor would not see? */
static int gf_elsewhere(void)
{
 return getenv("GIT_DIR") || getenv("GIT_WORK_TREE") || getenv("GIT_COMMON_DIR") || getenv("GIT_CONFIG");
}

int wpe_gitfront_asked(int argc, char **argv)
{
 static char *expanded[WPE_GITACT_WORDS + 1], text[WPE_PATH_SIZE];
 const char *name = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
 char cwd[WPE_PATH_SIZE];
 WpeGitAsk ask;
 WpeGitAct act;
 GfLine line;
 char *first = argv[0];
 int count, status;

 line.real = wpe_gitfront_real();
 if (!line.real || strcmp(name, GF_NAME) != 0 || argc > WPE_GITACT_WORDS || gf_elsewhere() ||
     access(WPE_GITDOOR_PATH, F_OK) != 0)
  return -1;
 line.argv = argv;
 line.options = wpe_gitact_command(argc, argv) - 1;
 if (line.options + 1 >= argc)
  return -1;
 ask.git = gf_git;
 ask.held = gf_held;
 ask.data = &line;
 count = wpe_gitact_alias(argc, argv, &ask, expanded, text, sizeof text);
 if (count) {
  argc = count;
  argv = expanded;
  line.argv = argv;
 }
 act = wpe_gitact_judge(argc, argv, &ask);
 if (act.cls == WPE_GITACT_PASS || (act.opens != WPE_GITACT_WORKTREE && !gf_settings_held(&line)) ||
     !getcwd(cwd, sizeof cwd))
  return -1;
 argv[0] = (char *)GF_NAME;
 status = wpe_gitdoor_ask(WPE_GITDOOR_PATH, cwd, argc, argv);
 argv[0] = first;
 return status;
}

int wpe_gitfront_say_unstarted(const char *path)
{
 const int why = errno;
 char said[GF_SAY_MAX];

 WPE_FMT_SHOWN(said, "git: cannot start %s: %s\n", path ? path : GF_NAME, strerror(why));
 fputs(said, stderr);
 return why == ENOENT ? GF_NOT_FOUND : GF_NOT_RUN;
}
