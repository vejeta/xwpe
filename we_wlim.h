#ifndef WE_WLIM_H
#define WE_WLIM_H

/* we_wlim.h -- the one owner of the input method of the native Wayland
   display: dead keys and Compose sequences.

   The compositor sends raw keys; making an accent out of them is the
   client's job.  This owner holds the libxkbcommon Compose table of the
   user's locale and its state, and decodes every key press the display
   delivers, so a dead acute then "e" gives "e with an acute accent" and a
   Compose key then "o" and "c" gives the copyright sign, as under X11
   (we_xim.c).  Where there is no Compose table, the editor's own dead key
   table (we_keymap.c) does what it can.

   Invariants:
    - The owner is opened once, when the display connects, before the first
      key (wpe_wl_im_open), never on a key.
    - Every key press is decoded by wpe_wl_im_lookup, so a key the Compose
      state keeps (a dead key, a step of a sequence) is never also seen by
      the editor as a plain key.
    - A half typed sequence is dropped when the keyboard leaves the window,
      a new keymap arrives, or the editor throws the keys away.
    - It makes no Wayland call and names no key symbol, so its unit test
      needs no compositor.  tests/check-wayland-input-method.sh keeps every
      libxkbcommon Compose call and every read of a key's text here. */

#include <xkbcommon/xkbcommon.h>

/** The most bytes of text one key press may give the editor. */
#define WPE_WL_IM_TEXT_MAX 64

/**
 * wpe_wl_im_open - Open the Compose table of the user's locale.
 * @ctx: the xkb context of the display.
 *
 * What the user gets: dead keys and Compose sequences work from the first key
 * of the session, with the sequences of the locale, of $XCOMPOSEFILE and of
 * ~/.XCompose.  A locale with no table is no error: the editor's own dead key
 * table is used (trace "wl im open compose=0").  Opening twice reopens.
 */
void wpe_wl_im_open(struct xkb_context *ctx);

/**
 * wpe_wl_im_close - Free the table and the state.
 *
 * Called before the xkb context goes.  A second call does nothing.
 */
void wpe_wl_im_close(void);

/**
 * wpe_wl_im_lookup - Decode one key press into text and a key symbol.
 * @state: the keyboard state of the display, with the modifiers as of the key.
 * @code: the xkb keycode of the key.
 * @buffer_return: receives the text, UTF-8, not ended by a NUL.
 * @buffer_size: its size.
 * @keysym_return: receives the key symbol, NoSymbol (0) when there is none.
 *
 * What the user gets: a dead key followed by a letter gives the accented
 * letter; a sequence that does not exist types nothing and the next key is
 * plain; a modifier pressed alone changes nothing.
 * Return: the number of bytes of text; 0 when the key gave no character (the
 * sequence kept it, the key cancelled a sequence, a modifier, or a text too
 * long for @buffer_size).
 */
int wpe_wl_im_lookup(struct xkb_state *state, xkb_keycode_t code,
                     char *buffer_return, int buffer_size,
                     xkb_keysym_t *keysym_return);

/**
 * wpe_wl_im_reset - Drop what is half typed.
 * @why: a word for the trace, the reason the keys are thrown away.
 *
 * What the user gets: after a chord, a dropped type-ahead or a new layout,
 * the next plain letter is the user's own and not the tail of an accent.
 * Traces "wl im reset <why>" only when something was waiting.
 */
void wpe_wl_im_reset(const char *why);

/**
 * wpe_wl_im_focus_out - The keyboard left the window: drop what is half typed.
 *
 * What the user gets: an accent typed in another window is not glued onto the
 * first letter typed when the keyboard comes back.
 */
void wpe_wl_im_focus_out(void);

#endif /* WE_WLIM_H */
