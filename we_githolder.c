/* we_githolder.c -- whether a living program could still hold a lock in a git folder. */
#include "config.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "we_fmt.h"
#include "we_githolder.h"
#include "we_gitscan.h"
#include "we_path.h"
#include "we_procid.h"
#include "we_read.h"

#define HOLDER_TABLE      "/proc"
#define HOLDER_WHAT       "process table"
#define HOLDER_GIT        "git"
#define HOLDER_WORKTREE   "worktree of a repository"
#define HOLDER_WORKTREES  "worktrees"        /* below the repository's folder: one folder for each linked worktree */
#define HOLDER_BACKLINK   "gitdir"           /* in it: the file that names the worktree's .git */
#define HOLDER_COMM_MAX  63                 /* the system cuts a program's name far below this */
#define HOLDER_WORDS_MAX  (1024 * 1024)      /* a command line or an environment is read to here */

/* The repository the lock belongs to, as its processes are compared with it. */
typedef struct {
 const char *lock;
 char common[WPE_PATH_SIZE];     /* the folder it shares with its other worktrees, or itself */
} Holder;

/** holder_text - The file /proc/@pid/@leaf, malloc'd with its length in @len, or NULL. */
static char *holder_text(long pid, const char *leaf, size_t max, size_t *len)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(HOLDER_WHAT, max);
 WpeReadOutcome o;
 char path[WPE_PATH_SIZE];

 *len = 0;
 if (WPE_FMT_WHOLE(path, HOLDER_TABLE "/%ld/%s", pid, leaf) != WPE_FMT_OK)
  return NULL;
 return wpe_read_text(path, &ask, len, &o);
}

/** holder_link - Where the link @path leads, in @out (WPE_PATH_SIZE).  Return: 0, or -1 when it cannot be read whole. */
static int holder_link(const char *path, char *out)
{
 ssize_t len = readlink(path, out, WPE_PATH_SIZE);

 if (len <= 0 || len >= WPE_PATH_SIZE)
  return -1;
 out[len] = '\0';
 return 0;
}

/** holder_is_git - Is the process @pid the program git? */
static int holder_is_git(long pid)
{
 size_t len;
 char *name = holder_text(pid, "comm", HOLDER_COMM_MAX, &len);
 int is;

 if (!name)
  return 0;
 name[strcspn(name, "\n")] = '\0';
 is = strcmp(name, HOLDER_GIT) == 0;
 free(name);
 return is;
}

/** holder_inside - Is @path the folder @top or below it? */
static int holder_inside(const char *path, const char *top)
{
 size_t n = strlen(top);

 return strncmp(path, top, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

/** holder_is_folder - Does the git folder a process was given, @named (from @cwd when relative), lie in the repository? */
static int holder_is_folder(const Holder *h, const char *named, const char *cwd)
{
 char whole[WPE_PATH_SIZE], real[WPE_PATH_MAX];

 if (named[0] == '/' ? wpe_path_copy(whole, sizeof whole, named) != 0 : wpe_path_join(whole, sizeof whole, cwd, named) != 0)
  return 0;
 if (wpe_read_path_silent(whole))
  return holder_inside(whole, h->common);          /* realpath would wait there for ever: the name alone is asked */
 return realpath(whole, real) != NULL && holder_inside(real, h->common);
}

/**
 * holder_link_names - Does the linked worktree the repository keeps at @entry hold the folder @cwd, by its name alone?
 * One written down relative to the repository cannot be told by its name, and counts.
 */
static int holder_link_names(const char *entry, const char *cwd)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(HOLDER_WORKTREE, WPE_PATH_SIZE);
 WpeReadOutcome o;
 char path[WPE_PATH_SIZE], *text, *end;
 size_t len;
 int is;

 if (wpe_path_join(path, sizeof path, entry, HOLDER_BACKLINK) != 0 || !(text = wpe_read_text(path, &ask, &len, &o)))
  return 0;
 text[strcspn(text, "\n")] = '\0';
 end = strrchr(text, '/');                         /* it names the .git of the worktree */
 if (end)
  *end = '\0';
 is = text[0] != '/' || holder_inside(cwd, text);
 free(text);
 return is;
}

/** holder_worktree_names - Does the repository keep a linked worktree that holds the folder @cwd, by its name alone? */
static int holder_worktree_names(const Holder *h, const char *cwd)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(HOLDER_WORKTREE);
 WpeReadOutcome o;
 char folder[WPE_PATH_SIZE], entry[WPE_PATH_SIZE];
 struct dirent *e;
 int is = 0;
 DIR *d;

 if (wpe_path_join(folder, sizeof folder, h->common, HOLDER_WORKTREES) != 0 || !(d = wpe_read_folder(folder, &ask, &o)))
  return 0;
 while (!is && (e = readdir(d)) != NULL)
  is = e->d_name[0] != '.' && wpe_path_join(entry, sizeof entry, folder, e->d_name) == 0 && holder_link_names(entry, cwd);
 closedir(d);
 return is;
}

/**
 * holder_stands_here - Does a git that stands in the folder @cwd work in the repository?
 *
 * What the user gets: a git of any project may stand in a network folder that has died.  The editor does not look
 * into that folder, where it would hang with it, and compares its name with the repository's own worktrees.
 */
static int holder_stands_here(const Holder *h, const char *cwd)
{
 if (holder_inside(cwd, h->common))
  return 1;
 if (wpe_read_path_silent(cwd))
  return holder_worktree_names(h, cwd);
 return wpe_git_is_repo_of(cwd, h->common);
}

/**
 * holder_words_name - Do the words of a process (its command line or its environment) give git this repository's folder?
 * @leaf: "cmdline" or "environ"; @key: the word that carries it, up to the folder ("--git-dir", "GIT_DIR");
 * the folder follows a '=' or, on a command line, is the next word.
 */
static int holder_words_name(const Holder *h, long pid, const char *leaf, const char *key, const char *cwd)
{
 size_t len, n = strlen(key);
 char *text = holder_text(pid, leaf, HOLDER_WORDS_MAX, &len), *at, *next;
 int is = 0;

 for (at = text; at && !is && at < text + len; at = next) {
  next = at + strlen(at) + 1;
  if (strncmp(at, key, n) != 0)
   continue;
  if (at[n] == '=')
   is = holder_is_folder(h, at + n + 1, cwd);
  else if (at[n] == '\0' && next < text + len)
   is = holder_is_folder(h, next, cwd);
 }
 free(text);
 return is;
}

/** holder_has_open - Has the process @pid the lock open? */
static int holder_has_open(const Holder *h, long pid)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(HOLDER_WHAT);
 WpeReadOutcome o;
 char folder[WPE_PATH_SIZE], path[WPE_PATH_SIZE], target[WPE_PATH_SIZE];
 struct dirent *e;
 int is = 0;
 DIR *d;

 if (WPE_FMT_WHOLE(folder, HOLDER_TABLE "/%ld/fd", pid) != WPE_FMT_OK || !(d = wpe_read_folder(folder, &ask, &o)))
  return 0;
 while (!is && (e = readdir(d)) != NULL)
  is = wpe_path_join(path, sizeof path, folder, e->d_name) == 0 && holder_link(path, target) == 0 &&
       strcmp(target, h->lock) == 0;
 closedir(d);
 return is;
}

/** holder_may_be_his - Is the process @pid the user's or the system's, so that one hidden from us could work here? */
static int holder_may_be_his(long pid)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 return WPE_FMT_WHOLE(path, HOLDER_TABLE "/%ld", pid) == WPE_FMT_OK && stat(path, &st) == 0 &&
        (st.st_uid == geteuid() || st.st_uid == 0);
}

/**
 * holder_works_here - Does the process @pid work in the repository: a git in its files, or a step of one given its folder?
 * One that has ended has no working folder any more (ENOENT); one we may not look into counts when it is a git.
 */
static int holder_works_here(const Holder *h, long pid)
{
 char path[WPE_PATH_SIZE], cwd[WPE_PATH_SIZE];
 int git = holder_is_git(pid);

 if (WPE_FMT_WHOLE(path, HOLDER_TABLE "/%ld/cwd", pid) != WPE_FMT_OK || holder_link(path, cwd) != 0)
  return git && errno != ENOENT && errno != ESRCH && holder_may_be_his(pid);
 return (git && (holder_stands_here(h, cwd) || holder_words_name(h, pid, "cmdline", "--git-dir", cwd))) ||
        holder_words_name(h, pid, "environ", "GIT_DIR", cwd);
}

/** wpe_githolder_look - See we_githolder.h. */
int wpe_githolder_look(const char *lock, const char *gitdir, long *pid)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(HOLDER_WHAT);
 WpeReadOutcome o;
 Holder h;
 char itself[WPE_PATH_SIZE];
 unsigned long long number;
 struct dirent *e;
 int processes = 0;
 DIR *d = wpe_read_folder(HOLDER_TABLE, &ask, &o);

 *pid = 0;
 if (!d)
  return WPE_GITHOLDER_UNKNOWN;
 h.lock = lock;
 if (wpe_git_follow(gitdir, itself, h.common) != 1 && wpe_path_copy(h.common, sizeof h.common, gitdir) != 0) {
  closedir(d);
  return WPE_GITHOLDER_UNKNOWN;
 }
 while (!*pid && (e = readdir(d)) != NULL) {
  if (wpe_procid_decimal_take(e->d_name, &number) != 0 || number > INT_MAX)
   continue;                                    /* no process */
  processes++;
  if ((long)number != (long)getpid() && (holder_has_open(&h, (long)number) || holder_works_here(&h, (long)number)))
   *pid = (long)number;
 }
 closedir(d);
 if (*pid)
  return WPE_GITHOLDER_LIVES;
 return processes ? WPE_GITHOLDER_NONE : WPE_GITHOLDER_UNKNOWN;
}
