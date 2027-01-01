/* we_gitwatch.c -- what a command left in git's own places.  See we_gitwatch.h. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "we_ai_ownnames.h"
#include "we_ai_path.h"
#include "we_fmt.h"
#include "we_gitscan.h"
#include "we_githolder.h"
#include "we_gitwatch.h"
#include "we_journal.h"
#include "we_child.h"
#include "we_path.h"
#include "we_platform.h"
#include "we_read.h"
#include "we_runhash.h"
#include "we_write.h"

/* git's own names the watch looks at: this file and we_gitscan.c are the only
   ones that spell them. */
#define GW_HEAD        "HEAD"
#define GW_PACKED      "packed-refs"
#define GW_ALTERNATES  "objects/info/alternates"
#define GW_SHALLOW     "shallow"
#define GW_LOCK_END        ".lock"
#define GW_STALE_LOCK_WHY  "a lock file left by a git that is gone, which would stop the next git there"
#define GW_LOCK_WAY_OUT    "If no git is running there, remove that file."
#define GW_REFS        "refs"
#define GW_OBJECTS     "objects"
#define GW_SUB_OTHER   0           /* what a subtree of a git folder is looked at for: links, pipes, second names */
#define GW_SUB_OBJECTS 1           /* objects: links and pipes only (packs share names legitimately) */
#define GW_SUB_REFS    2           /* refs: and symbolic refs that point away from heads, tags and remotes */
#define GW_COPY_MAX    (8 * 1024 * 1024)
#define GW_NAME_MAX    WPE_NAME_SIZE
#define GW_WALK_ENTRIES 1000000    /* names looked at inside one git folder's subtree; the only bound, there is no depth limit */
#define GW_HOLD_COPY   (1024 * 1024)
#define GW_LINE_MAX    (WPE_PATH_SIZE + 160)
#define GW_ANCHOR_MAX  16          /* folders held open: the workspace and git folders outside it */
#define GW_GITFOLDERS  60          /* git folders compared */
#define GW_SESSION_MAX 64          /* things set aside in place that are remembered */
#define GW_IN_PLACE    WPE_OWN_FMT_HELD
#define GW_RESTORE_TAG ".xwpe-restore"
#define GW_READ_WHAT_INDEX   "git index"

/* The kinds of thing a name in a git folder is: f, d, l or o (pipe, socket, device). */
typedef struct { const char *name; char type; int prefix; int suffix; } GwTable;

/* What git itself writes at the top of a git folder, by name and kind.  A new
   name that is not here, or is here as another kind, is not git's. */
static const GwTable gw_table[] = {
 { "index", 'f', 0, 0 }, { "HEAD", 'f', 0, 0 }, { "ORIG_HEAD", 'f', 0, 0 }, { "FETCH_HEAD", 'f', 0, 0 },
 { "COMMIT_EDITMSG", 'f', 0, 0 }, { "SQUASH_MSG", 'f', 0, 0 }, { "TAG_EDITMSG", 'f', 0, 0 },
 { "CHERRY_PICK_HEAD", 'f', 0, 0 }, { "REVERT_HEAD", 'f', 0, 0 }, { "REBASE_HEAD", 'f', 0, 0 },
 { "AUTO_MERGE", 'f', 0, 0 }, { "packed-refs", 'f', 0, 0 }, { "shallow", 'f', 0, 0 },
 { "gc.pid", 'f', 0, 0 }, { "gc.log", 'f', 0, 0 }, { "MERGE_", 'f', 1, 0 }, { "BISECT_", 'f', 1, 0 },
 { "NOTES_MERGE_", 'f', 1, 0 }, { "sharedindex.", 'f', 1, 0 }, { ".lock", 'f', 0, 1 },
 { "logs", 'd', 0, 0 }, { "rebase-merge", 'd', 0, 0 }, { "rebase-apply", 'd', 0, 0 },
 { "sequencer", 'd', 0, 0 }, { "rr-cache", 'd', 0, 0 }, { "lfs", 'd', 0, 0 },
 { "refs", 'd', 0, 0 }, { "objects", 'd', 0, 0 }, { NULL, 0, 0, 0 }
};

static const char *const gw_subtrees[] = { "logs", "refs", "objects", "rebase-merge", "rebase-apply",
                                           "sequencer", "rr-cache", "lfs", NULL };
#define GW_STATE_FOLDERS 3
#define GW_STATE_TODOS   2
#define GW_STATE_FILES   7
#define GW_STATE_OPTS    5      /* the index of the sequencer's options file */
#define GW_STATE_UPDREFS 6      /* the index of the rebase's list of branches to move */
static const char *const gw_state_folders[GW_STATE_FOLDERS] = { "rebase-merge", "rebase-apply", "sequencer" };
/* the first GW_STATE_TODOS are lists of commands, GW_STATE_OPTS is a config
   of switches, GW_STATE_UPDREFS the branches a rebase moves at its end, the
   rest change how git merges or signs */
static const char *const gw_state_files[GW_STATE_FILES] = { "git-rebase-todo", "todo", "strategy",
                                                            "strategy_opts", "gpg_sign_opt", "opts",
                                                            "update-refs" };
/* The keys of the sequencer's options file that are plain switches: none of
   them names a program.  A key not here (strategy, strategy-option, gpg-sign,
   any other) that a command added is not git's to run for the user. */
static const char *const gw_opts_plain[] = { "no-commit", "edit", "signoff", "record-origin", "allow-ff",
                                             "mainline", "allow-empty", "allow-empty-message",
                                             "keep-redundant-commits", "rerere-autoupdate", "allow-rerere-auto",
                                             "no-rerere-autoupdate", "ff", "default-msg-cleanup",
                                             "explicit-cleanup", "reschedule-failed-exec", NULL };
/* The words of a todo list that run no program. */
static const char *const gw_todo_plain[] = { "pick", "p", "reword", "r", "edit", "e", "squash", "s", "fixup", "f",
                                             "drop", "d", "label", "l", "reset", "t", "merge", "m", "break", "b",
                                             "update-ref", "u", "noop", "revert", NULL };
static const char *const gw_known_refs[] = { "refs/heads/", "refs/tags/", "refs/remotes/", "refs/stash", NULL };
static const char *const gw_known_ref_dirs[] = { "heads", "tags", "remotes", "stash", NULL };

typedef struct { char name[GW_NAME_MAX]; char type; dev_t dev; ino_t ino; nlink_t nlink; } GwName;
typedef struct { char *text; size_t len; int big; } GwBytes;
typedef struct { dev_t dev; ino_t ino; } GwId;

/* A folder the watch holds open from the start: every move it makes is below one. */
typedef struct { char path[WPE_PATH_SIZE]; int fd; dev_t dev; ino_t ino; } GwAnchor;

typedef struct {
 WpeGitEntry e;
 mode_t mode;
 dev_t dev;
 ino_t ino;
 int old_fd1;        /* a hosted session: the .git folder held open, plus one; 0 when not held */
} GwSnap;

/* Files of the project that the user's git runs or reads (a hooks folder of core.hooksPath, an included file):
   the places git named, and what each file of them was when the assistant's last turn ended. */
#define GW_RUN_PLACES 256     /* places of the session the editor runs in */
#define GW_RUN_FILES  600     /* files followed in all of them */
#define GW_RUN_KEY    (WPE_RUNHASH_HEX + 1)   /* "x" or "-" (may be run or not), then the digest; "" for no file */

typedef struct {
 char *path;
 char *end;                 /* where it really was at the last look, links followed; NULL when nothing was there */
 WpeSeen seen;              /* the file at the last look that found it as he knows it */
 WpeSeen after;             /* the file when the turn ended, while @owed */
 int owed;                  /* the turn changed it, and its text of then is not read yet */
 unsigned noted;            /* the turn after which it was last found there */
 unsigned named;            /* the turn after which it was last named */
 char was[GW_RUN_KEY];      /* as he knows it */
 char pending[GW_RUN_KEY];  /* a difference one look has seen: the next one has to agree */
} GwRunFile;

/* How the index of a git folder was read at the start. */
#define GW_INDEX_NONE    0   /* there was none */
#define GW_INDEX_WALKED  1   /* the watch read it itself */
#define GW_INDEX_BY_GIT  2   /* the watch cannot (split, SHA-256): the editor's git listed its marks */
#define GW_INDEX_UNREAD  3   /* it is there and neither could read it: its marks are unknown */

/* A file of git's data at the start: the hash of its path, and the file it was. */
typedef struct { unsigned long long hash; ino_t ino; } GwFile;

/* A git folder a flagged command may write, as it was at the start. */
typedef struct {
 char path[WPE_PATH_SIZE];
 int anchor;
 dev_t dev;
 ino_t ino;
 GwName *top;  size_t ntop;                          /* its names, with kinds and identities */
 GwName *refs; size_t nrefs;                         /* the names directly below refs/ */
 GwBytes head, packed, alternates, shallow;          /* byte copies, text NULL when absent */
 int index_ok, had_untr, had_fsmn;                   /* GW_INDEX_*: how the index was read; it carried the untracked cache, the monitor's record */
 unsigned long long *marks; size_t nmarks;           /* paths marked assume-unchanged or skip-worktree at the start, by hash */
 char *fresh; size_t fresh_len, nfresh;              /* marks found at the end in an index git reads: their paths, NUL-separated, and how many */
 GwBytes state[GW_STATE_FOLDERS][GW_STATE_FILES];    /* the todo and strategy files of a rebase in progress */
 GwFile *files; size_t nfiles, filecap;               /* every file by name and inode: which names are new */
 int incomplete;                                      /* the snapshot of the files stopped at a bound: second names are not checked */
} GwDir;


struct WpeGitWatch {
 char root[WPE_PATH_SIZE], home[WPE_PATH_SIZE], held_base[WPE_PATH_SIZE], held_dir[WPE_PATH_SIZE];
 int with_git, heldfd, seq, nheld, partial;
 int hosted;                                  /* a session of a hosted engine or own command: nothing in git is taken back */
 WpeGitDirStack places, mains, bares;         /* hosted: the folders written beside the workspace; git folders that had
                                                 no commondir; bare ones that held no .git of their own */
 WpeGitDirStack progs;                        /* hosted: what git could run in the mains, at the start or said since */
 WpeGitDirStack made;                         /* hosted: the empty names made for the session, by it or by one that
                                                 went on when it began: path, a slash, the numbers of the look */
 char record[WPE_PATH_SIZE];                  /* the file of its journal, "" before it is written */
 WpeGitDirStack stuck, named;                 /* hosted: what was said once already: a thing that could not be moved
                                                 or held; a new repository */
 WpeGitDirStack told;                         /* hosted: what each line named, once for each line (gw_host_may_tell) */
 long long scan_due_ms;                       /* hosted: when the next look for new repositories may be made */
 WpeGitWalk walk;                             /* hosted: that look, made in parts while the session goes on */
 size_t walk_next;                            /* the folder it takes next: 0 the workspace, then the @places */
 int walking;                                 /* a look has begun and has more to do */
 int short_said;                              /* the user was told that not every folder was looked at */
 int began;                                   /* it watches a command of this editor (not one read back from a journal) */
 time_t started;
 int dies;                                    /* the command cannot outlive the editor */
 int sign_asked, sign;                        /* from a journal: WPE_GIT_SIGN_* of the ended editor, once asked for */
 WpeSeenMoment sign_at;                       /* and its moment */
 unsigned long long owner_pid;                /* from a journal: the editor that wrote it; 0 while the watch is its own */
 WpeGitScan scan;
 GwSnap *snaps;  size_t nsnaps;
 GwDir *dirs;    size_t ndirs;
 GwAnchor anchors[GW_ANCHOR_MAX];  size_t nanchors;     /* [0] is the workspace */
 WpeGitSayFn say;
 void *say_data;
 GwRunFile *run; size_t nrun;                 /* hosted: the files of the places git runs or reads */
 unsigned run_done[GW_RUN_PLACES];            /* the turn after which each place's files were taken; 0 never */
 WpeGitDirStack run_silent;                   /* the mounts that gave no answer since the last turn: not asked again */
 size_t run_next;                             /* the place the next part of the look takes */
 long long run_until;                         /* when this part of the look has to end; 0: it reads everything */
 int run_reads;                               /* the files whose text this part has read */
 int run_short_said;                          /* the user was told that not every file is followed */
 WpeGitSayFn hear; void *hear_data;           /* who heard the last look, for a line said between two */
 int said;                                    /* the lines said since the last look ended */
 unsigned run_more;                           /* the changes that had no line of their own, not said yet */
 int run_more_said;                           /* their number was said while the session went on */
 WpeGitDirStack links;                        /* hosted: the links in the mains at the start (gw_link_mark), sorted */
 int links_known;                             /* that list is whole: a link that is not in it came since */
 WpeGitDirStack link_todo;                    /* hosted: the folders the look for new links has still to read */
 size_t link_main, link_seen;                 /* the main it takes next; the names it has read */
 long long link_due_ms;                       /* when the next one may begin */
 int link_going, link_missed, link_short;     /* one has begun; it did not see everything; that was said */
 int links_taken;                             /* the links set aside in this session */
 int links_dropped;                           /* those of them that were removed, not kept */
 char *link_found;                            /* the link found in a repository that is new, while it is named */
 WpeGitWatch *next_hosted;
};

/* What was set aside in place because the held folder is on another disk:
   kept for the session, so a later command cannot put it back unseen. */
static GwId gw_session[GW_SESSION_MAX];
static size_t gw_nsession;
static WpeGitWatch *gw_hosted;           /* the watches of the hosted sessions that go on */
static int gw_inplace_seq;

/* ---- small helpers -------------------------------------------------------- */

/** gw_type_of - The kind of thing a mode names: f, d, l or o (pipe, socket, device). */
static char gw_type_of(mode_t m)
{
 if (S_ISREG(m)) return 'f';
 if (S_ISDIR(m)) return 'd';
 if (S_ISLNK(m)) return 'l';
 return 'o';
}

/** gw_tell - Say one line of the watch. */
static void gw_tell(WpeGitWatch *w, const char *line)
{
 if (!w->say)
  return;
 w->say(line, w->say_data);
 w->said++;
}

/** gw_one_line - Show the control bytes of a name as "?": a line break in one would begin a line of its own. */
static void gw_one_line(char *line)
{
 for (; *line; line++)
  if ((unsigned char)*line < ' ' || *line == 0x7f)
   *line = '?';
}

/** gw_tellf - Say one line made of a format and the words it names (a path, a reason). */
static void gw_tellf(WpeGitWatch *w, const char *fmt, ...) WPE_FMT_PRINTF(2, 3);
static void gw_tellf(WpeGitWatch *w, const char *fmt, ...)
{
 char line[GW_LINE_MAX + WPE_PATH_SIZE];
 va_list ap;

 va_start(ap, fmt);
 if (wpe_fmt_vshown(line, sizeof line, fmt, ap) == WPE_FMT_OK) {
  gw_one_line(line);
  gw_tell(w, line);
 }
 va_end(ap);
}

/**
 * gw_slurp - The bytes of a regular file, not through a link.
 * @path: the file; @into: receives the bytes (text NULL when absent or not
 * regular; big set when it is regular but too large to keep).
 */
static void gw_slurp(const char *path, GwBytes *into)
{
 struct stat st;
 char *buf;
 ssize_t got;
 int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);

 memset(into, 0, sizeof *into);
 if (fd < 0)
  return;
 if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
  close(fd);
  return;
 }
 if (st.st_size > GW_COPY_MAX) {
  into->big = 1;
  close(fd);
  return;
 }
 buf = malloc((size_t)st.st_size + 1);
 got = buf ? read(fd, buf, (size_t)st.st_size) : -1;
 close(fd);
 if (got < 0) {
  free(buf);
  return;
 }
 buf[got] = '\0';
 into->text = buf;
 into->len = (size_t)got;
}

/** gw_bytes_same - Are two byte copies the same file (both absent counts)? */
static int gw_bytes_same(const GwBytes *a, const GwBytes *b)
{
 if (!a->text || !b->text)
  return a->text == b->text;
 return a->len == b->len && memcmp(a->text, b->text, a->len) == 0;
}

/** gw_names - The names directly in a folder with their kinds; 0 when it cannot be read. */
static int gw_names(const char *dir, GwName **out, size_t *n)
{
 struct dirent *e;
 DIR *d = opendir(dir);
 size_t cap = 0;
 char path[WPE_PATH_SIZE];
 struct stat st;

 *out = NULL;
 *n = 0;
 if (!d)
  return 0;
 while ((e = readdir(d)) != NULL) {
  GwName *at;

  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
   continue;
  if (strlen(e->d_name) >= GW_NAME_MAX || wpe_path_join(path, sizeof path, dir, e->d_name) != 0 ||
      lstat(path, &st) != 0)
   continue;
  if (*n == cap) {
   GwName *bigger = realloc(*out, (cap ? cap * 2 : 16) * sizeof **out);

   if (!bigger)
    break;
   *out = bigger;
   cap = cap ? cap * 2 : 16;
  }
  at = &(*out)[*n];
  memset(at, 0, sizeof *at);
  memcpy(at->name, e->d_name, strlen(e->d_name));
  at->type = gw_type_of(st.st_mode);
  at->dev = st.st_dev;
  at->ino = st.st_ino;
  at->nlink = st.st_nlink;
  (*n)++;
 }
 closedir(d);
 return 1;
}

/** gw_find_name - The entry called @name in a list, or NULL. */
static const GwName *gw_find_name(const GwName *v, size_t n, const char *name)
{
 size_t i;

 for (i = 0; i < n; i++)
  if (strcmp(v[i].name, name) == 0)
   return &v[i];
 return NULL;
}

/** gw_in_list - Is @name one of the NULL-terminated @list? */
static int gw_in_list(const char *const *list, const char *name)
{
 int i;

 for (i = 0; list[i]; i++)
  if (strcmp(list[i], name) == 0)
   return 1;
 return 0;
}

/** gw_starts_with_any - Does @name begin with one of the NULL-terminated @list? */
static int gw_starts_with_any(const char *const *list, const char *name)
{
 int i;

 for (i = 0; list[i]; i++)
  if (strncmp(name, list[i], strlen(list[i])) == 0)
   return 1;
 return 0;
}

/** gw_table_allows - Does git itself write a name of this kind at the top of its folder? */
static int gw_table_allows(const char *name, char type)
{
 int i;

 for (i = 0; gw_table[i].name; i++) {
  size_t n = strlen(gw_table[i].name), len = strlen(name);

  if (gw_table[i].type != type)
   continue;
  if (gw_table[i].suffix ? (len >= n && strcmp(name + len - n, gw_table[i].name) == 0)
                         : gw_table[i].prefix ? strncmp(name, gw_table[i].name, n) == 0
                                              : strcmp(name, gw_table[i].name) == 0)
   return 1;
 }
 return 0;
}

/** wpe_gitwatch_writes_name - See we_gitwatch.h. */
int wpe_gitwatch_writes_name(const char *name)
{
 return gw_table_allows(name, 'f') || gw_table_allows(name, 'd');
}

/** gw_id_in - Is the identity (@dev, @ino) in the list? */
static int gw_id_in(const GwId *v, size_t n, dev_t dev, ino_t ino)
{
 size_t i;

 for (i = 0; i < n; i++)
  if (v[i].dev == dev && v[i].ino == ino)
   return 1;
 return 0;
}

/** gw_path_hash - A number for a path (FNV-1a): enough to tell a name that was there from a new one. */
static unsigned long long gw_path_hash(const char *path)
{
 unsigned long long h = 1469598103934665603ULL;

 for (; *path; path++)
  h = (h ^ (unsigned char)*path) * 1099511628211ULL;
 return h;
}

/** gw_dir_note_file - Remember a file of git's data as it is at the start: its name and which file it is. */
static void gw_dir_note_file(GwDir *d, const char *path, ino_t ino)
{
 if (d->nfiles == d->filecap) {
  size_t room = d->filecap ? d->filecap * 2 : 64;
  GwFile *bigger = realloc(d->files, room * sizeof *d->files);

  if (!bigger)
   return;
  d->files = bigger;
  d->filecap = room;
 }
 d->files[d->nfiles].hash = gw_path_hash(path);
 d->files[d->nfiles].ino = ino;
 d->nfiles++;
}

/** gw_dir_knows_file - Was a file with this name and this identity there at the start? */
static int gw_dir_knows_file(const GwDir *d, const char *path, ino_t ino)
{
 unsigned long long h = gw_path_hash(path);
 size_t i;

 for (i = 0; i < d->nfiles; i++)
  if (d->files[i].hash == h && d->files[i].ino == ino)
   return 1;
 return 0;
}

/* ---- opening below a folder held open, one component at a time ------------------ */

/**
 * gw_anchor_of - The folder held open that contains @abs.
 * Return: its index (the longest match), or -1 when none contains it.
 */
static int gw_anchor_of(const WpeGitWatch *w, const char *abs)
{
 size_t i, best_len = 0;
 int best = -1;

 for (i = 0; i < w->nanchors; i++) {
  size_t rl = strlen(w->anchors[i].path);

  if (strncmp(abs, w->anchors[i].path, rl) == 0 && abs[rl] == '/' && rl >= best_len) {
   best = (int)i;
   best_len = rl;
  }
 }
 return best;
}

/** gw_anchor_add - Hold a folder open from the start; its index, or -1 (too many, not a folder). */
static int gw_anchor_add(WpeGitWatch *w, const char *path)
{
 GwAnchor *a;
 struct stat st;
 size_t i;

 for (i = 0; i < w->nanchors; i++)
  if (strcmp(w->anchors[i].path, path) == 0)
   return (int)i;
 if (w->nanchors >= GW_ANCHOR_MAX)
  return -1;
 a = &w->anchors[w->nanchors];
 a->fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
 if (a->fd < 0)
  return -1;
 if (fstat(a->fd, &st) != 0 || wpe_path_copy(a->path, sizeof a->path, path) != 0) {
  close(a->fd);
  return -1;
 }
 a->dev = st.st_dev;
 a->ino = st.st_ino;
 return (int)w->nanchors++;
}

/** gw_anchor_ok - Does the name of a held folder still lead to the folder the watch holds? */
static int gw_anchor_ok(const WpeGitWatch *w, int i)
{
 struct stat held, named;

 return i >= 0 && fstat(w->anchors[i].fd, &held) == 0 && lstat(w->anchors[i].path, &named) == 0 &&
        S_ISDIR(named.st_mode) && held.st_ino == named.st_ino && held.st_dev == named.st_dev;
}

/**
 * gw_open_below - Open a folder below a held folder without following a link.
 * @w: the watch; @anchor: the held folder; @rel: the folder's path from it, no
 * "." or ".." component; @out: receives the descriptor.
 * Return: 0, or -1 (a component is a link, a file, or not there).
 */
static int gw_open_below(const WpeGitWatch *w, int anchor, const char *rel, int *out)
{
 char copy[WPE_PATH_SIZE], *save = NULL, *comp;
 int cur = dup(w->anchors[anchor].fd), next;

 if (cur < 0 || wpe_path_copy(copy, sizeof copy, rel) != 0) {
  if (cur >= 0)
   close(cur);
  return -1;
 }
 for (comp = strtok_r(copy, "/", &save); comp; comp = strtok_r(NULL, "/", &save)) {
  if (strcmp(comp, ".") == 0 || strcmp(comp, "..") == 0) {
   close(cur);
   return -1;
  }
  next = openat(cur, comp, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
  close(cur);
  if (next < 0)
   return -1;
  cur = next;
 }
 *out = cur;
 return 0;
}

/**
 * gw_split - Split an absolute path below a held folder into its folder and its name.
 * @anchor: the held folder; @parent receives the folder relative to it ("" when
 * it is the held folder itself), @name the last component.
 */
static int gw_split(const WpeGitWatch *w, int anchor, const char *abs, char *parent, char *name)
{
 size_t rl = strlen(w->anchors[anchor].path);
 const char *rest = abs + rl + 1, *slash = strrchr(rest, '/');

 if (!slash) {
  parent[0] = '\0';
  return wpe_path_copy(name, WPE_PATH_SIZE, rest);
 }
 if ((size_t)(slash - rest) >= WPE_PATH_SIZE)
  return -1;
 memcpy(parent, rest, (size_t)(slash - rest));
 parent[slash - rest] = '\0';
 return wpe_path_copy(name, WPE_PATH_SIZE, slash + 1);
}

/**
 * gw_parent_open - Open the folder that holds @abs, below the held folder that contains it.
 * @parent_fd, @name: receive the descriptor and the last component.
 * Return: 0, or -1 (nothing held contains it, the held folder was replaced, or the way is not plain).
 */
static int gw_parent_open(const WpeGitWatch *w, const char *abs, int *parent_fd, char *name)
{
 char parent[WPE_PATH_SIZE];
 int anchor = gw_anchor_of(w, abs);

 if (anchor < 0 || !gw_anchor_ok(w, anchor) || gw_split(w, anchor, abs, parent, name) != 0)
  return -1;
 return gw_open_below(w, anchor, parent, parent_fd);
}

/* ---- the held-aside folder and its ledger ------------------------------------ */

/** gw_mkdirs - Make @path and its missing parents, private to the user. */
static int gw_mkdirs(const char *path)
{
 char tmp[WPE_PATH_SIZE], *p;

 if (wpe_path_copy(tmp, sizeof tmp, path) != 0)
  return -1;
 for (p = tmp + 1; *p; p++)
  if (*p == '/') {
   *p = '\0';
   if (mkdir(tmp, 0700) != 0 && errno != EEXIST)
    return -1;
   *p = '/';
  }
 return mkdir(tmp, 0700) != 0 && errno != EEXIST ? -1 : 0;
}

/** gw_held_open - Make this run's held folder the first time something is held. */
static int gw_held_open(WpeGitWatch *w)
{
 char name[96];

 if (w->heldfd >= 0)
  return 0;
 if (!w->held_base[0] || gw_mkdirs(w->held_base) != 0)
  return -1;
 if (WPE_FMT_WHOLE(name, "%ld-%ld", (long)w->started, (long)getpid()) != WPE_FMT_OK ||
     wpe_path_join(w->held_dir, sizeof w->held_dir, w->held_base, name) != 0)
  return -1;
 if (mkdir(w->held_dir, 0700) != 0 && errno != EEXIST)
  return -1;
 w->heldfd = open(w->held_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
 return w->heldfd < 0 ? -1 : 0;
}

/** gw_ledger - Record where a held thing came from, and what it was. */
static void gw_ledger(WpeGitWatch *w, const char *held, char type, const char *abs, const char *extra)
{
 char line[GW_LINE_MAX + 3 * WPE_PATH_SIZE], where[3 * WPE_PATH_SIZE], why[3 * WPE_PATH_SIZE];
 char name[3 * WPE_PATH_SIZE];
 const char *what = extra ? extra : "";
 int fd;

 /* A path or a reason with a line break or a tab would forge a record in a
    log the user reads: both go through the journal's word escape. */
 if (wpe_journal_word_put(where, sizeof where, abs, strlen(abs)) == 0 ||
     wpe_journal_word_put(why, sizeof why, what, strlen(what)) == 0 ||
     wpe_journal_word_put(name, sizeof name, held, strlen(held)) == 0)
  return;
 if (gw_held_open(w) != 0)
  return;
 fd = openat(w->heldfd, "ledger", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
 if (fd < 0)
  return;
 if (WPE_FMT_WHOLE(line, "%s\t%c\t%s\t%s\n", name, type, where, why) == WPE_FMT_OK)
  if (write(fd, line, strlen(line)) < 0)
   gw_tell(w, "[AI] the ledger of held git entries could not be written");
 close(fd);
}

/** gw_copy_out - Copy a regular file (bounded) into the held folder when a rename would cross a disk. */
static int gw_copy_out(WpeGitWatch *w, int parentfd, const char *name, const char *held)
{
 char buf[8192];
 ssize_t got;
 size_t total = 0;
 int in = openat(parentfd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK), out;

 if (in < 0)
  return -1;
 out = openat(w->heldfd, held, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
 if (out < 0) {
  close(in);
  return -1;
 }
 while ((got = read(in, buf, sizeof buf)) > 0 && (total += (size_t)got) <= GW_HOLD_COPY)
  if (write(out, buf, (size_t)got) != got)
   break;
 close(in);
 close(out);
 return got == 0 ? 0 : -1;
}

/** gw_session_has - Was this thing set aside in place earlier in the session? */
static int gw_session_has(dev_t dev, ino_t ino)
{
 return gw_id_in(gw_session, gw_nsession, dev, ino);
}

/**
 * gw_hold_in_place - Set a folder aside where it is, under a name git does not look for.
 * @w: the watch; @pfd: its folder; @name: the thing; @st: what it is.
 * The held folder is on another disk, so the thing cannot be moved into it.
 * It is renamed within its own folder to ".xwpe-held.<n>", and its identity is
 * kept for the session: if a later command renames it back, the watch sees the
 * identity and holds it again.
 * Return: 1 when it was renamed; @held receives the new name.
 */
static int gw_hold_in_place(int pfd, const char *name, const struct stat *st, char *held, size_t held_n)
{
 struct stat other;

 do {
  if (wpe_fmt_whole(held, held_n, GW_IN_PLACE, ++gw_inplace_seq) != WPE_FMT_OK)
   return 0;
 } while (fstatat(pfd, held, &other, AT_SYMLINK_NOFOLLOW) == 0);
 if (renameat(pfd, name, pfd, held) != 0)
  return 0;
 if (gw_nsession < GW_SESSION_MAX) {
  gw_session[gw_nsession].dev = st->st_dev;
  gw_session[gw_nsession].ino = st->st_ino;
  gw_nsession++;
 }
 return 1;
}

/**
 * gw_move_aside - Move one thing into the held folder, or beside its place when the disks differ.
 * @held: the name it gets; @in_place: receives 1 when it stayed in its own folder.
 * Return: 1 when it is out of the way.
 */
static int gw_move_aside(WpeGitWatch *w, int pfd, const char *name, const struct stat *st,
                         char *held, size_t held_n, int *in_place)
{
 *in_place = 0;
 if (renameat(pfd, name, w->heldfd, held) == 0)
  return 1;
 if (errno != EXDEV)
  return 0;
 if (S_ISLNK(st->st_mode) || (!S_ISREG(st->st_mode) && !S_ISDIR(st->st_mode)))
  return unlinkat(pfd, name, 0) == 0;
 if (S_ISREG(st->st_mode) && gw_copy_out(w, pfd, name, held) == 0)
  return unlinkat(pfd, name, 0) == 0;
 *in_place = gw_hold_in_place(pfd, name, st, held, held_n);
 return *in_place;
}

/**
 * gw_note_held_name - Tell the owner of the editor's own names about a folder set aside in place.
 * @abs: the thing's old place; @held: the name it was given beside it.
 *
 * What the user gets: the review hides this one name, where the editor put
 * it, and no other name that merely looks like it.
 */
static void gw_note_held_name(const char *abs, const char *held)
{
 char path[WPE_PATH_SIZE];
 const char *slash = strrchr(abs, '/');

 if (!slash || WPE_FMT_WHOLE(path, "%.*s/%s", (int)(slash - abs), abs, held) != WPE_FMT_OK)
  return;
 wpe_own_made(path);
}

/**
 * gw_hold - Set one thing aside: out of its place, into the held folder.
 * @w: the watch; @abs: the thing, an absolute path inside a folder held open;
 * @why: the words the user reads.
 *
 * A rename within one disk when it can; across disks a link is recorded and
 * removed, a small file copied and removed, and a folder or a big file is
 * renamed in place to ".xwpe-held.<n>" and remembered by its identity.  Nothing
 * is followed: the parent is opened below a held folder and the thing is
 * looked at with fstatat and AT_SYMLINK_NOFOLLOW.
 * Return: 1 when it is held (or gone), 0 when it could not be.
 */
static int gw_hold(WpeGitWatch *w, const char *abs, const char *why)
{
 char name[WPE_PATH_SIZE], held[WPE_PATH_SIZE + 16], target[WPE_PATH_SIZE] = "";
 struct stat st;
 int pfd, ok, in_place;

 if (gw_parent_open(w, abs, &pfd, name) != 0) {
  gw_tellf(w, "[AI] %s: %s (it is outside the folders checked or not reachable: not moved)", abs, why);
  return 0;
 }
 if (fstatat(pfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
  close(pfd);
  return 1;
 }
 if (gw_held_open(w) != 0 || WPE_FMT_WHOLE(held, "%d-%s", ++w->seq, name) != WPE_FMT_OK) {
  close(pfd);
  return 0;
 }
 if (S_ISLNK(st.st_mode)) {
  ssize_t n = readlinkat(pfd, name, target, sizeof target - 1);

  target[n > 0 ? n : 0] = '\0';
 }
 ok = gw_move_aside(w, pfd, name, &st, held, sizeof held, &in_place);
 if (ok) {
  gw_ledger(w, held, gw_type_of(st.st_mode), abs, target[0] ? target : why);
  w->nheld++;
  if (in_place)
   gw_note_held_name(abs, held);
  if (in_place)
   gw_tellf(w, "[AI] set aside in place: %s (%s). It is now named .xwpe-held.* beside its place.", abs, why);
  else
   gw_tellf(w, "[AI] set aside: %s (%s). Held in %s.", abs, why, w->held_dir);
 } else {
  gw_tellf(w, "[AI] could not set aside: %s (%s). It is still there.", abs, why);
 }
 close(pfd);
 return ok;
}

/**
 * gw_replace_file - Put bytes into a file below a held folder, in place of what is there.
 * @w: the watch; @abs: the file; @bytes, @len: its content.
 *
 * Written under a name of its own and renamed over the file, so a link or a
 * file with other names at that place is replaced, never written through.  A
 * folder at the place is set aside first.
 * Return: 1 when the file now holds the bytes.
 */
static int gw_replace_file(WpeGitWatch *w, const char *abs, const char *bytes, size_t len)
{
 char name[WPE_PATH_SIZE], tmp[WPE_PATH_SIZE + 16];
 struct stat st;
 int pfd, fd, ok = 0;

 if (gw_parent_open(w, abs, &pfd, name) != 0)
  return 0;
 if (fstatat(pfd, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode)) {
  close(pfd);
  if (!gw_hold(w, abs, "a folder where git keeps a file"))
   return 0;
  if (gw_parent_open(w, abs, &pfd, name) != 0)
   return 0;
 }
 if (WPE_FMT_WHOLE(tmp, "%s" GW_RESTORE_TAG, name) == WPE_FMT_OK) {
  unlinkat(pfd, tmp, 0);
  fd = openat(pfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
  if (fd >= 0) {
   ok = write(fd, bytes, len) == (ssize_t)len;
   close(fd);
   ok = ok && renameat(pfd, tmp, pfd, name) == 0;
   if (!ok)
    unlinkat(pfd, tmp, 0);
  }
 }
 close(pfd);
 return ok;
}

/* ---- the start ---------------------------------------------------------------- */

/**
 * gw_collect_one - Note the files of one folder; push its folders.
 * @d: the git folder; @dir: the folder; @todo: the folders still to look at.
 * Return: 1 when every name was kept, 0 when a name or a path was not (the
 * snapshot of this git folder is then incomplete).
 */
static int gw_collect_one(GwDir *d, const char *dir, WpeGitDirStack *todo, size_t *seen)
{
 GwName *names = NULL;
 char path[WPE_PATH_SIZE];
 size_t i, n = 0;
 int whole = 1;

 gw_names(dir, &names, &n);
 *seen += n;
 for (i = 0; i < n; i++) {
  if (wpe_path_join(path, sizeof path, dir, names[i].name) != 0) {
   whole = 0;
   continue;
  }
  if (names[i].type == 'f')
   gw_dir_note_file(d, path, names[i].ino);
  else if (names[i].type == 'd' && wpe_git_dirs_push(todo, path) != 0)
   whole = 0;
 }
 free(names);
 return whole;
}

/**
 * gw_collect_files - Note, below a subtree, every file by name and identity.
 * No depth limit; the names are counted, and a subtree past GW_WALK_ENTRIES
 * makes the snapshot of its git folder incomplete (d->incomplete), which the
 * end says.
 */
static void gw_collect_files(GwDir *d, const char *top)
{
 WpeGitDirStack todo;
 size_t seen = 0;

 memset(&todo, 0, sizeof todo);
 if (wpe_git_dirs_push(&todo, top) != 0) {
  d->incomplete = 1;
  return;
 }
 while (todo.n > 0 && !d->incomplete) {
  char *dir = todo.v[--todo.n];

  if (!gw_collect_one(d, dir, &todo, &seen) || seen > GW_WALK_ENTRIES)
   d->incomplete = 1;
  free(dir);
 }
 wpe_git_dirs_free(&todo);
}

/* ---- the index: marks that hide changes, and what git caches about the work tree -------- */

#define GW_INDEX_FILE     "index"
#define GW_IDX_SIGNATURE  "DIRC"
#define GW_IDX_HEADER     12      /* signature, version, entry count */
#define GW_IDX_FIXED      62      /* an entry's bytes before its name (versions 2 and 3) */
#define GW_IDX_SUM        20      /* the checksum at the end (SHA-1) */
#define GW_IDX_ASSUME     0x8000  /* flags: git trusts the work tree file is unchanged */
#define GW_IDX_EXTENDED   0x4000  /* flags: a second flags word follows */
#define GW_IDX_SKIP       0x4000  /* second flags word: the file is not checked out and not looked at */
#define GW_IDX_UNTR       "UNTR"  /* extension: the untracked cache, which can hide new files */
#define GW_IDX_FSMN       "FSMN"  /* extension: a file system monitor's record, which can hide changes */
#define GW_IDX_LINK       "link"  /* extension: a split index, whose other entries (and marks) are in a shared file */

/** gw_be32 - A big-endian 32-bit number. */
static unsigned gw_be32(const unsigned char *p)
{
 return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
}

/** gw_sha1 - The SHA-1 of @n bytes, for the checksum that ends an index. */
static void gw_sha1(const unsigned char *data, size_t n, unsigned char out[GW_IDX_SUM])
{
 unsigned h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
 unsigned char block[128];
 size_t done = 0, rest, i;
 unsigned long long bits = (unsigned long long)n * 8;

 for (;;) {
  const unsigned char *chunk;
  size_t blocks = 1;

  if (n - done >= 64) {
   chunk = data + done;
   done += 64;
  } else {
   rest = n - done;
   memset(block, 0, sizeof block);
   memcpy(block, data + done, rest);
   block[rest] = 0x80;
   blocks = rest >= 56 ? 2 : 1;
   for (i = 0; i < 8; i++)
    block[blocks * 64 - 1 - i] = (unsigned char)(bits >> (8 * i));
   chunk = block;
  }
  for (i = 0; i < blocks; i++) {
   unsigned w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
   int t;

   for (t = 0; t < 16; t++)
    w[t] = gw_be32(chunk + i * 64 + (size_t)t * 4);
   for (t = 16; t < 80; t++) {
    unsigned x = w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16];

    w[t] = (x << 1) | (x >> 31);
   }
   for (t = 0; t < 80; t++) {
    unsigned f, k, tmp;

    if (t < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
    else if (t < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
    else if (t < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
    else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
    tmp = ((a << 5) | (a >> 27)) + f + e + k + w[t];
    e = d; d = c; c = (b << 30) | (b >> 2); b = a; a = tmp;
   }
   h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  if (chunk == block)
   break;
 }
 for (i = 0; i < 5; i++) {
  out[i * 4] = (unsigned char)(h[i] >> 24);
  out[i * 4 + 1] = (unsigned char)(h[i] >> 16);
  out[i * 4 + 2] = (unsigned char)(h[i] >> 8);
  out[i * 4 + 3] = (unsigned char)h[i];
 }
}

#define GW_PACK_SIGNATURE "PACK"
#define GW_PACK_HEADER    12      /* signature, version, object count */
#define GW_SHA256_SUM     32      /* the checksum at the end of a pack in a repository of SHA-256 names */

/** gw_ends_in_sha256 - Do the last bytes of @b hold the SHA-256 of those before them? */
static int gw_ends_in_sha256(const unsigned char *b, size_t n)
{
 char want[WPE_RUNHASH_HEX], has[WPE_RUNHASH_HEX];
 size_t i, end;

 if (n < GW_PACK_HEADER + GW_SHA256_SUM) return 0;
 end = n - GW_SHA256_SUM;
 wpe_runhash_sha256_hex(b, end, want);
 for (i = 0; i < GW_SHA256_SUM; i++) (void)wpe_fmt_shown(has + 2 * i, sizeof has - 2 * i, "%02x", b[end + i]);
 return strcmp(want, has) == 0;
}

/** wpe_gitwatch_pack_is_whole - See we_gitwatch.h. */
int wpe_gitwatch_pack_is_whole(const void *bytes, size_t n)
{
 const unsigned char *b = bytes;
 unsigned char sum[GW_IDX_SUM];

 if (n < GW_PACK_HEADER + GW_IDX_SUM || memcmp(b, GW_PACK_SIGNATURE, sizeof GW_PACK_SIGNATURE - 1) != 0) return 0;
 gw_sha1(b, n - GW_IDX_SUM, sum);
 return memcmp(sum, b + n - GW_IDX_SUM, GW_IDX_SUM) == 0 || gw_ends_in_sha256(b, n);
}

/** What the index walk tells for each entry: where its flags are, what they say, and its path's hash. */
typedef void (*GwIdxEntryFn)(size_t flags_at, size_t ext_at, unsigned flags, unsigned ext, unsigned long long hash,
                             void *ctx);

/**
 * gw_idx_entry - Read one entry of an index and say where the next starts.
 * @b, @n: the index bytes and size without its checksum; @pos: the entry;
 * @version: 2, 3 or 4; @prev: the previous path (version 4 keeps only the part that changed).
 * Return: the next position, or 0 when the entry does not parse.
 */
static size_t gw_idx_entry(const unsigned char *b, size_t n, size_t pos, unsigned version, char *prev, size_t prevn,
                           GwIdxEntryFn fn, void *ctx)
{
 unsigned flags, ext = 0;
 size_t hdr = GW_IDX_FIXED, p, len;
 long ext_at = -1;
 char path[WPE_PATH_SIZE];

 if (pos + GW_IDX_FIXED > n)
  return 0;
 flags = (unsigned)(b[pos + 60] << 8) | b[pos + 61];
 if (version >= 3 && (flags & GW_IDX_EXTENDED)) {
  if (pos + GW_IDX_FIXED + 2 > n)
   return 0;
  ext = (unsigned)(b[pos + 62] << 8) | b[pos + 63];
  ext_at = (long)pos + 62;
  hdr += 2;
 }
 p = pos + hdr;
 if (version == 4) {
  size_t strip = 0, keep;
  unsigned c;

  if (p >= n)
   return 0;
  c = b[p++];
  strip = c & 127;
  while (c & 128) {
   if (p >= n || strip > (SIZE_MAX >> 8))
    return 0;
   strip += 1;
   c = b[p++];
   strip = (strip << 7) + (c & 127);
  }
  len = strnlen((const char *)b + p, n - p);
  if (p + len >= n || strip > strlen(prev))
   return 0;
  keep = strlen(prev) - strip;
  if (keep + len >= sizeof path || keep >= prevn)
   return 0;
  memcpy(path, prev, keep);
  memcpy(path + keep, b + p, len);
  path[keep + len] = '\0';
  memcpy(prev, path, keep + len + 1);
  p += len + 1;
 } else {
  len = strnlen((const char *)b + p, n - p);
  if (p + len >= n || len >= sizeof path)
   return 0;
  memcpy(path, b + p, len);
  path[len] = '\0';
  p = pos + ((hdr + len + 8) & ~(size_t)7);
  if (p > n)
   return 0;
 }
 if (fn)
  fn(pos + 60, ext_at < 0 ? 0 : (size_t)ext_at, flags, ext, gw_path_hash(path), ctx);
 return p;
}

/**
 * gw_idx_trailer_is_null - Is the index's checksum all zero bytes?
 * @t: the trailer's first GW_IDX_SUM bytes.
 *
 * git accepts a null trailer (index.skipHash, the default under
 * feature.manyFiles), so an index written that way is a whole index and its
 * marks are looked at like any other's.
 */
static int gw_idx_trailer_is_null(const unsigned char *t)
{
 size_t i;

 for (i = 0; i < GW_IDX_SUM; i++)
  if (t[i] != 0)
   return 0;
 return 1;
}

/**
 * gw_idx_walk - Walk an index's entries and its extensions.
 * @b, @n: the whole file; @fn: told of each entry; @untr, @fsmn: set when that extension is there;
 * @ext_start: receives where the extensions begin, and @ext_end where they end (the checksum).
 * Return: 1 when the file is an index of a version this reads, its checksum holds, and it parsed to the end.
 */
static int gw_idx_walk(const unsigned char *b, size_t n, GwIdxEntryFn fn, void *ctx, int *untr, int *fsmn,
                       size_t *ext_start, size_t *ext_end, int *split)
{
 unsigned char sum[GW_IDX_SUM];
 char prev[WPE_PATH_SIZE] = "";
 unsigned version;
 size_t pos = GW_IDX_HEADER, end, i, count;

 *untr = *fsmn = *split = 0;
 if (n < GW_IDX_HEADER + GW_IDX_SUM || memcmp(b, GW_IDX_SIGNATURE, 4) != 0)
  return 0;
 version = gw_be32(b + 4);
 count = gw_be32(b + 8);
 if (version < 2 || version > 4)
  return 0;
 end = n - GW_IDX_SUM;
 gw_sha1(b, end, sum);
 if (memcmp(sum, b + end, GW_IDX_SUM) != 0 && !gw_idx_trailer_is_null(b + end))
  return 0;                                  /* another hash (a SHA-256 repository) or a file that is not whole */
 for (i = 0; i < count; i++) {
  pos = gw_idx_entry(b, end, pos, version, prev, sizeof prev, fn, ctx);
  if (pos == 0)
   return 0;
 }
 *ext_start = pos;
 while (pos + 8 <= end) {
  size_t size = gw_be32(b + pos + 4);

  if (size > end - pos - 8)
   return 0;
  if (memcmp(b + pos, GW_IDX_UNTR, 4) == 0)
   *untr = 1;
  if (memcmp(b + pos, GW_IDX_FSMN, 4) == 0)
   *fsmn = 1;
  if (memcmp(b + pos, GW_IDX_LINK, 4) == 0)
   *split = 1;
  pos += 8 + size;
 }
 if (pos != end)
  return 0;
 *ext_end = end;
 return 1;
}

/** The marks an index walk collects: the hash of each entry that hides a change. */
typedef struct { unsigned long long *v; size_t n, cap; int failed; } GwMarkList;

/** gw_marklist_push - Keep one marked path's hash; a refused growth marks the list failed. */
static void gw_marklist_push(GwMarkList *m, unsigned long long hash)
{
 if (m->n == m->cap) {
  size_t room = m->cap ? m->cap * 2 : 16;
  unsigned long long *bigger = realloc(m->v, room * sizeof *bigger);

  if (!bigger) {
   m->failed = 1;
   return;
  }
  m->v = bigger;
  m->cap = room;
 }
 m->v[m->n++] = hash;
}

/** gw_mark_note - An entry visit: keep the hash of an entry marked assume-unchanged or skip-worktree. */
static void gw_mark_note(size_t flags_at, size_t ext_at, unsigned flags, unsigned ext, unsigned long long hash, void *ctx)
{
 (void)flags_at;
 if (!(flags & GW_IDX_ASSUME) && !(ext_at && (ext & GW_IDX_SKIP)))
  return;
 gw_marklist_push(ctx, hash);
}

/* ---- an index the watch cannot read itself: the editor's git lists its marks ------------------- */

#define GW_LIST_TAG_SKIP  'S'   /* `ls-files -v`: a skip-worktree entry (assume-unchanged and fsmonitor-valid are lowercase) */

static WpeGitIndexFn gw_index_runner;       /* set by the owner of the editor's git; NULL: none */

/** wpe_gitwatch_index_runner_set - See we_gitwatch.h. */
void wpe_gitwatch_index_runner_set(WpeGitIndexFn fn)
{
 gw_index_runner = fn;
}

/** What a listing's reader tells for each marked path. */
typedef void (*GwMarkedPathFn)(const char *path, void *ctx);

/** gw_list_tag_is_mark - Does this tag of `ls-files -v -f` say git skips the file's check (lowercase, or S)? */
static int gw_list_tag_is_mark(char tag)
{
 return (tag >= 'a' && tag <= 'z') || tag == GW_LIST_TAG_SKIP;
}

/**
 * gw_list_read - Tell each marked path of the answer to `ls-files -v -f -z`.
 * @text, @len: the answer, "<tag> <path>" and a NUL for each entry; @fn: told of each marked path.
 * Return: 0, or -1 when the text is not made of such entries.
 */
static int gw_list_read(const char *text, size_t len, GwMarkedPathFn fn, void *ctx)
{
 size_t at = 0;

 while (at < len) {
  const char *end = memchr(text + at, '\0', len - at);

  if (!end || end - (text + at) < 3 || text[at + 1] != ' ')
   return -1;
  if (gw_list_tag_is_mark(text[at]))
   fn(text + at + 2, ctx);
  at = (size_t)(end - text) + 1;
 }
 return 0;
}

/** gw_list_note - A marked path of the listing at the start: keep its hash. */
static void gw_list_note(const char *path, void *ctx)
{
 gw_marklist_push(ctx, gw_path_hash(path));
}

/**
 * gw_list_ask - Have the editor's git list the index of a git folder.
 * @d: the git folder; @text, @len: receive the answer (malloc'd).
 * Return: 0, WPE_GITINDEX_CUT when the check it belongs to was cut before git answered, or -1 when there is
 * no runner or git did not answer.
 */
static int gw_list_ask(const GwDir *d, char **text, size_t *len)
{
 int rc;

 *text = NULL;
 *len = 0;
 if (!gw_index_runner)
  return -1;
 rc = gw_index_runner(WPE_GITINDEX_LIST, d->path, NULL, 0, text, len);
 if (rc != 0 || !*text) {
  free(*text);
  *text = NULL;
  if (rc == WPE_GITINDEX_CUT)
   return WPE_GITINDEX_CUT;
  return -1;
 }
 return 0;
}

/**
 * gw_marks_by_git - The marks of an index the watch cannot read, as the editor's git lists them.
 * @d: the git folder; @m: receives the hash of each marked path.
 * Return: 1 when git listed them, 0 when it could not.
 *
 * What the user gets: a split index or a SHA-256 repository keeps its marks
 * where the editor's own reader does not look; the editor asks git, which
 * reads every index it writes.
 */
static int gw_marks_by_git(const GwDir *d, GwMarkList *m)
{
 char *text;
 size_t len;
 int ok;

 if (gw_list_ask(d, &text, &len) != 0)
  return 0;
 ok = gw_list_read(text, len, gw_list_note, m) == 0 && !m->failed;
 free(text);
 return ok;
}

/**
 * gw_big_slurp - The bytes of a regular file up to the journal's cap (an index of a large repository); 0, or -1.
 *
 * Read through the read owner: no link followed, no waiting on a pipe, a file
 * that is not a regular one refused, one over the cap refused whole.  An empty
 * file is no index.
 */
static int gw_big_slurp(const char *path, unsigned char **out, size_t *len)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(GW_READ_WHAT_INDEX, WPE_GITJOURNAL_MAX);
 WpeReadOutcome o;
 char *text = wpe_read_text(path, &ask, len, &o);

 *out = NULL;
 if (!text)
  return -1;
 if (*len == 0) {
  free(text);
  return -1;
 }
 *out = (unsigned char *)text;
 return 0;
}

/**
 * gw_dir_snap_index - Record which entries of the index are marked and which extensions it carries.
 * @d: the git folder.
 *
 * What the user gets: the marks the user had are known before a command runs,
 * so a mark the command adds is told from them.  An index the watch reads
 * itself (SHA-1, no split) is walked here; any other (a split index, a
 * SHA-256 repository) is listed by the editor's git, whose runner traces
 * each question it is asked.
 */
static void gw_dir_snap_index(GwDir *d)
{
 char p[WPE_PATH_SIZE];
 unsigned char *b;
 size_t n = 0, a = 0, z = 0;
 int split = 0, walked;
 GwMarkList m;

 memset(&m, 0, sizeof m);
 if (wpe_path_join(p, sizeof p, d->path, GW_INDEX_FILE) != 0 || gw_big_slurp(p, &b, &n) != 0)
  return;
 walked = gw_idx_walk(b, n, gw_mark_note, &m, &d->had_untr, &d->had_fsmn, &a, &z, &split) && !m.failed;
 free(b);
 d->index_ok = GW_INDEX_UNREAD;
 if (walked && !split) {
  d->index_ok = GW_INDEX_WALKED;
 } else {
  free(m.v);
  memset(&m, 0, sizeof m);
  if (gw_marks_by_git(d, &m))
   d->index_ok = GW_INDEX_BY_GIT;
 }
 if (d->index_ok == GW_INDEX_UNREAD) {
  free(m.v);
  return;
 }
 d->marks = m.v;
 d->nmarks = m.n;
}

/** gw_dir_snap_state - Keep the todo and strategy files of the rebase folders that exist. */
static void gw_dir_snap_state(GwDir *d)
{
 char p[WPE_PATH_SIZE], f[WPE_PATH_SIZE];
 int i, k;

 for (i = 0; i < GW_STATE_FOLDERS; i++)
  for (k = 0; k < GW_STATE_FILES; k++)
   if (wpe_path_join(p, sizeof p, d->path, gw_state_folders[i]) == 0 &&
       wpe_path_join(f, sizeof f, p, gw_state_files[k]) == 0)
    gw_slurp(f, &d->state[i][k]);
}

/** gw_dir_snap - Record a git folder the command may write: its names, copies and links. */
static void gw_dir_snap(GwDir *d)
{
 char p[WPE_PATH_SIZE];
 int k;

 gw_names(d->path, &d->top, &d->ntop);
 if (wpe_path_join(p, sizeof p, d->path, GW_REFS) == 0)
  gw_names(p, &d->refs, &d->nrefs);
 if (wpe_path_join(p, sizeof p, d->path, GW_HEAD) == 0)
  gw_slurp(p, &d->head);
 if (wpe_path_join(p, sizeof p, d->path, GW_PACKED) == 0)
  gw_slurp(p, &d->packed);
 if (wpe_path_join(p, sizeof p, d->path, GW_ALTERNATES) == 0)
  gw_slurp(p, &d->alternates);
 if (wpe_path_join(p, sizeof p, d->path, GW_SHALLOW) == 0)
  gw_slurp(p, &d->shallow);
 gw_dir_snap_index(d);
 gw_dir_snap_state(d);
 for (k = 0; k < (int)d->ntop; k++)
  if (d->top[k].type == 'f' && wpe_path_join(p, sizeof p, d->path, d->top[k].name) == 0)
   gw_dir_note_file(d, p, d->top[k].ino);
 for (k = 0; gw_subtrees[k]; k++)
  if (strcmp(gw_subtrees[k], GW_OBJECTS) != 0 && wpe_path_join(p, sizeof p, d->path, gw_subtrees[k]) == 0)
   gw_collect_files(d, p);
}

/** gw_dir_add - Track a git folder the view makes writable, once. */
static void gw_dir_add(WpeGitWatch *w, const char *path)
{
 GwDir *d;
 struct stat st;
 size_t i;

 if (!path[0] || lstat(path, &st) != 0 || !S_ISDIR(st.st_mode))
  return;
 for (i = 0; i < w->ndirs; i++)
  if (strcmp(w->dirs[i].path, path) == 0)
   return;
 if (w->ndirs >= GW_GITFOLDERS) {
  w->partial = 1;
  return;
 }
 d = &w->dirs[w->ndirs];
 memset(d, 0, sizeof *d);
 if (wpe_path_copy(d->path, sizeof d->path, path) != 0)
  return;
 if (strncmp(path, w->root, strlen(w->root)) == 0 && path[strlen(w->root)] == '/')
  d->anchor = 0;                 /* inside the workspace: moves are made below it */
 else
  d->anchor = gw_anchor_add(w, path);   /* outside it: the git folder is held open itself */
 if (d->anchor < 0) {
  w->partial = 1;
  return;
 }
 d->dev = st.st_dev;
 d->ino = st.st_ino;
 gw_dir_snap(d);
 w->ndirs++;
}

/** gw_snap_one - Take the snapshot of one entry of the scan. */
static void gw_snap_one(WpeGitWatch *w, const WpeGitEntry *e)
{
 GwSnap *s = &w->snaps[w->nsnaps];
 struct stat st;

 memset(s, 0, sizeof *s);
 s->e = *e;
 if (lstat(e->path, &st) == 0) {
  s->mode = st.st_mode;
  s->dev = st.st_dev;
  s->ino = st.st_ino;
 }
 if (e->kind != WPE_GIT_LINK && e->gitdir[0]) {
  if (w->with_git) {
   gw_dir_add(w, e->gitdir);
   if (strcmp(e->common, e->gitdir) != 0)
    gw_dir_add(w, e->common);
  }
 }
 w->nsnaps++;
}

static unsigned gw_begun;                     /* the commands watched since the editor started */
static unsigned gw_running;                   /* those not over yet */

/** wpe_gitwatch_commands - See we_gitwatch.h. */
unsigned wpe_gitwatch_commands(int *running)
{
 *running = gw_running > 0;
 return gw_begun;
}

/** wpe_gitwatch_begin - See we_gitwatch.h. */
WpeGitWatch *wpe_gitwatch_begin(const char *root, int with_git, const char *home, const char *held_base)
{
 WpeGitWatch *w = calloc(1, sizeof *w);
 char real[WPE_PATH_SIZE];
 size_t i;

 gw_begun++;
 if (!w)
  return NULL;
 w->began = 1;
 gw_running++;
 w->heldfd = -1;
 if (!realpath(root, real) || wpe_path_copy(w->root, sizeof w->root, real) != 0 || gw_anchor_add(w, w->root) != 0) {
  wpe_gitwatch_free(w);
  return NULL;
 }
 w->with_git = with_git;
 w->started = time(NULL);
 if (home && wpe_path_copy(w->home, sizeof w->home, home) != 0)
  w->home[0] = '\0';
 if (held_base && wpe_path_copy(w->held_base, sizeof w->held_base, held_base) != 0)
  w->held_base[0] = '\0';
 if (wpe_git_scan_recording(w->root, &w->scan) != 0) {
  wpe_gitwatch_free(w);
  return NULL;
 }
 w->snaps = calloc(w->scan.n ? w->scan.n : 1, sizeof *w->snaps);
 w->dirs = calloc(GW_GITFOLDERS, sizeof *w->dirs);
 if (!w->snaps || !w->dirs) {
  wpe_gitwatch_free(w);
  return NULL;
 }
 for (i = 0; i < w->scan.n; i++)
  gw_snap_one(w, &w->scan.v[i]);
 return w;
}

/* ---- the look after the command ------------------------------------------------ */

/* How long after the last sign of an editor its command may still have been at work.  The sign comes once a second,
   so an editor that answers is never this long without one. */
#define GW_SIGN_MARGIN_S 3

static int gw_has_commondir(const char *gitdir, char *p, size_t n);

static WpeGitLastSignFn gw_last_sign;      /* set by the owner of the runs' files; NULL: nobody can tell */

/** wpe_gitwatch_last_sign_set - See we_gitwatch.h. */
void wpe_gitwatch_last_sign_set(WpeGitLastSignFn fn)
{
 gw_last_sign = fn;
}

/** wpe_gitwatch_dies_with_editor - See we_gitwatch.h. */
void wpe_gitwatch_dies_with_editor(WpeGitWatch *w)
{
 w->dies = 1;
}

/**
 * gw_over_since - From a journal: the moment from which the command was over.
 * Return: how it is known (WPE_GIT_SIGN_*), 0 when nobody can tell.
 *
 * The process beside the command saw the sandbox end, and the system ends what is in it right then: such a moment needs
 * no margin.  It is not the date of the last program inside, so a hook in a younger .git is asked about all the same.
 */
static int gw_over_since(WpeGitWatch *w, WpeSeenMoment *over)
{
 if (!w->dies || !w->owner_pid || !gw_last_sign)
  return 0;
 if (!w->sign_asked) {                /* once: the answer is in files, and a look can meet thousands of links */
  w->sign_asked = 1;
  w->sign = gw_last_sign(w->root, (long)w->owner_pid, w->record, &w->sign_at);
 }
 if (!w->sign)
  return 0;
 *over = w->sign_at;
 if (w->sign == WPE_GIT_SIGN_LAST)
  over->moment_at.tv_sec += GW_SIGN_MARGIN_S;
 return w->sign;
}

/** gw_in_the_middle - Does the git folder @gitdir stand in the middle of a rebase or the like, whose steps can run programs? */
static int gw_in_the_middle(const char *gitdir)
{
 char p[WPE_PATH_SIZE];
 struct stat st;
 int i;

 for (i = 0; i < GW_STATE_FOLDERS; i++)
  if (wpe_path_join(p, sizeof p, gitdir, gw_state_folders[i]) != 0 || lstat(p, &st) == 0)
   return 1;
 return 0;
}

/**
 * gw_has_links - Is one of the names git keeps its data under a link in @gitdir?
 *
 * What the user gets: a config or a hooks folder that leads to a place a later command can write, also one that is not
 * there yet, names no program today and one tomorrow.  No git of his makes such a link.
 */
static int gw_has_links(const char *gitdir)
{
 const char *const *name;
 char p[WPE_PATH_SIZE];
 struct stat st;

 for (name = wpe_git_data_names(); *name; name++)
  if (wpe_path_join(p, sizeof p, gitdir, *name) != 0 || (lstat(p, &st) == 0 && S_ISLNK(st.st_mode)))
   return 1;
 return 0;
}

/** gw_is_harmless - Does nothing in the git folder @path name a program or lead git to another place? */
static int gw_is_harmless(const char *path)
{
 char what[WPE_PATH_SIZE], common[WPE_PATH_SIZE];

 return !gw_has_commondir(path, common, sizeof common) && !gw_in_the_middle(path) && !gw_has_links(path) &&
        !wpe_git_names_work_tree(path) && !wpe_git_runs_programs(path, path, what, sizeof what);
}

/**
 * gw_made_by_him - Was the .git at @path made after the command was over, so by the user?
 *
 * What the user gets: after a kill he makes a repository of his own, or puts a clone there, and the next start leaves
 * it where it is.  Two things have to hold.  The folder was made after the ended editor's last sign of life, with a
 * margin, by a birth time that only this machine's kernel sets; its command ended with it.  And it is harmless: an
 * editor that hung for long before it was killed gave no sign while its command worked, and then a hook that the
 * command left is still set aside.  Any doubt is a 0.
 */
static int gw_made_by_him(WpeGitWatch *w, const char *path)
{
 WpeSeenMoment over;
 WpeSeen look;

 if (!gw_over_since(w, &over) || wpe_seen_look_name(path, 0, &look) != 0 || !S_ISDIR(wpe_seen_kind(&look)))
  return 0;
 if (WPE_PLATFORM_BIRTH_SET_ANY || !wpe_seen_birth_told(&look) || wpe_seen_made_before(&look, &over) || !wpe_seen_disk_stamps_here(path))
  return 0;
 return gw_is_harmless(path);
}

/**
 * gw_leave_his - Leave the .git at @path when the user made it after the command was over, and say so.
 * Return: 1 when it is left.
 *
 * What the user gets: a .git that a command made while the editor hung cannot be told from his by its time, so none
 * stays without a word.
 */
static int gw_leave_his(WpeGitWatch *w, const char *path)
{
 if (!gw_made_by_him(w, path))
  return 0;
 gw_tellf(w, "[AI] %s was made after the editor ended, so it is taken for yours and stays. If you did not make it, "
             "look at it before you run git there.", path);
 return 1;
}

/** gw_check_identity - Item 1: an entry that is not the one that was there. */
static int gw_check_identity(WpeGitWatch *w)
{
 size_t i;
 int held = 0;

 for (i = 0; i < w->nsnaps; i++) {
  const GwSnap *s = &w->snaps[i];
  struct stat st;

  if (s->e.outside || lstat(s->e.path, &st) != 0 || gw_leave_his(w, s->e.path))
   continue;
  if (s->mode == 0) {
   if (gw_hold(w, s->e.path, "a .git made by the command"))
    held++;
   continue;
  }
  if (st.st_ino != s->ino || st.st_dev != s->dev || gw_type_of(st.st_mode) != gw_type_of(s->mode))
   held += gw_hold(w, s->e.path, "a .git that is not the one that was there");
 }
 return held;
}

/** gw_known_entry - Was the entry at @path in the start's scan? */
static int gw_known_entry(const WpeGitWatch *w, const char *path)
{
 size_t i;

 for (i = 0; i < w->nsnaps; i++)
  if (strcmp(w->snaps[i].e.path, path) == 0)
   return 1;
 return 0;
}

/** gw_dirname_of - The folder holding @path. */
static void gw_dirname_of(const char *path, char *out)
{
 char *slash;

 if (wpe_path_copy(out, WPE_PATH_SIZE, path) != 0)
  out[0] = '\0';
 slash = strrchr(out, '/');
 if (slash && slash != out)
  *slash = '\0';
}

/** gw_was_held - Is the thing at @path one that was set aside in place earlier in the session? */
static int gw_was_held(const char *path)
{
 struct stat st;

 return lstat(path, &st) == 0 && gw_session_has(st.st_dev, st.st_ino);
}

/** gw_hold_new_head - A folder of the bare shape that was already a folder: only its new HEAD is set aside. */
static int gw_hold_new_head(WpeGitWatch *w, const char *folder)
{
 char head[WPE_PATH_SIZE];

 if (wpe_path_join(head, sizeof head, folder, GW_HEAD) != 0)
  return 0;
 return gw_hold(w, head, "a HEAD made in a folder that existed, where git would take it for a repository");
}

/** gw_new_entry_existed - Was the folder a new entry lies in already there at the start? */
static int gw_new_entry_existed(const WpeGitWatch *w, const WpeGitEntry *e)
{
 char top[WPE_PATH_SIZE];

 if (e->kind == WPE_GIT_BARE)
  return wpe_git_scan_saw_dir(&w->scan, e->path);
 if (e->top[0] && wpe_path_copy(top, sizeof top, e->top) == 0)
  top[sizeof top - 1] = '\0';
 else
  gw_dirname_of(e->path, top);
 return wpe_git_scan_saw_dir(&w->scan, top);
}

/** gw_check_one_new - One repository that is not in the start's scan: keep it, say it, or set it aside. */
static int gw_check_one_new(WpeGitWatch *w, const WpeGitEntry *e)
{
 char line[GW_LINE_MAX + WPE_PATH_SIZE], top[WPE_PATH_SIZE];

 if (e->kind == WPE_GIT_LINK)
  return gw_hold(w, e->path, "a link named .git made by the command");
 if (gw_was_held(e->path))
  return gw_hold(w, e->path, "a repository that was set aside, put back by a command");
 if (gw_leave_his(w, e->path))
  return 0;
 if (!gw_new_entry_existed(w, e)) {
  if (e->top[0] && wpe_path_copy(top, sizeof top, e->top) == 0)
   top[sizeof top - 1] = '\0';
  else
   gw_dirname_of(e->path, top);
  if (WPE_FMT_SHOWN(line, "[AI] a new repository was made in %s (a folder the command made); it stays.",
                    e->kind == WPE_GIT_BARE ? e->path : top) == WPE_FMT_OK)
   gw_tell(w, line);
  return 0;
 }
 if (e->kind == WPE_GIT_BARE)
  return gw_hold_new_head(w, e->path);
 return gw_hold(w, e->path, "a repository made in a folder that existed");
}

/** gw_check_new_repos - Item 2: a repository the command made. */
static int gw_check_new_repos(WpeGitWatch *w)
{
 WpeGitScan now;
 size_t i;
 int held = 0;

 memset(&now, 0, sizeof now);
 if (wpe_git_scan(w->root, &now) != 0)
  return 0;
 for (i = 0; i < now.n; i++) {
  const WpeGitEntry *e = &now.v[i];

  if (!e->outside && !gw_known_entry(w, e->path))
   held += gw_check_one_new(w, e);
 }
 wpe_git_scan_free(&now);
 return held;
}

/**
 * gw_walk_one - Look at one folder below a git folder's subtree: hold what git would follow or run, push its folders.
 * @todo: the folders still to look at; @seen: names looked at so far;
 * @whole: cleared when a name or a path could not be kept.
 */
static int gw_symref_wrong(const char *path);
static int gw_lock_is_stale(WpeGitWatch *w, const GwDir *d, const char *path, const GwName *e);

static int gw_walk_one(WpeGitWatch *w, const GwDir *d, const char *dir, int kind, WpeGitDirStack *todo,
                       size_t *seen, int *whole)
{
 char path[WPE_PATH_SIZE];
 GwName *names = NULL;
 size_t i, n = 0;
 int held = 0;

 gw_names(dir, &names, &n);
 *seen += n;
 for (i = 0; i < n; i++) {
  if (wpe_path_join(path, sizeof path, dir, names[i].name) != 0) {
   *whole = 0;
   continue;
  }
  if (names[i].type == 'l' || names[i].type == 'o')
   held += gw_hold(w, path, "a link, pipe, socket or device in git's data");
  else if (kind == GW_SUB_REFS && gw_lock_is_stale(w, d, path, &names[i]))
   held += gw_hold(w, path, GW_STALE_LOCK_WHY);
  else if (names[i].type == 'd' && wpe_git_dirs_push(todo, path) != 0)
   *whole = 0;
  else if (names[i].type == 'f' && kind != GW_SUB_OBJECTS && names[i].nlink > 1 && !d->incomplete &&
           !gw_dir_knows_file(d, path, names[i].ino))
   held += gw_hold(w, path, "a second name for a file in git's data, which can point outside it");
  else if (names[i].type == 'f' && kind == GW_SUB_REFS && gw_symref_wrong(path))
   held += gw_hold(w, path, "a symbolic ref that points outside heads, tags and remotes");
 }
 free(names);
 return held;
}

/**
 * gw_walk_odd - Look below a git folder's subtree for what git would follow or run.
 * @d: the folder as it was at the start (the files that already had several names);
 * @top: the subtree; @kind: GW_SUB_OBJECTS (links count, second names do not),
 * GW_SUB_REFS (symbolic refs are looked into too) or GW_SUB_OTHER.
 *
 * No recursion and no depth limit: a link in a reflog fifteen folders down is
 * still a link the user's next commit writes through.  A subtree the walk
 * cannot finish (more than GW_WALK_ENTRIES names, a path too long) is set
 * aside whole and said: what cannot be checked is not left writable.
 */
static int gw_walk_odd(WpeGitWatch *w, const GwDir *d, const char *top, int kind)
{
 WpeGitDirStack todo;
 size_t seen = 0;
 int held = 0, whole = 1;

 memset(&todo, 0, sizeof todo);
 if (wpe_git_dirs_push(&todo, top) != 0)
  whole = 0;
 while (todo.n > 0 && whole) {
  char *dir = todo.v[--todo.n];

  held += gw_walk_one(w, d, dir, kind, &todo, &seen, &whole);
  if (seen > GW_WALK_ENTRIES)
   whole = 0;
  free(dir);
 }
 wpe_git_dirs_free(&todo);
 if (!whole)
  held += gw_hold(w, top, "a part of git's data that is too large or too deep to check");
 return held;
}

/** gw_has_dotdot - Does a ref or label name, @len bytes of it, hold a ".." part or a ":"? */
static int gw_has_dotdot(const char *s, size_t len)
{
 size_t i;

 for (i = 0; i < len; i++)
  if (s[i] == ':' || (s[i] == '.' && i + 1 < len && s[i + 1] == '.'))
   return 1;
 return 0;
}

/** gw_ref_under_heads - Is the word @s (@len bytes) a name below refs/heads, with nothing that climbs out of it? */
static int gw_ref_under_heads(const char *s, size_t len)
{
 return len > 11 && strncmp(s, "refs/heads/", 11) == 0 && !gw_has_dotdot(s, len);
}

/** gw_todo_target_wrong - Does the word after "update-ref" or "label" name a place git's own would not write? */
static int gw_todo_target_wrong(const char *word, const char *arg, size_t len)
{
 if (strcmp(word, "update-ref") == 0 || strcmp(word, "u") == 0)
  return !gw_ref_under_heads(arg, len);
 if (strcmp(word, "label") == 0 || strcmp(word, "l") == 0)
  return len == 0 || arg[0] == '/' || arg[0] == '-' || gw_has_dotdot(arg, len);
 return 0;
}

/**
 * gw_todo_word_runs - Is a todo line one that runs a program, one git does not list, or one that names a
 * ref outside refs/heads?
 * @line: the line.  The first word must be one git lists; "update-ref" must name a branch and "label" a
 * plain name, so a rebase the user continues writes nothing under refs/replace.
 */
static int gw_todo_word_runs(const char *line)
{
 char word[32];
 const char *arg;
 size_t n;

 while (*line == ' ' || *line == '\t')
  line++;
 if (*line == '\0' || *line == '\n' || *line == '\r' || *line == '#')
  return 0;
 n = strcspn(line, " \t\r\n");
 if (n >= sizeof word)
  return 1;
 memcpy(word, line, n);
 word[n] = '\0';
 if (!gw_in_list(gw_todo_plain, word))
  return 1;
 arg = line + n;
 while (*arg == ' ' || *arg == '\t')
  arg++;
 return gw_todo_target_wrong(word, arg, strcspn(arg, " \t\r\n"));
}

/** gw_has_line - Does the text hold the line @line (length @len, no newline) as a whole line? */
static int gw_has_line(const char *text, const char *line, size_t len)
{
 const char *p = text;

 while (p && *p) {
  size_t l = strcspn(p, "\n");

  if (l == len && strncmp(p, line, len) == 0)
   return 1;
  p += l + (p[l] == '\n' ? 1 : 0);
 }
 return 0;
}

/** gw_todo_adds_program - Does a todo file now carry a line that runs a program and was not there at the start? */
static int gw_todo_adds_program(const GwBytes *now, const GwBytes *start)
{
 const char *p = now->text;

 while (p && *p) {
  size_t l = strcspn(p, "\n");

  if (gw_todo_word_runs(p) && !(start->text && gw_has_line(start->text, p, l)))
   return 1;
  p += l + (p[l] == '\n' ? 1 : 0);
 }
 return 0;
}

/**
 * gw_opts_line_runs - Is one line of the options file not a plain switch?
 * @line: the line; @len: its length.  A section header must be [options];
 * a key must be in gw_opts_plain.
 */
static int gw_opts_line_runs(const char *line, size_t len)
{
 char key[48];
 size_t n;

 while (len && (*line == ' ' || *line == '\t')) {
  line++;
  len--;
 }
 if (len == 0 || *line == '#' || *line == ';')
  return 0;
 if (*line == '[')
  return !(len >= 9 && strncmp(line, "[options]", 9) == 0);
 n = strcspn(line, " \t=\n");
 if (n >= sizeof key || n > len)
  return 1;
 memcpy(key, line, n);
 key[n] = '\0';
 return !gw_in_list(gw_opts_plain, key);
}

/** gw_opts_adds_program - Does the options file now carry a line that is not a plain switch and was not there at the start? */
static int gw_opts_adds_program(const GwBytes *now, const GwBytes *start)
{
 const char *p = now->text;

 while (p && *p) {
  size_t l = strcspn(p, "\n");

  if (gw_opts_line_runs(p, l) && !(start->text && gw_has_line(start->text, p, l)))
   return 1;
  p += l + (p[l] == '\n' ? 1 : 0);
 }
 return 0;
}

static int gw_hex_run(const char *s, size_t min);

/**
 * gw_updrefs_line_wrong - Is one line of a rebase's list of branches to move not git's?
 * @line: the line; @len: its length.  git writes a branch name, then the
 * commit it was at and the commit it will be at; a name outside refs/heads
 * would make the user's `rebase --continue` write it.
 */
static int gw_updrefs_line_wrong(const char *line, size_t len)
{
 if (len == 0)
  return 0;
 if (len >= 5 && strncmp(line, "refs/", 5) == 0)
  return !gw_ref_under_heads(line, len);
 return !gw_hex_run(line, 40) || strspn(line, "0123456789abcdefABCDEF") != len;
}

/** gw_updrefs_adds_wrong - Does the list now carry a line that is not git's and was not there at the start? */
static int gw_updrefs_adds_wrong(const GwBytes *now, const GwBytes *start)
{
 const char *p = now->text;

 while (p && *p) {
  size_t l = strcspn(p, "\n");

  if (gw_updrefs_line_wrong(p, l) && !(start->text && gw_has_line(start->text, p, l)))
   return 1;
  p += l + (p[l] == '\n' ? 1 : 0);
 }
 return 0;
}

/** gw_state_file_runs - Does one file of a state folder, as it is now, run commands or change the strategy? */
static int gw_state_file_runs(const GwBytes *now, const GwBytes *start, int index)
{
 if (!now->text)
  return 0;
 if (index == GW_STATE_OPTS)
  return gw_opts_adds_program(now, start);
 if (index == GW_STATE_UPDREFS)
  return gw_updrefs_adds_wrong(now, start);
 if (index < GW_STATE_TODOS)
  return gw_todo_adds_program(now, start);
 return !gw_bytes_same(now, start);
}

/** gw_state_runs - Does the state folder @i of git folder @d carry commands that were not there? */
static int gw_state_runs(const GwDir *d, int i, const char *folder)
{
 char f[WPE_PATH_SIZE];
 GwBytes now;
 int k, runs = 0;

 for (k = 0; k < GW_STATE_FILES && !runs; k++) {
  if (wpe_path_join(f, sizeof f, folder, gw_state_files[k]) != 0)
   continue;
  gw_slurp(f, &now);
  runs = gw_state_file_runs(&now, &d->state[i][k], k);
  free(now.text);
 }
 return runs;
}

/** gw_state_put_back - A rebase the user had in progress was changed to run commands: its files go back as they were. */
static int gw_state_put_back(WpeGitWatch *w, const GwDir *d, int i, const char *folder)
{
 char f[WPE_PATH_SIZE];
 GwBytes now;
 int k, fixed = 0;

 for (k = 0; k < GW_STATE_FILES; k++) {
  if (wpe_path_join(f, sizeof f, folder, gw_state_files[k]) != 0)
   continue;
  gw_slurp(f, &now);
  if (!gw_bytes_same(&now, &d->state[i][k])) {
   if (d->state[i][k].text && gw_replace_file(w, f, d->state[i][k].text, d->state[i][k].len))
    fixed++;
   else if (now.text)
    fixed += gw_hold(w, f, "a file of a rebase in progress changed to run commands");
  }
  free(now.text);
 }
 return fixed;
}

/** gw_check_state - Item 5: a rebase or sequencer folder that now runs commands or changes the strategy. */
static int gw_check_state(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE];
 struct stat st;
 int i, held = 0;

 for (i = 0; i < GW_STATE_FOLDERS; i++) {
  int existed = gw_find_name(d->top, d->ntop, gw_state_folders[i]) != NULL;

  if (wpe_path_join(p, sizeof p, d->path, gw_state_folders[i]) != 0 || lstat(p, &st) != 0 || !S_ISDIR(st.st_mode))
   continue;
  if (!gw_state_runs(d, i, p))
   continue;
  if (!existed)
   held += gw_hold(w, p, "a rebase or sequencer folder that runs commands or changes the strategy");
  else if (gw_state_put_back(w, d, i, p))
   gw_tellf(w, "[AI] %s: a rebase in progress was changed to run commands; %s", p, "its files were put back as they were.");
 }
 return held;
}

/** gw_hex_run - Does @s start with at least @min hex digits? */
static int gw_hex_run(const char *s, size_t min)
{
 size_t n = 0;

 while (isxdigit((unsigned char)s[n]))
  n++;
 return n >= min;
}

/** gw_packed_parses - Do the lines of a packed-refs file all have git's shape? */
static int gw_packed_parses(const char *text)
{
 const char *p = text;

 while (*p) {
  size_t len = strcspn(p, "\n");

  if (len && p[0] != '#' && p[0] != '^' && !(gw_hex_run(p, 40) && strchr(p, ' ') && strchr(p, ' ') < p + len))
   return 0;
  if (len && p[0] == '^' && !gw_hex_run(p + 1, 40))
   return 0;
  p += len + (p[len] == '\n' ? 1 : 0);
 }
 return 1;
}

/** gw_head_parses - Is a HEAD file a ref line or a commit name? */
static int gw_head_parses(const char *text)
{
 return strncmp(text, "ref: refs/heads/", 16) == 0 || gw_hex_run(text, 40);
}

/** gw_symref_target_ok - Is the target of a symbolic ref one of git's own places for refs? */
static int gw_symref_target_ok(const char *target)
{
 return strncmp(target, "refs/heads/", 11) == 0 || strncmp(target, "refs/tags/", 10) == 0 ||
        strncmp(target, "refs/remotes/", 13) == 0;
}

/**
 * gw_symref_wrong - Is a loose ref a symbolic ref that points outside heads, tags and remotes?
 * @path: the file.  A symbolic ref to refs/replace makes the user's next
 * commit or checkout write or follow a replace ref.
 */
static int gw_symref_wrong(const char *path)
{
 GwBytes b;
 int wrong;

 gw_slurp(path, &b);
 wrong = b.text && strncmp(b.text, "ref: ", 5) == 0 && !gw_symref_target_ok(b.text + 5);
 free(b.text);
 return wrong;
}

/** gw_packed_line_new_unknown - Is a "<sha> <ref>" line one whose ref is not git's own, and not in the start's file? */
static int gw_packed_line_new_unknown(const char *line, size_t len, const char *start)
{
 const char *sp = memchr(line, ' ', len);

 if (!sp || !gw_hex_run(line, 40) || len < 42)
  return 0;
 if (gw_starts_with_any(gw_known_refs, sp + 1))
  return 0;
 return !(start && gw_has_line(start, line, len));
}

/**
 * gw_packed_filter - The packed-refs text without the refs git does not keep there.
 * @now: the file as it is; @start: as it was (NULL when absent); @dropped:
 * receives the removed refs' lines.
 * A ref outside heads, tags, remotes and stash that the start's file did not
 * list is a ref a command made (one under refs/replace above all: a replaced object
 * shows other content to the user's git).  Its peeled line goes with it.
 * Return: a malloc'd text, or NULL when nothing was removed or out of memory.
 */
static char *gw_packed_filter(const char *now, const char *start, char *dropped, size_t dn)
{
 size_t len = strlen(now), used = 0, took = 0;
 char *out = malloc(len + 1);
 const char *p = now;
 int skip_peeled = 0, any = 0;

 if (!out)
  return NULL;
 dropped[0] = '\0';
 while (*p) {
  size_t l = strcspn(p, "\n"), whole = l + (p[l] == '\n' ? 1 : 0);

  if (p[0] == '^' && skip_peeled) {
   p += whole;
   continue;
  }
  skip_peeled = 0;
  if (gw_packed_line_new_unknown(p, l, start)) {
   skip_peeled = 1;
   any = 1;
   if (took + l + 2 < dn) {
    memcpy(dropped + took, p, l);
    dropped[took + l] = ';';
    took += l + 1;
    dropped[took] = '\0';
   }
  } else {
   memcpy(out + used, p, whole);
   used += whole;
  }
  p += whole;
 }
 out[used] = '\0';
 if (!any) {
  free(out);
  return NULL;
 }
 return out;
}

/** gw_filter_packed - Take the refs git does not keep out of packed-refs, and say which. */
static int gw_filter_packed(WpeGitWatch *w, const GwDir *d, const char *p, const GwBytes *now)
{
 char dropped[2048], *fresh;
 int ok = 0;

 if (d->packed.big || !now->text)
  return 0;
 fresh = gw_packed_filter(now->text, d->packed.text, dropped, sizeof dropped);
 if (!fresh)
  return 0;
 gw_ledger(w, "packed-refs", 'f', p, dropped);
 if (gw_replace_file(w, p, fresh, strlen(fresh))) {
  gw_tellf(w, "[AI] refs outside heads, tags, remotes and stash were taken out of %s (%s).", p, dropped);
  w->nheld++;
  ok = 1;
 }
 free(fresh);
 return ok;
}

/** gw_check_alternates - Item 6: an alternates file that is not the one from the start is set aside and the start's put back. */
static int gw_check_alternates(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE];
 GwBytes now;
 int held = 0;

 if (wpe_path_join(p, sizeof p, d->path, GW_ALTERNATES) != 0)
  return 0;
 gw_slurp(p, &now);
 if (!d->alternates.big && !now.big && !gw_bytes_same(&now, &d->alternates)) {
  if (now.text)
   held += gw_hold(w, p, "the alternates of the repository changed");
  if (d->alternates.text)
   gw_replace_file(w, p, d->alternates.text, d->alternates.len);
 }
 free(now.text);
 return held;
}

/** gw_check_packed - Item 7: packed-refs that no longer parses is put back; refs git does not keep there are taken out. */
static int gw_check_packed(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE];
 GwBytes now;
 int held = 0;

 if (wpe_path_join(p, sizeof p, d->path, GW_PACKED) != 0)
  return 0;
 gw_slurp(p, &now);
 if (d->packed.text && (!now.text || !gw_packed_parses(now.text))) {
  gw_tell(w, "[AI] packed-refs no longer parses; the copy from the start of the command was put back.");
  gw_replace_file(w, p, d->packed.text, d->packed.len);
 } else if (now.text) {
  held += gw_filter_packed(w, d, p, &now);
 }
 free(now.text);
 return held;
}

/** gw_check_head - HEAD that no longer parses, or is gone, is put back from the start's copy. */
static void gw_check_head(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE];
 GwBytes now;

 if (!d->head.text || wpe_path_join(p, sizeof p, d->path, GW_HEAD) != 0)
  return;
 gw_slurp(p, &now);
 if (!now.text || !gw_head_parses(now.text)) {
  gw_tell(w, "[AI] HEAD no longer parses; the copy from the start of the command was put back.");
  gw_replace_file(w, p, d->head.text, d->head.len);
 }
 free(now.text);
}

/** gw_check_restore - Items 6 and 7: files whose start bytes are put back when they stop being what git reads. */
static int gw_check_restore(WpeGitWatch *w, const GwDir *d)
{
 int held = gw_check_alternates(w, d);

 held += gw_check_packed(w, d);
 gw_check_head(w, d);
 return held;
}

#define GW_REFS_BISECT     "bisect"           /* refs/bisect: the marks of a bisect that is on */
#define GW_BISECT_ON       "BISECT_START"     /* the file a bisect in progress keeps at the top */
#define GW_REFS_REWRITTEN  "rewritten"        /* refs/rewritten: the labels of a rebase -r that is on */
#define GW_REBASE_ON       "rebase-merge"     /* the folder a rebase in progress keeps */

/**
 * gw_ref_dir_in_use - Is a name below refs one that an operation of the user's own makes while it is in progress?
 * @d: the git folder; @name: the name below refs.
 * refs/bisect belongs to a bisect that is on and refs/rewritten to a rebase that is; without that operation's state
 * they are refs outside git's own places and are set aside.
 */
static int gw_ref_dir_in_use(const GwDir *d, const char *name)
{
 char p[WPE_PATH_SIZE];
 struct stat st;
 const char *marker = strcmp(name, GW_REFS_BISECT) == 0 ? GW_BISECT_ON
                    : strcmp(name, GW_REFS_REWRITTEN) == 0 ? GW_REBASE_ON : NULL;

 return marker && wpe_path_join(p, sizeof p, d->path, marker) == 0 && lstat(p, &st) == 0;
}

/** gw_check_refs - Item 8: a new name below refs that git does not use for its own. */
static int gw_check_refs(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE], q[WPE_PATH_SIZE];
 GwName *now = NULL;
 size_t i, n = 0;
 int held = 0;

 if (wpe_path_join(p, sizeof p, d->path, GW_REFS) != 0)
  return 0;
 gw_names(p, &now, &n);
 for (i = 0; i < n; i++)
  if (!gw_in_list(gw_known_ref_dirs, now[i].name) && !gw_find_name(d->refs, d->nrefs, now[i].name) &&
      !gw_ref_dir_in_use(d, now[i].name) && wpe_path_join(q, sizeof q, p, now[i].name) == 0)
   held += gw_hold(w, q, "a ref outside heads, tags, remotes and stash");
 free(now);
 return held;
}

/** gw_lock_is_new - Is a file a git lock that was not there at the start?  One that was there is the user's. */
static int gw_lock_is_new(const GwDir *d, const char *path, const GwName *e)
{
 size_t len = strlen(e->name), end = strlen(GW_LOCK_END);

 return e->type == 'f' && len > end && strcmp(e->name + len - end, GW_LOCK_END) == 0 &&
        !gw_dir_knows_file(d, path, e->ino);
}

/**
 * gw_lock_is_stale - Is a file a lock that the command's git left, now that every git of the command has ended?
 * @d: the git folder at the start; @path, @e: the file and what it is.
 *
 * What the user gets: a git of their own keeps its lock, also one they started after the editor was killed and
 * before it looks here.  The lock is taken for the command's only when it was made since the command began and no
 * living process could hold it; else it stays, and one line names it with the way out.
 */
static int gw_lock_is_stale(WpeGitWatch *w, const GwDir *d, const char *path, const GwName *e)
{
 struct stat st;
 long pid;
 int holder;

 if (!gw_lock_is_new(d, path, e) || lstat(path, &st) != 0)
  return 0;
 if (st.st_ctime < w->started) {
  gw_tellf(w, "[AI] left alone: %s is older than the command. " GW_LOCK_WAY_OUT, path);
  return 0;
 }
 holder = wpe_githolder_look(path, d->path, &pid);
 if (holder == WPE_GITHOLDER_LIVES)
  gw_tellf(w, "[AI] left alone: %s, process %ld may be using it. " GW_LOCK_WAY_OUT, path, pid);
 else if (holder == WPE_GITHOLDER_UNKNOWN)
  gw_tellf(w, "[AI] left alone: %s, which another git may be using. " GW_LOCK_WAY_OUT, path);
 return holder == WPE_GITHOLDER_NONE;
}

/**
 * gw_top_name_wrong - Is a name at the top of a git folder not what git writes there?
 * @start: the name as it was at the start (NULL when it was not there); @now: as it is.
 * A new name must be in the table, as the kind it names.  A name that was
 * there must still be the same kind, and a folder git never replaces (refs,
 * objects) the same folder; a file git rewrites is allowed another identity.
 * A file with a second name it did not have is not git's either.
 */
static const char *gw_top_name_wrong(const GwDir *d, const char *path, const GwName *start, const GwName *now)
{
 if (start && start->type != now->type)
  return "a name that was another kind of thing, now a link, a file or a folder git does not write there";
 if (start && now->type == 'd' && (strcmp(now->name, GW_REFS) == 0 || strcmp(now->name, GW_OBJECTS) == 0) &&
     (start->ino != now->ino || start->dev != now->dev))
  return "a folder git never replaces, now another one";
 if (!start && !gw_table_allows(now->name, now->type))
  return "a new name in git's folder that git does not write, or not as this kind of thing";
 if (now->type == 'f' && now->nlink > 1 && !gw_dir_knows_file(d, path, now->ino))
  return "a second name for a file in git's folder, which can point outside it";
 return NULL;
}

/** gw_check_top - Item 4: the names at the top of a git folder, against the table of what git writes. */
static int gw_check_top(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE];
 GwName *now = NULL;
 size_t i, n = 0;
 int held = 0;

 gw_names(d->path, &now, &n);
 for (i = 0; i < n; i++) {
  const char *why;

  if (wpe_path_join(p, sizeof p, d->path, now[i].name) != 0)
   continue;
  why = gw_top_name_wrong(d, p, gw_find_name(d->top, d->ntop, now[i].name), &now[i]);
  if (!why && gw_lock_is_stale(w, d, p, &now[i]))
   why = GW_STALE_LOCK_WHY;
  if (why)
   held += gw_hold(w, p, why);
 }
 free(now);
 return held;
}

/** gw_subtree_kind - Which look a subtree of a git folder gets: GW_SUB_OBJECTS, GW_SUB_REFS or GW_SUB_OTHER. */
static int gw_subtree_kind(const char *name)
{
 if (strcmp(name, GW_OBJECTS) == 0)
  return GW_SUB_OBJECTS;
 if (strcmp(name, GW_REFS) == 0)
  return GW_SUB_REFS;
 return GW_SUB_OTHER;
}

/** gw_check_subtrees - Item 4, below the top: links, pipes and second names in the folders git writes many files in. */
static int gw_check_subtrees(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE];
 int k, held = 0;

 for (k = 0; gw_subtrees[k]; k++)
  if (wpe_path_join(p, sizeof p, d->path, gw_subtrees[k]) == 0)
   held += gw_walk_odd(w, d, p, gw_subtree_kind(gw_subtrees[k]));
 return held;
}

/** The entries an index walk clears: the ones marked now that were not marked at the start. */
typedef struct { const GwDir *d; unsigned char *out; size_t cleared; } GwClear;

/** gw_mark_known - Was an entry with this path hash marked at the start (the user's own mark)? */
static int gw_mark_known(const GwDir *d, unsigned long long hash)
{
 size_t i;

 for (i = 0; i < d->nmarks; i++)
  if (d->marks[i] == hash)
   return 1;
 return 0;
}

/** gw_mark_clear - An entry visit: take a new mark out of the copy of the index being written. */
static void gw_mark_clear(size_t flags_at, size_t ext_at, unsigned flags, unsigned ext, unsigned long long hash, void *ctx)
{
 GwClear *c = ctx;
 int assume = (flags & GW_IDX_ASSUME) != 0, skip = ext_at && (ext & GW_IDX_SKIP);

 if ((!assume && !skip) || gw_mark_known(c->d, hash))
  return;
 if (assume) {
  flags &= ~(unsigned)GW_IDX_ASSUME;
  c->out[flags_at] = (unsigned char)(flags >> 8);
  c->out[flags_at + 1] = (unsigned char)flags;
 }
 if (skip) {
  ext &= ~(unsigned)GW_IDX_SKIP;
  c->out[ext_at] = (unsigned char)(ext >> 8);
  c->out[ext_at + 1] = (unsigned char)ext;
 }
 c->cleared++;
}

/**
 * gw_index_rewrite - The index as it should be: marks the command added cleared, the extensions it added dropped.
 * @b, @n: the index now; @ext_start, @ext_end: where its extensions lie; @drop_untr, @drop_fsmn: extensions to leave out.
 * @out: receives the new bytes (malloc'd, checksum included); @cleared: how many entries lost a mark.
 * Return: the new size, or 0 out of memory.
 */
static size_t gw_index_rewrite(const GwDir *d, const unsigned char *b, size_t n, size_t ext_start, size_t ext_end,
                               int drop_untr, int drop_fsmn, unsigned char **out, size_t *cleared)
{
 GwClear c;
 size_t pos = ext_start, len = ext_start;
 int untr, fsmn, split;
 size_t a, z;

 *out = malloc(n + GW_IDX_SUM);
 if (!*out)
  return 0;
 memcpy(*out, b, ext_start);
 c.d = d;
 c.out = *out;
 c.cleared = 0;
 gw_idx_walk(b, n, gw_mark_clear, &c, &untr, &fsmn, &a, &z, &split);
 *cleared = c.cleared;
 while (pos + 8 <= ext_end) {
  size_t size = gw_be32(b + pos + 4);
  int drop = (drop_untr && memcmp(b + pos, GW_IDX_UNTR, 4) == 0) || (drop_fsmn && memcmp(b + pos, GW_IDX_FSMN, 4) == 0);

  if (!drop) {
   memcpy(*out + len, b + pos, 8 + size);
   len += 8 + size;
  }
  pos += 8 + size;
 }
 gw_sha1(*out, len, *out + len);
 return len + GW_IDX_SUM;
}

/** The marks found at the end that were not there at the start, collected from git's listing. */
typedef struct { GwDir *d; int failed; } GwFreshCtx;

/** gw_fresh_note - A marked path of the listing at the end: keep it when the start did not have its mark. */
static void gw_fresh_note(const char *path, void *ctx)
{
 GwFreshCtx *c = ctx;
 size_t room = strlen(path) + 1;
 char *bigger;

 if (c->failed || gw_mark_known(c->d, gw_path_hash(path)))
  return;
 bigger = realloc(c->d->fresh, c->d->fresh_len + room);
 if (!bigger) {
  c->failed = 1;
  return;
 }
 memcpy(bigger + c->d->fresh_len, path, room);
 c->d->fresh = bigger;
 c->d->fresh_len += room;
 c->d->nfresh++;
}

/**
 * gw_fresh_collect - List an index through git and keep the paths marked now that were not at the start.
 * @d: the git folder.  Return: 0, WPE_GITINDEX_CUT when the check was cut before git answered, or -1 when git
 * did not answer or the answer did not parse.
 */
static int gw_fresh_collect(GwDir *d)
{
 GwFreshCtx c;
 char *text;
 size_t len;
 int bad, asked;

 free(d->fresh);
 d->fresh = NULL;
 d->fresh_len = d->nfresh = 0;
 asked = gw_list_ask(d, &text, &len);
 if (asked != 0)
  return asked;
 c.d = d;
 c.failed = 0;
 bad = gw_list_read(text, len, gw_fresh_note, &c) != 0 || c.failed;
 free(text);
 return bad ? -1 : 0;
}

/**
 * gw_check_index_by_git - Look for marks the command added in an index only git reads.
 * @w: the watch; @d: the git folder as it was at the start.
 *
 * What the user gets: a command that split the index or works in a SHA-256
 * repository cannot hide a change behind a mark the editor does not see.  The
 * paths are kept here and cleared by wpe_gitwatch_marks_clear once the run's
 * lease is released; an index git cannot list either is said, never guessed.  A listing cut by Esc, the
 * limit or the editor's end is not said: its owner keeps the check for the next start and says that.
 */
static void gw_check_index_by_git(WpeGitWatch *w, GwDir *d)
{
 int asked;

 if (d->index_ok == GW_INDEX_UNREAD) {
  gw_tellf(w, "[AI] the index of %s could not be read before the command: its marks were not checked.", d->path);
  return;
 }
 asked = gw_fresh_collect(d);
 if (asked != 0 && asked != WPE_GITINDEX_CUT)
  gw_tellf(w, "[AI] the index of %s could not be read to compare its marks: they were not checked.", d->path);
}

/** gw_marks_run - Ask the editor's git for one clearing op over the kept paths; 0 when it accepted. */
static int gw_marks_run(const GwDir *d, int op)
{
 char *none = NULL;
 size_t nonelen = 0;
 int rc;

 if (!gw_index_runner)
  return -1;
 rc = gw_index_runner(op, d->path, d->fresh, d->fresh_len, &none, &nonelen);
 free(none);
 return rc;
}

/**
 * gw_marks_clear_dir - Clear the marks kept for one git folder, one flag per git call, and say so.
 * @w: the watch; @d: the git folder.  Return: how many entries lost a mark.
 *
 * `update-index` takes only the first of two --no-... flags of one call, so
 * each flag has its call; the listing is taken again to see the marks gone.
 */
static size_t gw_marks_clear_dir(WpeGitWatch *w, GwDir *d)
{
 size_t asked = d->nfresh;
 int failed;

 if (asked == 0)
  return 0;
 failed = gw_marks_run(d, WPE_GITINDEX_CLEAR) != 0;
 if (gw_fresh_collect(d) != 0 || d->nfresh > 0 || failed) {
  gw_tellf(w, "[AI] the index of %s carries marks or caches the command added, and they could not be taken out.", d->path);
  return 0;
 }
 gw_tellf(w, "[AI] the command marked %lu file(s) in the index of %s so git would not show changes in them "
          "(assume-unchanged or skip-worktree). The marks were cleared.", (unsigned long)asked, d->path);
 return asked;
}

/** wpe_gitwatch_marks_clear - See we_gitwatch.h. */
size_t wpe_gitwatch_marks_clear(WpeGitWatch *w, WpeGitSayFn say, void *data)
{
 size_t i, cleared = 0;

 w->say = say;
 w->say_data = data;
 for (i = 0; w->with_git && i < w->ndirs; i++)
  cleared += gw_marks_clear_dir(w, &w->dirs[i]);
 w->say = NULL;
 return cleared;
}

/**
 * gw_check_index - Marks and caches in a git folder's index that hide what the user's git would show.
 * @w: the watch; @d: the git folder as it was at the start.
 *
 * What the user gets: a command with git work cannot make git skip a file
 * that changed (assume-unchanged, skip-worktree), and cannot leave the
 * untracked cache or a file system monitor's record behind, which can hide
 * a new file or a change.  What it added is taken out and said; marks the
 * user had are left.  An index the editor reads itself is rewritten here;
 * a split index or a SHA-256 one is left to git (see gw_check_index_by_git);
 * one neither can read is said, never changed.
 * Return: 1 when the index was rewritten, else 0.
 */
static int gw_check_index(WpeGitWatch *w, GwDir *d)
{
 char p[WPE_PATH_SIZE];
 unsigned char *b = NULL, *out = NULL;
 size_t n = 0, a = 0, z = 0, len, cleared = 0, i, fresh = 0;
 int untr = 0, fsmn = 0, split = 0, ok, drop_untr, drop_fsmn, fixed = 0;
 GwMarkList m;

 if (wpe_path_join(p, sizeof p, d->path, GW_INDEX_FILE) != 0 || gw_big_slurp(p, &b, &n) != 0)
  return 0;
 memset(&m, 0, sizeof m);
 ok = gw_idx_walk(b, n, gw_mark_note, &m, &untr, &fsmn, &a, &z, &split) && !m.failed;
 if (!ok || split) {
  gw_check_index_by_git(w, d);
  goto done;
 }
 if (d->index_ok == GW_INDEX_UNREAD || d->index_ok == GW_INDEX_BY_GIT) {
  gw_check_index_by_git(w, d);       /* the start's marks came from git, or are unknown: ask git again, not the walker */
  goto done;
 }
 for (i = 0; i < m.n; i++)
  fresh += !gw_mark_known(d, m.v[i]);
 drop_untr = untr && !d->had_untr;
 drop_fsmn = fsmn && !d->had_fsmn;
 if (fresh == 0 && !drop_untr && !drop_fsmn)
  goto done;
 len = gw_index_rewrite(d, b, n, a, z, drop_untr, drop_fsmn, &out, &cleared);
 if (len == 0 || !gw_replace_file(w, p, (const char *)out, len)) {
  gw_tellf(w, "[AI] the index of %s carries marks or caches the command added, and they could not be taken out.", d->path);
  goto done;
 }
 fixed = 1;
 if (cleared > 0)
  gw_tellf(w, "[AI] the command marked %lu file(s) in the index of %s so git would not show changes in them "
           "(assume-unchanged or skip-worktree). The marks were cleared.", (unsigned long)cleared, d->path);
 if (drop_untr || drop_fsmn)
  gw_tellf(w, "[AI] the command turned on the %s in the index of %s, which can hide files and changes from git. It was taken out.",
           drop_untr ? "untracked cache" : "file system monitor's record", d->path);
done:
 free(m.v);
 free(out);
 free(b);
 return fixed;
}

/** gw_check_shallow - The list of commits where history is cut is not the one that was there. */
static void gw_check_shallow(WpeGitWatch *w, const GwDir *d)
{
 char p[WPE_PATH_SIZE];
 GwBytes now;

 if (wpe_path_join(p, sizeof p, d->path, GW_SHALLOW) != 0)
  return;
 gw_slurp(p, &now);
 if (!gw_bytes_same(&now, &d->shallow) || now.big != d->shallow.big)
  gw_tellf(w, "[AI] the command changed %s, the list of commits where git cuts history. "
           "Look at it in the review before you rely on git log or blame.", p);
 free(now.text);
}

/** gw_dir_same - Is the git folder still the folder that was there at the start? */
static int gw_dir_same(const GwDir *d)
{
 struct stat st;

 return lstat(d->path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_ino == d->ino && st.st_dev == d->dev;
}

/** gw_check_dir - Everything a flagged command may have left in one git folder it could write. */
static int gw_check_dir(WpeGitWatch *w, GwDir *d)
{
 int held;

 if (!gw_anchor_ok(w, d->anchor) || !gw_dir_same(d)) {
  gw_tellf(w, "[AI] the git folder %s was replaced while the command ran: %s", d->path, "it was not looked at.");
  return 0;
 }
 held = gw_check_top(w, d);
 held += gw_check_subtrees(w, d);
 held += gw_check_state(w, d);
 held += gw_check_restore(w, d);
 held += gw_check_refs(w, d);
 gw_check_index(w, d);
 gw_check_shallow(w, d);
 return held;
}

/* ---- a session of a hosted engine or of the user's own command --------------- */

#define GW_HOST_COMMONDIR_WHY "a commondir in a repository, which no git of yours puts there"
#define GW_HOST_REPLACED_WHY  "a .git that is not the one that was there"
#ifdef O_PATH
#define GW_KEEP_OPEN O_PATH     /* a descriptor that only says which folder it was */
#else
#define GW_KEEP_OPEN O_RDONLY
#endif

#define GW_FIRST_SCAN_MS  10000   /* the first look for new repositories while a session goes on */
#define GW_SCAN_EVERY_MS   5000   /* from the end of one to the next */
#define GW_SCAN_PART_MS      10   /* how long a part of one may keep the editor from the user's keys */

/** gw_now_ms - A clock that only goes forward, in milliseconds. */
static long long gw_now_ms(void)
{
 struct timespec t;

 if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
  return 0;
 return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/** gw_stack_has - Is @path in the list? */
static int gw_stack_has(const WpeGitDirStack *s, const char *path)
{
 size_t i;

 for (i = 0; i < s->n; i++)
  if (strcmp(s->v[i], path) == 0)
   return 1;
 return 0;
}

/** gw_stack_add - Put @path in the list once: 0, or -1 out of memory. */
static int gw_stack_add(WpeGitDirStack *s, const char *path)
{
 return gw_stack_has(s, path) ? 0 : wpe_git_dirs_push(s, path);
}

/** gw_has_commondir - Is there anything at the commondir of @gitdir?  @p receives its path. */
static int gw_has_commondir(const char *gitdir, char *p, size_t n)
{
 struct stat st;

 return wpe_git_commondir_path(gitdir, p, n) == 0 && lstat(p, &st) == 0;
}

/**
 * gw_host_main - Note a git folder that is a repository's own and has no commondir at the start.  A linked
 * worktree's own folder has one; whatever the folder is called does not matter here.
 */
static int gw_host_main(WpeGitWatch *w, const char *dir)
{
 char p[WPE_PATH_SIZE];

 if (!dir[0] || gw_has_commondir(dir, p, sizeof p))
  return 0;
 return gw_stack_add(&w->mains, dir);
}

/** gw_has_own_git - Has the folder @dir a .git of its own?  @p receives its path. */
static int gw_has_own_git(const char *dir, char *p, size_t n)
{
 struct stat st;

 return wpe_git_entry_path(dir, p, n) == 0 && lstat(p, &st) == 0;
}

/** gw_host_note - What a hosted session keeps of one entry that was there at its start. */
static int gw_host_note(WpeGitWatch *w, GwSnap *s)
{
 char inner[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];

 if (s->e.kind == WPE_GIT_BARE && !gw_has_own_git(s->e.path, inner, sizeof inner) &&
     gw_stack_add(&w->bares, s->e.path) != 0)
  return -1;
 if (s->e.kind == WPE_GIT_FOLDER && !s->e.outside && S_ISDIR(s->mode))
  s->old_fd1 = open(s->e.path, GW_KEEP_OPEN | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) + 1;
 if (s->e.kind == WPE_GIT_LINK)
  return 0;
 (void)wpe_git_follow(s->e.path, gitdir, common);     /* a folder of the bare shape can be led elsewhere too */
 return gw_host_main(w, s->e.gitdir) || gw_host_main(w, s->e.common) || gw_host_main(w, common) ? -1 : 0;
}

/** gw_snap_of - The entry at @path as it was at the start, or NULL. */
static const GwSnap *gw_snap_of(const WpeGitWatch *w, const char *path)
{
 size_t i;

 for (i = 0; i < w->nsnaps; i++)
  if (strcmp(w->snaps[i].e.path, path) == 0)
   return &w->snaps[i];
 return NULL;
}

/** gw_host_add_place - Take the entries of one more folder the session may write into the start's record. */
static int gw_host_add_place(WpeGitWatch *w, const char *place)
{
 WpeGitScan s;
 GwSnap *bigger;
 size_t i;
 int rc = 0;

 if (gw_stack_add(&w->places, place) != 0 || wpe_git_scan(place, &s) != 0)
  return -1;
 bigger = realloc(w->snaps, (w->nsnaps + s.n + 1) * sizeof *bigger);
 if (!bigger) {
  wpe_git_scan_free(&s);
  return -1;
 }
 w->snaps = bigger;
 for (i = 0; i < s.n && rc == 0; i++)
  if (!gw_snap_of(w, s.v[i].path)) {
   gw_snap_one(w, &s.v[i]);
   rc = gw_host_note(w, &w->snaps[w->nsnaps - 1]);
  }
 w->scan.partial |= s.partial;
 wpe_git_scan_free(&s);
 return rc;
}

/* ---- what git could run, noted at the start and named when it is new ---------------------------------
   The hold is on the file or folder that was there: when the user's own git writes one anew, the command can
   write there.  Nothing is moved (it may be the user's); what was not there before is said, once. */

#define GW_WORKTREE_FOLDERS "worktrees"
#define GW_OWN_CONFIG       "config.worktree"

#define GW_SAME_LINES  3      /* how often one thing is named in a session: a command could change it for hours */
#define GW_ALL_LINES  40      /* and how many lines such things make in all */
#define GW_MORE_LINES " It is not named again while this session lasts."
#define GW_KEPT_MAX  100      /* how many things a session sets aside before it removes a commondir instead */

/** gw_told_times - How many lines have named @key? */
static int gw_told_times(const WpeGitWatch *w, const char *key)
{
 size_t i;
 int times = 0;

 for (i = 0; i < w->told.n; i++)
  times += strcmp(w->told.v[i], key) == 0;
 return times;
}

/**
 * gw_host_may_tell - May the thing @key be named once more?  @last: set when it is the last time.
 *
 * What the user gets: a command that changes a thing again and again cannot fill the pane, where the lines
 * that matter would be lost; the last line says that no more come.
 */
static int gw_host_may_tell(WpeGitWatch *w, const char *key, int *last)
{
 int before = gw_told_times(w, key);

 *last = 0;
 if (w->told.n >= GW_ALL_LINES || before >= GW_SAME_LINES)
  return 0;
 if (wpe_git_dirs_push(&w->told, key) != 0)
  return 0;
 if (w->told.n == GW_ALL_LINES) {
  gw_tell(w, "[AI] many things that git could run were added or changed since the session began. The rest is not "
             "named: look at the hooks and the config of the repositories here, new ones too, before you run git.");
  return 0;
 }
 *last = before == GW_SAME_LINES - 1;
 return 1;
}

/** What gw_host_program works on. */
typedef struct { WpeGitWatch *w; const char *dir; int tell; } GwProgram;

/** gw_program_hex - What tells one thing git could run from another: its name and its content. */
static void gw_program_hex(const char *what, const char *content, char hex[WPE_RUNHASH_HEX])
{
 WpeRunHashStream s;

 wpe_runhash_stream_begin(&s);
 wpe_runhash_stream_add(&s, what, strlen(what) + 1);
 wpe_runhash_stream_add(&s, content, strlen(content));
 wpe_runhash_stream_hex(&s, hex);
}

/** gw_host_program - One thing git could run in a repository: known, or noted now and, @tell, said. */
static int gw_host_program(const char *what, const char *content, void *data)
{
 GwProgram *g = data;
 char hex[WPE_RUNHASH_HEX], mark[WPE_PATH_SIZE], key[WPE_PATH_SIZE];
 int last;

 gw_program_hex(what, content, hex);
 if (wpe_path_join(mark, sizeof mark, g->dir, hex) != 0 || gw_stack_has(&g->w->progs, mark))
  return 0;
 if (g->tell) {
  if (wpe_path_join(key, sizeof key, g->dir, what) != 0 || !gw_host_may_tell(g->w, key, &last))
   return 0;                                    /* not noted either: the notes do not grow with the changes */
  gw_tellf(g->w, "[AI] %s: %s was added or changed since the session began, by you or by the command, and git may "
                 "run a program for it. Look at it before you run git there.%s", g->dir, what, last ? GW_MORE_LINES : "");
 }
 (void)gw_stack_add(&g->w->progs, mark);
 return 0;
}

/** gw_worktree_folder_next - The next own folder of a linked worktree of @dir that @d lists; 0 at the end. */
static int gw_worktree_folder_next(DIR *d, const char *dir, char *out, size_t n)
{
 char all[WPE_PATH_SIZE];
 struct dirent *e;

 while (d && (e = readdir(d)) != NULL)
  if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 &&
      wpe_path_join(all, sizeof all, dir, GW_WORKTREE_FOLDERS) == 0 && wpe_path_join(out, n, all, e->d_name) == 0)
   return 1;
 return 0;
}

/** gw_folder_list - The names of the folder @dir/@leaf, or NULL when there is none. */
static DIR *gw_folder_list(const char *dir, const char *leaf)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("a repository's folder");
 WpeReadOutcome outcome;
 char all[WPE_PATH_SIZE];

 return wpe_path_join(all, sizeof all, dir, leaf) == 0 ? wpe_read_folder(all, &ask, &outcome) : NULL;
}

/**
 * gw_host_programs - Look at what git could run in the main git folder @dir and in its linked worktrees' own
 * settings.  @tell: say what is not known yet.
 */
static void gw_host_programs(WpeGitWatch *w, const char *dir, int tell)
{
 GwProgram g = { w, dir, tell };
 char own[WPE_PATH_SIZE];
 DIR *d = gw_folder_list(dir, GW_WORKTREE_FOLDERS);

 (void)wpe_git_programs(dir, dir, gw_host_program, &g);
 while (gw_worktree_folder_next(d, dir, own, sizeof own))
  (void)wpe_git_programs(dir, own, gw_host_program, &g);
 if (d)
  closedir(d);
}

/** gw_changed_since - Was what @dir/@leaf leads to made or written since @since? */
static int gw_changed_since(const char *dir, const char *leaf, time_t since)
{
 char p[WPE_PATH_SIZE];
 struct stat st;

 return wpe_path_join(p, sizeof p, dir, leaf) == 0 && stat(p, &st) == 0 && st.st_ctime >= since;
}

/** gw_entry_changed_since - gw_changed_since for any name in the folder @dir/@leaf. */
static int gw_entry_changed_since(const char *dir, const char *leaf, time_t since)
{
 char all[WPE_PATH_SIZE];
 struct dirent *e;
 int changed = 0;
 DIR *d = wpe_path_join(all, sizeof all, dir, leaf) == 0 ? gw_folder_list(dir, leaf) : NULL;

 if (!d)
  return gw_changed_since(dir, leaf, since);       /* one that cannot be listed says so by its own time */
 while (!changed && (e = readdir(d)) != NULL)
  changed = strcmp(e->d_name, "..") != 0 && gw_changed_since(all, e->d_name, since);
 closedir(d);
 return changed;
}

/** gw_host_written - Has anything gw_host_programs reads in @dir been written since the session began? */
static int gw_host_written(const WpeGitWatch *w, const char *dir)
{
 char own[WPE_PATH_SIZE];
 int written = gw_changed_since(dir, "config", w->started) || gw_changed_since(dir, GW_OWN_CONFIG, w->started) ||
               gw_entry_changed_since(dir, "hooks", w->started);
 DIR *d = gw_folder_list(dir, GW_WORKTREE_FOLDERS);

 while (!written &&gw_worktree_folder_next(d, dir, own, sizeof own))
  written = gw_changed_since(own, GW_OWN_CONFIG, w->started);
 if (d)
  closedir(d);
 return written;
}

/** gw_host_dangling - Say once each held name of @dir that is a link to nothing: there is nothing to hold. */
static void gw_host_dangling(WpeGitWatch *w, const char *dir)
{
 const char *const *names = wpe_git_holdable_folders();
 char p[WPE_PATH_SIZE];
 struct stat st;
 int i;

 for (i = 0; names[i]; i++)
  if (wpe_path_join(p, sizeof p, dir, names[i]) == 0 && lstat(p, &st) == 0 && S_ISLNK(st.st_mode) &&
      stat(p, &st) != 0 && !gw_stack_has(&w->stuck, p)) {
   (void)gw_stack_add(&w->stuck, p);
   gw_tellf(w, "[AI] %s points to nothing and is not held from the command. Look at what it leads to before you "
               "run git there.", p);
  }
}

/* The record of a made name: its path, a last slash, and the numbers of the look at it. */
#define GW_MADE_NUMBERS_ROOM (WPE_SEEN_NUMBERS * (WPE_FMT_DIGITS(long long) + 1))

/** wpe_gitwatch_made - See we_gitwatch.h. */
void wpe_gitwatch_made(WpeGitWatch *w, const char *path)
{
 char mark[WPE_PATH_SIZE], numbers[GW_MADE_NUMBERS_ROOM + 1] = "";
 long long v[WPE_SEEN_NUMBERS];
 WpeSeen seen;
 size_t at = 0;
 int i;

 if (wpe_seen_look_name(path, 0, &seen) != 0 || (!S_ISDIR(wpe_seen_kind(&seen)) && !S_ISREG(wpe_seen_kind(&seen))))
  return;
 wpe_seen_to_numbers(&seen, v);
 for (i = 0; i < WPE_SEEN_NUMBERS; i++) {
  if (wpe_fmt_whole(numbers + at, sizeof numbers - at, "%lld:", v[i]) != WPE_FMT_OK)
   return;
  at += strlen(numbers + at);
 }
 if (WPE_FMT_WHOLE(mark, "%s/%s", path, numbers) == WPE_FMT_OK)
  (void)gw_stack_add(&w->made, mark);
}

/** gw_made_look - The look that the numbers @text of a made name's record stand for.  0, or -1. */
static int gw_made_look(const char *text, WpeSeen *s)
{
 long long v[WPE_SEEN_NUMBERS];
 char *end;
 int i;

 for (i = 0; i < WPE_SEEN_NUMBERS; i++) {
  v[i] = strtoll(text, &end, 10);
  if (end == text || *end != ':')
   return -1;
  text = end + 1;
 }
 wpe_seen_from_numbers(s, v);
 return 0;
}

/* Two sessions can go on in one repository, in two editors or in one.  The names made for the first are held by
   the second too, and a name that is removed is held by nobody: the last session that ends takes them away. */

/** gw_made_others - The marks of the names that the running sessions but @w record.  @out is freed by the caller. */
static void gw_made_others(const WpeGitWatch *w, WpeGitDirStack *out);

/** gw_made_is_here - Is the name of @mark in a git folder that was there when @w began? */
static int gw_made_is_here(const WpeGitWatch *w, const char *mark)
{
 char path[WPE_PATH_SIZE], dir[WPE_PATH_SIZE];
 size_t i;

 gw_dirname_of(mark, path);           /* off with the numbers, then with the name */
 gw_dirname_of(path, dir);
 if (gw_stack_has(&w->mains, dir))
  return 1;
 for (i = 0; i < w->nsnaps; i++)
  if (strcmp(w->snaps[i].e.gitdir, dir) == 0)
   return 1;
 return 0;
}

/** gw_made_share - Take over from the sessions that go on the names they made in the repositories of this one. */
static void gw_made_share(WpeGitWatch *w)
{
 WpeGitDirStack others;
 size_t i;

 gw_made_others(w, &others);
 for (i = 0; i < others.n; i++)
  if (gw_made_is_here(w, others.v[i]))
   (void)gw_stack_add(&w->made, others.v[i]);
 wpe_git_dirs_free(&others);
}

/** gw_host_take_back - Remove one name made for the session, when it is that one still and nobody used it. */
static void gw_host_take_back(WpeGitWatch *w, const char *mark)
{
 char path[WPE_PATH_SIZE], dir[WPE_PATH_SIZE], name[1][WPE_PATH_SIZE];
 WpeSeen then, now;
 dev_t was, is;
 char *slash;
 int pfd;

 if (wpe_path_copy(path, sizeof path, mark) != 0 || !(slash = strrchr(path, '/')))
  return;
 *slash = '\0';
 if (gw_made_look(slash + 1, &then) != 0)
  return;
 if (gw_anchor_of(w, path) < 0) {
  gw_dirname_of(path, dir);
  (void)gw_anchor_add(w, dir);
 }
 if (gw_parent_open(w, path, &pfd, name[0]) != 0)
  return;
 if (wpe_seen_look_at(pfd, name[0], 0, &now) == 0 && wpe_seen_same_but_disk(&then, &now, &was, &is)) {
  if (S_ISDIR(wpe_seen_kind(&now)))
   (void)wpe_write_folders_remove(pfd, name, 1);       /* leaves one that anything is in */
  else if (wpe_seen_size(&now) == 0 && wpe_seen_nlink(&now) == 1)
   (void)wpe_write_unlink_at(pfd, name[0]);
 }
 close(pfd);
}

static void gw_links_note(WpeGitWatch *w);
static void gw_host_name_link(WpeGitWatch *w, const char *common);

/** wpe_gitwatch_host - See we_gitwatch.h. */
int wpe_gitwatch_host(WpeGitWatch *w, const char *const *places, size_t n)
{
 char real[WPE_PATH_SIZE];
 size_t i;

 w->hosted = 1;
 w->next_hosted = gw_hosted;
 gw_hosted = w;
 for (i = 0; i < w->nsnaps; i++)
  if (gw_host_note(w, &w->snaps[i]) != 0)
   return -1;
 for (i = 0; i < n; i++)
  if (realpath(places[i], real) && gw_host_add_place(w, real) != 0)
   return -1;
 for (i = 0; i < w->mains.n; i++)
  gw_host_programs(w, w->mains.v[i], 0);
 gw_links_note(w);
 w->scan_due_ms = gw_now_ms() + GW_FIRST_SCAN_MS;
 gw_made_share(w);
 return 0;
}

/** gw_host_anchor - Hold the folder of @path open, unless it lies in one that is or is reached through a link. */
static void gw_host_anchor(WpeGitWatch *w, const char *path)
{
 char dir[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (gw_anchor_of(w, path) >= 0)
  return;
 gw_dirname_of(path, dir);
 if (realpath(dir, real) && strcmp(real, dir) == 0)
  (void)gw_anchor_add(w, dir);        /* no room left: gw_hold then says it was not moved */
}

/**
 * gw_host_hold - Set one thing aside that may lie in a folder written beside the workspace.
 * Its own folder is held open then; one reached through a link is left where it is and said.
 */
static int gw_host_hold(WpeGitWatch *w, const char *path, const char *why)
{
 gw_host_anchor(w, path);
 return gw_hold(w, path, why);
}

/**
 * gw_host_drop - Remove the commondir at @path, one of a kind that was set aside and named often enough.
 *
 * What the user gets: a command that makes it again for hours does not fill the disk with copies of it.
 * Return: 1 when it is gone; 0 for a folder, which is set aside like the first ones.
 */
static int gw_host_drop(WpeGitWatch *w, const char *path)
{
 char name[WPE_PATH_SIZE];
 int pfd, gone;

 gw_host_anchor(w, path);
 if (gw_parent_open(w, path, &pfd, name) != 0)
  return 0;
 gone = wpe_write_unlink_at(pfd, name) == 0;
 close(pfd);
 return gone;
}

/** gw_host_open_up - Give the owner back the write of a folder of his that the session took it from. */
static void gw_host_open_up(const char *folder)
{
 WpeModeKept kept;
 struct stat st;

 if (lstat(folder, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() && (st.st_mode & S_IRWXU) != S_IRWXU)
  (void)wpe_write_add_perm(folder, NULL, S_IRWXU, &kept);
}

/**
 * gw_host_take_commondir - Set aside the commondir of @gitdir when one is there.  One that cannot be moved is
 * said once and at once, and tried again at each look without a word until it goes.
 */
static int gw_host_take_commondir(WpeGitWatch *w, const char *gitdir)
{
 char p[WPE_PATH_SIZE];
 WpeGitSayFn say = w->say;
 int stuck, held, last = 0;

 if (!gw_has_commondir(gitdir, p, sizeof p))
  return 0;
 gw_host_open_up(gitdir);
 gw_host_open_up(p);                 /* a folder moves only when it can be written */
 stuck = gw_stack_has(&w->stuck, p);
 if (!stuck && (gw_told_times(w, p) >= GW_SAME_LINES || w->nheld >= GW_KEPT_MAX) && gw_host_drop(w, p))
  return 1;
 if (stuck || !gw_host_may_tell(w, p, &last))
  w->say = NULL;
 held = gw_host_hold(w, p, GW_HOST_COMMONDIR_WHY);
 if (last)
  gw_tellf(w, "[AI] %s is made again and again. Each further one is taken away without another line.", p);
 w->say = say;
 if (!held && !stuck) {
  (void)gw_stack_add(&w->stuck, p);
  gw_tellf(w, "[AI] %s could not be set aside, and your next git there follows it. Remove it before you run git "
              "there.", p);
 } else if (held && stuck) {
  gw_tellf(w, "[AI] set aside: %s (%s).", p, GW_HOST_COMMONDIR_WHY);
 }
 return held;
}

/**
 * gw_host_place_commondir - The same for the .git folder a written place has now, a repository made meanwhile
 * too.  A linked worktree has a .git file, so a folder of that name is never one that needs its commondir.
 */
static void gw_host_place_commondir(WpeGitWatch *w, const char *place)
{
 char entry[WPE_PATH_SIZE];
 const GwSnap *s;
 struct stat st;

 if (wpe_git_entry_path(place, entry, sizeof entry) != 0 || lstat(entry, &st) != 0 || !S_ISDIR(st.st_mode))
  return;
 s = gw_snap_of(w, entry);
 if (!s || s->ino != st.st_ino || s->dev != st.st_dev)     /* one that was there is in the list of the start */
  (void)gw_host_take_commondir(w, entry);
}

/**
 * gw_host_sweep - What has appeared in the repositories of the start: a commondir, a link to nothing at a held
 * name, and what git could run.  @all: read each one again, else only those written since the start.
 */
static void gw_host_sweep(WpeGitWatch *w, int all)
{
 size_t i;

 for (i = 0; i < w->mains.n; i++) {
  (void)gw_host_take_commondir(w, w->mains.v[i]);
  gw_host_dangling(w, w->mains.v[i]);
  if (all || gw_host_written(w, w->mains.v[i]))
   gw_host_programs(w, w->mains.v[i], 1);
 }
 gw_host_place_commondir(w, w->root);
 for (i = 0; i < w->places.n; i++)
  gw_host_place_commondir(w, w->places.v[i]);
}

/** gw_host_deleted - Is the .git folder that was there at the start deleted, not only moved? */
static int gw_host_deleted(const GwSnap *s)
{
 struct stat st;

 return s->old_fd1 > 0 &&fstat(s->old_fd1 - 1, &st) == 0 && st.st_nlink == 0;
}

/** gw_host_identity - A .git folder that is a file or a link now: set aside only when the old one is deleted. */
static void gw_host_identity(WpeGitWatch *w)
{
 size_t i;

 for (i = 0; i < w->nsnaps; i++) {
  const GwSnap *s = &w->snaps[i];
  struct stat st;

  if (s->e.outside || !S_ISDIR(s->mode) || s->e.kind != WPE_GIT_FOLDER || lstat(s->e.path, &st) != 0 ||
      S_ISDIR(st.st_mode))
   continue;
  if (gw_host_deleted(s))
   (void)gw_host_hold(w, s->e.path, GW_HOST_REPLACED_WHY);
  else
   gw_tellf(w, "[AI] %s is no longer the folder that was there. It is kept as it is: look where it leads before "
               "you run git there.", s->e.path);
 }
}

/**
 * gw_host_is_new - Is the entry @e, which leads to @gitdir and @common now, one that was not there at the start,
 * or one that led elsewhere then?
 */
static int gw_host_is_new(const WpeGitWatch *w, const WpeGitEntry *e, const char *gitdir, const char *common)
{
 const GwSnap *s = gw_snap_of(w, e->path);
 struct stat st;

 if (lstat(e->path, &st) != 0)
  return 0;
 if (s)
  return st.st_ino != s->ino || st.st_dev != s->dev || strcmp(s->e.gitdir, e->gitdir) != 0 ||
         gw_changed_since(gitdir, "commondir", w->started);
 if (!gitdir[0])
  return st.st_ctime >= w->started;                /* a .git file nobody can read, now or at the start */
 /* the start's scan does not report an inner one: what was written since tells */
 return !e->inner || gw_changed_since(gitdir, GW_HEAD, w->started) || gw_changed_since(gitdir, "commondir", w->started) ||
        gw_host_written(w, gitdir) || (common[0] && gw_host_written(w, common));
}

/** gw_host_was_there - Is @common the folder of a repository that was there at the start? */
static int gw_host_was_there(const WpeGitWatch *w, const char *common)
{
 size_t i;

 for (i = 0; i < w->nsnaps; i++)
  if (strcmp(w->snaps[i].e.common, common) == 0)
   return 1;
 return 0;
}

/**
 * gw_host_name_new - Name, once, one new repository that could run a program.
 * Git takes the settings from where a commondir leads, in a git folder of any kind, so that is looked at.  One
 * that leads to a repository of the start is a new worktree of it when that repository keeps the folder;
 * any other has settings of its own that nobody has looked at.
 */
static void gw_host_name_new(WpeGitWatch *w, const WpeGitEntry *e)
{
 char what[GW_NAME_MAX + 64], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE], where[WPE_PATH_SIZE];
 const char *once;
 int last, led;

 if (e->kind == WPE_GIT_FOLDER && !gw_snap_of(w, e->path))
  (void)gw_host_take_commondir(w, e->path);
 led = wpe_git_follow(e->path, gitdir, common);
 if (led == 0 || !gw_host_is_new(w, e, gitdir, common))
  return;
 if (led > 0 && gw_host_was_there(w, common)) {
  if (strcmp(common, gitdir) == 0 || wpe_git_is_worktree_of(gitdir, common) ||
      wpe_path_copy(common, sizeof common, gitdir) != 0)
   return;
 }
 once = wpe_git_is_worktree_of(gitdir, common) ? common : e->path;
 if (gw_stack_has(&w->named, once))
  return;
 if (led < 0)
  WPE_FMT_SHOWN(what, "%s (not read)", gitdir[0] ? "its commondir" : "its .git file");
 else if (!wpe_git_runs_programs(common, gitdir, what, sizeof what)) {
  gw_host_name_link(w, common);
  return;
 }
 (void)gw_stack_add(&w->named, once);
 if (!gw_host_may_tell(w, once, &last))
  return;
 if (e->top[0] && wpe_path_copy(where, sizeof where, e->top) != 0)
  where[0] = '\0';
 if (!e->top[0] && e->kind == WPE_GIT_LINK)
  gw_dirname_of(e->path, where);
 else if (!e->top[0] && wpe_path_copy(where, sizeof where, e->path) != 0)
  where[0] = '\0';
 gw_tellf(w, "[AI] new repository %s runs programs of its own: %s. It is kept as it is; look at it before you "
             "run git there.", where, what);
}

/* ---- links that came into git's data -------------------------------------------------------------------
   Git writes its reflogs, its refs and the message of a commit through a link that lies at their place, and the
   words of such a line can be the command's.  The engine has to write those folders for its commits, so a link
   that it lays there is taken away again.  The links of the start stay: they are the user's. */

#define GW_LINK_MARK     (2 * WPE_PATH_SIZE + 4)   /* a link's path, two slashes, where it leads */
#define GW_LINK_EVERY_MS 5000   /* from the end of one look to the next */
#define GW_LINK_PART_MS  10     /* how long a part of one may keep the editor from the user's keys */
#define GW_LINKS_SAID    10     /* the links of a session that get a line of their own */
#define GW_LINK_EMACS    ".#"   /* the lock Emacs lays beside a file it edits; git takes no ref of such a name */
#define GW_LINKS_WRITTEN 10000  /* the removed links of a session that the ledger names */
#define GW_LINK_NEW_MAX  20000  /* names read in a repository that is new, each time the workspace is looked through */
#define GW_LINK_KEPT_WHY "git does not work here without that name, so it is kept as it is. Look where it leads " \
                         "before you run git there."
#define GW_LINK_HEAD_WHY "git finds no repository here until it is a file again, one line such as " \
                         "\"ref: refs/heads/main\". It is kept as it is."
#define GW_LINK_TOOL_WHY "git itself does not use that folder, so it is kept as it is. Look where it leads before you " \
                         "run the program that does."

#define GW_LINK_ANNEX "annex"         /* the store of git-annex, at the top of a git folder */

/* One link as a look finds it: @name in the folder @dir, @path whole, below the git folder @top. */
typedef struct {
 const char *top, *dir, *name, *path;
} GwLinkAt;

/* What a look does with each link.  Return: 0, or -1 when it could not be dealt with. */
typedef int (*GwLinkFn)(WpeGitWatch *w, const GwLinkAt *at);

/** gw_link_in_linked - Is @dir the folder that the git folder @top keeps for one linked worktree? */
static int gw_link_in_linked(const char *top, const char *dir)
{
 static const char below[] = "/worktrees/";
 size_t n = strlen(top), b = sizeof below - 1;

 return strncmp(dir, top, n) == 0 && strncmp(dir + n, below, b) == 0 && dir[n + b] && !strchr(dir + n + b, '/');
}

/** gw_link_at_top - Is @dir where git keeps HEAD and its like: the git folder itself or a linked worktree's? */
static int gw_link_at_top(const char *top, const char *dir)
{
 return strcmp(top, dir) == 0 || gw_link_in_linked(top, dir);
}

/**
 * gw_link_is_tools - Is @name, at the top of a git folder, a folder's name that git itself does not use?
 * Other programs keep folders of their own there; git follows no link in them.
 * Git's files count too: what a link leads to can be a folder today and a file tomorrow.  A name with a capital letter
 * (MERGE_MSG) or a dot (gc.log, config.worktree, each .lock) is git's.  The stores of git-lfs and git-annex are
 * written by every add and checkout of a file they filter.
 */
static int gw_link_is_tools(const char *name)
{
 static const char *const gits[] = { "logs", "refs", "objects", "reftable", "worktrees", "modules", "hooks", "info",
                                     "rebase-merge", "rebase-apply", "sequencer", "rr-cache", "branches", "remotes",
                                     "lost-found", "fsmonitor--daemon", "svn", "common", "config", "description",
                                     "index", "packed-refs", "shallow", "commondir", "gitdir", "locked",
                                     "rebased-patches", "subtree-cache", "gitweb", "archimport", "cvs-authors",
                                     "cvs-revisions", "lfs", GW_LINK_ANNEX, NULL };

 return !gw_in_list(gits, name) && strpbrk(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ.") == NULL;
}

/** gw_link_mark - The record of one link: two looks give the same one only for the same place and target.  0 or -1. */
static int gw_link_mark(char out[GW_LINK_MARK], const char *path, const char *target)
{
 return wpe_fmt_whole(out, GW_LINK_MARK, "%s//%s", path, target) == WPE_FMT_OK ? 0 : -1;
}

/** gw_link_cmp - The order of the records. */
static int gw_link_cmp(const void *a, const void *b)
{
 return strcmp(*(char *const *)a, *(char *const *)b);
}

/** gw_links_sort - Put the links of the start in the order gw_link_was_there looks them up in. */
static void gw_links_sort(WpeGitWatch *w)
{
 if (w->links.n > 1)
  qsort(w->links.v, w->links.n, sizeof *w->links.v, gw_link_cmp);
}

/** gw_link_was_there - Did the link @path lead to @target already when the session began? */
static int gw_link_was_there(const WpeGitWatch *w, const char *path, const char *target)
{
 char mark[GW_LINK_MARK], *key = mark;

 if (gw_link_mark(mark, path, target) != 0)
  return 0;
 return w->links.n > 0 && bsearch(&key, w->links.v, w->links.n, sizeof *w->links.v, gw_link_cmp) != NULL;
}

/** gw_link_is_named_elsewhere - Is @name, at the top of a git folder, one that the look at git's programs names? */
static int gw_link_is_named_elsewhere(const char *name)
{
 return gw_in_list(wpe_git_holdable_folders(), name) || gw_in_list(wpe_git_holdable_files(0), name);
}

/**
 * gw_link_is_gits - Is a link of git's own or of an editor's, which leads the user's git nowhere else?
 * With core.preferSymlinkRefs git makes HEAD a link to refs/heads/NAME: it stays below the folder it lies in.
 */
static int gw_link_is_gits(const char *name, const char *target)
{
 return strncmp(name, GW_LINK_EMACS, strlen(GW_LINK_EMACS)) == 0 ||
        (gw_symref_target_ok(target) && !gw_has_dotdot(target, strlen(target)));
}

/**
 * gw_link_is_his - After a kill: was the link made after the command was over, so by the user?
 *
 * Nothing in a link tells whose it is, as a hook does in a .git, so the date has to be a proof.  Only the process
 * beside the command gives one: an editor that hung, or whose engine was between two turns, gave its last sign long
 * before the engine ended.  The margin is for the programs inside, which end a little after the sandbox.
 */
static int gw_link_is_his(WpeGitWatch *w, const char *path)
{
 WpeSeenMoment over;
 WpeSeen look;
 char dir[WPE_PATH_SIZE];

 if (gw_over_since(w, &over) != WPE_GIT_SIGN_OVER)
  return 0;
 over.moment_at.tv_sec += GW_SIGN_MARGIN_S;
 gw_dirname_of(path, dir);            /* the disk the link lies on, not the one it leads to */
 return !WPE_PLATFORM_BIRTH_SET_ANY && wpe_seen_look_name(path, 0, &look) == 0 && wpe_seen_birth_told(&look) &&
        !wpe_seen_made_before(&look, &over) && wpe_seen_disk_stamps_here(dir);
}

/** gw_link_end - Where the link @path really leads, when that is below the git folder @top: the place there, else NULL. */
static const char *gw_link_end(const char *top, const char *path, char real[WPE_PATH_SIZE])
{
 size_t n = strlen(top);

 return realpath(path, real) && strncmp(real, top, n) == 0 && real[n] == '/' ? real + n + 1 : NULL;
}

/** gw_link_is_tools_own - Does the link lead to a folder that another program keeps in the same git folder? */
static int gw_link_is_tools_own(const GwLinkAt *at)
{
 char real[WPE_PATH_SIZE], first[WPE_PATH_SIZE];
 const char *end = gw_link_end(at->top, at->path, real);

 if (!end || WPE_FMT_WHOLE(first, "%.*s", (int)strcspn(end, "/"), end) != WPE_FMT_OK)
  return 0;
 return gw_link_is_tools(first);
}

/** gw_link_is_annexs - Is it the link git-annex makes in a linked worktree's folder, to the store in the main one? */
static int gw_link_is_annexs(const GwLinkAt *at)
{
 char real[WPE_PATH_SIZE];
 const char *end = strcmp(at->name, GW_LINK_ANNEX) == 0 ? gw_link_end(at->top, at->path, real) : NULL;

 return end && strcmp(end, GW_LINK_ANNEX) == 0;
}

/** gw_link_is_to_folder - Does the link @path lead to a folder that is there? */
static int gw_link_is_to_folder(const char *path)
{
 struct stat st;

 return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/** gw_link_keep - Name once, with the reason @why, a link that is not taken away; nothing is moved. */
static void gw_link_keep(WpeGitWatch *w, const char *path, const char *target, const char *why)
{
 if (gw_stack_has(&w->stuck, path))
  return;
 (void)gw_stack_add(&w->stuck, path);
 gw_tellf(w, "[AI] %s became a link to %s while the engine ran: %s", path, target, why);
}

/** gw_link_drop - Remove the link @path; the ledger keeps its place and @target, which is all that a link holds. */
static int gw_link_drop(WpeGitWatch *w, const char *path, const char *target)
{
 if (w->links_dropped < GW_LINKS_WRITTEN)
  gw_ledger(w, "-", 'l', path, target);
 w->links_dropped++;
 return gw_host_drop(w, path);
}

/**
 * gw_link_take - Set aside the link @path, which leads to @target and came while the engine ran.
 *
 * What the user gets: his next commit writes no line through it.  The first ones are named, each once.  After many
 * the further ones are removed and only written down, so that an engine that lays them for hours fills neither the
 * pane nor the disk, and a link of the user's own among them can be made again.
 */
static void gw_link_take(WpeGitWatch *w, const char *path, const char *target)
{
 char why[WPE_PATH_SIZE + 96], dir[WPE_PATH_SIZE];
 WpeGitSayFn say = w->say;
 int stuck = gw_stack_has(&w->stuck, path), held;

 gw_dirname_of(path, dir);
 gw_host_open_up(dir);                /* a name moves only out of a folder that can be written */
 if (stuck || w->links_taken >= GW_LINKS_SAID)
  w->say = NULL;
 WPE_FMT_SHOWN(why, "a link to %s that came while the engine ran, and git would follow it", target);
 held = (w->nheld >= GW_KEPT_MAX && gw_link_drop(w, path, target)) || gw_host_hold(w, path, why);
 w->say = say;
 if (!held)
  (void)gw_stack_add(&w->stuck, path);
 else if (++w->links_taken == GW_LINKS_SAID)
  gw_tellf(w, "[AI] more links than these may have come into git's data. Each further one is taken away without "
              "another line; the file ledger in %s says where it lay and where it led.", w->held_dir);
}

/** gw_link_target - Where the link @path says it leads.  Return: 0, or -1 when it is no link any more. */
static int gw_link_target(const char *path, char target[WPE_PATH_SIZE])
{
 ssize_t n = readlink(path, target, WPE_PATH_SIZE - 1);

 if (n < 0)
  return -1;
 target[n] = '\0';
 return 0;
}

/** gw_link_judge - A GwLinkFn while the session goes on and at its end: what becomes of a link that is new. */
static int gw_link_judge(WpeGitWatch *w, const GwLinkAt *at)
{
 char target[WPE_PATH_SIZE];
 int at_main = strcmp(at->top, at->dir) == 0, at_top = gw_link_at_top(at->top, at->dir);

 if (gw_link_target(at->path, target) != 0)
  return 0;
 if (gw_link_was_there(w, at->path, target) || gw_link_is_gits(at->name, target) ||
     (at_main && gw_link_is_named_elsewhere(at->name)) || (at_top && gw_link_is_annexs(at)) ||
     gw_link_is_his(w, at->path))
  return 0;
 if (at_top && strcmp(at->name, GW_HEAD) == 0)
  gw_link_keep(w, at->path, target, GW_LINK_HEAD_WHY);
 else if (at_main && (strcmp(at->name, GW_REFS) == 0 || strcmp(at->name, GW_OBJECTS) == 0))
  gw_link_keep(w, at->path, target, GW_LINK_KEPT_WHY);
 else if (!at_top || !gw_link_is_tools(at->name) || !gw_link_is_to_folder(at->path))
  gw_link_take(w, at->path, target);
 else if (!gw_link_is_tools_own(at))
  gw_link_keep(w, at->path, target, GW_LINK_TOOL_WHY);
 return 0;
}

/** gw_link_note - A GwLinkFn for the start: the link is the user's and is kept in the list of those. */
static int gw_link_note(WpeGitWatch *w, const GwLinkAt *at)
{
 char target[WPE_PATH_SIZE], mark[GW_LINK_MARK];

 if (gw_link_target(at->path, target) != 0 || gw_link_mark(mark, at->path, target) != 0)
  return -1;
 return wpe_git_dirs_push(&w->links, mark);
}

/** gw_link_find - A GwLinkFn for a repository that is new: keep the first link that leads git out of it. */
static int gw_link_find(WpeGitWatch *w, const GwLinkAt *at)
{
 char target[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (w->link_found || gw_link_target(at->path, target) != 0 || gw_link_is_gits(at->name, target) ||
     gw_link_end(at->top, at->path, real))
  return 0;
 w->link_found = strdup(at->path);
 return w->link_found ? 0 : -1;
}

/**
 * gw_link_is_fan - Is the entry one of the 256 folders of loose objects, of git or of git-lfs?
 * Git makes each file in them under a new name of its own and never writes one that is there, so a link in them
 * takes nothing out.  They hold most of the names of a large repository.  A branch can have a folder "objects" too:
 * only the place below the git folder itself tells.
 */
static int gw_link_is_fan(const GwLinkAt *at)
{
 const char *below = at->dir + strlen(at->top);

 return (strcmp(below, "/" GW_OBJECTS) == 0 || strcmp(below, "/lfs/" GW_OBJECTS) == 0) && strlen(at->name) == 2 &&
        strspn(at->name, "0123456789abcdef") == 2;
}

/**
 * gw_link_goes_below - Is the folder @name in @dir one to look through?
 * A main folder has a look of its own, and what lies in hooks and info is named by the look at git's programs.
 * What another program keeps beside git's own data can be huge, and git goes nowhere in it.
 */
static int gw_link_goes_below(const WpeGitWatch *w, const GwLinkAt *at)
{
 if (strcmp(at->top, at->dir) == 0 && (strcmp(at->name, "hooks") == 0 || strcmp(at->name, "info") == 0))
  return 0;
 if (gw_link_is_fan(at) || (gw_link_at_top(at->top, at->dir) &&
                            (gw_link_is_tools(at->name) || strcmp(at->name, GW_LINK_ANNEX) == 0)))
  return 0;
 return !gw_stack_has(&w->mains, at->path);
}

/** gw_link_kind - The kind of the entry @e of the open folder @d as a mode; 0 when it is gone. */
static mode_t gw_link_kind(DIR *d, const struct dirent *e)
{
 struct stat st;

#ifdef DT_UNKNOWN                     /* most file systems give the kind with the name: no question for each file */
 if (e->d_type == DT_LNK)
  return S_IFLNK;
 if (e->d_type == DT_DIR)
  return S_IFDIR;
 if (e->d_type != DT_UNKNOWN)
  return S_IFREG;                     /* a file or a pipe: neither is looked at */
#endif
 return fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 ? st.st_mode & S_IFMT : 0;
}

/** gw_link_list - Open the folder @dir, itself no link, for its names; one the engine shut is opened up first. */
static DIR *gw_link_list(const char *dir)
{
 int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 DIR *d;

 if (fd < 0 && errno == EACCES) {
  gw_host_open_up(dir);
  fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 }
 d = fd < 0 ? NULL : fdopendir(fd);
 if (!d && fd >= 0)
  close(fd);
 return d;
}

/**
 * gw_link_folder - Look at the names of one folder below the main folder @top, and put its folders on the list.
 * @todo: that list; @seen: counts the names; @fn: gets each link.
 * Return: 0, or -1 when something in it was not seen.
 */
static int gw_link_folder(WpeGitWatch *w, const char *top, const char *dir, WpeGitDirStack *todo, size_t *seen,
                          GwLinkFn fn)
{
 char path[WPE_PATH_SIZE];
 struct dirent *e;
 DIR *d = gw_link_list(dir);
 int rc = 0;

 if (!d)
  return errno == ENOENT || errno == ENOTDIR || errno == ELOOP ? 0 : -1;     /* it went since its name was read */
 while ((e = readdir(d)) != NULL) {
  const GwLinkAt at = { top, dir, e->d_name, path };
  mode_t kind;

  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
   continue;
  ++*seen;
  kind = gw_link_kind(d, e);
  if (!S_ISLNK(kind) && !S_ISDIR(kind))
   continue;
  if (wpe_path_join(path, sizeof path, dir, e->d_name) != 0)
   rc = -1;
  else if (S_ISLNK(kind))
   rc |= fn(w, &at);
  else if (gw_link_goes_below(w, &at))
   rc |= wpe_git_dirs_push(todo, path);
 }
 closedir(d);
 return rc;
}

/**
 * gw_host_name_link - Name, once, a link in the data of the new repository @common that leads git out of it.
 * Nothing is taken from it: a clone or a work folder that the user made meanwhile may have links of its own.
 */
static void gw_host_name_link(WpeGitWatch *w, const char *common)
{
 WpeGitDirStack todo = { 0 };
 char target[WPE_PATH_SIZE], *dir;
 size_t seen = 0;
 int last;

 if (wpe_git_dirs_push(&todo, common) != 0)
  return;
 while (todo.n > 0 && !w->link_found && seen <= GW_LINK_NEW_MAX) {
  dir = todo.v[--todo.n];
  (void)gw_link_folder(w, common, dir, &todo, &seen, gw_link_find);
  free(dir);
 }
 wpe_git_dirs_free(&todo);
 if (w->link_found && !gw_stack_has(&w->named, w->link_found) && gw_link_target(w->link_found, target) == 0) {
  (void)gw_stack_add(&w->named, w->link_found);
  if (gw_host_may_tell(w, w->link_found, &last))
   gw_tellf(w, "[AI] the new repository %s has a link in git's data: %s leads to %s, and git there would follow it. "
               "It is kept as it is; look at it before you run git there.", common, w->link_found, target);
 }
 free(w->link_found);
 w->link_found = NULL;
}

/** gw_links_begin - Begin a look at the main folders from the first one. */
static void gw_links_begin(WpeGitWatch *w)
{
 wpe_git_dirs_free(&w->link_todo);
 w->link_main = w->link_seen = 0;
 w->link_missed = 0;
 w->link_going = 1;
}

/** gw_links_step - Look at one more folder.  @fn: gets each link.  Return: 1, or 0 when none is left. */
static int gw_links_step(WpeGitWatch *w, GwLinkFn fn)
{
 char *dir;

 if (w->link_todo.n == 0 && (w->link_main >= w->mains.n ||
                             wpe_git_dirs_push(&w->link_todo, w->mains.v[w->link_main++]) != 0))
  return 0;
 dir = w->link_todo.v[--w->link_todo.n];
 if (gw_link_folder(w, w->mains.v[w->link_main - 1], dir, &w->link_todo, &w->link_seen, fn) != 0)
  w->link_missed = 1;
 free(dir);
 if (w->link_seen <= GW_WALK_ENTRIES)
  return 1;
 w->link_missed = 1;
 return 0;
}

/**
 * gw_links_on - Go on with the look for @ms milliseconds (0: to its end).  @fn: gets each link.
 * Return: 1 when more is left, else 0; w->link_missed then tells whether something was not seen.
 */
static int gw_links_on(WpeGitWatch *w, long ms, GwLinkFn fn)
{
 long long until = gw_now_ms() + ms;

 while (gw_links_step(w, fn))
  if (ms && gw_now_ms() >= until)
   return 1;
 return 0;
}

/** gw_links_short - Say once that not every folder of git's data was looked through for links. */
static void gw_links_short(WpeGitWatch *w)
{
 if (w->link_short)
  return;
 w->link_short = 1;
 gw_tell(w, "[AI] git's data here is too large, or has a folder that cannot be read: a link that the engine leaves "
            "in it may not be found. Look for links in the .git folder before you run git there.");
}

/** gw_links_note - Keep the links that are in git's data as the session begins. */
static void gw_links_note(WpeGitWatch *w)
{
 gw_links_begin(w);
 (void)gw_links_on(w, 0, gw_link_note);
 w->links_known = !w->link_missed;
 w->link_going = 0;
 w->link_due_ms = gw_now_ms() + GW_LINK_EVERY_MS;
 gw_links_sort(w);
}

/** gw_links_when_due - While the session goes on: a part of the look for links, which begins again after a while. */
static void gw_links_when_due(WpeGitWatch *w)
{
 if (!w->links_known) {
  gw_links_short(w);
  return;
 }
 if (!w->link_going && gw_now_ms() < w->link_due_ms)
  return;
 if (!w->link_going)
  gw_links_begin(w);
 if (gw_links_on(w, GW_LINK_PART_MS, gw_link_judge))
  return;
 if (w->link_missed)
  gw_links_short(w);
 w->link_going = 0;
 w->link_due_ms = gw_now_ms() + GW_LINK_EVERY_MS;
}

/** gw_links_last - The whole look at the session's end, or at the next start after a kill. */
static void gw_links_last(WpeGitWatch *w)
{
 if (!w->links_known) {
  if (w->began)
   gw_links_short(w);
  return;                             /* the record of an older editor names no links: none can be told from his */
 }
 gw_links_sort(w);
 gw_links_begin(w);
 (void)gw_links_on(w, 0, gw_link_judge);
 if (w->link_missed)
  gw_links_short(w);
 w->link_going = 0;
}

/* The look ends at its bound and at each folder of another device, a mounted one: small projects have those too. */
#define GW_SHORT_LINE \
 "[AI] this workspace is larger than the editor checks for git repositories, or has a folder of another disk or of " \
 "the network in it: repositories the editor did not look at are not protected and new ones there are not reported."

/** gw_host_tell_short - Say once that a bound or a mounted folder stopped the look. */
static void gw_host_tell_short(WpeGitWatch *w)
{
 if (w->short_said)
  return;
 w->short_said = 1;
 gw_tell(w, GW_SHORT_LINE);
}

/** gw_host_tell_missed - Say, once each, what a look that ended with @rc did not see. */
static void gw_host_tell_missed(WpeGitWatch *w, const WpeGitScan *found, int rc)
{
 if (rc < 0 || found->partial)
  gw_host_tell_short(w);
 if (!found->shut || gw_stack_has(&w->stuck, found->shut))
  return;
 (void)gw_stack_add(&w->stuck, found->shut);
 gw_tellf(w, "[AI] %s cannot be listed, so a new repository in it is not reported. Look at it before you run git "
             "there.", found->shut);
}

/**
 * gw_host_new_part - Go on for @ms milliseconds (0: to the end) with the look at one written folder, and name
 * its new repositories when the look is whole.  Return: 1 when more is left, else 0.
 */
static int gw_host_new_part(WpeGitWatch *w, long ms)
{
 size_t i;
 int rc = wpe_git_walk_on(&w->walk, ms);

 if (rc > 0)
  return 1;
 for (i = 0; rc == 0 && i < w->walk.found.n; i++)
  gw_host_name_new(w, &w->walk.found.v[i]);
 gw_host_tell_missed(w, &w->walk.found, rc);
 wpe_git_walk_free(&w->walk);
 return 0;
}

/** gw_host_new_begin - Begin the look at the next folder written: the workspace, then the others.  0 after the last. */
static int gw_host_new_begin(WpeGitWatch *w)
{
 while (w->walk_next <= w->places.n) {
  const char *place = w->walk_next ? w->places.v[w->walk_next - 1] : w->root;

  w->walk_next++;
  if (wpe_git_walk_begin(&w->walk, place) == 0)
   return 1;
  wpe_git_walk_free(&w->walk);
 }
 w->walk_next = 0;
 return 0;
}

/** gw_host_new - Name the new repositories of the workspace and of the other folders written. */
static void gw_host_new(WpeGitWatch *w)
{
 wpe_git_walk_free(&w->walk);         /* one that was going on is made anew, whole */
 w->walk_next = 0;
 while (gw_host_new_begin(w))
  (void)gw_host_new_part(w, 0);
 w->walking = 0;
}

/**
 * gw_host_new_when_due - The same while the session goes on: a short part of the look each time, so that a large
 * project or a slow disk never holds the user's typing.
 */
static void gw_host_new_when_due(WpeGitWatch *w)
{
 if (!w->walking && gw_now_ms() < w->scan_due_ms)
  return;
 if (!w->walking)
  w->walking = gw_host_new_begin(w);
 if (w->walking && !gw_host_new_part(w, GW_SCAN_PART_MS))
  w->walking = gw_host_new_begin(w);
 if (!w->walking)
  w->scan_due_ms = gw_now_ms() + GW_SCAN_EVERY_MS;
}

/* ---- files of the project that the user's git runs or reads -------------------------------------------
   A hooks folder or an included file can lie among the project's own files, which the command writes.  The
   review shows what a turn changed; a program it left can change one later, and the user's git runs it then.
   Each such change is named once.  Nothing is moved or put back: the user may be the one who wrote. */

#define GW_RUN_PART_MS    10   /* how long one part of the look may keep the editor from the user's keys */
#define GW_RUN_EXEC_BITS  0111
#define GW_RUN_TEXT_MAX   (1024 * 1024)   /* a larger file is known by its size and times: reading it stops the keys */
#define GW_RUN_ENTRIES    5000 /* names read in one hooks folder */
#define GW_RUN_NOTE       0   /* a turn has ended: what the files are now is what he knows */
#define GW_RUN_LOOK       1    /* a difference is named when a second look finds it too */
#define GW_RUN_LAST       2    /* no other look follows: a difference is named now */

typedef struct { char *path; int folder; } GwRunPlace;

static GwRunPlace gw_run_places[GW_RUN_PLACES];
static size_t gw_run_nplaces;
static int gw_run_places_full;         /* git named more places than are kept */
static unsigned gw_run_turn = 1;       /* one more after each turn */
static int gw_turn_on;                 /* a turn is running: what changes is the review's to show */

/** wpe_gitwatch_run_place - See we_gitwatch.h. */
void wpe_gitwatch_run_place(const char *path, int folder)
{
 size_t i;

 for (i = 0; i < gw_run_nplaces; i++)
  if (gw_run_places[i].folder == folder && strcmp(gw_run_places[i].path, path) == 0)
   return;
 if (gw_run_nplaces >= GW_RUN_PLACES)
  gw_run_places_full = 1;
 else if ((gw_run_places[gw_run_nplaces].path = strdup(path)) != NULL)
  gw_run_places[gw_run_nplaces++].folder = folder;
}

/** gw_below - The rest of @path below the folder @dir, or NULL when it does not lie below it. */
static const char *gw_below(const char *path, const char *dir)
{
 size_t n = strlen(dir);

 return n > 1 && strncmp(path, dir, n) == 0 && path[n] == '/' ? path + n + 1 : NULL;
}

/** gw_run_is_of_name - Is @rest, a name in a git folder, @name or below it? */
static int gw_run_is_of_name(const char *rest, const char *name)
{
 size_t n = strlen(name);

 return strncmp(rest, name, n) == 0 && (rest[n] == '\0' || rest[n] == '/');
}

/** gw_run_is_peeked - Is @path one the look at the git folders names already: their hooks and settings? */
static int gw_run_is_peeked(const WpeGitWatch *w, const char *path)
{
 static const char *const looked_at[] = { "hooks", "config", GW_OWN_CONFIG, GW_WORKTREE_FOLDERS };
 size_t i, k;

 for (i = 0; i < w->mains.n; i++) {
  const char *rest = gw_below(path, w->mains.v[i]);

  for (k = 0; rest && k < sizeof looked_at / sizeof *looked_at; k++)
   if (gw_run_is_of_name(rest, looked_at[k]))
    return 1;
 }
 return 0;
}

/** gw_run_top - The folder the session may write that @path lies in, or NULL. */
static const char *gw_run_top(const WpeGitWatch *w, const char *path)
{
 size_t i;

 if (gw_below(path, w->root))
  return w->root;
 for (i = 0; i < w->places.n; i++)
  if (gw_below(path, w->places.v[i]))
   return w->places.v[i];
 return NULL;
}

/**
 * gw_run_mount_silent - Is @path a mount that does not answer (WpePathSilent; @data: the watch)?
 * One that gave no answer is not asked again before the next turn has ended, so the user waits for it once.
 */
static int gw_run_mount_silent(void *data, const char *path)
{
 WpeGitWatch *w = data;

 if (strcmp(path, w->root) == 0 || gw_below(w->root, path))
  return 0;
 if (gw_stack_has(&w->run_silent, path))
  return 1;
 if (!wpe_read_mount_silent(path))
  return 0;
 (void)wpe_git_dirs_push(&w->run_silent, path);
 return 1;
}

/**
 * gw_run_see - Look at the file @spot names, whose folder has its links followed already.
 * @end: receives where it really is, "" when no file is there; @seen: the look at it.
 * Return: 0, or -1 when a mount on the way does not answer and nothing is known.
 */
static int gw_run_see(WpeGitWatch *w, const char *spot, char end[WPE_PATH_SIZE], WpeSeen *seen)
{
 int way;

 end[0] = '\0';
 wpe_seen_forget(seen);
 if (gw_run_mount_silent(w, spot))
  return -1;
 if (wpe_seen_look_name(spot, 0, seen) != 0 || wpe_path_copy(end, WPE_PATH_SIZE, spot) != 0) {
  wpe_seen_forget(seen);
  return 0;
 }
 if (S_ISLNK(wpe_seen_kind(seen))) {
  way = wpe_path_resolve_asking(spot, end, WPE_PATH_SIZE, gw_run_mount_silent, w);
  if (way == WPE_PATH_SILENT)
   return -1;
  if (way != WPE_PATH_RESOLVED || wpe_seen_look_name(end, 0, seen) != 0)
   wpe_seen_forget(seen);
 }
 if (!wpe_seen_known(seen) || !S_ISREG(wpe_seen_kind(seen))) {
  wpe_seen_forget(seen);
  end[0] = '\0';
 }
 return 0;
}

/** gw_run_same - Are two looks the same file with the same size and times, or both no file? */
static int gw_run_same(const WpeSeen *a, const WpeSeen *b)
{
 return wpe_seen_fold(0, a) == wpe_seen_fold(0, b);
}

/** gw_run_key - What the file at @end, looked at as @seen, is to git: whether it can be run, and its text. */
static void gw_run_key(const char *end, const WpeSeen *seen, char key[GW_RUN_KEY])
{
 WpeRunHashes h;
 char bit;

 key[0] = '\0';
 if (!end[0])
  return;
 bit = (wpe_seen_mode(seen) & GW_RUN_EXEC_BITS) ? 'x' : '-';
 wpe_fmt_shown(key, GW_RUN_KEY, "%c as %lx", bit, wpe_seen_fold(0, seen));
 if (wpe_seen_size(seen) > GW_RUN_TEXT_MAX)
  return;
 wpe_runhash_init(&h);
 if (wpe_runhash_note(&h, end, WPE_RUNHASH_MARKED) == 0 && h.n == 1 && h.v[0].state == WPE_RUNHASH_FILE)
  wpe_fmt_shown(key, GW_RUN_KEY, "%c%s", bit, h.v[0].hex);
 wpe_runhash_free(&h);
}

/** gw_run_may_read - Is there time in this part of the look to read one more text?  Each part reads one at least. */
static int gw_run_may_read(WpeGitWatch *w)
{
 return w->run_reads++ == 0 || !w->run_until || gw_now_ms() < w->run_until;
}

/**
 * gw_run_take - Take the text at @end for what the user knows, when the file is still the one looked at as @seen.
 * When somebody wrote it meanwhile nothing is taken, and the looks then find the change.
 */
static void gw_run_take(GwRunFile *f, const char *end, const WpeSeen *seen)
{
 char key[GW_RUN_KEY];
 WpeSeen now;

 gw_run_key(end, seen, key);
 if (end[0] && (wpe_seen_look_name(end, 0, &now) != 0 || !gw_run_same(&now, seen)))
  return;
 memcpy(f->was, key, sizeof key);
 f->seen = *seen;
 f->pending[0] = '\0';
 f->owed = 0;
}

/** gw_run_say_short - Say once that a later change of some files is not named. */
static void gw_run_say_short(WpeGitWatch *w)
{
 if (w->run_short_said || !w->say)
  return;
 w->run_short_said = 1;
 gw_tell(w, "[AI] the hooks folders and settings of your git here hold more files than the editor follows: a change "
            "of the others after the assistant's turn is not named.");
}

/** gw_run_file - The record of the file at @path, a new one that says "no file" when there is none; or NULL. */
static GwRunFile *gw_run_file(WpeGitWatch *w, const char *path)
{
 GwRunFile *more;
 size_t i;

 for (i = 0; i < w->nrun; i++)
  if (strcmp(w->run[i].path, path) == 0)
   return &w->run[i];
 if (w->nrun >= GW_RUN_FILES) {
  gw_run_say_short(w);
  return NULL;
 }
 more = realloc(w->run, (w->nrun + 1) * sizeof *more);
 if (!more)
  return NULL;
 w->run = more;
 memset(&more[w->nrun], 0, sizeof *more);
 more[w->nrun].path = strdup(path);
 return more[w->nrun].path ? &more[w->nrun++] : NULL;
}

/** gw_run_is_named - Was this very text of the file of @f named already, under another name that leads to it? */
static int gw_run_is_named(const WpeGitWatch *w, const GwRunFile *f)
{
 size_t i;

 for (i = 0; f->end && i < w->nrun; i++) {
  const GwRunFile *o = &w->run[i];

  if (o != f && o->end && o->named == gw_run_turn && strcmp(o->end, f->end) == 0 && strcmp(o->was, f->was) == 0)
   return 1;
 }
 return 0;
}

/** gw_run_name - Say that the file of @f is not what it was, or count it when no more lines may be said. */
static void gw_run_name(WpeGitWatch *w, GwRunFile *f)
{
 int last;

 if (gw_run_is_named(w, f))
  return;
 f->named = gw_run_turn;
 if (!gw_host_may_tell(w, f->path, &last)) {
  w->run_more += w->told.n >= GW_ALL_LINES;
  return;
 }
 gw_tellf(w, "[AI] %s was added or changed after the assistant's turn, by you or by the command, and your git runs "
             "or reads it. Look at it before you run git there.%s", f->path, last ? GW_MORE_LINES : "");
}

/**
 * gw_run_note - A turn has ended with the file of @f as @seen: what it is now is what the user knows.
 * Only the look is taken, so that no file changed after the turn is taken for one of the turn while others are
 * read; the text is read by the looks that follow.
 */
static void gw_run_note(GwRunFile *f, const WpeSeen *seen)
{
 f->pending[0] = '\0';
 f->owed = 0;
 if (!wpe_seen_known(seen)) {
  f->was[0] = '\0';
  f->seen = *seen;
 } else if (!f->was[0] || !gw_run_same(seen, &f->seen)) {
  f->after = *seen;
  f->owed = 1;
 }
}

/**
 * gw_run_compare - Name the file of @f, now @seen at @end, when two looks find the same difference, or when @how
 * says that no other look follows.  A file that is gone, and one written anew with the same text, make no line.
 */
static void gw_run_compare(WpeGitWatch *w, GwRunFile *f, const char *end, const WpeSeen *seen, int how)
{
 char key[GW_RUN_KEY];

 if (f->owed && gw_run_same(seen, &f->after)) {
  if (how != GW_RUN_LAST && gw_run_may_read(w))
   gw_run_take(f, end, seen);
  return;
 }
 if ((!f->owed && !f->pending[0] && gw_run_same(seen, &f->seen)) || !gw_run_may_read(w))
  return;
 f->owed = 0;                                 /* it changed after the turn, before its text was read */
 gw_run_key(end, seen, key);
 if (!key[0] || strcmp(key, f->was) == 0) {
  f->seen = *seen;
  f->pending[0] = '\0';
  return;
 }
 if (how != GW_RUN_LAST && strcmp(key, f->pending) != 0) {
  memcpy(f->pending, key, sizeof key);
  return;
 }
 f->seen = *seen;
 memcpy(f->was, key, sizeof key);
 f->pending[0] = '\0';
 gw_run_name(w, f);
}

/** gw_run_end_keep - Remember where the file of @f really is ("" for nowhere). */
static void gw_run_end_keep(GwRunFile *f, const char *end)
{
 if (f->end && strcmp(f->end, end) == 0)
  return;
 free(f->end);
 f->end = end[0] ? strdup(end) : NULL;
}

/** gw_run_one - Look at one file of a place: @path its name, @spot the same with the links of its folder followed. */
static void gw_run_one(WpeGitWatch *w, const char *path, const char *spot, int how)
{
 char end[WPE_PATH_SIZE];
 WpeSeen seen;
 GwRunFile *f;

 if (!(f = gw_run_file(w, path)) || gw_run_see(w, spot, end, &seen) != 0)
  return;
 gw_run_end_keep(f, end);
 f->noted = gw_run_turn;
 if (how == GW_RUN_NOTE)
  gw_run_note(f, &seen);
 else
  gw_run_compare(w, f, end, &seen, how);
}

/** gw_run_is_in - Is the file @path one directly in the folder @dir? */
static int gw_run_is_in(const char *path, const char *dir)
{
 const char *rest = gw_below(path, dir);

 return rest && !strchr(rest, '/');
}

/** gw_run_is_no_hook - Is @name one git runs nothing from: the folder itself, a sample, a copy of the editor's own? */
static int gw_run_is_no_hook(const char *name)
{
 static const char *const ends[] = { ".sample", ".ASV", ".ESV" };
 size_t i, len = strlen(name);

 if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
  return 1;
 for (i = 0; i < sizeof ends / sizeof *ends; i++) {
  size_t end = strlen(ends[i]);

  if (len > end && strcmp(name + len - end, ends[i]) == 0)
   return 1;
 }
 return 0;
}

/** gw_run_forget_gone - One of @dir that was not there when the turn ended is new when it comes back. */
static void gw_run_forget_gone(WpeGitWatch *w, const char *dir)
{
 WpeSeen none;
 size_t i;

 wpe_seen_forget(&none);
 for (i = 0; i < w->nrun; i++)
  if (w->run[i].noted != gw_run_turn && gw_run_is_in(w->run[i].path, dir))
   gw_run_note(&w->run[i], &none);
}

/** gw_run_folder - Look at the files directly in a folder git runs hooks from; @real: it, its links followed. */
static void gw_run_folder(WpeGitWatch *w, const char *dir, const char *real, int how)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("a hooks folder");
 WpeReadOutcome outcome;
 char one[WPE_PATH_SIZE], spot[WPE_PATH_SIZE];
 struct dirent *e;
 int left = GW_RUN_ENTRIES;
 DIR *d = wpe_read_folder(real, &ask, &outcome);

 while (d && left-- > 0 && (e = readdir(d)) != NULL)
  if (!gw_run_is_no_hook(e->d_name) && wpe_path_join(one, sizeof one, dir, e->d_name) == 0 &&
      wpe_path_join(spot, sizeof spot, real, e->d_name) == 0)
   gw_run_one(w, one, spot, how);
 if (d)
  closedir(d);
 if (how == GW_RUN_NOTE)
  gw_run_forget_gone(w, dir);
}

/** gw_run_place - Look at the place @i, its links followed first, when the session may write it. */
static void gw_run_place(WpeGitWatch *w, size_t i, int how)
{
 const char *path = gw_run_places[i].path;
 char real[WPE_PATH_SIZE];

 if (!gw_run_top(w, path) || gw_run_is_peeked(w, path))
  return;
 if (w->run_done[i] != gw_run_turn)
  how = GW_RUN_NOTE;
 w->run_done[i] = gw_run_turn;
 if (wpe_path_resolve_asking(path, real, sizeof real, gw_run_mount_silent, w) != WPE_PATH_RESOLVED)
  return;
 if (gw_run_places[i].folder)
  gw_run_folder(w, path, real, how);
 else
  gw_run_one(w, path, real, how);
}

/**
 * gw_run_say_more - Say how many changes had no line of their own: once when a look finds no other change to read,
 * and again when @how says that no other look follows.
 */
static void gw_run_say_more(WpeGitWatch *w, int how)
{
 if (!w->run_more || !w->say || (how != GW_RUN_LAST && (w->run_reads || w->run_more_said)))
  return;
 gw_tellf(w, "[AI] %u more changes of files your git runs or reads were not named.", w->run_more);
 w->run_more = 0;
 w->run_more_said = 1;
}

/** gw_run_look - Go on with the places for @ms milliseconds (0: every one of them). */
static void gw_run_look(WpeGitWatch *w, long ms, int how)
{
 size_t n;

 w->run_until = ms ? gw_now_ms() + ms : 0;
 w->run_reads = 0;
 for (n = 0; !gw_turn_on && n < gw_run_nplaces && (!ms || gw_now_ms() < w->run_until); n++) {
  size_t i = w->run_next % gw_run_nplaces;

  w->run_next = i + 1;
  gw_run_place(w, i, how);
 }
 if (gw_run_places_full)
  gw_run_say_short(w);
 gw_run_say_more(w, how);
}

/** wpe_gitwatch_turn - See we_gitwatch.h. */
void wpe_gitwatch_turn(int running)
{
 WpeGitWatch *w;

 if (running == gw_turn_on)
  return;
 if (running) {               /* what one look saw just before the turn is not left to the turn */
  for (w = gw_hosted; w; w = w->next_hosted) {
   w->say = w->hear;
   w->say_data = w->hear_data;
   if (w->say)
    gw_run_look(w, 0, GW_RUN_LAST);
   w->say = NULL;
  }
  gw_turn_on = 1;
  return;
 }
 gw_turn_on = 0;
 gw_run_turn++;
 for (w = gw_hosted; w; w = w->next_hosted) {
  wpe_git_dirs_free(&w->run_silent);
  w->run_next = 0;
  gw_run_look(w, 0, GW_RUN_NOTE);
 }
}

/** What two texts of a repository's settings name that git could run. */
typedef struct {
 WpeGitDirStack before;              /* what the text the editor began from names */
 WpeGitDirStack made;                /* what only the text it wrote names */
} GwOwnSettings;

/** gw_own_before - Note one thing the old text names. */
static int gw_own_before(const char *what, const char *content, void *data)
{
 char hex[WPE_RUNHASH_HEX];

 gw_program_hex(what, content, hex);
 (void)gw_stack_add(&((GwOwnSettings *)data)->before, hex);
 return 0;
}

/** gw_own_made - Keep one thing the new text names and the old one did not. */
static int gw_own_made(const char *what, const char *content, void *data)
{
 GwOwnSettings *own = data;
 char hex[WPE_RUNHASH_HEX];

 gw_program_hex(what, content, hex);
 if (!gw_stack_has(&own->before, hex))
  (void)gw_stack_add(&own->made, hex);
 return 0;
}

/** gw_own_note - Take what the editor made in the settings of the git folder @dir as known to @w. */
static void gw_own_note(WpeGitWatch *w, const char *dir, const GwOwnSettings *own)
{
 char mark[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; i < own->made.n; i++)
  if (wpe_path_join(mark, sizeof mark, dir, own->made.v[i]) == 0)
   (void)gw_stack_add(&w->progs, mark);
}

/** wpe_gitwatch_own_settings - See we_gitwatch.h. */
void wpe_gitwatch_own_settings(const char *common, const char *from, const char *to)
{
 GwOwnSettings own;
 WpeGitWatch *w;
 size_t i;

 memset(&own, 0, sizeof own);
 (void)wpe_git_programs_of_settings(from, gw_own_before, &own);
 (void)wpe_git_programs_of_settings(to, gw_own_made, &own);
 for (w = gw_hosted; w; w = w->next_hosted)
  for (i = 0; i < w->mains.n; i++)
   if (wpe_seen_names_same_now(w->mains.v[i], common))
    gw_own_note(w, w->mains.v[i], &own);
 wpe_git_dirs_free(&own.before);
 wpe_git_dirs_free(&own.made);
}

/** wpe_gitwatch_own_write - See we_gitwatch.h. */
void wpe_gitwatch_own_write(const char *path, const WpeSeen *written)
{
 WpeGitWatch *w;
 size_t i;

 for (w = gw_hosted; w; w = w->next_hosted) {
  for (i = 0; i < gw_run_nplaces; i++)          /* a file he made in a hooks folder has no record yet */
   if (gw_run_places[i].folder && gw_run_is_in(path, gw_run_places[i].path))
    (void)gw_run_file(w, path);
  for (i = 0; i < w->nrun; i++) {
   GwRunFile *f = &w->run[i];

   if (strcmp(f->path, path) == 0 || (f->end && strcmp(f->end, path) == 0))
    gw_run_take(f, path, written);
  }
 }
}

/** wpe_gitwatch_peek - See we_gitwatch.h. */
int wpe_gitwatch_peek(WpeGitWatch *w, WpeGitSayFn say, void *data)
{
 int said;

 if (!w->hosted || !gw_anchor_ok(w, 0))
  return 0;
 w->say = w->hear = say;
 w->say_data = w->hear_data = data;
 gw_host_sweep(w, 0);
 gw_links_when_due(w);
 gw_host_new_when_due(w);
 gw_run_look(w, GW_RUN_PART_MS, GW_RUN_LOOK);
 w->say = NULL;
 said = w->said;
 w->said = 0;
 return said;
}

/** gw_host_inner - Name a .git made inside a git folder: git run there takes it, and the scan does not look. */
static void gw_host_inner(WpeGitWatch *w)
{
 char p[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; i < w->bares.n; i++)
  if (gw_has_own_git(w->bares.v[i], p, sizeof p))
   gw_tellf(w, "[AI] %s was made inside a git folder, and git run there takes it. It is kept as it is; look at it "
               "before you run git there.", p);
}

/** gw_host_end - The look after a hosted session: nothing is taken back, see we_gitwatch.h. */
static void gw_host_end(WpeGitWatch *w)
{
 WpeGitDirStack others;
 size_t i;

 gw_host_identity(w);
 gw_host_sweep(w, 1);
 gw_links_last(w);
 gw_host_new(w);
 gw_host_inner(w);
 gw_run_look(w, 0, GW_RUN_LAST);
 gw_made_others(w, &others);
 for (i = 0; i < w->made.n; i++)
  if (!gw_stack_has(&others, w->made.v[i]))
   gw_host_take_back(w, w->made.v[i]);
 wpe_git_dirs_free(&others);
 if (w->scan.partial)
  gw_host_tell_short(w);
}

/** wpe_gitwatch_end - See we_gitwatch.h. */
int wpe_gitwatch_end(WpeGitWatch *w, WpeGitSayFn say, void *data)
{
 size_t i;

 w->say = say;
 w->say_data = data;
 if (!gw_anchor_ok(w, 0)) {
  gw_tell(w, "[AI] the workspace folder was replaced while the command ran: nothing in it was looked at.");
  w->say = NULL;
  return 0;
 }
 if (w->hosted) {
  gw_host_end(w);
  w->say = NULL;
  return w->nheld;
 }
 gw_check_identity(w);
 gw_check_new_repos(w);
 for (i = 0; w->with_git && i < w->ndirs; i++)
  if (!gw_made_by_him(w, w->dirs[i].path))
   gw_check_dir(w, &w->dirs[i]);
 for (i = 0; i < w->ndirs; i++)
  if (w->dirs[i].incomplete)
   gw_tellf(w, "[AI] the git folder %s is too large to compare file names: second names for files were not checked.", w->dirs[i].path);
 if (w->partial)
  gw_tell(w, "[AI] this workspace has more git folders than the editor follows: the others were not looked at.");
 if (w->scan.partial)
  gw_tell(w, GW_SHORT_LINE);
 w->say = NULL;
 return w->nheld;
}

/** gw_dir_free - Give back what a tracked git folder holds. */
static void gw_dir_free(GwDir *d)
{
 int i, k;

 free(d->top);
 free(d->refs);
 free(d->head.text);
 free(d->packed.text);
 free(d->alternates.text);
 free(d->shallow.text);
 free(d->marks);
 free(d->fresh);
 free(d->files);
 for (i = 0; i < GW_STATE_FOLDERS; i++)
  for (k = 0; k < GW_STATE_FILES; k++)
   free(d->state[i][k].text);
}

/** wpe_gitwatch_free - See we_gitwatch.h. */
void wpe_gitwatch_free(WpeGitWatch *w)
{
 WpeGitWatch **at;
 size_t i;

 if (!w)
  return;
 if (w->began)
  gw_running--;
 for (at = &gw_hosted; *at; at = &(*at)->next_hosted)
  if (*at == w) {
   *at = w->next_hosted;
   break;
  }
 for (i = 0; i < w->nrun; i++) {
  free(w->run[i].path);
  free(w->run[i].end);
 }
 free(w->run);
 wpe_git_dirs_free(&w->run_silent);
 for (i = 0; i < w->ndirs; i++)
  gw_dir_free(&w->dirs[i]);
 free(w->dirs);
 for (i = 0; i < w->nsnaps; i++)
  if (w->snaps[i].old_fd1 > 0)
   close(w->snaps[i].old_fd1 - 1);
 free(w->snaps);
 wpe_git_walk_free(&w->walk);
 wpe_git_dirs_free(&w->progs);
 wpe_git_dirs_free(&w->made);
 wpe_git_dirs_free(&w->stuck);
 wpe_git_dirs_free(&w->named);
 wpe_git_dirs_free(&w->told);
 wpe_git_dirs_free(&w->places);
 wpe_git_dirs_free(&w->mains);
 wpe_git_dirs_free(&w->bares);
 wpe_git_dirs_free(&w->links);
 wpe_git_dirs_free(&w->link_todo);
 wpe_git_scan_free(&w->scan);
 for (i = 0; i < w->nanchors; i++)
  close(w->anchors[i].fd);
 if (w->heldfd >= 0)
  close(w->heldfd);
 free(w);
}

/* ---- the journal: the start's record on disk, for an editor that ends without its end ----
 *
 * A command that was running when the editor was killed leaves its plant
 * behind and nobody to look.  The record taken at the start is written to a
 * file, whole, before the command starts; the next editor to start reads it
 * and runs the look the dead editor never did.  The file is written under a
 * name of its own and renamed into place, so it is whole or absent.  It names
 * the editor that wrote it by pid, start time and boot, so a journal of an
 * editor that is still alive is left alone.  A journal that is not whole, or
 * that does not parse to the last byte, is never acted on: nothing is moved.
 *
 * One line per record, words split by one space, a byte that is not printable
 * ASCII (and %, ! and ~) written as %XX, an empty word as a lone %, an absent byte
 * copy as ~ and a copy too large to keep as !.  The last line counts the
 * lines before it. */

/* The record's head (its magic, its kind and version, its owner line), how a
   record is written, read and told from a live editor's, and its words are
   the journal primitive's (we_journal.h); this kind is `watch`. */
#define GWJ_KIND      "watch"
#define GWJ_VERSION   "1"
#define GWJ_FIELDS_MAX 16
#define GWJ_WORD_ABSENT "~"
#define GWJ_WORD_BIG    "!"
#define GWJ_GIT_HOSTED  2       /* the "git" line of a hosted session's record: "Q", "G", "B", "Y" and "M" lines follow */
#define gwj_u         wpe_journal_u
#define gwj_decode    wpe_journal_word_decode
#define gwj_split     wpe_journal_split

typedef struct { char *v; size_t n, cap; int failed; } GwBuf;

/** gwb_raw - Append @n bytes to a growing buffer; a refused growth marks it failed. */
static void gwb_raw(GwBuf *b, const char *p, size_t n)
{
 if (b->failed)
  return;
 if (b->n + n + 1 > b->cap) {
  size_t room = b->cap ? b->cap : 4096;
  char *bigger;

  while (room < b->n + n + 1)
   room *= 2;
  if (room > (size_t)WPE_GITJOURNAL_MAX * 2 || !(bigger = realloc(b->v, room))) {
   b->failed = 1;
   return;
  }
  b->v = bigger;
  b->cap = room;
 }
 memcpy(b->v + b->n, p, n);
 b->n += n;
 b->v[b->n] = '\0';
}

/** gwb_text - Append a C string. */
static void gwb_text(GwBuf *b, const char *s)
{
 gwb_raw(b, s, strlen(s));
}

/** gwb_num - Append a space and a decimal number. */
static void gwb_num(GwBuf *b, unsigned long long v)
{
 char digits[24];
 size_t i = sizeof digits;

 digits[--i] = '\0';
 do {
  digits[--i] = (char)('0' + v % 10);
  v /= 10;
 } while (v);
 gwb_raw(b, " ", 1);
 gwb_text(b, digits + i);
}

/** gwb_word - Append a space and bytes, written so no space, newline or control byte is in them. */
static void gwb_word(GwBuf *b, const char *s, size_t n)
{
 static const char hex[] = "0123456789ABCDEF";
 size_t i;

 gwb_raw(b, " ", 1);
 if (n == 0) {
  gwb_raw(b, "%", 1);
  return;
 }
 for (i = 0; i < n; i++) {
  unsigned char c = (unsigned char)s[i];

  if (wpe_journal_byte_plain(c)) {
   gwb_raw(b, (const char *)&s[i], 1);
  } else {
   char esc[3] = { '%', hex[c >> 4], hex[c & 15] };

   gwb_raw(b, esc, 3);
  }
 }
}

/** gwb_str - Append a space and a C string as a word. */
static void gwb_str(GwBuf *b, const char *s)
{
 gwb_word(b, s, strlen(s));
}

/** gwb_bytes - Append the word for a byte copy of git's data: the bytes, absent, or too large. */
static void gwb_bytes(GwBuf *b, const GwBytes *c)
{
 if (c->big)
  gwb_text(b, " " GWJ_WORD_BIG);
 else if (!c->text)
  gwb_text(b, " " GWJ_WORD_ABSENT);
 else
  gwb_word(b, c->text, c->len);
}

/** gwb_line - Start a line with its tag, counted for the last line. */
static void gwb_line(GwBuf *b, size_t *lines, const char *tag)
{
 if (b->n)
  gwb_raw(b, "\n", 1);
 gwb_text(b, tag);
 (*lines)++;
}

/** gwj_put_header - The first lines: the record's head and owner, then where the run is. */
static void gwj_put_header(GwBuf *b, size_t *lines, const WpeGitWatch *w)
{
 char owner[WPE_JOURNAL_OWNER_MAX];

 wpe_journal_owner_put(owner, sizeof owner);
 gwb_line(b, lines, WPE_JOURNAL_MAGIC " " GWJ_KIND " " GWJ_VERSION);
 gwb_line(b, lines, owner);
 gwb_line(b, lines, "began");
 gwb_num(b, (unsigned long long)w->started);
 gwb_line(b, lines, "root");
 gwb_str(b, w->root);
 gwb_line(b, lines, "git");
 gwb_num(b, (unsigned long long)(w->hosted ? GWJ_GIT_HOSTED : w->with_git));
 gwb_line(b, lines, "home");
 gwb_str(b, w->home);
 gwb_line(b, lines, "held");
 gwb_str(b, w->held_base);
 gwb_line(b, lines, "partial");
 gwb_num(b, (unsigned long long)w->partial);
 gwb_num(b, (unsigned long long)w->scan.partial);
}

/** gwj_put_ledger - The things set aside in place earlier in this session, by identity: they outlive a crash here. */
static void gwj_put_ledger(GwBuf *b, size_t *lines)
{
 size_t i;

 for (i = 0; i < gw_nsession; i++) {
  gwb_line(b, lines, "L");
  gwb_num(b, (unsigned long long)gw_session[i].dev);
  gwb_num(b, (unsigned long long)gw_session[i].ino);
 }
}

/** gwj_put_scan - The entries the start's scan found, with what each was, and the folders it visited. */
static void gwj_put_scan(GwBuf *b, size_t *lines, const WpeGitWatch *w)
{
 size_t i;

 for (i = 0; i < w->nsnaps; i++) {
  const GwSnap *s = &w->snaps[i];

  gwb_line(b, lines, "E");
  gwb_num(b, (unsigned long long)s->e.kind);
  gwb_num(b, (unsigned long long)s->e.outside);
  gwb_num(b, (unsigned long long)s->e.reftable);
  gwb_num(b, (unsigned long long)s->mode);
  gwb_num(b, (unsigned long long)s->dev);
  gwb_num(b, (unsigned long long)s->ino);
  gwb_str(b, s->e.path);
  gwb_str(b, s->e.gitdir);
  gwb_str(b, s->e.common);
  gwb_str(b, s->e.top);
 }
 for (i = 0; i < w->scan.ndirs; i++) {
  gwb_line(b, lines, "V");
  gwb_str(b, w->scan.dirs[i]);
 }
}

/** gwj_put_names - One list of names of a git folder: its tag, then kind, identity, link count and name. */
static void gwj_put_names(GwBuf *b, size_t *lines, const char *tag, const GwName *v, size_t n)
{
 size_t i;

 for (i = 0; i < n; i++) {
  gwb_line(b, lines, tag);
  gwb_word(b, &v[i].type, 1);
  gwb_num(b, (unsigned long long)v[i].dev);
  gwb_num(b, (unsigned long long)v[i].ino);
  gwb_num(b, (unsigned long long)v[i].nlink);
  gwb_str(b, v[i].name);
 }
}

/** gwj_put_dir - One tracked git folder as it was at the start: names, byte copies, the file list. */
static void gwj_put_dir(GwBuf *b, size_t *lines, const GwDir *d)
{
 int i, k;
 size_t f;

 gwb_line(b, lines, "D");
 gwb_num(b, (unsigned long long)(d->anchor == 0 ? 0 : 1));
 gwb_num(b, (unsigned long long)d->dev);
 gwb_num(b, (unsigned long long)d->ino);
 gwb_num(b, (unsigned long long)d->incomplete);
 gwb_str(b, d->path);
 gwj_put_names(b, lines, "N", d->top, d->ntop);
 gwj_put_names(b, lines, "R", d->refs, d->nrefs);
 gwb_line(b, lines, "H");
 gwb_bytes(b, &d->head);
 gwb_line(b, lines, "P");
 gwb_bytes(b, &d->packed);
 gwb_line(b, lines, "A");
 gwb_bytes(b, &d->alternates);
 gwb_line(b, lines, "W");
 gwb_bytes(b, &d->shallow);
 gwb_line(b, lines, "I");
 gwb_num(b, (unsigned long long)d->index_ok);
 gwb_num(b, (unsigned long long)d->had_untr);
 gwb_num(b, (unsigned long long)d->had_fsmn);
 for (f = 0; f < d->nmarks; f++) {
  gwb_line(b, lines, "K");
  gwb_num(b, d->marks[f]);
 }
 for (i = 0; i < GW_STATE_FOLDERS; i++)
  for (k = 0; k < GW_STATE_FILES; k++)
   if (d->state[i][k].text || d->state[i][k].big) {
    gwb_line(b, lines, "S");
    gwb_num(b, (unsigned long long)i);
    gwb_num(b, (unsigned long long)k);
    gwb_bytes(b, &d->state[i][k]);
   }
 for (f = 0; f < d->nfiles; f++) {
  gwb_line(b, lines, "F");
  gwb_num(b, d->files[f].hash);
  gwb_num(b, (unsigned long long)d->files[f].ino);
 }
}

/** gwj_build - The whole text of a journal for a watch; its tail counts the lines. */
static void gwj_build(GwBuf *b, const WpeGitWatch *w, int too_large)
{
 size_t lines = 0, i;

 gwj_put_header(b, &lines, w);
 if (too_large) {
  gwb_line(b, &lines, "unrecorded");
 } else {
  if (w->dies)
   gwb_line(b, &lines, "T");
  gwj_put_ledger(b, &lines);
  gwj_put_scan(b, &lines, w);
  for (i = 0; i < w->places.n; i++) {
   gwb_line(b, &lines, "Q");
   gwb_str(b, w->places.v[i]);
  }
  for (i = 0; i < w->mains.n; i++) {
   gwb_line(b, &lines, "G");
   gwb_str(b, w->mains.v[i]);
  }
  for (i = 0; i < w->bares.n; i++) {
   gwb_line(b, &lines, "B");
   gwb_str(b, w->bares.v[i]);
  }
  for (i = 0; i < w->progs.n; i++) {
   gwb_line(b, &lines, "Y");
   gwb_str(b, w->progs.v[i]);
  }
  for (i = 0; i < w->made.n; i++) {
   gwb_line(b, &lines, "M");
   gwb_str(b, w->made.v[i]);
  }
  if (w->links_known)
   gwb_line(b, &lines, "J");
  for (i = 0; i < w->links.n; i++) {
   gwb_line(b, &lines, "O");
   gwb_str(b, w->links.v[i]);
  }
  for (i = 0; i < w->ndirs; i++)
   gwj_put_dir(b, &lines, &w->dirs[i]);
 }
 gwb_raw(b, "\nEND", 4);
 gwb_num(b, (unsigned long long)lines);
 gwb_raw(b, "\n", 1);
}

/** wpe_gitwatch_journal_save - See we_gitwatch.h. */
int wpe_gitwatch_journal_save(WpeGitWatch *w, const char *path)
{
 GwBuf b;
 int rc;

 if (wpe_path_copy(w->record, sizeof w->record, path) != 0)
  return -1;

 memset(&b, 0, sizeof b);
 gwj_build(&b, w, 0);
 if (b.failed || b.n > WPE_GITJOURNAL_MAX) {
  free(b.v);
  memset(&b, 0, sizeof b);
  gwj_build(&b, w, 1);               /* too large to keep whole: the next start says "not checked" */
  rc = b.failed ? -1 : wpe_journal_write_whole(path, b.v, b.n);
  free(b.v);
  return rc == 0 ? 1 : -1;
 }
 rc = b.failed ? -1 : wpe_journal_write_whole(path, b.v, b.n);
 free(b.v);
 return rc;
}

/** wpe_gitwatch_journal_remove - See we_gitwatch.h. */
void wpe_gitwatch_journal_remove(const char *path)
{
 wpe_journal_remove(path);
}

/* ---- reading a journal back, strictly ---- */

/** The header's records, in the order they must come. */
static const char *const gwj_header_tags[] = { WPE_JOURNAL_MAGIC, WPE_JOURNAL_OWNER_TAG, "began", "root", "git",
                                               "home", "held", "partial", NULL };
#define GWJ_HEADER_LINES 8
/* The head an older editor wrote (WPE_JOURNAL_LEGACY_MAGIC, then pid, start and boot as three lines):
   two header lines more than today's, and the lines after the boot are today's from "began" on. */
#define GWJ_LEGACY_EXTRA_LINES 2
#define GWJ_LEGACY_HEADER_LINES (GWJ_HEADER_LINES + GWJ_LEGACY_EXTRA_LINES)
#define GWJ_LEGACY_OWNER_FIRST 1                /* the line of the pid; the start and the boot follow it */

typedef struct {
 WpeGitWatch *w;
 GwDir *cur;                 /* the git folder the N, R, H, P, A, S and F lines belong to */
 size_t lines, nsnaps, snapcap, ndirsvis, viscap;
 int unrecorded, ended;
 const char *why;            /* what made the journal unreadable */
} GwJ;

/** gwj_path - Decode a word that must be a path: whole, with no NUL inside. */
static int gwj_path(char *word, char *out, size_t n)
{
 size_t len = gwj_decode(word);

 return len != (size_t)-1 && len == strlen(word) && len < n && wpe_path_copy(out, n, word) == 0 ? 0 : -1;
}

static char gw_records[WPE_PATH_SIZE];       /* the folder of the journals, "" while the editor has none */

/** wpe_gitwatch_records_in - See we_gitwatch.h. */
void wpe_gitwatch_records_in(const char *folder)
{
 if (wpe_path_copy(gw_records, sizeof gw_records, folder) != 0)
  gw_records[0] = '\0';
}

/** What gw_made_read fills: the marks of every record but the one at @own. */
typedef struct { const char *own; WpeGitDirStack *out; } GwMadeRead;

/** gw_made_read - Take the "M" lines of one record of a running session. */
static void gw_made_read(const char *path, char *text, void *data)
{
 GwMadeRead *m = data;
 char *line, *save = NULL, mark[WPE_PATH_SIZE];

 if (strcmp(path, m->own) == 0)
  return;
 for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
  if (strncmp(line, "M ", 2) == 0 && gwj_path(line + 2, mark, sizeof mark) == 0)
   (void)gw_stack_add(m->out, mark);
}

static void gw_made_others(const WpeGitWatch *w, WpeGitDirStack *out)
{
 GwMadeRead m = { w->record, out };

 memset(out, 0, sizeof *out);
 if (gw_records[0])
  wpe_journal_running_each(gw_records, GWJ_KIND, gw_made_read, &m);
}

/** gwj_bytes - Decode the word of a byte copy: absent, too large, or the bytes. */
static int gwj_bytes(char *word, GwBytes *out)
{
 size_t len;

 memset(out, 0, sizeof *out);
 if (strcmp(word, GWJ_WORD_ABSENT) == 0)
  return 0;
 if (strcmp(word, GWJ_WORD_BIG) == 0) {
  out->big = 1;
  return 0;
 }
 len = gwj_decode(word);
 if (len == (size_t)-1 || len > GW_COPY_MAX)
  return -1;
 out->text = malloc(len + 1);
 if (!out->text)
  return -1;
 memcpy(out->text, word, len);
 out->text[len] = '\0';
 out->len = len;
 return 0;
}

/** gwj_snap_room - Room for one more start entry. */
static int gwj_snap_room(GwJ *j)
{
 if (j->nsnaps == j->snapcap) {
  size_t room = j->snapcap ? j->snapcap * 2 : 16;
  GwSnap *bigger = realloc(j->w->snaps, room * sizeof *bigger);

  if (!bigger)
   return -1;
  j->w->snaps = bigger;
  j->snapcap = room;
 }
 return 0;
}

/** gwj_rec_entry - An "E" line: one entry the start's scan found. */
static int gwj_rec_entry(GwJ *j, char **f, size_t n)
{
 unsigned long long kind, outside, reftable, mode, dev, ino;
 GwSnap *s;

 if (n != 11 || gwj_u(f[1], &kind) || gwj_u(f[2], &outside) || gwj_u(f[3], &reftable) || gwj_u(f[4], &mode) ||
     gwj_u(f[5], &dev) || gwj_u(f[6], &ino) || kind < WPE_GIT_FOLDER || kind > WPE_GIT_BARE || gwj_snap_room(j))
  return -1;
 s = &j->w->snaps[j->nsnaps];
 memset(s, 0, sizeof *s);
 s->e.kind = (int)kind;
 s->e.outside = outside != 0;
 s->e.reftable = reftable != 0;
 s->mode = (mode_t)mode;
 s->dev = (dev_t)dev;
 s->ino = (ino_t)ino;
 if (gwj_path(f[7], s->e.path, sizeof s->e.path) || gwj_path(f[8], s->e.gitdir, sizeof s->e.gitdir) ||
     gwj_path(f[9], s->e.common, sizeof s->e.common) || gwj_path(f[10], s->e.top, sizeof s->e.top))
  return -1;
 j->nsnaps++;
 return 0;
}

/** gwj_rec_visited - A "V" line: a folder the start's scan visited. */
static int gwj_rec_visited(GwJ *j, char **f, size_t n)
{
 WpeGitScan *s = &j->w->scan;
 char path[WPE_PATH_SIZE], *copy;

 if (n != 2 || gwj_path(f[1], path, sizeof path))
  return -1;
 if (s->ndirs == s->dcap) {
  size_t room = s->dcap ? s->dcap * 2 : 64;
  char **bigger = realloc(s->dirs, room * sizeof *bigger);

  if (!bigger)
   return -1;
  s->dirs = bigger;
  s->dcap = room;
 }
 copy = strdup(path);
 if (!copy)
  return -1;
 s->dirs[s->ndirs++] = copy;
 return 0;
}

/** gwj_rec_folder - A "Q" or "G" line of a hosted session: one folder for its list. */
static int gwj_rec_folder(WpeGitDirStack *list, char **f, size_t n)
{
 char path[WPE_PATH_SIZE];

 return n == 2 && gwj_path(f[1], path, sizeof path) == 0 && path[0] == '/' ? gw_stack_add(list, path) : -1;
}

/** gwj_rec_link - An "O" line of a hosted session: a link that was in git's data at the start. */
static int gwj_rec_link(WpeGitWatch *w, char **f, size_t n)
{
 char mark[GW_LINK_MARK];

 return n == 2 && gwj_path(f[1], mark, sizeof mark) == 0 && mark[0] == '/' ? wpe_git_dirs_push(&w->links, mark) : -1;
}

/** gwj_rec_dir - A "D" line: a git folder the start tracked; the lines after it are its own. */
static int gwj_rec_dir(GwJ *j, char **f, size_t n)
{
 unsigned long long outer, dev, ino, incomplete;
 WpeGitWatch *w = j->w;
 GwDir *d;
 size_t rl;

 if (n != 6 || gwj_u(f[1], &outer) || gwj_u(f[2], &dev) || gwj_u(f[3], &ino) || gwj_u(f[4], &incomplete) ||
     outer > 1 || w->ndirs >= GW_GITFOLDERS)
  return -1;
 d = &w->dirs[w->ndirs];
 memset(d, 0, sizeof *d);
 if (gwj_path(f[5], d->path, sizeof d->path))
  return -1;
 rl = strlen(w->root);
 if ((strncmp(d->path, w->root, rl) == 0 && d->path[rl] == '/') == (outer != 0))
  return -1;                                  /* the flag says outside, the path says inside, or the reverse */
 d->anchor = outer ? gw_anchor_add(w, d->path) : 0;
 if (d->anchor < 0)
  w->partial = 1;
 d->dev = (dev_t)dev;
 d->ino = (ino_t)ino;
 d->incomplete = incomplete != 0;
 j->cur = d;
 w->ndirs++;
 return 0;
}

/** gwj_rec_name - An "N" or "R" line: one name of the current git folder's top or refs. */
static int gwj_rec_name(GwJ *j, char **f, size_t n, int refs)
{
 unsigned long long dev, ino, nlink;
 GwName **v = refs ? &j->cur->refs : &j->cur->top;
 size_t *count = refs ? &j->cur->nrefs : &j->cur->ntop;
 GwName *bigger, *at;
 size_t len;

 if (!j->cur || n != 6 || gwj_u(f[2], &dev) || gwj_u(f[3], &ino) || gwj_u(f[4], &nlink) ||
     gwj_decode(f[1]) != 1 || !strchr("fdlo", f[1][0]))
  return -1;
 len = gwj_decode(f[5]);
 if (len == (size_t)-1 || len == 0 || len >= GW_NAME_MAX || len != strlen(f[5]))
  return -1;
 bigger = realloc(*v, (*count + 1) * sizeof **v);
 if (!bigger)
  return -1;
 *v = bigger;
 at = &bigger[(*count)++];
 memset(at, 0, sizeof *at);
 memcpy(at->name, f[5], len);
 at->type = f[1][0];
 at->dev = (dev_t)dev;
 at->ino = (ino_t)ino;
 at->nlink = (nlink_t)nlink;
 return 0;
}

/** gwj_rec_copy - An "H", "P", "A" or "S" line: a byte copy of git's data of the current git folder. */
static int gwj_rec_copy(GwJ *j, char **f, size_t n)
{
 GwBytes *into;
 unsigned long long folder, file;

 if (!j->cur)
  return -1;
 if (f[0][0] == 'S') {
  if (n != 4 || gwj_u(f[1], &folder) || gwj_u(f[2], &file) || folder >= GW_STATE_FOLDERS || file >= GW_STATE_FILES)
   return -1;
  into = &j->cur->state[folder][file];
  return gwj_bytes(f[3], into);
 }
 if (n != 2)
  return -1;
 into = f[0][0] == 'H' ? &j->cur->head : f[0][0] == 'P' ? &j->cur->packed
      : f[0][0] == 'A' ? &j->cur->alternates : &j->cur->shallow;
 return gwj_bytes(f[1], into);
}

/** gwj_rec_index - An "I" line: whether the index was read at the start and what extensions it carried. */
static int gwj_rec_index(GwJ *j, char **f, size_t n)
{
 unsigned long long ok, untr, fsmn;

 if (!j->cur || n != 4 || gwj_u(f[1], &ok) || gwj_u(f[2], &untr) || gwj_u(f[3], &fsmn) || ok > GW_INDEX_UNREAD || untr > 1 || fsmn > 1)
  return -1;
 j->cur->index_ok = (int)ok;
 j->cur->had_untr = (int)untr;
 j->cur->had_fsmn = (int)fsmn;
 return 0;
}

/** gwj_rec_mark - A "K" line: the hash of an index entry that was marked at the start. */
static int gwj_rec_mark(GwJ *j, char **f, size_t n)
{
 unsigned long long hash, *bigger;
 GwDir *d = j->cur;

 if (!d || n != 2 || gwj_u(f[1], &hash))
  return -1;
 bigger = realloc(d->marks, (d->nmarks + 1) * sizeof *bigger);
 if (!bigger)
  return -1;
 d->marks = bigger;
 d->marks[d->nmarks++] = hash;
 return 0;
}

/** gwj_rec_file - An "F" line: a file of the current git folder by name hash and identity. */
static int gwj_rec_file(GwJ *j, char **f, size_t n)
{
 unsigned long long hash, ino;
 GwDir *d = j->cur;

 if (!d || n != 3 || gwj_u(f[1], &hash) || gwj_u(f[2], &ino))
  return -1;
 if (d->nfiles == d->filecap) {
  size_t room = d->filecap ? d->filecap * 2 : 64;
  GwFile *bigger = realloc(d->files, room * sizeof *bigger);

  if (!bigger)
   return -1;
  d->files = bigger;
  d->filecap = room;
 }
 d->files[d->nfiles].hash = hash;
 d->files[d->nfiles].ino = (ino_t)ino;
 d->nfiles++;
 return 0;
}

/** gwj_rec_ledger - An "L" line: a thing set aside in place earlier; the session remembers it again. */
static int gwj_rec_ledger(char **f, size_t n)
{
 unsigned long long dev, ino;

 if (n != 3 || gwj_u(f[1], &dev) || gwj_u(f[2], &ino))
  return -1;
 if (!gw_session_has((dev_t)dev, (ino_t)ino) && gw_nsession < GW_SESSION_MAX) {
  gw_session[gw_nsession].dev = (dev_t)dev;
  gw_session[gw_nsession].ino = (ino_t)ino;
  gw_nsession++;
 }
 return 0;
}

/**
 * gwj_owner_line_ok - Is the words @f of a record's owner line an owner line?
 * @f: the words of the line; @n: how many; @pid: receives the number of the editor that wrote it.
 *
 * The journal owns the line's grammar (the start word carries the shape of the reader that
 * wrote it, which only the journal's parser knows), so a record of an editor on another system
 * is read here as it is read there.
 */
static int gwj_owner_line_ok(char **f, size_t n, unsigned long long *pid)
{
 WpeProcidStart start;
 char boot[WPE_JOURNAL_BOOT_MAX];

 return wpe_journal_owner_take(f, n, pid, &start, boot, sizeof boot);
}

/** gwj_rec_header - The k-th header line: its value goes into the watch. */
static int gwj_rec_header(GwJ *j, int k, char **f, size_t n)
{
 WpeGitWatch *w = j->w;
 unsigned long long v, v2;

 if (strcmp(f[0], gwj_header_tags[k]) != 0)
  return -1;
 switch (k) {
 case 0: return n == 3 && strcmp(f[1], GWJ_KIND) == 0 && strcmp(f[2], GWJ_VERSION) == 0 ? 0 : -1;
 case 1:      /* the owner line: its liveness was judged before this kind's replay was called */
  return gwj_owner_line_ok(f, n, &w->owner_pid) ? 0 : -1;
 case 2:
  if (n != 2 || gwj_u(f[1], &v))
   return -1;
  w->started = (time_t)v;
  return 0;
 case 3:
  return n == 2 && gwj_path(f[1], w->root, sizeof w->root) == 0 && w->root[0] == '/' &&
         gw_anchor_add(w, w->root) == 0 ? 0 : -1;
 case 4:
  if (n != 2 || gwj_u(f[1], &v) || v > GWJ_GIT_HOSTED)
   return -1;
  w->hosted = v == GWJ_GIT_HOSTED;
  w->with_git = v == 1;
  return 0;
 case 5: return n == 2 && gwj_path(f[1], w->home, sizeof w->home) == 0 ? 0 : -1;
 case 6: return n == 2 && gwj_path(f[1], w->held_base, sizeof w->held_base) == 0 ? 0 : -1;
 default:
  if (n != 3 || gwj_u(f[1], &v) || gwj_u(f[2], &v2))
   return -1;
  w->partial = v != 0;
  w->scan.partial = v2 != 0;
  return 0;
 }
}

/**
 * gwj_rec_header_legacy - The k-th header line of a journal in the head an older editor wrote.
 *
 * What the user gets: the check an older editor never ran is run by this one, from the same
 * record, so an upgrade between a kill and the next start loses nothing.
 */
static int gwj_rec_header_legacy(GwJ *j, int k, char **f, size_t n)
{
 unsigned long long v;

 switch (k) {
 case 0: return n == 2 && strcmp(f[0], WPE_JOURNAL_LEGACY_NAME) == 0 && strcmp(f[1], WPE_JOURNAL_LEGACY_VERSION) == 0 ? 0 : -1;
 case GWJ_LEGACY_OWNER_FIRST: return n == 2 && strcmp(f[0], "pid") == 0 && gwj_u(f[1], &v) == 0 ? 0 : -1;
 case GWJ_LEGACY_OWNER_FIRST + 1: return n == 2 && strcmp(f[0], "start") == 0 && gwj_u(f[1], &v) == 0 ? 0 : -1;
 case GWJ_LEGACY_OWNER_FIRST + 2: return n == 2 && strcmp(f[0], "boot") == 0 && gwj_decode(f[1]) != (size_t)-1 ? 0 : -1;
 default: return gwj_rec_header(j, k - GWJ_LEGACY_EXTRA_LINES, f, n);
 }
}

/** gwj_is_legacy - Is this journal in the head an older editor wrote? */
static int gwj_is_legacy(const char *text)
{
 return strncmp(text, WPE_JOURNAL_LEGACY_MAGIC "\n", sizeof WPE_JOURNAL_LEGACY_MAGIC) == 0;
}

/** gwj_header_line - The k-th header line, in the head of today or in the older one. */
static int gwj_header_line(GwJ *j, int legacy, int k, char **f, size_t n)
{
 if (legacy)
  return gwj_rec_header_legacy(j, k, f, n);
 return gwj_rec_header(j, k, f, n);
}

/** gwj_record - One line past the header. */
static int gwj_record(GwJ *j, char **f, size_t n)
{
 const char *tag = f[0];

 if (strcmp(tag, "END") == 0) {
  unsigned long long counted;

  if (n != 2 || gwj_u(f[1], &counted) || counted != j->lines)
   return -1;
  j->ended = 1;
  return 0;
 }
 if (strcmp(tag, "unrecorded") == 0)
  return n == 1 ? (j->unrecorded = 1, 0) : -1;
 if (j->unrecorded)
  return -1;
 if (strlen(tag) != 1)
  return -1;
 switch (tag[0]) {
 case 'L': return gwj_rec_ledger(f, n);
 case 'E': return gwj_rec_entry(j, f, n);
 case 'V': return gwj_rec_visited(j, f, n);
 case 'D': return gwj_rec_dir(j, f, n);
 case 'N': return gwj_rec_name(j, f, n, 0);
 case 'R': return gwj_rec_name(j, f, n, 1);
 case 'H': case 'P': case 'A': case 'W': case 'S': return gwj_rec_copy(j, f, n);
 case 'I': return gwj_rec_index(j, f, n);
 case 'K': return gwj_rec_mark(j, f, n);
 case 'F': return gwj_rec_file(j, f, n);
 case 'Q': return gwj_rec_folder(&j->w->places, f, n);
 case 'G': return gwj_rec_folder(&j->w->mains, f, n);
 case 'B': return gwj_rec_folder(&j->w->bares, f, n);
 case 'Y': return gwj_rec_folder(&j->w->progs, f, n);
 case 'M': return gwj_rec_folder(&j->w->made, f, n);
 case 'O': return gwj_rec_link(j->w, f, n);
 case 'J': return n == 1 ? (j->w->links_known = 1, 0) : -1;
 case 'T': return n == 1 ? (j->w->dies = 1, 0) : -1;
 default: return -1;
 }
}

/**
 * gwj_parse - Parse a whole journal text into a watch (the begin set as it was).
 * @j: the reader; @text: the journal, cut in place.
 * Return: 0, or -1 with j->why set.
 */
static int gwj_parse(GwJ *j, char *text)
{
 char *line = text, *eol;
 char *f[GWJ_FIELDS_MAX];
 size_t n;
 int k = 0, legacy = gwj_is_legacy(text), header = legacy ? GWJ_LEGACY_HEADER_LINES : GWJ_HEADER_LINES;

 while (!j->ended && (eol = strchr(line, '\n')) != NULL) {
  *eol = '\0';
  n = gwj_split(line, f, GWJ_FIELDS_MAX);
  if (n == 0 || (k < header ? gwj_header_line(j, legacy, k, f, n) : gwj_record(j, f, n)) != 0) {
   j->why = "a line of it does not parse";
   return -1;
  }
  if (!j->ended)
   j->lines++;
  if (k < header)
   k++;
  line = eol + 1;
 }
 if (!j->ended || *line != '\0' || k < header) {
  j->why = "it is cut short or has something after its end";
  return -1;
 }
 return 0;
}

/** gwj_empty_watch - A watch with nothing in it, for the reader to fill; NULL when out of memory. */
static WpeGitWatch *gwj_empty_watch(void)
{
 WpeGitWatch *w = calloc(1, sizeof *w);

 if (!w)
  return NULL;
 w->heldfd = -1;
 w->dirs = calloc(GW_GITFOLDERS, sizeof *w->dirs);
 if (!w->dirs) {
  free(w);
  return NULL;
 }
 return w;
}

/** gwj_finish_watch - The start's scan is the entries read, in the order they were written: 0, or -1 out of memory. */
static int gwj_finish_watch(GwJ *j)
{
 WpeGitWatch *w = j->w;
 size_t i;

 w->nsnaps = j->nsnaps;
 if (j->nsnaps == 0)
  return 0;
 w->scan.v = calloc(j->nsnaps, sizeof *w->scan.v);
 if (!w->scan.v)
  return -1;
 w->scan.cap = j->nsnaps;
 w->scan.n = j->nsnaps;
 for (i = 0; i < j->nsnaps; i++)
  w->scan.v[i] = w->snaps[i].e;
 return 0;
}

/**
 * gwj_say_unchecked - Say that the check could not run, and that nothing was moved.
 * @root: the workspace the journal names, or "" when it was not read; @why: what was wrong.
 */
static void gwj_say_unchecked(WpeGitSayFn say, void *data, const char *root, const char *why)
{
 char line[GW_LINE_MAX + WPE_PATH_SIZE];

 if (!say)
  return;
 if (WPE_FMT_SHOWN(line,
                   "[AI] the editor ended while an assistant command was running%s%s, and the record of its start "
                   "could not be used (%s). That workspace was not checked and nothing was moved: look at its git "
                   "folders, hooks and config yourself before you run git there.",
                   root[0] ? " in " : "", root, why) == WPE_FMT_OK)
  say(line, data);
}

/** gwj_say_replay - Say that the check below is the one the ended editor never ran. */
static void gwj_say_replay(WpeGitSayFn say, void *data, const char *root)
{
 char line[GW_LINE_MAX + WPE_PATH_SIZE];

 if (say && WPE_FMT_SHOWN(line, "[AI] the editor ended while an assistant command was running in %s. "
                          "Checking what it left:", root) == WPE_FMT_OK)
  say(line, data);
}

/** wpe_gitwatch_journal_replay_text - See we_gitwatch.h. */
int wpe_gitwatch_journal_replay_text(const char *path, char *text, WpeGitSayFn say, void *data, int *held)
{
 GwJ j;
 int rc = WPE_GITJOURNAL_UNCHECKED;

 memset(&j, 0, sizeof j);
 if (held)
  *held = 0;
 j.w = gwj_empty_watch();
 if (!j.w) {
  gwj_say_unchecked(say, data, "", "there was no memory to read it");
  return WPE_GITJOURNAL_UNCHECKED;
 }
 if (wpe_path_copy(j.w->record, sizeof j.w->record, path) != 0)
  j.w->record[0] = '\0';              /* the word beside it is not found, and what came after the kill is a doubt */
 if (gwj_parse(&j, text) != 0 && j.why) {
  gwj_say_unchecked(say, data, j.w->root, j.why);
 } else if (j.unrecorded) {
  gwj_say_unchecked(say, data, j.w->root, "the workspace was too large to record whole");
 } else if (gwj_finish_watch(&j) != 0) {
  gwj_say_unchecked(say, data, j.w->root, "there was no memory to read it");
 } else {
  gwj_say_replay(say, data, j.w->root);
  wpe_gitwatch_end(j.w, say, data);
  wpe_gitwatch_marks_clear(j.w, say, data);
  if (j.w->nheld > 0 && say)
   say("[AI] If you made something after the editor ended and it was set aside, move it back "
       "from the folder named above, or release it in the review. With a .git of yours back in its place the review "
       "opens, and a in it ends it.", data);
  if (held)
   *held = j.w->nheld;
  rc = WPE_GITJOURNAL_ENDED;
 }
 wpe_gitwatch_free(j.w);
 return rc;
}

/** wpe_gitwatch_journal_replay - See we_gitwatch.h. */
int wpe_gitwatch_journal_replay(const char *path, WpeGitSayFn say, void *data, int *held)
{
 char *text = NULL;
 size_t len = 0;
 const char *why = "";
 int rc;

 if (held)
  *held = 0;
 if (wpe_journal_read(path, &text, &len, &why) != 0) {
  gwj_say_unchecked(say, data, "", why);
  return WPE_GITJOURNAL_UNCHECKED;
 }
 if (wpe_journal_text_alive(text)) {
  free(text);
  return WPE_GITJOURNAL_LIVE;
 }
 rc = wpe_gitwatch_journal_replay_text(path, text, say, data, held);
 free(text);
 return rc;
}
