/* we_wlim.c -- the one owner of the Wayland input method (see we_wlim.h) */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include <stdlib.h>
#include <string.h>
#include <xkbcommon/xkbcommon-compose.h>

#include "we_keymap.h"
#include "we_paint.h"
#include "we_utf8.h"
#include "we_wlim.h"

/* The key symbol that says "no key": the same 0 as xkb's NoSymbol. */
#define WL_IM_NO_KEYSYM 0

/* The locale a session has when its environment names none. */
#define WL_IM_DEFAULT_LOCALE "C"

/* The Compose table of the locale and the state that walks it.  Private:
   nothing else can name an xkb Compose object. */
static struct xkb_compose_table *wl_im_table;
static struct xkb_compose_state *wl_im_compose;

/* The dead key the editor's own table waits to combine with the next letter,
   used only when there is no Compose table. */
static unsigned long wl_im_dead_pending;

/**
 * wl_im_locale - The locale name the Compose table is looked up for.
 *
 * What the user gets: the sequences of the language they type in, from the
 * same variables the C library reads (LC_ALL, then LC_CTYPE, then LANG).
 * Return: the first of those that is set and not empty, else "C".
 */
static const char *wl_im_locale(void)
{
 static const char *const names[] = { "LC_ALL", "LC_CTYPE", "LANG" };
 size_t i;
 const char *value;

 for (i = 0; i < sizeof names / sizeof names[0]; i++)
 {
  value = getenv(names[i]);
  if (value && value[0] != '\0')
   return value;
 }
 return WL_IM_DEFAULT_LOCALE;
}

void wpe_wl_im_close(void)
{
 if (wl_im_compose)
  xkb_compose_state_unref(wl_im_compose);
 if (wl_im_table)
  xkb_compose_table_unref(wl_im_table);
 wl_im_compose = NULL;
 wl_im_table = NULL;
 wl_im_dead_pending = 0;
}

void wpe_wl_im_open(struct xkb_context *ctx)
{
 wpe_wl_im_close();
 if (ctx)
  wl_im_table = xkb_compose_table_new_from_locale(
      ctx, wl_im_locale(), XKB_COMPOSE_COMPILE_NO_FLAGS);
 if (wl_im_table)
  wl_im_compose = xkb_compose_state_new(wl_im_table,
                                        XKB_COMPOSE_STATE_NO_FLAGS);
 wpe_ui_trace("wl im open compose=%d", wl_im_compose != NULL);
}

/**
 * wl_im_no_key - The answer for a key that types nothing.
 * @keysym_return: receives no key symbol.
 *
 * What the user gets: a key the sequence kept or cancelled is not also read
 * by the editor as a key of its own.
 * Return: 0, no character.
 */
static int wl_im_no_key(xkb_keysym_t *keysym_return)
{
 *keysym_return = WL_IM_NO_KEYSYM;
 return 0;
}

/**
 * wl_im_plain - The text and key symbol of a key as the keyboard gives them.
 * @state: the keyboard state; @code: the key.
 * @buffer_return, @buffer_size: receive the text.
 * @keysym_return: receives the key symbol.
 *
 * Return: the bytes of text, 0 for none or when the text does not fit.
 */
static int wl_im_plain(struct xkb_state *state, xkb_keycode_t code,
                       char *buffer_return, int buffer_size,
                       xkb_keysym_t *keysym_return)
{
 int length;

 *keysym_return = xkb_state_key_get_one_sym(state, code);
 length = xkb_state_key_get_utf8(state, code, buffer_return, buffer_size);
 if (length >= buffer_size)
  return wl_im_no_key(keysym_return);
 return length;
}

/**
 * wl_im_kept - The sequence kept this key.
 * @keysym_return: receives no key symbol.
 *
 * Return: 0, no character.
 */
static int wl_im_kept(xkb_keysym_t *keysym_return)
{
 wpe_ui_trace("wl im kept");
 return wl_im_no_key(keysym_return);
}

/**
 * wl_im_cancelled - The key did not continue the sequence.
 * @keysym_return: receives no key symbol.
 *
 * What the user gets: a sequence that does not exist types nothing, and the
 * key after it is plain.
 * Return: 0, no character.
 */
static int wl_im_cancelled(xkb_keysym_t *keysym_return)
{
 wpe_ui_trace("wl im cancelled");
 xkb_compose_state_reset(wl_im_compose);
 return wl_im_no_key(keysym_return);
}

/**
 * wl_im_composed - The key finished a sequence.
 * @buffer_return, @buffer_size: receive the text of the sequence.
 * @keysym_return: receives its key symbol.
 *
 * What the user gets: the character the Compose file gives, whole when it is
 * several characters.
 * Return: the bytes of text, 0 when it does not fit @buffer_size.
 */
static int wl_im_composed(char *buffer_return, int buffer_size,
                          xkb_keysym_t *keysym_return)
{
 int length;

 length = xkb_compose_state_get_utf8(wl_im_compose, buffer_return,
                                     (size_t)buffer_size);
 *keysym_return = xkb_compose_state_get_one_sym(wl_im_compose);
 xkb_compose_state_reset(wl_im_compose);
 if (length >= buffer_size)
  return wl_im_no_key(keysym_return);
 return length;
}

/**
 * wl_im_lookup_own_table - Decode a key with the editor's own dead key table.
 * @state: the keyboard state; @code: the key.
 * @buffer_return, @buffer_size: receive the text, UTF-8.
 * @keysym_return: receives the key symbol.
 *
 * What the user gets: where the locale has no Compose table a dead acute then
 * e still gives the accented letter, and a modifier between them (Shift for a
 * capital) does not lose the accent.
 * Return: the bytes of text, 0 for a dead key now waiting.
 */
static int wl_im_lookup_own_table(struct xkb_state *state, xkb_keycode_t code,
                                  char *buffer_return, int buffer_size,
                                  xkb_keysym_t *keysym_return)
{
 unsigned char encoded[E_UTF8_MAX_BYTES];
 int count;
 int first = 0;
 int step;

 count = wl_im_plain(state, code, buffer_return, buffer_size, keysym_return);
 if (count == 1)
  first = (unsigned char)buffer_return[0];
 step = wpe_keysym_dead_step(&wl_im_dead_pending,
                             (unsigned long)*keysym_return, count, first);
 if (step == WPE_DEAD_STEP_KEPT)
  return wl_im_kept(keysym_return);
 if (step == WPE_DEAD_STEP_PLAIN)
  return count;
 count = e_utf8_encode(step, encoded);
 if (count > buffer_size)
  return wl_im_no_key(keysym_return);
 memcpy(buffer_return, encoded, (size_t)count);
 *keysym_return = (xkb_keysym_t)step;
 return count;
}

/**
 * wl_im_lookup_compose - Decode a key through the Compose state.
 * @state: the keyboard state; @code: the key.
 * @buffer_return, @buffer_size: receive the text.
 * @keysym_return: receives the key symbol.
 *
 * Return: the bytes of text, 0 when the sequence kept the key, the key
 * cancelled it, or the text does not fit.
 */
static int wl_im_lookup_compose(struct xkb_state *state, xkb_keycode_t code,
                                char *buffer_return, int buffer_size,
                                xkb_keysym_t *keysym_return)
{
 int count;
 enum xkb_compose_feed_result fed;

 count = wl_im_plain(state, code, buffer_return, buffer_size, keysym_return);
 fed = xkb_compose_state_feed(wl_im_compose, *keysym_return);
 if (fed == XKB_COMPOSE_FEED_IGNORED)
  return count;
 switch (xkb_compose_state_get_status(wl_im_compose))
 {
 case XKB_COMPOSE_COMPOSING:
  return wl_im_kept(keysym_return);
 case XKB_COMPOSE_CANCELLED:
  return wl_im_cancelled(keysym_return);
 case XKB_COMPOSE_COMPOSED:
  return wl_im_composed(buffer_return, buffer_size, keysym_return);
 default:
  return count;
 }
}

int wpe_wl_im_lookup(struct xkb_state *state, xkb_keycode_t code,
                     char *buffer_return, int buffer_size,
                     xkb_keysym_t *keysym_return)
{
 if (!state || buffer_size <= 0)
  return wl_im_no_key(keysym_return);
 if (wl_im_compose)
  return wl_im_lookup_compose(state, code, buffer_return, buffer_size,
                              keysym_return);
 return wl_im_lookup_own_table(state, code, buffer_return, buffer_size,
                               keysym_return);
}

/**
 * wl_im_drop - Forget the half typed sequence.
 *
 * Return: 1 when something was waiting, 0 when the owner was at rest.
 */
static int wl_im_drop(void)
{
 int waiting = wl_im_dead_pending != 0;

 if (wl_im_compose &&
     xkb_compose_state_get_status(wl_im_compose) != XKB_COMPOSE_NOTHING)
  waiting = 1;
 if (wl_im_compose)
  xkb_compose_state_reset(wl_im_compose);
 wl_im_dead_pending = 0;
 return waiting;
}

void wpe_wl_im_reset(const char *why)
{
 if (!why)
  why = "";
 if (wl_im_drop())
  wpe_ui_trace("wl im reset %s", why);
}

void wpe_wl_im_focus_out(void)
{
 wl_im_drop();
 wpe_ui_trace("wl im focus out");
}
