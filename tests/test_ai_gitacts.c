/* @scenario SC-ai-git-acts-unit
 * test_ai_gitacts.c -- which git command lines write a repository's settings (we_gitacts.c). */
#include <stdio.h>
#include <string.h>
#include "linebuf.h"
#include "../we_gitacts.h"

#define LINE_MAX_WORDS 32
#define TEXT_MAX 512

static int failures;

/* What the stand-in git answers: a repository with a remote "origin" that alone has "dev". */
typedef struct {
 int auto_setup, push_auto, has_upstream;
 int bare;                        /* the folder is a git folder itself, with no .git in it */
 int from_environment;            /* a repository GIT_DIR names, and none in the folder */
} Repo;

static int says(char *out, size_t n, const char *line)
{
 snprintf(out, n, "%s", line);
 return 0;
}

static int fake_git(void *data, const char *const *w, char *out, size_t n)
{
 const Repo *r = data;

 if (strcmp(w[0], "config") == 0 && strcmp(w[2], "branch.autoSetupMerge") == 0)
  return r->auto_setup ? says(out, n, "always") : 1;
 if (strcmp(w[0], "config") == 0 && strcmp(w[2], "push.autoSetupRemote") == 0)
  return r->push_auto ? says(out, n, "true") : 1;
 if (strcmp(w[0], "config") == 0 && strcmp(w[2], "alias.co") == 0)
  return says(out, n, "checkout -q");
 if (strcmp(w[0], "config") == 0 && strcmp(w[2], "alias.up") == 0)
  return says(out, n, "remote add \"my up\"");
 if (strcmp(w[0], "config") == 0 && strcmp(w[2], "alias.sh") == 0)
  return says(out, n, "!git config a.b c");
 if (strcmp(w[0], "rev-parse") == 0 && strcmp(w[1], "--symbolic-full-name") == 0)
  return strcmp(w[2], "origin/dev") == 0 ? says(out, n, "refs/remotes/origin/dev") : 1;
 if (strcmp(w[0], "rev-parse") == 0 && strcmp(w[1], "--abbrev-ref") == 0)
  return r->has_upstream ? says(out, n, "origin/main") : 1;
 if (strcmp(w[0], "rev-parse") == 0 && strcmp(w[1], "--resolve-git-dir") == 0)
  return !r->from_environment && strcmp(w[2], r->bare ? "." : ".git") == 0 ? says(out, n, w[2]) : 128;
 /* where the folder of a line's word lies, seen from git's own: "./" and /here/repo are the same folder */
 if (strcmp(w[0], "rev-parse") == 0 && strcmp(w[1], "--path-format=absolute") == 0)
  return says(out, n, strcmp(w[2], "--git-dir") == 0 ? "/here/repo/.git" : "");
 if (strcmp(w[0], "-C") == 0 && w[2] && strcmp(w[2], "rev-parse") == 0) {
  const int same = strcmp(w[1], "./") == 0 || strcmp(w[1], "/here/repo") == 0;

  return says(out, n, strcmp(w[4], "--git-dir") != 0 ? (same ? "" : "sub/") : "/here/repo/.git");
 }
 /* git looks upwards and at GIT_DIR: from any folder asked about, it finds a repository */
 if ((strcmp(w[0], "rev-parse") == 0 && strcmp(w[1], "--git-dir") == 0) || strcmp(w[0], "-C") == 0)
  return says(out, n, ".git");
 if (strcmp(w[0], "show-ref") == 0)
  return strcmp(w[2], "refs/heads/main") == 0 ? 0 : 1;
 if (strcmp(w[0], "for-each-ref") == 0)
  return strcmp(w[2], "refs/remotes/*/dev") == 0 ? says(out, n, "abc refs/remotes/origin/dev") : 0;
 return 1;
}

static int fake_held(void *data, const char *name)
{
 (void)data;
 return strcmp(name, "old") == 0;
}

/** words - Cut @line at its spaces into @argv, "git" first. */
static int words(const char *line, char *text, char **argv)
{
 int argc = 0;
 char *w;

 snprintf(text, TEXT_MAX, "git %s", line);
 for (w = strtok(text, " "); w && argc < LINE_MAX_WORDS - 1; w = strtok(NULL, " "))
  argv[argc++] = w;
 argv[argc] = NULL;
 return argc;
}

typedef struct {
 WpeGitActClass cls;
 unsigned opens;
 const char *line;
} Row;

#define P WPE_GITACT_PASS
#define T WPE_GITACT_TRACKING
#define S WPE_GITACT_SETTINGS
#define C WPE_GITACT_CONFIG
#define M (WPE_GITACT_CONFIG | WPE_GITACT_MODULES)
#define I (WPE_GITACT_CONFIG | WPE_GITACT_INFO)
#define W WPE_GITACT_WORKTREE

static const Row rows[] = {
 { S, C, "config user.name x" }, { S, C, "config --add a.b c" }, { S, C, "config --unset a.b" },
 { S, C, "config set a.b c" }, { S, C, "config unset a.b" }, { S, C, "config --edit" },
 { S, C, "config rename-section a b" }, { S, C, "-C sub config --local a.b c" },
 { S, C, "remote add up URL" }, { S, C, "remote -v add up URL" }, { S, C, "remote rename a b" },
 { S, C, "remote remove a" }, { S, C, "remote rm a" }, { S, C, "remote set-url a URL" },
 { S, C, "remote set-branches a x" },
 { S, M, "submodule add URL sub" }, { S, M, "submodule init" }, { S, M, "submodule update --init" },
 { S, M, "submodule deinit sub" }, { S, M, "submodule sync" }, { S, M, "submodule set-url sub URL" },
 { S, M, "submodule set-branch --branch x sub" }, { S, M, "submodule absorbgitdirs" },
 { S, I, "sparse-checkout set src" }, { S, I, "sparse-checkout disable" },
 { S, C, "maintenance register" }, { S, C, "maintenance start" },
 { S, C, "init" }, { S, C, "init ." }, { S, C, "init -q" }, { S, C, "-C sub init" },
 { S, W, "worktree remove old" }, { S, W, "worktree move old elsewhere" }, { S, W, "worktree lock old" },
 { S, C, "-c core.sshCommand=x push -u origin HEAD" }, { S, C, "push -u URL:x HEAD" },
 { S, C, "push --receive-pack=x -u origin HEAD" }, { S, C, "fetch --set-upstream ../other main" },
 { T, C, "push -u origin HEAD" }, { T, C, "push --set-upstream origin main" },
 { T, C, "fetch --set-upstream origin main" }, { T, C, "pull --set-upstream origin main" },
 { T, C, "branch -u origin/main" }, { T, C, "branch --set-upstream-to=origin/main" },
 { T, C, "branch --unset-upstream" }, { T, C, "branch -t x origin/dev" }, { T, C, "branch -m a b" },
 { T, C, "branch -M b" }, { T, C, "branch -c a b" }, { T, C, "branch -d plain" },
 { T, C, "branch -D a b" }, { T, C, "branch x origin/dev" },
 { T, C, "checkout -b tr origin/dev" }, { T, C, "checkout -t origin/dev" }, { T, C, "switch -c tr origin/dev" },
 { T, C, "switch dev" }, { T, C, "checkout dev" }, { T, C, "checkout -b tr dev" },
 { T, C, "worktree add wt dev" }, { T, C, "worktree add -b nb wt origin/dev" },
 /* forty and more lines that pass */
 { P, 0, "status" }, { P, 0, "commit -m x" }, { P, 0, "stash" }, { P, 0, "fetch" }, { P, 0, "gc" },
 { P, 0, "repack -ad" }, { P, 0, "add f" }, { P, 0, "log --oneline" }, { P, 0, "diff" },
 { P, 0, "branch" }, { P, 0, "branch -a" }, { P, 0, "branch x" }, { P, 0, "tag -d v1" },
 { P, 0, "branch --contains HEAD" }, { P, 0, "branch --no-track x origin/dev" },
 { P, 0, "checkout -b y" }, { P, 0, "checkout main" }, { P, 0, "checkout -- dev" }, { P, 0, "checkout ." },
 { P, 0, "checkout HEAD f" }, { P, 0, "switch main" }, { P, 0, "switch --detach origin/dev" },
 { P, 0, "switch -c y" }, { P, 0, "push" }, { P, 0, "push origin HEAD" }, { P, 0, "push --tags" },
 { P, 0, "pull" }, { P, 0, "remote" }, { P, 0, "remote -v" }, { P, 0, "remote show origin" },
 { P, 0, "remote get-url origin" }, { P, 0, "remote prune origin" }, { P, 0, "remote update" },
 { P, 0, "config --get a.b" }, { P, 0, "config a.b" }, { P, 0, "config -l" }, { P, 0, "config list" },
 { P, 0, "config get a.b" }, { P, 0, "config --global a.b c" }, { P, 0, "config --file f a.b c" },
 { P, 0, "config --file=f a.b c" }, { P, 0, "submodule" }, { P, 0, "submodule status" },
 { P, 0, "submodule update" }, { P, 0, "sparse-checkout list" }, { P, 0, "maintenance run" },
 { P, 0, "init newdir" }, { P, 0, "init sub" }, { P, 0, "init ../other" }, { P, 0, "init -q new" },
 { P, 0, "init --bare new" }, { P, 0, "init --template t new" }, { P, 0, "-C sub init new" },
 { P, 0, "init --bare" }, { P, 0, "init --bare ." }, { P, 0, "--bare init" },
 { P, 0, "clone URL sub" }, { P, 0, "-C sub clone -q URL new" }, { P, 0, "worktree list" }, { P, 0, "worktree add -b nb wt" },
 { P, 0, "worktree add wt" }, { P, 0, "worktree remove wt" }, { P, 0, "remote add --help" },
 { P, 0, "--version" }, { P, 0, "frobnicate" }
};

static void every_line_of_the_table(void)
{
 Repo repo = { 0, 0, 0 };
 WpeGitAsk ask = { fake_git, fake_held, NULL };
 char text[TEXT_MAX], *argv[LINE_MAX_WORDS];
 size_t i;

 ask.data = &repo;
 for (i = 0; i < sizeof rows / sizeof *rows; i++) {
  int argc = words(rows[i].line, text, argv);
  WpeGitAct a = wpe_gitact_judge(argc, argv, &ask);

  if (a.cls != rows[i].cls || a.opens != rows[i].opens) {
   fprintf(stderr, "git %s: class %d opens %u, wanted %d %u\n", rows[i].line, a.cls, a.opens,
           rows[i].cls, rows[i].opens);
   failures++;
  }
 }
}

/** judged - The class of "git @line" for the repository @r (NULL: by the words alone). */
static WpeGitActClass judged(const char *line, Repo *r)
{
 WpeGitAsk ask = { fake_git, fake_held, NULL };
 char text[TEXT_MAX], *argv[LINE_MAX_WORDS];
 int argc = words(line, text, argv);

 ask.data = r;
 return wpe_gitact_judge(argc, argv, r ? &ask : NULL).cls;
}

#define CHECK(cond) \
  do { if (!(cond)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

/* init writes held settings only in the repository of its own folder; one anywhere else is git's own. */
static void init_asks_only_for_the_repository_it_is_in(void)
{
 Repo bare = { 0, 0, 0, 1, 0 }, by_environment = { 0, 0, 0, 0, 1 };

 CHECK(judged("init --bare", &bare) == S);
 CHECK(judged("init --bare .", &bare) == S);
 CHECK(judged("--bare init", &bare) == S);
 CHECK(judged("init", &bare) == P);                  /* it makes a new one in .git */
 CHECK(judged("init", &by_environment) == P);
 CHECK(judged("init new", &by_environment) == P);
}

/* The folder counts, not how the line spells it. */
static void init_knows_its_own_folder_however_it_is_spelled(void)
{
 Repo repo = { 0, 0, 0, 0, 0 };

 CHECK(judged("init ./", &repo) == S);
 CHECK(judged("init /here/repo", &repo) == S);
 CHECK(judged("init -q /here/repo", &repo) == S);
 CHECK(judged("init sub", &repo) == P);
}

static void the_users_settings_count(void)
{
 Repo always = { 1, 0, 0 }, sends = { 0, 1, 0 }, sent = { 0, 1, 1 };

 CHECK(judged("checkout -b y", &always) == T);
 CHECK(judged("branch x", &always) == T);
 CHECK(judged("push", &sends) == T);
 CHECK(judged("push", &sent) == P);
}

/* By the words alone a line that asks is already known, and the rest can only be narrowed. */
static void words_alone_are_never_less_careful(void)
{
 size_t i;

 for (i = 0; i < sizeof rows / sizeof *rows; i++) {
  WpeGitActClass alone = judged(rows[i].line, NULL);

  if (rows[i].cls == S ? alone != S : rows[i].cls == T && alone == P) {
   fprintf(stderr, "git %s: by the words alone class %d\n", rows[i].line, alone);
   failures++;
  }
 }
}

static void a_plain_alias_is_judged_by_its_words(void)
{
 Repo repo = { 0, 0, 0 };
 WpeGitAsk ask = { fake_git, fake_held, NULL };
 char text[TEXT_MAX], alias[TEXT_MAX], *argv[LINE_MAX_WORDS], *out[WPE_GITACT_WORDS + 1];
 int argc, n;

 ask.data = &repo;
 argc = words("co -b tr origin/dev", text, argv);
 n = wpe_gitact_alias(argc, argv, &ask, out, alias, sizeof alias);
 CHECK(n == 6 && strcmp(out[1], "checkout") == 0 && strcmp(out[5], "origin/dev") == 0);
 CHECK(wpe_gitact_judge(n, out, &ask).cls == T);
 argc = words("up URL", text, argv);
 n = wpe_gitact_alias(argc, argv, &ask, out, alias, sizeof alias);
 CHECK(n == 5 && strcmp(out[3], "my up") == 0 && wpe_gitact_judge(n, out, &ask).cls == S);
 argc = words("sh", text, argv);
 CHECK(wpe_gitact_alias(argc, argv, &ask, out, alias, sizeof alias) == 0);
 argc = words("status", text, argv);
 CHECK(wpe_gitact_alias(argc, argv, &ask, out, alias, sizeof alias) == 0);
}

int main(void)
{
 every_line_of_the_table();
 init_asks_only_for_the_repository_it_is_in();
 init_knows_its_own_folder_however_it_is_spelled();
 the_users_settings_count();
 words_alone_are_never_less_careful();
 a_plain_alias_is_judged_by_its_words();
 if (failures) {
  fprintf(stderr, "%d failed\n", failures);
  return 1;
 }
 puts("test_ai_gitacts: ok");
 return 0;
}
