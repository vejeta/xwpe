/* we_contain_hold.h -- the held start of an overlay: the folders on the way to its lower folder are
 * watched from before the pin until the sandbox's first process says it is ready.
 *
 * An overlay's lower folder cannot be told from inside the sandbox (the place has the overlay's
 * device and the upper folder's inode), and bubblewrap makes no comparison for it.  So the editor
 * holds the start: it watches every name on the way from the root to the lower folder, the helper
 * writes READY once its own checks passed and waits, and the editor lets it go (GO) only when
 * nothing on that way changed, or ends the start (ABORT).  inotify queues an event inside the same
 * operation that changes a folder, whatever the mount namespace, so a change before READY is in the
 * queue when READY is read.  Other files that change in those folders do not matter: only the names
 * of the way are read.
 *
 * One inotify instance for the editor's whole life (the system gives few); the watches of a start
 * are added and removed with it.  An overlay start that cannot be watched is refused, never run
 * unwatched.  Linux only, as overlays are.
 */
#ifndef WE_CONTAIN_HOLD_H
#define WE_CONTAIN_HOLD_H

#include <stddef.h>
#include <stdint.h>

typedef struct WpeContainHold WpeContainHold;

/* How many holds can be open at once (a start holds only from its plan to its first process's
   word); a ninth takes over the oldest one's slot, and the oldest never says go. */
#define WPE_HOLD_TEST_SLOTS 8

/* Why a hold could not be made (the sentence names it; the editor says it). */
#define WPE_HOLD_WHY_MAX 200

/**
 * wpe_hold_open - Watch the way to each lower folder, before the places are pinned.
 * @lowers: the lower folders (absolute, real paths); @n: how many; @why: receives the reason when no
 * hold could be made (why the sentence says what it says), @whysz its room.
 * Return: the hold, or NULL: no watch could be had (@why says so), or a link stands on the way.
 */
WpeContainHold *wpe_hold_open(const char *const *lowers, size_t n, char *why, size_t whysz);

/**
 * wpe_hold_check - May the start go on?
 * @h: the hold; @place: receives the lower folder whose way changed (or ""); @n: its room.
 * Return: 1 for GO (nothing on any way changed since wpe_hold_open), 0 for ABORT.  The queue is read
 * here, so the answer is the state at this moment.
 */
int wpe_hold_check(WpeContainHold *h, char *place, size_t n);

/** wpe_hold_test_after_watches - A unit test's function, run once a hold's watches stand (NULL: none). */
void wpe_hold_test_after_watches(void (*fn)(void));

/** wpe_hold_close - Let go of the watches of a hold and free it.  @h may be NULL. */
void wpe_hold_close(WpeContainHold *h);

/**
 * wpe_hold_event_aborts - Does an event on a watched folder mean the way changed?
 * @mask: the event's mask (IN_*); @name: the name it carries, or NULL; @next: the name on the way in
 * that folder, "" for the lower folder itself.
 * Return: 1 when it does.  The one judge, so a row can feed it each kind of event.
 */
int wpe_hold_event_aborts(uint32_t mask, const char *name, const char *next);

#endif /* WE_CONTAIN_HOLD_H */
