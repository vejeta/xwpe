/* we_gitserve.h -- the editor's end of the door a session's git comes to.
 *
 * The settings of a session's repositories are held read-only for it, for its whole life.  Its git works on a
 * copy, and here the text it left is judged and written into the held file itself: the same file, so the
 * session's hold on it stays and the session reads the new text at once.
 *
 * A text that changes more than a branch's tracking is asked about before it is written.  The question is the
 * caller's (wpe_gitserve_asker_set); without one every such text is answered no. */
#ifndef WE_GITSERVE_H
#define WE_GITSERVE_H

/** One question about the settings of a repository.  Its texts are gone after the call. */
typedef struct {
 int id;
 const char *repo;                /* the repository's git folder */
 const char *cwd;                 /* where the command was typed, as it says; @repo when there is none */
 int argc;                        /* 1: no command came with the text; 0: the asker went away, take it back */
 char *const *argv;
 const char *changes;             /* every setting a yes writes, a line each ("| core.fsmonitor = x"), control
                                     bytes written out, one that names a program with its warning behind it */
 int said;                        /* the words say exactly this one change (wpe_gitset_is_said) */
} WpeGitserveQuestion;

/** Put the question to the user.  The answer comes by wpe_gitserve_answer, now or later. */
typedef void (*WpeGitserveAsker)(const WpeGitserveQuestion *q);
void wpe_gitserve_asker_set(WpeGitserveAsker ask);

/** The row of the box that warns of a setting by its name. */
#define WPE_GITSERVE_CAREFUL_FMT "Careful: %s names a program that your own git will run."

/** The row that names the file a yes writes, when the repository's settings are a link to it. */
#define WPE_GITSERVE_LINKED_FMT "These settings are a link. A yes writes the file\n| %s"

/** How a line begins that says which setting was written: it is news, and the pane shows it as such. */
#define WPE_GITSERVE_TOLD_HEAD "git config: "

/** What came of a question.  _NOT_ASKED: the user never saw it, and git says so instead of a no he did not give. */
typedef enum { WPE_GITSERVE_NO, WPE_GITSERVE_YES, WPE_GITSERVE_NOT_ASKED } WpeGitserveAnswer;

/** wpe_gitserve_answer - The answer to the question @id; one that is over already is no fault. */
void wpe_gitserve_answer(int id, WpeGitserveAnswer answer);

/** wpe_gitserve_begin - Open the door for the sessions started from now on, once; it stays until the editor ends.
 *  Where it cannot be opened, a session's git is refused by the hold as it was. */
void wpe_gitserve_begin(void);

#endif /* WE_GITSERVE_H */
