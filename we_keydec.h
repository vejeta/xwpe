/* we_keydec.h							  */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  The terminal's key decoder: a state machine that is fed one token at a
 *  time and keeps what is half arrived.
 *
 *  A token is a byte (0..255) or a code curses made (anything above 255).
 *  The machine never reads, never waits and has no clock of its own, so a
 *  letter whose bytes come apart on a slow link stays whole: the first
 *  byte is kept until the others arrive, or until a byte that cannot
 *  continue it proves it broken.  we_term.c owns the reading; this file
 *  owns what the bytes mean.
 *
 *  This is the first part of the reader: the plain bytes and UTF-8.  The
 *  states for escape sequences join it in a later pass, and the deadline
 *  functions answer "none" until then.
 *
 *  Links we_keymap.c only; no curses and no descriptor.
 */

#ifndef WE_KEYDEC_H
#define WE_KEYDEC_H

/** The most events the machine holds: two for one feed plus a put-back. */
#define WPE_KEYDEC_RING 4
/** The first byte above ASCII, and how many bytes an 8-bit set has there. */
#define WPE_KEYDEC_HIGH_FIRST 0x80
#define WPE_KEYDEC_HIGH_BYTES 128

/** What an event is. */
typedef enum {
 WPE_KEYDEC_NONE,        /* nothing is ready */
 WPE_KEYDEC_KEY,         /* .key is a character or a code of the key space */
 WPE_KEYDEC_CURSES       /* .curses is a code curses made, handed out as it came */
} WpeKeyDecKind;

/** One thing the machine decoded. */
typedef struct {
 WpeKeyDecKind kind;
 int key;                /* for KEY */
 int curses;             /* for CURSES: the token, as it was fed */
} WpeKeyDecEvent;

/** The machine.  Plain data: reset it with wpe_keydec_reset before use. */
typedef struct {
 int assemble;           /* join UTF-8 bytes into characters */
 const int *letters;     /* 8-bit set: the letter of each byte from
                            WPE_KEYDEC_HIGH_FIRST; NULL: the byte's number */
 int state;              /* ground or inside a UTF-8 character */
 int need;               /* continuation bytes still wanted */
 int alt;                /* the character came after Esc: it is an Alt chord */
 long cp;                /* the code point so far */
 long minimum;           /* the smallest code point this length may spell */
 WpeKeyDecEvent ring[WPE_KEYDEC_RING];
 int head;               /* index of the oldest event */
 int count;              /* events held */
 int failed;             /* the ring overflowed: a programming error */
} WpeKeyDec;

/**
 * wpe_keydec_reset - Start the machine over, holding nothing.
 * @d: the machine; @assemble_utf8: non-zero to join UTF-8 bytes into
 *   characters, zero when the terminal's codeset is an 8-bit set and every
 *   byte is a character of its own.
 *
 * Used where the terminal changes hands: half a character from before a
 * program ran is not the start of a key after it.
 */
void wpe_keydec_reset(WpeKeyDec *d, int assemble_utf8);

/**
 * wpe_keydec_set_letters - Say which letter each byte above ASCII is in
 * the terminal's 8-bit set.
 * @d: the machine, reset; @letters: WPE_KEYDEC_HIGH_BYTES code points, the
 *   first for byte WPE_KEYDEC_HIGH_FIRST, kept by pointer; NULL takes each
 *   byte as the code point of its own number (Latin-1).
 *
 * What the user gets: in a KOI8-R or ISO-8859-5 locale a typed Cyrillic
 * letter is that letter in the text, not the Latin-1 letter of the same
 * byte.  wpe_keydec_reset forgets the table.
 */
void wpe_keydec_set_letters(WpeKeyDec *d, const int *letters);

/**
 * wpe_keydec_feed - Give the machine the next token.
 * @d: the machine; @token: a byte, or a code curses made; @now_ms: the
 *   caller's clock, kept for the states that have a deadline.
 *
 * What the user gets: a typed character is one key however slowly its bytes
 * arrive, and a code curses made between its bytes is handed out at once
 * without breaking it.  One feed makes at most two events.
 */
void wpe_keydec_feed(WpeKeyDec *d, int token, long now_ms);

/**
 * wpe_keydec_feed_passing - Hand out a code of curses without touching the
 * state: a resize, a mouse report.
 * @d: the machine; @curses_code: the token as curses made it.
 */
void wpe_keydec_feed_passing(WpeKeyDec *d, int curses_code);

/**
 * wpe_keydec_feed_alt_lead - Start a character that came after Esc.
 * @d: the machine; @lead: its UTF-8 lead byte, 0xC0 to 0xF7; @now_ms: the
 *   caller's clock.
 *
 * What the user gets: Alt with a letter of another alphabet is one key,
 * however its bytes arrive, and never Esc followed by half a letter typed
 * into the text.  The character ends as the Alt chord's code, or as nothing
 * when the editor has no such chord.  Removed when the escape states take
 * over.
 */
void wpe_keydec_feed_alt_lead(WpeKeyDec *d, int lead, long now_ms);

/**
 * wpe_keydec_take - Take the oldest event.
 * @d: the machine; @out: receives it.
 * Return: 1 when an event was ready, else 0.
 */
int wpe_keydec_take(WpeKeyDec *d, WpeKeyDecEvent *out);

/**
 * wpe_keydec_put_back - Give an event back, to be taken first.
 * @d: the machine; @ev: an event wpe_keydec_take gave.
 */
void wpe_keydec_put_back(WpeKeyDec *d, const WpeKeyDecEvent *ev);

/**
 * wpe_keydec_is_partial - Is a character half arrived?
 * @d: the machine.
 * Return: non-zero while it waits for more bytes.
 */
int wpe_keydec_is_partial(const WpeKeyDec *d);

/**
 * wpe_keydec_deadline - When the half arrived must be given up.
 * @d: the machine.
 * Return: -1, always: a partial character waits for its bytes and for
 * nothing else.
 */
long wpe_keydec_deadline(const WpeKeyDec *d);

/**
 * wpe_keydec_failed - Did the machine overflow its ring?
 * @d: the machine.
 * Return: non-zero after a programming error; a unit test asks for it.
 */
int wpe_keydec_failed(const WpeKeyDec *d);

/**
 * wpe_keydec_codeset_is_8bit - Is this locale codeset an 8-bit set?
 * @codeset: what nl_langinfo(CODESET) gave, or NULL.
 * @mb_cur_max: the locale's MB_CUR_MAX, the most bytes one character takes.
 *
 * What the user gets: in a terminal with a one-byte set (Latin-1, KOI8,
 * TIS-620, any other) every byte he types is the character it is, while
 * C, POSIX, UTF-8 and the other multibyte sets keep joining bytes.  The
 * set is told by its width, not by a list of names, so a set nobody listed
 * is still read right; only the names of plain ASCII, which C and POSIX
 * use, are known, because a UTF-8 terminal under LANG=C is common.
 * Return: non-zero for a one-byte set that is not ASCII.
 */
int wpe_keydec_codeset_is_8bit(const char *codeset, int mb_cur_max);

#endif
