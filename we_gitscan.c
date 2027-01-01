/* we_gitscan.c -- where the git entries of a workspace are.  See we_gitscan.h. */
#include <ctype.h>
#include "we_fmt.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#include "we_gitscan.h"
#include "we_places.h"
#include "we_read.h"
#include "we_ai_ownnames.h"
#include "we_seen.h"

/* The live scan whose recorded identities the workspace walk consults. */
static WpeGitScan *scan_latest;

/* git's own names: the only place they are spelled */
#define GS_DOTGIT     ".git"
#define GS_GITDIR_KEY "gitdir:"
#define GS_COMMONDIR  "commondir"
#define GS_HEAD       "HEAD"
#define GS_OBJECTS    "objects"
#define GS_REFS       "refs"
#define GS_REFTABLE   WPE_GIT_REFTABLE
#define GS_MODULES    "modules"
#define GS_CONFIG     "config"
#define GS_WORKTREES  "worktrees"
#define GS_BACKLINK   "gitdir"
#define GS_LINE_MAX   (WPE_PATH_SIZE + 16)

static const char *const gs_readonly_names[] = {
 "config", "config.worktree", "hooks", "info", "modules", "worktrees", "commondir", "gitdir", NULL
};

/* Everything git keeps at the top of a git folder that a command without git
   work may not change: the read-only names and the data git writes. */
static const char *const gs_data_names[] = {
 "config", "config.worktree", "hooks", "info", "modules", "worktrees", "commondir", "gitdir",
 "HEAD", "objects", "refs", "logs", "index", "packed-refs", "shallow", NULL
};

static const char *const gs_history_names[] = { GS_OBJECTS, GS_REFS, "logs", GS_REFTABLE, NULL };

/** wpe_git_history_names - The folders of a shared git folder a commit in a linked worktree writes. */
const char *const *wpe_git_history_names(void)
{
 return gs_history_names;
}

/** wpe_git_data_names - The names a git folder keeps its data under, for a folder that is the workspace itself and so cannot be bound read-only whole. */
const char *const *wpe_git_data_names(void)
{
 return gs_data_names;
}

/** wpe_git_readonly_names - What in a git folder a command with git work may not change. */
const char *const *wpe_git_readonly_names(void)
{
 return gs_readonly_names;
}

/** wpe_git_holdable_folders - See we_gitscan.h. */
const char *const *wpe_git_holdable_folders(void)
{
 static const char *const folders[] = { "hooks", "info", "modules", "worktrees", NULL };

 return folders;
}

/** wpe_git_holdable_files - See we_gitscan.h. */
const char *const *wpe_git_holdable_files(int linked)
{
 static const char *const own[] = { "config.worktree", "config", NULL };
 static const char *const of_linked[] = { "config.worktree", NULL };

 return linked ? of_linked : own;
}

/** gs_is_folder - Is @path a folder, not through a link? */
static int gs_is_folder(const char *path)
{
 struct stat st;

 return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/** gs_is_file - Is @path a regular file, not through a link? */
static int gs_is_file(const char *path)
{
 struct stat st;

 return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* What a file that leads git elsewhere (a .git file, a commondir) told. */
#define GS_ABSENT 0        /* there is none */
#define GS_READ   1
#define GS_UNREAD (-1)     /* there is one, and what git takes from it is not known here */

/**
 * gs_told - What the file at @path tells git, read as git reads it: through a link, the whole file, without the
 * line breaks at its end.
 * @out: receives it, "" when it was not read.
 * Return: GS_READ, GS_ABSENT, or GS_UNREAD for one that is no regular file (it is not opened: a pipe would stop
 * the editor), that may not be read, that is longer than a path or that holds a zero byte.
 */
static int gs_told(const char *path, char *out, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED("a file of a git folder", GS_LINE_MAX);
 WpeReadOutcome outcome;
 struct stat st;
 size_t len = 0;
 char *text;
 int whole;

 out[0] = '\0';
 if (stat(path, &st) != 0)
  return GS_ABSENT;
 text = S_ISREG(st.st_mode) ? wpe_read_text(path, &ask, &len, &outcome) : NULL;
 if (!text)
  return GS_UNREAD;
 while (len && (text[len - 1] == '\n' || text[len - 1] == '\r'))
  len--;
 whole = len < n && !memchr(text, '\0', len);
 if (whole) {
  memcpy(out, text, len);
  out[len] = '\0';
 }
 free(text);
 return whole ? GS_READ : GS_UNREAD;
}

/** gs_resolve - @name, absolute or relative to @base, as a real path.  0, with errno ETIMEDOUT for a folder that
 * does not answer: it is not looked into. */
static int gs_resolve(const char *base, const char *name, char *out)
{
 char joined[WPE_PATH_SIZE];

 if (name[0] == '/') {
  if (wpe_path_copy(joined, sizeof joined, name) != 0)
   return 0;
 } else if (wpe_path_join(joined, sizeof joined, base, name) != 0) {
  return 0;
 }
 return wpe_read_real_name(joined, out) != NULL;
}

/**
 * gs_common_of - The folder a git folder shares its objects and refs in, and takes its settings and hooks from.
 * Return: what its commondir told (GS_*); without one, or with one not read, @common is @gitdir itself.
 */
static int gs_common_of(const char *gitdir, char *common)
{
 char file[WPE_PATH_SIZE], line[GS_LINE_MAX], real[WPE_PATH_SIZE];
 int told;

 if (wpe_path_copy(common, WPE_PATH_SIZE, gitdir) != 0)
  common[0] = '\0';
 if (wpe_path_join(file, sizeof file, gitdir, GS_COMMONDIR) != 0)
  return GS_UNREAD;
 told = gs_told(file, line, sizeof line);
 if (told == GS_READ && line[0] && gs_resolve(gitdir, line, real) && wpe_path_copy(common, WPE_PATH_SIZE, real) != 0)
  common[0] = '\0';
 return told;
}

/** gs_gitfile - The folder the .git file @entry of the folder @top leads to.  Return: GS_*, absent when it leads nowhere. */
static int gs_gitfile(const char *entry, const char *top, char *gitdir)
{
 char line[GS_LINE_MAX];
 const char *rest = line + strlen(GS_GITDIR_KEY);
 int told = gs_told(entry, line, sizeof line);

 gitdir[0] = '\0';
 if (told != GS_READ)
  return told;
 if (strncmp(line, GS_GITDIR_KEY, strlen(GS_GITDIR_KEY)) != 0)
  return GS_ABSENT;
 if (*rest == ' ')
  rest++;                     /* one: git takes a second for the first byte of the name */
 if (gs_resolve(top, rest, gitdir))
  return GS_READ;
 gitdir[0] = '\0';
 return errno == ETIMEDOUT ? GS_UNREAD : GS_ABSENT;
}

/** wpe_git_follow - See we_gitscan.h. */
int wpe_git_follow(const char *entry, char *gitdir, char *common)
{
 char top[WPE_PATH_SIZE], *slash;
 struct stat st;
 int told;

 gitdir[0] = common[0] = '\0';
 if (stat(entry, &st) != 0 || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)))
  return 0;
 if (S_ISDIR(st.st_mode)) {
  told = realpath(entry, gitdir) ? GS_READ : GS_ABSENT;
 } else {
  if (wpe_path_copy(top, sizeof top, entry) != 0 || !(slash = strrchr(top, '/')))
   return -1;
  *slash = '\0';
  told = gs_gitfile(entry, top, gitdir);
 }
 if (told != GS_READ)
  return told;
 return gs_common_of(gitdir, common) == GS_UNREAD ? -1 : 1;
}

/** gs_config_value - The value of a "name = value" line for @name, without blanks and quotes, or NULL. */
static char *gs_config_value(char *line, const char *name)
{
 size_t n = strlen(name), end;
 char *v = line + strspn(line, " \t");

 if (strncasecmp(v, name, n) != 0)
  return NULL;
 v += n;
 v += strspn(v, " \t");
 if (*v != '=')
  return NULL;
 v += 1 + strspn(v + 1, " \t");
 end = strlen(v);
 while (end && (v[end - 1] == ' ' || v[end - 1] == '\t' || v[end - 1] == '\r' || v[end - 1] == '\n'))
  v[--end] = '\0';
 if (end > 1 && v[0] == '"' && v[end - 1] == '"') {
  v[end - 1] = '\0';
  v++;
 }
 return v;
}

/** gs_core_worktree - The work tree the git folder @gitdir names in its own settings.  1 when it names one. */
static int gs_core_worktree(const char *gitdir, char *real)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("a repository's settings");
 char file[WPE_PATH_SIZE], *text, *line, *next, *value;
 int in_core = 0, found = 0;
 WpeReadOutcome outcome;
 size_t len = 0;

 if (wpe_path_join(file, sizeof file, gitdir, GS_CONFIG) != 0 ||
     !(text = wpe_read_text(file, &ask, &len, &outcome)))
  return 0;
 for (line = text; line; line = next) {
  next = strchr(line, '\n');
  if (next)
   *next++ = '\0';
  if (line[strspn(line, " \t")] == '[')
   in_core = strncasecmp(line + strspn(line, " \t"), "[core]", 6) == 0;
  else if (in_core && (value = gs_config_value(line, "worktree")) != NULL)
   found = gs_resolve(gitdir, value, real);
 }
 free(text);
 return found;
}

/** gs_names_key - Is the key @key set anywhere in the settings @text, also behind a section on the same line?  A
 *  comment that looks like it counts too. */
static int gs_names_key(const char *text, const char *key)
{
 const size_t n = strlen(key);
 const char *p;

 for (p = text; *p; p++)
  if ((p == text || strchr(" \t\r\n]", p[-1])) && strncasecmp(p, key, n) == 0 &&
      strchr("=\r\n#;", p[n + strspn(p + n, " \t")]))
   return 1;
 return 0;
}

/** wpe_git_names_work_tree - See we_gitscan.h. */
int wpe_git_names_work_tree(const char *gitdir)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("a repository's settings");
 char file[WPE_PATH_SIZE], *text;
 WpeReadOutcome outcome;
 struct stat st;
 size_t len = 0;
 int found;

 if (wpe_git_config_path(gitdir, file, sizeof file) != 0)
  return 1;
 if (lstat(file, &st) != 0)
  return errno != ENOENT;
 text = wpe_read_text(file, &ask, &len, &outcome);
 found = !text || gs_names_key(text, "worktree");
 free(text);
 return found;
}

/**
 * gs_in_modules - Is @gitdir the folder of the submodule at @top: kept by a repository that holds
 * @top, and naming @top itself as its work tree?  Without the second half a .git file could name any
 * other submodule's folder of that repository.
 */
static int gs_in_modules(const char *gitdir, const char *top)
{
 const char *at = strstr(gitdir, "/" GS_DOTGIT "/" GS_MODULES "/");
 size_t n = at ? (size_t)(at - gitdir) : 0;
 char tree[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (!n || strncmp(top, gitdir, n) != 0 || top[n] != '/')
  return 0;
 return gs_core_worktree(gitdir, tree) && realpath(top, real) && strcmp(tree, real) == 0;
}

/** gs_worktree_names - Is @gitdir one of @common's worktrees, and does it name @dotgit as its own? */
static int gs_worktree_names(const char *gitdir, const char *common, const char *dotgit)
{
 char file[WPE_PATH_SIZE], line[GS_LINE_MAX], named[WPE_PATH_SIZE];

 if (!wpe_git_is_worktree_of(gitdir, common))
  return 0;
 return wpe_path_join(file, sizeof file, gitdir, GS_BACKLINK) == 0 && gs_told(file, line, sizeof line) == GS_READ &&
        line[0] && gs_resolve(gitdir, line, named) && strcmp(named, dotgit) == 0;
}

/** wpe_git_entry_path - See we_gitscan.h. */
int wpe_git_entry_path(const char *top, char *out, size_t n)
{
 return wpe_path_join(out, n, top, GS_DOTGIT);
}

/** gs_named_silent - The folder the file @path names after @prefix, taken from @base: is it silent?  Then @out has it. */
static int gs_named_silent(const char *path, const char *prefix, const char *base, char *out, size_t n)
{
 char line[GS_LINE_MAX];
 const char *name = line + strlen(prefix);

 if (gs_told(path, line, sizeof line) != GS_READ || strncmp(line, prefix, strlen(prefix)) != 0)
  return 0;
 if (*prefix && *name == ' ')
  name++;
 if (!*name || (name[0] == '/' ? wpe_path_copy(out, n, name) : wpe_path_join(out, n, base, name)) != 0)
  return 0;
 return wpe_read_path_silent(out) ? 1 : -1;
}

/** wpe_git_silent_folder - See we_gitscan.h. */
int wpe_git_silent_folder(const char *top, char *out, size_t n)
{
 char entry[WPE_PATH_SIZE], common[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 struct stat st;
 int told;

 if (wpe_git_entry_path(top, entry, sizeof entry) != 0)
  return 0;
 if (wpe_read_path_silent(entry))              /* the entry itself, or a link in its place */
  return wpe_path_copy(out, n, entry) == 0;
 if (stat(entry, &st) != 0 || !S_ISREG(st.st_mode))
  return 0;
 told = gs_named_silent(entry, GS_GITDIR_KEY, top, out, n);
 if (told >= 0)                                /* silent, or the entry names no folder */
  return told > 0;
 if (wpe_git_commondir_path(out, file, sizeof file) != 0 || wpe_path_copy(common, sizeof common, out) != 0)
  return 0;
 return gs_named_silent(file, "", common, out, n) == 1;
}

/** wpe_git_claims - See we_gitscan.h. */
int wpe_git_claims(const char *top, const char *gitdir, const char *common)
{
 char entry[WPE_PATH_SIZE], dotgit[WPE_PATH_SIZE];

 if (!wpe_git_has_shape(common) || wpe_git_entry_path(top, entry, sizeof entry) != 0 || !realpath(entry, dotgit))
  return 0;
 if (strcmp(gitdir, common) != 0)
  return gs_worktree_names(gitdir, common, dotgit);
 return (gs_is_folder(entry) && strcmp(gitdir, dotgit) == 0) || gs_in_modules(gitdir, top);
}

/** gs_keeps_reftable - Does the git folder @dir keep its refs in reftable? */
static int gs_keeps_reftable(const char *dir)
{
 char p[WPE_PATH_SIZE];

 return dir[0] && wpe_path_join(p, sizeof p, dir, GS_REFTABLE) == 0 && gs_is_folder(p);
}

/**
 * gs_git_identities_grow - Make room for one more recorded git folder identity.
 * @s: the scan whose parallel device and inode arrays grow together.
 * Return: 0, or -1 out of memory with the existing identities untouched.
 */
static int gs_git_identities_grow(WpeGitScan *s)
{
 size_t room = s->gcap ? s->gcap * 2 : 16;
 dev_t *bdev = malloc(room * sizeof *s->git_dev);
 ino_t *bino = malloc(room * sizeof *s->git_ino);
 size_t i;

 if (!bdev || !bino) {
  free(bdev);
  free(bino);
  return -1;
 }
 for (i = 0; i < s->ngit; i++) {
  bdev[i] = s->git_dev[i];
  bino[i] = s->git_ino[i];
 }
 free(s->git_dev);
 free(s->git_ino);
 s->git_dev = bdev;
 s->git_ino = bino;
 s->gcap = room;
 return 0;
}

/**
 * gs_record_git_identity - Keep the identity of a git folder for later walks.
 * @s: the scan being built; @gitdir: the folder whose identity is recorded.
 * Return: 0 when the folder was recorded or has no usable identity, -1 out of memory.
 */
static int gs_record_git_identity(WpeGitScan *s, const char *gitdir)
{
 WpeSeen seen;
 WpeSeenIdent ident;

 if (wpe_seen_look_name(gitdir, 1, &seen) != 0)
  return 0;
 wpe_seen_ident_of_seen(&seen, &ident);
 if (!wpe_seen_ident_known(&ident))
  return 0;
 if (s->ngit == s->gcap && gs_git_identities_grow(s) != 0)
  return -1;
 s->git_dev[s->ngit] = ident.ident_dev;
 s->git_ino[s->ngit] = ident.ident_ino;
 s->ngit++;
 return 0;
}

/** gs_add - Keep an entry. Return 0, or -1 out of memory. */
static int gs_add(WpeGitScan *s, int kind, int outside, const char *path, const char *gitdir,
                  const char *common, const char *top)
{
 WpeGitEntry *e;
 size_t i;

 for (i = 0; i < s->n; i++)
  if (strcmp(s->v[i].path, path) == 0)
   return 0;
 if (s->n >= WPE_GIT_ENTRY_MAX) {
  s->partial = 1;
  return 0;
 }
 if (s->n == s->cap) {
  size_t room = s->cap ? s->cap * 2 : 16;
  WpeGitEntry *bigger = realloc(s->v, room * sizeof *s->v);

  if (!bigger)
   return -1;
  s->v = bigger;
  s->cap = room;
 }
 e = &s->v[s->n++];
 memset(e, 0, sizeof *e);
 e->kind = kind;
 e->outside = outside;
 if (wpe_path_copy(e->path, sizeof e->path, path) != 0 || wpe_path_copy(e->gitdir, sizeof e->gitdir, gitdir) != 0 ||
     wpe_path_copy(e->common, sizeof e->common, common) != 0 || wpe_path_copy(e->top, sizeof e->top, top) != 0) {
  s->n--;
  s->partial = 1;
  return 0;
 }
 e->reftable = gs_keeps_reftable(e->gitdir) || gs_keeps_reftable(e->common);

 /* The workspace walk asks these identities which private folders not to enter. */
 if ((kind == WPE_GIT_FOLDER || kind == WPE_GIT_BARE) && gs_record_git_identity(s, gitdir) != 0)
  return -1;
 return 0;
}

/** gs_is_bare - Does @dir have the shape of a git folder (HEAD, objects/, refs/)? */
static int gs_is_bare(const char *dir)
{
 char p[WPE_PATH_SIZE];

 if (wpe_path_join(p, sizeof p, dir, GS_HEAD) != 0 || !gs_is_file(p))
  return 0;
 if (wpe_path_join(p, sizeof p, dir, GS_OBJECTS) != 0 || !gs_is_folder(p))
  return 0;
 return wpe_path_join(p, sizeof p, dir, GS_REFS) == 0 && gs_is_folder(p);
}

/** wpe_git_has_shape - See we_gitscan.h. */
int wpe_git_has_shape(const char *dir)
{
 return gs_is_bare(dir);
}

/** gs_may_enter - May @dir/@name be entered, for git?  It asks for the right only, which a program's file has too. */
static int gs_may_enter(const char *dir, const char *name)
{
 char p[WPE_PATH_SIZE];

 return wpe_path_join(p, sizeof p, dir, name) == 0 && access(p, X_OK) == 0;
}

/**
 * gs_is_taken - Does git take @dir itself for a git folder?  Its own rule: a HEAD, which may be a link, even one
 * to nothing, and objects and refs, links or not, that may be entered, in the folder its commondir names.  One
 * whose commondir cannot be read here counts.
 */
static int gs_is_taken(const char *dir)
{
 char p[WPE_PATH_SIZE], common[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(p, sizeof p, dir, GS_HEAD) != 0 || lstat(p, &st) != 0 || (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)))
  return 0;
 return gs_common_of(dir, common) == GS_UNREAD ||
        (gs_may_enter(common, GS_OBJECTS) && gs_may_enter(common, GS_REFS));
}

/** gs_dotgit - The entry a folder's .git is, if any. */
static int gs_dotgit(WpeGitScan *s, const char *top, int outside)
{
 char entry[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];
 struct stat st;
 int told;

 if (wpe_path_join(entry, sizeof entry, top, GS_DOTGIT) != 0 || lstat(entry, &st) != 0)
  return 0;
 if (S_ISLNK(st.st_mode))
  return gs_add(s, WPE_GIT_LINK, outside, entry, "", "", top) == 0 ? 1 : -1;
 if (S_ISDIR(st.st_mode)) {
  if (!realpath(entry, gitdir))
   return 0;
  (void)gs_common_of(gitdir, common);
  return gs_add(s, WPE_GIT_FOLDER, outside, entry, gitdir, common, top) == 0 ? 1 : -1;
 }
 if (!S_ISREG(st.st_mode))
  return 0;
 told = gs_gitfile(entry, top, gitdir);
 if (told == GS_ABSENT || (told == GS_UNREAD && !s->wide))
  return 0;
 common[0] = '\0';
 if (told == GS_READ)
  (void)gs_common_of(gitdir, common);
 /* The folder behind it is git's own by git's rule, also when it keeps its objects elsewhere and has no bare shape;
    a folder of the user's that the file names is not. */
 if (gitdir[0] && gs_is_taken(gitdir) && gs_record_git_identity(s, gitdir) != 0)
  return -1;
 return gs_add(s, WPE_GIT_FILE, outside, entry, gitdir, common, top) == 0 ? 1 : -1;
}

/** gs_note_dir - Remember a visited folder when the caller asked for the list. */
static void gs_note_dir(WpeGitScan *s, const char *dir)
{
 char **bigger;
 char *copy;

 if (!s->record_dirs)
  return;
 if (s->ndirs == s->dcap) {
  size_t room = s->dcap ? s->dcap * 2 : 64;

  bigger = realloc(s->dirs, room * sizeof *s->dirs);
  if (!bigger)
   return;
  s->dirs = bigger;
  s->dcap = room;
 }
 copy = strdup(dir);
 if (copy)
  s->dirs[s->ndirs++] = copy;
}

/** wpe_git_scan_saw_dir - See we_gitscan.h. */
int wpe_git_scan_saw_dir(const WpeGitScan *s, const char *path)
{
 size_t i;

 for (i = 0; i < s->ndirs; i++)
  if (strcmp(s->dirs[i], path) == 0)
   return 1;
 return 0;
}

/** wpe_git_dirs_push - Remember a folder to look at. Return 0, or -1 out of memory. */
int wpe_git_dirs_push(WpeGitDirStack *p, const char *dir)
{
 char *copy = strdup(dir);

 if (!copy)
  return -1;
 if (p->n == p->cap) {
  size_t room = p->cap ? p->cap * 2 : 64;
  char **bigger = realloc(p->v, room * sizeof *p->v);

  if (!bigger) {
   free(copy);
   return -1;
  }
  p->v = bigger;
  p->cap = room;
 }
 p->v[p->n++] = copy;
 return 0;
}

/** wpe_git_dirs_free - Give back the folders not looked at (the walk stopped early). */
void wpe_git_dirs_free(WpeGitDirStack *p)
{
 while (p->n)
  free(p->v[--p->n]);
 free(p->v);
 memset(p, 0, sizeof *p);
}

/** gs_leads_to_folder - Is @dir/@name a folder, or what leads to one? */
static int gs_leads_to_folder(const char *dir, const char *name)
{
 char p[WPE_PATH_SIZE];
 struct stat st;

 return wpe_path_join(p, sizeof p, dir, name) == 0 && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/** gs_child_is_entry - Is @child a git folder of the bare shape? If so it is kept, and entered by a wide walk only. */
static int gs_child_is_entry(WpeGitScan *s, const char *child, int *rc)
{
 int bare = gs_is_bare(child);
 char real[WPE_PATH_SIZE];
 size_t before = s->n;

 if ((!bare && !(s->wide && gs_is_taken(child))) || !realpath(child, real))
  return 0;
 *rc = gs_add(s, WPE_GIT_BARE, 0, child, real, real, "");
 if (!bare && s->n > before)
  s->v[s->n - 1].inner = 1;
 return *rc != 0 || !s->wide;
}

/** gs_inside_bare - Does @path lie in a git folder of the bare shape the scan has met? */
static int gs_inside_bare(const WpeGitScan *s, const char *path)
{
 size_t i, n;

 for (i = 0; i < s->n; i++) {
  n = strlen(s->v[i].path);
  if (s->v[i].kind == WPE_GIT_BARE && strncmp(path, s->v[i].path, n) == 0 && path[n] == '/')
   return 1;
 }
 return 0;
}

/**
 * gs_visit_child - One name below a folder being looked at.
 * @dir: the folder; @name: the name; @dev: the workspace's device; @todo:
 * the folders still to look at.  A folder on another device or a path that is
 * too long makes the walk partial: it is never skipped without saying so.
 * Return: 0, or -1 out of memory.
 */
static int gs_visit_child(WpeGitScan *s, const char *dir, const char *name, dev_t dev, WpeGitDirStack *todo)
{
 char child[WPE_PATH_SIZE];
 WpeSeen seen;
 WpeSeenIdent ident;
 int rc = 0;

 if (wpe_own_is_dot_entry(name))
  return 0;
 if (wpe_path_join(child, sizeof child, dir, name) != 0) {
  s->partial = 1;
  return 0;
 }
 /* A mount point is taken as the kernel holds it: a dead mount is not waited for, and its other
    device makes the scan partial below.  Where nobody could ask the mount (the table of mounts is
    a list) it has no identity, and that is another device too. */
 if (wpe_seen_look_listed(AT_FDCWD, child, 0, &seen) != 0 || !wpe_seen_known(&seen) || wpe_seen_kind(&seen) != S_IFDIR)
  return 0;
 wpe_seen_ident_of_seen(&seen, &ident);
 if (wpe_seen_ident_known(&ident) && wpe_git_scan_is_git_folder(ident.ident_dev, ident.ident_ino))
  return 0;
 if (!wpe_seen_ident_known(&ident) || ident.ident_dev != dev) {
  s->partial = 1;
  return 0;
 }
 if (gs_child_is_entry(s, child, &rc))
  return rc;
 return wpe_git_dirs_push(todo, child);
}

/** gs_may_be_folder - Can the listed entry be a folder?  A file is told by the list alone, so it costs no look. */
static int gs_may_be_folder(const struct dirent *e)
{
#ifdef DT_DIR
 return e->d_type == DT_DIR || e->d_type == DT_UNKNOWN;
#else
 (void)e;
 return 1;
#endif
}

/** gs_is_object_folder - Is @dir the objects/ of a git folder of the bare shape the scan has met? */
static int gs_is_object_folder(const WpeGitScan *s, const char *dir)
{
 const char *leaf = strrchr(dir, '/');
 size_t i, n = leaf ? (size_t)(leaf - dir) : 0;

 if (!leaf || strcmp(leaf + 1, GS_OBJECTS) != 0)
  return 0;
 for (i = 0; i < s->n; i++)
  if (s->v[i].kind == WPE_GIT_BARE && strncmp(dir, s->v[i].path, n) == 0 && s->v[i].path[n] == '\0')
   return 1;
 return 0;
}

/** gs_is_object_name - Is @name one git itself keeps in objects/: the first two digits of an object, pack, info? */
static int gs_is_object_name(const char *name)
{
 return (strlen(name) == 2 && strspn(name, "0123456789abcdef") == 2) || strcmp(name, "pack") == 0 ||
        strcmp(name, "info") == 0;
}

/** gs_note_shut - Remember the first folder that git can be run in or below and that cannot be listed here. */
static void gs_note_shut(WpeGitScan *s, const char *dir)
{
 if (s->wide && !s->shut && access(dir, X_OK) == 0)
  s->shut = strdup(dir);
}

/**
 * gs_visit - Look at one folder: its own .git, and the folders below it.
 * @dir: the folder; @dev, @todo: as gs_visit_child.
 * The entry itself is never entered, but the work tree around it is: a
 * repository inside a repository is an entry too.
 * Return: 0, or -1 out of memory.
 */
static int gs_visit(WpeGitScan *s, const char *dir, dev_t dev, WpeGitDirStack *todo)
{
 struct dirent *e;
 DIR *d;
 int rc = 0, store = s->wide && gs_is_object_folder(s, dir);
 size_t before = s->n;

 gs_note_dir(s, dir);
 if (gs_dotgit(s, dir, 0) < 0)
  return -1;
 if (s->wide && s->n > before)
  s->v[s->n - 1].inner = gs_inside_bare(s, dir) || gs_is_bare(dir);
 d = opendir(dir);
 if (!d) {
  if (errno == EACCES)
   gs_note_shut(s, dir);
  else if (errno != ENOENT && errno != ENOTDIR)
   s->partial = 1;
  return 0;
 }
 while (rc == 0 && (e = readdir(d)) != NULL)
  if (gs_may_be_folder(e) && !(store && gs_is_object_name(e->d_name)))
   rc = gs_visit_child(s, dir, e->d_name, dev, todo);
 closedir(d);
 return rc;
}

/** gs_next - Look at one folder more of a walk.  1 when it goes on, 0 when it is done, -1 out of memory. */
static int gs_next(WpeGitScan *s, dev_t dev, WpeGitDirStack *todo)
{
 char *dir;
 int rc;

 if (!todo->n)
  return 0;
 if (++s->folders > WPE_GIT_WALK_FOLDERS) {
  s->partial = 1;
  return 0;
 }
 dir = todo->v[--todo->n];
 rc = gs_visit(s, dir, dev, todo);
 free(dir);
 return rc < 0 ? -1 : 1;
}

/**
 * gs_walk - Look for entries in @root and every folder below it.
 * No recursion and no depth limit; only the count of folders is bounded, and
 * reaching it makes the scan partial.
 */
static int gs_walk(WpeGitScan *s, const char *root, dev_t dev)
{
 WpeGitDirStack todo;
 int rc = 0;

 memset(&todo, 0, sizeof todo);
 if (wpe_git_dirs_push(&todo, root) != 0)
  return -1;
 do
  rc = gs_next(s, dev, &todo);
 while (rc > 0);
 wpe_git_dirs_free(&todo);
 return rc;
}

/** gs_upward - The entry a workspace inside a bigger repository belongs to. */
static int gs_upward(WpeGitScan *s, const char *root)
{
 char dir[WPE_PATH_SIZE], *slash;

 if (wpe_path_copy(dir, sizeof dir, root) != 0)
  return 0;
 for (;;) {
  slash = strrchr(dir, '/');
  if (!slash || slash == dir)
   return 0;
  *slash = '\0';
  if (gs_dotgit(s, dir, 1))
   return 0;
 }
}

/** Which folders gs_scan looks in. */
enum { GS_SCAN_OWN, GS_SCAN_ALL, GS_SCAN_RECORD };

/**
 * gs_scan - Find the git entries of a workspace.
 * @root: the workspace folder; @s: receives them; @how: GS_SCAN_*.
 *
 * The workspace's own .git is the first; folders below are walked within the
 * bounds, unless only the own one is asked for; when there is none at the root,
 * the entry above it is the one git would use for the workspace.
 */
static int gs_scan(const char *root, WpeGitScan *s, int how)
{
 struct stat st;
 char real[WPE_PATH_SIZE], here[WPE_PATH_SIZE];
 int found;

 memset(s, 0, sizeof *s);
 scan_latest = s;
 s->record_dirs = how == GS_SCAN_RECORD;
 if (!realpath(root, real) || lstat(real, &st) != 0 || !S_ISDIR(st.st_mode))
  return 0;
 if (wpe_path_copy(here, sizeof here, real) != 0)
  return 0;
 found = gs_dotgit(s, here, 0);
 if (found < 0)
  return -1;
 /* the root itself can be the git folder (HEAD, objects/, refs/ beside a
    core.worktree): git finds it by the same rule as a child */
 if (gs_is_bare(here) && gs_add(s, WPE_GIT_BARE, 0, here, here, here, "") != 0)
  return -1;
 if (how != GS_SCAN_OWN && gs_walk(s, here, st.st_dev) != 0)   /* looks at the root's own .git again: no duplicate, entries are kept once */
  return -1;
 if (!found && gs_upward(s, here) != 0)
  return -1;
 return 0;
}

/** wpe_git_scan - See we_gitscan.h.  @s need not be initialised. */
int wpe_git_scan(const char *root, WpeGitScan *s)
{
 int rc = gs_scan(root, s, GS_SCAN_ALL);
 scan_latest = s;
 return rc;
}

/** wpe_git_scan_own - See we_gitscan.h. */
int wpe_git_scan_own(const char *root, WpeGitScan *s)
{
 return gs_scan(root, s, GS_SCAN_OWN);
}

/** wpe_git_walk_begin - See we_gitscan.h. */
int wpe_git_walk_begin(WpeGitWalk *k, const char *root)
{
 char real[WPE_PATH_SIZE];
 WpeSeenIdent ident;
 WpeSeen seen;

 memset(k, 0, sizeof *k);
 k->found.wide = 1;
 if (!realpath(root, real) || wpe_seen_look_name(real, 0, &seen) != 0 || wpe_seen_kind(&seen) != S_IFDIR)
  return -1;
 wpe_seen_ident_of_seen(&seen, &ident);
 k->dev = ident.ident_dev;
 /* the root itself can be the git folder, as in gs_scan */
 if (gs_is_taken(real) && gs_add(&k->found, WPE_GIT_BARE, 0, real, real, real, "") != 0)
  return -1;
 if (k->found.n && !gs_is_bare(real))
  k->found.v[0].inner = 1;
 return wpe_git_dirs_push(&k->todo, real);
}

/** gs_ms_since - Milliseconds since @began on a clock that only goes forward. */
static long gs_ms_since(const struct timespec *began)
{
 struct timespec now;

 if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
  return 0;
 return (long)(now.tv_sec - began->tv_sec) * 1000 + (now.tv_nsec - began->tv_nsec) / 1000000;
}

/** wpe_git_walk_on - See we_gitscan.h. */
int wpe_git_walk_on(WpeGitWalk *k, long ms)
{
 WpeGitScan *before = scan_latest;
 struct timespec began = { 0, 0 };
 int rc;

 (void)clock_gettime(CLOCK_MONOTONIC, &began);
 scan_latest = &k->found;             /* a .git folder this walk has met is not entered */
 do
  rc = gs_next(&k->found, k->dev, &k->todo);
 while (rc > 0 && (ms == 0 || gs_ms_since(&began) < ms));
 scan_latest = before;
 return rc;
}

/** wpe_git_walk_free - See we_gitscan.h. */
void wpe_git_walk_free(WpeGitWalk *k)
{
 wpe_git_dirs_free(&k->todo);
 wpe_git_scan_free(&k->found);
}

/** wpe_git_is_worktree_of - See we_gitscan.h. */
int wpe_git_is_worktree_of(const char *gitdir, const char *common)
{
 char all[WPE_PATH_SIZE];
 const char *leaf = strrchr(gitdir, '/');

 return leaf && wpe_path_join(all, sizeof all, common, GS_WORKTREES) == 0 &&
        strlen(all) == (size_t)(leaf - gitdir) && strncmp(gitdir, all, strlen(all)) == 0;
}

/** wpe_git_scan_recording - See we_gitscan.h. */
int wpe_git_scan_recording(const char *root, WpeGitScan *s)
{
 int rc = gs_scan(root, s, GS_SCAN_RECORD);
 scan_latest = s;
 return rc;
}

/**
 * wpe_git_scan_is_git_folder - Is this folder a git folder by its identity?
 * @dev: the device number from stat; @ino: the inode number from stat.
 * Return: 1 when the folder is one of the git folders the scan found,
 * 0 otherwise.
 *
 * What the user gets: the walk skips a .git folder by its identity (dev/ino),
 * not by its name. A folder named .git that is not a git folder (a nested
 * repository the scan did not enter, a file the run made called .git) is a
 * row the walk enters. The owner of "what is a git folder" is the scan,
 * which knows the exact dev/ino of every entry it kept.
 */
int wpe_git_scan_is_git_folder(dev_t dev, ino_t ino)
{
 size_t i;

 if (!scan_latest)
  return 0;
 for (i = 0; i < scan_latest->ngit; i++)
  if (scan_latest->git_dev[i] == dev && scan_latest->git_ino[i] == ino)
   return 1;
 return 0;
}

/* ---- what a repository brought with it that git would run ---- */

#define GS_HOOKS            "hooks"
#define GS_CONFIG_WORKTREE  "config.worktree"
#define GS_HOOK_SAMPLE      ".sample"
#define GS_KEY_MAX          64
#define GS_URL_HELPER       "::"     /* "<helper>::<address>": git runs a program for it */
#define GS_URL_BODY         "://"    /* "<scheme>://...": so does a scheme git has not itself */
#define GS_SCHEME_BYTES     "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-."
#define GS_EXEC_BITS        (S_IXUSR | S_IXGRP | S_IXOTH)

/** wpe_git_commondir_path - See we_gitscan.h. */
int wpe_git_commondir_path(const char *gitdir, char *out, size_t n)
{
 return wpe_path_join(out, n, gitdir, GS_COMMONDIR) == 0 ? 0 : -1;
}

/* The settings git and everyday work write that name no program: "section.key", "*" for every key. */
static const char *const gs_plain_keys[] = {
 "core.repositoryformatversion", "core.filemode", "core.bare", "core.logallrefupdates", "core.ignorecase",
 "core.precomposeunicode", "core.symlinks", "core.worktree", "core.autocrlf", "core.safecrlf", "core.eol",
 "core.quotepath", "core.untrackedcache", "core.sparsecheckout", "core.sparsecheckoutcone",
 "core.sharedrepository", "core.compression", "core.protecthfs", "core.protectntfs", "core.abbrev",
 "core.whitespace", "core.splitindex", "core.commitgraph", "core.multipackindex", "extensions.*", "user.*",
 "color.*", "branch.*", "remote.url", "remote.pushurl", "remote.fetch", "remote.push", "remote.tagopt",
 "remote.mirror", "remote.prune", "remote.promisor", "remote.partialclonefilter", "submodule.url",
 "submodule.active", "submodule.branch", "submodule.update", "submodule.ignore", "push.*", "pull.*",
 "init.defaultbranch", "init.defaultobjectformat", "init.defaultrefformat", "fetch.*", "status.*", "log.*", "advice.*", "rerere.*", "index.*", "pack.*", "transfer.*",
 "gc.auto", "merge.ff", "merge.conflictstyle", "commit.gpgsign", "lfs.url", "lfs.repositoryformatversion",
 /* and what git gui, gh, git-lfs and a user's day write */
 "remote.gh-resolved", "remote.pushdefault", "remote.skipfetchall", "remote.followremotehead", "submodule.recurse",
 "submodule.fetchjobs", "rebase.autosquash", "rebase.autostash", "rebase.updaterefs", "rebase.stat", "gui.geometry",
 "gui.wmstate", "gui.encoding", "gui.fontui", "gui.fontdiff", "lfs.locksverify", "lfs.access", "diff.algorithm",
 "diff.renames", "diff.renamelimit", "diff.colormoved", "diff.context", "diff.submodule", "diff.noprefix",
 "diff.mnemonicprefix", "tag.gpgsign", "tag.sort", "http.postbuffer", "http.version", "http.lowspeedlimit",
 "http.lowspeedtime", "maintenance.auto", "maintenance.strategy", "commit.verbose", "commit.cleanup", "commit.status",
 "merge.renames", "merge.renamelimit", "merge.stat", "merge.log", "merge.autostash", "gc.autodetach", "gc.autopacklimit",
 "gc.pruneexpire", "gc.worktreepruneexpire", "gc.reflogexpire", "gc.reflogexpireunreachable", "core.longpaths",
 "core.trustctime", "core.checkstat", "core.preloadindex", "core.fscache", "core.hidedotfiles", NULL
};

/** gs_key_ends - Does the key end with @word? */
static int gs_key_ends(const char *key, const char *word)
{
 size_t n = strlen(key), w = strlen(word);

 return n > w && strcmp(key + n - w, word) == 0;
}

/** gs_is_helped - Is @url an address git leaves to a program git-remote-<its scheme>?  Those of http and ftp are
 *  git's own; git compares the letters as they are. */
static int gs_is_helped(const char *url)
{
 static const char *const own[] = { "https", "http", "ssh", "git", "file", "git+ssh", "ssh+git", "ftp", "ftps", NULL };
 const size_t len = strspn(url, GS_SCHEME_BYTES);
 int i;

 if (strstr(url, GS_URL_HELPER))
  return 1;
 if (!len || strncmp(url + len, GS_URL_BODY, strlen(GS_URL_BODY)) != 0)
  return 0;                  /* a path, or ssh's "host:path" */
 for (i = 0; own[i]; i++)
  if (strlen(own[i]) == len && strncmp(url, own[i], len) == 0)
   return 0;
 return 1;
}

/** gs_value_is_plain - Is the value of a plain key one that still names no program? */
static int gs_value_is_plain(const char *key, const char *value)
{
 /* a branch's remote may be an address itself */
 int url = gs_key_ends(key, "url") || gs_key_ends(key, "remote") || gs_key_ends(key, "pushdefault");

 if ((url || strcmp(key, "submodule.update") == 0) && strpbrk(value, "\"\\"))
  return 0;                  /* quotes or escapes inside: git reads another value than these bytes */
 if (url && gs_is_helped(value))
  return 0;
 return strcmp(key, "submodule.update") != 0 || value[0] != '!';
}

/** gs_key_is_plain - Is "section.key" with @value one git or everyday work writes, naming no program? */
static int gs_key_is_plain(const char *key, const char *value)
{
 size_t i, n;

 if (strcmp(key, "core.fsmonitor") == 0)
  return strcasecmp(value, "true") == 0 || strcasecmp(value, "false") == 0;   /* git's own monitor, or none */
 for (i = 0; gs_plain_keys[i]; i++) {
  n = strlen(gs_plain_keys[i]);
  if (gs_plain_keys[i][n - 1] == '*' ? strncmp(key, gs_plain_keys[i], n - 1) == 0 : strcmp(key, gs_plain_keys[i]) == 0)
   return gs_value_is_plain(key, value);
 }
 return 0;
}

int wpe_git_config_path(const char *common, char *out, size_t n)
{
 return wpe_path_join(out, n, common, GS_CONFIG) == 0 ? 0 : -1;
}

int wpe_git_setting_is_plain(const char *key, const char *value)
{
 /* a merge strategy is a program git-merge-<name>, and config.worktree counts only by the last one: whoever
    looks at a whole repository reads that file by itself */
 static const char *const careful[] = { "branch.mergeoptions", "pull.twohead", "pull.octopus",
                                        "extensions.worktreeconfig", NULL };
 int i;

 for (i = 0; careful[i]; i++)
  if (strcmp(key, careful[i]) == 0)
   return 0;
 return gs_key_is_plain(key, value);
}

/** The bytes git takes for the name of a section or of a key. */
#define GS_NAME_BYTES "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-"

/** gs_word - Copy the name at @p, lowercased, into @out; the first byte after it. */
static const char *gs_word(const char *p, char *out, size_t n)
{
 size_t i, len = strspn(p, GS_NAME_BYTES);

 for (i = 0; i < len && i + 1 < n; i++)
  out[i] = (char)tolower((unsigned char)p[i]);
 out[i] = '\0';
 return p + len;
}

/** gs_section - Take the "[section ...]" at @p into @section; the first byte after its bracket. */
static const char *gs_section(const char *p, char *section, size_t n)
{
 int quoted = 0;

 for (p = gs_word(p + 1, section, n); *p && (quoted || *p != ']'); p++) {
  if (*p == '\\' && p[1])
   p++;
  else if (*p == '"')
   quoted = !quoted;
 }
 return *p ? p + 1 : p;
}

/** Where the reading of a config is: what git keeps from one line to the next. */
typedef struct {
 char section[GS_KEY_MAX];     /* the section in force, lowercased, without its subsection */
 const char *head;             /* its header as it is written, the subsection too, and the length of it */
 size_t headlen;
 int goes_on, quoted;          /* the value goes on in the next line, and inside quotes */
} GsConfig;

/** gs_value_goes_on - Take a value's line: does it go on in the next (a backslash at its end, outside a comment)? */
static int gs_value_goes_on(const char *p, int *quoted)
{
 for (; *p; p++) {
  if (*p == '\\') {
   if (!p[1] || (p[1] == '\r' && !p[2]))
    return 1;
   p++;
  } else if (*p == '"') {
   *quoted = !*quoted;
  } else if (!*quoted && (*p == '#' || *p == ';')) {
   break;
  }
 }
 *quoted = 0;
 return 0;
}

/** gs_line_sections - Take every "[section]" the line begins with, as git does; the first byte after them. */
static const char *gs_line_sections(const char *p, GsConfig *c)
{
 for (p += strspn(p, " \t\r"); *p == '['; p += strspn(p, " \t\r")) {
  c->head = p;
  p = gs_section(p, c->section, sizeof c->section);
  c->headlen = (size_t)(p - c->head);
 }
 return p;
}

/**
 * gs_line_key - One line of a config: take its sections and its key.
 * @c: updated; @key: receives "section.key" of a setting that could name a program.
 * Return: 1 for such a setting.
 */
static int gs_line_key(const char *line, GsConfig *c, char *key, size_t n)
{
 char name[GS_KEY_MAX], value[GS_LINE_MAX];
 const char *p = gs_line_sections(line, c), *cr;
 size_t len;

 if (!*p || *p == '#' || *p == ';')
  return 0;
 p = gs_word(p, name, sizeof name);
 p += strspn(p, " \t");
 if (*p == '=')
  p += 1 + strspn(p + 1, " \t");
 c->goes_on = gs_value_goes_on(p, &c->quoted);
 cr = strchr(p, '\r');
 len = strcspn(p, "\r#;");
 while (len && (p[len - 1] == ' ' || p[len - 1] == '\t'))
  len--;
 if (len > 1 && p[0] == '"' && p[len - 1] == '"') {
  p++;
  len -= 2;
 }
 if (wpe_fmt_whole(key, n, "%s.%s", c->section, name) != 0 || (cr && cr[1]))
  return 1;                  /* a carriage return inside a line belongs to the value for git */
 if (len >= sizeof value)
  len = sizeof value - 1;
 memcpy(value, p, len);
 value[len] = '\0';
 return !gs_key_is_plain(key, value);
}

/**
 * gs_config_tell - Tell @fn one line of a setting, behind its section's header: the same line under another
 * branch, filter or address is another setting.
 */
static int gs_config_tell(const GsConfig *c, const char *what, const char *line, WpeGitProgramFn fn, void *data)
{
 size_t n = strlen(line);
 char *content = malloc(c->headlen + n + 1);
 int found;

 if (!content)
  return fn(what, line, data);
 if (c->headlen)
  memcpy(content, c->head, c->headlen);
 memcpy(content + c->headlen, line, n + 1);
 found = fn(what, content, data);
 free(content);
 return found;
}

/** gs_text_each - Every setting in @text, the settings file @file, that could name a program.  @text is cut into
 *  its lines. */
static int gs_text_each(char *text, const char *file, WpeGitProgramFn fn, void *data)
{
 char key[2 * GS_KEY_MAX], *line, *next;
 char what[3 * GS_KEY_MAX] = "";
 GsConfig c = { "", NULL, 0, 0, 0 };
 int found = 0;

 line = strncmp(text, "\xef\xbb\xbf", 3) == 0 ? text + 3 : text;
 for (; line && !found; line = next) {
  next = strchr(line, '\n');
  if (next)
   *next++ = '\0';
  if (c.goes_on) {
   c.goes_on = gs_value_goes_on(line, &c.quoted);
  } else if (gs_line_key(line, &c, key, sizeof key)) {
   WPE_FMT_SHOWN(what, "%s %s", file, key);
  } else {
   what[0] = '\0';
  }
  if (what[0])
   found = gs_config_tell(&c, what, line, fn, data);       /* a value's further lines belong to it */
 }
 return found;
}

/** wpe_git_programs_of_settings - See we_gitscan.h. */
int wpe_git_programs_of_settings(const char *text, WpeGitProgramFn fn, void *data)
{
 char *lines = strdup(text);
 int found = lines ? gs_text_each(lines, GS_CONFIG, fn, data) : 0;

 free(lines);
 return found;
}

/** gs_config_each - gs_text_each for the config @file of @dir as it is on the disk. */
static int gs_config_each(const char *dir, const char *file, WpeGitProgramFn fn, void *data)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("a repository's settings");
 char path[WPE_PATH_SIZE], what[3 * GS_KEY_MAX], *text;
 WpeReadOutcome outcome;
 struct stat st;
 size_t len = 0;
 int found = 0;

 if (wpe_path_join(path, sizeof path, dir, file) != 0 || stat(path, &st) != 0)     /* git reads through a link */
  return 0;
 text = S_ISREG(st.st_mode) ? wpe_read_text(path, &ask, &len, &outcome) : NULL;
 if (text && memchr(text, '\0', len)) {        /* git reads on behind a zero byte; no config of anybody's has one */
  free(text);
  text = NULL;
 }
 if (!text) {
  WPE_FMT_SHOWN(what, "%s (not read)", file);
  return fn(what, "", data);
 }
 found = gs_text_each(text, file, fn, data);
 free(text);
 return found;
}

/** gs_hooks_each - Every hook of @dir git would run, with what tells its file from another. */
static int gs_hooks_each(const char *dir, WpeGitProgramFn fn, void *data)
{
 char what[WPE_NAME_MAX + sizeof GS_HOOKS "/"], look[WPE_FMT_LONG_ROOM + 1];
 WpeSeen seen;
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("a repository's hooks");
 char hooks[WPE_PATH_SIZE], one[WPE_PATH_SIZE];
 WpeReadOutcome outcome;
 struct dirent *e;
 struct stat st;
 DIR *d;
 int found = 0;

 /* the folder, or one that links lead to: opendir follows them, as git does */
 if (wpe_path_join(hooks, sizeof hooks, dir, GS_HOOKS) != 0)
  return 0;
 d = wpe_read_folder(hooks, &ask, &outcome);
 if (!d)                     /* one that cannot be listed: git runs a hook in it by its name all the same */
  return gs_leads_to_folder(dir, GS_HOOKS) && access(hooks, X_OK) == 0 ? fn(GS_HOOKS " (not read)", "", data) : 0;
 while (!found && (e = readdir(d)) != NULL) {
  size_t len = strlen(e->d_name), end = strlen(GS_HOOK_SAMPLE);

  if ((len > end && strcmp(e->d_name + len - end, GS_HOOK_SAMPLE) == 0) ||
      wpe_path_join(one, sizeof one, hooks, e->d_name) != 0 || stat(one, &st) != 0 ||
      !S_ISREG(st.st_mode) || !(st.st_mode & GS_EXEC_BITS) || wpe_seen_look_name(one, 1, &seen) != 0)
   continue;
  WPE_FMT_SHOWN(what, GS_HOOKS "/%s", e->d_name);
  WPE_FMT_SHOWN(look, "%lu", wpe_seen_fold(0, &seen));      /* the file, its size and its times */
  found = fn(what, look, data);
 }
 closedir(d);
 return found;
}

/** What gs_first_program fills in. */
typedef struct { char *what; size_t n; } GsFirst;

/** wpe_git_is_repo_of - See we_gitscan.h. */
int wpe_git_is_repo_of(const char *dir, const char *common)
{
 char at[WPE_PATH_SIZE], entry[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], found[WPE_PATH_SIZE];
 struct stat st;

 if (dir[0] != '/' || wpe_path_copy(at, sizeof at, dir) != 0)
  return 0;
 for (;;) {
  if (wpe_git_entry_path(at, entry, sizeof entry) != 0)
   return 0;
  if (lstat(entry, &st) == 0)
   return wpe_git_follow(entry, gitdir, found) == 1 && strcmp(found, common) == 0;
  if (!at[1])
   return 0;
  *(strrchr(at, '/') == at ? at + 1 : strrchr(at, '/')) = '\0';
 }
}

/** gs_first_program - Keep the first thing named, and stop. */
static int gs_first_program(const char *what, const char *content, void *data)
{
 GsFirst *f = data;

 (void)content;
 wpe_fmt_shown(f->what, f->n, "%s", what);
 return 1;
}

/** wpe_git_programs - See we_gitscan.h. */
int wpe_git_programs(const char *common, const char *gitdir, WpeGitProgramFn fn, void *data)
{
 return gs_hooks_each(common, fn, data) || gs_config_each(common, GS_CONFIG, fn, data) ||
        gs_config_each(gitdir, GS_CONFIG_WORKTREE, fn, data);
}

/* A submodule's own git folder stays in modules/ when its checkout is gone or was never made, and git takes it
   up again at the next `submodule update`: its hooks run then. */
#define GS_MODULE_FOLDERS 4000     /* folders looked at below one modules/ */

/** gs_is_checked_out - Has the submodule's folder @dir its checkout, one that leads back to it?  That is an entry of its own. */
static int gs_is_checked_out(const char *dir)
{
 char tree[WPE_PATH_SIZE], entry[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 return gs_core_worktree(dir, tree) && wpe_git_entry_path(tree, entry, sizeof entry) == 0 &&
        wpe_git_follow(entry, gitdir, common) == 1 && realpath(dir, real) && strcmp(real, gitdir) == 0;
}

/** gs_module_folders - Put the folders of @dir on the list of those to look at.  0, or -1: they cannot all be. */
static int gs_module_folders(const char *dir, WpeGitDirStack *todo)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("a repository's submodules");
 char child[WPE_PATH_SIZE];
 WpeReadOutcome outcome;
 struct dirent *e;
 int rc = 0;
 DIR *d = wpe_read_folder(dir, &ask, &outcome);

 if (!d)
  return -1;
 while (rc == 0 && (e = readdir(d)) != NULL)
  if (!wpe_own_is_dot_entry(e->d_name) && gs_leads_to_folder(dir, e->d_name))
   rc = wpe_path_join(child, sizeof child, dir, e->d_name) == 0 ? wpe_git_dirs_push(todo, child) : -1;
 closedir(d);
 return rc;
}

/** gs_modules_first - The first thing git could run in a submodule kept in @common that has no checkout. */
static int gs_modules_first(const char *common, GsFirst *first)
{
 char inner[WPE_PATH_SIZE], shared[WPE_PATH_SIZE], *dir;
 WpeGitDirStack todo;
 int found = 0, looked = 0, unread = 0;

 memset(&todo, 0, sizeof todo);
 if (gs_leads_to_folder(common, GS_MODULES))
  unread = wpe_path_join(inner, sizeof inner, common, GS_MODULES) != 0 || gs_module_folders(inner, &todo) != 0;
 while (!found && !unread && todo.n) {
  dir = todo.v[--todo.n];
  if (++looked > GS_MODULE_FOLDERS)
   unread = 1;
  else if (!gs_is_taken(dir))
   unread = gs_module_folders(dir, &todo) != 0;
  else if (gs_common_of(dir, shared) == GS_UNREAD)
   unread = 1;
  else if (!(found = !gs_is_checked_out(dir) && wpe_git_programs(shared, dir, gs_first_program, first)) &&
           gs_leads_to_folder(dir, GS_MODULES))
   unread = wpe_path_join(inner, sizeof inner, dir, GS_MODULES) != 0 || gs_module_folders(inner, &todo) != 0;
  free(dir);
 }
 wpe_git_dirs_free(&todo);
 if (found && wpe_path_copy(inner, sizeof inner, first->what) == 0)
  wpe_fmt_shown(first->what, first->n, "%s of a submodule", inner);
 return found || (unread && gs_first_program(GS_MODULES " (not read)", "", first));
}

/** wpe_git_runs_programs - See we_gitscan.h. */
int wpe_git_runs_programs(const char *common, const char *gitdir, char *what, size_t n)
{
 GsFirst first = { what, n };

 return wpe_git_programs(common, gitdir, gs_first_program, &first) || gs_modules_first(common, &first);
}

/** wpe_git_scan_free - Free what wpe_git_scan found. */
void wpe_git_scan_free(WpeGitScan *s)
{
 size_t i;

 if (scan_latest == s)
  scan_latest = NULL;

 for (i = 0; i < s->ndirs; i++)
  free(s->dirs[i]);
 free(s->dirs);
 free(s->shut);
 free(s->v);
 free(s->git_dev);
 free(s->git_ino);
 memset(s, 0, sizeof *s);
}

