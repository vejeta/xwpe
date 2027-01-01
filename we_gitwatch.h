/* we_gitwatch.h -- what a command left in git's own places, and setting it aside.
 *
 * The sandbox shows every git entry of a workspace read-only (we_contain.c),
 * but a command marked as git work may write the repository's data, and a
 * command of any kind may make something git runs for the user later (a
 * repository of its own, a link named .git, a file a config names).  The
 * watch records what is there when a command starts, and when the command
 * has ended looks again: what it finds that git would run or follow is held
 * aside, in a folder the sandbox never shows, with a ledger of where each
 * thing came from, and the user is told.
 *
 * After every command: the identity of every entry, new repositories (one in
 * a folder that is new stays and is named; one in a folder that existed is held
 * aside), places a config names that did not exist at the start or changed.
 * After a command that was git work as well, in every git folder the command
 * could write (the workspace's own, and the common folder of a worktree or the
 * folder of a submodule, which lie outside it): the names at the top of the
 * git folder against a table of what git writes there, by name and by kind (a
 * new name that is not in it, or a name that was a file and is now a link, is
 * set aside); new links, pipes, sockets and devices below it; a second name
 * for a file; state folders of a rebase that run a program (any todo word git
 * does not list, with any blank after it) or change the merge strategy, a
 * rebase the user had begun included (its files are put back); an alternates
 * file that changed (put back); a packed-refs or HEAD that no longer parses
 * (put back); a ref outside heads, tags, remotes and stash, in the loose
 * files and in packed-refs (taken out).
 *
 * Every move is made below a folder descriptor of the workspace, or of a git
 * folder outside it, one component at a time, never following a link, so a
 * link made after the look cannot send it elsewhere.  When the held folder is
 * on another disk a folder cannot be moved into it: it is renamed beside its
 * place, to ".xwpe-held.<n>", and its identity is kept for the session.
 *
 * Plain C: we_path.h and we_gitscan.h only. */
#ifndef WE_GITWATCH_H
#define WE_GITWATCH_H

#include <stddef.h>
#include "we_seen.h"        /* WpeSeen */

typedef struct WpeGitWatch WpeGitWatch;

/* Hear a line the watch says (what was set aside and why). */
typedef void (*WpeGitSayFn)(const char *line, void *data);

/* Record the workspace @root (any folder in it) before a command starts.
   @with_git: the command is git work.  @home: the user's home, for "~/" in
   configs.  @held_base: the folder things are held aside in (made when
   needed).  NULL when out of memory or @root is not a folder. */
WpeGitWatch *wpe_gitwatch_begin(const char *root, int with_git, const char *home,
                                const char *held_base);

/* The watch of a session of a hosted engine or of the user's own command, taken in place of the look for git
   work (begin with @with_git 0, then this): the sandbox holds git's names before the command starts, and at
   the end nothing the user or the command wrote in a git folder is moved, removed or put back.  Only a
   commondir that appears in a main repository is set aside, since no git of the user makes one, and a .git
   folder replaced by a file or a link when the old one is deleted.  What git could run is noted at the start,
   and each thing added or changed since is named; a new repository that could run a program is named.
   @places/@n: folders the command may write beside the workspace.  0, or -1 out of memory. */
int  wpe_gitwatch_host(WpeGitWatch *w, const char *const *places, size_t n);

/* @path, an empty file or folder, was made for this session to have a name to hold: the end of the session
   takes it away again when it is still there and empty. */
void wpe_gitwatch_made(WpeGitWatch *w, const char *path);

/* While such a session goes on: set aside a commondir that has appeared, and name what is new.  Returns how
   many lines were said since the last such look. */
int  wpe_gitwatch_peek(WpeGitWatch *w, WpeGitSayFn say, void *data);

/* A place git itself named as one it runs or reads for the user; @folder: a hooks folder, its files count.
   A hosted session's watch names each later change of such a file, when the session may write it: in the
   workspace or in a folder written beside it.  Places are kept until the editor ends. */
void wpe_gitwatch_run_place(const char *path, int folder);

/* A turn of the assistant began (@running 1) or ended (0).  Nothing is named while one runs: the review
   shows it.  What the files are when it ends is what later changes are measured against. */
void wpe_gitwatch_turn(int running);

/* The editor itself wrote @path for the user (a Save, `r` in the review): it is as he knows it.
   @written: the file as the write left it.  A file that is not that one any more was changed by somebody else in between, and is named. */
void wpe_gitwatch_own_write(const char *path, const WpeSeen *written);

/* The editor wrote the settings of the git folder @common for the user, from the text @from to @to.  A program
   that only @to names is what he allowed; one that both name, or that the file holds besides, is still named. */
void wpe_gitwatch_own_settings(const char *common, const char *from, const char *to);

/* Look again and set aside what the command left; @say hears each line.
   Returns how many things were set aside. */
int  wpe_gitwatch_end(WpeGitWatch *w, WpeGitSayFn say, void *data);

void wpe_gitwatch_free(WpeGitWatch *w);

/* How many commands were watched since the editor started; @running: receives 1 while one of them is not over.
   What was learned of the workspace's repositories holds while the number stays and none is running. */
unsigned wpe_gitwatch_commands(int *running);

/* The journal: the start's record, on disk, for an editor that ends without
   running the look (SIGKILL, a crash, the power).  Written whole before the
   command starts (a temporary name, fsync, rename), read back strictly by the
   next editor, which then runs the look the dead one never ran.  Only the
   owner of the runs (we_contain.c) calls these, and only at the start of a
   run, at its end, and at the editor's start. */
#define WPE_GITJOURNAL_MAX      (64u * 1024u * 1024u)  /* the largest journal, written or read */
#define WPE_GITJOURNAL_ENDED    0   /* the check ran from the journal */
#define WPE_GITJOURNAL_LIVE     1   /* the editor that wrote it is still running: left alone */
#define WPE_GITJOURNAL_UNCHECKED 2  /* it could not be used: said, and nothing was moved */

/* Write the journal of the watch @w to @path.  0 when whole; 1 when the
   record was too large and a short one that says so was written; -1 when
   nothing could be written. */
int  wpe_gitwatch_journal_save(WpeGitWatch *w, const char *path);

/* The folder the journals are kept in: a session asks the others that go on there which empty names they still
   need, before it takes away those it made. */
void wpe_gitwatch_records_in(const char *folder);

/* Run the look from the journal at @path, saying each line to @say.  @held
   receives how many things were set aside.  Returns one of WPE_GITJOURNAL_*;
   the file is left for the caller to remove (not when LIVE). */
int  wpe_gitwatch_journal_replay(const char *path, WpeGitSayFn say, void *data, int *held);

/* The same for a record the journal primitive (we_journal.h) has already read and judged
   not to be a running editor's: @text, cut in place, is the whole record and @path its file.  Returns ENDED
   or UNCHECKED; the caller keeps @text. */
int  wpe_gitwatch_journal_replay_text(const char *path, char *text, WpeGitSayFn say, void *data, int *held);

/* Remove the journal at @path and what lies beside it (wpe_journal_side). */
void wpe_gitwatch_journal_remove(const char *path);

/* The marks of an index the watch cannot read itself (a split index, a
   SHA-256 repository): the editor's own git is asked.  The watch runs no
   program; the owner of the editor's git hands it one function, and the
   watch asks it for three things. */
#define WPE_GITINDEX_LIST     0   /* `ls-files -v -f -z` of the git folder: tag, a space, path, NUL; answer in @out */
#define WPE_GITINDEX_CLEAR    1   /* `update-index` over the NUL-separated @paths, one call for each of --no-assume-unchanged,
                                     --no-skip-worktree and --no-fsmonitor-valid (git takes only the first of two in one call) */

#define WPE_GITINDEX_CUT      1   /* a listing's answer: not given because the check it belongs to was cut (Esc, the
                                     limit, the editor's end) and is kept for later; the watch says nothing of it */

/* Ask for @op on the git folder @gitdir.  @paths/@len: the paths of a clearing
   op.  @out/@outlen receive a malloc'd answer for a listing.  0 when git
   answered and accepted, WPE_GITINDEX_CUT for a listing cut as above, -1 otherwise. */
typedef int (*WpeGitIndexFn)(int op, const char *gitdir, const char *paths, size_t len, char **out, size_t *outlen);

/* Set the function above (NULL: none, and such an index is said as not checked). */
void wpe_gitwatch_index_runner_set(WpeGitIndexFn fn);

#define WPE_GIT_SIGN_LAST 1     /* the last sign that the command was at work: it may have worked a little longer */
#define WPE_GIT_SIGN_OVER 2     /* the end of the command, seen by the process that stayed beside it */

/* When the command of the editor @pid, which has ended, was at work in @root for the last time: WPE_GIT_SIGN_* with the
   moment in @last, 0 when nobody can tell (no such file, another boot, a clock that was set).  @record: the command's
   journal, "" when not known; its keeper may have spoken beside it. */
typedef int (*WpeGitLastSignFn)(const char *root, long pid, const char *record, WpeSeenMoment *last);

/* Set the function above.  With it a .git that the user made after a kill stays his; without it, or when it cannot
   tell, such a .git is set aside as one the command could have made. */
void wpe_gitwatch_last_sign_set(WpeGitLastSignFn fn);

/* The command that @w watches ends with the editor, however that ends (a sandbox that dies with its parent): said
   before wpe_gitwatch_journal_save, for the editor that reads the journal. */
void wpe_gitwatch_dies_with_editor(WpeGitWatch *w);

/* Clear the marks found by wpe_gitwatch_end in indexes read through git, and
   say so.  Called by the owner of the runs once the run's lease is released,
   because it starts a git that writes the git folder.  Returns how many
   entries lost a mark. */
size_t wpe_gitwatch_marks_clear(WpeGitWatch *w, WpeGitSayFn say, void *data);

/* Is @name one git itself writes at the top of a git folder (the table the
   watch holds new names against)?  The sandbox shows every other name that
   exists read-only even in the writable form, so what git does not write
   (description, branches, remotes, any name a command or a tool left) cannot
   be changed by a command with git work. */
int wpe_gitwatch_writes_name(const char *name);

/* Are the @n bytes at @bytes a pack of git, whole as it was written?  Its last bytes are the checksum of all the
   others (SHA-1, or SHA-256 in a repository of such names).  So a git that could not unpack it met another
   trouble, a full disk for one, and the pack is good for another time. */
int wpe_gitwatch_pack_is_whole(const void *bytes, size_t n);

#endif /* WE_GITWATCH_H */
