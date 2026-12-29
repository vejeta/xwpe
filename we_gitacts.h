/* we_gitacts.h -- what a git command line does to the repository's settings.
 *
 * A session's repository is held read-only where git keeps what it runs.  A
 * git that has to write there is known from its words, so it is run on a copy
 * of the settings, and the user is asked about the text it left.  This table
 * only decides whether to make the copy: the hold is the wall, so a missing
 * line costs git's own refusal and a line too many costs one copy.
 *
 * Plain C: no editor and no process.  What only git can tell is asked through
 * the caller's WpeGitAsk; without one the answer is the careful one. */
#ifndef WE_GITACTS_H
#define WE_GITACTS_H

#include <stddef.h>

/* What the words do.  PASS: nothing held is written.  TRACKING: only a
   branch's own settings are written.  SETTINGS: the user is asked. */
typedef enum { WPE_GITACT_PASS, WPE_GITACT_TRACKING, WPE_GITACT_SETTINGS } WpeGitActClass;

/* The held names one run of the words has to write. */
#define WPE_GITACT_CONFIG    1u   /* config and config.worktree */
#define WPE_GITACT_MODULES   2u
#define WPE_GITACT_INFO      4u
#define WPE_GITACT_WORKTREE  8u   /* one worktree's own folder, named in @worktree */

#define WPE_GITACT_WORDS     1024 /* the most words one command may have */
#define WPE_GITACT_ALIASES   4    /* aliases of aliases followed */

typedef struct {
 WpeGitActClass cls;
 unsigned opens;                  /* WPE_GITACT_*: 0 for PASS */
 const char *worktree;            /* the word that names the worktree, or NULL */
} WpeGitAct;

/** The real git's answers. */
typedef struct {
 /** Run git with the line's own options and then @words (NULL ends them); the first line it
     prints goes into @out.  Return: its exit status, -1 when it did not run. */
 int (*git)(void *data, const char *const *words, char *out, size_t n);
 /** Is the folder of the worktree @name read-only here? */
 int (*held)(void *data, const char *name);
 void *data;
} WpeGitAsk;

/** wpe_gitact_command - Where the command word is in @argv (argv[0] is git): git's own options skipped.
 *  Return: its index, or @argc when the line has none. */
int wpe_gitact_command(int argc, char *const *argv);

/** wpe_gitact_judge - What the line @argv (argv[0] is git) does; @ask may be NULL.
 *  Without @ask a line that could write a branch's settings counts as one that does. */
WpeGitAct wpe_gitact_judge(int argc, char *const *argv, const WpeGitAsk *ask);

/**
 * wpe_gitact_alias - Put a plain alias's words in place of its name.
 * @argc, @argv: the line; @ask: git; @out: receives at most WPE_GITACT_WORDS words and a NULL;
 * @text, @n: room for the alias's words.
 * Return: the new number of words, or 0 when the command is no plain alias.
 */
int wpe_gitact_alias(int argc, char *const *argv, const WpeGitAsk *ask, char **out, char *text, size_t n);

#endif /* WE_GITACTS_H */
