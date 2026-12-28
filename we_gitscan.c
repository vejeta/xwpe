/* we_gitscan.c -- where the git entries of a workspace are.  See we_gitscan.h. */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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
#define GS_REFTABLE   "reftable"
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

/**
 * gs_first_line - The first line of a regular file, without its newline.
 * @path: a file: only a regular file is opened (a pipe planted there would
 * stop the editor); @line: receives it.
 * Return: 1 when read.
 */
static int gs_first_line(const char *path, char *line, size_t n)
{
 FILE *fp;

 if (!gs_is_file(path))
  return 0;
 fp = fopen(path, "r");
 if (!fp)
  return 0;
 if (!fgets(line, (int)n, fp))
  line[0] = '\0';
 fclose(fp);
 line[strcspn(line, "\r\n")] = '\0';
 return 1;
}

/** gs_resolve - @name, absolute or relative to @base, as a real path. */
static int gs_resolve(const char *base, const char *name, char *out)
{
 char joined[WPE_PATH_SIZE];

 if (name[0] == '/') {
  if (wpe_path_copy(joined, sizeof joined, name) != 0)
   return 0;
 } else if (wpe_path_join(joined, sizeof joined, base, name) != 0) {
  return 0;
 }
 return realpath(joined, out) != NULL;
}

/** gs_common_of - The folder a git folder shares its objects and refs in. */
static void gs_common_of(const char *gitdir, char *common)
{
 char file[WPE_PATH_SIZE], line[GS_LINE_MAX], real[WPE_PATH_SIZE];

 if (wpe_path_copy(common, WPE_PATH_SIZE, gitdir) != 0)
  common[0] = '\0';
 if (wpe_path_join(file, sizeof file, gitdir, GS_COMMONDIR) != 0)
  return;
 if (gs_first_line(file, line, sizeof line) && line[0] && gs_resolve(gitdir, line, real))
  if (wpe_path_copy(common, WPE_PATH_SIZE, real) != 0)
   common[0] = '\0';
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
 char folder[WPE_PATH_SIZE], file[WPE_PATH_SIZE], line[GS_LINE_MAX], named[WPE_PATH_SIZE];
 const char *leaf = strrchr(gitdir, '/');

 if (!leaf || wpe_path_join(folder, sizeof folder, common, GS_WORKTREES) != 0 ||
     strlen(folder) != (size_t)(leaf - gitdir) || strncmp(gitdir, folder, strlen(folder)) != 0)
  return 0;
 return wpe_path_join(file, sizeof file, gitdir, GS_BACKLINK) == 0 && gs_first_line(file, line, sizeof line) &&
        line[0] && gs_resolve(gitdir, line, named) && strcmp(named, dotgit) == 0;
}

/** wpe_git_entry_path - See we_gitscan.h. */
int wpe_git_entry_path(const char *top, char *out, size_t n)
{
 return wpe_path_join(out, n, top, GS_DOTGIT);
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

/** gs_dotgit - The entry a folder's .git is, if any. */
static int gs_dotgit(WpeGitScan *s, const char *top, int outside)
{
 char entry[WPE_PATH_SIZE], line[GS_LINE_MAX], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(entry, sizeof entry, top, GS_DOTGIT) != 0 || lstat(entry, &st) != 0)
  return 0;
 if (S_ISLNK(st.st_mode))
  return gs_add(s, WPE_GIT_LINK, outside, entry, "", "", top) == 0 ? 1 : -1;
 if (S_ISDIR(st.st_mode)) {
  if (!realpath(entry, gitdir))
   return 0;
  gs_common_of(gitdir, common);
  return gs_add(s, WPE_GIT_FOLDER, outside, entry, gitdir, common, top) == 0 ? 1 : -1;
 }
 if (S_ISREG(st.st_mode) && gs_first_line(entry, line, sizeof line) &&
     strncmp(line, GS_GITDIR_KEY, strlen(GS_GITDIR_KEY)) == 0) {
  const char *rest = line + strlen(GS_GITDIR_KEY);

  while (*rest == ' ')
   rest++;
  if (!gs_resolve(top, rest, gitdir))
   return 0;
  gs_common_of(gitdir, common);
  return gs_add(s, WPE_GIT_FILE, outside, entry, gitdir, common, top) == 0 ? 1 : -1;
 }
 return 0;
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

/** gs_child_is_entry - Is @child a git folder of the bare shape? If so it is kept, never entered. */
static int gs_child_is_entry(WpeGitScan *s, const char *child, int *rc)
{
 char real[WPE_PATH_SIZE];

 if (!gs_is_bare(child) || !realpath(child, real))
  return 0;
 *rc = gs_add(s, WPE_GIT_BARE, 0, child, real, real, "");
 return 1;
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
 if (wpe_seen_look_name(child, 0, &seen) != 0 || !wpe_seen_known(&seen) || wpe_seen_kind(&seen) != S_IFDIR)
  return 0;
 wpe_seen_ident_of_seen(&seen, &ident);
 if (wpe_seen_ident_known(&ident) && wpe_git_scan_is_git_folder(ident.ident_dev, ident.ident_ino))
  return 0;
 if (wpe_seen_ident_known(&ident) && ident.ident_dev != dev) {
  s->partial = 1;
  return 0;
 }
 if (gs_child_is_entry(s, child, &rc))
  return rc;
 return wpe_git_dirs_push(todo, child);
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
 int rc = 0;

 gs_note_dir(s, dir);
 if (gs_dotgit(s, dir, 0) < 0)
  return -1;
 d = opendir(dir);
 if (!d) {
  if (errno != ENOENT && errno != EACCES && errno != ENOTDIR)
   s->partial = 1;
  return 0;
 }
 while (rc == 0 && (e = readdir(d)) != NULL)
  rc = gs_visit_child(s, dir, e->d_name, dev, todo);
 closedir(d);
 return rc;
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
 while (rc == 0 && todo.n > 0) {
  char *dir = todo.v[--todo.n];

  if (++s->folders > WPE_GIT_WALK_FOLDERS)
   s->partial = 1;
  else
   rc = gs_visit(s, dir, dev, &todo);
  free(dir);
  if (s->partial && s->folders > WPE_GIT_WALK_FOLDERS)
   break;
 }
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

/**
 * wpe_git_scan - Find the git entries of a workspace.
 * @root: the workspace folder; @s: receives them.
 *
 * The workspace's own .git is the first; folders below are walked within the
 * bounds; when there is none at the root, the entry above it is the one git
 * would use for the workspace.
 */
static int gs_scan(const char *root, WpeGitScan *s, int record)
{
 struct stat st;
 char real[WPE_PATH_SIZE], here[WPE_PATH_SIZE];
 int found;

 memset(s, 0, sizeof *s);
 scan_latest = s;
 s->record_dirs = record;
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
 if (gs_walk(s, here, st.st_dev) != 0)   /* looks at the root's own .git again: no duplicate, entries are kept once */
  return -1;
 if (!found && gs_upward(s, here) != 0)
  return -1;
 return 0;
}

/** wpe_git_scan - See we_gitscan.h.  @s need not be initialised. */
int wpe_git_scan(const char *root, WpeGitScan *s)
{
 int rc = gs_scan(root, s, 0);
 scan_latest = s;
 return rc;
}

/** wpe_git_scan_recording - See we_gitscan.h. */
int wpe_git_scan_recording(const char *root, WpeGitScan *s)
{
 int rc = gs_scan(root, s, 1);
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

/** wpe_git_scan_free - Free what wpe_git_scan found. */
void wpe_git_scan_free(WpeGitScan *s)
{
 size_t i;

 if (scan_latest == s)
  scan_latest = NULL;

 for (i = 0; i < s->ndirs; i++)
  free(s->dirs[i]);
 free(s->dirs);
 free(s->v);
 free(s->git_dev);
 free(s->git_ino);
 memset(s, 0, sizeof *s);
}

