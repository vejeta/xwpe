/* test_wlim.c -- unit test for the Wayland input method owner (we_wlim.c).
 * Links we_wlim.c and we_keymap.c on the real libxkbcommon; no compositor, no
 * display, no xkb-data: the keymap is a string in this file, the Compose file
 * is written in the test's own folder and named by XCOMPOSEFILE, and HOME and
 * XDG_CONFIG_HOME point into that folder so nothing of the user's is read.
 *
 * What the user would see go wrong if a rule broke: a dead key then a letter
 * types the plain letter on Wayland, a sequence that does not exist leaves a
 * stray accent or eats the next key, Shift between the accent and the letter
 * loses the accent, a half typed accent is glued onto a letter typed after
 * the keyboard came back, a long text from the Compose file overruns the
 * editor's buffer, or a locale with no Compose file gives no accents at all.
 *
 * The rows:
 *   dead_key_then_vowel            dead acute, e: nothing, then the accent
 *   compose_sequence_of_three      Compose, o, c: nothing, nothing, the sign
 *   cancelled_drops_both           dead acute, x, e: nothing, nothing, e
 *   modifier_does_not_cancel       dead acute, Shift, Shift+e: the capital
 *   reset_drops_half_sequence      dead acute, reset, e: e
 *   focus_out_drops_half_sequence  dead acute, focus out, e: e
 *   no_table_uses_own_table        no Compose file: the own table accents,
 *                                  a letter it does not combine with stays
 *   no_table_modifier_does_not_cancel  the same with Shift between
 *   two_character_line_returns_both  a Compose line of two characters
 *   text_too_long_types_nothing    a line longer than the buffer
 *   close_twice_and_lookup_after_close  close is safe, lookup still reads keys
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "linebuf.h"
#include "testdir.h"
#include "../we_wlim.h"

/* The keys of the test keymap, as xkb keycodes. */
#define KEY_ESC 9
#define KEY_E 26
#define KEY_S 39
#define KEY_O 32
#define KEY_SHIFT 50
#define KEY_C 54
#define KEY_X 53
#define KEY_DEAD_ACUTE 200
#define KEY_MULTI 202

/* How long a text the test's long Compose line makes, past the owner's buffer. */
#define LONG_TEXT_LENGTH 120

static const char *const KEYMAP_TEXT =
 "xkb_keymap {\n"
 " xkb_keycodes \"t\" {\n"
 "  minimum = 8; maximum = 255;\n"
 "  <ESC> = 9; <E> = 26; <O> = 32; <S> = 39; <LSH> = 50; <X> = 53; <C> = 54;\n"
 "  <DA> = 200; <MK> = 202;\n"
 " };\n"
 " xkb_types \"t\" {\n"
 "  type \"ONE_LEVEL\" { modifiers = none; map[None] = Level1; };\n"
 "  type \"TWO_LEVEL\" { modifiers = Shift; map[Shift] = Level2; "
 "level_name[Level1] = \"Base\"; level_name[Level2] = \"Shift\"; };\n"
 " };\n"
 " xkb_compat \"t\" { };\n"
 " xkb_symbols \"t\" {\n"
 "  key <ESC> { type = \"ONE_LEVEL\", [ Escape ] };\n"
 "  key <E> { type = \"TWO_LEVEL\", [ e, E ] };\n"
 "  key <O> { type = \"TWO_LEVEL\", [ o, O ] };\n"
 "  key <S> { type = \"TWO_LEVEL\", [ s, S ] };\n"
 "  key <X> { type = \"TWO_LEVEL\", [ x, X ] };\n"
 "  key <C> { type = \"TWO_LEVEL\", [ c, C ] };\n"
 "  key <DA> { type = \"ONE_LEVEL\", [ dead_acute ] };\n"
 "  key <MK> { type = \"ONE_LEVEL\", [ Multi_key ] };\n"
 "  key <LSH> { type = \"ONE_LEVEL\", symbols[Group1] = [ Shift_L ],\n"
 "              actions[Group1] = [ SetMods(modifiers = Shift) ] };\n"
 "  modifier_map Shift { <LSH> };\n"
 " };\n"
 "};\n";

static int fails;
static char dir[TEST_DIR_PATH_SIZE];
static char compose_path[TEST_DIR_PATH_SIZE];
static char empty_locale_dir[TEST_DIR_PATH_SIZE];
static struct xkb_context *ctx;
static struct xkb_keymap *keymap;
static struct xkb_state *state;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static void chk_str(const char *what, const char *got, const char *want)
{
	if (strcmp(got, want) != 0) {
		printf("FAIL: %s: got \"%s\" want \"%s\"\n", what, got, want);
		fails++;
	}
}

/* What one key press gave: the bytes (ended for the comparison), their
   count and the key symbol. */
typedef struct {
	char text[WPE_WL_IM_TEXT_MAX + 1];
	int count;
	xkb_keysym_t sym;
} Pressed;

/* The keyboard state as the compositor leaves it before a key arrives: a key
   is decoded when it is delivered, and its own effect on the modifiers comes
   with the event that follows it. */
static Pressed lookup(xkb_keycode_t code)
{
	Pressed p;

	memset(&p, 0, sizeof p);
	p.count = wpe_wl_im_lookup(state, code, p.text, WPE_WL_IM_TEXT_MAX,
				   &p.sym);
	if (p.count > 0 && p.count < (int)sizeof p.text)
		p.text[p.count] = '\0';
	return p;
}

/* A key pressed and let go. */
static Pressed press(xkb_keycode_t code)
{
	Pressed p = lookup(code);

	xkb_state_update_key(state, code, XKB_KEY_DOWN);
	xkb_state_update_key(state, code, XKB_KEY_UP);
	return p;
}

/* A modifier pressed and held, and let go. */
static Pressed hold(xkb_keycode_t code)
{
	Pressed p = lookup(code);

	xkb_state_update_key(state, code, XKB_KEY_DOWN);
	return p;
}

static void release(xkb_keycode_t code)
{
	xkb_state_update_key(state, code, XKB_KEY_UP);
}

static void put_file(const char *name, const char *text)
{
	if (test_put_mode(dir, name, text, 0600) != 0) {
		printf("FAIL: could not write %s\n", name);
		fails++;
	}
}

/* The Compose file of the rows: the accents the real table has, the sign, a
   line of two characters and a line longer than the owner's buffer. */
static void write_compose_file(void)
{
	char text[LONG_TEXT_LENGTH + 400];
	char longtext[LONG_TEXT_LENGTH + 1];

	memset(longtext, 'z', LONG_TEXT_LENGTH);
	longtext[LONG_TEXT_LENGTH] = '\0';
	snprintf(text, sizeof text,
		 "<dead_acute> <e> : \"\xc3\xa9\" eacute\n"
		 "<dead_acute> <E> : \"\xc3\x89\" Eacute\n"
		 "<Multi_key> <o> <c> : \"\xc2\xa9\" copyright\n"
		 "<Multi_key> <x> <x> : \"ab\"\n"
		 "<Multi_key> <c> <c> : \"%s\"\n", longtext);
	put_file("Compose", text);
	if (test_path_join(compose_path, sizeof compose_path, dir, "Compose") != 0)
		fails++;
}

/* A row's start: a fresh keyboard state and an owner opened the way a
   session opens it, with the Compose file or with none. */
static void begin(int with_table)
{
	wpe_wl_im_close();
	if (state)
		xkb_state_unref(state);
	state = xkb_state_new(keymap);
	if (with_table) {
		setenv("XCOMPOSEFILE", compose_path, 1);
	} else {
		unsetenv("XCOMPOSEFILE");
		setenv("XLOCALEDIR", empty_locale_dir, 1);
	}
	wpe_wl_im_open(ctx);
}

static void row_dead_key_then_vowel(void)
{
	Pressed p;

	begin(1);
	p = press(KEY_DEAD_ACUTE);
	chk("dead_key_then_vowel: the dead key types nothing", p.count, 0);
	chk("dead_key_then_vowel: the dead key has no symbol", (long)p.sym, 0);
	p = press(KEY_E);
	chk_str("dead_key_then_vowel: the accented letter", p.text, "\xc3\xa9");
	chk("dead_key_then_vowel: two bytes", p.count, 2);
}

static void row_compose_sequence_of_three(void)
{
	Pressed p;

	begin(1);
	p = press(KEY_MULTI);
	chk("compose_sequence_of_three: Compose key types nothing", p.count, 0);
	p = press(KEY_O);
	chk("compose_sequence_of_three: the middle key types nothing", p.count, 0);
	p = press(KEY_C);
	chk_str("compose_sequence_of_three: the sign", p.text, "\xc2\xa9");
}

static void row_cancelled_drops_both(void)
{
	Pressed p;

	begin(1);
	press(KEY_DEAD_ACUTE);
	p = press(KEY_X);
	chk("cancelled_drops_both: the key that does not match types nothing",
	    p.count, 0);
	chk("cancelled_drops_both: and gives no symbol", (long)p.sym, 0);
	p = press(KEY_E);
	chk_str("cancelled_drops_both: the next key is plain", p.text, "e");
}

static void row_modifier_does_not_cancel(void)
{
	Pressed p;

	begin(1);
	press(KEY_DEAD_ACUTE);
	p = hold(KEY_SHIFT);
	chk("modifier_does_not_cancel: Shift types nothing", p.count, 0);
	chk("modifier_does_not_cancel: Shift keeps its symbol",
	    (long)p.sym, XKB_KEY_Shift_L);
	p = press(KEY_E);
	release(KEY_SHIFT);
	chk_str("modifier_does_not_cancel: the capital with the accent", p.text,
		"\xc3\x89");
}

static void row_reset_drops_half_sequence(void)
{
	Pressed p;

	begin(1);
	press(KEY_DEAD_ACUTE);
	wpe_wl_im_reset("test");
	p = press(KEY_E);
	chk_str("reset_drops_half_sequence: the letter is plain", p.text, "e");
}

static void row_focus_out_drops_half_sequence(void)
{
	Pressed p;

	begin(1);
	press(KEY_DEAD_ACUTE);
	wpe_wl_im_focus_out();
	p = press(KEY_E);
	chk_str("focus_out_drops_half_sequence: the letter is plain", p.text, "e");
}

static void row_no_table_uses_own_table(void)
{
	Pressed p;

	begin(0);
	press(KEY_DEAD_ACUTE);
	p = press(KEY_E);
	chk_str("no_table_uses_own_table: the accented letter", p.text,
		"\xc3\xa9");
	chk("no_table_uses_own_table: its symbol", (long)p.sym, 0xe9);
	press(KEY_DEAD_ACUTE);
	p = press(KEY_X);
	chk_str("no_table_uses_own_table: a letter it does not combine with stays",
		p.text, "x");
}

static void row_no_table_modifier_does_not_cancel(void)
{
	Pressed p;

	begin(0);
	press(KEY_DEAD_ACUTE);
	hold(KEY_SHIFT);
	p = press(KEY_E);
	release(KEY_SHIFT);
	chk_str("no_table_modifier_does_not_cancel: the capital with the accent",
		p.text, "\xc3\x89");
}

static void row_two_character_line_returns_both(void)
{
	Pressed p;

	begin(1);
	press(KEY_MULTI);
	press(KEY_X);
	p = press(KEY_X);
	chk("two_character_line_returns_both: both characters", p.count, 2);
	chk_str("two_character_line_returns_both: the text", p.text, "ab");
}

static void row_text_too_long_types_nothing(void)
{
	Pressed p;

	begin(1);
	press(KEY_MULTI);
	press(KEY_C);
	p = press(KEY_C);
	chk("text_too_long_types_nothing: no text", p.count, 0);
	chk("text_too_long_types_nothing: no symbol", (long)p.sym, 0);
	p = press(KEY_E);
	chk_str("text_too_long_types_nothing: the next key is plain", p.text, "e");
}

static void row_close_twice_and_lookup_after_close(void)
{
	Pressed p;

	begin(1);
	press(KEY_DEAD_ACUTE);
	wpe_wl_im_close();
	wpe_wl_im_close();
	p = press(KEY_E);
	chk_str("close_twice_and_lookup_after_close: a plain key", p.text, "e");
}

/* The folders and files every row reads, all inside the test's own folder. */
static int make_scratch(void)
{
	char home[TEST_DIR_PATH_SIZE];
	char config[TEST_DIR_PATH_SIZE];

	if (test_dir_make(dir, sizeof dir, "wlim") != 0)
		return -1;
	if (test_mkdir_mode(dir, "home", 0700) != 0 ||
	    test_mkdir_mode(dir, "config", 0700) != 0 ||
	    test_mkdir_mode(dir, "locale", 0700) != 0)
		return -1;
	if (test_path_join(home, sizeof home, dir, "home") != 0 ||
	    test_path_join(config, sizeof config, dir, "config") != 0 ||
	    test_path_join(empty_locale_dir, sizeof empty_locale_dir, dir,
			   "locale") != 0)
		return -1;
	setenv("HOME", home, 1);
	setenv("XDG_CONFIG_HOME", config, 1);
	write_compose_file();
	return 0;
}

static int make_keymap(void)
{
	ctx = xkb_context_new(XKB_CONTEXT_NO_DEFAULT_INCLUDES);
	if (!ctx)
		return -1;
	keymap = xkb_keymap_new_from_string(ctx, KEYMAP_TEXT,
					    XKB_KEYMAP_FORMAT_TEXT_V1,
					    XKB_KEYMAP_COMPILE_NO_FLAGS);
	return keymap ? 0 : -1;
}

int main(void)
{
	if (make_scratch() != 0 || make_keymap() != 0) {
		printf("FAIL: test_wlim: setup\n");
		return 1;
	}
	row_dead_key_then_vowel();
	row_compose_sequence_of_three();
	row_cancelled_drops_both();
	row_modifier_does_not_cancel();
	row_reset_drops_half_sequence();
	row_focus_out_drops_half_sequence();
	row_no_table_uses_own_table();
	row_no_table_modifier_does_not_cancel();
	row_two_character_line_returns_both();
	row_text_too_long_types_nothing();
	row_close_twice_and_lookup_after_close();
	wpe_wl_im_close();
	if (state)
		xkb_state_unref(state);
	xkb_keymap_unref(keymap);
	xkb_context_unref(ctx);
	test_dir_remove_tree(dir);
	fails += test_dir_failures;
	if (fails) {
		printf("test_wlim: %d failure(s)\n", fails);
		return 1;
	}
	printf("test_wlim: ok\n");
	return 0;
}

/* The trace of the editor's paint owner is not linked here. */
void wpe_ui_trace(const char *fmt, ...)
{
	(void)fmt;
}
