/* we_ai_ownnames.h -- the names the editor itself made in a workspace.

   One owner of "what the review hides".  A name is hidden when the editor
   made it, where it made it, and for no other reason (the trace files are
   the one case the editor writes to a name the user chose, and they are
   hidden under the conditions given below):
     .git                the git folder of the workspace's repository, only
                         directly in the folder the run's checkpoint recorded
                         as that repository's root.  A `.git` anywhere else
                         (a nested repository, a gitfile, a link) is a name
                         the run could have chosen, and git run in that
                         folder would read its config: it is a row, and `r`
                         takes it away;
     .ai-hook-<pid>-<n>  the copy the post-edit hook works on, removed after;
     .xwpe-held.<n>      a folder the git watch set aside beside its place;
     the trace files     the targets of XWPE_AI_TRACE, XWPE_UI_TRACE,
                         XWPE_LSP_TRACE and XWPE_WL_FRAME_TRACE, by the path
                         each resolved to when the run began
                         (wpe_own_begin), so a folder the run swaps for a
                         link moves nothing.  Only while the name holds
                         nothing or a regular file with one name: a folder,
                         a link or a hard link at that name is a row, and
                         nothing under a folder is hidden.  The frame dumps
                         (XWPE_X_DUMP, XWPE_WL_DUMP, XWPE_WL_UIDUMP) are not
                         in this list: the GUI harness keeps them outside
                         the workspace.
   The hook and held names are hidden only by the exact path the editor wrote them at
   (wpe_own_made): a file the run made under such a name is a normal row.
   Every other dot path (.envrc, a workflow, a hook folder) is a file the run
   wrote like any other: the checkpoint's record keeps it as a row, `r`
   restores it, and its tool's mark applies.

   The checkpoint's record (we_ai_ckrec.c) and the review (we_ai_ws.c) both
   ask here; no other file decides that a name is hidden by its spelling
   (tests/check-contain-sites.sh).

   Plain C: libc only (we_ai_ownnames.c), so the unit test of the record
   links it with nothing of the editor. */
#ifndef WE_AI_OWNNAMES_H
#define WE_AI_OWNNAMES_H

/* What the editor's own writers spell: the creators build their names from
   these two, so no other file spells them. */
#define WPE_OWN_FMT_HOOK  ".ai-hook-%ld-%s"
#define WPE_OWN_FMT_HELD  ".xwpe-held.%d"

/**
 * wpe_own_begin - A new run starts: forget what the last one made.
 * @workspace: the workspace folder.  When a `.git` stands directly in it now,
 * the workspace is the recorded repository root and that `.git` is the
 * editor's own name; otherwise no `.git` is, anywhere.
 */
void wpe_own_begin(const char *workspace);

/**
 * wpe_own_made - Note a path the editor itself made.
 * @path: the absolute path of the name, as the editor wrote it.
 *
 * What the user gets: the editor's own copies and set-aside folders are no
 * row of the review, and nothing the run made under a look-alike name is
 * hidden by this.
 */
void wpe_own_made(const char *path);

/**
 * wpe_own_is_hidden - Is this name, in this folder, one the editor made?
 * @dir: the folder as the walk spells it; @name: the name in it.
 * Return: 1 for the git folder at the recorded repository root and for a
 * path the editor noted with wpe_own_made, and for the plain file (or
 * nothing yet) at a trace variable's target as it resolved at
 * wpe_own_begin; 0 for everything else, a folder, link or hard link at a
 * trace name included.
 */
int wpe_own_is_hidden(const char *dir, const char *name);

/**
 * wpe_own_path_passes - Does this path pass through a name the editor made?
 * @root: the workspace folder; @rel: the path below it.
 * Return: 1 when some component, in its folder, is hidden.
 */
int wpe_own_path_passes(const char *root, const char *rel);

/**
 * wpe_own_is_dot_entry - Is this name a "." or ".." directory entry?
 * @name: the name to test.
 * Return: 1 when the name is "." or "..", 0 otherwise.
 *
 * What the user gets: the single owner of the special entry decision.
 * Every walk and scan that must skip . and .. calls here.
 */
int wpe_own_is_dot_entry(const char *name);

/**
 * wpe_own_scope_skips - Does this name, by its leading dot, stay out of the
 * files the run may edit by default?
 * @name: the name in the folder.
 * Return: 1 when the name starts with '.', 0 otherwise.
 *
 * What the user gets: the settings and tool files of a project (.envrc,
 * .eslintrc) are never offered as files the assistant may change on its own;
 * they are named in the scope only when the user opens one. This chooses
 * what the run may edit, not what the review shows: the review lists every
 * path the run changed, whatever its name.
 */
int wpe_own_scope_skips(const char *name);

#endif /* WE_AI_OWNNAMES_H */
