/* we_gitdoor.h -- the door a session's git knocks on to have the repository's settings changed.
 *
 * The front over git (we_gitfront.h) sends the words and the folder; the editor asks the user and answers
 * with what the one approved git printed and its status.  Both ends of that talk are here.
 *
 * Plain C: sockets and the owner of formatted text. */
#ifndef WE_GITDOOR_H
#define WE_GITDOOR_H

#include <stddef.h>

#include "we_gitacts.h"

/* Where a session finds the door, beside the real git. */
#define WPE_GITDOOR_PATH   "/run/xwpe-git/door"
#define WPE_GITDOOR_MAX    (64u * 1024u)   /* the largest request and the largest answer */

/* What the front says when the editor ends before its answer. */
#define WPE_GITDOOR_GONE        "git: The editor has gone. Nothing was changed.\n"
#define WPE_GITDOOR_GONE_BEGUN  "git: The editor has gone. The change may not be complete.\n"

/** One request as the editor has it. */
typedef struct {
 int fd;                                  /* the connection, -1 when none */
 char *text;                              /* the request's bytes */
 const char *cwd;                         /* the folder the line was typed in */
 char *argv[WPE_GITACT_WORDS + 1];        /* the words, argv[0] is "git" */
 int argc;
} WpeGitRequest;

/** wpe_gitdoor_ask - The front's end: ask for @argv typed in @cwd and print the answer.
 *  Return: the status to end with, or -1 when there is no door to ask at. */
int wpe_gitdoor_ask(const char *path, const char *cwd, int argc, char *const *argv);

/** wpe_gitdoor_listen - Open the door at @path.  Return: its descriptor, or -1 (errno). */
int wpe_gitdoor_listen(const char *path);

/** wpe_gitdoor_take - Read the next request from the door @listener into @r.
 *  Return: 0, or -1 when there is none or it could not be read whole (nothing to close). */
int wpe_gitdoor_take(int listener, WpeGitRequest *r);

/** wpe_gitdoor_gone - Has the one who asked gone away? */
int wpe_gitdoor_gone(const WpeGitRequest *r);

/** wpe_gitdoor_begun - Tell the one who asked that git runs now. */
void wpe_gitdoor_begun(const WpeGitRequest *r);

/** wpe_gitdoor_answer - Give @status and @n bytes of @out to the one who asked, and close. */
void wpe_gitdoor_answer(WpeGitRequest *r, int status, const char *out, size_t n);

/** wpe_gitdoor_close - Close without an answer and free the request. */
void wpe_gitdoor_close(WpeGitRequest *r);

#endif /* WE_GITDOOR_H */
