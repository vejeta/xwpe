/* we_keydec.c							  */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  The terminal's key decoder: plain bytes, UTF-8, Esc and the escape
    sequences.  See we_keydec.h. */

#include <stddef.h>
#include <string.h>

#include "we_keydec.h"
#include "we_keycode.h"
#include "we_keymap.h"
#include "keys.h"

/* Where the machine is: ground (waiting for a key), inside a UTF-8 character,
   after Esc, after Esc Esc, after Esc [ or Esc O (the sequence has no byte
   yet), inside a control sequence or an SS3 one, inside an SGR mouse
   report, and inside the start mark of a paste whose Esc was given up. */
enum {
 KEYDEC_GROUND, KEYDEC_UTF8, KEYDEC_ESC, KEYDEC_ESC_ESC,
 KEYDEC_CSI_ENTRY, KEYDEC_SS3_ENTRY, KEYDEC_CSI, KEYDEC_SS3,
 KEYDEC_MOUSE_SGR, KEYDEC_LATE_MARK
};

/** What opens a bracketed paste, behind the Esc that begins it. */
#define KEYDEC_PASTE_BEGIN_REST     "[200~"
#define KEYDEC_PASTE_BEGIN_REST_LEN 5

#define NO_DEADLINE         (-1L)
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

#define ESC_BYTE            0x1B
#define DEL_BYTE            127
#define INTRO_CSI           '['
#define INTRO_SS3           'O'
#define SGR_MARK            '<'
#define SGR_PRESS           'M'
#define SGR_RELEASE         'm'
#define SGR_NUMBERS         3
#define SGR_LAST_NUMBER     (SGR_NUMBERS - 1)
#define SGR_NUMBER_MAX      99999
#define DECIMAL             10
#define SEQ_FIRST           0x20     /* intermediate bytes begin here */
#define SEQ_FINAL_FIRST     0x40
#define SEQ_LAST            0x7e

/* The terminal's answers to the keyboard questions the editor asks. */
#define REPLY_NUMBER_MAX    9999
#define REPLY_KITTY_MARK    '?'      /* "CSI ? flags u" */
#define REPLY_KITTY_FINAL   'u'
#define REPLY_MOK_MARK      '>'      /* "CSI > 4 ; level m" */
#define REPLY_MOK_FINAL     'm'
#define REPLY_MOK_RESOURCE  4
#define REPLY_MODE_MARK     '?'      /* "CSI ? mode ; state $ y" */
#define REPLY_MODE_JOINING  2027     /* the mode that joins emoji sequences */
#define REPLY_MODE_END      "$y"
#define REPLY_MODE_END_LENGTH (sizeof REPLY_MODE_END - 1)
#define PASTE_TAIL_LENGTH   4
#define FOCUS_IN_FINAL      'I'
#define FOCUS_OUT_FINAL     'O'

/**
 * keydec_put - Add an event at the end of the ring.
 * @d: the machine; @ev: the event.
 *
 * A full ring is a programming error: it is noted for a unit test to find
 * and the event is not kept, never dropped without a trace.
 */
static void keydec_put(WpeKeyDec *d, const WpeKeyDecEvent *ev)
{
 int at;

 if (d->count >= WPE_KEYDEC_RING)
 {
  d->failed = 1;
  return;
 }
 at = (d->head + d->count) % WPE_KEYDEC_RING;
 d->ring[at] = *ev;
 d->count++;
}

/**
 * keydec_push - Add an event of a kind that carries no more than a key.
 * @d: the machine; @kind: its kind; @key: its key; @decided: whether it is a
 *   whole key the escape states made.
 */
static void keydec_push(WpeKeyDec *d, WpeKeyDecKind kind, int key, int decided)
{
 WpeKeyDecEvent ev;

 memset(&ev, 0, sizeof ev);
 ev.kind = kind;
 ev.key = key;
 ev.decided = decided;
 keydec_put(d, &ev);
}

/**
 * keydec_push_curses - Add a code curses made.
 * @d: the machine; @token: the code as it was fed; @mods: what an Esc before
 *   it adds.
 */
static void keydec_push_curses(WpeKeyDec *d, int token, unsigned mods)
{
 WpeKeyDecEvent ev;

 memset(&ev, 0, sizeof ev);
 ev.kind = WPE_KEYDEC_CURSES;
 ev.curses = token;
 ev.mods = mods;
 keydec_put(d, &ev);
}

/**
 * keydec_push_decided - Add a key the escape states made, when there is one.
 * @d: the machine; @key: its code, 0 for a chord the editor has none for.
 */
static void keydec_push_decided(WpeKeyDec *d, int key)
{
 if (key != 0)
  keydec_push(d, WPE_KEYDEC_KEY, key, 1);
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
 * keydec_ground - Leave whatever the machine was in, holding nothing.
 * @d: the machine.
 */
static void keydec_ground(WpeKeyDec *d)
{
 d->state = KEYDEC_GROUND;
 d->deadline = NO_DEADLINE;
 d->rxvt = 0;
}

/**
 * keydec_wait_for_more - Enter a state in which the bytes so far are already
 * a key, so the next byte has WPE_KEYDEC_ESC_MS to come.
 * @d: the machine; @state: ESC, ESC_ESC, CSI_ENTRY or SS3_ENTRY.
 */
static void keydec_wait_for_more(WpeKeyDec *d, int state)
{
 d->state = state;
 if (state == KEYDEC_CSI_ENTRY || state == KEYDEC_SS3_ENTRY)
  d->deadline = d->now + WPE_KEYDEC_SEQUENCE_MS;
 else
  d->deadline = d->now + WPE_KEYDEC_ESC_MS;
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
 {
  keydec_push_decided(d, wpe_key_code_char(cp, WPE_MOD_ALT));
  d->alt = 0;
  return;
 }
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
 d->deadline = NO_DEADLINE;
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

static void keydec_byte(WpeKeyDec *d, int c);

/**
 * keydec_late_mark_flush - The bytes held as a paste's late start mark were typed.
 * @d: the machine, in the late mark state.
 *
 * What the user gets: a "[" he typed right after Esc is in his text.
 */
static void keydec_late_mark_flush(WpeKeyDec *d)
{
 int i;

 for (i = 0; i < d->mark_at; i++)
  keydec_push(d, WPE_KEYDEC_KEY, KEYDEC_PASTE_BEGIN_REST[i], 0);
 d->mark_at = 0;
 keydec_ground(d);
}

/**
 * keydec_late_mark_byte - A byte behind an Esc that was given up a moment ago.
 * @d: the machine; @c: the byte.
 *
 * What the user gets: a paste over a slow line stays a paste when the line
 * cuts its start mark behind the Esc.  The Esc has acted as a key by then, but
 * the pasted text goes in as text; without this its bytes were typed one by
 * one, and a line break or a control byte in it was a command.  Only the whole
 * mark counts, which nobody types: anything else is the keys it is.
 */
static void keydec_late_mark_byte(WpeKeyDec *d, int c)
{
 int wanted = (unsigned char)KEYDEC_PASTE_BEGIN_REST[d->mark_at];

 if (c != wanted)
 {
  keydec_late_mark_flush(d);
  keydec_byte(d, c);
  return;
 }
 d->mark_at++;
 if (d->mark_at == KEYDEC_PASTE_BEGIN_REST_LEN)
 {
  d->mark_at = 0;
  keydec_ground(d);
  keydec_push(d, WPE_KEYDEC_PASTE_BEGIN, 0, 0);
  return;
 }
 d->state = KEYDEC_LATE_MARK;
 d->deadline = d->now + WPE_KEYDEC_SEQUENCE_MS;
}

/**
 * keydec_ground_byte - What a byte is when nothing is half arrived.
 * @d: the machine; @c: a byte.
 *
 * The one table of plain bytes: NUL is Ctrl-Space, Esc starts the escape
 * states, a stray continuation or an impossible lead is the replacement
 * character, 0xFF is dropped, a lead byte starts a character.
 */
static void keydec_ground_byte(WpeKeyDec *d, int c)
{
 int esc_just_gone = d->late_until != NO_DEADLINE && d->now < d->late_until;

 d->late_until = NO_DEADLINE;
 if (esc_just_gone && c == INTRO_CSI)
 {
  d->mark_at = 0;
  keydec_late_mark_byte(d, c);
 }
 else if (c == 0)
  keydec_push(d, WPE_KEYDEC_KEY, WPE_CTRL_SPACE, 0);
 else if (c == ESC_BYTE)
  keydec_wait_for_more(d, KEYDEC_ESC);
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
 keydec_ground(d);
 keydec_emit_character(d, cp);
}

/**
 * keydec_hold_character - An Esc came inside a character: keep the character.
 * @d: the machine, in the UTF-8 state.
 *
 * What the user gets: a mouse report that comes between the bytes of a
 * letter acts, and the letter is whole after it.  Anything else that follows
 * the Esc proves the character broken (keydec_break_held).
 */
static void keydec_hold_character(WpeKeyDec *d)
{
 d->held = 1;
 d->held_cp = d->cp;
 d->held_need = d->need;
 d->held_minimum = d->minimum;
}

/**
 * keydec_break_held - What followed the Esc is no mouse report: the held
 * character was broken, and is one replacement character.
 * @d: the machine.
 */
static void keydec_break_held(WpeKeyDec *d)
{
 if (!d->held)
  return;
 d->held = 0;
 keydec_emit_character(d, WPE_TEXT_REPLACEMENT);
}

/**
 * keydec_restore_held - A mouse report ended: the held character goes on.
 * @d: the machine.
 */
static void keydec_restore_held(WpeKeyDec *d)
{
 if (!d->held)
  return;
 d->held = 0;
 d->state = KEYDEC_UTF8;
 d->deadline = NO_DEADLINE;
 d->cp = d->held_cp;
 d->need = d->held_need;
 d->minimum = d->held_minimum;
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
 if (c == ESC_BYTE)
 {
  keydec_hold_character(d);
  keydec_ground(d);
  keydec_ground_byte(d, c);
  return;
 }
 if (keydec_is_continuation(c))
 {
  d->cp = (d->cp << CONT_BITS) | (c & CONT_VALUE_MASK);
  d->need--;
  if (d->need == 0)
   keydec_finish_character(d);
  return;
 }
 keydec_ground(d);
 keydec_emit_character(d, WPE_TEXT_REPLACEMENT);
 keydec_ground_byte(d, c);
}

/**
 * keydec_is_lead - Is this byte the first of a UTF-8 character of 2 to 4?
 * @c: a byte.
 * Return: non-zero for 0xC0 to 0xF7.
 */
static int keydec_is_lead(int c)
{
 return(c >= LEAD_2_FIRST && c <= LEAD_LAST);
}

/**
 * keydec_begin_alt_character - Esc was followed by a character beyond ASCII.
 * @d: the machine; @lead: its first byte, 0xC0 to 0xF7.
 *
 * The character ends as the Alt chord's code, or as nothing when the editor
 * has no such chord, however its bytes arrive.
 */
static void keydec_begin_alt_character(WpeKeyDec *d, int lead)
{
 keydec_ground(d);
 d->alt = 1;
 if (!d->assemble)
  keydec_emit_character(d, keydec_byte_letter(d, lead));
 else
  keydec_begin_character(d, lead);
}

/**
 * keydec_esc_byte - What the byte after Esc is.
 * @d: the machine; @c: a byte.
 *
 * Esc again, [ and O start longer keys.  Anything else makes an Alt chord
 * with it, or nothing when the editor has none.
 */
static void keydec_esc_byte(WpeKeyDec *d, int c)
{
 if (c != INTRO_CSI)
  keydec_break_held(d);
 if (c == ESC_BYTE)
 {
  keydec_wait_for_more(d, KEYDEC_ESC_ESC);
  return;
 }
 d->intro = c;
 d->tail_n = 0;
 d->tail_overflow = 0;
 if (c == INTRO_CSI)
 {
  keydec_wait_for_more(d, KEYDEC_CSI_ENTRY);
  return;
 }
 if (c == INTRO_SS3)
 {
  keydec_wait_for_more(d, KEYDEC_SS3_ENTRY);
  return;
 }
 keydec_ground(d);
 if (c == DEL_BYTE)
  keydec_push_decided(d, AltBS);
 else if (keydec_is_lead(c))
  keydec_begin_alt_character(d, c);
 else
  keydec_push_decided(d, wpe_alt_key_code(c));
}

/**
 * keydec_esc_esc_byte - What the byte after Esc Esc is.
 * @d: the machine; @c: a byte.
 *
 * [ and O begin a sequence with Alt added, the way rxvt sends Alt with an
 * arrow.  Any other byte shows the two Esc were one Esc, and the byte is read
 * on its own.
 */
static void keydec_esc_esc_byte(WpeKeyDec *d, int c)
{
 if (c != INTRO_CSI && c != INTRO_SS3)
 {
  keydec_ground(d);
  keydec_push_decided(d, ESC_BYTE);
  keydec_ground_byte(d, c);
  return;
 }
 d->rxvt = 1;
 d->intro = c;
 d->tail_n = 0;
 d->tail_overflow = 0;
 if (c == INTRO_CSI)
  keydec_wait_for_more(d, KEYDEC_CSI_ENTRY);
 else
  keydec_wait_for_more(d, KEYDEC_SS3_ENTRY);
}

/**
 * keydec_end_entry - Esc [ or Esc O got no byte that continues it.
 * @d: the machine.
 *
 * Esc [ is no key.  Esc O is Alt-Shift-O, a key of the table.  After Esc Esc
 * the first Esc was a key of its own and the introducer is text.
 */
static void keydec_end_entry(WpeKeyDec *d)
{
 int intro = d->intro;
 int rxvt = d->rxvt;

 keydec_ground(d);
 if (rxvt)
 {
  keydec_push_decided(d, ESC_BYTE);
  keydec_push(d, WPE_KEYDEC_KEY, intro, 0);
  return;
 }
 if (intro == INTRO_SS3)
  keydec_push_decided(d, wpe_alt_key_code(intro));
}

/**
 * keydec_expire_state - The deadline passed: the half arrived key is what it
 * is so far.
 * @d: the machine.
 */
static void keydec_expire_state(WpeKeyDec *d)
{
 int state = d->state;

 keydec_break_held(d);
 if (state == KEYDEC_CSI_ENTRY || state == KEYDEC_SS3_ENTRY)
 {
  keydec_end_entry(d);
  return;
 }
 if (state == KEYDEC_LATE_MARK)
 {
  keydec_late_mark_flush(d);
  return;
 }
 keydec_ground(d);
 if (state == KEYDEC_ESC || state == KEYDEC_ESC_ESC)
  keydec_push_decided(d, ESC_BYTE);
}

/**
 * keydec_tail_add - Keep one byte of the sequence being read.
 * @d: the machine; @c: the byte.
 */
static void keydec_tail_add(WpeKeyDec *d, int c)
{
 if (d->tail_n < sizeof d->tail)
  d->tail[d->tail_n++] = (char)c;
 else
  d->tail_overflow = 1;
}

/**
 * keydec_paste_marker - Is the tail a bracketed-paste marker?
 * @d: the machine.
 *
 * The terminal wraps pasted text in "ESC [ 200 ~" and "ESC [ 201 ~".  They are
 * not keys.
 * Return: PASTE_BEGIN or PASTE_END, or NONE.
 */
static WpeKeyDecKind keydec_paste_marker(const WpeKeyDec *d)
{
 if (d->tail_n != PASTE_TAIL_LENGTH)
  return(WPE_KEYDEC_NONE);
 if (memcmp(d->tail, "200~", PASTE_TAIL_LENGTH) == 0)
  return(WPE_KEYDEC_PASTE_BEGIN);
 if (memcmp(d->tail, "201~", PASTE_TAIL_LENGTH) == 0)
  return(WPE_KEYDEC_PASTE_END);
 return(WPE_KEYDEC_NONE);
}

/**
 * keydec_focus_report - Does the sequence say that the window got or lost the keyboard?
 * @d: the machine.
 *
 * "ESC [ I" and "ESC [ O", with nothing between.  Where one of them is a key of
 * the terminal, curses makes that key of it and it never comes here.
 * Return: FOCUS_IN or FOCUS_OUT, or NONE.
 */
static WpeKeyDecKind keydec_focus_report(const WpeKeyDec *d)
{
 if (d->intro != INTRO_CSI || d->tail_n != 1)
  return(WPE_KEYDEC_NONE);
 if (d->tail[0] == FOCUS_IN_FINAL)
  return(WPE_KEYDEC_FOCUS_IN);
 if (d->tail[0] == FOCUS_OUT_FINAL)
  return(WPE_KEYDEC_FOCUS_OUT);
 return(WPE_KEYDEC_NONE);
}

/**
 * keydec_reply_numbers - Read the one or two numbers of a reply.
 * @d: the machine; @end: how many bytes at the end of the tail are no number;
 * @first, @second: out.
 * Return: non-zero when the tail between its first byte and those is only
 * digits and one semicolon.
 */
static int keydec_reply_numbers(const WpeKeyDec *d, size_t end, int *first, int *second)
{
 int *into = first;
 size_t i;

 *first = 0;
 *second = 0;
 for (i = 1; i + end < d->tail_n; i++)
 {
  if (d->tail[i] >= '0' && d->tail[i] <= '9')
   *into = *into * DECIMAL + (d->tail[i] - '0');
  else if (d->tail[i] == ';' && into == first)
   into = second;
  else
   return(0);
  if (*into > REPLY_NUMBER_MAX)
   return(0);
 }
 return(1);
}

/**
 * keydec_joining_reply - Does the tail say whether the terminal joins emoji sequences?
 * @d: the machine; @ev: receives the mode's state.
 *
 * "CSI ? 2027 ; state $ y".  The answer about any other mode was not asked for.
 * Return: non-zero when it was that answer.
 */
static int keydec_joining_reply(const WpeKeyDec *d, WpeKeyDecEvent *ev)
{
 int mode, state;

 if (d->tail_n <= REPLY_MODE_END_LENGTH || d->tail[0] != REPLY_MODE_MARK ||
     memcmp(d->tail + d->tail_n - REPLY_MODE_END_LENGTH, REPLY_MODE_END, REPLY_MODE_END_LENGTH) != 0)
  return(0);
 if (!keydec_reply_numbers(d, REPLY_MODE_END_LENGTH, &mode, &state) || mode != REPLY_MODE_JOINING)
  return(0);
 ev->kind = WPE_KEYDEC_REPLY;
 ev->reply_kind = WPE_KEYDEC_REPLY_JOINING;
 ev->reply_value = state;
 return(1);
}

/**
 * keydec_reply - Is the tail the terminal's answer to a question of the editor?
 * @d: the machine; @ev: receives what the answer says.
 *
 * Kitty's "CSI ? flags u", xterm's "CSI > 4 ; level m" and the state of the
 * mode that joins emoji sequences.  An answer is no key.
 * Return: non-zero when it was an answer.
 */
static int keydec_reply(const WpeKeyDec *d, WpeKeyDecEvent *ev)
{
 int first, second;

 if (d->intro != INTRO_CSI || d->tail_n < 2)
  return(0);
 if (keydec_joining_reply(d, ev))
  return(1);
 if (!keydec_reply_numbers(d, 1, &first, &second))
  return(0);
 ev->kind = WPE_KEYDEC_REPLY;
 if (d->tail[0] == REPLY_KITTY_MARK && d->tail[d->tail_n - 1] == REPLY_KITTY_FINAL)
 {
  ev->reply_kind = WPE_KEYDEC_REPLY_KITTY_FLAGS;
  ev->reply_value = first;
  return(1);
 }
 if (d->tail[0] == REPLY_MOK_MARK && d->tail[d->tail_n - 1] == REPLY_MOK_FINAL &&
     first == REPLY_MOK_RESOURCE)
 {
  ev->reply_kind = WPE_KEYDEC_REPLY_MOK_LEVEL;
  ev->reply_value = second;
  return(1);
 }
 return(0);
}

/**
 * keydec_finish_sequence - The final byte of a sequence arrived.
 * @d: the machine.
 *
 * A paste marker, a terminal's answer, or the key the table gives the tail
 * (with Alt added after Esc Esc); a tail that is none of them, or that did
 * not fit, is no key and gives nothing.
 */
static void keydec_finish_sequence(WpeKeyDec *d)
{
 WpeKeyDecEvent ev;
 WpeKeyDecKind marker;
 unsigned mods = WPE_MOD_NONE;

 if (d->rxvt)
  mods = WPE_MOD_ALT;
 keydec_ground(d);
 if (d->tail_overflow)
  return;
 memset(&ev, 0, sizeof ev);
 marker = keydec_paste_marker(d);
 if (marker != WPE_KEYDEC_NONE)
 {
  ev.kind = marker;
  keydec_put(d, &ev);
  return;
 }
 if (keydec_reply(d, &ev))
 {
  keydec_put(d, &ev);
  return;
 }
 ev.kind = keydec_focus_report(d);
 if (ev.kind != WPE_KEYDEC_NONE)
 {
  if (mods == WPE_MOD_ALT)
   keydec_push_decided(d, ESC_BYTE);     /* an Esc of his right before he left or came: both happened */
  keydec_put(d, &ev);
  return;
 }
 keydec_push_decided(d, wpe_key_decode_csi_with(d->intro, d->tail, d->tail_n, mods));
}

/**
 * keydec_sequence_byte - A byte of a control sequence or an SS3 one.
 * @d: the machine; @c: a byte.
 *
 * Parameter and intermediate bytes are kept, the final byte ends it.  A byte
 * that cannot be in a sequence drops it, and is read on its own.
 */
static void keydec_sequence_byte(WpeKeyDec *d, int c)
{
 if (c < SEQ_FIRST || c > SEQ_LAST)
 {
  keydec_ground(d);
  keydec_byte(d, c);
  return;
 }
 keydec_tail_add(d, c);
 if (c >= SEQ_FINAL_FIRST)
  keydec_finish_sequence(d);
}

/**
 * keydec_entry_byte - The first byte after Esc [ or Esc O.
 * @d: the machine; @c: a byte.
 *
 * < after Esc [ begins a mouse report.  A byte a sequence can hold begins the
 * sequence.  Any other byte shows the introducer stood alone: it ends as its
 * deadline would, and the byte is read on its own.
 */
static void keydec_entry_byte(WpeKeyDec *d, int c)
{
 if (!(c == SGR_MARK && d->intro == INTRO_CSI))
  keydec_break_held(d);
 if (c == SGR_MARK && d->intro == INTRO_CSI)
 {
  d->state = KEYDEC_MOUSE_SGR;
  d->deadline = NO_DEADLINE;
  d->rxvt = 0;
  memset(d->report, 0, sizeof d->report);
  d->report_at = 0;
  return;
 }
 if (c < SEQ_FIRST || c > SEQ_LAST)
 {
  keydec_end_entry(d);
  keydec_byte(d, c);
  return;
 }
 d->deadline = NO_DEADLINE;
 if (d->state == KEYDEC_CSI_ENTRY)
  d->state = KEYDEC_CSI;
 else
  d->state = KEYDEC_SS3;
 keydec_sequence_byte(d, c);
}

/**
 * keydec_finish_report - The final byte of an SGR mouse report arrived.
 * @d: the machine; @final: 'M' or 'm'.
 */
static void keydec_finish_report(WpeKeyDec *d, int final)
{
 WpeKeyDecEvent ev;

 memset(&ev, 0, sizeof ev);
 ev.kind = WPE_KEYDEC_MOUSE;
 ev.button = d->report[0];
 ev.x = d->report[1];
 ev.y = d->report[2];
 ev.final = final;
 keydec_ground(d);
 keydec_put(d, &ev);
 keydec_restore_held(d);
}

/**
 * keydec_mouse_byte - A byte of an SGR mouse report "ESC [ < b ; x ; y M".
 * @d: the machine; @c: a byte.
 *
 * Digits and two semicolons make its three numbers, M or m ends it.  A byte
 * that cannot be in a report drops it and is read on its own.
 */
static void keydec_mouse_byte(WpeKeyDec *d, int c)
{
 if (c >= '0' && c <= '9')
 {
  int *n = &d->report[d->report_at];

  if (*n <= SGR_NUMBER_MAX)
   *n = *n * DECIMAL + (c - '0');
  return;
 }
 if (c == ';' && d->report_at < SGR_LAST_NUMBER)
 {
  d->report_at++;
  return;
 }
 if (c == SGR_PRESS || c == SGR_RELEASE)
 {
  if (d->report_at == SGR_LAST_NUMBER)
   keydec_finish_report(d, c);
  else
  {
   keydec_ground(d);       /* its end, with a number missing: no click */
   keydec_break_held(d);
  }
  return;
 }
 keydec_ground(d);
 keydec_break_held(d);
 keydec_byte(d, c);
}

/**
 * keydec_byte - What a byte is in the state the machine is in.
 * @d: the machine; @c: a byte.
 */
static void keydec_byte(WpeKeyDec *d, int c)
{
 switch (d->state)
 {
  case KEYDEC_UTF8:      keydec_utf8_byte(d, c); break;
  case KEYDEC_ESC:       keydec_esc_byte(d, c); break;
  case KEYDEC_ESC_ESC:   keydec_esc_esc_byte(d, c); break;
  case KEYDEC_CSI_ENTRY:
  case KEYDEC_SS3_ENTRY: keydec_entry_byte(d, c); break;
  case KEYDEC_CSI:
  case KEYDEC_SS3:       keydec_sequence_byte(d, c); break;
  case KEYDEC_MOUSE_SGR: keydec_mouse_byte(d, c); break;
  case KEYDEC_LATE_MARK: keydec_late_mark_byte(d, c); break;
  default:               keydec_ground_byte(d, c); break;
 }
}

/**
 * keydec_curses_token - A key curses made, not a resize or a mouse report.
 * @d: the machine; @token: the code as it was fed.
 *
 * After Esc it is that key with Alt.  Inside a character, a sequence or a
 * mouse report it is handed out and what was half arrived stays so.  Where
 * the bytes so far are a key of their own it ends them as their deadline
 * would, and then the code comes alone.
 */
static void keydec_curses_token(WpeKeyDec *d, int token)
{
 switch (d->state)
 {
  case KEYDEC_ESC:
   keydec_break_held(d);
   keydec_ground(d);
   keydec_push_curses(d, token, WPE_MOD_ALT);
   return;
  case KEYDEC_ESC_ESC:
  case KEYDEC_CSI_ENTRY:
  case KEYDEC_SS3_ENTRY:
  case KEYDEC_LATE_MARK:
   keydec_expire_state(d);
   keydec_push_curses(d, token, WPE_MOD_NONE);
   return;
  default:
   keydec_push_curses(d, token, WPE_MOD_NONE);
   return;
 }
}

void wpe_keydec_reset(WpeKeyDec *d, int assemble_utf8)
{
 memset(d, 0, sizeof *d);
 d->assemble = assemble_utf8;
 d->state = KEYDEC_GROUND;
 d->deadline = NO_DEADLINE;
 d->late_until = NO_DEADLINE;
}

void wpe_keydec_set_letters(WpeKeyDec *d, const int *letters)
{
 d->letters = letters;
}

void wpe_keydec_feed_waiting(WpeKeyDec *d, int token, long now_ms)
{
 if (d->deadline != NO_DEADLINE && now_ms >= d->deadline)
  d->deadline = now_ms + 1;
 wpe_keydec_feed(d, token, now_ms);
}

/** What closes a bracketed paste: the one thing the text mode looks for. */
#define KEYDEC_PASTE_END_MARK "\033[201~"
#define KEYDEC_PASTE_END_LEN  6

/**
 * keydec_literal_text - A byte of pasted text that is not part of the end mark.
 * @d: the machine; @c: the byte.
 *
 * A plain byte is a key of its own number (a control byte too: the editor
 * tells pasted keys from typed ones by the paste flag), a UTF-8 lead byte
 * starts a character, and a NUL is dropped, since no row can hold one.
 */
static void keydec_literal_text(WpeKeyDec *d, int c)
{
 if (c == 0)
 {
  if (d->state == KEYDEC_UTF8)
  {
   keydec_ground(d);
   keydec_emit_character(d, WPE_TEXT_REPLACEMENT);
  }
  d->dropped++;
  return;
 }
 if (d->state == KEYDEC_UTF8)
  keydec_utf8_byte(d, c);
 else
  keydec_ground_byte(d, c);
}

/**
 * keydec_literal_flush - The bytes held back as a possible end mark were text.
 * @d: the machine.
 */
static void keydec_literal_flush(WpeKeyDec *d)
{
 int i;

 for (i = 0; i < d->lit_at; i++)
  keydec_push(d, WPE_KEYDEC_KEY, KEYDEC_PASTE_END_MARK[i], 0);
 d->lit_at = 0;
}

/**
 * keydec_literal_byte - What a byte is while a paste streams in text mode.
 * @d: the machine; @c: the byte.
 *
 * Esc starts to match the end mark; the bytes that do not complete it are
 * text, each one, so an arrow's or a function key's sequence, an Alt chord
 * or a mouse report in the pasted bytes is never a key.
 */
static void keydec_literal_byte(WpeKeyDec *d, int c)
{
 if (d->lit_at > 0)
 {
  int wanted = (unsigned char)KEYDEC_PASTE_END_MARK[d->lit_at];

  if (c == wanted)
  {
   d->lit_at++;
   if (d->lit_at == KEYDEC_PASTE_END_LEN)
   {
    d->lit_at = 0;
    keydec_push(d, WPE_KEYDEC_PASTE_END, 0, 0);
   }
   return;
  }
  keydec_literal_flush(d);
 }
 if (c == ESC_BYTE)
 {
  if (d->state == KEYDEC_UTF8)
  {
   keydec_ground(d);
   keydec_emit_character(d, WPE_TEXT_REPLACEMENT);
  }
  d->lit_at = 1;
  return;
 }
 keydec_literal_text(d, c);
}

void wpe_keydec_set_literal(WpeKeyDec *d, int on)
{
 if (!on && d->lit_at > 0)
  keydec_literal_flush(d);
 d->literal = on != 0;
 d->lit_at = 0;
 if (on)
 {
  keydec_ground(d);
  d->alt = 0;
  d->held = 0;
 }
}

int wpe_keydec_dropped(WpeKeyDec *d, int reset)
{
 int n = d->dropped;

 if (reset)
  d->dropped = 0;
 return(n);
}

void wpe_keydec_feed(WpeKeyDec *d, int token, long now_ms)
{
 d->now = now_ms;
 wpe_keydec_expire(d, now_ms);
 if (token > BYTE_MAX)
 {
  keydec_curses_token(d, token);
  return;
 }
 if (d->literal)
 {
  keydec_literal_byte(d, token);
  return;
 }
 keydec_byte(d, token);
}

void wpe_keydec_feed_passing(WpeKeyDec *d, int curses_code)
{
 keydec_push_curses(d, curses_code, WPE_MOD_NONE);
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
 return(d->state != KEYDEC_GROUND || d->lit_at > 0);
}

int wpe_keydec_is_lone_esc(const WpeKeyDec *d)
{
 return(d->state == KEYDEC_ESC);
}

int wpe_keydec_is_one_key(const int *bytes, int n, int assemble_utf8)
{
 WpeKeyDec scratch;
 WpeKeyDecEvent ev;
 int i, events = 0, is_key = 0;

 wpe_keydec_reset(&scratch, assemble_utf8);
 for (i = 0; i < n; i++)
 {
  if (bytes[i] < 0 || bytes[i] > BYTE_MAX)
   return(0);
  wpe_keydec_feed(&scratch, bytes[i], 0L);
 }
 wpe_keydec_expire_now(&scratch);
 while (wpe_keydec_take(&scratch, &ev))
 {
  events++;
  if ((ev.kind == WPE_KEYDEC_KEY && ev.decided) || ev.kind == WPE_KEYDEC_CURSES)
   is_key = 1;
 }
 return(events == 1 && is_key && !wpe_keydec_is_partial(&scratch));
}

/** The first bytes of an SGR mouse report (xterm 1006): CSI, then '<'. */
#define KEYDEC_SGR_MOUSE_PREFIX "\033[<"
#define KEYDEC_SGR_MOUSE_PREFIX_LEN 3

int wpe_keydec_is_sgr_mouse_key(const char *capability)
{
 return(capability != NULL &&
        strncmp(capability, KEYDEC_SGR_MOUSE_PREFIX, KEYDEC_SGR_MOUSE_PREFIX_LEN) == 0);
}

long wpe_keydec_deadline(const WpeKeyDec *d)
{
 return(d->deadline);
}

void wpe_keydec_expire(WpeKeyDec *d, long now_ms)
{
 int lone_esc = d->state == KEYDEC_ESC;

 if (d->deadline == NO_DEADLINE || now_ms < d->deadline)
  return;
 keydec_expire_state(d);
 if (lone_esc)
  d->late_until = now_ms + WPE_KEYDEC_SEQUENCE_MS;
}

void wpe_keydec_expire_now(WpeKeyDec *d)
{
 if (d->deadline == NO_DEADLINE)
  return;
 keydec_expire_state(d);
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
