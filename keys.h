/* keys.h						  */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  		Definition of Keyboard-Keys		*/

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

#define AltA 285
#define AltB 303
#define AltC 301
#define AltD 287
#define AltE 273
#define AltF 288
#define AltG 289
#define AltH 290
#define AltI 278
#define AltJ 291
#define AltK 292
#define AltL 293
#define AltM 305
#define AltN 304
#define AltO 279
#define AltP 280
#define AltQ 271
#define AltR 274
#define AltS 286
#define AltT 275
#define AltU 277
#define AltV 302
#define AltW 272
#define AltX 300
#define AltY 299
#define AltZ 276
#define Alt1 375
#define Alt2 376
#define Alt3 377
#define Alt4 378
#define Alt5 379
#define Alt6 380
#define Alt7 381
#define Alt8 382
#define Alt9 383
#define Alt0 384
#define AltBS 385
#define AltBl 386
#define AltSYS 298
#define AltEin 953
#define AltDel 954

#define CUP 327
#define CDO 335
#define CLE 330
#define CRI 332
#define CCLE 370
#define CCRI 371
#define EINFG 337
#define ENTF 338
#define POS1 326
#define ENDE 334
#define BUP 328               
#define BDO 336
#define CBUP 387
#define CBDO 373
#define CPS1 374
#define CEND 372
#define CtrlDel 852
#define CtrlEin 851
#define CENTF   852
#define CEINFG  851
#define ShiftDel 850
#define ShiftEin 849

#define F1 314
#define F2 315
#define F3 316
#define F4 317
#define F5 318
#define F6 319
#define F7 320
#define F8 321
#define F9 322
#define F10 323

#define AF1 359
#define AF2 360
#define AF3 361
#define AF4 362
#define AF5 363
#define AF6 364
#define AF7 365
#define AF8 366
#define AF9 367
#define AF10 368

#define SF1 826
#define SF2 827
#define SF3 828
#define SF4 829
#define SF5 830
#define SF6 831
#define SF7 832
#define SF8 833
#define SF9 834
#define SF10 835
#define SABS 897

#define CF1 349
#define CF2 350
#define CF3 351
#define CF4 352
#define CF5 353
#define CF6 354
#define CF7 355
#define CF8 357
#define CF9 358
#define CF10 951

/* F11 and F12.  Their symbols are also the Sun Stop and Again keys; the
   Borland key set binds neither, so they only do something where a key set
   gives them an action.  Shift is the usual 512 above the plain key. */
#define F11 324
#define F12 325
#define SF11 836
#define SF12 837
#define CF11 955
#define CF12 956
#define AF11 957
#define AF12 958

/* Control, Control+Shift and Control+Alt with a letter, and Control with the
   punctuation keys that have no control byte of their own.  The legacy
   control bytes (1 to 26) stay the codes of Ctrl-A to Ctrl-Z; these exist
   for what a byte cannot say.  Ctrl+Shift+letter is WPE_CS_FIRST plus the
   letter's index (A is 0).  Ctrl+Alt+letter is WPE_CA_FIRST plus the index,
   except where the terminal's ESC-then-control-byte form already means
   something (Alt-Ctrl-A is a page jump). */
#define WPE_CS_FIRST 1100
#define WPE_CS_A 1100
#define WPE_CS_LAST 1125
/* Ctrl-H, Ctrl-I, Ctrl-M and Ctrl-[ share their byte with Backspace, Tab,
   Enter and Esc.  A terminal that reports "Ctrl plus the letter" gets these
   codes; the legacy bytes keep meaning the four plain keys. */
#define WPE_CTRL_H 1126
#define WPE_CTRL_I 1127
#define WPE_CTRL_M 1128
#define WPE_CTRL_LBRACKET 1129
#define WPE_CTRL_RBRACKET 1130
#define WPE_CTRL_TAB 1131
#define WPE_CTRL_SLASH 1132
#define WPE_CTRL_BACKQUOTE 1133
#define WPE_CTRL_SPACE 1134
#define WPE_CTRL_BACKSLASH 1135
#define WPE_CTRL_COMMA 1136
#define WPE_CTRL_PERIOD 1137
#define WPE_CTRL_EQUAL 1138
#define WPE_CTRL_MINUS 1139
/* Ctrl-Backspace and Ctrl-Shift-Space.  A legacy terminal sends Backspace's
   byte for the first and Ctrl-Space's NUL for the second, so only a keyboard
   protocol or a graphical display tells them from the plain keys.  Where the
   style binds nothing to Ctrl-Backspace it erases, as Backspace does. */
#define WPE_CTRL_BACKSPACE 1140
#define WPE_CTRL_SHIFT_SPACE 1141
/* Alt with Up or Down, and Ctrl+Shift+Alt with Up or Down.  The console gave
   Alt-Up and Alt-Down the codes of PgUp and PgDn, so a key set that binds
   nothing to them folds them back to those (wpe_binding_fold); the Modern
   style moves the line with them.  Ctrl+Shift+Alt+arrow is a key of its own
   only under a keyboard protocol or on a graphical display. */
#define WPE_ALT_UP 1142
#define WPE_ALT_DOWN 1143
#define WPE_CSA_UP 1144
#define WPE_CSA_DOWN 1145
/* The control byte 0x1f, which every terminal sends for Ctrl-/ and Ctrl-_. */
#define WPE_CTRL_UNDERSCORE 31
#define WPE_CA_FIRST 1160
#define WPE_CA_A 1160
#define WPE_CA_LAST 1185
/* Ctrl-Break: the key that pauses a program running under the debugger.
   Not named CBRK: <sys/ttydefaults.h> already defines that, as 0xff.
   X11 and Wayland send it as the keysym Break (or Ctrl+Pause); the terminal
   reader maps curses' KEY_BREAK to it, which no stock terminfo produces;
   Ctrl-G I and the running bar's "^Brk Pause" entry reach the same code
   everywhere. */
#define CtrlBrk 952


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
#define WPE_SCROLL_UP   2000
#define WPE_SCROLL_DOWN 2001
#define WPE_RESIZE      2002
/* Lines one mouse-wheel step scrolls: the editor's windows and the AI pane
   move by the same amount, so the wheel feels the same wherever it is used. */
#define WPE_WHEEL_LINES 3
/* Bracketed-paste markers (xterm mode 2004): the terminal wraps pasted text in
   ESC[200~ ... ESC[201~.  Delivered as these codes so consumers can insert the
   content literally instead of running Enter/Esc/commands that the pasted bytes
   would otherwise trigger (a pasted API key ending in a newline used to confirm
   or cancel a dialog). */
#define WPE_PASTE_BEG   2005
#define WPE_PASTE_END   2006
/* Shift-Tab, moving focus back in dialogs and the file manager.  It lives
   above 255 so no control byte (Ctrl-\ is 28) can be taken for it. */
#define WPE_BTAB        2007
/* What a display's key wait returns when the key loop must go round: the
   window on top changed while it waited (a build ended and put the window the
   user was in back on top), or work waits for the loop's turn (an answer's
   box).  No physical key is consumed, so the loop that waited simply goes
   round and the dispatcher enters the loop of the window that is on top now
   -- the same way WPE_RESIZE above is reported from the same waits.  What
   the loop fetched before the wait may no longer hold. */
#define WPE_TOP_CHANGED 2008
/* Synthetic action code: open the language-server (LSP) action menu.  Carried by
   the "LSP" entry on the editor's bottom shortcut bar (mouse-clickable), handled
   in e_prog_switch.  Not a keyboard key -- the Alt-Q prefix is the keyboard path. */
#define WPE_LSP_MENU    2003
/* Synthetic action code: open the AI-assistant action menu.  Carried by the
   "Alt-G AI" entry on the editor's bottom shortcut bar (mouse-clickable),
   handled in e_prog_switch.  Not a keyboard key -- the Alt-G prefix is the
   keyboard path. */
#define WPE_AI_MENU     2004

/* The first and the last of the editor's own codes above.  Every one of them
   is a word the editor invented for something that happened -- a wheel step,
   a new size, the window on top changing -- and not a key any terminal sends,
   so a key reader hands one on exactly as it made it and never looks it up in
   a key table (where it is unbound and would come out as "no key at all").
   They share their numeric range with Unicode (U+07D2 is WPE_RESIZE, U+07D8
   is WPE_TOP_CHANGED), which is why a reader also says whether what it
   returned was a typed character. */
#define WPE_SYNTHETIC_FIRST WPE_SCROLL_UP
#define WPE_SYNTHETIC_LAST  WPE_TOP_CHANGED

/**
 * wpe_key_is_synthetic - Is this code one of the editor's own, not a key?
 * @c: what a key reader returned.
 *
 * What the user gains: a notice the editor invented reaches the loop that
 * acts on it instead of being dropped as an unbound key, and a character he
 * typed is never mistaken for one of them.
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
