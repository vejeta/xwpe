/* test_keydec.c -- unit test for the terminal's key decoder (we_keydec.c).
 *
 * Links we_keydec.c, we_keymap.c and we_bindings.c only: no curses, no
 * descriptor, no clock, always runs.  The decoder is fed one token at a time,
 * so a character must come out the same however its bytes are split, a half
 * arrived character must wait for its bytes and for nothing else, and a byte
 * that proves it broken must give one replacement character and then be read
 * again as it would be alone.
 */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>

#include "../we_keydec.h"
#include "../we_keycode.h"
#include "../we_keymap.h"
#include "../keys.h"

#define EVENTS_MAX      16
#define BYTES_MAX       8
#define CURSES_TOKEN    0x400199     /* a tagged code of curses, as we_term.c makes it */
#define CURSES_KEY      0x400102     /* another one: a function key */
#define FAR_FUTURE_MS   1000000L
#define GAP_MS          1000L        /* longer than any deadline the machine has */
#define ESC             0x1b
#define SIG_MODS_SHIFT  1000000L
#define SIG_BUTTON_MUL  1000000L
#define SIG_X_MUL       1000L
#define SIG_FINAL_MUL   1000000000L
#define SIG_REPLY_MUL   100000L

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

/* What a feed made: kind and number of each event, oldest first.  sig is a
 * number that tells two events of one kind apart by everything they carry. */
typedef struct {
	int n;
	WpeKeyDecKind kind[EVENTS_MAX];
	int key[EVENTS_MAX];
	long sig[EVENTS_MAX];
	int decided[EVENTS_MAX];
} Seen;

static long signature(const WpeKeyDecEvent *ev)
{
	switch (ev->kind) {
	case WPE_KEYDEC_KEY:
		return ev->key;
	case WPE_KEYDEC_CURSES:
		return ev->curses + ev->mods * SIG_MODS_SHIFT * 100;
	case WPE_KEYDEC_MOUSE:
		return ev->final * SIG_FINAL_MUL + ev->button * SIG_BUTTON_MUL + ev->x * SIG_X_MUL + ev->y;
	case WPE_KEYDEC_REPLY:
		return ev->reply_kind * SIG_REPLY_MUL + ev->reply_value;
	default:
		return 0;
	}
}

static void drain(WpeKeyDec *d, Seen *seen)
{
	WpeKeyDecEvent ev;

	while (wpe_keydec_take(d, &ev) && seen->n < EVENTS_MAX) {
		seen->kind[seen->n] = ev.kind;
		seen->key[seen->n] = ev.kind == WPE_KEYDEC_CURSES ? ev.curses : ev.key;
		seen->sig[seen->n] = signature(&ev);
		seen->decided[seen->n] = ev.decided;
		seen->n++;
	}
}

/* Feed @bytes[from..to), taking what each feed made. */
static void feed_range(WpeKeyDec *d, const unsigned char *bytes, int from, int to, Seen *seen)
{
	int i;

	for (i = from; i < to; i++) {
		wpe_keydec_feed(d, bytes[i], 0);
		drain(d, seen);
	}
}

typedef struct {
	const char *name;
	unsigned char bytes[BYTES_MAX];
	int n;
	int want_n;
	int want[EVENTS_MAX];
	int whole_char;     /* a well-formed character: partial at every split */
} Case;

#define REPL WPE_TEXT_REPLACEMENT

static const Case corpus[] = {
	{ "two bytes",           { 0xd1, 0x8f },                   2, 1, { 0x44f },    1 },
	{ "three bytes",         { 0xe2, 0x82, 0xac },             3, 1, { 0x20ac },   1 },
	{ "four bytes",          { 0xf0, 0x9f, 0x98, 0x80 },       4, 1, { 0x1f600 },  1 },
	{ "overlong esc",        { 0xc0, 0x9b },                   2, 1, { REPL },     0 },
	{ "overlong A",          { 0xc1, 0x81 },                   2, 1, { REPL },     0 },
	{ "overlong three",      { 0xe0, 0x81, 0x81 },             3, 1, { REPL },     0 },
	{ "past four bytes",     { 0xf7, 0xbf, 0xbf, 0xbf },       4, 1, { REPL },     0 },
	{ "past unicode",        { 0xf4, 0x90, 0x80, 0x80 },       4, 1, { REPL },     0 },
	{ "surrogate",           { 0xed, 0xa0, 0x80 },             3, 1, { REPL },     0 },
	{ "stray continuation",  { 0x80 },                         1, 1, { REPL },     0 },
	{ "impossible lead",     { 0xf8 },                         1, 1, { REPL },     0 },
	{ "byte ff is dropped",  { 0xff },                         1, 0, { 0 },        0 },
	{ "broken after lead",   { 0xd1, 0x51 },                   2, 2, { REPL, 'Q' }, 0 },
	{ "broken after two",    { 0xe2, 0x82, 0x51 },             3, 2, { REPL, 'Q' }, 0 },
	{ "broken by a lead",    { 0xd1, 0xd1, 0x8f },             3, 2, { REPL, 0x44f }, 0 },
	{ "plain and a letter",  { 'a', 0xd1, 0x8f, 'b' },         4, 3, { 'a', 0x44f, 'b' }, 0 },
	{ "nul is ctrl-space",   { 0x00 },                         1, 1, { WPE_CTRL_SPACE }, 0 },
};

static void same(const Case *c, const Seen *seen, const char *how)
{
	char what[96];
	int i;

	snprintf(what, sizeof what, "%s (%s): event count", c->name, how);
	chk(what, seen->n, c->want_n);
	for (i = 0; i < seen->n && i < c->want_n; i++) {
		snprintf(what, sizeof what, "%s (%s): event %d", c->name, how, i);
		chk(what, seen->key[i], c->want[i]);
		chk(what, seen->kind[i], WPE_KEYDEC_KEY);
	}
}

/* A character, whole or fed in two parts split at any byte, is the same
 * events; while it is half arrived there is no event and the decoder says so. */
static void utf8_every_split(void)
{
	WpeKeyDec d;
	Seen seen;
	int k, i;
	char what[96];

	for (i = 0; i < (int)(sizeof corpus / sizeof corpus[0]); i++) {
		const Case *c = &corpus[i];

		wpe_keydec_reset(&d, 1);
		memset(&seen, 0, sizeof seen);
		feed_range(&d, c->bytes, 0, c->n, &seen);
		same(c, &seen, "whole");
		for (k = 1; k < c->n; k++) {
			wpe_keydec_reset(&d, 1);
			memset(&seen, 0, sizeof seen);
			feed_range(&d, c->bytes, 0, k, &seen);
			if (c->whole_char) {
				snprintf(what, sizeof what, "%s split at %d: no event yet", c->name, k);
				chk(what, seen.n, 0);
				snprintf(what, sizeof what, "%s split at %d: partial", c->name, k);
				chk(what, wpe_keydec_is_partial(&d), 1);
				snprintf(what, sizeof what, "%s split at %d: no deadline", c->name, k);
				chk(what, wpe_keydec_deadline(&d), -1);
			}
			feed_range(&d, c->bytes, k, c->n, &seen);
			snprintf(what, sizeof what, "split at %d", k);
			same(c, &seen, what);
			snprintf(what, sizeof what, "%s split at %d: ends clear", c->name, k);
			chk(what, wpe_keydec_is_partial(&d), 0);
		}
	}
}

/* With assembly off (an 8-bit codeset) every byte is a key of its own at once. */
static void eight_bit_bytes_are_text_at_once(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 0);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, 0xe9, 0);
	chk("8-bit: not partial after e9", wpe_keydec_is_partial(&d), 0);
	drain(&d, &seen);
	wpe_keydec_feed(&d, 0x41, 0);
	drain(&d, &seen);
	chk("8-bit: two events", seen.n, 2);
	chk("8-bit: first is e9", seen.key[0], 0xe9);
	chk("8-bit: second is A", seen.key[1], 0x41);
	chk("ISO-8859-1", wpe_keydec_codeset_is_8bit("ISO-8859-1", 1), 1);
	chk("ISO-8859-15", wpe_keydec_codeset_is_8bit("ISO-8859-15", 1), 1);
	chk("KOI8-R", wpe_keydec_codeset_is_8bit("KOI8-R", 1), 1);
	chk("CP1252", wpe_keydec_codeset_is_8bit("CP1252", 1), 1);
	/* Any one-byte set is one, not only the ones a list names. */
	chk("TIS-620", wpe_keydec_codeset_is_8bit("TIS-620", 1), 1);
	chk("ARMSCII-8", wpe_keydec_codeset_is_8bit("ARMSCII-8", 1), 1);
	chk("GEORGIAN-PS", wpe_keydec_codeset_is_8bit("GEORGIAN-PS", 1), 1);
	chk("PT154", wpe_keydec_codeset_is_8bit("PT154", 1), 1);
	chk("UTF-8", wpe_keydec_codeset_is_8bit("UTF-8", 6), 0);
	chk("EUC-JP", wpe_keydec_codeset_is_8bit("EUC-JP", 3), 0);
	/* C and POSIX: a UTF-8 terminal under LANG=C keeps its letters. */
	chk("ANSI_X3.4-1968", wpe_keydec_codeset_is_8bit("ANSI_X3.4-1968", 1), 0);
	chk("US-ASCII", wpe_keydec_codeset_is_8bit("US-ASCII", 1), 0);
	chk("ASCII", wpe_keydec_codeset_is_8bit("ASCII", 1), 0);
	chk("646", wpe_keydec_codeset_is_8bit("646", 1), 0);
	chk("no codeset", wpe_keydec_codeset_is_8bit(NULL, 1), 0);
	chk("empty codeset", wpe_keydec_codeset_is_8bit("", 1), 0);
}

/* KOI8-R: the byte D6 is the Cyrillic letter U+0436, not U+00D6. */
#define KOI8_ZHE_BYTE 0xd6
#define CYRILLIC_ZHE 0x0436
/* A byte in the UTF-8 lead range, the only bytes that reach the Esc path. */
#define ALT_TABLE_BYTE 0xe1
#define ESC_BYTE_FED 0x1b

/* In an 8-bit set with a table each byte is the table's letter, typed alone
   or after Esc, and a reset forgets the table. */
static void eight_bit_bytes_are_the_letters_of_their_set(void)
{
	static int letters[WPE_KEYDEC_HIGH_BYTES];
	WpeKeyDec d;
	Seen seen;
	int i;

	for (i = 0; i < WPE_KEYDEC_HIGH_BYTES; i++)
		letters[i] = WPE_KEYDEC_HIGH_FIRST + i;
	letters[KOI8_ZHE_BYTE - WPE_KEYDEC_HIGH_FIRST] = CYRILLIC_ZHE;
	wpe_keydec_reset(&d, 0);
	wpe_keydec_set_letters(&d, letters);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, KOI8_ZHE_BYTE, 0);
	wpe_keydec_feed(&d, 0xe9, 0);
	drain(&d, &seen);
	chk("8-bit table: two events", seen.n, 2);
	chk("8-bit table: d6 is zhe", seen.key[0], CYRILLIC_ZHE);
	chk("8-bit table: e9 from the table", seen.key[1], 0xe9);
	/* After Esc the table is read too: a set whose byte E1 were the letter
	   'a' gives Alt-A for it. */
	letters[ALT_TABLE_BYTE - WPE_KEYDEC_HIGH_FIRST] = 'a';
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, ESC_BYTE_FED, 0);
	wpe_keydec_feed(&d, ALT_TABLE_BYTE, 0);
	drain(&d, &seen);
	chk("8-bit table: Alt reads the table", seen.key[0],
	    wpe_key_code_char('a', WPE_MOD_ALT));
	wpe_keydec_reset(&d, 0);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, KOI8_ZHE_BYTE, 0);
	drain(&d, &seen);
	chk("8-bit reset: d6 is its own number", seen.key[0], KOI8_ZHE_BYTE);
}

/* A half arrived character never gives up on its own, however late it is. */
static void a_partial_character_waits_for_its_bytes(void)
{
	WpeKeyDec d;
	Seen seen;
	WpeKeyDecEvent ev;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, 0xd1, 0);
	chk("partial after a lead", wpe_keydec_is_partial(&d), 1);
	chk("no event for a lead", wpe_keydec_take(&d, &ev), 0);
	chk("no deadline", wpe_keydec_deadline(&d), -1);
	wpe_keydec_feed(&d, 0x8f, FAR_FUTURE_MS);
	drain(&d, &seen);
	chk("one letter after a long wait", seen.n, 1);
	chk("the letter", seen.key[0], 0x44f);
}

/* A code of curses between the bytes of a letter is handed out and the letter
 * stays half arrived, then whole. */
static void a_curses_code_leaves_the_letter_whole(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, 0xe2, 0);
	wpe_keydec_feed(&d, CURSES_TOKEN, 0);
	drain(&d, &seen);
	chk("one event for the code", seen.n, 1);
	chk("it is the code", seen.kind[0], WPE_KEYDEC_CURSES);
	chk("with its number", seen.key[0], CURSES_TOKEN);
	chk("the letter is still half arrived", wpe_keydec_is_partial(&d), 1);
	wpe_keydec_feed_passing(&d, CURSES_TOKEN);
	wpe_keydec_feed(&d, 0x82, 0);
	wpe_keydec_feed(&d, 0xac, 0);
	drain(&d, &seen);
	chk("then the passing code and the letter", seen.n, 3);
	chk("the passing code", seen.kind[1], WPE_KEYDEC_CURSES);
	chk("the letter", seen.key[2], 0x20ac);
}

/* The character after Esc is a chord or nothing, never a letter typed. */
static void a_character_after_esc_is_a_chord_or_nothing(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, ESC, 0);
	wpe_keydec_feed(&d, 0xd1, 0);
	chk("partial after an alt lead", wpe_keydec_is_partial(&d), 1);
	chk("no deadline inside the character", wpe_keydec_deadline(&d), -1);
	wpe_keydec_feed(&d, 0x8f, GAP_MS);
	drain(&d, &seen);
	chk("no chord for it, no event", seen.n, 0);
	chk("and nothing half arrived", wpe_keydec_is_partial(&d), 0);
	wpe_keydec_feed(&d, ESC, 0);
	wpe_keydec_feed(&d, 0xd1, 0);
	wpe_keydec_feed(&d, 0x51, 0);
	drain(&d, &seen);
	chk("broken: only the byte after it", seen.n, 1);
	chk("it is the Q", seen.key[0], 0x51);
}

/* Feed @bytes at @now, taking what each feed made. */
static void feed_at(WpeKeyDec *d, const char *bytes, long now, Seen *seen)
{
	for (; *bytes != '\0'; bytes++) {
		wpe_keydec_feed(d, (unsigned char)*bytes, now);
		drain(d, seen);
	}
}

static void expect_one(const char *what, const Seen *seen, WpeKeyDecKind kind, long sig)
{
	char text[96];

	snprintf(text, sizeof text, "%s: one event", what);
	chk(text, seen->n, 1);
	if (seen->n < 1)
		return;
	snprintf(text, sizeof text, "%s: kind", what);
	chk(text, seen->kind[0], kind);
	snprintf(text, sizeof text, "%s: value", what);
	chk(text, seen->sig[0], sig);
}

/* A resize that arrives after Esc is handed out at once, the Esc still waits
 * for its time and then acts; a key curses folded after Esc is that key with
 * Alt, and ends the wait. */
static void curses_code_in_esc_is_handed_out(void)
{
	WpeKeyDec d;
	Seen seen;
	WpeKeyDecEvent ev;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, ESC, 0);
	chk("esc is partial", wpe_keydec_is_partial(&d), 1);
	chk("esc has a deadline", wpe_keydec_deadline(&d), WPE_KEYDEC_ESC_MS);
	wpe_keydec_feed_passing(&d, CURSES_TOKEN);
	drain(&d, &seen);
	expect_one("the resize", &seen, WPE_KEYDEC_CURSES, CURSES_TOKEN);
	chk("the deadline stayed", wpe_keydec_deadline(&d), WPE_KEYDEC_ESC_MS);
	wpe_keydec_expire(&d, WPE_KEYDEC_ESC_MS - 1);
	chk("nothing before the deadline", wpe_keydec_take(&d, &ev), 0);
	wpe_keydec_expire(&d, WPE_KEYDEC_ESC_MS);
	drain(&d, &seen);
	chk("then the Esc", seen.n, 2);
	chk("it is Esc", seen.key[1], ESC);
	chk("it is a whole key", seen.decided[1], 1);
	chk("and nothing half arrived", wpe_keydec_is_partial(&d), 0);
	chk("the deadline is gone", wpe_keydec_deadline(&d), -1);

	memset(&seen, 0, sizeof seen);
	wpe_keydec_feed(&d, ESC, 0);
	wpe_keydec_feed(&d, CURSES_KEY, 1);
	drain(&d, &seen);
	expect_one("a key after Esc", &seen, WPE_KEYDEC_CURSES, CURSES_KEY + WPE_MOD_ALT * SIG_MODS_SHIFT * 100);
	chk("the wait ended", wpe_keydec_is_partial(&d), 0);
}

/* Esc alone, Esc Esc and Esc with one byte: each is told by what follows or by
 * the deadline, never by a wait inside the machine. */
static void esc_is_told_by_what_follows(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b", 0, &seen);
	chk("lone esc: nothing yet", seen.n, 0);
	wpe_keydec_expire(&d, WPE_KEYDEC_ESC_MS);
	drain(&d, &seen);
	expect_one("lone esc at its deadline", &seen, WPE_KEYDEC_KEY, ESC);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b" "x", 0, &seen);
	expect_one("esc x", &seen, WPE_KEYDEC_KEY, wpe_alt_key_code('x'));
	chk("esc x is a whole key", seen.decided[0], 1);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b", 0, &seen);
	feed_at(&d, "x", GAP_MS, &seen);
	chk("esc, a gap, x: two keys", seen.n, 2);
	chk("the Esc first", seen.key[0], ESC);
	chk("then a plain x", seen.key[1], 'x');
	chk("typed text is not a made key", seen.decided[1], 0);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b\x1b", 0, &seen);
	chk("esc esc: nothing yet", seen.n, 0);
	chk("esc esc has a deadline", wpe_keydec_deadline(&d), WPE_KEYDEC_ESC_MS);
	wpe_keydec_expire(&d, WPE_KEYDEC_ESC_MS);
	drain(&d, &seen);
	expect_one("esc esc at its deadline is one Esc", &seen, WPE_KEYDEC_KEY, ESC);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b\x1b" "x", 0, &seen);
	chk("esc esc x: two keys", seen.n, 2);
	chk("the one Esc", seen.key[0], ESC);
	chk("then x", seen.key[1], 'x');

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b\x7f", 0, &seen);
	expect_one("esc del", &seen, WPE_KEYDEC_KEY, AltBS);
}

/* Esc [ and Esc O are keys only for their deadline: Esc [ is nothing, Esc O is
 * the Alt-Shift-O chord; a byte that cannot continue them ends them as the
 * deadline would and is read on its own. */
static void an_introducer_alone_is_what_it_was(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[", 0, &seen);
	chk("esc [ has a deadline", wpe_keydec_deadline(&d), WPE_KEYDEC_SEQUENCE_MS);
	wpe_keydec_expire(&d, WPE_KEYDEC_SEQUENCE_MS);
	drain(&d, &seen);
	chk("esc [ alone is no key", seen.n, 0);
	chk("and nothing half arrived", wpe_keydec_is_partial(&d), 0);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1bO", 0, &seen);
	wpe_keydec_expire(&d, WPE_KEYDEC_SEQUENCE_MS);
	drain(&d, &seen);
	expect_one("esc O alone", &seen, WPE_KEYDEC_KEY, wpe_alt_key_code('O'));

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[\r", 0, &seen);
	expect_one("esc [ then Enter: the Enter", &seen, WPE_KEYDEC_KEY, '\r');

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b\x1b[", 0, &seen);
	wpe_keydec_expire(&d, WPE_KEYDEC_SEQUENCE_MS);
	drain(&d, &seen);
	chk("esc esc [ alone: the Esc and the [", seen.n, 2);
	chk("the Esc", seen.key[0], ESC);
	chk("the [", seen.key[1], '[');

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[", 0, &seen);
	wpe_keydec_feed(&d, CURSES_KEY, 1);
	drain(&d, &seen);
	expect_one("a key after esc [", &seen, WPE_KEYDEC_CURSES, CURSES_KEY);
	chk("it ended the wait", wpe_keydec_is_partial(&d), 0);
}

typedef struct {
	const char *name;
	const char *bytes;
	int first_split;        /* the first byte count at which a gap may fall: a
	                           deadline ends everything before it */
	WpeKeyDecKind kind;
	long sig;               /* what the one event carries, 0 to take it from the whole feed */
} Sequence;

#define NO_SPLIT 99

static const Sequence sequences[] = {
	{ "up",              "\x1b[A",              NO_SPLIT, WPE_KEYDEC_KEY,         0 },
	{ "ctrl-right",      "\x1b[1;5C",           3,        WPE_KEYDEC_KEY,         0 },
	{ "ctrl-f5",         "\x1b[15;5~",          3,        WPE_KEYDEC_KEY,         0 },
	{ "ss3 with params", "\x1bO1;5C",           3,        WPE_KEYDEC_KEY,         0 },
	{ "kitty report",    "\x1b[97;5u",          3,        WPE_KEYDEC_KEY,         0 },
	{ "mok report",      "\x1b[27;5;97~",       3,        WPE_KEYDEC_KEY,         0 },
	{ "paste begin",     "\x1b[200~",           3,        WPE_KEYDEC_PASTE_BEGIN, 0 },
	{ "paste end",       "\x1b[201~",           3,        WPE_KEYDEC_PASTE_END,   0 },
	{ "focus in",        "\x1b[I",              NO_SPLIT, WPE_KEYDEC_FOCUS_IN,    0 },
	{ "focus out",       "\x1b[O",              NO_SPLIT, WPE_KEYDEC_FOCUS_OUT,   0 },
	{ "kitty flags",     "\x1b[?1u",           3,        WPE_KEYDEC_REPLY, WPE_KEYDEC_REPLY_KITTY_FLAGS * SIG_REPLY_MUL + 1 },
	{ "mok level",       "\x1b[>4;2m",          3,        WPE_KEYDEC_REPLY, WPE_KEYDEC_REPLY_MOK_LEVEL * SIG_REPLY_MUL + 2 },
	{ "joins emoji",     "\x1b[?2027;1$y",      3,        WPE_KEYDEC_REPLY, WPE_KEYDEC_REPLY_JOINING * SIG_REPLY_MUL + 1 },
	{ "knows no joining", "\x1b[?2027;0$y",     3,        WPE_KEYDEC_REPLY, WPE_KEYDEC_REPLY_JOINING * SIG_REPLY_MUL },
	{ "mouse press",     "\x1b[<0;5;3M",       3,        WPE_KEYDEC_MOUSE,
	  'M' * SIG_FINAL_MUL + 0 * SIG_BUTTON_MUL + 5 * SIG_X_MUL + 3 },
	{ "mouse release",   "\x1b[<2;10;20m",     3,        WPE_KEYDEC_MOUSE,
	  'm' * SIG_FINAL_MUL + 2 * SIG_BUTTON_MUL + 10 * SIG_X_MUL + 20 },
	{ "rxvt alt up",     "\x1b\x1b[A",          NO_SPLIT, WPE_KEYDEC_KEY,         0 },
	{ "rxvt alt ctrl-right", "\x1b\x1b[1;5C",  4,        WPE_KEYDEC_KEY,         0 },
};

/* A sequence of the corpus whole, and cut by a gap at every byte from the one
 * that makes it more than an introducer: the same one event, whatever the gap,
 * because a sequence with a parameter byte is no key by itself. */
static void escape_every_split(void)
{
	WpeKeyDec d;
	Seen whole, cut;
	int i, k, n;
	char what[96];

	for (i = 0; i < (int)(sizeof sequences / sizeof sequences[0]); i++) {
		const Sequence *s = &sequences[i];

		n = (int)strlen(s->bytes);
		wpe_keydec_reset(&d, 1);
		memset(&whole, 0, sizeof whole);
		feed_at(&d, s->bytes, 0, &whole);
		snprintf(what, sizeof what, "%s whole", s->name);
		chk(what, whole.n, 1);
		if (whole.n != 1)
			continue;
		chk(what, whole.kind[0], s->kind);
		if (s->sig != 0) {
			chk(what, whole.sig[0], s->sig);
		} else if (s->kind == WPE_KEYDEC_KEY) {
			snprintf(what, sizeof what, "%s whole: a key", s->name);
			chk(what, whole.key[0] != 0, 1);
		}
		snprintf(what, sizeof what, "%s whole: nothing half arrived", s->name);
		chk(what, wpe_keydec_is_partial(&d), 0);
		for (k = s->first_split; k < n; k++) {
			char head[BYTES_MAX * 8], tail[BYTES_MAX * 8];

			memcpy(head, s->bytes, (size_t)k);
			head[k] = '\0';
			strcpy(tail, s->bytes + k);
			wpe_keydec_reset(&d, 1);
			memset(&cut, 0, sizeof cut);
			feed_at(&d, head, 0, &cut);
			snprintf(what, sizeof what, "%s cut at %d: no event yet", s->name, k);
			chk(what, cut.n, 0);
			snprintf(what, sizeof what, "%s cut at %d: no deadline", s->name, k);
			chk(what, wpe_keydec_deadline(&d), -1);
			feed_at(&d, tail, GAP_MS * (k + 1), &cut);
			snprintf(what, sizeof what, "%s cut at %d: one event", s->name, k);
			chk(what, cut.n, 1);
			if (cut.n == 1) {
				chk(what, cut.kind[0], whole.kind[0]);
				chk(what, cut.sig[0], whole.sig[0]);
			}
		}
	}
}

/* Esc Esc [ A is Alt-Up, not Esc then text: the Up with Alt added. */
static void rxvt_alt_up_is_alt_up(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b\x1b[A", 0, &seen);
	expect_one("esc esc [ A", &seen, WPE_KEYDEC_KEY, wpe_key_code(WPE_KEY_UP, WPE_MOD_ALT));
	chk("it differs from Up", seen.key[0] != wpe_key_code(WPE_KEY_UP, WPE_MOD_NONE), 1);
}

/* A mouse report between the bytes of a letter is the click, then the whole
 * letter; anything else after the Esc proves the letter broken. */
static void a_mouse_report_inside_a_letter_leaves_it_whole(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\xd1\x1b[<0;5;3M\x8f", 0, &seen);
	chk("a report inside a letter: two events", seen.n, 2);
	if (seen.n == 2) {
		chk("the click first", seen.kind[0], WPE_KEYDEC_MOUSE);
		chk("then the letter", seen.kind[1], WPE_KEYDEC_KEY);
		chk("whole", seen.key[1], 0x44f);
	}
	chk("nothing half arrived", wpe_keydec_is_partial(&d), 0);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\xe2\x82\x1b[<0;5;3M\x1b[<2;5;3m\xac", 0, &seen);
	chk("two reports inside a letter: three events", seen.n, 3);
	if (seen.n == 3) {
		chk("the first click", seen.kind[0], WPE_KEYDEC_MOUSE);
		chk("the release", seen.kind[1], WPE_KEYDEC_MOUSE);
		chk("the letter, whole", seen.key[2], 0x20ac);
	}

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\xd1\x1b[A\x8f", 0, &seen);
	chk("an arrow inside a letter: the letter is broken first", seen.n >= 2, 1);
	if (seen.n >= 2) {
		chk("one replacement", seen.key[0], REPL);
		chk("then the arrow", seen.kind[1], WPE_KEYDEC_KEY);
	}

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\xd1\x1b", 0, &seen);
	wpe_keydec_expire_now(&d);
	drain(&d, &seen);
	chk("a lone Esc inside a letter: the replacement, then Esc", seen.n, 2);
	if (seen.n == 2)
		chk("the replacement comes first", seen.key[0], REPL);
}

/* What is no key is no event, and what cannot continue a sequence is read on
 * its own: nothing of a dropped sequence is typed. */
static void a_sequence_that_is_no_key_gives_nothing(void)
{
	WpeKeyDec d;
	Seen seen;
	char longer[WPE_KEYDEC_TAIL_MAX * 2 + 8];
	size_t n;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[999z", 0, &seen);
	chk("an unbound sequence", seen.n, 0);
	chk("nothing half arrived", wpe_keydec_is_partial(&d), 0);

	feed_at(&d, "\x1b[1;\x01", 0, &seen);
	expect_one("a control byte drops it and is read alone", &seen, WPE_KEYDEC_KEY, 1);

	memset(&seen, 0, sizeof seen);
	longer[0] = '\x1b';
	longer[1] = '[';
	for (n = 2; n < sizeof longer - 2; n++)
		longer[n] = '1';
	longer[n++] = 'A';
	longer[n] = '\0';
	feed_at(&d, longer, 0, &seen);
	chk("a tail that does not fit is no key", seen.n, 0);
	chk("and ends", wpe_keydec_is_partial(&d), 0);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[<0;5x", 0, &seen);
	expect_one("a report with a bad byte: the byte alone", &seen, WPE_KEYDEC_KEY, 'x');
	chk("the report is not a click", seen.kind[0], WPE_KEYDEC_KEY);

	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[<0;5M", 0, &seen);
	chk("a report with two numbers is dropped", seen.n, 0);
}

/* An expired state gives its key once, and expire_now does what a passed
 * deadline does for a caller that has no timer. */
static void expire_now_gives_the_deadlines_key(void)
{
	WpeKeyDec d;
	Seen seen;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	wpe_keydec_expire_now(&d);
	drain(&d, &seen);
	chk("nothing to give up", seen.n, 0);
	feed_at(&d, "\x1b", 0, &seen);
	wpe_keydec_expire_now(&d);
	drain(&d, &seen);
	expect_one("expire now", &seen, WPE_KEYDEC_KEY, ESC);
	wpe_keydec_expire_now(&d);
	drain(&d, &seen);
	chk("and only once", seen.n, 1);
	chk("the ring held", wpe_keydec_failed(&d), 0);
}

/* A put-back event is taken first. */
static void a_put_back_is_taken_first(void)
{
	WpeKeyDec d;
	WpeKeyDecEvent ev, got;

	wpe_keydec_reset(&d, 1);
	wpe_keydec_feed(&d, 'a', 0);
	wpe_keydec_take(&d, &ev);
	wpe_keydec_feed(&d, 'b', 0);
	wpe_keydec_put_back(&d, &ev);
	wpe_keydec_take(&d, &got);
	chk("put back first", got.key, 'a');
	wpe_keydec_take(&d, &got);
	chk("then the next", got.key, 'b');
	chk("the ring held", wpe_keydec_failed(&d), 0);
}

/* @scenario SC-term-key-reader-09
 *
 * The most one feed makes: Esc Esc [ is rxvt's start of a sequence, and a
 * byte that arrives after its deadline is read as the deadline's keys (Esc and
 * the text '[') and then as itself.  With a key put back ahead of them the
 * ring holds four, and a fifth is the machine's own failure, never a silent
 * drop. */
static void the_ring_holds_what_one_feed_and_a_put_back_make(void)
{
	WpeKeyDec d;
	WpeKeyDecEvent ev;
	Seen seen;
	int i;
	static const int want[] = { 'a', ESC, '[', 'x' };

	wpe_keydec_reset(&d, 1);
	wpe_keydec_feed(&d, 'a', 0);
	wpe_keydec_take(&d, &ev);
	wpe_keydec_feed(&d, ESC, 0);
	wpe_keydec_feed(&d, ESC, 0);
	wpe_keydec_feed(&d, '[', 0);
	wpe_keydec_feed(&d, 'x', GAP_MS);
	wpe_keydec_put_back(&d, &ev);
	chk("four events fit", wpe_keydec_failed(&d), 0);
	memset(&seen, 0, sizeof seen);
	drain(&d, &seen);
	chk("all four were taken", seen.n, 4);
	for (i = 0; i < seen.n && i < 4; i++)
		chk("in the order they were made", seen.key[i], want[i]);
	chk("nothing is left", wpe_keydec_take(&d, &ev), 0);
	chk("the ring held", wpe_keydec_failed(&d), 0);

	wpe_keydec_reset(&d, 1);
	wpe_keydec_feed(&d, 'a', 0);
	wpe_keydec_take(&d, &ev);
	wpe_keydec_feed(&d, ESC, 0);
	wpe_keydec_feed(&d, ESC, 0);
	wpe_keydec_feed(&d, '[', 0);
	wpe_keydec_feed(&d, 'x', GAP_MS);
	for (i = 0; i < WPE_KEYDEC_RING; i++)
		wpe_keydec_put_back(&d, &ev);
	chk("an event past the ring fails the machine", wpe_keydec_failed(&d), 1);
}

/* A reader that comes late (a long work looks at the keys between two rows)
 * finds the bytes of an arrow key together: they were waiting, so the half
 * key is not given up for the time that passed. */
static void a_byte_that_was_waiting_joins_the_half_key(void)
{
	WpeKeyDec d;
	Seen whole, split;
	const char *rest;

	wpe_keydec_reset(&d, 1);
	memset(&whole, 0, sizeof whole);
	feed_at(&d, "\x1b[A", 0, &whole);
	expect_one("the arrow key fed at once", &whole, whole.kind[0], whole.sig[0]);
	chk("it is no Esc", whole.key[0] != ESC, 1);

	wpe_keydec_reset(&d, 1);
	memset(&split, 0, sizeof split);
	feed_at(&d, "\x1b", 0, &split);
	for (rest = "[A"; *rest != '\0'; rest++) {
		wpe_keydec_feed_waiting(&d, (unsigned char)*rest, GAP_MS);
		drain(&d, &split);
	}
	chk("waiting bytes after the deadline: one key", split.n, 1);
	chk("the same arrow key", split.key[0], whole.key[0]);

	wpe_keydec_reset(&d, 1);
	memset(&split, 0, sizeof split);
	feed_at(&d, "\x1b", 0, &split);
	feed_at(&d, "[A", GAP_MS, &split);
	chk("bytes that really came late are an Esc and text", split.key[0], ESC);
}

/* Feed the text mode a string, one byte a feed, and give what it made. */
static void literal_feed(WpeKeyDec *d, const char *bytes, int n, Seen *seen)
{
	int i;

	memset(seen, 0, sizeof *seen);
	for (i = 0; i < n; i++) {
		wpe_keydec_feed(d, (unsigned char)bytes[i], 0L);
		drain(d, seen);
	}
}

/* In text mode a paste's bytes are keys of their own number, whatever they
 * would spell outside it, and only the end mark is an event, however its bytes
 * are cut: a Ctrl-U, the Up arrow, a function key, an Alt chord and a mouse
 * report are text; a NUL is left out; an Esc just before the end mark is text. */
static void text_mode_makes_a_key_of_every_byte_and_ends_at_the_mark(void)
{
	static const char *const texts[] = {
		"a\x15" "b", "a\x1b[Ab", "a\x1bOPb", "a\x1b[11~b", "a\x1b" "xb",
		"a\x1b[<0;5Mb", "a\x0b\x18" "b"
	};
	WpeKeyDec d;
	Seen seen;
	int t, i, cut;

	for (t = 0; t < (int)(sizeof texts / sizeof texts[0]); t++) {
		int n = (int)strlen(texts[t]);

		wpe_keydec_reset(&d, 1);
		wpe_keydec_set_literal(&d, 1);
		literal_feed(&d, texts[t], n, &seen);
		chk("text mode: no event is held back", seen.n, n - 0);
		for (i = 0; i < seen.n; i++) {
			chk("text mode: each is a key", seen.kind[i], WPE_KEYDEC_KEY);
			chk("text mode: of its own number", seen.key[i], (unsigned char)texts[t][i]);
			chk("text mode: made by no escape state", seen.decided[i], 0);
		}
	}
	for (cut = 0; cut < 6; cut++) {
		static const char mark[] = "\x1b[201~";

		wpe_keydec_reset(&d, 1);
		wpe_keydec_set_literal(&d, 1);
		literal_feed(&d, "ab", 2, &seen);
		chk("end mark: the letters before it are keys", seen.n, 2);
		literal_feed(&d, mark, cut, &seen);
		chk("end mark: a cut mark makes no event yet", seen.n, 0);
		chk("end mark: but the bytes are held", wpe_keydec_is_partial(&d), cut > 0);
		literal_feed(&d, mark + cut, 6 - cut, &seen);
		chk("end mark: whole, it is one event", seen.n, 1);
		chk("end mark: the paste's end", seen.kind[0], WPE_KEYDEC_PASTE_END);
	}
	wpe_keydec_reset(&d, 1);
	wpe_keydec_set_literal(&d, 1);
	literal_feed(&d, "ab\x1b\x1b[201~", 9, &seen);
	chk("an Esc before the end mark: two letters, the Esc as text, the end", seen.n, 4);
	chk("... the Esc is a key of its own number", seen.key[2], ESC);
	chk("... the mark follows it", seen.kind[3], WPE_KEYDEC_PASTE_END);
	wpe_keydec_reset(&d, 1);
	wpe_keydec_set_literal(&d, 1);
	literal_feed(&d, "a\0b", 3, &seen);
	chk("a NUL is left out", seen.n, 2);
	chk("... and counted", wpe_keydec_dropped(&d, 0), 1);
	wpe_keydec_set_literal(&d, 0);
	literal_feed(&d, "\x1b[A", 3, &seen);
	chk("text mode off, the Up arrow is a key again", seen.n, 1);
	chk("... not one made of the bytes", seen.decided[0] != 0 || seen.kind[0] == WPE_KEYDEC_CURSES, 1);
}

/* Every prefix of the end mark, then a byte that does not go on with it: the
 * held bytes and that byte all come out, as keys, in order, and the ring never
 * overflows (a log's "ESC [ 2 0 ; 5 m" colour code is pasted text). */
static void a_cut_end_mark_followed_by_any_byte_comes_out_whole(void)
{
	static const char mark[] = "\x1b[201~";
	static const char after[] = "x;m0[2~";
	WpeKeyDec d;
	Seen seen;
	int k, a, i;

	for (k = 1; k < 6; k++) {
		for (a = 0; after[a] != '\0'; a++) {
			if (after[a] == mark[k])
				continue;
			wpe_keydec_reset(&d, 1);
			wpe_keydec_set_literal(&d, 1);
			memset(&seen, 0, sizeof seen);
			for (i = 0; i < k; i++) {
				wpe_keydec_feed(&d, (unsigned char)mark[i], 0L);
				drain(&d, &seen);
			}
			wpe_keydec_feed(&d, (unsigned char)after[a], 0L);
			drain(&d, &seen);
			chk("a cut end mark and a byte: the held bytes and the byte", seen.n, k + 1);
			chk("... none lost in the ring", wpe_keydec_failed(&d), 0);
			for (i = 0; i < k && i < seen.n; i++)
				chk("... the held byte, in order", seen.key[i], (unsigned char)mark[i]);
			chk("... then the byte that broke it", seen.key[k], (unsigned char)after[a]);
		}
	}
}

/* A slow line (ssh) puts tens or hundreds of milliseconds between the bytes of
 * one arrow key: Esc [ and Esc O wait WPE_KEYDEC_SEQUENCE_MS for the byte that
 * goes on, and the Esc alone only WPE_KEYDEC_ESC_MS. */
static void a_slow_line_makes_one_arrow_key(void)
{
	static const long gaps[] = { 40L, 200L, 249L };
	WpeKeyDec d;
	Seen seen;
	size_t i;
	int key_whole;

	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[C", 0, &seen);
	key_whole = seen.key[0];

	for (i = 0; i < sizeof gaps / sizeof gaps[0]; i++) {
		wpe_keydec_reset(&d, 1);
		memset(&seen, 0, sizeof seen);
		wpe_keydec_feed(&d, ESC, 0L);
		wpe_keydec_expire(&d, 0L + gaps[i] / 10);
		wpe_keydec_feed(&d, '[', 0L + gaps[i] / 10);
		wpe_keydec_expire(&d, gaps[i] / 10 + gaps[i]);
		wpe_keydec_feed(&d, 'C', gaps[i] / 10 + gaps[i]);
		drain(&d, &seen);
		chk("Esc, a gap, [, a gap, C is one key", seen.n, 1);
		chk("the same arrow", seen.key[0], key_whole);
	}
	/* Esc [ alone is what it was once the longer wait is over, not before */
	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b[", 0, &seen);
	wpe_keydec_expire(&d, WPE_KEYDEC_SEQUENCE_MS - 1);
	drain(&d, &seen);
	chk("Esc [ is still waited for before the quarter of a second", wpe_keydec_is_partial(&d), 1);
	/* an Esc alone is as quick as it was */
	wpe_keydec_reset(&d, 1);
	memset(&seen, 0, sizeof seen);
	feed_at(&d, "\x1b", 0, &seen);
	chk("a lone Esc keeps its short wait", wpe_keydec_deadline(&d), WPE_KEYDEC_ESC_MS);
	wpe_keydec_expire(&d, WPE_KEYDEC_ESC_MS);
	drain(&d, &seen);
	expect_one("a lone Esc after it", &seen, WPE_KEYDEC_KEY, ESC);
}

/* Give an Esc up by the clock, then feed @bytes @gap later; the Esc is not in
 * what is seen. */
static void after_a_given_up_esc(WpeKeyDec *d, const char *bytes, long gap, Seen *seen)
{
	wpe_keydec_reset(d, 1);
	memset(seen, 0, sizeof *seen);
	feed_at(d, "\x1b", 0, seen);
	wpe_keydec_expire(d, WPE_KEYDEC_ESC_MS);
	drain(d, seen);
	expect_one("the Esc was given up", seen, WPE_KEYDEC_KEY, ESC);
	memset(seen, 0, sizeof *seen);
	feed_at(d, bytes, WPE_KEYDEC_ESC_MS + gap, seen);
}

/* A slow line cuts a paste's start mark behind its Esc: the Esc is a key by
 * then, and the rest still opens the paste.  Anything that is not the whole
 * mark is the keys it is, in order, and nothing of it is lost. */
static void a_start_mark_cut_behind_its_esc_opens_the_paste(void)
{
	static const char *const typed[] = { "[", "[x", "[2x", "[200x", "[201~", "[D", "[[" };
	WpeKeyDec d;
	Seen seen;
	size_t i, k;

	after_a_given_up_esc(&d, "[200~", 1, &seen);
	chk("the late mark is one event", seen.n, 1);
	chk("... the start of a paste", seen.kind[0], WPE_KEYDEC_PASTE_BEGIN);
	after_a_given_up_esc(&d, "[200~", WPE_KEYDEC_SEQUENCE_MS, &seen);
	chk("after its time it is five typed keys", seen.n, 5);
	for (i = 0; i < sizeof typed / sizeof typed[0]; i++) {
		after_a_given_up_esc(&d, typed[i], 1, &seen);
		wpe_keydec_expire(&d, WPE_KEYDEC_ESC_MS + 1 + WPE_KEYDEC_SEQUENCE_MS);
		drain(&d, &seen);
		chk("typed behind an Esc: every key came", seen.n, (long)strlen(typed[i]));
		for (k = 0; k < strlen(typed[i]); k++)
			chk("typed behind an Esc: the key", seen.key[k], typed[i][k]);
		chk("typed behind an Esc: nothing is held", wpe_keydec_is_partial(&d), 0);
	}
	after_a_given_up_esc(&d, "x[200~", 1, &seen);
	chk("a key between them ends the wait", seen.n, 6);
	chk("the ring never overflowed", wpe_keydec_failed(&d), 0);
}

/* The bytes of a paste, whatever they are, come out of text mode one for one:
 * ten thousand random texts of the bytes that make escape sequences, fed one
 * byte at a time (cut at every byte), give back exactly the bytes put in, the
 * end mark being the one event; no key is lost to the ring. */
#define RANDOM_TEXTS 10000
#define RANDOM_LEN   40

static unsigned random_next(unsigned *state)
{
	*state = *state * 1103515245u + 12345u;
	return((*state >> 16) & 0x7fff);
}

static void random_pasted_bytes_come_out_one_for_one(void)
{
	static const char alphabet[] = "\x1b\x1b\x1b[[O2012;~~mAxy\x15\x7f\x0b\n 9<M";
	static const char mark[] = "\x1b[201~";
	unsigned state = 7u;
	int t, i, k, n;
	int want[RANDOM_LEN], got[RANDOM_LEN + 8], g;
	WpeKeyDec d;
	WpeKeyDecEvent ev;
	int bad = 0, failed = 0;

	for (t = 0; t < RANDOM_TEXTS; t++) {
		wpe_keydec_reset(&d, 1);
		wpe_keydec_set_literal(&d, 1);
		n = 0;
		g = 0;
		for (i = 0; i < RANDOM_LEN; i++) {
			int c = (unsigned char)alphabet[random_next(&state) % (sizeof alphabet - 1)];

			want[n++] = c;
			wpe_keydec_feed(&d, c, 0L);
			while (wpe_keydec_take(&d, &ev)) {
				if (ev.kind == WPE_KEYDEC_PASTE_END) {
					for (k = 0; k < 6; k++)
						got[g++] = (unsigned char)mark[k];
					wpe_keydec_set_literal(&d, 1);
				} else if (ev.kind == WPE_KEYDEC_KEY && g < RANDOM_LEN + 7) {
					got[g++] = ev.key;
				}
			}
		}
		wpe_keydec_set_literal(&d, 0);
		while (wpe_keydec_take(&d, &ev))
			if (ev.kind == WPE_KEYDEC_KEY && g < RANDOM_LEN + 7)
				got[g++] = ev.key;
		if (g != n)
			bad++;
		else
			for (i = 0; i < n; i++)
				if (got[i] != want[i])
					bad++;
		failed += wpe_keydec_failed(&d);
	}
	chk("random pasted texts: every byte came out, in order", bad, 0);
	chk("random pasted texts: the ring never overflowed", failed, 0);
}

int main(void)
{
	random_pasted_bytes_come_out_one_for_one();
	a_slow_line_makes_one_arrow_key();
	a_start_mark_cut_behind_its_esc_opens_the_paste();
	a_cut_end_mark_followed_by_any_byte_comes_out_whole();
	a_byte_that_was_waiting_joins_the_half_key();
	text_mode_makes_a_key_of_every_byte_and_ends_at_the_mark();
	the_ring_holds_what_one_feed_and_a_put_back_make();
	utf8_every_split();
	eight_bit_bytes_are_text_at_once();
	eight_bit_bytes_are_the_letters_of_their_set();
	a_partial_character_waits_for_its_bytes();
	a_curses_code_leaves_the_letter_whole();
	a_character_after_esc_is_a_chord_or_nothing();
	a_put_back_is_taken_first();
	curses_code_in_esc_is_handed_out();
	esc_is_told_by_what_follows();
	an_introducer_alone_is_what_it_was();
	escape_every_split();
	rxvt_alt_up_is_alt_up();
	a_mouse_report_inside_a_letter_leaves_it_whole();
	a_sequence_that_is_no_key_gives_nothing();
	expire_now_gives_the_deadlines_key();
	if (fails) {
		printf("%d failures\n", fails);
		return 1;
	}
	printf("test_keydec: ok\n");
	return 0;
}
