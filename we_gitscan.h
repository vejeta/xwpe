/* we_gitscan.h -- where the git entries of a workspace are.
 *
 * Git finds what it runs (hooks, a config's programs, a pager, a monitor) in a
 * git folder, and finds the git folder by its own discovery rule.  A command
 * the assistant runs in a sandbox must not leave code there for the git the
 * user runs later, so the sandbox has to know every place git would look.
 * This is the one enumerator of them, and the one file that spells git's own
 * names (tests/check-contain-sites.sh keeps it so); the sandbox's owner asks here
 * and never spells them.
 *
 * An entry is what git would take for a repository:
 *   - a folder named .git, or a git folder of the bare shape (HEAD, objects/,
 *     refs/), the workspace's own root included;
 *   - a regular file named .git with a "gitdir:" line, and the folder it names;
 *   - a link named .git (never followed: it is checked after a command, it
 *     cannot be a bind destination);
 *   - the entry a workspace inside a bigger repository belongs to, found
 *     looking upward;
 *   - the common folder a worktree's folder names.
 * The walk below the workspace follows no link, crosses no device, does not
 * enter an entry, is iterative (a chain of folders as long as the disk allows
 * cannot overflow the stack) and is bounded in folders only.
 *
 * Plain C: we_path.h only, so a unit test links it with we_path.c alone. */
#ifndef WE_GITSCAN_H
#define WE_GITSCAN_H

#include <stddef.h>
#include "we_path.h"

/* There is no depth limit: depth was how a repository ten folders down went
   unseen.  The bounds are counts, and a bound that stops the walk is said
   (WpeGitScan.partial), never silent. */
#define WPE_GIT_WALK_FOLDERS 50000    /* folders visited at most */
#define WPE_GIT_ENTRY_MAX    512      /* entries kept at most */

#define WPE_GIT_FOLDER 1   /* a folder named .git */
#define WPE_GIT_FILE   2   /* a .git file with a gitdir: line */
#define WPE_GIT_LINK   3   /* a link named .git: only watched */
#define WPE_GIT_BARE   4   /* a git folder of the bare shape */

typedef struct WpeGitEntry {
 int kind;                       /* WPE_GIT_* */
 int outside;                    /* the work tree is above the workspace: found looking upward */
 char path[WPE_PATH_SIZE];       /* the entry as found (the folder, the file, the link) */
 char gitdir[WPE_PATH_SIZE];     /* the git folder, real path; "" for a link */
 char common[WPE_PATH_SIZE];     /* the folder objects and refs are shared in (gitdir if none) */
 char top[WPE_PATH_SIZE];        /* the work tree's folder; "" for a bare shape */
 int reftable;                   /* the refs are kept in reftable: the editor cannot check them */
 int inner;                      /* found by a WpeGitWalk only, which no scan reports: inside a git folder of
                                    the bare shape, or a folder git takes for one by links or a commondir */
} WpeGitEntry;

typedef struct WpeGitScan {
 WpeGitEntry *v;
 size_t n, cap;
 int partial;                    /* the walk could not look at everything (a count bound, a folder on
                                    another device, a path too long, an entry count): repositories
                                    there are not known, and git work is refused */
 size_t folders;                 /* folders visited */
 int wide;                       /* set by wpe_git_walk_begin only: git folders of the bare shape are entered
                                    too, any folder git itself takes for a git folder is an entry, and so is a
                                    .git file that could not be read (its gitdir is "") */
 char *shut;                     /* a wide walk: a folder git can be run below and that could not be listed, or NULL */
 int record_dirs;                /* set by wpe_git_scan_recording only: the folders visited are kept in @dirs */
 char **dirs;                    /* the folders visited (real paths), when asked for */
 size_t ndirs, dcap;
 dev_t *git_dev;                 /* device numbers of git folders found */
 ino_t *git_ino;                 /* inode numbers of git folders found */
 size_t ngit;                    /* number of git_dev/git_ino entries used */
 size_t gcap;                    /* capacity of git_dev/git_ino arrays */
} WpeGitScan;

/* The folders a walk still has to look at, on the heap: the depth of a walk
   is the disk's, never the stack's.  The scan and the watch's walks inside a
   git folder both use it. */
typedef struct { char **v; size_t n, cap; } WpeGitDirStack;
int  wpe_git_dirs_push(WpeGitDirStack *p, const char *dir);   /* 0, or -1 out of memory */
void wpe_git_dirs_free(WpeGitDirStack *p);                    /* frees what is left too */

/* Was @path one of the folders a scan with record_dirs visited? */
int wpe_git_scan_saw_dir(const WpeGitScan *s, const char *path);

/* Find every entry of the workspace @root and the one it belongs to above it.
   0, or -1 out of memory (a bound hit is @s->partial, not an error). */
int  wpe_git_scan(const char *root, WpeGitScan *s);
/* Only the entry the workspace itself belongs to, its own or the one above it: no folder below is looked at, so
   it costs the same in a project of any size. */
int  wpe_git_scan_own(const char *root, WpeGitScan *s);
/* The same, and the folders the walk visited are kept in @s->dirs, for a watch
   that must know which folders were there at the start.  @s need not be
   initialised by either: every scan starts from a cleared struct. */
int  wpe_git_scan_recording(const char *root, WpeGitScan *s);
void wpe_git_scan_free(WpeGitScan *s);

/* A look for new repositories made in parts, so that the user can type while it goes on in a large project
   or over a slow network.  It finds what wpe_git_scan finds below @root (not the entry above it), and what
   that one leaves out: see WpeGitScan.wide.  The walk that consults the latest scan keeps the one it had. */
typedef struct WpeGitWalk {
 WpeGitScan found;               /* the entries, whole once wpe_git_walk_on answers 0 */
 WpeGitDirStack todo;            /* the folders still to look at */
 dev_t dev;                      /* the device of the root */
} WpeGitWalk;
int  wpe_git_walk_begin(WpeGitWalk *k, const char *root);     /* 0, or -1: @root is no folder, or out of memory */
/* Go on for @ms milliseconds (0: to the end), at least one folder: 1 when more is left, 0 when it is done,
   -1 out of memory. */
int  wpe_git_walk_on(WpeGitWalk *k, long ms);
void wpe_git_walk_free(WpeGitWalk *k);

/**
 * wpe_git_follow - Where git goes from @entry: a .git folder or file, a link to either, or a git folder itself.
 * @gitdir: receives the git folder, and @common the folder it takes its settings and hooks from (the one its
 * commondir names, or itself); WPE_PATH_SIZE bytes each, real paths, "" when not known.
 * Return: 1; 0 when git finds no folder there; -1 when a file on the way is there and could not be read: the
 * .git file while @gitdir is "", else the commondir.
 *
 * What the user gets: one rule for every place, git's own, so a repository that is led elsewhere in a way the
 * editor does not know is said as not read and never passed over.
 */
int wpe_git_follow(const char *entry, char *gitdir, char *common);

/** wpe_git_is_repo_of - Is @common the repository whose settings a git started in the folder @dir (a real path)
 *  takes: the first .git from @dir upward?  What the user gets: a yes for "here" is no yes for another
 *  repository that lies in the workspace too.  Return: 1, or 0, also when that cannot be read. */
int wpe_git_is_repo_of(const char *dir, const char *common);

/* Is @gitdir one of the folders the repository @common keeps for its linked worktrees? */
int  wpe_git_is_worktree_of(const char *gitdir, const char *common);

/* The names inside a git folder that git runs or finds something to run
   through, which a command with git work may not change: NULL-terminated. */
const char *const *wpe_git_readonly_names(void);

/* The read-only names that git takes empty as it takes them absent, so they can be made and held before a
   command that could otherwise create them: folders (not for a linked worktree's own folder) and files (@linked:
   for such a folder).  NULL-terminated. */
const char *const *wpe_git_holdable_folders(void);
const char *const *wpe_git_holdable_files(int linked);

/* All the names a git folder keeps its data under (the read-only names, HEAD,
   objects, refs, logs, index, packed-refs): for a git folder that is the
   workspace's own root, where one bind over the whole folder would make the
   workspace unwritable, so each name is shown read-only instead. */
const char *const *wpe_git_data_names(void);

/* The folders at the top of a shared git folder that a commit in a linked worktree writes: the
   history, nothing git runs or takes a setting from. */
const char *const *wpe_git_history_names(void);
#define WPE_GIT_REFTABLE "reftable"      /* where the refs are tables: also in a worktree's own folder */

/* What a config names (an include, a hooks folder, a filter, an alias) is git's
   to say, and the review asks git (we_gitfacts.h).  The one look here,
   wpe_git_runs_programs, only words a warning and follows nothing. */

/* The path of the file by which the git folder @gitdir would take its settings and hooks from another one.
   0, or -1 when it does not fit. */
int wpe_git_commondir_path(const char *gitdir, char *out, size_t n);

/* The path of the settings of the git folder @common.  0, or -1 when it does not fit. */
int wpe_git_config_path(const char *common, char *out, size_t n);

/* Do the settings of the git folder @gitdir name a work tree, so that a git run beside it would change files somewhere
   else?  1 also when they cannot be read. */
int wpe_git_names_work_tree(const char *gitdir);

/** wpe_git_setting_is_plain - Is the setting @key ("remote.url": no name between, lower case) with @value one
 *  git or everyday work writes, naming no program? */
int wpe_git_setting_is_plain(const char *key, const char *value);

/**
 * wpe_git_runs_programs - Could the user's git run a program this repository brought with it?
 * @common: the folder that holds its config and hooks; @gitdir: its git folder; @what: receives the first such
 * thing ("hooks/pre-commit", "config core.fsmonitor").
 * Return: 1 when it could, else 0.
 *
 * What the user gets: a repository that appeared during a session is named before he runs git in it.  Any
 * setting that is not one of those git and everyday work write is taken for one that could name a program.
 */
int wpe_git_runs_programs(const char *common, const char *gitdir, char *what, size_t n);

/* Every such thing of a repository: @fn hears its name and its content (a setting's line, what tells a hook's
   file from another); a nonzero answer ends the walk and is returned. */
typedef int (*WpeGitProgramFn)(const char *what, const char *content, void *data);
int wpe_git_programs(const char *common, const char *gitdir, WpeGitProgramFn fn, void *data);
/* The same for the settings of a repository given as @text, the whole of its config file. */
int wpe_git_programs_of_settings(const char *text, WpeGitProgramFn fn, void *data);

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
int wpe_git_scan_is_git_folder(dev_t dev, ino_t ino);

/* Has @dir the shape git takes for a git folder (HEAD, objects/, refs/), whatever its name is? */
int wpe_git_has_shape(const char *dir);

/**
 * wpe_git_claims - Does the repository itself say that @top is a checkout of it?
 * @top: the folder that holds the .git entry; @gitdir, @common: the folders that entry leads to.
 * Return: 1 for the folder's own .git, for a linked worktree whose folder names @top back, and for a
 * submodule of a repository that holds @top; 0 otherwise.
 *
 * What the user gets: a .git file that came with a project, or that a program wrote into it, cannot
 * make the editor open another repository of theirs, or any other folder, to a command.
 */
int wpe_git_claims(const char *top, const char *gitdir, const char *common);

/* The path of the folder @top's own git entry, whether it is there or not.  0, or -1 when it does not fit. */
int wpe_git_entry_path(const char *top, char *out, size_t n);

/** wpe_git_silent_folder - Does a folder of the repository of the work tree @top not answer?
 *
 * The folders are the one its .git entry names (a linked worktree, a submodule) and the one that folder
 * shares its objects in; they are asked by their names, before anything looks into them.
 * What the user gets: git is not started where it would sleep for a repository on a dead mount.
 * @out: receives the folder that does not answer.  Return: 1 when one does not, 0 otherwise.
 */
int wpe_git_silent_folder(const char *top, char *out, size_t n);

#endif /* WE_GITSCAN_H */
