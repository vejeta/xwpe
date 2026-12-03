/* we_ai_ownnames.c -- see we_ai_ownnames.h.

   The state is two small tables held for the run: the repository root the
   checkpoint recorded, and the exact paths the editor made.  Paths are kept
   as the folder resolves, so "ws//.xwpe-held.1" and "ws/.xwpe-held.1" are one
   name; a path that cannot be resolved is not kept, and the name then stays a
   row (the review shows more, never less). */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "we_ai_ownnames.h"
#include "we_path.h"

#define OWN_NAME_GIT       ".git"
#define OWN_PREFIX_HOOK    ".ai-hook-"
#define OWN_PREFIX_HELD    ".xwpe-held."
#define OWN_MADE_MAX       512          /* the most paths the editor notes for one run */
#define OWN_PATH_ROOM      WPE_PATH_SIZE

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

/** wpe_own_begin - See we_ai_ownnames.h. */
void wpe_own_begin(const char *workspace)
{
 own_forget_made();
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

/** wpe_own_is_hidden - See we_ai_ownnames.h. */
int wpe_own_is_hidden(const char *dir, const char *name)
{
 if (own_is_repo_git(dir, name)) return 1;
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
