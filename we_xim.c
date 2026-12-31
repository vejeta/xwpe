/* we_xim.c -- the one owner of the X11 input method (see we_xim.h) */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#ifndef NO_XWINDOWS

#include <string.h>
#include <strings.h>

#include "edit.h"
#include "we_utf8.h"
#include "WeXterm.h"
#include "we_xim.h"

/* The locale modifier that switches the input method off, used when the
   user's own modifiers name a server that cannot be reached. */
#define E_X_IM_NONE_MODIFIER "@im=none"

/* The input method, its context, the window the context serves, and whether
   the context is believed to hold the keyboard focus.  All private: nothing
   else can name an Xlib input-method object. */
static XIM e_x_im_method;
static XIC e_x_im_context;
static Window e_x_im_window;
static int e_x_im_focused;
static int e_x_im_is_open;

/* The dead key the editor's own table waits to combine with the next letter. */
static unsigned long e_x_im_dead_pending;

/* Which Alt keys act as Alt, and which Alt or Meta keys are held down. */
static int e_x_im_alt_acting = E_X_ALT_LEFT;
static int e_x_im_alt_held;

void e_x_im_set_alt_sides(int sides)
{
 e_x_im_alt_acting = sides & E_X_ALT_BOTH;
}

int e_x_im_alt_sides(void)
{
 return e_x_im_alt_acting;
}

/**
 * e_x_im_side_of_key - The side of the keyboard an Alt or Meta key is on.
 * @keysym: a key symbol.
 *
 * Return: E_X_ALT_LEFT, E_X_ALT_RIGHT, or E_X_ALT_NONE for any other key.
 */
static int e_x_im_side_of_key(KeySym keysym)
{
 return wpe_keysym_alt_side((unsigned long)keysym);
}

void e_x_im_note_modifier(KeySym keysym, int pressed)
{
 int side = e_x_im_side_of_key(keysym);

 if (side == E_X_ALT_NONE)
  return;
 if (pressed)
  e_x_im_alt_held |= side;
 else
  e_x_im_alt_held &= ~side;
}

unsigned int e_x_im_alt_state(unsigned int state, unsigned int altmask)
{
 if (!(state & altmask))
  return state;
 if (e_x_im_alt_acting == E_X_ALT_BOTH)
  return state;
 if (e_x_im_alt_held == 0 && e_x_im_alt_acting != E_X_ALT_NONE)
  return state;
 if (e_x_im_alt_held & e_x_im_alt_acting)
  return state;
 wpe_ui_trace("xim alt of a side that composes");
 return state & ~altmask;
}

/**
 * e_x_im_no_key - The answer for a key that cannot be decoded.
 * @keysym_return: receives NoSymbol, so no dead key is left waiting for the
 * letter that was to follow it.
 *
 * What the user gets: a key the editor cannot turn into a character (one that
 * arrived after the X server went away, a modifier pressed on its own) types
 * nothing and leaves nothing half typed, so the next key pressed is the
 * user's own and not the tail of a compose sequence.
 * Return: 0, no character.
 */
static int e_x_im_no_key(KeySym *keysym_return)
{
 if (keysym_return)
  *keysym_return = NoSymbol;
 return 0;
}

/* The input styles the editor can work with, best first: it draws neither the
   half typed text nor a status line, so the input method shows them in a
   window of its own (Nothing) or not at all (None). */
static const XIMStyle e_x_im_styles[] =
{
 XIMPreeditNothing | XIMStatusNothing,
 XIMPreeditNothing | XIMStatusNone,
 XIMPreeditNone | XIMStatusNothing,
 XIMPreeditNone | XIMStatusNone,
};
#define E_X_IM_STYLES ((int)(sizeof e_x_im_styles / sizeof e_x_im_styles[0]))

/**
 * e_x_im_style_offered - Tell whether an input method offers a style.
 * @offered: what it offers.
 * @style: the style asked about.
 */
static int e_x_im_style_offered(const XIMStyles *offered, XIMStyle style)
{
 int i;

 for (i = 0; i < offered->count_styles; i++)
  if (offered->supported_styles[i] == style)
   return 1;
 return 0;
}

/**
 * e_x_im_pick_style - The best style both the editor and the method have.
 *
 * What the user gets is dead keys and Compose on every X library: which pairs
 * of styles it offers differs (AIX has no status area window of its own), and
 * a context asked for with a pair it lacks is refused.
 * Return: the style, or 0 when there is none in common.
 */
static XIMStyle e_x_im_pick_style(void)
{
 XIMStyles *offered = NULL;
 XIMStyle picked = 0;
 int i;

 if (XGetIMValues(e_x_im_method, XNQueryInputStyle, &offered, NULL) || !offered)
  return 0;
 for (i = 0; !picked && i < E_X_IM_STYLES; i++)
  if (e_x_im_style_offered(offered, e_x_im_styles[i]))
   picked = e_x_im_styles[i];
 XFree(offered);
 return picked;
}

/**
 * e_x_im_create_context - Make the context of the editor window.
 *
 * Return: the context, NULL when the input method has none to give.
 */
static XIC e_x_im_create_context(void)
{
 XIMStyle style = e_x_im_pick_style();

 wpe_ui_trace("xim style=%#lx", (unsigned long)style);
 if (!style)
  return NULL;
 return XCreateIC(e_x_im_method,
                  XNInputStyle, style,
                  XNClientWindow, e_x_im_window,
                  XNFocusWindow, e_x_im_window, NULL);
}

void e_x_im_open(Display *display, Window window)
{
 if (e_x_im_is_open)
  return;
 if (!e_x_conn_usable("the input method"))
  return;
 e_x_im_is_open = 1;
 e_x_im_window = window;
 e_x_im_focused = 0;
 if (!XSetLocaleModifiers(""))
  XSetLocaleModifiers(E_X_IM_NONE_MODIFIER);
 e_x_im_method = XOpenIM(display, NULL, NULL, NULL);
 if (e_x_im_method)
  e_x_im_context = e_x_im_create_context();
 wpe_ui_trace("xim open im=%d ic=%d", e_x_im_method != NULL,
              e_x_im_context != NULL);
}

void e_x_im_close(void)
{
 if (!e_x_im_is_open)
  return;
 e_x_im_is_open = 0;
 e_x_im_dead_pending = 0;
 if (!e_x_conn_usable("the input method"))
 {
  e_x_im_method = NULL;
  e_x_im_context = NULL;
  return;
 }
 if (e_x_im_context)
  XDestroyIC(e_x_im_context);
 if (e_x_im_method)
  XCloseIM(e_x_im_method);
 e_x_im_context = NULL;
 e_x_im_method = NULL;
 e_x_im_focused = 0;
}

/**
 * e_x_im_claim_focus - Give the context the keyboard focus a key proves.
 *
 * A key press means the window has the keyboard, whether or not a focus
 * event was ever sent (a server with no window manager sends none), so the
 * input method server is told before it is asked to decode.
 */
static void e_x_im_claim_focus(void)
{
 if (e_x_im_focused)
  return;
 XSetICFocus(e_x_im_context);
 e_x_im_focused = 1;
 wpe_ui_trace("xim focus by key");
}

void e_x_im_focus_event(const XFocusChangeEvent *event)
{
 /* Every focus change, a keyboard grab's included, ends what the editor
    knows of the Alt keys held: the release of one goes to the grabber (a
    window manager's Alt-Tab) and never comes here.  With no key held an Alt
    bit is kept, so forgetting is safe. */
 e_x_im_alt_held = 0;
 if (event->mode == NotifyGrab || event->mode == NotifyUngrab)
  return;
 /* A dead key still pending when the window loses the keyboard is dropped,
    as a Cocoa text view and GTK do on focus-out: the accent belongs to the
    window that had the keyboard when it was typed.  The editor's own
    pending key goes also when there is no input method. */
 if (event->type == FocusOut)
  e_x_im_reset();
 if (!e_x_im_context)
  return;
 if (!e_x_conn_usable("the input method"))
  return;
 if (event->type == FocusIn)
 {
  XSetICFocus(e_x_im_context);
  e_x_im_focused = 1;
  wpe_ui_trace("xim focus in");
  return;
 }
 XUnsetICFocus(e_x_im_context);
 e_x_im_focused = 0;
 wpe_ui_trace("xim focus out");
}

/**
 * e_x_im_lookup_composed -Decode a key through the input method's context.
 * @event: the KeyPress.
 * @buffer_return: receives the text.
 * @buffer_size: its size.
 * @keysym_return: receives the key symbol.
 *
 * Return: the number of bytes of text, 0 when the input method kept the key
 * or the text does not fit.
 */
static int e_x_im_lookup_composed(XKeyEvent *event, char *buffer_return,
                                  int buffer_size, KeySym *keysym_return)
{
 Status status;
 int count;

 e_x_im_claim_focus();
 if (XFilterEvent((XEvent *)event, e_x_im_window))
  return e_x_im_no_key(keysym_return);
 *keysym_return = NoSymbol;
 count = XmbLookupString(e_x_im_context, event, buffer_return, buffer_size,
                         keysym_return, &status);
 if (status == XBufferOverflow)
  return e_x_im_no_key(keysym_return);
 return count;
}

/**
 * e_x_im_lookup_own_table - Decode a key with the keyboard map and the
 * editor's own dead key table, for a display with no input method context.
 * @event: the KeyPress.
 * @buffer_return: receives the text, UTF-8 for an accented letter.
 * @buffer_size: its size.
 * @keysym_return: receives the key symbol.
 *
 * What the user gets: a dead acute then e gives the accented letter even
 * where there is no input method, and a modifier typed between them (Shift
 * for a capital) does not lose the accent.
 * Return: the number of bytes of text, 0 for a dead key now waiting.
 */
static int e_x_im_lookup_own_table(XKeyEvent *event, char *buffer_return,
                                   int buffer_size, KeySym *keysym_return)
{
 unsigned char encoded[E_UTF8_MAX_BYTES];
 int count;
 int first = 0;
 int step;

 *keysym_return = NoSymbol;
 count = XLookupString(event, buffer_return, buffer_size, keysym_return,
                       NULL);
 if (count == 1)
  first = (unsigned char)buffer_return[0];
 step = wpe_keysym_dead_step(&e_x_im_dead_pending,
                             (unsigned long)*keysym_return, count, first);
 if (step == WPE_DEAD_STEP_KEPT)
  return e_x_im_no_key(keysym_return);
 if (step == WPE_DEAD_STEP_PLAIN)
  return count;
 count = e_utf8_encode(step, encoded);
 if (count > buffer_size)
  return e_x_im_no_key(keysym_return);
 memcpy(buffer_return, encoded, (size_t)count);
 *keysym_return = (KeySym)step;
 return count;
}

int e_x_im_lookup(XKeyEvent *event, char *buffer_return, int buffer_size,
                  KeySym *keysym_return)
{
 /* Every key with an input method goes through XFilterEvent: that is traffic
    to a server that may be gone. */
 if (!e_x_conn_usable("the event queue"))
  return e_x_im_no_key(keysym_return);
 if (e_x_im_context)
  return e_x_im_lookup_composed(event, buffer_return, buffer_size,
                                keysym_return);
 return e_x_im_lookup_own_table(event, buffer_return, buffer_size,
                                keysym_return);
}

void e_x_im_reset(void)
{
 char *half;

 e_x_im_dead_pending = 0;
 if (!e_x_im_context)
  return;
 if (!e_x_conn_usable("the input method"))
  return;
 half = XmbResetIC(e_x_im_context);
 if (half)
  XFree(half);
}

/* The key symbols the Option key of a Mac gives when it is not Alt: the
   group shift XQuartz maps it to, and the two names other servers use. */
#define E_X_KEYSYM_ISO_GROUP_SHIFT 0xfe06
#define E_X_KEYSYM_MODE_SWITCH 0xff7e
#define E_X_KEYSYM_ISO_LEVEL3_SHIFT 0xfe03

/* The words that name XQuartz in the server's vendor string and in the
   display name its launcher hands out. */
#define E_X_XQUARTZ_VENDOR_WORD "xquartz"
#define E_X_XQUARTZ_DISPLAY_WORD "org.xquartz"

/* Whether the Option hint is still to be said this session. */
static int e_x_option_hint_wanted;

/**
 * e_x_im_text_has_word - Tell whether a text holds a word, ignoring case.
 * @text: the text, or NULL.
 * @word: the word, in lower case.
 *
 * Return: 1 when it does, else 0.
 */
static int e_x_im_text_has_word(const char *text, const char *word)
{
 size_t len = strlen(word);
 size_t i;

 if (!text)
  return 0;
 for (i = 0; text[i]; i++)
  if (strncasecmp(text + i, word, len) == 0)
   return 1;
 return 0;
}

void e_x_im_option_hint_arm(const char *vendor, const char *display_name,
                            int alt_bound)
{
 int on_xquartz = e_x_im_text_has_word(vendor, E_X_XQUARTZ_VENDOR_WORD) ||
                  e_x_im_text_has_word(display_name, E_X_XQUARTZ_DISPLAY_WORD);

 e_x_option_hint_wanted = on_xquartz && !alt_bound;
}

int e_x_im_option_hint_armed(void)
{
 return e_x_option_hint_wanted;
}

/**
 * e_x_im_is_option_key - Tell whether a key symbol is what an Option key
 * that is not Alt gives.
 * @keysym: the key symbol of a key press.
 *
 * Return: 1 for the group shift or a level shift, else 0.
 */
static int e_x_im_is_option_key(KeySym keysym)
{
 return keysym == E_X_KEYSYM_ISO_GROUP_SHIFT ||
        keysym == E_X_KEYSYM_MODE_SWITCH ||
        keysym == E_X_KEYSYM_ISO_LEVEL3_SHIFT;
}

const char *e_x_im_option_hint_take(KeySym keysym)
{
 if (!e_x_option_hint_wanted || !e_x_im_is_option_key(keysym))
  return NULL;
 e_x_option_hint_wanted = 0;
 return E_X_OPTION_HINT_TEXT;
}

#endif /* NO_XWINDOWS */
