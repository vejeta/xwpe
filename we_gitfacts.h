/* we_gitfacts.h -- what git itself says it runs or reads.
 *
 * The review of a run marks the files git runs for the user: the hooks
 * folder, the scripts a config value names (an alias, a filter, a monitor),
 * and the config files git reads.  Git is the one that knows them, with its
 * own rules for quotes, comments, continuation lines, includes and the
 * per-repository settings, so the answer is git's: the output of
 * `git rev-parse --git-path hooks` and `git config --show-origin --list -z`.
 * This file turns those two answers into a set of places and says, for a
 * changed file, whether it lies in one.  It runs nothing and reads no config
 * file itself; whoever collects the answers runs git (see we_ai_ws.c).
 *
 * A file is compared two ways, as written and resolved, so a link the run
 * made on the way to a place (a hooks folder that is a link to another
 * folder) is marked itself, and a file behind the link is marked through
 * the resolved path.
 *
 * Plain C, we_path.h and the hash record (we_runhash.h) only: a unit test
 * links it with we_path.c, we_runhash.c, we_read.c and we_seen.c. */
#ifndef WE_GITFACTS_H
#define WE_GITFACTS_H

#include <stddef.h>
#include "we_path.h"
#include "we_runhash.h"

typedef struct WpeGitPlace {
 char *lex;                     /* the place as git's answer names it, made absolute and without "." and ".." */
 char *real;                    /* its resolved path (or the resolved folder above it and the missing rest) */
 int folder;                    /* a folder: everything below it counts */
 int runs;                      /* git runs it (a hook, a script a value names); 0: git only reads it */
} WpeGitPlace;

/* The config keys git takes the author and the committer of a commit from: user.*, author.* and committer.*, a
   name and an address each, and user.useConfigOnly, which forbids any that is not configured.  Git itself says
   which wins. */
enum { WPE_GIT_USER_NAME, WPE_GIT_USER_EMAIL, WPE_GIT_AUTHOR_NAME, WPE_GIT_AUTHOR_EMAIL, WPE_GIT_COMMITTER_NAME,
       WPE_GIT_COMMITTER_EMAIL, WPE_GIT_USER_CONFIG_ONLY, WPE_GIT_IDENTITY_VALUES };
extern const char *const wpe_git_identity_keys[WPE_GIT_IDENTITY_VALUES];
/** wpe_git_key_is_include - Is the setting @key one whose value names a config file (include.path, includeIf.*.path)? */
int wpe_git_key_is_include(const char *key);

typedef struct WpeGitFacts {
 WpeGitPlace *v;
 size_t n, cap;
 char **files;                  /* the config files git read, as origins named them */
 size_t nfiles, fcap;
 int failed;                    /* an answer was missing, cut or late: the facts are incomplete */
 char *git_identity[WPE_GIT_IDENTITY_VALUES];  /* the last value of each key of the identity the listing gave
                                   (git's own answer, includes counted), or NULL */
 char *user_git_identity[WPE_GIT_IDENTITY_VALUES];  /* the same as the user's own files gave it, before the project's
                                   were read (wpe_gitfacts_user_files_done) */
 unsigned char identity_from_project[WPE_GIT_IDENTITY_VALUES];  /* 1: the value stands in a file of the project's,
                                   not in one of the user's or one they include */
 size_t user_places;            /* the places of @v that came from the user's own files, the first of them */
 int user_places_known;         /* their listing is taken whole */
 char **state;                  /* files the answer hangs on that name no place: the user's config files that are not
                                   there, the branch, the config of a worktree */
 size_t nstate;
 int refused;                   /* failed, because git itself said that it cannot read this (a broken config) */
 int held;                      /* the last answer git gave: it cannot read the config files as they are now */
 int moved;                     /* wpe_gitfacts_cache_put did not keep it: a file it hangs on changed while git was
                                   asked, or was not known of before; it is to be asked again */
 int named;                     /* a "~name" path is in it: asked again when git gives another home */
 char **branch;                /* the config files git takes for some branch or remote only ("includeIf.onbranch",
                                   "includeIf.hasconfig"): their values are asked for, since his next checkout or
                                   remote makes them count */
 size_t nbranch;
 char **included;               /* every config file an include names, followed now or not */
 size_t nincluded;
} WpeGitFacts;

/* The place @i of the facts (from 0 to n - 1) when it is a config file git reads or would read, an include that is
   not active here counted; else NULL. */
const char *wpe_gitfacts_read_file(const WpeGitFacts *f, size_t i);

/* The listing of the user's own files is taken: keep the identity it gave, so that a project that names another can
   be told apart.  0, or -1 out of memory. */
int wpe_gitfacts_user_files_done(WpeGitFacts *f);

/* The identity git would commit as in the place the facts were asked in: the last value of each key of
   wpe_git_identity_keys, an empty one passed over as git does.  @who receives the texts or NULL, one per key.
   Return: how many were found.  The text lives in the facts and dies with them; it is personal data: no caller prints it. */
int wpe_gitfacts_identity(const WpeGitFacts *f, const char *who[WPE_GIT_IDENTITY_VALUES]);

/* Does git take $EMAIL as an address for the identity @who?  Not when user.email is set, and not when
   user.useConfigOnly is on and no address is configured: git then refuses the commit. */
int wpe_git_identity_takes_mail_variable(const char *const who[WPE_GIT_IDENTITY_VALUES]);

void wpe_gitfacts_init(WpeGitFacts *f);
void wpe_gitfacts_free(WpeGitFacts *f);

/* The answer of `git rev-parse --git-path hooks`, asked in @dir (the work tree):
   the folder git runs the repository's hooks from.  Each line after the first is a file git's answer hangs on
   (WPE_GITFACTS_STATE_PATHS), there or not.  A path git wrote relative (an older git has no
   --path-format) is taken against @dir.  0, or -1 out of memory. */
#define WPE_GITFACTS_STATE_PATHS "--git-path HEAD --git-path config.worktree --git-path reftable/tables.list"
int wpe_gitfacts_take_hooks(WpeGitFacts *f, const char *answer, const char *dir);

/* The answer of `git config --show-origin --list -z`, asked in @dir: every config
   file named as an origin is a place git reads, and every word of every value
   that names a path (after a leading "!" and shell quotes are taken off, resolved
   against @dir and against the folder of the file the value came from) is a place
   git runs.  An include's own path is read, not run.  0, or -1 out of memory. */
int wpe_gitfacts_take_config(WpeGitFacts *f, const char *buf, size_t len, const char *dir);

/* The listing of one file of @f->branch, as wpe_gitfacts_take_config, except that
   the identity git commits as is left as it is: that file does not count now.
   0, or -1 out of memory. */
int wpe_gitfacts_take_branch_config(WpeGitFacts *f, const char *buf, size_t len, const char *dir);

/* The listing of one file the sandbox hides from the other questions (no --includes):
   only the hooks folder it names and the files it includes are taken from it.
   @written is the file's name as its include writes it; git was asked by where it
   leads, and the names inside are read against the folder of the written one.
   0, or -1 out of memory. */
int wpe_gitfacts_take_hidden_config(WpeGitFacts *f, const char *buf, size_t len, const char *dir,
                                    const char *written);

/* Does the listing hold a "%(prefix)/" path while git has not said what it puts
   there?  Ask it before the listing is taken: a path that needs it and has none
   marks the facts incomplete. */
int wpe_gitfacts_needs_prefix(const char *listing, size_t len);
/* What git puts for "%(prefix)/": its answer, "" when it keeps the words as they
   are, NULL when it gave none. */
void wpe_gitfacts_prefix_set(const char *prefix);

/* Does the listing include a file, or name the hooks folder, by a "~name" path
   whose home git has not said?  1 with the name in @name: ask git and give the
   answer to wpe_gitfacts_home_set.  Other values are not asked about. */
int wpe_gitfacts_needs_home(const char *listing, size_t len, char *name, size_t sz);
/* The home git gave for "~name", "" when it has none for that name.  A home
   is kept for the session; "" is replaced when git later gives one, and the
   kept answers that lacked it are then asked again. */
void wpe_gitfacts_home_set(const char *name, const char *home);

/* Say that an answer could not be had: the facts are marked incomplete. */
void wpe_gitfacts_fail(WpeGitFacts *f);

/* The same, when git itself said that it cannot read what it was asked about. */
void wpe_gitfacts_refuse(WpeGitFacts *f);

/* The tool word for a changed file ("git runs", "git reads"), or NULL when no
   place of git holds it.  @path: absolute path of the changed file, present or not. */
const char *wpe_gitfacts_mark(const WpeGitFacts *f, const char *path);

/* The config files git read (the origins), for the caller to show to the next
   run read-only.  @i from 0; NULL past the last. */
const char *wpe_gitfacts_file(const WpeGitFacts *f, size_t i);

/* ---- the answers kept between questions ----
 *
 * Asking git costs a sandboxed run, and the edit tool asks about every write.
 * An answer is kept for its workspace and is good while every config file it
 * came from (the origins git named, and every include, one that is not there
 * yet included), every config file of the user's that git would read if it were
 * there, and the branch (an include can hang on it) is in the state it was in:
 * the same content, or still not there.  One config
 * edit, an include made, a checkout, or a link swapped and the next question asks git
 * again.
 *
 * "Git cannot read it" is no answer that names nothing: when git refuses a
 * repository it answered for before, its last answer is held (@held) until those
 * files change again. */

/* The answer kept for @dir, when every file it came from is as it was; NULL
   when there is none or it is stale. */
const WpeGitFacts *wpe_gitfacts_cache_get(const char *dir);

/* The files an answer can hang on, as they were before git was asked.  A config that changes while git reads it
   leaves an answer that is true of neither text, and nothing in the answer shows it: so the files are looked at
   before the question and again when the answer is in, and only an answer both looks agree on is kept.  Note all
   that is known to matter, then ask.  Zeroed is empty; wpe_gitfacts_before_free gives it back. */
typedef struct WpeGitFactsBefore { WpeRunHashes ids; } WpeGitFactsBefore;

/* The user's own config files, there or not, and what they included when git last answered. */
void wpe_gitfacts_before_user(WpeGitFactsBefore *b);
/* The files of the repository @dir (its work tree, or a bare one's folder) in its git folder @gitdir and the
   shared one @common (either may be NULL), and all its last answer hung on. */
void wpe_gitfacts_before_repository(WpeGitFactsBefore *b, const char *dir, const char *gitdir, const char *common);
/* All that the answer @f hangs on: for asking again after one that was not kept. */
void wpe_gitfacts_before_answer(WpeGitFactsBefore *b, const WpeGitFacts *f);
void wpe_gitfacts_before_free(WpeGitFactsBefore *b);

/* Was every file @f hangs on noted in @user or @own (either may be NULL), and is it unchanged?  For a refusal:
   is everything that was noted unchanged? */
int wpe_gitfacts_stood_still(const WpeGitFacts *f, const WpeGitFactsBefore *user, const WpeGitFactsBefore *own);

/* Keep @f as the answer for @dir, asked after @user and @own were noted.  It
   takes the facts over (@f is left empty)
   and returns the kept copy, or NULL when the answer is incomplete (it is not
   kept, and @f stays the caller's), when a file it hangs on did not stand still
   (@f->moved: ask again) or memory ran out.  For a refusal of git's
   (@f->refused) it returns the last answer, held, when there was one. */
const WpeGitFacts *wpe_gitfacts_cache_put(const char *dir, WpeGitFacts *f, const WpeGitFactsBefore *user,
                                          const WpeGitFactsBefore *own);

/* The next name whose home is to be asked for, from *@at (0 to begin): one git
   had none for, or one not asked yet in this task.  1 with it in @name, else
   0. */
int wpe_gitfacts_next_home_to_ask(size_t *at, char *name, size_t sz);
/* A new task begins: the names git had no home for are forgotten, and every
   home kept is asked for anew.  Another home than the one
   kept takes its place, the old one guarded until the next task, and the kept
   answers that hung on a name are asked again.  "No home" displaces none. */
void wpe_gitfacts_homes_new_task(void);

/* Forget every kept answer (for a test, and for a new session). */
void wpe_gitfacts_cache_clear(void);

#endif /* WE_GITFACTS_H */
