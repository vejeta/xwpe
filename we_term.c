/* we_term.c                                              */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "edit.h"
#include "we_lsp.h"           /* e_lsp_sem_slot_rgb: semantic-token truecolor */
#include "we_keymap.h"        /* the key table: curses codes and escape tails to editor keys */
#include "we_keydec.h"        /* the decoder that keeps a half arrived character whole */
#include "we_testseam.h"      /* the crash a test asked for */
#include "we_fmt.h"           /* the owner of a sentence written into storage */
#ifdef UNIX

#include <errno.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <poll.h>
#include <langinfo.h>
#include <string.h>
#include <wchar.h>
#include <unistd.h>
#include "we_fdloop.h"
#include "we_clip.h"
#include "we_layout.h"
#include "we_termrelease.h"
#include "we_platform.h"

/* The display's own flushes show what is already on the screen: they are not
   content and are not asked of the owner (we_paint.h). */
#undef e_refresh
#define e_refresh() (*e_u_refresh)()

#include<signal.h>
#include<pthread.h>
#define KEYFN 42
#define NSPCHR 13

#ifndef XWPE_DLL
#define WpeDllInit WpeTermInit
#endif

/* e_clip_t_os_set - terminal OS-clipboard writer.  Frames the text as OSC 52
   and writes it to the controlling terminal (STDOUT_FILENO); the emulator
   performs the real OS-clipboard write, so a plain ^C / ^Ins copies to the
   system clipboard locally AND over SSH.  Installed as e_clip_os_set at
   terminal start-up (below). */
static void e_clip_t_os_set(const char *utf8, int len)
{
 e_clip_osc52_write(STDOUT_FILENO, utf8, len);
}

/*    we_term.c    */
char *init_key(char *key);
char *init_kkey(char *key);
int init_cursor(void);
int e_begscr(int *cols, int *rows);
int fk_t_cursor(int x);
int fk_t_cursor_shown(void);
int fk_t_putchar(int c);
int fk_attrset(int a);
int e_t_refresh(void);
int e_t_sys_ini(void);
int e_t_sys_end(void);
int e_t_getch(void);
int e_find_key(int c, int j, int sw);
void e_exitm(char *s, int n);
int fk_t_locate(int x, int y);
int fk_t_mouse(int *g);
EHoldWake fk_t_hold_wait(int bound_ms);
int fk_t_grab_pointer(int on);
static int e_t_mouse_decode_button(mmask_t bstate);
static int e_t_mouse_is_released(mmask_t bstate);
static int e_t_mouse_apply_event(MEVENT *mev);
static void e_t_truecolor_detect(void);

/* Input/mouse timing and scaling constants. */
#define INPUT_POLL_MS     50   /* ncurses getch() wait between input polls */
#define INPUT_NO_WAIT_MS  0    /* getch() returns at once; poll() waits */
#define MOUSE_CELL_SUBDIV 8    /* g[] reports mouse pos in 1/8-cell units */
/* The time ncurses is given to fold a press and its release into one
   BUTTON*_CLICKED.  It must not be 0: at 0 ncurses folds nothing, and when
   both reports reach it in the same read it keeps the release until a later
   report arrives.  The editor is then left with a press that has no release,
   goes on saying the button is down, and every held-button loop waits
   for a release that was read already.  One millisecond folds that pair into
   the click the decoder answers already, and is far below the gap of a click
   a hand makes, which stays the press and release it is. */
#define MOUSE_INTERVAL_MS 1

/* xterm private mode 2004, bracketed paste: the terminal wraps pasted text in
   ESC[200~ ... ESC[201~ so the editor can insert it literally.  Switched on
   while the editor owns the terminal, off whenever it hands the terminal to a
   child (a compile, File > Shell, the User Screen). */
#define TERM_BRACKETED_PASTE_ON  "\033[?2004h"
#define TERM_BRACKETED_PASTE_OFF "\033[?2004l"

/* How e_t_read_key waits for the key it returns. */
#define E_T_READ_WAIT    0   /* until a key comes; the loop serves its other streams */
#define E_T_READ_BLOCK   1   /* one blocking read, nothing else served */
#define E_T_READ_NO_WAIT 2   /* only a key already typed: 0 when there is none */
#define E_T_READ_HOLD    4   /* a held button's wait: read what is typed, else
                                sleep in the editor's loop for the hold's
                                bound; 0 when nothing came */
/* Wait forever in e_t_next_byte. */
#define E_T_WAIT_BLOCK   (-1)
/* What e_t_next_byte returns when no byte came. */
#define E_T_NO_BYTE      ERR
#define E_T_NUL_BYTE     0       /* the byte a terminal sends for Ctrl-Space */
#define E_T_BYTE_MAX     0xff    /* the largest value of a byte of input */
/* The bytes that start a UTF-8 character of two to four bytes. */
#define E_T_UTF8_LEAD_FIRST 0xC0
#define E_T_UTF8_LEAD_LAST  0xF7
/* The first number past a byte.  Curses reports a function key as a number
   above KEY_CODE_YES, which collides with the code points of text (U+0199 is
   KEY_RESIZE), so e_t_next_byte tags such a number into this private band
   and every reader in this file asks e_t_is_curses.  No tagged number ever
   leaves e_t_decode_key: each becomes a key of the key space, -1 or 0. */
#define E_T_CURSES_BASE  0x400000
#define E_T_CURSES(k)    (E_T_CURSES_BASE + (k))
/* "unknown": a reply the terminal has not given. */
#define E_T_KEYS_UNKNOWN (-1)

static void e_t_bracketed_paste_enable(void);
static void e_t_bracketed_paste_disable(void);
static void e_t_private_modes_on(void);
static void e_t_private_modes_off(void);
static void e_t_install_suspend_handler(void);
#ifdef NCURSES
/* The private modes are on at the terminal: e_t_private_modes_off writes the
   "off" strings only for modes e_t_private_modes_on switched on. */
static int s_t_private_modes_set = 0;
#endif
static int e_t_read_key(int mode);
static void e_t_key_facts(WpeKeyFacts *facts);
static int e_t_handed_key(void);
static void e_t_terminal_hand_over(void);
static int e_t_owed_clicks_drop(void);
static void e_t_terminal_take_back(void);
static void e_t_terminal_release(void);
static void e_t_terminal_release_from_handler(void);
static void e_t_release_string_publish(void);
static int e_t_flush(void);
#ifndef NCURSES
static int e_t_putp(const char *s);
#undef e_putp
#define e_putp(s) e_t_putp(s)
#endif

/* Who has the terminal.  The editor paints and reads it through curses while
   it is OWNED.  A program, the User Screen or a prompt has it while it is
   HANDED: the editor writes nothing to it then.  After RELEASED the terminal
   is the shell's for good and nothing is written again.  Only the transitions
   (e_t_terminal_hand_over, _take_back, _release and its signal handler twin)
   write the state, and the signal handlers read it, so it is a sig_atomic_t. */
#define E_T_TERM_OWNED    0
#define E_T_TERM_HANDED   1
#define E_T_TERM_RELEASED 2
static volatile sig_atomic_t e_t_term_state = E_T_TERM_OWNED;

/* What a signal handler writes to give the terminal back, and its length
   (0 until it is built); see e_t_release_string_publish. */
static char e_t_release_str[E_T_RELEASE_MAX];
static volatile sig_atomic_t e_t_release_len = 0;

int g_mouse_buttons = 0;
/* A key ended a hold while the button was down: the motion and the release
   that follow belong to that hold and are not read as a click, until the
   release comes or a new press (e_t_report_is_owed). */
static int s_t_release_owed = 0;
/* The decoder dropped the mouse report it just applied: the key read turns
   the sentinel into "no key". */
static int s_t_mouse_report_dropped = 0;
/* Clicks curses folded into one report (a double or a triple click) that the
   reader has still to hand out after the first one: how many, with which
   button and on which cell (e_t_owe_clicks, e_t_replay_owed_click). */
static int s_t_clicks_owed = 0;
static int s_t_owed_button = 0;
static int s_t_owed_x = 0;
static int s_t_owed_y = 0;
/* Set while a bracketed paste (terminal mode 2004) is streaming, between the
   ESC[200~ and ESC[201~ markers (which are swallowed, never returned as keys).
   The dialog line editor consults it to drop pasted line breaks/tabs so pasted
   text cannot confirm/cancel a dialog. */
int g_bracketed_paste = 0;
/* Run once when a paste ends, then cleared: a reader that put off its repaint
   while the pasted bytes streamed in paints the result here, once. */
void (*e_paste_end_hook)(void) = NULL;
/* Set by a reader that must act when the paste ends (a one-line field handing
   a multi-line paste over): the end marker is then returned once as the key
   WPE_PASTE_END instead of being swallowed, and the flag clears. */
int g_paste_end_wanted = 0;
/* The last key delivered from the running paste was a raw CR: the LF that may
   follow it is the second half of a CR LF line ending, not a line of its own. */
static int s_t_paste_after_cr = 0;

/**
 * e_t_paste_swallows_lf - Is @c the LF half of a pasted CR LF pair?
 * @c: the key just read while a bracketed paste streams.
 *
 * Text copied from a CRLF source (a Windows application, a DOS-format file)
 * ends every line with CR and LF.  Each of the two became an Enter, so the
 * editor and the chat input row got a blank line after every pasted line.
 * The LF right after a CR is now folded into that CR's line break; a lone LF,
 * or two of them for a blank line in a Unix paste, still breaks the line.
 * Also remembers whether @c itself is a CR for the next call.
 */
static int e_t_paste_swallows_lf(int c)
{
 int after_cr = s_t_paste_after_cr;
 s_t_paste_after_cr = (c == WPE_CR);
 return (c == '\n' && after_cr);
}

/* Whether a paste is streaming, as the decoder sees the bytes.  The readers
   of a paste (g_bracketed_paste) see this same value, except while keys a
   waiting box kept are being given back: each of those carries the state it
   had when it was typed, and the readers see that (e_t_paste_given_back). */
static int s_t_decoder_paste = 0;
/* A kept key is being taken (e_t_typed_take): a paste's end is then noted
   and kept in its place among the keys, not acted on. */
static int s_t_taking_typed = 0;
static int s_t_paste_end_seen = 0;

/**
 * e_t_paste_decoding - Is a paste streaming, as the decoder sees the bytes?
 *
 * What the screen owner asks for a key it keeps: whether the key came inside
 * a paste, not whether the readers' flag says so now.
 */
int e_t_paste_decoding(void)
{
 return s_t_decoder_paste;
}

/**
 * e_t_paste_set - The decoder met the start or the end of a paste.
 * @on: 1 for a paste that starts, 0 for one that ends.
 *
 * The readers' flag follows at once unless keys a box kept are waiting to be
 * given back: their own states set it as each is given.
 */
static void e_t_paste_set(int on)
{
 s_t_decoder_paste = on;
 if (wpe_paint_keys_kept() == 0)
  g_bracketed_paste = on;
}

/**
 * e_t_paste_end_run - A paste's end is reached: act on it.
 *
 * A reader that deferred its repaint paints once now, so a long paste shows
 * up whole at its end instead of being redrawn after every byte.
 * Return: WPE_PASTE_END when a reader asked for the end as a key, else 0.
 */
static int e_t_paste_end_run(void)
{
 void (*hook)(void) = e_paste_end_hook;

 g_bracketed_paste = 0;
 e_paste_end_hook = NULL;
 if (hook)
  hook();
 if (g_paste_end_wanted)
 {
  g_paste_end_wanted = 0;
  return(WPE_PASTE_END);
 }
 return(0);
}

/**
 * e_t_paste_ended - The terminal's end-of-paste marker arrived.
 *
 * The paste is over.  A reader that asked for it gets the end as the key
 * WPE_PASTE_END; everyone else gets the next real key, as before.  While a
 * waiting box takes its keys the end is only noted: it is kept in its place
 * among the keys and acted on where they are given back.
 * @mode: the E_T_READ_* mode of the read that met the marker.
 * Return: the key for the caller of e_t_read_key.
 */
static int e_t_paste_ended(int mode)
{
 int key;

 s_t_decoder_paste = 0;
 if (s_t_taking_typed)
 {
  s_t_paste_end_seen = 1;
  return(0);
 }
 key = e_t_paste_end_run();
 if (key)
  return(key);
 return(e_t_read_key(mode));
}
/* CLICKED events carry no following RELEASED; the press bit accumulated into
   g_mouse_buttons would stay set and any held-button loop in
   we_mouse.c / we_menue.c would wait for ever.  Set when a CLICKED is observed and
   consumed in fk_t_mouse's no-event branch to synthesize the release. */
static int s_t_pending_click_release = 0;
int e_t_initscr(void);
int e_t_kbhit(void);
static int e_t_key_take(int want);
static int e_t_type_ahead_drop(int *pasted);
static void e_t_type_ahead_settle(void);
static int e_t_typed_take(int *key);
static int e_t_paste_given_back(int state);
int e_t_d_switch_out(int sw);
int e_t_switch_screen(int sw);
int e_t_deb_out(FENSTER *f);
int e_s_sys_end();
int e_s_sys_ini();


#ifndef NCURSES
char *key_f[KEYFN], *key_key;
#endif
char *cur_rc, *cur_vs, *cur_nvs, *cur_vvs, cur_attr;
char *att_so, *att_ul, *att_rv, *att_bl, *att_dm, *att_bo;
char *ratt_no, *ratt_so, *ratt_ul, *ratt_rv, *ratt_bl, *ratt_dm, *ratt_bo;
char *beg_scr, *swt_scr, *sav_cur, *res_cur; 
extern char *att_no;
char *col_fg, *col_bg, *spc_st, *spc_in, *spc_bg, *spc_nd;

extern int col_num;
#ifdef NCURSES
chtype sp_chr[NSPCHR];
#else
char *sp_chr[NSPCHR];
#endif

/* Whether the console can display the Unicode "symbol" chrome glyphs (the
   close/zoom title-bar boxes).  Box-drawing and the scrollbar already go
   through ncurses ACS, which ncurses downgrades to the VT100/ASCII line set on
   its own; but the title-bar buttons are written into schirm as raw codepoints
   (U+2715 close, U+25A1/U+25FB zoom, U+25A3 restore) by the shared chrome code,
   and on a non-UTF-8 terminal wcwidth() reports them unprintable so the emit
   loop would blank them -- the buttons would silently vanish.  Detected once
   from the locale; see e_t_detect_unicode().  Defaults to 1 so a build without
   the detection still behaves as before on the common UTF-8 console. */
static int e_t_unicode_term = 1;

/* e_t_detect_unicode - Decide once whether the terminal's encoding is UTF-8,
   from the C locale's CODESET (setlocale(LC_ALL,"") already ran in we_unix.c).
   Anything that is not UTF-8 (the C locale's ANSI_X3.4-1968, ISO-8859-*, a raw
   serial console) takes the ASCII chrome fallback. */
static void e_t_detect_unicode(void)
{
 const char *cs = nl_langinfo(CODESET);
 e_t_unicode_term = (cs != NULL &&
   (strstr(cs, "UTF-8") || strstr(cs, "UTF8") || strstr(cs, "utf8")));
}

/* The decoder of the keyboard's bytes.  It lives as long as the terminal
   session and holds the bytes of a character that has not all arrived. */
static WpeKeyDec s_t_keydec;
/* Join UTF-8 bytes into characters unless the locale's codeset is an 8-bit
   set.  C and POSIX join them too: a UTF-8 terminal under LANG=C is common. */
static int s_t_assemble_utf8 = 1;
/* In an 8-bit locale, the letter of each byte from WPE_KEYDEC_HIGH_FIRST,
   as the locale reads it. */
static int s_t_byte_letters[WPE_KEYDEC_HIGH_BYTES];

/**
 * e_t_learn_byte_letters - Read from the locale which letter each byte
 * above ASCII is in its 8-bit set.
 *
 * What the user gets: a Cyrillic letter typed in a KOI8-R terminal is that
 * letter in the text, the same one the screen shows it as, since the screen
 * is written through the same locale.  A byte the set has no letter for is
 * the replacement character.
 */
static void e_t_learn_byte_letters(void)
{
 int i;
 wint_t letter;

 for (i = 0; i < WPE_KEYDEC_HIGH_BYTES; i++)
 {
  letter = btowc(WPE_KEYDEC_HIGH_FIRST + i);
  if (letter == WEOF)
   s_t_byte_letters[i] = WPE_TEXT_REPLACEMENT;
  else
   s_t_byte_letters[i] = (int)letter;
 }
}

/**
 * e_t_keydec_restart - Start the keyboard decoder over, holding nothing,
 * reading bytes the way the terminal's codeset says.
 *
 * Used where the terminal changes hands, so the decoder always reads an
 * 8-bit locale's bytes as that locale's letters.
 */
static void e_t_keydec_restart(void)
{
 wpe_keydec_reset(&s_t_keydec, s_t_assemble_utf8);
 if (!s_t_assemble_utf8)
  wpe_keydec_set_letters(&s_t_keydec, s_t_byte_letters);
}

/**
 * e_t_detect_codeset - Decide once how the keyboard's bytes are read, from
 * the locale's codeset, and start the decoder.
 *
 * What the user gets: a terminal in an 8-bit locale (Latin-1, KOI8) has
 * every byte it types taken as the letter it is in that locale, and any
 * other terminal has the bytes of a letter joined into that letter.
 */
static void e_t_detect_codeset(void)
{
 s_t_assemble_utf8 = !wpe_keydec_codeset_is_8bit(nl_langinfo(CODESET), (int)MB_CUR_MAX);
 if (!s_t_assemble_utf8)
  e_t_learn_byte_letters();
 e_t_keydec_restart();
}

/* e_t_chrome_ascii - ASCII stand-in for a Unicode chrome symbol glyph, for a
   terminal that cannot show it.  Returns 0 when cp is not a known chrome glyph,
   so ordinary text keeps its normal (wcwidth-guarded) path.  The stand-ins read
   as their action: 'x' close, '^' zoom/maximize, 'v' restore. */
static int e_t_chrome_ascii(int cp)
{
 switch (cp)
 {
  case 0x2715:           return 'x';   /* close box (multiplication X) */
  case 0x25A1:                         /* white square (console zoom) */
  case 0x25FB:           return '^';   /* white medium square (X11 zoom) */
  case 0x25A3:           return 'v';   /* square with inner square (restore) */
  case 0x1F512:          return '#';   /* lock (read-only file title bar) */
  case 0x2699:           return '%';   /* gear (tool/output pane title bar) */
  default:               return 0;
 }
}

extern int cur_x, cur_y;
extern struct termios otermio, ntermio, ttermio;
#ifdef TERMCAP
char area[315];
char *ap = area;
char tcbuf[1024];
char *tc_screen;
char *tgetstr();
int tgetnum();
char *tgoto();
#define tigetstr(k) tgetstr(k, &ap)

#define term_move(x,y) e_putp(tgoto(cur_rc, x, y))
#define term_refresh() e_t_flush()
#else
/* Because term.h defines "buttons" it messes up we_gpm.c if in edit.h */
#include <term.h>

/* AIX requires that tparm has 10 arguments. */
#define tparm1(a,b) tparm((a), (b), 0, 0, 0, 0, 0, 0, 0, 0)
#define tparm2(a,b,c) tparm((a), (b), (c), 0, 0, 0, 0, 0, 0, 0)

#ifdef NCURSES
#define term_move(x,y) move(y, x)
#define term_refresh() e_t_flush()
#else
#define term_move(x,y) e_putp(tparm2(cur_rc, y, x))
#define term_refresh() e_t_flush()
#endif
#endif

int WpeGpmMouseInit(void);

/**
 * e_t_repaint_resized - The terminal's repaint of the desk after a resize.
 *
 * Every window's saved view describes the old grid, and the terminal's
 * repaint does not rebuild them (the graphical displays' does), so they are
 * freed first; the repaint opens fresh ones.  Called only by the layout
 * owner's walk.
 */
static void e_t_repaint_resized(void)
{
 if (WpeEditor == NULL)
  return;
 e_free_all_pics(WpeEditor);
 e_repaint_desk(WpeEditor->f[WpeEditor->mxedt]);
}

int WpeDllInit(int *argc, char **argv)
{
 fk_u_cursor = fk_t_cursor;
 fk_u_cursor_shown = fk_t_cursor_shown;
 fk_u_locate = fk_t_locate;
 e_u_d_switch_out = e_t_d_switch_out;
 e_u_switch_screen = e_t_switch_screen;
 e_u_deb_out = e_t_deb_out;
 e_u_key_take = e_t_key_take;
 e_u_handed_key = e_t_handed_key;
 e_u_type_ahead_drop = e_t_type_ahead_drop;
 e_u_type_ahead_settle = e_t_type_ahead_settle;
 e_u_typed_take = e_t_typed_take;
 e_u_paste_given_back = e_t_paste_given_back;
 e_u_s_sys_end = e_s_sys_end;
 e_u_s_sys_ini = e_s_sys_ini;
 e_u_refresh = e_t_refresh;
 e_u_getch = e_t_getch;
 e_u_sys_ini = e_t_sys_ini;
 e_u_sys_end = e_t_sys_end;
 e_u_system = e_t_system;
 e_u_palette_rgb = e_palette_rgb_unknown;   /* the terminal's colours are the user's own */
 e_u_key_facts = e_t_key_facts;
 e_u_focus_editor = WpeNullFunction;   /* the terminal already has the keyboard */
 e_u_raise_editor = WpeNullFunction;   /* the terminal has no window to raise */
 fk_u_putchar = fk_t_putchar;
 e_clip_os_set = e_clip_t_os_set;   /* ^C / ^Ins -> OS clipboard via OSC 52 */
 e_clip_os_get = e_clip_os_get_none;   /* a terminal cannot read the system's selection: Paste uses the editor's clipboard */
 e_u_serve_display = WpeNullFunction;   /* the console has no expose or resize event to answer while a command runs */
 e_u_repaint_resized = e_t_repaint_resized;
#ifdef HAVE_LIBGPM
 if (WpeGpmMouseInit() == 0)
 {
  fk_mouse = WpeGpmMouse;
  fk_u_grab_pointer = WpeGpmGrabPointer;
  fk_u_hold_wait = WpeGpmHoldWait;
 }
 else
#endif
 {
  fk_mouse = fk_t_mouse;
  fk_u_grab_pointer = fk_t_grab_pointer;
  fk_u_hold_wait = fk_t_hold_wait;
 }
 WpeMouseChangeShape = (void (*)(WpeMouseShape))WpeNullFunction;
 WpeMouseRestoreShape = WpeNullFunction;
 WpeDisplayEnd = e_t_terminal_release;
#if WPE_HAS_LINUX_CONSOLE
 u_bioskey = WpeLinuxBioskey;
#else
 u_bioskey = WpeZeroFunction;
#endif
 e_t_initscr();
 if (col_num > 0)
 {
  e_pr_u_col_kasten = e_pr_x_col_kasten;
  e_frb_u_menue = e_frb_x_menue;
  e_s_u_clr = e_s_x_clr;
  e_n_u_clr = e_n_x_clr;
 }
 else
 {
  e_pr_u_col_kasten = e_pr_t_col_kasten;
  e_frb_u_menue = e_frb_t_menue;
  e_s_u_clr = e_s_t_clr;
  e_n_u_clr = e_n_t_clr;
 }
 MCI = 7;
 MCA = 11;
 RD1 = '\01';
 RD2 = '\02';
 RD3 = '\03';
 RD4 = '\04';
 RD5 = '\05';
 RD6 = '\06';
 RE1 = '\01';
 RE2 = '\02';
 RE3 = '\03';
 RE4 = '\04';
 RE5 = '\05';
 RE6 = '\06';
 WBT = '\13';
 ctree[0] = "\11\12\07";   /*  07 -> 30  */
 ctree[1] = "\11\12\12";	/*  11 -> 16  */
 ctree[2] = "\11\07\12";   /*  12 -> 22  */
 ctree[3] = "\10\12\12";   /*  10 -> 25  */
 ctree[4] = "\11\12\12";
/*
 RD1 = '+';
 RD2 = '+';
 RD3 = '+';
 RD4 = '+';
 RD5 = '-';
 RD6 = '|';
*//*
 RE1 = '.';
 RE2 = '.';
 RE3 = '.';
 RE4 = '.';
 RE5 = '.';
 RE6 = ':';
 WBT = '#';
 ctree[0] = "|__";
 ctree[1] = "|__";
 ctree[2] = "|__";
 ctree[3] = "|__";
 ctree[4] = "|__";
*/
 return 0;
}

char *init_key(char *key)
{
 char *tmp, *keystr;

 tmp = (char *) tigetstr(key);
 if (tmp == NULL || tmp == ((char *) -1))
  return(NULL);
 else
 {
  keystr = MALLOC(strlen(tmp)+1);
  strcpy(keystr, tmp);
 }
 return(keystr);
}

#ifndef NCURSES
char *init_kkey(char *key)
{
 char *tmp;
 int i;

 tmp = init_key(key);
 if (tmp == NULL)
  return(NULL);
 if (!key_key)
 {
  key_key = MALLOC(2);
  key_key[0] = tmp[1];
  key_key[1] = '\0';
  return(tmp);
 }
 else
 {
  for (i = 0; key_key[i] != '\0'; i++)
   if (key_key[i] == tmp[1])
    return(tmp);
  key_key = REALLOC(key_key, i + 2);
  key_key[i] = tmp[1];
  key_key[i + 1] = '\0';
 }
 return(tmp);
}
#endif

char *init_spchr(char c)
{
 int i;
 char *pt = NULL;

 if (!spc_st || !spc_bg || !spc_nd)
  return(NULL);
 for (i = 0; spc_st[i] && spc_st[i+1] && spc_st[i] != c; i+=2)
  ;
 if (spc_st[i] && spc_st[i+1])
 {
  pt = wpe_fmt_dup("%s%c%s", spc_bg, spc_st[i+1], spc_nd);
 }
 return(pt);
}

int init_cursor()
{
#ifndef TERMCAP
   if (!(cur_rc = init_key("cup")))
    return(-1);
   if ((col_fg = init_key("setaf")) && (col_bg = init_key("setab")))
   { /* terminfo 10.2.x color code */
    if ((col_num = tigetnum("colors")) < 0) col_num = 8;
   }
   else if ((col_fg = init_key("setf")) && (col_bg = init_key("setb")))
   { /* Older terminfo color code */
    if((col_num = tigetnum("colors")) < 0) col_num = 8;
   }
   else
   { /* No colors */
    if(col_fg) {  free(col_fg);  col_fg = NULL;   }
    if(col_bg) {  free(col_bg);  col_bg = NULL;   }
   }

   spc_st = init_key("acsc");
   spc_in = init_key("enacs");
   spc_bg = init_key("smacs");
   spc_nd = init_key("rmacs");
   att_no = init_key("sgr0");
   att_so = init_key("smso");
   att_ul = init_key("smul");
   att_rv = init_key("rev");
   att_bl = init_key("blink");
   att_dm = init_key("dim");
   att_bo = init_key("bold");
   ratt_no = init_key("sgr0");
   ratt_so = init_key("rmso");
   ratt_ul = init_key("rmul");
   ratt_rv = init_key("sgr0");
   ratt_bl = init_key("sgr0");
   ratt_dm = init_key("sgr0");
   ratt_bo = init_key("sgr0");
   beg_scr = init_key("smcup");
   swt_scr = init_key("rmcup");
   sav_cur = init_key("sc");
   res_cur = init_key("rc");

#ifndef NCURSES
   key_f[0] = init_kkey("kf1");
   key_f[1] = init_kkey("kf2");
   key_f[2] = init_kkey("kf3");
   key_f[3] = init_kkey("kf4");
   key_f[4] = init_kkey("kf5");
   key_f[5] = init_kkey("kf6");
   key_f[6] = init_kkey("kf7");
   key_f[7] = init_kkey("kf8");
   key_f[8] = init_kkey("kf9");
   key_f[9] = init_kkey("kf10");
   key_f[10] = init_kkey("kcuu1");
   key_f[11] = init_kkey("kcud1");
   key_f[12] = init_kkey("kcub1");
   key_f[13] = init_kkey("kcuf1");
   key_f[14] = init_kkey("kich1");
   key_f[15] = init_kkey("khome");
   key_f[16] = init_kkey("kpp");
   if(!(key_f[17] = init_kkey("kdch1"))) key_f[17] = "\177";
   key_f[18] = init_kkey("kend");
   key_f[19] = init_kkey("knp");
   key_f[20] = init_kkey("kbs");
   key_f[21] = init_kkey("khlp");
   key_f[22] = init_kkey("kll");
   key_f[23] = init_kkey("kf17");
   key_f[24] = init_kkey("kf18");
   key_f[25] = init_kkey("kf19");
   key_f[26] = init_kkey("kf20");
   key_f[27] = init_kkey("kf21");
   key_f[28] = init_kkey("kf22");
   key_f[29] = init_kkey("kf23");
   key_f[30] = init_kkey("kf24");
   key_f[31] = init_kkey("kf25");
   key_f[32] = init_kkey("kf26");
   key_f[33] = init_kkey("kPRV");
   key_f[34] = init_kkey("kNXT");
   key_f[35] = init_kkey("kLFT");
   key_f[36] = init_kkey("kRIT");
   key_f[37] = init_kkey("kHOM");
   key_f[38] = init_kkey("kri");
   key_f[39] = init_kkey("kEND");
   key_f[40] = init_kkey("kind");
   key_f[41] = init_kkey("kext");
#endif

#else

   if(!(cur_rc = init_key("cm"))) return(-1);
   if((col_fg = init_key("Sf")) && (col_bg = init_key("Sb")))
   {  if((col_num = tgetnum("Co")) < 0) col_num = 8;  }
   else
   {  if(col_fg) {  free(col_fg);  col_fg = NULL;   }
      if(col_bg) {  free(col_bg);  col_bg = NULL;   }
   }
   spc_st = init_key("ac");
   spc_in = init_key("eA");
   spc_bg = init_key("as");
   spc_nd = init_key("ae");
   att_no = init_key("me");
   att_so = init_key("so");
   att_ul = init_key("us");
   att_rv = init_key("mr");
   att_bl = init_key("mb");
   att_dm = init_key("mh");
   att_bo = init_key("md");
   ratt_no = init_key("me");
   ratt_so = init_key("se");
   ratt_ul = init_key("ue");
   ratt_rv = init_key("me");
   ratt_bl = init_key("me");
   ratt_dm = init_key("me");
   ratt_bo = init_key("me");
   beg_scr = init_key("ti");
   swt_scr = init_key("te");
   sav_cur = init_key("sc");
   res_cur = init_key("rc");

   key_f[0] = init_kkey("k1");
   key_f[1] = init_kkey("k2");
   key_f[2] = init_kkey("k3");
   key_f[3] = init_kkey("k4");
   key_f[4] = init_kkey("k5");
   key_f[5] = init_kkey("k6");
   key_f[6] = init_kkey("k7");
   key_f[7] = init_kkey("k8");
   key_f[8] = init_kkey("k9");
   key_f[9] = init_kkey("k;");
   key_f[10] = init_kkey("ku");
   key_f[11] = init_kkey("kd");
   key_f[12] = init_kkey("kl");
   key_f[13] = init_kkey("kr");
   key_f[14] = init_kkey("kI");
   key_f[15] = init_kkey("kh");
   key_f[16] = init_kkey("kP");
   key_f[17] = init_kkey("kD");
   key_f[18] = init_kkey("@7");
   key_f[19] = init_kkey("kN");
   key_f[20] = init_kkey("kb");
   key_f[21] = init_kkey("%1");
   key_f[22] = init_kkey("kH");
   key_f[23] = init_kkey("F7");
   key_f[24] = init_kkey("F8");
   key_f[25] = init_kkey("F9");
   key_f[26] = init_kkey("FA");
   key_f[27] = init_kkey("FB");
   key_f[28] = init_kkey("FC");
   key_f[29] = init_kkey("FD");
   key_f[30] = init_kkey("FE");
   key_f[31] = init_kkey("FF");
   key_f[32] = init_kkey("FG");
   key_f[33] = init_kkey("%e");
   key_f[34] = init_kkey("%c");
   key_f[35] = init_kkey("#4");
   key_f[36] = init_kkey("%i");
   key_f[37] = init_kkey("#2");
   key_f[38] = init_kkey("kR");
   key_f[39] = init_kkey("*7");
   key_f[40] = init_kkey("kF");
   key_f[41] = init_kkey("@1");
#endif
#ifdef NCURSES
   sp_chr[0] = ' ';
   sp_chr[1] = ACS_ULCORNER;
   sp_chr[2] = ACS_URCORNER;
   sp_chr[3] = ACS_LLCORNER;
   sp_chr[4] = ACS_LRCORNER;
   sp_chr[5] = ACS_HLINE;
   sp_chr[6] = ACS_VLINE;
   /* Scrollbar track/thumb: use the shaded board (ACS_CKBOARD, the CP437
      stipple) for the track and the solid block (ACS_BLOCK) for the thumb,
      mirroring the X11/Xft look (U+2591 light shade + U+2588 full block).
      The old ACS_S9 (a thin scan line, rendered as a column of 's' on
      terminals that lack the alt charset) and ACS_DIAMOND thumb looked
      broken on the Linux console.  CKBOARD/BLOCK exist in every VGA/console
      font, so the scrollbar reads as a real shaded gutter with a solid
      slider with no special font. */
   sp_chr[7] = ACS_CKBOARD;
   sp_chr[8] = ACS_VLINE;
   sp_chr[9] = ACS_VLINE;
   sp_chr[10] = ACS_CKBOARD;
   sp_chr[11] = ACS_BLOCK;
   sp_chr[12] = ' ';
#else
   sp_chr[0] = "";
   if(!(sp_chr[1] = init_spchr('l'))) sp_chr[1] = "+";
   if(!(sp_chr[2] = init_spchr('k'))) sp_chr[2] = "+";
   if(!(sp_chr[3] = init_spchr('m'))) sp_chr[3] = "+";
   if(!(sp_chr[4] = init_spchr('j'))) sp_chr[4] = "+";
   if(!(sp_chr[5] = init_spchr('q'))) sp_chr[5] = "-";
   if(!(sp_chr[6] = init_spchr('x'))) sp_chr[6] = "|";
   if(!(sp_chr[7] = init_spchr('w'))) sp_chr[7] = "_";
   if(!(sp_chr[8] = init_spchr('t'))) sp_chr[8] = "|";
   if(!(sp_chr[9] = init_spchr('m'))) sp_chr[9] = "|";
   if(!(sp_chr[10] = init_spchr('q'))) sp_chr[10] = "_";
   if(!(sp_chr[11] = init_spchr('`'))) sp_chr[11] = "#";
   if(!(sp_chr[12] = init_spchr('a'))) sp_chr[12] = " ";
#endif
   return(0);
}

/**
 * e_t_adopt_tty_modes - Tell ncurses which terminal modes the editor runs in.
 *
 * The editor sets its own keyboard modes with tcsetattr (every key arrives as
 * a byte: no signals for Ctrl-C, Ctrl-Z or Ctrl-\, no flow control on Ctrl-S
 * and Ctrl-Q), and ncurses does not see that.  Its saved "program mode" is
 * still the one cbreak() made, with the signal and flow keys on, and every
 * return from a compile, a run, a shell or a debugger restores that one.
 * Calling this right after the editor's own tcsetattr makes ncurses save the
 * modes as they are now, so a Ctrl-\ after F9 is still a key and not a quit
 * without saving.  The same saved modes come back when the editor is stopped
 * and continued (Ctrl-Z from outside, kill -TSTP / -CONT).
 *
 * Called once, after initscr: the modes the editor puts back after a tool are
 * read from the terminal at the moment it leaves, so they are these same ones.
 */
static void e_t_adopt_tty_modes(void)
{
#ifdef NCURSES
 def_prog_mode();
#endif
}

#if !defined(TERMCAP) && defined(NCURSES)
/* The largest size curses takes from the environment: it cuts anything
   larger to this per side, so a bigger terminal is reached by growing the
   screen after the start, never by the environment. */
#define E_T_ENV_SIZE_MAX 512

/* Room for the digits of a screen size in the environment. */
#define E_T_SIZE_TEXT 16

/* The environment variables ncurses reads for a terminal's size, as the
   user had them: set while the editor tells curses the size to start on,
   put back after, so no program the editor starts inherits that size and a
   later resize of the terminal is followed again. */
typedef struct {
 char *user_lines;
 char *user_columns;
} E_T_SIZE_ENV;

/**
 * e_t_tty_size - The size of the terminal as the kernel reports it.
 * @cols: @rows: receive the columns and rows.
 * Return: 1 when a terminal answered, 0 otherwise.
 */
static int e_t_tty_size(int *cols, int *rows)
{
 struct winsize ws;

 if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0 &&
     ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) != 0)
  return 0;
 if (ws.ws_col == 0 || ws.ws_row == 0)
  return 0;
 *cols = ws.ws_col;
 *rows = ws.ws_row;
 return 1;
}

/**
 * e_t_size_env_save - Remember the user's LINES and COLUMNS.
 */
static void e_t_size_env_save(E_T_SIZE_ENV *saved)
{
 const char *env_lines = getenv("LINES");
 const char *env_columns = getenv("COLUMNS");

 saved->user_lines = env_lines ? strdup(env_lines) : NULL;
 saved->user_columns = env_columns ? strdup(env_columns) : NULL;
}

/**
 * e_t_size_env_put_back - Give LINES and COLUMNS back as they were,
 * unset when the user had not set them.
 */
static void e_t_size_env_put_back(E_T_SIZE_ENV *saved)
{
 if (saved->user_lines)
  setenv("LINES", saved->user_lines, 1);
 else
  unsetenv("LINES");
 if (saved->user_columns)
  setenv("COLUMNS", saved->user_columns, 1);
 else
  unsetenv("COLUMNS");
 free(saved->user_lines);
 free(saved->user_columns);
 saved->user_lines = saved->user_columns = NULL;
}

/**
 * e_t_asked_size - The size the terminal asks the editor for.
 * @cols: @rows: receive it: the user's LINES and COLUMNS when they set both,
 * the kernel's terminal size when it answers, the usual 80 x 24 otherwise.
 */
static void e_t_asked_size(int *cols, int *rows)
{
 const char *env_lines = getenv("LINES");
 const char *env_columns = getenv("COLUMNS");
 int env_rows = env_lines ? atoi(env_lines) : 0;
 int env_cols = env_columns ? atoi(env_columns) : 0;

 *cols = WPE_GRID_START_COLS;
 *rows = WPE_GRID_START_ROWS;
 if (env_rows > 0 && env_cols > 0)
 {
  *cols = env_cols;
  *rows = env_rows;
 }
 else if (!e_t_tty_size(cols, rows))
 {
  *cols = WPE_GRID_START_COLS;
  *rows = WPE_GRID_START_ROWS;
 }
}

/**
 * e_t_env_size - A size curses takes from the environment.
 */
static int e_t_env_size(int size)
{
 return size > E_T_ENV_SIZE_MAX ? E_T_ENV_SIZE_MAX : size;
}

/**
 * e_t_newterm_at - Start curses on a size named by the environment.
 * @cols: @rows: the size to start on.
 *
 * The user's own LINES and COLUMNS are put back before this returns, so no
 * compiler or shell the editor starts inherits them, and a later resize of
 * the terminal is followed again.
 * Return: 1 when curses runs, 0 when even this size was refused.
 */
static int e_t_newterm_at(int cols, int rows)
{
 E_T_SIZE_ENV saved;
 char rows_text[E_T_SIZE_TEXT];
 char cols_text[E_T_SIZE_TEXT];
 int started;

 e_t_size_env_save(&saved);
 if (WPE_FMT_WHOLE(rows_text, "%d", rows) != WPE_FMT_OK ||
     WPE_FMT_WHOLE(cols_text, "%d", cols) != WPE_FMT_OK)
 {
  e_t_size_env_put_back(&saved);
  return 0;
 }
 setenv("LINES", rows_text, 1);
 setenv("COLUMNS", cols_text, 1);
 started = newterm(NULL, stdout, stdin) != NULL;
 e_t_size_env_put_back(&saved);
 return started;
}

/**
 * e_t_halve_towards - Half of a size, never below the size curses has.
 */
static int e_t_halve_towards(int size, int held)
{
 size /= 2;
 return size < held ? held : size;
}

/**
 * e_t_grow_to - Grow curses towards a size it did not start on.
 * @cols: @rows: the size asked for.
 * @held_cols: @held_rows: the size curses has, which it keeps when it refuses
 * every rung.
 *
 * Asks for the size, then half of it, and so on: a refusal leaves curses as
 * it was.  What the user gets: an editor on the largest screen the machine
 * holds, instead of the library's own refusal to start at all.
 */
static void e_t_grow_to(int cols, int rows, int held_cols, int held_rows)
{
 while (cols > held_cols || rows > held_rows)
 {
  if (resizeterm(rows, cols) == OK)
   return;
  cols = e_t_halve_towards(cols, held_cols);
  rows = e_t_halve_towards(rows, held_rows);
 }
}

/**
 * e_t_open_screen - Start curses, also on a terminal too large for it.
 *
 * curses holds three screens of its own, so a very large terminal can be more
 * than the memory holds: asked for that size straight away, curses refuses to
 * start and the editor ends with the library's own sentence.  Starting on a
 * size curses always takes and growing it from there leaves the user with an
 * editor on the largest screen the machine holds.  A screen that ends up
 * smaller than the terminal is cut by curses, and the editor says so once.
 *
 * curses is never told more than the terminal has.  On a terminal below the
 * grid's floor the editor draws on the floor's grid and curses cuts it.  Told
 * the floor instead, curses writes lines wider than the terminal, which the
 * terminal wraps and scrolls, and the editor loses its own screen.
 *
 * A refused start is never asked for.  The first newterm names a size cut to
 * the largest one curses reads from the environment (E_T_ENV_SIZE_MAX a
 * side), and curses always holds that: its own three screens of it are a few
 * megabytes on a machine that runs the editor at all.  There is therefore no
 * smaller second start to fall back on, and nobody reads curses' "cannot
 * initialize terminal type" because of a size: the worst a large terminal
 * gives is an editor on a smaller screen that says so, and a terminal that
 * grows later is followed again.
 *
 * Return: 0 when curses runs.  When it cannot start at all (no terminal of
 * this name, no memory for its own tables), the library's own sentence is
 * printed and the editor ends, as it always did.
 */
static int e_t_open_screen(void)
{
 int asked_cols, asked_rows, cols, rows;

 e_t_asked_size(&asked_cols, &asked_rows);
 cols = asked_cols;
 rows = asked_rows;
 wpe_grid_fit(&cols, &rows);
 if (cols > asked_cols)
  cols = asked_cols;
 if (rows > asked_rows)
  rows = asked_rows;
 if (!e_t_newterm_at(e_t_env_size(cols), e_t_env_size(rows)))
 {
  initscr();           /* fails the same way and ends with curses' sentence */
  return 0;
 }
 if (cols > COLS || rows > LINES)
  e_t_grow_to(cols, rows, COLS, LINES);
 if (COLS < asked_cols || LINES < asked_rows)
  wpe_grid_note_clamp(asked_cols, asked_rows, COLS, LINES);
 wpe_ui_trace("curses runs at %dx%d, terminal asked %dx%d", COLS, LINES,
              asked_cols, asked_rows);
 return 0;
}

/**
 * e_t_curses_size - The size curses really has.
 * @cols: @rows: the size the terminal reported, replaced by curses' own: a
 * start curses had to cut down leaves the terminfo numbers naming the
 * terminal, not the screen the editor draws on.
 */
static void e_t_curses_size(int *cols, int *rows)
{
 if (COLS > 0 && LINES > 0)
 {
  *cols = COLS;
  *rows = LINES;
 }
}
#endif

/**
 * e_t_start_grid - Give the editor its first grid, the terminal's size.
 *
 * What the user gets: the editor starts on the terminal's size, or a smaller
 * one it says so about; if there is no memory even for 80 x 24 it ends with
 * a sentence on the restored terminal.
 */
static void e_t_start_grid(void)
{
 int cols, rows;

 e_begscr(&cols, &rows);
#if !defined(TERMCAP) && defined(NCURSES)
 e_t_curses_size(&cols, &rows);
#endif
 if (e_screen_start(cols, rows) == 0)
  return;
#if !defined(TERMCAP) && defined(NCURSES)
 endwin();
#endif
 fprintf(stderr, "xwpe: no memory for a screen of %d x %d\n",
         WPE_GRID_START_COLS, WPE_GRID_START_ROWS);
 exit(1);
}

/**
 * e_t_refuse_unaddressable_terminal - End the editor on a terminal it cannot
 * address.
 *
 * What the user gets: a terminal with no cursor addressing (TERM=dumb) is
 * told so in one line and left as it was; it is asked before any mode is
 * switched on, so it never receives mouse, paste, pointer-shape or keyboard
 * protocol sequences it cannot read.
 */
static void e_t_refuse_unaddressable_terminal(void)
{
 if (init_cursor())
 {
  printf("Terminal Not in the right mode\n");
  e_exit(1);
 }
}

int e_t_initscr()
{
 int ret, i, k;

 e_t_detect_unicode();
 e_t_detect_codeset();
 ret = tcgetattr(1, &otermio); /* save old settings */
 /* The settings a handler puts back are saved: from here a signal that ends
    the editor gives the terminal back (the string it writes is built below,
    and until then it writes nothing). */
 WpeDisplayReleaseFromHandler = e_t_terminal_release_from_handler;
/*
 if(ret)
 {
  printf("Error in Terminal Initialisation Code: %d\n", ret);
  printf("c_iflag = %o, c_oflag = %o, c_cflag = %o,\n",
    otermio.c_iflag, otermio.c_oflag, otermio.c_cflag);
  printf("c_lflag = %o, c_line = %o, c_cc = {\"\\%o\\%o\\%o\\%o\\%o\\%o\\%o\\%o\"}\n",
    otermio.c_lflag, otermio.c_line, otermio.c_cc[0], otermio.c_cc[1], 
    otermio.c_cc[2], otermio.c_cc[3], otermio.c_cc[4], otermio.c_cc[5], 
    otermio.c_cc[6], otermio.c_cc[7]);
  WpeExit(1);
 }
*/
#ifndef TERMCAP
 /* initscr() sets the global stdscr itself; do not assign to it -- a
    reentrant-built ncursesw (e.g. openSUSE) makes stdscr a non-lvalue macro. */
#ifdef NCURSES
 e_t_open_screen();
#else
 if (initscr()==(WINDOW *)ERR) exit(27);
#endif
 e_t_refuse_unaddressable_terminal();
#ifdef NCURSES
 cbreak();
 noecho();
 nonl();
 intrflush(stdscr,FALSE);
 keypad(stdscr,TRUE);
 /* Deliver a bare Esc after 25ms instead of the ~1s default, so a single
    Esc closes dialogs/menus (no 3-press workaround that can be misread as
    an escape sequence and spin the File Manager). */
 set_escdelay(25);
#if MOUSE
 mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);
 mouseinterval(MOUSE_INTERVAL_MS);
#endif
 e_t_release_string_publish();   /* before the first mode goes on */
 e_t_private_modes_on();
 e_t_install_suspend_handler();
#endif
 if (has_colors())
 {
  int ncol;
  start_color();
  /* Only the 16x16 base pairs are ever selected (fk_colset uses bg,fg 0..15),
     so cap the init at 16 -- never COLORS, which is 16777216 on a direct-colour
     terminal and would loop forever. */
  ncol = COLORS < 16 ? COLORS : 16;
  for (i = 0; i < ncol; i++)
  {
   for (k = 0; k < ncol; k++)
   {
    if (i != 0 || k != 0)
    {
     init_pair(i * 8 + k, k, i);
    }
   }
  }
  e_t_truecolor_detect();
 }
#endif
 e_t_start_grid();
#ifdef TERMCAP
 e_t_refuse_unaddressable_terminal();
#endif
 tcgetattr(0, &ntermio);
 ntermio.c_iflag = 0;            /* setup new settings */
 ntermio.c_oflag = 0;
 ntermio.c_lflag = 0;
 ntermio.c_cc[VMIN] = 1;
 ntermio.c_cc[VTIME] = 0;
#ifdef VSWTCH
 ntermio.c_cc[VSWTCH] = 0;
#endif
 tcsetattr(0, TCSADRAIN, &ntermio);
 e_t_adopt_tty_modes();
 if (spc_in) e_putp(spc_in);
 return(0);
}

int svflgs, kbdflgs;

/**
 * e_begscr - The size of the terminal.
 * @cols: receives the columns (the usual 80 when the terminal says nothing).
 * @rows: receives the rows (24 likewise).
 *
 * The grid owner takes the size; this only reads it.
 */
int e_begscr(int *cols, int *rows)
{
 int lns, col;

 *cols = WPE_GRID_START_COLS;
 *rows = WPE_GRID_START_ROWS;
 kbdflgs = fcntl( 0, F_GETFL, 0 );
#ifndef TERMCAP
#ifndef NCURSES
 setupterm((char *)0, 1, (int *)0);
#endif
 if ((lns = tigetnum("lines")) > 0)
  *rows = lns;
 if ((col = tigetnum("cols")) > 0)
  *cols = col;
#else
 if ((tc_screen = getenv("TERM")) == NULL)
  e_exitm("Environment variable TERM not defined!", 1);
 if ((tgetent(tcbuf, tc_screen)) != 1)
  e_exitm("Unknown terminal type!", 1);
 if ((lns = tgetnum("li")) > 0)
  *rows = lns;
 if ((col = tgetnum("co")) > 0)
  *cols = col;
#endif
 return(0);
}

#define fk_putp(p) ( p ? e_putp(p) : e_putp(att_no) )

/**
 * e_t_bracketed_paste_enable - Ask the terminal to mark pasted text.
 *
 * With bracketed paste on, text the user pastes arrives wrapped in
 * ESC[200~ ... ESC[201~ and is inserted literally, instead of the pasted
 * bytes running the Enter/Esc/commands they contain (a pasted key ending in a
 * newline would otherwise confirm or cancel a dialog).  Called at startup and
 * every time the editor takes the terminal back from a child.
 */
static void e_t_bracketed_paste_enable(void)
{
#ifdef NCURSES
 printf(TERM_BRACKETED_PASTE_ON);
 fflush(stdout);
#endif
}

/**
 * e_t_bracketed_paste_disable - Leave bracketed paste as the terminal had it.
 *
 * A child process (a shell, a compiler asking a question) that inherits the
 * mode would see pasted text arrive wrapped in markers it does not understand
 * and print them as "^[[200~" garbage; the same holds for the terminal after
 * the editor exits.
 */
static void e_t_bracketed_paste_disable(void)
{
#ifdef NCURSES
 printf(TERM_BRACKETED_PASTE_OFF);
 fflush(stdout);
#endif
}

/* What the terminal said about its keyboard protocols, or
   E_T_KEYS_UNKNOWN until it does.  Kept for the key-codes view. */
static int e_t_kitty_flags = E_T_KEYS_UNKNOWN;
static int e_t_mok_level = E_T_KEYS_UNKNOWN;

/**
 * e_t_is_linux_console - Is the keyboard a bare Linux console's?
 *
 * Asked once, when the terminal is set up.  The console has no keyboard
 * protocol and its parser would print the tail of an unknown private
 * sequence, so nothing is sent to it.
 * Return: 1 on a Linux virtual console, 0 anywhere else.
 */
static int e_t_is_linux_console(void)
{
 static int probed = 0, console = 0;

 if (!probed)
 {
#if WPE_HAS_LINUX_CONSOLE
  console = WpeLinuxIsConsole();
#endif
  probed = 1;
 }
 return(console);
}

/**
 * e_t_keyboard_protocol_on - Ask the terminal for unambiguous key reports.
 *
 * With xterm's modifyOtherKeys and kitty's keyboard protocol on, Ctrl-Shift
 * letters, Ctrl-Tab, Esc at once and the other chords a legacy terminal
 * cannot tell apart arrive as reports e_t_csi_key reads (we_keymap.c).  A
 * terminal that knows neither drops the sequences and keeps sending the
 * legacy bytes, which are read as before.  The first call also asks the
 * terminal which it speaks; the replies are read as events, never waited
 * for.
 */
static void e_t_keyboard_protocol_on(void)
{
 static int asked = 0;

 if (e_t_is_linux_console())
  return;
 fputs(E_T_KEYS_ON_STR, stdout);
 if (!asked)
 {
  fputs(E_T_KEYS_KITTY_QUERY E_T_KEYS_MOK_QUERY, stdout);
  asked = 1;
 }
 fflush(stdout);
}

/**
 * e_t_keyboard_protocol_off - Give the keyboard back as the shell had it.
 *
 * Pops the editor's kitty entry and resets modifyOtherKeys to the terminal's
 * own setting.  Done while the editor's screen is still the active one: the
 * alternate and the main screen keep separate stacks, so a pop after leaving
 * would remove the shell's entry.
 */
static void e_t_keyboard_protocol_off(void)
{
 if (e_t_is_linux_console())
  return;
 fputs(E_T_KEYS_OFF_STR, stdout);
 fflush(stdout);
}

/**
 * e_t_private_modes_on - Switch on what the editor needs from the terminal.
 *
 * The one place the terminal's private modes are set: mouse tracking, then
 * bracketed paste, then the keyboard protocol, in the order a terminal that
 * resets one mode when another changes needs.  Used when the editor starts
 * and whenever it takes the terminal back from a program.  The terminal's
 * own screen switch must already be flushed.
 */
static void e_t_private_modes_on(void)
{
#ifdef NCURSES
 s_t_private_modes_set = 1;
#if MOUSE
 e_mouse_tracking_enable();
#endif
 e_t_bracketed_paste_enable();
 e_t_keyboard_protocol_on();
#endif
}

/**
 * e_t_private_modes_off - Give the terminal back its modes.
 *
 * The reverse of e_t_private_modes_on, run before the editor leaves its
 * screen: the keyboard protocol first, then bracketed paste, then the mouse.
 * A program started from the editor, the shell after a quit and the user's
 * prompt see an ordinary terminal.  What was never switched on is not
 * switched off: a terminal the editor refused at start gets no mode
 * sequence at all.
 */
static void e_t_private_modes_off(void)
{
#ifdef NCURSES
 if (!s_t_private_modes_set)
  return;
 s_t_private_modes_set = 0;
 e_t_keyboard_protocol_off();
 e_t_bracketed_paste_disable();
#if MOUSE
 e_mouse_tracking_disable();
#endif
#endif
}

#ifdef NCURSES
static struct sigaction e_t_ncurses_tstp;
static struct sigaction e_t_our_tstp;

/**
 * e_t_on_suspend - The editor is stopped (SIGTSTP): give the shell its
 * modes, and take them again when it continues.
 * @sig: SIGTSTP.
 *
 * ncurses' own handler ends the screen but knows nothing of the private
 * modes, so a stopped editor left the shell with mouse reports, paste
 * markers and the keyboard protocol on.  This writes the modes off, lets
 * ncurses' handler stop the process, and writes them on when that call
 * returns, which is when the process continues.  Only write() is used.
 */
static void e_t_on_suspend(int sig)
{
 ssize_t n;

 n = write(STDOUT_FILENO, E_T_PRIVATE_MODES_OFF_STR,
           sizeof E_T_PRIVATE_MODES_OFF_STR - 1);
 (void)n;
 e_t_ncurses_tstp.sa_handler(sig);
 sigaction(SIGTSTP, &e_t_our_tstp, NULL);   /* ncurses put its own back */
 n = write(STDOUT_FILENO, E_T_MOUSE_PASTE_ON_STR,
           sizeof E_T_MOUSE_PASTE_ON_STR - 1);
 if (!e_t_is_linux_console())
  n = write(STDOUT_FILENO, E_T_KEYS_ON_STR, sizeof E_T_KEYS_ON_STR - 1);
 (void)n;
}

/**
 * e_t_install_suspend_handler - Put e_t_on_suspend in front of ncurses'
 * SIGTSTP handler.
 *
 * Called once, after initscr has installed ncurses' own.  Where that is not
 * a plain handler (the process ignores SIGTSTP, or something else owns it)
 * nothing is changed.
 */
static void e_t_install_suspend_handler(void)
{
 if (sigaction(SIGTSTP, NULL, &e_t_ncurses_tstp) != 0)
  return;
 if ((e_t_ncurses_tstp.sa_flags & SA_SIGINFO) ||
     e_t_ncurses_tstp.sa_handler == SIG_DFL ||
     e_t_ncurses_tstp.sa_handler == SIG_IGN)
  return;
 memset(&e_t_our_tstp, 0, sizeof e_t_our_tstp);
 e_t_our_tstp.sa_handler = e_t_on_suspend;
 sigemptyset(&e_t_our_tstp.sa_mask);
 sigaction(SIGTSTP, &e_t_our_tstp, NULL);
}
#else
static void e_t_install_suspend_handler(void)
{
}
#endif

/* The state name the trace says when output is refused. */
static const char *e_t_term_state_name(void)
{
 if (e_t_term_state == E_T_TERM_HANDED)
  return("handed over");
 return("released");
}

/* A refusal is noted once per stretch of the same state, not at every call,
   so a long shell does not fill the trace. */
static int e_t_refusal_noted = E_T_TERM_OWNED;

/**
 * e_t_flush - Put what the editor drew on the terminal, if the terminal is
 * the editor's.
 *
 * The one place the file asks curses (or stdio, without curses) to write the
 * screen.  While a program, the User Screen or a prompt has the terminal, or
 * after the editor has given it back, nothing is written: an editor that
 * drew over a shell prompt, or switched the alternate screen on again after
 * leaving it, is what this refuses.
 * Return: what the write returned, or 0 when it was refused.
 */
static int e_t_flush(void)
{
 if (e_t_term_state != E_T_TERM_OWNED)
 {
  if (e_t_refusal_noted != e_t_term_state)
  {
   e_t_refusal_noted = e_t_term_state;
   wpe_ui_trace("output refused: terminal %s", e_t_term_state_name());
  }
  return(0);
 }
 e_t_refusal_noted = E_T_TERM_OWNED;
#ifdef NCURSES
 return(refresh());
#else
 return(fflush(stdout));
#endif
}

#ifndef NCURSES
/**
 * e_t_putp - Send one terminfo or termcap string to the terminal, if the
 * terminal is the editor's.
 * @s: the string, as the capability gives it.
 *
 * The one place the file calls tputs.  Refused, like e_t_flush, while the
 * terminal is handed over or given back.  (With curses the editor writes
 * through curses and never calls it.)
 * Return: 1 when the string was sent or there was none, 0 when refused.
 */
static int e_t_putp(const char *s)
{
 if (e_t_term_state != E_T_TERM_OWNED)
  return(0);
 if (s == NULL)
  return(1);
 tputs((char *)s, 1, fk_u_putchar);
 return(1);
}
#endif

/**
 * e_t_release_string_publish - Make ready what a signal handler writes to
 * give the terminal back.
 *
 * Built from the terminal's own strings once, at start-up, before the first
 * mode is switched on: a handler that runs later reads it and writes it with
 * one write(2), which is all it may do.  The length is stored last, so a
 * handler that comes in the middle sees length 0 and writes nothing.
 */
static void e_t_release_string_publish(void)
{
#ifdef NCURSES
 size_t len;

 e_t_release_len = 0;
 len = e_t_release_string_build(e_t_release_str, sizeof e_t_release_str,
                               e_t_is_linux_console(), tigetstr("sgr0"),
                               tigetstr("cnorm"), tigetstr("rmkx"),
                               tigetstr("rmcup"));
 e_t_release_len = (sig_atomic_t)len;
#endif
}

/**
 * e_t_screen_leave - Take the editor off the terminal's screen.
 *
 * The modes go off first, in order (the keyboard protocol, bracketed paste,
 * the mouse), while the editor's screen is still the active one; then curses
 * leaves the alternate screen and the keypad mode; then the line settings
 * the terminal had before the editor started come back.  Without curses the
 * attributes are reset and the alternate screen left.
 */
static void e_t_screen_leave(void)
{
#ifdef NCURSES
 e_t_private_modes_off();
 endwin();
#else
 fk_putp(ratt_bo);
#endif
 tcsetattr(0, TCSADRAIN, &otermio);
}

/**
 * e_t_end_signals_hold - Keep a signal that ends the editor waiting while the
 * terminal is given back.
 * @prev: where the signal mask before the hold is kept.
 *
 * A second SIGTERM or SIGHUP (a closed terminal window after a kill, a
 * session manager that asks twice) that came while curses was writing the
 * end of the screen would end the editor in the middle of it, and the shell
 * would be left in the editor's alternate screen.  Held, it comes once the
 * terminal is the shell's again, and its handler finds nothing left to give
 * back.
 */
static void e_t_end_signals_hold(sigset_t *prev)
{
 sigset_t ends;

 sigemptyset(&ends);
 sigaddset(&ends, SIGTERM);
 sigaddset(&ends, SIGHUP);
 sigaddset(&ends, SIGQUIT);
 pthread_sigmask(SIG_BLOCK, &ends, prev);
}

/**
 * e_t_end_signals_let_go - Let a signal held by e_t_end_signals_hold come.
 * @prev: the mask e_t_end_signals_hold kept.
 */
static void e_t_end_signals_let_go(const sigset_t *prev)
{
 pthread_sigmask(SIG_SETMASK, prev, NULL);
}

/**
 * e_t_terminal_release - Give the terminal back to the shell for good.
 *
 * The display's end, and what the editor's exit and an error exit call.  The
 * shell then finds the screen it had before the editor, with the keyboard
 * and the mouse as it left them, and nothing is written afterwards.  When a
 * program or the User Screen has the terminal, the screen was already left
 * and the keyboard modes already off, so only the line settings are put
 * back (a second reset would pop the shell's own keyboard mode).  A signal
 * that would end the editor waits until the terminal is given back whole.
 */
static void e_t_terminal_release(void)
{
 int was_owned = (e_t_term_state == E_T_TERM_OWNED);
 sigset_t prev;

 if (e_t_term_state == E_T_TERM_RELEASED)
  return;
 e_t_keydec_restart();
 e_t_end_signals_hold(&prev);
#ifdef NCURSES
 /* Given back before the bytes are written, so a signal that comes while
    they are written does not write the release string a second time. */
 e_t_term_state = E_T_TERM_RELEASED;
#endif
 if (was_owned)
 {
  e_t_screen_leave();
#ifndef NCURSES
  e_t_switch_screen(0);   /* without curses the alternate screen is left here */
#endif
 }
 else
  tcsetattr(0, TCSADRAIN, &otermio);
 e_t_term_state = E_T_TERM_RELEASED;
 e_t_end_signals_let_go(&prev);
}

/**
 * e_t_terminal_release_from_handler - Give the terminal back from a signal
 * handler that ends the editor at once.
 *
 * Installed as the terminal's WpeDisplayReleaseFromHandler.  Runs only what a
 * signal handler may: one write of the string built at start-up, to stdout
 * where curses paints (so the bytes follow the picture), and tcsetattr.  When
 * the terminal is handed over or already given back the screen and the modes
 * are not the editor's to reset, and only the line settings are put back.
 */
static void e_t_terminal_release_from_handler(void)
{
 int len = e_t_release_len;
 ssize_t n;

 if (e_t_term_state == E_T_TERM_OWNED && len > 0)
 {
  n = write(STDOUT_FILENO, e_t_release_str, (size_t)len);
  (void)n;
 }
 e_t_term_state = E_T_TERM_RELEASED;
 tcsetattr(0, TCSANOW, &otermio);
}

/**
 * e_t_mouse_tracking_pause - Switch the mouse reports off while the editor
 * is still the terminal's owner (the Run loop gives the keys to the program).
 *
 * The Run loop's off, through the terminal owner: nothing is written when
 * the terminal is handed over or given back.
 */
void e_t_mouse_tracking_pause(void)
{
 if (e_t_term_state == E_T_TERM_OWNED)
  e_mouse_tracking_disable();
}

/**
 * e_t_mouse_tracking_resume - Switch the mouse reports on again after
 * e_t_mouse_tracking_pause.
 */
void e_t_mouse_tracking_resume(void)
{
 if (e_t_term_state == E_T_TERM_OWNED)
  e_mouse_tracking_enable();
}

int fk_t_cursor(int x)
{
 return(x);
}

/**
 * fk_t_cursor_shown - Whether the text cursor is shown.
 *
 * The terminal's cursor is the terminal's own and is always left on, so a
 * caller that restores it after a drag has nothing to undo here.
 */
int fk_t_cursor_shown(void)
{
 return(1);
}

int fk_t_putchar(int c)
{
#ifdef NCURSES
 addch(c);
 return c;
#else
 return(fputc(c, stdout));
#endif
}

int fk_attrset(int a)
{
 if(cur_attr == a) return(0);
#ifdef NCURSES
 switch(a)
 {  case 0:  attrset(A_NORMAL);  break;
    case 1:  attrset(A_STANDOUT);  break;
    case 2:  attrset(A_UNDERLINE);  break;
    case 4:  attrset(A_REVERSE);  break;
    case 8:  attrset(A_BLINK);  break;
    case 16:  attrset(A_DIM);  break;
    case 32:  attrset(A_BOLD);  break;
 }
#else
 switch(cur_attr)
 {  case 0:  fk_putp(ratt_no);  break;
    case 1:  fk_putp(ratt_so);  break;
    case 2:  fk_putp(ratt_ul);  break;
    case 4:  fk_putp(ratt_rv);  break;
    case 8:  fk_putp(ratt_bl);  break;
    case 16:  fk_putp(ratt_dm);  break;
    case 32:  fk_putp(ratt_bo);  break;
 }
 switch(a)
 {  case 0:  fk_putp(att_no);  break;
    case 1:  fk_putp(att_so);  break;
    case 2:  fk_putp(att_ul);  break;
    case 4:  fk_putp(att_rv);  break;
    case 8:  fk_putp(att_bl);  break;
    case 16:  fk_putp(att_dm);  break;
    case 32:  fk_putp(att_bo);  break;
 }
#endif
 return(cur_attr = a);
}

/* --- Semantic-token truecolor on the console (1.6.6) ------------------------
 * How a 24-bit semantic-token colour (ATTR_TC cells) reaches the terminal,
 * decided once at start_color() time by e_t_truecolor_detect():
 *   E_TC_DIRECT  -- the terminfo advertises RGB (xterm-direct, kitty, tmux with
 *                   the RGB override): an ncurses colour NUMBER is itself a
 *                   packed 24-bit RGB, so we hand init_extended_pair the packed
 *                   fg/bg and ncurses emits the exact "ESC[38:2::r:g:b" SGR.
 *   E_TC_PALETTE -- 256 colours and can_change_color(): redefine a high palette
 *                   slot to the exact RGB (ncurses emits OSC 4) and reference it
 *                   as a 256-colour index.
 *   E_TC_NONE    -- neither (plain tmux/screen, 8/16-colour): fall back to the
 *                   cell's 16-colour foreground (orange -> red), no regression.
 * No raw escapes are written behind ncurses' back -- it owns the emission, so
 * its attribute-state tracking stays in sync. */
enum { E_TC_NONE = 0, E_TC_DIRECT, E_TC_PALETTE };
static int e_t_tc_mode = E_TC_NONE;
#define E_TC_PAIR_BASE   512    /* extended-pair numbers for semantic truecolor */
#define E_TC_COLOR_BASE  240    /* palette slots (re)defined in PALETTE mode     */

/* Standard ANSI-16 RGB.  In DIRECT mode every colour number is a raw RGB triple
   (no palette), so a truecolor token cell's BACKGROUND must be given as the RGB
   matching its 16-colour index, or it would render as a near-black RGB(0,0,n). */
static const int e_t_ansi16_rgb[16] = {
 0x000000, 0xCD0000, 0x00CD00, 0xCDCD00, 0x0000EE, 0xCD00CD, 0x00CDCD, 0xE5E5E5,
 0x7F7F7F, 0xFF0000, 0x00FF00, 0xFFFF00, 0x5C5CFF, 0xFF00FF, 0x00FFFF, 0xFFFFFF
};

static void e_t_truecolor_detect(void)
{
#if defined(NCURSES) && defined(HAVE_INIT_EXTENDED_PAIR)
 e_t_tc_mode = E_TC_NONE;
 if (tigetflag("RGB") > 0 || COLORS >= (1 << 24))
  e_t_tc_mode = E_TC_DIRECT;
 else if (COLORS >= 256 && can_change_color())
  e_t_tc_mode = E_TC_PALETTE;
#endif
}

/* Select an ncurses extended pair painting semantic-token truecolor @slot (its
   24-bit fg from e_lsp_sem_slot_rgb) over 16-colour background @bg.  Pairs are
   allocated lazily into a (slot x bg) cache and initialised per the detected
   tier.  Returns 1 if a truecolor pair was selected, 0 if truecolor is
   unavailable (the caller then paints the 16-colour fallback). */
static int e_t_sem_tc_set(int slot, int bg)
{
#if defined(NCURSES) && defined(HAVE_INIT_EXTENDED_PAIR)
 static unsigned char inited[256];
 int r, g, b, key, pairno, ep;

 if (e_t_tc_mode == E_TC_NONE)
  return(0);
 if (!e_lsp_sem_slot_rgb(slot, &r, &g, &b))
  return(0);
 key = ((slot & 0x0F) << 4) | (bg & 0x0F);
 pairno = E_TC_PAIR_BASE + key;
 if (!inited[key])
 {
  if (e_t_tc_mode == E_TC_DIRECT)
   init_extended_pair(pairno, (r << 16) | (g << 8) | b,
                      e_t_ansi16_rgb[bg & 0x0F]);
  else
  {
   int cno = E_TC_COLOR_BASE + (slot & 0x0F);
   init_extended_color(cno, r * 1000 / 255, g * 1000 / 255, b * 1000 / 255);
   init_extended_pair(pairno, cno, bg & 0x0F);
  }
  inited[key] = 1;
 }
 ep = pairno;
 attr_set(A_NORMAL, 0, &ep);
 return(1);
#else
 (void)slot; (void)bg;
 return(0);
#endif
}

void fk_colset(int c)
{
 int bg, base;
 if (cur_attr == c) return;
 cur_attr = c;
 base = ATTR_BASE(c);
 bg = base / 16;
#ifdef NCURSES
 /* A semantic-token cell that wants a 24-bit colour: paint it through an
    extended truecolor pair if the terminal can; otherwise fall through to the
    16-colour foundation below (the fallback fg is already in `base`). */
 if (ATTR_IS_TC(c) && e_t_sem_tc_set(ATTR_TC_SLOT(c), bg))
  return;
#endif
 c = base;          /* below here colour is the plain 0..255 attribute */
#ifdef TERMCAP
 if ((c %= 16) >= col_num)
 {
  fk_putp(att_bo);
  e_putp(tgoto(col_fg, 0, c % col_num));
  e_putp(tgoto(col_bg, 0, bg));
 }
 else
 {
  fk_putp(ratt_bo);
  e_putp(tgoto(col_fg, 0, c));
  e_putp(tgoto(col_bg, 0, bg));
 }
#else
#ifdef NCURSES
 if (c & 8)
  attrset(A_BOLD);
 else
  attrset(A_NORMAL);
 color_set((bg * 8) + c % 8, NULL);
#else
 if ((c %= 16) >= col_num)
 {
  fk_putp(att_bo);
  e_putp(tparm1(col_fg, c % col_num));
  e_putp(tparm1(col_bg, bg));
 }
 else
 {
  fk_putp(ratt_bo);
  e_putp(tparm1(col_fg, c));
  e_putp(tparm1(col_bg, bg));
 }
#endif
#endif
}

/**
 * e_t_advance_cursor - Record where the terminal cursor stands after a cell.
 *
 * Called by e_t_refresh once per cell it writes, after any move to (x, y).
 * The glyph leaves the cursor on the next column of the same row; when the
 * cell was the terminal's last column it leaves it on the first column of the
 * row below (the terminal holds that wrap pending until the next glyph, and
 * only attribute sequences are sent in between, so the next glyph does land
 * there).  The record used to be taken from the cursor position BEFORE the
 * move: a move away from a completed row was booked as a wrap, the next row's
 * first cell then went out without a move, and its text landed where the
 * moved-to cell had left the cursor.  The user saw the bottom shortcut bar a
 * second time, one row up over the focused window's status row, whenever a
 * dialog or menu closed with that window's bottom border right above the bar
 * (the docked AI pane always is).  Taking the record from the cell just
 * written keeps one bar, on the last row.
 */
static void e_t_advance_cursor(int x, int y, int width)
{
 if (x + 1 < width)
 {
  cur_x = x + 1;
  cur_y = y;
 }
 else
 {
  cur_x = 0;
  cur_y = y + 1;
 }
}

int e_t_refresh()
{
 int x = cur_x, y = cur_y, i, j, c;
 int ref_slns, ref_scol;
 sigset_t block, prev;
 sigemptyset(&block);
 sigaddset(&block, SIGWINCH);
 sigprocmask(SIG_BLOCK, &block, &prev);
 ref_slns = MAXSLNS < LINES ? MAXSLNS : LINES;
 ref_scol = MAXSCOL < COLS  ? MAXSCOL : COLS;
 fk_cursor(0);
 for(i = 0; i < ref_slns; i++)
  for(j = 0; j < ref_scol; j++)
  {
   if (i == ref_slns-1 && j == ref_scol-1) break;
   if (schirm[i * MAXSCOL + j].ch != altschirm[i * MAXSCOL + j].ch ||
     schirm[i * MAXSCOL + j].attr != altschirm[i * MAXSCOL + j].attr)
   {
    if (cur_x != j || cur_y != i)
     term_move(j, i);
    e_t_advance_cursor(j, i, COLS);
    if (col_num <= 0)
     fk_attrset(e_gt_col(j, i));
    else
     fk_colset(e_gt_col(j, i));
    c = e_gt_char(j, i);
    /* On a non-UTF-8 terminal, swap the few Unicode chrome symbol glyphs
       (close/zoom title-bar boxes) for an ASCII stand-in BEFORE the wcwidth()
       guard below, which would otherwise see them as unprintable and blank the
       buttons.  Borders/scrollbar are unaffected (they use ncurses ACS). */
    if (!e_t_unicode_term && c > 127)
    {
     int fb = e_t_chrome_ascii(c);
     if (fb)
      c = fb;
     else if (wcwidth((wchar_t)c) < 0)
      c = '?';   /* text the terminal cannot show: a mark, never a blank */
    }
    /* Sanitise: reject values that xwpe cannot have produced.
       Valid: 0-12 (sp_chr border/scrollbar chars), 32-127 (ASCII),
       128+ only if wcwidth >= 0 (printable Unicode from UTF-8 decode).
       Everything else is uninitialised SCREENCELL data.
       Fix schirm in place so the garbage is not saved by e_open_view
       and propagated through pic->p save/restore cycles. */
    if (c < 0 || (c >= NSPCHR && c < 32) ||
        (c > 127 && wcwidth((wchar_t)c) < 0))
    {
     c = ' ';
     e_pr_char(j, i, ' ', 0);
    }
#ifdef NCURSES
    if (c < NSPCHR)
     addch(sp_chr[c]);
    else if (c > 127)
    {
     /* Wide character: output via add_wch for proper positioning */
     cchar_t cc;
     wchar_t wc[2] = { (wchar_t)c, 0 };
     int cw = wcwidth((wchar_t)c);
     setcchar(&cc, wc, A_NORMAL, 0, NULL);
     add_wch(&cc);
     /* Skip placeholder cells for wide chars (emoji, CJK = 2 columns) */
     if (cw > 1)
     {
      int k;
      for (k = 1; k < cw && j+k < MAXSCOL; k++)
       altschirm[(i) * MAXSCOL + (j+k)] = schirm[(i) * MAXSCOL + (j+k)];
      j += cw - 1;
      cur_x = j + 1;
     }
    }
    else if (c >= NSPCHR)
     addch(c);
    /* else: c < 0 -- skip uninitialised/invalid cell */
#else
    if (c < NSPCHR)
     e_putp(sp_chr[c]);
    else
     fputc(c, stdout);
#endif
    altschirm[i * MAXSCOL + j] = schirm[i * MAXSCOL + j];
   }
  }
 fk_cursor(1);
 fk_locate(x, y);
 term_refresh();
 sigprocmask(SIG_SETMASK, &prev, NULL);
 return(0);
}

/**
 * e_t_terminal_hand_over - Hand the real terminal to a child process.
 *
 * The one way the console editor steps aside for something else that needs
 * the terminal: a compile or tool run (F9), File > Shell, the User Screen.
 * Pending screen output is flushed, the editor's own tty settings and file
 * flags are remembered for e_t_terminal_take_back, and the private modes go
 * off in order (mouse tracking, bracketed paste, then ncurses' endwin, which
 * leaves the alternate screen and keypad transmit mode) and the cooked line
 * discipline the terminal had before the editor started comes back.  The
 * child therefore sees an ordinary terminal: a paste or a mouse movement in
 * a shell prints text, not escape sequences, and what the user types is
 * echoed and line-edited.  From here the terminal is HANDED: the editor
 * writes nothing to it until it is taken back.  The clicks a fast double or
 * triple click still owes are dropped (e_t_owed_clicks_drop), so the program
 * that click started keeps its Hit CR wait and does not run again after it.
 *
 * Nothing may touch ncurses between this call and e_t_terminal_take_back: a
 * refresh() would silently re-enter the alternate screen, raw mode and mouse
 * tracking before the child has even started, which is why e_t_flush now
 * refuses.  A second hand-over while the terminal is already handed over
 * (or given back) does nothing: its mode resets would pop the shell's own.
 */
static void e_t_terminal_hand_over(void)
{
 if (e_t_term_state != E_T_TERM_OWNED)
  return;
 e_t_owed_clicks_drop();
 e_t_keydec_restart();
 e_refresh();
 tcgetattr(0, &ttermio);
 svflgs = fcntl( 0, F_GETFL, 0 );
 e_t_screen_leave();
 e_t_term_state = E_T_TERM_HANDED;
}

/**
 * e_t_terminal_take_back - Return from a child to a fully repainted editor.
 *
 * The counterpart of e_t_terminal_hand_over.  The terminal is the editor's
 * again first, so what follows may be drawn; nothing happens after the
 * terminal was given back for good.  The editor's tty settings and file
 * flags come back, the terminal is told to clear itself on the next refresh
 * (clearok) so that whatever the child scrolled or printed cannot survive
 * under the editor's picture, the whole screen is marked for redraw from the
 * editor's own buffer, and the private modes go on again after the screen
 * switch is flushed, because some terminals reset a mode when the screen is
 * switched back.  The user gets the screen back exactly as it was before the
 * child ran, with the mouse, paste and the keyboard protocol working as
 * before: dragging a title bar still moves a window.
 */
static void e_t_terminal_take_back(void)
{
 if (e_t_term_state == E_T_TERM_RELEASED)
  return;
 e_t_keydec_restart();
 e_t_term_state = E_T_TERM_OWNED;
 tcsetattr(0, TCSADRAIN, &ttermio);
 fcntl( 0, F_SETFL, svflgs );
#ifdef NCURSES
 clearok(stdscr, TRUE);
#endif
 e_abs_refr();
#ifdef NCURSES
 e_t_flush();                /* flush ncurses ca-mode re-entry (1049h) first */
#endif
 e_t_private_modes_on();     /* then the modes, emitted last */
 fk_locate(0, 0);
 /* A resize taken while the terminal was handed (e_t_take_resize) is laid
    out now that drawing is allowed again: the user comes back to a desk
    that fits the window. */
 wpe_layout_run_pending();
}

/**
 * e_t_sys_ini - Leave the terminal before running a tool (F9 compile path).
 *
 * The console backend behind the e_sys_ini pointer; see
 * e_t_terminal_hand_over.
 */
int e_t_sys_ini()
{
 e_t_terminal_hand_over();
 return(0);
}

/**
 * e_t_sys_end - Take the terminal back after a tool has run (F9 compile path).
 *
 * The console backend behind the e_sys_end pointer; see
 * e_t_terminal_take_back.
 */
int e_t_sys_end()
{
 e_t_terminal_take_back();
 return(0);
}

static int e_t_input_is_gone(void);

/* One decoded key that was read and then not used (the drag poll met a key
   where it looked for the mouse): the next read returns it first. */
static int e_t_unread_valid = 0;
static int e_t_unread_key_code = 0;

/* The bytes of the last key, as e_t_next_byte took them, kept for the
   key-codes view.  The next byte that arrives after a key was returned starts
   a new record, so what is kept is always the whole of the last key. */
#define E_T_SEQ_MAX 24
#define E_T_SEQ_BYTE_MAX 0xff
static int e_t_sequence[E_T_SEQ_MAX];
static size_t e_t_sequence_len = 0;
static int e_t_sequence_closed = 1;

/**
 * e_t_sequence_note - Remember one byte of the key being read.
 * @c: what e_t_next_byte returned; E_T_NO_BYTE (nothing came) is not kept.
 */
static void e_t_sequence_note(int c)
{
 if (c == E_T_NO_BYTE)
  return;
 if (e_t_sequence_closed)
 {
  e_t_sequence_len = 0;
  e_t_sequence_closed = 0;
 }
 if (e_t_sequence_len < E_T_SEQ_MAX)
  e_t_sequence[e_t_sequence_len++] = c;
}

#ifdef NCURSES
/**
 * e_t_is_curses - Is this a curses key code, tagged by e_t_next_byte?
 * @c: what e_t_next_byte or e_t_read_raw returned.
 * Return: non-zero for a function key curses reported, not a byte or text.
 */
static int e_t_is_curses(int c)
{
 return(c > E_T_CURSES(KEY_CODE_YES));
}

/**
 * e_t_curses_value - The number curses itself gave for a tagged key code.
 * @c: a code for which e_t_is_curses holds.
 * Return: the value getch returned (KEY_RESIZE, KEY_F(5), ...).
 */
static int e_t_curses_value(int c)
{
 return(c - E_T_CURSES_BASE);
}

/**
 * e_t_curses_tag - Put a curses key code into the private band.
 * @c: what getch returned.
 * Return: @c for a byte or no byte, the tagged code for a function key.
 */
static int e_t_curses_tag(int c)
{
 if (c > KEY_CODE_YES)
  return(E_T_CURSES(c));
 return(c);
}
#endif

/**
 * e_t_next_byte - Take the next byte, or curses key code, off the keyboard.
 * @wait_ms: E_T_WAIT_BLOCK to wait for it, 0 to take only what is already
 *   typed, or how many milliseconds to wait.
 *
 * The one call of this file that reads the keyboard: the decoder, the tail
 * readers and the drag poll all take their bytes here, so what was read
 * and what was left is decided in one place.  A curses key code is tagged
 * here, and only here, so it is never taken for a byte or a letter.
 * Return: the byte or tagged key code, or E_T_NO_BYTE when none came.
 */
static int e_t_next_byte(int wait_ms)
{
 int c;

#ifdef NCURSES
 timeout(wait_ms);
 c = getch();
 timeout(-1);
 e_t_sequence_note(c);
 return(e_t_curses_tag(c));
#else
 (void)wait_ms;
 c = fk_getch();
 e_t_sequence_note(c);
 return(c);
#endif
}

/**
 * e_t_key_facts - What the keyboard sent for the last key, as text.
 * @facts: out; raw holds the bytes in hex ("1b 5b 31 3b 35 50"), a key that
 *   curses folded before the editor saw it as "curses N"; protocol holds what
 *   the terminal said about its keyboard protocols.
 *
 * The key-codes view reads this, so "my key does nothing" can be answered
 * with the bytes the terminal really sent.
 */
static void e_t_key_facts(WpeKeyFacts *facts)
{
 WpeFmtText raw;
 size_t i;

 wpe_fmt_begin_shown(&raw, facts->raw, sizeof facts->raw);
 for (i = 0; i < e_t_sequence_len; i++)
 {
  if (e_t_sequence[i] >= 0 && e_t_sequence[i] <= E_T_SEQ_BYTE_MAX)
   wpe_fmt_add(&raw, "%s%02x", i ? " " : "", e_t_sequence[i]);
  else
   wpe_fmt_add(&raw, "%scurses %d", i ? " " : "", e_t_sequence[i]);
 }
 if (wpe_fmt_end(&raw, NULL) == WPE_FMT_FAILED)
  facts->raw[0] = '\0';
 if (e_t_kitty_flags != E_T_KEYS_UNKNOWN)
  WPE_FMT_SHOWN(facts->protocol, "kitty keyboard protocol, flags %d", e_t_kitty_flags);
 else if (e_t_mok_level != E_T_KEYS_UNKNOWN)
  WPE_FMT_SHOWN(facts->protocol, "modifyOtherKeys level %d", e_t_mok_level);
 else
  WPE_FMT_SHOWN(facts->protocol, "none answered");
}

/**
 * e_t_push_back - Put a byte back so the next read takes it first.
 * @c: a byte or tagged key code e_t_next_byte returned.
 *
 * For the places that read a byte before knowing whether it belongs to the
 * escape sequence they are reading.  Curses takes its own number back, and e_t_next_byte tags
 * it again when it is read, so a code is tagged once.
 */
static void e_t_push_back(int c)
{
#ifdef NCURSES
 if (e_t_is_curses(c))
  c = e_t_curses_value(c);
 ungetch(c);
#else
 (void)c;
#endif
}

int e_t_kbhit()
{
 int ret;
 char kbdflgs, c;

 e_refresh();
 kbdflgs = fcntl(0, F_GETFL, 0 );
 fcntl(0, F_SETFL, kbdflgs | O_NONBLOCK);
 ret = read(0, &c, 1);
 fcntl(0, F_SETFL, kbdflgs & ~O_NONBLOCK);
 return (ret == 1 ? c : 0);
}

/**
 * e_t_handed_key - The one blocking read of a wait while the terminal is
 * handed to a command.
 *
 * What the screen owner calls for a Hit CR wait or the User Screen: it
 * serves nothing and draws nothing, so the command's output stays up.  A
 * resize that arrives is decoded and taken (see e_t_take_resize: while
 * handed, the grid is taken and the desk's layout is noted for the
 * take-back) and answered as WPE_RESIZE, for the owner to read again.  On
 * ncurses a read that finds the input gone gives 0 and the wait ends; the
 * termcap console has no such end, so its read is made once.
 * Return: the key, WPE_RESIZE, or 0 when the input is gone.
 */
#ifdef NCURSES
static int e_t_handed_key(void)
{
 int key;

 do
  key = e_t_read_key(E_T_READ_BLOCK);
 while (key == 0 && !e_t_input_is_gone());
 return(key);
}
#else
static int e_t_handed_key(void)
{
 return(e_t_read_key(E_T_READ_BLOCK));
}
#endif

/**
 * e_t_wait_for_enter_on_raw_terminal - Hold the screen until the user has
 * read it and pressed a key.
 *
 * Used where the editor has handed the terminal to a shell command or shows
 * a box that says "Hit CR": the one blocking read of the keyboard outside
 * the main loop, kept here with the other readers of the terminal so that
 * nothing else in the editor reads fd 0.  The user sees the command's
 * output stay until they choose to go on.  It is a terminal-only wait: the
 * X11 and Wayland callers do not reach it for a shell command, and the box
 * that does reach it there has always met the same read.  The wait owns the
 * screen: a stop or a reply that comes meanwhile is shown once the user is
 * back in the editor, not over the command's output.
 */
void e_t_wait_for_enter_on_raw_terminal(void)
{
 static const WpeLoop wait = { "a Hit CR wait", NULL, NULL };

 wpe_paint_loop_enter(&wait);
 wpe_paint_loop_user_key(&wait, WPE_LOOP_READ_HANDED);
 wpe_paint_loop_leave(&wait);
}

/**
 * e_t_key_take - The terminal's answer to wpe_paint_take_key: the key the
 * user typed, taken without waiting, or 0.
 * @want: WPE_PAINT_ANY_KEY, or one key.
 *
 * The Run loop asks between reads of the program's output, so the user's
 * typing reaches the program while its output keeps scrolling.  The console
 * takes only the next key, never one picked out of what was typed: its
 * keyboard is one byte stream, often the command's own while the editor
 * waits, and looking further into it would mean reading it.  So a key
 * asked for by name is never taken here, and every byte stays where it is.
 * Return: the key, or 0.
 */
static int e_t_key_take(int want)
{
 if (want != WPE_PAINT_ANY_KEY)
  return 0;
#ifdef NCURSES
 return e_t_read_key(E_T_READ_NO_WAIT);
#else
 return e_t_kbhit();
#endif
}

#ifdef NCURSES
/**
 * e_t_event_code - The number e_t_read_raw hands out for a decoded event.
 * @ev: an event the decoder made.
 * Return: the character or key of a KEY event, the tagged code of a CURSES
 * event.
 */
static int e_t_event_code(const WpeKeyDecEvent *ev)
{
 if (ev->kind == WPE_KEYDEC_CURSES)
  return(ev->curses);
 return(ev->key);
}

/**
 * e_t_alt_character_key - The key for ESC followed by a character beyond ASCII.
 * @first: the character's UTF-8 lead byte, already read.
 *
 * What the user gets: Alt with a letter of another alphabet is one key the
 * editor has no use for, not Esc followed by half a letter typed into the
 * text, however slowly the rest of its bytes arrive: a letter that is not
 * whole yet is kept by the decoder and ends there, as that key or as nothing.
 * The bytes already typed are taken at once, up to the first event, so a
 * burst of clicks or resizes between the letter's bytes is read one at a
 * time and in order, never more than the decoder holds; a code or a byte
 * that is no part of the letter stays in the decoder for the next read.
 * Return: the Alt chord's code, 0 when the editor has none for it or the
 * letter is not whole yet.
 */
static int e_t_alt_character_key(int first)
{
 WpeKeyDecEvent ev;
 int token;

 wpe_keydec_feed_alt_lead(&s_t_keydec, first, 0);
 while (!wpe_keydec_take(&s_t_keydec, &ev))
 {
  if (!wpe_keydec_is_partial(&s_t_keydec))
   return(0);
  token = e_t_next_byte(INPUT_NO_WAIT_MS);
  if (token == E_T_NO_BYTE)
   return(0);
  wpe_keydec_feed(&s_t_keydec, token, 0);
 }
 if (ev.kind == WPE_KEYDEC_KEY && wpe_code_is_key(ev.key))
  return(ev.key);
 wpe_keydec_put_back(&s_t_keydec, &ev);
 return(0);
}

static int e_t_read_key(int mode);
static int e_t_decode_key(int c, int mode);
static int e_t_read_raw(int wait_ms);
static int e_t_take_unread_key(int *key);
static void e_t_unread_key(int key);
#if MOUSE
static void e_t_owe_clicks(const MEVENT *mev);
#endif

/**
 * e_t_press_counts - Did the key just decoded come from a key or button press?
 * @key: what e_t_decode_key returned; @held_before: g_mouse_buttons before it.
 *
 * Motion, a release, a wheel step, a resize and a code of the editor's own
 * are not something the user pressed, so they are not counted among the keys
 * a question ignored.
 * Return: non-zero for a press.
 */
static int e_t_press_counts(int key, int held_before)
{
 extern int g_mouse_buttons;

 if (key == -1)
  return (g_mouse_buttons & ~held_before) != 0;
 if (key == 0)
  return 0;
 if (wpe_key_is_notice(key))
  return 0;
 return 1;
}

/**
 * e_t_drop_one_byte - Take one byte off the keyboard and drop what it is.
 * @c: what e_t_read_raw returned; @pasted: set when it belongs to a paste.
 * @resized: set when it was a resize, which is kept.
 * Return: 1 when the byte was a press that went, else 0.
 */
static int e_t_drop_one_byte(int c, int *pasted, int *resized)
{
 extern int g_mouse_buttons;
 int held_before = g_mouse_buttons;
 int key = e_t_decode_key(c, E_T_READ_NO_WAIT);

 if (key == WPE_RESIZE)
 {
  *resized = 1;
  return 0;
 }
 if (s_t_decoder_paste)
 {
  *pasted = 1;
  return 0;
 }
 return e_t_press_counts(key, held_before);
}

/**
 * e_t_settle_output - Let what the editor sent finish on the terminal.
 *
 * What the user gets: the words of the question or the box are on the
 * terminal before anything typed is looked at, so a key typed after them is
 * not taken for one typed before.  The one body both the question's drop and
 * the waiting box's settle use.
 */
static void e_t_settle_output(void)
{
 e_refresh();
 tcdrain(STDOUT_FILENO);
}

/** e_t_type_ahead_settle - The terminal's part of a waiting box: see e_u_type_ahead_settle. */
static void e_t_type_ahead_settle(void)
{
 e_t_settle_output();
}

/**
 * e_t_key_is_wheel - Is the key the scroll code of a wheel step?
 * @key: what e_t_read_key or e_t_decode_key returned.
 *
 * The one place the terminal names the wheel's two codes.
 * Return: non-zero for a step up or down.
 */
static int e_t_key_is_wheel(int key)
{
 return key == WPE_SCROLL_UP || key == WPE_SCROLL_DOWN;
}

/**
 * e_t_decoded_is_wheel - Did the decoder give a wheel step?
 * @decoded: what e_t_decode_key returned.
 *
 * A wheel step is the editor's own scroll code in the key space, never a
 * typed character.
 * Return: non-zero for a step up or down.
 */
static int e_t_decoded_is_wheel(int decoded)
{
 return e_t_key_is_wheel(decoded);
}

/**
 * e_t_typed_kind - What a key the decoder gave is, for the screen owner.
 * @decoded: what e_t_decode_key returned; @held_before: g_mouse_buttons before it;
 * @key: receives the key for a press.
 * Return: WPE_TYPED_KEY for a press, RESIZED for a new size, WHEEL for a
 * wheel step, else OTHER.
 */
static int e_t_typed_kind(int decoded, int held_before, int *key)
{
 if (decoded == WPE_RESIZE)
  return WPE_TYPED_RESIZED;
 if (e_t_decoded_is_wheel(decoded))
 {
  *key = decoded;
  return WPE_TYPED_WHEEL;
 }
 if (!e_t_press_counts(decoded, held_before))
  return WPE_TYPED_OTHER;
 *key = decoded;
 return WPE_TYPED_KEY;
}

/**
 * e_t_typed_take - The terminal's take of one thing typed, without waiting.
 * @key: receives the key for a press.
 *
 * What the user gets: a waiting box keeps what was typed before it.  Every
 * byte is read through the one decoder, as the drop does, so a paste's
 * markers, a resize and half a sequence are handled as everywhere else; a
 * paste's end is not acted on here but answered as a kind of its own, to be
 * kept where it came and acted on where it is given back.
 * Return: a WPE_TYPED_* kind.
 */
static int e_t_typed_take(int *key)
{
 extern int g_mouse_buttons;
 int held_before = g_mouse_buttons, c, decoded;

 e_t_owed_clicks_drop();
 if (e_t_take_unread_key(&decoded))
  return e_t_typed_kind(decoded, held_before, key);
 c = e_t_read_raw(INPUT_NO_WAIT_MS);
 if (c == E_T_NO_BYTE)
  return WPE_TYPED_NONE;
 s_t_taking_typed = 1;
 s_t_paste_end_seen = 0;
 decoded = e_t_decode_key(c, E_T_READ_NO_WAIT);
 s_t_taking_typed = 0;
 if (s_t_paste_end_seen)
 {
  s_t_paste_end_seen = 0;
  return WPE_TYPED_PASTE_END;
 }
 return e_t_typed_kind(decoded, held_before, key);
}

/**
 * e_t_paste_given_back - A kept key is given back: what the readers of the
 * paste flag see.
 * @state: WPE_PASTE_BACK_*.
 *
 * What the user gets: pasted text given back after a box is still pasted
 * text (a one-line field still drops its line breaks), typed text is still
 * typed, and the end of the paste runs its hook and answers a reader that
 * asked for it, once, after the last pasted key.
 * Return: WPE_PASTE_END when the end was asked for as a key, else 0.
 */
static int e_t_paste_given_back(int state)
{
 if (state == WPE_PASTE_BACK_END)
  return e_t_paste_end_run();
 if (state == WPE_PASTE_BACK_PASTED)
  g_bracketed_paste = 1;
 else if (state == WPE_PASTE_BACK_TYPED)
  g_bracketed_paste = 0;
 else
  g_bracketed_paste = s_t_decoder_paste;
 return 0;
}

/**
 * e_t_type_ahead_drop - The terminal's part of a question: drop what was
 * typed before it.
 * @pasted: set when pasted text was among it.
 *
 * What the user gets: keys typed before a question was shown are not its
 * answer.  The editor's output is drained first, so the question is on the
 * terminal; then every byte the terminal has already given is read through
 * the one decoder, so a paste's end marker, a resize and a half-sent escape
 * sequence are handled as they are everywhere else and nothing is cut in
 * two.  A resize is applied and handed back for the next read.  What is
 * still on its way (in the terminal emulator, on a network link) is typed
 * after the question as far as the editor can tell, and is an answer.
 * Return: how many key and button presses went.
 */
static int e_t_type_ahead_drop(int *pasted)
{
 int dropped = 0, resized = 0, key, c;

 e_t_settle_output();
 dropped += e_t_owed_clicks_drop();
 if (e_t_take_unread_key(&key))
 {
  if (key == WPE_RESIZE)
   resized = 1;
  else
   dropped++;
 }
 while ((c = e_t_read_raw(INPUT_NO_WAIT_MS)) != E_T_NO_BYTE)
  dropped += e_t_drop_one_byte(c, pasted, &resized);
 if (resized)
  e_t_unread_key(WPE_RESIZE);
 return dropped;
}

/* Exit code of an editor whose terminal input ended (nano and vim also exit
   non-zero then).  Non-zero is what makes e_exit save the open buffers. */
#define WPE_EXIT_INPUT_GONE 1

/**
 * e_t_input_is_gone - Has the keyboard side of the terminal gone away?
 *
 * Called after a key read came back empty.  An empty read is normal while
 * the user is not typing; it is the end of the input when the terminal
 * hung up, the pipe or file on stdin ran out, or the descriptor is dead.
 * Without this check the editor reads "nothing" at once, forever, and uses
 * a whole CPU (`wpe file </dev/null`, or a terminal window closed under a
 * session the signal never reached).
 *
 * Return: 1 when no key can ever arrive again, 0 when the user is just idle.
 */
static int e_t_input_is_gone(void)
{
 int pending = 0;
 int ready = wpe_fd_readable_now(STDIN_FILENO);

 if (ready == WPE_FD_NOT_READABLE)
  return(0);                    /* nothing to read yet: the user is idle */
 if (ready == WPE_FD_INVALID)
  return(1);                    /* the descriptor is dead */
 if (ioctl(STDIN_FILENO, FIONREAD, &pending) == 0 && pending > 0)
  return(0);                    /* a key arrived since the read: not gone */
 return(1);                     /* readable with nothing in it: end of input */
}

/**
 * e_t_input_ended - The input is gone: keep the work and leave.
 *
 * Does what an error exit does: the terminal is restored and every open
 * buffer is written to its .ESV file, which "wpe -r" brings back.
 */
static void e_t_input_ended(void)
{
 e_exit(WPE_EXIT_INPUT_GONE);
}

/**
 * e_t_key_read_wait_ms - How long a key read waits before the loop sleeps.
 * @keyboard_watched: whether the fd loop watches the keyboard.
 *
 * With the keyboard watched, the loop sleeps in poll() until a key or any
 * other stream wakes it, so the read itself must not wait: a wait here
 * delays every other stream (a debugger's answer, a build's output) by
 * that long on each wake.  Only when the keyboard cannot be watched does
 * the read wait, which paces the loop.
 * Return: the timeout in ms for ncurses' timeout().
 */
static int e_t_key_read_wait_ms(int keyboard_watched)
{
 if (keyboard_watched)
  return(INPUT_NO_WAIT_MS);
 return(INPUT_POLL_MS);
}

/**
 * e_t_read_raw - Read one byte or curses key code, and one whole character.
 * @wait_ms: as for e_t_next_byte; it applies to the first token only.
 *
 * What the user gets: a letter typed over a slow link arrives whole.  Each
 * token goes to the decoder, which joins UTF-8 bytes into one code point
 * (text or U+FFFD, never a key) and keeps a letter that is not whole yet
 * until its bytes arrive, however long that takes.  Once the decoder holds
 * half a letter the tokens already typed are taken with no wait.  The byte
 * 0xFF is no character of UTF-8 and is dropped.
 * Return: the byte, tagged key code or code point, or E_T_NO_BYTE when
 * nothing is ready, including while only half a letter has arrived.
 */
static int e_t_read_raw(int wait_ms)
{
 WpeKeyDecEvent ev;
 int c;

 if (wpe_keydec_take(&s_t_keydec, &ev))
  return(e_t_event_code(&ev));
 c = e_t_next_byte(wait_ms);
 while (c != E_T_NO_BYTE)
 {
  wpe_keydec_feed(&s_t_keydec, c, 0);
  if (wpe_keydec_take(&s_t_keydec, &ev))
   return(e_t_event_code(&ev));
  c = e_t_next_byte(INPUT_NO_WAIT_MS);
 }
 return(E_T_NO_BYTE);
}

/**
 * e_t_pending_walk_ran - Lay the desk out for a size or a lost screen noted
 * earlier, when the terminal is the editor's.
 *
 * What the user gets: a window the editor was told about while it was busy
 * (or a screen a callback damaged under a box) is repaired at the one point
 * where nothing is being drawn, as X11 and Wayland do at the top of their
 * readers.  While the terminal is handed to a program, or released, the walk
 * stays pending and the program's screen is left alone.
 * Return: non-zero when the walk ran: the reader hands the editor its resize
 * sentinel.
 */
static int e_t_pending_walk_ran(void)
{
 if (e_t_term_state != E_T_TERM_OWNED)
  return 0;
 return wpe_layout_run_pending();
}

/* Whether the fd loop watches the keyboard's descriptor.  One registration
   for the main key read and for a held button's wait, so both sleep on it. */
static int s_t_stdin_registered = 0;
#ifdef HAVE_LIBGPM
/* The same for the console mouse (GPM), which has a descriptor of its own. */
static int s_t_gpm_registered = 0;
#endif

/**
 * e_t_hold_walk_ran - Lay the desk out for a size noted while a button is
 * held, when the hold may take it.
 *
 * What the user gets: a window resized during a drag ends the drag with the
 * new size, on the terminal as on X11 and Wayland.  Inside a callback that
 * started after the hold did, the size is left for the next read, as the
 * display's own take is (wpe_paint_loop_resized): no walk runs under a
 * paint that a callback is making.
 * Return: non-zero when the walk ran.
 */
static int e_t_hold_walk_ran(void)
{
 if (!wpe_paint_loop_may_take_resize())
  return 0;
 return e_t_pending_walk_ran();
}

#ifdef HAVE_LIBGPM
/** WpeTermHoldWalkRan - e_t_hold_walk_ran for the console mouse's wait. */
int WpeTermHoldWalkRan(void)
{
 return e_t_hold_walk_ran();
}

/** WpeTermGpmWatched - Does the fd loop watch the console mouse's descriptor? */
int WpeTermGpmWatched(void)
{
 return s_t_gpm_registered;
}
#endif

/* How long the next E_T_READ_HOLD read sleeps; set by the slot before it
   reads, because the mode is an int and a paste marker reads again with it. */
static int s_t_hold_bound_ms = -1;

/**
 * e_t_hold_poll - The raw read of a held button's wait: a typed byte or a
 * report first, a sleep in the editor's loop only when none is there.
 *
 * What the user gets: a press and its motion that arrived in one write are
 * both read before the editor sleeps, so the step follows the motion with no
 * more input; the sleep is the loop's, so the end request, a child's end and
 * the debugger's stream are served while the button is down.  Same order as
 * e_t_getch_poll.
 * Return: a byte or code, WPE_RESIZE, or E_T_NO_BYTE when nothing came.
 */
static int e_t_hold_poll(void)
{
 int c;

 if (e_t_hold_walk_ran())
  return(WPE_RESIZE);
 c = e_t_read_raw(INPUT_NO_WAIT_MS);
 if (c != E_T_NO_BYTE)
  return(c);
 if (e_t_input_is_gone())
  e_t_input_ended();
 e_fd_hold_wait(s_t_stdin_registered, s_t_hold_bound_ms);
 if (e_t_hold_walk_ran())
  return(WPE_RESIZE);
 return(e_t_read_raw(INPUT_NO_WAIT_MS));
}

static int e_t_getch_poll(void)
{
 extern int e_d_async_pending;
 extern void e_d_place_cursor_in_messages(void);
 int c;
 WpeWaitMark wait_mark;           /* what the owner had seen before the wait */
 int notice;                      /* what the owner says happened during it */
#ifdef HAVE_LIBGPM
 /* GPM (bare Linux console) delivers mouse events on its own fd, not stdin.
    ncurses does not pump it here (we opened the gpm connection ourselves), so
    the input loop must poll gpm_fd and drain it via WpeGpmReadable -- otherwise
    the pointer never moves and clicks never register on the console. */
 extern int g_gpm_click_pending;
 void WpeGpmReadable(int fd, void *data);
 int WpeGpmFd(void);
#endif

 /* Not watched yet (or refused while every slot was taken): try again on
    every key read, so the keyboard and the console mouse come back as soon
    as a stream closes. */
 if (!s_t_stdin_registered)
  s_t_stdin_registered = (e_fd_watch(STDIN_FILENO, POLLIN, NULL, NULL, "the keyboard") == 0);
#ifdef HAVE_LIBGPM
 if (!s_t_gpm_registered && WpeGpmFd() >= 0)
  s_t_gpm_registered = (e_fd_watch(WpeGpmFd(), POLLIN, WpeGpmReadable, NULL, "the console mouse") == 0);
#endif
 for (;;)
 {
  if (e_t_pending_walk_ran())
   return(WPE_RESIZE);
  c = e_t_read_raw(e_t_key_read_wait_ms(s_t_stdin_registered));
  if (c != E_T_NO_BYTE)
   return c;
  if (e_t_input_is_gone())
   e_t_input_ended();
  if (e_d_async_pending)
   e_d_place_cursor_in_messages();
  wait_mark = wpe_paint_wait_begin();
  e_fd_key_wait(s_t_stdin_registered);
  /* A build that ended while the editor waited can put another window on
     top, and an answer can wait for the key loop's turn.  No physical key
     was consumed, so the wait says so with a code of its own: the key loop
     that was waiting goes round, and the dispatcher enters the loop of the
     window the user now sees.  A box that owns the screen keeps both behind
     itself, so only the editor's own loops, at depth 0, are told. */
  notice = wpe_paint_wait_notice(&wait_mark);
  if (notice)
   return(notice);
  /* A callback that ran during the wait noted a resize or a lost screen:
     the walk runs here, between two callbacks, as X11's reader does. */
  if (e_t_pending_walk_ran())
   return(WPE_RESIZE);
#ifdef HAVE_LIBGPM
  if (g_gpm_click_pending)
  {
   g_gpm_click_pending = 0;   /* e_mouse already filled by WpeGpmHandler */
   return (-1);
  }
#endif
 }
}

/* After a bare ESC, wait at most this long (ms) for a following byte before
   deciding it was Esc alone. An Alt-<key> combo sends ESC and the key together,
   so they arrive within this window; a lone Esc does not. Matches the ncurses
   set_escdelay(25) above. */
#define ESC_ALT_DELAY_MS 25

/* Bit 0x20 of an SGR button field marks a motion report (a drag). */
#define SGR_MOUSE_MOTION_BIT 0x20

/* Map an SGR (1006) mouse report's button field @b and final byte @final to the
   ncurses bstate bits e_t_mouse_apply_event() expects, so a hand-decoded SGR
   event is indistinguishable from one getmouse() would have returned.  Bit 0x40
   marks the wheel (64 = up, 65 = down); otherwise the low two bits pick the
   button and @final is 'M' for a press/motion or 'm' for a release. */
static mmask_t e_t_sgr_bstate(int b, int final)
{
 if (b & 0x40)
#if defined(BUTTON4_PRESSED) && defined(BUTTON5_PRESSED)
  return (b & 1) ? BUTTON5_PRESSED : BUTTON4_PRESSED;   /* wheel down / up */
#else
  /* OpenBSD's base curses defines no wheel-button constants; the wheel is
     not dispatched through the button bitmask anyway, so report no buttons. */
  return 0;
#endif
 if (b & SGR_MOUSE_MOTION_BIT)
 {
  /* A drag report: the button is already down, so this moves the pointer
     and presses nothing, as getmouse reports it. */
#ifdef REPORT_MOUSE_POSITION
  return REPORT_MOUSE_POSITION;
#else
  return 0;
#endif
 }
 if (final == 'm')
 {
  switch (b & 3)
  {
   case 0:  return BUTTON1_RELEASED;
   case 1:  return BUTTON2_RELEASED;
   case 2:  return BUTTON3_RELEASED;
   default: return 0;
  }
 }
 switch (b & 3)
 {
  case 0:  return BUTTON1_PRESSED;
  case 1:  return BUTTON2_PRESSED;
  case 2:  return BUTTON3_PRESSED;
  default: return 0;     /* b&3 == 3: motion with no button held */
 }
}

/**
 * e_t_mouse_wheel_key - The scroll key a wheel event stands for, else 0.
 * @bstate: the ncurses button state of the event.
 *
 * X11 and Wayland report a wheel step as WPE_SCROLL_UP / WPE_SCROLL_DOWN; the
 * terminal used to fold it into the button bitmask, where it carried no
 * button and reached the editor as a bare caret placement at the pointer, so
 * rolling the wheel over a terminal window moved the caret instead of the
 * view.  Reporting the same key gives the terminal the same scroll.
 */
static int e_t_mouse_wheel_key(mmask_t bstate)
{
#if defined(BUTTON4_PRESSED) && defined(BUTTON5_PRESSED)
 if (bstate & BUTTON4_PRESSED)
  return(WPE_SCROLL_UP);
 if (bstate & BUTTON5_PRESSED)
  return(WPE_SCROLL_DOWN);
#endif
 (void)bstate;
 return(0);
}

/* Decode an SGR mouse report "ESC [ < b ; x ; y M|m" whose introducer bytes
   (ESC '[' '<') have already been read by e_t_csi_key().  ncurses folds an SGR
   report into a KEY_MOUSE event only when its terminfo entry advertises an
   SGR-capable kmous; where it does not -- FreeBSD's termcap console, OpenBSD's
   base curses -- the raw bytes arrive here instead, so the console mouse would
   silently do nothing.  Parse the report directly, fold it into the persistent
   button state via e_t_mouse_apply_event(), and return the mouse sentinel (-1),
   or the scroll key for a wheel step, so e_t_getch() reports the event exactly
   as it does for the KEY_MOUSE path.
   On Linux/NetBSD, ncurses consumes SGR into KEY_MOUSE and the '<' branch never
   fires, so this is inert there -- no double handling, no regression.  Returns
   0 on a malformed report so the caller can fall through to its generic path. */
static int e_t_sgr_mouse(void)
{
 int n[3], i, c, final, wheel;
 MEVENT mev;

 n[0] = n[1] = n[2] = 0;
 for (i = 0; i < 3; i++)
 {
  while ((c = e_t_next_byte(ESC_ALT_DELAY_MS)) >= '0' && c <= '9')
   n[i] = n[i] * 10 + (c - '0');
  if (i < 2 && c != ';')
   return(0);
 }
 final = c;
 if (final != 'M' && final != 'm')
  return(0);

 mev.bstate = e_t_sgr_bstate(n[0], final);
 mev.x = n[1] - 1;     /* SGR coordinates are 1-based; cells are 0-based */
 mev.y = n[2] - 1;
 mev.z = 0;
 e_t_mouse_apply_event(&mev);
 wheel = e_t_mouse_wheel_key(mev.bstate);
 if (wheel != 0)
  return(wheel);
 return(-1);
}

/* The longest escape sequence tail kept.  The longest key report is a
   kitty one with its shifted and base keys and text, about 40 bytes; a
   longer one is not a key and is dropped whole. */
#define E_T_CSI_TAIL_MAX 48

/* ECMA-48: a control sequence is parameter bytes (digits, ':', ';', and the
   private markers '<' '=' '>' '?'), intermediate bytes, and one final byte. */
#define E_T_CSI_INTERMEDIATE_FIRST 0x20
#define E_T_CSI_FINAL_FIRST        0x40
#define E_T_CSI_FINAL_LAST         0x7e

/**
 * e_t_csi_read_tail - Read the rest of an escape sequence the keyboard sent.
 * @first: the byte already read after the introducer.
 * @tail: out, @first and the bytes after it, up to and including the final
 *   byte.
 * @size: the room in @tail.
 *
 * Reads to the sequence's final byte, whatever its parameters hold, so a
 * kitty report with ':' parts or a longer tail is taken whole and never
 * leaks its end into the text.  A sequence that does not fit in @tail is
 * read to its end and dropped.  Waits only the Alt delay for each byte, so
 * a sequence that stops short (a lone ESC [ typed by hand) does not hold the
 * editor; a byte that cannot belong to a sequence (Enter, another ESC) is
 * left for the next read.
 * Return: how many bytes are in @tail, 0 when the sequence was dropped.
 */
static size_t e_t_csi_read_tail(int first, char *tail, size_t size)
{
 size_t n = 0;
 int c = first;
 int overflow = 0;

 for (;;)
 {
  if (c == E_T_NO_BYTE)
   return(0);
  if (c > E_T_BYTE_MAX || c < E_T_CSI_INTERMEDIATE_FIRST ||
      c > E_T_CSI_FINAL_LAST)
  {
   if (c >= 0 && c <= E_T_BYTE_MAX)
    e_t_push_back(c);
   return(0);
  }
  if (n < size)
   tail[n++] = (char)c;
  else
   overflow = 1;
  if (c >= E_T_CSI_FINAL_FIRST)
   break;
  c = e_t_next_byte(ESC_ALT_DELAY_MS);
 }
 if (overflow)
  return(0);
 return(n);
}

/**
 * e_t_csi_paste_marker - Is this tail a bracketed-paste marker?
 * @tail: the sequence's tail; @n: its length.
 *
 * The terminal wraps pasted text in "ESC [ 200 ~" and "ESC [ 201 ~".  They
 * are not keys, so they never go to the key table.
 * Return: WPE_PASTE_BEG, WPE_PASTE_END, or 0 when the tail is neither.
 */
static int e_t_csi_paste_marker(const char *tail, size_t n)
{
 if (n == 4 && strncmp(tail, "200~", 4) == 0)
  return(WPE_PASTE_BEG);
 if (n == 4 && strncmp(tail, "201~", 4) == 0)
  return(WPE_PASTE_END);
 return(0);
}

/**
 * e_t_csi_tail_key - The editor key an escape sequence's tail stands for.
 * @intro: the introducer, '[' or 'O'.
 * @tail: the tail; @n: its length.
 *
 * Gives the same answer for "ESC [ 1;5P" as for the KEY_F(25) ncurses
 * folds it into, so a Ctrl-F chord works whether or not the terminfo entry
 * of the terminal knows it.
 * The report forms of modifyOtherKeys and the kitty protocol are read
 * here too, by the same table, so Ctrl-Shift-P, Ctrl-H and Esc arrive as the
 * keys they are.  Typed text in a report is the character itself.
 * Return: the key code, or 0 when the tail is not a bound key.
 */
static int e_t_csi_tail_key(int intro, const char *tail, size_t n)
{
 return(wpe_key_decode_csi(intro, tail, n));
}

/* The replies a terminal gives to the keyboard questions e_t_keyboard_
   protocol_on asks: kitty's "CSI ? flags u" and xterm's "CSI > 4 ; level m". */
#define WPE_CSI_REPLY_NUMBER_MAX 9999
#define E_T_REPLY_KITTY_FLAGS '?'
#define E_T_REPLY_MOK_LEVEL   '>'
#define E_T_MOK_RESOURCE      4

/**
 * e_t_csi_reply - Is this tail the terminal's answer to a keyboard question?
 * @intro: the introducer; @tail: the tail; @n: its length.
 *
 * Remembers what it says (kitty's flags, modifyOtherKeys' level) for the
 * key-codes view.  An answer is no key.
 * Return: 1 when the tail was an answer, 0 otherwise.
 */
static int e_t_csi_reply(int intro, const char *tail, size_t n)
{
 int first = 0, second = 0, *into = &first;
 size_t i;

 if (intro != '[' || n < 2)
  return(0);
 for (i = 1; i + 1 < n; i++)
 {
  if (tail[i] >= '0' && tail[i] <= '9')
   *into = *into * 10 + (tail[i] - '0');
  else if (tail[i] == ';' && into == &first)
   into = &second;
  else
   return(0);
  if (*into > WPE_CSI_REPLY_NUMBER_MAX)
   return(0);
 }
 if (tail[0] == E_T_REPLY_KITTY_FLAGS && tail[n - 1] == 'u')
 {
  e_t_kitty_flags = first;
  return(1);
 }
 if (tail[0] == E_T_REPLY_MOK_LEVEL && tail[n - 1] == 'm' &&
     first == E_T_MOK_RESOURCE)
 {
  e_t_mok_level = second;
  return(1);
 }
 return(0);
}

/* Decode the tail of a VT100 cursor/navigation escape after we have already read
   ESC and the introducer byte (@intro is '[' for CSI or 'O' for SS3).  ncurses
   keypad() normally folds a whole arrow sequence into one KEY_DOWN/etc. code, but
   the raw escape can slip through un-assembled -- e.g. inside a modal dialog's
   poll loop, where the bytes arrive split across poll cycles -- and then the
   generic ESC handler would mistake ESC '[' for Alt-'[' (e_tast_sim -> 0) and
   leak the final letter ('A'/'B'/...) as a literal, so arrow keys did nothing in
   the Options dialogs and the LSP action picker.  Read the remaining byte(s) and
   return the proper xwpe key, or 0 if it is not a sequence we recognise. */
static int e_t_csi_key(int intro)
{
 char tail[E_T_CSI_TAIL_MAX];
 size_t n;
 int c, marker;

 c = e_t_next_byte(ESC_ALT_DELAY_MS);
 /* "ESC [ < ..." is an SGR (1006) mouse report ncurses did not fold into
    KEY_MOUSE (FreeBSD termcap console / OpenBSD base curses); decode it here. */
 if (c == '<')
  return(e_t_sgr_mouse());
 if (c == E_T_NO_BYTE || c > E_T_BYTE_MAX)
  return(0);
 n = e_t_csi_read_tail(c, tail, sizeof tail);
 if (n == 0)
  return(0);                    /* dropped whole: it was no key */
 marker = e_t_csi_paste_marker(tail, n);
 if (marker != 0)
  return(marker);
 if (e_t_csi_reply(intro, tail, n))
  return(0);
 return(e_t_csi_tail_key(intro, tail, n));
}

/**
 * e_t_console_mods - The shift and control held on a Linux console.
 *
 * A bare console tells the editor its keyboard state through an ioctl
 * (bioskey); no terminal emulator does, and there this is 0.  Alt is not
 * reported: ESC before the key says it.
 * Return: WPE_MOD_* bits.
 */
static unsigned e_t_console_mods(void)
{
 int state = bioskey();
 unsigned mods = WPE_MOD_NONE;

 if (state & 3)
  mods |= WPE_MOD_SHIFT;
 if (state & 4)
  mods |= WPE_MOD_CTRL;
 return(mods);
}

/**
 * e_t_curses_named_key - Decode a code curses made up for a terminfo
 * capability of its own.
 * @ch: the code (KEY_MAX or above: ncurses numbers these keys from
 *   KEY_MAX itself, so the first of them is KEY_MAX).
 * @base: out, the key; @mods: out, its modifiers.
 *
 * Under TERM=xterm-256color, Ctrl-Right, Ctrl-PgDn and the other Ctrl and
 * Alt cursor keys arrive as codes ncurses numbers when it opens the
 * terminal; only their names (kRIT5, kNXT5) say which key they are, so
 * the name is what goes to the key table.
 * Return: 1 when the name is a key the table knows, 0 otherwise.
 */
static int e_t_curses_named_key(int ch, WpeBaseKey *base, unsigned *mods)
{
 return(wpe_key_from_terminfo_name(keyname(ch), e_t_console_mods(), base,
                                   mods));
}

/**
 * e_t_curses_bound_key - Decode a key code by the bytes terminfo bound to it.
 * @ch: a code the key table does not know.
 * @base: out, the key; @mods: out, its modifiers.
 *
 * Some terminfo entries give a modified key's bytes to a standard
 * capability that names another key: under st, Ctrl-End is ked (KEY_EOS),
 * Ctrl-Insert kil1 (KEY_IL) and Ctrl-Delete kclr (KEY_CLEAR); under rxvt,
 * Ctrl-End is kel (KEY_EOL), which st gives to Shift-End.  The code cannot
 * say which key was pressed, but the bytes curses matched can, and they
 * are read as if they had arrived raw.  Where curses has no keybound()
 * those keys stay unknown, as before.
 * Return: 1 when the bytes are a key the table knows, 0 otherwise.
 */
static int e_t_curses_bound_key(int ch, WpeBaseKey *base, unsigned *mods)
{
#ifdef HAVE_KEYBOUND
 char *seq = keybound(ch, 0);
 int found;

 if (seq == NULL)
  return(0);
 found = wpe_key_from_sequence(seq, strlen(seq), base, mods);
 free(seq);
 if (found)
  *mods |= e_t_console_mods();
 return(found);
#else
 (void)ch; (void)base; (void)mods;
 return(0);
#endif
}

/**
 * e_t_curses_table_key - Decode a standard curses key code by the table.
 * @ch: a code below KEY_MAX.
 * @base: out, the key; @mods: out, its modifiers.
 *
 * The layout of terminfo's function keys and the modifiers a console
 * reports are the key table's business, not this file's.
 * Return: 1 when the table knows the code, 0 otherwise.
 */
static int e_t_curses_table_key(int ch, WpeBaseKey *base, unsigned *mods)
{
 return(wpe_key_from_curses(ch, e_t_console_mods(), base, mods));
}

/**
 * e_t_curses_decode - Decode any key curses delivered.
 * @ch: the curses key code (above KEY_CODE_YES).
 * @base: out, the key; @mods: out, its modifiers.
 *
 * The code's name or the table decide first; the bytes bound to the code
 * decide only for a code neither knows, so a terminal whose terminfo
 * spells every key the usual way decodes exactly as it did.
 * Return: 1 for a key, 0 for a code that is no key.
 */
static int e_t_curses_decode(int ch, WpeBaseKey *base, unsigned *mods)
{
 if (ch >= KEY_MAX)
 {
  if (e_t_curses_named_key(ch, base, mods))
   return(1);
 }
 else
 {
  if (e_t_curses_table_key(ch, base, mods))
   return(1);
 }
 return(e_t_curses_bound_key(ch, base, mods));
}

/**
 * e_t_curses_key - The editor key for a key curses delivered.
 * @ch: the curses key code (above KEY_CODE_YES).
 * @extra_mods: modifiers the caller knows (WPE_MOD_ALT after an ESC).
 *
 * The one call between curses' words for a key and the editor's code.
 * Return: the key code, or 0 when the key is not bound.
 */
static int e_t_curses_key(int ch, unsigned extra_mods)
{
 WpeBaseKey base;
 unsigned mods;

 if (!e_t_curses_decode(ch, &base, &mods))
  return(0);
 return(wpe_key_code(base, mods | extra_mods));
}

/**
 * e_t_drain_resizes - Swallow the KEY_RESIZE events queued behind one.
 *
 * A resize often arrives in a burst; only the last size matters.  Same
 * technique as dialog(1) dlg_will_resize().  The first byte that is not a
 * resize is pushed back for the next read.
 */
static void e_t_drain_resizes(void)
{
 int next;

 while ((next = e_t_next_byte(INPUT_NO_WAIT_MS)) == E_T_CURSES(KEY_RESIZE))
  ;
 if (next != E_T_NO_BYTE)
  e_t_push_back(next);
}

/**
 * e_t_keep_handed_output - Keep a command's output on screen across a resize.
 *
 * Curses marks its screen as changed when it resizes, and its next read
 * would put the blank alternate screen over what the command printed.  The
 * marks are cleared so a Hit CR wait or the User Screen keeps the output
 * until the user goes on.
 */
static void e_t_keep_handed_output(void)
{
 untouchwin(stdscr);
 clearok(stdscr, FALSE);
 clearok(curscr, FALSE);
}

/**
 * e_t_take_resize - Take the terminal's new size for the editor.
 *
 * ncurses has already called resizeterm() and updated LINES and COLS.  The
 * grid owner takes the size with its planes; only when it changed does the
 * layout owner lay the desk out again.  If memory is refused the editor stays
 * at the size it had, with its text, and the owner's notice is said at the
 * next key read.
 *
 * Contract of the key owner while the screen is handed to a program (a Hit
 * CR wait, the User Screen): the grid is taken, but the desk is not laid
 * out.  The layout's walk draws the editor's desk into curses' screen, and
 * curses would put that over the command's output at its next read.  The
 * walk is only noted (wpe_layout_note_resize) and runs when the terminal is
 * taken back (e_t_terminal_take_back), where drawing is allowed again.
 * Curses itself marks its screen as changed when it resizes, and its next
 * read would then put the alternate screen back, blank, over the command's
 * output; the marks are cleared before that read, so the wait reads on and
 * the output stays until the user goes on.
 */
static void e_t_take_resize(void)
{
 int old_scol, old_slns;

 if (e_t_term_state == E_T_TERM_HANDED)
  e_t_keep_handed_output();
 e_t_drain_resizes();
 if (e_screen_take(COLS, LINES, &old_scol, &old_slns) != WPE_GRID_CHANGED)
  return;
 if (e_t_term_state == E_T_TERM_HANDED)
  wpe_layout_note_resize(old_scol, old_slns);
 else
  wpe_layout_screen_resized(old_scol, old_slns);
}

/**
 * e_t_decode_key - The editor's key for a byte or curses code just read.
 * @c: what e_t_read_raw returned (never E_T_NO_BYTE).
 * @mode: the E_T_READ_* mode of the read, for a bracketed paste's next key.
 *
 * Folds curses' key codes, the bytes of Tab, Backspace and Esc, the
 * sequences ncurses did not assemble (arrows in a dialog, the keyboard
 * protocols' reports) and ESC followed by a key (Alt) into the one code the
 * editor acts on; a mouse report or a resize is applied and reported as
 * the editor's sentinel.  A code this file's own reader invented (a wheel
 * step, the window on top changing) is already the editor's word for what
 * happened and goes out as it came in.
 * Return: the key code, a sentinel, or 0 for a sequence that is no key.
 */
static int e_t_decode_key(int c, int mode)
{
 extern int g_mouse_buttons;

 s_t_mouse_report_dropped = 0;
 /* The reader above curses' range makes these itself: looking one up in the
    key table finds no binding and would answer "no key at all", so a wait
    that has something to say says nothing.  They lie in the key space, so a
    typed character never has their numbers. */
 if (wpe_key_is_synthetic(c))
  return(c);
 /* A terminal sends NUL for Ctrl-Space (and for Ctrl-` and Ctrl-@, which
    it cannot tell apart).  It is the key Ctrl-Space, not a character to
    type and not "no key". */
 if (c == E_T_NUL_BYTE)
  return(WPE_CTRL_SPACE);
 if (e_t_is_curses(c))
 {
  switch (e_t_curses_value(c))
  {
   case KEY_RESIZE:
    e_t_take_resize();
    return WPE_RESIZE;
#if MOUSE
   case KEY_MOUSE:
   {
    MEVENT mev;
    if (getmouse(&mev) == OK)
    {
     int wheel;
     e_t_mouse_apply_event(&mev);
     if (!s_t_mouse_report_dropped)
      e_t_owe_clicks(&mev);
     wheel = e_t_mouse_wheel_key(mev.bstate);
     if (wheel != 0)
      return(wheel);
     return(-1);
    }
    c = 0;
    break;
   }
#endif
   case KEY_ENTER:  c = WPE_CR; break;   /* the keypad's Enter */
   default:  c = e_t_curses_key(e_t_curses_value(c), WPE_MOD_NONE); break;
  }
 }
 else if ( c == WPE_TAB )
  c = wpe_key_code(WPE_KEY_TAB, e_t_console_mods() & WPE_MOD_SHIFT);
 else if (c == 127)
 {
  /* macOS Terminal.app, kitty and most modern emulators send DEL (0x7f) for
     Backspace, but the xterm-256color terminfo entry advertises kbs=^H, so
     ncurses never folds 0x7f into KEY_BACKSPACE and the byte arrives raw --
     it would otherwise be inserted as ^? into the buffer. */
  c = WPE_DC;
 }
 else if (c == WPE_ESC)
 {
  /* A lone Esc must register on the first press. Wait only briefly for a
     following byte: an Alt-<key> combo sends ESC+key together (arrives within
     the window), a lone Esc does not -- so do not block for a second press.
     Fixes "Esc needs several presses" on the Linux console. */
  c = e_t_next_byte(ESC_ALT_DELAY_MS);
  if (c == E_T_NO_BYTE)
   return(WPE_ESC);
  if (e_t_is_curses(c))
   c = e_t_curses_key(e_t_curses_value(c), WPE_MOD_ALT);   /* ESC then a key is that key with Alt */
  else if (c == 127)
   c = AltBS;
  else if (c >= E_T_UTF8_LEAD_FIRST && c <= E_T_UTF8_LEAD_LAST)
   c = e_t_alt_character_key(c);
  else if (c == '[' || c == 'O')
  {
   /* ESC '[' / ESC 'O' that ncurses did not fold into a KEY_ code: decode the
      cursor/nav sequence so arrow keys still work (dialogs, the LSP picker). */
   int k = e_t_csi_key(c);
   if (k)
    c = k;
   else
    c = e_tast_sim(c);
  }
  else if (c != WPE_ESC)
   c = e_tast_sim(c);
 }
 /* Bracketed-paste markers are never returned as keys (they would insert as
    garbage in the editor); they only raise/lower g_bracketed_paste for the whole
    time the pasted bytes stream, and consumers that care (the dialog line editor)
    check that flag.  Fetch the next real key so callers never see the marker. */
 if (c == WPE_PASTE_BEG) { e_t_paste_set(1); s_t_paste_after_cr = 0; return e_t_read_key(mode); }
 if (c == WPE_PASTE_END) return e_t_paste_ended(mode);
 /* A paste carries verbatim LF newlines; map them to CR so the editor inserts
    real line breaks (a non-bracketed paste used to arrive as CR).  A single-line
    dialog field drops the CR itself while g_bracketed_paste is set.  The LF of
    a CR LF pair is one line ending with its CR, so it is not delivered at all. */
 if (s_t_decoder_paste && e_t_paste_swallows_lf(c)) return e_t_read_key(mode);
 if (s_t_decoder_paste && c == '\n') c = WPE_CR;
 return(c);
}

/**
 * e_t_test_crash_hook - Crash once, after the first screen, when a test asks.
 *
 * A test run that asked for a crash (we_testseam.h) raises SIGSEGV the first
 * time the editor waits for a key on a terminal, so a test can see what the
 * terminal is left in when the editor dies: the keyboard protocol, paste and
 * mouse must all be off again.
 */
static void e_t_test_crash_hook(void)
{
 static int checked = 0;

 if (checked)
  return;
 checked = 1;
 if (wpe_test_crash_wanted())
  raise(SIGSEGV);
}

#if MOUSE
/**
 * e_t_clicks_in - How many clicks one curses mouse report stands for.
 * @bstate: the ncurses button state of the report.
 *
 * Curses folds the press and release pairs it reads together: one pair is a
 * click, two a double click, three a triple click.
 * Return: 1, 2 or 3.
 */
static int e_t_clicks_in(mmask_t bstate)
{
 if (bstate & (BUTTON1_TRIPLE_CLICKED|BUTTON2_TRIPLE_CLICKED
               |BUTTON3_TRIPLE_CLICKED))
  return 3;
 if (bstate & (BUTTON1_DOUBLE_CLICKED|BUTTON2_DOUBLE_CLICKED
               |BUTTON3_DOUBLE_CLICKED))
  return 2;
 return 1;
}

/**
 * e_t_owe_clicks - Keep the clicks a folded report has beyond its first.
 * @mev: the report, already applied as the first click.
 *
 * What the user gets: a fast double click acts twice and a triple click
 * three times, as they would had each pair reached the editor on its own;
 * the first click goes out with the report, the others through
 * e_t_replay_owed_click at the next read that waits for a key.
 */
static void e_t_owe_clicks(const MEVENT *mev)
{
 s_t_clicks_owed = e_t_clicks_in(mev->bstate) - 1;
 s_t_owed_button = e_t_mouse_decode_button(mev->bstate);
 s_t_owed_x = mev->x;
 s_t_owed_y = mev->y;
}

/**
 * e_t_replay_owed_click - Hand out the next click a folded report owes.
 *
 * Asked only by a read that waits for a key (the main loop's and a box's),
 * never by a look at the pointer or a hold: the click before has then been
 * handled to its end, its own holds included, so a hold of the first click
 * never takes the second as its own and every click reaches the handler of
 * the place it was made on.  The click is a press with its release owed, as
 * a click curses folded is.
 * Return: non-zero when a click was handed out (the reader answers the mouse
 * sentinel), 0 when none is owed.
 */
static int e_t_replay_owed_click(void)
{
 extern struct mouse e_mouse;

 if (s_t_clicks_owed <= 0)
  return 0;
 s_t_clicks_owed--;
 g_mouse_buttons = s_t_owed_button;
 e_mouse.x = s_t_owed_x;
 e_mouse.y = s_t_owed_y;
 e_mouse.k = g_mouse_buttons;
 s_t_pending_click_release = 1;
 e_t_sequence_closed = 1;
 return 1;
}
#endif

/**
 * e_t_owed_clicks_drop - Forget the clicks a folded report still owes.
 *
 * A question or a box that keeps only what was typed before it takes no
 * click, so it takes none of the clicks owed either.  A program the first
 * click started gets the terminal with no click owed: the rest of a double
 * click neither ends its Hit CR wait nor acts on the editor after it, as a
 * click made while the program ran never reaches the editor.
 * Return: how many clicks were owed.
 */
static int e_t_owed_clicks_drop(void)
{
 int owed = s_t_clicks_owed;

 s_t_clicks_owed = 0;
 return owed;
}

/**
 * e_t_unread_key - Give a decoded key back to the reader.
 * @key: a key e_t_read_key returned.
 *
 * Whole keys go back, never raw bytes, so what the next read returns is what
 * this one would have returned.
 */
static void e_t_unread_key(int key)
{
 e_t_unread_valid = 1;
 e_t_unread_key_code = key;
}

/**
 * e_t_take_unread_key - Take the key e_t_unread_key gave back, if any.
 * @key: out.
 * Return: 1 when there was one, 0 otherwise.
 */
static int e_t_take_unread_key(int *key)
{
 if (!e_t_unread_valid)
  return(0);
 e_t_unread_valid = 0;
 *key = e_t_unread_key_code;
 return(1);
}

/**
 * e_t_read_key - The only reader of the keyboard on the terminal: the
 * editor's key for what the user typed.
 * @mode: E_T_READ_WAIT to wait for a key while the loop serves its other
 *   streams (the main loop's read); E_T_READ_BLOCK for one blocking read
 *   (a "Hit CR" wait); E_T_READ_NO_WAIT for only a key already typed (the
 *   Run loop, a box's type-ahead, the pointer's level read); E_T_READ_HOLD for the wait of a held button
 *   (what is typed first, else a sleep in the loop for the hold's bound).
 *
 * A key typed during a program's run, a keyboard protocol's report of
 * Ctrl-C and a wait for Enter are all decoded here, by the one decoder, so
 * no reader takes the bytes of a report apart or leaves its end behind as
 * text.  The decoder's answer is a key, a sentinel (the mouse is -1, a
 * wheel step and a resize are keys.h's) or 0 for nothing.
 * Return: the key, or 0 when none came (never in WAIT mode, which waits).
 */
static int e_t_read_key(int mode)
{
 int c, wait_ms;

 if (e_t_take_unread_key(&c))
  return(c);
#if MOUSE
 if (mode == E_T_READ_WAIT && e_t_replay_owed_click())
  return(-1);
#endif
 if (mode == E_T_READ_WAIT)
 {
  e_refresh();
  e_t_test_crash_hook();
  c = e_t_getch_poll();
 }
 else if (mode == E_T_READ_HOLD)
 {
  c = e_t_hold_poll();
  if (c == E_T_NO_BYTE)
   return(0);
 }
 else
 {
  if (mode == E_T_READ_BLOCK)
   wait_ms = E_T_WAIT_BLOCK;
  else
   wait_ms = INPUT_NO_WAIT_MS;
  c = e_t_read_raw(wait_ms);
  if (c == E_T_NO_BYTE)
   return(0);
 }
 c = e_t_decode_key(c, mode);
 if (c == -1 && s_t_mouse_report_dropped)
  c = 0;                      /* a report the ended hold owned: no key */
 /* A decode that finished closes the record, also when it gave 0 (a terminal's
    reply such as CSI ?1u): the next byte starts the next key's record, so a
    reply is never shown as part of the key after it. */
 e_t_sequence_closed = 1;
 return(c);
}

int e_t_getch()
{
 e_screen_say_pending();
 return(e_t_read_key(E_T_READ_WAIT));
}

#else
static int e_t_read_key(int mode)
{
 (void)mode;
 return(e_t_getch());
}

/* The termcap console has no decoder to drop through: nothing is dropped. */
static int e_t_type_ahead_drop(int *pasted)
{
 (void)pasted;
 return(0);
}

/* Nor does it settle or keep a paste; it takes the key it has, as its key taker does. */
static void e_t_type_ahead_settle(void)
{
}

static int e_t_typed_take(int *key)
{
 int c = e_t_kbhit();

 if (c == 0)
  return WPE_TYPED_NONE;
 *key = c;
 return WPE_TYPED_KEY;
}

static int e_t_paste_given_back(int state)
{
 (void)state;
 return(0);
}

static int e_t_input_is_gone(void)
{
 return(0);
}

int e_t_getch()
{
 int c, c2, pshift, bk;

 pshift = 0;
 e_refresh();
 if ((c = fk_getch()) != WPE_ESC)
 {
  if (key_f[20] && c == *key_f[20])
   return(WPE_DC);
  else if (key_f[17] && c == *key_f[17])
   return(ENTF);
  else if ( c == WPE_TAB )
  {
   bk = bioskey(); 
   if (bk & 3) 
    return (WPE_BTAB); 
   else
    return (WPE_TAB); 
  }
  else
   return(c);
 }
 else if ((c = fk_getch()) == WPE_CR)
  return(WPE_ESC);
 bk = bioskey();
 if (bk & 3)
  pshift = WPE_KEY_SHIFT_OFFSET;
 else if (bk & 4)
  pshift = WPE_KEY_CTRL_OFFSET;
 if (c == WPE_ESC)
 {
  if ((c = fk_getch()) == WPE_ESC)
   return(WPE_ESC);
  if ((c2 = e_find_key(c, 1, 1)))
   return(c2 + pshift);
 }
 if ((c2 = e_find_key((char)c, 1, 0)))
  return(c2 + pshift);
 return(e_tast_sim(c + pshift));
}

char e_key_save[10];

int e_find_key(int c, int j, int sw)
{
   int i, k;
   e_key_save[j] = c;
   e_key_save[j+1] = '\0';
   for(i = 0; i < KEYFN; i++)
   {  if(key_f[i] == NULL) continue;
      for(k = 1; k <= j && e_key_save[k] == *(key_f[i] + k); k++);
      if(k > j)
      {  if(*(key_f[i] + k) != '\0') return(e_find_key(fk_getch(), j+1, sw));
	 else if(sw)
	 {  switch(i)
	    {  case 0:  return(AF1);
	       case 1:  return(AF2);
	       case 2:  return(AF3);
	       case 3:  return(AF4);
	       case 4:  return(AF5);
	       case 5:  return(AF6);
	       case 6:  return(AF7);
	       case 7:  return(AF8);
	       case 8:  return(AF9);
	       case 9:  return(AF10);
	       case 10:  return(BUP);
	       case 11:  return(BDO);
	       case 12:  return(CCLE);
	       case 13:  return(CCRI);
	       case 14:  return(EINFG);
	       case 15:  return(CPS1);
	       case 16:  return(CBUP);
	       case 17:  return(ENTF);
	       case 18:  return(CEND);
	       case 19:  return(CBDO);
	       case 20:  return(AltBS);
	       case 21:  return(AF1);
	       case 22:  return(CEND);
	       case 33:  return(BUP+WPE_KEY_SHIFT_OFFSET);
	       case 34:  return(BDO+WPE_KEY_SHIFT_OFFSET);
	       case 35:  return(CCLE+WPE_KEY_SHIFT_OFFSET);
	       case 36:  return(CCRI+WPE_KEY_SHIFT_OFFSET);
	       case 37:  return(CPS1+WPE_KEY_SHIFT_OFFSET);
	       case 38:  return(CBUP+WPE_KEY_SHIFT_OFFSET);
	       case 39:  return(CEND+WPE_KEY_SHIFT_OFFSET);
	       case 40:  return(CBDO+WPE_KEY_SHIFT_OFFSET);
	       case 41:  return(CEND);
	       default:  return(0);
	    }
	 }
	 else
	 {  switch(i)
	    {  case 0:  return(F1);
	       case 1:  return(F2);
	       case 2:  return(F3);
	       case 3:  return(F4);
	       case 4:  return(F5);
	       case 5:  return(F6);
	       case 6:  return(F7);
	       case 7:  return(F8);
	       case 8:  return(F9);
	       case 9:  return(F10);
	       case 10:  return(CUP);
	       case 11:  return(CDO);
	       case 12:  return(CLE);
	       case 13:  return(CRI);
	       case 14:  return(EINFG);
	       case 15:  return(POS1);
	       case 16:  return(BUP);
	       case 17:  return(ENTF);
	       case 18:  return(ENDE);
	       case 19:  return(BDO);
	       case 20:  return(WPE_DC);
	       case 21:  return(HELP);
	       case 22:  return(ENDE);
	       case 23:  return(SF1);
	       case 24:  return(SF2);
	       case 25:  return(SF3);
	       case 26:  return(SF4);
	       case 27:  return(SF5);
	       case 28:  return(SF6);
	       case 29:  return(SF7);
	       case 30:  return(SF8);
	       case 31:  return(SF9);
	       case 32:  return(SF10);
	       case 33:  return(CUP+WPE_KEY_SHIFT_OFFSET);
	       case 34:  return(CDO+WPE_KEY_SHIFT_OFFSET);
	       case 35:  return(CLE+WPE_KEY_SHIFT_OFFSET);
	       case 36:  return(CRI+WPE_KEY_SHIFT_OFFSET);
	       case 37:  return(POS1+WPE_KEY_SHIFT_OFFSET);
	       case 38:  return(BUP+WPE_KEY_SHIFT_OFFSET);
	       case 39:  return(ENDE+WPE_KEY_SHIFT_OFFSET);
	       case 40:  return(BDO+WPE_KEY_SHIFT_OFFSET);
	       case 41:  return(ENDE);
	       default:  return(0);
	    }
	 }
      }
   }
   return(0);
}
#endif

int fk_t_locate(int x, int y)
{
 if (col_num > 0) 
 {
  fk_colset(e_gt_col(cur_x, cur_y));
#ifdef NCURSES
  /* Causes problems.  Reason unknown. - Dennis */
  /*mvaddch(cur_y,cur_x,e_gt_char(cur_x, cur_y));*/
#else
  fputc(e_gt_char(cur_x, cur_y), stdout);
#endif
 }
 cur_x = x;
 cur_y = y;
 term_move(x, y);
 return(y);
}

/**
 * e_t_mouse_decode_button - Which button a mouse report names.
 * @bstate: the ncurses button state of the report.
 *
 * A click the terminal and curses folded together still names the button it
 * was made with: with MOUSE_INTERVAL_MS curses answers a press and a release
 * it read in one go with one BUTTON*_CLICKED, two of those pairs with
 * BUTTON*_DOUBLE_CLICKED and three with BUTTON*_TRIPLE_CLICKED, and the three
 * are one and the same click to the user.  Naming no button for the folded
 * pair leaves the dialog engine a report that carries nothing, which it reads
 * as a wheel step, so a fast double click on a radio would do nothing at all.
 * Return: the button bitmask (1 left, 2 middle, 4 right), or -1 when the
 * report names no button.
 */
static int e_t_mouse_decode_button(mmask_t bstate)
{
 if (bstate & (BUTTON1_PRESSED|BUTTON1_CLICKED
               |BUTTON1_DOUBLE_CLICKED|BUTTON1_TRIPLE_CLICKED)) return 1;
 if (bstate & (BUTTON2_PRESSED|BUTTON2_CLICKED
               |BUTTON2_DOUBLE_CLICKED|BUTTON2_TRIPLE_CLICKED)) return 2;
 if (bstate & (BUTTON3_PRESSED|BUTTON3_CLICKED
               |BUTTON3_DOUBLE_CLICKED|BUTTON3_TRIPLE_CLICKED)) return 4;
 return -1;
}

static int e_t_mouse_is_released(mmask_t bstate)
{
 return (bstate & (BUTTON1_RELEASED|BUTTON2_RELEASED|BUTTON3_RELEASED)) != 0;
}

/**
 * e_t_report_is_owed - Does this mouse report belong to a hold a key ended?
 * @mev: the report, not yet applied.
 *
 * What the user gets: pressing File, dragging to New and typing a key that
 * leaves the menu open, then letting go, chooses nothing: the motion and the
 * release that come after the key are the end of the click the key ended,
 * never a click of their own.  The release ends the debt, and so does a new
 * press; a wheel step is its own event and is never owed.
 * Return: non-zero when the report is to be dropped.
 */
static int e_t_report_is_owed(const MEVENT *mev)
{
 if (!s_t_release_owed)
  return 0;
 if (e_t_mouse_wheel_key(mev->bstate) != 0)
  return 0;
 if (e_t_mouse_decode_button(mev->bstate) >= 0)
 {
  s_t_release_owed = 0;
  return 0;
 }
 if (e_t_mouse_is_released(mev->bstate))
  s_t_release_owed = 0;
 return 1;
}

/* Fold one ncurses mouse event into the persistent button state.
   e_t_getch (KEY_MOUSE) and fk_t_mouse both receive press/release events one
   at a time; g_mouse_buttons accumulates the pressed-button bitmask across
   events so a drag (press, then motion reports) keeps reporting the held
   button until the matching release arrives.  Updates e_mouse.{x,y,k} from the
   event and returns the new button bitmask.

   A fast click can arrive as a single synthesized BUTTON*_CLICKED (or
   _DOUBLE_/_TRIPLE_) bstate with no matching _RELEASED to follow -- this
   happens whenever the terminal/ncurses pair coalesces press+release (e.g.
   macOS Terminal / iTerm, and ncurses for a press and a release it read
   together, which is what MOUSE_INTERVAL_MS asks it to do).  Without an
   explicit release, the bit accumulated here would stay set and any
   held-button drag-tracking loop (submenu, scroll thumb, FM resize,
   ...) would spin forever.  Mark a pending synthetic release; fk_t_mouse
   consumes it on the next no-event poll, so dispatch still observes the
   click but the spin-loop exits one tick later. */
static int e_t_mouse_apply_event(MEVENT *mev)
{
 extern struct mouse e_mouse;
 mmask_t click_mask = BUTTON1_CLICKED | BUTTON2_CLICKED | BUTTON3_CLICKED
                    | BUTTON1_DOUBLE_CLICKED | BUTTON2_DOUBLE_CLICKED
                    | BUTTON3_DOUBLE_CLICKED | BUTTON1_TRIPLE_CLICKED
                    | BUTTON2_TRIPLE_CLICKED | BUTTON3_TRIPLE_CLICKED;
 mmask_t press_mask = BUTTON1_PRESSED | BUTTON2_PRESSED | BUTTON3_PRESSED;
 int is_click   = (mev->bstate & click_mask) != 0;
 int is_press   = (mev->bstate & press_mask) != 0;
 int is_release = e_t_mouse_is_released(mev->bstate);
 int btn = e_t_mouse_decode_button(mev->bstate);

 if (e_t_report_is_owed(mev))
 {
  s_t_mouse_report_dropped = 1;
  return g_mouse_buttons;
 }
 if (btn >= 0)
  g_mouse_buttons |= btn;
 else if (is_release)
  g_mouse_buttons = 0;
 e_mouse.x = mev->x;
 e_mouse.y = mev->y;
 e_mouse.k = g_mouse_buttons;
 if (is_click)
  s_t_pending_click_release = 1;
 else if (is_press || is_release)
  s_t_pending_click_release = 0;
 return g_mouse_buttons;
}

/* Publish the current mouse button state and position into the drag-poll result
   array g[] (g[1] = button bitmask, g[2]/g[3] = x/y in 1/8-cell units).  After
   e_t_mouse_apply_event() e_mouse.{x,y} already mirror the event coordinates, so
   both the KEY_MOUSE and the raw-SGR paths report through this one helper. */
static void e_t_mouse_publish(int *g)
{
 extern struct mouse e_mouse;
 g[1] = g_mouse_buttons;
 g[2] = e_mouse.x * MOUSE_CELL_SUBDIV;
 g[3] = e_mouse.y * MOUSE_CELL_SUBDIV;
}

/**
 * e_t_key_is_mouse_event - Did the key read report a mouse event?
 * @key: what e_t_read_key returned.
 *
 * The decoder applies a mouse report (ncurses' KEY_MOUSE, or the raw SGR
 * report of a terminal whose terminfo lacks an SGR-capable kmous: FreeBSD's
 * termcap console, OpenBSD's base curses) to the button state and returns
 * the mouse sentinel, or the scroll key of a wheel step; a drag ignores the
 * wheel as it always did.
 * Return: 1 for a mouse report, 0 for a key or nothing.
 */
static int e_t_key_is_mouse_event(int key)
{
 return(key == -1 || e_t_key_is_wheel(key));
}

/* Is a held button's hold running: the pointer reads inside it must not wait,
   because the hold's own wait is the one sleep of its turn. */
static int s_t_hold_on = 0;

/* A resize the decoder laid out inside a read the hold made for its level
   (not for its wait): told to the hold at its next wait. */
static int s_t_hold_laid_out = 0;

/**
 * fk_t_grab_pointer - A hold of a mouse button begins (@on) or ends.
 * @on: non-zero at the begin, 0 at the end.
 *
 * The terminal has no pointer to grab; the slot only says whether a hold is
 * running, so the pointer reads inside it do not wait on their own.
 * Return: 0.
 */
int fk_t_grab_pointer(int on)
{
 s_t_hold_on = on;
 s_t_hold_laid_out = 0;
 return(0);
}

#if MOUSE
/**
 * e_t_pointer_fold_key - Fold what a pointer read returned into the button
 * state, and say what it meant to a held button.
 * @key: what e_t_read_key returned: a mouse report, a key, the resize
 * sentinel or 0 for nothing.
 *
 * One body for the level read (fk_t_mouse) and the hold's wait
 * (fk_t_hold_wait).  A mouse report is already applied by the decoder.  A
 * click that came with no release gets its release here.  Any key, Esc
 * included, ends the hold with its own reason (E_HOLD_WAKE_KEY): the release
 * report may be queued behind it in the keyboard stream, but the key goes
 * back to the reader first and the next read would never reach it, so the
 * key is given back to be read after the hold and the hold is told it was
 * not released (cause observed on macOS Terminal: a cursor key pressed right
 * after a menu-bar click is delivered before the release report).  Outside
 * a hold the buttons are cleared and the key given back.  A resize the
 * decoder laid out is told to the hold, not given back: the desk and every
 * box are laid out already.
 * Return: E_HOLD_WAKE_POINTER when the button state may have changed,
 * E_HOLD_WAKE_LAID_OUT for a resize, else E_HOLD_WAKE_NOTHING.
 */
static EHoldWake e_t_pointer_fold_key(int key)
{
 extern struct mouse e_mouse;

 if (e_t_key_is_mouse_event(key))
  return(E_HOLD_WAKE_POINTER);
 if (key == WPE_RESIZE && s_t_hold_on)
 {
  s_t_hold_laid_out = 1;
  return(E_HOLD_WAKE_LAID_OUT);
 }
 if (s_t_pending_click_release)
 {
  g_mouse_buttons = 0;
  e_mouse.k = 0;
  s_t_pending_click_release = 0;
  if (key != 0)
   e_t_unread_key(key);
  return(E_HOLD_WAKE_POINTER);
 }
 if (key == 0)
  return(E_HOLD_WAKE_NOTHING);
 if (s_t_hold_on)
 {
  /* a key typed during a hold ends it with its own reason: the hold is not
     a release, so what the click would have chosen is not chosen.  The key
     is read again by the hold's next wait, so a read made for the level
     tells the hold the same */
  e_t_unread_key(key);
  return(E_HOLD_WAKE_KEY);
 }
 if (g_mouse_buttons != 0)
 {
  g_mouse_buttons = 0;
  e_mouse.k = 0;
 }
 e_t_unread_key(key);
 return(E_HOLD_WAKE_POINTER);
}
#endif

int fk_t_mouse(int *g)
{
#if MOUSE
 int key;

 if (g[0] == 2)
  return(0);
 key = e_t_read_key(E_T_READ_NO_WAIT);
 e_t_pointer_fold_key(key);
 e_t_mouse_publish(g);
 return(0);
#else
 return(0);
#endif
}

#if MOUSE
/**
 * e_t_hold_key_wake - Tell the hold that a key ended it.
 *
 * The buttons are cleared and the release the user has still to make is
 * owed to the hold (e_t_report_is_owed drops it), and the key stays unread
 * for the reader after the hold, so Esc closes the menu it was typed in.
 * Return: E_HOLD_WAKE_KEY.
 */
static EHoldWake e_t_hold_key_wake(void)
{
 extern struct mouse e_mouse;

 g_mouse_buttons = 0;
 e_mouse.k = 0;
 s_t_release_owed = 1;
 return(E_HOLD_WAKE_KEY);
}
#endif

/**
 * fk_t_hold_wait - Wait for the pointer while a button is held (terminal).
 * @bound_ms: the longest wait, or -1.
 *
 * Reports are in-band, so the one decoder runs and a key typed during the
 * hold ends it (E_HOLD_WAKE_KEY: not a release) and is read after it,
 * whole.  The sleep is the editor's loop, so the end request, a child's end
 * and the debugger's stream are served while the button is down.
 * Return: E_HOLD_WAKE_POINTER, E_HOLD_WAKE_LAID_OUT, E_HOLD_WAKE_KEY or
 * E_HOLD_WAKE_NOTHING.
 */
EHoldWake fk_t_hold_wait(int bound_ms)
{
#if MOUSE
 int key;
 EHoldWake wake;

 if (s_t_hold_laid_out)
 {
  s_t_hold_laid_out = 0;
  return(E_HOLD_WAKE_LAID_OUT);
 }
 s_t_hold_bound_ms = bound_ms;
 key = e_t_read_key(E_T_READ_HOLD);
 wake = e_t_pointer_fold_key(key);
 if (wake == E_HOLD_WAKE_KEY)
  return(e_t_hold_key_wake());
 return(wake);
#else
 e_fd_hold_wait(0, bound_ms);
 return(E_HOLD_WAKE_NOTHING);
#endif
}

int e_t_switch_screen(int sw)
{
 static int sav_sw = -1;

 if (sw == sav_sw)
  return(0);
 sav_sw = sw;
 if (sw && beg_scr) 
 {
  term_refresh();
  if (sav_cur)
   e_putp(sav_cur);
  e_putp(beg_scr);
 }
 else if (!sw && swt_scr)
 {
  e_putp(swt_scr);
  if (res_cur)
   e_putp(res_cur);
  term_refresh();
 }
 else
  return(-1);
 return(0);
}

/**
 * e_t_deb_out - Show the program's output (Ctrl-G P / Alt-F5 "Output").
 *
 * The program's stdout/stderr is captured into the Messages window (via the
 * pty drain) in BOTH the terminal and X11 builds, so this is uniform across
 * backends now: raise and focus the Messages panel and scroll to the latest
 * output, the way a modern IDE focuses its integrated output panel.  No
 * backend-specific behaviour, no modal popup, no screen switch.
 *
 * The classic full-screen "user screen" (for programs that paint with cursor
 * positioning or ANSI colour) lives in e_t_user_screen() below; it is not
 * yet bound to a key -- a faithful version (integrated terminal) is planned
 * for a later release.
 */
int e_t_deb_out(FENSTER *f)
{
 extern int e_p_show_program_output(FENSTER *);
 return e_p_show_program_output(f);
}

/**
 * e_t_wait_for_any_key - Block until one key is typed on the bare terminal.
 *
 * Used while the editor has stepped aside (User Screen), where the terminal
 * has the shell's cooked modes.  The key is read raw, with no echo, and with
 * the signal keys and flow control off too: otherwise the user's Ctrl-\ to
 * leave the screen would end the editor with no save, Ctrl-Z would stop it
 * and Ctrl-S would freeze the screen.  The modes found are put back.
 */
static void e_t_wait_for_any_key(const WpeLoop *wait)
{
 struct termios old, raw;

 tcgetattr(0, &old);
 raw = old;
 raw.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
 raw.c_iflag &= ~IXON;
 raw.c_cc[VMIN] = 1;
 raw.c_cc[VTIME] = 0;
 tcsetattr(0, TCSANOW, &raw);
 /* The screen owner reads the key (a signal that interrupts the wait does
    not end it, a resize is read past, and a cursor key is taken whole, not
    left in the text); the end of the input ends the wait. */
 wpe_paint_loop_user_key(wait, WPE_LOOP_READ_HANDED);
 tcsetattr(0, TCSANOW, &old);
}

/**
 * e_t_user_screen - Switch the console to the program's raw full-screen output.
 *
 * Terminal-only.  Drops out of ncurses (endwin), clears the screen and
 * replays the captured program output verbatim, then waits for a keypress
 * before returning to the editor -- the Borland "User Screen" (Alt-F5).
 * Unlike the Messages panel this can show a program that paints (cursor
 * positioning, ANSI colour), because it hands the real terminal back to it.
 *
 * NOT bound to a key yet: the captured buffer is empty after a plain Run and
 * cannot faithfully reproduce a painting program.  The proper version (an
 * integrated VT terminal shared by both backends) is planned for 1.6.4; this
 * function is kept ready to wire to Alt-F5 then.
 */
int e_t_user_screen(FENSTER *f)
{
 extern char *e_d_prog_output;
 extern int e_d_prog_output_len;
 extern void e_d_pty_drain(void);
 static const WpeLoop wait = { "the User Screen", NULL, NULL };
 int i;
 (void)f;

 e_d_pty_drain();
 e_t_terminal_hand_over();
 /* Borland's "User Screen": leave the editor and show the program's own
    full screen.  Replay the captured output VERBATIM -- the bytes the program
    wrote to its terminal, including cursor positioning, ANSI colour and box
    drawing -- so a program that PAINTS shows exactly as it left the screen.
    No headers and no \n->\r\n rewriting (the pty already emits \r\n), which
    would otherwise corrupt cursor-addressed output. */
 (void) i;
 fputs("\033[2J\033[H", stderr);
 if (e_d_prog_output && e_d_prog_output_len > 0)
  fwrite(e_d_prog_output, 1, e_d_prog_output_len, stderr);
 else
 {
  char hint[160];
  int edopt = 0;

  if (WpeEditor)
   edopt = WpeEditor->edopt;
  snprintf(hint, sizeof hint,
           "(no program output yet -- run with %s or start a debug session)",
           wpe_binding_run_key(edopt));
  fputs(hint, stderr);
 }
 /* A discreet, reverse-video prompt on its own line so it does not paint over
    the program's last line. */
 fputs("\033[0m\r\n\033[7m xwpe: press any key to return to the editor \033[0m",
   stderr);
 fflush(stderr);
 wpe_paint_loop_enter(&wait);
 e_t_wait_for_any_key(&wait);
 wpe_paint_loop_leave(&wait);
 e_t_terminal_take_back();
 return(0);
}

int e_t_d_switch_out(int sw)
{
 static int save_sw = 32000;

 if (save_sw == sw)
  return(0);
 save_sw = sw;
 /* In terminal mode, program output is redirected to a file (not the
    tty), so no screen switching is needed during F7/F8 stepping.
    This eliminates the flicker that the original design caused by
    toggling between alternate and normal screen on every step.
    Just repaint the editor when returning from a debug command. */
 if (!sw)
 {
  /* No clearok needed: with pty output capture, the screen was never
     switched away, so ncurses' state is still valid. Just refresh. */
  e_refresh();
 }
 return(sw);
}

void e_exitm(char *s, int n)
{
 e_t_terminal_release();
 if (n != 0)
  printf("\n%s\n", s);
 exit(n);
}

/**
 * e_s_sys_ini - Give a child the whole screen (File > Shell, Execute).
 *
 * The same leave as the compile path: on the console that is
 * e_t_terminal_hand_over, whose endwin already leaves the alternate screen; in
 * xwpe it is a no-op.  It used to add a screen switch after the leave, and on
 * ncurses that switch is a refresh(), which re-entered the alternate screen,
 * raw mode and mouse tracking before the child started -- the shell then
 * looked as if it needed a reset.
 */
int e_s_sys_ini()
{
 return(e_sys_ini());
}

/**
 * e_t_keyboard_fd - The descriptor the console's keys arrive on.
 *
 * Asked by a wait that gives the keyboard to a command the user is
 * watching, so the editor does not wake for keys that are the command's.
 */
int e_t_keyboard_fd(void)
{
 return(STDIN_FILENO);
}

/**
 * e_t_system - Run a command on the terminal the editor stepped aside from
 * (File > Shell, Execute a file, a script run with Ctrl-F9).
 * @plan: the command's start plan, judged and answered.
 *
 * The command has the keyboard until it ends, and the editor keeps serving
 * its other work meanwhile instead of waiting inside the system.
 * Return: the command's wait status, or -1 when it could not be started.
 */
int e_t_system(struct WpeStartPlan *plan)
{
 return(e_shell_run(plan, NULL));
}

/**
 * e_s_sys_end - Take the whole screen back from a child (File > Shell,
 * Execute).
 *
 * The same return as the compile path: e_t_terminal_take_back on the console
 * (the next refresh re-enters the alternate screen and repaints everything),
 * a no-op in xwpe.
 */
int e_s_sys_end()
{
 return(e_sys_end());
}

#endif  /*  Is UNIX       */

