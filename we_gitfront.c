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
#include "we_gitcopy.h"
#include "we_gitdoor.h"
#include "we_gitfront.h"
#include "we_path.h"
#include "we_seen.h"

#define GF_NAME       "git"
#define GF_LINK_HEAD  "git-"
#define GF_SELF       "/proc/self/exe"
#define GF_NULL       "/dev/null"
#define GF_GONE       "git: The editor has gone. The repository's settings are as they were."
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

/** gf_elsewhere - Is git told by its environment to work somewhere else, or by settings of its own? */
static int gf_elsewhere(void)
{
 return getenv("GIT_DIR") || getenv("GIT_WORK_TREE") || getenv("GIT_COMMON_DIR") || getenv("GIT_CONFIG") ||
        getenv("GIT_CONFIG_COUNT");
}

/** gf_say - A sentence of the editor's, where git says why it stops. */
static void gf_say(const char *sentence)
{
 fputs(sentence, stderr);
 fputc('\n', stderr);
}

/** gf_ask - Say @count texts at the door @fd and wait for the answer.  Return: 1 for yes, 0 for no, which is said. */
static int gf_ask(int fd, int count, const char *const *texts)
{
 WpeGitdoorMsg answer;
 int yes = 0;

 memset(&answer, 0, sizeof answer);
 if (fd < 0 || wpe_gitdoor_say(fd, count, texts) != 0 || wpe_gitdoor_hear(fd, &answer) != 1 || answer.count < 2)
  gf_say(GF_GONE);
 else if (strcmp(answer.text[0], WPE_GITDOOR_YES) == 0)
  yes = 1;
 else
  gf_say(answer.text[1]);
 wpe_gitdoor_forget(&answer);
 return yes;
}

/** gf_may_run - Ask the user for the line @argv.  Return: 1 for yes. */
static int gf_may_run(int fd, int argc, char *const *argv)
{
 const char *texts[WPE_GITDOOR_TEXTS];
 char cwd[WPE_PATH_SIZE];
 int i;

 if (!getcwd(cwd, sizeof cwd))
  return 0;
 texts[0] = WPE_GITDOOR_ASK;
 texts[1] = cwd;
 texts[2] = GF_NAME;
 for (i = 1; i < argc; i++)
  texts[i + 2] = argv[i];
 return gf_ask(fd, argc + 2, texts);
}

/** gf_keep - Have the editor write the settings git left in the copy.  Return: 1 when they stand. */
static int gf_keep(int fd, const WpeGitcopy *c)
{
 const char *texts[4];
 char *left = wpe_gitcopy_text(c);
 int kept, own = -1;

 if (left && strcmp(left, c->from) == 0) {
  free(left);
  return 1;
 }
 if (fd < 0)
  fd = own = wpe_gitdoor_connect(WPE_GITDOOR_PATH);
 texts[0] = WPE_GITDOOR_KEEP;
 texts[1] = c->common;
 texts[2] = c->from;
 texts[3] = left ? left : "";
 kept = left && gf_ask(fd, 4, texts);
 if (own >= 0)
  close(own);
 free(left);
 return kept;
}

/**
 * gf_submodule_clone - Bring the submodule of `submodule add` into its own folder first.
 *
 * Git keeps a new submodule's repository among the held names, where neither it nor a later commit in the
 * submodule could write.  One that is there already is taken as it is, and keeps its git folder in itself.
 * Return: the status of the clone, 0 when nothing had to be cloned.
 */
static int gf_submodule_clone(const GfLine *l, int argc)
{
 char *words[WPE_GITACT_WORDS + 8], *url = NULL, *path = NULL;
 int i, n, plain = 0;

 for (n = 0; n <= l->options; n++)
  words[n] = l->argv[n];
 words[n++] = "clone";
 for (i = l->options + 3; i < argc; i++) {
  char *w = l->argv[i];
  const int option = !plain && w[0] == '-';

  if (option && strcmp(w, "--") == 0) {
   plain = 1;
  } else if (option && (strcmp(w, "-b") == 0 || strcmp(w, "--branch") == 0 || strcmp(w, "--depth") == 0 ||
                        strcmp(w, "--reference") == 0) && i + 1 < argc) {
   words[n++] = w;
   words[n++] = l->argv[++i];
  } else if (option && strcmp(w, "--name") == 0) {
   i++;
  } else if (option && (strcmp(w, "-q") == 0 || strcmp(w, "--quiet") == 0)) {
   words[n++] = w;
  } else if (!option && !url) {
   url = w;
  } else if (!option) {
   path = w;
  }
 }
 if (!url || strncmp(url, "./", 2) == 0 || strncmp(url, "../", 3) == 0 || (path && access(path, F_OK) == 0))
  return 0;                       /* git's own word on it: a relative one is looked up from the remote */
 words[n++] = "--";
 words[n++] = url;
 if (path)
  words[n++] = path;
 words[n] = NULL;
 return wpe_gitcopy_run(NULL, l->real, words);
}

/** gf_reaches - Can a git on a copy do the act @act of @l, or does it write a held name beside the settings? */
static int gf_reaches(const WpeGitAct *act, const GfLine *l)
{
 const char *sub = l->argv[l->options + 1];

 if (act->cls == WPE_GITACT_PASS || (act->opens & (WPE_GITACT_INFO | WPE_GITACT_WORKTREE)))
  return 0;
 if (!(act->opens & WPE_GITACT_MODULES))
  return 1;
 sub = sub ? l->argv[l->options + 2] : NULL;
 return sub && strcmp(sub, "update") != 0 && strcmp(sub, "absorbgitdirs") != 0;
}

/** gf_on_copy - Run the line on a copy of the settings, asked first when it is no mere tracking.
 *  Return: the status, or -1 when the line is git's own business. */
static int gf_on_copy(const WpeGitAct *act, const GfLine *l, int argc, const WpeGitAsk *ask)
{
 const int asks = act->cls == WPE_GITACT_SETTINGS;
 WpeGitcopy copy;
 int fd = -1, status = -1;

 if (wpe_gitcopy_make(&copy, ask) != 0)
  return -1;
 if (!asks || (fd = wpe_gitdoor_connect(WPE_GITDOOR_PATH)) >= 0) {
  status = asks && !gf_may_run(fd, argc, l->argv) ? 1 : 0;
  if (!status && (act->opens & WPE_GITACT_MODULES) && strcmp(l->argv[l->options + 2], "add") == 0)
   status = gf_submodule_clone(l, argc);
  if (!status) {
   status = wpe_gitcopy_run(&copy, l->real, l->argv);
   if (!gf_keep(fd, &copy) && !status)
    status = 1;
  }
 }
 if (fd >= 0)
  close(fd);
 wpe_gitcopy_drop(&copy);
 return status;
}

int wpe_gitfront_asked(int argc, char **argv)
{
 static char *expanded[WPE_GITACT_WORDS + 1], text[WPE_PATH_SIZE];
 const char *name = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
 WpeGitAsk ask;
 WpeGitAct act;
 GfLine line;
 int count;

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
 return gf_reaches(&act, &line) ? gf_on_copy(&act, &line, argc, &ask) : -1;
}

int wpe_gitfront_say_unstarted(const char *path)
{
 const int why = errno;
 char said[GF_SAY_MAX];

 WPE_FMT_SHOWN(said, "git: cannot start %s: %s\n", path ? path : GF_NAME, strerror(why));
 fputs(said, stderr);
 return why == ENOENT ? GF_NOT_FOUND : GF_NOT_RUN;
}
