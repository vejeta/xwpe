/* we_ai_path.h -- where a path really lands, for the assistant's scope.
 *
 * Pure C, no display header: the C tests link we_ai_path.c alone.
 */
#ifndef WE_AI_PATH_H
#define WE_AI_PATH_H

#include <stddef.h>

#include "we_path.h"
#include "we_write.h"   /* WpeWriteExpect, the look a write is held to */
#include "we_read.h"    /* WpeReadOutcome, WpeReadOver: the read owner's words */

/* The noun the read owner's sentences use for a file the assistant reads, and
   the room for one such sentence: a path, the words around it and a reason. */
#define WPE_AI_READ_WHAT "file"
#define WPE_AI_REFUSAL_LINE_MAX (WPE_PATH_SIZE + 2 * WPE_PATH_MSG_MAX)

/* The most bytes of one file a before image holds, and of the old text a write
   box or a patch takes: both write the result back, so a longer file is refused
   whole, never cut. */
#define WPE_AI_BEFORE_IMAGE_MAX 4000000

/* Room for a resolved path; a path that does not fit is "outside". */
#define WPE_PATH_RESOLVED_MAX WPE_PATH_SIZE

/* How many symbolic links one path may pass through before it counts as a
   loop; the same bound the kernel uses. */
#define WPE_PATH_MAX_HOPS 40

/* wpe_path_resolve results. */
#define WPE_PATH_RESOLVED     0
#define WPE_PATH_UNRESOLVABLE (-1)   /* a loop, too long, or not absolute */
#define WPE_PATH_SILENT       (-2)   /* it leads through a mount that does not answer (wpe_path_resolve_asking) */

/* Is @path a mount that does not answer?  Nonzero: the walk touches nothing there. */
typedef int (*WpePathSilent)(void *data, const char *path);

/* What a tool does with a path: the scope is the same for both, but only a
   read can be widened by a grant. */
#define WPE_SCOPE_READ  0
#define WPE_SCOPE_WRITE 1

/* Where a path lands.  wpe_scope_classify answers the first four values;
   WPE_SCOPE_OWN_PLACE is made only by wpe_ai_scope_judge (we_ai_ws.c), which
   knows the editor's own folders. */
#define WPE_SCOPE_INSIDE  0   /* under the workspace root                       */
#define WPE_SCOPE_GRANTED 1   /* outside it, under a directory granted for reads */
#define WPE_SCOPE_OUTSIDE 2   /* anywhere else, or a path that cannot be told   */
#define WPE_SCOPE_PROTECTED 3 /* a write under the workspace to a file that
                                 changes how git, the editor or the engine runs
                                 code (.git, xwperc, .claude, ...)              */
#define WPE_SCOPE_OWN_PLACE 4 /* a write under the workspace into a folder of
                                 the editor's own (its state or run folder),
                                 which the review does not show              */

/* Room for the "gitdir:" line of a .git file. */
#define WPE_GITDIR_LINE_MAX 4096

/* The most entries one look for links that lead out may visit. */
#define WPE_SCAN_ENTRY_MAX 20000

/* How deep a look for links that lead out goes: a folder's own entries, or
   every level below it. */
#define WPE_SCAN_ONE_LEVEL  1
#define WPE_SCAN_ALL_LEVELS (-1)

int wpe_path_resolve(const char *path, char *out, size_t sz);
int wpe_path_resolve_asking(const char *path, char *out, size_t sz, WpePathSilent silent, void *data);
int wpe_scope_classify(const char *root, const char *const *grants, int ngrants,
                       const char *path, int access, char *real, size_t sz);
int wpe_path_lands_outside(const char *root, const char *path, char *real, size_t sz);
int wpe_path_is_protected(const char *rroot, const char *rpath);
/* A place a program runs from can be a link, or hold one: does it lead to the resolved file @rpath?  For one place,
   and for every protected name at the top of a folder. */
int wpe_path_leads_to(const char *place, const char *rpath);
int wpe_path_protected_top_leads_to(const char *top, const char *rpath);

/* What git says about one write in a repository the workspace is the top of:
   1 when git runs or reads the file (its hooks folder, a config file, a script
   a value names), 0 when it does not, -1 when git could not be asked. */
typedef int (*WpePathGitAsk)(const char *rroot, const char *rpath);

/* Install the one function that asks git; NULL removes it.  Without one every
   repository is "could not be asked", so the edit tool asks. */
void wpe_path_git_ask_set(WpePathGitAsk ask);

/* The folder a relative path is joined with: fills @buf with it and returns 0, or -1 when it is not known (as getcwd).
   Without one the editor's own folder is used.  The conversation a tool step speaks for names its folder here, so a
   relative path means that folder's file, whatever folder the editor was started in; the editor's own folder never
   changes. */
typedef int (*WpePathWorkDir)(char *buf, size_t sz);
void wpe_path_work_dir_set(WpePathWorkDir fn);
int wpe_path_lies_in(const char *dir, const char *rpath);
int wpe_path_look_write(const char *path, char *real, size_t sz, WpeWriteExpect *x);
int wpe_path_resolve_for_read(const char *path, char *real, size_t sz);
/* What wpe_path_read_inside did with a name: read it, or refused a link. */
typedef enum {
 WPE_PATH_INSIDE_READ,       /* read, or refused for a reason the outcome holds */
 WPE_PATH_INSIDE_OUTSIDE,    /* a link whose target lies outside the workspace */
 WPE_PATH_INSIDE_DANGLING    /* a link whose target is not there */
} WpePathInside;
char *wpe_path_read_inside(const char *root, const char *name, size_t maxlen,
                           size_t *len, WpeReadOutcome *o, WpePathInside *how);
char *wpe_path_read_judged(const char *path, size_t maxlen, WpeReadOver over,
                           size_t *len, WpeReadOutcome *o);
char *wpe_path_read_place(const char *real, size_t maxlen, WpeReadOver over,
                          size_t *len, WpeReadOutcome *o);
int wpe_path_look_name(const char *path, char *real, size_t sz, WpeWriteExpect *x);
int wpe_path_count_outward_links(const char *start, int max_depth, int *truncated);

/* The name a hook's change may be written at, judged on the text alone (1 may, 0 may not, with the
   words in *why), the key two names share when a file system reads them as one, and whether a folder
   already holds a name with a key. */
int  wpe_path_git_safe(const char *rel, const char **why);
void wpe_path_fold_key(const char *rel, char *key, size_t n);
int  wpe_path_fold_taken(const char *dir, const char *key);
/* The path with the ASCII letters of its last name in the other case: 0, or -1 when it has none. */
int  wpe_path_other_case(const char *path, char *out, size_t n);

/* The one lexical spelling of a place: runs of '/' made one, "." and ".." folded, no link followed.
   wpe_ai_path_lexical gives it for a request's path (relative ones against the working directory),
   0 when it fits @out, -1 when it does not. */
/* A path a model named, made absolute from a folder with its dots left alone; -1 past this system's limit. */
int  wpe_path_absolute_in(const char *dir, const char *path, char *abs, size_t sz);
void wpe_path_collapse_slashes(char *p);
void wpe_path_fold_dots(char *p);
const char *wpe_path_absolute_folded(const char *path, char *buf, size_t sz);
int  wpe_ai_path_lexical(const char *path, char *out, size_t sz);

#endif
