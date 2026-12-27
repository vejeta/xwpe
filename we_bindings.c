/* we_bindings.c                                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* The key bindings of both key styles, as data.  See we_bindings.h. */

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "keys.h"
#include "unixkeys.h"
#include "options.h"
#include "we_bindings.h"

#define BO WPE_STYLE_BIT(WPE_STYLE_BORLAND)
#define MO WPE_STYLE_BIT(WPE_STYLE_MODERN)
#define BOTH WPE_STYLES_BOTH
#define B WPE_ROW_BAR
#define M WPE_ROW_MENU
#define H WPE_ROW_HIDDEN
#define CT WPE_ROW_CTRL
#define NOS WPE_ROW_NO_SESSION
#define INS WPE_ROW_IN_SESSION

#define RANGE(act, lo, hi, st, ctx, fl, nm) \
 { WPE_ACT_##act, (lo), (hi), (st), (ctx), (fl), (nm), NULL }
#define KEY(act, code, st, ctx, fl, nm) RANGE(act, code, code, st, ctx, fl, nm)
/* A key with the words to give where a terminal keeps it from the editor. */
#define KEYF(act, code, st, ctx, fl, nm, fb) \
 { WPE_ACT_##act, (code), (code), (st), (ctx), (fl), (nm), (fb) }
#define LETTER(act, ch, ctx, fl) KEY(act, ch, BOTH, ctx, fl, NULL)
/* Ctrl-Shift-letter, a key of its own only under a keyboard protocol. */
#define CS(ch) (WPE_CS_FIRST + ((ch) - 'A'))
#define EXT WPE_ROW_EXTENDS
#define YIELDS WPE_ROW_YIELDS
/* The code of a cursor key with Shift held: the plain code plus
   WPE_KEY_SHIFT_OFFSET (we_keycode.h). */
#define SHIFTED(code) ((code) + WPE_KEY_SHIFT_OFFSET)
/* A cursor move and its Shift form, which also extends the selection. */
#define MOVE(act, code, st, nm, shifted_nm) \
 KEY(act, code, st, WPE_CTX_CURSOR, 0, nm), \
 KEY(act, SHIFTED(code), st, WPE_CTX_CURSOR, EXT, shifted_nm)

/* The rows are in the order the reference prints them, and within one action
   in the order a menu names the keys.  The order of the contexts is the order
   the editor consults them. */
static const WpeBinding wpe_bindings[] = {
 /* ---- WPE_CTX_WINDOW: any window ---- */
 RANGE(SWITCH_WINDOW, Alt1, Alt9, BOTH, WPE_CTX_WINDOW, 0, "Alt-1..9"),
 RANGE(SWITCH_WINDOW, WPE_ALT_SHIFT_FIRST, WPE_ALT_SHIFT_LAST, BOTH, WPE_CTX_WINDOW, 0, "Alt-Shift-A..Z"),
 KEY(HELP_EDITOR, F1, BOTH, WPE_CTX_WINDOW, B | M, "F1"),
 KEY(HELP_EDITOR, HELP, BOTH, WPE_CTX_WINDOW, 0, "Sun Help"),
 KEY(TOPIC_SEARCH, CF1, BOTH, WPE_CTX_WINDOW, M, "Ctrl-F1"),
 KEY(FUNCTION_INDEX, AF1, BOTH, WPE_CTX_WINDOW, M, "Alt-F1"),
 KEY(ESCAPE, WPE_ESC, BOTH, WPE_CTX_WINDOW, 0, "Esc"),
 KEY(MENU_BAR, F10, BO, WPE_CTX_WINDOW, 0, "F10"),
 KEYF(MENU_BAR, F10, MO, WPE_CTX_WINDOW, NOS, "F10", "Alt-letter opens a menu; Alt-Space"),
 KEY(MENU_BAR, AltBl, BOTH, WPE_CTX_WINDOW, 0, "Alt-Space"),
 KEY(LIST_WINDOWS, Alt0, BOTH, WPE_CTX_WINDOW, M, "Alt-0"),
 KEY(USER_SCREEN, AF5, BOTH, WPE_CTX_WINDOW, M, "Alt-F5"),
 KEYF(USER_SCREEN, WPE_CTRL_BACKQUOTE, MO, WPE_CTX_WINDOW, 0, "Ctrl-`", "Alt-F5"),
 /* the Modern style */
 KEY(SIZE_MOVE, AF2, MO, WPE_CTX_WINDOW, M, "Alt-F2"),
 KEY(FILE_MANAGER, CtrlO, MO, WPE_CTX_WINDOW, B | M, "Ctrl-O"),
 KEY(FILE_MANAGER, OPEN, MO, WPE_CTX_WINDOW, 0, "Sun Open"),
 KEY(CLOSE_WINDOW, CtrlW, MO, WPE_CTX_WINDOW, B | M, "Ctrl-W"),
 KEY(CLOSE_WINDOW, CF4, MO, WPE_CTX_WINDOW, M, "Ctrl-F4"),
 /* the palette: Ctrl-P is quick open (no prefix) and the one palette with its
    prefixes; Ctrl-Shift-P starts it on the commands where a protocol sends it */
 KEY(QUICK_OPEN, CtrlP, MO, WPE_CTX_WINDOW, B | M, "Ctrl-P"),
 KEY(QUICK_OPEN, CtrlE, MO, WPE_CTX_WINDOW, M, "Ctrl-E"),
 KEYF(PALETTE, CS('P'), MO, WPE_CTX_WINDOW, M, "Ctrl-Shift-P", "Ctrl-P, then >"),
 KEY(CASCADE, FRONT, MO, WPE_CTX_WINDOW, 0, "Sun Front"),
 KEY(NEXT_WINDOW, F6, MO, WPE_CTX_WINDOW, M, "F6"),
 KEY(NEXT_WINDOW, AltN, MO, WPE_CTX_WINDOW, M, "Alt-N"),
 KEYF(NEXT_WINDOW, WPE_CTRL_TAB, MO, WPE_CTX_WINDOW, 0, "Ctrl-Tab", "F6 or Alt-N"),
 KEY(NEXT_WINDOW, CBDO, MO, WPE_CTX_WINDOW, 0, "Ctrl-PgDn"),
 KEYF(PREV_WINDOW, CBUP, MO, WPE_CTX_WINDOW, 0, "Ctrl-PgUp", "Ctrl-P, then >previous window"),
 KEYF(PREV_WINDOW, WPE_CTRL_BTAB, MO, WPE_CTX_WINDOW, 0, "Ctrl-Shift-Tab", "Ctrl-PgUp"),
 KEY(QUIT, STOP, MO, WPE_CTX_WINDOW, 0, "Sun Stop"),
 KEY(QUIT, CtrlQ, MO, WPE_CTX_WINDOW, B | M, "Ctrl-Q"),
 KEY(QUIT, AltX, MO, WPE_CTX_WINDOW, M, "Alt-X"),
 KEYF(QUIT, AF4, MO, WPE_CTX_WINDOW, 0, "Alt-F4", "Ctrl-Q; the window manager keeps Alt-F4"),
 /* the Borland style */
 KEY(SIZE_MOVE, AF2, BO, WPE_CTX_WINDOW, M, "Alt-F2"),
 KEY(SIZE_MOVE, CF5, BO, WPE_CTX_WINDOW, 0, "Ctrl-F5"),
 KEY(FILE_MANAGER, F3, BO, WPE_CTX_WINDOW, B | M, "F3"),
 KEY(FILE_MANAGER, OPEN, BO, WPE_CTX_WINDOW, 0, "Sun Open"),
 KEY(FILE_MANAGER_FIRST, CF3, BO, WPE_CTX_WINDOW, 0, "Ctrl-F3"),
 KEY(CLOSE_WINDOW, CtrlW, BO, WPE_CTX_WINDOW, B | M, "Ctrl-W"),
 KEY(ZOOM, F5, BO, WPE_CTX_WINDOW, M, "F5"),
 KEY(ZOOM, FRONT, BO, WPE_CTX_WINDOW, 0, "Sun Front"),
 KEY(ZOOM, AltZ, BO, WPE_CTX_WINDOW, M, "Alt-Z"),
 KEY(NEXT_WINDOW, F6, BO, WPE_CTX_WINDOW, M, "F6"),
 KEY(NEXT_WINDOW, AltN, BO, WPE_CTX_WINDOW, M, "Alt-N"),
 KEY(QUIT, AltX, BO, WPE_CTX_WINDOW, B | M, "Alt-X"),
 KEY(QUIT, STOP, BO, WPE_CTX_WINDOW, 0, "Sun Stop"),

 /* ---- WPE_CTX_PROGRAM: programming modes ---- */
 KEY(RUN, CF5, MO, WPE_CTX_PROGRAM, M, "Ctrl-F5"),
 KEY(RUN, CF9, BOTH, WPE_CTX_PROGRAM, M, "Ctrl-F9"),
 KEY(RUN, AltU, BOTH, WPE_CTX_PROGRAM, M, "Alt-U"),
 KEY(LSP_PREFIX, AltQ, BOTH, WPE_CTX_PROGRAM, 0, "Alt-Q"),
 KEY(LSP_MENU, WPE_LSP_MENU, BOTH, WPE_CTX_PROGRAM, H, NULL),
 KEY(MAKE, F9, BO, WPE_CTX_PROGRAM, B | M, "F9"),
 KEY(MAKE, AltM, BO, WPE_CTX_PROGRAM, M, "Alt-M"),
 KEY(MAKE, AltM, MO, WPE_CTX_PROGRAM, B | M, "Alt-M"),
 KEYF(MAKE, CS('B'), MO, WPE_CTX_PROGRAM, 0, "Ctrl-Shift-B", "Alt-M"),
 KEY(COMPILE, AltC, BOTH, WPE_CTX_PROGRAM, M, "Alt-C"),
 KEY(COMPILE, AF9, BOTH, WPE_CTX_PROGRAM, 0, "Alt-F9"),
 KEY(INSTALL, AltL, BOTH, WPE_CTX_PROGRAM, M, "Alt-L"),
 KEY(EXEC_MAKE, AltK, BOTH, WPE_CTX_PROGRAM, M, "Alt-K"),
 KEY(AI_PREFIX, AltA, BOTH, WPE_CTX_PROGRAM, 0, "Alt-A"),
 KEY(AI_MENU, WPE_AI_MENU, BOTH, WPE_CTX_PROGRAM, H, NULL),
 KEY(NEXT_ERROR, F8, MO, WPE_CTX_PROGRAM, NOS | M, "F8"),
 KEY(NEXT_ERROR, AltT, BOTH, WPE_CTX_PROGRAM, M, "Alt-T"),
 KEY(NEXT_ERROR, AF8, BOTH, WPE_CTX_PROGRAM, 0, "Alt-F8"),
 KEY(PREV_ERROR, SF8, MO, WPE_CTX_PROGRAM, NOS | M, "Shift-F8"),
 KEY(PREV_ERROR, AltV, BOTH, WPE_CTX_PROGRAM, M, "Alt-V"),
 KEY(PREV_ERROR, AF7, BOTH, WPE_CTX_PROGRAM, 0, "Alt-F7"),
 KEY(DEBUG_PREFIX, CtrlG, BO, WPE_CTX_PROGRAM, 0, "Ctrl-G"),
 /* the language server on one key, in the Modern style (Alt-Q and a letter
    stays in both): a key the terminal keeps has its Alt-Q letter as fallback */
 KEYF(LSP_DEFINITION, F12, MO, WPE_CTX_PROGRAM, M, "F12", "Alt-Q d"),
 KEYF(LSP_REFERENCES, SF12, MO, WPE_CTX_PROGRAM, M, "Shift-F12", "Alt-Q r"),
 KEYF(LSP_RENAME, F2, MO, WPE_CTX_PROGRAM, M, "F2", "Alt-Q n"),
 KEYF(LSP_COMPLETE, WPE_CTRL_SPACE, MO, WPE_CTX_PROGRAM, M, "Ctrl-Space", "Alt-Q c"),
 KEYF(LSP_FORMAT, CS('I'), MO, WPE_CTX_PROGRAM, M, "Ctrl-Shift-I", "Alt-Q f"),
 KEYF(LSP_OUTLINE, CS('O'), MO, WPE_CTX_PROGRAM, M, "Ctrl-Shift-O", "Alt-Q o"),
 KEYF(LSP_WORKSPACE_SYMBOLS, CtrlT, MO, WPE_CTX_PROGRAM, M, "Ctrl-T", "Alt-Q w"),
 KEYF(LSP_SIGNATURE, WPE_CTRL_SHIFT_SPACE, MO, WPE_CTX_PROGRAM, M, "Ctrl-Shift-Space", "Alt-Q s"),
 KEYF(LSP_CODE_ACTIONS, WPE_CTRL_PERIOD, MO, WPE_CTX_PROGRAM, M, "Ctrl-.", "Alt-Q a"),
 KEYF(PROJECT_WINDOW, CtrlB, MO, WPE_CTX_PROGRAM, M, "Ctrl-B", "Window menu"),

 /* ---- WPE_CTX_DEBUG ---- */
 KEY(DEBUG_TRACE, F7, BO, WPE_CTX_DEBUG, B | M, "F7"),
 KEYF(DEBUG_TRACE, F11, MO, WPE_CTX_DEBUG, B | M, "F11", "F7"),
 KEY(DEBUG_TRACE, F7, MO, WPE_CTX_DEBUG, 0, "F7"),
 KEY(DEBUG_STEP, F8, BO, WPE_CTX_DEBUG, B | M, "F8"),
 KEYF(DEBUG_STEP, F10, MO, WPE_CTX_DEBUG, INS | B | M, "F10", "F8"),
 KEY(DEBUG_STEP, F8, MO, WPE_CTX_DEBUG, 0, "F8"),
 KEY(DEBUG_RUN, CF10, BO, WPE_CTX_DEBUG, B | M, "Ctrl-F10"),
 KEY(DEBUG_RUN, F5, MO, WPE_CTX_DEBUG, B | M, "F5"),
 KEY(DEBUG_QUIT, CF2, BO, WPE_CTX_DEBUG, B | M, "Ctrl-F2"),
 KEY(DEBUG_QUIT, SF5, MO, WPE_CTX_DEBUG, B | M, "Shift-F5"),
 KEY(DEBUG_QUIT, CF2, MO, WPE_CTX_DEBUG, 0, "Ctrl-F2"),
 KEY(DEBUG_PAUSE, CtrlBrk, BOTH, WPE_CTX_DEBUG, B | M, "Ctrl-Brk"),
 KEY(DEBUG_GOTO_CURSOR, F4, BO, WPE_CTX_DEBUG, B, "F4"),
 KEY(DEBUG_GOTO_CURSOR, CF10, MO, WPE_CTX_DEBUG, B | M, "Ctrl-F10"),
 KEY(DEBUG_GOTO_CURSOR, F4, MO, WPE_CTX_DEBUG, 0, "F4"),
 KEY(DEBUG_BREAKPOINT, CF8, BO, WPE_CTX_DEBUG, M, "Ctrl-F8"),
 KEY(DEBUG_BREAKPOINT, F9, MO, WPE_CTX_DEBUG, M, "F9"),
 KEY(DEBUG_WATCH, CF7, BOTH, WPE_CTX_DEBUG, B | M, "Ctrl-F7"),
 KEY(DEBUG_STACK, CF6, BOTH, WPE_CTX_DEBUG, M, "Ctrl-F6"),
 KEYF(DEBUG_FINISH, SF11, MO, WPE_CTX_DEBUG, M, "Shift-F11", "Debug menu"),

 /* ---- WPE_CTX_EDIT ---- */
 KEY(K_PREFIX, CtrlK, BOTH, WPE_CTX_EDIT, 0, "Ctrl-K"),
 KEY(O_PREFIX, CtrlO, BO, WPE_CTX_EDIT, 0, "Ctrl-O"),
 KEY(GOTO_LINE, AltG, BOTH, WPE_CTX_EDIT, M, "Alt-G"),
 KEY(GOTO_LINE, CtrlG, MO, WPE_CTX_EDIT, M, "Ctrl-G"),
 KEY(SHOW_CLIPBOARD, CF10, BOTH, WPE_CTX_EDIT, 0, "Ctrl-F10"),
 KEY(SHOW_CLIPBOARD, AltY, BOTH, WPE_CTX_EDIT, M, "Alt-Y"),
 KEY(BLOCK_DELETE, CtrlDel, BO, WPE_CTX_EDIT, M, "Ctrl-Del"),
 KEY(EDIT_UNDO, UNDO, BOTH, WPE_CTX_EDIT, 0, "Sun Undo"),
 KEY(EDIT_UNDO, AltBS, BO, WPE_CTX_EDIT, 0, "Alt-Backspace"),
 KEY(EDIT_UNDO, CtrlZ, MO, WPE_CTX_EDIT, M, "Ctrl-Z"),
 KEY(EDIT_UNDO, CtrlU, BOTH, WPE_CTX_EDIT, M, "Ctrl-U"),
 KEY(EDIT_REDO, AGAIN, BOTH, WPE_CTX_EDIT, 0, "Sun Again"),
 KEY(EDIT_REDO, SABS, BO, WPE_CTX_EDIT, 0, "Alt-Shift-Backspace"),
 KEY(EDIT_REDO, CtrlY, MO, WPE_CTX_EDIT, M, "Ctrl-Y"),
 KEYF(EDIT_REDO, CS('Z'), MO, WPE_CTX_EDIT, 0, "Ctrl-Shift-Z", "Ctrl-Y"),
 KEY(EDIT_REDO, CtrlR, BO, WPE_CTX_EDIT, M, "Ctrl-R"),
 KEY(EDIT_CUT, CUT, BOTH, WPE_CTX_EDIT, 0, "Sun Cut"),
 KEY(EDIT_CUT, ShiftDel, BOTH, WPE_CTX_EDIT, M, "Shift-Del"),
 KEY(EDIT_CUT, CtrlX, BOTH, WPE_CTX_EDIT, M, "Ctrl-X"),
 KEY(EDIT_PASTE, PASTE, BOTH, WPE_CTX_EDIT, 0, "Sun Paste"),
 KEY(EDIT_PASTE, ShiftEin, BOTH, WPE_CTX_EDIT, M, "Shift-Ins"),
 KEY(EDIT_PASTE, AltEin, BOTH, WPE_CTX_EDIT, 0, "Alt-Ins"),
 KEY(EDIT_PASTE, CtrlV, BOTH, WPE_CTX_EDIT, M, "Ctrl-V"),
 KEY(EDIT_COPY, COPY, BOTH, WPE_CTX_EDIT, 0, "Sun Copy"),
 KEY(EDIT_COPY, CtrlEin, BOTH, WPE_CTX_EDIT, M, "Ctrl-Ins"),
 KEY(EDIT_COPY, AltDel, BOTH, WPE_CTX_EDIT, 0, "Alt-Del"),
 KEY(EDIT_COPY, CtrlC, BOTH, WPE_CTX_EDIT, M, "Ctrl-C"),
 /* the Modern style */
 KEY(SAVE, CtrlS, MO, WPE_CTX_EDIT, B | M, "Ctrl-S"),
 KEY(FIND, FID, MO, WPE_CTX_EDIT, 0, "Sun Find"),
 KEY(FIND, CtrlF, MO, WPE_CTX_EDIT, B | M, "Ctrl-F"),
 KEY(FIND, F4, MO, WPE_CTX_EDIT, 0, "F4"),
 KEY(REPLACE, CtrlR, MO, WPE_CTX_EDIT, M, "Ctrl-R"),
 KEYF(REPLACE, WPE_CTRL_H, MO, WPE_CTX_EDIT, 0, "Ctrl-H", "Ctrl-R"),
 KEY(SEARCH_AGAIN, F3, MO, WPE_CTX_EDIT, B | M, "F3"),
 KEY(BLOCK_ALL, CtrlA, MO, WPE_CTX_EDIT, M, "Ctrl-A"),
 KEY(BLOCK_LINE, CtrlL, MO, WPE_CTX_EDIT, M, "Ctrl-L"),
 KEY(SELECT_WORD, CtrlD, MO, WPE_CTX_EDIT, M, "Ctrl-D"),
 KEY(NEW_FILE, CtrlN, MO, WPE_CTX_EDIT, M, "Ctrl-N"),
 KEYF(SAVE_AS, CS('S'), MO, WPE_CTX_EDIT, M, "Ctrl-Shift-S", "File menu (Alt-F A)"),
 KEY(SEARCH_PREVIOUS, SF3, MO, WPE_CTX_EDIT, M, "Shift-F3"),
 KEYF(GREP, CS('F'), MO, WPE_CTX_EDIT, M, "Ctrl-Shift-F", "File menu (Alt-F G)"),
 KEYF(BLOCK_INDENT, WPE_CTRL_RBRACKET, MO, WPE_CTX_EDIT, 0, "Ctrl-]", "Ctrl-K I"),
 KEYF(BLOCK_UNINDENT, WPE_CTRL_LBRACKET, MO, WPE_CTX_EDIT, 0, "Ctrl-[", "Ctrl-K U"),
 KEY(UNINDENT, WPE_BTAB, MO, WPE_CTX_EDIT, 0, "Shift-Tab"),
 /* the line commands: comment, move, duplicate.  A key a terminal keeps names
    the palette, where each is a command by name. */
 KEY(COMMENT_TOGGLE, WPE_CTRL_SLASH, MO, WPE_CTX_EDIT, 0, "Ctrl-/"),
 KEY(COMMENT_TOGGLE, WPE_CTRL_UNDERSCORE, MO, WPE_CTX_EDIT, 0, "Ctrl-_"),
 KEY(MOVE_LINE_UP, WPE_ALT_UP, MO, WPE_CTX_EDIT, YIELDS, "Alt-Up"),
 KEY(MOVE_LINE_DOWN, WPE_ALT_DOWN, MO, WPE_CTX_EDIT, YIELDS, "Alt-Down"),
 KEYF(DUPLICATE_LINE_UP, WPE_CSA_UP, MO, WPE_CTX_EDIT, 0, "Ctrl-Shift-Alt-Up",
      "Ctrl-P, then >duplicate line up"),
 KEYF(DUPLICATE_LINE, WPE_CSA_DOWN, MO, WPE_CTX_EDIT, 0, "Ctrl-Shift-Alt-Down",
      "Ctrl-P, then >duplicate line"),
 /* the Borland style */
 KEY(SAVE, F2, BO, WPE_CTX_EDIT, B | M, "F2"),
 KEY(FIND, FID, BO, WPE_CTX_EDIT, 0, "Sun Find"),
 KEY(FIND, F4, BO, WPE_CTX_EDIT, B | M, "F4"),
 KEY(REPLACE, AF4, BO, WPE_CTX_EDIT, M, "Alt-F4"),
 KEY(SEARCH_AGAIN, CtrlL, BO, WPE_CTX_EDIT, B | M, "Ctrl-L"),
 KEY(SEARCH_AGAIN, CF4, BO, WPE_CTX_EDIT, 0, "Ctrl-F4"),

 /* ---- WPE_CTX_PREFIX_K: the letter after Ctrl-K ---- */
 LETTER(BLOCK_GOTO_BEGIN, 'A', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_BEGIN, 'B', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_COPY, 'C', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_CASE, 'D', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_BEAUTIFY, 'F', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_HIDE, 'H', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_INDENT, 'I', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_END, 'K', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_LINE, 'L', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_READ, 'R', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_UNINDENT, 'U', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_MOVE, 'V', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_WRITE, 'W', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_ALL, 'X', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_DELETE, 'Y', WPE_CTX_PREFIX_K, M),
 LETTER(BLOCK_GOTO_END, 'Z', WPE_CTX_PREFIX_K, M),
 RANGE(MARKER_SET, '0', '9', BOTH, WPE_CTX_PREFIX_K, M, NULL),
 /* the Modern style's chords: Ctrl-K and a control letter.  The Borland style
    reads that control letter as the letter, so these rows are Modern's. */
 KEY(DELETE_TO_EOL, CtrlK, MO, WPE_CTX_PREFIX_K, 0, "Ctrl-K Ctrl-K"),
 KEY(CLOSE_ALL, CtrlW, MO, WPE_CTX_PREFIX_K, 0, "Ctrl-K Ctrl-W"),
 KEY(COMMENT_ADD, CtrlC, MO, WPE_CTX_PREFIX_K, 0, "Ctrl-K Ctrl-C"),
 KEY(COMMENT_REMOVE, CtrlU, MO, WPE_CTX_PREFIX_K, 0, "Ctrl-K Ctrl-U"),
 KEY(BLOCK_BEAUTIFY, CtrlF, MO, WPE_CTX_PREFIX_K, 0, "Ctrl-K Ctrl-F"),
 KEYF(LSP_HOVER, CtrlI, MO, WPE_CTX_PREFIX_K, 0, "Ctrl-K Ctrl-I", "Alt-Q h"),

 /* ---- WPE_CTX_PREFIX_O: the letter after Ctrl-O (Borland only: Ctrl-O opens a file in Modern) ---- */
#undef LETTER
#define LETTER(act, ch, ctx, fl) KEY(act, ch, BO, ctx, fl, NULL)
 LETTER(DELETE_TO_EOL, 'Y', WPE_CTX_PREFIX_O, M),
 LETTER(DELETE_WORD_LEFT, 'T', WPE_CTX_PREFIX_O, M),
 LETTER(FIND, 'F', WPE_CTX_PREFIX_O, M),
 LETTER(REPLACE, 'A', WPE_CTX_PREFIX_O, M),
 LETTER(SHOW_DEFINITION, 'S', WPE_CTX_PREFIX_O, M),
 LETTER(NEXT_DEFINITION, 'N', WPE_CTX_PREFIX_O, M),
 LETTER(MATCH_BRACKET, 'K', WPE_CTX_PREFIX_O, M),
 LETTER(BEAUTIFY, 'B', WPE_CTX_PREFIX_O, M),
 LETTER(HELP_MARK_BUTTON, 'U', WPE_CTX_PREFIX_O, M),
 LETTER(HELP_MARK_LINE, 'M', WPE_CTX_PREFIX_O, M),
 LETTER(HELP_MARK_HEADER, 'H', WPE_CTX_PREFIX_O, M),
 LETTER(HELP_MARK_END, 'E', WPE_CTX_PREFIX_O, M),
 LETTER(HELP_MARKS_DELETE, 'L', WPE_CTX_PREFIX_O, M),
 LETTER(HELP_CHECK, 'C', WPE_CTX_PREFIX_O, M),
 RANGE(MARKER_GOTO, '0', '9', BO, WPE_CTX_PREFIX_O, M, NULL),

 /* ---- WPE_CTX_PREFIX_DEBUG: the letter after Ctrl-G, lower case or control (Borland only:
        Ctrl-G is Go to line in Modern, and the Debug menu names every command) ---- */
 LETTER(DEBUG_BREAKPOINT, 'b', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_REMOVE_BREAKPOINTS, 'm', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_WATCH, 'w', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_EDIT_WATCH, 'e', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_DELETE_WATCH, 'd', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_REMOVE_ALL_WATCHES, 'a', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_STACK, 'k', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_GOTO_CURSOR, 'u', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_FINISH, 'f', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_TRACE, 't', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_STEP, 's', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_RUN, 'r', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_RUN, 'c', WPE_CTX_PREFIX_DEBUG, CT),
 LETTER(DEBUG_PAUSE, 'i', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_OUTPUT, 'p', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_OPTIONS, 'o', WPE_CTX_PREFIX_DEBUG, M | CT),
 LETTER(DEBUG_QUIT, 'q', WPE_CTX_PREFIX_DEBUG, M | CT),
#undef LETTER
#define LETTER(act, ch, ctx, fl) KEY(act, ch, BOTH, ctx, fl, NULL)

 /* ---- WPE_CTX_PREFIX_LSP: the letter after Alt-Q, lower case or control ---- */
 LETTER(LSP_DEFINITION, 'd', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_IMPLEMENTATION, 'i', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_TYPE_DEFINITION, 't', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_HOVER, 'h', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_COMPLETE, 'c', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_REFERENCES, 'r', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_CALLERS, 'b', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_CALLEES, 'g', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_SUPERTYPES, 'k', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_SUBTYPES, 'j', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_EXPAND_SELECTION, 'v', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_HIGHLIGHT, 'u', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_INLAY, 'y', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_SEMANTIC, 'm', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_CODELENS, 'l', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_SIGNATURE, 's', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_WORKSPACE_SYMBOLS, 'w', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_CODE_ACTIONS, 'a', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_FORMAT, 'f', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_RENAME, 'n', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_OUTLINE, 'o', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_DIAGNOSTICS, 'e', WPE_CTX_PREFIX_LSP, CT),
 LETTER(LSP_NEXT_PROBLEM, '.', WPE_CTX_PREFIX_LSP, 0),
 LETTER(LSP_PREV_PROBLEM, ',', WPE_CTX_PREFIX_LSP, 0),
 KEY(LSP_CANCEL, WPE_ESC, BOTH, WPE_CTX_PREFIX_LSP, 0, "Alt-Q Esc"),

 /* ---- WPE_CTX_PREFIX_AI: the letter after Alt-A, upper case ---- */
 LETTER(AI_ASK, 'A', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_EDIT, 'E', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_COMPLETE, 'C', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_PLAN, 'F', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_AGENT, 'G', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_FIX_BUILD, 'B', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_POLICY, 'Y', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_READ_FOLDERS, 'R', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_CONTAIN_INFO, 'I', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_NEW_SESSION, 'N', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_SETTINGS, 'S', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_KEEP_WAITING, 'W', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_RETRY_SHORTER, 'L', WPE_CTX_PREFIX_AI, M),
 LETTER(AI_OPEN_QUESTION, 'O', WPE_CTX_PREFIX_AI, M),

 /* ---- WPE_CTX_WATCHES: the Watches window ---- */
 KEY(DEBUG_WATCH, EINFG, BOTH, WPE_CTX_WATCHES, 0, "Ins"),
 KEY(DEBUG_DELETE_WATCH, ENTF, BOTH, WPE_CTX_WATCHES, 0, "Del"),

 /* ---- WPE_CTX_HELP: the Help viewer ---- */
 KEY(HELP_NEXT, AF8, BOTH, WPE_CTX_HELP, M, "Alt-F8"),
 KEY(HELP_NEXT, AltT, BOTH, WPE_CTX_HELP, M, "Alt-T"),
 KEY(HELP_PREV, AF7, BOTH, WPE_CTX_HELP, M, "Alt-F7"),
 KEY(HELP_PREV, AltV, BOTH, WPE_CTX_HELP, M, "Alt-V"),

 /* ---- WPE_CTX_LIST: the file manager's list windows ---- */
 KEY(CLOSE_LIST, AF3, BO, WPE_CTX_LIST, 0, "Alt-F3"),
 KEY(CLOSE_LIST, CF4, MO, WPE_CTX_LIST, 0, "Ctrl-F4"),

 /* ---- WPE_CTX_DIALOG_MOVE: a dialog's move mode ---- */
 KEY(SIZE_MOVE, AF2, BOTH, WPE_CTX_DIALOG_MOVE, 0, "Alt-F2"),

 /* ---- WPE_CTX_CURSOR: control letters that move the cursor or delete (Borland only:
        in Modern each of these letters is a VS Code command) ---- */
 KEY(CURSOR_UP, CtrlP, BO, WPE_CTX_CURSOR, 0, "Ctrl-P"),
 KEY(CURSOR_DOWN, CtrlN, BO, WPE_CTX_CURSOR, 0, "Ctrl-N"),
 KEY(CURSOR_LEFT, CtrlB, BO, WPE_CTX_CURSOR, 0, "Ctrl-B"),
 KEY(CURSOR_RIGHT, CtrlF, BO, WPE_CTX_CURSOR, 0, "Ctrl-F"),
 KEY(LINE_START, CtrlA, BO, WPE_CTX_CURSOR, 0, "Ctrl-A"),
 KEY(LINE_END, CtrlE, BO, WPE_CTX_CURSOR, 0, "Ctrl-E"),
 KEY(DELETE_WORD_RIGHT, CtrlT, BO, WPE_CTX_CURSOR, 0, "Ctrl-T"),
 KEY(DELETE_TO_EOL, CtrlZ, BO, WPE_CTX_CURSOR, 0, "Ctrl-Z"),
 KEY(DELETE_LINE, DGZ, BO, WPE_CTX_CURSOR, 0, "Ctrl-Y"),
 KEY(DELETE_CHAR, CtrlD, BO, WPE_CTX_CURSOR, 0, "Ctrl-D"),
 /* the cursor block, and each move with Shift held, which extends the selection */
 MOVE(CURSOR_UP, CUP, BOTH, "Up", "Shift-Up"),
 MOVE(CURSOR_DOWN, CDO, BOTH, "Down", "Shift-Down"),
 MOVE(CURSOR_LEFT, CLE, BOTH, "Left", "Shift-Left"),
 MOVE(CURSOR_RIGHT, CRI, BOTH, "Right", "Shift-Right"),
 MOVE(WORD_LEFT, CCLE, BOTH, "Ctrl-Left", "Ctrl-Shift-Left"),
 MOVE(WORD_RIGHT, CCRI, BOTH, "Ctrl-Right", "Ctrl-Shift-Right"),
 MOVE(PAGE_DOWN, BDO, BOTH, "PgDn", "Shift-PgDn"),
 MOVE(PAGE_UP, BUP, BOTH, "PgUp", "Shift-PgUp"),
 /* Ctrl-PgDn and Ctrl-PgUp go to the end and the start of the text in the
    Borland style; the Modern style takes them for the next and previous
    window (VS Code), and has Ctrl-End and Ctrl-Home for the text's ends. */
 MOVE(FILE_END, CBDO, BO, "Ctrl-PgDn", "Ctrl-Shift-PgDn"),
 MOVE(FILE_START, CBUP, BO, "Ctrl-PgUp", "Ctrl-Shift-PgUp"),
 MOVE(LINE_START, POS1, BOTH, "Home", "Shift-Home"),
 MOVE(LINE_END, ENDE, BOTH, "End", "Shift-End"),
 KEY(INSERT_TOGGLE, EINFG, BOTH, WPE_CTX_CURSOR, 0, "Ins"),
 KEY(INSERT_TOGGLE, AltI, BOTH, WPE_CTX_CURSOR, 0, "Alt-I"),
 KEY(SPECIAL_CHAR_TOGGLE, AltJ, BOTH, WPE_CTX_CURSOR, 0, "Alt-J"),
 /* Ctrl-Home and Ctrl-End: the window's first and last row in the Borland
    style, the text's first and last in the Modern style (VS Code) */
 MOVE(WINDOW_TOP, CPS1, BO, "Ctrl-Home", "Ctrl-Shift-Home"),
 MOVE(WINDOW_BOTTOM, CEND, BO, "Ctrl-End", "Ctrl-Shift-End"),
 MOVE(FILE_START, CPS1, MO, "Ctrl-Home", "Ctrl-Shift-Home"),
 MOVE(FILE_END, CEND, MO, "Ctrl-End", "Ctrl-Shift-End"),
 /* the Modern style's deletes: a word to the right, a word to the left, the
    line (Borland has Ctrl-T, Ctrl-O T and Ctrl-Y for these) */
 KEY(DELETE_WORD_RIGHT, CtrlDel, MO, WPE_CTX_CURSOR, 0, "Ctrl-Del"),
 KEYF(DELETE_WORD_LEFT, WPE_CTRL_BACKSPACE, MO, WPE_CTX_CURSOR, 0, "Ctrl-Backspace",
      "Alt-Backspace"),
 KEY(DELETE_WORD_LEFT, AltBS, MO, WPE_CTX_CURSOR, 0, "Alt-Backspace"),
 KEYF(DELETE_LINE, CS('K'), MO, WPE_CTX_CURSOR, 0, "Ctrl-Shift-K", "Ctrl-L, then Ctrl-X"),

 /* ---- WPE_CTX_MOVE_MODE: Size/Move, the cursor keys move or resize the window ---- */
 KEY(MOVE_LEFT, CLE, BOTH, WPE_CTX_MOVE_MODE, 0, "Left"),
 KEY(MOVE_RIGHT, CRI, BOTH, WPE_CTX_MOVE_MODE, 0, "Right"),
 KEY(MOVE_UP, CUP, BOTH, WPE_CTX_MOVE_MODE, 0, "Up"),
 KEY(MOVE_DOWN, CDO, BOTH, WPE_CTX_MOVE_MODE, 0, "Down"),
 KEY(NARROW_WINDOW, SCLE, BOTH, WPE_CTX_MOVE_MODE, 0, "Shift-Left"),
 KEY(NARROW_WINDOW, CCLE, BOTH, WPE_CTX_MOVE_MODE, 0, "Ctrl-Left"),
 KEY(WIDEN_WINDOW, SCRI, BOTH, WPE_CTX_MOVE_MODE, 0, "Shift-Right"),
 KEY(WIDEN_WINDOW, CCRI, BOTH, WPE_CTX_MOVE_MODE, 0, "Ctrl-Right"),
 KEY(SHORTEN_WINDOW, SCUP, BOTH, WPE_CTX_MOVE_MODE, 0, "Shift-Up"),
 KEY(SHORTEN_WINDOW, BUP, BOTH, WPE_CTX_MOVE_MODE, 0, "PgUp"),
 KEY(LENGTHEN_WINDOW, SCDO, BOTH, WPE_CTX_MOVE_MODE, 0, "Shift-Down"),
 KEY(LENGTHEN_WINDOW, BDO, BOTH, WPE_CTX_MOVE_MODE, 0, "PgDn"),
 KEY(MOVE_ACCEPT, WPE_CR, BOTH, WPE_CTX_MOVE_MODE, 0, "Enter"),
 KEY(MOVE_CANCEL, WPE_ESC, BOTH, WPE_CTX_MOVE_MODE, 0, "Esc")
};

#undef BO
#undef MO
#undef BOTH
#undef B
#undef M
#undef H
#undef CT
#undef NOS
#undef INS
#undef EXT
#undef YIELDS
#undef SHIFTED
#undef MOVE
#undef KEY
#undef KEYF
#undef RANGE
#undef LETTER

#define WPE_BINDING_COUNT (sizeof(wpe_bindings) / sizeof(wpe_bindings[0]))

static const char *const wpe_action_names[WPE_ACT_COUNT] = {
#define WPE_ACT_NAME(id, name, text) name,
 WPE_ACTIONS(WPE_ACT_NAME)
#undef WPE_ACT_NAME
};

static const char *const wpe_action_texts[WPE_ACT_COUNT] = {
#define WPE_ACT_TEXT(id, name, text) text,
 WPE_ACTIONS(WPE_ACT_TEXT)
#undef WPE_ACT_TEXT
};

static const char *const wpe_context_names[WPE_CTX_COUNT] = {
 "Windows and menus",
 "Programming",
 "Debugger",
 "Editing",
 "After Ctrl-K",
 "After Ctrl-O",
 "After Ctrl-G",
 "After Alt-Q",
 "After Alt-A",
 "Watches window",
 "Help viewer",
 "File manager lists",
 "Dialog move",
 "Cursor keys",
 "Boxes",
 "Move mode"
};

static const char *const wpe_context_prefixes[WPE_CTX_COUNT] = {
 NULL, NULL, NULL, NULL, "Ctrl-K", "Ctrl-O", "Ctrl-G", "Alt-Q", "Alt-A",
 NULL, NULL, NULL, NULL, NULL, NULL, NULL
};

/** The control code of a lower-case letter: 'p' gives 16. */
static int wpe_control_of(int letter)
{
 return(letter - 'a' + 1);
}

static int (*wpe_session_probe)(void);

void wpe_binding_set_session_probe(int (*probe)(void))
{
 wpe_session_probe = probe;
}

/** Is a debugger session open?  Never, until the editor says how to ask. */
static int wpe_session_runs(void)
{
 return(wpe_session_probe != NULL && wpe_session_probe() != 0);
}

/** Does the state the row names (no session, a session) hold now? */
static int wpe_row_state_holds(const WpeBinding *row)
{
 if ((row->flags & WPE_ROW_NO_SESSION) && wpe_session_runs())
  return(0);
 if ((row->flags & WPE_ROW_IN_SESSION) && !wpe_session_runs())
  return(0);
 return(1);
}

/** Does the row bind @code in @style and @context? */
static int wpe_row_matches(const WpeBinding *row, int code, int style, int context)
{
 if (row->context != context || !(row->styles & WPE_STYLE_BIT(style)))
  return(0);
 if (!wpe_row_state_holds(row))
  return(0);
 if (code >= row->code && code <= row->code_last)
  return(1);
 if ((row->flags & WPE_ROW_CTRL) && code == wpe_control_of(row->code))
  return(1);
 return(0);
}

int wpe_binding_style(int edopt)
{
 return((edopt & ED_CUA_STYLE) ? WPE_STYLE_MODERN : WPE_STYLE_BORLAND);
}

static void (*wpe_trace_hook)(int code, int style, int context, int action);

void wpe_binding_set_trace(void (*hook)(int code, int style, int context, int action))
{
 wpe_trace_hook = hook;
}

/** Is the row one a window with fixed text must not bind? */
static int wpe_row_yields(const WpeBinding *row, int text_fixed)
{
 return(text_fixed && (row->flags & WPE_ROW_YIELDS));
}

/** The action the first row binding @code does, leaving out the rows a
    window with fixed text does not bind; the trace is not told. */
static WpeAction wpe_action_in(int code, int style, int context, int text_fixed)
{
 size_t i;

 for (i = 0; i < WPE_BINDING_COUNT; i++)
  if (wpe_row_matches(&wpe_bindings[i], code, style, context) &&
      !wpe_row_yields(&wpe_bindings[i], text_fixed))
   return((WpeAction)wpe_bindings[i].action);
 return(WPE_ACT_NONE);
}

WpeAction wpe_binding_action(int code, int style, int context)
{
 WpeAction action = wpe_action_in(code, style, context, 0);

 if (action != WPE_ACT_NONE && wpe_trace_hook)
  wpe_trace_hook(code, style, context, action);
 return(action);
}

int wpe_binding_extends_selection(int code, int style)
{
 size_t i;

 for (i = 0; i < WPE_BINDING_COUNT; i++)
  if ((wpe_bindings[i].flags & WPE_ROW_EXTENDS) &&
      wpe_row_matches(&wpe_bindings[i], code, style, WPE_CTX_CURSOR))
   return(1);
 return(0);
}

int wpe_binding_prefix_folds_control(int style)
{
 return(style == WPE_STYLE_BORLAND);
}

/* The action that starts each context of a second key: one for each WPE_CTX_PREFIX_*, which the unit test counts. */
static const struct { int context; WpeAction action; } wpe_prefixes[] = {
 { WPE_CTX_PREFIX_K, WPE_ACT_K_PREFIX }, { WPE_CTX_PREFIX_O, WPE_ACT_O_PREFIX },
 { WPE_CTX_PREFIX_DEBUG, WPE_ACT_DEBUG_PREFIX }, { WPE_CTX_PREFIX_LSP, WPE_ACT_LSP_PREFIX },
 { WPE_CTX_PREFIX_AI, WPE_ACT_AI_PREFIX }
};

/** wpe_binding_prefix - See we_bindings.h. */
WpeAction wpe_binding_prefix(int code, int style)
{
 size_t i, k;

 for (i = 0; i < WPE_BINDING_COUNT; i++) {
  const WpeBinding *row = &wpe_bindings[i];

  if (row->code != code || !(row->styles & WPE_STYLE_BIT(style))) continue;
  for (k = 0; k < sizeof wpe_prefixes / sizeof wpe_prefixes[0]; k++)
   if (row->action == wpe_prefixes[k].action) return(row->action);
 }
 return(WPE_ACT_NONE);
}

int wpe_binding_first_code(WpeAction action, int style, int context)
{
 size_t i;

 for (i = 0; i < WPE_BINDING_COUNT; i++) {
  const WpeBinding *row = &wpe_bindings[i];

  if (row->action == action && row->context == context &&
      (row->styles & WPE_STYLE_BIT(style)))
   return(row->code);
 }
 return(0);
}

/* The windows Alt-1 to Alt-9 reach are 1 to 9; Alt-Shift-A is window 10. */
#define WPE_WINDOW_LAST_DIGIT   9
#define WPE_WINDOW_FIRST_LETTER 10

int wpe_binding_window_number(int code)
{
 if (code >= Alt1 && code <= Alt9)
  return(code - Alt1 + 1);
 if (code >= WPE_ALT_SHIFT_FIRST && code <= WPE_ALT_SHIFT_LAST)
  return(code - WPE_ALT_SHIFT_FIRST + WPE_WINDOW_FIRST_LETTER);
 return(0);
}

int wpe_window_switch_code(int n)
{
 if (n <= WPE_WINDOW_LAST_DIGIT)
  return(Alt1 - 1 + n);
 return(WPE_ALT_SHIFT_FIRST - WPE_WINDOW_FIRST_LETTER + n);
}

/** The key a legacy terminal sends where a distinct Ctrl code was reported. */
static int wpe_legacy_key(int code)
{
 switch (code) {
 case WPE_CTRL_H:        return(CtrlH);
 case WPE_CTRL_I:        return(CtrlI);
 case WPE_CTRL_M:        return(CtrlM);
 case WPE_CTRL_LBRACKET: return(WPE_ESC);
 case WPE_CTRL_TAB:      return(WPE_TAB);   /* a legacy terminal sends Tab */
 case WPE_CTRL_BTAB:     return(WPE_BTAB);  /* and Shift-Tab's sequence for Ctrl-Shift-Tab */
 case WPE_CTRL_BACKSPACE: return(CtrlH);    /* a legacy terminal sends Backspace */
 case WPE_ALT_UP:        return(BUP);       /* the console always paged with them */
 case WPE_ALT_DOWN:      return(BDO);
 case WPE_CSA_UP:        /* no key before the Modern style gave them one */
 case WPE_CSA_DOWN:
 case WPE_CTRL_SPACE:            /* a legacy terminal sends NUL, which 1.6 dropped: no key */
 case WPE_CTRL_SHIFT_SPACE:
  return(0);
 default:                break;
 }
 if (code >= WPE_CS_FIRST && code <= WPE_CS_LAST)
  return(code - WPE_CS_FIRST + CtrlA);      /* Ctrl-Shift-letter: Ctrl-letter */
 return(code);
}

/** Does any of the @n contexts in @contexts bind @code? */
static int wpe_bound_in_any(int code, int style, const int *contexts, size_t n,
                            int text_fixed)
{
 size_t i;
 int bound = 0;

 for (i = 0; i < n && !bound; i++)
  bound = wpe_action_in(code, style, contexts[i], text_fixed) != WPE_ACT_NONE;
 return(bound);
}

/** Does any of the contexts an editor window reads bind @code? */
static int wpe_bound_in_editor(int code, int style, int text_fixed)
{
 static const int contexts[] = {
  WPE_CTX_WINDOW, WPE_CTX_PROGRAM, WPE_CTX_DEBUG, WPE_CTX_EDIT, WPE_CTX_CURSOR
 };

 return(wpe_bound_in_any(code, style, contexts,
                         sizeof(contexts) / sizeof(contexts[0]), text_fixed));
}

/** Does any of the contexts a list window reads bind @code?  A list holds no
    text, so the editing contexts (EDIT, CURSOR) are not among them. */
static int wpe_bound_in_list_window(int code, int style)
{
 static const int contexts[] = {
  WPE_CTX_WINDOW, WPE_CTX_PROGRAM, WPE_CTX_DEBUG, WPE_CTX_LIST
 };

 return(wpe_bound_in_any(code, style, contexts,
                         sizeof(contexts) / sizeof(contexts[0]), 0));
}

int wpe_binding_fold_in(int code, int style, int context, int text_fixed)
{
 int bound, legacy = wpe_legacy_key(code);

 /* Text, and every key a legacy terminal sends as itself: nothing to look up.
    Each character of a paste comes here. */
 if (legacy == code)
  return(code);
 if (context == WPE_CTX_EDIT) {
  bound = wpe_bound_in_editor(code, style, text_fixed);
 } else if (context == WPE_CTX_LIST) {
  bound = wpe_bound_in_list_window(code, style);
 } else {
  bound = wpe_action_in(code, style, context, 0) != WPE_ACT_NONE;
 }
 return(bound ? code : legacy);
}

int wpe_binding_fold(int code, int style, int context)
{
 return(wpe_binding_fold_in(code, style, context, 0));
}

/* ---- Which terminals deliver which key ----
   Filled from docs/chapters/keys-delivery.txt, measured on 2026-11-14 with a
   raw reader in each terminal.  "measured" says the bytes were seen,
   "documented" that the terminal could not be driven here and the entry is
   what its own documentation says. */

#define EMU(e) (1u << (e))
#define ALL_X_TERMS (EMU(WPE_EMU_XTERM) | EMU(WPE_EMU_VTE) | EMU(WPE_EMU_KONSOLE) | EMU(WPE_EMU_KITTY))

static const WpeDelivery wpe_deliveries[] = {
 /* a key of its own only under a protocol */
 { WPE_CS_FIRST, WPE_CS_LAST, WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_KONSOLE),
   "measured: Konsole keeps every Ctrl-Shift-letter for itself; others send it as Ctrl-letter without a protocol" },
 { CS('C'), CS('C'), WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_VTE) | EMU(WPE_EMU_KITTY),
   "documented: copy in GNOME Terminal and kitty" },
 { CS('V'), CS('V'), WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_VTE) | EMU(WPE_EMU_KITTY),
   "documented: paste in GNOME Terminal and kitty" },
 { CS('T'), CS('T'), WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_VTE) | EMU(WPE_EMU_KITTY),
   "documented: new tab" },
 { CS('W'), CS('W'), WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_VTE) | EMU(WPE_EMU_KITTY),
   "documented: close tab" },
 { CS('N'), CS('N'), WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_VTE) | EMU(WPE_EMU_KITTY),
   "documented: new window" },
 { CS('Q'), CS('Q'), WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_VTE) | EMU(WPE_EMU_KITTY),
   "documented: quit the terminal" },
 { CS('F'), CS('F'), WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_VTE),
   "documented: find in GNOME Terminal" },
 { WPE_CTRL_TAB, WPE_CTRL_TAB, WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_KONSOLE) | EMU(WPE_EMU_KITTY) | EMU(WPE_EMU_VTE),
   "measured in Konsole: next tab; documented in kitty and GNOME Terminal" },
 { WPE_CTRL_BTAB, WPE_CTRL_BTAB, WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_KONSOLE) | EMU(WPE_EMU_KITTY) | EMU(WPE_EMU_VTE),
   "documented: previous tab, as Ctrl-Tab is the next one" },
 { WPE_CTRL_BACKQUOTE, WPE_CTRL_BACKQUOTE, WPE_DELIVER_PROTOCOL, 0,
   "measured: a legacy terminal sends NUL for Ctrl-`, which the editor reads as Ctrl-Space, so only a protocol tells the two apart" },
 { WPE_CTRL_H, WPE_CTRL_H, WPE_DELIVER_PROTOCOL, 0,
   "measured: the legacy byte is 0x08, Backspace" },
 { WPE_CTRL_LBRACKET, WPE_CTRL_RBRACKET, WPE_DELIVER_PROTOCOL, 0,
   "measured: the legacy bytes are the escape byte for Ctrl-[ and 0x1d for Ctrl-], which the editor reads as nothing" },
 { WPE_CTRL_PERIOD, WPE_CTRL_PERIOD, WPE_DELIVER_PROTOCOL, 0,
   "measured: a legacy terminal sends a plain period, with no trace of Ctrl" },
 { WPE_CTRL_BACKSPACE, WPE_CTRL_BACKSPACE, WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_XTERM),
   "measured: xterm sends 0x08 for Ctrl-Backspace even under modifyOtherKeys; Konsole and kitty report it" },
 { WPE_CTRL_SHIFT_SPACE, WPE_CTRL_SHIFT_SPACE, WPE_DELIVER_PROTOCOL, EMU(WPE_EMU_KONSOLE),
   "measured: Konsole keeps Ctrl-Shift-Space for itself; a legacy terminal sends NUL, the same as Ctrl-Space" },
 /* a legacy byte or a plain CSI, but a terminal keeps it */
 { CBUP, CBDO, WPE_DELIVER_ALWAYS, EMU(WPE_EMU_VTE),
   "documented: GNOME Terminal and xfce4-terminal switch tabs with Ctrl-PgUp and Ctrl-PgDn" },
 { F1, F1, WPE_DELIVER_ALWAYS, EMU(WPE_EMU_VTE),
   "documented: GNOME Terminal's help" },
 { F10, F10, WPE_DELIVER_ALWAYS, EMU(WPE_EMU_VTE),
   "documented: GNOME Terminal's menu" },
 { F11, F11, WPE_DELIVER_ALWAYS, EMU(WPE_EMU_VTE),
   "documented: GNOME Terminal's full screen" },
 { Alt1, Alt9, WPE_DELIVER_ALWAYS, EMU(WPE_EMU_VTE),
   "documented: GNOME Terminal switches tabs with Alt-1 to Alt-9" },
 { AF4, AF4, WPE_DELIVER_ALWAYS, ALL_X_TERMS | EMU(WPE_EMU_CONSOLE),
   "documented: the window manager closes the window; the Linux console switches screens" },
 { CtrlB, CtrlB, WPE_DELIVER_ALWAYS, EMU(WPE_EMU_TMUX),
   "documented: tmux's prefix" },
 { CtrlS, CtrlS, WPE_DELIVER_ALWAYS, EMU(WPE_EMU_SCREEN),
   "measured: screen takes Ctrl-S as XOFF, flow control" }
};

#define WPE_DELIVERY_COUNT (sizeof(wpe_deliveries) / sizeof(wpe_deliveries[0]))

static const char *const wpe_emulator_names[WPE_EMU_COUNT] = {
 "xterm", "GNOME Terminal", "Konsole", "kitty", "tmux", "screen", "Linux console"
};

/* Measured: xterm answers modifyOtherKeys, Konsole and kitty answer the kitty
   protocol, GNOME Terminal (VTE), xfce4-terminal and screen answer neither, tmux
   passes the xterm form on with extended-keys on, the console has no protocol. */
static const unsigned wpe_emulator_proto[WPE_EMU_COUNT] = {
 WPE_PROTO_MODIFY_OTHER_KEYS, 0, WPE_PROTO_KITTY, WPE_PROTO_KITTY,
 WPE_PROTO_MODIFY_OTHER_KEYS, 0, 0
};

const WpeDelivery *wpe_key_delivery(size_t *n)
{
 *n = WPE_DELIVERY_COUNT;
 return(wpe_deliveries);
}

const char *wpe_emulator_name(int emu)
{
 return((emu >= 0 && emu < WPE_EMU_COUNT) ? wpe_emulator_names[emu] : "");
}

unsigned wpe_emulator_protocols(int emu)
{
 return((emu >= 0 && emu < WPE_EMU_COUNT) ? wpe_emulator_proto[emu] : 0);
}

int wpe_binding_key_class(int code)
{
 size_t i;

 for (i = 0; i < WPE_DELIVERY_COUNT; i++)
  if (code >= wpe_deliveries[i].code && code <= wpe_deliveries[i].code_last &&
      wpe_deliveries[i].klass == WPE_DELIVER_PROTOCOL)
   return(WPE_DELIVER_PROTOCOL);
 return(WPE_DELIVER_ALWAYS);
}

int wpe_key_reaches(int code, int emu)
{
 size_t i;
 int needs_protocol = wpe_binding_key_class(code) == WPE_DELIVER_PROTOCOL;

 if (emu < 0 || emu >= WPE_EMU_COUNT)
  return(0);
 for (i = 0; i < WPE_DELIVERY_COUNT; i++)
  if (code >= wpe_deliveries[i].code && code <= wpe_deliveries[i].code_last &&
      (wpe_deliveries[i].taken & EMU(emu)))
   return(0);
 if (needs_protocol && wpe_emulator_proto[emu] == 0)
  return(0);
 return(1);
}

const WpeBinding *wpe_binding_table(size_t *n)
{
 *n = WPE_BINDING_COUNT;
 return(wpe_bindings);
}

const char *wpe_action_name(WpeAction a)
{
 return((a >= 0 && a < WPE_ACT_COUNT) ? wpe_action_names[a] : "");
}

const char *wpe_action_text(WpeAction a)
{
 return((a >= 0 && a < WPE_ACT_COUNT) ? wpe_action_texts[a] : "");
}

const char *wpe_context_name(int context)
{
 return((context >= 0 && context < WPE_CTX_COUNT) ? wpe_context_names[context] : "");
}

const char *wpe_context_prefix(int context)
{
 return((context >= 0 && context < WPE_CTX_COUNT) ? wpe_context_prefixes[context] : NULL);
}

/** Write the letter or range of a prefix row: "B", "0..9". */
static void wpe_letter_name(const WpeBinding *row, char *buf, size_t n)
{
 if (row->code == row->code_last)
  snprintf(buf, n, "%c", toupper(row->code));
 else
  snprintf(buf, n, "%c..%c", row->code, row->code_last);
}

/** The key as the reference writes it: Ctrl-K B for a letter after a prefix. */
static void wpe_doc_name(const WpeBinding *row, char *buf, size_t n)
{
 char letter[8];

 if (row->name) {
  snprintf(buf, n, "%s", row->name);
  return;
 }
 if (row->flags & WPE_ROW_HIDDEN) {
  buf[0] = '\0';
  return;
 }
 wpe_letter_name(row, letter, sizeof letter);
 snprintf(buf, n, "%s %s", wpe_context_prefix(row->context), letter);
}

/** Shorten a name for a bar or a menu: Ctrl- is ^, and a menu drops the hyphen
    after Alt and Shift. */
static void wpe_spell_name(char *buf, size_t n, int form)
{
 char tmp[64];

 if (form == WPE_NAME_DOC)
  return;
 if (strncmp(buf, "Ctrl-", 5) == 0) {
  snprintf(tmp, sizeof tmp, "^%s", buf + 5);
  snprintf(buf, n, "%s", tmp);
 } else if (form == WPE_NAME_MENU && strncmp(buf, "Alt-", 4) == 0) {
  snprintf(tmp, sizeof tmp, "Alt %s", buf + 4);
  snprintf(buf, n, "%s", tmp);
 } else if (form == WPE_NAME_MENU && strncmp(buf, "Shift-", 6) == 0) {
  snprintf(tmp, sizeof tmp, "Shift %s", buf + 6);
  snprintf(buf, n, "%s", tmp);
 }
}

const char *wpe_binding_row_name(const WpeBinding *row, int form, char *buf, size_t n)
{
 wpe_doc_name(row, buf, n);
 wpe_spell_name(buf, n, form);
 return(buf);
}

/**
 * wpe_context_is_read_in - Does the editor read context @ctx in this mode?
 * @ctx: a direct context; @prog: 1 in the programming editor.
 *
 * The build and run keys exist only in the programming editor, and the
 * debugger's keys only while a session is open, so a key they bind does not
 * take another context's key away in the plain editor or between sessions
 * (F4 stays Search until a debug session makes it Go to cursor).
 */
static int wpe_context_is_read_in(int ctx, int prog)
{
 if (ctx == WPE_CTX_PROGRAM)
  return(prog != 0);
 if (ctx == WPE_CTX_DEBUG)
  return(prog != 0 && wpe_session_runs());
 return(1);
}

/**
 * wpe_row_is_shadowed - Does an earlier context take this row's key?
 * @row: a row; @style: the key style; @prog: 1 in the programming editor.
 *
 * A key reaches the contexts one after the other (windows, then the
 * programming doors, then editing), so a row's key does something else when
 * an earlier context binds the same key to another action.  A menu that
 * printed it would offer a key that does not do what the item says.
 * Return: 1 when the key does another action; always 0 for a letter after a
 * prefix, which no other context reads.
 */
int wpe_binding_shadowed_in(const WpeBinding *table, size_t count,
                            const WpeBinding *row, int style, int prog)
{
 size_t i;
 int ctx;

 if (!(WPE_CTXM_DIRECT & WPE_CTX_BIT(row->context)))
  return(0);
 for (ctx = WPE_CTX_WINDOW; ctx < row->context; ctx++) {
  if (!wpe_context_is_read_in(ctx, prog))
   continue;
  for (i = 0; i < count; i++)
   if (table[i].action != row->action &&
       wpe_row_matches(&table[i], row->code, style, ctx))
    return(1);
 }
 return(0);
}

/** Does an earlier context of the editor's table take this row's key? */
static int wpe_row_is_shadowed(const WpeBinding *row, int style, int prog)
{
 return(wpe_binding_shadowed_in(wpe_bindings, WPE_BINDING_COUNT, row, style, prog));
}

/**
 * wpe_row_has_flag - Does a row pass the flag a key text asks for?
 * @row: a row; @flag: WPE_ROW_BAR or WPE_ROW_MENU, or WPE_ROW_ANY for every
 * row a key sends.
 */
static int wpe_row_has_flag(const WpeBinding *row, unsigned flag)
{
 if (flag == WPE_ROW_ANY)
  return((row->flags & WPE_ROW_HIDDEN) == 0);
 return((row->flags & flag) != 0);
}

int wpe_binding_key_text(char *buf, size_t n, WpeAction action, int style,
                         unsigned contexts, unsigned flag, int form,
                         const char *sep, int prog)
{
 size_t i;
 size_t len = 0;
 char name[64];

 if (!sep)
  sep = " / ";
 if (n > 0)
  buf[0] = '\0';
 for (i = 0; i < WPE_BINDING_COUNT; i++) {
  const WpeBinding *row = &wpe_bindings[i];

  if (row->action != action || !(row->styles & WPE_STYLE_BIT(style)))
   continue;
  if (!(contexts & WPE_CTX_BIT(row->context)) || !wpe_row_has_flag(row, flag))
   continue;
  if (wpe_row_is_shadowed(row, style, prog))
   continue;
  wpe_binding_row_name(row, form, name, sizeof name);
  if (len + strlen(sep) + strlen(name) + 1 > n)
   break;
  if (len > 0) {
   strcpy(buf + len, sep);
   len += strlen(sep);
  }
  strcpy(buf + len, name);
  len += strlen(name);
 }
 return((int)len);
}

/** The first row of an action in a style with @flag, NULL when none. */
static const WpeBinding *wpe_find_row(WpeAction action, int style, unsigned flag)
{
 size_t i;

 for (i = 0; i < WPE_BINDING_COUNT; i++) {
  const WpeBinding *row = &wpe_bindings[i];

  if (row->action == action && (row->styles & WPE_STYLE_BIT(style)) &&
      (flag == 0 || (row->flags & flag)))
   return(row);
 }
 return(NULL);
}

int wpe_key_is_alt_letter(int c)
{
 static const int alt_letters[] = {
  AltA, AltB, AltC, AltD, AltE, AltF, AltG, AltH, AltI, AltJ, AltK, AltL, AltM,
  AltN, AltO, AltP, AltQ, AltR, AltS, AltT, AltU, AltV, AltW, AltX, AltY, AltZ
 };
 size_t i;

 for (i = 0; i < sizeof alt_letters / sizeof alt_letters[0]; i++)
  if (c == alt_letters[i])
   return(1);
 return(0);
}

/** wpe_named_row - The row whose key names @action in @style: the bar's, else the first menu row, else the first. */
static const WpeBinding *wpe_named_row(WpeAction action, int style)
{
 const WpeBinding *row = wpe_find_row(action, style, WPE_ROW_BAR);

 if (!row)
  row = wpe_find_row(action, style, WPE_ROW_MENU);
 if (!row)
  row = wpe_find_row(action, style, 0);
 return(row);
}

const char *wpe_binding_key_name(WpeAction action, int style)
{
 static char name[64];
 const WpeBinding *row = wpe_named_row(action, style);

 if (!row)
  return(NULL);
 wpe_doc_name(row, name, sizeof name);
 return(name);
}

int wpe_binding_key_code(WpeAction action, int style)
{
 const WpeBinding *row = wpe_named_row(action, style);

 return(row ? row->code : 0);
}

const char *wpe_binding_run_key(int edopt)
{
 const char *name = wpe_binding_key_name(WPE_ACT_RUN, wpe_binding_style(edopt));

 if (name)
  return(name);
 return("Run");
}

int wpe_binding_bar_code(WpeAction action, int style)
{
 const WpeBinding *row = wpe_find_row(action, style, WPE_ROW_BAR);

 return(row ? row->code : 0);
}

const char *wpe_bar_entry_text(char *buf, size_t n, WpeAction action, int style,
                               const char *stem, int *keylen)
{
 const WpeBinding *row = wpe_find_row(action, style, WPE_ROW_BAR);
 char key[64];

 if (!row) {
  snprintf(buf, n, "%s", stem);
  if (keylen)
   *keylen = 0;
  return(buf);
 }
 wpe_binding_row_name(row, WPE_NAME_BAR, key, sizeof key);
 snprintf(buf, n, "%s %s", key, stem);
 if (keylen)
  *keylen = (int)strlen(key);
 return(buf);
}

const char *wpe_menu_item_text(char *buf, size_t n, const char *stem,
                               WpeAction action, int style, unsigned contexts,
                               int width, const char *sep, int prog)
{
 char keys[96];
 int keylen = wpe_binding_key_text(keys, sizeof keys, action, style, contexts,
                                   WPE_ROW_MENU, WPE_NAME_MENU, sep, prog);
 int pad = width - (int)strlen(stem) - keylen;

 if (keylen == 0) {
  snprintf(buf, n, "%s", stem);
  return(buf);
 }
 if (pad < 1)
  pad = 1;
 snprintf(buf, n, "%s%*s%s", stem, pad, "", keys);
 return(buf);
}
