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
     .xwpe-old.<pid>-<f> the safety copy a write makes of a text the checkpoint
                         holds, removed when the write is done; hidden only by
                         the exact path noted for the length of that write, and
                         only when nothing was at the name before it;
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
     the places          the folders the editor keeps its own files in (its
                         state folder and its run folder), named by
                         wpe_own_place and kept by the path each resolved to
                         when the run began.  The folder and everything below
                         it is hidden, only while the name holds a folder.
                         The user's configuration folder is not one: its
                         files are the user's own text and a change of them
                         is a row.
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
/* The safety copy the write owner makes of a text the checkpoint already
   holds (pid, then the file's own name), made beside the file and taken away
   when the write is done. */
#define WPE_OWN_FMT_OLD   ".xwpe-old.%ld-%s"

/**
 * wpe_own_begin - A new run starts: forget what the last one made.
 * @workspace: the workspace folder.  When a `.git` stands directly in it now,
 * the workspace is the recorded repository root and that `.git` is the
 * editor's own name; otherwise no `.git` is, anywhere.
 */
void wpe_own_begin(const char *workspace);

/* The most places one run keeps.  The review names three today (the state
   folder, the run folder and the wastebasket); the rest is room, not a promise. */
#define WPE_OWN_PLACES_MAX 4

/**
 * wpe_own_place - Note a folder the editor keeps its own files in.
 * @folder: the folder as its owner judged it (absolute).
 *
 * What the user gets: the saved conversations, the checkpoint's copies, the
 * records of running commands and the run folder are never listed as a change
 * of the run, even when the workspace holds their folder.  The folder is
 * resolved now and kept for the run: what the run later puts at that name (a
 * link, a file, another folder) is a row like any other.  A folder that is
 * not there now is not kept: the review then shows more, never less.  At
 * most WPE_OWN_PLACES_MAX are kept; wpe_own_begin forgets them.
 */
void wpe_own_place(const char *folder);

/**
 * wpe_own_place_holds - Does this resolved path lie in a kept place?
 * @rpath: where a write would really land, links followed.
 * Return: 1 when @rpath is a kept place or lies below one.
 *
 * What the user gets: the files the editor trusts inside its own folders (the
 * approved start commands among them) are never written by the assistant
 * unasked, because the review no longer shows a change there.
 */
int wpe_own_place_holds(const char *rpath);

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
 * wpe_own_unmade - Withdraw a path noted with wpe_own_made.
 * @path: the absolute path, as it was noted.
 *
 * What the user gets: a copy the editor made only for the length of one write is hidden only
 * while that write goes on.  Whatever is at the name afterwards (a copy that could not be taken
 * away, a file of a run that took the same name) is a normal row, never hidden by an old note.
 * A path that was not noted is left alone.
 */
void wpe_own_unmade(const char *path);

/**
 * wpe_own_is_hidden - Is this name, in this folder, one the editor made?
 * @dir: the folder as the walk spells it; @name: the name in it.
 * Return: 1 for the git folder at the recorded repository root and for a
 * path the editor noted with wpe_own_made, for a folder noted with
 * wpe_own_place (while the name still holds a folder), and for the plain file (or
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
 * wpe_own_listed_passes - Does a name a tool listed lie below a name the editor made?
 * @root: the folder the tool listed; @path: the listed name, spelled the same way.
 * @whole: 1 to ask about every component, @path's last name included (a
 * folder about to be entered); 0 to ask about the folders above it (a file,
 * whose own name wpe_own_is_hidden answers).
 * Return: 1 when a component below @root is hidden; 0 for a name outside @root.
 *
 * What the user gets: what the editor keeps in its own folders is never
 * recorded as a change of the run, even when a tool such as git lists it.
 */
int wpe_own_listed_passes(const char *root, const char *path, int whole);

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
