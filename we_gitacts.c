/* we_gitacts.c -- the table of the git command lines that write a repository's settings.
 * See we_gitacts.h.
 */
#include <string.h>

#include "we_fmt.h"
#include "we_gitacts.h"

#define GA_LINE 512   /* one line of git's answers */

/* The line being judged: the words after the command word. */
typedef struct {
 int argc;                        /* words after the command */
 char *const *argv;               /* the first of them */
 int risky;                       /* an option before the command changes what git runs */
 int bare;                        /* --bare before the command: the folder is the git folder */
 const WpeGitAsk *ask;
} GaLine;

/** ga_is - Is @word one of the space separated words of @list? */
static int ga_is(const char *word, const char *list)
{
 size_t n = strlen(word), len;

 for (; *list; list += len + (list[len] == ' ')) {
  len = strcspn(list, " ");
  if (len == n && strncmp(list, word, len) == 0)
   return 1;
 }
 return 0;
}

/** ga_starts - Does @word begin with @head? */
static int ga_starts(const char *word, const char *head)
{
 return strncmp(word, head, strlen(head)) == 0;
}

/** ga_short - Is @word a cluster of short options that holds one of @letters? */
static int ga_short(const char *word, const char *letters)
{
 return word[0] == '-' && word[1] != '-' && strpbrk(word + 1, letters) != NULL;
}

/** ga_has - Is one of the words of @list (long options, or whole words) among the line's words before "--"? */
static int ga_has(const GaLine *l, const char *list)
{
 int i;

 for (i = 0; i < l->argc && strcmp(l->argv[i], "--") != 0; i++)
  if (ga_is(l->argv[i], list))
   return 1;
 return 0;
}

/** ga_has_short - Is one of the short options @letters among the line's words before "--"? */
static int ga_has_short(const GaLine *l, const char *letters)
{
 int i;

 for (i = 0; i < l->argc && strcmp(l->argv[i], "--") != 0; i++)
  if (ga_short(l->argv[i], letters))
   return 1;
 return 0;
}

/** ga_takes_letter - Is the short option @letter one of @valued? */
static int ga_takes_letter(char letter, const char *valued)
{
 const char one[] = { '-', letter, '\0' };

 return ga_is(one, valued);
}

/** ga_takes_next -Does the option @word take the next word as its value: one of @valued, or short ones joined
 *  to one word ("-qb dev") of which the last does?  "-bdev" carries its value itself. */
static int ga_takes_next(const char *word, const char *valued)
{
 const char *p;

 if (ga_is(word, valued))
  return 1;
 if (word[1] == '-')
  return 0;
 for (p = word + 1; *p; p++)
  if (ga_takes_letter(*p, valued))
   return p[1] == '\0';
 return 0;
}

/** ga_plain - The @nth word that is no option (0 the first), skipping the values of @valued; or NULL. */
static const char *ga_plain(const GaLine *l, int nth, const char *valued)
{
 int i, options = 1;

 for (i = 0; i < l->argc; i++) {
  if (options && strcmp(l->argv[i], "--") == 0) {
   options = 0;
   continue;
  }
  if (options && l->argv[i][0] == '-' && l->argv[i][1]) {
   i += ga_takes_next(l->argv[i], valued);
   continue;
  }
  if (nth-- == 0)
   return l->argv[i];
 }
 return NULL;
}

/** ga_git - The exit status of git run with up to three words; @out: its first line. */
static int ga_git(const GaLine *l, const char *a, const char *b, const char *c, char *out, size_t n)
{
 const char *words[4];

 words[0] = a;
 words[1] = b;
 words[2] = c;
 words[3] = NULL;
 out[0] = '\0';
 return l->ask->git(l->ask->data, words, out, n);
}

static WpeGitAct ga_act(WpeGitActClass cls, unsigned opens)
{
 WpeGitAct a;

 a.cls = cls;
 a.opens = cls == WPE_GITACT_PASS ? 0 : opens;
 a.worktree = NULL;
 return a;
}

#define GA_PASS      ga_act(WPE_GITACT_PASS, 0)
#define GA_SETTINGS  ga_act(WPE_GITACT_SETTINGS, WPE_GITACT_CONFIG)
#define GA_TRACKING  ga_act(WPE_GITACT_TRACKING, WPE_GITACT_CONFIG)

/* ---- config ------------------------------------------------------------- */

#define GA_CONFIG_VALUED   "-f --file --blob --type --default --comment --value --url"
#define GA_CONFIG_AWAY     "--global --system --file -f --blob"
#define GA_CONFIG_READS    "--get --get-all --get-regexp --get-urlmatch --get-color --get-colorbool --list -l"
#define GA_CONFIG_WRITES   "--unset --unset-all --add --replace-all --rename-section --remove-section --edit -e"

/** ga_config - config: writes the repository's file, unless it reads or names another file. */
static WpeGitAct ga_config(const GaLine *l)
{
 const char *first = ga_plain(l, 0, GA_CONFIG_VALUED);
 int i;

 if (ga_has(l, GA_CONFIG_AWAY))
  return GA_PASS;
 for (i = 0; i < l->argc; i++)
  if (ga_starts(l->argv[i], "--file=") || ga_starts(l->argv[i], "--blob="))
   return GA_PASS;
 if (ga_has(l, GA_CONFIG_WRITES))
  return GA_SETTINGS;
 if (ga_has(l, GA_CONFIG_READS) || !first || ga_is(first, "list get"))
  return GA_PASS;
 if (ga_is(first, "set unset rename-section remove-section edit"))
  return GA_SETTINGS;
 return ga_plain(l, 1, GA_CONFIG_VALUED) ? GA_SETTINGS : GA_PASS;
}

/* ---- the other acts that always ask -------------------------------------- */

static WpeGitAct ga_remote(const GaLine *l)
{
 const char *sub = ga_plain(l, 0, "");

 return sub && ga_is(sub, "add rename remove rm set-url set-branches") ? GA_SETTINGS : GA_PASS;
}

static WpeGitAct ga_submodule(const GaLine *l)
{
 const char *sub = ga_plain(l, 0, "");

 if (!sub)
  return GA_PASS;
 if (ga_is(sub, "add init deinit sync set-url set-branch absorbgitdirs") ||
     (strcmp(sub, "update") == 0 && ga_has(l, "--init")))
  return ga_act(WPE_GITACT_SETTINGS, WPE_GITACT_CONFIG | WPE_GITACT_MODULES);
 return GA_PASS;
}

static WpeGitAct ga_sparse(const GaLine *l)
{
 const char *sub = ga_plain(l, 0, "");

 if (!sub || strcmp(sub, "list") == 0)
  return GA_PASS;
 return ga_act(WPE_GITACT_SETTINGS, WPE_GITACT_CONFIG | WPE_GITACT_INFO);
}

static WpeGitAct ga_maintenance(const GaLine *l)
{
 const char *sub = ga_plain(l, 0, "");

 return sub && ga_is(sub, "register unregister start stop") ? GA_SETTINGS : GA_PASS;
}

/** ga_same_folder - Is @dir, however it is spelled, the folder git works in: the same repository and the
 *  same place in it, as git sees both? */
static int ga_same_folder(const GaLine *l, const char *dir)
{
 static const char *const asked[] = { "--git-dir", "--show-prefix" };
 const char *words[6] = { "-C", dir, "rev-parse", "--path-format=absolute", NULL, NULL };
 char here[GA_LINE], there[GA_LINE];
 size_t i;

 for (i = 0; i < sizeof asked / sizeof *asked; i++) {
  words[4] = asked[i];
  here[0] = '\0';
  there[0] = '\0';
  if (l->ask->git(l->ask->data, words + 2, here, sizeof here) != 0 ||
      l->ask->git(l->ask->data, words, there, sizeof there) != 0 || strcmp(here, there) != 0)
   return 0;
 }
 return 1;
}

/** ga_init - init writes held settings only in the repository of its own folder, which it makes again.
 *  One it makes anywhere else is git's own, also inside a repository. */
static WpeGitAct ga_init(const GaLine *l)
{
 const char *dir = ga_plain(l, 0, "--template --separate-git-dir --object-format --ref-format -b --initial-branch");
 char out[GA_LINE];

 if (dir && strcmp(dir, ".") != 0 && !(l->ask && ga_same_folder(l, dir)))
  return GA_PASS;
 if (l->ask && ga_git(l, "rev-parse", "--resolve-git-dir", l->bare || ga_has(l, "--bare") ? "." : ".git",
                      out, sizeof out) != 0)
  return GA_PASS;
 return GA_SETTINGS;
}

/* ---- tracking ----------------------------------------------------------- */

/** ga_auto_setup - Does the user's setting make every new branch track its start? */
static int ga_auto_setup(const GaLine *l)
{
 char out[GA_LINE];

 return ga_git(l, "config", "--get", "branch.autoSetupMerge", out, sizeof out) == 0 &&
        ga_is(out, "always inherit simple");
}

/** ga_remote_start - Is @start a remote's branch? */
static int ga_remote_start(const GaLine *l, const char *start)
{
 char out[GA_LINE];

 return ga_git(l, "rev-parse", "--symbolic-full-name", start, out, sizeof out) == 0 &&
        ga_starts(out, "refs/remotes/");
}

/** ga_remote_only - Is @name no branch here and a branch of a remote? */
static int ga_remote_only(const GaLine *l, const char *name)
{
 char ref[GA_LINE], out[GA_LINE];

 if (WPE_FMT_WHOLE(ref, "refs/heads/%s", name) != 0 ||
     ga_git(l, "show-ref", "--verify", ref, out, sizeof out) == 0 ||
     WPE_FMT_WHOLE(ref, "refs/remotes/*/%s", name) != 0)
  return 0;
 return ga_git(l, "for-each-ref", "--count=1", ref, out, sizeof out) == 0 && out[0];
}

/** ga_new_branch - A new branch from @start (NULL: from HEAD): does it get tracking settings? */
static int ga_new_branch(const GaLine *l, const char *start)
{
 if (!l->ask)
  return 1;
 if (ga_auto_setup(l))
  return 1;
 return start && (ga_remote_start(l, start) || ga_remote_only(l, start));
}

static WpeGitAct ga_tracking_if(int yes)
{
 return yes ? GA_TRACKING : GA_PASS;
}

#define GA_BRANCH_LISTS  "--list -a --all -r --remotes --contains --no-contains --merged --no-merged " \
                         "--points-at --show-current --edit-description"
#define GA_BRANCH_VALUED "--sort --format --color --column --abbrev"

static WpeGitAct ga_branch(const GaLine *l)
{
 const char *name = ga_plain(l, 0, GA_BRANCH_VALUED), *start = ga_plain(l, 1, GA_BRANCH_VALUED);
 int i;

 /* git rewrites config for every delete, also of a branch that has no settings there */
 if (ga_has_short(l, "umMcCtdD") || ga_has(l, "--unset-upstream --move --copy --track --delete"))
  return GA_TRACKING;
 for (i = 0; i < l->argc; i++)
  if (ga_starts(l->argv[i], "--set-upstream-to") || ga_starts(l->argv[i], "--track="))
   return GA_TRACKING;
 if (!name || ga_has(l, GA_BRANCH_LISTS) || ga_has(l, "--no-track"))
  return GA_PASS;
 return ga_tracking_if(ga_new_branch(l, start));
}

/** ga_file_list - Does the line end its options with "--", so what follows are files? */
static int ga_file_list(const GaLine *l)
{
 int i;

 for (i = 0; i < l->argc; i++)
  if (strcmp(l->argv[i], "--") == 0)
   return 1;
 return 0;
}

/** ga_switch - checkout and switch: a branch made from a remote's one. */
static WpeGitAct ga_switch(const GaLine *l)
{
 static const char valued[] = "-b -B -c -C --create --force-create --orphan --conflict --pathspec-from-file";
 const char *name = ga_plain(l, 0, valued);
 int i;

 if (ga_has_short(l, "t") || ga_has(l, "--track"))
  return GA_TRACKING;
 for (i = 0; i < l->argc; i++)
  if (ga_starts(l->argv[i], "--track="))
   return GA_TRACKING;
 if (ga_has(l, "--no-track --detach -d --orphan"))
  return GA_PASS;
 if (ga_has_short(l, "bBcC") || ga_has(l, "--create --force-create"))
  return ga_tracking_if(ga_new_branch(l, name));
 /* one bare name: no file list, and nothing after it */
 if (!name || ga_file_list(l) || ga_plain(l, 1, valued))
  return GA_PASS;
 return ga_tracking_if(!l->ask || ga_remote_only(l, name));
}

/* ---- worktree ----------------------------------------------------------- */

#define GA_WORKTREE_VALUED "-b -B --reason --expire"

static WpeGitAct ga_worktree_add(const GaLine *l)
{
 const char *start = ga_plain(l, 2, GA_WORKTREE_VALUED), *path = ga_plain(l, 1, GA_WORKTREE_VALUED);
 const char *base;
 char out[GA_LINE];

 if (ga_has(l, "--track"))
  return GA_TRACKING;
 if (ga_has(l, "--no-track --detach -d --orphan"))
  return GA_PASS;
 if (!l->ask)
  return GA_TRACKING;
 if (ga_has_short(l, "bB"))
  return ga_tracking_if(ga_new_branch(l, start));
 if (start)
  return ga_tracking_if(ga_remote_only(l, start));
 if (!path)
  return GA_PASS;
 base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
 if (ga_auto_setup(l))
  return GA_TRACKING;
 return ga_tracking_if((ga_has(l, "--guess-remote") ||
                        (ga_git(l, "config", "--get", "worktree.guessRemote", out, sizeof out) == 0 &&
                         strcmp(out, "true") == 0)) && ga_remote_only(l, base));
}

static WpeGitAct ga_worktree(const GaLine *l)
{
 const char *sub = ga_plain(l, 0, GA_WORKTREE_VALUED), *name;
 WpeGitAct a;

 if (!sub)
  return GA_PASS;
 if (strcmp(sub, "add") == 0)
  return ga_worktree_add(l);
 if (!ga_is(sub, "remove move lock unlock repair"))
  return GA_PASS;
 name = ga_plain(l, 1, GA_WORKTREE_VALUED);
 if (l->ask && (!name || !l->ask->held(l->ask->data, name)))
  return GA_PASS;
 a = ga_act(WPE_GITACT_SETTINGS, WPE_GITACT_WORKTREE);
 a.worktree = name;
 return a;
}

/* ---- push, fetch, pull -------------------------------------------------- */

#define GA_SEND_VALUED "-o --push-option --repo --receive-pack --exec --upload-pack --depth --deepen " \
                       "--refmap --server-option -j --jobs -s --strategy -X"

/** ga_send_risky - Does the line run a program it names, or talk to a place that has no remote's name? */
static int ga_send_risky(const GaLine *l)
{
 const char *repo = ga_plain(l, 0, GA_SEND_VALUED);
 int i;

 for (i = 0; i < l->argc; i++)
  if (ga_starts(l->argv[i], "--receive-pack") || ga_starts(l->argv[i], "--exec") ||
      ga_starts(l->argv[i], "--upload-pack") || ga_starts(l->argv[i], "--repo"))
   return 1;
 return l->risky || (repo && (strpbrk(repo, ":/") || repo[0] == '.'));
}

/** ga_send - What a line that writes a branch's settings while it talks to a remote does. */
static WpeGitAct ga_send(const GaLine *l)
{
 return ga_send_risky(l) ? GA_SETTINGS : GA_TRACKING;
}

static WpeGitAct ga_push(const GaLine *l)
{
 char out[GA_LINE];

 if (ga_has_short(l, "u") || ga_has(l, "--set-upstream"))
  return ga_send(l);
 if (ga_has(l, "--dry-run -n --delete -d --tags --mirror"))
  return GA_PASS;
 if (!l->ask)
  return ga_send(l);
 if (ga_git(l, "config", "--get", "push.autoSetupRemote", out, sizeof out) != 0 || strcmp(out, "true") != 0 ||
     ga_git(l, "rev-parse", "--abbrev-ref", "@{upstream}", out, sizeof out) == 0)
  return GA_PASS;
 return ga_send(l);
}

static WpeGitAct ga_fetch(const GaLine *l)
{
 return ga_has(l, "--set-upstream") ? ga_send(l) : GA_PASS;
}

/* ---- the line ----------------------------------------------------------- */

static const struct {
 const char *name;
 WpeGitAct (*judge)(const GaLine *l);
} ga_table[] = {
 { "config", ga_config }, { "remote", ga_remote }, { "submodule", ga_submodule },
 { "sparse-checkout", ga_sparse }, { "maintenance", ga_maintenance }, { "init", ga_init },
 { "worktree", ga_worktree }, { "push", ga_push }, { "fetch", ga_fetch }, { "pull", ga_fetch },
 { "branch", ga_branch }, { "checkout", ga_switch }, { "switch", ga_switch }
};

/* Commands of everyday work that write nothing held: git is not asked whether they are an alias. */
#define GA_PASSES "add apply bisect blame cat-file cherry-pick clean clone commit describe diff " \
                  "for-each-ref gc grep help log ls-files ls-remote merge merge-base mv notes " \
                  "rebase reflog repack reset restore rev-list rev-parse revert rm shortlog show " \
                  "show-ref stash status symbolic-ref tag update-index update-ref version"

#define GA_VALUED_OPTIONS "-C -c --git-dir --work-tree --namespace --config-env --super-prefix --attr-source"

int wpe_gitact_command(int argc, char *const *argv)
{
 int i;

 for (i = 1; i < argc && argv[i][0] == '-'; i++) {
  if (ga_is(argv[i], "--version --help -h -v --exec-path --html-path --man-path --info-path"))
   return argc;
  i += ga_is(argv[i], GA_VALUED_OPTIONS);
 }
 return i < argc ? i : argc;
}

/** ga_bare_option - Is --bare among git's own options, before the command word at @end? */
static int ga_bare_option(int end, char *const *argv)
{
 int i;

 for (i = 1; i < end; i++)
  if (strcmp(argv[i], "--bare") == 0)
   return 1;
 return 0;
}

/** ga_risky_options - Does an option before the command change what git runs? */
static int ga_risky_options(int end, char *const *argv)
{
 int i;

 for (i = 1; i < end; i++)
  if (strcmp(argv[i], "-c") == 0 || ga_starts(argv[i], "--config-env") || ga_starts(argv[i], "--exec-path="))
   return 1;
 return 0;
}

WpeGitAct wpe_gitact_judge(int argc, char *const *argv, const WpeGitAsk *ask)
{
 int at = wpe_gitact_command(argc, argv);
 size_t i;
 GaLine l;

 if (at >= argc)
  return GA_PASS;
 l.argc = argc - at - 1;
 l.argv = argv + at + 1;
 l.risky = ga_risky_options(at, argv);
 l.bare = ga_bare_option(at, argv);
 l.ask = ask;
 if (ga_has(&l, "-h --help"))
  return GA_PASS;
 for (i = 0; i < sizeof ga_table / sizeof *ga_table; i++)
  if (strcmp(argv[at], ga_table[i].name) == 0)
   return ga_table[i].judge(&l);
 return GA_PASS;
}

/** ga_split - Cut @text into words as git cuts an alias: spaces, quotes, backslashes.  Return: the count, or -1. */
static int ga_split(char *text, char **out, int max)
{
 char *from = text, *to = text, quote = 0;
 int n = 0;

 while (*from) {
  while (*from == ' ' || *from == '\t')
   from++;
  if (!*from)
   break;
  if (n >= max)
   return -1;
  out[n++] = to;
  for (; *from && (quote || (*from != ' ' && *from != '\t')); from++) {
   if (quote && *from == quote)
    quote = 0;
   else if (!quote && (*from == '"' || *from == '\''))
    quote = *from;
   else {
    if (*from == '\\' && from[1])
     from++;
    *to++ = *from;
   }
  }
  if (*from)
   from++;
  *to++ = '\0';
 }
 return quote ? -1 : n;
}

int wpe_gitact_alias(int argc, char *const *argv, const WpeGitAsk *ask, char **out, char *text, size_t n)
{
 int at = wpe_gitact_command(argc, argv), i, made, count = 0;
 const char *words[4];
 char key[GA_LINE];
 size_t k;

 if (!ask || at >= argc || argc > WPE_GITACT_WORDS || ga_is(argv[at], GA_PASSES))
  return 0;
 for (k = 0; k < sizeof ga_table / sizeof *ga_table; k++)
  if (strcmp(argv[at], ga_table[k].name) == 0)
   return 0;
 words[0] = "config";
 words[1] = "--get";
 words[2] = key;
 words[3] = NULL;
 if (WPE_FMT_WHOLE(key, "alias.%s", argv[at]) != 0 ||
     ask->git(ask->data, words, text, n) != 0 || !text[0] || text[0] == '!')
  return 0;
 for (i = 0; i < at; i++)
  out[count++] = argv[i];
 made = ga_split(text, out + count, WPE_GITACT_WORDS - argc);
 if (made <= 0)
  return 0;
 count += made;
 for (i = at + 1; i < argc; i++)
  out[count++] = argv[i];
 out[count] = NULL;
 return count;
}
