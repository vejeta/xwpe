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
#include <X11/keysym.h>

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

#endif /* NO_XWINDOWS */

#endif /* WE_XIM_H */
