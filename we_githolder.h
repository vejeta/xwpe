/* we_githolder.h -- whether a living program could still hold a lock in a git folder.
 *
 * git holds a lock by the name of a file alone: a `git commit` that waits in the user's text editor has no
 * descriptor open on index.lock.  So the question is asked of the processes: which of them has the file open,
 * and which git works in that repository. */
#ifndef WE_GITHOLDER_H
#define WE_GITHOLDER_H

#define WPE_GITHOLDER_NONE     0    /* every process was looked at, and none could hold it */
#define WPE_GITHOLDER_LIVES    1    /* one could: its number is in @pid */
#define WPE_GITHOLDER_UNKNOWN  2    /* this system does not show its processes */

/**
 * wpe_githolder_look - Could a process that runs now hold the lock @lock in the git folder @gitdir?
 * @lock, @gitdir: real paths; @pid: receives the process for WPE_GITHOLDER_LIVES, else 0.
 * Return: a WPE_GITHOLDER_* answer.
 *
 * What the user gets: a lock is called left behind only when nobody is there who could be using it.  A git that
 * only reads in that repository counts too, for its work is not known from outside.
 */
int wpe_githolder_look(const char *lock, const char *gitdir, long *pid);

#endif /* WE_GITHOLDER_H */
