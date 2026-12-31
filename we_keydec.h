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
 *  letter or an escape sequence whose bytes come apart on a slow link stays
 *  whole: the first byte is kept until the others arrive, or until a byte
 *  that cannot continue it proves it broken.  we_term.c owns the reading and
 *  the timer; this file owns what the bytes mean.
 *
 *  One rule for time: a deadline exists only where the bytes so far are
 *  already a whole key.  Esc, Esc Esc, Esc [ and Esc O can each be a key the
 *  user typed, so they are given WPE_KEYDEC_ESC_MS to be followed by more.  A
 *  UTF-8 lead byte, a control sequence with a parameter byte, an SGR mouse
 *  report and a paste marker are no key by themselves, so they wait for
 *  bytes and for nothing else.  The one exception: the start mark of a paste
 *  that comes within WPE_KEYDEC_SEQUENCE_MS behind an Esc that was given up
 *  still opens the paste; a "[" there is held that long.
 *
 *  Links we_keymap.c only; no curses and no descriptor.
 */

#ifndef WE_KEYDEC_H
#define WE_KEYDEC_H

#include <stddef.h>

/** The most events the machine holds: seven for one feed (the five bytes held
    as a possible end mark of a paste, and the byte that proved them text and
    is one itself) plus a put-back; an ordinary feed makes at most three. */
#define WPE_KEYDEC_RING 8
/** The first byte above ASCII, and how many bytes an 8-bit set has there. */
#define WPE_KEYDEC_HIGH_FIRST 0x80
#define WPE_KEYDEC_HIGH_BYTES 128

/** How long Esc, Esc Esc, Esc [ and Esc O wait for a byte that continues
    them, in the caller's milliseconds.  An Alt chord arrives in one piece; a
    lone Esc does not. */
#define WPE_KEYDEC_ESC_MS 25

/** How long Esc [ and Esc O wait, from their last byte, for the byte that
    goes on: what has gone past Esc and is a known beginning is a key on its
    way, and a slow line (ssh) may put a quarter of a second between its
    bytes.  Alt-[ and Alt-O typed by hand answer after at most this. */
#define WPE_KEYDEC_SEQUENCE_MS 250
/** The longest tail of an escape sequence the machine keeps.  The longest key
    report is a kitty one with its shifted and base keys and text, about 40
    bytes; a longer one is not a key and is dropped whole. */
#define WPE_KEYDEC_TAIL_MAX 48

/** What an event is. */
typedef enum {
 WPE_KEYDEC_NONE,        /* nothing is ready */
 WPE_KEYDEC_KEY,         /* .key is a character or a code of the key space */
 WPE_KEYDEC_CURSES,      /* .curses is a code curses made; .mods are held by Esc before it */
 WPE_KEYDEC_MOUSE,       /* a raw SGR report: .button, .x, .y, .final */
 WPE_KEYDEC_PASTE_BEGIN, /* the terminal opened a bracketed paste */
 WPE_KEYDEC_PASTE_END,   /* the terminal closed it */
 WPE_KEYDEC_FOCUS_IN,    /* the keyboard came to the terminal's window */
 WPE_KEYDEC_FOCUS_OUT,   /* it left it */
 WPE_KEYDEC_REPLY        /* the terminal's answer: .reply_kind, .reply_value */
} WpeKeyDecKind;

/** What a REPLY tells: kitty's keyboard flags, modifyOtherKeys' level, and
    whether the terminal joins emoji sequences (one of WPE_KEYDEC_MODE_*). */
#define WPE_KEYDEC_REPLY_KITTY_FLAGS 1
#define WPE_KEYDEC_REPLY_MOK_LEVEL   2
#define WPE_KEYDEC_REPLY_JOINING     3

/** The one state of a private mode the editor acts on: it is on and can be
    switched off.  (0: not known, 2: off, 3 and 4: fixed on and off.) */
#define WPE_KEYDEC_MODE_ON 1

/** One thing the machine decoded. */
typedef struct {
 WpeKeyDecKind kind;
 int key;                /* for KEY */
 int decided;            /* for KEY: made by the escape states (Esc alone,
                            an Alt chord, a sequence), no byte left to fold */
 int curses;             /* for CURSES: the token, as it was fed */
 unsigned mods;          /* for CURSES: WPE_MOD_* the Esc before it adds */
 int button, x, y;       /* for MOUSE: the report's three numbers */
 int final;              /* for MOUSE: 'M' for a press or motion, 'm' for a release */
 int reply_kind;         /* for REPLY: WPE_KEYDEC_REPLY_* */
 int reply_value;        /* for REPLY: the flags, the level or the mode's state */
} WpeKeyDecEvent;

/** The machine.  Plain data: reset it with wpe_keydec_reset before use. */
typedef struct {
 int assemble;           /* join UTF-8 bytes into characters */
 const int *letters;     /* 8-bit set: the letter of each byte from
                            WPE_KEYDEC_HIGH_FIRST; NULL: the byte's number */
 int state;              /* which byte the machine waits for */
 int need;               /* continuation bytes still wanted */
 int alt;                /* the character came after Esc: it is an Alt chord */
 long cp;                /* the code point so far */
 long minimum;           /* the smallest code point this length may spell */
 int held;               /* an Esc came inside a character: it is kept below
                            while the sequence shows whether it is a mouse report */
 long held_cp;           /* the held character's code point so far */
 int held_need;          /* its continuation bytes still wanted */
 long held_minimum;      /* the smallest code point its length may spell */
 long now;               /* the caller's clock at the last feed */
 long deadline;          /* when the half arrived key is given up, -1 for never */
 long late_until;        /* a lone Esc was given up: until when the rest of a
                            paste's start mark still counts, -1 for never */
 int mark_at;            /* how many bytes of that rest have come */
 int intro;              /* '[' or 'O': what began the sequence */
 int rxvt;               /* the sequence came after Esc Esc: it adds Alt */
 char tail[WPE_KEYDEC_TAIL_MAX]; /* the sequence's bytes after the introducer */
 size_t tail_n;
 int tail_overflow;      /* the sequence outgrew tail: it is no key */
 int report[3];          /* the numbers of an SGR mouse report so far */
 int report_at;          /* which number is being read */
 WpeKeyDecEvent ring[WPE_KEYDEC_RING];
 int head;               /* index of the oldest event */
 int count;              /* events held */
 int failed;             /* the ring overflowed: a programming error */
 int literal;            /* text mode: a paste streams, only its end mark is not text */
 int lit_at;             /* text mode: how many bytes of the end mark have come */
 int dropped;            /* text mode: NUL bytes left out */
} WpeKeyDec;

/**
 * wpe_keydec_reset - Start the machine over, holding nothing.
 * @d: the machine; @assemble_utf8: non-zero to join UTF-8 bytes into
 *   characters, zero when the terminal's codeset is an 8-bit set and every
 *   byte is a character of its own.
 *
 * Used where the terminal changes hands: half a character or half a sequence
 * from before a program ran is not the start of a key after it.  The caller
 * deletes the timer it armed for the deadline.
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
 * What the user gets: a typed character or an arrow is one key however
 * slowly its bytes arrive, and a code curses made between its bytes is
 * handed out at once without breaking it.  A token that comes after a
 * deadline has passed is read as the deadline's key and then as itself.
 * One feed makes at most three events.
 */
void wpe_keydec_feed(WpeKeyDec *d, int token, long now_ms);
/**
 * wpe_keydec_feed_passing - Hand out a code of curses without touching the
 * state or its deadline: a resize, a mouse report.
 * @d: the machine; @curses_code: the token as curses made it.
 *
 * What the user gets: a resize that arrives after an Esc is the resize, and
 * the Esc still acts when its time is up.
 */
void wpe_keydec_feed_passing(WpeKeyDec *d, int curses_code);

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
 * wpe_keydec_is_partial - Is a key half arrived?
 * @d: the machine.
 * Return: non-zero while it waits for more bytes or for its deadline.
 */
int wpe_keydec_is_partial(const WpeKeyDec *d);

/**
 * wpe_keydec_is_lone_esc - Is the half arrived key only an Esc so far?
 * @d: the machine.
 * Return: non-zero for Esc and nothing after it (not Esc [ , Esc O or Esc Esc).
 */
int wpe_keydec_is_lone_esc(const WpeKeyDec *d);

/**
 * wpe_keydec_is_one_key - Are these bytes exactly one whole key of the keyboard?
 * @bytes: the bytes, Esc first; @n: how many; @assemble_utf8: as wpe_keydec_reset.
 *
 * Asked of a machine of its own, in key mode and with no clock: one key that
 * an escape state made (an arrow, a function key, an Alt chord) and nothing
 * half arrived.  A code curses made, or a byte past 0xFF, is none.
 * Return: non-zero when they are.
 */
int wpe_keydec_is_one_key(const int *bytes, int n, int assemble_utf8);

/**
 * wpe_keydec_is_sgr_mouse_key - Is a terminal's mouse key capability the SGR one?
 * @capability: the string the terminal description gives for its mouse key.
 *
 * The decoder knows the report it reads; the reader asks it, and writes no
 * escape of its own for it.
 * Return: non-zero for a report that begins CSI '<', as xterm's 1006 mode does.
 */
int wpe_keydec_is_sgr_mouse_key(const char *capability);

/**
 * wpe_keydec_set_literal - Text mode for the bytes of a bracketed paste.
 * @d: the machine; @on: non-zero from the paste's start to its end.
 *
 * What the user gets: what comes inside a paste is text and never a command.
 * Every byte is a key of its own, an Esc sequence, an Alt chord, a function
 * key or a mouse report included, and only the end mark (Esc [ 2 0 1 ~)
 * ends it, as a PASTE_END event.  A NUL is left out (wpe_keydec_dropped).
 * Turning it off gives the bytes held as a possible end mark back as text.
 */
void wpe_keydec_set_literal(WpeKeyDec *d, int on);

/**
 * wpe_keydec_dropped - How many bytes text mode left out.
 * @d: the machine; @reset: non-zero to start counting again.
 * Return: the count since the last reset.
 */
int wpe_keydec_dropped(WpeKeyDec *d, int reset);

/**
 * wpe_keydec_deadline - When the half arrived key is given up.
 * @d: the machine.
 * Return: the moment on the caller's clock, or -1 when it waits for bytes and
 * for nothing else (or holds nothing).
 */
long wpe_keydec_deadline(const WpeKeyDec *d);

/**
 * wpe_keydec_expire - Give up the half arrived key when its time is up.
 * @d: the machine; @now_ms: the caller's clock.
 *
 * What the user gets: a lone Esc acts as Esc once nothing followed it for
 * WPE_KEYDEC_ESC_MS.  Does nothing before the deadline.
 */
void wpe_keydec_expire(WpeKeyDec *d, long now_ms);

/**
 * wpe_keydec_feed_waiting - Feed a byte that was already waiting in the
 * keyboard when the reader came to look.
 * @d: the machine; @token: as wpe_keydec_feed; @now_ms: the caller's clock.
 *
 * What the user gets: an arrow key whose bytes a late reader finds together
 * is one arrow key, never an Esc and a letter.  The byte arrived in time, so
 * the half arrived key's deadline moves to the reader's clock first.
 */
void wpe_keydec_feed_waiting(WpeKeyDec *d, int token, long now_ms);

/**
 * wpe_keydec_expire_now - Give up the half arrived key at once.
 * @d: the machine.
 *
 * For a caller that could not get a timer: Esc now, because a deadline with
 * no wake would hold the Esc until the next key.
 */
void wpe_keydec_expire_now(WpeKeyDec *d);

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
