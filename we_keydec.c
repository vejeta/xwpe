/* we_keydec.c							  */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  The terminal's key decoder, plain bytes and UTF-8: see we_keydec.h. */

#include <stddef.h>

#include "we_keydec.h"
#include "we_keycode.h"
#include "we_keymap.h"
#include "keys.h"

enum { KEYDEC_GROUND, KEYDEC_UTF8 };

#define BYTE_MAX            0xFF
#define ASCII_MAX           0x7F
#define CONT_MASK           0xC0
#define CONT_MARK           0x80
#define CONT_BITS           6
#define CONT_VALUE_MASK     0x3F
#define LEAD_2_FIRST        0xC0
#define LEAD_3_FIRST        0xE0
#define LEAD_4_FIRST        0xF0
#define LEAD_LAST           0xF7
#define LEAD_2_MASK         0x1F
#define LEAD_3_MASK         0x0F
#define LEAD_4_MASK         0x07
#define LEAD_2_TAG          0xE0
#define LEAD_3_TAG          0xF0
#define LEAD_4_TAG          0xF8
#define MIN_2               0x80
#define MIN_3               0x800
#define MIN_4               0x10000

/**
 * keydec_push - Add an event at the end of the ring.
 * @d: the machine; @kind: its kind; @key: its key; @curses: its token.
 *
 * A full ring is a programming error: it is noted for a unit test to find
 * and the event is not kept, never dropped without a trace.
 */
static void keydec_push(WpeKeyDec *d, WpeKeyDecKind kind, int key, int curses)
{
 int at;

 if (d->count >= WPE_KEYDEC_RING)
 {
  d->failed = 1;
  return;
 }
 at = (d->head + d->count) % WPE_KEYDEC_RING;
 d->ring[at].kind = kind;
 d->ring[at].key = key;
 d->ring[at].curses = curses;
 d->count++;
}

/**
 * keydec_is_continuation - Is this byte a continuation byte of UTF-8?
 * @c: a byte.
 * Return: non-zero for 0x80 to 0xBF.
 */
static int keydec_is_continuation(int c)
{
 return((c & CONT_MASK) == CONT_MARK);
}

/**
 * keydec_emit_character - Hand out a finished character.
 * @d: the machine; @cp: the character, already made text or U+FFFD.
 *
 * After Esc the character is an Alt chord: its code when the editor has
 * one, nothing when it has none.
 */
static void keydec_emit_character(WpeKeyDec *d, int cp)
{
 int key = cp;

 if (d->alt)
  key = wpe_key_code_char(cp, WPE_MOD_ALT);
 d->alt = 0;
 if (key != 0)
  keydec_push(d, WPE_KEYDEC_KEY, key, 0);
}

/**
 * keydec_byte_letter - The letter a byte above ASCII is in the 8-bit set.
 * @d: the machine; @c: 0x80 to 0xFF.
 *
 * What the user gets: the letter the terminal showed on its key, from the
 * table of the locale, or the byte's own number when there is no table.
 */
static int keydec_byte_letter(const WpeKeyDec *d, int c)
{
 if (d->letters == NULL)
  return(c);
 return(d->letters[c - WPE_KEYDEC_HIGH_FIRST]);
}

/**
 * keydec_begin_character - Enter the UTF-8 state for a lead byte.
 * @d: the machine; @lead: 0xC0 to 0xF7.
 */
static void keydec_begin_character(WpeKeyDec *d, int lead)
{
 d->state = KEYDEC_UTF8;
 if ((lead & LEAD_2_TAG) == LEAD_2_FIRST)
 {
  d->cp = lead & LEAD_2_MASK;
  d->need = 1;
  d->minimum = MIN_2;
 }
 else if ((lead & LEAD_3_TAG) == LEAD_3_FIRST)
 {
  d->cp = lead & LEAD_3_MASK;
  d->need = 2;
  d->minimum = MIN_3;
 }
 else
 {
  d->cp = lead & LEAD_4_MASK;
  d->need = 3;
  d->minimum = MIN_4;
 }
}

/**
 * keydec_ground_byte - What a byte is when no character is half arrived.
 * @d: the machine; @c: a byte.
 *
 * The one table of plain bytes: NUL is Ctrl-Space, a stray continuation or
 * an impossible lead is the replacement character, 0xFF is dropped, a lead
 * byte starts a character.
 */
static void keydec_ground_byte(WpeKeyDec *d, int c)
{
 if (c == 0)
  keydec_push(d, WPE_KEYDEC_KEY, WPE_CTRL_SPACE, 0);
 else if (c <= ASCII_MAX)
  keydec_push(d, WPE_KEYDEC_KEY, c, 0);
 else if (!d->assemble)
  keydec_push(d, WPE_KEYDEC_KEY, keydec_byte_letter(d, c), 0);
 else if (c == BYTE_MAX)
  return;
 else if (c >= LEAD_2_FIRST && c <= LEAD_LAST)
  keydec_begin_character(d, c);
 else
  keydec_push(d, WPE_KEYDEC_KEY, WPE_TEXT_REPLACEMENT, 0);
}

/**
 * keydec_finish_character - The last continuation byte arrived.
 * @d: the machine.
 *
 * An overlong spelling, a surrogate and a number past Unicode are one
 * replacement character, never a control or another letter.
 */
static void keydec_finish_character(WpeKeyDec *d)
{
 int cp = WPE_TEXT_REPLACEMENT;

 if (d->cp >= d->minimum)
  cp = wpe_text_code(d->cp);
 d->state = KEYDEC_GROUND;
 keydec_emit_character(d, cp);
}

/**
 * keydec_utf8_byte - What a byte is while a character is half arrived.
 * @d: the machine; @c: a byte.
 *
 * A continuation byte brings the character closer to whole.  Any other byte
 * proves it broken: the lead is one replacement character and the byte is
 * read again as it would be on its own.
 */
static void keydec_utf8_byte(WpeKeyDec *d, int c)
{
 if (keydec_is_continuation(c))
 {
  d->cp = (d->cp << CONT_BITS) | (c & CONT_VALUE_MASK);
  d->need--;
  if (d->need == 0)
   keydec_finish_character(d);
  return;
 }
 d->state = KEYDEC_GROUND;
 keydec_emit_character(d, WPE_TEXT_REPLACEMENT);
 keydec_ground_byte(d, c);
}

void wpe_keydec_reset(WpeKeyDec *d, int assemble_utf8)
{
 d->assemble = assemble_utf8;
 d->letters = NULL;
 d->state = KEYDEC_GROUND;
 d->need = 0;
 d->alt = 0;
 d->cp = 0;
 d->minimum = 0;
 d->head = 0;
 d->count = 0;
 d->failed = 0;
}

void wpe_keydec_set_letters(WpeKeyDec *d, const int *letters)
{
 d->letters = letters;
}

void wpe_keydec_feed(WpeKeyDec *d, int token, long now_ms)
{
 (void)now_ms;
 if (token > BYTE_MAX)
 {
  wpe_keydec_feed_passing(d, token);
  return;
 }
 if (d->state == KEYDEC_UTF8)
  keydec_utf8_byte(d, token);
 else
  keydec_ground_byte(d, token);
}

void wpe_keydec_feed_passing(WpeKeyDec *d, int curses_code)
{
 keydec_push(d, WPE_KEYDEC_CURSES, 0, curses_code);
}

void wpe_keydec_feed_alt_lead(WpeKeyDec *d, int lead, long now_ms)
{
 (void)now_ms;
 d->alt = 1;
 if (!d->assemble)
 {
  keydec_emit_character(d, keydec_byte_letter(d, lead));
  return;
 }
 keydec_begin_character(d, lead);
}

int wpe_keydec_take(WpeKeyDec *d, WpeKeyDecEvent *out)
{
 if (d->count == 0)
  return(0);
 *out = d->ring[d->head];
 d->head = (d->head + 1) % WPE_KEYDEC_RING;
 d->count--;
 return(1);
}

void wpe_keydec_put_back(WpeKeyDec *d, const WpeKeyDecEvent *ev)
{
 if (d->count >= WPE_KEYDEC_RING)
 {
  d->failed = 1;
  return;
 }
 d->head = (d->head + WPE_KEYDEC_RING - 1) % WPE_KEYDEC_RING;
 d->ring[d->head] = *ev;
 d->count++;
}

int wpe_keydec_is_partial(const WpeKeyDec *d)
{
 return(d->state == KEYDEC_UTF8);
}

long wpe_keydec_deadline(const WpeKeyDec *d)
{
 (void)d;
 return(-1);
}

int wpe_keydec_failed(const WpeKeyDec *d)
{
 return(d->failed);
}

/** A locale whose characters take one byte each. */
#define ONE_BYTE_SET 1

/* The names C and POSIX give plain ASCII: glibc, the BSDs and macOS, musl,
   and the older systems that say 646. */
static const char *const keydec_ascii_names[] = {
 "ANSI_X3.4-1968", "US-ASCII", "ASCII", "ISO646-US", "646", NULL
};

/**
 * keydec_same_name - Are two codeset names the same, letters of any case?
 * @text: a codeset name; @name: upper case.
 * Return: non-zero when they are.
 */
static int keydec_same_name(const char *text, const char *name)
{
 for (; *name != '\0'; name++, text++)
 {
  char c = *text;

  if (c >= 'a' && c <= 'z')
   c = (char)(c - 'a' + 'A');
  if (c != *name)
   return(0);
 }
 return(*text == '\0');
}

/**
 * keydec_is_ascii - Is this the codeset of plain ASCII (C, POSIX)?
 * @codeset: a codeset name.
 * Return: non-zero when it is, or when there is no name at all.
 */
static int keydec_is_ascii(const char *codeset)
{
 int i;

 if (codeset[0] == '\0')
  return(1);
 for (i = 0; keydec_ascii_names[i] != NULL; i++)
  if (keydec_same_name(codeset, keydec_ascii_names[i]))
   return(1);
 return(0);
}

int wpe_keydec_codeset_is_8bit(const char *codeset, int mb_cur_max)
{
 if (codeset == NULL || mb_cur_max != ONE_BYTE_SET)
  return(0);
 return(!keydec_is_ascii(codeset));
}
