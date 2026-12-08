#ifndef WE_COMMANDS_H
#define WE_COMMANDS_H

/* we_commands.h -- every command of the editor, by name, for the palette.

   The menus already name every command the editor has (we_menus.c).  The
   palette is those menus flattened and searchable: this module turns the
   menu rows into one list of "Menu: Item" names, finds the keys the current
   style shows beside each, and ranks a list of names against what the user
   typed.  It is plain C that links the menu and key tables only, so the
   fitness test (tests/test_commands.c) can check that no menu item is missing
   from the palette and that every key the palette shows is the key table's. */

#include <stddef.h>

#include "we_menus.h"

/** The longest name of a command, "Debug: Remove All watches" and the like. */
#define WPE_CMD_LABEL_MAX 64
/** The longest key text shown beside a command. */
#define WPE_CMD_KEY_MAX 48
/** More commands than the menus will ever hold. */
#define WPE_CMD_TABLE_SIZE 256

/** One command: its name and the row that runs it, a menu row or one only the
    palette names. */
typedef struct {
 char label[WPE_CMD_LABEL_MAX];  /* "File: Save", "Debug: Toggle breakpoint" */
 size_t row;                     /* its index in wpe_menu_rows(), or in
                                    wpe_palette_only_rows() when @only */
 int only;                       /* 1: no menu has it, the palette alone names it */
} WpeCommand;

/**
 * wpe_command_menu_row - The row that says what a command is and runs.
 * @c: a command from wpe_commands_build().
 */
const WpeMenuRow *wpe_command_menu_row(const WpeCommand *c);

/** What the palette's first typed character chooses to search. */
typedef enum {
 WPE_PALETTE_FILES = 0,   /* no prefix: the files under the current folder */
 WPE_PALETTE_COMMANDS,    /* '>' : the menus' commands */
 WPE_PALETTE_LINE,        /* ':' : a line number of the current file */
 WPE_PALETTE_WINDOWS,     /* '#' : the open windows */
 WPE_PALETTE_SYMBOLS      /* '@' : the symbols of the file (not built yet) */
} WpePaletteMode;

/**
 * wpe_command_row_listed - Does the palette list this menu row?
 * @r: a row of wpe_menu_rows().
 * Return: 0 for the rows that only mean something inside the help viewer
 * (Goto, Back, Next, Prev. of the Help menu); 1 for every other row.
 */
int wpe_command_row_listed(const WpeMenuRow *r);

/**
 * wpe_commands_build - The commands the menus offer to this editor.
 * @facts: the style, block mode, editor mode and display (as for the menus).
 * @out, @max: the destination.
 * @need_function: 1 to leave out a row that names no function (the editor
 *   cannot run it), 0 to keep it (the unit test and the generator).
 * Return: how many commands were written, in menu order.
 *
 * A command is listed when the menu would show it for @facts: its menu is in
 * the bar of this editor and its row is for this editor and display, so the
 * palette never offers what the menus hide (Debug in the plain editor).  A
 * row that is only hidden by the key style or the block mode (Block > MarK
 * Word in the Borland style with plain blocks) is listed all the same, and
 * so are the commands only the palette names (wpe_palette_only_rows()),
 * which come after the menus' own.
 */
size_t wpe_commands_build(const WpeMenuFacts *facts, WpeCommand *out, size_t max,
                          int need_function);

/**
 * wpe_command_key - The keys that run a command in the style in use.
 * @c: a command; @facts: the same facts it was built with.
 * @buf, @n: the destination, empty when the style binds no key to it.
 * Return: @buf.  The text is what the menu shows beside the item, spelled
 * the way the reference spells keys (Ctrl-F4, Alt-F2).
 */
const char *wpe_command_key(const WpeCommand *c, const WpeMenuFacts *facts,
                            char *buf, size_t n);

/**
 * wpe_palette_mode - Which list the typed text searches.
 * @input: what the user has typed so far.
 * @rest: out, @input without the one prefix character that chose the mode.
 * Return: a WPE_PALETTE_* mode.
 */
int wpe_palette_mode(const char *input, const char **rest);

/**
 * wpe_palette_marker - Is what follows ':' the name of a marker?
 * @rest: the text after the ':'.
 * Return: the marker's number 0 to 9 for "m3" (or "M3"), else -1, so ":m3"
 * jumps to marker 3 and ":12" goes to line 12.
 */
int wpe_palette_marker(const char *rest);

/**
 * wpe_fuzzy_cost - How far a text is from what the user typed.
 * @query: the typed words, separated by spaces; empty matches everything.
 * @text: a command's name or a file's path.
 * Return: -1 when some word of @query is not in @text even as scattered
 * letters; otherwise a cost, 0 the best.  Each word matches on its own
 * (Fresh's rule), and a word that is found whole, in a row, costs its place
 * in the text, always less than a word found as scattered letters, so
 * contiguous matches come first.  Case does not matter.
 */
int wpe_fuzzy_cost(const char *query, const char *text);

/**
 * wpe_fuzzy_rank - Put the texts that match in the order to show them.
 * @query: as for wpe_fuzzy_cost.
 * @texts, @n: the candidates.
 * @order: out, the indexes of the matches, best first and, for equal costs,
 *   in the candidates' own order; room for @n.
 * Return: how many matched.
 */
size_t wpe_fuzzy_rank(const char *query, const char *const *texts, size_t n,
                      size_t *order);

/**
 * wpe_place_split - Split "path:line:col" at the places a file name can hold.
 * @text: what was typed; @path, @n: out, the name without the place.
 * @line, @col: out, 0 when the text names no line or column.
 *
 * "src/a.c:12" opens at line 12 and "src/a.c:12:4" at line 12, column 4; a
 * name with a colon followed by something that is not a number is a name.
 * Return: WPE_PLACE_NONE (a plain name), WPE_PLACE_FOUND, WPE_PLACE_REFUSED
 * when a line or column is 0 ("a.c:0:5", "a.c:2:0"), or WPE_PLACE_TOO_LARGE
 * when one is too large for a line; then @line and @col are 0 and the caller
 * says so instead of opening the file.
 */
#define WPE_PLACE_NONE      0
#define WPE_PLACE_FOUND     1
#define WPE_PLACE_REFUSED   (-1)
#define WPE_PLACE_TOO_LARGE (-2)
int wpe_place_split(const char *text, char *path, size_t n, int *line, int *col);

#endif /* WE_COMMANDS_H */
