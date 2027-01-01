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
#include "we_codeset.h"       /* the letters of an 8-bit locale's bytes */
#include "we_cancel.h"        /* whether a long work is open: a size is only noted then */
#include "we_testseam.h"      /* the crash a test asked for */
#include "we_fmt.h"           /* the owner of a sentence written into storage */
#include "we_shown.h"         /* whether the screen takes UTF-8 */
#ifdef UNIX

#include <errno.h>
#include <limits.h>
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
static int e_clip_t_os_set(const char *utf8, int len)
{
 if (e_clip_osc52_write(STDOUT_FILENO, utf8, len) != 0)
  return(E_CLIP_REFUSED);
 return(E_CLIP_HANDED);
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
#define MOUSE_CELL_SUBDIV 8   /* g[] reports mouse pos in 1/8-cell units */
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
/* What e_t_next_byte returns when no byte came. */
#define E_T_NO_BYTE      ERR
/* The most bytes one character takes as UTF-8. */
#define E_T_TEXT_CHAR_MAX 4
/* The first number past a byte.  Curses reports a function key as a number
   above KEY_CODE_YES, which collides with the code points of text (U+0199 is
   KEY_RESIZE), so e_t_next_byte tags such a number into this private band
   and the decoder holds it as a CURSES event.  No tagged number ever
   leaves e_t_event_key: each becomes a key of the key space, -1 or 0. */
#define E_T_CURSES_BASE  0x400000
#define E_T_CURSES(k)    (E_T_CURSES_BASE + (k))
/* An event whose key is the editor's own already: a key given back to the
   reader, the size the desk was laid out for, a notice of the loop.  The
   decoder never makes one; e_t_event_key returns its key as it is.  Set in
   the "decided" field of a KEY event. */
#define E_T_KEY_AS_GIVEN 2
/* "unknown": a reply the terminal has not given. */
#define E_T_KEYS_UNKNOWN (-1)

static void e_t_bracketed_paste_enable(void);
static void e_t_bracketed_paste_disable(void);
static void e_t_focus_learn(void);
static void e_t_private_modes_on(void);
static void e_t_private_modes_off(void);
static void e_t_install_suspend_handler(void);
#ifdef NCURSES
/* The private modes are on at the terminal: e_t_private_modes_off writes the
   "off" strings only for modes e_t_private_modes_on switched on. */
static volatile sig_atomic_t s_t_private_modes_set = 0;
#endif
static int e_t_read_key(int mode);
static void e_t_key_facts(WpeKeyFacts *facts);
static int e_t_handed_key(void);
static int e_t_key_is_mouse_event(int key);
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
/* Is a held button's hold running: the pointer reads inside it must not wait,
   because the hold's own wait is the one sleep of its turn. */
static int s_t_hold_on = 0;
/* A key ended a hold while the button was down: the motion and the release
   that follow belong to that hold and are not read as a click, until the
   release comes or a new press (e_t_report_is_owed). */
static int s_t_release_owed = 0;
/* The mouse report just applied was dropped: it gives no key
   (e_t_mouse_take). */
static int s_t_mouse_report_dropped = 0;
/* Clicks curses folded into one report (a double or a triple click) that the
   reader has still to hand out after the first one: how many, with which
   button and on which cell (e_t_owe_clicks, e_t_replay_owed_click). */
static int s_t_clicks_owed = 0;
static int s_t_owed_button = 0;
static int s_t_owed_x = 0;
static int s_t_owed_y = 0;
static int s_t_owed_mods = 0;
/* The reports curses had queued behind the one it handed out, in the order
   they came (e_t_mouse_queue_rest); handed out one by one, before the next
   key is read, by e_t_replay_owed_click. */
#define E_T_MOUSE_QUEUE_MAX 64
/* What a mouse report comes to when it is no press of a button: the oldest
   queued one is the editor's, or a pointer read took a move or a release.
   A press is its negative button mask (-1, -2, -4) as on X11 and Wayland, so
   these two lie far from every mask. */
#define E_T_MOUSE_DEFERRED INT_MIN
#define E_T_MOUSE_MOVED    (INT_MIN + 1)
/* The left button in a button mask: the one button whose hold follows the
   pointer (a drag, a menu, a scroll bar). */
#define E_T_LEFT_BUTTON    1
#if MOUSE
static MEVENT s_t_mouse_queue[E_T_MOUSE_QUEUE_MAX];
static int s_t_mouse_queue_mods[E_T_MOUSE_QUEUE_MAX];   /* a raw report's modifiers */
/* Is the read that is running the pointer's own (a hold's level read or
   wait), not the editor's wait for a key? */
static int s_t_pointer_read = 0;
/* The place of each queued report, of the one being applied and of the owed
   clicks' report in the bytes of the terminal (we_click.h). */
static uint32_t s_t_mouse_queue_place[E_T_MOUSE_QUEUE_MAX];
static uint32_t s_t_apply_place, s_t_owed_place;
#endif
/* The bytes of the shortest mouse report, "Esc [ M" and three.  A report
   begins that far before its last byte, at least. */
#define E_T_PRESS_BYTES 6
/* The bytes read from the terminal so far; it wraps.  A key or a run of mouse
   reports curses folded counts as what the terminal had less of after it. */
static uint32_t s_t_bytes_taken = 0;
/* The count before the last key curses folded. */
static uint32_t s_t_folded_from = 0;
/* The furthest place the click owner was told of. */
static uint32_t s_t_place_told = 0;
static int s_t_mouse_queue_head = 0;
static int s_t_mouse_queue_n = 0;
/* The modifiers a raw SGR mouse report carried (E_MOUSE_MOD_* bits); curses'
   own reports carry theirs in the report's button state. */
static int s_t_raw_mods = 0;
/* Set while a bracketed paste (terminal mode 2004) is streaming, between the
   ESC[200~ and ESC[201~ markers (which are swallowed, never returned as keys).
   The dialog line editor consults it to drop pasted line breaks/tabs so pasted
   text cannot confirm/cancel a dialog. */
int g_bracketed_paste = 0;
/* Run once when a paste ends, then cleared: a reader that put off its repaint
   while the pasted bytes streamed in paints the result here, once. */
void (*e_paste_end_hook)(void) = NULL;
int (*e_paste_pace_hook)(void) = NULL;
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
static void e_t_paste_text_mode(int on);
static int e_t_keys_read_ahead(void);

/* The bytes of the streaming paste taken so far, and when it began, on the
   loop's clock. */
static long s_t_paste_bytes = 0;
static long s_t_paste_since_ms = 0;

/* A paste that takes longer than this says in the bottom row how much of it
   has come, and says it again at this pace.  Its size is not known before
   its end.  No key ends it early: a paste may hold an Esc as text, and the
   terminal sends what the user types in the same stream. */
#define E_T_PASTE_PROGRESS_MS 1000L
#define E_T_PASTE_PROGRESS_PACE_MS 250L
#define E_T_PASTE_PROGRESS_ROOM 64
#define E_T_BYTES_PER_KB 1000L
static char s_t_paste_progress[E_T_PASTE_PROGRESS_ROOM];
static int s_t_paste_progress_shown = 0;
static long s_t_paste_progress_due_ms = 0;

/* A paste is over when its end mark comes, or when a key that begins with
   Esc and is no paste mark comes.  Silence never ends it, however long: a
   cell pasted slowly over a bad line is still the user's text.  After this
   long without a byte the status row says why the keys are text. */
#define E_T_PASTE_SILENT_MS 1000L
#define E_T_PASTE_NOTE "Paste not finished: Esc ends it"
/* When a byte of the streaming paste last came, on the loop's clock. */
static long s_t_paste_last_ms = 0;
/* The note is on the status row. */
static int s_t_paste_note_shown = 0;
/* The silence before the first byte of the key being read, on the loop's
   clock: counted from the last pasted byte to this one's own arrival, so a
   stalled editor, which reads both at once, never reads a silence. */
static long s_t_paste_key_gap_ms = 0;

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
 e_t_paste_text_mode(on);
 s_t_paste_last_ms = (long)wpe_clock_ms();
 s_t_paste_key_gap_ms = 0;
 if (on)
 {
  s_t_paste_bytes = 0;
  s_t_paste_since_ms = s_t_paste_last_ms;
  s_t_paste_progress_due_ms = s_t_paste_since_ms + E_T_PASTE_PROGRESS_MS;
 }
 if (!wpe_paint_keys_give_back())
  g_bracketed_paste = on;
}

/** e_t_status_uncover - Take the paste's line off the status row. */
static void e_t_status_uncover(void)
{
 e_status_over(NULL);                      /* the line kept below, if it is still kept, shows again */
 if (WpeEditor && WpeEditor->fb)
 {
  e_pr_uul(WpeEditor->fb);
  e_refresh();
 }
}

/**
 * e_t_status_cover - Draw a line of the paste over the status row.
 * @line: a line that stays in place while it is shown.
 *
 * The bottom row is the editor's even while a box is open over the text, so
 * the line is drawn at once, not kept until the screen is free.  It lies
 * over the kept line and leaves it to its owner.
 */
static void e_t_status_cover(const char *line)
{
 if (WpeEditor == NULL || WpeEditor->fb == NULL)
  return;
 e_status_over(line);
 e_status_paint(WpeEditor->fb, line);
 e_refresh();
}

/**
 * e_t_paste_note_clear - Take the "paste not finished" note off the status row.
 *
 * What the user gets: the note goes when bytes come again or the paste ends,
 * and the key hints are back.
 */
static void e_t_paste_note_clear(void)
{
 if (!s_t_paste_note_shown)
  return;
 s_t_paste_note_shown = 0;
 e_t_status_uncover();
}

/**
 * e_t_paste_progress_say - Say how much of a long paste has come.
 * @now: the loop's clock.
 *
 * What the user gets: a paste still coming after a second is seen to be
 * going on, with a count that grows.
 */
static void e_t_paste_progress_say(long now)
{
 if (now < s_t_paste_progress_due_ms)
  return;
 s_t_paste_progress_due_ms = now + E_T_PASTE_PROGRESS_PACE_MS;
 WPE_FMT_SHOWN(s_t_paste_progress, "Pasting: %ld kB so far",
               s_t_paste_bytes / E_T_BYTES_PER_KB);
 s_t_paste_progress_shown = 1;
 e_t_status_cover(s_t_paste_progress);
}

/** e_t_paste_progress_clear - The paste is over: its count goes. */
static void e_t_paste_progress_clear(void)
{
 if (!s_t_paste_progress_shown)
  return;
 s_t_paste_progress_shown = 0;
 e_t_status_uncover();
}

/**
 * e_t_paste_note_due -Say on the status row that the paste has gone silent.
 *
 * What the user gets: a terminal that lost the end mark leaves its keys as
 * text; after one second without a byte the row says so and says what ends
 * it, so the user is never left with a dead keyboard and no reason.
 */
static void e_t_paste_note_due(void)
{
 if (!s_t_decoder_paste || s_t_paste_note_shown)
  return;
 if ((long)wpe_clock_ms() < s_t_paste_last_ms + E_T_PASTE_SILENT_MS)
  return;
 s_t_paste_note_shown = 1;
 e_t_status_cover(E_T_PASTE_NOTE);
}

/**
 * e_t_paste_byte_came - A byte of the streaming paste arrived.
 * @begins_key: the byte starts a key (nothing was half arrived before it).
 *
 * Remembers how long the paste was silent before a key began, which is what
 * lets an Esc end it (e_t_event_leaves_paste), and takes the note off the
 * row: the paste is going on.
 */
static void e_t_paste_byte_came(int begins_key)
{
 long now = (long)wpe_clock_ms();

 /* Silence is what the editor saw: it looked, found nothing to read and said
    so on the row.  Time it spent elsewhere, with bytes waiting, is none. */
 if (begins_key)
  s_t_paste_key_gap_ms = s_t_paste_note_shown ? E_T_PASTE_SILENT_MS : 0;
 s_t_paste_last_ms = now;
 e_t_paste_note_clear();
 e_t_paste_progress_say(now);
}

/**
 * e_t_paste_over - The decoder's paste is over.
 *
 * What the user gets: what is typed after it is typed keys.
 */
static void e_t_paste_over(void)
{
 s_t_decoder_paste = 0;
 e_t_paste_text_mode(0);
 e_t_paste_note_clear();
 e_t_paste_progress_clear();
}

/* How a streaming paste's owed paint is asked for: when the bytes ready are
   used up (the reader is about to wait), or while they keep coming, at most
   this often. */
#define E_T_PASTE_PACE_IDLE   0
#define E_T_PASTE_PACE_EVERY  1
#define E_T_PASTE_PACE_MS     100L
/* When the owed paint was last asked for, on the loop's clock. */
static long s_t_paste_pace_ms = 0;

/**
 * e_t_paste_pace_asks - Does the reader owe the editor a turn to paint?
 * @mode: the E_T_READ_* mode of the read; @when: E_T_PASTE_PACE_IDLE or _EVERY.
 *
 * What the user gets: a long paste shows its text as it comes, a picture when
 * the terminal has no more bytes ready and at least every tenth of a second
 * while it has, not only when the paste is over.  Only the editor's own key
 * loop is sent round (WPE_TOP_CHANGED); a box or a hold is never asked.
 * Return: 1 when the reader is to answer WPE_TOP_CHANGED.
 */
static int e_t_paste_pace_asks(int mode, int when)
{
 long now;

 if (mode != E_T_READ_WAIT || !s_t_decoder_paste || e_paste_pace_hook == NULL)
  return(0);
 now = (long)wpe_clock_ms();
 if (when == E_T_PASTE_PACE_EVERY && now < s_t_paste_pace_ms + E_T_PASTE_PACE_MS)
  return(0);
 s_t_paste_pace_ms = now;
 return(e_paste_pace_hook());
}

/* When the reader last showed the screen before a read, and whether it has
   put a showing off since (e_t_show_for_read). */
static long s_t_shown_ms = 0;
static int s_t_show_owed = 0;
/* The terminal's cursor was not moved to where the editor has it, and a
   showing is running, whose moves are made (fk_t_locate). */
static int s_t_move_owed = 0;
static int s_t_showing = 0;

/**
 * e_t_paste_puts_off - Does the editor's window take a paste whose text it
 * paints in turns, so that between them nothing changes on the screen?
 */
static int e_t_paste_puts_off(void)
{
 return(s_t_decoder_paste && e_paste_pace_hook != NULL);
}

/** e_t_show_now - Show what the editor painted, and owe nothing more. */
static void e_t_show_now(void)
{
 s_t_show_owed = 0;
 s_t_shown_ms = (long)wpe_clock_ms();
 e_refresh();
}

/**
 * e_t_show_for_read - The editor is about to read a key: show what it painted.
 *
 * What the user gets: a paste of a whole file goes in at the speed its text is
 * put in.  The window is not painted for a pasted character
 * (e_paste_defers_paint), and to compare the screen with what the terminal
 * shows, for each of them, was two thirds of the work of the paste.  So while
 * such a paste streams the screen is shown every tenth of a second, as often as
 * its owed paint is asked for, and before the reader waits (e_t_show_owed).
 */
static void e_t_show_for_read(void)
{
 if (e_t_paste_puts_off() && (long)wpe_clock_ms() < s_t_shown_ms + E_T_PASTE_PACE_MS)
 {
  s_t_show_owed = 1;
  return;
 }
 e_t_show_now();
}

/** e_t_show_owed - The reader is about to wait: show what it put off. */
static void e_t_show_owed(void)
{
 if (s_t_show_owed)
  e_t_show_now();
}

/**
 * e_t_paste_end_run - A paste's end is reached: act on it.
 *
 * A reader that deferred its repaint paints once now, so a long paste shows
 * up whole at its end instead of being redrawn after every byte.
 * Return: WPE_PASTE_END when a reader asked for the end as a key,
 * WPE_TOP_CHANGED when the key loop is to go round and paint, else 0.
 */
static int e_t_paste_end_run(void)
{
 void (*hook)(void) = e_paste_end_hook;
 int (*pace)(void) = e_paste_pace_hook;

 g_bracketed_paste = 0;
 e_paste_end_hook = NULL;
 e_paste_pace_hook = NULL;
 e_paste_left_out_say();
 if (hook)
  hook();
 if (g_paste_end_wanted)
 {
  g_paste_end_wanted = 0;
  return(WPE_PASTE_END);
 }
 if (pace && pace())
  return(WPE_TOP_CHANGED);
 return(0);
}

/**
 * e_t_paste_ended - The terminal's end-of-paste marker was taken as an event.
 *
 * The paste is over.  A reader that asked for it gets the end as the key
 * WPE_PASTE_END; everyone else gets the next real key, as before.  A waiting
 * box that takes its keys does not come here: it keeps the end in its place
 * among the keys and acts on it where they are given back
 * (e_t_typed_take, e_t_paste_given_back).
 * Return: WPE_PASTE_END for a reader that asked for it, else 0.
 */
static int e_t_paste_ended(void)
{
 int key;

 e_t_paste_over();
 key = e_t_paste_end_run();
 if (key != 0)
  return(key);
 return(wpe_paint_read_gave_no_key());
}
/* CLICKED events carry no following RELEASED; the press bit accumulated into
   g_mouse_buttons would stay set and any held-button loop in
   we_mouse.c / we_menue.c would wait for ever.  The mask of the button of a
   CLICKED just observed, taken off in fk_t_mouse's no-event branch to
   synthesize the release; 0 when none is owed. */
static int s_t_pending_click_release = 0;
int e_t_initscr(void);
int e_t_kbhit(void);
static int e_t_key_take(int want);
static int e_t_type_ahead_drop(int *pasted);
static void e_t_type_ahead_settle(void);
static int e_t_typed_take(int *key);
static int e_t_typed_look(int *key);
#ifdef NCURSES
static int e_t_half_key_ms(void);
#endif
static unsigned long e_t_key_hold(int key);
static int e_t_paste_given_back(int state);
#ifdef NCURSES
static int e_t_paste_take_text(unsigned char *out, int room);
#endif
static void e_t_curses_face(void);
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
#ifdef NCURSES
static void e_t_shown_cell(int at, const SCREENCELL *cell);
#endif

/* e_t_detect_unicode - Decide once whether the terminal's encoding is UTF-8,
   from the C locale's CODESET (setlocale(LC_ALL,"") already ran in we_unix.c).
   Anything that is not UTF-8 (the C locale's ANSI_X3.4-1968, ISO-8859-*, a raw
   serial console) takes the ASCII chrome fallback. */
static void e_t_detect_unicode(void)
{
 e_t_unicode_term = wpe_shown_locale_is_utf8();
}

/* The decoder of the keyboard's bytes.  It lives as long as the terminal
   session and holds the bytes of a character or a sequence that has not all
   arrived. */
static WpeKeyDec s_t_keydec;
/* A look for an Esc is being taken (s_t_look_asked) and is reading (s_t_looking):
   a byte it finds belongs to the key half arrived, and the half is given up
   only once the keyboard is empty. */
static int s_t_look_asked;
static int s_t_looking;

/**
 * e_t_paste_text_mode - Take the bytes of a paste as text, or as keys again.
 * @on: non-zero from the paste's start to its end.
 *
 * What the user gets: what comes inside a bracketed paste is text and never
 * a command: curses is told not to make function keys of it (keypad off) and
 * the decoder makes a key of each byte (wpe_keydec_set_literal).  Both go
 * back as they were when the paste ends or the terminal changes hands.
 * Before curses has started there is no window to tell: NetBSD's own curses
 * ends the program when it is given none.
 */
static void e_t_paste_text_mode(int on)
{
#ifdef NCURSES
 if (stdscr)
  keypad(stdscr, on ? FALSE : TRUE);
#endif
 wpe_keydec_set_literal(&s_t_keydec, on);
 if (!on)
  e_paste_left_out(wpe_keydec_dropped(&s_t_keydec, 1));   /* NULs, which no row can hold */
}

/* Join UTF-8 bytes into characters unless the locale's codeset is an 8-bit
   set.  C and POSIX join them too: a UTF-8 terminal under LANG=C is common. */
static int s_t_assemble_utf8 = 1;
/* The loop's one-shot timer for the decoder's deadline, or WPE_TIMER_NONE.
   It only ends the loop's sleep; the decoder gives its half arrived key up
   when the next read asks. */
static int s_t_keydec_timer = WPE_TIMER_NONE;
/* In an 8-bit locale, the letter of each byte from WPE_KEYDEC_HIGH_FIRST. */
static int s_t_byte_letters[WPE_KEYDEC_HIGH_BYTES];

/**
 * e_t_learn_byte_letters - Read which letter each byte above ASCII is in the
 * locale's 8-bit set.
 * @codeset: the set's name.
 *
 * What the user gets: a Cyrillic letter typed in a KOI8-R terminal is that
 * letter in the text, the same one the screen shows it as, since the screen
 * is written with the same table.  A byte the set has no letter for is the
 * replacement character.  Where the system cannot convert from the set, the
 * C library's own wide characters are taken: Unicode on glibc and musl, the
 * byte's number on macOS and the BSDs.
 */
static void e_t_learn_byte_letters(const char *codeset)
{
 int i;
 wint_t letter;

 if (wpe_codeset_letters(codeset, WPE_KEYDEC_HIGH_FIRST, s_t_byte_letters,
                         WPE_KEYDEC_HIGH_BYTES, WPE_TEXT_REPLACEMENT))
  return;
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
 * e_t_locale_wchar - The wide character the C library has for a letter.
 * @cp: the letter's code point.
 *
 * What the user gets: a letter of his 8-bit set is drawn as that letter also
 * where a wide character of the locale is not Unicode, and a letter the set
 * lacks is never drawn as the one that shares its number.
 * Return: the wide character, or WEOF when the locale's set has no such letter.
 */
static wint_t e_t_locale_wchar(int cp)
{
 int i;

 if (s_t_assemble_utf8 || cp < WPE_KEYDEC_HIGH_FIRST)
  return((wint_t)cp);
 if (cp == WPE_TEXT_REPLACEMENT)
  return(WEOF);
 for (i = 0; i < WPE_KEYDEC_HIGH_BYTES; i++)
 {
  if (s_t_byte_letters[i] == cp)
   return(btowc(WPE_KEYDEC_HIGH_FIRST + i));
 }
 return(WEOF);
}

#define E_T_LAST_C1_CONTROL 0x9F

/**
 * e_t_locale_cols - The columns the terminal gives a letter, or -1 when it
 * cannot show it.
 * @cp: the letter's code point.
 *
 * What the user gets: the euro sign of an ISO-8859-15 terminal is seen on
 * FreeBSD too, whose library calls that byte unprintable.  A letter the 8-bit
 * set itself has is one column there; only its control codes are not shown.
 */
static int e_t_locale_cols(int cp)
{
 wint_t wc = e_t_locale_wchar(cp);
 int cols;

 if (wc == WEOF)
  return(-1);
 cols = e_utf8_scalar_cols((int)wc);
 if (cols < 0 && !s_t_assemble_utf8 && cp > E_T_LAST_C1_CONTROL)
  return(1);
 return(cols);
}

/**
 * e_t_keydec_reset - Start the decoder over, holding nothing, reading bytes
 * the way the terminal's codeset says, and drop its timer.
 *
 * Where the terminal changes hands, half a key from before is not the start
 * of a key after, and a timer armed for it would wake the loop for nothing.
 * An 8-bit locale's bytes stay that locale's letters after every restart.
 */
static void e_t_keydec_reset(void)
{
 wpe_timer_del(s_t_keydec_timer);
 s_t_keydec_timer = WPE_TIMER_NONE;
 e_t_paste_text_mode(0);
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
 const char *codeset = nl_langinfo(CODESET);

 s_t_assemble_utf8 = !wpe_keydec_codeset_is_8bit(codeset, (int)MB_CUR_MAX);
 if (!s_t_assemble_utf8)
  e_t_learn_byte_letters(codeset);
 e_t_keydec_reset();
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

/**
 * e_t_curses_face - Hand the editor what only the curses reader can answer:
 * how long a half arrived key may still take, and the pasted text that has
 * already arrived.
 */
static void e_t_curses_face(void)
{
#ifdef NCURSES
 e_u_half_key_ms = e_t_half_key_ms;
 e_u_paste_text_take = e_t_paste_take_text;
 e_u_keys_read_ahead = e_t_keys_read_ahead;
#endif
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
 e_u_typed_look = e_t_typed_look;
 e_t_curses_face();
 e_u_key_hold = e_t_key_hold;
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

#if defined(NCURSES) && MOUSE
/**
 * e_t_mouse_to_decoder - Have the decoder read the mouse reports, one by one.
 *
 * Curses reads a whole run of SGR reports at one call and keeps them in a
 * ring of eight, so a run of five or more clicks with no key between came
 * out of order and with the newest overwriting the oldest.  Where the
 * terminal's mouse key is the SGR one, curses is told not to take it, and the
 * bytes reach the decoder as they came: every report is read in its turn,
 * however many, and e_t_raw_mouse_key applies it.  Terminals with another
 * mouse report stay with curses (see e_t_mouse_queue_curses).
 * What the user gets: every click acts, in the order it was made.
 */
static void e_t_mouse_to_decoder(void)
{
 const char *kmous = tigetstr("kmous");

 if (kmous == NULL || kmous == (char *)-1)
  return;
 if (wpe_keydec_is_sgr_mouse_key(kmous))
  define_key(kmous, 0);
}
#endif

#ifdef NCURSES
/* Every byte from 0x80 on goes out as it is (use_legacy_coding). */
#define E_T_ALL_HIGH_BYTES 2

/**
 * e_t_codeset_letters_whole - Have curses write the letters of an 8-bit set as
 * they are.
 *
 * What the user gets: the euro sign where the C library calls its byte
 * unprintable (FreeBSD), for which curses would write M-$.  The codes that are
 * no letter never reach curses: e_t_locale_cols gives them no column.
 */
static void e_t_codeset_letters_whole(void)
{
#ifdef NCURSES_EXT_FUNCS
 if (!s_t_assemble_utf8)
  (void) use_legacy_coding(E_T_ALL_HIGH_BYTES);
#endif
}
#endif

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
 /* Curses folds only the sequences that are whole in the tty queue and hands
    everything else over at once, byte by byte: telling Esc from the start of
    a sequence is the decoder's deadline, not a wait inside getch(). */
 set_escdelay(0);
 e_t_codeset_letters_whole();
#if MOUSE
 mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);
 mouseinterval(MOUSE_INTERVAL_MS);
 e_t_mouse_to_decoder();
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

static int e_t_is_linux_console(void);   /* with the keyboard protocols, below */

/* Does the terminal tell when the keyboard comes to its window?  Asked once, before the modes go on. */
static int s_t_focus_told = 0;

#ifdef NCURSES
/**
 * e_t_focus_is_a_key - Does this terminal send @seq for one of its keys?
 * @seq: the report of a window that got or lost the keyboard.
 *
 * On some consoles (SCO, FreeBSD's cons25) "ESC [ I" is Page Up.  A code past
 * curses' own keys is only the terminfo entry's name for the report.
 */
static int e_t_focus_is_a_key(const char *seq)
{
 int code = key_defined(seq);

 return(code != 0 && code <= KEY_MAX);
}
#endif

/**
 * e_t_focus_learn - Decide whether the terminal is asked about its focus, and have the decoder read the reports.
 *
 * What the user gets: Page Up stays Page Up on a console whose key it is.
 */
static void e_t_focus_learn(void)
{
#ifdef NCURSES
 static int asked = 0;

 if (asked)
  return;
 asked = 1;
 if (e_t_is_linux_console() || e_t_focus_is_a_key(E_T_FOCUS_IN_SEQ) || e_t_focus_is_a_key(E_T_FOCUS_OUT_SEQ))
  return;
 define_key(E_T_FOCUS_IN_SEQ, 0);          /* the bytes reach the decoder, as the mouse reports do */
 define_key(E_T_FOCUS_OUT_SEQ, 0);
 s_t_focus_told = 1;
#endif
}

/**
 * e_t_focus_reports - Switch the reports of the terminal window's focus on or off.
 * @on: non-zero for on.
 *
 * What the user gets: a question of the assistant that came while he was in
 * another window counts its second from when he is back, as in the graphical
 * editor.  A program the editor starts gets no reports: it would read them
 * as keys.
 */
static void e_t_focus_reports(int on)
{
 if (!s_t_focus_told)
  return;
 fputs(on ? E_T_FOCUS_ON_STR : E_T_FOCUS_OFF_STR, stdout);
 fflush(stdout);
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
 * cannot tell apart arrive as reports the key decoder reads (we_keydec.c, we_keymap.c).  A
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
 * bracketed paste, the focus reports and the keyboard protocol, in the order a terminal that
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
 e_t_focus_learn();
 e_t_focus_reports(1);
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
 e_t_focus_reports(0);
#if MOUSE
 e_mouse_tracking_disable();
#endif
#endif
}

#ifdef NCURSES
static struct sigaction e_t_ncurses_tstp;
static struct sigaction e_t_our_tstp;

/**
 * e_t_stop_and_write_nothing - Stop as a program without a screen does.
 * @sig: SIGTSTP.
 *
 * For a Ctrl-Z while a program has the terminal: ncurses' handler would paint
 * the editor's screen over the program when both go on.  Returns when the
 * process continues.
 */
static void e_t_stop_and_write_nothing(int sig)
{
 struct sigaction plain;
 sigset_t stop, before;

 memset(&plain, 0, sizeof plain);
 plain.sa_handler = SIG_DFL;
 sigemptyset(&plain.sa_mask);
 sigemptyset(&stop);
 sigaddset(&stop, sig);
 sigaction(sig, &plain, NULL);
 raise(sig);
 sigprocmask(SIG_UNBLOCK, &stop, &before);   /* it stops here */
 sigprocmask(SIG_SETMASK, &before, NULL);
 sigaction(sig, &e_t_our_tstp, NULL);
}

/**
 * e_t_on_suspend - The editor is stopped (SIGTSTP): give the shell its
 * modes, and take them again when it continues.
 * @sig: SIGTSTP.
 *
 * ncurses' own handler ends the screen but knows nothing of the private
 * modes, so a stopped editor left the shell with mouse reports, paste
 * markers and the keyboard protocol on.  This writes the modes off, lets
 * ncurses' handler stop the process, and writes them on when that call
 * returns, which is when the process continues.  Only write() is used.  While
 * a program has the terminal the modes are not the editor's: it only stops.
 */
static void e_t_on_suspend(int sig)
{
 ssize_t n;

 if (!s_t_private_modes_set)
 {
  e_t_stop_and_write_nothing(sig);
  return;
 }
 n = write(STDOUT_FILENO, E_T_PRIVATE_MODES_OFF_STR,
           sizeof E_T_PRIVATE_MODES_OFF_STR - 1);
 (void)n;
 e_t_ncurses_tstp.sa_handler(sig);
 sigaction(SIGTSTP, &e_t_our_tstp, NULL);   /* ncurses put its own back */
 n = write(STDOUT_FILENO, E_T_MOUSE_PASTE_ON_STR,
           sizeof E_T_MOUSE_PASTE_ON_STR - 1);
 if (s_t_focus_told)
  n = write(STDOUT_FILENO, E_T_FOCUS_ON_STR, sizeof E_T_FOCUS_ON_STR - 1);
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
 e_t_end_signals_hold(&prev);
#ifdef NCURSES
 /* Given back before any byte is written, so a signal or an end's clock that
    comes while they are written does not write the release string too. */
 e_t_term_state = E_T_TERM_RELEASED;
#endif
 e_t_keydec_reset();                       /* writes: curses' keypad mode */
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
 * where curses paints (so the bytes follow the picture), and tcsetattr.  The
 * line settings go back before the write and again after it: a terminal whose
 * output is stopped holds the write for ever, and the shell the user gets back
 * must still echo and read lines.  When the terminal is handed over or already
 * given back the screen and the modes are not the editor's to reset, and only
 * the line settings are put back.
 */
static void e_t_terminal_release_from_handler(void)
{
 int len = e_t_release_len;
 int owned = (e_t_term_state == E_T_TERM_OWNED);
 ssize_t n;

 tcsetattr(0, TCSANOW, &otermio);
 e_t_term_state = E_T_TERM_RELEASED;   /* a call that comes while this one writes writes nothing */
 if (owned && len > 0)
 {
  n = write(STDOUT_FILENO, e_t_release_str, (size_t)len);
  (void)n;
 }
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
 /* A terminal of eight colours has no bright backgrounds and no pair was made
    for one: the debugger's line would be black on black.  It takes the plain
    colour of the same hue. */
 if (bg >= 8 && COLORS <= 8)
  bg -= 8;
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

/** e_t_pen - Take the colour of the cell at column @j of row @i for what is written next. */
static void e_t_pen(int j, int i)
{
 if (col_num <= 0)
  fk_attrset(e_gt_col(j, i));
 else
  fk_colset(e_gt_col(j, i));
}

/**
 * e_t_cell_base - The character a screen cell is drawn on.
 * @ch: SCREENCELL.ch.
 *
 * What the user gets: the terminal shows a letter, and not the number of
 * its accent store, wherever it decides on one character of a cell.
 * Return: the base of the cell: the code point, the letter of a cluster, or
 * a blank for an accent alone.
 */
static int e_t_cell_base(int ch)
{
 int scalars[WPE_CELL_SCALARS_MAX];

 wpe_cell_scalars(ch, scalars);
 return scalars[0];
}

#ifdef NCURSES
/**
 * e_t_cell_has_marks - Does a screen cell carry marks on its base?
 * @ch: SCREENCELL.ch.
 *
 * What the user gets: a cell whose base is ASCII (a letter with its accent,
 * an accent alone on its blank) still leaves as one wide character with its
 * marks, so the accent is shown and not dropped with a plain byte.
 * Return: 1 when the cell has one or more marks.
 */
static int e_t_cell_has_marks(int ch)
{
 int scalars[WPE_CELL_SCALARS_MAX];

 return wpe_cell_scalars(ch, scalars) > 1;
}

#define E_T_CELL_WCHARS (WPE_CELL_SCALARS_MAX + 1)  /* the cell and the end */

/* The five skin tones, light to dark, as squares of the same two cells. */
static const int e_t_tone_square[] = { 0x2B1C, 0x1F7E8, 0x1F7E7, 0x1F7EB, 0x2B1B };

/**
 * e_t_stands_alone - What shows half an emoji sequence, a tone or a letter of a flag that stands by itself.
 * @c: the only character of a cell.
 *
 * Terminals draw such a half into the cell before it, where it is not seen, or
 * give it other cells.  A tone is its square and the letter a plain one.
 */
static int e_t_stands_alone(int c)
{
 if (e_utf8_is_regional(c))
  return('A' + (c - E_PLACE_REGIONAL_FIRST));
 if (e_utf8_is_tone(c) && e_t_locale_cols(e_t_tone_square[c - E_PLACE_TONE_FIRST]) == e_t_locale_cols(c))
  return(e_t_tone_square[c - E_PLACE_TONE_FIRST]);
 return(c);
}

/**
 * e_t_cell_wchars_of - The characters one screen cell is sent as.
 * @ch: SCREENCELL.ch; @wc: receives the base and its marks, ended by 0.
 *
 * What the user gets: a letter and its accent leave as one character, which
 * ncurses draws in one column and the terminal composes, so the text and the
 * frame stay where the grid put them.  An accent alone leaves on a blank (the
 * grid's rule, wpe_cell_scalars): sent alone, the terminal would fold it into
 * the cell before it and every later cell of the row would land one column
 * left.  A joiner an emoji ends in is left out: a terminal could draw the
 * emoji of the next cell into this one.
 */
static void e_t_cell_wchars_of(int ch, wchar_t wc[E_T_CELL_WCHARS])
{
 int scalars[WPE_CELL_SCALARS_MAX];
 int n = wpe_cell_scalars(ch, scalars);
 int i, kept = 1;
 wint_t mark;

 if (n > 1 && scalars[n - 1] == E_PLACE_ZWJ && e_utf8_is_pictographic(scalars[0]))
  n--;
 wc[0] = (wchar_t)e_t_locale_wchar(n > 1 ? scalars[0] : e_t_stands_alone(scalars[0]));
 for (i = 1; i < n; i++)
 {
  mark = e_t_locale_wchar(scalars[i]);
  if (mark != WEOF)
   wc[kept++] = (wchar_t)mark;
 }
 wc[kept] = 0;
}

/**
 * e_t_send_wide - Send a cell as one wide character with its marks.
 * @c: the base to show; @cell_ch: SCREENCELL.ch.
 *
 * A curses that keeps fewer marks than the grid draws is given those it keeps.
 */
static void e_t_send_wide(int c, int cell_ch)
{
 cchar_t cc;
 wchar_t wc[E_T_CELL_WCHARS];

 e_t_cell_wchars_of(cell_ch, wc);
 if (c != e_t_cell_base(cell_ch))
  wc[0] = (wchar_t)e_t_locale_wchar(c);
 if (CCHARW_MAX < E_T_CELL_WCHARS)
  wc[CCHARW_MAX] = 0;
 setcchar(&cc, wc, A_NORMAL, 0, NULL);
 add_wch(&cc);
}

typedef struct {
 int first, last;
} EtRange;

/* Marks that have a width of their own (the vowel signs of the Indic scripts and their like, Thai and Lao AM, the
   halfwidth voice marks): the general category Mc of Unicode 16, a gap that holds only zero-width marks closed. */
static const EtRange e_t_spacing_marks[] = {
 {0x903, 0x903}, {0x93B, 0x93B}, {0x93E, 0x94F}, {0x982, 0x983}, {0x9BE, 0x9CC},
 {0x9D7, 0x9D7}, {0xA03, 0xA03}, {0xA3E, 0xA40}, {0xA83, 0xA83}, {0xABE, 0xACC},
 {0xB02, 0xB03}, {0xB3E, 0xB57}, {0xBBE, 0xBCC}, {0xBD7, 0xBD7}, {0xC01, 0xC03},
 {0xC41, 0xC44}, {0xC82, 0xC83}, {0xCBE, 0xCD6}, {0xCF3, 0xD03}, {0xD3E, 0xD4C},
 {0xD57, 0xD57}, {0xD82, 0xD83}, {0xDCF, 0xDDF}, {0xDF2, 0xDF3}, {0xE33, 0xE33},
 {0xEB3, 0xEB3}, {0xF3E, 0xF3F}, {0xF7F, 0xF7F}, {0x102B, 0x103C}, {0x1056, 0x1057},
 {0x1062, 0x1064}, {0x1067, 0x106D}, {0x1083, 0x108C}, {0x108F, 0x108F}, {0x109A, 0x109C},
 {0x1715, 0x1715}, {0x1734, 0x1734}, {0x17B6, 0x17C8}, {0x1923, 0x1938}, {0x1A19, 0x1A1A},
 {0x1A55, 0x1A72}, {0x1B04, 0x1B04}, {0x1B35, 0x1B44}, {0x1B82, 0x1B82}, {0x1BA1, 0x1BAA},
 {0x1BE7, 0x1BF3}, {0x1C24, 0x1C35}, {0x1CE1, 0x1CE1}, {0x1CF7, 0x1CF7}, {0x302E, 0x302F},
 {0xA823, 0xA827}, {0xA880, 0xA881}, {0xA8B4, 0xA8C3}, {0xA952, 0xA953}, {0xA983, 0xA983},
 {0xA9B4, 0xA9C0}, {0xAA2F, 0xAA34}, {0xAA4D, 0xAA4D}, {0xAA7B, 0xAA7D}, {0xAAEB, 0xAAEF},
 {0xAAF5, 0xAAF5}, {0xABE3, 0xABEA}, {0xABEC, 0xABEC}, {0xFF9E, 0xFF9F}, {0x11000, 0x11002},
 {0x11082, 0x11082}, {0x110B0, 0x110B8}, {0x1112C, 0x1112C}, {0x11145, 0x11146}, {0x11182, 0x11182},
 {0x111B3, 0x111C0}, {0x111CE, 0x111CE}, {0x1122C, 0x11235}, {0x112E0, 0x112E2}, {0x11302, 0x11303},
 {0x1133E, 0x1134D}, {0x11357, 0x11357}, {0x11362, 0x11363}, {0x113B8, 0x113CF}, {0x11435, 0x11445},
 {0x114B0, 0x114C1}, {0x115AF, 0x115BE}, {0x11630, 0x1163E}, {0x116AC, 0x116B6}, {0x1171E, 0x11726},
 {0x1182C, 0x11838}, {0x11930, 0x1193D}, {0x11940, 0x11940}, {0x11942, 0x11942}, {0x119D1, 0x119DF},
 {0x119E4, 0x119E4}, {0x11A39, 0x11A39}, {0x11A57, 0x11A58}, {0x11A97, 0x11A97}, {0x11C2F, 0x11C3E},
 {0x11CA9, 0x11CB4}, {0x11D8A, 0x11D96}, {0x11EF5, 0x11EF6}, {0x11F03, 0x11F03}, {0x11F34, 0x11F41},
 {0x1612A, 0x1612C}, {0x16F51, 0x16F87}, {0x16FF0, 0x16FF1}, {0x1D165, 0x1D166}, {0x1D16D, 0x1D172},
};

/* Marks that join the letter before them to the letter after them in one shape: combining class 9 (virama). */
static const EtRange e_t_joining_marks[] = {
 {0x94D, 0x94D}, {0x9CD, 0x9CD}, {0xA4D, 0xA4D}, {0xACD, 0xACD}, {0xB4D, 0xB4D},
 {0xBCD, 0xBCD}, {0xC4D, 0xC4D}, {0xCCD, 0xCCD}, {0xD3B, 0xD3C}, {0xD4D, 0xD4D},
 {0xDCA, 0xDCA}, {0xE3A, 0xE3A}, {0xEBA, 0xEBA}, {0xF84, 0xF84}, {0x1039, 0x103A},
 {0x1714, 0x1715}, {0x1734, 0x1734}, {0x17D2, 0x17D2}, {0x1A60, 0x1A60}, {0x1B44, 0x1B44},
 {0x1BAA, 0x1BAB}, {0x1BF2, 0x1BF3}, {0x2D7F, 0x2D7F}, {0xA806, 0xA806}, {0xA82C, 0xA82C},
 {0xA8C4, 0xA8C4}, {0xA953, 0xA953}, {0xA9C0, 0xA9C0}, {0xAAF6, 0xAAF6}, {0xABED, 0xABED},
 {0x10A3F, 0x10A3F}, {0x11046, 0x11046}, {0x11070, 0x11070}, {0x1107F, 0x1107F}, {0x110B9, 0x110B9},
 {0x11133, 0x11134}, {0x111C0, 0x111C0}, {0x11235, 0x11235}, {0x112EA, 0x112EA}, {0x1134D, 0x1134D},
 {0x113CE, 0x113D0}, {0x11442, 0x11442}, {0x114C2, 0x114C2}, {0x115BF, 0x115BF}, {0x1163F, 0x1163F},
 {0x116B6, 0x116B6}, {0x1172B, 0x1172B}, {0x11839, 0x11839}, {0x1193D, 0x1193E}, {0x119E0, 0x119E0},
 {0x11A34, 0x11A34}, {0x11A47, 0x11A47}, {0x11A99, 0x11A99}, {0x11C3F, 0x11C3F}, {0x11D44, 0x11D45},
 {0x11D97, 0x11D97}, {0x11F41, 0x11F42}, {0x1612F, 0x1612F},
};

/* The first letters of a Hangul syllable, and all that can stand behind one in the same syllable. */
static const EtRange e_t_hangul_first[] = { {0x1100, 0x115F}, {0xA960, 0xA97C} };
static const EtRange e_t_hangul_next[] = { {0x1100, 0x11FF}, {0xA960, 0xA97C}, {0xAC00, 0xD7FB} };

#define E_T_IN(cp, ranges) e_t_in_ranges((cp), (ranges), (int)(sizeof(ranges) / sizeof((ranges)[0])))

/** e_t_in_ranges - Is @cp in one of the @n sorted ranges? */
static int e_t_in_ranges(int cp, const EtRange *ranges, int n)
{
 int low = 0, high = n - 1, mid;

 while (low <= high)
 {
  mid = (low + high) / 2;
  if (cp < ranges[mid].first)
   high = mid - 1;
  else if (cp > ranges[mid].last)
   low = mid + 1;
  else
   return(1);
 }
 return(0);
}

/** e_t_cell_width - The columns the grid gives the character whose first cell is at @at: an emoji two, also when its
    first character is a narrow one (a heart, a keycap). */
static int e_t_cell_width(int at)
{
 if (schirm[at].flags & CELL_WIDE)
  return(2);
 return(e_t_locale_cols(e_t_cell_base(schirm[at].ch)) > 1 ? 2 : 1);
}

/**
 * e_t_joins_before - Could a terminal draw the cell at @at into the picture at @before?
 * @before, @at: neighbours of one row, each the first cell of its character.
 */
static int e_t_joins_before(int before, int at)
{
 int left[WPE_CELL_SCALARS_MAX];
 int i, n, c = e_t_cell_base(schirm[at].ch);

 if (c <= 127 || e_t_locale_cols(c) < 1)
  return(0);
 n = wpe_cell_scalars(schirm[before].ch, left);
 if (left[0] < ' ' || e_t_locale_cols(left[0]) < 1)
  return(0);
 if (E_T_IN(c, e_t_spacing_marks))
  return(1);
 if (E_T_IN(left[0], e_t_hangul_first))
  return(E_T_IN(c, e_t_hangul_next));
 for (i = 1; i < n; i++)
  if (E_T_IN(left[i], e_t_joining_marks))
   return(1);
 return(0);
}

/**
 * e_t_differs_alone - Is the cell at @at one that terminals count differently with no neighbour's help?
 *
 * Every character of more than one code point is: an emoji sequence has the
 * cells of its parts in some terminals, and GNU screen gives each mark a cell.
 */
static int e_t_differs_alone(int at)
{
 int cps[WPE_CELL_SCALARS_MAX];

 if (schirm[at].ch <= 127)
  return(0);
 if (wpe_cell_scalars(schirm[at].ch, cps) > 1)
  return(1);
 return(E_T_IN(cps[0], e_t_spacing_marks) && e_t_locale_cols(cps[0]) > 0);
}

/**
 * e_t_piece_cells - How many cells does the piece that starts at @at take?
 * @at: the first cell of a character; @end: the place behind the row's last cell.
 *
 * A piece is what terminals give a different width: a letter with its vowel
 * sign is one cell in one terminal and two in another.
 * Return: the cells the editor counts for it, 0 when the character is an ordinary one.
 */
static int e_t_piece_cells(int at, int end)
{
 int last = at, next = at + e_t_cell_width(at);

 while (next < end && e_t_joins_before(last, next))
 {
  last = next;
  next += e_t_cell_width(next);
 }
 if (last == at && !e_t_differs_alone(at))
  return(0);
 return((next < end ? next : end) - at);
}

/* What is known of the pieces of each row. */
#define E_T_PIECES_SHOWN 1   /* the terminal shows some, and curses believes blanks there */
#define E_T_PIECES_OWED  2   /* curses was given the blanks, the pieces are still to be written */
static unsigned char e_t_row_pieces[WPE_GRID_MAX_ROWS];

/** e_t_row_has_piece - Does the row whose cells are @first to @end hold a piece? */
static int e_t_row_has_piece(int first, int end)
{
 int at;

 for (at = first; at < end; at += e_t_cell_width(at))
  if (schirm[at].ch >= ' ' && e_t_piece_cells(at, end) > 0)
   return(1);
 return(0);
}

/**
 * e_t_blank_piece - Give curses blanks when a piece stands here.
 * @i, @j: the row and column of a character; @cols: the cells the row has.
 *
 * What the user gets: curses moves by what it believes each character's width
 * to be, so it is told only of characters every terminal counts as it does.
 * The piece is written over the blanks when curses is done (e_t_draw_pieces).
 * Return: the cells the piece takes, 0 for an ordinary character, which the
 * caller sends.
 */
static int e_t_blank_piece(int i, int j, int cols)
{
 int at = i * MAXSCOL + j, cells, k;

 if (!e_t_unicode_term || schirm[at].ch < ' ')
  return(0);
 cells = e_t_piece_cells(at, i * MAXSCOL + cols);
 if (cells == 0)
  return(0);
 for (k = 0; k < cells; k++)
 {
  e_t_pen(j + k, i);
  addch(' ');
  e_t_shown_cell(at + k, &schirm[at + k]);
 }
 e_t_advance_cursor(j + cells - 1, i, COLS);
 e_t_row_pieces[i] = E_T_PIECES_SHOWN | E_T_PIECES_OWED;
 return(cells);
}

/** e_t_raw_putc - One byte to the terminal, past curses; none while the terminal is not the editor's. */
static int e_t_raw_putc(int c)
{
 if (e_t_term_state != E_T_TERM_OWNED)
  return(c);
 return(putchar(c));
}

/** e_t_raw_string - Send one terminfo string past curses; none while the terminal is not the editor's. */
static void e_t_raw_string(const char *s)
{
 if (e_t_term_state != E_T_TERM_OWNED)
  return;
 tputs(s, 1, e_t_raw_putc);
}

/** e_t_raw_move - Place the terminal's cursor at column @x of row @y, whatever column it stands in. */
static void e_t_raw_move(int y, int x)
{
 char *cup = tigetstr("cup");

 if (cup != NULL && cup != (char *)-1)
  e_t_raw_string(tparm(cup, (long)y, (long)x, 0L, 0L, 0L, 0L, 0L, 0L, 0L));
}

/**
 * e_t_raw_pen - The colour of a cell for what is written past curses.
 * @j, @i: the column and row; @more: attributes besides the cell's own.
 *
 * The change goes through curses' own record of the terminal's colour, so
 * curses knows what is switched on when it writes again.
 */
static void e_t_raw_pen(int j, int i, attr_t more)
{
 attr_t attrs;
 short pair;
#ifdef HAVE_INIT_EXTENDED_PAIR
 int wide_pair = 0;
 void *opts = &wide_pair;
#else
 void *opts = NULL;
#endif

 e_t_pen(j, i);
 attr_get(&attrs, &pair, opts);
 vid_puts(attrs | more, pair, opts, e_t_raw_putc);
}

/** e_t_raw_letter - Write one character of the text past curses. */
static void e_t_raw_letter(wchar_t wc)
{
 unsigned char bytes[E_UTF8_MAX_BYTES];
 int k, n = e_utf8_encode((int)wc, bytes);

 for (k = 0; k < n; k++)
  e_t_raw_putc(bytes[k]);
}

/**
 * e_t_raw_cell - Write a cell past curses, as curses writes it.
 * @i, @j: the row and column of its first cell; @bare: leave its marks out.
 * Return: the columns it takes.
 */
static int e_t_raw_cell(int i, int j, int bare)
{
 int at = i * MAXSCOL + j, k, c = e_t_cell_base(schirm[at].ch);
 wchar_t wc[E_T_CELL_WCHARS];

 if (c < NSPCHR)
 {
  e_t_raw_pen(j, i, sp_chr[c < 0 ? 0 : c] & A_ATTRIBUTES);
  e_t_raw_putc((int)(sp_chr[c < 0 ? 0 : c] & A_CHARTEXT));
  return(1);
 }
 e_t_raw_pen(j, i, A_NORMAL);
 e_t_cell_wchars_of(schirm[at].ch, wc);
 for (k = 0; wc[k] && !(bare && k); k++)
  e_t_raw_letter(wc[k]);
 return(e_t_cell_width(at));
}

/**
 * e_t_piece_overrun - How far behind its own cells could a terminal draw a piece?
 * @at: its first cell; @cells: the cells the editor counts for it.
 *
 * As far as with the cells of each of its characters and one for every mark,
 * which is how GNU screen counts.
 */
static int e_t_piece_overrun(int at, int cells)
{
 int cps[WPE_CELL_SCALARS_MAX];
 int k, i, n, wide = 0;

 for (k = 0; k < cells; k += e_t_cell_width(at + k))
 {
  n = wpe_cell_scalars(schirm[at + k].ch, cps);
  for (i = 0; i < n; i++)
   wide += e_t_locale_cols(cps[i]) > 1 ? 2 : 1;
 }
 return(wide > cells ? wide - cells : 0);
}

/**
 * e_t_draw_piece - Write one piece over its blanks and leave the cursor behind its counted cells.
 * @i, @j: the row and column; @cells: the cells the editor counts; @bare: leave the marks out.
 *
 * What the user gets: the text behind stands where he types, however wide the
 * terminal drew the piece.  The row's first cell is written once more on the
 * way: a tmux or a screen in between leaves out a move to where it believes
 * the cursor to be, and would write on from where the piece really ended.
 */
static void e_t_draw_piece(int i, int j, int cells, int bare)
{
 int k;

 e_t_raw_move(i, j);
 for (k = 0; k < cells; )
  k += e_t_raw_cell(i, j + k, bare);
 e_t_raw_putc('\r');
 if (j > 0 && e_t_piece_cells(i * MAXSCOL, i * MAXSCOL + j) == 0)
  e_t_raw_cell(i, 0, 0);
 e_t_raw_move(i, j + cells);
}

/**
 * e_t_only_accents - Is the piece one letter with marks that have no cells by the editor's own count?
 * @at: its first cell; @cells: the cells the editor counts for it.
 *
 * Not with a mark that chooses a style: a digit with one is two cells wide in some terminals.
 */
static int e_t_only_accents(int at, int cells)
{
 int cps[WPE_CELL_SCALARS_MAX];
 int i, n = wpe_cell_scalars(schirm[at].ch, cps);

 if (cells != e_t_cell_width(at))
  return(0);
 for (i = 1; i < n; i++)
  if (e_t_locale_cols(cps[i]) != 0 || cps[i] == E_PLACE_STYLE_TEXT || cps[i] == E_PLACE_STYLE_EMOJI)
   return(0);
 return(1);
}

/**
 * e_t_raw_wrap - Switch off, or on again, that a full row goes on in the next one.
 * @on: 1 to switch it on.
 * Return: 0 when the terminal's description has no way to do both.
 */
static int e_t_raw_wrap(int on)
{
 char *off_seq = tigetstr("rmam"), *on_seq = tigetstr("smam");

 if (off_seq == NULL || off_seq == (char *)-1 || on_seq == NULL || on_seq == (char *)-1)
  return(0);
 e_t_raw_string(on ? on_seq : off_seq);
 return(1);
}

/**
 * e_t_draw_edge_piece - Write a piece that some terminals would draw past the end of its row.
 * @i, @j: the row and column; @cells: the cells the editor counts.
 *
 * What the user gets: a letter in the last columns keeps its accents, and
 * nothing wraps or scrolls.  A terminal that gives an accent a cell would go
 * on in the next row with it, so the row is kept from wrapping meanwhile.
 * Where that cannot be, and for a sequence of emoji, the piece goes without
 * its marks.
 * Return: 1 when it was written whole.
 */
static int e_t_draw_edge_piece(int i, int j, int cells)
{
 int whole = e_t_only_accents(i * MAXSCOL + j, cells) && e_t_raw_wrap(0);

 e_t_draw_piece(i, j, cells, !whole);
 if (whole)
  e_t_raw_wrap(1);
 return(whole);
}

/**
 * e_t_draw_row_pieces - Write the pieces of a row, left to right.
 * @i: the row; @cols: the cells it has on the terminal.
 *
 * The ordinary cells a piece could have been drawn over are written again
 * behind it.
 */
static void e_t_draw_row_pieces(int i, int cols)
{
 int first = i * MAXSCOL, end = first + cols;
 int j, cells, over, whole, covered = 0;

 for (j = 0; j < cols; )
 {
  cells = schirm[first + j].ch >= ' ' ? e_t_piece_cells(first + j, end) : 0;
  if (cells == 0)
  {
   if (j < covered)
    j += e_t_raw_cell(i, j, 0);
   else
    j += e_t_cell_width(first + j);
   continue;
  }
  over = e_t_piece_overrun(first + j, cells);
  whole = j + cells + over <= cols;
  if (whole)
   e_t_draw_piece(i, j, cells, 0);
  else
   whole = e_t_draw_edge_piece(i, j, cells);
  j += cells;
  if (whole && j + over > covered)
   covered = j + over;
 }
}

/**
 * e_t_draw_pieces - Write the pieces curses was given blanks for.
 * @rows, @cols: the cells the terminal has.
 *
 * Called when curses has written the screen.  The cursor and the colour go
 * back to where curses left them.
 */
static void e_t_draw_pieces(int rows, int cols)
{
 int i, drawn = 0;

 if (e_t_term_state != E_T_TERM_OWNED)
  return;
 for (i = 0; i < rows; i++)
 {
  if (!(e_t_row_pieces[i] & E_T_PIECES_OWED))
   continue;
  e_t_draw_row_pieces(i, cols);
  e_t_row_pieces[i] = E_T_PIECES_SHOWN;
  drawn = 1;
 }
 if (!drawn)
  return;
 vid_puts(A_NORMAL, 0, NULL, e_t_raw_putc);
 e_t_raw_move(getcury(curscr), getcurx(curscr));
 fflush(stdout);
}
#else
/** e_t_blank_piece - Without curses nothing remembers widths: each cell is sent as it is. */
static int e_t_blank_piece(int i, int j, int cols)
{
 (void)i;
 (void)j;
 (void)cols;
 return(0);
}

/** e_t_draw_pieces - Without curses no piece was held back. */
static void e_t_draw_pieces(int rows, int cols)
{
 (void)rows;
 (void)cols;
}
#endif

/** e_t_cell_changed - Does the cell at @at differ from what the terminal shows? */
static int e_t_cell_changed(int at)
{
 return(schirm[at].ch != altschirm[at].ch || schirm[at].attr != altschirm[at].attr);
}

/**
 * e_t_row_sent_whole - Is a row sent with all its cells, also those that did not change?
 * @row: the row; @cols: how many cells of it the terminal has.
 *
 * What the user gets: no old picture stays.  A changed row that has a piece
 * (e_t_piece_cells) or had one is written from its start: curses believes
 * blanks there and would leave the picture standing.
 */
static int e_t_row_sent_whole(int row, int cols)
{
#ifdef NCURSES
 int first = row * MAXSCOL, changed = 0;
 int at, had;

 for (at = first; at < first + cols && !changed; at++)
  changed = e_t_cell_changed(at);
 if (!changed)
  return(0);
 had = e_t_row_pieces[row];
 e_t_row_pieces[row] = 0;
 if (!had && !(e_t_unicode_term && e_t_row_has_piece(first, first + cols)))
  return(0);
 wredrawln(stdscr, row, 1);
 return(1);
#else
 (void)row;
 (void)cols;
 return(0);
#endif
}

/**
 * e_t_shown_cell - Record one cell the terminal was just sent.
 * @at: the cell's place in the grid; @cell: what the editor drew in it.
 *
 * What the user gets: the picture the next refresh diffs against says what
 * the terminal shows, so a cell that changes again is sent again.  A wide
 * letter takes the loop's own column past the letter before the record is
 * reached, so the cell is named by its place and not by that column.  Taken
 * from the column, the letter's own cell kept the value it had before the
 * letter was drawn.  The next paint of that cell, a name carried over a list
 * row and put back or a list scrolled back to the entry it showed before,
 * then found no change, sent nothing, and the terminal kept the old letter.
 */
static void e_t_shown_cell(int at, const SCREENCELL *cell)
{
 altschirm[at] = *cell;
}

/**
 * e_t_showing_begin - The screen is about to be sent: hide the cursor, and
 * make the move a streaming paste put off, since the walk over the cells
 * takes the terminal's cursor to be where the editor has it.
 */
static void e_t_showing_begin(void)
{
 s_t_showing = 1;
 if (s_t_move_owed)
  term_move(cur_x, cur_y);
 s_t_move_owed = 0;
 fk_cursor(0);
}

/** e_t_bytes_waiting - How many bytes the terminal has sent that nobody has read. */
static int e_t_bytes_waiting(void)
{
 int waiting = 0;

 if (ioctl(STDIN_FILENO, FIONREAD, &waiting) != 0 || waiting < 0)
  return 0;
 return waiting;
}

/**
 * e_t_count_taken - Count the bytes of what curses gave.
 * @c: what its read answered; @waiting: the bytes that waited before the read.
 *
 * What the user gets: a click made on a shown menu acts, however many arrow
 * keys or clicks were typed ahead of it.  Curses hands three bytes of an arrow
 * out as one key and a run of old mouse reports as one, so those are counted by
 * what is gone from the terminal; a key counted short would leave the clicks
 * after it placed before the screen they were made on.
 */
static void e_t_count_taken(int c, int waiting)
{
 int least = c == KEY_MOUSE ? E_T_PRESS_BYTES : 1;
 int gone;

 if (c == ERR || c == KEY_RESIZE)
  return;
 if (c <= KEY_CODE_YES)
 {
  s_t_bytes_taken++;
  return;
 }
 gone = waiting - e_t_bytes_waiting();
 s_t_folded_from = s_t_bytes_taken;
 s_t_bytes_taken += (uint32_t)(gone > least ? gone : least);
}

/**
 * e_t_count_all_taken - Nothing typed is waiting: every place told of has been read.
 *
 * What the user gets: a click acts after a program he ran, or the system's own
 * flush, took bytes that had waited for the editor.
 */
static void e_t_count_all_taken(void)
{
 if ((int32_t)(s_t_place_told - s_t_bytes_taken) > 0)
  s_t_bytes_taken = s_t_place_told;
}

#if MOUSE
/**
 * e_t_press_place_now - The place after the last byte the terminal has sent.
 *
 * What the user gets: a click is aimed at what the terminal showed when it was
 * made.  The bytes read and the bytes waiting before a screen is sent came
 * before the user saw it.  Asked before the flush: after it, a quick press on
 * the new screen could be waiting too.
 */
static uint32_t e_t_press_place_now(void)
{
 uint32_t now = s_t_bytes_taken + (uint32_t)e_t_bytes_waiting();

 if ((int32_t)(now - s_t_place_told) > 0)
  s_t_place_told = now;
 return now;
}
#endif

/** e_t_showing_end - The cells are sent: show the cursor at column @x of row @y, and flush. */
static void e_t_showing_end(int x, int y)
{
#if MOUSE
 int boxes_changed = e_click_screen_ask();
 uint32_t before = boxes_changed ? e_t_press_place_now() : 0;
#endif

 fk_cursor(1);
 fk_locate(x, y);
 s_t_showing = 0;
 term_refresh();
#if MOUSE
 if (boxes_changed)
 {
  e_click_frame_slow_test();
  e_click_screen_shows(1, before);
 }
#endif
}

/**
 * e_t_cell_left_alone - Is this the cell the screen writer does not send?
 * @i, @j: the row and column; @rows, @cols: the cells the terminal has.
 * Return: 1 for the last cell of the last row when output is written straight to the terminal, since a plain
 * write there scrolls it.  Curses writes that cell as the terminal allows, so with it the cell is sent: left
 * alone, it kept what the old screen held there after a resize (a frame's edge at the end of the bottom row).
 */
static int e_t_cell_left_alone(int i, int j, int rows, int cols)
{
#ifdef NCURSES
 (void)i;
 (void)j;
 (void)rows;
 (void)cols;
 return(0);
#else
 return(i == rows - 1 && j == cols - 1);
#endif
}

/**
 * e_t_codeset_stand_in - What a terminal that is not UTF-8 is sent for @c.
 *
 * The few chrome symbols (close and zoom boxes of a title bar) go as ASCII
 * before the width guard of e_t_refresh, which would see them as unprintable
 * and blank the buttons.  Borders and the scrollbar are not affected (they
 * use ncurses ACS).  Text the terminal cannot show is a mark, never a blank.
 */
static int e_t_codeset_stand_in(int c)
{
 int ascii = wpe_chrome_ascii(c);

 if (ascii)
  return(ascii);
 return(e_t_locale_cols(c) < 0 ? '?' : c);
}

int e_t_refresh()
{
 int x = cur_x, y = cur_y, i, j, c, cell_ch;
 int ref_slns, ref_scol, whole, piece;
 sigset_t block, prev;
 sigemptyset(&block);
 sigaddset(&block, SIGWINCH);
 sigprocmask(SIG_BLOCK, &block, &prev);
 ref_slns = MAXSLNS < LINES ? MAXSLNS : LINES;
 ref_scol = MAXSCOL < COLS  ? MAXSCOL : COLS;
 e_t_showing_begin();
 for(i = 0; i < ref_slns; i++)
  for(j = 0, whole = e_t_row_sent_whole(i, ref_scol); j < ref_scol; j++)
  {
   if (e_t_cell_left_alone(i, j, ref_slns, ref_scol)) break;
   if (whole || e_t_cell_changed(i * MAXSCOL + j))
   {
    int at = i * MAXSCOL + j;   /* the cell written, before j moves past it */
    if (cur_x != j || cur_y != i)
     term_move(j, i);
    piece = whole ? e_t_blank_piece(i, j, ref_scol) : 0;
    if (piece > 0)
    {
     j += piece - 1;
     continue;
    }
    e_t_advance_cursor(j, i, COLS);
    e_t_pen(j, i);
    cell_ch = e_gt_char(j, i);
    c = e_t_cell_base(cell_ch);
    if (!e_t_unicode_term && c > 127)
     c = e_t_codeset_stand_in(c);
    /* Sanitise: reject values that xwpe cannot have produced.
       Valid: 0-12 (sp_chr border/scrollbar chars), 32-127 (ASCII),
       128+ only if wcwidth >= 0 (printable Unicode from UTF-8 decode).
       Everything else is uninitialised SCREENCELL data.
       Fix schirm in place so the garbage is not saved by e_open_view
       and propagated through pic->p save/restore cycles. */
    if (c < 0 || (c >= NSPCHR && c < 32) ||
        (c > 127 && e_t_locale_cols(c) < 0))
    {
     c = ' ';
     cell_ch = ' ';
     e_pr_char(j, i, ' ', 0);
    }
#ifdef NCURSES
    if (c > 127 || e_t_cell_has_marks(cell_ch))
    {
     int cw = e_t_locale_cols(c);
     e_t_send_wide(c, cell_ch);
     /* Skip placeholder cells for wide chars (emoji, CJK = 2 columns) */
     if (cw > 1)
     {
      int k;
      for (k = 1; k < cw && j + k < MAXSCOL; k++)
       e_t_shown_cell(at + k, &schirm[at + k]);
      j += cw - 1;
      cur_x = j + 1;
     }
    }
    else if (c < NSPCHR)
     addch(sp_chr[c]);
    else
     addch(c);
#else
    if (c < NSPCHR)
     e_putp(sp_chr[c]);
    else
     fputc(c, stdout);
#endif
    e_t_shown_cell(at, &schirm[at]);
   }
  }
 e_t_showing_end(x, y);
 e_t_draw_pieces(ref_slns, ref_scol);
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
 * triple click still owes are dropped (e_t_owed_clicks_drop), and those a work
 * has kept meanwhile (wpe_paint_kept_clicks_drop), so the program that click
 * started keeps its Hit CR wait and does not run again after it.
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
 wpe_paint_kept_clicks_drop();
 e_t_keydec_reset();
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
 e_t_keydec_reset();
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
 * e_t_curses_value - The number curses itself gave for a tagged key code.
 * @c: a tagged code, as a CURSES event of the decoder holds it.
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
 * e_t_paste_deadline - When the note of a silent paste is due.
 * Return: the loop clock's millisecond, or -1 when none is due.
 */
static long e_t_paste_deadline(void)
{
 if (!s_t_decoder_paste || s_t_paste_note_shown)
  return(-1);
 return(s_t_paste_last_ms + E_T_PASTE_SILENT_MS);
}

/**
 * e_t_input_deadline - The first time the keyboard needs the loop to wake:
 * the decoder's half arrived key, or the note of a silent paste.
 * Return: the loop clock's millisecond, or -1 for none.
 */
static long e_t_input_deadline(void)
{
 long key_at = wpe_keydec_deadline(&s_t_keydec);
 long paste_at = e_t_paste_deadline();

 if (paste_at < 0)
  return(key_at);
 if (key_at < 0 || paste_at < key_at)
  return(paste_at);
 return(key_at);
}

#ifdef NCURSES
/* A paste is read by the editor itself, a block at a time: curses asks the
   system once for each byte, which made a large paste take long.  What
   curses had already taken is its own queue's, at most this many bytes
   (ncurses queues 137), and it hands those out first: with function keys
   off, as they are between the paste marks, each read through curses takes
   one from the queue and adds none, so after this many the queue is empty. */
#define E_T_CURSES_QUEUE_MAX 256
#define E_T_BLOCK_MAX 4096
/* The longest byte string a terminal description gives a key. */
#define E_T_KEY_STRING_MAX 16

/* What e_t_block_take gives when curses is to be read: no byte of the block,
   or a key it put in curses' own queue. */
#define E_T_BLOCK_EMPTY (ERR - 1)

static unsigned char s_t_block[E_T_BLOCK_MAX];
static int s_t_block_at, s_t_block_len;

/* Whether the fd loop watches the keyboard's descriptor.  One registration
   for the main key read and for a held button's wait, so both sleep on it. */
static int s_t_stdin_registered = 0;

/** e_t_block_left - How many bytes read from the terminal are still to take. */
static int e_t_block_left(void)
{
 return(s_t_block_len - s_t_block_at);
}

/**
 * e_t_block_fill - Add to the block what the terminal has now, with no wait.
 */
static void e_t_block_fill(void)
{
 int left = e_t_block_left();
 ssize_t n;

 memmove(s_t_block, s_t_block + s_t_block_at, (size_t)left);
 s_t_block_at = 0;
 s_t_block_len = left;
 if (wpe_fd_readable_now(STDIN_FILENO) != WPE_FD_READABLE)
  return;
 n = read(STDIN_FILENO, s_t_block + left, sizeof s_t_block - (size_t)left);
 if (n > 0)
 {
  s_t_block_len += (int)n;
  s_t_bytes_taken += (uint32_t)n;
 }
}

#if MOUSE
/* The old mouse report: its key is followed by the button, the column and
   the line, one byte each, above these offsets. */
#define E_T_REPORT_BYTES  3
#define E_T_REPORT_BUTTON 32
#define E_T_REPORT_CELL   33
/* The button bits of the report: which button, or none for a release, the
   keys held with it, and the wheel. */
#define E_T_REPORT_WHICH    3
#define E_T_REPORT_RELEASED 3
#define E_T_REPORT_SHIFT    4
#define E_T_REPORT_ALT      8
#define E_T_REPORT_CTRL     16
#define E_T_REPORT_WHEEL    64
/* How long the bytes of a report cut in two are held for the rest. */
#define E_T_REPORT_HELD_MS 1000
static mmask_t e_t_sgr_bstate(int b, int final);

/* The bytes at the head of the block that wait for the rest of a mouse key or
   its report: how many, how many make the report whole (0 while the key itself
   is not) and until when.  Nothing waits for them: the next read the keyboard
   wakes finds them. */
static int s_t_held_len, s_t_held_need;
static long s_t_held_until;

/**
 * e_t_block_hold - Leave what the block holds there for the bytes still to come.
 * @need: how many bytes make the report whole, 0 while its key is not.
 * Return: E_T_NO_BYTE, what a read with no key gives.
 */
static int e_t_block_hold(int need)
{
 if (s_t_held_len == 0)
  s_t_held_until = (long)wpe_clock_ms() + E_T_REPORT_HELD_MS;
 s_t_held_len = e_t_block_left();
 s_t_held_need = need;
 return(E_T_NO_BYTE);
}

/** e_t_block_held_too_long - Has the time of the held bytes run out? */
static int e_t_block_held_too_long(void)
{
 return(s_t_held_len > 0 && (long)wpe_clock_ms() >= s_t_held_until);
}

/**
 * e_t_block_drop_stale - Throw away a report whose rest never came.  What
 * waits to be read is read first: a rest that came in time while the editor
 * was busy is there, and makes the report whole.
 */
static void e_t_block_drop_stale(void)
{
 if (!e_t_block_held_too_long() || s_t_held_need == 0)
  return;
 e_t_block_fill();
 if (e_t_block_left() >= s_t_held_need)
  return;
 s_t_block_at += s_t_held_len;
 s_t_held_len = 0;
}

/** e_t_begins_mouse_report - Are the @n bytes of @name the start of the mouse key? */
static int e_t_begins_mouse_report(const char *name, int n)
{
 const char *kmous = tigetstr("kmous");

 if (n < 2 || kmous == NULL || kmous == (char *)-1)
  return(0);
 return(strncmp(name, kmous, (size_t)n) == 0 && key_defined(kmous) == KEY_MOUSE);
}

/** e_t_report_bstate - The buttons of a report whose first byte says @b. */
static mmask_t e_t_report_bstate(int b)
{
 int released = (b & E_T_REPORT_WHICH) == E_T_REPORT_RELEASED && !(b & E_T_REPORT_WHEEL);
 mmask_t bstate = released ? e_t_sgr_bstate(0, 'm') : e_t_sgr_bstate(b, 'M');

 if (b & E_T_REPORT_SHIFT)
  bstate |= BUTTON_SHIFT;
 if (b & E_T_REPORT_ALT)
  bstate |= BUTTON_ALT;
 if (b & E_T_REPORT_CTRL)
  bstate |= BUTTON_CTRL;
 return(bstate);
}

/**
 * e_t_block_mouse - The block begins with the @n bytes of the mouse key: read
 * the report behind them and hand it to curses, as curses does with one it
 * reads itself.
 *
 * What the user gets: a click that comes with the end of a paste is a click,
 * and none of its bytes are text; a report cut in two holds nothing up.
 * Return: E_T_BLOCK_EMPTY, or E_T_NO_BYTE while the report is not whole.
 */
static int e_t_block_mouse(int n)
{
 const unsigned char *report;
 MEVENT ev;

 if (e_t_block_left() < n + E_T_REPORT_BYTES)
  e_t_block_fill();
 if (e_t_block_left() < n + E_T_REPORT_BYTES)
  return(e_t_block_hold(n + E_T_REPORT_BYTES));
 report = s_t_block + s_t_block_at + n;
 memset(&ev, 0, sizeof ev);
 ev.bstate = e_t_report_bstate(report[0] - E_T_REPORT_BUTTON);
 ev.x = report[1] - E_T_REPORT_CELL;
 ev.y = report[2] - E_T_REPORT_CELL;
 s_t_block_at += n + E_T_REPORT_BYTES;
 s_t_held_len = 0;
 s_t_bytes_taken -= E_T_PRESS_BYTES;   /* counted with the block, and again when curses gives it */
 ungetmouse(&ev);
 return(E_T_BLOCK_EMPTY);
}
#endif

/**
 * e_t_block_take - The next byte of the block, or the key it begins.
 *
 * Inside a paste every byte is text.  Behind the end mark the block holds
 * what the user typed: the bytes of a key the terminal description names
 * come out as that key, as curses hands them over, when they are all there.
 * Return: the byte, or the curses key code; E_T_BLOCK_EMPTY when curses is to
 * be read; E_T_NO_BYTE while the rest of a mouse report is still to come.
 */
static int e_t_block_take(void)
{
 char name[E_T_KEY_STRING_MAX + 1];
 int n = 0, key = -1;       /* -1: the bytes so far only begin a key */

#if MOUSE
 e_t_block_drop_stale();
 if (e_t_block_left() == 0)
  return(E_T_BLOCK_EMPTY);
#endif
 if (s_t_decoder_paste ||s_t_block[s_t_block_at] == '\0')
  return(s_t_block[s_t_block_at++]);
 while (key < 0 && n < E_T_KEY_STRING_MAX)
 {
  if (n == e_t_block_left())
   e_t_block_fill();
#if MOUSE
  if (n == e_t_block_left() && e_t_begins_mouse_report(name, n) &&
      !e_t_block_held_too_long())
   return(e_t_block_hold(0));
#endif
  if (n == e_t_block_left())
   break;
  name[n] = (char)s_t_block[s_t_block_at + n];
  name[++n] = '\0';
  key = key_defined(name);
 }
#if MOUSE
 if (key == KEY_MOUSE)
  return(e_t_block_mouse(n));
 s_t_held_len = 0;
#endif
 if (key <= 0)
  return(s_t_block[s_t_block_at++]);
 s_t_block_at += n;
 return(key);
}

/**
 * e_t_block_after - Curses gave @c: inside a paste, read what follows it in
 * one block.
 * @c: a byte, a curses key code or E_T_NO_BYTE.
 */
static void e_t_block_after(int c)
{
 if (s_t_decoder_paste && c != E_T_NO_BYTE && c <= KEY_CODE_YES &&
     s_t_paste_bytes >= E_T_CURSES_QUEUE_MAX)
  e_t_block_fill();
}
#endif

/** e_t_keys_read_ahead - Bytes the editor holds that it has not yet taken. */
static int e_t_keys_read_ahead(void)
{
#ifdef NCURSES
 return(e_t_block_left());
#else
 return(0);
#endif
}

/**
 * e_t_next_byte - Take the next byte, or curses key code, off the keyboard.
 * @mode: E_T_READ_NO_WAIT to take only what is already typed, E_T_READ_BLOCK
 *   to hold the editor until a byte comes.
 *
 * The one call of this file that reads the keyboard, and it takes no number
 * of milliseconds: a blocking read ends at the moment the decoder gives up a
 * half arrived Esc (and never earlier), or has no end when the decoder holds
 * nothing with a deadline.  What a paste's block still holds comes first;
 * with the block empty curses reads, which is also where a resize is
 * noticed.  A curses key code is tagged here, and only here,
 * so it is never taken for a byte or a letter.
 * Return: the byte or tagged key code, or E_T_NO_BYTE when none came.
 */
static int e_t_next_byte(int mode)
{
 int c;
#ifdef NCURSES
 long deadline = e_t_input_deadline();
 long left;
 int wait = 0;
 int waiting;

 if (mode == E_T_READ_BLOCK)
 {
  wait = -1;
  if (deadline >= 0)
  {
   left = deadline - (long)wpe_clock_ms();
   if (left < 0)
    left = 0;
   wait = (int)left;
  }
 }
 c = E_T_BLOCK_EMPTY;
 if (e_t_block_left() > 0)
  c = e_t_block_take();
 if (c == E_T_NO_BYTE && mode == E_T_READ_BLOCK)
 {
  s_t_block_at = s_t_block_len;   /* a report never finished: read on */
  s_t_held_len = 0;
  c = E_T_BLOCK_EMPTY;
 }
 if (c == E_T_BLOCK_EMPTY)
 {
  waiting = e_t_bytes_waiting();
  timeout(wait);
  c = getch();
  timeout(-1);
  e_t_count_taken(c, waiting);
  e_t_block_after(c);
 }
 if (s_t_decoder_paste && c != E_T_NO_BYTE)
  s_t_paste_bytes++;
 e_t_sequence_note(c);
 return(e_t_curses_tag(c));
#else
 (void)mode;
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
 * take-back) and answered as WPE_RESIZE, for the owner to read again.  A
 * mouse report is no key: a click made before the command ran, or on its
 * output, neither ends the wait nor leaves the editor to act on it.  On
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
 while ((key == 0 || e_t_key_is_mouse_event(key)) && !e_t_input_is_gone());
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
 int key;

 if (want != WPE_PAINT_ANY_KEY)
  return 0;
#ifdef NCURSES
 key = e_t_read_key(E_T_READ_NO_WAIT);
 return key == E_T_MOUSE_MOVED ? 0 : key;
#else
 return e_t_kbhit();
#endif
}

#ifdef NCURSES
/* The SGR mouse report the decoder made, until e_t_event_key applies it. */
static MEVENT s_t_raw_mouse;

static int e_t_curses_key(int ch, unsigned extra_mods);
static mmask_t e_t_sgr_bstate(int b, int final);

/**
 * e_t_reply_noted - Remember what the terminal said about its keyboard.
 * @ev: a REPLY event.
 *
 * Kitty's flags and modifyOtherKeys' level are what the key-codes view tells
 * the user the terminal answered.  An answer is no key.
 */
static void e_t_reply_noted(const WpeKeyDecEvent *ev)
{
 if (ev->reply_kind == WPE_KEYDEC_REPLY_KITTY_FLAGS)
  e_t_kitty_flags = ev->reply_value;
 else if (ev->reply_kind == WPE_KEYDEC_REPLY_MOK_LEVEL)
  e_t_mok_level = ev->reply_value;
}

/**
 * e_t_clock - The loop's clock, as the decoder counts its deadline.
 * Return: milliseconds.
 */
static long e_t_clock(void)
{
 return((long)wpe_clock_ms());
}

/**
 * e_t_is_passing - Is this token a code that never breaks a key half arrived?
 * @c: what e_t_next_byte returned.
 * Return: non-zero for a resize or a mouse report of curses.
 */
static int e_t_is_passing(int c)
{
#if MOUSE
 if (c == E_T_CURSES(KEY_MOUSE))
  return(1);
#endif
 return(c == E_T_CURSES(KEY_RESIZE));
}

/* What e_t_feed_token fed the decoder. */
#define E_T_FED_NONE   0   /* no token came */
#define E_T_FED_RESIZE 1   /* a resize, which the decoder hands out at once */
#define E_T_FED_OTHER  2   /* any other token */

static int e_t_feed_token(int mode);

/* The bytes behind an Esc that comes after a silent second, which are looked at
   whole: a key's sequence is at most this long, and a longer run is text. */
#define E_T_PASTE_LOOK_MAX 6

/**
 * e_t_test_key_busy - Test seam: hold the editor between two bytes of a key.
 *
 * The k-th Esc the reader took (key-busy:N@k, the first without @k) makes the
 * editor busy for N milliseconds, once, as a long work does between two reads.
 * The clock is read in a loop, not slept on: the editor is busy.
 */
static void e_t_test_key_busy(void)
{
 static int seen;
 long until;
 int ms = wpe_test_fault_count(WPE_TEST_FAULT_KEY_BUSY);

 if (ms <= 0 || ++seen != wpe_test_fault_entry(WPE_TEST_FAULT_KEY_BUSY))
  return;
 until = (long)wpe_clock_ms() + ms;
 while ((long)wpe_clock_ms() < until)
  ;
}

/**
 * e_t_feed_token - Take one token off the keyboard and give it to the decoder.
 * @mode: E_T_READ_BLOCK to hold the editor until a token comes (the Hit CR
 *   wait), else only a token already typed is taken.
 *
 * The one place in this file that reads the keyboard for the decoder and the
 * one that feeds it.  A resize or a mouse report of curses goes in as a code
 * that never breaks a key half arrived; every other token goes in as it came.
 * Return: E_T_FED_NONE, E_T_FED_RESIZE or E_T_FED_OTHER.
 */
static int e_t_feed_token(int mode)
{
 int c, begins_key;

 begins_key = !wpe_keydec_is_partial(&s_t_keydec);
 if (begins_key)
  e_t_sequence_closed = 1;
 c = e_t_next_byte(mode);
 if (c == E_T_NO_BYTE)
  return(E_T_FED_NONE);
 if (s_t_decoder_paste)
  e_t_paste_byte_came(begins_key);
 if (s_t_decoder_paste && c == 0x1b && s_t_paste_key_gap_ms >= E_T_PASTE_SILENT_MS)
 {
  /* An Esc after a silent second may end a paste that lost its end mark: an Esc
     alone does, and so does an Esc with the bytes of one whole key behind it
     and nothing more (an arrow the user pressed); an Esc with more text going
     on behind it is part of a paste that is only slow.  The bytes behind it
     are read here, once, and go to the decoder in the mode the look decided. */
  int look[E_T_PASTE_LOOK_MAX + 1], n = 1, b, i;

  look[0] = c;
  while (n <= E_T_PASTE_LOOK_MAX && WpeTermKeyWaiting() &&
         (b = e_t_next_byte(E_T_READ_NO_WAIT)) != E_T_NO_BYTE)
   look[n++] = b;
  if (n == 1 || (!WpeTermKeyWaiting() &&wpe_keydec_is_one_key(look, n, s_t_assemble_utf8)))
   e_t_paste_text_mode(0);
  wpe_keydec_feed(&s_t_keydec, c, e_t_clock());
  for (i = 1; i < n; i++)
  {
   if (e_t_is_passing(look[i]))
    wpe_keydec_feed_passing(&s_t_keydec, look[i]);
   else
    wpe_keydec_feed_waiting(&s_t_keydec, look[i], e_t_clock());
  }
  return(E_T_FED_OTHER);
 }
 if (e_t_is_passing(c))
  wpe_keydec_feed_passing(&s_t_keydec, c);
 else if (s_t_looking)
  wpe_keydec_feed_waiting(&s_t_keydec, c, e_t_clock());
 else
  wpe_keydec_feed(&s_t_keydec, c, e_t_clock());
 if (c == 0x1b)
  e_t_test_key_busy();
 if (c == E_T_CURSES(KEY_RESIZE))
  return(E_T_FED_RESIZE);
 return(E_T_FED_OTHER);
}

/**
 * e_t_keydec_timer_fired - The decoder's deadline came: nothing to do but
 * end the loop's sleep.
 * @data: unused.
 */
static void e_t_keydec_timer_fired(void *data)
{
 (void)data;
}

/**
 * e_t_keydec_timer_sync - Make the loop wake when the decoder's deadline
 * comes, before it sleeps.
 *
 * What the user gets: a lone Esc acts when its time is up even though no
 * other key follows it, with no fixed wait and no busy loop.  The timer is
 * one-shot, replaced at every sleep and deleted when the decoder holds
 * nothing with a deadline.  When the loop has no slot left the half arrived
 * key is given up at once, because a deadline with no wake would hold the
 * Esc until the next key.
 * Return: non-zero when the decoder gave up its half arrived key (a key may
 * be ready), 0 when the loop may sleep.
 */
static int e_t_keydec_timer_sync(void)
{
 long deadline = e_t_input_deadline();
 long left;

 wpe_timer_del(s_t_keydec_timer);
 s_t_keydec_timer = WPE_TIMER_NONE;
 if (deadline < 0)
  return(0);
 left = deadline - e_t_clock();
 if (left < 0)
  left = 0;
 s_t_keydec_timer = wpe_timer_add(left, 0, e_t_keydec_timer_fired, NULL);
 if (s_t_keydec_timer > 0)
  return(0);
 s_t_keydec_timer = WPE_TIMER_NONE;
 if (wpe_keydec_deadline(&s_t_keydec) < 0)
  return(0);
 wpe_keydec_expire_now(&s_t_keydec);
 return(1);
}

static int e_t_read_key(int mode);
static int e_t_event_key(const WpeKeyDecEvent *ev);
static int e_t_event_leaves_paste(const WpeKeyDecEvent *ev);
static int e_t_read_turn(int mode, WpeKeyDecEvent *ev);
static void e_t_unread_key(int key);
#if MOUSE
static void e_t_owe_clicks(const MEVENT *mev);
static int e_t_mouse_queue_push(const MEVENT *mev, int mods);
static int e_t_mouse_queue_curses(void);
static void e_t_mouse_queue_place_run(int run);
static int e_t_mouse_take(int for_a_hold);
static int e_t_mouse_key_of(mmask_t bstate);
static int e_t_mouse_head_begins_click(void);
static int e_t_replay_owed_click(void);
#endif

/**
 * e_t_press_counts - Did the key just decoded come from a key or button press?
 * @key: what e_t_event_key returned.
 *
 * Motion, a release, a wheel step, a resize and a code of the editor's own
 * are not something the user pressed, so they are not counted among the keys
 * a question ignored.
 * Return: non-zero for a press.
 */
static int e_t_press_counts(int key)
{
 if (key == 0 || key == E_T_MOUSE_MOVED)
  return 0;
 if (wpe_key_is_notice(key))
  return 0;
 return 1;
}

/**
 * e_t_next_looked_event - Take what the keyboard has for a look at the keys
 * of a running work, with no wait.
 * @ev: receives the event.
 *
 * What the user gets: an arrow or function key whose bytes arrive between two
 * looks is never an Esc.  The bytes found are fed first, as bytes that were
 * waiting; the half arrived key is given up only when the keyboard is empty
 * and its own time is up.
 * Return: non-zero when an event was taken.
 */
static int e_t_next_looked_event(WpeKeyDecEvent *ev)
{
 int got;

 s_t_looking = 1;
 got = e_t_read_turn(E_T_READ_NO_WAIT, ev);
 s_t_looking = 0;
 if (got)
  return(1);
 wpe_keydec_expire(&s_t_keydec, e_t_clock());
 return(wpe_keydec_take(&s_t_keydec, ev));
}

/**
 * e_t_next_typed_event - Take what the terminal has already given, with no
 * wait, for the readers that keep or drop what was typed before a box.
 * @ev: receives the event; @drops: the keys are dropped for a question (1),
 *   not only kept or looked at (0).
 *
 * What the user gets: an Esc typed with the keys that raise a question was
 * typed before it, so it is dropped as a key like any other, not left to act
 * on the box a moment later: for a drop, a lone Esc is taken as the key it is
 * so far, because the editor cannot wait for the rest there.  Where the keys
 * are only kept or looked at, a half key waits for its own deadline, so a key
 * whose bytes come a few milliseconds apart is one key.
 * Return: non-zero when an event was taken.
 */
static int e_t_next_typed_event(WpeKeyDecEvent *ev, int drops)
{
 if (s_t_look_asked)
  return(e_t_next_looked_event(ev));
 if (e_t_read_turn(E_T_READ_NO_WAIT, ev))
  return(1);
 /* A lone Esc typed before a question is dropped with the rest; a longer half
    key (Esc [ , Esc O, half a letter) stays in the decoder until its own time
    is up, or its other bytes, a few milliseconds behind, would be cut off. */
 if (drops && wpe_keydec_is_lone_esc(&s_t_keydec))
  wpe_keydec_expire_now(&s_t_keydec);
 else
  wpe_keydec_expire(&s_t_keydec, e_t_clock());
 return(e_t_read_turn(E_T_READ_NO_WAIT, ev));
}

/**
 * e_t_drop_one_event - Drop what one event of the typed-ahead keys is.
 * @ev: the event; @pasted: set when it belongs to a paste.
 * @resized: set when it was a resize, which is kept.
 * Return: 1 when the event was a press that went, else 0.
 */
static int e_t_drop_one_event(const WpeKeyDecEvent *ev, int *pasted, int *resized)
{
 int key = e_t_event_key(ev);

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
 return e_t_press_counts(key);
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
 * @key: what e_t_read_key or e_t_event_key returned.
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
 * @decoded: what e_t_event_key returned.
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
 * @decoded: what e_t_event_key returned; @key: receives the key for a press.
 * Return: WPE_TYPED_KEY for a press, RESIZED for a new size, WHEEL for a
 * wheel step, else OTHER.
 */
static int e_t_typed_kind(int decoded, int *key)
{
 if (decoded == WPE_RESIZE)
  return WPE_TYPED_RESIZED;
 if (e_t_decoded_is_wheel(decoded))
 {
  *key = decoded;
  return WPE_TYPED_WHEEL;
 }
 if (!e_t_press_counts(decoded))
  return WPE_TYPED_OTHER;
 *key = decoded;
 return WPE_TYPED_KEY;
}

/**
 * e_t_key_hold - The terminal follows no release, so it cannot say what a key's hold is.
 * @key: the editor's code of a key.
 * Return: WPE_PAINT_NO_HOLD: the owner tells a held key by its series.
 */
static unsigned long e_t_key_hold(int key)
{
 (void)key;
 return WPE_PAINT_NO_HOLD;
}

#if MOUSE
/**
 * e_t_kept_click_released - A click kept for later is let go already.
 *
 * What the user gets: a click curses folded brings its release with it; kept
 * with the keys, no hold takes that release, and the button would be said to
 * be down after it.
 */
static void e_t_kept_click_released(void)
{
 g_mouse_buttons &= ~s_t_pending_click_release;
 s_t_pending_click_release = 0;
}

/**
 * e_t_typed_report - The oldest mouse report already read, as a thing typed.
 * @key: receives the key for a press or a wheel step.
 *
 * What the user gets: the second press of a double click, read behind the
 * first one's release, is kept with the keys and acts in its turn.
 * Return: a WPE_TYPED_* kind.
 */
static int e_t_typed_report(int *key)
{
 *key = e_t_replay_owed_click();
 e_t_kept_click_released();
 if (e_t_decoded_is_wheel(*key))
  return WPE_TYPED_WHEEL;
 return e_t_press_counts(*key) ? WPE_TYPED_KEY : WPE_TYPED_OTHER;
}
#endif

/**
 * e_t_typed_one - The terminal's take of one thing typed, without waiting.
 * @key: receives the key for a press.
 *
 * What the user gets: a waiting box keeps what was typed before it.  Every
 * byte is read through the one decoder, as the drop does, so a paste's
 * markers, a resize and half a sequence are handled as everywhere else; a
 * paste's end is not acted on here but answered as a kind of its own, to be
 * kept where it came and acted on where it is given back.
 * Return: a WPE_TYPED_* kind.
 */
static int e_t_typed_one(int *key)
{
 int decoded, kind;
 WpeKeyDecEvent ev;

#if MOUSE
 if (s_t_clicks_owed > 0 || s_t_mouse_queue_n > 0)
  return e_t_typed_report(key);
#endif
 if (!e_t_next_typed_event(&ev, wpe_paint_take_is_hold()))
  return WPE_TYPED_NONE;
 if (ev.kind == WPE_KEYDEC_PASTE_END || e_t_event_leaves_paste(&ev))
 {
  e_t_paste_over();
  return WPE_TYPED_PASTE_END;
 }
 decoded = e_t_event_key(&ev);
 kind = e_t_typed_kind(decoded, key);
#if MOUSE
 e_t_kept_click_released();
#endif
 return kind;
}

/** e_t_typed_take - The terminal's part of a waiting box: see e_u_typed_take. */
static int e_t_typed_take(int *key)
{
 return e_t_typed_one(key);
}

/**
 * e_t_half_key_ms - How long the half arrived key may still take: see e_u_half_key_ms.
 *
 * At least one millisecond while the decoder keeps one, so the caller asks
 * once more after the decoder's deadline and gets the key it is by then.
 */
static int e_t_half_key_ms(void)
{
 long deadline = wpe_keydec_deadline(&s_t_keydec);
 long left;

 if (deadline < 0)
  return(0);
 left = deadline - e_t_clock();
 if (left < 1)
  return(1);
 return((int)left);
}

/**
 * e_t_typed_look - The terminal's take for a look at the keys of a running
 * work: see e_u_typed_look.
 * @key: receives the key for a press.
 * Return: a WPE_TYPED_* kind.
 */
static int e_t_typed_look(int *key)
{
 int kind;

 s_t_look_asked = 1;
 kind = e_t_typed_one(key);
 s_t_look_asked = 0;
 return kind;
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
 int dropped = 0, resized = 0;
 WpeKeyDecEvent ev;

 e_t_settle_output();
 dropped += e_t_owed_clicks_drop();
 while (e_t_next_typed_event(&ev, 1))
  dropped += e_t_drop_one_event(&ev, pasted, &resized);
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

 if (e_t_keys_read_ahead() > 0)
  return(0);                    /* keys already read are still to take */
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
 * e_t_given_event - Make an event of a key the reader owes the editor as it is.
 * @ev: receives the event; @key: the editor's key (a size, a notice, the
 *   pointer sentinel, a key given back).
 *
 * What the user gets: what the loop has to say between two keys (a window
 * on top changed, the desk was laid out again) reaches the reader's one
 * stream of events in its place, and e_t_event_key hands it out unchanged.
 */
static void e_t_given_event(WpeKeyDecEvent *ev, int key)
{
 memset(ev, 0, sizeof *ev);
 ev->kind = WPE_KEYDEC_KEY;
 ev->key = key;
 ev->decided = E_T_KEY_AS_GIVEN;
}

/**
 * e_t_walk_ran_for - Did the pending layout walk run, for this kind of read?
 * @mode: the E_T_READ_* mode of the turn.
 *
 * The main loop's read and a held button's wait lay the desk out for a size
 * or a lost screen noted while the editor was busy, at the one point where
 * nothing is being drawn.  A read that only looks (NO_WAIT, BLOCK) never does.
 * Return: non-zero when the walk ran: the reader hands the editor its resize
 * sentinel.
 */
static int e_t_walk_ran_for(int mode)
{
 if (mode == E_T_READ_WAIT)
  return(e_t_pending_walk_ran());
 if (mode == E_T_READ_HOLD)
  return(e_t_hold_walk_ran());
 return(0);
}

/**
 * e_t_watch_keyboard - Let the editor's loop wake for the keyboard and the
 * console mouse.
 *
 * Not watched yet (or refused while every slot was taken): tried again on
 * every key read, so the keyboard and the console mouse come back as soon as
 * a stream closes.
 */
static void e_t_watch_keyboard(void)
{
#ifdef HAVE_LIBGPM
 void WpeGpmReadable(int fd, void *data);
 int WpeGpmFd(void);
#endif

 if (!s_t_stdin_registered)
  s_t_stdin_registered = (e_fd_watch(STDIN_FILENO, POLLIN, NULL, NULL, "the keyboard") == 0);
#ifdef HAVE_LIBGPM
 /* GPM (bare Linux console) delivers mouse events on its own fd, not stdin.
    ncurses does not pump it here (we opened the gpm connection ourselves), so
    the input loop must poll gpm_fd and drain it via WpeGpmReadable -- otherwise
    the pointer never moves and clicks never register on the console. */
 if (!s_t_gpm_registered && WpeGpmFd() >= 0)
  s_t_gpm_registered = (e_fd_watch(WpeGpmFd(), POLLIN, WpeGpmReadable, NULL, "the console mouse") == 0);
#endif
}

/* What step 4 of a turn says: an event for the reader, go round again (look
   at the decoder once more), or nothing more is to come in this mode. */
#define E_T_TURN_EVENT 1
#define E_T_TURN_AGAIN 2
#define E_T_TURN_NONE  3

/**
 * e_t_key_sleep - Step 4 of the main loop's read: sleep in the editor's loop
 * until a key, a stream or a timer wakes it.
 * @ev: receives what the loop has to say when the wait ended with something.
 *
 * What the user gets: the editor serves its other streams while it waits,
 * and a lone Esc acts when its time is up through a timer of the loop, with
 * no fixed wait and no busy loop.  A build that ended while the editor waited
 * can put another window on top, and an answer can wait for the key loop's
 * turn.  No physical key was consumed, so the wait says so with a code of its
 * own: the key loop that was waiting goes round, and the dispatcher enters
 * the loop of the window the user now sees.  A box that owns the screen keeps
 * both behind itself, so only the editor's own loops, at depth 0, are told.
 * Return: E_T_TURN_EVENT with @ev set, or E_T_TURN_AGAIN.
 */
static int e_t_key_sleep(WpeKeyDecEvent *ev)
{
 extern int e_d_async_pending;
 extern void e_d_place_cursor_in_messages(void);
 WpeWaitMark wait_mark;           /* what the owner had seen before the wait */
 int notice;                      /* what the owner says happened during it */
#ifdef HAVE_LIBGPM
 extern int g_gpm_click_pending;
#endif

 if (e_t_input_is_gone())
  e_t_input_ended();
 if (e_d_async_pending)
  e_d_place_cursor_in_messages();
 if (e_t_keydec_timer_sync())
  return(E_T_TURN_AGAIN);
 wait_mark = wpe_paint_wait_begin();
 e_click_reader_sleeps();     /* nothing typed is waiting: a later click is not */
 if (e_t_bytes_waiting() == 0)
  e_t_count_all_taken();
 e_fd_key_wait(s_t_stdin_registered);
 notice = wpe_paint_wait_notice(&wait_mark);
 if (notice)
 {
  e_t_given_event(ev, notice);
  return(E_T_TURN_EVENT);
 }
 /* A callback that ran during the wait noted a resize or a lost screen:
    the walk runs here, between two callbacks, as X11's reader does. */
 if (e_t_pending_walk_ran())
 {
  e_t_given_event(ev, WPE_RESIZE);
  return(E_T_TURN_EVENT);
 }
#ifdef HAVE_LIBGPM
 if (g_gpm_click_pending)
 {
  e_t_given_event(ev, -g_gpm_click_pending);
  g_gpm_click_pending = 0;   /* e_mouse already filled by WpeGpmHandler */
  return(E_T_TURN_EVENT);
 }
#endif
 return(E_T_TURN_AGAIN);
}

/**
 * e_t_hold_bound_ms - How long a held button's wait may sleep.
 *
 * The hold's own bound, shortened to the moment the decoder gives up a half
 * arrived Esc, so a lone Esc typed during a hold acts when its time is up.
 * Return: milliseconds, or -1 when only the loop's timers bound it.
 */
static int e_t_hold_bound_ms(void)
{
 long deadline = e_t_input_deadline();
 long left;

 if (deadline < 0)
  return(s_t_hold_bound_ms);
 left = deadline - e_t_clock();
 if (left < 0)
  left = 0;
 if (s_t_hold_bound_ms < 0 || left < s_t_hold_bound_ms)
  return((int)left);
 return(s_t_hold_bound_ms);
}

/**
 * e_t_hold_sleep - Step 4 of a held button's wait: sleep once in the editor's
 * loop, then look at the decoder once more.
 * @slept: whether this turn slept already; set here.
 *
 * What the user gets: a press and its motion that arrived in one write are
 * both read before the editor sleeps, so the step follows the motion with no
 * more input; the sleep is the loop's, so the end request, a child's end and
 * the debugger's stream are served while the button is down.
 * Return: E_T_TURN_AGAIN after the sleep, E_T_TURN_NONE when it slept already.
 */
static int e_t_hold_sleep(int *slept)
{
 if (*slept)
  return(E_T_TURN_NONE);
 if (e_t_input_is_gone())
  e_t_input_ended();
 e_fd_hold_wait(s_t_stdin_registered, e_t_hold_bound_ms());
 *slept = 1;
 return(E_T_TURN_AGAIN);
}

/**
 * e_t_turn_wait - Step 4 of a turn: nothing came, so wait as the mode says.
 * @mode: the E_T_READ_* mode; @ev: receives an event the wait made;
 * @slept: whether a held button's wait slept already.
 *
 * NO_WAIT has nothing to wait for.  BLOCK has blocked in the read itself.
 * WAIT sleeps in the editor's loop, HOLD sleeps once there.
 * Return: E_T_TURN_EVENT, E_T_TURN_AGAIN or E_T_TURN_NONE.
 */
static int e_t_turn_wait(int mode, WpeKeyDecEvent *ev, int *slept)
{
 if (mode == E_T_READ_WAIT)
  return(e_t_key_sleep(ev));
 if (mode == E_T_READ_HOLD)
  return(e_t_hold_sleep(slept));
 return(E_T_TURN_NONE);
}

/**
 * e_t_read_turn - One turn of the reader, the same in every mode: the next
 * event the user's typing or the loop has for the editor.
 * @mode: the E_T_READ_* mode of the read.
 * @ev: receives the event.
 *
 * What the user gets: a letter, an arrow or a click is one thing however its
 * bytes arrive, a lone Esc acts as Esc, and no wait in the editor is a timed
 * read.  The turn takes an event the decoder holds; lets the desk be laid out
 * for a noted size (WAIT and HOLD); gives up a half arrived Esc whose time is
 * up; takes one token off the keyboard and feeds it, going round at once; and
 * only when nothing came waits as the mode says (NO_WAIT answers nothing,
 * HOLD sleeps once, WAIT sleeps in the loop until something comes, BLOCK has
 * blocked in the token's own read).
 * Return: non-zero with the event, or 0 when none came: NO_WAIT and HOLD with
 * nothing typed, and BLOCK when its read ended with no byte (a signal, the
 * input's end, a half arrived Esc's time), for the caller to look again.
 */
static int e_t_read_turn(int mode, WpeKeyDecEvent *ev)
{
 int slept = 0, step, fed_waiting;

 if (mode == E_T_READ_WAIT)
  e_t_watch_keyboard();
 for (;;)
 {
  if (wpe_keydec_take(&s_t_keydec, ev))
   return(1);
  if (e_t_walk_ran_for(mode))
  {
   e_t_given_event(ev, WPE_RESIZE);
   return(1);
  }
  /* A deadline that ran out while the editor was busy is no evidence that the
     user pressed Esc alone: a byte already waiting is fed first, as one that
     was waiting, and only a look that finds the keyboard empty lets the half
     key be given up. */
  if (!s_t_looking)
  {
   s_t_looking = 1;
   fed_waiting = e_t_feed_token(E_T_READ_NO_WAIT);
   s_t_looking = 0;
   if (fed_waiting != E_T_FED_NONE)
   {
    if (e_t_paste_pace_asks(mode, E_T_PASTE_PACE_EVERY))
    {
     e_t_given_event(ev, WPE_TOP_CHANGED);
     return(1);
    }
    continue;
   }
   wpe_keydec_expire(&s_t_keydec, e_t_clock());
  }
  if (wpe_keydec_take(&s_t_keydec, ev))
   return(1);
  if (e_t_feed_token(mode) != E_T_FED_NONE)
  {
   if (e_t_paste_pace_asks(mode, E_T_PASTE_PACE_EVERY))
   {
    e_t_given_event(ev, WPE_TOP_CHANGED);
    return(1);
   }
   continue;
  }
  if (e_t_paste_pace_asks(mode, E_T_PASTE_PACE_IDLE))
  {
   e_t_given_event(ev, WPE_TOP_CHANGED);
   return(1);
  }
  e_t_show_owed();
  e_t_paste_note_due();
  step = e_t_turn_wait(mode, ev, &slept);
  if (step == E_T_TURN_EVENT)
   return(1);
  if (step == E_T_TURN_NONE)
   break;
 }
 return(0);
}

/* Bit 0x20 of an SGR button field marks a motion report (a drag). */
#define SGR_MOUSE_MOTION_BIT 0x20

/* Map an SGR (1006) mouse report's button field @b and final byte @final to the
   ncurses bstate bits e_t_mouse_apply_event() expects, so a hand-decoded SGR
   event is indistinguishable from one getmouse() would have returned.  Bit 0x40
   marks the wheel (64 = up, 65 = down); otherwise the low two bits pick the
   button and @final is 'M' for a press/motion or 'm' for a release. */
/* The modifier bits of an SGR mouse report's button number (xterm's 1006). */
#define SGR_MOUSE_SHIFT_BIT 4
#define SGR_MOUSE_ALT_BIT   8
#define SGR_MOUSE_CTRL_BIT  16

/**
 * e_t_sgr_modifiers - The modifiers an SGR mouse report's button number names.
 * @b: the button number of the report.
 * Return: E_MOUSE_MOD_* bits.
 */
static int e_t_sgr_modifiers(int b)
{
 int mods = 0;

 if (b & SGR_MOUSE_SHIFT_BIT)
  mods |= E_MOUSE_MOD_SHIFT;
 if (b & SGR_MOUSE_ALT_BIT)
  mods |= E_MOUSE_MOD_ALT;
 if (b & SGR_MOUSE_CTRL_BIT)
  mods |= E_MOUSE_MOD_CTRL;
 return mods;
}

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

/**
 * e_t_mouse_report_key - Take one mouse report into the ordered queue and
 * hand out the oldest.
 * @mev: the report, as curses gives it or as the decoder read it;
 * @mods: the modifiers a raw report carried.
 *
 * The one way a mouse report reaches the editor, curses' KEY_MOUSE and the
 * decoder's raw SGR report alike.  The report joins the queue behind the ones
 * before it, whatever curses still holds is read into the queue too, and the
 * oldest goes out as the mouse sentinel (-1) or a wheel step's scroll key.
 * What the user gets: every click acts, in the order it was made; a held
 * button never reads the next click as its own.
 * Return: the key, or 0 when the report is left to the next read for a key.
 */
static int e_t_mouse_report_key(const MEVENT *mev, int mods)
{
 int key;
 int run = e_t_mouse_queue_push(mev, mods);

 run += e_t_mouse_queue_curses();
 e_t_mouse_queue_place_run(run);
 key = e_t_mouse_take(s_t_pointer_read);
 return(key == E_T_MOUSE_DEFERRED ? 0 : key);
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
 * technique as dialog(1) dlg_will_resize().  Tokens are fed one at a time for
 * as long as each is only another resize, and the event of each is dropped.
 * The first token that is anything else stays in the decoder for the next
 * read; no token past it is taken.
 */
static void e_t_drain_resizes(void)
{
 WpeKeyDecEvent gone;

 while (e_t_feed_token(E_T_READ_NO_WAIT) == E_T_FED_RESIZE)
 {
  if (!wpe_keydec_take(&s_t_keydec, &gone))
   return;
  if (gone.kind != WPE_KEYDEC_CURSES)
  {
   wpe_keydec_put_back(&s_t_keydec, &gone);
   return;
  }
 }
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
 * e_t_blank_last_row - Clear the bottom row of the terminal when the screen took a new size.
 *
 * What the user gets: no cell of the old screen stays at the end of the bottom row.  The terminal keeps what it
 * showed when it shrinks, and the cell at the lower right corner is the one a curses of any system may leave
 * unwritten (a terminal that cannot take a character there without scrolling).  Clearing the row to its end
 * writes nothing that scrolls, so that cell is blank at worst, and the editor repaints the row after it.  Not
 * while the screen is handed to a program: its output stays.
 */
static void e_t_blank_last_row(void)
{
#ifdef NCURSES
 if (e_t_term_state == E_T_TERM_HANDED)
  return;
 move(LINES - 1, 0);
 clrtoeol();
#endif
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
 e_t_blank_last_row();
 if (e_t_term_state == E_T_TERM_HANDED || e_work_open())
  wpe_layout_note_resize(old_scol, old_slns);
 else
  wpe_layout_screen_resized(old_scol, old_slns);
}

/**
 * e_t_paste_fold - Fold a key that came inside a bracketed paste.
 * @c: the key.
 *
 * A paste carries verbatim LF newlines; map them to CR so the editor inserts
 * real line breaks (a non-bracketed paste used to arrive as CR).  A single-line
 * dialog field drops the CR itself while g_bracketed_paste is set.  The LF of
 * a CR LF pair is one line ending with its CR, so it is not delivered at all.
 * Return: the key, or 0 for the LF that belongs to the CR before it.
 */
static int e_t_paste_fold(int c)
{
 if (s_t_decoder_paste && e_t_paste_swallows_lf(c))
  return(0);
 if (s_t_decoder_paste && c == '\n')
  return(WPE_CR);
 return(c);
}

/**
 * e_t_text_key - The editor's key for a KEY event of the decoder.
 * @ev: a KEY event.
 *
 * A key the decoder made whole from Esc and the bytes after it (Esc itself,
 * an Alt chord, an arrow sent as a sequence, the keyboard protocols' reports)
 * is a key already.  A letter and a control byte fold as they always did:
 * Tab to Tab or Shift-Tab by the console's shift state, DEL (0x7f) to the
 * Delete key.  A code the editor's own reader made (a size, a notice) lies in
 * the key space and goes out as it is, so a wait that has something to say
 * says it.  The terminal's NUL, the key Ctrl-Space, arrives as that key.
 * Return: the key, or 0 for the LF a paste's CR already ended.
 */
static int e_t_text_key(const WpeKeyDecEvent *ev)
{
 int c = ev->key;

 if (ev->decided == E_T_KEY_AS_GIVEN || wpe_key_is_synthetic(c))
  return(c);
 if (!ev->decided && c == WPE_TAB)
  c = wpe_key_code(WPE_KEY_TAB, e_t_console_mods() & WPE_MOD_SHIFT);
 else if (!ev->decided && c == 127 && !s_t_decoder_paste)
 {
  /* macOS Terminal.app, kitty and most modern emulators send DEL (0x7f) for
     Backspace, but the xterm-256color terminfo entry advertises kbs=^H, so
     ncurses never folds 0x7f into KEY_BACKSPACE and the byte arrives raw --
     it would otherwise be inserted as ^? into the buffer. */
  c = WPE_DC;
 }
 return(e_t_paste_fold(c));
}

/**
 * e_t_curses_event_key - The editor's key for a code curses made.
 * @ev: a CURSES event.
 *
 * What the user gets: a function key curses folded keeps its meaning, and one
 * typed right after Esc is that key with Alt.  A resize is taken and reported
 * as the editor's sentinel; a mouse report is applied to the button state and
 * reported as the pointer's -1 or a wheel step's scroll key.
 * Return: the key, a sentinel, or 0 for a code that is no key.
 */
static int e_t_curses_event_key(const WpeKeyDecEvent *ev)
{
 int value = e_t_curses_value(ev->curses);
 int c;

 if (ev->mods != WPE_MOD_NONE)
  return(e_t_paste_fold(e_t_curses_key(value, ev->mods)));
 switch (value)
 {
  case KEY_RESIZE:
   e_t_take_resize();
   return(WPE_RESIZE);
#if MOUSE
  case KEY_MOUSE:
  {
   MEVENT mev;
   if (getmouse(&mev) == OK)
    return(e_t_mouse_report_key(&mev, 0));
   return(0);
  }
#endif
  case KEY_ENTER:
   c = WPE_CR;   /* the keypad's Enter */
   break;
  default:
   c = e_t_curses_key(value, WPE_MOD_NONE);
   break;
 }
 return(e_t_paste_fold(c));
}

/**
 * e_t_mouse_event_key - The editor's key for a raw SGR mouse report.
 * @ev: a MOUSE event.
 *
 * The report joins the ordered queue as the report curses folds into
 * KEY_MOUSE does, so the two are one path (e_t_mouse_report_key).
 * Return: as e_t_mouse_report_key.
 */
static int e_t_mouse_event_key(const WpeKeyDecEvent *ev)
{
 s_t_raw_mouse.bstate = e_t_sgr_bstate(ev->button, ev->final);
 s_t_raw_mouse.x = ev->x - 1;     /* SGR coordinates are 1-based; cells are 0-based */
 s_t_raw_mouse.y = ev->y - 1;
 s_t_raw_mouse.z = 0;
 return(e_t_mouse_report_key(&s_t_raw_mouse, e_t_sgr_modifiers(ev->button)));
}

/**
 * WpeTermKeyWaiting - Has the keyboard a byte the editor has not taken, read
 * ahead with a paste or still in the terminal?
 *
 * What the user gets: a key a person presses comes alone, and an Esc key
 * with more bytes in the same read is part of text a terminal pasted in
 * pieces, even after a second of silence; and a key typed behind a paste ends
 * a held mouse click as any key does.
 * Return: non-zero when a byte is ready now.
 */
int WpeTermKeyWaiting(void)
{
 return(e_t_keys_read_ahead() > 0 ||
        wpe_fd_readable_now(STDIN_FILENO) == WPE_FD_READABLE);
}

/**
 * e_t_event_leaves_paste - Does this event end the paste that streams?
 * @ev: an event the decoder made.
 *
 * What the user gets: a terminal that lost the end mark is not left with
 * keys that are text for ever.  A key that begins with Esc and is no paste
 * mark (Esc alone, an arrow, an Alt key) ends the paste and does nothing
 * else, but only once the paste had been silent for the second after which
 * the row says so (the editor looked, found nothing and drew it), counted to
 * the key's own arrival, and nothing is waiting right behind it: an arrow or an Esc
 * inside pasted text, with the bytes of the paste on both sides, is part of
 * the paste, and an editor that stalled reads both sides at once.  A
 * character, a mouse report and a resize are the paste's own.
 * Return: non-zero when a paste streams and the event ends it.
 */
static int e_t_event_leaves_paste(const WpeKeyDecEvent *ev)
{
 if (!s_t_decoder_paste)
  return(0);
 if (s_t_paste_key_gap_ms < E_T_PASTE_SILENT_MS)
  return(0);
 if (WpeTermKeyWaiting())
  return(0);
 if (ev->kind == WPE_KEYDEC_KEY)
  return(ev->decided != 0 && ev->decided != E_T_KEY_AS_GIVEN);
 if (ev->kind == WPE_KEYDEC_CURSES)
  return(e_t_curses_value(ev->curses) != KEY_RESIZE &&
         e_t_curses_value(ev->curses) != KEY_MOUSE);
 return(0);
}

/**
 * e_t_event_key - The editor's key for one event of the decoder.
 * @ev: an event the decoder made, or one the reader gives itself.
 *
 * The one place an event becomes the editor's word for what the user did.
 * A bracketed paste's markers are never keys (they would insert as garbage):
 * the start raises g_bracketed_paste for the whole time the pasted bytes
 * stream, and the end lowers it and runs its hook, which is why consumers
 * that care (the dialog line editor) look at the flag.  A terminal's answer is
 * noted for the key-codes view.
 * Return: the key code or a sentinel, or 0 when the event is no key (the
 * reader reads on).
 */
static int e_t_event_key(const WpeKeyDecEvent *ev)
{
 int key;

 if (e_t_event_leaves_paste(ev))
  return(e_t_paste_ended());
 switch (ev->kind)
 {
  case WPE_KEYDEC_KEY:
   key = e_t_text_key(ev);
   break;
  case WPE_KEYDEC_CURSES:
   key = e_t_curses_event_key(ev);
   break;
  case WPE_KEYDEC_MOUSE:
   key = e_t_mouse_event_key(ev);
   break;
  case WPE_KEYDEC_PASTE_BEGIN:
   e_t_paste_set(1);
   s_t_paste_after_cr = 0;
   key = 0;
   break;
  case WPE_KEYDEC_PASTE_END:
   key = e_t_paste_ended();
   break;
  case WPE_KEYDEC_REPLY:
   e_t_reply_noted(ev);
   key = 0;
   break;
  case WPE_KEYDEC_FOCUS_IN:
   wpe_paint_keyboard_came();  /* a question that opened while he was elsewhere has its second from now */
   key = 0;
   break;
  default:
   key = 0;
   break;
 }
 return(key);
}

/** e_t_event_is_text - Is the event a plain character, not a key of any kind? */
static int e_t_event_is_text(const WpeKeyDecEvent *ev)
{
 return(ev->kind == WPE_KEYDEC_KEY && !ev->decided && wpe_code_is_text(ev->key));
}

/**
 * e_t_paste_take_text - The plain text of the streaming paste that has already
 * arrived, taken at once.
 * @out: receives whole characters as UTF-8; @room: how many bytes it holds.
 *
 * What the user gets: a paste of a whole file goes in a stretch at a time and
 * not through the whole key loop for each character, so two megabytes take
 * about a second.  A line end, a Tab, a control byte, the paste's end mark and
 * anything that is no character stay where they are for the key reader, which
 * handles each as before; so do the keys a waiting box kept.  Nothing is
 * waited for.
 * Return: how many bytes were put into @out.
 */
static int e_t_paste_take_text(unsigned char *out, int room)
{
 WpeKeyDecEvent ev;
 int n = 0;

 if (!s_t_decoder_paste || !g_bracketed_paste || wpe_paint_keys_kept() != 0)
  return(0);
 /* The reader asks for the owed paint as it feeds; a stretch taken here feeds
    too, so it asks here, and the key loop paints at its next turn. */
 (void)e_t_paste_pace_asks(E_T_READ_WAIT, E_T_PASTE_PACE_EVERY);
 while (s_t_decoder_paste && n + E_T_TEXT_CHAR_MAX <= room)
 {
  if (!wpe_keydec_take(&s_t_keydec, &ev))
  {
   if (e_t_feed_token(E_T_READ_NO_WAIT) == E_T_FED_NONE)
    break;
   continue;
  }
  if (!e_t_event_is_text(&ev))
  {
   wpe_keydec_put_back(&s_t_keydec, &ev);
   break;
  }
  n += wpe_codepoint_utf8(e_t_text_key(&ev), out + n);
 }
 return(n);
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
 * e_t_report_bytes - The least bytes a queued report came in.
 * @bstate: its button state; a click curses folded is a press and a release.
 */
static uint32_t e_t_report_bytes(mmask_t bstate)
{
 mmask_t folded = BUTTON1_CLICKED | BUTTON2_CLICKED | BUTTON3_CLICKED;

 if ((bstate & folded) == 0 && e_t_clicks_in(bstate) == 1)
  return E_T_PRESS_BYTES;
 return 2u * E_T_PRESS_BYTES * (uint32_t)e_t_clicks_in(bstate);
}

/**
 * e_t_mouse_queue_push - Keep a report to be handed out in its turn.
 * @mev: the report; @mods: the modifiers a raw report carried.
 * Return: 1 when it was kept, 0 when the queue is full.
 */
static int e_t_mouse_queue_push(const MEVENT *mev, int mods)
{
 int slot;

 if (s_t_mouse_queue_n >= E_T_MOUSE_QUEUE_MAX)
  return 0;
 slot = (s_t_mouse_queue_head + s_t_mouse_queue_n) % E_T_MOUSE_QUEUE_MAX;
 s_t_mouse_queue[slot] = *mev;
 s_t_mouse_queue_mods[slot] = mods;
 s_t_mouse_queue_n++;
 return 1;
}

/** e_t_mouse_queue_from_end - The slot of the report @i places before the newest. */
static int e_t_mouse_queue_from_end(int i)
{
 return (s_t_mouse_queue_head + s_t_mouse_queue_n - 1 - i) % E_T_MOUSE_QUEUE_MAX;
}

/**
 * e_t_mouse_queue_place_run - Say where in the terminal's bytes the reports of
 * one read came.
 * @run: how many reports at the end of the queue that read brought.
 *
 * What the user gets: of the clicks curses reads in one go, the one he made on
 * the screen he sees is not taken for one made before it was shown.  Their
 * places are counted back from the last byte.  Curses may have waited for the
 * rest of a report inside the read, so the run counts at least what its
 * reports are long.
 */
static void e_t_mouse_queue_place_run(int run)
{
 uint32_t bytes = 0, end;
 int i;

 for (i = 0; i < run; i++)
  bytes += e_t_report_bytes(s_t_mouse_queue[e_t_mouse_queue_from_end(i)].bstate);
 if (s_t_bytes_taken - s_t_folded_from < bytes)
  s_t_bytes_taken = s_t_folded_from + bytes;
 end = s_t_bytes_taken - (uint32_t)e_t_keys_read_ahead();
 for (i = 0; i < run; i++)
 {
  int slot = e_t_mouse_queue_from_end(i);

  end -= e_t_report_bytes(s_t_mouse_queue[slot].bstate);
  s_t_mouse_queue_place[slot] = end + 1;
 }
}

/**
 * e_t_mouse_head_begins_click - Does the oldest queued report begin a click?
 *
 * A press, or a click curses folded, as against a motion or a release.
 */
static int e_t_mouse_head_begins_click(void)
{
 mmask_t begins = BUTTON1_PRESSED | BUTTON2_PRESSED | BUTTON3_PRESSED
                | BUTTON1_CLICKED | BUTTON2_CLICKED | BUTTON3_CLICKED
                | BUTTON1_DOUBLE_CLICKED | BUTTON2_DOUBLE_CLICKED
                | BUTTON3_DOUBLE_CLICKED | BUTTON1_TRIPLE_CLICKED
                | BUTTON2_TRIPLE_CLICKED | BUTTON3_TRIPLE_CLICKED;

 return (s_t_mouse_queue[s_t_mouse_queue_head].bstate & begins) != 0;
}

/**
 * e_t_hold_ends_at_head - Is a hold over before the oldest queued report?
 *
 * What the user gets: a button let go where the terminal does not say it (in
 * another pane of tmux) costs him nothing, the next click is a click.  The
 * hold is over at a press when its own button is up; when that same button
 * goes down again, whose release was lost; and when the left one goes down
 * beside a middle or right one, which hold for their release only.  A middle
 * or right press beside a left one that drags ends nothing.
 * Return: non-zero when the report is left for the editor.
 */
static int e_t_hold_ends_at_head(void)
{
 int held = g_mouse_buttons & ~s_t_pending_click_release;
 int pressed;

 if (!e_t_mouse_head_begins_click())
  return 0;
 pressed = e_t_mouse_decode_button(s_t_mouse_queue[s_t_mouse_queue_head].bstate);
 return held == 0 || (held & pressed) != 0 || pressed == E_T_LEFT_BUTTON;
}

/**
 * e_t_mouse_queue_curses - Take every report curses has queued, in order.
 *
 * Two clicks and a key that reach the editor in one read end curses' mouse
 * run at the key: it hands out the first report and keeps the rest in its
 * own queue of a few slots, to be read, if ever, by a later getmouse, out of
 * order, and past the eighth lost.  So the editor reads them all at once into
 * its own queue, in the order they came, and the reads that follow take them
 * from there (e_t_mouse_take).  What the user gets: every click acts, in the
 * order it was made.
 * Return: how many it queued.
 */
static int e_t_mouse_queue_curses(void)
{
 MEVENT next;
 int n = 0;

 while (s_t_mouse_queue_n < E_T_MOUSE_QUEUE_MAX && getmouse(&next) == OK)
  n += e_t_mouse_queue_push(&next, 0);
 return n;
}

/**
 * e_t_mouse_take - Hand out the oldest queued report.
 * @for_a_hold: the read is a held button's own.
 *
 * A hold reads the reports of its own press, so a report that begins another
 * click is not its: it stops there (e_t_hold_ends_at_head) and the editor
 * takes that click, in its place, at its next read for a key.
 *
 * What the user gets: the middle and the right button do what they do on X11
 * and Wayland, because a press gives the same value there and here, and a
 * button let go does nothing by itself: the editor's read skips a release and
 * a move, which only a hold has a use for.
 * Return: a press as its negative button mask (-1 left, -2 middle, -4 right),
 * a wheel step's scroll key, E_T_MOUSE_MOVED for a move or a release a hold
 * reads, 0 when none was queued, E_T_MOUSE_DEFERRED when the oldest is left
 * for the editor.
 */
static int e_t_mouse_take(int for_a_hold)
{
 while (s_t_mouse_queue_n > 0)
 {
  MEVENT mev;
  int key;

  if (for_a_hold && e_t_hold_ends_at_head())
  {
   s_t_pending_click_release = g_mouse_buttons;   /* a lost release is made up */
   return E_T_MOUSE_DEFERRED;
  }
  mev = s_t_mouse_queue[s_t_mouse_queue_head];
  s_t_raw_mods = s_t_mouse_queue_mods[s_t_mouse_queue_head];
  s_t_apply_place = s_t_mouse_queue_place[s_t_mouse_queue_head];
  s_t_mouse_queue_head = (s_t_mouse_queue_head + 1) % E_T_MOUSE_QUEUE_MAX;
  s_t_mouse_queue_n--;
  s_t_mouse_report_dropped = 0;
  e_t_mouse_apply_event(&mev);
  s_t_raw_mods = 0;
  if (s_t_mouse_report_dropped)
   continue;                 /* a report the ended hold owned: no key */
  e_t_owe_clicks(&mev);
  e_t_sequence_closed = 1;
  key = e_t_mouse_key_of(mev.bstate);
  if (key != E_T_MOUSE_MOVED || for_a_hold)
   return key;
 }
 return 0;
}

/**
 * e_t_mouse_key_of - What an applied report is to a reader of keys.
 * @bstate: the ncurses button state of the report.
 * Return: a wheel step's scroll key, a press as its negative button mask, or
 * E_T_MOUSE_MOVED for a move or a release.
 */
static int e_t_mouse_key_of(mmask_t bstate)
{
 int wheel = e_t_mouse_wheel_key(bstate);
 int button = e_t_mouse_decode_button(bstate);

 if (wheel != 0)
  return wheel;
 return button > 0 ? -button : E_T_MOUSE_MOVED;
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
 extern struct mouse e_mouse;

 s_t_clicks_owed = e_t_clicks_in(mev->bstate) - 1;
 s_t_owed_button = e_t_mouse_decode_button(mev->bstate);
 s_t_owed_x = mev->x;
 s_t_owed_y = mev->y;
 s_t_owed_mods = e_mouse.k;
 s_t_owed_place = s_t_apply_place;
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
 * Return: the key a report handed out stands for (a press as its negative
 * button mask, or a wheel step's scroll key), 0 when none is owed.
 */
static int e_t_replay_owed_click(void)
{
 extern struct mouse e_mouse;

 if (s_t_clicks_owed > 0)
 {
  s_t_clicks_owed--;
  g_mouse_buttons = s_t_owed_button;
  e_mouse.x = s_t_owed_x;
  e_mouse.y = s_t_owed_y;
  e_mouse.k = s_t_owed_mods;
  e_mouse.b = g_mouse_buttons;
  e_click_stamp_place(&e_mouse.when, s_t_owed_place);
  s_t_pending_click_release = s_t_owed_button;
  e_t_sequence_closed = 1;
  return -s_t_owed_button;
 }
 return e_t_mouse_take(0);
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
 int owed = s_t_clicks_owed + s_t_mouse_queue_n;

 s_t_clicks_owed = 0;
 s_t_mouse_queue_n = 0;
 s_t_mouse_queue_head = 0;
 return owed;
}

/**
 * e_t_unread_key - Give a decoded key back to the reader.
 * @key: a key e_t_read_key returned.
 *
 * Whole keys go back, never raw bytes, so what the next read returns is what
 * this one would have returned.  The key waits in the decoder's ring, ahead
 * of everything else, and is taken as the first event of the next turn.
 */
static void e_t_unread_key(int key)
{
 WpeKeyDecEvent ev;

 e_t_given_event(&ev, key);
 wpe_keydec_put_back(&s_t_keydec, &ev);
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
 * text.  An event that is no key (a terminal's answer, a sequence that is
 * bound to nothing, a paste's marker, the LF of a CR LF pair) is taken in and
 * the read goes on.  The answer is a key, a sentinel (a mouse button is its
 * negative mask, a wheel step and a resize are keys.h's, a move of the pointer
 * is E_T_MOUSE_MOVED and only the two reads without a wait give it) or 0 for
 * nothing.
 * Return: the key, or 0 when none came (never in WAIT mode, which waits; in
 * BLOCK mode also when the read ended with no byte, for the caller to ask
 * again).
 */
static int e_t_read_key(int mode)
{
 WpeKeyDecEvent ev;
 int key = 0;

 do
 {
#if MOUSE
  if (mode == E_T_READ_WAIT && (key = e_t_replay_owed_click()) != 0)
   return(key);
  if ((mode == E_T_READ_NO_WAIT || mode == E_T_READ_HOLD) &&
      (key = e_t_mouse_take(1)) != 0)
   return(key == E_T_MOUSE_DEFERRED ? 0 : key);
#endif
  if (mode == E_T_READ_WAIT)
  {
   e_t_show_for_read();
   e_t_test_crash_hook();
  }
  if (!e_t_read_turn(mode, &ev))
   return(0);
#if MOUSE
  s_t_pointer_read = (mode == E_T_READ_NO_WAIT || mode == E_T_READ_HOLD);
#endif
  key = e_t_event_key(&ev);
#if MOUSE
  s_t_pointer_read = 0;
#endif
  /* Each event taken closes the record: the next byte starts the next key's
     record, so a terminal's reply (CSI ?1u) is never shown as part of the key
     after it. */
  e_t_sequence_closed = 1;
 }
 while (key == 0);
 return(key);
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

static int e_t_typed_look(int *key)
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

/**
 * fk_t_locate - Put the terminal's cursor at column @x of row @y.
 *
 * While a paste streams between two showings of its text only the place is
 * kept: the cursor goes there with the text, at the next showing.  Curses
 * writes to the terminal at every read after a move, one write for each pasted
 * character.
 */
int fk_t_locate(int x, int y)
{
 if (!s_t_showing && e_t_paste_puts_off())
 {
  cur_x = x;
  cur_y = y;
  s_t_move_owed = 1;
  return(y);
 }
 if (col_num > 0)
 {
  fk_colset(e_gt_col(cur_x, cur_y));
#ifdef NCURSES
  /* Causes problems.  Reason unknown. - Dennis */
  /*mvaddch(cur_y,cur_x,e_gt_char(cur_x, cur_y));*/
#else
  fputc(e_t_cell_base(e_gt_char(cur_x, cur_y)), stdout);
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

/**
 * e_t_mouse_released_buttons - The buttons a report says were let go.
 * @bstate: the ncurses button state of the report.
 *
 * What the user gets: a right click made while the left button drags does not
 * end the drag, as on X11: each button comes up by its own release.
 * Return: their mask (1 left, 2 middle, 4 right), 0 for none.
 */
static int e_t_mouse_released_buttons(mmask_t bstate)
{
 int released = 0;

 if (bstate & BUTTON1_RELEASED) released |= 1;
 if (bstate & BUTTON2_RELEASED) released |= 2;
 if (bstate & BUTTON3_RELEASED) released |= 4;
 return released;
}

static int e_t_mouse_is_released(mmask_t bstate)
{
 return e_t_mouse_released_buttons(bstate) != 0;
}

/**
 * e_t_mouse_button_down - Count a pressed button to those that are down.
 * @button: its mask.
 *
 * Outside a hold nobody follows a button that went down before, so the new
 * one is alone: a release the terminal never sent cannot keep a later click's
 * hold waiting.  In a hold it joins the held one, and a click curses folded
 * before it is over.
 */
static void e_t_mouse_button_down(int button)
{
 g_mouse_buttons &= s_t_hold_on ? ~s_t_pending_click_release : 0;
 g_mouse_buttons |= button;
 s_t_pending_click_release = 0;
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

/**
 * e_t_mouse_modifiers - The modifiers held for a mouse report.
 * @mev: the report.
 *
 * What the user gets: Shift, Ctrl and Alt held for a click mean the same on
 * the terminal as on X11 and Wayland (E_MOUSE_MOD_* bits in e_mouse.k), never
 * a button.  A terminal that does not report them gives none.
 * Return: the bits.
 */
static int e_t_mouse_modifiers(const MEVENT *mev)
{
 int mods = s_t_raw_mods;

#ifdef BUTTON_SHIFT
 if (mev->bstate & BUTTON_SHIFT)
  mods |= E_MOUSE_MOD_SHIFT;
#endif
#ifdef BUTTON_CTRL
 if (mev->bstate & BUTTON_CTRL)
  mods |= E_MOUSE_MOD_CTRL;
#endif
#ifdef BUTTON_ALT
 if (mev->bstate & BUTTON_ALT)
  mods |= E_MOUSE_MOD_ALT;
#endif
 (void)mev;
 return mods;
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
 int btn = e_t_mouse_decode_button(mev->bstate);

 if (e_t_report_is_owed(mev))
 {
  s_t_mouse_report_dropped = 1;
  return g_mouse_buttons;
 }
 if (btn >= 0)
  e_t_mouse_button_down(btn);
 else
  g_mouse_buttons &= ~e_t_mouse_released_buttons(mev->bstate);
 e_mouse.x = mev->x;
 e_mouse.y = mev->y;
 e_mouse.k = e_t_mouse_modifiers(mev);
 if (e_mouse.k)
  wpe_ui_trace("mouse report with modifiers %d", e_mouse.k);
 e_mouse.b = g_mouse_buttons;
 if (is_click || is_press)
  e_click_stamp_place(&e_mouse.when, s_t_apply_place);
 if (is_click)
  s_t_pending_click_release = btn;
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
 * the pressed button, the pointer's move, or the scroll key of a wheel step; a
 * drag ignores the wheel as it always did.  No key of the keyboard is
 * negative.
 * Return: 1 for a mouse report, 0 for a key or nothing.
 */
static int e_t_key_is_mouse_event(int key)
{
 return(key < 0 || e_t_key_is_wheel(key));
}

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
  e_t_kept_click_released();
  e_mouse.b = g_mouse_buttons;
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
  e_mouse.b = 0;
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
 e_mouse.b = 0;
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

