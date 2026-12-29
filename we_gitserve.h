/* we_gitserve.h -- the editor's end of the door a session's git comes to.
 *
 * The settings of a session's repositories are held read-only for it, for its whole life.  Its git works on a
 * copy, and here the text it left is judged and written into the held file itself: the same file, so the
 * session's hold on it stays and the session reads the new text at once.
 *
 * A line that changes more than a branch's tracking is asked before it runs.  The question is the caller's
 * (wpe_gitserve_asker_set); without one every such line is answered no. */
#ifndef WE_GITSERVE_H
#define WE_GITSERVE_H

/** Put the question @id to the user: may git run the words @argv, typed in @cwd, on the settings of the
 *  repository @repo (its git folder)?  @more: NULL, or every
 *  setting the words did not show that git's text has all the same, a line each ("| core.fsmonitor = x"),
 *  control bytes written out, one that names a program with its warning behind it; nothing is written before
 *  the answer.  With @argc 1 no command came with the text, and @cwd is the repository's git folder.
 *  The answer comes by wpe_gitserve_answer, now or later.  @argv is gone after the call.
 *  A question whose asker went away is taken back by a call with @argc 0. */
typedef void (*WpeGitserveAsker)(int id, const char *cwd, const char *repo, int argc, char *const *argv,
                                 const char *more);
void wpe_gitserve_asker_set(WpeGitserveAsker ask);

/** The row of the box that warns of a setting by its name. */
#define WPE_GITSERVE_CAREFUL_FMT "Careful: %s names a program that your own git will run."

/** How a line begins that says which setting was written: it is news, and the pane shows it as such. */
#define WPE_GITSERVE_TOLD_HEAD "git config: "

/** wpe_gitserve_answer -The user's answer to the question @id; one that is over already is no fault. */
void wpe_gitserve_answer(int id, int yes);

/** wpe_gitserve_begin - Open the door for the sessions started from now on, once; it stays until the editor ends.
 *  Where it cannot be opened, a session's git is refused by the hold as it was. */
void wpe_gitserve_begin(void);

#endif /* WE_GITSERVE_H */
