/* keys.h						  */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  		Definition of Keyboard-Keys		*/

/* The control keys keep their bytes (1 to 26 are Ctrl-A to Ctrl-Z).  Every
   other key is WPE_KEY(n), n being the number it has always had in the key
   tables of the manual: the key space of we_keycode.h lies above Unicode, so
   no character a user types has the number of a key. */
#include "we_keycode.h"

#define CtrlA 1
#define CtrlB 2
#define CtrlC 3
#define CtrlD 4
#define CtrlE 5
#define CtrlF 6
#define CtrlG 7
#define CtrlH 8
#define CtrlI 9
#define CtrlJ 10
#define CtrlK 11
#define CtrlL 12
#define CtrlM 13
#define CtrlN 14
#define CtrlO 15
#define CtrlP 16
#define CtrlQ 17
#define CtrlR 18
#define CtrlS 19
#define CtrlT 20
#define CtrlU 21
#define CtrlV 22
#define CtrlW 23
#define CtrlX 24
#define CtrlY 25
#define CtrlZ 26

#define AltA WPE_KEY(285)
#define AltB WPE_KEY(303)
#define AltC WPE_KEY(301)
#define AltD WPE_KEY(287)
#define AltE WPE_KEY(273)
#define AltF WPE_KEY(288)
#define AltG WPE_KEY(289)
#define AltH WPE_KEY(290)
#define AltI WPE_KEY(278)
#define AltJ WPE_KEY(291)
#define AltK WPE_KEY(292)
#define AltL WPE_KEY(293)
#define AltM WPE_KEY(305)
#define AltN WPE_KEY(304)
#define AltO WPE_KEY(279)
#define AltP WPE_KEY(280)
#define AltQ WPE_KEY(271)
#define AltR WPE_KEY(274)
#define AltS WPE_KEY(286)
#define AltT WPE_KEY(275)
#define AltU WPE_KEY(277)
#define AltV WPE_KEY(302)
#define AltW WPE_KEY(272)
#define AltX WPE_KEY(300)
#define AltY WPE_KEY(299)
#define AltZ WPE_KEY(276)
#define Alt1 WPE_KEY(375)
#define Alt2 WPE_KEY(376)
#define Alt3 WPE_KEY(377)
#define Alt4 WPE_KEY(378)
#define Alt5 WPE_KEY(379)
#define Alt6 WPE_KEY(380)
#define Alt7 WPE_KEY(381)
#define Alt8 WPE_KEY(382)
#define Alt9 WPE_KEY(383)
#define Alt0 WPE_KEY(384)
#define AltBS WPE_KEY(385)
#define AltBl WPE_KEY(386)
#define AltSYS WPE_KEY(298)
#define AltEin WPE_KEY(953)
#define AltDel WPE_KEY(954)

#define CUP WPE_KEY(327)
#define CDO WPE_KEY(335)
#define CLE WPE_KEY(330)
#define CRI WPE_KEY(332)
#define CCLE WPE_KEY(370)
#define CCRI WPE_KEY(371)
#define EINFG WPE_KEY(337)
#define ENTF WPE_KEY(338)
#define POS1 WPE_KEY(326)
#define ENDE WPE_KEY(334)
#define BUP WPE_KEY(328)
#define BDO WPE_KEY(336)
#define CBUP WPE_KEY(387)
#define CBDO WPE_KEY(373)
#define CPS1 WPE_KEY(374)
#define CEND WPE_KEY(372)
#define CtrlDel WPE_KEY(852)
#define CtrlEin WPE_KEY(851)
#define CENTF   WPE_KEY(852)
#define CEINFG  WPE_KEY(851)
#define ShiftDel WPE_KEY(850)
#define ShiftEin WPE_KEY(849)

#define F1 WPE_KEY(314)
#define F2 WPE_KEY(315)
#define F3 WPE_KEY(316)
#define F4 WPE_KEY(317)
#define F5 WPE_KEY(318)
#define F6 WPE_KEY(319)
#define F7 WPE_KEY(320)
#define F8 WPE_KEY(321)
#define F9 WPE_KEY(322)
#define F10 WPE_KEY(323)

#define AF1 WPE_KEY(359)
#define AF2 WPE_KEY(360)
#define AF3 WPE_KEY(361)
#define AF4 WPE_KEY(362)
#define AF5 WPE_KEY(363)
#define AF6 WPE_KEY(364)
#define AF7 WPE_KEY(365)
#define AF8 WPE_KEY(366)
#define AF9 WPE_KEY(367)
#define AF10 WPE_KEY(368)

#define SF1 WPE_KEY(826)
#define SF2 WPE_KEY(827)
#define SF3 WPE_KEY(828)
#define SF4 WPE_KEY(829)
#define SF5 WPE_KEY(830)
#define SF6 WPE_KEY(831)
#define SF7 WPE_KEY(832)
#define SF8 WPE_KEY(833)
#define SF9 WPE_KEY(834)
#define SF10 WPE_KEY(835)
#define SABS WPE_KEY(897)

#define CF1 WPE_KEY(349)
#define CF2 WPE_KEY(350)
#define CF3 WPE_KEY(351)
#define CF4 WPE_KEY(352)
#define CF5 WPE_KEY(353)
#define CF6 WPE_KEY(354)
#define CF7 WPE_KEY(355)
#define CF8 WPE_KEY(357)
#define CF9 WPE_KEY(358)
#define CF10 WPE_KEY(951)

/* F11 and F12.  Their symbols are also the Sun Stop and Again keys; the
   Borland key set binds neither, so they only do something where a key set
   gives them an action.  Shift is the usual 512 above the plain key. */
#define F11 WPE_KEY(324)
#define F12 WPE_KEY(325)
#define SF11 WPE_KEY(836)
#define SF12 WPE_KEY(837)
#define CF11 WPE_KEY(955)
#define CF12 WPE_KEY(956)
#define AF11 WPE_KEY(957)
#define AF12 WPE_KEY(958)

/* Control, Control+Shift and Control+Alt with a letter, and Control with the
   punctuation keys that have no control byte of their own.  The legacy
   control bytes (1 to 26) stay the codes of Ctrl-A to Ctrl-Z; these exist
   for what a byte cannot say.  Ctrl+Shift+letter is WPE_CS_FIRST plus the
   letter's index (A is 0).  Ctrl+Alt+letter is WPE_CA_FIRST plus the index,
   except where the terminal's ESC-then-control-byte form already means
   something (Alt-Ctrl-A is a page jump). */
#define WPE_CS_FIRST WPE_KEY(1100)
#define WPE_CS_A WPE_KEY(1100)
#define WPE_CS_LAST WPE_KEY(1125)
/* Ctrl-H, Ctrl-I, Ctrl-M and Ctrl-[ share their byte with Backspace, Tab,
   Enter and Esc.  A terminal that reports "Ctrl plus the letter" gets these
   codes; the legacy bytes keep meaning the four plain keys. */
#define WPE_CTRL_H WPE_KEY(1126)
#define WPE_CTRL_I WPE_KEY(1127)
#define WPE_CTRL_M WPE_KEY(1128)
#define WPE_CTRL_LBRACKET WPE_KEY(1129)
#define WPE_CTRL_RBRACKET WPE_KEY(1130)
#define WPE_CTRL_TAB WPE_KEY(1131)
#define WPE_CTRL_SLASH WPE_KEY(1132)
#define WPE_CTRL_BACKQUOTE WPE_KEY(1133)
#define WPE_CTRL_SPACE WPE_KEY(1134)
#define WPE_CTRL_BACKSLASH WPE_KEY(1135)
#define WPE_CTRL_COMMA WPE_KEY(1136)
#define WPE_CTRL_PERIOD WPE_KEY(1137)
#define WPE_CTRL_EQUAL WPE_KEY(1138)
#define WPE_CTRL_MINUS WPE_KEY(1139)
/* Ctrl-Backspace and Ctrl-Shift-Space.  A legacy terminal sends Backspace's
   byte for the first and Ctrl-Space's NUL for the second, so only a keyboard
   protocol or a graphical display tells them from the plain keys.  Where the
   style binds nothing to Ctrl-Backspace it erases, as Backspace does. */
#define WPE_CTRL_BACKSPACE WPE_KEY(1140)
#define WPE_CTRL_SHIFT_SPACE WPE_KEY(1141)
/* Alt with Up or Down, and Ctrl+Shift+Alt with Up or Down.  The console gave
   Alt-Up and Alt-Down the codes of PgUp and PgDn, so a key set that binds
   nothing to them folds them back to those (wpe_binding_fold); the Modern
   style moves the line with them.  Ctrl+Shift+Alt+arrow is a key of its own
   only under a keyboard protocol or on a graphical display. */
#define WPE_ALT_UP WPE_KEY(1142)
#define WPE_ALT_DOWN WPE_KEY(1143)
#define WPE_CSA_UP WPE_KEY(1144)
#define WPE_CSA_DOWN WPE_KEY(1145)
/* Ctrl-Shift-Tab: the previous window, the inverse of Ctrl-Tab.  A legacy
   terminal sends Shift-Tab's sequence for it, so a key set that binds
   nothing to it folds it back to Shift-Tab (wpe_binding_fold). */
#define WPE_CTRL_BTAB WPE_KEY(1146)
/* The control byte 0x1f, which every terminal sends for Ctrl-/ and Ctrl-_. */
#define WPE_CTRL_UNDERSCORE 31
#define WPE_CA_FIRST WPE_KEY(1160)
#define WPE_CA_A WPE_KEY(1160)
#define WPE_CA_LAST WPE_KEY(1185)
/* Ctrl-Break: the key that pauses a program running under the debugger.
   Not named CBRK: <sys/ttydefaults.h> already defines that, as 0xff.
   X11 and Wayland send it as the keysym Break (or Ctrl+Pause); the terminal
   reader maps curses' KEY_BREAK to it, which no stock terminfo produces;
   Ctrl-G I and the running bar's "^Brk Pause" entry reach the same code
   everywhere. */
#define CtrlBrk WPE_KEY(952)

/* Alt with Shift and a letter, which is the window switch: Alt-Shift-A is
   window 10 and Alt-Shift-Z window 35 (Alt-1 to Alt-9 are windows 1 to 9).
   The two ends of the band, as the key table and every reader of a window
   number know them. */
#define WPE_ALT_SHIFT_FIRST WPE_KEY(1024)
#define WPE_ALT_SHIFT_LAST WPE_KEY(1049)

/* What the colour dialogs' mouse readers return for a click.  They are codes
   of the editor, not keys any keyboard sends, so they sit in the key space in
   bands of their own that overlap no key number: a click on cell (column,
   row) of the colour picker is WPE_COLOR_CELL_FIRST plus the cell's number
   (at most WPE_COLOR_CELL_COUNT cells), and a click on the entry n of the
   colour list is WPE_COLOR_ENTRY_FIRST plus n.  A typed letter can be neither,
   which it could when these were 1000..1255 and 375..393. */
#define WPE_COLOR_CELL_FIRST WPE_KEY(3000)
#define WPE_COLOR_CELL_COUNT 256
#define WPE_COLOR_CELLS_PER_ROW 16
#define WPE_COLOR_ENTRY_FIRST WPE_KEY(3300)
#define WPE_COLOR_ENTRY_COUNT 19

/* What a key loop returns to say the editor is to end.  It is Alt-X's code,
   as it always was; it is a result, not a key to bind. */
#define WPE_RESULT_QUIT AltX

#define HBG CtrlA	/*  Button start  */
#define HFB CtrlG	/*  Button-Man-Page start  */
#define HNF CtrlC	/*  Button with link to file   */
#define HED CtrlE	/*  End Mark   */
#define HHD CtrlB	/*  start headline   */
#define HFE CtrlF	/*  end of page   */
#define HBS CtrlH	/*  Backspace (Man-Pages)  */
#define HBB CtrlO	/*  start highlight  */

#define MBKEY -100
#define WPE_SCROLL_UP   WPE_KEY(2000)
#define WPE_SCROLL_DOWN WPE_KEY(2001)
#define WPE_RESIZE      WPE_KEY(2002)
/* Lines one mouse-wheel step scrolls: the editor's windows and the AI pane
   move by the same amount, so the wheel feels the same wherever it is used. */
#define WPE_WHEEL_LINES 3
/* Bracketed-paste markers (xterm mode 2004): the terminal wraps pasted text in
   ESC[200~ ... ESC[201~.  Delivered as these codes so consumers can insert the
   content literally instead of running Enter/Esc/commands that the pasted bytes
   would otherwise trigger (a pasted API key ending in a newline used to confirm
   or cancel a dialog). */
#define WPE_PASTE_BEG   WPE_KEY(2005)
#define WPE_PASTE_END   WPE_KEY(2006)
/* Shift-Tab, moving focus back in dialogs and the file manager.  It lives
   in the key space so no control byte (Ctrl-\ is 28) can be taken for it. */
#define WPE_BTAB        WPE_KEY(2007)
/* What a display's key wait returns when the key loop must go round: the
   window on top changed while it waited (a build ended and put the window the
   user was in back on top), or work waits for the loop's turn (an answer's
   box).  No physical key is consumed, so the loop that waited simply goes
   round and the dispatcher enters the loop of the window that is on top now
   -- the same way WPE_RESIZE above is reported from the same waits.  What
   the loop fetched before the wait may no longer hold. */
#define WPE_TOP_CHANGED WPE_KEY(2008)
/* What a display's key wait returns when a key typed during it was kept by a
   long work a callback ran: the one reader of keys (e_key_wait) takes the kept
   key, so no loop ever sees this code. */
#define WPE_KEYS_KEPT   WPE_KEY(2009)
/* Synthetic action code: open the language-server (LSP) action menu.  Carried by
   the "LSP" entry on the editor's bottom shortcut bar (mouse-clickable), handled
   in e_prog_switch.  Not a keyboard key -- the Alt-Q prefix is the keyboard path. */
#define WPE_LSP_MENU    WPE_KEY(2003)
/* Synthetic action code: open the AI-assistant action menu.  Carried by the
   "Alt-A AI" entry on the editor's bottom shortcut bar (mouse-clickable),
   handled in e_prog_switch.  Not a keyboard key -- the Alt-A prefix is the
   keyboard path. */
#define WPE_AI_MENU     WPE_KEY(2004)

/* The first and the last of the editor's own codes above.  Every one of them
   is a word the editor invented for something that happened -- a wheel step,
   a new size, the window on top changing -- and not a key any terminal sends,
   so a key reader hands one on exactly as it made it and never looks it up in
   a key table (where it is unbound and would come out as "no key at all").
   They lie in the key space, so a typed character never has one of their
   numbers. */
#define WPE_SYNTHETIC_FIRST WPE_SCROLL_UP
#define WPE_SYNTHETIC_LAST  WPE_KEYS_KEPT

/**
 * wpe_key_is_synthetic - Is this code one of the editor's own, not a key?
 * @c: what a key reader returned.
 *
 * What the user gains: a notice the editor invented reaches the loop that
 * acts on it instead of being dropped as an unbound key.
 * Return: non-zero for one of the editor's own codes.
 */
#define wpe_key_is_synthetic(c) \
 ((c) >= WPE_SYNTHETIC_FIRST && (c) <= WPE_SYNTHETIC_LAST)

/**
 * wpe_key_is_notice - Is this code a notice the editor told itself, and so
 * not something the user pressed?
 * @c: what a key reader returned.
 *
 * What the user gains: a key he pressed is counted as pressed.  Shift-Tab
 * (WPE_BTAB) stands among the editor's own codes by number, but it is a real
 * key, so the counts that tell presses from notices (a question ignoring
 * keys, a test's dump counting the keys it sent) never take it for one.
 * Return: non-zero for a code that is no press.
 */
#define wpe_key_is_notice(c) (wpe_key_is_synthetic(c) && (c) != WPE_BTAB)
