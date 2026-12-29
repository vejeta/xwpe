/* we_gitcopy.c -- one git of a session, run on a copy of the repository's settings.  See we_gitcopy.h.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "we_contain.h"
#include "we_fileop.h"
#include "we_fmt.h"
#include "we_gitcopy.h"
#include "we_gitfront.h"
#include "we_gitscan.h"
#include "we_places.h"
#include "we_read.h"
#include "we_startplan.h"
#include "we_treedrop.h"
#include "we_write.h"

#define COPY_TEMPLATE   "%s/xwpe-git.XXXXXX"
#define COPY_MODE       0700          /* as mkdtemp makes the run's folder */
#define COPY_LEVEL      "/.up"        /* a folder above the copy, for what the settings name with ../ */
#define COPY_LEVELS     3             /* how many of them */
#define COPY_UP         "../"
#define COPY_SELF       "/proc/self/exe"
#define COPY_NULL       "/dev/null"
#define COPY_HOOKS      "hooks"
#define COPY_NOT_RUN    126
#define COPY_NOT_FOUND  127
#define COPY_SIGNALLED  128
#define COPY_WORDS      64            /* the most words git gives a hook */

/* Named to the program when git calls it as a hook: the copy's folder, and where the real hooks are. */
#define COPY_ENV_FOLDER "XWPE_GIT_COPY"
#define COPY_ENV_HOOKS  "XWPE_GIT_COPY_HOOKS"

/* What git is given for the one run beside its settings, and no hook sees. */
static const char *const copy_env[] = {
 "GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR", COPY_ENV_FOLDER, COPY_ENV_HOOKS, NULL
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

/** copy_point - A name @name of this run's folder that leads to @to; one that is there already stays.
 *  Return: 0 or -1. */
static int copy_point(const char *name, const char *to)
{
 return symlink(to, name) == 0 || errno == EEXIST ? 0 : -1;
}

/** copy_link - A link in the copy's folder @c to the entry @name of the common one. */
static int copy_link(const WpeGitcopy *c, const char *name)
{
 char from[WPE_PATH_SIZE], to[WPE_PATH_SIZE];

 if (wpe_path_join(from, sizeof from, c->folder, name) != 0 || wpe_path_join(to, sizeof to, c->common, name) != 0)
  return -1;
 return copy_point(from, to);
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

/** copy_cut - Take the last @levels names off @path.  Return: 0, or -1 when it has not so many. */
static int copy_cut(char *path, int levels)
{
 char *slash;

 for (; levels > 0; levels--) {
  if (!(slash = strrchr(path, '/')))
   return -1;
  *slash = '\0';
 }
 return 0;
}

/** copy_link_above - Show the entry of @len bytes at @name, @ups folders above the common one, as many above
 *  the copy.  One that cannot be shown is a file git does not find, which it takes as an empty one. */
static void copy_link_above(const WpeGitcopy *c, int ups, const char *name, size_t len)
{
 char from[WPE_PATH_SIZE], to[WPE_PATH_SIZE], place[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (WPE_FMT_WHOLE(place, "%s", c->folder) != 0 || WPE_FMT_WHOLE(real, "%s", c->common) != 0 ||
     copy_cut(place, ups) != 0 || copy_cut(real, ups) != 0 ||
     WPE_FMT_WHOLE(from, "%s/%.*s", place, (int)len, name) != 0 ||
     WPE_FMT_WHOLE(to, "%s/%.*s", real, (int)len, name) != 0)
  return;
 if (copy_point(from, to) != 0)
  return;                         /* one git does not find */
}

/** copy_above - The files the settings include from beside the git folder ("../shared.cfg") are found from
 *  the copy as well.  Every such name in the text counts: a link nobody follows harms nothing. */
static void copy_above(const WpeGitcopy *c)
{
 const char *p = c->from;
 const size_t up = strlen(COPY_UP);
 size_t len;
 int ups;

 while ((p = strstr(p, COPY_UP)) != NULL) {
  for (ups = 0; strncmp(p, COPY_UP, up) == 0; ups++)
   p += up;
  for (len = strcspn(p, "/\"\r\n"); len && (p[len - 1] == ' ' || p[len - 1] == '\t'); len--)
   ;
  if (len && ups <= COPY_LEVELS)
   copy_link_above(c, ups, p, len);
 }
}

/** copy_folder - Make the folder @path, for this run alone.  Return: 0 or -1. */
static int copy_folder(const char *path)
{
 WpeFileOpOutcome o;

 return wpe_fileop_mkdir(path, COPY_MODE, &o);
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

 if (wpe_path_join(dir, sizeof dir, c->folder, COPY_HOOKS) != 0 || copy_folder(dir) != 0 || !realpath(COPY_SELF, self))
  return -1;
 if (!(d = wpe_read_folder(c->hooks, &ask, &outcome)))
  return 0;                       /* no hooks at all */
 while (rc == 0 && (e = readdir(d)) != NULL) {
  if (wpe_path_join(hook, sizeof hook, c->hooks, e->d_name) != 0 || stat(hook, &st) != 0 || !S_ISREG(st.st_mode) ||
      access(hook, X_OK) != 0)
   continue;
  if (wpe_path_join(link, sizeof link, dir, e->d_name) != 0 || copy_point(link, self) != 0)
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

/** copy_settings - The settings' text into the new file @path.  Return: 0 or -1. */
static int copy_settings(const char *path, const char *text)
{
 WpeWriteAside aside;
 WpeWriteOutcome o;

 return wpe_write_aside_make(&aside, path, WPE_WRITE_NOFOLLOW, text, &o) == 0 &&
        wpe_write_aside_commit(&aside, text, &o) == 0 ? 0 : -1;
}

/** copy_fill - The settings, the links and the hooks into the folder of @c, made just now. */
static int copy_fill(const WpeGitcopy *c)
{
 char path[WPE_PATH_SIZE];

 if (wpe_git_config_path(c->folder, path, sizeof path) != 0 || copy_settings(path, c->from) != 0 ||
     copy_links(c, strrchr(path, '/') + 1) != 0 || copy_hooks(c) != 0)
  return -1;
 copy_above(c);
 return 0;
}

/** copy_is_held - Are the settings of the folder @common read-only here, in a repository the session may work
 *  in?  One that is read-only as a whole lies outside the workspace: the editor writes nothing there, so
 *  nobody is asked, and git says what it says. */
static int copy_is_held(const char *common)
{
 char path[WPE_PATH_SIZE];

 return access(common, W_OK) == 0 && wpe_git_config_path(common, path, sizeof path) == 0 &&
        access(path, W_OK) != 0 && errno == EROFS;
}

/** copy_place - Make the folder of @c, some levels deep in a new one.  Return: 0, or -1 with what was made
 *  named in @c, for wpe_gitcopy_drop. */
static int copy_place(WpeGitcopy *c)
{
 char tmp[WPE_PATH_SIZE], next[WPE_PATH_SIZE];
 int level;

 if (wpe_tmp_base(tmp, sizeof tmp) < 0 || WPE_FMT_WHOLE(c->root, COPY_TEMPLATE, tmp) != 0 || !mkdtemp(c->root) ||
     wpe_tree_identity(c->root, &c->dev, &c->ino) != 0 || WPE_FMT_WHOLE(c->folder, "%s", c->root) != 0) {
  c->root[0] = '\0';
  return -1;
 }
 for (level = 0; level < COPY_LEVELS; level++)
  if (WPE_FMT_WHOLE(next, "%s" COPY_LEVEL, c->folder) != 0 || copy_folder(next) != 0 ||
      WPE_FMT_WHOLE(c->folder, "%s", next) != 0)
   return -1;
 return 0;
}

/** copy_work_tree - The work tree of the repository git works in; a bare one has none, and @c->top stays
 *  empty.  Return: 0, or -1 for a place with no work tree in a repository that is not bare. */
static int copy_work_tree(WpeGitcopy *c, const WpeGitAsk *ask)
{
 static const char *const bare[] = { "rev-parse", "--is-bare-repository", NULL };
 char said[sizeof "false"];

 if (copy_answer(ask, "--show-toplevel", NULL, c->top) == 0)
  return 0;
 c->top[0] = '\0';
 return ask->git(ask->data, bare, said, sizeof said) == 0 && strcmp(said, "true") == 0 ? 0 : -1;
}

int wpe_gitcopy_make(WpeGitcopy *c, const WpeGitAsk *ask)
{
 memset(c, 0, sizeof *c);
 if (copy_answer(ask, "--git-common-dir", NULL, c->common) != 0 || !copy_is_held(c->common) ||
     copy_answer(ask, "--git-dir", NULL, c->gitdir) != 0 || copy_work_tree(c, ask) != 0 ||
     copy_answer(ask, "--git-path", COPY_HOOKS, c->hooks) != 0 || !(c->from = copy_read(c->common)))
  return -1;
 if (copy_place(c) == 0 && copy_fill(c) == 0)
  return 0;
 wpe_gitcopy_drop(c);
 return -1;
}

/** copy_surround - In the child: what sends git to the copy. */
static int copy_surround(const WpeGitcopy *c)
{
 char hooks[WPE_PATH_SIZE];

 return wpe_path_join(hooks, sizeof hooks, c->folder, COPY_HOOKS) || setenv("GIT_DIR", c->gitdir, 1) ||
        (c->top[0] && setenv("GIT_WORK_TREE", c->top, 1)) || setenv("GIT_COMMON_DIR", c->folder, 1) ||
        setenv(COPY_ENV_FOLDER, c->folder, 1) || setenv(COPY_ENV_HOOKS, c->hooks, 1) ||
        wpe_contain_git_copy_settings(hooks) ? -1 : 0;
}

/** copy_become - Become the program @path with the words @argv; a script with no first line is the shell's,
 *  as in git.  Return: the shell's status of a program that did not start, which is said. */
static int copy_become(const char *path, char *const *argv)
{
 char *words[COPY_WORDS + 3];
 int n = 0, i;

 execv(path, argv);
 if (errno != ENOEXEC)
  return wpe_gitfront_say_unstarted(path);
 words[n++] = (char *)WPE_STARTPLAN_SHELL;
 words[n++] = (char *)path;
 for (i = 1; argv[i] && i < COPY_WORDS; i++)
  words[n++] = argv[i];
 words[n] = NULL;
 execv(WPE_STARTPLAN_SHELL, words);
 return wpe_gitfront_say_unstarted(path);
}

/** copy_hush - In the child: what it prints goes to @to, and nothing else is heard of it. */
static int copy_hush(int to)
{
 const int none = open(COPY_NULL, O_RDWR);

 return none >= 0 && dup2(none, 0) >= 0 && dup2(to, 1) >= 0 && dup2(none, 2) >= 0 ? 0 : -1;
}

/** What the keys that end a program did before. */
typedef struct {
 struct sigaction interrupt, quit;
} CopyKeys;

/** copy_keys_back - Let the keys that end a program do what they did. */
static void copy_keys_back(const CopyKeys *was)
{
 sigaction(SIGINT, &was->interrupt, NULL);
 sigaction(SIGQUIT, &was->quit, NULL);
}

/** copy_start - Start the git at @real with the words @argv, on the copy @c when there is one, its output into
 *  @to when that is a descriptor; @was, when not NULL, is how the keys work in it.  Return: the child, or -1. */
static pid_t copy_start(const WpeGitcopy *c, const char *real, char *const *argv, int to, const CopyKeys *was)
{
 const pid_t child = fork();
 int status = COPY_NOT_RUN;

 if (child != 0)
  return child;
 if (was)
  copy_keys_back(was);
 if ((to < 0 || copy_hush(to) == 0) && (!c || copy_surround(c) == 0))
  status = copy_become(real, argv);
 _exit(status);
}

/** copy_wait - The shell's status of @child, once it has ended. */
static int copy_wait(pid_t child)
{
 int status = 0;

 while (child > 0 && waitpid(child, &status, 0) < 0)
  if (errno != EINTR)
   child = -1;
 if (child < 0)
  return COPY_NOT_RUN;
 return WIFEXITED(status) ? WEXITSTATUS(status) : COPY_SIGNALLED + WTERMSIG(status);
}

/** copy_take - Write all that is read from @from into @to. */
static void copy_take(int from, FILE *to)
{
 char part[4096];
 ssize_t got;

 while ((got = read(from, part, sizeof part)) > 0 || (got < 0 && errno == EINTR))
  if (got > 0)
   (void)fwrite(part, 1, (size_t)got, to);   /* one that has no room says so at its end */
}

int wpe_gitcopy_ask(const char *real, char *const *argv, char *out, size_t n)
{
 size_t len;
 char *all;
 const int status = wpe_gitcopy_ask_all(real, argv, &all, &len);

 if (n)
  wpe_fmt_shown(out, n, "%.*s", all ? (int)strcspn(all, "\n") : 0, all ? all : "");
 free(all);
 return status;
}

/** copy_ask_into - Run the git at @real with the words @argv, unheard, its output into @out. */
static int copy_ask_into(const char *real, char *const *argv, FILE *out)
{
 int ends[2];
 pid_t child;

 if (pipe(ends) != 0)
  return COPY_NOT_RUN;
 if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0)
  child = -1;
 else
  child = copy_start(NULL, real, argv, ends[1], NULL);
 close(ends[1]);
 if (child > 0)
  copy_take(ends[0], out);
 close(ends[0]);
 return copy_wait(child);
}

int wpe_gitcopy_ask_all(const char *real, char *const *argv, char **out, size_t *len)
{
 FILE *f;
 int status, lost;

 *out = NULL;
 *len = 0;
 f = open_memstream(out, len);
 if (!f)
  return COPY_NOT_RUN;
 status = copy_ask_into(real, argv, f);
 lost = ferror(f) != 0;
 lost |= fclose(f) != 0;
 if (!lost)
  return status;
 free(*out);
 *out = NULL;
 *len = 0;
 return COPY_NOT_RUN;
}

int wpe_gitcopy_run(const WpeGitcopy *c, const char *real, char *const *argv)
{
 struct sigaction ignore;
 CopyKeys was;
 int status;

 memset(&ignore, 0, sizeof ignore);
 ignore.sa_handler = SIG_IGN;
 sigaction(SIGINT, &ignore, &was.interrupt);   /* Ctrl-C ends git; the folder is still taken away after it */
 sigaction(SIGQUIT, &ignore, &was.quit);
 status = copy_wait(copy_start(c, real, argv, -1, &was));
 copy_keys_back(&was);
 return status;
}

char *wpe_gitcopy_text(const WpeGitcopy *c)
{
 return copy_read(c->folder);
}

/** What one text has in place of a part of the text it was made from: whole lines, all three. */
typedef struct {
 size_t at, end;                  /* the part of the first text */
 const char *text;                /* what stands there now, */
 size_t len;                      /* so long */
} CopyEdit;

/** copy_starts_line - Does a line of @text start at byte @at? */
static int copy_starts_line(const char *text, size_t at)
{
 return at == 0 || text[at - 1] == '\n';
}

/** copy_edit - Where @to differs from @from. */
static CopyEdit copy_edit(const char *from, const char *to)
{
 const size_t nf = strlen(from), nt = strlen(to);
 size_t head = 0, tail = 0, i;
 CopyEdit e;

 for (i = 0; i < nf && i < nt && from[i] == to[i]; i++)
  if (from[i] == '\n')
   head = i + 1;
 for (i = 0; i < nf - head && i < nt - head && from[nf - 1 - i] == to[nt - 1 - i]; i++)
  if (copy_starts_line(from, nf - 1 - i) && copy_starts_line(to, nt - 1 - i))
   tail = i + 1;
 e.at = head;
 e.end = nf - tail;
 e.text = to + head;
 e.len = nt - tail - head;
 return e;
}

/** copy_merged - @from with the edits @a and @b, which must not touch the same lines.  Two that add at one place
 *  are put one behind the other, the one that opens a section of its own last.  Return: a text to free, or NULL. */
static char *copy_merged(const char *from, CopyEdit a, CopyEdit b)
{
 const CopyEdit swap = a;

 if (b.end < a.at || (b.end == a.at && a.len && a.text[0] == '[')) {
  a = b;
  b = swap;
 }
 if (a.end > b.at)
  return NULL;
 return wpe_fmt_dup("%.*s%.*s%.*s%.*s%s", (int)a.at, from, (int)a.len, a.text, (int)(b.at - a.end), from + a.end,
                    (int)b.len, b.text, from + b.end);
}

int wpe_gitcopy_take_up(WpeGitcopy *c)
{
 char *now = copy_read(c->common), *left = copy_read(c->folder), *both = NULL, path[WPE_PATH_SIZE];
 const size_t n = strlen(c->from);

 if (now && left && (!n || c->from[n - 1] == '\n'))
  both = copy_merged(c->from, copy_edit(c->from, now), copy_edit(c->from, left));
 free(left);
 if (!both || wpe_git_config_path(c->folder, path, sizeof path) != 0 || copy_settings(path, both) != 0) {
  free(both);
  free(now);
  return -1;
 }
 free(both);
 free(c->from);
 c->from = now;
 return 0;
}

void wpe_gitcopy_drop(WpeGitcopy *c)
{
 char lost[WPE_PATH_SIZE];

 if (c->root[0] &&
     wpe_tree_drop(c->root, c->dev, c->ino, COPY_MODE, WPE_TREE_DROP_MAX, lost, sizeof lost, NULL) < 0)
 {
  char said[WPE_PATH_SIZE + 64];

  WPE_FMT_SHOWN(said, "git: A folder of this run stays: %s\n", c->root);
  fputs(said, stderr);
 }
 free(c->from);
 memset(c, 0, sizeof *c);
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
 return wpe_contain_git_copy_settings(NULL) == 0 ? copy_become(real, argv) : COPY_NOT_RUN;
}
