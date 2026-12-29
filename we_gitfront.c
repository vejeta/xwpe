/* we_gitfront.c -- xwpe-contain under the name git.  See we_gitfront.h.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
#define GF_GONE       "git: The editor has gone. The repository's settings are as they were."
#define GF_SETTINGS_LARGE "git: The repository's settings file is too large to be changed from here; change it in " \
                          "a terminal. It is as it was."
#define GF_TRIES      5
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

/** gf_git - WpeGitAsk's git: run the real one under the line's options.  Return: its status. */
static int gf_git(void *data, const char *const *words, char *out, size_t n)
{
 const GfLine *l = data;
 char *all[WPE_GITACT_WORDS + 8];
 int count = 0, i;

 for (i = 0; i <= l->options; i++)
  all[count++] = l->argv[i];
 for (i = 0; words[i]; i++)
  all[count++] = (char *)words[i];
 all[count] = NULL;
 return wpe_gitcopy_ask(l->real, all, out, n);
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

/** What became of the settings git left. */
typedef enum { GF_NOT_KEPT, GF_KEPT, GF_AGAIN } GfKept;

/** gf_ask - Say @count texts at the door and wait for the answer; what is no yes is said, but not _AGAIN while
 *  git may start @again. */
static GfKept gf_ask(int count, const char *const *texts, int again)
{
 const int fd = wpe_gitdoor_connect(WPE_GITDOOR_PATH);
 WpeGitdoorMsg answer;
 GfKept kept = GF_NOT_KEPT;

 memset(&answer, 0, sizeof answer);
 if (fd < 0 || wpe_gitdoor_say(fd, count, texts) != 0 || wpe_gitdoor_hear(fd, &answer) != 1 || answer.count < 2)
  gf_say(GF_GONE);
 else if (strcmp(answer.text[0], WPE_GITDOOR_YES) == 0)
  kept = GF_KEPT;
 else if (again && strcmp(answer.text[0], WPE_GITDOOR_AGAIN) == 0)
  kept = GF_AGAIN;
 else
  gf_say(answer.text[1]);
 wpe_gitdoor_forget(&answer);
 if (fd >= 0)
  close(fd);
 return kept;
}

/** gf_keep - Have the editor write the settings the line @l of @argc words left in the copy. */
static GfKept gf_keep(const WpeGitcopy *c, const GfLine *l, int argc, int again)
{
 const char *texts[WPE_GITDOOR_TEXTS];
 char *left = wpe_gitcopy_text(c), cwd[WPE_PATH_SIZE];
 GfKept kept = GF_NOT_KEPT;
 int i, count = WPE_GITDOOR_BARE;

 if (left && strcmp(left, c->from) == 0) {
  free(left);
  return GF_KEPT;
 }
 texts[0] = WPE_GITDOOR_KEEP;
 texts[1] = c->common;
 texts[2] = c->from;
 texts[3] = left;
 if (getcwd(cwd, sizeof cwd)) {
  texts[4] = cwd;
  texts[WPE_GITDOOR_HEAD] = GF_NAME;
  for (i = 1; i < argc; i++)
   texts[WPE_GITDOOR_HEAD + i] = l->argv[i];
  count = WPE_GITDOOR_HEAD + argc;
 }
 if (left && !wpe_gitdoor_takes(count, texts))
  count = WPE_GITDOOR_BARE;       /* the words are only the question's heading */
 if (left && wpe_gitdoor_takes(count, texts))
  kept = gf_ask(count, texts, again);
 else
  gf_say(GF_SETTINGS_LARGE);
 free(left);
 return kept;
}

/** gf_say_rest - Say what the line @l has done beside the settings that were not written, and how it is mended:
 *  nobody takes the whole command for undone. */
static void gf_say_rest(const GfLine *l)
{
 static const struct { const char *command, *sub, *said; } rests[] = {
  { "config", NULL, NULL },
  { "remote", "add", "git: Branches it fetched stay." },
  { "remote", "rename", "git: The remote's branches have the new name already; 'git fetch --all' brings the old ones back." },
  { "remote", "remove", "git: The remote's branches are gone here already; 'git fetch --all' brings them back." },
  { "remote", "rm", "git: The remote's branches are gone here already; 'git fetch --all' brings them back." },
  { "remote", NULL, NULL },
  { "submodule", "add", "git: The submodule's folder and its entry in .gitmodules stay; 'git submodule init' puts it in use." },
  { "submodule", "deinit", "git: The submodule's folder is empty already; 'git submodule update' fills it." },
  { NULL, NULL, "git: What else the command did stays." }
 };
 const char *command = l->argv[l->options + 1], *sub = l->argv[l->options + 2];
 int i;

 for (i = 0; rests[i].command; i++)
  if (strcmp(command, rests[i].command) == 0 && (!rests[i].sub || (sub && strcmp(sub, rests[i].sub) == 0)))
   break;
 if (rests[i].said)
  gf_say(rests[i].said);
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

/** gf_tries - How often may the line run, when others write the settings meanwhile?  What `config` and `remote`
 *  do is the same the second time; anything else runs once. */
static int gf_tries(const GfLine *l)
{
 const char *command = l->argv[l->options + 1];

 return strcmp(command, "config") == 0 || strcmp(command, "remote") == 0 ? GF_TRIES : 1;
}

/** gf_on_copy - Run the line on a copy of the settings, and have the editor write what it left there: the user
 *  is asked then, with the changes in hand.  Return: the status, or -1 when the line is git's own business. */
static int gf_on_copy(const WpeGitAct *act, const GfLine *l, int argc, const WpeGitAsk *ask)
{
 WpeGitcopy copy;
 GfKept kept = GF_AGAIN;
 int tries, status = 0;

 for (tries = gf_tries(l); kept == GF_AGAIN; tries--) {
  if (wpe_gitcopy_make(&copy, ask) != 0)
   return -1;
  if ((act->opens & WPE_GITACT_MODULES) && strcmp(l->argv[l->options + 2], "add") == 0)
   status = gf_submodule_clone(l, argc);
  kept = GF_KEPT;
  if (!status) {
   status = wpe_gitcopy_run(&copy, l->real, l->argv);
   kept = gf_keep(&copy, l, argc, tries > 1);
  }
  wpe_gitcopy_drop(&copy);
 }
 if (kept == GF_KEPT || status)
  return status;
 gf_say_rest(l);
 return 1;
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
