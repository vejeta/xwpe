/* we_gitcopy.c -- one git of a session, run on a copy of the repository's settings.  See we_gitcopy.h.
 */
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_gitcopy.h"
#include "we_gitscan.h"
#include "we_read.h"
#include "we_write.h"

#define COPY_TEMPLATE   "%s/xwpe-git.XXXXXX"
#define COPY_TMP        "/tmp"
#define COPY_SELF       "/proc/self/exe"
#define COPY_HOOKS      "hooks"
#define COPY_SHELL      "/bin/sh"
#define COPY_NOT_RUN    126
#define COPY_NOT_FOUND  127
#define COPY_SIGNALLED  128
#define COPY_WORDS      64            /* the most words git gives a hook */

/* Named to the program when git calls it as a hook: the copy's folder, and where the real hooks are. */
#define COPY_ENV_FOLDER "XWPE_GIT_COPY"
#define COPY_ENV_HOOKS  "XWPE_GIT_COPY_HOOKS"

/* What git is given for the one run, and no hook sees. */
static const char *const copy_env[] = {
 "GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR", "GIT_CONFIG_COUNT", "GIT_CONFIG_KEY_0", "GIT_CONFIG_VALUE_0",
 "GIT_CONFIG_KEY_1", "GIT_CONFIG_VALUE_1", "GIT_CONFIG_KEY_2", "GIT_CONFIG_VALUE_2",
 COPY_ENV_FOLDER, COPY_ENV_HOOKS, NULL
};

/* Files git makes in the common folder when it needs them: a link to the place makes them there. */
static const char *const copy_later[] = { "packed-refs", "shallow", NULL };

/** copy_answer - Git's one line to `rev-parse @a @b` as an absolute path.  Return: 0 or -1. */
static int copy_answer(const WpeGitAsk *ask, const char *a, const char *b, char *out)
{
 const char *words[5];
 int n = 0;

 words[n++] = "rev-parse";
 words[n++] = "--path-format=absolute";
 words[n++] = a;
 words[n++] = b;
 words[n] = NULL;
 return ask->git(ask->data, words, out, WPE_PATH_SIZE) == 0 && out[0] == '/' ? 0 : -1;
}

/** copy_link - A link in the copy's folder @c to the entry @name of the common one. */
static int copy_link(const WpeGitcopy *c, const char *name)
{
 char from[WPE_PATH_SIZE], to[WPE_PATH_SIZE];

 if (wpe_path_join(from, sizeof from, c->folder, name) != 0 || wpe_path_join(to, sizeof to, c->common, name) != 0)
  return -1;
 return symlink(to, from) == 0 || errno == EEXIST ? 0 : -1;
}

/** copy_links - The copy's folder shows everything of the common one but its settings and its hooks. */
static int copy_links(const WpeGitcopy *c, const char *settings)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("a repository's git folder");
 WpeReadOutcome outcome;
 struct dirent *e;
 DIR *d = wpe_read_folder(c->common, &ask, &outcome);
 int i, rc = 0;

 if (!d)
  return -1;
 while (rc == 0 && (e = readdir(d)) != NULL)
  if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 && strcmp(e->d_name, settings) != 0 &&
      strcmp(e->d_name, COPY_HOOKS) != 0)
   rc = copy_link(c, e->d_name);
 closedir(d);
 for (i = 0; rc == 0 && copy_later[i]; i++)
  rc = copy_link(c, copy_later[i]);
 return rc;
}

/** copy_hooks - Under each hook git would run, this program: it gives the hook its own environment back. */
static int copy_hooks(const WpeGitcopy *c)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("a repository's hooks");
 WpeReadOutcome outcome;
 char dir[WPE_PATH_SIZE], self[WPE_PATH_SIZE], hook[WPE_PATH_SIZE], link[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;
 DIR *d;
 int rc = 0;

 if (wpe_path_join(dir, sizeof dir, c->folder, COPY_HOOKS) != 0 || mkdir(dir, 0700) != 0 || !realpath(COPY_SELF, self))
  return -1;
 if (!(d = wpe_read_folder(c->hooks, &ask, &outcome)))
  return 0;                       /* no hooks at all */
 while (rc == 0 && (e = readdir(d)) != NULL) {
  if (wpe_path_join(hook, sizeof hook, c->hooks, e->d_name) != 0 || stat(hook, &st) != 0 || !S_ISREG(st.st_mode) ||
      access(hook, X_OK) != 0)
   continue;
  if (wpe_path_join(link, sizeof link, dir, e->d_name) != 0 || symlink(self, link) != 0)
   rc = -1;
 }
 closedir(d);
 return rc;
}

/** copy_read - The text of the settings in the folder @dir.  Return: a text to free, or NULL. */
static char *copy_read(const char *dir)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("a repository's settings");
 WpeReadOutcome outcome;
 char path[WPE_PATH_SIZE];
 size_t len = 0;

 return wpe_git_config_path(dir, path, sizeof path) == 0 ? wpe_read_text(path, &ask, &len, &outcome) : NULL;
}

/** copy_fill - The settings, the links and the hooks into the folder of @c, made just now. */
static int copy_fill(const WpeGitcopy *c)
{
 WpeWriteOutcome o;
 char path[WPE_PATH_SIZE];

 return wpe_git_config_path(c->folder, path, sizeof path) == 0 && wpe_write_text(path, c->from, &o) == 0 &&
        copy_links(c, strrchr(path, '/') + 1) == 0 && copy_hooks(c) == 0 ? 0 : -1;
}

/** copy_is_held - Are the settings of the folder @common read-only here? */
static int copy_is_held(const char *common)
{
 char path[WPE_PATH_SIZE];

 return wpe_git_config_path(common, path, sizeof path) == 0 && access(path, W_OK) != 0 && errno == EROFS;
}

int wpe_gitcopy_make(WpeGitcopy *c, const WpeGitAsk *ask)
{
 const char *tmp = getenv("TMPDIR");

 memset(c, 0, sizeof *c);
 if (copy_answer(ask, "--git-common-dir", NULL, c->common) != 0 || !copy_is_held(c->common) ||
     copy_answer(ask, "--git-dir", NULL, c->gitdir) != 0 || copy_answer(ask, "--show-toplevel", NULL, c->top) != 0 ||
     copy_answer(ask, "--git-path", COPY_HOOKS, c->hooks) != 0 || !(c->from = copy_read(c->common)))
  return -1;
 if (WPE_FMT_WHOLE(c->folder, COPY_TEMPLATE, tmp && tmp[0] == '/' ? tmp : COPY_TMP) != 0 || !mkdtemp(c->folder))
  c->folder[0] = '\0';
 if (c->folder[0] && copy_fill(c) == 0)
  return 0;
 wpe_gitcopy_drop(c);
 return -1;
}

/** copy_setting - One more setting of this run only, the @i-th. */
static int copy_setting(int i, const char *key, const char *value)
{
 char name[sizeof "GIT_CONFIG_VALUE_" + 12];

 if (WPE_FMT_WHOLE(name, "GIT_CONFIG_KEY_%d", i) != 0 || setenv(name, key, 1) != 0)
  return -1;
 return WPE_FMT_WHOLE(name, "GIT_CONFIG_VALUE_%d", i) != 0 ? -1 : setenv(name, value, 1);
}

/** copy_surround - In the child: what sends git to the copy.  No upkeep is left behind that would still
 *  work in the folder when it is gone. */
static int copy_surround(const WpeGitcopy *c)
{
 char hooks[WPE_PATH_SIZE];

 return wpe_path_join(hooks, sizeof hooks, c->folder, COPY_HOOKS) || setenv("GIT_DIR", c->gitdir, 1) ||
        setenv("GIT_WORK_TREE", c->top, 1) || setenv("GIT_COMMON_DIR", c->folder, 1) ||
        setenv(COPY_ENV_FOLDER, c->folder, 1) || setenv(COPY_ENV_HOOKS, c->hooks, 1) ||
        copy_setting(0, "core.hooksPath", hooks) || copy_setting(1, "gc.auto", "0") ||
        copy_setting(2, "maintenance.auto", "false") || setenv("GIT_CONFIG_COUNT", "3", 1) ? -1 : 0;
}

int wpe_gitcopy_run(const WpeGitcopy *c, const char *real, char *const *argv)
{
 struct sigaction ignore, was_int, was_quit;
 int status = 0;
 pid_t child;

 memset(&ignore, 0, sizeof ignore);
 ignore.sa_handler = SIG_IGN;
 sigaction(SIGINT, &ignore, &was_int);      /* Ctrl-C ends git; the folder is still taken away after it */
 sigaction(SIGQUIT, &ignore, &was_quit);
 child = fork();
 if (child == 0) {
  sigaction(SIGINT, &was_int, NULL);
  sigaction(SIGQUIT, &was_quit, NULL);
  if (!c || copy_surround(c) == 0)
   execv(real, argv);
  _exit(COPY_NOT_FOUND);
 }
 while (child > 0 && waitpid(child, &status, 0) < 0)
  if (errno != EINTR)
   child = -1;
 sigaction(SIGINT, &was_int, NULL);
 sigaction(SIGQUIT, &was_quit, NULL);
 if (child < 0)
  return COPY_NOT_RUN;
 return WIFEXITED(status) ? WEXITSTATUS(status) : COPY_SIGNALLED + WTERMSIG(status);
}

char *wpe_gitcopy_text(const WpeGitcopy *c)
{
 return copy_read(c->folder);
}

/** copy_empty - Take away the entries of @dir, which holds files, links and no folder but one of links. */
static void copy_empty(const char *dir)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("a folder of this run");
 WpeReadOutcome outcome;
 DIR *d = wpe_read_folder(dir, &ask, &outcome);
 char path[WPE_PATH_SIZE];
 struct dirent *e;

 if (!d)
  return;
 while ((e = readdir(d)) != NULL)
  if (wpe_path_join(path, sizeof path, dir, e->d_name) == 0 && unlink(path) != 0)
   continue;                      /* a folder: its caller takes it */
 closedir(d);
}

void wpe_gitcopy_drop(WpeGitcopy *c)
{
 char hooks[WPE_PATH_SIZE];

 if (c->folder[0]) {
  if (wpe_path_join(hooks, sizeof hooks, c->folder, COPY_HOOKS) == 0) {
   copy_empty(hooks);
   (void)rmdir(hooks);
  }
  copy_empty(c->folder);
  (void)rmdir(c->folder);
 }
 free(c->from);
 memset(c, 0, sizeof *c);
}

/** copy_become - Become the hook @path with the words @argv; one with no first line is the shell's, as in git. */
static void copy_become(const char *path, char *const *argv)
{
 char *words[COPY_WORDS + 3];
 int n = 0, i;

 execv(path, argv);
 if (errno != ENOEXEC)
  return;
 words[n++] = (char *)COPY_SHELL;
 words[n++] = (char *)path;
 for (i = 1; argv[i] && i < COPY_WORDS; i++)
  words[n++] = argv[i];
 words[n] = NULL;
 execv(COPY_SHELL, words);
}

int wpe_gitcopy_hook(char *const *argv)
{
 const char *folder = getenv(COPY_ENV_FOLDER), *hooks = getenv(COPY_ENV_HOOKS), *name;
 char mine[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int i;

 if (!folder || !hooks || !argv[0] || !(name = strrchr(argv[0], '/')) ||
     WPE_FMT_WHOLE(mine, "%s/" COPY_HOOKS "%s", folder, name) != 0 || strcmp(mine, argv[0]) != 0)
  return 0;
 if (WPE_FMT_WHOLE(real, "%s%s", hooks, name) != 0)
  return COPY_NOT_FOUND;
 for (i = 0; copy_env[i]; i++)
  if (unsetenv(copy_env[i]) != 0)
   return COPY_NOT_RUN;
 copy_become(real, argv);
 return COPY_NOT_RUN;
}
