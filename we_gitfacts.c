/* we_gitfacts.c -- what git itself says it runs or reads.  See we_gitfacts.h. */
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "we_runhash.h"
#include "we_gitfacts.h"
#include "we_places.h"
#include "we_runmark.h"

/* Places and files kept at most: a config that names more is cut, and the
   facts say they are incomplete (the review then asks the user to look). */
#define GF_PLACES_MAX 4096
#define GF_FILES_MAX  256
/* A value is cut at this many bytes when its words are taken. */
#define GF_VALUE_MAX  4096
/* The key whose value is a folder git runs hooks from.  git prints keys lower case. */
#define GF_HOOKS_KEY  "core.hookspath"
/* The keys whose last value is the identity git commits as.  git prints keys lower case. */
const char *const wpe_git_identity_keys[WPE_GIT_IDENTITY_VALUES] = {
 "user.name", "user.email", "author.name", "author.email", "committer.name", "committer.email",
 "user.useconfigonly"
};
/* What git takes for a key written with no "=": a switch that is on. */
#define GF_VALUE_ON "true"
/* The origin prefix of a file, and the keys whose value is an include, not a program. */
#define GF_ORIGIN_FILE "file:"
/* Where git looks for the system's config and the user's own: the variable that names one in place of the two in his
   home, their names there, and the system's usual place. */
#define GF_GLOBAL_VARIABLE "GIT_CONFIG_GLOBAL"
#define GF_HOME_CONFIG     ".gitconfig"
#define GF_XDG_CONFIG      "git/config"
#define GF_SYSTEM_CONFIG   "/etc/gitconfig"
/* The name a repository's git folder, or the file that names it, has in its work tree. */
#define GF_DOTGIT          ".git"
/* The start of a path git takes for the folder it is installed in. */
#define GF_PREFIX_WORD     "%(prefix)/"
/* How the keys begin, as git prints them, of the includes a later checkout or a new remote turns on. */
#define GF_BRANCH_INCLUDE  "includeif.onbranch:"
#define GF_REMOTE_INCLUDE  "includeif.hasconfig:"
/* How much of a listing counts: all of it; all but the identity (the file is not followed now); or the hooks
   folder and the includes alone (the file is one the sandbox shows for this question only). */
#define GF_TAKE_ALL        0
#define GF_TAKE_NOT_NOW    1
#define GF_TAKE_HOOKS      2
/* The identity and the includes alone: what the user exported in the shell, and the files those settings include. */
#define GF_TAKE_EXPORTED   3
/* The origin of a setting that stands in no file.  git reads these last. */
#define GF_ORIGIN_COMMAND  "command line:"
/* The key the answer about the user's own files alone is kept under: no repository has it. */
#define GF_USERS_OWN       ""

void wpe_gitfacts_init(WpeGitFacts *f)
{
 memset(f, 0, sizeof *f);
}

void wpe_gitfacts_free(WpeGitFacts *f)
{
 size_t i;

 for (i = 0; i < f->n; i++) {
  free(f->v[i].lex);
  free(f->v[i].real);
 }
 free(f->v);
 for (i = 0; i < f->nfiles; i++)
  free(f->files[i]);
 free(f->files);
 for (i = 0; i < f->nstate; i++)
  free(f->state[i]);
 free(f->state);
 for (i = 0; i < f->nbranch; i++)
  free(f->branch[i]);
 free(f->branch);
 for (i = 0; i < f->nincluded; i++)
  free(f->included[i]);
 free(f->included);
 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++) {
  free(f->git_identity[i]);
  free(f->user_git_identity[i]);
 }
 memset(f, 0, sizeof *f);
}

/** gf_add_state - Remember a file the answer hangs on, there or not.  Return: 0, or -1 out of memory. */
static int gf_add_state(WpeGitFacts *f, const char *path)
{
 char **v = realloc(f->state, (f->nstate + 1) * sizeof *v);

 if (!v)
  return -1;
 f->state = v;
 v[f->nstate] = strdup(path);
 return v[f->nstate] ? (f->nstate++, 0) : -1;
}

/**
 * gf_add_user_state - The config files git would read for the user if they were there.
 * One made while the answer is kept names hooks for every repository, and no origin of the listing told of it.
 * Return: 0, or -1 out of memory.
 */
static int gf_add_user_state(WpeGitFacts *f)
{
 const char *named = getenv(GF_GLOBAL_VARIABLE);
 char home[WPE_PATH_SIZE], base[WPE_PATH_SIZE], path[WPE_PATH_SIZE];

 if (gf_add_state(f, GF_SYSTEM_CONFIG) != 0)
  return -1;
 if (named && *named)
  return gf_add_state(f, named);        /* git reads this one and neither of the two below */
 if (wpe_user_home(home, sizeof home) != 0)
  return 0;
 if (wpe_path_join(path, sizeof path, home, GF_HOME_CONFIG) == 0 && gf_add_state(f, path) != 0)
  return -1;
 if (wpe_xdg_base(WPE_XDG_CONFIG, home, 1, base, sizeof base) != 0 ||
     wpe_path_join(path, sizeof path, base, GF_XDG_CONFIG) != 0)
  return 0;
 return gf_add_state(f, path);
}

/** wpe_gitfacts_user_files_done - See we_gitfacts.h. */
int wpe_gitfacts_user_files_done(WpeGitFacts *f)
{
 int i;

 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++) {
  free(f->user_git_identity[i]);
  f->user_git_identity[i] = f->git_identity[i] ? strdup(f->git_identity[i]) : NULL;
  if (f->git_identity[i] && !f->user_git_identity[i])
   return -1;
 }
 f->user_places = f->n;
 f->user_places_known = 1;
 return gf_add_user_state(f);
}

/** wpe_gitfacts_read_file - See we_gitfacts.h. */
const char *wpe_gitfacts_read_file(const WpeGitFacts *f, size_t i)
{
 return i < f->n && !f->v[i].runs && !f->v[i].folder ? f->v[i].lex : NULL;
}

/** wpe_gitfacts_identity - See we_gitfacts.h. */
int wpe_gitfacts_identity(const WpeGitFacts *f, const char *who[WPE_GIT_IDENTITY_VALUES])
{
 int i, found = 0;

 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++) {
  who[i] = f->git_identity[i];
  if (who[i] && !*who[i])
   who[i] = NULL;
  found += who[i] != NULL;
 }
 return found;
}

/**
 * gf_switch_is_on - Is a switch of git's configuration on, by the value @value (NULL or "": off)?
 *
 * As git reads it: false, no, off and a zero are off.  A word git cannot read counts as on: git refuses it itself.
 */
static int gf_switch_is_on(const char *value)
{
 char *end;

 if (!value || !*value || strcasecmp(value, "false") == 0 || strcasecmp(value, "no") == 0 || strcasecmp(value, "off") == 0)
  return 0;
 return strtol(value, &end, 0) != 0 || end == value;
}

/** wpe_git_identity_takes_mail_variable - See we_gitfacts.h. */
int wpe_git_identity_takes_mail_variable(const char *const who[WPE_GIT_IDENTITY_VALUES])
{
 if (who[WPE_GIT_USER_EMAIL])
  return 0;
 return who[WPE_GIT_AUTHOR_EMAIL] || who[WPE_GIT_COMMITTER_EMAIL] || !gf_switch_is_on(who[WPE_GIT_USER_CONFIG_ONLY]);
}

void wpe_gitfacts_fail(WpeGitFacts *f)
{
 f->failed = 1;
}

/** wpe_gitfacts_refuse - See we_gitfacts.h. */
void wpe_gitfacts_refuse(WpeGitFacts *f)
{
 f->failed = 1;
 f->refused = 1;
}

/**
 * gf_normalise - Take "." and ".." and doubled slashes out of an absolute path, as written.
 * @path: changed in place (it only ever gets shorter).
 */
static void gf_normalise(char *path)
{
 char out[WPE_PATH_SIZE];
 const char *in = path;
 size_t len = 0;

 if (*in != '/' || strlen(path) >= sizeof out)
  return;
 out[0] = '\0';
 while (*in) {                                 /* out holds each name with its slash before it */
  size_t n;

  while (*in == '/')
   in++;
  n = strcspn(in, "/");
  if (n == 0)
   break;
  if (n == 1 && in[0] == '.') {
   in += n;
   continue;
  }
  if (n == 2 && in[0] == '.' && in[1] == '.') {
   while (len > 0 && out[len - 1] != '/')
    len--;
   if (len > 0)
    len--;                                  /* the slash before the dropped name */
   out[len] = '\0';
   in += n;
   continue;
  }
  out[len++] = '/';
  memcpy(out + len, in, n);                 /* fits: the result is never longer than the input */
  len += n;
  out[len] = '\0';
  in += n;
 }
 if (len == 0)
  memcpy(path, "/", 2);
 else
  memcpy(path, out, len + 1);
}

/**
 * gf_real - The resolved path of a place that may not be there yet.
 * @path: absolute; @out: receives the real path of its deepest existing
 * folder joined with what does not exist.  Not there at all: as written.
 */
static void gf_real(const char *path, char *out, size_t sz)
{
 char head[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 char *slash;
 size_t rest_at;

 if (realpath(path, real) && wpe_path_copy(out, sz, real) == 0)
  return;
 if (wpe_path_copy(head, sizeof head, path) != 0) {
  if (wpe_path_copy(out, sz, path) != 0)
   out[0] = '\0';
  return;
 }
 while ((slash = strrchr(head, '/')) != NULL && slash != head) {
  rest_at = (size_t)(slash - head);
  *slash = '\0';
  if (realpath(head, real)) {
   if (wpe_path_join(out, sz, real, path + rest_at + 1) == 0)
    return;
   break;
  }
 }
 if (wpe_path_copy(out, sz, path) != 0)
  out[0] = '\0';
}

/** gf_add - Remember one place (a duplicate is kept once, the stronger kind winning). */
static int gf_add(WpeGitFacts *f, const char *path, int folder, int runs)
{
 char lex[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 size_t i;

 if (path[0] != '/' || strlen(path) >= sizeof lex)
  return 0;
 memcpy(lex, path, strlen(path) + 1);
 gf_normalise(lex);
 for (i = 0; i < f->n; i++)
  if (strcmp(f->v[i].lex, lex) == 0 && f->v[i].folder == folder) {
   f->v[i].runs |= runs;
   return 0;
  }
 if (f->n >= GF_PLACES_MAX) {
  f->failed = 1;
  return 0;
 }
 if (f->n == f->cap) {
  size_t cap = f->cap ? f->cap * 2 : 64;
  WpeGitPlace *v = realloc(f->v, cap * sizeof *v);

  if (!v)
   return -1;
  f->v = v;
  f->cap = cap;
 }
 gf_real(lex, real, sizeof real);
 f->v[f->n].lex = strdup(lex);
 f->v[f->n].real = strdup(real);
 if (!f->v[f->n].lex || !f->v[f->n].real) {
  free(f->v[f->n].lex);
  free(f->v[f->n].real);
  return -1;
 }
 f->v[f->n].folder = folder;
 f->v[f->n].runs = runs;
 f->n++;
 return 0;
}

/** gf_add_relative - Remember @word as written against @base (or as it is, when absolute). */
static int gf_add_relative(WpeGitFacts *f, const char *base, const char *word, int folder, int runs)
{
 char path[WPE_PATH_SIZE];

 if (word[0] == '/')
  return gf_add(f, word, folder, runs);
 if (!base || !base[0] || wpe_path_join(path, sizeof path, base, word) != 0)
  return 0;
 return gf_add(f, path, folder, runs);
}

/** gf_add_file - Remember a config file as one git reads (never as one it runs). */
static int gf_add_file(WpeGitFacts *f, const char *path)
{
 size_t i;
 char *copy;

 for (i = 0; i < f->nfiles; i++)
  if (strcmp(f->files[i], path) == 0)
   return 0;
 if (f->nfiles >= GF_FILES_MAX) {
  f->failed = 1;
  return 0;
 }
 if (f->nfiles == f->fcap) {
  size_t cap = f->fcap ? f->fcap * 2 : 16;
  char **v = realloc(f->files, cap * sizeof *v);

  if (!v)
   return -1;
  f->files = v;
  f->fcap = cap;
 }
 copy = strdup(path);
 if (!copy)
  return -1;
 f->files[f->nfiles++] = copy;
 return gf_add(f, path, 0, 0);
}

/** wpe_gitfacts_file - See we_gitfacts.h. */
const char *wpe_gitfacts_file(const WpeGitFacts *f, size_t i)
{
 return i < f->nfiles ? f->files[i] : NULL;
}

/** gf_take_state_line - One file of the lines, against @dir when git wrote it relative.  Return: 0, or -1 out of memory. */
static int gf_take_state_line(WpeGitFacts *f, const char *line, size_t n, const char *dir)
{
 char word[WPE_PATH_SIZE], path[WPE_PATH_SIZE];

 if (n >= sizeof word) {
  f->failed = 1;                /* it could not be watched */
  return 0;
 }
 memcpy(word, line, n);
 word[n] = '\0';
 if (word[0] == '/')
  return gf_add_state(f, word);
 if (wpe_path_join(path, sizeof path, dir, word) != 0) {
  f->failed = 1;
  return 0;
 }
 return gf_add_state(f, path);
}

/** gf_take_state_lines - The files git's answer hangs on, one a line.  Return: 0, or -1 out of memory. */
static int gf_take_state_lines(WpeGitFacts *f, const char *lines, const char *dir)
{
 size_t n;

 for (lines += strspn(lines, "\r\n"); *lines; lines += strspn(lines, "\r\n")) {
  n = strcspn(lines, "\r\n");
  if (gf_take_state_line(f, lines, n, dir) != 0)
   return -1;
  lines += n;
 }
 return 0;
}

/** wpe_gitfacts_take_hooks - See we_gitfacts.h. */
int wpe_gitfacts_take_hooks(WpeGitFacts *f, const char *answer, const char *dir)
{
 char word[WPE_PATH_SIZE];
 size_t n = strcspn(answer, "\r\n");

 if (n == 0 || n >= sizeof word) {
  f->failed = 1;
  return 0;
 }
 memcpy(word, answer, n);
 word[n] = '\0';
 return gf_take_state_lines(f, answer + n, dir) != 0 ? -1 : gf_add_relative(f, dir, word, 1, 1);
}

/**
 * gf_dir_of - The folder of a config file.
 * @file: its path; @out: receives the folder.
 */
static void gf_dir_of(const char *file, char *out, size_t sz)
{
 const char *slash = strrchr(file, '/');
 size_t n = slash ? (size_t)(slash - file) : 0;

 if (n == 0 || n >= sz) {
  out[0] = '\0';
  return;
 }
 memcpy(out, file, n);
 out[n] = '\0';
}

/**
 * gf_next_word - Take the next word of a value the way a shell would: split
 * at blanks, with single and double quotes and a backslash taken off.
 * @p: where to read from, moved past the word; @word/@sz: receive it.
 * Return: 1 with a word, 0 at the end.
 */
static int gf_next_word(const char **p, char *word, size_t sz)
{
 const char *s = *p;
 size_t n = 0;
 char quote = '\0';

 while (*s && isspace((unsigned char)*s))
  s++;
 if (!*s)
  return 0;
 while (*s && (quote || !isspace((unsigned char)*s))) {
  if (quote) {
   if (*s == quote)
    quote = '\0';
   else if (n + 1 < sz)
    word[n++] = *s;
  } else if (*s == '\'' || *s == '"') {
   quote = *s;
  } else if (*s == '\\' && s[1]) {
   s++;
   if (n + 1 < sz)
    word[n++] = *s;
  } else if (n + 1 < sz) {
   word[n++] = *s;
  }
  s++;
 }
 word[n] = '\0';
 *p = s;
 return 1;
}

/** wpe_git_key_is_include - See we_gitfacts.h. */
int wpe_git_key_is_include(const char *key)
{
 size_t n = strlen(key);

 return strncasecmp(key, "include", 7) == 0 && n >= 5 && strcasecmp(key + n - 5, ".path") == 0;
}

/* What git puts for "%(prefix)/" at the start of a path, as it said it: "" when it takes the words as they are.
   gf_prefix_known 0: it has not said. */
static char gf_prefix[WPE_PATH_SIZE];
static int gf_prefix_known;

/* How many "~name" homes are asked for in a session: each is a start of git, and a config can hold any number. */
#define GF_HOMES_MAX 32

/* What git said of each "~name": the home it gave ("" for a name it has none for), the one it gave before when
   that changed in this task (else NULL), and whether it is to be asked anew, a new task having begun.  A name that is
   not here has not been asked. */
typedef struct { char *name, *home, *was; int ask, away; } GfHome;       /* away: git had none when last asked */
static GfHome gf_homes[GF_HOMES_MAX];
static size_t gf_nhomes;

/** gf_home_found - What is kept for the @n characters of @name, or NULL when git has not said. */
static GfHome *gf_home_found(const char *name, size_t n)
{
 size_t i;

 for (i = 0; i < gf_nhomes; i++)
  if (strncmp(gf_homes[i].name, name, n) == 0 && !gf_homes[i].name[n])
   return &gf_homes[i];
 return NULL;
}

/** wpe_gitfacts_next_home_to_ask - See we_gitfacts.h. */
int wpe_gitfacts_next_home_to_ask(size_t *at, char *name, size_t sz)
{
 while (*at < gf_nhomes) {
  const GfHome *h = &gf_homes[(*at)++];

  if ((h->ask || h->away || !h->home[0]) && wpe_path_copy(name, sz, h->name) == 0)
   return 1;
 }
 return 0;
}

static void gf_named_answers_stale(void);

/**
 * gf_home_new_answer - git has answered for a name asked before.  Another home takes the place of the one kept,
 * which stays guarded for this task, and what hung on the name is to be asked again.  "It has none" displaces
 * nothing: a user database that is away does not take a folder's protection with it.
 */
static void gf_home_new_answer(GfHome *h, const char *home)
{
 char *copy;

 h->ask = 0;
 h->away = !home[0];
 if (!home[0] || strcmp(home, h->home) == 0 || (copy = strdup(home)) == NULL)
  return;
 free(h->was);
 h->was = h->home[0] ? h->home : NULL;
 if (!h->was)
  free(h->home);
 h->home = copy;
 gf_named_answers_stale();
}

/** wpe_gitfacts_home_set - See we_gitfacts.h. */
void wpe_gitfacts_home_set(const char *name, const char *home)
{
 GfHome *kept = gf_home_found(name, strlen(name)), added = { NULL, NULL, NULL, 0, 0 };

 if (kept) {
  gf_home_new_answer(kept, home);
  return;
 }
 if (gf_nhomes >= GF_HOMES_MAX)
  return;
 added.name = strdup(name);
 added.home = strdup(home);
 if (!added.name || !added.home) {
  free(added.name);
  free(added.home);
  return;
 }
 gf_homes[gf_nhomes++] = added;
}

/**
 * gf_home_unknown - Is @value a "~name" path whose home has not been asked for, and may be?
 * @name/@sz: receives the name.
 */
static int gf_home_unknown(const char *value, char *name, size_t sz)
{
 const GfHome *kept;
 size_t n;

 if (value[0] != '~')
  return 0;
 n = strcspn(value + 1, "/");
 if (n == 0 || n >= sz)
  return 0;
 kept = gf_home_found(value + 1, n);
 if (kept ? !kept->ask : gf_nhomes >= GF_HOMES_MAX)
  return 0;
 memcpy(name, value + 1, n);
 name[n] = '\0';
 return 1;
}

/** gf_key_takes_path - Is the key one whose whole value git reads as a path, so that "~name" is a home? */
static int gf_key_takes_path(const char *entry, size_t n)
{
 char key[WPE_PATH_SIZE];

 if (n >= sizeof key)
  return 0;
 memcpy(key, entry, n);
 key[n] = '\0';
 return wpe_git_key_is_include(key) || strcmp(key, GF_HOOKS_KEY) == 0;
}

/** wpe_gitfacts_needs_home - See we_gitfacts.h. */
int wpe_gitfacts_needs_home(const char *listing, size_t len, char *name, size_t sz)
{
 size_t at = 0;

 while (at < len) {
  const char *entry, *nl;
  size_t elen;

  at += strnlen(listing + at, len - at) + 1;            /* the origin */
  if (at >= len)
   break;
  entry = listing + at;
  elen = strnlen(entry, len - at);
  if (elen == len - at)
   break;                                               /* cut short */
  at += elen + 1;
  nl = memchr(entry, '\n', elen);
  if (nl && gf_key_takes_path(entry, (size_t)(nl - entry)) && gf_home_unknown(nl + 1, name, sz))
   return 1;
 }
 return 0;
}

/** wpe_gitfacts_prefix_set - See we_gitfacts.h. */
void wpe_gitfacts_prefix_set(const char *prefix)
{
 gf_prefix_known = prefix && wpe_path_copy(gf_prefix, sizeof gf_prefix, prefix) == 0;
}

/** wpe_gitfacts_needs_prefix - See we_gitfacts.h. */
int wpe_gitfacts_needs_prefix(const char *listing, size_t len)
{
 const size_t n = sizeof GF_PREFIX_WORD - 1;
 size_t i;

 for (i = 0; !gf_prefix_known && i + n <= len; i++)
  if (memcmp(listing + i, GF_PREFIX_WORD, n) == 0)
   return 1;
 return 0;
}

/**
 * gf_home_of - The home "~name" stands for: $HOME for "~", for another name what git said it is.
 *
 * Never looked up here: a name service can take seconds, and the editor must not wait where Esc does not reach.
 * @name/@n: the name, without the "~".  Return: 0, or -1 when there is none (git then stops too).
 */
static int gf_home_of(const char *name, size_t n, int former, char *out, size_t sz)
{
 const GfHome *kept;
 const char *home;

 if (n == 0)
  return wpe_user_home(out, sz);
 kept = gf_home_found(name, n);
 home = !kept ? NULL : former ? kept->was : kept->home;
 return home && home[0] ? wpe_path_copy(out, sz, home) : -1;
}

/** gf_has_former - Is @word a "~name" path whose home changed in this task, so that it stands for two places? */
static int gf_has_former(const char *word)
{
 size_t n = word[0] == '~' ? strcspn(word + 1, "/") : 0;
 const GfHome *kept = n ? gf_home_found(word + 1, n) : NULL;

 return kept && kept->was;
}

/**
 * gf_home_note - Note on @f what it hangs on when the path @word is a "~name" one: git has not said the home, and
 * @f is not complete, or it has, and @f holds only until git says another.
 */
static void gf_home_note(WpeGitFacts *f, const char *word)
{
 size_t n = word[0] == '~' ? strcspn(word + 1, "/") : 0;

 if (!n)
  return;
 if (!gf_home_found(word + 1, n))
  f->failed = 1;
 else
  f->named = 1;
}

/**
 * gf_expand - A path of a config as git takes it: "~/" and "~name/" are homes, "%(prefix)/" is where git is
 * installed.
 * @f: marked incomplete when git has not said where that is; @former: 1 for the home "~name" stood for before
 * it changed; @out/@sz: receive the path.
 * Return: 0, or -1 when it cannot be told.
 */
static int gf_expand(WpeGitFacts *f, const char *word, int former, char *out, size_t sz)
{
 char home[WPE_PATH_SIZE];
 size_t n;

 if (strncmp(word, GF_PREFIX_WORD, sizeof GF_PREFIX_WORD - 1) == 0) {
  if (!gf_prefix_known) {
   f->failed = 1;
   return -1;
  }
  return gf_prefix[0] ? wpe_path_join(out, sz, gf_prefix, word + sizeof GF_PREFIX_WORD - 1)
                      : wpe_path_copy(out, sz, word);
 }
 if (word[0] != '~')
  return wpe_path_copy(out, sz, word);
 n = strcspn(word + 1, "/");
 if (gf_home_of(word + 1, n, former, home, sizeof home) != 0)
  return -1;
 return word[1 + n] ? wpe_path_join(out, sz, home, word + 2 + n) : wpe_path_copy(out, sz, home);
}

/**
 * gf_key_is_for_later - Is the include one git may begin to follow without a config changing for it: on another
 * branch, or once there is a certain remote?  (git prints the section lower case.)
 */
static int gf_key_is_for_later(const char *key)
{
 return strncmp(key, GF_BRANCH_INCLUDE, sizeof GF_BRANCH_INCLUDE - 1) == 0 ||
        strncmp(key, GF_REMOTE_INCLUDE, sizeof GF_REMOTE_INCLUDE - 1) == 0;
}

/** gf_add_name - Put @path in one of the lists of included files, once.  Return: 0, or -1 out of memory. */
static int gf_add_name(WpeGitFacts *f, char ***list, size_t *n, const char *path)
{
 char **v;
 size_t i;

 for (i = 0; i < *n; i++)
  if (strcmp((*list)[i], path) == 0)
   return 0;
 if (*n >= GF_FILES_MAX) {
  f->failed = 1;
  return 0;
 }
 v = realloc(*list, (*n + 1) * sizeof *v);
 if (!v)
  return -1;
 *list = v;
 v[*n] = strdup(path);
 return v[*n] ? ((*n)++, 0) : -1;
}

static int gf_take_included_file(WpeGitFacts *f, const char *key, const char *value, int former, const char *dir,
                                 const char *origin_dir);

/**
 * gf_take_include - The file an include names is a place git reads, active or
 * not: an includeIf that is inactive now becomes active when the user's git
 * is on another branch, and git's own listing does not show it.  One that is
 * for a branch is also listed as one to be asked about.
 * @f/@key/@value/@dir/@origin_dir: as gf_take_value.  The whole value is the path
 * (a blank is a part of it), and "~/" is the home git takes it for, $HOME.
 */
static int gf_take_include(WpeGitFacts *f, const char *key, const char *value, const char *dir,
                           const char *origin_dir)
{
 int former;

 if (!value[0])
  return 0;
 gf_home_note(f, value);
 for (former = 0; former <= gf_has_former(value); former++)
  if (gf_take_included_file(f, key, value, former, dir, origin_dir) != 0)
   return -1;
 return 0;
}

/** gf_take_included_file - One of the places an include's path stands for; @former as gf_expand, else as gf_take_include. */
static int gf_take_included_file(WpeGitFacts *f, const char *key, const char *value, int former, const char *dir,
                                 const char *origin_dir)
{
 char path[WPE_PATH_SIZE], whole[WPE_PATH_SIZE];
 const char *base = origin_dir[0] ? origin_dir : dir;

 if (gf_expand(f, value, former, path, sizeof path) != 0)
  return 0;
 if (gf_add_relative(f, base, path, 0, 0) != 0)
  return -1;
 if (path[0] == '/' ? wpe_path_copy(whole, sizeof whole, path) != 0
                    : wpe_path_join(whole, sizeof whole, base, path) != 0)
  return 0;
 if (gf_add_name(f, &f->included, &f->nincluded, whole) != 0)
  return -1;
 return gf_key_is_for_later(key) ? gf_add_name(f, &f->branch, &f->nbranch, whole) : 0;
}

/**
 * gf_take_hooks_path - The folder core.hooksPath names: the whole value, a blank is a part of it.
 * @f/@value/@dir/@origin_dir: as gf_take_value.  Return: 0, or -1 out of memory.
 */
static int gf_take_hooks_path(WpeGitFacts *f, const char *value, const char *dir, const char *origin_dir)
{
 char path[WPE_PATH_SIZE];
 int former;

 if (!value[0])
  return 0;
 gf_home_note(f, value);
 for (former = 0; former <= gf_has_former(value); former++) {
  if (gf_expand(f, value, former, path, sizeof path) != 0)
   continue;
  if (gf_add_relative(f, dir, path, 1, 1) != 0 ||
      (origin_dir[0] && path[0] != '/' && gf_add_relative(f, origin_dir, path, 1, 1) != 0))
   return -1;
 }
 return 0;
}

/**
 * gf_take_value - Every word of a value is a place git may run.
 * @f: the facts; @key/@value: the entry; @dir: the work tree; @origin_dir: the
 * folder of the file the entry came from, "" when it came from no file.
 * Return: 0, or -1 out of memory.
 */
static int gf_take_value(WpeGitFacts *f, const char *key, const char *value, const char *dir,
                         const char *origin_dir)
{
 char word[WPE_PATH_SIZE], whole[WPE_PATH_SIZE];
 const char *p = value;
 int first = 1;

 if (strlen(value) > GF_VALUE_MAX)
  return 0;
 if (wpe_git_key_is_include(key))
  return gf_take_include(f, key, value, dir, origin_dir);
 if (strcmp(key, GF_HOOKS_KEY) == 0)
  return gf_take_hooks_path(f, value, dir, origin_dir);
 while (gf_next_word(&p, word, sizeof word)) {
  const char *w = word;

  if (first && w[0] == '!')
   w++;                         /* an alias that runs a shell command */
  first = 0;
  if (!w[0] || w[0] == '-' || w[0] == '$' || w[0] == '%' || gf_expand(f, w, 0, whole, sizeof whole) != 0)
   continue;
  w = whole;
  if (gf_add_relative(f, dir, w, 0, 1) != 0 ||
      (origin_dir[0] && w[0] != '/' && gf_add_relative(f, origin_dir, w, 0, 1) != 0))
   return -1;
 }
 return 0;
}

/** gf_is_users_file - Is @file one of the user's own config files, or one that they include (for this folder only, too)? */
static int gf_is_users_file(const WpeGitFacts *f, const char *file)
{
 size_t i;

 for (i = 0; i < f->user_places; i++)
  if (!f->v[i].runs && !f->v[i].folder && (strcmp(f->v[i].lex, file) == 0 || strcmp(f->v[i].real, file) == 0))
   return 1;
 return 0;
}

/**
 * gf_take_identity - Keep the value of a key of the identity: the listing is in git's order, so the last wins.
 * @f: the facts; @key, @value: one entry, NULL for a key with no "="; @file: the file it stands in, or "".
 * Return: 0, or -1 out of memory.
 */
static int gf_take_identity(WpeGitFacts *f, const char *key, const char *value, const char *file)
{
 char *copy;
 int i = 0;

 while (i < WPE_GIT_IDENTITY_VALUES && strcmp(key, wpe_git_identity_keys[i]) != 0)
  i++;
 if (i == WPE_GIT_IDENTITY_VALUES)
  return 0;
 if (!value)
  value = i == WPE_GIT_USER_CONFIG_ONLY ? GF_VALUE_ON : "";
 copy = strdup(value);
 if (!copy)
  return -1;
 free(f->git_identity[i]);
 f->git_identity[i] = copy;
 f->identity_from_project[i] = f->user_places_known && file[0] && !gf_is_users_file(f, file);
 return 0;
}

/**
 * gf_take_entry - One "origin NUL key NL value NUL" pair of the -z listing.
 * @f/@dir: as wpe_gitfacts_take_config; @origin: the origin text; @entry: "key\nvalue";
 * @take: how much of the file counts (GF_TAKE_*); @written: the name of the file as
 * the include writes it, when git was asked for it by another (then the names
 * inside are read against its folder, as git reads them), else NULL.
 */
static int gf_take_entry(WpeGitFacts *f, const char *origin, char *entry, const char *dir, int take,
                         const char *written)
{
 char origin_dir[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 char *nl = strchr(entry, '\n');
 const char *value = nl ? nl + 1 : "";

 origin_dir[0] = file[0] = '\0';
 if (nl)
  *nl = '\0';
 if (strncmp(origin, GF_ORIGIN_FILE, sizeof GF_ORIGIN_FILE - 1) == 0) {
  const char *named = origin + sizeof GF_ORIGIN_FILE - 1;

  /* git names the repository's own config relative to where it was asked */
  if (named[0] == '/' ? wpe_path_copy(file, sizeof file, named) != 0
                      : wpe_path_join(file, sizeof file, dir, named) != 0)
   file[0] = '\0';
 }
 if (written) {
  gf_dir_of(written, origin_dir, sizeof origin_dir);     /* its place was taken with the include */
 } else if (file[0]) {
  gf_normalise(file);
  if (gf_add_file(f, file) != 0)
   return -1;
  gf_dir_of(file, origin_dir, sizeof origin_dir);
 }
 if ((take == GF_TAKE_ALL || take == GF_TAKE_EXPORTED) &&
     gf_take_identity(f, entry, nl ? value : NULL, file) != 0)
  return -1;
 if (take == GF_TAKE_EXPORTED && !wpe_git_key_is_include(entry))
  return 0;
 if (take == GF_TAKE_HOOKS && !wpe_git_key_is_include(entry) && strcmp(entry, GF_HOOKS_KEY) != 0)
  return 0;
 return gf_take_value(f, entry, value, dir, origin_dir);
}

/**
 * gf_take_listing - Every entry of a -z listing.  @take: as gf_take_entry.  Return: 0, or -1 out of memory.
 *
 * What the user gets: a file that an exported setting includes gives their name and address, and none of the
 * programs it names is run, as none is that the exported settings name themselves.
 */
static int gf_take_listing(WpeGitFacts *f, const char *buf, size_t len, const char *dir, int take,
                           const char *written)
{
 size_t at = 0;

 while (at < len) {
  const char *origin = buf + at, *entry;
  size_t olen = strnlen(origin, len - at), elen, room;
  char *copy;

  if (at + olen >= len)
   break;                         /* an origin with no entry after it: cut short */
  at += olen + 1;
  entry = buf + at;
  elen = strnlen(entry, len - at);
  room = elen + 1;
  copy = malloc(room);
  if (!copy)
   return -1;
  memcpy(copy, entry, elen);
  copy[elen] = '\0';
  at += elen < len - at ? elen + 1 : elen;
  if (take == GF_TAKE_ALL && strncmp(origin, GF_ORIGIN_COMMAND, sizeof GF_ORIGIN_COMMAND - 1) == 0)
   take = GF_TAKE_EXPORTED;
  if (gf_take_entry(f, origin, copy, dir, take, written) != 0) {
   free(copy);
   return -1;
  }
  free(copy);
 }
 return 0;
}

/** wpe_gitfacts_take_config - See we_gitfacts.h. */
int wpe_gitfacts_take_config(WpeGitFacts *f, const char *buf, size_t len, const char *dir)
{
 return gf_take_listing(f, buf, len, dir, GF_TAKE_ALL, NULL);
}

/** wpe_gitfacts_take_branch_config - See we_gitfacts.h. */
int wpe_gitfacts_take_branch_config(WpeGitFacts *f, const char *buf, size_t len, const char *dir)
{
 return gf_take_listing(f, buf, len, dir, GF_TAKE_NOT_NOW, NULL);
}

/** wpe_gitfacts_take_hidden_config - See we_gitfacts.h. */
int wpe_gitfacts_take_hidden_config(WpeGitFacts *f, const char *buf, size_t len, const char *dir,
                                    const char *written)
{
 return gf_take_listing(f, buf, len, dir, GF_TAKE_HOOKS, written);
}

/** gf_inside - Does @path lie at or under @folder? */
static int gf_inside(const char *path, const char *folder)
{
 size_t n = strlen(folder);

 if (strncmp(path, folder, n) != 0)
  return 0;
 return path[n] == '\0' || path[n] == '/' || n == 1;
}

/** gf_place_holds - Does the place hold @path (equal, or below a folder place)? */
static int gf_place_holds(const WpeGitPlace *pl, const char *path)
{
 if (pl->folder)
  return gf_inside(path, pl->lex) || gf_inside(path, pl->real);
 return strcmp(path, pl->lex) == 0 || strcmp(path, pl->real) == 0;
}

/** wpe_gitfacts_mark - See we_gitfacts.h. */
const char *wpe_gitfacts_mark(const WpeGitFacts *f, const char *path)
{
 char lex[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 size_t i;
 int reads = 0;

 if (path[0] != '/' || strlen(path) >= sizeof lex)
  return NULL;
 memcpy(lex, path, strlen(path) + 1);
 gf_normalise(lex);
 gf_real(lex, real, sizeof real);
 for (i = 0; i < f->n; i++) {
  if (!gf_place_holds(&f->v[i], lex) && !gf_place_holds(&f->v[i], real))
   continue;
  if (f->v[i].runs)
   return WPE_RUNMARK_GIT;
  reads = 1;
 }
 return reads ? WPE_RUNMARK_GITCFG : NULL;
}

/* ---- the answers kept between questions ---------------------------------- */

/* How many answers are kept: every repository the scan keeps of one workspace
   (WPE_GIT_ENTRY_MAX, 512), and those of the workspaces visited before. */
#define GF_CACHE_MAX 1024

/* What identifies a config file's state is its content: the hash record's note
   of it (the kind of object, its size and the SHA-256 of what is in it).  A
   file that is not there is its own state, and a file rewritten in place with
   the same size in the same second is still told from the one before. */
typedef struct {
 char *dir;                     /* the workspace the answer was asked for; NULL: slot free */
 WpeGitFacts facts;
 WpeRunHashes ids;              /* the state of every config file the answer came from */
 int stale;                     /* to be asked again, and still the last answer if git then refuses */
} GfCacheEntry;

/** gf_place_is_read_config - Is this place a file git reads (a config file, or an include that may not be there yet)? */
static int gf_place_is_read_config(const WpeGitPlace *pl)
{
 return !pl->runs && !pl->folder;
}

static GfCacheEntry gf_cache[GF_CACHE_MAX];
static size_t gf_cache_next;    /* the slot the next answer takes when none is free */

/** gf_cache_fresh - Is every config file the entry's answer came from as it was? */
static int gf_cache_fresh(const GfCacheEntry *e)
{
 size_t i;
 int same = 1;
 WpeRunHashes now;

 wpe_runhash_init(&now);
 for (i = 0; same && i < e->ids.n; i++) {
  if (wpe_runhash_note(&now, e->ids.v[i].path, WPE_RUNHASH_STEERS) != 0)
   same = 0;
  else if (wpe_runhash_judge(&e->ids, wpe_runhash_find(&now, e->ids.v[i].path)) != WPE_RUNHASH_SAME)
   same = 0;
 }
 wpe_runhash_free(&now);
 return same;
}

/** gf_cache_drop - Forget one entry. */
static void gf_cache_drop(GfCacheEntry *e)
{
 free(e->dir);
 wpe_runhash_free(&e->ids);
 wpe_gitfacts_free(&e->facts);
 memset(e, 0, sizeof *e);
}

/** gf_cache_find - The slot that holds @dir, or NULL. */
static GfCacheEntry *gf_cache_find(const char *dir)
{
 size_t i;

 for (i = 0; i < GF_CACHE_MAX; i++)
  if (gf_cache[i].dir && strcmp(gf_cache[i].dir, dir) == 0)
   return &gf_cache[i];
 return NULL;
}

/** gf_cache_slot - The slot a new answer for @dir goes in: its own, a free one, or the oldest. */
static GfCacheEntry *gf_cache_slot(const char *dir)
{
 GfCacheEntry *e = gf_cache_find(dir);
 size_t i;

 if (e)
  return e;
 for (i = 0; i < GF_CACHE_MAX; i++)
  if (!gf_cache[i].dir)
   return &gf_cache[i];
 e = &gf_cache[gf_cache_next];
 gf_cache_next = (gf_cache_next + 1) % GF_CACHE_MAX;
 return e;
}

/** wpe_gitfacts_cache_get - See we_gitfacts.h. */
const WpeGitFacts *wpe_gitfacts_cache_get(const char *dir)
{
 GfCacheEntry *e = gf_cache_find(dir);

 if (!e || e->stale)
  return NULL;
 return gf_cache_fresh(e) ? &e->facts : NULL;
}

/**
 * gf_note - Note a file as it is now, and the file at its end when it is a link.
 *
 * The record knows a link by the name it holds.  A ~/.gitconfig that is a link into a folder of dotfiles changes
 * with the file there, and git reads that one.  Return: 0, or -1 out of memory.
 */
static int gf_note(WpeRunHashes *ids, const char *path)
{
 char end[WPE_PATH_SIZE];

 if (wpe_runhash_note(ids, path, WPE_RUNHASH_STEERS) != 0)
  return -1;
 if (wpe_runhash_find(ids, path)->state != WPE_RUNHASH_LINK || !realpath(path, end))
  return 0;
 return wpe_runhash_note(ids, end, WPE_RUNHASH_STEERS);
}

/** gf_note_answer - Note every file the answer @f hangs on, as it is now.  Return: 0, or -1 out of memory. */
static int gf_note_answer(WpeRunHashes *ids, const WpeGitFacts *f)
{
 size_t i;

 for (i = 0; i < f->n; i++)
  if (gf_place_is_read_config(&f->v[i]) && gf_note(ids, f->v[i].lex) != 0)
   return -1;
 for (i = 0; i < f->nstate; i++)
  if (gf_note(ids, f->state[i]) != 0)
   return -1;
 return 0;
}

/* ---- the look before the question ----

   Memory that runs out here loses a note, and an answer whose file was not noted is not kept. */

/** wpe_gitfacts_before_answer - See we_gitfacts.h. */
void wpe_gitfacts_before_answer(WpeGitFactsBefore *b, const WpeGitFacts *f)
{
 (void)gf_note_answer(&b->ids, f);
}

/** gf_before_last - Note what the last answer kept for @dir hung on, stale or not. */
static void gf_before_last(WpeGitFactsBefore *b, const char *dir)
{
 const GfCacheEntry *e = gf_cache_find(dir);

 if (e)
  wpe_gitfacts_before_answer(b, &e->facts);
}

/** wpe_gitfacts_before_user - See we_gitfacts.h. */
void wpe_gitfacts_before_user(WpeGitFactsBefore *b)
{
 WpeGitFacts names;

 wpe_gitfacts_init(&names);
 (void)gf_add_user_state(&names);
 wpe_gitfacts_before_answer(b, &names);
 wpe_gitfacts_free(&names);
 gf_before_last(b, GF_USERS_OWN);
}

/** gf_before_folder - Note the files of the git folder @gitdir an answer can hang on. */
static void gf_before_folder(WpeGitFactsBefore *b, const char *gitdir)
{
 static const char *const names[] = { "config", "HEAD", "config.worktree", "reftable/tables.list" };
 char path[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; gitdir && gitdir[0] && i < sizeof names / sizeof names[0]; i++)
  if (wpe_path_join(path, sizeof path, gitdir, names[i]) == 0)
   (void)gf_note(&b->ids, path);
}

/** wpe_gitfacts_before_repository - See we_gitfacts.h. */
void wpe_gitfacts_before_repository(WpeGitFactsBefore *b, const char *dir, const char *gitdir, const char *common)
{
 char below[WPE_PATH_SIZE];

 if (wpe_path_join(below, sizeof below, dir, GF_DOTGIT) == 0)
  gf_before_folder(b, below);
 gf_before_folder(b, gitdir);
 if (common && (!gitdir || strcmp(common, gitdir) != 0))
  gf_before_folder(b, common);
 gf_before_last(b, dir);
}

/** wpe_gitfacts_before_free - See we_gitfacts.h. */
void wpe_gitfacts_before_free(WpeGitFactsBefore *b)
{
 wpe_runhash_free(&b->ids);
 memset(b, 0, sizeof *b);
}

/** gf_noted_as - Did one of the two looks before note this file as it is now? */
static int gf_noted_as(const WpeGitFactsBefore *user, const WpeGitFactsBefore *own, const WpeRunHash *now)
{
 const WpeGitFactsBefore *look = own && wpe_runhash_find(&own->ids, now->path) ? own : user;

 return look && wpe_runhash_find(&look->ids, now->path) && wpe_runhash_judge(&look->ids, now) == WPE_RUNHASH_SAME;
}

/** gf_all_as_noted - Are the files of @now all as one of the looks before noted them? */
static int gf_all_as_noted(const WpeRunHashes *now, const WpeGitFactsBefore *user, const WpeGitFactsBefore *own)
{
 size_t i;

 for (i = 0; i < now->n; i++)
  if (!gf_noted_as(user, own, &now->v[i]))
   return 0;
 return 1;
}

/** gf_note_again - Look again at every file a look before noted.  Return: 0, or -1 out of memory. */
static int gf_note_again(WpeRunHashes *now, const WpeGitFactsBefore *before)
{
 size_t i;

 for (i = 0; before && i < before->ids.n; i++)
  if (gf_note(now, before->ids.v[i].path) != 0)
   return -1;
 return 0;
}

/**
 * gf_look_after - The look when the answer is in, held against the ones before.
 * @now: receives the files the answer hangs on, as they are; for a refusal, which names none, the files that were noted.
 * Return: 1 when they all stood still, else 0.
 */
static int gf_look_after(WpeRunHashes *now, const WpeGitFacts *f, const WpeGitFactsBefore *user, const WpeGitFactsBefore *own)
{
 int noted;

 if (f->refused)
  noted = gf_note_again(now, user) == 0 && gf_note_again(now, own) == 0;
 else
  noted = gf_note_answer(now, f) == 0;
 return noted && gf_all_as_noted(now, user, own);
}

/** wpe_gitfacts_stood_still - See we_gitfacts.h. */
int wpe_gitfacts_stood_still(const WpeGitFacts *f, const WpeGitFactsBefore *user, const WpeGitFactsBefore *own)
{
 WpeRunHashes now;
 int still;

 wpe_runhash_init(&now);
 still = gf_look_after(&now, f, user, own);
 wpe_runhash_free(&now);
 return still;
}

/**
 * gf_carry_home - Name each place of an answer that lies in the home a name had in the new home too.
 * @f: the answer; @h: a name whose home changed in this task.
 *
 * The answer has the places and not the words of the config, so a place written out in the old home is carried with
 * those of "~name": one name more is asked about, and none less.
 */
static void gf_carry_home(WpeGitFacts *f, const GfHome *h)
{
 char was[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
 size_t i, places = f->n, len;

 if (wpe_path_copy(was, sizeof was, h->was) != 0 || was[0] != '/')
  return;
 gf_normalise(was);
 len = strlen(was);
 for (i = 0; i < places; i++) {
  const char *rest = f->v[i].lex + len;

  if (strncmp(f->v[i].lex, was, len) != 0 || (*rest && *rest != '/'))
   continue;
  if ((*rest ? wpe_path_join(path, sizeof path, h->home, rest + 1) : wpe_path_copy(path, sizeof path, h->home)) != 0 ||
      gf_add(f, path, f->v[i].folder, f->v[i].runs) != 0)
   f->failed = 1;                /* a place is missing: the answer is not whole */
 }
}

/**
 * gf_carry_homes - An answer that is held was given for the homes of its day: have it name those of today as well.
 *
 * What the user gets: git cannot read a config, and the user database moves a home named in it.  A hook that a run
 * puts into the new home is asked about like one in the old.
 */
static void gf_carry_homes(WpeGitFacts *f)
{
 size_t i;

 for (i = 0; f->named && i < gf_nhomes; i++)
  if (gf_homes[i].was)
   gf_carry_home(f, &gf_homes[i]);
}

/**
 * gf_cache_hold - Git refuses a repository now: hold its last answer until the files change again.
 * @f: the refusal, freed here when an answer is held; @now: the files as they were when it refused, taken over then.
 * Return: the answer, or NULL when there was none.
 */
static const WpeGitFacts *gf_cache_hold(const char *dir, WpeGitFacts *f, WpeRunHashes *now)
{
 GfCacheEntry *e = gf_cache_find(dir);

 if (!e)
  return NULL;
 wpe_runhash_free(&e->ids);
 e->ids = *now;
 wpe_runhash_init(now);
 e->facts.held = 1;
 gf_carry_homes(&e->facts);
 e->stale = 0;
 wpe_gitfacts_free(f);
 return &e->facts;
}

/** gf_cache_take - Put the answer in the table.  @now: the files it hangs on, taken over.  Return: the kept copy, or NULL out of memory. */
static const WpeGitFacts *gf_cache_take(const char *dir, WpeGitFacts *f, WpeRunHashes *now)
{
 GfCacheEntry *e = gf_cache_slot(dir);

 gf_cache_drop(e);
 e->dir = strdup(dir);
 if (!e->dir)
  return NULL;
 e->facts = *f;
 memset(f, 0, sizeof *f);
 e->ids = *now;
 wpe_runhash_init(now);
 return &e->facts;
}

/** wpe_gitfacts_cache_put - See we_gitfacts.h. */
const WpeGitFacts *wpe_gitfacts_cache_put(const char *dir, WpeGitFacts *f, const WpeGitFactsBefore *user,
                                          const WpeGitFactsBefore *own)
{
 const WpeGitFacts *kept = NULL;
 WpeRunHashes now;

 if (f->failed && !f->refused)
  return NULL;                  /* an incomplete answer is asked again next time */
 wpe_runhash_init(&now);
 if (!gf_look_after(&now, f, user, own))
  f->moved = 1;
 else if (f->refused)
  kept = gf_cache_hold(dir, f, &now);
 else
  kept = gf_cache_take(dir, f, &now);
 wpe_runhash_free(&now);
 return kept;
}

/**
 * gf_homes_forget_homeless - Forget the names git had no home for: a config that still has one has it asked again,
 * and one that was taken out costs nothing and holds no place among the names.  Their answers are asked again.
 */
static void gf_homes_forget_homeless(void)
{
 size_t i, kept = 0;

 for (i = 0; i < gf_nhomes; i++) {
  if (gf_homes[i].home[0]) {
   gf_homes[kept++] = gf_homes[i];
   continue;
  }
  free(gf_homes[i].name);
  free(gf_homes[i].home);
  free(gf_homes[i].was);
 }
 if (kept < gf_nhomes)
  gf_named_answers_stale();
 gf_nhomes = kept;
}

/** wpe_gitfacts_homes_new_task - See we_gitfacts.h. */
void wpe_gitfacts_homes_new_task(void)
{
 size_t i;

 gf_homes_forget_homeless();
 for (i = 0; i < gf_nhomes; i++) {
  free(gf_homes[i].was);
  gf_homes[i].was = NULL;
  gf_homes[i].ask = 1;
 }
}

/** gf_named_answers_stale - The kept answers that hung on a "~name" are to be asked again. */
static void gf_named_answers_stale(void)
{
 size_t i;

 for (i = 0; i < GF_CACHE_MAX; i++)
  if (gf_cache[i].dir && gf_cache[i].facts.named)
   gf_cache[i].stale = 1;
}

/** wpe_gitfacts_cache_clear - See we_gitfacts.h. */
void wpe_gitfacts_cache_clear(void)
{
 size_t i;

 for (i = 0; i < GF_CACHE_MAX; i++)
  if (gf_cache[i].dir)
   gf_cache_drop(&gf_cache[i]);
}
