/* we_gitlock.h -- git's lock on a settings file, held so that it never outlives the write.
 *
 * git takes the name config.lock beside its settings while it writes them, and stops for good at one that is
 * left behind.  The editor writes the same file under the same lock, and an editor can be killed at any
 * moment.  So a small process of its own holds the lock: when the editor is done, or gone, it takes the lock
 * away, and a text that was cut in the middle it writes to its end first. */
#ifndef WE_GITLOCK_H
#define WE_GITLOCK_H

#include "we_write.h"

typedef struct WpeGitlock WpeGitlock;

/**
 * wpe_gitlock_take - Take git's lock on the settings file @path, for a change of its text from @from to @to.
 * @err: receives the reason when it could not be taken: EEXIST when another git holds it.
 * Return: the lock, or NULL.  @path, @from and @to stay the caller's and are not read after the return.
 */
WpeGitlock *wpe_gitlock_take(const char *path, const char *from, const char *to, int *err);

/** wpe_gitlock_aside - The side file the write under @l goes through, so that its holder can clear it away. */
WpeWriteAside *wpe_gitlock_aside(WpeGitlock *l);

/** wpe_gitlock_writing - Say that the bytes of the file under @l change from here on (@on), or are whole again. */
void wpe_gitlock_writing(WpeGitlock *l, int on);

/** wpe_gitlock_free - Give the lock back: its name is gone when this returns. */
void wpe_gitlock_free(WpeGitlock *l);

#endif /* WE_GITLOCK_H */
