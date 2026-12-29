/* we_gitdoor.h -- the talk between the front over a session's git and the editor.
 *
 * Two things are said through it, each a list of texts:
 *   WPE_GITDOOR_ASK, the folder, the repository's common folder, the words of the line
 *                                                        -> _YES, or _NO and a sentence
 *   WPE_GITDOOR_KEEP, the repository's common folder, the text git started from, the text it left
 *                                                        -> _YES, or _NO and a sentence
 * An ASK that was answered yes counts for the KEEP that follows on the same connection for the same
 * repository.
 *
 * Plain C: sockets and the owner of formatted text. */
#ifndef WE_GITDOOR_H
#define WE_GITDOOR_H

#include <stddef.h>

/* Where a session finds the door, beside the real git. */
#define WPE_GITDOOR_PATH   "/run/xwpe-git/door"

#define WPE_GITDOOR_ASK    "ask"
#define WPE_GITDOOR_KEEP   "keep"
#define WPE_GITDOOR_YES    "yes"
#define WPE_GITDOOR_NO     "no"

#define WPE_GITDOOR_MAX    (512u * 1024u)  /* the bytes of one message */
#define WPE_GITDOOR_TEXTS  1040            /* the texts of one message */

/* The words of one command that a question can be asked about, and what is said of longer ones. */
#define WPE_GITDOOR_WORDS_MAX  (32u * 1024u)
#define WPE_GITDOOR_WORDS_LONG "git: The command is too long to be shown in a question (over 32 KB). " \
                               "Nothing was changed."

/** One message, as far as it has arrived. */
typedef struct {
 unsigned char head[4];
 size_t got;                      /* bytes read, the four of the head included */
 char *bytes;
 int count;
 char *text[WPE_GITDOOR_TEXTS + 1];
} WpeGitdoorMsg;

/** wpe_gitdoor_connect - Go to the door at @path.  Return: a descriptor, or -1 when there is none. */
int wpe_gitdoor_connect(const char *path);

/** wpe_gitdoor_listen - Open the door at @path.  Return: its descriptor, which does not wait, or -1 (errno). */
int wpe_gitdoor_listen(const char *path);

/** wpe_gitdoor_accept - The next one at the door @listener.  Return: a descriptor that does not wait, or -1. */
int wpe_gitdoor_accept(int listener);

/** wpe_gitdoor_takes - Do @count texts go into one message? */
int wpe_gitdoor_takes(int count, const char *const *texts);

/** wpe_gitdoor_say - Send @count texts.  Return: 0, or -1 when they are too long or the other end is gone. */
int wpe_gitdoor_say(int fd, int count, const char *const *texts);

/** wpe_gitdoor_hear - Take what has arrived of a message on @fd.
 *  Return: 1 when @m is whole, 0 when more is to come (a descriptor that waits never gives it), -1 when the
 *  other end is gone or says what is no message.  Free @m with wpe_gitdoor_forget before the next one. */
int wpe_gitdoor_hear(int fd, WpeGitdoorMsg *m);

/** wpe_gitdoor_forget - Free a message and make it ready for the next one. */
void wpe_gitdoor_forget(WpeGitdoorMsg *m);

#endif /* WE_GITDOOR_H */
