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
#include "we_gitscan.h"
#include "we_path.h"
#include "we_seen.h"

#define GF_NAME       "git"
#define GF_LINK_HEAD  "git-"
#define GF_SELF       "/proc/self/exe"
#define GF_GONE       "git: The editor has gone. The repository's settings are as they were."
#define GF_SETTINGS_LARGE "git: The repository's settings file is too large to be changed from here; change it in " \
                          "a terminal. It is as it was."
#define GF_MODULE_KEY  "path"
#define GF_MODULE_MODE "160000 "      /* how git's index names a submodule */
#define GF_ENV_USER   "GIT_PROTOCOL_FROM_USER"   /* "0": the address is a repository's, not one he typed */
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

/** A command line in the making: git, the options of the user's line, and what is added.  It has room for a few
 *  words more than the user's. */
typedef struct {
 char *argv[WPE_GITACT_WORDS + 16];
 int n;
} GfWords;

/** gf_add - One more word for @w. */
static void gf_add(GfWords *w, const char *word)
{
 w->argv[w->n++] = (char *)word;
 w->argv[w->n] = NULL;
}

/** gf_begin - Begin @w with git, the options of the line @l and the words @words, up to a NULL. */
static void gf_begin(GfWords *w, const GfLine *l, const char *const *words)
{
 int i;

 w->n = 0;
 for (i = 0; i <= l->options; i++)
  gf_add(w, l->argv[i]);
 for (i = 0; words[i]; i++)
  gf_add(w, words[i]);
}

/** gf_git - WpeGitAsk's git: run the real one under the line's options.  Return: its status. */
static int gf_git(void *data, const char *const *words, char *out, size_t n)
{
 const GfLine *l = data;
 GfWords w;

 gf_begin(&w, l, words);
 return wpe_gitcopy_ask(l->real, w.argv, out, n);
}

/** gf_sub - Where the subcommand of the line stands, as in `submodule --quiet add`; 0 when it has none. */
static int gf_sub(const GfLine *l)
{
 int i = l->options + 1;

 if (!l->argv[i])
  return 0;
 for (i++; l->argv[i] && l->argv[i][0] == '-'; i++)
  ;
 return l->argv[i] ? i : 0;
}

/** gf_is - Is the line the act `@command @sub`? */
static int gf_is(const GfLine *l, const char *command, const char *sub)
{
 const int at = gf_sub(l);

 return at && strcmp(l->argv[l->options + 1], command) == 0 && strcmp(l->argv[at], sub) == 0;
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

/** gf_elsewhere - Is git told by its environment to keep its settings somewhere else (as the children of a git on a
 *  copy are), or given settings beside them?  GIT_DIR and GIT_WORK_TREE only name the repository, as a hook's git
 *  is told: git answers for them when it is asked where its settings are. */
static int gf_elsewhere(void)
{
 return getenv("GIT_COMMON_DIR") || getenv("GIT_CONFIG") || getenv("GIT_CONFIG_COUNT");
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
  { "submodule", "update", "git: The submodules' folders are filled already; 'git submodule init' puts them in use." },
  { "submodule", "init", NULL },
  { "submodule", "deinit", "git: The submodule's folder is empty already; 'git submodule update' fills it." },
  { NULL, NULL, "git: What else the command did stays." }
 };
 const char *command = l->argv[l->options + 1];
 int i;

 for (i = 0; rests[i].command; i++)
  if (rests[i].sub ? gf_is(l, rests[i].command, rests[i].sub) : strcmp(command, rests[i].command) == 0)
   break;
 if (rests[i].said)
  gf_say(rests[i].said);
}

/** gf_clone - Run the clone @w of a submodule whose address the repository names, held to the kinds of address git
 *  takes from one.  Return: its status. */
static int gf_clone(const GfLine *l, const GfWords *w)
{
 int status = GF_NOT_RUN;

 if (setenv(GF_ENV_USER, "0", 1) == 0)
  status = wpe_gitcopy_run(NULL, l->real, w->argv);
 (void)unsetenv(GF_ENV_USER);
 return status;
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
 static const char *const clone[] = { "clone", NULL };
 char *url = NULL, *path = NULL;
 GfWords words;
 int i, plain = 0;

 gf_begin(&words, l, clone);
 for (i = gf_sub(l) + 1; i < argc; i++) {
  char *w = l->argv[i];
  const int option = !plain && w[0] == '-';

  if (option && strcmp(w, "--") == 0) {
   plain = 1;
  } else if (option && (strcmp(w, "-b") == 0 || strcmp(w, "--branch") == 0 || strcmp(w, "--depth") == 0 ||
                        strcmp(w, "--reference") == 0) && i + 1 < argc) {
   gf_add(&words, w);
   gf_add(&words, l->argv[++i]);
  } else if (option && strcmp(w, "--name") == 0) {
   i++;
  } else if (option && (strcmp(w, "-q") == 0 || strcmp(w, "--quiet") == 0)) {
   gf_add(&words, w);
  } else if (!option && !url) {
   url = w;
  } else if (!option) {
   path = w;
  }
 }
 if (!url || strncmp(url, "./", 2) == 0 || strncmp(url, "../", 3) == 0 || (path && access(path, F_OK) == 0))
  return 0;                       /* git's own word on it: a relative one is looked up from the remote */
 gf_add(&words, "--");
 gf_add(&words, url);
 if (path)
  gf_add(&words, path);
 return wpe_gitcopy_run(NULL, l->real, words.argv);
}

/** What the line of a `submodule update` says. */
typedef struct {
 GfWords clone;                   /* the clone it wants for a submodule that is not here, up to the address */
 GfWords init, list;              /* its `submodule init`; which entries of the index its paths name */
} GfUpdate;

/** gf_update_read - Read the line @l of @argc words into @u. */
static void gf_update_read(const GfLine *l, int argc, GfUpdate *u)
{
 static const char *const clone[] = { "clone", NULL }, *const init[] = { "submodule", NULL },
                          *const list[] = { "ls-files", "-s", "-z", "--full-name", "--", NULL };
 int i, plain = 0, paths = 0, quiet = 0;

 for (i = l->options + 2; i < argc && strcmp(l->argv[i], "--") != 0; i++)
  quiet |= strcmp(l->argv[i], "-q") == 0 || strcmp(l->argv[i], "--quiet") == 0;
 gf_begin(&u->clone, l, clone);
 gf_begin(&u->init, l, init);
 if (quiet) {
  gf_add(&u->clone, "--quiet");
  gf_add(&u->init, "--quiet");
 }
 gf_add(&u->init, "init");
 gf_add(&u->init, "--");
 gf_begin(&u->list, l, list);
 for (i = gf_sub(l) + 1; i < argc; i++) {
  const char *w = l->argv[i];

  if (plain || w[0] != '-') {
   gf_add(&u->init, w);
   gf_add(&u->list, w);
   paths++;
  } else if (strcmp(w, "--") == 0) {
   plain = 1;
  } else if ((strcmp(w, "--depth") == 0 || strcmp(w, "--filter") == 0 || strcmp(w, "--reference") == 0) && i + 1 < argc) {
   gf_add(&u->clone, w);
   gf_add(&u->clone, l->argv[++i]);
  } else if (strcmp(w, "-j") == 0 || strcmp(w, "--jobs") == 0) {
   i++;
  } else if (strncmp(w, "--depth=", 8) == 0 || strncmp(w, "--filter=", 9) == 0) {
   gf_add(&u->clone, w);
  }
 }
 if (!paths)
  gf_add(&u->list, ":(top)");
 gf_add(&u->clone, "--");
}

/** gf_listed - Does the listing @list of @len bytes ("<mode> <name> <stage>\t<path>", a zero byte behind each)
 *  hold the submodule at @path? */
static int gf_listed(const char *list, size_t len, const char *path)
{
 const char *p, *tab;

 for (p = list; p < list + len; p += strlen(p) + 1)
  if (strncmp(p, GF_MODULE_MODE, strlen(GF_MODULE_MODE)) == 0 && (tab = strchr(p, '\t')) && strcmp(tab + 1, path) == 0)
   return 1;
 return 0;
}

/** gf_module_setting - The setting @key of the submodule whose entry begins with @head ("submodule.<name>."), in
 *  the copy @c when there is one.  Return: 0, or git's status when there is none. */
static int gf_module_setting(const WpeGitcopy *c, const GfLine *l, const char *head, const char *key, char *out, size_t n)
{
 static const char *const get[] = { "config", "--includes", "--get", NULL };
 char name[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 GfWords w;

 if (WPE_FMT_WHOLE(name, "%s%s", head, key) != 0 || (c && wpe_git_config_path(c->folder, file, sizeof file) != 0))
  return GF_NOT_RUN;
 gf_begin(&w, l, get);
 if (c) {
  gf_add(&w, "--file");
  gf_add(&w, file);
 }
 gf_add(&w, name);
 return wpe_gitcopy_ask(l->real, w.argv, out, n);
}

/** gf_module_fetch - Clone the submodule at @path of the work tree @top into its own folder, when it is in use and
 *  not here yet.  Return: the status of the clone, 0 when none was needed. */
static int gf_module_fetch(const WpeGitcopy *c, const GfLine *l, const GfUpdate *u, const char *top, const char *head,
                           const char *path)
{
 char place[WPE_PATH_SIZE], git[WPE_PATH_SIZE], said[WPE_PATH_SIZE];
 GfWords w = u->clone;

 if (wpe_path_join(place, sizeof place, top, path) != 0 || wpe_path_join(git, sizeof git, place, ".git") != 0 ||
     access(git, F_OK) == 0)
  return 0;
 if ((gf_module_setting(c, l, head, "update", said, sizeof said) == 0 && strcmp(said, "none") == 0) ||
     (gf_module_setting(c, l, head, "active", said, sizeof said) == 0 && strcmp(said, "false") == 0) ||
     gf_module_setting(c, l, head, "url", said, sizeof said) != 0)
  return 0;                       /* git leaves this one out */
 gf_add(&w, said);
 gf_add(&w, place);
 return gf_clone(l, &w);
}

/**
 * gf_modules_fetch - Bring every submodule that the line @l updates and that is not here into its own folder,
 * for the reason of gf_submodule_clone; git then finds it and puts it at its commit.
 *
 * @c: the copy whose settings name the submodules, or NULL for the repository's own.
 * Return: the status of the first clone that failed, 0 when none did.
 */
static int gf_modules_fetch(const WpeGitcopy *c, const GfLine *l, const GfUpdate *u)
{
 static const char *const where[] = { "rev-parse", "--show-toplevel", NULL };
 static const char *const paths[] = { "config", "-z", "--file", NULL };
 char top[WPE_PATH_SIZE], file[WPE_PATH_SIZE], *all = NULL, *list = NULL, *p, *path;
 size_t len = 0, listed = 0;
 GfWords w;
 int status = 0;

 if (gf_git((void *)l, where, top, sizeof top) != 0 || wpe_path_join(file, sizeof file, top, ".gitmodules") != 0)
  return 0;
 gf_begin(&w, l, paths);
 gf_add(&w, file);
 gf_add(&w, "--get-regexp");
 gf_add(&w, "^submodule\\..*\\." GF_MODULE_KEY "$");
 if (wpe_gitcopy_ask_all(l->real, w.argv, &all, &len) == 0 &&
     wpe_gitcopy_ask_all(l->real, u->list.argv, &list, &listed) == 0)
  for (p = all; status == 0 && p < all + len; p = path + strlen(path) + 1) {
   path = strchr(p, '\n');
   if (!path)
    break;
   path[-(int)strlen(GF_MODULE_KEY)] = '\0';   /* "submodule.<name>." stays */
   path++;
   if (gf_listed(list, listed, path))
    status = gf_module_fetch(c, l, u, top, p, path);
  }
 free(all);
 free(list);
 return status;
}

/** gf_prepare - What has to be there before the line @l runs on the copy @c.  Return: 0, or the status of what
 *  failed. */
static int gf_prepare(const WpeGitcopy *c, const GfLine *l, int argc)
{
 GfUpdate u;
 int status;

 if (gf_is(l, "submodule", "add"))
  return gf_submodule_clone(l, argc);
 if (!gf_is(l, "submodule", "update"))
  return 0;
 gf_update_read(l, argc, &u);
 status = wpe_gitcopy_run(c, l->real, u.init.argv);   /* the addresses, as git makes them from .gitmodules */
 return status ? status : gf_modules_fetch(c, l, &u);
}

/** gf_reaches - Can a git on a copy do the act @act of @l, or does it write a held name beside the settings? */
static int gf_reaches(const WpeGitAct *act, const GfLine *l)
{
 return act->cls != WPE_GITACT_PASS && !(act->opens & (WPE_GITACT_INFO | WPE_GITACT_WORKTREE)) &&
        !gf_is(l, "submodule", "absorbgitdirs");
}

/** gf_tries - How often may the line run, when others write the settings meanwhile?  What `config` and `remote`
 *  do is the same the second time; anything else runs once. */
static int gf_tries(const GfLine *l)
{
 const char *command = l->argv[l->options + 1];

 return strcmp(command, "config") == 0 || strcmp(command, "remote") == 0 ? GF_TRIES : 1;
}

/** gf_keep_once - gf_keep for a line that cannot run again: settings that others wrote meanwhile are taken up under
 *  what git left, and it is judged anew. */
static GfKept gf_keep_once(WpeGitcopy *c, const GfLine *l, int argc)
{
 GfKept kept = gf_keep(c, l, argc, 1);
 int tries;

 for (tries = GF_TRIES - 1; kept == GF_AGAIN && tries > 0 && wpe_gitcopy_take_up(c) == 0; tries--)
  kept = gf_keep(c, l, argc, 1);
 return kept == GF_AGAIN ? gf_keep(c, l, argc, 0) : kept;      /* the editor's sentence is said then */
}

/** gf_on_copy - Run the line on a copy of the settings, and have the editor write what it left there: the user
 *  is asked then, with the changes in hand.  Return: the status, or -1 when the line is git's own business. */
static int gf_on_copy(const GfLine *l, int argc, const WpeGitAsk *ask)
{
 WpeGitcopy copy;
 GfKept kept = GF_AGAIN;
 int tries, status = 0;

 for (tries = gf_tries(l); kept == GF_AGAIN; tries--) {
  if (wpe_gitcopy_make(&copy, ask) != 0)
   return -1;
  status = gf_prepare(&copy, l, argc);
  kept = GF_KEPT;
  if (!status) {
   status = wpe_gitcopy_run(&copy, l->real, l->argv);
   kept = gf_tries(l) > 1 ? gf_keep(&copy, l, argc, tries > 1) : gf_keep_once(&copy, l, argc);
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
 GfUpdate update;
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
 if (gf_reaches(&act, &line))
  return gf_on_copy(&line, argc, &ask);
 if (!gf_is(&line, "submodule", "update"))
  return -1;
 gf_update_read(&line, argc, &update);
 status = gf_modules_fetch(NULL, &line, &update);   /* in use since an earlier `init`: no setting changes */
 return status ? status : -1;
}

int wpe_gitfront_say_unstarted(const char *path)
{
 const int why = errno;
 char said[GF_SAY_MAX];

 WPE_FMT_SHOWN(said, "git: cannot start %s: %s\n", path ? path : GF_NAME, strerror(why));
 fputs(said, stderr);
 return why == ENOENT ? GF_NOT_FOUND : GF_NOT_RUN;
}
