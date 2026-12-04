/* we_ai_ownnames.c -- see we_ai_ownnames.h.

   The state is two small tables held for the run: the repository root the
   checkpoint recorded, and the exact paths the editor made.  Paths are kept
   as the folder resolves, so "ws//.xwpe-held.1" and "ws/.xwpe-held.1" are one
   name; a path that cannot be resolved is not kept, and the name then stays a
   row (the review shows more, never less). */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "we_ai_ownnames.h"
#include "we_fmt.h"
#include "we_path.h"

#define OWN_NAME_GIT       ".git"
#define OWN_PREFIX_HOOK    ".ai-hook-"
#define OWN_PREFIX_HELD    ".xwpe-held."
#define OWN_MADE_MAX       512          /* the most paths the editor notes for one run */
#define OWN_PATH_ROOM      WPE_PATH_SIZE

/* The files the editor itself appends to when these are set (grep getenv
   "XWPE_*TRACE": we_ai.c, we_lsp.c, we_main.c, we_wlframe.c and the UI trace
   writers).  A new trace variable is added here and nowhere else.  The frame
   dumps (XWPE_X_DUMP, XWPE_WL_DUMP, XWPE_WL_UIDUMP) are left out on purpose:
   the GUI harness keeps them outside the workspace. */
static const char *const own_trace_vars[] = {
 "XWPE_AI_TRACE", "XWPE_UI_TRACE", "XWPE_LSP_TRACE", "XWPE_WL_FRAME_TRACE"
};
#define OWN_TRACE_COUNT (sizeof own_trace_vars / sizeof own_trace_vars[0])

/* Where each variable pointed when the run began ("" when unset or unresolved). */
static char own_trace_path[OWN_TRACE_COUNT][WPE_PATH_SIZE];

static char  own_repo_root[OWN_PATH_ROOM];
static char *own_made[OWN_MADE_MAX];
static int   own_nmade;

/** own_has_prefix - Does @name start with @prefix? */
static int own_has_prefix(const char *name, const char *prefix)
{
 return strncmp(name, prefix, strlen(prefix)) == 0;
}

/**
 * own_resolved_name - Make "<resolved folder>/<name>" for a folder and a name in it.
 * @dir: the folder; @name: the name; @out/@sz: receive the path.
 * Return: 0, or -1 when the folder cannot be resolved or the path does not fit.
 */
static int own_resolved_name(const char *dir, const char *name, char *out, size_t sz)
{
 char real[OWN_PATH_ROOM];
 size_t rl, nl = strlen(name);

 if (!realpath(dir, real)) return -1;
 rl = strlen(real);
 if (rl > 1 && real[rl - 1] == '/') real[--rl] = '\0';
 if (rl + 1 + nl + 1 > sz) return -1;
 memcpy(out, real, rl);
 out[rl] = '/';
 memcpy(out + rl + 1, name, nl + 1);
 return 0;
}

/** own_forget_made - Drop every path the last run noted. */
static void own_forget_made(void)
{
 int i;

 for (i = 0; i < own_nmade; i++) {
  free(own_made[i]);
  own_made[i] = NULL;
 }
 own_nmade = 0;
}

/**
 * own_workspace_has_git - Is there a `.git` directly in this folder right now?
 * @workspace: the folder.
 */
static int own_workspace_has_git(const char *workspace)
{
 char git[OWN_PATH_ROOM];
 struct stat st;

 if (wpe_path_join(git, sizeof git, workspace, OWN_NAME_GIT) != 0) return 0;
 return lstat(git, &st) == 0;
}

static void own_note_traces(void);

/** wpe_own_begin - See we_ai_ownnames.h. */
void wpe_own_begin(const char *workspace)
{
 own_forget_made();
 own_note_traces();
 own_repo_root[0] = '\0';
 if (!workspace || !workspace[0] || !own_workspace_has_git(workspace)) return;
 if (realpath(workspace, own_repo_root) == NULL) own_repo_root[0] = '\0';
}

/** wpe_own_made - See we_ai_ownnames.h. */
void wpe_own_made(const char *path)
{
 char dir[OWN_PATH_ROOM], full[OWN_PATH_ROOM];
 const char *slash = path ? strrchr(path, '/') : NULL;
 size_t dl;

 if (!slash || own_nmade >= OWN_MADE_MAX) return;
 dl = slash == path ? 1 : (size_t)(slash - path);
 if (dl >= sizeof dir) return;
 memcpy(dir, path, dl);
 dir[dl] = '\0';
 if (own_resolved_name(dir, slash + 1, full, sizeof full) != 0) return;
 own_made[own_nmade] = strdup(full);
 if (own_made[own_nmade]) own_nmade++;
}

/** own_is_made - Did the editor note exactly this path? */
static int own_is_made(const char *dir, const char *name)
{
 char full[OWN_PATH_ROOM];
 int i;

 if (!own_has_prefix(name, OWN_PREFIX_HOOK) && !own_has_prefix(name, OWN_PREFIX_HELD)) return 0;
 if (own_resolved_name(dir, name, full, sizeof full) != 0) return 0;
 for (i = 0; i < own_nmade; i++)
  if (strcmp(own_made[i], full) == 0) return 1;
 return 0;
}

/** own_is_repo_git - Is this the git folder directly in the recorded repository root? */
static int own_is_repo_git(const char *dir, const char *name)
{
 char real[OWN_PATH_ROOM];

 if (!own_repo_root[0] || strcmp(name, OWN_NAME_GIT) != 0) return 0;
 if (!realpath(dir, real)) return 0;
 return strcmp(real, own_repo_root) == 0;
}

/**
 * own_resolve_trace - Resolve what one trace variable names, to "<resolved folder>/<name>".
 * @value: the variable's text; @out/@sz: receive the path.
 * Return: 0, or -1 when the variable is unset or empty or its folder cannot be resolved.
 *
 * A relative value resolves against the editor's folder, as the writer's fopen does.
 */
static int own_resolve_trace(const char *value, char *out, size_t sz)
{
 char tdir[OWN_PATH_ROOM];
 const char *slash = value ? strrchr(value, '/') : NULL;
 size_t dl;

 if (!value || !*value) return -1;
 if (!slash) return own_resolved_name(".", value, out, sz);
 dl = slash == value ? 1 : (size_t)(slash - value);
 if (dl >= sizeof tdir) return -1;
 if (WPE_FMT_WHOLE(tdir, "%.*s", (int)dl, value) != WPE_FMT_OK) return -1;
 return own_resolved_name(tdir, slash + 1, out, sz);
}

/** own_note_traces - Keep where each trace variable points now, for this run only. */
static void own_note_traces(void)
{
 size_t i;

 for (i = 0; i < OWN_TRACE_COUNT; i++) {
  own_trace_path[i][0] = '\0';
  if (own_resolve_trace(getenv(own_trace_vars[i]), own_trace_path[i], sizeof own_trace_path[i]) != 0)
   own_trace_path[i][0] = '\0';
 }
}

/**
 * own_is_plain_trace_file - Is this path nothing yet, or a regular file with one name?
 * @path: the full path.
 *
 * A folder, a link or a second name for a file is something the run made or
 * could use to reach another file: it stays a row.
 */
static int own_is_plain_trace_file(const char *path)
{
 struct stat st;

 if (lstat(path, &st) != 0) return errno == ENOENT;
 return S_ISREG(st.st_mode) && st.st_nlink == 1;
}

/**
 * own_is_trace_target - Is this the plain file a trace variable named when the run began?
 * @dir: the folder; @name: the name in it.
 *
 * What the user gets: when a trace file is set inside the workspace, the
 * editor keeps writing to it during a run, and the review never lists it as
 * a change of the run.  Where the variables pointed is fixed by
 * wpe_own_begin, so nothing the run does to a folder or a link moves the
 * hidden name, and a folder, link or hard link at that name is a row.
 */
static int own_is_trace_target(const char *dir, const char *name)
{
 char want[OWN_PATH_ROOM];
 size_t i;

 if (own_resolved_name(dir, name, want, sizeof want) != 0) return 0;
 for (i = 0; i < OWN_TRACE_COUNT; i++)
  if (own_trace_path[i][0] && strcmp(own_trace_path[i], want) == 0)
   return own_is_plain_trace_file(want);
 return 0;
}

/** wpe_own_is_hidden - See we_ai_ownnames.h. */
int wpe_own_is_hidden(const char *dir, const char *name)
{
 if (own_is_repo_git(dir, name)) return 1;
 if (own_is_trace_target(dir, name)) return 1;
 return own_is_made(dir, name);
}

/** wpe_own_path_passes - See we_ai_ownnames.h. */
int wpe_own_path_passes(const char *root, const char *rel)
{
 char dir[OWN_PATH_ROOM], comp[OWN_PATH_ROOM];
 const char *p = rel;
 size_t used = strlen(root);

 if (!p || used >= sizeof dir) return 0;
 memcpy(dir, root, used + 1);
 while (*p) {
  size_t len = strcspn(p, "/");

  if (len && len < sizeof comp) {
   memcpy(comp, p, len);
   comp[len] = '\0';
   if (wpe_own_is_hidden(dir, comp)) return 1;
   if (used + 1 + len >= sizeof dir) return 0;
   dir[used] = '/';
   memcpy(dir + used + 1, comp, len + 1);
   used += 1 + len;
  }
  p += len;
  if (*p == '/') p++;
 }
 return 0;
}

/** wpe_own_is_dot_entry - See we_ai_ownnames.h. */
int wpe_own_is_dot_entry(const char *name)
{
 return name && (strcmp(name, ".") == 0 || strcmp(name, "..") == 0);
}

/** wpe_own_scope_skips - See we_ai_ownnames.h. */
int wpe_own_scope_skips(const char *name)
{
 return name && name[0] == '.';
}
