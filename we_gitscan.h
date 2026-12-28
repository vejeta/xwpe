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
} WpeGitEntry;

typedef struct WpeGitScan {
 WpeGitEntry *v;
 size_t n, cap;
 int partial;                    /* the walk could not look at everything (a count bound, a folder on
                                    another device, a path too long, an entry count): repositories
                                    there are not known, and git work is refused */
 size_t folders;                 /* folders visited */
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
/* The same, and the folders the walk visited are kept in @s->dirs, for a watch
   that must know which folders were there at the start.  @s need not be
   initialised by either: every scan starts from a cleared struct. */
int  wpe_git_scan_recording(const char *root, WpeGitScan *s);
/* The same as wpe_git_scan for a look made while other work goes on: the walk that consults the latest scan
   keeps the one it had. */
int  wpe_git_scan_aside(const char *root, WpeGitScan *s);
void wpe_git_scan_free(WpeGitScan *s);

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

/* What a config names (an include, a hooks folder, a filter, an alias) is git's
   to say, and the review asks git (we_gitfacts.h).  The one look here,
   wpe_git_runs_programs, only words a warning and follows nothing. */

/* The path of the file by which the git folder @gitdir would take its settings and hooks from another one.
   0, or -1 when it does not fit. */
int wpe_git_commondir_path(const char *gitdir, char *out, size_t n);

/* Is @dir the folder a repository keeps for a linked worktree of its own? */
int wpe_git_is_worktree_folder(const char *dir);

/* The path of the settings of the git folder @common.  0, or -1 when it does not fit. */
int wpe_git_config_path(const char *common, char *out, size_t n);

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

#endif /* WE_GITSCAN_H */
