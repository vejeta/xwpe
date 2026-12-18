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

#define EVENTS_MAX      8
#define BYTES_MAX       8
#define CURSES_TOKEN    0x400199     /* a tagged code of curses, as we_term.c makes it */
#define FAR_FUTURE_MS   1000000L

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

/* What a feed made: kind and number of each event, oldest first. */
typedef struct {
	int n;
	WpeKeyDecKind kind[EVENTS_MAX];
	int key[EVENTS_MAX];
} Seen;

static void drain(WpeKeyDec *d, Seen *seen)
{
	WpeKeyDecEvent ev;

	while (wpe_keydec_take(d, &ev) && seen->n < EVENTS_MAX) {
		seen->kind[seen->n] = ev.kind;
		seen->key[seen->n] = ev.kind == WPE_KEYDEC_CURSES ? ev.curses : ev.key;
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
	wpe_keydec_feed_alt_lead(&d, ALT_TABLE_BYTE, 0);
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
	wpe_keydec_feed_alt_lead(&d, 0xd1, 0);
	chk("partial after an alt lead", wpe_keydec_is_partial(&d), 1);
	wpe_keydec_feed(&d, 0x8f, 0);
	drain(&d, &seen);
	chk("no chord for it, no event", seen.n, 0);
	wpe_keydec_feed_alt_lead(&d, 0xd1, 0);
	wpe_keydec_feed(&d, 0x51, 0);
	drain(&d, &seen);
	chk("broken: only the byte after it", seen.n, 1);
	chk("it is the Q", seen.key[0], 0x51);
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

int main(void)
{
	utf8_every_split();
	eight_bit_bytes_are_text_at_once();
	eight_bit_bytes_are_the_letters_of_their_set();
	a_partial_character_waits_for_its_bytes();
	a_curses_code_leaves_the_letter_whole();
	a_character_after_esc_is_a_chord_or_nothing();
	a_put_back_is_taken_first();
	if (fails) {
		printf("%d failures\n", fails);
		return 1;
	}
	printf("test_keydec: ok\n");
	return 0;
}
