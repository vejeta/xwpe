/* we_gitfront.h -- xwpe-contain under the name git.
 *
 * In a session this program stands where the session's git is, so a git that
 * would write a held name can be seen before it runs.  Every other line
 * becomes the real git: same words, name, terminal, signals and status.  The
 * program's own file (xwpe-contain.c) starts it. */
#ifndef WE_GITFRONT_H
#define WE_GITFRONT_H

/* Where the real git is while the front stands in its place, and the variable that names another. */
#define WPE_GITFRONT_REAL     "/run/xwpe-git/git"
#define WPE_GITFRONT_ENV_REAL "XWPE_GIT_REAL"

/** wpe_gitfront_wanted - Was the program called as git, or as one of git's links (git-upload-pack)? */
int wpe_gitfront_wanted(const char *argv0);

/** wpe_gitfront_real - The real git's path, or NULL with errno ELOOP when it is this very program. */
const char *wpe_gitfront_real(void);

/**
 * wpe_gitfront_asked - Does the line @argv write settings this session holds, and did the editor take it?
 * @argc, @argv: the line as the front was called (argv[0] is its name).
 * Return: the status to end with when the editor answered; -1 when the line is git's own business and the
 * front becomes git: it writes nothing held, or there is no door.
 */
int wpe_gitfront_asked(int argc, char **argv);

/** wpe_gitfront_say_unstarted - Say why the real git at @path (NULL: named by nobody usable) did not
 *  start, from errno.  Return: the shell's status for it, 126 or 127. */
int wpe_gitfront_say_unstarted(const char *path);

#endif /* WE_GITFRONT_H */
