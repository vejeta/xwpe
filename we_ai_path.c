/* we_ai_path.c -- where a path really lands, for the assistant's write policy.
 *
 * The workspace check used to compare path text: "ws/vendor/x.c" counted as
 * inside however "ws/vendor" was made.  A symbolic link inside the workspace
 * that leads outside it (a vendored directory, a link the model itself made
 * with a shell command) therefore let an unattended run write beyond the tree
 * without the box that every outside write gets.  Here a path is followed the
 * way the kernel will follow it when the file is opened, so the question is
 * asked of the place the bytes will really go.
 *
 * Pure C, no display header: the C tests link this file alone.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "we_ai_path.h"
#include "we_fmt.h"
#include "we_places.h"
#include "we_read.h"
#include "we_runmark.h"

/* The noun the read owner's sentences use for a file or folder read here. */
#define PATH_READ_WHAT WPE_AI_READ_WHAT

/* The walk's state: what is resolved so far, what is left to read, and how
   many links were followed.  `missing` is set from the first component that
   does not exist: nothing below it can be a link, so the rest is appended as
   written (a new file under a linked directory is judged by the directory). */
typedef struct {
 char out[WPE_PATH_RESOLVED_MAX];    /* the resolved prefix, "/" at the start */
 char rest[WPE_PATH_RESOLVED_MAX];   /* the text still to read                */
 size_t pos;                         /* where in `rest` the next component is */
 int hops;
 int missing;
 WpePathSilent silent;               /* asked about each folder before it is touched, or NULL */
 void *silent_data;
} wpe_path_walk;

/**
 * path_next_component - Read the next component of the walk's remaining text.
 * @w: the walk; @comp/@sz: receive the component.
 *
 * Return: its length, 0 when nothing is left, -1 when it does not fit.
 */
static int path_next_component(wpe_path_walk *w, char *comp, size_t sz)
{
 size_t n = 0;
 while (w->rest[w->pos] == '/') w->pos++;
 while (w->rest[w->pos + n] && w->rest[w->pos + n] != '/') n++;
 if (n >= sz) return -1;
 memcpy(comp, w->rest + w->pos, n);
 comp[n] = '\0';
 w->pos += n;
 return (int)n;
}

/* Drop the last component of the resolved prefix; the root stays the root. */
static void path_pop(char *out)
{
 char *slash = strrchr(out, '/');
 if (!slash || slash == out) { out[0] = '/'; out[1] = '\0'; return; }
 *slash = '\0';
}

/* Put "<dir>/<name>" in @dst; -1 when it does not fit. */
static int path_join(char *dst, size_t sz, const char *dir, const char *name)
{
 if (!strcmp(dir, "/")) {
  if (wpe_fmt_whole(dst, sz, "/%s", name) != WPE_FMT_OK) return -1;
  return 0;
 }
 if (wpe_fmt_whole(dst, sz, "%s/%s", dir, name) != WPE_FMT_OK) return -1;
 return 0;
}

/**
 * path_follow_link - Replace a link's name in the walk by what it points to.
 * @w: the walk; @link: the full path of a name lstat(2) just saw as a link.
 *
 * An absolute target restarts from the root, a relative one continues from
 * the directory that holds the link; either way the target's own components
 * are read next, ahead of whatever followed the link.  A link that cannot be
 * read (swapped between the look and the read) stops the walk: taking it as a
 * plain name would let the kernel follow it later where this walk did not,
 * and the answer would no longer be where the bytes go.
 * Return: 0 when the target was spliced in, -1 when the walk cannot go on (too
 * many links, a link that cannot be read, no room).
 */
static int path_follow_link(wpe_path_walk *w, const char *link)
{
 char target[WPE_PATH_RESOLVED_MAX], joined[WPE_PATH_RESOLVED_MAX];
 ssize_t n;
 if (++w->hops > WPE_PATH_MAX_HOPS) return -1;
 n = readlink(link, target, sizeof target - 1);
 if (n <= 0) return -1;
 target[n] = '\0';
 if (target[0] == '/') { w->out[0] = '/'; w->out[1] = '\0'; }
 if (WPE_FMT_WHOLE(joined, "%s/%s", target, w->rest + w->pos) != WPE_FMT_OK) return -1;
 memcpy(w->rest, joined, strlen(joined) + 1);
 w->pos = 0;
 return 0;
}

/**
 * path_step - Take one component: a dot, a ".." or a name, and follow it.
 * @w: the walk; @comp: the component.
 *
 * Return: 0 to go on, WPE_PATH_UNRESOLVABLE when the walk cannot, WPE_PATH_SILENT at a mount that does not answer.
 */
static int path_step(wpe_path_walk *w, const char *comp)
{
 char cand[WPE_PATH_RESOLVED_MAX];
 struct stat st;
 if (!strcmp(comp, ".")) return 0;
 if (!strcmp(comp, "..")) {
  path_pop(w->out);
  w->missing = 0;                   /* back on a place that exists */
  return 0;
 }
 if (path_join(cand, sizeof cand, w->out, comp) < 0) return -1;
 if (!w->missing && w->silent && w->silent(w->silent_data, cand)) return WPE_PATH_SILENT;
 if (!w->missing && lstat(cand, &st) != 0) w->missing = 1;
 if (!w->missing && S_ISLNK(st.st_mode)) return path_follow_link(w, cand);
 memcpy(w->out, cand, strlen(cand) + 1);
 return 0;
}

/**
 * wpe_path_resolve - Follow a path to where it really lands, file or not.
 * @path: an absolute path, as the model wrote it; @out/@sz: the result.
 *
 * Every symbolic link on the way is followed, the last component's included,
 * so a link to a file that does not exist yet is judged by where that file
 * would be made.  Dots and ".." are folded as the kernel folds them, after
 * the links before them.  The part of the path that does not exist (a new
 * file, a new directory) is kept as written below the deepest part that does.
 * Unlike realpath(3) it does not fail on a missing file, which is the common
 * case for a write.
 *
 * Return: WPE_PATH_RESOLVED, or WPE_PATH_UNRESOLVABLE for a link loop, a link
 * that cannot be read, a path that does not fit WPE_PATH_RESOLVED_MAX, or a
 * path that is not absolute.
 */
int wpe_path_resolve(const char *path, char *out, size_t sz)
{
 return wpe_path_resolve_asking(path, out, sz, NULL, NULL);
}

/**
 * wpe_path_resolve_asking - wpe_path_resolve that never waits for a mount that does not answer.
 * @silent/@data: asked with each folder and name on the way before it is touched; nonzero ends the walk there.
 *
 * What the user gets: a link that leads into a dead network mount does not stop the editor.
 * Return: as wpe_path_resolve, or WPE_PATH_SILENT when @silent ended the walk.
 */
int wpe_path_resolve_asking(const char *path, char *out, size_t sz, WpePathSilent silent, void *data)
{
 wpe_path_walk w;
 char comp[WPE_PATH_RESOLVED_MAX];
 int n, step;
 if (!path || path[0] != '/' || strlen(path) >= sizeof w.rest) return WPE_PATH_UNRESOLVABLE;
 memcpy(w.rest, path, strlen(path) + 1);
 w.out[0] = '/'; w.out[1] = '\0';
 w.pos = 0; w.hops = 0; w.missing = 0;
 w.silent = silent; w.silent_data = data;
 while ((n = path_next_component(&w, comp, sizeof comp)) != 0) {
  if (n < 0) return WPE_PATH_UNRESOLVABLE;
  wpe_read_look_up();                       /* each part is a call of its own on a slow folder */
  step = path_step(&w, comp);
  if (step < 0) return step;
 }
 if (strlen(w.out) >= sz) return WPE_PATH_UNRESOLVABLE;
 memcpy(out, w.out, strlen(w.out) + 1);
 return WPE_PATH_RESOLVED;
}

/**
 * path_is_under - Is a resolved path the directory itself or something below it?
 * @rdir: a resolved directory; @rpath: a resolved path.
 *
 * The one test of "inside" every scope question goes through, so the
 * workspace, a grant and a walk's start cannot disagree about it.  The
 * directory's name must end at a component: "/ws2/x" is not under "/ws".
 * The root "/" holds everything.
 * Return: 1 when @rpath is @rdir or below it.
 */
static int path_is_under(const char *rdir, const char *rpath)
{
 size_t n = strlen(rdir);
 if (n <= 1) return 1;
 if (strncmp(rpath, rdir, n) != 0) return 0;
 return rpath[n] == '/' || rpath[n] == '\0';
}

/**
 * path_under_a_grant - Is a resolved path below any of the granted directories?
 * @grants/@ngrants: the directories as written; @rpath: a resolved path.
 *
 * A grant is followed like every other path, so a grant given through a link
 * covers the place the link leads and nothing else.  One that cannot be
 * followed grants nothing, and neither does the root "/": it holds every
 * file, so honouring it would switch the scope off instead of widening it.
 * Return: 1 when some grant holds the path.
 */
static int path_under_a_grant(const char *const *grants, int ngrants, const char *rpath)
{
 char rgrant[WPE_PATH_RESOLVED_MAX];
 int i;
 for (i = 0; i < ngrants; i++) {
  if (!grants[i]) continue;
  if (wpe_path_resolve(grants[i], rgrant, sizeof rgrant) != WPE_PATH_RESOLVED) continue;
  if (!strcmp(rgrant, "/")) continue;
  if (path_is_under(rgrant, rpath)) return 1;
 }
 return 0;
}

/* The names directly under the workspace whose content another program runs
   or obeys are the entries of the review's table (we_runmark.c) that the edit
   tool asks about: the editor's start-folder config, the instructions the
   assistant folds into its prompt, the instructions and project settings the
   hosted engines read, and what makes git or a commit framework run a
   program.  Git's own folder is kept apart: it is protected at any depth. */

/* git reads an attributes file in every folder, and one can send a file
   through a filter driver, so it is protected at any depth. */
#define PATH_GITATTRIBUTES_NAME ".gitattributes"

/* The answer of a git asker that could not ask git. */
#define PATH_GIT_CANNOT_SAY (-1)
/* git's folder: protected at any depth, since a repository nested in the
   workspace runs its own hooks and config as soon as git is used there. */
#define PATH_GIT_NAME ".git"

/* How a .git file (a worktree, a submodule) names the real git folder. */
#define PATH_GITDIR_PREFIX "gitdir:"

/**
 * path_component_matches - Does one path component spell @name?
 * @comp/@len: the component, not terminated; @name: the name.
 *
 * The match ignores case, so a ".GIT" or "Xwperc" on a filesystem that folds
 * case (macOS, Windows shares) is the same file to this check as to the
 * program that reads it.
 * Return: 1 when it matches.
 */
static int path_component_matches(const char *comp, size_t len, const char *name)
{
 return strlen(name) == len && strncasecmp(comp, name, len) == 0;
}

/**
 * path_first_component - The first component of a path relative to a folder.
 * @rel: the relative text; @len: receives the component's length.
 * Return: where the component starts.
 */
static const char *path_first_component(const char *rel, size_t *len)
{
 const char *end = strchr(rel, '/');
 if (end) *len = (size_t)(end - rel);
 else *len = strlen(rel);
 return rel;
}

/**
 * path_names_a_protected_top - Is the first component one of the protected names?
 * @rel: the path relative to the workspace.
 * Return: 1 when the file is, or lies below, a name the review's table marks
 * for the edit tool (wpe_runmark_edit_asks).
 */
static int path_names_a_protected_top(const char *rel)
{
 size_t len;
 const char *comp = path_first_component(rel, &len);
 return wpe_runmark_edit_asks(comp, len);
}

/**
 * path_has_component - Does any component of the path spell @name?
 * @rel: the path relative to the workspace; @name: the name.
 * Return: 1 when some component is @name.
 */
static int path_has_component(const char *rel, const char *name)
{
 const char *p = rel, *end;
 size_t len;
 while (*p) {
  end = strchr(p, '/');
  if (end) len = (size_t)(end - p);
  else len = strlen(p);
  if (path_component_matches(p, len, name)) return 1;
  if (!end) break;
  p = end + 1;
 }
 return 0;
}

/**
 * path_passes_a_git_folder - Does any component of the path name git's folder?
 * @rel: the path relative to the workspace.
 * Return: 1 when some component is ".git".
 */
static int path_passes_a_git_folder(const char *rel)
{
 return path_has_component(rel, PATH_GIT_NAME);
}

/**
 * path_trim_line_end - Cut the newline and spaces that end a line read from a file.
 * @s: the line, changed in place.
 */
static void path_trim_line_end(char *s)
{
 size_t n = strlen(s);
 while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
  s[--n] = '\0';
}

/**
 * path_open_git_file - Open a file a cloned folder keeps for git, to read its lines.
 * @file: the name; it leads into a folder the user opened, so another party chose it.
 *
 * What the user gains: a pipe, a device or a link put at ".git", "commondir"
 * or the git config by a cloned repository is refused by what it is and never
 * waited for or followed, so reading it cannot stop the editor.  The file is
 * read whole to 1 MiB at most and refused over it, then handed out as a
 * stream, so the callers keep their line loops.
 * Return: the stream (close it with fclose), or NULL when the file is refused.
 */
static FILE *path_open_git_file(const char *file)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_CONFIG(PATH_READ_WHAT);
 WpeReadOutcome o;
 return wpe_read_stream_open(file, &ask, &o);
}

/**
 * path_gitdir_of_workspace - Where a .git file at the workspace's top sends git.
 * @rroot: the resolved workspace; @out/@sz: receive the resolved git folder.
 *
 * A worktree or a submodule has a ".git" file holding "gitdir: <folder>"
 * instead of the folder itself; the hooks and the config git runs are there.
 * Return: 1 when the workspace has such a file and the folder it names could
 * be followed, else 0.
 */
static int path_gitdir_of_workspace(const char *rroot, char *out, size_t sz)
{
 char file[WPE_PATH_RESOLVED_MAX], line[WPE_GITDIR_LINE_MAX], target[WPE_PATH_RESOLVED_MAX];
 const char *named;
 FILE *fp;
 if (path_join(file, sizeof file, rroot, PATH_GIT_NAME) < 0) return 0;
 fp = path_open_git_file(file);
 if (!fp) return 0;
 line[0] = '\0';
 if (!fgets(line, sizeof line, fp)) line[0] = '\0';
 fclose(fp);
 if (strncmp(line, PATH_GITDIR_PREFIX, strlen(PATH_GITDIR_PREFIX)) != 0) return 0;
 path_trim_line_end(line);
 named = line + strlen(PATH_GITDIR_PREFIX);
 while (*named == ' ' || *named == '\t') named++;
 if (!*named) return 0;
 if (named[0] == '/') snprintf(target, sizeof target, "%s", named);
 else if (path_join(target, sizeof target, rroot, named) < 0) return 0;
 return wpe_path_resolve(target, out, sz) == WPE_PATH_RESOLVED;
}

/**
 * path_git_folder - The git folder of a repository whose top is the workspace.
 * @rroot: the resolved workspace; @out/@sz: receive the resolved git folder.
 * Return: 1 when the workspace has a .git folder, a link to one, or a .git
 * file that leads to one, else 0.
 */
static int path_git_folder(const char *rroot, char *out, size_t sz)
{
 char dir[WPE_PATH_RESOLVED_MAX];
 struct stat st;
 if (path_join(dir, sizeof dir, rroot, PATH_GIT_NAME) < 0) return 0;
 if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode))          /* a link to the folder too: git follows it */
  return wpe_path_resolve(dir, out, sz) == WPE_PATH_RESOLVED;
 return path_gitdir_of_workspace(rroot, out, sz);
}

/* Who answers what git runs or reads in a repository: set once by the owner
   that can ask git (the assistant's workspace code), so this file never reads
   a git config of its own. */
static WpePathGitAsk path_git_ask;

/** wpe_path_git_ask_set - See we_ai_path.h. */
void wpe_path_git_ask_set(WpePathGitAsk ask)
{
 path_git_ask = ask;
}

static WpePathWorkDir path_work_dir_fn;

/** wpe_path_work_dir_set - See we_ai_path.h. */
void wpe_path_work_dir_set(WpePathWorkDir fn)
{
 path_work_dir_fn = fn;
}

/**
 * path_work_dir - The folder a relative path is joined with.
 * @buf/@sz: receive it.
 * Return: 0, or -1 when it is not known.
 */
static int path_work_dir(char *buf, size_t sz)
{
 if (path_work_dir_fn) return path_work_dir_fn(buf, sz);
 return getcwd(buf, sz) ? 0 : -1;
}

/**
 * path_git_answer - What git says about a write: the places it runs or reads.
 * @rroot: the resolved workspace; @rpath: the resolved file.
 *
 * Git's own answer (its hooks folder with core.hooksPath resolved, every
 * config file it reads, the scripts its values name), taken from whoever
 * asked git; no answerer, or an answerer that could not get it, is "cannot
 * say".
 * Return: 1 when git runs or reads the file, 0 when it does not, and
 * PATH_GIT_CANNOT_SAY when git could not be asked.
 */
static int path_git_answer(const char *rroot, const char *rpath)
{
 if (!path_git_ask) return PATH_GIT_CANNOT_SAY;
 return path_git_ask(rroot, rpath);
}

/**
 * path_in_git_machinery - Does a write land where git finds what it runs?
 * @rroot: the resolved workspace; @rpath: the resolved file.
 *
 * What the user gains: a hook folder that core.hooksPath moved (husky,
 * lefthook), whether the repository's own config or the user's global one
 * says so, asks like .git itself.  When git cannot be asked the edit tool
 * asks as well: it fails toward the question, never toward the write.
 * Return: 1 for the folder a top-level .git file names, a place git runs or
 * reads, or any file of a repository whose git could not be asked.
 */
static int path_in_git_machinery(const char *rroot, const char *rpath)
{
 char gitdir[WPE_PATH_RESOLVED_MAX];
 if (!path_git_folder(rroot, gitdir, sizeof gitdir)) return 0;
 if (path_is_under(gitdir, rpath)) return 1;
 return path_git_answer(rroot, rpath) != 0;
}

/**
 * path_protected_in_a_project_below - Does a project below the workspace protect this file?
 * @rroot: the workspace, resolved; @rpath: the file below it, resolved.
 *
 * What the user gains: started in the folder that holds his projects (or in his home), the assistant asks before it
 * changes the hooks, the instructions or the engine's settings of one of them, as it does when he starts in that
 * project.  A project is a folder with a git repository of its own; each one on the way to the file is asked.
 * Return: 1 when one of them protects it.
 */
static int path_protected_in_a_project_below(const char *rroot, const char *rpath)
{
 char dir[WPE_PATH_RESOLVED_MAX], gitdir[WPE_PATH_RESOLVED_MAX], *slash;
 size_t n = strlen(rroot);

 if (wpe_path_copy(dir, sizeof dir, rpath) != 0) return 1;                    /* it cannot be told: ask */
 while ((slash = strrchr(dir, '/')) != NULL && slash != dir) {
  *slash = '\0';
  if (strlen(dir) <= n) return 0;                                             /* the workspace was asked already */
  if (!path_git_folder(dir, gitdir, sizeof gitdir)) continue;
  if (path_names_a_protected_top(rpath + strlen(dir) + 1) || path_in_git_machinery(dir, rpath)) return 1;
 }
 return 0;
}

/**
 * wpe_path_is_protected - Is a place under the workspace one whose content runs code?
 * @rroot: the workspace, resolved; @rpath: the file, resolved.
 *
 * What the user gains: an assistant allowed to edit the project freely
 * still cannot, without a question, plant a git hook, a git config that runs
 * a command on the next "git status", a start-folder xwperc that names a
 * program, new instructions for itself, or hosted-engine settings that run
 * a helper on the next session.  Those files are inside the workspace, so
 * the plain inside/outside answer let them through under edits and auto;
 * each such write now asks, and says why.
 * Return: 1 when @rpath is a name of the review's table that the edit tool
 * asks about, at the workspace's top or below one, has a ".git" or
 * ".gitattributes" component at any depth, lies in the folder a top-level
 * .git file names, lies in a place git itself says it runs or reads (the
 * hooks folder core.hooksPath names, a config file, a script a value names),
 * or is any file of a repository whose git could not be asked; the same for
 * each project below the workspace that holds it; 0 otherwise, and for a path that is not under @rroot at all.
 */
int wpe_path_is_protected(const char *rroot, const char *rpath)
{
 const char *rel;
 size_t n;
 if (!rroot || !rpath || !path_is_under(rroot, rpath)) return 0;
 n = strlen(rroot);
 if (n <= 1) n = 0;
 rel = rpath + n;
 while (*rel == '/') rel++;
 if (!*rel) return 0;                        /* the workspace folder itself */
 if (path_names_a_protected_top(rel)) return 1;
 if (path_passes_a_git_folder(rel)) return 1;
 if (path_has_component(rel, PATH_GITATTRIBUTES_NAME)) return 1;
 return wpe_path_protected_top_leads_to(rroot, rpath) || path_in_git_machinery(rroot, rpath) ||
        path_protected_in_a_project_below(rroot, rpath);
}

/**
 * wpe_path_lies_in - Is a resolved path a folder, or below it, once the folder is followed?
 * @dir: the folder, absolute, as written; @rpath: a path wpe_path_resolve gave.
 *
 * Lets a caller protect a folder it knows by name (the user's own config
 * folder) with the same link-following comparison the scope uses, so a link
 * to that folder is caught like the folder itself.
 * Return: 1 when @rpath lies in @dir; 0 otherwise, and for a folder that
 * cannot be followed or is the root "/".
 */
int wpe_path_lies_in(const char *dir, const char *rpath)
{
 char rdir[WPE_PATH_RESOLVED_MAX];
 if (!dir || !rpath || wpe_path_resolve(dir, rdir, sizeof rdir) != WPE_PATH_RESOLVED) return 0;
 if (strlen(rdir) <= 1) return 0;
 return path_is_under(rdir, rpath);
}

/**
 * wpe_scope_classify - Where does this path land: in the workspace, in a grant, or beyond?
 * @root: the workspace's directory, absolute; @grants/@ngrants: directories the
 * user allowed the assistant to read, absolute; @path: the file, absolute, as
 * the model named it; @access: WPE_SCOPE_READ or WPE_SCOPE_WRITE;
 * @real/@sz: receive where the file really lands, empty when it could not be
 * told; may be NULL.
 *
 * What the user gains: one answer for every tool, native or hosted.  A link
 * inside the project that leads elsewhere no longer hides a write or a read.
 * Both sides are followed (a project reached through a linked home directory
 * still compares like with like), and a path that cannot be followed, a loop,
 * counts as outside: the safe answer is to ask.  A grant widens reads only: a
 * write beyond the workspace stays outside whatever was granted.  A write
 * inside it to a file that changes how git, the editor or the engine runs
 * code (wpe_path_is_protected) is told apart, so it can ask at every dial;
 * a read of the same file stays an ordinary read inside.
 *
 * Return: WPE_SCOPE_INSIDE, WPE_SCOPE_GRANTED, WPE_SCOPE_OUTSIDE or, for a
 * write only, WPE_SCOPE_PROTECTED.  With no root, or a root that cannot be
 * followed, nothing is inside: the answer is outside, so the caller asks.
 * The root "/" holds every place that can be followed, and a protected file is
 * told apart below it as below any other.  A missing path is inside.
 */
int wpe_scope_classify(const char *root, const char *const *grants, int ngrants,
                       const char *path, int access, char *real, size_t sz)
{
 char rroot[WPE_PATH_RESOLVED_MAX], rpath[WPE_PATH_RESOLVED_MAX];
 if (real && sz) real[0] = '\0';
 if (!root) return WPE_SCOPE_OUTSIDE;       /* no workspace: nothing is inside it */
 if (!path) return WPE_SCOPE_INSIDE;
 if (wpe_path_resolve(root, rroot, sizeof rroot) != WPE_PATH_RESOLVED) return WPE_SCOPE_OUTSIDE;
 if (wpe_path_resolve(path, rpath, sizeof rpath) != WPE_PATH_RESOLVED) return WPE_SCOPE_OUTSIDE;
 if (real && strlen(rpath) < sz) memcpy(real, rpath, strlen(rpath) + 1);
 if (access == WPE_SCOPE_WRITE && wpe_path_is_protected(rroot, rpath)) return WPE_SCOPE_PROTECTED;
 if (path_is_under(rroot, rpath)) return WPE_SCOPE_INSIDE;
 if (access == WPE_SCOPE_READ && path_under_a_grant(grants, ngrants, rpath))
  return WPE_SCOPE_GRANTED;
 return WPE_SCOPE_OUTSIDE;
}

/**
 * wpe_path_lands_outside - Will writing this path put bytes outside the root?
 * @root: the workspace's directory, absolute; @path: the file, absolute, as
 * the model named it; @real/@sz: as for wpe_scope_classify.
 *
 * The write side of wpe_scope_classify, for callers that have no grants.
 * Return: 1 when the file lands outside, 0 when inside or when it cannot be told.
 */
int wpe_path_lands_outside(const char *root, const char *path, char *real, size_t sz)
{
 int where = wpe_scope_classify(root, NULL, 0, path, WPE_SCOPE_WRITE, real, sz);
 return where == WPE_SCOPE_OUTSIDE;
}

/**
 * wpe_path_absolute_in - A path as seen from a folder, its dots and links left as written.
 * @dir: the folder a relative path starts from, not read for an absolute one;
 * @path: the path, as the model named it; @abs/@sz: receive the absolute path.
 *
 * What the user gets: a name longer than this system allows is told as such
 * before he is asked about it, also where the system stops far below the
 * editor's room (1024 bytes on macOS and the BSDs), instead of a box whose
 * "yes" the system then refuses.
 * Return: 0, or -1 with errno ENAMETOOLONG.
 */
int wpe_path_absolute_in(const char *dir, const char *path, char *abs, size_t sz)
{
 int made = path[0] == '/' ? wpe_path_copy(abs, sz, path) : wpe_path_join(abs, sz, dir, path);

 if (made != 0) errno = ENAMETOOLONG;
 return made;
}

/**
 * path_make_absolute - Join a path to the working directory when it is relative.
 * @path: the path, as the model named it; @abs/@sz: receives the absolute path.
 * Return: 0, or -1 with errno set (ENOENT for an empty name, ENAMETOOLONG).
 */
static int path_make_absolute(const char *path, char *abs, size_t sz)
{
 char cwd[WPE_PATH_RESOLVED_MAX] = "";
 if (!path || !path[0]) { errno = ENOENT; return -1; }
 if (path[0] != '/' && path_work_dir(cwd, sizeof cwd) != 0) return -1;
 return wpe_path_absolute_in(cwd, path, abs, sz);
}

/**
 * path_look_leaf - Fill a look from one look at the name of a resolved place.
 * @real: the place; @x: receives the look.
 * Return: 0, or -1 with errno set for an error other than "nothing there".
 *
 * The name is looked at once, without following a link: the record the write
 * owner later judges the opened file against, the kind that says whether it
 * is a regular file and the number of names the question about links asks
 * about all come from that one look, so no second look can find another file
 * under the name.
 */
static int path_look_leaf(const char *real, WpeWriteExpect *x)
{
 if (wpe_seen_look_name(real, 0, &x->seen) != 0) {
  if (errno != ENOENT) return -1;
  x->judged = 1;
  return 0;
 }
 x->judged = 1;
 x->exists = 1;
 x->nlink = wpe_seen_nlink(&x->seen);
 x->regular = wpe_seen_kind(&x->seen) == S_IFREG ? 1 : 0;
 return 0;
}

/**
 * wpe_path_look_write - Look at the place a write will land, once, before the question.
 * @path: the file, as the model named it (relative to the working directory
 * or absolute); @real/@sz: receives the place it really leads to; @x: receives
 * what is there.
 *
 * What the user gains: the write goes where the scope check looked and into
 * the file it looked at.  The path is followed here, once, exactly as the
 * check follows it, and the place it leads to is written under that very
 * name, never resolved again.  What is there (no file, or which file by
 * device and inode, how many names it has, whether it is a regular file) is
 * kept in @x, so the write owner refuses a file swapped in, or given another
 * name, while the user was being asked.  The last place itself is looked at
 * with lstat: a link there is not followed, and the owner refuses it.
 *
 * Return: 0 with @real and @x filled (x->judged is 1), or -1 with errno set
 * (ELOOP for a path that cannot be followed, or the error of the look).
 */
int wpe_path_look_write(const char *path, char *real, size_t sz, WpeWriteExpect *x)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 memset(x, 0, sizeof *x);
 if (sz) real[0] = '\0';
 if (path_make_absolute(path, abs, sizeof abs) != 0) return -1;
 if (wpe_path_resolve(abs, real, sz) != WPE_PATH_RESOLVED) { errno = ELOOP; return -1; }
 return path_look_leaf(real, x);
}

/**
 * wpe_path_resolve_for_read - The place a path a model named leads to, for the read owner.
 * @path: the path as the model wrote it, absolute or relative to the working
 * directory; @real/@sz: receive the resolved place.
 *
 * What the user gains: a model that names a link inside the workspace reads
 * the file the scope check judged, exactly as that check followed it, and the
 * read owner then opens that place without following a link, so a link put
 * there afterwards is refused and named instead of followed.
 * Return: 0 with @real filled, or -1 with errno set (ELOOP for a path that
 * cannot be followed).
 */
int wpe_path_resolve_for_read(const char *path, char *real, size_t sz)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 if (sz) real[0] = '\0';
 if (path_make_absolute(path, abs, sizeof abs) != 0) return -1;
 if (wpe_path_resolve(abs, real, sz) != WPE_PATH_RESOLVED) { errno = ELOOP; return -1; }
 return 0;
}

/**
 * path_read_in - wpe_path_read_judged for a name in a folder held open.
 * @dirfd: the folder, or AT_FDCWD when @name is a path; the rest as there.
 */
static char *path_read_in(int dirfd, const char *name, size_t maxlen, WpeReadOver over,
                          size_t *len, WpeReadOutcome *o)
{
 WpeSeen named;
 WpeReadAsk ask;
 size_t got = 0;
 char *text;
 if (len) *len = 0;
 wpe_read_look_up();
 if (wpe_seen_look_at(dirfd, name, 0, &named) != 0) {
  wpe_read_outcome_errno(o, errno);
  return NULL;
 }
 ask = WPE_READ_ASK_AT(WPE_READ_ASK_JUDGED(PATH_READ_WHAT, maxlen, over, &named), dirfd);
 text = wpe_read_text(name, &ask, &got, o);
 if (text && len) *len = got;
 return text;
}

/**
 * wpe_path_read_judged - Read a file whole, judged against a look taken just before.
 * @path: the file, already resolved; @maxlen: the most bytes taken; @over:
 * what a longer file gets (WPE_READ_CUT keeps the first @maxlen bytes,
 * WPE_READ_WHOLE_OR_REFUSE refuses the file); @len: receives the byte count,
 * or NULL; @o: receives why nothing was read.
 *
 * What the user gains: a before image that holds a NUL byte is read in full
 * and can be put back in full, because the length travels with the text; a
 * pipe, a socket, a terminal, a folder or a link under the name is refused by
 * what it is, and never waited for or read.  The name is looked at first and
 * the file opened is judged against that look, so a file that took the name
 * in between is not read.  The text is NUL-terminated for callers that treat
 * it as a string.
 * Return: the malloc'd bytes, or NULL with @o saying why.
 */
char *wpe_path_read_judged(const char *path, size_t maxlen, WpeReadOver over,
                           size_t *len, WpeReadOutcome *o)
{
 return path_read_in(AT_FDCWD, path, maxlen, over, len, o);
}

/**
 * wpe_path_read_place - Read a file whole at the place that was resolved and judged.
 * @real: the place, absolute, as wpe_path_resolve_for_read gave it; the rest
 * as for wpe_path_read_judged.
 *
 * What the user gains: the assistant reads the file the scope check was about.
 * The folder is reached without following a link and the file is opened in it,
 * so a program that puts a link in place of the file or of a folder above it
 * after the check gets nothing read: @o then says WPE_READ_IS_A_LINK.
 * Return: the malloc'd bytes, or NULL with @o saying why.
 */
char *wpe_path_read_place(const char *real, size_t maxlen, WpeReadOver over,
                          size_t *len, WpeReadOutcome *o)
{
 const char *leaf;
 char *text;
 int by_link, dirfd = wpe_seen_place_folder(real, &leaf, &by_link);
 if (dirfd < 0) {
  if (len) *len = 0;
  wpe_read_outcome_errno(o, errno);
  if (by_link) o->why = WPE_READ_IS_A_LINK;
  return NULL;
 }
 text = path_read_in(dirfd, leaf, maxlen, over, len, o);
 close(dirfd);
 return text;
}

/**
 * wpe_path_read_inside - Read a file a folder names, following a link only into the workspace.
 * @root: the workspace folder; @name: the file, as the folder names it
 * (absolute or relative to the working directory); @maxlen: the most bytes
 * taken (a longer file is cut); @len: receives the byte count, or NULL; @o:
 * receives why nothing was read; @how: WPE_PATH_INSIDE_READ, or why a link
 * was refused (its target lies outside @root, or it leads to a file that is
 * not there), so a caller can name it instead of treating it as missing.
 *
 * What the user gains: an instructions file kept as a link to another file of
 * the project (AGENTS.md pointing at CLAUDE.md) is read, while a cloned
 * folder cannot point it at a file of the user's elsewhere, at a pipe or at a
 * device.  A name that is not a link is read as it is.  A link is followed
 * once, the whole chain, and the place it leads to must be inside @root and
 * is then opened without following another link, as a regular file only.
 * Return: the malloc'd text, NULL with @o saying why.
 */
char *wpe_path_read_inside(const char *root, const char *name, size_t maxlen,
                           size_t *len, WpeReadOutcome *o, WpePathInside *how)
{
 WpeSeen named;
 char real[WPE_PATH_RESOLVED_MAX], *text;
 *how = WPE_PATH_INSIDE_READ;
 if (len) *len = 0;
 if (wpe_seen_look_name(name, 0, &named) != 0) {
  wpe_read_outcome_errno(o, errno);
  return NULL;
 }
 if (wpe_seen_kind(&named) != S_IFLNK)
  return wpe_path_read_judged(name, maxlen, WPE_READ_CUT, len, o);
 if (wpe_path_resolve_for_read(name, real, sizeof real) != 0) {
  wpe_read_outcome_errno(o, ELOOP);
  return NULL;
 }
 if (!wpe_path_lies_in(root, real)) {
  *how = WPE_PATH_INSIDE_OUTSIDE;
  memset(o, 0, sizeof *o);
  o->why = WPE_READ_IS_A_LINK;
  return NULL;
 }
 text = wpe_path_read_place(real, maxlen, WPE_READ_CUT, len, o);
 if (!text && wpe_read_outcome_missing(o))
  *how = WPE_PATH_INSIDE_DANGLING;
 return text;
}

/**
 * path_folder_part - The folder part of an absolute path, whole.
 * @dir/@n: receives the bytes of @abs before @slash (the root when @slash is
 * its first byte); @abs: the path; @slash: its last '/'.
 *
 * An exact slice of a path that is already held, not a sentence: the byte
 * count is kept as it is and a folder that does not fit is refused.
 * Return: 0, or -1 when it does not fit.
 */
static int path_folder_part(char *dir, size_t n, const char *abs, const char *slash)
{
 WpeFmtText t;
 wpe_fmt_begin_whole(&t, dir, n);
 if (slash == abs)
  wpe_fmt_add(&t, "/");
 else
  wpe_fmt_add_bytes(&t, abs, (size_t)(slash - abs));
 if (wpe_fmt_end(&t, NULL) != WPE_FMT_OK) return -1;
 return 0;
}

/**
 * wpe_path_look_name - Look at the reviewed NAME itself, never through a link at its end.
 * @path: the file, as the review names it (absolute or relative to the working
 * directory); @real/@sz: receives the resolved folder and the name; @x: receives
 * what is at the name.
 *
 * What the user gains: a revert puts text back into the file the review listed
 * and nowhere else.  Only the folder is followed; the last part is looked at
 * with lstat, so a link planted at the name (or one that was there and now
 * leads elsewhere) is seen as the link it is, and the write owner refuses it
 * instead of writing into whatever it leads to.
 *
 * Return: 0 with @real and @x filled (x->judged is 1), or -1 with errno set.
 */
int wpe_path_look_name(const char *path, char *real, size_t sz, WpeWriteExpect *x)
{
 char abs[WPE_PATH_RESOLVED_MAX], dir[WPE_PATH_RESOLVED_MAX], rdir[WPE_PATH_RESOLVED_MAX];
 const char *slash, *leaf;
 memset(x, 0, sizeof *x);
 if (sz) real[0] = '\0';
 if (path_make_absolute(path, abs, sizeof abs) != 0) return -1;
 slash = strrchr(abs, '/');
 leaf = slash + 1;
 if (!*leaf || !strcmp(leaf, ".") || !strcmp(leaf, "..")) { errno = EINVAL; return -1; }
 if (path_folder_part(dir, sizeof dir, abs, slash) != 0) { errno = ENAMETOOLONG; return -1; }
 if (wpe_path_resolve(dir, rdir, sizeof rdir) != WPE_PATH_RESOLVED) { errno = ELOOP; return -1; }
 if (wpe_fmt_whole(real, sz, "%s%s%s", rdir, strcmp(rdir, "/") ? "/" : "", leaf) != WPE_FMT_OK) { errno = ENAMETOOLONG; return -1; }
 return path_look_leaf(real, x);
}

/* The state of one look for links that lead out of a directory. */
typedef struct {
 char rstart[WPE_PATH_RESOLVED_MAX];  /* the resolved directory the walk began in */
 int  max_depth;                      /* levels to enter; negative for no bound   */
 int  visited;                        /* entries seen so far                      */
 int  outward;                        /* links found that lead out                */
 int  truncated;                      /* the entry bound was reached              */
} wpe_path_scan;

static void path_scan_dir(wpe_path_scan *sc, const char *dir, int depth);

/**
 * path_scan_entry - Judge one entry of a directory: a link out, a directory to enter, or nothing.
 * @sc: the scan; @path: the entry's full path; @kind: what the entry is, as
 * the folder's own descriptor said (S_IFMT bits); @depth: the level of its directory.
 *
 * A link is never entered: it is counted when it leads outside the start and
 * left alone either way, which is what keeps a walk from reading beyond the
 * tree through it.
 */
static void path_scan_entry(wpe_path_scan *sc, const char *path, mode_t kind, int depth)
{
 char real[WPE_PATH_RESOLVED_MAX];
 if (kind == S_IFLNK) {
  if (wpe_path_resolve(path, real, sizeof real) != WPE_PATH_RESOLVED ||
      !path_is_under(sc->rstart, real))
   sc->outward++;
  return;
 }
 if (kind == S_IFDIR && (sc->max_depth < 0 || depth + 1 < sc->max_depth))
  path_scan_dir(sc, path, depth + 1);
}

/**
 * path_scan_dir - Visit the entries of one directory, within the scan's bound.
 * @sc: the scan; @dir: the directory; @depth: its level below the start.
 *
 * The folder is opened by the read owner and each entry is looked at through
 * the folder, so a folder replaced by a link while the scan runs is not
 * followed.
 */
static void path_scan_dir(wpe_path_scan *sc, const char *dir, int depth)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(PATH_READ_WHAT);
 WpeReadOutcome o;
 DIR *d = wpe_read_folder(dir, &ask, &o);
 struct dirent *de;
 char path[WPE_PATH_RESOLVED_MAX];
 mode_t kind;
 if (!d) return;
 while ((de = readdir(d)) != NULL) {
  if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
  if (sc->visited >= WPE_SCAN_ENTRY_MAX) { sc->truncated = 1; break; }
  sc->visited++;
  if (WPE_FMT_WHOLE(path, "%s/%s", dir, de->d_name) != WPE_FMT_OK) continue;
  kind = wpe_read_entry_kind(d, de->d_name);
  if (kind != 0) path_scan_entry(sc, path, kind, depth);
 }
 closedir(d);
}

/** path_link_leads_to - Is @link a symbolic link whose end is @rpath, or a folder that holds it? */
static int path_link_leads_to(const char *link, const char *rpath)
{
 struct stat st;

 return lstat(link, &st) == 0 && S_ISLNK(st.st_mode) && wpe_path_lies_in(link, rpath);
}

/**
 * wpe_path_leads_to - Does a place lead to a file: by being a link, or by a link among its own entries?
 * @place: a file or a folder git or another program runs from, absolute; @rpath: the file a write lands on, resolved.
 *
 * What the user gets: a hooks folder that is a link, or a hook in it that is one, asks when the write lands on the
 * link's end, by whichever name the file was reached.
 * Return: 1 when it does.
 */
int wpe_path_leads_to(const char *place, const char *rpath)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(PATH_READ_WHAT);
 WpeReadOutcome o;
 struct dirent *e;
 struct stat st;
 char entry[WPE_PATH_RESOLVED_MAX];
 DIR *d;
 int leads = 0;

 if (path_link_leads_to(place, rpath)) return 1;
 if (stat(place, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
 d = wpe_read_folder(place, &ask, &o);
 if (!d) return 0;
 while (!leads && (e = readdir(d)) != NULL)
  if (WPE_FMT_WHOLE(entry, "%s/%s", place, e->d_name) == WPE_FMT_OK) leads = path_link_leads_to(entry, rpath);
 closedir(d);
 return leads;
}

/** wpe_path_protected_top_leads_to - Does one of the protected names of the folder @top lead to the file @rpath through a link? */
int wpe_path_protected_top_leads_to(const char *top, const char *rpath)
{
 char place[WPE_PATH_RESOLVED_MAX];
 const char *name;
 int i;

 for (i = 0; i < wpe_runmark_table_size(); i++) {
  name = wpe_runmark_table_name(i);
  if (!wpe_runmark_edit_asks(name, strlen(name))) continue;
  if (path_join(place, sizeof place, top, name) >= 0 && wpe_path_leads_to(place, rpath)) return 1;
 }
 return 0;
}

/**
 * wpe_path_count_outward_links - How many links below a directory lead out of it?
 * @start: the directory a search starts in, absolute; @max_depth: how many
 * levels to enter, 1 for the directory's own entries, negative for all;
 * @truncated: set to 1 when the scan stopped at WPE_SCAN_ENTRY_MAX entries,
 * else 0; may be NULL.
 *
 * What the user gains: a search that did not follow such a link says so, so
 * an empty result is not read as "nothing there".  Links are looked at, never
 * entered, so the count itself reads nothing beyond the tree.
 *
 * Return: the number of links whose target is outside @start or cannot be
 * followed.
 */
int wpe_path_count_outward_links(const char *start, int max_depth, int *truncated)
{
 wpe_path_scan sc;
 memset(&sc, 0, sizeof sc);
 if (truncated) *truncated = 0;
 if (!start || wpe_path_resolve(start, sc.rstart, sizeof sc.rstart) != WPE_PATH_RESOLVED)
  return 0;
 sc.max_depth = max_depth;
 path_scan_dir(&sc, sc.rstart, 0);
 if (truncated) *truncated = sc.truncated;
 return sc.outward;
}

/* ---- the name a hook's change may be written to ---------------------------------------------- */

/* The words a refused name gets (wpe_path_git_safe): each says what is wrong with the name. */
#define PATH_WHY_EMPTY      "the name is empty"
#define PATH_WHY_ABSOLUTE   "the name is absolute"
#define PATH_WHY_DOTS       "the name has a . or .. component"
#define PATH_WHY_BACKSLASH  "the name has a backslash"
#define PATH_WHY_CONTROL    "the name has a control character"
#define PATH_WHY_C1         "the name has a control character"
#define PATH_WHY_UTF8       "the name is not valid UTF-8"
#define PATH_WHY_GIT        "the name is, or reads as, git's own folder"

/* The C1 controls (U+0080 to U+009F) are the code points 0xC2 0x80 to 0xC2 0x9F in UTF-8. */
#define PATH_C1_LEAD        0xc2
#define PATH_C1_LAST        0x9f
#define PATH_UTF8_ASCII_MAX 0x7f

static const char *path_bytes_why(const char *comp, size_t len);

#define PATH_DOT     "."       /* the two components that name a folder and not a file */
#define PATH_DOT_DOT ".."

/* How much of a component the git-name test keeps: ".git" and "git~1" are the shapes it looks for. */
#define PATH_SPELL_MAX      16
#define PATH_STREAM_MARK    ':'            /* NTFS ends a name here: what follows is an alternate data stream of it */
#define PATH_SPELL_SHORT    "git~1"        /* the short name NTFS gives ".git" */
#define PATH_UTF8_IGNORED   3              /* bytes of one code point a file system that folds names ignores */

/**
 * path_ignored_code_point - Is the text at @p one of the code points HFS ignores inside a name?
 * @p/@left: the bytes from here.
 * Return: how many bytes it takes (3), or 0 when it is not one: U+200C to U+200F, U+202A to U+202E,
 * U+206A to U+206F and U+FEFF.
 */
static size_t path_ignored_code_point(const unsigned char *p, size_t left)
{
 if (left < PATH_UTF8_IGNORED) return 0;
 if (p[0] == 0xe2 && p[1] == 0x80 && ((p[2] >= 0x8c && p[2] <= 0x8f) || (p[2] >= 0xaa && p[2] <= 0xae)))
  return PATH_UTF8_IGNORED;
 if (p[0] == 0xe2 && p[1] == 0x81 && p[2] >= 0xaa && p[2] <= 0xaf) return PATH_UTF8_IGNORED;
 if (p[0] == 0xef && p[1] == 0xbb && p[2] == 0xbf) return PATH_UTF8_IGNORED;
 return 0;
}

/**
 * path_spell_has_shape - Is what a component kept one of the spellings git reads as its own folder?
 * @kept/@n: the lower-cased text without the ignored code points and without trailing dots and spaces.
 */
static int path_spell_has_shape(const char *kept, size_t n)
{
 if (n == strlen(PATH_GIT_NAME) && memcmp(kept, PATH_GIT_NAME, n) == 0) return 1;
 return n == strlen(PATH_SPELL_SHORT) && memcmp(kept, PATH_SPELL_SHORT, n) == 0;
}

/**
 * path_stream_cut - The length of a component up to the mark where NTFS ends its name.
 * @comp/@len: the component, not terminated.  Return: the bytes before the first ':', or @len when it has none.
 */
static size_t path_stream_cut(const char *comp, size_t len)
{
 const char *mark = memchr(comp, PATH_STREAM_MARK, len);

 return mark ? (size_t)(mark - comp) : len;
}

/**
 * path_reads_as_git - Does a component name git's folder, as git itself reads names on any file system?
 * @comp/@len: the component, not terminated.
 * Return: 1 for ".git" or "git~1" in any letter case, followed only by dots and spaces (NTFS), whatever
 * stands after the first ':' (an alternate stream of it, which git's own rule ignores), or with code points
 * HFS ignores between its letters.
 *
 * What the user gets: a hook cannot reach the repository's own folder by a spelling their file system
 * folds to it, whatever git's protect settings are: the rule is git's own, and stricter only for HFS.
 */
static int path_reads_as_git(const char *comp, size_t len)
{
 char kept[PATH_SPELL_MAX];
 size_t i = 0, n = 0, pending = 0, skip;

 len = path_stream_cut(comp, len);
 while (i < len) {
  unsigned char c = (unsigned char)comp[i];
  skip = path_ignored_code_point((const unsigned char *)comp + i, len - i);
  if (skip) { i += skip; continue; }
  i++;
  if ((c == '.' && n > 0) || c == ' ') { pending++; continue; }
  if (n + pending + 1 > sizeof kept) return 0;       /* too long to be any of the shapes; a stream's start was seen already */
  memset(kept + n, '?', pending);
  n += pending;
  pending = 0;
  kept[n++] = (char)tolower(c);
 }
 return path_spell_has_shape(kept, n);
}

/**
 * path_component_why - Why a component of a name cannot be written, or NULL.
 * @comp/@len: the component, not terminated.
 */
static const char *path_component_why(const char *comp, size_t len)
{
 size_t i;
 const char *bad;

 if (len == 0) return PATH_WHY_EMPTY;
 if (path_component_matches(comp, len, PATH_DOT) || path_component_matches(comp, len, PATH_DOT_DOT)) return PATH_WHY_DOTS;
 for (i = 0; i < len; i++) {
  unsigned char c = (unsigned char)comp[i];
  if (c == '\\') return PATH_WHY_BACKSLASH;
  if (c < ' ' || c == 0x7f) return PATH_WHY_CONTROL;
 }
 bad = path_bytes_why(comp, len);
 if (bad) return bad;
 if (path_reads_as_git(comp, len)) return PATH_WHY_GIT;
 return NULL;
}

/**
 * wpe_path_git_safe - May a hook's change be written at this name, as far as the name itself says?
 * @rel: the path below the workspace; @why: receives the words, when the answer is 0 (may be NULL).
 * Return: 1 when it may, 0 when it may not: empty, absolute, a . or .. component, a backslash, a control
 * byte, or any component git reads as its own folder (the spellings of path_reads_as_git).
 *
 * What the user gets: a file a formatter made is never written where git, on any file system, would take
 * it for the repository's own files.  Judged on the text alone, always on, whatever git's protect
 * settings say; the places on the disk (a nested repository, a link, a name of the editor's own) are
 * judged by the apply plan, which has the workspace.
 */
int wpe_path_git_safe(const char *rel, const char **why)
{
 const char *p = rel, *end, *bad = NULL;

 if (why) *why = NULL;
 if (!rel || !*rel) bad = PATH_WHY_EMPTY;
 else if (*rel == '/') bad = PATH_WHY_ABSOLUTE;
 while (!bad && *p) {
  end = strchr(p, '/');
  bad = path_component_why(p, end ? (size_t)(end - p) : strlen(p));
  if (!end) break;
  p = end + 1;
  if (!*p) bad = PATH_WHY_EMPTY;
 }
 if (bad && why) *why = bad;
 return bad == NULL;
}

/** path_is_combining_mark - Is @cp a code point of one of the five blocks of combining marks? */
static int path_is_combining_mark(unsigned long cp)
{
 return (cp >= 0x0300 && cp <= 0x036f) || (cp >= 0x1ab0 && cp <= 0x1aff) || (cp >= 0x1dc0 && cp <= 0x1dff) ||
        (cp >= 0x20d0 && cp <= 0x20ff) || (cp >= 0xfe20 && cp <= 0xfe2f);
}

/**
 * path_first_code_point - Decode the code point a run of bytes over 0x7f begins with.
 * @p/@left: the bytes; @cp: receives it.
 * Return: how many bytes it takes, or 0 when they do not begin with valid UTF-8.
 */
static size_t path_first_code_point(const unsigned char *p, size_t left, unsigned long *cp)
{
 size_t need, i;
 unsigned long v;

 if (p[0] >= 0xc2 && p[0] <= 0xdf) { need = 2; v = p[0] & 0x1f; }
 else if (p[0] >= 0xe0 && p[0] <= 0xef) { need = 3; v = p[0] & 0x0f; }
 else if (p[0] >= 0xf0 && p[0] <= 0xf4) { need = 4; v = p[0] & 0x07; }
 else return 0;
 if (left < need) return 0;
 for (i = 1; i < need; i++) {
  if ((p[i] & 0xc0) != 0x80) return 0;
  v = (v << 6) | (p[i] & 0x3f);
 }
 if (need == 3 && v < 0x800) return 0;                 /* a code point written longer than it needs */
 if (need == 4 && (v < 0x10000 || v > 0x10ffff)) return 0;
 if (v >= 0xd800 && v <= 0xdfff) return 0;             /* a surrogate is no character */
 *cp = v;
 return need;
}

/**
 * path_bytes_why - Why the bytes of a component are not a name a person can read, or NULL.
 * @comp/@len: the component, not terminated.
 * Return: PATH_WHY_UTF8 for a byte run that is not valid UTF-8, PATH_WHY_C1 for a C1 control character
 * (U+0080 to U+009F), else NULL.
 *
 * What the user gets: a name the box can only show as \xNN, or as an escape the terminal may take for
 * a command, is never written: they cannot type it, compare it or tell it from the plain name.
 */
static const char *path_bytes_why(const char *comp, size_t len)
{
 const unsigned char *p = (const unsigned char *)comp;
 size_t i = 0, took;
 unsigned long cp;

 while (i < len) {
  if (p[i] <= PATH_UTF8_ASCII_MAX) { i++; continue; }
  took = path_first_code_point(p + i, len - i, &cp);
  if (took == 0) return PATH_WHY_UTF8;
  if (p[i] == PATH_C1_LEAD && p[i + 1] <= PATH_C1_LAST) return PATH_WHY_C1;
  i += took;
 }
 return NULL;
}

/** path_run_length - How many bytes over 0x7f follow, from @p. */
static size_t path_run_length(const unsigned char *p, size_t left)
{
 size_t n = 0;
 while (n < left && p[n] > 0x7f) n++;
 return n;
}

/**
 * wpe_path_fold_key - The key two names share when some file system reads them as one.
 * @rel: a name; @key/@n: receive the key (it fits when @n is larger than the name's length).
 *
 * An ASCII letter is lower-cased; every run of bytes over 0x7f becomes one '?'; an ASCII letter joins the
 * run after it, and is dropped into its '?', only when that run's first code point is a combining mark
 * (U+0300-036F, 1AB0-1AFF, 1DC0-1DFF, 20D0-20FF, FE20-FE2F), so "cafe" + U+0301 and "caf" + U+00E9 share
 * "caf?" while "cafe" stays apart.  Stricter than any file system: it costs a refusal, never a wrong write.
 *
 * What the user gets: two files a hook made whose names differ only in letter case or in how an accent is
 * written are never both written, because a case-folding file system would make one of them overwrite the other.
 */
void wpe_path_fold_key(const char *rel, char *key, size_t n)
{
 const unsigned char *s = (const unsigned char *)rel;
 size_t len = strlen(rel), i = 0, o = 0;

 if (n == 0) return;
 while (i < len && o + 1 < n) {
  unsigned long cp;

  if (s[i] <= 0x7f && isalpha(s[i]) && i + 1 < len && s[i + 1] > 0x7f &&
      path_first_code_point(s + i + 1, len - i - 1, &cp) != 0 && path_is_combining_mark(cp)) {
   i += 1 + path_run_length(s + i + 1, len - i - 1);
   key[o++] = '?';
  } else if (s[i] > 0x7f) {
   i += path_run_length(s + i, len - i);
   key[o++] = '?';
  } else {
   key[o++] = (char)tolower(s[i++]);
  }
 }
 key[o] = '\0';
}

/**
 * wpe_path_other_case - The path whose last name has each ASCII letter in the other case.
 * @path: the path; @out/@n: the result.
 * Return: 0, or -1 when that name has no such letter, or the result does not fit.
 *
 * What the user gets: one look at the two names tells whether his disk takes them for one.
 */
int wpe_path_other_case(const char *path, char *out, size_t n)
{
 static const char here[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ", there[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
 const char *at;
 char *s;
 int letters = 0;

 if (wpe_path_copy(out, n, path) != 0) return -1;
 s = strrchr(out, '/');
 for (s = s ? s + 1 : out; *s; s++) {
  if ((at = strchr(here, *s)) == NULL) continue;
  *s = there[at - here];
  letters++;
 }
 return letters ? 0 : -1;
}

/**
 * wpe_path_fold_taken - Does a folder already hold a name whose fold key is @key?
 * @dir: the folder; @key: a fold key (wpe_path_fold_key).
 * Return: 1 when one of its entries folds to @key, else 0 (also when the folder is not there).
 *
 * What the user gets: a new file a hook made is not written beside a name of theirs that a case-folding
 * file system would take for the same name.  It compares fold keys and nothing else: the entries "." and
 * ".." need no test, because no name that reaches here can have their key.
 */
int wpe_path_fold_taken(const char *dir, const char *key)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(PATH_READ_WHAT);
 WpeReadOutcome o;
 struct dirent *e;
 char other[WPE_PATH_SIZE];
 DIR *d = wpe_read_folder(dir, &ask, &o);
 int taken = 0;

 if (!d) return 0;
 while (!taken && (e = readdir(d)) != NULL) {
  wpe_path_fold_key(e->d_name, other, sizeof other);
  taken = strcmp(other, key) == 0;
 }
 closedir(d);
 return taken;
}

/**
 * wpe_path_collapse_slashes - Collapse runs of '/' to a single '/' in place.
 * @p: the path.
 *
 * Paths built from a scope list (which may carry a "dir//name" from a trailing-slash join) compare
 * equal to the plainly spelled ones, so the same file does not show twice in the review and a
 * revert does not match only one spelling.
 */
void wpe_path_collapse_slashes(char *p)
{
 char *r = p, *w = p;
 int prev_slash = 0;
 for (; *r; r++) {
  if (*r == '/' && prev_slash) continue;
  *w++ = *r;
  prev_slash = (*r == '/');
 }
 *w = '\0';
}

/**
 * wpe_path_fold_dots - Fold the "." and ".." segments of an absolute path in place.
 * @p: an absolute path with single slashes (see wpe_path_collapse_slashes).
 *
 * A proposal for "../outside.c" and the window table's "/home/u/outside.c" must name the same
 * file, for the counts to come from the open buffer and for the workspace check to see where the
 * file really goes.  Lexical only: no symbolic link is followed and the file need not exist,
 * since a proposal may be the one creating it.
 */
void wpe_path_fold_dots(char *p)
{
 char *r = p, *w = p;
 if (*r != '/') return;
 while (*r) {
  char *seg = r;                        /* at the '/' that opens a segment */
  size_t n;
  r++;
  while (*r && *r != '/') r++;
  n = (size_t)(r - seg - 1);            /* the segment without its slash   */
  if (n == 0) continue;                 /* "//" or a trailing slash        */
  if (n == 1 && seg[1] == '.') continue;
  if (n == 2 && seg[1] == '.' && seg[2] == '.') {
   while (w > p && *--w != '/') ;       /* drop the segment before it      */
   continue;
  }
  memmove(w, seg, n + 1);
  w += n + 1;
 }
 if (w == p) *w++ = '/';
 *w = '\0';
}

/**
 * wpe_path_absolute_folded - The path a tool gave, as the window table knows it.
 * @path: as the tool wrote it; @buf/@sz: room for the folded path.
 *
 * The window table compares against a window's ABSOLUTE path, but a tool may name a file relative
 * to the editor's working directory, or through ".." segments; folding it here means a relative
 * write still finds and refreshes the window the user is looking at, a Multi-file count is taken
 * from that window, and the workspace check compares like with like.
 *
 * Return: @buf when folded, else @path itself (no working directory, or a path too long for the
 * buffer).
 */
const char *wpe_path_absolute_folded(const char *path, char *buf, size_t sz)
{
 char cwd[WPE_PATH_SIZE];
 if (!path) return path;
 if (path[0] == '/') {
  if (wpe_path_copy(buf, sz, path) != 0) return path;
 } else {
  if (path_work_dir(cwd, sizeof cwd) != 0) return path;
  if (wpe_path_join(buf, sz, cwd, path) != 0) return path;
 }
 wpe_path_collapse_slashes(buf);
 wpe_path_fold_dots(buf);
 return buf;
}

/**
 * wpe_ai_path_lexical - The path a request names, written once in the one form the record uses.
 * @path: as the engine wrote it; @out/@sz: room for the result.
 * Return: 0 with the path in @out, -1 when it does not fit.
 *
 * What the user gets: `./notes` and `sub/../notes` are the same file as `notes`, so the copy is
 * filed and the review lists it under one name, one row, instead of one row per spelling.
 */
int wpe_ai_path_lexical(const char *path, char *out, size_t sz)
{
 char lexbuf[WPE_PATH_RESOLVED_MAX];
 const char *lexical = wpe_path_absolute_folded(path, lexbuf, sizeof lexbuf);
 if (!lexical || lexical != lexbuf) return -1;  /* the fold gave @path back unfolded */
 return wpe_fmt_whole(out, sz, "%s", lexical) == WPE_FMT_OK ? 0 : -1;
}
