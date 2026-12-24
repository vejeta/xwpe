/* test_commands.c -- unit test for the palette's commands (we_commands.c).
 *
 * Links we_commands.c, we_menus.c and we_bindings.c only: no editor, no
 * display.  The menu table is built without its functions (WPE_MENU_TABLE_ONLY).
 *
 * It proves the fitness rules of the palette: every menu item a mode shows is
 * a command (but the help viewer's own rows), every name is unique, the key
 * shown beside a command is made of the key table's names for its action, and
 * the search ranks a whole word before scattered letters, matches each typed
 * word on its own and splits "file:line:col".
 */
#include <ctype.h>
#include <stdio.h>
#include "linebuf.h"
#include <string.h>

#include "../edit.h"
#include "../we_commands.h"

/* What the editor supplies to the table's file. */
char e_we_sw;
char *e_hlp_str[40];
char *e_msg[40];

/* The number parser's status row and option line, which a place never uses. */
void e_status_say(FENSTER *f, const char *text)
{
	(void)f;
	(void)text;
}

void e_status_say_until_key(FENSTER *f, const char *text)
{
	(void)f;
	(void)text;
}

void e_status_say_at_start(FENSTER *f, const char *text)
{
	(void)f;
	(void)text;
}

WpeNoticeKept wpe_paint_notice_keep(const char *text, int kind)
{
	(void)text;
	(void)kind;
	return WPE_NOTICE_KEPT;
}

int e_status_room(void)
{
	return 78;
}

int e_opt_ignored_line(char *buf, size_t n, int room)
{
	(void)n;
	(void)room;
	buf[0] = '\0';
	return E_OPT_IGNORED_NONE;
}

static int fails;

static void fail(const char *what, int a, int b)
{
	if (fails < 60)
		printf("FAIL: %s: %d, %d\n", what, a, b);
	fails++;
}

static void failstr(const char *what, const char *got, const char *want)
{
	if (fails < 60)
		printf("FAIL: %s: got '%s' want '%s'\n", what, got, want);
	fails++;
}

static const unsigned block_modes[] = {
	WPE_BLOCKS_ANCHOR, WPE_BLOCKS_WORDSTAR, WPE_BLOCKS_SELECTION
};

/* The facts of one combination of the table's five inputs. */
static WpeMenuFacts facts_of(int style, int blocks, int prog, int xwin)
{
	WpeMenuFacts f;

	f.style = style;
	f.blocks = (int)block_modes[blocks];
	f.prog = prog;
	f.xwin = xwin;
	f.assistant = 1;
	return f;
}

/* Every row a mode shows is a command, except the rows that only mean
 * something inside the help viewer, and no name is empty or used twice. */
static void test_every_menu_item_is_a_command(void)
{
	int style, blocks, prog, xwin;
	size_t nrows, i, j;
	const WpeMenuRow *rows = wpe_menu_rows(&nrows);
	static WpeCommand cmds[WPE_CMD_TABLE_SIZE];

	for (style = 0; style < WPE_STYLE_COUNT; style++)
	 for (blocks = 0; blocks < 3; blocks++)
	  for (prog = 0; prog < 2; prog++)
	   for (xwin = 0; xwin < 2; xwin++) {
		WpeMenuFacts facts = facts_of(style, blocks, prog, xwin);
		size_t shown = 0, unlisted = 0, n, from_menus = 0;

		for (i = 0; i < nrows; i++)
			if (wpe_menu_head_shown(&wpe_menu_heads(NULL)[rows[i].menu],
						wpe_menu_bar_composition(prog)) &&
			    wpe_menu_row_in_mode(&rows[i], &facts)) {
				shown++;
				if (!wpe_command_row_listed(&rows[i]))
					unlisted++;
			}
		n = wpe_commands_build(&facts, cmds, WPE_CMD_TABLE_SIZE, 0);
		for (i = 0; i < n; i++)
			if (!cmds[i].only)
				from_menus++;
		if (from_menus + unlisted != shown)
			fail("commands plus unlisted rows are the rows of the mode", (int)(from_menus + unlisted), (int)shown);
		for (i = 0; i < nrows; i++)
			if (wpe_menu_row_shown(&rows[i], &facts) && wpe_command_row_listed(&rows[i]) &&
			    wpe_menu_head_shown(&wpe_menu_heads(NULL)[rows[i].menu],
						wpe_menu_bar_composition(prog))) {
				size_t k;
				int found = 0;

				for (k = 0; k < n; k++)
					if (!cmds[k].only && cmds[k].row == i)
						found = 1;
				if (!found)
					failstr("a row the menu shows is a command", rows[i].stem, "");
			}
		for (i = 0; i < n; i++) {
			if (strstr(cmds[i].label, ": ") == NULL)
				failstr("a name is Menu: Item", cmds[i].label, "Menu: Item");
			for (j = i + 1; j < n; j++)
				if (strcmp(cmds[i].label, cmds[j].label) == 0)
					failstr("a name is used twice", cmds[i].label, "");
		}
	   }
}

/* The rows the palette leaves out are the help viewer's own. */
static void test_unlisted_rows_are_the_help_viewers(void)
{
	size_t nrows, i;
	const WpeMenuRow *rows = wpe_menu_rows(&nrows);
	int unlisted = 0;

	for (i = 0; i < nrows; i++)
		if (!wpe_command_row_listed(&rows[i])) {
			unlisted++;
			if (rows[i].menu != WPE_MENU_HELP)
				failstr("an unlisted row is in the Help menu", rows[i].stem, "");
		}
	if (unlisted != 4)
		fail("four help viewer rows are unlisted", unlisted, 4);
}

/* One key of the text is a name the table gives the action, or a prefix and
 * the letter of a row after it ("Ctrl-K B"). */
static int key_token_is_the_tables(const char *token, size_t len, int action, int style)
{
	static const char *const prefixes[] = { "Ctrl-K ", "Ctrl-O ", "Ctrl-G ", "Alt-Q ", "Alt-A " };
	size_t nb, i, p;
	const WpeBinding *t = wpe_binding_table(&nb);

	for (i = 0; i < nb; i++)
		if (t[i].action == action && (t[i].styles & WPE_STYLE_BIT(style)) &&
		    t[i].name != NULL && strlen(t[i].name) == len && strncmp(t[i].name, token, len) == 0)
			return 1;
	for (p = 0; p < sizeof prefixes / sizeof prefixes[0]; p++) {
		size_t pl = strlen(prefixes[p]);

		if (len == pl + 1 && strncmp(token, prefixes[p], pl) == 0)
			for (i = 0; i < nb; i++)
				if (t[i].action == action && (t[i].styles & WPE_STYLE_BIT(style)) &&
				    t[i].name == NULL && toupper(t[i].code) == toupper((unsigned char)token[pl]))
					return 1;
		/* a range of letters or digits after a prefix ("Ctrl-K 0..9") */
		if (len == pl + 4 && strncmp(token, prefixes[p], pl) == 0 &&
		    token[pl + 1] == '.' && token[pl + 2] == '.')
			for (i = 0; i < nb; i++)
				if (t[i].action == action && (t[i].styles & WPE_STYLE_BIT(style)) &&
				    t[i].name == NULL && t[i].code == token[pl] &&
				    t[i].code_last == token[pl + 3])
					return 1;
	}
	return 0;
}

/* The key text of a command is the key table's keys for its action and
 * nothing else: every key of the text, split at " / " or "/", is one. */
static int key_text_is_the_tables(const char *text, int action, int style)
{
	const char *p = text;

	while (*p != '\0') {
		size_t len = 0;

		/* a '/' after a '-' is part of a key's name (Ctrl-/), not a separator */
		while (p[len] != '\0' && !(p[len] == '/' && (len == 0 || p[len - 1] != '-')))
			len++;
		while (len > 0 && p[len - 1] == ' ')
			len--;
		if (!key_token_is_the_tables(p, len, action, style))
			return 0;
		p += len;
		while (*p == ' ' || *p == '/')
			p++;
	}
	return 1;
}

static void test_keys_are_the_tables(void)
{
	int style, prog;
	size_t i, n;
	static WpeCommand cmds[WPE_CMD_TABLE_SIZE];

	for (style = 0; style < WPE_STYLE_COUNT; style++)
	 for (prog = 0; prog < 2; prog++) {
		WpeMenuFacts facts = facts_of(style, 0, prog, 0);

		n = wpe_commands_build(&facts, cmds, WPE_CMD_TABLE_SIZE, 0);
		for (i = 0; i < n; i++) {
			char key[WPE_CMD_KEY_MAX];
			const WpeMenuRow *r = wpe_command_menu_row(&cmds[i]);

			wpe_command_key(&cmds[i], &facts, key, sizeof key);
			if (r->action == WPE_ACT_NONE) {
				if (key[0] != '\0')
					failstr("a command with no action has no key", cmds[i].label, key);
				continue;
			}
			if (key[0] != '\0' && !key_text_is_the_tables(key, r->action, style))
				failstr("a key shown is the table's", cmds[i].label, key);
		}
	 }
}

static const char *key_of(const char *label, int style, int prog)
{
	static char key[WPE_CMD_KEY_MAX];
	static WpeCommand cmds[WPE_CMD_TABLE_SIZE];
	WpeMenuFacts facts = facts_of(style, 0, prog, 0);
	size_t n = wpe_commands_build(&facts, cmds, WPE_CMD_TABLE_SIZE, 0), i;

	for (i = 0; i < n; i++)
		if (strcmp(cmds[i].label, label) == 0) {
			wpe_command_key(&cmds[i], &facts, key, sizeof key);
			return key;
		}
	return "(not a command)";
}

/* The new commands are there, with the Modern keys and none in Borland. */
static void test_the_palette_commands_and_their_keys(void)
{
	const char *k;

	k = key_of("Help: Command Palette", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "Ctrl-Shift-P") != 0)
		failstr("Command Palette in Modern", k, "Ctrl-Shift-P");
	k = key_of("File: Quick Open", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "Ctrl-P / Ctrl-E") != 0)
		failstr("Quick Open in Modern", k, "Ctrl-P / Ctrl-E");
	k = key_of("Help: Command Palette", WPE_STYLE_BORLAND, 1);
	if (k[0] != '\0')
		failstr("Command Palette in Borland has no key", k, "");
	k = key_of("Help: Show Key Codes", WPE_STYLE_MODERN, 0);
	if (k[0] != '\0')
		failstr("Show Key Codes has no key", k, "");
	k = key_of("Edit: Cut", WPE_STYLE_MODERN, 1);
	if (strstr(k, "Ctrl-X") == NULL)
		failstr("Edit Cut shows Ctrl-X in Modern", k, "Ctrl-X");
	k = key_of("Debug: Toggle Breakpoint", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "(not a command)") == 0)
		failstr("Debug commands are listed in the programming editor", k, "");
	k = key_of("Debug: Toggle Breakpoint", WPE_STYLE_MODERN, 0);
	if (strcmp(k, "(not a command)") != 0)
		failstr("Debug commands are hidden in the plain editor", k, "(not a command)");
}

/* The commands only the palette names are listed in every mode, once, with
 * the keys the style gives them; the one row a menu hides by key style and
 * block mode (Block > Mark Word) is listed by name in the Borland style with
 * anchor blocks too. */
static void test_the_palette_only_commands(void)
{
	static const char *const names[] = {
		"Edit: Toggle Comment", "Edit: Comment Lines", "Edit: Uncomment Lines",
		"Edit: Move Line Up", "Edit: Move Line Down", "Edit: Duplicate Line",
		"Edit: Duplicate Line Up", "Edit: Unindent", "Edit: Delete Line",
		"Edit: Delete to End of Line", "Edit: Delete Word Left", "Edit: Delete Word Right",
		"Edit: Cursor to Top of Window", "Edit: Cursor to Bottom of Window",
		"Edit: Help File Mark Button", "Edit: Help File Mark Highlight",
		"Edit: Help File Mark Header", "Edit: Help File Page End",
		"Edit: Help File Delete Marks", "Edit: Help File Check", "Edit: Set Marker",
		"Window: Previous",
		"Options: Keys: Modern", "Options: Keys: Borland", "Options: Blocks: Selection",
		"Options: Blocks: Anchor", "Options: Blocks: Wordstar", NULL
	};
	size_t nonly, i;
	int style, prog, w;
	const char *k;

	wpe_palette_only_rows(&nonly);
	for (w = 0; names[w] != NULL; w++)
		;
	if ((size_t)w != nonly)
		fail("every palette-only row is named in this test", (int)nonly, w);
	for (style = 0; style < WPE_STYLE_COUNT; style++)
	 for (prog = 0; prog < 2; prog++)
	  for (w = 0; names[w] != NULL; w++)
		if (strcmp(key_of(names[w], style, prog), "(not a command)") == 0)
			failstr("a palette-only command is listed", names[w], "");
	k = key_of("Edit: Toggle Comment", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "Ctrl-/ / Ctrl-_") != 0)
		failstr("Toggle Comment in Modern", k, "Ctrl-/ / Ctrl-_");
	k = key_of("Edit: Toggle Comment", WPE_STYLE_BORLAND, 1);
	if (k[0] != '\0')
		failstr("Toggle Comment in Borland has no key", k, "");
	k = key_of("Edit: Delete Line", WPE_STYLE_BORLAND, 1);
	if (strcmp(k, "Ctrl-Y") != 0)
		failstr("Delete Line in Borland", k, "Ctrl-Y");
	k = key_of("Edit: Delete Line", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "Ctrl-Shift-K") != 0)
		failstr("Delete Line in Modern", k, "Ctrl-Shift-K");
	k = key_of("Window: Previous", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "Ctrl-PgUp / Ctrl-Shift-Tab") != 0)
		failstr("Previous window in Modern", k, "Ctrl-PgUp / Ctrl-Shift-Tab");
	k = key_of("Edit: Set Marker", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "Ctrl-K 0..9") != 0)
		failstr("Set Marker in Modern", k, "Ctrl-K 0..9");
	k = key_of("Options: Keys: Modern", WPE_STYLE_MODERN, 1);
	if (k[0] != '\0')
		failstr("a switch has no key", k, "");
	/* Mark Word is a menu row hidden in the Borland style with anchor blocks */
	k = key_of("Block: Mark Word", WPE_STYLE_BORLAND, 1);
	if (strcmp(k, "(not a command)") == 0)
		failstr("Mark Word is listed by name in the Borland style", k, "");
	else if (k[0] != '\0')
		failstr("Mark Word has no key in the Borland style", k, "");
	k = key_of("Block: Mark Word", WPE_STYLE_MODERN, 1);
	if (strcmp(k, "Ctrl-D") != 0)
		failstr("Mark Word in Modern", k, "Ctrl-D");
	for (i = 0; i < nonly; i++)
		if (wpe_palette_only_rows(NULL)[i].menu == WPE_MENU_HELP)
			failstr("a palette-only command is not a Help row", wpe_palette_only_rows(NULL)[i].stem, "");
}

static void test_the_marker_names(void)
{
	if (wpe_palette_marker("m3") != 3 || wpe_palette_marker("M0") != 0 || wpe_palette_marker("m9") != 9)
		fail("m and a digit name a marker", wpe_palette_marker("m3"), 3);
	if (wpe_palette_marker("12") != -1 || wpe_palette_marker("m") != -1 ||
	    wpe_palette_marker("m10") != -1 || wpe_palette_marker("mx") != -1 ||
	    wpe_palette_marker("") != -1)
		fail("anything else is not a marker", wpe_palette_marker("m10"), -1);
}

/* The labels are the item's words, hot letters lowered. */
static void test_labels_read_as_words(void)
{
	static const char *want[] = {
		"File: Save All", "Block: Mark Whole", "Help: Function Index",
		"File: Shell", "Run: Matching Bracket", "System: About We", NULL
	};
	/* the table's own spelling of those items is what the menu draws; the
	   label is its words with hot letters lowered, so compare lowered */
	static WpeCommand cmds[WPE_CMD_TABLE_SIZE];
	WpeMenuFacts facts = facts_of(WPE_STYLE_BORLAND, 0, 1, 0);
	size_t n = wpe_commands_build(&facts, cmds, WPE_CMD_TABLE_SIZE, 0), i;
	int w;

	for (w = 0; want[w] != NULL; w++) {
		int found = 0;

		for (i = 0; i < n; i++) {
			const char *a = cmds[i].label, *b = want[w];

			while (*a && *b && ((*a | 0x20) == (*b | 0x20)))
				a++, b++;
			if (*a == '\0' && *b == '\0')
				found = 1;
		}
		if (!found)
			failstr("a command is named", want[w], "");
	}
}

static void test_search_ranks_whole_words_first(void)
{
	const char *texts[] = { "s-a-v-e", "save", "File: Save", "Edit: Paste" };
	size_t order[4], n;

	n = wpe_fuzzy_rank("save", texts, 4, order);
	if (n != 3)
		fail("save matches three", (int)n, 3);
	else if (order[0] != 1 || order[1] != 2 || order[2] != 0)
		fail("whole words come before scattered letters", (int)order[0], (int)order[2]);
	{
		const char *late[] = { "s-a-v-e", "a long folder name/save" };

		n = wpe_fuzzy_rank("save", late, 2, order);
		if (n != 2 || order[0] != 1)
			fail("a whole word far along still beats close scattered letters",
			     (int)order[0], 1);
	}
	n = wpe_fuzzy_rank("ed sa", texts, 4, order);
	if (n != 0)
		fail("ed sa matches nothing here", (int)n, 0);
	n = wpe_fuzzy_rank("fi sa", texts, 4, order);
	if (n != 1 || order[0] != 2)
		fail("each word matches on its own", (int)n, 1);
	n = wpe_fuzzy_rank("", texts, 4, order);
	if (n != 4 || order[0] != 0 || order[3] != 3)
		fail("an empty query keeps every candidate in order", (int)n, 4);
	n = wpe_fuzzy_rank("xyz", texts, 4, order);
	if (n != 0)
		fail("xyz matches nothing", (int)n, 0);
	n = wpe_fuzzy_rank("SAVE", texts, 4, order);
	if (n != 3)
		fail("case does not matter", (int)n, 3);
}

static void test_place_split(void)
{
	char path[64];
	int line, col;

	wpe_place_split("src/a.c", path, sizeof path, &line, &col);
	if (strcmp(path, "src/a.c") != 0 || line != 0 || col != 0)
		failstr("a plain name", path, "src/a.c");
	wpe_place_split("src/a.c:12", path, sizeof path, &line, &col);
	if (strcmp(path, "src/a.c") != 0 || line != 12 || col != 0)
		fail("a name and a line", line, 12);
	wpe_place_split("src/a.c:12:4", path, sizeof path, &line, &col);
	if (strcmp(path, "src/a.c") != 0 || line != 12 || col != 4)
		fail("a name, a line and a column", line * 100 + col, 1204);
	wpe_place_split("a:b", path, sizeof path, &line, &col);
	if (strcmp(path, "a:b") != 0 || line != 0)
		failstr("a colon that is no number stays in the name", path, "a:b");
	wpe_place_split("a.c:", path, sizeof path, &line, &col);
	if (strcmp(path, "a.c:") != 0)
		failstr("a trailing colon stays in the name", path, "a.c:");
	if (wpe_place_split("a.c:0:5", path, sizeof path, &line, &col) != WPE_PLACE_REFUSED ||
	    line != 0 || col != 0)
		fail("line 0 is refused", line, 0);
	if (wpe_place_split("a.c:2:0", path, sizeof path, &line, &col) != WPE_PLACE_REFUSED ||
	    line != 0 || col != 0)
		fail("column 0 is refused", col, 0);
	if (wpe_place_split("a.c:0", path, sizeof path, &line, &col) != WPE_PLACE_REFUSED)
		fail("a lone line 0 is refused", line, 0);
	if (wpe_place_split("a.c:99999999999", path, sizeof path, &line, &col) != WPE_PLACE_TOO_LARGE)
		fail("a line beyond an int is too large", line, 0);
	if (wpe_place_split("a.c:2147483648", path, sizeof path, &line, &col) != WPE_PLACE_TOO_LARGE)
		fail("a line one past INT_MAX is too large", line, 0);
	if (wpe_place_split("a.c:2147483647", path, sizeof path, &line, &col) != WPE_PLACE_FOUND ||
	    line != 2147483647)
		fail("INT_MAX is a line", line, 0);
	if (strcmp(path, "a.c") != 0)
		failstr("a refused place leaves the name", path, "a.c");
	if (wpe_place_split("a.c:12:4", path, sizeof path, &line, &col) != WPE_PLACE_FOUND)
		fail("a good place is found", line, 12);
}

static void test_modes(void)
{
	const char *rest;

	if (wpe_palette_mode("abc", &rest) != WPE_PALETTE_FILES || strcmp(rest, "abc") != 0)
		fail("no prefix is files", 0, 0);
	if (wpe_palette_mode(">sav", &rest) != WPE_PALETTE_COMMANDS || strcmp(rest, "sav") != 0)
		fail("> is commands", 0, 0);
	if (wpe_palette_mode(":12", &rest) != WPE_PALETTE_LINE || strcmp(rest, "12") != 0)
		fail(": is a line", 0, 0);
	if (wpe_palette_mode("#win", &rest) != WPE_PALETTE_WINDOWS || strcmp(rest, "win") != 0)
		fail("# is windows", 0, 0);
	if (wpe_palette_mode("@sym", &rest) != WPE_PALETTE_SYMBOLS || strcmp(rest, "sym") != 0)
		fail("@ is symbols", 0, 0);
	if (wpe_palette_mode("", &rest) != WPE_PALETTE_FILES)
		fail("an empty input is files", 0, 0);
}

int main(void)
{
	test_every_menu_item_is_a_command();
	test_unlisted_rows_are_the_help_viewers();
	test_keys_are_the_tables();
	test_the_palette_commands_and_their_keys();
	test_the_palette_only_commands();
	test_the_marker_names();
	test_labels_read_as_words();
	test_search_ranks_whole_words_first();
	test_place_split();
	test_modes();
	if (fails) {
		printf("test_commands: %d failures\n", fails);
		return 1;
	}
	printf("test_commands: ok\n");
	return 0;
}
