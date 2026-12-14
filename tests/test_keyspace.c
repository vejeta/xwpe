/* test_keyspace.c -- unit test for the key space (we_keycode.h).
 *
 * Links we_keymap.c and we_bindings.c only: no editor, no display library,
 * always runs.  Text and keys must never share a number: a character a user
 * types is inserted as that character, whatever its number, and no key table
 * row, chord or fold can turn one into a key.
 */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>

#include "../we_keymap.h"
#include "../we_bindings.h"
#include "../keys.h"
#include "../unixkeys.h"

/* The codes the partition test walks: everything below the key space, the
   key space itself and the band above it. */
#define CODE_WALK_END      (WPE_KEY_BASE + WPE_KEY_NUMBER_MAX + 0x100)
#define CODE_WALK_NEGATIVE (-3)
/* The text numbers the fold test walks: past every number a key once had. */
#define TEXT_WALK_END      0x3000
#define TEXT_FIRST_NON_ASCII 128
#define ALT_BYTE_MAX 256
#define UTF8_BUF 8
/* A few numbers no reader may turn into a character. */
#define CP_PAST_UNICODE    0x110000
#define CP_FOUR_BYTE_MAX   0x1FFFFF
#define CP_SURROGATE       0xD800
/* How many of the five classes a code is allowed to be in. */
#define CLASSES_PER_CODE   1

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static int is_none(int c)
{
	return c == 0;
}

/* How many of the classes none, pointer, control, text and key hold @c. */
static int classes_of(int c)
{
	return is_none(c) + wpe_code_is_pointer(c) + wpe_code_is_control(c) +
	       wpe_code_is_text(c) + wpe_code_is_key(c);
}

static void test_the_predicates_partition_every_code(void)
{
	int c, in_none_class;

	for (c = CODE_WALK_NEGATIVE; c < CODE_WALK_END; c++) {
		in_none_class = classes_of(c);
		/* A code that is in none of them is one no reader produces. */
		if (in_none_class > CLASSES_PER_CODE) {
			printf("FAIL: %d is in %d classes\n", c, in_none_class);
			fails++;
			return;
		}
	}
	chk("a letter is text", wpe_code_is_text(0x44f), 1);
	chk("a letter is no key", wpe_code_is_key(0x44f), 0);
	chk("space is text", wpe_code_is_text(' '), 1);
	chk("DEL is no text", wpe_code_is_text(127), 0);
	chk("DEL is a control", wpe_code_is_control(127), 1);
	chk("Esc is a control", wpe_code_is_control(27), 1);
	chk("a surrogate is no text", wpe_code_is_text(CP_SURROGATE), 0);
	chk("the last code point is text", wpe_code_is_text(WPE_TEXT_LAST), 1);
	chk("past Unicode is no text", wpe_code_is_text(CP_PAST_UNICODE), 0);
	chk("F1 is a key", wpe_code_is_key(F1), 1);
	chk("F1 is no text", wpe_code_is_text(F1), 0);
	chk("a click is a pointer", wpe_code_is_pointer(MBKEY), 1);
	chk("the band above Unicode is no key", wpe_code_is_key(CP_FOUR_BYTE_MAX), 0);
	chk("the band above Unicode is no text", wpe_code_is_text(CP_FOUR_BYTE_MAX), 0);
}

static void test_a_decoded_character_is_text_or_the_replacement(void)
{
	long cp;

	for (cp = WPE_TEXT_FIRST; cp <= TEXT_WALK_END; cp++) {
		int want = (cp == WPE_TEXT_DEL) ? WPE_TEXT_REPLACEMENT : (int)cp;

		if (wpe_text_code(cp) != want) {
			chk("wpe_text_code of a character", wpe_text_code(cp), want);
			return;
		}
	}
	chk("a control is replaced", wpe_text_code(0), WPE_TEXT_REPLACEMENT);
	chk("Esc smuggled in is replaced", wpe_text_code(WPE_ESC), WPE_TEXT_REPLACEMENT);
	chk("DEL is replaced", wpe_text_code(WPE_TEXT_DEL), WPE_TEXT_REPLACEMENT);
	chk("a surrogate is replaced", wpe_text_code(CP_SURROGATE), WPE_TEXT_REPLACEMENT);
	chk("past Unicode is replaced", wpe_text_code(CP_PAST_UNICODE), WPE_TEXT_REPLACEMENT);
	chk("a 4-byte maximum is replaced", wpe_text_code(CP_FOUR_BYTE_MAX), WPE_TEXT_REPLACEMENT);
	chk("a key is replaced", wpe_text_code(F1), WPE_TEXT_REPLACEMENT);
	chk("a negative is replaced", wpe_text_code(-1), WPE_TEXT_REPLACEMENT);
	chk("the last code point is kept", wpe_text_code(WPE_TEXT_LAST), WPE_TEXT_LAST);
}

static void test_the_key_number_is_the_documented_one(void)
{
	chk("F1 prints 314", wpe_key_number(F1), 314);
	chk("Shift-F1 prints 826", wpe_key_number(SF1), 826);
	chk("Alt-Shift-A prints 1024", wpe_key_number(WPE_ALT_SHIFT_FIRST), 1024);
	chk("a resize prints 2002", wpe_key_number(WPE_RESIZE), 2002);
	chk("Ctrl-D prints itself", wpe_key_number(CtrlD), CtrlD);
	chk("a letter prints itself", wpe_key_number(0x44f), 0x44f);
	chk("a click prints itself", wpe_key_number(MBKEY), MBKEY);
	chk("WPE_KEY(n) is n", wpe_key_number(WPE_KEY(WPE_KEY_NUMBER_MAX)), WPE_KEY_NUMBER_MAX);
}

/* True when @c is no letter beyond ASCII.  A table row may bind an ASCII
   letter (the letter after Ctrl-K), never a letter whose number a key once
   had. */
static int is_never_text(int c)
{
	return !(wpe_code_is_text(c) && c >= TEXT_FIRST_NON_ASCII);
}

static void test_no_table_row_is_text(void)
{
	size_t n, i;
	const WpeBinding *t = wpe_binding_table(&n);
	const WpeKeyRow *k;
	int c;

	for (i = 0; i < n; i++) {
		if (t[i].code <= 0)
			continue;       /* a click */
		if (!is_never_text(t[i].code) || !is_never_text(t[i].code_last)) {
			printf("FAIL: binding row %zu (%s) is text: %d..%d\n", i,
			       t[i].name ? t[i].name : "-", t[i].code, t[i].code_last);
			fails++;
		}
	}
	for (k = wpe_key_table; k->base != WPE_KEY_NONE; k++)
		if (!is_never_text(k->code) || k->code == 0) {
			printf("FAIL: key table row %d is text or empty: %d\n", (int)k->base, k->code);
			fails++;
		}
	for (c = 0; c < ALT_BYTE_MAX; c++)
		if (wpe_alt_key_code(c) != 0 && !is_never_text(wpe_alt_key_code(c))) {
			printf("FAIL: Alt chord %d is text\n", c);
			fails++;
		}
}

#define MODS_ALL 8u
#define CHORD_WALK_END 0x3000

static void test_a_chord_is_never_text(void)
{
	unsigned mods;
	int cp;

	for (mods = 1; mods < MODS_ALL; mods++) {
		if (!(mods & (WPE_MOD_CTRL | WPE_MOD_ALT)))
			continue;
		for (cp = WPE_TEXT_FIRST; cp < CHORD_WALK_END; cp++) {
			int code = wpe_key_code_char(cp, mods);

			if (code != 0 && wpe_code_is_text(code)) {
				printf("FAIL: chord %u + %d is text %d\n", mods, cp, code);
				fails++;
				return;
			}
		}
	}
	chk("a surrogate with no modifier is replaced",
	    wpe_key_code_char(CP_SURROGATE, WPE_MOD_NONE), WPE_TEXT_REPLACEMENT);
	chk("a surrogate with Shift is replaced",
	    wpe_key_code_char(CP_SURROGATE, WPE_MOD_SHIFT), WPE_TEXT_REPLACEMENT);
	chk("a letter with no modifier is itself",
	    wpe_key_code_char(0x44f, WPE_MOD_NONE), 0x44f);
}

/* Does fold_in leave the code alone in every style and context? */
static int fold_leaves_alone(int cp)
{
	int style, context, fixed;

	for (style = 0; style < WPE_STYLE_COUNT; style++)
		for (context = 0; context < WPE_CTX_COUNT; context++)
			for (fixed = 0; fixed <= 1; fixed++)
				if (wpe_binding_fold_in(cp, style, context, fixed) != cp)
					return 0;
	return 1;
}

static int action_is_none_everywhere(int cp)
{
	int style, context;

	for (style = 0; style < WPE_STYLE_COUNT; style++)
		for (context = 0; context < WPE_CTX_COUNT; context++)
			if (wpe_binding_action(cp, style, context) != WPE_ACT_NONE)
				return 0;
	return 1;
}

/* A reader cannot fold text as a key: for every character, which includes the
   number every key once had, the fold returns it unchanged and no context binds
   a non-ASCII one to an action. */
static void test_a_reader_cannot_fold_text_as_a_key(void)
{
	int cp, bad_fold = 0, bad_action = 0;

	for (cp = WPE_TEXT_FIRST; cp < TEXT_WALK_END; cp++) {
		if (cp == WPE_TEXT_DEL)
			continue;
		if (!fold_leaves_alone(cp) && !bad_fold++)
			printf("FAIL: the fold changes the text %d (U+%04X)\n", cp, cp);
		if (cp >= TEXT_FIRST_NON_ASCII && !action_is_none_everywhere(cp) &&
		    !bad_action++)
			printf("FAIL: the text %d (U+%04X) is bound to an action\n", cp, cp);
	}
	fails += bad_fold + bad_action;
}

/* Every constant of the key table folds as it did: the fold of a distinct Ctrl
   code is the legacy key, as the number moved and not the meaning. */
static void test_the_fold_still_folds_the_keys(void)
{
	chk("Ctrl-Shift-A folds to Ctrl-A",
	    wpe_binding_fold(WPE_CS_A, WPE_STYLE_BORLAND, WPE_CTX_EDIT), CtrlA);
	chk("Ctrl-[ folds to Esc",
	    wpe_binding_fold(WPE_CTRL_LBRACKET, WPE_STYLE_BORLAND, WPE_CTX_BOX), WPE_ESC);
	chk("Alt-Up folds to PgUp",
	    wpe_binding_fold(WPE_ALT_UP, WPE_STYLE_BORLAND, WPE_CTX_BOX), BUP);
	chk("the window switch is a window number",
	    wpe_binding_window_number(WPE_ALT_SHIFT_FIRST), 10);
	chk("Alt-9 is window 9", wpe_binding_window_number(Alt9), 9);
	chk("a letter is no window", wpe_binding_window_number(0x400), 0);
	chk("window 3's key", wpe_window_switch_code(3), Alt3);
	chk("window 10's key", wpe_window_switch_code(10), WPE_ALT_SHIFT_FIRST);
	chk("window 35's key", wpe_window_switch_code(35), WPE_ALT_SHIFT_LAST);
}

/* The colour dialogs' click codes are in the key space and overlap no key. */
static void test_the_colour_click_bands_hold_no_text(void)
{
	chk("the first cell is a key", wpe_code_is_key(WPE_COLOR_CELL_FIRST), 1);
	chk("the last cell is a key",
	    wpe_code_is_key(WPE_COLOR_CELL_FIRST + WPE_COLOR_CELL_COUNT - 1), 1);
	chk("the first entry is a key", wpe_code_is_key(WPE_COLOR_ENTRY_FIRST), 1);
	chk("the bands do not meet",
	    WPE_COLOR_CELL_FIRST + WPE_COLOR_CELL_COUNT <= WPE_COLOR_ENTRY_FIRST, 1);
	chk("a Cyrillic letter is no cell",
	    wpe_code_is_key(0x44f), 0);
}

/* The encoder is the boundary to bytes: a key, a number past Unicode and a
   surrogate come out as U+FFFD, never as invalid UTF-8. */
static void test_the_utf8_encoder_refuses_a_key(void)
{
	unsigned char b[UTF8_BUF];
	static const unsigned char repl[] = { 0xEF, 0xBF, 0xBD };
	static const int refused[] = {
		F1, WPE_KEY_BASE, CP_FOUR_BYTE_MAX, CP_PAST_UNICODE, CP_SURROGATE, -1
	};
	size_t i;

	for (i = 0; i < sizeof refused / sizeof refused[0]; i++) {
		memset(b, 0, sizeof b);
		chk("a refused code writes three bytes", wpe_codepoint_utf8(refused[i], b), 3);
		chk("a refused code writes U+FFFD", memcmp(b, repl, sizeof repl), 0);
	}
	chk("ASCII is one byte", wpe_codepoint_utf8('a', b), 1);
	chk("ASCII is itself", b[0], 'a');
	chk("a Cyrillic letter is two bytes", wpe_codepoint_utf8(0x44f, b), 2);
	chk("its lead byte", b[0], 0xD1);
	chk("its continuation byte", b[1], 0x8F);
	chk("a euro sign is three bytes", wpe_codepoint_utf8(0x20ac, b), 3);
	chk("the last code point is four bytes", wpe_codepoint_utf8(WPE_TEXT_LAST, b), 4);
	chk("a control is itself", wpe_codepoint_utf8(WPE_TAB, b), 1);
}

int main(void)
{
	test_the_predicates_partition_every_code();
	test_a_decoded_character_is_text_or_the_replacement();
	test_the_key_number_is_the_documented_one();
	test_no_table_row_is_text();
	test_a_chord_is_never_text();
	test_a_reader_cannot_fold_text_as_a_key();
	test_the_fold_still_folds_the_keys();
	test_the_colour_click_bands_hold_no_text();
	test_the_utf8_encoder_refuses_a_key();
	if (fails)
		printf("test_keyspace: %d FAILED\n", fails);
	else
		printf("test_keyspace: all passed\n");
	return fails ? 1 : 0;
}
