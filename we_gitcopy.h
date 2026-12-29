/* we_gitcopy.h -- one git of a session, run on a copy of the repository's settings.
 *
 * Git replaces its settings' file by another one.  In a session that file is held read-only, and a file put
 * in its place would take the hold away with it.  So the git that has to write settings is shown a folder
 * that stands for the repository's common one: a copy of the settings, and links to everything else.  It works
 * in the repository as ever and leaves the settings it wants in the copy, for the editor to judge and write.
 *
 * The repository's hooks run as they would, with nothing of this in their environment.
 *
 * Plain C, a part of the front over git (we_gitfront.h). */
#ifndef WE_GITCOPY_H
#define WE_GITCOPY_H

#include <stddef.h>
#include <sys/types.h>

#include "we_gitacts.h"
#include "we_path.h"

typedef struct {
 char folder[WPE_PATH_SIZE];      /* stands for the common folder, "" when there is none */
 char root[WPE_PATH_SIZE];        /* the folder made for this run, which holds it, or "" */
 dev_t dev;                       /* ... and its identity as it was made, */
 ino_t ino;                       /* so that only that folder is taken away */
 char common[WPE_PATH_SIZE];      /* the repository's own common folder */
 char gitdir[WPE_PATH_SIZE];      /* the git folder of the work tree */
 char top[WPE_PATH_SIZE];         /* the work tree */
 char hooks[WPE_PATH_SIZE];       /* where the repository's hooks are */
 char *from;                      /* the settings as they were */
} WpeGitcopy;

/** wpe_gitcopy_make - Make the folder for the repository that @ask's git answers for.
 *  Return: 0, or -1 when its settings are not held here or the folder cannot be made (nothing to drop). */
int wpe_gitcopy_make(WpeGitcopy *c, const WpeGitAsk *ask);

/** wpe_gitcopy_run - Run the git at @real with the words @argv on the copy, or with @c NULL as it is, and
 *  wait for it.  Return: the shell's status of it. */
int wpe_gitcopy_run(const WpeGitcopy *c, const char *real, char *const *argv);

/** wpe_gitcopy_ask - Run the git at @real with the words @argv, unheard, for the first line it prints.
 *  @out, @n: receives that line.  Return: the shell's status of it. */
int wpe_gitcopy_ask(const char *real, char *const *argv, char *out, size_t n);

/** wpe_gitcopy_ask_all - As wpe_gitcopy_ask, for all it prints.
 *  @out: receives the @len bytes and a zero byte behind them, to free; NULL out of memory. */
int wpe_gitcopy_ask_all(const char *real, char *const *argv, char **out, size_t *len);

/** wpe_gitcopy_text- The settings git left in the copy.  Return: a text to free, or NULL. */
char *wpe_gitcopy_text(const WpeGitcopy *c);

/** wpe_gitcopy_take_up - Somebody has written the repository's settings meanwhile: put what git left in the copy on
 *  top of them, as if git had started from there.  What comes out is only what is proposed; the editor judges it.
 *  What the user gets: a push is tracked though its own hook, or he himself, changed a setting under it.
 *  Return: 0, or -1 with nothing changed when both wrote the same lines. */
int wpe_gitcopy_take_up(WpeGitcopy *c);

/** wpe_gitcopy_drop - Take the folder away. */
void wpe_gitcopy_drop(WpeGitcopy *c);

/** wpe_gitcopy_hook - Was the program called as a hook of a git on a copy?  Then become the repository's own
 *  hook, in the environment it always had.  Return: 0 when it was not called so, else the status of a hook
 *  that did not start. */
int wpe_gitcopy_hook(char *const *argv);

#endif /* WE_GITCOPY_H */
