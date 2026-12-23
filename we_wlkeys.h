/* we_wlkeys.h -- the one owner of the keys the Wayland compositor delivered.
 *
 * libwayland hands the client every pending event at once, through callbacks,
 * and the editor asks for one key at a time.  The keys wait here, in a queue
 * that grows (Xlib's own queue does the same for the X11 backend), so a key
 * typed faster than the editor reads it is not lost.
 *
 * What the user gets: text typed or pasted while the editor is busy is all
 * there when the editor comes back to read it, in the order it was typed.
 *
 * Invariants:
 *  I1. Every key given to wpe_wlkeys_add with a code other than 0 is returned
 *      by wpe_wlkeys_next or wpe_wlkeys_take exactly once, or is counted as
 *      dropped (a question's settle, the display's end) or as refused (the
 *      ceiling, or an allocation the system refused).
 *      added == taken + dropped + refused + waiting, always.
 *  I2. wpe_wlkeys_next returns keys in the order they were added;
 *      wpe_wlkeys_take removes one and leaves the order of the others.
 *  I3. wpe_wlkeys_add is safe at any depth: it only stores.  It never paints,
 *      never reads the connection and never calls the editor, so the pointer
 *      poll that runs inside a repaint may bring keys in.
 *  I4. A refusal is counted, and told once at the reader's next turn
 *      (wpe_wlkeys_refused_take).  There is no other way to lose a key.
 *
 * The state is static in we_wlkeys.c: nothing outside reads the queue.  The
 * file calls no libwayland and no editor function, so it builds and is tested
 * without a compositor.  tests/check-wayland-keys.sh holds the rules.
 */
#ifndef WE_WLKEYS_H
#define WE_WLKEYS_H

/* The most keys that may wait.  A slot is 4 bytes, so the ceiling is 256 KB;
   a held key repeating at 25 a second needs 44 minutes of an editor that
   reads nothing to reach it. */
#define WPE_WLKEYS_MAX 65536

/* Where the queue starts; it doubles up to WPE_WLKEYS_MAX. */
#define WPE_WLKEYS_START 64

/** A decoded key arrived.  @code 0 is no key and is ignored.  Whether the
    code is a character or a key is in its number (we_keycode.h). */
void wpe_wlkeys_add(int code);

/** The hold the next key added comes with (0 for none, which is what a key
    comes with when this was not called): the number of the press that began
    the hold of the key the user holds down, so a repeat read after its release
    is still told as a repeat. */
void wpe_wlkeys_next_hold(unsigned long hold);

/** The hold of the key last taken out of the queue, when it is @code, else 0. */
unsigned long wpe_wlkeys_last_hold(int code);

/** The oldest key, taken; 0 when none waits. */
int wpe_wlkeys_next(void);

/** The oldest key that @is_it accepts, taken, the others kept in order.
    Return: its code, or 0 when none is accepted. */
int wpe_wlkeys_take(int (*is_it)(int code, void *arg), void *arg);

/** How many keys wait. */
int wpe_wlkeys_waiting(void);

/** Forget every waiting key.  Return: how many went. */
int wpe_wlkeys_drop_all(void);

/** How many keys were refused since the last call, for the one line that
    tells the user. */
int wpe_wlkeys_refused_take(void);

/** The counters since the start: keys added (refused ones included), taken,
    refused and dropped. */
void wpe_wlkeys_counts(long *added, long *taken, long *refused, long *dropped);

#ifdef WPE_WLKEYS_TEST_ENTRY
/** For the unit test only: it is compiled into test_wlkeys alone
    (WPE_WLKEYS_TEST_ENTRY in its CFLAGS), so the editor does not carry it.
    The @nth growth of the queue and every one after it is refused, as when
    the system has no memory left; 0 lifts it.  wpe_wlkeys_end lifts it too. */
void wpe_wlkeys_refuse_growths_from_for_test(int nth);
#endif

/** Free the queue and start the counters again, at the display's end. */
void wpe_wlkeys_end(void);

#endif
