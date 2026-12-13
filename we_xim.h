/* we_xim.h -- the one owner of the X11 input method.
 *
 * Private to the X11 translation units (we_xterm.c, WeXterm.c).  Nothing
 * else names an Xlib input-method function (XOpenIM, XCreateIC, XFilterEvent,
 * XmbLookupString, XLookupString, ...): this file's functions do, and
 * tests/check-x11-input-method.sh fails the build when another file does.
 *
 * What the user gets: an accent typed with a dead key (a dead acute, then
 * "e") gives "e with an acute accent" in the text, also for the very first
 * key of a session; a key the platform composes for the user (an input
 * method server, the platform's own dead keys under libx11-compat) reaches
 * the editor as the finished character; and a half typed accent is never
 * left waiting to spoil the next letter after the editor threw the key away.
 *
 * Invariants:
 *  - The input method and its context are opened once, at start, before the
 *    first key (e_x_im_open), never on a key: a dead key that arrives before
 *    the context exists is lost, because nothing yet remembers it.
 *  - Every key press the editor reads is decoded by e_x_im_lookup, so a key
 *    the input method keeps (a dead key, a step of a compose sequence) is
 *    never also seen by the editor as a plain key.
 *  - The context's focus follows the window: a key that arrives while the
 *    context is believed unfocused sets its focus first (the window evidently
 *    has the keyboard, also where no focus event is ever sent, as on a server
 *    with no window manager).
 *  - Nothing is sent to the X server once the connection is gone.
 *  - The dead key the editor itself remembers when the input method gives
 *    none (the fallback table of we_xterm.c) lives here too, so a reset
 *    drops it with the input method's half composition.
 */
#ifndef WE_XIM_H
#define WE_XIM_H

#ifndef NO_XWINDOWS

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include "we_keymap.h"

/**
 * e_x_im_open - Open the input method and its context for the editor window.
 * @display: the connection the window is on.
 * @window: the editor's window, client and focus window of the context.
 *
 * Called once, at start, after the window is mapped and before the first key
 * is read.  With no input method (a server that has none, a locale it cannot
 * serve) the editor still decodes keys through the keyboard map alone.
 */
void e_x_im_open(Display *display, Window window);

/**
 * e_x_im_close - End the input method and its context.
 *
 * Called when the display is released.  Does nothing when the connection is
 * already gone (Xlib must not be called from its I/O error handler), and
 * does nothing a second time.
 */
void e_x_im_close(void);

/**
 * e_x_im_lookup - Decode one key press into text and a key symbol.
 * @event: the KeyPress.
 * @buffer_return: receives the text (UTF-8 when an input method decoded it).
 * @buffer_size: size of @buffer_return.
 * @keysym_return: receives the key symbol, NoSymbol when there is none.
 *
 * What the user gets: a dead key followed by a letter gives the accented
 * letter, a modifier pressed alone types nothing and leaves nothing waiting.
 * Return: the number of bytes of text; 0 when the key gave no character (the
 * input method kept it, a modifier, a lost connection, or a text too long
 * for @buffer_size).
 */
int e_x_im_lookup(XKeyEvent *event, char *buffer_return, int buffer_size,
		  KeySym *keysym_return);

/**
 * e_x_im_focus_event - Follow the window's keyboard focus.
 * @event: a FocusIn or FocusOut of the editor window.
 *
 * What the user gets: the input method knows when the window has the
 * keyboard, so a platform that composes text for the window (the Mac's dead
 * keys and Option layer) starts and stops with it, and an accent typed in
 * another window never lands in this one.  FocusIn gives the context the
 * focus; FocusOut takes it away and drops what is half typed (e_x_im_reset:
 * the editor's own pending dead key and the input method's half composition),
 * as Cocoa and GTK do, so a dead key typed before the window lost the keyboard
 * is not glued onto the first letter typed when it is back.  Focus events of a pointer or keyboard grab (a menu of the window manager)
 * do not change who holds the keyboard and are ignored.
 */
void e_x_im_focus_event(const XFocusChangeEvent *event);

/* The sides of the keyboard whose Alt (or Meta) key acts as Alt in the
 * editor: a mask of these two bits.  The other side composes text, as the
 * right Option key of a Mac does for the characters of its layout. */
#define E_X_ALT_NONE WPE_ALT_SIDE_NONE
#define E_X_ALT_LEFT WPE_ALT_SIDE_LEFT
#define E_X_ALT_RIGHT WPE_ALT_SIDE_RIGHT
#define E_X_ALT_BOTH (E_X_ALT_LEFT | E_X_ALT_RIGHT)

/**
 * e_x_im_set_alt_sides - Say which Alt keys act as Alt.
 * @sides: E_X_ALT_NONE, E_X_ALT_LEFT, E_X_ALT_RIGHT or E_X_ALT_BOTH.
 *
 * Read from the xwpe*altSide resource at start.  Until it is called the left
 * key acts as Alt and the right key composes.
 */
void e_x_im_set_alt_sides(int sides);

/**
 * e_x_im_alt_sides - The sides set to act as Alt.
 *
 * Return: the mask of E_X_ALT_LEFT and E_X_ALT_RIGHT.
 */
int e_x_im_alt_sides(void);

/**
 * e_x_im_note_modifier - Follow which Alt keys are held down.
 * @keysym: the key symbol of a key press or release.
 * @pressed: non-zero for a press, 0 for a release.
 *
 * The server tells which side an Alt or Meta key is on only in that key's own
 * event, and its modifier mask folds both sides into one bit.  So the owner
 * follows the Alt_L, Meta_L, Alt_R and Meta_R key events themselves.  Other
 * keys change nothing.  The state is forgotten when the window loses the
 * keyboard, because the release then goes to another window.
 */
void e_x_im_note_modifier(KeySym keysym, int pressed);

/**
 * e_x_im_alt_state - The modifier state of a key event, with Alt kept only
 * when an Alt key that acts as Alt is held.
 * @state: the event's state mask.
 * @altmask: the modifier bit the editor takes as Alt.
 *
 * What the user gets: with the left Option or Alt key as Alt, Alt-F opens
 * the File menu, and the right key typed with a letter gives the letter its
 * layout composes (right Option-E then E gives the accent), not a menu.  A
 * key event that shows the Alt bit while no Alt key is known to be down (a
 * latched modifier, a press the editor did not see) keeps it.
 * Return: @state, without @altmask when the Alt held is of a side that
 * composes.
 */
unsigned int e_x_im_alt_state(unsigned int state, unsigned int altmask);

/**
 * e_x_im_reset - Drop what is half typed.
 *
 * Used where the editor throws a key sequence away (a chord that ate the
 * key, a dropped typeahead), so the next plain letter is the user's own and
 * not the tail of an accent.  Drops the editor's own pending dead key and the
 * input method's half composition.
 */
void e_x_im_reset(void);

/**
 * e_x_im_compose_pending - The dead key waiting for its letter.
 *
 * Return: its key symbol, 0 when none waits.
 */
KeySym e_x_im_compose_pending(void);

/**
 * e_x_im_compose_set - Remember a dead key until the next letter.
 * @keysym: the dead key symbol the input method gave no accent for.
 */
void e_x_im_compose_set(KeySym keysym);

/**
 * e_x_im_compose_drop - Forget the pending dead key, and only that.
 *
 * What the user gets: a letter typed after a chord, or after a letter that
 * the pending accent does not combine with, is typed as it is.
 */
void e_x_im_compose_drop(void);

/* What the status row says, once, when an Option key that is not Alt is
   pressed on XQuartz: the setting that makes Option send Alt. */
#define E_X_OPTION_HINT_TEXT \
 "Option is not Alt here. Run: defaults write org.xquartz.X11 option_sends_alt -bool true, then restart XQuartz"

/**
 * e_x_im_option_hint_arm - Decide, at start, whether the Option hint is due.
 * @vendor: the server's vendor string, or NULL.
 * @display_name: the display name, or NULL.
 * @alt_bound: non-zero when an Alt key is bound (the xwpe.altMask resource
 * or the server's modifier map named a modifier).
 *
 * What the user gets: on XQuartz with no Alt key bound, an Alt menu that does
 * not open is explained on the status row.  XQuartz is told by its vendor
 * string or by "org.xquartz" in the display name its launcher gives.  Any
 * other server, or an Alt that is bound, never gets the hint.
 */
void e_x_im_option_hint_arm(const char *vendor, const char *display_name,
                            int alt_bound);

/**
 * e_x_im_option_hint_armed - Tell whether the hint is still to be said.
 *
 * Return: 1 when it is armed and not yet taken, else 0.
 */
int e_x_im_option_hint_armed(void);

/**
 * e_x_im_option_hint_take - The hint, once, for the press of an Option key.
 * @keysym: the key symbol of a key press.
 *
 * Return: E_X_OPTION_HINT_TEXT the first time an armed session sees the
 * group shift or a level shift that XQuartz gives the Option key, NULL at
 * every other time.
 */
const char *e_x_im_option_hint_take(KeySym keysym);

#endif /* NO_XWINDOWS */

#endif /* WE_XIM_H */
