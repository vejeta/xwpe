/* we_far.h -- does a folder answer?
 *
 * A call on a mount that died sleeps in the kernel: no signal gets the editor
 * out of it, so the windows' unsaved text goes with it.  A child makes such a
 * call first and the editor waits for the child, which it can give up on.
 */
#ifndef WE_FAR_H
#define WE_FAR_H

#include <sys/types.h>

/* How long a folder is waited for. */
#define WPE_FAR_ANSWER_MS 2000

/* How many folders are asked at the same time; more are asked in turns. */
#define WPE_FAR_ASK_MAX   64

/** wpe_far_answers_each - Ask the @n folders of @path all at once, waiting at
 * most @ms milliseconds for all of them; @answered gets 1 or 0 for each.
 *
 * What the user gets: several dead folders cost one wait, and the folders that
 * live are known however many dead ones stand before them.
 */
void wpe_far_answers_each(const char *const *path, int n, int ms, char *answered);

/** wpe_far_answers_as_heard - wpe_far_answers_each, calling @heard with @data
 * each time answers have been marked, so that work on a folder does not wait for
 * the others.  @heard returns 0 when nothing more is waited for.
 */
void wpe_far_answers_as_heard(const char *const *path, int n, int ms, char *answered,
                              int (*heard)(void *data), void *data);

/** wpe_far_answers - Does the file system of the folder @path answer within
 * @ms milliseconds?
 * Return: 1 when it does, whatever it answers, and when nobody could be sent to
 * ask; 0 when it is silent, when the child that asked was killed, or when @ms is
 * not above 0.  A child that stayed silent is not taken as proof about its
 * folder: the next question sends another, a few per folder at most.  This and
 * the two above are the editor's own looks.
 *
 * What the user gets: the editor learns that a folder is dead without going
 * to sleep on it.
 */
int wpe_far_answers(const char *path, int ms);

/** wpe_far_answers_asked - wpe_far_answers for what the user asked for (Save,
 * Save As, the File Manager): past the few, one more child is sent when the
 * newest is some seconds old, up to a larger limit for the folder.
 *
 * What the user gets: pressing again reaches a folder that answers again or was
 * mounted anew.
 */
int wpe_far_answers_asked(const char *path, int ms);

/** wpe_far_asks_no_more - Is @path past that larger limit?
 *
 * What the user gets: the editor can tell him to save somewhere else instead of
 * letting him try for ever.
 */
int wpe_far_asks_no_more(const char *path);

/** wpe_far_is_quick - Does one call on @path, a folder that has just answered,
 * return within @ms milliseconds?  Made by the editor itself, so the time of a
 * child's start on a busy machine is not in it; one of two tries is enough.
 *
 * What the user gets: work of many small calls, which he did not ask for, goes
 * only to a folder where they take no time.
 */
int wpe_far_is_quick(const char *path, int ms);

/** wpe_far_set_end - Name what gives the descriptor that turns readable when
 * the editor is asked to end (-1: none, or the end is at work already).  Every
 * wait of this owner is given up then, as if the folder were silent.
 *
 * What the user gets: a terminal closed while a folder is being asked starts
 * the end at once.
 */
void wpe_far_set_end(int (*fd)(void));

/** wpe_far_end - End the child @pid, which did not answer.
 *
 * The signal goes only while the number is still that child's: SIGCHLD is held
 * from the look to the signal, so the reaper cannot free the number between.
 */
void wpe_far_end(pid_t pid);

/* For an owner whose own child works in a folder that may not answer (the walk
   of we_walk.c): its children count with those that ask. */

/** wpe_far_may_send - May the user's request send one more child to @path?
 * No, when as many as are allowed sleep there already. */
int wpe_far_may_send(const char *path);

/** wpe_far_shut_places - The folders wpe_far_may_send answers "no" for, by their whole path.
 * @into: room for @max of them; they are good until the next call of this owner.
 * Return: how many. */
int wpe_far_shut_places(const char **into, int max);

/** wpe_far_leave_asleep - End the child @pid sent to @path @age ms ago, and remember
 * it for as long as it sleeps there.  @rd: its pipe, owned here from now on. */
void wpe_far_leave_asleep(const char *path, pid_t pid, int rd, long age);

/** wpe_far_heard - A child came through @path: the children left there before it
 * wait on a mount that is gone. */
void wpe_far_heard(const char *path);

/** wpe_far_kill_set - Name what sends the signal of wpe_far_end (kill); NULL
 * gives kill back.  For the unit test. */
void wpe_far_kill_set(int (*send)(pid_t pid, int sig));

#endif /* WE_FAR_H */
