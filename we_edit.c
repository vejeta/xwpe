/* we_edit.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "we_rowread.h"
#include "makro.h"
#include "we_fdloop.h"
#include "we_click.h"
#include "we_rowkey.h"
#include "we_testseam.h"   /* the one hold on a fifo */
#include "we_buffer.h"
#include "we_thumb.h"    /* where a scrollbar's thumb is, from the view */
#include "we_page.h"     /* where the view goes on PgUp and PgDn */
#include "we_synrow.h"
#include "we_rowfind.h"   /* what a character of a word is */
#include "we_lineend.h"
#include "we_numtext.h"
#include "we_testdump.h"
#include "we_layout.h"   /* how often the screen took a new size */
#include "we_fmt.h"      /* the owner of a sentence written into storage */
#include "we_fit.h"      /* the cells a line of the bottom row takes */
#include "we_traceline.h" /* the buffer owner's trace lines: the one trace writer */
#include "we_cancel.h"  /* the one owner of the key that ends an activity */
#include "we_waitline.h" /* the one owner of the waiting lines of Messages */
#include "we_startcmd.h" /* the answers a start gets */
#include "we_startplan.h" /* the start a test asks about from a callback */
#include "we_ai.h"       /* the assistant's key hooks (guarded by WPE_AI) */
#include "we_ai_wait.h"  /* a copy inside a revert looks up at that wait's keys */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include<sys/types.h> /*  included for digital station  */
#include<sys/stat.h>
#include "we_far.h"
#include<stdarg.h>

/* Room for the status line that says a change was refused for memory. */
#define E_BUFFER_SAY_MAX 160
#define E_BUFFER_SAY_FMT "Out of memory: %s was not made, the text is unchanged"
/* The same for a change refused because its rows would not fit a line. */
#define E_BUFFER_SAY_SHAPE_FMT "Rows too wide: %s was not made, the text is unchanged"
#define E_BUFFER_SAY_PARTIAL "Not replaced: the match is part of a character"
/* An Undo or Redo refused because the text it names is no longer there, and
   a change that could not keep its record. */
#define E_BUFFER_SAY_UNDO_MOVED_TEXT "Undo refused: the text changed under it, older steps dropped"
#define E_BUFFER_SAY_UNDO_EMPTIED_TEXT "Undo emptied: no memory to keep the record of the last change"

static void e_say_nomem_until_key(const char *what);
static int e_del_line(int yd, BUFFER *b, SCHIRM *s);
static int e_char_change_open(BUFFER *b, int y, int x, int n_out, int n_in, int change);
int e_codepoint_to_utf8(int cp, unsigned char *out);

/* The byte a terminal reads for Backspace when nobody said otherwise. */
#define E_PTY_DEL_BYTE 127

/* One key the program's terminal reads as an xterm escape sequence, and
   the modifier parameter xterm gives it (0 none, 2 Shift, 3 Alt, 5 Ctrl). */
typedef struct {
 int code;
 int number;       /* the sequence's number, 0 when a letter ends it */
 int final;        /* the final byte: a letter or '~' */
 int mod;
} EPtyKeySeq;

#define E_PTY_MOD_NONE  0
#define E_PTY_MOD_SHIFT 2
#define E_PTY_MOD_ALT   3
#define E_PTY_MOD_CTRL  5
#define E_PTY_F_KEYS    12
/* A letter-ended key with a modifier carries this number: "ESC [ 1 ; 5 D". */
#define E_PTY_LETTER_KEY_NUMBER 1
/* The cursor and editing keys, plain and with Shift or Ctrl.  Shift is the
   plain code plus WPE_KEY_SHIFT_OFFSET (we_keycode.h). */
#define E_PTY_CURSOR_ROWS(c, num, fin) \
 { (c), (num), (fin), E_PTY_MOD_NONE }, \
 { (c) + WPE_KEY_SHIFT_OFFSET, (num), (fin), E_PTY_MOD_SHIFT }
static const EPtyKeySeq e_pty_cursor_keys[] = {
 E_PTY_CURSOR_ROWS(CUP,   0, 'A'), E_PTY_CURSOR_ROWS(CDO,  0, 'B'),
 E_PTY_CURSOR_ROWS(CRI,   0, 'C'), E_PTY_CURSOR_ROWS(CLE,  0, 'D'),
 E_PTY_CURSOR_ROWS(POS1,  0, 'H'), E_PTY_CURSOR_ROWS(ENDE, 0, 'F'),
 E_PTY_CURSOR_ROWS(EINFG, 2, '~'), E_PTY_CURSOR_ROWS(ENTF, 3, '~'),
 E_PTY_CURSOR_ROWS(BUP,   5, '~'), E_PTY_CURSOR_ROWS(BDO,  6, '~'),
 { CCRI,  0, 'C', E_PTY_MOD_CTRL }, { CCLE,  0, 'D', E_PTY_MOD_CTRL },
 { CPS1,  0, 'H', E_PTY_MOD_CTRL }, { CEND,  0, 'F', E_PTY_MOD_CTRL },
 { CEINFG, 2, '~', E_PTY_MOD_CTRL }, { CENTF, 3, '~', E_PTY_MOD_CTRL },
 { CBUP,  5, '~', E_PTY_MOD_CTRL }, { CBDO,  6, '~', E_PTY_MOD_CTRL },
 { 0, 0, 0, 0 }
};

/* F1 to F12: the codes in keys.h for each modifier, and the number or
   letter xterm sends.  F1 to F4 end in P to S, the others are "n~". */
static const int e_pty_f_plain[E_PTY_F_KEYS] = {
 F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12 };
static const int e_pty_f_ctrl[E_PTY_F_KEYS] = {
 CF1, CF2, CF3, CF4, CF5, CF6, CF7, CF8, CF9, CF10, CF11, CF12 };
static const int e_pty_f_alt[E_PTY_F_KEYS] = {
 AF1, AF2, AF3, AF4, AF5, AF6, AF7, AF8, AF9, AF10, AF11, AF12 };
static const int e_pty_f_number[E_PTY_F_KEYS] = {
 0, 0, 0, 0, 15, 17, 18, 19, 20, 21, 23, 24 };
#define E_PTY_F_FIRST_LETTER 'P'
#define E_PTY_F_LETTER_KEYS 4

/**
 * e_pty_put_number - Write a decimal number into a key's bytes.
 * @buf: the bytes; @n: how many are in it; @value: 0 to 99.
 * Return: how many bytes @buf holds now.
 */
static int e_pty_put_number(unsigned char *buf, int n, int value)
{
 if (value >= 10)
  buf[n++] = (unsigned char)('0' + value / 10);
 buf[n++] = (unsigned char)('0' + value % 10);
 return n;
}

/**
 * e_pty_sequence_bytes - The xterm escape sequence for a key.
 * @number: its number, 0 for a letter-ended key; @final: its final byte;
 *   @mod: its modifier parameter, 0 for none.
 * @buf: room for E_PTY_KEY_BYTES_MAX bytes.
 *
 * "ESC [ A", "ESC [ 1 ; 5 D", "ESC O P", "ESC [ 15 ~", "ESC [ 3 ; 2 ~".
 * Return: the bytes put in @buf.
 */
static int e_pty_sequence_bytes(int number, int final, int mod,
                                unsigned char *buf)
{
 int n = 0;

 buf[n++] = WPE_ESC;
 if (number == 0 && mod == E_PTY_MOD_NONE && final >= E_PTY_F_FIRST_LETTER)
  buf[n++] = 'O';
 else
 {
  buf[n++] = '[';
  if (number != 0)
   n = e_pty_put_number(buf, n, number);
  else if (mod != E_PTY_MOD_NONE)
   n = e_pty_put_number(buf, n, E_PTY_LETTER_KEY_NUMBER);
  if (mod != E_PTY_MOD_NONE)
  {
   buf[n++] = ';';
   n = e_pty_put_number(buf, n, mod);
  }
 }
 buf[n++] = (unsigned char)final;
 return n;
}

/**
 * e_pty_function_key_bytes - The sequence for F1 to F12, with Shift, Ctrl
 * or Alt.
 * @key: the key; @buf: room for E_PTY_KEY_BYTES_MAX bytes.
 * Return: the bytes put in @buf, 0 when @key is no function key.
 */
static int e_pty_function_key_bytes(int key, unsigned char *buf)
{
 int i, mod;

 for (i = 0; i < E_PTY_F_KEYS; i++)
 {
  if (key == e_pty_f_plain[i])
   mod = E_PTY_MOD_NONE;
  else if (key == e_pty_f_plain[i] + WPE_KEY_SHIFT_OFFSET)
   mod = E_PTY_MOD_SHIFT;
  else if (key == e_pty_f_ctrl[i])
   mod = E_PTY_MOD_CTRL;
  else if (key == e_pty_f_alt[i])
   mod = E_PTY_MOD_ALT;
  else
   continue;
  if (i < E_PTY_F_LETTER_KEYS)
   return e_pty_sequence_bytes(0, E_PTY_F_FIRST_LETTER + i, mod, buf);
  return e_pty_sequence_bytes(e_pty_f_number[i], '~', mod, buf);
 }
 return 0;
}

/**
 * e_pty_special_key_bytes - The sequence a program's terminal reads for a
 * cursor, editing or function key.
 * @key: the key; @buf: room for E_PTY_KEY_BYTES_MAX bytes.
 *
 * A program run from the editor (an editor, a pager, a menu) gets its
 * arrow and function keys as it would from the terminal it expects, with
 * Shift and Ctrl as xterm's parameters.
 * Return: the bytes put in @buf, 0 for a key that has no sequence.
 */
static int e_pty_special_key_bytes(int key, unsigned char *buf)
{
 const EPtyKeySeq *row;

 for (row = e_pty_cursor_keys; row->code != 0; row++)
  if (row->code == key)
   return e_pty_sequence_bytes(row->number, row->final, row->mod, buf);
 return e_pty_function_key_bytes(key, buf);
}

/**
 * e_pty_key_bytes - What a program reading its terminal gets for a key
 * typed for it: a line end for Enter, the erase byte for Backspace, the
 * control byte for Esc, Tab and Ctrl-letter (Ctrl-D ends the program's
 * input), the character in UTF-8 for text, the xterm sequence for a cursor
 * or function key, nothing for any other key.
 * @key: the key; @buf: room for E_PTY_KEY_BYTES_MAX bytes.
 * Return: the bytes put in @buf.
 *
 * One encoding for Run's terminal and the debugged program's, so a program
 * reads the same keys whichever way it was started.
 */
int e_pty_key_bytes(int key, unsigned char *buf)
{
 if (key == WPE_CR)
 {
  buf[0] = '\n';
  return 1;
 }
 if (key == WPE_DC)
 {
  buf[0] = E_PTY_DEL_BYTE;
  return 1;
 }
 if (key == WPE_ESC || key == WPE_TAB)
 {
  buf[0] = (unsigned char)key;
  return 1;
 }
 if (key >= E_PTY_CTRL_FIRST && key <= E_PTY_CTRL_LAST)
 {
  buf[0] = (unsigned char)key;       /* Ctrl-D is the byte that ends input */
  return 1;
 }
 if (wpe_code_is_text(key))
  return e_codepoint_to_utf8(key, buf);
 return e_pty_special_key_bytes(key, buf);
}

/* What the stall line says about the program Run started, and what ends it. */
#define E_PTY_RUN_WHAT "the program"
#define E_PTY_RUN_ENDS "Ctrl-C ends it"

/**
 * e_pty_send_key - Type @key into Run's terminal.
 * @fd: the terminal's master, non-blocking.
 *
 * Never waits: a program that stopped reading its terminal leaves the keys
 * queued on the loop, the editor keeps taking keys (Ctrl-C among them), and
 * the status row says the program is not reading its input.
 */
void e_pty_send_key(int fd, int key)
{
 unsigned char buf[E_PTY_KEY_BYTES_MAX];
 int len = e_pty_key_bytes(key, buf);

 if (len > 0)
  wpe_fd_write(fd, buf, (size_t)len, E_PTY_RUN_WHAT, E_PTY_RUN_ENDS);
}

/* What the user types to a program in Messages, whoever started it: the
   debugger or Run.  A program ends when it likes, also under his fingers. */
#define E_TOLD_QUIET_MS 1000    /* his last key is this old: he types no more */
#define E_TOLD_LAST_DIGIT 9     /* Alt with a digit reaches the windows up to this */
#define E_TOLD_KEY_MAX  32      /* a key's name */
#define E_TOLD_LINE_MAX 160
/* The end and the way back to his file, the longest that fits the row. */
static const char *const E_TOLD_ENDED_FMT[] =
{
 " The program has ended: what you type here goes nowhere, %s is your file",
 " The program has ended, keys go nowhere; %s: your file",
 " Program ended; %s: your file",
 " Ended; %s: file"
};

static struct
{
 int by;                        /* E_TOLD_BY_*: who runs it, so whose key is which */
 int line;                      /* characters typed since his last line end */
 int64_t at;                    /* when he typed the last key to it, 0 for none */
 int ended;                     /* it ended under his fingers: he is still in Messages */
} e_told_program;

/** e_told_program_forget - He types to it no more: an end finds nobody typing. */
void e_told_program_forget(void)
{
 e_told_program.line = 0;
 e_told_program.at = 0;
 e_told_program.ended = 0;
}

/**
 * e_told_program_begin - A program starts: nothing has been typed to it.
 * @by: E_TOLD_BY_DEBUGGER or E_TOLD_BY_RUN.
 */
void e_told_program_begin(int by)
{
 e_told_program_forget();
 e_told_program.by = by;
}

/**
 * e_told_program_key - The program was given @key: count the line he types.
 * Enter and Ctrl-D hand the line over; a cursor key is no part of one.
 */
void e_told_program_key(int key)
{
 e_told_program.at = wpe_clock_ms();
 if (key == WPE_CR || key == CtrlD)
  e_told_program.line = 0;
 else if (key == WPE_DC && e_told_program.line > 0)
  e_told_program.line--;
 else if (key != WPE_DC && wpe_code_is_text(key))
  e_told_program.line++;
}

/** e_told_program_in_line - Is he in the middle of a line to the program? */
int e_told_program_in_line(void)
{
 return(e_told_program.line > 0);
}

/**
 * e_told_program_end - The program ended by itself: does it find him typing
 * to it, in a line or with a key less than a second old?
 *
 * What the user gets: no window changes under what he types.  He stays in
 * Messages, and the rest of his line does not land in his source
 * (e_told_program_input).
 */
void e_told_program_end(void)
{
 e_told_program.ended = e_told_program.line > 0 ||
  (e_told_program.at > 0 && wpe_clock_ms() - e_told_program.at < E_TOLD_QUIET_MS);
 e_told_program.line = 0;
}

/**
 * e_told_program_stays - Does he stay in Messages after such an end?
 * @f: the window he is in.
 * Return: 1 when he does, 0 when the caller shows what it always showed.
 */
int e_told_program_stays(FENSTER *f)
{
 if (e_window_pane(f) != WPE_PANE_MESSAGES)
  e_told_program.ended = 0;
 return(e_told_program.ended);
}

/**
 * e_told_program_way_back - The key that brings his file to the front.
 * @cn: the editor; @key, @n: receives its name.
 *
 * The number of his topmost file, as its frame shows it; past nine the key
 * that goes from window to window, in the words of his key style.
 * Return: the key's code, for a click on it.
 */
static int e_told_program_way_back(ECNT *cn, char *key, size_t n)
{
 int style = wpe_binding_style(cn->edopt);
 const char *next = wpe_binding_key_name(WPE_ACT_NEXT_WINDOW, style);
 int i;

 for (i = cn->mxedt; i > 0 && e_window_pane(cn->f[i]) != WPE_PANE_FILE; i--)
  ;
 if (i > 0 && cn->edt[i] <= E_TOLD_LAST_DIGIT)
 {
  (void)wpe_fmt_shown(key, n, "Alt-%d", cn->edt[i]);
  return(Alt1 + cn->edt[i] - 1);
 }
 (void)wpe_fmt_shown(key, n, "%s", next ? next : "Window");
 return(wpe_binding_key_code(WPE_ACT_NEXT_WINDOW, style));
}

/**
 * e_told_program_say_ended - Say on the status row that the program ended,
 * that his keys reach none, and how he gets back to his file.
 */
void e_told_program_say_ended(FENSTER *f)
{
 char key[E_TOLD_KEY_MAX], line[E_TOLD_LINE_MAX];
 WpeRowKey back = { key, 0, 0 };
 size_t i;

 back.key = e_told_program_way_back(f->ed, key, sizeof key);
 for (i = 0; i < sizeof E_TOLD_ENDED_FMT / sizeof E_TOLD_ENDED_FMT[0]; i++)
 {
  (void)WPE_FMT_SHOWN(line, E_TOLD_ENDED_FMT[i], key);
  if (wpe_fit_cells(line) <= MAXSCOL)
   break;
 }
 e_row_keys(line, &back, 1);
 e_status_say_until_key(f, line);
}

static int e_debugged_program_has_key(int c);

/**
 * e_told_program_had_key - Was @c the program's while it ran?
 *
 * Asked of who decides it then: Run gives its program every key a terminal
 * has bytes for, the debugger what e_debugged_program_has_key says.
 */
static int e_told_program_had_key(int c)
{
 unsigned char bytes[E_PTY_KEY_BYTES_MAX];

 if (e_told_program.by == E_TOLD_BY_RUN)
  return(e_pty_key_bytes(c, bytes) > 0);
 return(e_debugged_program_has_key(c));
}

/**
 * e_told_program_input - Drop a key typed for a program that has ended.
 * @key: the key, 0 when it was dropped; @f: the window on top.
 *
 * Until he has paused for a second, every key the program would have had:
 * under Run his Ctrl-W took back a word a moment ago, and it must not close
 * Messages under the letters that follow.  After that only text, Enter among
 * it, which would open a line of Messages.  A key of the editor's, or another
 * window, ends it.
 * Return: 1 when it was dropped, and the status row says so; else 0.
 */
static int e_told_program_input(int *key, FENSTER *f)
{
 int types_on = wpe_clock_ms() - e_told_program.at < E_TOLD_QUIET_MS;

 if (!e_told_program.ended)
  return(0);
 if (e_window_pane(f) != WPE_PANE_MESSAGES ||
     !((types_on && e_told_program_had_key(*key)) || e_debugged_program_has_key(*key)))
 {
  e_told_program.ended = 0;
  return(0);
 }
 e_told_program.at = wpe_clock_ms();
 *key = 0;                      /* an Esc would leave the key loop */
 e_told_program_say_ended(f);
 return(1);
}

/** e_key_is_program_text - Is this key text the user typed for the program?
 *
 * While a debugged program runs, what the user types belongs to the program
 * but the editor's own keys (Alt-letter menus, F-keys, Ctrl-F2, ...) must
 * still reach the editor, so Debug > Quit and the other menus keep working.
 * The same rule as character insertion in the edit loop: a typed character
 * is text, an editor key lies in the key space and is not.
 *
 * @c: key as returned by the backend reader.
 * Return: non-zero for Enter, Backspace and typed characters.
 */
static int e_key_is_program_text(int c)
{
 if (c == WPE_CR || c == WPE_DC)
  return 1;
 return wpe_code_is_text(c);
}

/**
 * e_debugged_program_has_key - Is @c the debugged program's, typed in
 * Messages while it runs?  Text, and Ctrl-D, which ends its input; every
 * other key is the editor's all the time.
 */
static int e_debugged_program_has_key(int c)
{
 return(e_key_is_program_text(c) || c == CtrlD);
}

#ifdef DEBUGGER
/**
 * e_debug_console_input - Give the running program a key typed for it.
 * @c: the key; @f: the window on top.
 *
 * Messages is where the program asks, so what is typed there is its input,
 * and Ctrl-D ends it, as in a terminal.  What the user types in his file is
 * text for the file, whatever runs: a program that asks for a password shows
 * nothing, and he would not see that his text went there.  A line begun
 * while it ran is typed to its end, also when it has stopped meanwhile.
 * What he types while the program is built and its debugger starts is kept
 * for it.
 * Return: 1 when the program got it or will, 0 when it is the editor's.
 */
static int e_debug_console_input(int c, FENSTER *f)
{
 if (e_window_pane(f) != WPE_PANE_MESSAGES)
  return 0;
 if (!e_d_run_takes_typed_text() && !e_d_line_goes_on())
  return e_key_is_program_text(c) && e_d_typed_ahead_key(c);
 if (e_debugged_program_has_key(c))
 {
  e_d_pty_type(c);
  return 1;
 }
 return 0;
}
#endif

/**
 * e_program_input - Is this key typed in Messages for a program, one that
 * runs under the debugger or one that has just ended?
 * @key: the key, 0 when an ended program's was dropped.
 * Return: 1 when it was taken, 0 when it is the editor's.
 */
static int e_program_input(int *key, FENSTER *f)
{
 if (e_told_program_input(key, f))
  return(1);
#ifdef DEBUGGER
 return(e_debug_console_input(*key, f));
#else
 return(0);
#endif
}

int e_del_a_ind();
int e_tab_a_ind();
static int e_window_auto_indents(FENSTER *f);
static int e_selection_active(FENSTER *f);
static int e_selection_takes_char(FENSTER *f, int c);
static void e_selection_type(FENSTER *f, int c);
static void e_selection_break(FENSTER *f);
static void e_selection_delete(FENSTER *f);
static int e_selection_tab(FENSTER *f);
static int e_key_is_delete_char_letter(int c, int edopt);
extern int e_lsp_ui_direct(FENSTER *f, int action);   /* a language-server action on its own key (we_debug.c) */
static int e_auto_indent_pending_row(BUFFER *b);
static int e_auto_indent_first_row(const BUFFER *b, int y);
static int e_cursor_line(const BUFFER *b, int *off);
static int e_cursor_move_key(FENSTER *f, int c);
static void e_auto_indent_empty_line(BUFFER *b, SCHIRM *s, int first, int last);
static int e_auto_indent_take_off(BUFFER *b, SCHIRM *s);
static int e_car_ret_split_open(BUFFER *b, SCHIRM *s, int opens);

/* The key being handled: the buffer whose Undo step it opened because an
   auto-indent is pending in it (the key and the taking off of the indent are
   that step), and the text it was pressed in, which holds the cursor as it was. */
typedef struct {
 BUFFER *b;
 BUFFER *keyed;
} EAutoIndentStep;
static void e_auto_indent_key_begin(FENSTER *f, EAutoIndentStep *step);
static int e_auto_indent_key_done(ECNT *e, EAutoIndentStep *step);
static int e_key_leaves(ECNT *e, BUFFER *b, EAutoIndentStep *step);
static int e_delete_key(FENSTER *f, BUFFER *b, SCHIRM *s);
static void e_auto_indent_key_close(ECNT *e, EAutoIndentStep *step);
static void e_backspace_a_ind(BUFFER *b, SCHIRM *s, POINT at_key);
int e_help_next();
int e_codepoint_to_utf8(int cp, unsigned char *out);
static int e_char_bytes_at(BUFFER *b, int x, int y);

/* What e_char_bytes_at gives for ASCII or a byte that starts no character. */
#define E_CHAR_ONE_BYTE 1

#ifdef PROG
BUFFER *e_p_m_buffer = NULL;
#ifdef DEBUGGER
BUFFER *e_p_w_buffer = NULL;
#endif
#endif

/**
 * e_line_make_hard_empty - Turn an empty line into an empty line that ends
 * with a line break.
 * @b: a fresh buffer; @y: its row to turn.
 *
 * A new file and the clipboard start with one such line, so the first key
 * typed and the file written both see a line, as they always did.
 */
void e_line_make_hard_empty(BUFFER *b, int y)
{
 static const unsigned char line_break = WPE_WR;

 e_buffer_row_bytes_put(b, y, 0, &line_break, 1);
}

/**
 * e_edit_read_file - Read the file of a new window into its fresh buffer.
 * @f: the new window; @fp: its file.
 *
 * Reading a file is no edit: the lines go in with no undo step, no modified
 * mark, and with the breakpoints the debugger keeps for a file of that name
 * left on the lines they were set on instead of moving down with the new
 * ones.  Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the buffer as fresh as
 * it was.
 */
/* How the reading of a file's text is named on the bottom row. */
#define E_EDIT_OPEN_WORK "Open"
static int e_edit_read_file(FENSTER *f, FILE *fp)
{
 BUFFER *b = e_window_text(f);
 int history = b->history, r;
 POINT end;
 WpeEolInfo info;
 WpeWork work;

 b->history = E_BUFFER_NO_HISTORY;
 e_work_begin(&work, E_EDIT_OPEN_WORK, 0);
 r = e_read_file_into(fp, b, 0, 0, f->dtmd == DTMD_HELP, &info, &end);
 e_work_end(&work);
 b->history = history;
 if (r == E_BUFFER_OK)
  e_eol_buffer_adopt(b, f->ed, &info);
 return(r);
}

/**
 * e_edit_say_nul_dropped - Tell the user, on the status row, that the file
 * just opened lost NUL bytes when it was read.
 * @f: the new window.
 *
 * A row cannot hold a NUL byte, so the reader leaves them out.  Saying so at
 * once (and asking before the first Save) means a binary file is not
 * rewritten shorter without the user having been told.
 */
static void e_edit_say_nul_dropped(FENSTER *f)
{
 char line[E_NUL_SAY_MAX];

 if (e_window_text(f)->nul_dropped <= 0 || f->dtmd == DTMD_HELP)
  return;
 e_eol_nul_sentence(e_window_text(f)->nul_dropped, line, sizeof line);
 e_status_say_until_key(f, line);
}

/**
 * e_edit_drop_window - Take back a window that is being opened, before it
 * was ever drawn: its buffer, its screen and its names are freed and the
 * desk is as it was.
 * @cn: the editor; @f: the window, the newest on the desk.
 *
 * A file that could not be read for want of memory must not open as an
 * empty window under its own name: saving that window would empty the file
 * on disk.  Nothing else is touched (an emergency save of the file stays).
 */
static void e_edit_drop_window(ECNT *cn, FENSTER *f)
{
 SCHIRM *screen = e_window_screen(f);

 e_close_buffer(e_window_text(f));
 if (f->c_sw != NULL)
  FREE(f->c_sw);
#ifdef DEBUGGER
 if (screen->brp != NULL)
  FREE(screen->brp);
#endif
 FREE(screen);
 if (f->datnam != NULL)
  FREE(f->datnam);
 if (f->dirct != NULL)
  FREE(f->dirct);
 (cn->mxedt)--;
 e_window_stack_changed();       /* another window is on top now */
 cn->curedt = cn->edt[cn->mxedt];
 e_window_discard(f);
}

/* What the bottom row says when the user stopped the reading of a file. */
#define E_EDIT_STOPPED_FMT  "Open stopped: %s was not opened."
#define E_EDIT_STOPPED_ROOM 512

/**
 * e_edit_stopped_line - The line for an open the user stopped: the file that
 * was not opened and the keys that were dropped, once.
 * @out, @n: where it goes; @name: the file.
 */
static void e_edit_stopped_line(char *out, size_t n, const char *name)
{
 char said[E_EDIT_STOPPED_ROOM];

 WPE_FMT_SHOWN(said, E_EDIT_STOPPED_FMT, name);
 e_work_stopped_line(out, n, said);
}

/**
 * e_edit_refuse_file - The file of a window being opened could not be read
 * for want of memory, or the user stopped it: the window is not opened and the
 * status row says so.
 * @cn: the editor; @f: the window; @fp: its file, closed here; @why: the
 * owner's answer of the read (E_BUFFER_STOPPED, else memory).
 */
static void e_edit_refuse_file(ECNT *cn, FENSTER *f, FILE *fp, int why)
{
 char line[E_EDIT_STOPPED_ROOM];

 if (why == E_BUFFER_STOPPED)
  e_edit_stopped_line(line, sizeof line, e_window_file_name(f));
 fclose(fp);
 e_edit_drop_window(cn, f);
 if (why == E_BUFFER_STOPPED)
  e_status_say_when_free(line);
 else
  e_say_nomem_until_key("opening the file");
}

/* What the old numbering of a window's kind meant to the open: a window that
   is no more than an editing window (a file, a view, a prompt) is 0, and the
   four panes that carry their own bar, help text and buffer are 1 to 4. */
#define E_EDIT_PLAIN 0
#define E_EDIT_HELP 1
#define E_EDIT_MESSAGES 2
#define E_EDIT_WATCHES 3
#define E_EDIT_STACK 4

/* A pane that keeps the mode character the desk gives a new window. */
#define E_PANE_KEEP_DTMD (-1)

/* Where a pane docks when it is opened. */
typedef enum {
 E_DOCK_NONE,        /* where the last text window is, like a file */
 E_DOCK_MESSAGES,    /* the strip along the bottom, Messages and Watches */
 E_DOCK_STACK,       /* the corner the debugger's call stack takes */
 E_DOCK_ASSISTANT    /* the strip along the bottom, beside Messages */
} EditDock;

/* What a window of one kind is when it is opened.  The one table: the kind
   of a window decides all of it, never the title the window carries. */
typedef struct {
 const char *title;   /* NULL: the title is the label (a labelled view) or the file */
 int ins;             /* the typing mode: WPE_INS_READONLY, or 1 to type */
 int hlp;             /* the index of the help line in e_hlp_str */
 WOPT **blst;         /* the bottom bar, NULL for the editor's own */
 int nblst;           /* how many entries that bar has */
 int plain;           /* E_EDIT_PLAIN, or the pane's own number */
 int dtmd;            /* the mode character, or E_PANE_KEEP_DTMD */
 EditDock dock;       /* where the window docks */
 int is_view;         /* its text is a view: no undo, no modified mark */
 int not_a_file;      /* its title is a label: no file is behind it */
 int (*cursor_says)(FENSTER *f, char *out, size_t n); /* what the bottom row says for the cursor's row, or NULL */
} EditPaneSpec;

#ifdef DEBUGGER
#define E_PANE_STACK_SAYS e_d_stack_cursor_says
#else
#define E_PANE_STACK_SAYS NULL
#endif

extern WOPT *eblst, *hblst, *mblst, *dblst;
extern char *e_hlp_str[];

#define E_EDIT_BAR_ENTRIES 7       /* the entries of the editor's own bar */
#define E_EDIT_MESSAGES_BAR_ENTRIES 8
#define E_HELP_LINE_EDIT 0          /* e_hlp_str: the editor's own line */
#define E_HELP_LINE_WATCHES 1
#define E_HELP_LINE_STACK 2
#define E_HELP_LINE_MESSAGES 3
#define E_HELP_LINE_HELP 25

/* The table, indexed by WpePane.  A pane's row takes the values the open used
   to give a window of that name; nothing about how a pane looks or what keys
   it takes changed by moving them here. */
static const EditPaneSpec e_pane_spec[] = {
 /* FILE */      { NULL, 1, E_HELP_LINE_EDIT, NULL, E_EDIT_BAR_ENTRIES, E_EDIT_PLAIN, E_PANE_KEEP_DTMD, E_DOCK_NONE, 0, 0 },
 /* MESSAGES */  { "Messages", WPE_INS_READONLY, E_HELP_LINE_MESSAGES, &mblst, E_EDIT_MESSAGES_BAR_ENTRIES, E_EDIT_MESSAGES, E_PANE_KEEP_DTMD, E_DOCK_MESSAGES, 1, 0 },
 /* WATCHES */   { "Watches", WPE_INS_READONLY, E_HELP_LINE_WATCHES, &dblst, E_EDIT_BAR_ENTRIES, E_EDIT_WATCHES, E_PANE_KEEP_DTMD, E_DOCK_MESSAGES, 1, 0 },
 /* STACK */     { "Stack", WPE_INS_READONLY, E_HELP_LINE_STACK, &dblst, E_EDIT_BAR_ENTRIES, E_EDIT_STACK, E_PANE_KEEP_DTMD, E_DOCK_STACK, 1, 0, E_PANE_STACK_SAYS },
 /* HELP */      { "Help", WPE_INS_READONLY, E_HELP_LINE_HELP, &hblst, E_EDIT_BAR_ENTRIES, E_EDIT_HELP, DTMD_HELP, E_DOCK_NONE, 1, 0 },
 /* CLIPBOARD */ { BUFFER_NAME, 1, E_HELP_LINE_EDIT, NULL, E_EDIT_BAR_ENTRIES, E_EDIT_PLAIN, E_PANE_KEEP_DTMD, E_DOCK_NONE, 1, 0 },
 /* ASSISTANT */ { WPE_PANE_ASSISTANT_TITLE, WPE_INS_READONLY, E_HELP_LINE_EDIT, NULL, E_EDIT_BAR_ENTRIES, E_EDIT_PLAIN, E_PANE_KEEP_DTMD, E_DOCK_ASSISTANT, 1, 1 },
 /* REPORT */    { NULL, WPE_INS_READONLY, E_HELP_LINE_EDIT, NULL, E_EDIT_BAR_ENTRIES, E_EDIT_PLAIN, E_PANE_KEEP_DTMD, E_DOCK_NONE, 1, 1 },
 /* COMPOSER */  { NULL, 1, E_HELP_LINE_EDIT, NULL, E_EDIT_BAR_ENTRIES, E_EDIT_PLAIN, E_PANE_KEEP_DTMD, E_DOCK_NONE, 0, 1 },
 /* MANPAGE */   { NULL, WPE_INS_READONLY, E_HELP_LINE_EDIT, NULL, E_EDIT_BAR_ENTRIES, E_EDIT_PLAIN, DTMD_HELP, E_DOCK_NONE, 1, 1 }
};

/* The table has a row for every kind, in the order of the enum: the build
   stops here when a kind is added without its row. */
typedef char e_pane_table_has_a_row_per_kind
 [(sizeof e_pane_spec / sizeof e_pane_spec[0] == WPE_PANE_MANPAGE + 1) ? 1 : -1];

/**
 * e_pane_of - The table row of a kind of window.
 * @pane: the kind.
 * Return: its row; a kind the table does not have is a file.
 */
static const EditPaneSpec *e_pane_of(WpePane pane)
{
 if ((unsigned)pane >= sizeof e_pane_spec / sizeof e_pane_spec[0])
  return(&e_pane_spec[WPE_PANE_FILE]);
 return(&e_pane_spec[pane]);
}

/**
 * e_pane_cursor_says - What the window on top says on the bottom row for the
 * row its cursor is on.
 * @top: the window on top; @out, @n: the text.
 *
 * What the user gets: in the Stack window the bottom row names the whole path
 * of the frame under the cursor, so two files of one last name are told apart
 * there.  Windows that say nothing keep their key hints.
 * Return: 1 with the text, 0 when the pane says nothing there.
 */
int e_pane_cursor_says(FENSTER *top, char *out, size_t n)
{
 const EditPaneSpec *spec = e_pane_of(e_window_pane(top));

 if (!spec->cursor_says)
  return(0);
 return(spec->cursor_says(top, out, n));
}

/**
 * e_edit_reads_text - Does a window of this ask take its text from a file?
 * @ask: what the window is asked for.
 * Return: 1 for a file of the user's, and for a view whose text the editor
 * took from a file it chose (a manual page, `-pm`'s messages).
 *
 * What the user gets: the build's Messages, the debugger's Watches and Stack
 * and every pane never show a file of the same name from the folder, such as
 * a "Messages" of the user's own or one a cloned project brought, and never
 * parse it into the error list.  What a view shows from a file it was told,
 * by its source.
 */
static int e_edit_reads_text(const WpeWindowAsk *ask)
{
 if (ask->pane == WPE_PANE_FILE)
  return(1);
 return(ask->source != NULL);
}

/**
 * e_edit_drop_fresh_line - A file was read into a fresh buffer: take away
 * the empty line the buffer started with, which the reader pushed to the end.
 * @f: the new window.
 *
 * The window then holds exactly the file's lines, reads unmodified and has
 * nothing to undo.
 */
static void e_edit_drop_fresh_line(FENSTER *f)
{
 BUFFER *b = e_window_text(f);

 if (b->mxlines > 1 && wpe_row_byte(b, b->mxlines - 1, 0) == '\0')
  e_buffer_delete_lines(b, b->mxlines - 1, 1, E_BUFFER_STEP_COVERED);
 e_buffer_history_drop(b);
 f->save = 0;
}

/**
 * e_edit_hold_before_read - Let a test stop the editor just before it reads
 * the text of a file it opens, the place where a large file or folder keeps
 * the editor busy and the compositor's events wait in the socket.
 *
 * The hold is named "file-open" (XWPE_UI_HOLD=file-open=<fifo>, with a trace
 * on); a user never sets it.
 */
#define E_EDIT_FILE_OPEN_HOLD "file-open"
static void e_edit_hold_before_read(void)
{
 wpe_paint_test_hold(E_EDIT_FILE_OPEN_HOLD);
}

/**
 * e_edit_open_refused - Did the read owner refuse the file of a window being
 * opened, so that the window must not open?
 * @reads: the window takes its text from a file (e_edit_reads_text);
 * @why: the owner's outcome of the open, nothing set when it succeeded or
 * was not tried.
 * Return: 1 for a file that the owner will not let us read.
 *
 * A missing file is not a refusal: the window opens empty and the first Save
 * creates the file.  Any other refusal (a file closed to reading, a name
 * under a file, a loop of links, a pipe, a device) means the window would
 * show none of the file's text, and a Save over it would destroy the file,
 * so nothing opens.
 */
static int e_edit_open_refused(int reads, const WpeReadOutcome *why)
{
 if (!reads)
  return(0);
 return(why->why != WPE_READ_DONE && !wpe_read_outcome_missing(why));
}

/**
 * e_edit_outcome_set_errno - Record in @why a refusal the system gave before
 * the owner was asked, or that the editor said itself.
 * @why: the outcome, or NULL; @code: the errno, 0 when the editor's own
 * message was already said or nothing is to be said.
 */
static void e_edit_outcome_set_errno(WpeReadOutcome *why, int code)
{
 if (why == NULL)
  return;
 if (code == 0)
  memset(why, 0, sizeof *why);
 else
  wpe_read_outcome_errno(why, code);
}

/**
 * e_edit_stop_before_window - A window cannot be opened on this name: give
 * back the names taken for it, and say why in @why when the system did.
 * @path, @file: the name split in its folder and its file, freed here;
 * @why: where the outcome goes, or NULL; @code: the errno, 0 when the
 * editor's own message was already said or nothing is to be said.
 * Return: -1, what e_edit returns for a window that did not open.
 */
static int e_edit_stop_before_window(char *path, char *file, WpeReadOutcome *why, int code)
{
 WpeFree(path);
 WpeFree(file);
 e_edit_outcome_set_errno(why, code);
 return(-1);
}

/**
 * e_edit_take_file_state - A file was read for a new window: the window takes
 * the file's mode and its identity, both from the one look the owner took.
 * @f: the new window; @read: the owner's outcome of the read.
 *
 * The identity is what the next Save compares the file on disk with, so a
 * file swapped for another since it was read is asked about, never replaced
 * unseen.  Taking both from the owner's look means they describe the very
 * object the text came from.
 */
static void e_edit_take_file_state(FENSTER *f, const WpeReadOutcome *read)
{
 f->filemode = read->mode;
 wpe_write_window_read_file(f, &read->seen);
}

/**
 * e_edit_ask_path - The path a FILE ask names, "" when it names none.
 * @ask: what is asked for.
 * Return: the path the user gave, or "" for a new unnamed file.
 */
static const char *e_edit_ask_path(const WpeWindowAsk *ask)
{
 return(ask->name ? ask->name : "");
}

/**
 * e_edit_syntax_name - The name a new window's syntax is chosen by.
 * @ask: what the window is asked for; @file: its title.
 * Return: the path the user gave for a file of his, the title for any other
 * window.
 *
 * What the user gets: a file is highlighted by the ending of its own name,
 * and a window the editor opens itself is never taken for a source file by
 * the word it is called.
 */
static const char *e_edit_syntax_name(const WpeWindowAsk *ask, const char *file)
{
 if (ask->pane == WPE_PANE_FILE)
  return(e_edit_ask_path(ask));
 return(file);
}

/**
 * e_edit_place_window - Give a new window the place it opens at.
 * @cn: the editor; @f: the window, still under construction (only its
 * pointer is trusted); @spec: the table row of its kind.
 *
 * What the user gets: a file opens one step down and right of the text window
 * under it, Messages and Watches dock along the bottom so the compiler's
 * output never hides the text being edited, and the call stack takes its own
 * corner.  Where a window docks comes from its kind in the table, never from
 * its title.  Only the programming modes dock.
 */
static void e_edit_place_window(ECNT *cn, FENSTER *f, const EditPaneSpec *spec)
{
 int i, j, st = 0;

#ifdef PROG
 for (i = cn->mxedt-1;
   i > 0 && (e_window_pane(cn->f[i]) == WPE_PANE_MESSAGES || !DTMD_ISTEXT(cn->f[i]->dtmd) ||
     e_window_pane(cn->f[i]) == WPE_PANE_WATCHES ||
     e_window_pane(cn->f[i]) == WPE_PANE_STACK); i--)
  ;
 for (j = cn->mxedt-1; j > 0 && !st; j--)
  if (e_window_pane(cn->f[j]) == WPE_PANE_STACK)
   st = 1;
#else
 (void)spec;
 (void)j;
 (void)st;
 for(i = cn->mxedt-1; i > 0 && !DTMD_ISTEXT(cn->f[i]->dtmd); i--)
  ;
#endif
#ifdef PROG
 if (WpeIsProg())
 {
  if (spec->dock == E_DOCK_MESSAGES)
  {
   e_position_messages_window(f, cn);
  }
  else if (spec->dock == E_DOCK_STACK)
  {
   f->a = e_set_pnt(2*MAXSCOL/3, 1);
   f->e = e_set_pnt(MAXSCOL-1, 2*MAXSLNS/3);
  }
  else
  {
   if (i < 1)
   {
    f->a = e_set_pnt(0, 1);
    f->e = e_set_pnt(st ? 2*MAXSCOL/3-1 : MAXSCOL-1, 2*MAXSLNS/3);
   }
   else
   {
    f->a = e_set_pnt(cn->f[i]->a.x+1, cn->f[i]->a.y+1);
    f->e = e_set_pnt(st ? 2*MAXSCOL/3-1 : cn->f[i]->e.x, cn->f[i]->e.y);
   }
  }
 }
 else
#endif
 {
  if (i < 1)
  {
   f->a = e_set_pnt(0, 1);
   f->e = e_set_pnt(MAXSCOL-1, MAXSLNS-2);
  }
  else
  {
   f->a = e_set_pnt(cn->f[i]->a.x + 1, cn->f[i]->a.y + 1);
   f->e = e_set_pnt(cn->f[i]->e.x, cn->f[i]->e.y);
  }
 }
 if (NUM_COLS_ON_SCREEN < 26)
  f->a.x = f->e.x - 26;
 if(NUM_LINES_ON_SCREEN < 3)
  f->a.y = f->e.y - 3;
}

/**
 * e_edit_apply_pane - Give a new window what its kind is: its typing mode,
 * help line and bottom bar.
 * @f: the window; @spec: the table row of its kind.
 *
 * What the user gets: Messages, Watches, Stack and Help are locked and show
 * their own help line and bar, a file and a prompt take the editor's.  The
 * values are those the open gave each of these windows by its name before
 * the kind was asked for; a file keeps the editor's own.
 */
static void e_edit_apply_pane(FENSTER *f, const EditPaneSpec *spec)
{
 if (spec->dtmd != E_PANE_KEEP_DTMD)
  f->dtmd = spec->dtmd;
 f->ins = spec->ins;
 f->hlp_str = e_hlp_str[spec->hlp];
 f->nblst = spec->nblst;
 f->blst = spec->blst ? *spec->blst : eblst;
 e_give_pane_bar(f);          /* a debugged program that runs already: who gets the keys here */
}

/**
 * e_edit_read_path - The file a new window is read from.
 * @ask: what the window is asked for; @f: the window, titled.
 * Return: the path, for the caller to free, or NULL when the window reads
 * nothing.
 *
 * A file of the user's is read from where it is.  A view reads only the file
 * it was told to show; the title it carries is a label and is never read as
 * a path, so a file in the folder with the same name is not shown in it.
 */
static char *e_edit_read_path(const WpeWindowAsk *ask, FENSTER *f)
{
 if (ask->pane == WPE_PANE_FILE)
  return(e_mkfilename(f->dirct, f->datnam));
 if (ask->source != NULL)
  return(WpeStrdup(ask->source));
 return(NULL);
}

/**
 * e_edit_parse_messages - The text of a view that was read from a file is
 * the build's own messages: list its errors.
 * @f: the window; @pane: its kind.
 *
 * What the user gets: `wpe -pm build.log` opens the log as the Messages window
 * with every compiler line it holds an entry of the error list, so F4 and
 * Enter go to the lines it names.
 */
static void e_edit_parse_messages(FENSTER *f, WpePane pane)
{
#ifdef PROG
 if (WpeIsProg() && pane == WPE_PANE_MESSAGES)
 {
  e_buffer_mark_view(e_window_text(f));    /* compiler lines appended later stay one row each */
  e_make_error_list(f);
  f->ins = WPE_INS_READONLY;
 }
#else
 (void)f;
 (void)pane;
#endif
}

/**
 * e_edit_dock_after_open - Dock a window that docks only once it is whole.
 * @cn: the editor; @f: the window just opened; @spec: the table row of its kind.
 *
 * What the user gets: the assistant's pane opens along the bottom, beside
 * Messages when that is open, and not over the file being edited.  Docking
 * moves the editor's bottom edge, so every window's save-under is dropped
 * before the repaint, or a stale one would restore an old strip as a black
 * column down the left edge.
 */
static void e_edit_dock_after_open(ECNT *cn, FENSTER *f, const EditPaneSpec *spec)
{
 if (spec->dock != E_DOCK_ASSISTANT)
  return;
 e_position_ai_window(f, cn);
 e_free_all_pics(cn);
 e_rep_win_tree(cn);
}

/**
 * e_edit_names_of - The folder and the title of the window an ask is for.
 * @ask: what is asked for; @path, @file: receive the folder and the title,
 * both for the caller to free.
 * Return: 1, or 0 when the names could not be made (nothing is left to free).
 *
 * A file of the user's is split at its last '/', as it always was.  The
 * editor's own windows are in the folder the editor is in, and their title is
 * the pane's own or the view's label as it was given: a label is never a
 * path, so a '/' in it stays.
 */
static int e_edit_names_of(const WpeWindowAsk *ask, char **path, char **file)
{
 const EditPaneSpec *spec = e_pane_of(ask->pane);

 if (ask->pane == WPE_PANE_FILE)
 {
  WpeFilenameToPathFile((char *)(ask->name ? ask->name : ""), path, file);
  return(*file != NULL && *path != NULL);
 }
 *path = WpeGetCurrentDir(WpeEditor);
 if (spec->title != NULL)
  *file = WpeStrdup(spec->title);
 else
  *file = e_window_label_title(ask->name ? ask->name : "");
 if (*path != NULL && *file != NULL)
  return(1);
 WpeFree(*path);
 WpeFree(*file);
 *path = *file = NULL;
 return(0);
}

/**
 * e_window_row_size - The cells a row of a window's text may be drawn in.
 * @cn: the editor; @pane: the kind of window.
 *
 * Max. Columns for every window, but the assistant's pane writes its own
 * rows, wrapped by display columns: a small Max. Columns must not make the
 * pane narrower than its own measure.
 * Return: the row width.
 */
static int e_window_row_size(const ECNT *cn, WpePane pane)
{
 if (pane == WPE_PANE_ASSISTANT && cn->maxcol < E_ASSISTANT_ROW_BYTES)
  return(E_ASSISTANT_ROW_BYTES);
 return(cn->maxcol);
}

/**
 * e_edit_hold_states - Take the syntax states of a window that is being
 * opened out of the way of its file's read.
 * @f: the new window, its language chosen.
 *
 * Return: whether the window has syntax colours at all.
 *
 * Reading a big file would otherwise work out the colours of every row once
 * as the rows arrive and again when the window is complete, so opening a
 * 100000-row header waited for two whole passes.  With nothing to fill, the
 * read leaves the one pass to e_edit_start_states.
 */
static int e_edit_hold_states(FENSTER *f)
{
 if (f->c_sw == NULL)
  return(0);
 FREE(f->c_sw);
 f->c_sw = NULL;
 return(1);
}

/**
 * e_edit_start_states - Work out the syntax states of a window whose text is
 * complete, the one pass an open does.
 * @f: the new window; @wanted: what e_edit_hold_states answered for it.
 *
 * The colours the user sees the moment the window appears are those a fresh
 * pass over the finished text gives, the rows below a comment opened on the
 * first screen included.
 */
static void e_edit_start_states(FENSTER *f, int wanted)
{
 if (wanted)
  f->c_sw = e_sc_txt(NULL, e_window_text(f));
}

/**
 * e_edit_read_headless - Read a file as a window would, with no window.
 * @like: a buffer of the desk (its editor and colours); @fp: the file.
 *
 * What the user gets: a search through headers (Show Definition) reads each
 * one the way the editor reads a file it opens, so a line the editor breaks
 * is the same rows here and the row a definition is on is the row the cursor
 * goes to, yet no window is opened for a header the user did not ask to see.
 * Return: the buffer, to free with e_buffer_shell_free, or NULL when the
 * file could not be read for want of memory.
 */
BUFFER *e_edit_read_headless(BUFFER *like, FILE *fp)
{
 BUFFER *b = e_buffer_shell_new(like, e_window_row_size(like->cn, WPE_PANE_FILE));
 WpeEolInfo info;
 POINT end;

 if (b == NULL)
  return(NULL);
 b->history = E_BUFFER_NO_HISTORY;
 if (e_read_file_into(fp, b, 0, 0, 0, &info, &end) != E_BUFFER_OK)
 {
  e_buffer_shell_free(b);
  return(NULL);
 }
 return(b);
}

/**
 * e_edit_open - The second half of opening an edit window: the window is
 * built, once e_window_open found there was none.
 * @cn: the editor; @ask: what the window is asked for; @path, @file: its
 * folder and its title, taken over (freed here when no window opens);
 * @why: gets the owner's outcome when the file was refused (a closed file, a
 * pipe, a device), nothing set (why DONE) when the editor refused for its
 * own reason and already said it (too many windows, no memory), or when the
 * window opened; NULL when the caller does not want it.
 * Return: 0 when the window opened, -1 when it did not.
 *
 * Nothing is said here for a refusal of the file: the entries below decide
 * who speaks, so a caller with a loop of its own (the debugger's stops, the
 * assistant's list of files) is not stopped by a box for each file.  The file
 * is read through the read owner, so a pipe or a device the user names on
 * File > Open or the command line is refused with its kind and the editor
 * never waits on it.  What kind of window it is comes from the ask and only
 * from it: the tag is written here, once, from the kind asked for, so no
 * name decides it.
 */
static int e_edit_open(ECNT *cn, const WpeWindowAsk *ask, char *path, char *file,
                       WpeReadOutcome *why)
{
 extern WOPT *eblst_lsp;                 /* editor bar variant for LSP-backed files */
 extern const char *e_lsp_server_label(FENSTER *);  /* non-NULL => file has a server */
#ifdef WPE_AI
 extern WOPT *eblst_ai;                  /* editor bar variant while AI is enabled */
 extern WOPT *eblst_lspai;               /* combined bar: LSP server + AI both on   */
 extern int e_ai_bar_wanted(void);       /* AI enabled AND programming mode        */
#endif
 const EditPaneSpec *spec = e_pane_of(ask->pane);
 const int reads = e_edit_reads_text(ask);
 FILE *fp = NULL;
 FENSTER *f, *fo;
 char *complete_fname;
 int i, j;
 WpeReadOutcome read_why;       /* what the read owner said of the file */
 int read_r;                    /* what reading its text answered */
 WpeReadAsk read_ask = WPE_READ_ASK_LOAD("file");
 struct stat buf[1];
 BUFFER *new_text;               /* the text this window is given */
 SCHIRM *new_screen;             /* its view state */
 int colours_wanted;             /* the window keeps syntax states */

 memset(&read_why, 0, sizeof read_why);
 if (cn->mxedt >= MAXEDT)
 {
  e_error(e_msg[ERR_MAXWINS], 0, cn->fb);
  return(e_edit_stop_before_window(path, file, why, 0));
 }
 if (ask->pane == WPE_PANE_FILE && stat(e_edit_ask_path(ask), buf) == 0 &&
     S_ISDIR(buf->st_mode))
  return(e_edit_stop_before_window(path, file, why, EISDIR));
 for (j = 1; j <= MAXEDT; j++)
 {
  for (i = 1; i <= cn->mxedt && cn->edt[i] != j; i++);
  if( i > cn->mxedt) break;
 }
 cn->curedt=j;
 (cn->mxedt)++;
 cn->edt[cn->mxedt]=j;
 e_window_stack_changed();       /* a window came to the front */

 if ((f = (FENSTER *)MALLOC(sizeof(FENSTER))) == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
 wpe_write_identity_forget(&f->file_id);
 wpe_write_copies_forget(&f->copies);
 wpe_write_window_state_forget(f);
 e_window_held_forget(f);    /* the kind's owner makes its block on first hold */
 if (spec->not_a_file)
  wpe_write_window_set_not_a_file(f);    /* its title is a label: no file behind it */
 else if (ask->pane == WPE_PANE_FILE)
  wpe_write_window_test_from_pipe(f);    /* a test may play a window read from a pipe */

 f->fb = cn->fb;
 cn->f[cn->mxedt] = f;

 new_text = MALLOC(sizeof(BUFFER));
 if (new_text == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
 new_screen = MALLOC(sizeof(SCHIRM));
 if (new_screen == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
 if (!e_window_hold_text(f, new_text, new_screen))
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
 new_screen->block_sign = new_screen->block_last_line = new_screen->block_open = 0;
#ifdef DEBUGGER
 e_window_screen(f)->brp = NULL;
#endif
 e_buffer_init(e_window_text(f), cn, f, e_window_row_size(cn, ask->pane), E_BUFFER_HISTORY_FULL);
 if (e_window_text(f)->mxlines != 1)
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
 e_edit_place_window(cn, f, spec);
 f->winnum = cn->curedt;
 f->dtmd = cn->dtmd;
 f->ins = 1;
 f->save = 0;
 f->zoom = 0;
 f->placed_by_user = 0;
 f->ed = cn;
 f->pic = NULL;
 f->hlp_str = e_hlp_str[0];
 f->blst = eblst;
 f->nblst = 7;
 e_window_text(f)->fb = f->fb;
 f->fd.dirct = NULL;
 if (WpeIsProg())
  e_add_synt_tl((char *)e_edit_syntax_name(ask, file), f);
 else
 {
  f->c_st = NULL;
  f->c_sw = NULL;
 }
 if ((f->ed->edopt & ED_ALWAYS_AUTO_INDENT) ||
   ((f->ed->edopt & ED_SOURCE_AUTO_INDENT) && f->c_st))
 {
  f->flg = 1;
 }
 else
 {
  f->flg = 0;
 }
 e_window_screen(f)->c = e_set_pnt(0, 0);
 e_buffer_mark_set(e_window_text(f), E_BUFFER_MARK_ANCHOR, 0, 0);
 e_buffer_mark_set(e_window_text(f), E_BUFFER_MARK_BEGIN, 0, 0);
 e_buffer_mark_set(e_window_text(f), E_BUFFER_MARK_END, 0, 0);
 e_buffer_mark_set(e_window_text(f), E_BUFFER_MARK_FIND_A, 0, 0);
 e_buffer_mark_set(e_window_text(f), E_BUFFER_MARK_FIND_E, 0, 0);
 e_buffer_mark_unset(e_window_text(f), E_BUFFER_MARK_AUTO_INDENT);
 e_window_screen(f)->fb = f->fb;
#ifdef DEBUGGER
 e_window_screen(f)->da.y = -1;
#endif
 f->dirct = path;
 for (i = 0; i < E_MARKERS; i++)
  e_buffer_marker_unset(e_window_text(f), i);
 /* What this window is, by the kind it was asked for: never by the title it
    carries, so a file the user named "Messages" stays the user's writable
    file.  The one place a window's tag is written. */
 e_window_set_pane(f, ask->pane);
 if (ask->pane == WPE_PANE_CLIPBOARD)
 {
  cn->curedt=0;
  cn->edt[cn->mxedt]=0;  /* the clipboard's slot, and mxedt is 0: not the stack top */
  f->datnam = file;
#ifdef UNIX
  f->filemode = 0600;
#endif
  e_buffer_mark_view(e_window_text(f));
  e_line_make_hard_empty(e_window_text(f), 0);
  return(0);
 }
 if (strcmp(file,"") == 0)
 {
  WpeFree(file);
  file = f->datnam = WpeStrdup("Noname");
  wpe_write_window_set_unnamed(f);       /* a placeholder title, no name of the user's */
 }
 else
 {
  f->datnam = file;
 }
 e_edit_apply_pane(f, spec);
 complete_fname = e_edit_read_path(ask, f);
#ifdef DEBUGGER
 /* A plain editor window (not Help/Messages/Watches/Stack) holding a file a
    language server understands gets the LSP bottom bar -- the contextual "LSP
    Menu" entry -- so the IDE actions are discoverable.  Per-window: switching to
    a non-LSP file shows its normal bar, exactly the desired contextual behaviour.
    The label is asked because it looks on PATH again: the window's first frame
    then names a server that was installed since the last look. */
 if (spec->plain == E_EDIT_PLAIN && e_lsp_bar_wanted(f) && e_lsp_server_label(f))
  f->blst = eblst_lsp;
#endif
#ifdef WPE_AI
 /* AI enabled: a plain editor file shows the "Alt-A AI" bottom-bar entry so the
    assistant is discoverable and mouse-clickable.  On a language-server file the
    COMBINED bar is used instead, so BOTH the "Alt-Q ? LSP" and "Alt-A AI" hints
    are shown -- LSP and AI are usable at the same time and neither loses its
    on-screen hint (Alt-Q keeps working regardless).  The bar is re-selected here
    on every open AND refreshed live by e_ai_refresh_bars when the runtime toggle
    flips in Options > AI.  Programming mode only (wpe, xwpe): under we the
    assistant's key is not bound and a click on the entry would open nothing, so the plain editor
    keeps its classic bar. */
 if (spec->plain == E_EDIT_PLAIN && e_ai_bar_wanted()) {
#ifdef DEBUGGER
  if (e_lsp_bar_wanted(f))
   f->blst = eblst_lspai;               /* LSP + AI: show both hints */
  else
#endif
   f->blst = eblst_ai;                  /* AI only */
 }
#endif
 /* An editor bar of the programming modes names F9 and has one entry more;
    the window paints and takes clicks on as many entries as its bar has. */
 if (spec->plain == E_EDIT_PLAIN && !e_give_debug_bar(f))
  e_use_editor_bar(f, f->blst);
 if (spec->is_view && !reads)
  e_buffer_mark_view(e_window_text(f));       /* a view the editor writes itself */
 if (reads)
  e_edit_hold_before_read();
 if (reads)
  fp = wpe_read_stream_open(complete_fname, &read_ask, &read_why);
 if (e_edit_open_refused(reads, &read_why))
 {
  FREE(complete_fname);
  e_edit_drop_window(cn, f);
  if (why != NULL)
   *why = read_why;
  return(-1);
 }
 if (fp != NULL && ask->pane == WPE_PANE_FILE && access(complete_fname, 2) != 0)
  f->ins = WPE_INS_READONLY;
#ifdef UNIX
 if (fp != NULL && ask->pane == WPE_PANE_FILE)
  e_edit_take_file_state(f, &read_why);
 else
 {
  umask(i = umask(077));
  f->filemode = 0666 & ~i;
 }
#endif
 FREE(complete_fname);

 colours_wanted = e_edit_hold_states(f);
 if (fp != NULL && (read_r = e_edit_read_file(f, fp)) != E_BUFFER_OK)
 {
  e_edit_refuse_file(cn, f, fp, read_r);
  return(-1);
 }
 if (fp != NULL)
 {
  e_edit_drop_fresh_line(f);
  if (fclose(fp) != 0)
   e_error(e_msg[ERR_FCLOSE], 0, cn->fb);
  if (cn->dtmd == DTMD_HELP)
   cn->dtmd = DTMD_NORMAL;
  if (spec->is_view)
   e_buffer_mark_view(e_window_text(f));
  e_edit_parse_messages(f, ask->pane);
 }
 else
 {
  e_line_make_hard_empty(e_window_text(f), 0);
  if (spec->plain == E_EDIT_PLAIN)
   e_eol_buffer_fresh(e_window_text(f), cn);       /* a new file takes the default style */
 }
#ifdef PROG
 if (spec->plain == E_EDIT_MESSAGES && !reads)
 {
  if(e_p_m_buffer != NULL)
  {
   /* The pane's own buffer takes the place of the one just allocated, and the
      reader keeps the view it was given: what the user sees is the build's
      messages, not the stale file of the same name read above. */
   e_close_buffer(e_window_text(f));
   e_window_replace_text(f, e_p_m_buffer);
   e_p_m_buffer->f = f;
  }
  else
  {
   e_p_m_buffer = e_window_text(f);
   wpe_wait_messages_clear(e_p_m_buffer);  /* a stale Messages file read above is not shown */
  }
  wpe_wait_messages_opened(e_p_m_buffer);  /* a line said while it was closed is laid */
#ifdef DEBUGGER
  e_d_output_messages_opened();            /* the program's text it holds is seen now */
#endif
 }
#ifdef DEBUGGER
 if (spec->plain == E_EDIT_WATCHES)
 {
  if (e_p_w_buffer != NULL)
  {
   e_close_buffer(e_window_text(f));
   e_window_replace_text(f, e_p_w_buffer);
   e_p_w_buffer->f = f;
  }
  else
  {
   e_p_w_buffer = e_window_text(f);
/*  e_ins_nchar(e_window_text(f), e_window_screen(f), "No Watches", 0, 0, 10);*/
  }
 }
#endif
#endif
 e_edit_start_states(f, colours_wanted);
 if (cn->mxedt > 1)
 {
  fo = cn->f[cn->mxedt-1];
  e_ed_rahmen(fo, 0);
 }
 e_firstl(f, 1);
 e_zlsplt(f);
 e_d_brk_rows_of_lines(f);
 e_brk_schirm(f);
 e_schirm(f, 1);
 e_cursor(f, 1);
 e_win_twin_titles_redraw(f, e_window_file_name(f));
 e_edit_say_nul_dropped(f);
#ifdef DEBUGGER
 /* The "3" of the 3+1 LSP start: opening a language-server file boots the server
    in the background (only if its binary is installed and none runs yet), so the
    first Alt-Q does not wait through the cold start. */
 {
  extern void e_lsp_open_eager(FENSTER *f);
  e_lsp_open_eager(f);
 }
#endif
 e_edit_dock_after_open(cn, f, spec);
 return(0);
}

/**
 * e_window_open - Open the window an ask names: the one that is open, or a
 * new one on top.
 * @cn: the editor; @ask: what the window is asked for; @why: as e_edit_open.
 * Return: 0 when the window is open on top, -1 when it did not open.
 *
 * What the user gets: one function decides which window a request means, and
 * it asks the kind, not the title.  A file named like one of the editor's own
 * windows opens as the user's file, takes his typing and is saved, and the
 * editor's own window of that name is a window of its own.  A file already
 * open is raised and not opened twice, a new unnamed file is always a new
 * window, and a window of the editor's the user asks for again is raised.
 */
int e_window_open(ECNT *cn, const WpeWindowAsk *ask, WpeReadOutcome *why)
{
 WpeWindowAsk named = *ask;
 FENSTER *found;
 char *path, *file;

 e_edit_outcome_set_errno(why, 0);
 if (!e_edit_names_of(ask, &path, &file))
  return(e_edit_stop_before_window(path, file, why, 0));
 if (ask->pane == WPE_PANE_FILE)
 {
  named.name = file;
  named.dir = path;
 }
 found = e_window_find(cn, &named);
 if (found != NULL)
 {
  e_window_raise(cn, found);
  WpeFree(path);
  WpeFree(file);
  return(0);
 }
 if (ask->pane == WPE_PANE_FILE && wpe_read_path_silent_asked(e_edit_ask_path(ask)))
  return(e_edit_stop_before_window(path, file, why, ETIMEDOUT));   /* a look at the file would sleep */
 return(e_edit_open(cn, ask, path, file, why));
}

/**
 * e_window_pane_open - The window of a pane of the editor's own, opened when
 * it is missing.
 * @cn: the editor; @pane: which pane (Messages, Watches, Stack, Help, the
 * assistant's pane).
 * Return: the pane, or NULL when it could not be opened.
 *
 * What the user gets: the build's output, the debugger's watches and stack,
 * the help viewer and the assistant's pane each have one window, found by
 * what it is.  The window found is not raised; one made is on top and docked
 * where its kind docks.
 */
FENSTER *e_window_pane_open(ECNT *cn, WpePane pane)
{
 WpeWindowAsk ask;
 FENSTER *at;

 memset(&ask, 0, sizeof ask);
 ask.pane = pane;
 at = e_window_find(cn, &ask);
 if (at != NULL)
  return(at);
 if (e_window_open(cn, &ask, NULL) != 0)
  return(NULL);
 return(cn->f[cn->mxedt]);
}

/**
 * e_window_pane_open_behind - As e_window_pane_open, for a pane the user did
 * not ask to go to.
 * @cn: the editor; @pane: which pane.
 * Return: the pane, or NULL when it could not be opened.
 *
 * What the user gets: the pane is docked where he can read it and the window
 * he types in stays in front, in the same step, so no key of his ever lands
 * in a window the editor opened by itself.  With no other window open the new
 * one is in front, as the only one there is.
 */
FENSTER *e_window_pane_open_behind(ECNT *cn, WpePane pane)
{
 FENSTER *front = e_window_top(cn);
 FENSTER *at = e_window_pane_open(cn, pane);

 if (at != NULL && front != NULL && e_window_top(cn) != front)
  e_window_raise(cn, front);
 return(at);
}

/**
 * e_window_view_open -A window the editor writes itself, named by a label,
 * opened when it is missing.
 * @cn: the editor; @kind: WPE_PANE_REPORT, WPE_PANE_COMPOSER or
 * WPE_PANE_MANPAGE; @label: its name, kept as given; @source: the file whose
 * text it shows, or NULL.
 * Return: the window (a composer is always a new one), or NULL when it could
 * not be opened.
 *
 * What the user gets: a file or a folder of the same name in the current
 * folder is never read into the window and never refuses it, and a report
 * that is open goes on being written to, whatever the files around it are
 * called.
 */
FENSTER *e_window_view_open(ECNT *cn, WpePane kind, const char *label, const char *source)
{
 WpeWindowAsk ask;
 FENSTER *at;

 memset(&ask, 0, sizeof ask);
 ask.pane = kind;
 ask.name = label;
 ask.source = source;
 at = e_window_find(cn, &ask);
 if (at != NULL)
  return(at);
 if (e_window_open(cn, &ask, NULL) != 0)
  return(NULL);
 return(cn->f[cn->mxedt]);
}

/**
 * e_edit_outcome - Open an edit window on a file, and leave the words about
 * a refusal of the file to the caller.
 * @cn: the editor; @filename: the file; @why: gets the owner's outcome of
 * the refusal, its why DONE when the window opened or the editor already
 * said why.
 * Return: 0 when the window opened or was already open, -1 when it did not.
 *
 * For a caller that has a report of its own and a loop that a box would
 * stop: the debugger on every stop in a file, the assistant applying a list
 * of files.  wpe_read_reason gives the words of the refusal.  The name is a
 * file of the user's whatever it is called.
 */
int e_edit_outcome(ECNT *cn, char *filename, WpeReadOutcome *why)
{
 WpeWindowAsk ask;

 memset(&ask, 0, sizeof ask);
 ask.pane = WPE_PANE_FILE;
 ask.name = filename;
 return(e_window_open(cn, &ask, why));
}

/**
 * e_edit - Open an edit window on a file, the way File > Open does.
 * @cn: the editor; @filename: the file the user named, whatever it is called.
 * Return: 0 when the window opened or was already open, -1 when it did not.
 *
 * What the user gets: a file the editor will not read (closed to reading,
 * under a file, a loop of links, a folder, a pipe, a device) opens no window
 * and a box names the file and the reason ("it is a pipe"), so no empty
 * window invites a Save over the real file and the editor never waits for a
 * pipe nobody writes to.  A file that does not exist opens as a new file.  A
 * file named Messages, Help or Buffer is the user's file like any other.
 */
int e_edit(ECNT *cn, char *filename)
{
 WpeReadOutcome why;
 int ret = e_edit_outcome(cn, filename, &why);

 if (ret != 0 && why.why != WPE_READ_DONE)
  e_say_read_refused(cn->f[cn->mxedt], "file", filename, &why);
 return(ret);
}

/**
 * e_edit_new_unnamed - Open a new, unnamed edit window: File > New.
 * @cn: the editor.
 * Return: 0 when the window opened, -1 when it did not.
 *
 * What the user gets: each File > New is a window of its own, even when an
 * earlier unnamed window is still open.
 */
int e_edit_new_unnamed(ECNT *cn)
{
 WpeWindowAsk ask;

 memset(&ask, 0, sizeof ask);
 ask.pane = WPE_PANE_FILE;
 ask.name = "";
 return(e_window_open(cn, &ask, NULL));
}

/**
 * e_open_messages_file - Open the file named after -pm as the build's
 * Messages window.
 * @cn: the editor; @name: the file whose text is read as compiler messages.
 * Return: 0 when it opened, -1 when it did not.
 *
 * What the user gets: `wpe -pm build.log` shows the log as Messages with its
 * errors listed, so F4 goes to the lines the compiler named.  A file that
 * cannot be read says why, as File > Open does.
 */
int e_open_messages_file(ECNT *cn, char *name)
{
 WpeWindowAsk ask;
 WpeReadOutcome why;
 int ret;

 memset(&ask, 0, sizeof ask);
 ask.pane = WPE_PANE_MESSAGES;
 ask.source = name;
 ret = e_window_open(cn, &ask, &why);
 if (ret != 0 && why.why != WPE_READ_DONE)
  e_say_read_refused(cn->f[cn->mxedt], "file", name, &why);
 return(ret);
}

/* The line that names a paint the screen's owner could not keep. */
#define E_PAINT_LOST_FMT "Not shown while a box was open: %s"
#define E_PAINT_LOST_MAX 120

/**
 * e_paint_text_on_top - Is a text window on top of the desk?
 *
 * The screen's owner asks this before content is drawn from outside the
 * user's keys: the File Manager, the Window list or a project dialog is a
 * window with a key loop of its own, and nothing is drawn under it.
 */
static int e_paint_text_on_top(void)
{
 FENSTER *top;

 if (!WpeEditor || WpeEditor->mxedt < 1)
  return(0);
 top = WpeEditor->f[WpeEditor->mxedt];
 if (!top)
  return(0);
 return(DTMD_ISTEXT(top->dtmd));
}

/* While the key-codes view is open the fold is held: the view shows the key as
   the display decoded it, Ctrl-H and Ctrl-Shift-P included. */
static int e_key_fold_held = 0;

/**
 * e_key_fold_hold - Stop or resume folding the keys readers see.
 * @on: 1 to hand every reader the key as the display decoded it, 0 to fold
 *   again.
 *
 * Only the key-codes view holds the fold, and only while it waits for a key:
 * what the user wants to see there is the distinct code a terminal sent, not
 * the key a dialog would have taken it for.
 */
void e_key_fold_hold(int on)
{
 e_key_fold_held = on;
}

/**
 * e_fold_key - The key every reader in the editor sees: what a display
 * reported, with a key the style binds to nothing turned into the key it
 * stands for.
 * @c: what e_getch returned.
 *
 * Run once on every key the editor takes, so a dialog, a menu and the editor
 * read the same code and no reader folds for itself.  The fold itself is
 * the key table's (wpe_binding_fold).
 */
static int e_fold_key_for(int c, int context, int text_fixed)
{
 int style = WpeEditor ? wpe_binding_style(WpeEditor->edopt) : WPE_STYLE_BORLAND;

 if (e_key_fold_held)
  return(c);
 return(wpe_binding_fold_in(c, style, context, text_fixed));
}

/** e_fold_key - The key an editor window reads: what its style binds stays,
    except the line commands in a window whose text cannot change, where a
    key reads as it did before it was bound (Alt-Up pages Messages). */
static int e_fold_key(int c, FENSTER *f)
{
 return(e_fold_key_for(c, WPE_CTX_EDIT, wpe_window_read_only(f)));
}

/** e_fold_box_key - The key a box reads: a distinct key is always the key it
    stands for, so Ctrl-H is Backspace in a dialog whatever the style binds. */
static int e_fold_box_key(int c)
{
 return(e_fold_key_for(c, WPE_CTX_BOX, 0));
}

/**
 * e_paint_is_quit_key - Is @c the key the style's table binds to Quit (Alt-X, Ctrl-Q)?
 *
 * What the user gets: a waiting box hears the Quit of the style they use.
 */
static int e_paint_is_quit_key(int c)
{
 if (WpeEditor == NULL)
  return(c == WPE_RESULT_QUIT);
 return(wpe_binding_action(c, wpe_binding_style(WpeEditor->edopt), WPE_CTX_WINDOW) == WPE_ACT_QUIT);
}

/**
 * e_key_paste_back - Tell the console what the readers of the paste flag see.
 * @state: WPE_PASTE_BACK_*.
 * Return: WPE_PASTE_END when a kept paste's end was asked for as a key, else 0.
 */
static int e_key_paste_back(int state)
{
 if (!e_u_paste_given_back)
  return(0);
 return((*e_u_paste_given_back)(state));
}

/**
 * e_key_set_click - Put a kept click's place back where the readers look for it.
 * @k: the kept key, a click when its code is negative.
 */
static void e_key_set_click(const WpeTypedKey *k)
{
#if MOUSE
 extern struct mouse e_mouse;

 if (k->key >= 0)
  return;
 e_mouse.x = k->mouse_x;
 e_mouse.y = k->mouse_y;
 e_mouse.k = k->mouse_k;
 e_mouse.b = k->mouse_b;
 e_mouse.when = k->click_when;
#else
 (void)k;
#endif
}

/**
 * e_key_note_click - Note where the pointer was for a key just taken.
 * @k: the kept key being filled; its place is kept for a click and ignored for a key.
 *
 * What the user gets: a click kept before a waiting box is acted on where it was
 * made, not where the pointer is when the box closes (see e_key_set_click).
 */
static void e_key_note_click(WpeTypedKey *k)
{
#if MOUSE
 extern struct mouse e_mouse;

 k->mouse_x = e_mouse.x;
 k->mouse_y = e_mouse.y;
 k->mouse_k = e_mouse.k;
 k->mouse_b = e_mouse.b;
 k->click_when = e_mouse.when;
#else
 (void)k;
#endif
}

/* How many kept keys were dropped because the window they were typed to is gone. */
static int e_key_dropped_for_window;
/* The first kept key of a run has brought its window to the front. */
static int e_key_run_fronted;

/**
 * e_key_window_takes - Is the window a kept key was typed to still there, and in front?
 * @k: the key the store gave back.
 *
 * What the user gets: text typed while a question stood is given to the window
 * he was typing in, even when the answer brought another one up (the
 * Messages window of a started server), and is dropped, and counted, when that
 * window is gone.  A key kept for no window in particular goes to the one in
 * front, as before.
 * Return: 1 to give the key on, 0 when it was dropped.
 */
static int e_key_window_takes(const WpeTypedKey *k)
{
 ECNT *cn = WpeEditor;
 int slot;

 if (k->window == NULL && !k->window_gone)
  return(1);
 slot = e_window_slot(cn, (const FENSTER *)k->window);   /* 0 for NULL: the window ended */
 if (slot == 0)
 {
  if (!k->paste_end)
   e_key_dropped_for_window++;
  return(0);
 }
 if (e_key_run_fronted || k->paste_end)
  return(1);                  /* the keys behind the first go where the ones before them led */
 e_key_run_fronted = 1;
 if (slot != cn->mxedt)
 {
  wpe_ui_trace("kept keys bring their window to the front");
  e_window_raise(cn, (FENSTER *)k->window);
 }
 return(1);
}

/**
 * e_key_say_dropped_for_window - Say how many kept keys the window they were for had lost.
 */
static void e_key_say_dropped_for_window(void)
{
 char line[E_PAINT_LOST_MAX];
 int refused = wpe_paint_question_lost_take();

 if (refused > 0)
 {
  WPE_FMT_SHOWN(line, "%d characters typed while the question was up were lost", refused);
  wpe_ui_trace("kept keys refused by the full store: %d", refused);
  e_status_say_when_free(line);
 }
 if (e_key_dropped_for_window == 0)
  return;
 WPE_FMT_SHOWN(line, "%d keys typed to a window that is gone were dropped", e_key_dropped_for_window);
 wpe_ui_trace("kept keys dropped, their window is gone: %d", e_key_dropped_for_window);
 e_key_dropped_for_window = 0;
 e_status_say_when_free(line);
}

/**
 * e_key_given_back - The oldest key a waiting box kept, with what it carried.
 * @c: receives the code.
 *
 * What the user gets: keys typed while a command ran, before the box that
 * said the editor was waiting, are read by the next reader in the order they
 * were typed: a character is still a character, a click still has its place
 * and a pasted line is still pasted text.  The end of a kept paste is acted on
 * here, after its last key.  The one door of the kept keys: every reader that
 * can run after a wait asks here before it asks the display.
 * Return: 1 when @c was filled, 0 when no kept key is left.
 */
static int e_key_given_back(int *c)
{
 WpeTypedKey k;
 int end;

 for (;;)
 {
  if (!wpe_paint_keys_next(&k))
  {
   e_key_paste_back(WPE_PASTE_BACK_DECODER);
   e_key_run_fronted = 0;         /* the next run of kept keys starts again */
   e_key_say_dropped_for_window();
   return(0);
  }
  if (!e_key_window_takes(&k))
   continue;
  if (!k.paste_end)
   break;
  end = e_key_paste_back(WPE_PASTE_BACK_END);
  if (end == 0 && wpe_paint_keys_kept() == 0)
   end = wpe_paint_read_gave_no_key();
  if (end)
  {
   *c = end;
   return(1);
  }
 }
 e_key_set_click(&k);
 if (k.pasted)
  e_key_paste_back(WPE_PASTE_BACK_PASTED);
 else
  e_key_paste_back(WPE_PASTE_BACK_TYPED);
 *c = k.key;
 wpe_test_dump_key_given_back(k.key);
 return(1);
}

/** The seam key-slow spends this many nanoseconds per millisecond it is given. */
#define E_KEY_SLOW_NS_PER_MS 1000000L

/**
 * e_key_slow_test - Test seam key-slow: the editor is slow to apply each key, as on a busy machine.
 *
 * What the tests get: a run of keys that takes longer than the end's five seconds, with no load on
 * the machine, so the end that must come before the next key can be shown to come.
 */
static void e_key_slow_test(void)
{
 long ms = wpe_test_fault_count(WPE_TEST_FAULT_KEY_SLOW);
 struct timespec left;

 if (ms <= 0)
  return;
 left.tv_sec = ms / 1000L;
 left.tv_nsec = (ms % 1000L) * E_KEY_SLOW_NS_PER_MS;
 while (nanosleep(&left, &left) != 0 && errno == EINTR)
  ;
}

/**
 * e_key_is_dropped_click - Is what was read a click that does nothing?
 * @c: the key; for such a click it receives WPE_TOP_CHANGED when the key loop
 * is to go round, else 0.  A click on a key of the status row becomes that key.
 *
 * What the user gets: a quick double click on "Alt-A O to answer" opens the
 * question.  The question waited for the second click to be read, and no key
 * follows a click that is dropped.
 */
static int e_key_is_dropped_click(int *c)
{
 if (!e_click_drop(*c) &&                   /* the second click of one that closed a popup */
     !(e_row_key_click(c) && *c == 0))      /* a button let go off the key it was pressed on */
  return(0);
 *c = wpe_paint_read_gave_no_key();
 return(1);
}

/**
 * e_key_wait - The next key: one a waiting box kept, else the display's.
 *
 * Every box's read and the editor's key loop come through here, so a key
 * typed before a waiting box is never passed over for one typed after it.
 * A key a long work kept while the display waited ends that wait
 * (WPE_KEYS_KEPT) and is taken from the store in the next round.
 */
static int e_key_wait(void)
{
 int c;

 e_row_reader_waits();
 do
 {
  wpe_end_serve();           /* an end that was asked for comes before the next key, however many wait */
  e_click_reader_waits();    /* the click before this key is handled */
  if (e_row_key_second(&c))
   return(c);                /* the O of an Alt-A O clicked on the status row */
  if (!e_key_given_back(&c))
  {
   c = e_getch();
   wpe_paint_key_read(c);   /* a kept notice waits for a pause after this key */
   e_key_slow_test();
  }
 } while (c == WPE_KEYS_KEPT || (e_key_is_dropped_click(&c) && c != WPE_TOP_CHANGED));
 return(c);
}

/** e_paint_read_folded - The next key, folded for @context: the one read
    both desk readers share. */
static int e_paint_read_folded(int context)
{
 return(e_fold_key_for(e_key_wait(), context, 0));
}

/** e_paint_read_key - The display's key reader, for a box's key. */
static int e_paint_read_key(void)
{
 return(e_paint_read_folded(WPE_CTX_BOX));
}

/** e_paint_read_window_key - The display's key reader, for a list window's
    key: what the style binds for the window, program, debug and list keys
    stays, and a key only text binds is the key it stands for. */
static int e_paint_read_window_key(void)
{
 return(e_paint_read_folded(WPE_CTX_LIST));
}

/**
 * e_paint_take_key - The display's key taken without waiting, for a loop
 * that must not wait (Run, a short command's Esc).
 * @want: WPE_PAINT_ANY_KEY, or one key.
 */
static int e_paint_take_key(int want)
{
 int c;

 if (want == WPE_PAINT_ANY_KEY && e_key_given_back(&c))
  return(e_fold_box_key(c));
 if (!e_u_key_take)
  return(0);
 return(e_fold_box_key((*e_u_key_take)(want)));
}

/**
 * e_paint_handed_key - The display's blocking read while the screen is
 * handed to a command; NULL when the display has none.
 */
static int e_paint_handed_key(void)
{
 int c;

 if (e_key_given_back(&c))
  return(c);
 if (!e_u_handed_key)
  return(0);
 return((*e_u_handed_key)());
}

/**
 * e_paint_take_resize - The display's take of a size it only noted.
 */
static int e_paint_take_resize(void)
{
 if (!e_u_take_resize)
  return(0);
 return((*e_u_take_resize)());
}

static void e_paste_paint_owed(void);

/**
 * e_paint_box_opens - A box takes the screen: a status line kept until the
 * next key gives way, or it would come back on the box's bottom row.  A paint
 * a paste still owes is made first, so a question typed behind a paste opens
 * over the pasted text.
 */
static void e_paint_box_opens(void)
{
 e_paste_paint_owed();
 e_bottom_row_box_opens();
 e_status_drop_held();
}

/**
 * e_paint_box_row_off - A box took the screen: the bottom row names no key of the window behind it, only the
 * keys the box says it takes.  @keys NULL: the row is empty.
 */
static void e_paint_box_row_off(const char *keys)
{
 if (WpeEditor && WpeEditor->fb)
 {
  e_bottom_row_text(WpeEditor->fb, keys);
  e_refresh();
 }
}

/**
 * e_paint_row_words - The screen's owner says where the user stands changed: the standing line on the bottom
 * row takes the words that fit, and the row is drawn again at once when they changed.
 */
static void e_paint_row_words(void)
{
 e_status_words_changed();
}

/**
 * e_paint_box_row_back - The last box is gone: the row names the keys of the state the user is in, at once.
 */
static void e_paint_box_row_back(void)
{
 e_bottom_row_box_gone();
 if (WpeEditor && WpeEditor->mxedt >= 0)
  e_bottom_bar_repaint(WpeEditor);
}

/* The test hold: $XWPE_UI_HOLD is "<question>=<fifo>", honoured only while
   $XWPE_UI_TRACE is set, so a user's environment never stops the editor. */
#define E_PAINT_HOLD_ENV   "XWPE_UI_HOLD"
#define E_PAINT_HOLD_TRACE_ENV "XWPE_UI_TRACE"
#define E_PAINT_HOLD_SEP   '='

/**
 * e_paint_hold_matches - Does the test hold name this question?
 * @what: the question's name; @fifo: receives the fifo's path.
 * Return: 1 when $XWPE_UI_HOLD names @what and a trace is on, else 0.
 */
static int e_paint_hold_matches(const char *what, const char **fifo)
{
 const char *spec = getenv(E_PAINT_HOLD_ENV);
 size_t len = what ? strlen(what) : 0;

 if (spec == NULL || len == 0 || getenv(E_PAINT_HOLD_TRACE_ENV) == NULL)
  return(0);
 if (strncmp(spec, what, len) != 0 || spec[len] != E_PAINT_HOLD_SEP)
  return(0);
 *fifo = spec + len + 1;
 return(1);
}

/* The watched hold: $XWPE_UI_HOLD is "<what>-quiet=<fifo>"; the loop watches the fifo. */
#define E_PAINT_HOLD_WATCH_SUFFIX "-quiet"
#define E_PAINT_HOLD_DRAIN        16   /* bytes a test writes to release it; read and thrown away */
static void (*e_paint_hold_released)(void);
static int e_paint_hold_keeper = -1;   /* the watched hold's writing end, kept open */

/**
 * e_paint_hold_watch_matches - Does the test hold name this question with the watched suffix?
 * @what: the question's name; @fifo: receives the fifo's path.
 * Return: 1 when $XWPE_UI_HOLD is "<what>-quiet=<fifo>" and a trace is on, else 0.
 */
static int e_paint_hold_watch_matches(const char *what, const char **fifo)
{
 const char *spec = getenv(E_PAINT_HOLD_ENV);
 size_t len = what ? strlen(what) : 0;
 size_t suffix = strlen(E_PAINT_HOLD_WATCH_SUFFIX);

 if (spec == NULL || len == 0 || getenv(E_PAINT_HOLD_TRACE_ENV) == NULL)
  return(0);
 if (strncmp(spec, what, len) != 0 ||
     strncmp(spec + len, E_PAINT_HOLD_WATCH_SUFFIX, suffix) != 0 ||
     spec[len + suffix] != E_PAINT_HOLD_SEP)
  return(0);
 *fifo = spec + len + suffix + 1;
 return(1);
}

/**
 * e_paint_hold_watch_on_fifo - The test wrote to the watched fifo: lift the hold.
 * @fd: the fifo; @data: unused.
 */
static void e_paint_hold_watch_on_fifo(int fd, void *data)
{
 char drain[E_PAINT_HOLD_DRAIN];
 void (*released)(void) = e_paint_hold_released;

 (void)data;
 if (read(fd, drain, sizeof drain) < 0)
  drain[0] = 0;
 wpe_fd_del(fd);
 close(fd);
 if (e_paint_hold_keeper >= 0)
  close(e_paint_hold_keeper);
 e_paint_hold_keeper = -1;
 e_paint_hold_released = NULL;
 if (released)
  (*released)();
}

/**
 * wpe_paint_hold_watch - Let a test hold a stretch of the editor without stopping it.
 * @what: the stretch's name; @released: called from the loop when the test lifts the hold.
 *
 * What the test author gets: with $XWPE_UI_HOLD="<what>-quiet=<fifo>" (and a trace on) a stretch that would
 * end by itself, such as the assistant's quiet second before its waiting box, goes on until the test writes to
 * the fifo; the loop watches the fifo and goes on serving, so keys typed meanwhile are kept in order of events,
 * never by a timer.  A user never sets the variable.
 * Return: 1 when the hold is armed, 0 when the test asked for none.
 */
int wpe_paint_hold_watch(const char *what, void (*released)(void))
{
 const char *fifo;
 int fd;

 if (!e_paint_hold_watch_matches(what, &fifo))
  return(0);
 /* Opened as the one hold on a fifo (we_testseam.c) opens it, for reading and
    then for writing: the editor is a writer itself and the fifo never reads
    as hung up. */
 fd = wpe_test_hold_open(fifo, &e_paint_hold_keeper);
 if (fd < 0)
  return(0);
 if (wpe_fd_add(fd, POLLIN, e_paint_hold_watch_on_fifo, NULL) != 0)
 {
  close(fd);
  if (e_paint_hold_keeper >= 0)
   close(e_paint_hold_keeper);
  return(0);
 }
 e_paint_hold_released = released;
 return(1);
}

/**
 * wpe_paint_test_hold_named - Does a test hold name @what?  Read once, when
 * a long work begins, so the work's asks never read the environment.
 * Return: 1 when $XWPE_UI_HOLD names @what and a trace is on.
 */
int wpe_paint_test_hold_named(const char *what)
{
 const char *fifo;

 return(e_paint_hold_matches(what, &fifo));
}

/**
 * wpe_paint_test_hold - Let a test stop the editor just before a question's
 * first read, so it can type ahead of the box by order of events.
 * @what: the question's name.
 *
 * Under X11 and Wayland the key that opens a box and the key that would
 * answer it are two events with nothing between them and the box's first
 * read; this stops the editor there, once, until the test writes a byte into
 * the fifo (wpe_test_hold_on_fifo).
 * The trace says "hold <what>" first.  A user never sets the variables.
 */
void wpe_paint_test_hold(const char *what)
{
 static int held;
 const char *fifo;

 if (held || !e_paint_hold_matches(what, &fifo))
  return;
 if (access(fifo, F_OK) != 0)
  return;                    /* a test that makes its fifo later holds a later question */
 held = 1;
 wpe_ui_trace("hold %s", what);
 (void) wpe_test_hold_on_fifo(fifo, wpe_end_wake_fd(), wpe_end_requested);
}

/**
 * wpe_paint_test_hold_again - As wpe_paint_test_hold, at every call: a work
 * that looks at the keys twice (at its first ask and at its last) is held at
 * both, so a row can let the decoder's deadline pass between them.
 * @what: the stretch's name.
 */
void wpe_paint_test_hold_again(const char *what)
{
 const char *fifo;

 if (!e_paint_hold_matches(what, &fifo))
  return;
 wpe_ui_trace("hold %s", what);
 (void) wpe_test_hold_on_fifo(fifo, wpe_end_wake_fd(), wpe_end_requested);
}

/**
 * e_paint_settle_and_drop - A question is about to be read: the display
 * lets the editor's output finish and drops what was typed before it.
 * @what: the question's name; @pasted: set when pasted text was among it.
 *
 * The one caller of the display's e_u_type_ahead_drop, so no other code
 * can throw away a user's keys.
 * Return: how many key and button presses were dropped.
 */
static int e_paint_settle_and_drop(const char *what, int *pasted)
{
 wpe_paint_test_hold(what);
 e_row_key_second_drop();
 if (!e_u_type_ahead_drop)
  return(0);
 return((*e_u_type_ahead_drop)(pasted));
}

/**
 * e_paint_settle_typed - A waiting box is drawn: the display lets the
 * editor's output finish, and nothing is dropped.
 * @what: the box's name.
 *
 * The test hold stops the editor here, once, as for a question, so a row
 * can type ahead of a waiting box by order of events on X11 and Wayland.
 */
static void e_paint_settle_typed(const char *what)
{
 wpe_paint_test_hold(what);
 if (!e_u_type_ahead_settle)
  return;
 (*e_u_type_ahead_settle)();
}

/**
 * e_paint_typed_fill - Put a key a display took into the owner's record.
 * @out: the record; @key, @kind: what the display gave.
 * Return: @kind.
 */
static int e_paint_typed_fill(WpeTypedKey *out, int key, int kind)
{
 if (kind != WPE_TYPED_KEY && kind != WPE_TYPED_WHEEL)
  return(kind);
 out->key = key;
 out->hold = (kind == WPE_TYPED_KEY && e_u_key_hold) ? (*e_u_key_hold)(key) : 0;
 out->pasted = e_t_paste_decoding() != 0;
 e_key_note_click(out);
 return(kind);
}

/**
 * e_paint_typed_take - The display's take of one thing typed, for the owner.
 * @out: filled for a key: the code, whether it is a character, the click's
 * place and whether it came inside a paste.
 * Return: a WPE_TYPED_* kind.
 */
static int e_paint_typed_take(WpeTypedKey *out)
{
 int key = 0, kind;

 if (!e_u_typed_take)
  return(WPE_TYPED_NONE);
 kind = (*e_u_typed_take)(&key);
 return(e_paint_typed_fill(out, key, kind));
}

/**
 * e_paint_key_to_window - A key was given to the loop of a window that is not
 * a text window (the File Manager's panels, a list, the data window): the line
 * kept until a key is read gives way and the key hints come back, as they do
 * in the text window's loop.
 */
static void e_paint_key_to_window(void)
{
 FENSTER *f = NULL;

 if (WpeEditor != NULL && WpeEditor->mxedt >= 0)
  f = WpeEditor->f[WpeEditor->mxedt];
 e_status_key_pressed(f);
}

/**
 * e_paint_typed_look - The display's take for a look at the keys of a running
 * work: its window's repaint and resize events are answered first, so an
 * uncovered window is drawn during the work.
 * @out: as e_paint_typed_take.
 * Return: a WPE_TYPED_* kind.
 */
static int e_paint_typed_look(WpeTypedKey *out)
{
 int key = 0, kind;

 if (!e_u_typed_look)
  return(WPE_TYPED_NONE);
 (*e_u_serve_display)();
 kind = (*e_u_typed_look)(&key);
 if (kind == WPE_TYPED_KEY)
  key = e_row_esc_pressed(key);
 return(e_paint_typed_fill(out, key, kind));
}

/**
 * e_paint_wait_input - Does the terminal get a key within @ms milliseconds?
 * @ms: how long to look.
 *
 * What the user gets: a held key on the terminal comes as a series of equal
 * keys a few milliseconds apart; the owner asks this to tell a key he holds
 * from one he pressed.  A window system tells a held key by its release and
 * never asks.
 * Return: 1 when the input descriptor has something to read.
 */
static int e_paint_wait_input(int ms)
{
 struct pollfd p;

 if (WpeIsXwin() || !isatty(0))
  return(0);
 p.fd = 0;
 p.events = POLLIN;
 p.revents = 0;
 return(poll(&p, 1, ms) > 0 && (p.revents & POLLIN));
}

/** e_paint_half_key_ms - How long a half arrived key may still take: see e_u_half_key_ms. */
static int e_paint_half_key_ms(void)
{
 if (!e_u_half_key_ms)
  return(0);
 return((*e_u_half_key_ms)());
}

/** e_paint_key_hold - The window display's answer to "is this key still held?": see e_u_key_hold. */
static unsigned long e_paint_key_hold(int key)
{
 if (!e_u_key_hold)
  return(WPE_PAINT_NO_HOLD);
 return((*e_u_key_hold)(key));
}

/** e_paint_paste_back - The owner gives a kept paste back: see e_u_paste_given_back. */
static int e_paint_paste_back(int state)
{
 return(e_key_paste_back(state));
}

/**
 * e_paint_say_keys_lost - Say once that keys typed before a wait were lost.
 * @count: how many the queue refused.
 *
 * Only past the ceiling of the kept keys, or when the system gave no memory.
 */
static void e_paint_say_keys_lost(int count)
{
 char line[E_PAINT_LOST_MAX];

 WPE_FMT_SHOWN(line, "%d keys typed before the wait were lost", count);
 e_status_say_when_free(line);
}

/**
 * e_paint_paste_streaming - Is a terminal paste still arriving?
 *
 * Only the terminal says so, in the bytes between its paste marks.  X11 and
 * Wayland put the clipboard into the window at once (Ctrl-V), so nothing
 * streams there and each paste is one step already.
 */
static int e_paint_paste_streaming(void)
{
 extern int g_bracketed_paste;

 return(g_bracketed_paste);
}

/**
 * e_paste_text_streams - Is the key being handled a byte of a terminal paste?
 *
 * The readers' flag only: it is the state of this very key, set by the decoder
 * as the key was read and by the owner of the kept keys as one is given back.
 * The decoder's own state is that of the bytes read last, which can already be
 * a later paste (or the next typed key's neighbour), so it says nothing of
 * this key: a key typed before a paste that is still coming is a typed key.
 * Return: non-zero while the paste's bytes come.
 */
static int e_paste_text_streams(void)
{
 return(e_paint_paste_streaming());
}

static void e_key_row_paint(FENSTER *f);

/**
 * e_paste_window_of - The window of the desk that shows text buffer @b.
 * @e: the desk; @b: a buffer a paste's keys went into.
 *
 * A paste keeps the buffer it went into and finds the window again when it
 * paints or closes its step, so it holds no window pointer across the key
 * loop: a window closed meanwhile is simply not there.
 * Return: the window, or NULL when none shows @b any more.
 */
static FENSTER *e_paste_window_of(ECNT *e, BUFFER *b)
{
 int i;

 if (e == NULL || b == NULL)
  return(NULL);
 for (i = 1; i <= e->mxedt; i++)
  if (e_window_text(e->f[i]) == b)
   return(e->f[i]);
 return(NULL);
}

/* The text a streaming paste owes one repaint, and the desk it is on. */
static BUFFER *e_paste_owed_buffer = NULL;
static ECNT *e_paste_owed_cn = NULL;

/**
 * e_paste_paint_owed - The key loop's turn after a paste: paint what its keys
 * left once.
 *
 * The window is drawn at its new place, with its cursor, rule and status row,
 * as after one key.  When another window was chosen meanwhile the desk is
 * drawn again from that one, so nothing is painted over it.  Nothing is
 * painted when the window was closed.
 */
static void e_paste_paint_owed(void)
{
 ECNT *cn = e_paste_owed_cn;
 FENSTER *f = e_paste_window_of(cn, e_paste_owed_buffer);

 e_paste_owed_buffer = NULL;
 if (f == NULL)
  return;
 if (f != cn->f[cn->mxedt])
 {
  e_repaint_desk(cn->f[cn->mxedt]);
  return;
 }
 e_cursor(f, 1);
 e_schirm(f, 1);
 e_key_row_paint(f);
}

/**
 * e_key_row_paint - Draw the rule and the status row after a key moved the cursor.
 * @f: the window.
 *
 * The one place the key loop and a paste's owed paint ask for it.
 */
static void e_key_row_paint(FENSTER *f)
{
 e_zlsplt(f);
 e_status_cursor_moved(f);
}

/* Set when the reader asked, mid-paste, for the owed paint: the key loop
   makes it where it stands, since the turn does not run while a paste streams. */
static int e_paste_pace_asked = 0;

/**
 * e_paste_pace - The reader has no more bytes ready, or a tenth of a second
 * went by: ask the key loop to paint what the paste owes so far.
 * Return: 1 when something is owed and the loop is to go round, else 0.
 */
static int e_paste_pace(void)
{
 if (e_paste_owed_buffer == NULL)
  return(0);
 e_paste_pace_asked = 1;
 return(1);
}

/**
 * e_paste_pace_paint - Paint what the paste owes, when the reader asked.
 *
 * Called by the key loop before it reads a key.
 */
static void e_paste_pace_paint(void)
{
 if (!e_paste_pace_asked)
  return;
 e_paste_pace_asked = 0;
 e_paste_paint_owed();
}

/* The Undo step of a streaming paste, kept the way the owner keeps one that is
   applied in several moments: each pasted key opens the step the key before it
   closed (resume) and closes it in the same turn of the loop, so nothing stays
   open across the loop's own check, and one Ctrl-U takes the whole paste back,
   not one letter of it.  open_*: the window whose step is open now; token_*:
   the step the last pasted key closed. */
static BUFFER *e_paste_open_buffer = NULL;
static ECNT *e_paste_open_cn = NULL;
static BUFFER *e_paste_token_buffer = NULL;
static WpeStepToken e_paste_token;
/* The buffer whose records the paste's keys grow into one, and its desk. */
static BUFFER *e_paste_join_buffer = NULL;
static ECNT *e_paste_join_cn = NULL;

/**
 * e_paste_join_off - The paste is over or was cut: its keys' records stop
 * growing one, and the record takes its sum.
 *
 * Nothing is done when the window was closed meanwhile.
 */
static void e_paste_join_off(void)
{
 BUFFER *b = e_paste_join_buffer;

 e_paste_join_buffer = NULL;
 if (e_paste_window_of(e_paste_join_cn, b) != NULL)
  e_buffer_paste_join(b, 0);
}

/**
 * e_paste_step_close - Close the step a pasted key opened, and keep its token
 * for the next pasted key.
 *
 * Nothing is done when the window was closed meanwhile.
 */
static void e_paste_step_close(void)
{
 BUFFER *b = e_paste_open_buffer;

 e_paste_open_buffer = NULL;
 if (e_paste_window_of(e_paste_open_cn, b) == NULL)
  return;
 e_buffer_step_end(b);
 e_buffer_step_token(b, &e_paste_token);
 e_paste_token_buffer = b;
}

/**
 * e_paste_step_open - A pasted key edits the text of @f: open the step the
 * paste's earlier keys made, or a new one for its first key.
 * @e, @f: the desk and the window.
 */
static void e_paste_step_open(ECNT *e, FENSTER *f)
{
 BUFFER *b = e_window_text(f);

 if (!e_paste_text_streams() || e_paste_open_buffer == b)
  return;
 e_paste_step_close();
 if (e_paste_token_buffer != b || !e_buffer_step_resume(b, &e_paste_token))
  e_buffer_step_begin(b);
 e_paste_open_buffer = b;
 e_paste_open_cn = e;
 if (e_paste_join_buffer != b)
 {
  e_paste_join_off();
  e_buffer_paste_join(b, 1);
  e_paste_join_buffer = b;
  e_paste_join_cn = e;
 }
}

/**
 * e_paste_settle - The paste is in: fill the rows of the lines it touched, as
 * part of its one Undo step.
 *
 * Once for the whole paste: after each pasted key it would wrap the rest of the
 * paragraph again and again.  Nothing is done when the window was closed or its
 * text has changed since the paste's last key.
 */
static void e_paste_settle(void)
{
 BUFFER *b = e_paste_token_buffer;

 if (e_paste_window_of(e_paste_open_cn, b) == NULL || !e_buffer_step_resume(b, &e_paste_token))
  return;
 e_buffer_key_settle(b);
 e_buffer_step_end(b);
}

/**
 * e_paste_ended - The paste's end marker arrived: close its Undo step, fill the
 * rows of the lines it touched.
 *
 * Runs from the terminal reader, which then asks for the owed paint once more
 * (e_paste_pace) and takes the key loop round, so no key has to be typed for
 * it.  The loop that took the text paints it, as it does while the paste
 * streams: the turn's queue would not, where that loop runs under a command
 * that still holds the screen, as the assistant's composer does.
 */
static void e_paste_ended(void)
{
 e_paste_step_close();
 e_paste_join_off();
 e_paste_settle();
 if (e_paste_token_buffer != NULL)
  e_paste_owed_buffer = e_paste_token_buffer;   /* its last keys may be painted, the filled rows are not */
 e_paste_token_buffer = NULL;
}

/**
 * e_paste_defers_paint - Is a pasted key's repaint put off to the paste's end?
 * @e, @f: the desk and the window the key went into.
 *
 * What the user gets: a paste of a whole file is drawn when the terminal has
 * no more bytes ready and at least every tenth of a second, instead of the
 * window being drawn again after every character, which took seconds a
 * thousand lines.  Only the terminal streams a paste: X11 and Wayland put the
 * clipboard in at once.
 * Return: 1 when the paint is owed to the paste's end, 0 to paint now.
 */
static int e_paste_defers_paint(ECNT *e, FENSTER *f)
{
 if (!e_paint_paste_streaming())
  return(0);
 e_paste_owed_buffer = e_window_text(f);
 e_paste_owed_cn = e;
 e_paste_end_hook = e_paste_ended;
 e_paste_pace_hook = e_paste_pace;
 return(1);
}

static int e_key_is_vertical_move(FENSTER *f, int c);
static int e_key_text_bytes(int c);

/* The most bytes one character takes in UTF-8. */
#define E_UTF8_CHAR_MAX    4
/* The most bytes of pasted text that go in as one insert. */
#define E_PASTE_RUN_MAX 256

/**
 * e_window_limited - Does window @f hold at most so many bytes, so that each
 * character must be checked before it goes in (e_window_full)?  It is the
 * assistant's composer, whose text is a prompt and holds no control byte.
 */
int e_window_limited(const FENSTER *f)
{
#ifdef WPE_AI
 return(e_ai_window_limited(f));
#else
 (void)f;
 return(0);
#endif
}

/* The column the first @n bytes of row @y are drawn up to. */
static int e_ins_column(const BUFFER *b, int y, int n)
{
 WpeRowWidth w = e_buffer_row_width(b);

 return(wpe_bytes_end_col(wpe_row_bytes(b, y, NULL), n, 0, w.tabn,
                          w.bytes_are_cells));
}

/**
 * e_paste_run_room - How many bytes of pasted text one insert at the cursor may
 * hold: what its row still has room for, and no more than the window shows
 * before its view moves sideways.  A stretch so never makes a row wrap or the
 * view jump: both happen at the character they would happen at if each were
 * typed.  No character but a tab is wider on the screen than it is long in
 * bytes, and the rows are settled again at the paste's end.
 * @f, @b: the window and its text; its column is the one of the last key.
 */
static int e_paste_run_room(FENSTER *f, const BUFFER *b)
{
 int room, bytes, shown;

 if (!wpe_row_has(b, b->b.y))
  return(0);
 room = b->mx.x - e_ins_column(b, b->b.y, wpe_row_len(b, b->b.y));
 bytes = E_BUFFER_ROW_TEXT_MAX(b) - wpe_row_len(b, b->b.y);
 if (room > bytes)
  room = bytes;
 shown = e_window_screen(f)->c.x + NUM_COLS_ON_SCREEN - 2 - b->cl;
 if (room > shown)
  room = shown;
 if (room > E_PASTE_RUN_MAX)
  return(E_PASTE_RUN_MAX);
 return(room);
}

/** e_window_overwrites - Does a letter typed in window @f replace the one there? */
static int e_window_overwrites(const FENSTER *f)
{
 return(f->ins == 0 || f->ins == 2);
}

/**
 * e_typed_column - The column of the cursor's row the next letter typed goes
 * in at.
 *
 * What the user gets: an emoji of several characters (a family, a flag) typed
 * or picked in front of another emoji comes out as it was typed.  Its first
 * half joins the emoji behind it for a moment, and the cursor, which never
 * stands inside a place, is then behind both; the rest still goes in where
 * the first half ended.  Any other key, any other change of the text and any
 * other move of the cursor in between ends that, and a character @c that does
 * not go on with the sequence goes in at the cursor.
 */
static int e_typed_column(BUFFER *b, int c)
{
 int x = b->key_inside;

 b->key_inside = 0;
 if (x <= 0 || x >= b->b.x || b->typed_serial != b->text_serial ||
     b->typed_at.x != b->b.x || b->typed_at.y != b->b.y)
  return(b->b.x);
 if (!e_utf8_sequence_goes_on(wpe_row_bytes(b, b->b.y, NULL), x, c))
  return(b->b.x);
 return(x);
}

/**
 * e_key_insert - Put the character key @c in at the cursor, as typed in the
 * insert mode.
 * @f, @b, @s: the window, its text and its screen.
 *
 * What the user gets from a paste in the terminal: the plain text that has
 * already arrived behind this character goes in with it, in one insert, so a
 * paste of a whole file takes about a second.  The rows are filled once, at the
 * paste's end, so they come out as if every character had been typed.
 */
static void e_key_insert(FENSTER *f, BUFFER *b, SCHIRM *s, int c)
{
 unsigned char run[E_PASTE_RUN_MAX + E_UTF8_CHAR_MAX];
 int n = e_codepoint_to_utf8(c, run), more = 0;
 int x = e_typed_column(b, c), y = b->b.y;

 if (e_paste_text_streams() && e_u_paste_text_take != NULL && !e_window_limited(f) &&
     !e_window_overwrites(f))     /* there each character takes a place of its own */
  more = e_u_paste_text_take(run + n, e_paste_run_room(f, b) - n);
 if (e_paste_text_streams())
  wpe_ui_trace("paste stretch %d", n + more);
 e_ins_nchar(b, s, run, x, y, n + more);
 if (b->b.y == y && b->b.x > x + n + more && e_utf8_ends_in_half_sequence(run, n + more))
 {
  b->typed_inside = x + n + more;
  b->typed_serial = b->text_serial;
  b->typed_at = b->b;
 }
 if (more > 0)
  e_buffer_paste_stretch(b);
}

/**
 * e_key_put_text - Put the character key @c into the text of @f: over the
 * selection, over what stands at the cursor, or in front of it.
 * @f, @b, @s: the window, its text and its screen.
 */
static void e_key_put_text(FENSTER *f, BUFFER *b, SCHIRM *s, int c)
{
 if (e_selection_takes_char(f, c))
  e_selection_type(f, c);
 else if (e_key_text_bytes(c) == 1 && e_window_overwrites(f))
  e_put_char(c, b, s);
 else
  e_key_insert(f, b, s, c);
}

static void e_cursor_place(FENSTER *f);

/**
 * e_key_cursor - After a key: bring the cursor into view and draw the window,
 * unless a paste puts its paint off, when only the view follows the cursor.
 * @e, @f, @b: the desk, the window and its text; @c: the key; @redraw: the key
 * changed rows that have to be drawn.
 */
static void e_key_cursor(ECNT *e, FENSTER *f, BUFFER *b, int c, int redraw)
{
 int deferred = e_paste_defers_paint(e, f);

 if (deferred)
  e_cursor_place(f);
 else
  e_cursor(f, 1);
 if (deferred || !e_key_is_vertical_move(f, c))    /* a pasted key is text, never a move */
  b->clsv = b->cl;
 if (deferred)
  return;
 if (redraw)
  e_schirm(f, 1);
 e_key_row_paint(f);
}

/**
 * e_key_paint - Draw the window after a key changed its text, unless a paste
 * puts the paint off to its next turn.
 */
static void e_key_paint(ECNT *e, FENSTER *f)
{
 if (!e_paste_defers_paint(e, f))
  e_schirm(f, 1);
}

/**
 * e_text_byte_is_control - Is byte @c of a text a control byte, and no Tab or
 * line end?
 */
int e_text_byte_is_control(int c)
{
 if (c == WPE_TAB || c == WPE_CR || c == WPE_WR)
  return(0);
 return((c >= 0 && c < 0x20) || c == 0x7f);
}

/**
 * e_paste_byte_is_control - Is key @c a control byte of the paste that streams?
 *
 * Tab and the line ends are the paste's own as they were (a Tab goes in, a
 * line end breaks the line); every other control byte, Ctrl-U or the Esc of a
 * sequence or DEL, is text too and must never be taken as a command.
 */
static int e_paste_byte_is_control(int c)
{
 if (c < 0 || !e_paste_text_streams())
  return(0);
 return(e_text_byte_is_control(c));
}

/**
 * e_paste_put_control - Put a control byte of a paste into the text of @f.
 * @e, @f: the desk and the window; @byte: the byte.
 *
 * The byte stands in the text as it would in a file opened with it.  A prompt
 * for the assistant, the input row or the multi-line composer, is words to be
 * sent and cannot hold it: it is left out and counted, and the status row says
 * how many when the paste ends.  A window the user cannot change takes
 * nothing.
 */
static void e_paste_put_control(ECNT *e, FENSTER *f, unsigned char byte)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

#ifdef WPE_AI
 if (e_ai_chat_focused(f) || e_ai_window_limited(f))   /* the composer is the limited one */
 {
  e_paste_left_out(1);
  return;
 }
#endif
 if (wpe_window_refuses_edit(f))
  return;
 e_paste_step_open(e, f);
 if (f->ins == 0 || f->ins == 2)
  e_put_char(byte, b, s);
 else
  e_ins_nchar(b, s, &byte, b->b.x, b->b.y, 1);
 if (!e_paste_defers_paint(e, f))
  e_schirm(f, 1);
}

/**
 * e_paint_question_begins - The keys read now answer the question @what: a
 * test's dump says so, with the presses and the paste the question ignored.
 */
static void e_paint_question_begins(const char *what, int dropped, int pasted)
{
 wpe_test_ctx_ask(what, dropped, pasted);
}

/** e_paint_question_ends - The question's read is over. */
static void e_paint_question_ends(void)
{
 wpe_test_ctx_ask_over();
}

/**
 * e_paint_say_lost - Name on the status row an update that was not shown
 * because too many waited behind a box, so the user knows to look again.
 */
static void e_paint_say_lost(const char *what)
{
 char line[E_PAINT_LOST_MAX];

 if (!WpeEditor || WpeEditor->mxedt < 1)
  return;
 snprintf(line, sizeof line, E_PAINT_LOST_FMT, what);
 e_status_say(WpeEditor->f[WpeEditor->mxedt], line);
}

/**
 * e_paint_flush - Send what the editor drew to the display.
 *
 * The end of the owner's one flush: the display is looked up when the flush
 * is made, because the owner is given its desk before the display exists.
 * Return: what the display's refresh returned, 0 before there is one.
 */
static int e_paint_flush(void)
{
 if (!e_u_refresh)
  return 0;
 return (*e_u_refresh)();
}

/**
 * e_paint_top_count - How often the window on top has changed.
 *
 * The screen's owner reads this around a box's key wait and writes the
 * answer to the trace: while a box owns the screen a build's end is kept
 * behind it, so the count stands still and a window the user is not looking
 * at cannot take the keys from the box.
 */
static unsigned long e_paint_top_count(void)
{
 return(e_window_top_count());
}

/**
 * e_paint_show_notice - A notice the key loop's turn shows.
 * @text: what the user is to read; @kind: what its box answers.
 *
 * The screen's owner calls this between two keys, with no callback running and
 * nothing over the screen, which is where the box of what a background task
 * reported belongs: e_error keeps the notice of an error a callback or a paint
 * replay told, and so does the test's desk-work seam.  When the box has gone
 * the bottom row names the keys that work now.
 */
static void e_paint_show_notice(const char *text, int kind)
{
 int sw = kind;

 /* The box nobody asked for: the notice's own reader, which gives every key
    but Esc and a late Enter back to the editor.  Its words wrap as a message's. */
 if (kind == E_NOTICE_OK_BOX)
  sw = E_NOTICE_MESSAGE_SW;
 e_error_notice((char *)text, sw, WpeEditor->fb);
}

/**
 * e_paint_top_window - The window the user is looking at, for the owner to
 * compare; NULL on the empty desk.
 */
static const void *e_paint_top_window(void)
{
 return(e_window_top(WpeEditor));
}

/** e_paint_layout_serial - How often the screen took a new size. */
static unsigned long e_paint_layout_serial(void)
{
 return(wpe_layout_generation());
}

/* The desk-work seam (we_testseam.h): the work a test asks, with no key
   pressed, by writing to the fifo of XWPE_UI_HOLD=desk-work-quiet=<fifo>. */
#define E_TEST_DESK_NOTICE      "desk work notice"
#define E_TEST_DESK_HOLD        "desk-work"
#define E_TEST_DESK_KEEPS       1
#define E_TEST_DESK_ASKS        2
#define E_TEST_DESK_ASKS_TEXT   3
#define E_TEST_DESK_ENDS_TOP    4
#define E_TEST_DESK_RAISES      5
#define E_TEST_DESK_DIALOG      6
#define E_TEST_DESK_FLASH       7
#define E_TEST_DESK_QUESTION    8
#define E_TEST_DESK_ASKED_WORDS "Read it anyway?"
#define E_TEST_FLASH_WORDS      " desk work flash"
#define E_TEST_SOURCE_WINDOW    1

/** e_test_desk_work_ran - Work that needs no text window ran. */
static void e_test_desk_work_ran(void *data)
{
 (void)data;
 wpe_ui_trace("test desk work ran");
}

/** e_test_desk_text_work_ran - Work that needs a text window ran. */
static void e_test_desk_text_work_ran(void *data)
{
 (void)data;
 wpe_ui_trace("test desk text work ran");
}

/** e_test_desk_ends_top - Work that ends the window on top. */
static void e_test_desk_ends_top(void *data)
{
 FENSTER *top = e_window_top(WpeEditor);

 (void)data;
 wpe_ui_trace("test desk work ends the window on top");
 if (top)
  e_window_close(top);
}

/** e_test_desk_raises_source - Work that raises the first window. */
static void e_test_desk_raises_source(void *data)
{
 (void)data;
 wpe_ui_trace("test desk work raises the source window");
 if (WpeEditor->mxedt >= 1)
  e_switch_window(E_TEST_SOURCE_WINDOW, WpeEditor->f[WpeEditor->mxedt]);
}

/** The geometry and words of the seam's dialog. */
#define E_TEST_DIALOG_X     10
#define E_TEST_DIALOG_Y     5
#define E_TEST_DIALOG_W     40
#define E_TEST_DIALOG_H     8
#define E_TEST_DIALOG_SEED  "seed"
#define E_TEST_DIALOG_MAX   40

/**
 * e_test_desk_dialog - Work that opens a dialog with one field, and keeps a
 * notice while it is open.  The answer is traced.
 */
static void e_test_desk_dialog(void *data)
{
 W_OPTSTR *o = e_init_opt_kst(WpeEditor->f[0]);

 (void)data;
 if (!o)
  return;
 o->xa = E_TEST_DIALOG_X;
 o->xe = o->xa + E_TEST_DIALOG_W;
 o->ya = E_TEST_DIALOG_Y;
 o->ye = o->ya + E_TEST_DIALOG_H;
 o->bgsw = 0;
 o->crsw = AltO;
 o->name = "Desk work dialog";
 e_add_wrstr(3, 2, 10, 2, 25, E_TEST_DIALOG_MAX, -1, AltT, "Text:",
             E_TEST_DIALOG_SEED, NULL, o);
 e_add_bttstr(8, 5, 1, AltO, "  Ok  ", NULL, o);
 wpe_paint_notice_keep(E_TEST_DESK_NOTICE, WPE_PAINT_NOTICE_COUNT);
 e_opt_kst(o);
 wpe_ui_trace("test desk dialog answered %s", o->wstr[0]->txt);
 freeostr(o);
}

/** e_test_desk_question - Work that asks a Yes/No question the user did not open. */
static void e_test_desk_question(void *data)
{
 int answer;

 (void)data;
 answer = e_message(1, E_TEST_DESK_ASKED_WORDS, WpeEditor->f[WpeEditor->mxedt]);
 wpe_ui_trace("test desk question answered %d", answer);
}

/**
 * e_paint_test_desk_work - The test wrote to the fifo: ask the work its fault
 * names, from the loop's callback.
 */
static void e_paint_test_desk_work(void)
{
 int what = wpe_test_fault_count(WPE_TEST_FAULT_DESK_WORK);

 if (what == E_TEST_DESK_KEEPS)
  wpe_paint_notice_keep(E_TEST_DESK_NOTICE, WPE_PAINT_NOTICE_COUNT);
 if (what == E_TEST_DESK_ASKS_TEXT)
  wpe_paint_at_turn(e_test_desk_text_work_ran, NULL, "test text work");
 if (what == E_TEST_DESK_ASKS || what == E_TEST_DESK_ASKS_TEXT)
  wpe_paint_at_every_turn(e_test_desk_work_ran, NULL, "test desk work");
 if (what == E_TEST_DESK_ENDS_TOP)
  wpe_paint_at_every_turn(e_test_desk_ends_top, NULL, "test desk work");
 if (what == E_TEST_DESK_RAISES)
  wpe_paint_at_every_turn(e_test_desk_raises_source, NULL, "test desk work");
 if (what == E_TEST_DESK_DIALOG)
  wpe_paint_at_every_turn(e_test_desk_dialog, NULL, "test desk work");
 if (what == E_TEST_DESK_QUESTION)
  wpe_paint_at_every_turn(e_test_desk_question, NULL, "test desk work");
#ifdef WPE_AI
 /* The one-line flash the assistant puts on the bar, asked straight from this
    callback, as the assistant's own callbacks ask it. */
 if (what == E_TEST_DESK_FLASH && WpeEditor != NULL && WpeEditor->mxedt > 0)
  wpe_ai_flash(WpeEditor->f[WpeEditor->mxedt], E_TEST_FLASH_WORDS);
#endif
}

/* The writes that are open at once: a Save and the rescue copy inside it. */
#define E_WRITE_WORK_DEPTH 4
static WpeWork e_write_works[E_WRITE_WORK_DEPTH];
static int e_write_work_open;

/**
 * e_write_work_begin - A text is going into a file: a work that is never cut.
 * @what: its name on the bottom row.
 *
 * What the user gets: a long Save says it is working and for how long, the
 * keys typed meanwhile are kept in order, and Esc never leaves half a file.
 */
static void e_write_work_begin(const char *what)
{
 if (e_write_work_open < E_WRITE_WORK_DEPTH)
  e_work_begin(&e_write_works[e_write_work_open], what, WPE_WORK_WHOLE);
 e_write_work_open++;
}

/** e_write_work_end - The text is in the file: the work is over. */
static void e_write_work_end(void)
{
 e_write_work_open--;
 if (e_write_work_open < E_WRITE_WORK_DEPTH)
  e_work_end(&e_write_works[e_write_work_open]);
}

/**
 * e_write_work_stop - Has the user stopped the copy that runs?
 *
 * What the user gets: Esc ends a long copy of the File Manager, and one a
 * revert of the assistant's changes makes, each under its own box.
 */
static int e_write_work_stop(void)
{
 if (e_work_stop())
  return(1);
#ifdef WPE_AI
 return(wpe_ai_wait_scope_work());
#else
 return(0);
#endif
}

/* The callback-says seam (we_testseam.h): a timer of the loop says one piece,
   from inside its own callback, the first time the screen has the number of
   slots the fault's @k names.  With XWPE_UI_HOLD=callback-says-quiet=<fifo>
   the timer starts when the test writes to the fifo, so a row can put its
   window in front first; the again row starts with the editor. */
#define E_TEST_SAYS_HOLD      "callback-says"
#define E_TEST_SAYS_TEXT      "said by a callback"
#define E_TEST_SAYS_AGAIN_TEXT "said again by a callback"
static const char *e_test_says_text = E_TEST_SAYS_TEXT;
#define E_TEST_SAYS_POLL_MS   20
#define E_TEST_SAYS_ERROR     1
#define E_TEST_SAYS_MESSAGE   2
#define E_TEST_SAYS_QUESTION  3
#define E_TEST_SAYS_SERIOUS   4
#define E_TEST_SAYS_REPLAY    5
#define E_TEST_SAYS_HOSTILE   6
#define E_TEST_SAYS_BURST     7      /* four errors at once                       */
#define E_TEST_SAYS_BURST_MANY 8     /* more than the store of kept notices holds */
#define E_TEST_SAYS_STREAM    9      /* one more at every round, for ever         */
#define E_TEST_SAYS_MIXED    10     /* four notices, the second and fourth Ok boxes, the others errors */
#define E_TEST_SAYS_BREAK     13     /* an Ok notice of two lines, with a line break in it */
#define E_TEST_SAYS_BREAK_TEXT "first line of a notice\nsecond line of it"
#define E_TEST_SAYS_LONG      11     /* an Ok notice too wide for the screen, whose reason is at its end */
#define E_TEST_SAYS_LONG_TEXT "The project file /home/someone/a-very-long-folder-name/and/another/folder/below/it/demo.prj " \
                              "could not be opened: Permission denied"
#define E_TEST_SAYS_START     12     /* a folder's start that must be asked about */
#define E_TEST_SAYS_DIALOG    14     /* a box of the dialog engine, no message box */
#define E_TEST_SAYS_DIALOG_TITLE "said by a dialog"
#define E_TEST_SAYS_BURST_COUNT      4
#define E_TEST_SAYS_BURST_MANY_COUNT 12
#define E_TEST_SAYS_HOSTILE_TEXT "\033]0;OWNED\007\033[31mred"

/** e_test_says_error - e_error(text, 0): the notice, and what it answered. */
static void e_test_says_error(void)
{
 int answer = e_error((char *)e_test_says_text, 0, WpeEditor->fb);

 wpe_ui_trace("test callback says kind=%d answer=%d", E_TEST_SAYS_ERROR, answer);
}

/** e_test_says_message - e_message(0, text): the Ok box, and what it answered. */
static void e_test_says_message(void)
{
 int answer = e_message(0, (char *)e_test_says_text, WpeEditor->f[WpeEditor->mxedt]);

 wpe_ui_trace("test callback says kind=%d answer=%d", E_TEST_SAYS_MESSAGE, answer);
}

/** e_test_says_question - e_message(1, text): a question, and its answer. */
static void e_test_says_question(void)
{
 int answer = e_message(1, (char *)e_test_says_text, WpeEditor->f[WpeEditor->mxedt]);

 wpe_ui_trace("test callback says kind=%d answer=%d", E_TEST_SAYS_QUESTION, answer);
}

/** e_test_says_serious - e_error(text, 1): it does not return. */
static void e_test_says_serious(void)
{
 wpe_ui_trace("test callback says kind=%d", E_TEST_SAYS_SERIOUS);
 e_error((char *)e_test_says_text, 1, WpeEditor->fb);
}

/**
 * e_test_says_start_asked - e_startplan_approve of a start that must be asked
 * about (a server that runs the folder's build code), and its answer.
 */
static void e_test_says_start_asked(void)
{
 static char *const argv[] = { "a-folder-server", NULL };
 E_STARTPLAN_SHOW show = { "this folder", "server", "a-folder-server", NULL };
 WpeStartPlan *plan = wpe_startplan_fixed(WPE_START_LANGUAGE_SERVER, argv[0], argv);
 const char *word = "run";

 if (!plan)
  return;
 wpe_startplan_set_file(plan, "this folder", ".");
 wpe_startplan_runs_code(plan, "It runs the folder's build scripts.");
 if (e_startplan_approve(WpeEditor->f[WpeEditor->mxedt], plan, &show) == WPE_STARTCMD_CANCEL)
  word = "cancel";
 wpe_startplan_free(plan);
 wpe_ui_trace("test callback says kind=%d answer=%s", E_TEST_SAYS_START, word);
}

/** e_test_says_dialog - A box with one button, run by the dialog engine. */
static void e_test_says_dialog(void)
{
 W_OPTSTR *o = e_init_opt_kst(WpeEditor->f[WpeEditor->mxedt]);
 int answer;

 if (!o)
  return;
 o->xa = 10;  o->ya = 5;  o->xe = 50;  o->ye = 11;
 o->name = E_TEST_SAYS_DIALOG_TITLE;
 o->crsw = AltO;
 e_add_bttstr(17, 4, -1, AltO, " Ok ", NULL, o);
 answer = e_opt_kst(o);
 freeostr(o);
 wpe_ui_trace("test callback says kind=%d answer=%d", E_TEST_SAYS_DIALOG, answer);
}

/** e_test_says_from_replay - The error said from a paint replay. */
static void e_test_says_from_replay(void *data)
{
 (void)data;
 e_test_says_error();
}

/** e_test_says_replay - Ask a paint replay that says the error. */
static void e_test_says_replay(void)
{
 wpe_paint_request(e_test_says_from_replay, NULL, "test callback says");
}

/** The words of the numbered errors of a burst and a stream. */
#define E_TEST_SAYS_NUMBERED_FMT "said burst %d"
#define E_TEST_SAYS_TEXT_MAX     64

/**
 * e_test_says_numbered - Tell the next numbered error: e_error(text, 0).
 *
 * Each one has words of its own, so the kept store does not take two for one.
 */
static void e_test_says_numbered(void)
{
 static int sequence = 0;
 char text[E_TEST_SAYS_TEXT_MAX];

 sequence++;
 WPE_FMT_SHOWN(text, E_TEST_SAYS_NUMBERED_FMT, sequence);
 e_error(text, 0, WpeEditor->fb);
}

/**
 * e_test_says_numbered_notice - Tell the next numbered notice: e_message(0, text), the Ok kind.
 *
 * It shares the numbers of e_test_says_numbered, so the two kinds of a mixed burst never repeat words.
 */
static void e_test_says_numbered_notice(void)
{
 static int sequence = 100;
 char text[E_TEST_SAYS_TEXT_MAX];

 sequence++;
 WPE_FMT_SHOWN(text, E_TEST_SAYS_NUMBERED_FMT, sequence);
 e_message(0, text, WpeEditor->f[WpeEditor->mxedt]);
}

/** e_test_says_mixed - Tell an error, a notice, an error and a notice, in one callback. */
static void e_test_says_mixed(void)
{
 int i;

 for (i = 0; i < E_TEST_SAYS_BURST_COUNT; i++) {
  if (i % 2 == 0)
   e_test_says_numbered();
  else
   e_test_says_numbered_notice();
 }
}

/** e_test_says_burst - Tell @count numbered errors in one callback. */
static void e_test_says_burst(int count)
{
 int i;

 for (i = 0; i < count; i++)
  e_test_says_numbered();
}

/**
 * e_test_says_stream_tick - Tell one more numbered error, and again at the
 * next round of the loop, until the editor ends.
 * @data: unused.
 */
static void e_test_says_stream_tick(void *data)
{
 (void)data;
 e_test_says_numbered();
 wpe_timer_add(E_TEST_SAYS_POLL_MS, 0, e_test_says_stream_tick, NULL);
}

/**
 * e_test_says_piece - Say the piece a fault names, once.
 * @kind: E_TEST_SAYS_*.
 */
static void e_test_says_piece(int kind)
{
 if (kind == E_TEST_SAYS_BURST)
  e_test_says_burst(E_TEST_SAYS_BURST_COUNT);
 else if (kind == E_TEST_SAYS_BURST_MANY)
  e_test_says_burst(E_TEST_SAYS_BURST_MANY_COUNT);
 else if (kind == E_TEST_SAYS_STREAM)
  e_test_says_stream_tick(NULL);
 else if (kind == E_TEST_SAYS_MIXED)
  e_test_says_mixed();
 else if (kind == E_TEST_SAYS_ERROR || kind == E_TEST_SAYS_HOSTILE)
  e_test_says_error();
 else if (kind == E_TEST_SAYS_MESSAGE || kind == E_TEST_SAYS_LONG || kind == E_TEST_SAYS_BREAK)
  e_test_says_message();
 else if (kind == E_TEST_SAYS_QUESTION)
  e_test_says_question();
 else if (kind == E_TEST_SAYS_SERIOUS)
  e_test_says_serious();
 else if (kind == E_TEST_SAYS_REPLAY)
  e_test_says_replay();
 else if (kind == E_TEST_SAYS_START)
  e_test_says_start_asked();
 else if (kind == E_TEST_SAYS_DIALOG)
  e_test_says_dialog();
}

static void e_test_says_poll(void *data);

/**
 * e_test_says_pick_text - The words the fault says: its own, the again row's,
 * or, for kind 6, a text with an OSC title and a colour sequence in it.
 */
static void e_test_says_pick_text(WpeTestFault fault)
{
 if (fault == WPE_TEST_FAULT_CALLBACK_SAYS_AGAIN)
  e_test_says_text = E_TEST_SAYS_AGAIN_TEXT;
 else if (wpe_test_fault_count(fault) == E_TEST_SAYS_HOSTILE)
  e_test_says_text = E_TEST_SAYS_HOSTILE_TEXT;
 else if (wpe_test_fault_count(fault) == E_TEST_SAYS_LONG)
  e_test_says_text = E_TEST_SAYS_LONG_TEXT;
 else if (wpe_test_fault_count(fault) == E_TEST_SAYS_BREAK)
  e_test_says_text = E_TEST_SAYS_BREAK_TEXT;
 else
  e_test_says_text = E_TEST_SAYS_TEXT;
}

/** e_test_says_arm - Look again after a short poll of the loop. */
static void e_test_says_arm(WpeTestFault fault)
{
 wpe_timer_add(E_TEST_SAYS_POLL_MS, 0, e_test_says_poll,
               (void *)(long)fault);
}

/**
 * e_test_says_poll - The seam's timer: say the piece when the screen has the
 * slots the fault's @k names, else look again.
 * @data: the fault.
 */
static void e_test_says_poll(void *data)
{
 WpeTestFault fault = (WpeTestFault)(long)data;
 int slots = wpe_test_fault_entry(fault) - 1;

 if (wpe_test_slots_owned() != slots)
 {
  e_test_says_arm(fault);
  return;
 }
 e_test_says_pick_text(fault);
 e_test_says_piece(wpe_test_fault_count(fault));
}

/** e_test_says_start - The test lifted the hold: the first fault begins, in
    the callback that saw the fifo written. */
static void e_test_says_start(void)
{
 e_test_says_poll((void *)(long)WPE_TEST_FAULT_CALLBACK_SAYS);
}

/** e_test_says_ready - Arm the seam's faults. */
static void e_test_says_ready(void)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_CALLBACK_SAYS) != 0 &&
     !wpe_paint_hold_watch(E_TEST_SAYS_HOLD, e_test_says_start))
  e_test_says_arm(WPE_TEST_FAULT_CALLBACK_SAYS);
 if (wpe_test_fault_count(WPE_TEST_FAULT_CALLBACK_SAYS_AGAIN) != 0)
  e_test_says_arm(WPE_TEST_FAULT_CALLBACK_SAYS_AGAIN);
}

/**
 * e_paint_desk_ready - Tell the screen's owner how to see the editor's
 * desk, and the window kind's owner how a refusal is said.  Called once,
 * before anything is drawn.
 */
void e_paint_desk_ready(void)
{
 static const WpePaintDesk desk = {
  e_paint_text_on_top, e_paint_read_key, e_paint_box_opens, e_paint_say_lost,
  e_paint_take_key, e_paint_top_count, e_paint_settle_and_drop,
  e_paint_paste_streaming, e_paint_question_begins, e_paint_question_ends,
  e_paint_handed_key, e_paint_take_resize, e_paint_flush,
  e_paint_read_window_key, e_paint_settle_typed, e_paint_typed_take,
  e_paint_paste_back, e_paint_say_keys_lost, e_fold_box_key,
  e_paint_show_notice, e_paint_top_window, e_paint_layout_serial,
  e_paint_typed_look, e_paint_key_to_window, e_paint_wait_input,
  e_paint_key_hold, e_paint_is_quit_key, e_paint_half_key_ms,
  e_paint_box_row_off, e_paint_box_row_back, e_bottom_row_box_gone,
  e_paint_row_words, e_row_click_rests
 };

 wpe_paint_desk_set(&desk);
 wpe_write_work_begin = e_write_work_begin;
 wpe_write_work_end = e_write_work_end;
 wpe_write_work_stop = e_write_work_stop;
 wpe_write_work_step = e_work_step;
 if (wpe_test_fault_count(WPE_TEST_FAULT_DESK_WORK) != 0)
  wpe_paint_hold_watch(E_TEST_DESK_HOLD, e_paint_test_desk_work);
 e_test_says_ready();
 /* One voice for every refusal of a command that needs text, so a prefix
    letter, a function key and a menu row all say it the same way and only
    once for the key the user pressed. */
 e_window_refusal_voice_set(wpe_closed_say_needs_text);
 e_window_end_install();
}

/* The bytes Enter and Tab add to a window, as far as a size limit counts
   them: the line break is one byte, and Tab is counted as one character. */
#define E_LINE_BREAK_BYTES 1
#define E_TAB_KEY_BYTES    1
/**
 * e_key_text_bytes - The bytes character key @c puts into a buffer.
 *
 * A character past ASCII goes in as its UTF-8 bytes, so a size limit is
 * checked against the whole character and never splits one.
 */
static int e_key_text_bytes(int c)
{
 unsigned char u8[E_UTF8_CHAR_MAX];

 if (c < 0x80)
  return(1);
 return(e_codepoint_to_utf8(c, u8));
}

/**
 * e_window_full - Would @n more bytes take window @f past its size limit?
 *
 * Only the assistant's composer has one (a request is at most so many
 * bytes); there the key is refused and the status row says so, instead of
 * the text growing past what will be sent.  Every other window takes it.
 */
static int e_window_full(FENSTER *f, int n)
{
#ifdef WPE_AI
 return(e_ai_window_full(f, n));
#else
 return(0);
#endif
}

/**
 * e_key_is_vertical_move - Does key @c only change the row, keeping the
 * column the user last chose?
 *
 * Up, Down, Page Up and Page Down (with or without Shift) land on the
 * remembered screen column, so a trip through a short row and back ends
 * where it started.  Every other key makes the column it lands on the one
 * to remember.  The key table says which keys they are, so Ctrl-P and Ctrl-N of
 * the Borland keys are among them; in Alt-J's mode those are characters of the text.
 * @f: the window the key went to.
 */
static int e_key_is_vertical_move(FENSTER *f, int c)
{
 if (c >= 0 && c < ' ' && f->ins > 1 && f->ins != WPE_INS_READONLY)
  return(0);
 switch (wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_CURSOR))
 {
  case WPE_ACT_CURSOR_UP:
  case WPE_ACT_CURSOR_DOWN:
  case WPE_ACT_PAGE_UP:
  case WPE_ACT_PAGE_DOWN:
   return(1);
  default:
   return(0);
 }
}

/**
 * e_backspace_empty_row - Backspace on an empty row: the row goes and the
 * cursor stands at the end of the row above, on the last character of it
 * when that row goes on without a line break.
 *
 * The row and the cursor move are one change of the rows, so Ctrl-U brings
 * the row back with the cursor where it stood, and Ctrl-R takes it away
 * again with the cursor at the end of the row above, where the key left it.
 * When memory cannot keep the record the row stays and the status row says so.
 */
static void e_backspace_empty_row(BUFFER *b, SCHIRM *s)
{
 /* The deletion already moved the cursor off a deleted last row, so the
    row above is named, not stepped to. */
 int row_above = b->b.y - 1;

 if (e_char_change_open(b, b->b.y, 0, 0, 0, 'r') != E_BUFFER_OK)
  return;
 e_del_line(b->b.y, b, s);
 if (row_above < 0)
  row_above = 0;
 e_buffer_cursor_set(b, row_above, wpe_row_len(b, row_above));
 if (wpe_row_byte(b, row_above, wpe_row_len(b, row_above)) == '\0')
  e_buffer_cursor_step(b, -1);
 e_buffer_change_cursor_after(b);
 e_buffer_change_end(b);
}

/**
 * e_backspace_in_row - Backspace inside a row: the whole character before
 * the cursor goes, however many bytes it has.
 */
static void e_backspace_in_row(FENSTER *f, BUFFER *b, SCHIRM *s)
{
 POINT at_key = b->b;
 int old_x = b->b.x;

 e_buffer_cursor_step(b, -1);
 if (e_window_auto_indents(f))
  e_backspace_a_ind(b, s, at_key);
 else
  e_del_nchar(b, s, b->b.x, b->b.y, old_x - b->b.x);
}

/**
 * e_backspace_at_row_start - Backspace at the start of a row: the line
 * break before it goes and the rows join; below a row that goes on without
 * a break, the last character of that row goes, whole.
 */
static void e_backspace_at_row_start(FENSTER *f, BUFFER *b, SCHIRM *s)
{
 POINT at_key = b->b;
 int row = b->b.y - 1;

 e_buffer_cursor_set(b, row, wpe_row_len(b, row));
 if (wpe_row_byte(b, row, wpe_row_len(b, row)) == '\0')
  e_buffer_cursor_step(b, -1);
 if (e_window_auto_indents(f))
  e_backspace_a_ind(b, s, at_key);
 else
  e_del_nchar(b, s, b->b.x, b->b.y, e_char_bytes_at(b, b->b.x, b->b.y));
}

#if  MOUSE
/**
 * e_key_is_mouse - Did the reader report a mouse event instead of a key?
 * @c: what the reader returned.
 *
 * A click comes back as a negative code and is then turned into the key it
 * stands for; a click on the bottom row past the last hint stands for Esc.
 * The owner of the key is told which of the two arrived, so its trace names a
 * click as the click it was and not as a key the user pressed.
 * Return: non-zero for a mouse event.
 */
static int e_key_is_mouse(int c)
{
 return(c < 0);
}
#endif

/**
 * e_key_other_job - Run a key's navigation or pane job before asking about
 * changing text, so Help and the programming panes keep working when their
 * windows are read-only.
 * @f: the window that received the key; @c: the key.
 * Return: 1 when the key's other job owns it.
 */
static int e_key_other_job(FENSTER *f, int c)
{
 if (wpe_window_read_only(f) && f->dtmd == DTMD_HELP)
 {
  if (c == WPE_DC)
  {
   e_help_last(f);
   return(1);
  }
  if (c == WPE_CR)
  {
   e_help_ret(f);
   return(1);
  }
 }
#ifdef PROG
 if (WpeIsProg() && (c == WPE_CR || c == ENTF ||
     e_key_is_delete_char_letter(c, f->ed->edopt)))
  return(e_d_pane_takes_key(f, c));
#endif
 return(0);
}

/**
 * e_key_inserts_text - Does this key put a character into the window's text?
 * @f: the window whose typing mode decides; @c: the key.
 *
 * What the user gets: a letter he types is inserted as that letter, whatever
 * its number; an editor key never is.  Tab inserts in a window that takes
 * tabs, and a control key inserts as itself while the window is in the raw
 * insertion mode (Ctrl-P).
 * Return: non-zero when the edit loop inserts @c.
 */
static int e_key_inserts_text(FENSTER *f, int c)
{
 if (wpe_code_is_text(c))
  return 1;
 if (c == WPE_TAB && !(f->flg & 1))
  return 1;
 if (f->ins > 1 && f->ins != WPE_INS_READONLY)
  return wpe_code_is_control(c);
 return 0;
}

/**
 * e_key_edits_text - Recognize typing and the raw insertion and deletion keys,
 * so a closed window gives the user one explanation before any edit is tried.
 * @c: the key; @f: the window whose typing mode decides whether controls insert.
 * Return: 1 when the key would change text in a writable window.
 */
static int e_key_edits_text(int c, FENSTER *f)
{
 int inserts_text = e_key_inserts_text(f, c);

 return(inserts_text || c == WPE_DC || c == ENTF || c == WPE_CR ||
   c == WPE_TAB || e_key_is_delete_char_letter(c, f->ed->edopt));
}

/**
 * e_cursor_to_text - Give the text on top its cursor back.
 *
 * What the user gets: after a window of another kind, the File Manager or a
 * list, has closed, the cursor stands in the text at once and not only at the
 * next key.
 */
static void e_cursor_to_text(ECNT *e)
{
 FENSTER *f = e->f[e->mxedt];

 fk_cursor(1);
 if (e->mxedt >= 1 && e_window_is_text(f))
 {
  e_cursor(f, 1);
  e_refresh();
 }
}

/** e_key_backspace - Backspace in the text of @f: the selection, or what stands before the cursor, goes. */
static void e_key_backspace(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

 if (e_selection_active(f))
  e_selection_delete(f);
 else if (b->b.y == 0 && b->b.x == 0)
  return;
 else if (wpe_row_len(b, b->b.y) == 0)
  e_backspace_empty_row(b, s);
 else if (b->b.x > 0)
  e_backspace_in_row(f, b, s);
 else
  e_backspace_at_row_start(f, b, s);
 e_schirm(f, 1);
}

/* What e_key_write made of a key. */
#define E_KEY_NO_TEXT  0      /* it changes no text: a move or a command */
#define E_KEY_WROTE    1
#define E_KEY_FULL     2      /* the window takes no more, and said so */

/**
 * e_key_write - A key that changes the text of window @f does it.
 * @e, @f: the desk and the window in front; @c: the key.
 *
 * What the user gets: a typed character is inserted as that character, and
 * Backspace, Delete, Enter and Tab do the same wherever the key was read, in
 * the editor's own loop or under a question that waits beside his file.
 * Return: E_KEY_*.
 */
static int e_key_write(ECNT *e, FENSTER *f, int c)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

 if (e_key_inserts_text(f, c))
 {
  if (e_window_full(f, e_key_text_bytes(c))) return E_KEY_FULL;
  e_key_put_text(f, b, s, c);
  e_key_paint(e, f);
 }
 else if (c == WPE_DC)
  e_key_backspace(f);
 else if (c == ENTF || e_key_is_delete_char_letter(c, e->edopt))
 {
  if (e_delete_key(f, b, s))
   e_schirm(f, 1);
 }
 else if (c == WPE_CR)
 {
  if (e_window_full(f, E_LINE_BREAK_BYTES)) return E_KEY_FULL;
  if (e_selection_active(f))
   e_selection_break(f);
  else
   e_car_ret(b, s);
  e_key_paint(e, f);
 }
 else if (c == WPE_TAB)
 {
  if (e_window_full(f, E_TAB_KEY_BYTES)) return E_KEY_FULL;
  if (e_selection_tab(f))
   ;
  else if (e_paste_text_streams())
   e_ins_nchar(b, s, (unsigned char *)"\t", b->b.x, b->b.y, 1);   /* pasted text goes in as it is */
  else
   e_tab_a_ind(b, s);
  e_key_paint(e, f);
 }
 else
  return E_KEY_NO_TEXT;
 return E_KEY_WROTE;
}

/** e_paste_between_keys - The key before this one is done with its step; no paste streams: the next is a new step. */
static void e_paste_between_keys(void)
{
 e_paste_step_close();
 if (e_paste_text_streams() || e_t_paste_decoding())
  return;
 e_paste_join_off();
 e_paste_token_buffer = NULL;
}

/**
 * e_text_key - One key that writes or moves in the text of @f, whole: what the editor's loop does with it.
 *
 * It is called while a question waits, so a key that is anything else (a mode, a link of the Help viewer, a
 * watch) has no way through here.
 */
static void e_text_key(ECNT *e, FENSTER *f, int c)
{
 BUFFER *b = e_window_text(f);
 EAutoIndentStep step;
 int did = E_KEY_WROTE, redraw;

 step.b = step.keyed = NULL;
 e_paste_between_keys();
 if (e_paste_byte_is_control(c))
 {
  e_auto_indent_key_begin(f, &step);
  e_paste_put_control(e, f, (unsigned char)c);
 }
 else
 {
  c = e_fold_key(c, f);
  if (e_key_edits_text(c, f) && wpe_window_refuses_edit(f))
   return;
  e_auto_indent_key_begin(f, &step);
  if (e_key_edits_text(c, f))
   e_paste_step_open(e, f);
  did = e_key_write(e, f, c);
  if (did == E_KEY_NO_TEXT)
   (void)e_cursor_move_key(f, c);
 }
 if (did == E_KEY_FULL)
 {
  e_auto_indent_key_close(e, &step);
  return;
 }
 redraw = e_key_leaves(e, b, &step);
 e_buffer_mark_from(b, E_BUFFER_MARK_ANCHOR, E_BUFFER_POS_CURSOR);
 e_key_cursor(e, f, b, c, redraw);
}

/* The window that took text under a question: its language server is told when the loop goes on. */
static FENSTER *e_text_untold;

/** e_text_tell_server - Tell the language server of the text that came while a question waited. */
static void e_text_tell_server(ECNT *e)
{
#ifdef DEBUGGER
 extern void e_lsp_after_bulk_edit(FENSTER *f);  /* in we_debug.c */
 FENSTER *f = e_text_untold;

 e_text_untold = NULL;
 if (f && e_window_is_open(e, f))
  e_lsp_after_bulk_edit(f);
#else
 (void)e;
 e_text_untold = NULL;
#endif
}

/**
 * e_text_keys_write - A question waits and he goes on typing in his file: write what the store kept for it.
 * @f: the file's window, in front; @writes: does a key write or move in a text?
 *
 * What the user gets: he sees each letter as he types it, as with no question
 * there.  The keys come from the store of kept keys, so those he typed before
 * the question was drawn go in first, and a paste is a paste.
 */
void e_text_keys_write(FENSTER *f, int (*writes)(int))
{
 ECNT *e = f->ed;
 WpeTypedKey k;
 int n = 0;

 if (e_window_top(e) != f)
  return;
 while (wpe_paint_question_text_next(f, writes, &k))
 {
  n++;
  if (k.paste_end)
  {
   (void)e_key_paste_back(WPE_PASTE_BACK_END);
   continue;
  }
  e_key_paste_back(k.pasted ? WPE_PASTE_BACK_PASTED : WPE_PASTE_BACK_TYPED);
  e_text_key(e, f, k.key);
 }
 e_paste_pace_paint();
 if (n == 0)
  return;
 e_key_paste_back(WPE_PASTE_BACK_DECODER);
 e_text_untold = f;
 e_refresh();
}

/**
 * e_text_command_done - A click or a paste worked in the text of @f while a question waits: show where it left him.
 *
 * @wrote: the text is another one now.
 *
 * What the user gets: the rule and the bottom row name the new place at once,
 * and the language server hears of a new text when the question is over.
 */
void e_text_command_done(FENSTER *f, int wrote)
{
 if (wrote)
  e_text_untold = f;
 e_key_row_paint(f);
 e_refresh();
}

/*   keyboard output routine */
int e_eingabe(ECNT *e)
{
 BUFFER *b = e_window_text(e->f[e->mxedt]);
 SCHIRM *s = e_window_screen(e->f[e->mxedt]);
 FENSTER *f = e->f[e->mxedt];
 int ret, c = 0;
 int by_click = 0;      /* this Esc is a click on the bottom row, not the key */
 FENSTER *keyed = NULL; /* the window the key being handled was read for */
 int pasted_byte = -1; /* the control byte of a paste this key is, else -1 */
 EAutoIndentStep indent_step;
 int redraw;

 indent_step.b = indent_step.keyed = NULL;
 e_cursor_to_text(e);
 while (c != WPE_ESC || pasted_byte >= 0)   /* an Esc of a paste is text, it ends nothing */
 {
  pasted_byte = -1;       /* set where the key read is a control byte of a paste */
  by_click = 0;           /* noted afresh where the reader reports a click */
  e_auto_indent_key_close(e, &indent_step);   /* the last key never reached its end */
  /* What came behind a box (a reply, a build's end, a stop, an answer,
     program output) is shown before the next key is read, as is the work a
     callback deferred to this point (a list or menu that reads keys, run
     between two keys and never inside the callback), and before the
     entry check below asks which window the user sees.  Showing it can close
     the last window or put another one on top: a build that ended behind a
     box gives the keys back to the window the user was in, and that window
     can be the project list.  The screen's owner runs it only while a text
     window is on top and no box owns the screen, so an empty desk or a list
     in front leaves the loop where it was. */
  e_paste_pace_paint();           /* a paste's text, shown as it comes */
  e_paste_between_keys();
  e_text_tell_server(e);
  wpe_paint_turn();
  wpe_test_deaf_wait();           /* test seam: a loop that never polls the end request */
  if (e->mxedt >= 1)
   f = e->f[e->mxedt];            /* the window on top now is the one asked about */
  /* One check, asked of the window that is on top now, covers both the
     window the replay left there and the one the last key left there, so the
     lines below never read a list's rows as a file's text. */
  if (e->mxedt < 1) c = WpeHandleMainmenu(-1, f);
  else if (!e_window_is_text(f))
  {
   /* The window on top holds no text, so this is not the loop for it: the
      dispatcher enters the one that belongs to the window the user sees. */
   e_auto_indent_key_close(e, &indent_step);
   return(0);
  }
  else
  {
   if (f->save > f->ed->maxchg) e_autosave(f);
   e_buffer_depth_check(e_window_text(f));
   e_buffer_marks_inside(e_window_text(f));   /* no mark or Shift anchor past a row's end */
   e_find_resume_check(e_window_text(f));   /* a cursor that left a search hit no longer goes on from it */
   wpe_closed_key_wait();         /* a refusal said while waiting always says */
   c = e_key_wait();
   /* A build that ended while the editor waited for this key may have put
      another window on top.  The display says so with a code of its own and
      no physical key was consumed, so the loop simply goes round: its entry
      check is then asked of the window the user now sees. */
   if (c == WPE_TOP_CHANGED)
   {
    if (e->mxedt >= 1)
     f = e->f[e->mxedt];
    continue;
   }
   if (e_paste_byte_is_control(c))
    pasted_byte = c;
   c = e_fold_key(c, e->f[e->mxedt]);
   f = e->f[e->mxedt];
   keyed = f;
   b = e_window_text(f);
   s = e_window_screen(f);
   /* The next refusal may say its line again; the rest of a paste that was
      refused keeps the line said for it on the row. */
   if (!wpe_closed_key_read())
    e_status_key_pressed(f);      /* a line kept until a key has been read */
#if  MOUSE
   /* A click is turned into the key it stands for; the owner of that key is
      told this Esc arrived as a click on the bottom row, not as the key. */
   by_click = e_key_is_mouse(c);
   if (by_click) c = e_edt_mouse(c, f);
#endif
   e_auto_indent_key_begin(f, &indent_step);
  }
  if (pasted_byte >= 0)
  {
   e_paste_put_control(e, f, (unsigned char)pasted_byte);   /* pasted text is never a command */
   goto weiter;
  }
#ifdef WPE_AI
  if (e_ai_first_look(f, c, e_paint_paste_streaming())) continue;   /* a flash goes; the yes to an assistant that is off */
#endif
  /* A new size is the display's notice and not a key: the loop goes round and
     lays the desk out again. */
  if (c == WPE_RESIZE)
   continue;
  if (c == WPE_SCROLL_UP || c == WPE_SCROLL_DOWN)
  {
   int delta = (c == WPE_SCROLL_UP) ? -WPE_WHEEL_LINES : WPE_WHEEL_LINES;
#ifdef WPE_AI
   /* The armed chat pane browses its transcript through its own scroller, so
      the wheel locks the view exactly as PgUp and the arrows do; any other
      window scrolls as before. */
   if (e_ai_chat_wheel(f, c))
    continue;
#endif
   s->c.y += delta;
   if (s->c.y < 0) s->c.y = 0;
   if (s->c.y > b->mxlines - 1) s->c.y = b->mxlines - 1;
   e_schirm(f, 0);
   e_cursor_pos_only(f);
   e_refresh();
   continue;
  }
  if (e_program_input(&c, f))
   continue;
#ifdef DEBUGGER
  {
   extern void e_lsp_on_edit(FENSTER *f, int c);  /* in we_debug.c */
   e_lsp_on_edit(f, c);          /* live LSP diagnostics + didChange */
  }
#endif
  /* One key ends one running activity: the build, a debugger that starts, a
     language server's answer, the assistant's task or its turn, the chat
     pane.  The owner of that key (we_cancel.c) holds the order they are
     reached in and the promises each of them makes.  A key it takes never
     reaches the text below and never leaves this loop. */
  if (e_cancel_key(f, c, by_click))
  {
   c = 0;
   continue;
  }
#ifdef WPE_AI
  /* When the AI chat pane is focused, its input row eats the editing keys;
     everything else -- mouse (already handled above), window switching,
     function keys -- falls through to normal editing, so the pane behaves as
     an ordinary window.  Esc is the owner's claim above, not this handler's. */
  if (e_ai_chat_key(f, c)) continue;
#endif
  if (e_key_other_job(f, c)) goto weiter;
  if (e_key_edits_text(c, f) && wpe_window_refuses_edit(f)) continue;
  if (e_key_edits_text(c, f))
   e_paste_step_open(e, f);
  ret = e_key_write(e, f, c);
  if (ret == E_KEY_FULL) continue;
  if (ret == E_KEY_NO_TEXT)
  {
   ret = e_tst_cur(c, e); /*up/down arrows go this way*/
   if (ret != 0) ret = e_tst_fkt(c, e);
  }
weiter:
  /* The key ended the window it was read for (its own close key): this loop
     was entered for that window and has nothing left to run.  It hands the
     keys back to whoever entered it, the editor's main loop, which then
     dispatches on the window the user sees, or the composer's run, which
     takes the close as a cancel. */
  if (keyed != NULL && !e_window_is_open(e, keyed))
  {
   e_auto_indent_key_close(e, &indent_step);
   return(0);
  }
  f = e->f[e->mxedt];
  if (e->mxedt > 0 && DTMD_ISTEXT(f->dtmd))
  {
   b = e_window_text(f);
   s = e_window_screen(f);
   redraw = e_key_leaves(e, b, &indent_step);
   e_buffer_mark_from(b, E_BUFFER_MARK_ANCHOR, E_BUFFER_POS_CURSOR);
   e_key_cursor(e, f, b, c, redraw);
  }
 }
 e_auto_indent_key_close(e, &indent_step);
 return(c);
}

/**
 * e_at_end_of_text - Is the cursor at the end of the last line?
 * @b: the buffer.
 *
 * Nothing stands to the right of it, so a key that works on what follows
 * the cursor (Ctrl-T, Ctrl-Right) has nothing to work on there, as in the
 * Borland editors.
 */
static int e_at_end_of_text(BUFFER *b)
{
 return(b->b.y >= b->mxlines - 1 && b->b.x >= wpe_row_len(b, b->b.y));
}

static void e_cursor_off_wrap(BUFFER *b);
static void e_cursor_word_right(BUFFER *b);
static void e_delete_from_cursor(BUFFER *b, SCHIRM *s, POINT end, const POINT *was, const char *what);

/**
 * e_behind_line_break - Where @p, the end of the text of a line, is with the
 * line break taken along: the start of the next line; on the last line of the
 * text one byte behind its text.  Any other place stays as it is.
 */
static POINT e_behind_line_break(BUFFER *b, POINT p)
{
 if (p.x < wpe_row_len(b, p.y) || !wpe_row_ends_line(b, p.y))
  return(p);
 if (!wpe_row_has(b, p.y + 1))
 {
  p.x++;
  return(p);
 }
 p.y++;
 p.x = 0;
 return(p);
}

/**
 * e_delete_word_right - Ctrl-T: delete from the cursor to the start of the
 * next word, with the line break behind the last word of a line; at the end of
 * a line, the line break, which joins the next line to it.
 * @b, @s: the buffer and its screen.
 *
 * At the end of the text there is neither, and nothing is deleted: the last
 * line keeps its line break and the cursor stays where it is.  In a wrapped
 * line the next word is the one Ctrl-Right goes to, on whichever row it is.
 */
static void e_delete_word_right(BUFFER *b, SCHIRM *s)
{
 POINT was = b->b, begin, end;

 if (e_at_end_of_text(b))
  return;
 e_cursor_off_wrap(b);
 begin = b->b;
 if (begin.x >= wpe_row_len(b, begin.y))
 {
  e_del_nchar(b, s, begin.x, begin.y, 1);
  return;
 }
 if (!wpe_row_is_continuation(b, begin.y + 1))
 {
  e_del_nchar(b, s, begin.x, begin.y,
              e_su_lblk(begin.x, (char *)wpe_row_bytes(b, begin.y, NULL)) - begin.x);
  return;
 }
 e_cursor_word_right(b);
 end = e_behind_line_break(b, b->b);
 e_buffer_cursor_set(b, begin.y, begin.x);
 e_delete_from_cursor(b, s, end, &was, "the deletion of the word");
}

/**
 * e_delete_to_end_of_line - Ctrl-Z, Ctrl-O Y and Ctrl-K Ctrl-K: delete from the
 * cursor to the end of its line, on whichever row of the window that is.
 * @b, @s: the buffer and its screen.
 *
 * The line break stays.  At the end of a line there is nothing to delete, and
 * nothing happens: no Undo step is kept, so the next Ctrl-U takes back the
 * change before it, as in the Borland editors.
 */
static void e_delete_to_end_of_line(BUFFER *b, SCHIRM *s)
{
 POINT was = b->b, end;

 e_cursor_off_wrap(b);
 end.y = wpe_line_last_row(b, b->b.y);
 end.x = wpe_row_len(b, end.y);
 e_delete_from_cursor(b, s, end, &was, "the deletion of the line's end");
}

/**
 * e_cursor_up - Up: one row up, on the column the user last chose; on the
 * first row the cursor stays on that row and lands on the column.
 */
static void e_cursor_up(BUFFER *b)
{
 int y = b->b.y;

 if (y > 0)
  y--;
 e_buffer_cursor_set_col(b, y, b->clsv);
}

/**
 * e_cursor_down - Down: one row down, on the column the user last chose.
 */
static void e_cursor_down(BUFFER *b)
{
 int y = b->b.y;

 if (y < b->mxlines - 1)
  y++;
 e_buffer_cursor_set_col(b, y, b->clsv);
}

/**
 * e_cursor_off_wrap - Put a cursor at the end of a row that goes on in the
 * row below at the start of that row: the two are one place of the text.
 *
 * What the user gets: each press of Right goes over one character and each
 * press of Shift-Right selects one, wherever the window wraps the line and
 * also from the end of a row, where End puts the cursor.
 */
static void e_cursor_off_wrap(BUFFER *b)
{
 while (b->b.x >= wpe_row_len(b, b->b.y) && wpe_row_is_continuation(b, b->b.y + 1))
  e_buffer_cursor_set(b, b->b.y + 1, 0);
}

/**
 * e_delete_key - Delete: the selection goes, or the character behind the cursor.
 *
 * What the user gets: a line that wraps is one line, so at the end of one of its
 * rows, where End and a letter typed beside the wrap leave the cursor, the first
 * letter of the next row goes.  At the end of the text nothing does.
 * Return: 1 when the window has to be drawn, else 0.
 */
static int e_delete_key(FENSTER *f, BUFFER *b, SCHIRM *s)
{
 if (e_selection_active(f))
 {
  e_selection_delete(f);
  return(1);
 }
 e_cursor_off_wrap(b);
 if (wpe_row_byte(b, b->b.y, b->b.x) == '\0' ||
     (b->b.y >= b->mxlines - 1 && wpe_row_byte(b, b->b.y, b->b.x) == WPE_WR))
  return(0);
 e_del_nchar(b, s, b->b.x, b->b.y, e_char_bytes_at(b, b->b.x, b->b.y));
 return(1);
}

/**
 * e_cursor_left - Left: one character left, also over a wrap; at the start of
 * a line, the end of the line above.
 */
static void e_cursor_left(BUFFER *b)
{
 while (b->b.x == 0 && wpe_row_is_continuation(b, b->b.y))
  e_buffer_cursor_set(b, b->b.y - 1, wpe_row_len(b, b->b.y - 1));
 if (b->b.x > 0)
  e_buffer_cursor_step(b, -1);
 else if (b->b.y > 0)
  e_buffer_cursor_set(b, b->b.y - 1, wpe_row_len(b, b->b.y - 1));
}

/**
 * e_cursor_right - Right: one character right, also over a wrap; at the end of
 * a line, the start of the line below.
 */
static void e_cursor_right(BUFFER *b)
{
 e_cursor_off_wrap(b);
 if (b->b.x < wpe_row_len(b, b->b.y))
 {
  e_buffer_cursor_step(b, 1);
  e_cursor_off_wrap(b);
 }
 else if (b->b.y < b->mxlines - 1)
  e_buffer_cursor_set(b, b->b.y + 1, 0);
}

/**
 * e_line_text - A copy of the line @at stands on, whatever rows it wraps over.
 * @first: receives the row the line starts on; @off: the byte of the line @at
 * is; @len: the line's bytes.
 * Return: the text, zero-terminated, for the caller to FREE; NULL without memory.
 */
static unsigned char *e_line_text(BUFFER *b, const POINT *at, int *first, int *off, int *len)
{
 unsigned char *text;
 int y, n = 0;

 *first = e_buffer_line_place(b, at, off);
 *len = e_lines_len_at(b, *first);
 text = MALLOC((size_t)*len + 1);
 if (text == NULL)
  return(NULL);
 for (y = *first; n < *len; y++)
 {
  (void)wpe_row_copy(b, y, 0, text + n, wpe_row_len(b, y));
  n += wpe_row_len(b, y);
 }
 text[*len] = '\0';
 return(text);
}

/**
 * e_cursor_find_word - Move the cursor inside its line to where @find says.
 * @find: e_su_lblk or e_su_rblk, which read a text and a byte of it.
 * @first: the row the line starts on; @off: the cursor's byte of the line.
 *
 * The word is looked for in the whole line and not in a row of it, so the word
 * keys stop at the same places however wide the window is.  Without memory for
 * the line the cursor stays.
 */
static void e_cursor_find_word(BUFFER *b, int (*find)(int, char *), int first, int off)
{
 POINT start;
 int len, at;
 char *text;

 start.y = first;
 start.x = 0;
 text = (char *)e_line_text(b, &start, &first, &at, &len);
 if (text == NULL)
  return;
 e_buffer_cursor_from_offset(b, first, find(off, text));
 FREE(text);
 e_cursor_off_wrap(b);
}

/**
 * e_cursor_word_left - Ctrl-Left: to the start of the word the cursor is in,
 * or of the word before it when it stands at a start; at the start of a line,
 * the end of the line above.
 */
static void e_cursor_word_left(BUFFER *b)
{
 POINT at = b->b;
 int off, first = e_buffer_line_place(b, &at, &off);

 if (off > 0)
  e_cursor_find_word(b, e_su_rblk, first, off);
 else if (first > 0)
  e_buffer_cursor_set(b, first - 1, wpe_row_len(b, first - 1));
}

/**
 * e_cursor_word_right - Ctrl-Right: to the start of the next word of the line,
 * or its end; at the end of a line, the start of the line below.
 */
static void e_cursor_word_right(BUFFER *b)
{
 POINT at = b->b;
 int off, first = e_buffer_line_place(b, &at, &off), last = wpe_line_last_row(b, first);

 if (off < e_lines_len_at(b, first))
  e_cursor_find_word(b, e_su_lblk, first, off);
 else if (last < b->mxlines - 1)
  e_buffer_cursor_set(b, last + 1, 0);
}

/**
 * e_cursor_screen_bottom_end - Ctrl-End: the end of the last row the window
 * shows, or of the last row of the text when it is all on the screen.
 */
static void e_cursor_screen_bottom_end(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 int y = b->mxlines - 1;

 if (LINE_NUM_ON_SCREEN_BOTTOM < b->mxlines)
  y = LINE_NUM_ON_SCREEN_BOTTOM - 1;
 e_buffer_cursor_set(b, y, wpe_row_len(b, y));
}

/**
 * e_delete_line_key - Ctrl-Y: the cursor's line goes, all the rows it stands
 * on, and the cursor stands on the column the user last chose, on the line
 * that came up under it (the line above, when the last line went).
 *
 * One Ctrl-U puts the cursor back where it was in the line, one Ctrl-R where
 * the key left it.  Without memory for the record nothing goes and the cursor
 * stays.
 */
static void e_delete_line_key(BUFFER *b)
{
 POINT before = b->b, after;
 int first = wpe_line_first_row(b, b->b.y);
 int rows = wpe_line_last_row(b, b->b.y) - first + 1;

 e_buffer_step_begin(b);
 if (e_buffer_delete_lines(b, first, rows, E_BUFFER_STEP_NEW) == E_BUFFER_NOMEM)
 {
  e_buffer_step_end(b);
  wpe_buffer_say_nomem(b, "the line deletion");
  return;
 }
 if (first >= b->mxlines)
  first = wpe_line_first_row(b, b->mxlines - 1);
 e_buffer_cursor_set_col(b, first, b->clsv);
 after = b->b;
 e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before, &after);
 e_buffer_step_end(b);
}

/** e_same_place - Do @p and @q name one place of the text?  The end of a wrapped row
    is the start of the next. */
static int e_same_place(const BUFFER *b, const POINT *p, const POINT *q)
{
 int row, p_off, q_off;

 if (p->y == q->y && p->x == q->x)
  return(1);
 if (!wpe_row_has(b, p->y) || !wpe_row_has(b, q->y))
  return(0);
 row = e_buffer_line_place(b, p, &p_off);
 return(row == e_buffer_line_place(b, q, &q_off) && p_off == q_off);
}

/**
 * e_shift_extend_block - After a Shift key moved the cursor, the block runs
 * from the end that stays to the cursor.
 *
 * The end that stays is the one the user did not move: the block's other end
 * when the key started from one end of a block, the anchor (where the cursor
 * was when the key came) otherwise.  Both ends land on characters, whole.
 * An end of the block at a wrap is where the cursor is, whichever of the two
 * rows names it.
 */
static void e_shift_extend_block(BUFFER *b, SCHIRM *s)
{
 const POINT key = s->ks, begin = s->mark_begin, end = s->mark_end;
 int fixed, block_is_set = !e_same_place(b, &begin, &end);

 if (block_is_set && e_same_place(b, &key, &begin))
  fixed = E_BUFFER_MARK_END;
 else if (block_is_set && e_same_place(b, &key, &end))
  fixed = E_BUFFER_MARK_BEGIN;
 else
  fixed = E_BUFFER_MARK_ANCHOR;
 e_buffer_block_between(b, fixed, E_BUFFER_POS_CURSOR);
}

/**
 * e_key_is_delete_char_letter - Is @c the control letter that deletes the
 * character at the cursor (Ctrl-D, in the Borland style)?
 *
 * In the Modern style Ctrl-D selects the word, so the key loop asks the table
 * instead of reading the byte itself.
 */
static int e_key_is_delete_char_letter(int c, int edopt)
{
 return(wpe_binding_action(c, wpe_binding_style(edopt), WPE_CTX_CURSOR) == WPE_ACT_DELETE_CHAR);
}

static void e_delete_word_left(BUFFER *b, SCHIRM *s);

/**
 * e_cursor_letter_deletes - Run the delete a control letter stands for.
 * @f: the window; @action: what the table says the letter does.
 *
 * Ctrl-T (to the next word), Ctrl-Z (to the end of the row) and Ctrl-Y (the
 * line) in the Borland style; Ctrl-Delete (the next word), Ctrl-Backspace and
 * Alt-Backspace (the word before the cursor) and Ctrl-Shift-K (the line) in
 * the Modern style.  Nothing in a window whose text the user may not change.
 * Return: 1 when @action was one of these, so the key is used.
 */
static int e_cursor_letter_deletes(FENSTER *f, int action)
{
 BUFFER *b;
 SCHIRM *s;

 if (action != WPE_ACT_DELETE_WORD_RIGHT && action != WPE_ACT_DELETE_WORD_LEFT &&
     action != WPE_ACT_DELETE_TO_EOL && action != WPE_ACT_DELETE_LINE)
  return(0);
 f = e_edit_window(f, wpe_action_name(action));
 if (f == NULL)
  return(1);
 b = e_window_text(f);
 s = e_window_screen(f);
 if (action == WPE_ACT_DELETE_WORD_RIGHT)
  e_delete_word_right(b, s);
 else if (action == WPE_ACT_DELETE_WORD_LEFT)
  e_delete_word_left(b, s);
 else if (action == WPE_ACT_DELETE_TO_EOL)
  e_delete_to_end_of_line(b, s);
 else
  e_delete_line_key(b);
 e_schirm(f, 1);
 return(1);
}

/**
 * e_window_text_rows - The rows of text a window shows inside its frame.
 */
static int e_window_text_rows(FENSTER *f)
{
 return NUM_LINES_ON_SCREEN - 1;
}

/**
 * e_cursor_page - Move the view and the cursor @delta rows together.
 * @f: the window; @b: its text; @delta: the rows, negative toward the start.
 *
 * What the user gets: PgUp and PgDn show the next window's worth of text
 * with the row at the edge kept and the cursor on the same screen row, so no
 * line is passed over between two pages, wherever the cursor stood (the
 * view's first row after a click, its last after a page down).  The column
 * the user last chose is kept.
 */
static void e_cursor_page(FENSTER *f, BUFFER *b, int delta)
{
 SCHIRM *s = e_window_screen(f);

 s->c.y = wpe_page_view_top(s->c.y, b->b.y, delta, e_window_text_rows(f), b->mxlines);
 e_buffer_cursor_set_col(b, b->b.y + delta, b->clsv);
 e_schirm(f, 1);
 e_cursor(f, 1);
}

/**
 * e_cursor_page_down - Page down: a screenful toward the end of the text,
 * keeping the column the user last chose.
 */
static void e_cursor_page_down(FENSTER *f, BUFFER *b)
{
 e_cursor_page(f, b, wpe_page_rows(e_window_text_rows(f)));
}

/**
 * e_cursor_page_up - Page up: a screenful toward the start of the text,
 * keeping the column the user last chose.
 */
static void e_cursor_page_up(FENSTER *f, BUFFER *b)
{
 e_cursor_page(f, b, -wpe_page_rows(e_window_text_rows(f)));
}

/**
 * e_cursor_file_end - The end of the text: the last character of the last
 * row, however far down the window is.
 */
static void e_cursor_file_end(FENSTER *f, BUFFER *b)
{
 e_buffer_cursor_set(b, b->mxlines - 1, wpe_row_len(b, b->mxlines - 1));
 e_schirm(f, 1);
}

/**
 * e_cursor_file_start - The start of the text: the first column of the first
 * row, also when the cursor is already on the first row.
 */
static void e_cursor_file_start(FENSTER *f, BUFFER *b)
{
 e_buffer_cursor_set(b, 0, 0);
 e_schirm(f, 1);
}

/**
 * e_cursor_moves - Run the cursor move an action names.
 * @f: the window; @action: what the table says the key does.
 *
 * The same moves for the Borland and the Modern keys: the table decides which
 * key is which move (Ctrl-Home is the top of the window in one style and the
 * start of the text in the other).
 * Return: 1 when @action was a move and it ran, 0 for any other action.
 */
static int e_cursor_moves(FENSTER *f, int action)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

 switch (action)
 {
  case WPE_ACT_CURSOR_UP:
   e_cursor_up(b);
   return(1);
  case WPE_ACT_CURSOR_DOWN:
   e_cursor_down(b);
   return(1);
  case WPE_ACT_CURSOR_LEFT:
   e_cursor_left(b);
   return(1);
  case WPE_ACT_CURSOR_RIGHT:
   e_cursor_right(b);
   return(1);
  case WPE_ACT_WORD_LEFT:
   e_cursor_word_left(b);
   return(1);
  case WPE_ACT_WORD_RIGHT:
   e_cursor_word_right(b);
   return(1);
  case WPE_ACT_PAGE_DOWN:
   e_cursor_page_down(f, b);
   return(1);
  case WPE_ACT_PAGE_UP:
   e_cursor_page_up(f, b);
   return(1);
  case WPE_ACT_FILE_END:
   e_cursor_file_end(f, b);
   return(1);
  case WPE_ACT_FILE_START:
   e_cursor_file_start(f, b);
   return(1);
  case WPE_ACT_WINDOW_BOTTOM:
   e_cursor_screen_bottom_end(f);
   return(1);
  case WPE_ACT_WINDOW_TOP:
   e_buffer_cursor_set(b, s->c.y, 0);
   return(1);
  case WPE_ACT_LINE_START:
   e_buffer_cursor_set(b, b->b.y, 0);
   return(1);
  case WPE_ACT_LINE_END:
   e_buffer_cursor_set(b, b->b.y, wpe_row_len(b, b->b.y));
   return(1);
  default:
   return(0);
 }
}

/**
 * e_cursor_flip_mode_bit - Switch one of the window's two insert modes.
 * @f: the window; @bit: 1 for insert/overwrite, 2 for special characters.
 *
 * The title bar shows the new mode at once.
 */
static void e_cursor_flip_mode_bit(FENSTER *f, int bit)
{
 if (f->ins & bit)
  f->ins &= ~bit;
 else
  f->ins |= bit;
#ifdef NEWSTYLE
 e_ed_rahmen(f, 1);
#else
 e_pr_filetype(f);
#endif
}

/**
 * e_cursor_toggles_mode - Run Insert or Alt-J, the keys that switch an insert
 * mode instead of moving the cursor.
 * @f: the window; @c: the key; @action: what the table says it does.
 *
 * A window the user may not change keeps its mode; in the debugger's watch
 * window Insert adds a watch.
 * Return: 1 when @action was one of the two, so the key is used.
 */
static int e_cursor_toggles_mode(FENSTER *f, int c, int action)
{
 if (action == WPE_ACT_INSERT_TOGGLE)
 {
  if (wpe_window_read_only(f))
  {
#ifdef DEBUGGER
   if (WpeIsProg())
    e_d_is_watch(c, f);
#endif
   return(1);
  }
  e_cursor_flip_mode_bit(f, 1);
  return(1);
 }
 if (action == WPE_ACT_SPECIAL_CHAR_TOGGLE)
 {
  if (!wpe_window_read_only(f))
   e_cursor_flip_mode_bit(f, 2);
  return(1);
 }
 return(0);
}

/**
 * e_cursor_help_key - Run the Help viewer's next-link and previous-link keys.
 * @c: the key; @f: the window.
 * Return: 0 when the key moved to a link, else @c, for the caller to go on.
 */
static int e_cursor_help_key(int c, FENSTER *f)
{
 switch (wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_HELP))
 {
  case WPE_ACT_HELP_PREV:
   if (f->dtmd != DTMD_HELP || !wpe_window_read_only(f))
    return(c);
   e_help_next(f, 0);
   return(0);
  case WPE_ACT_HELP_NEXT:
   if (f->dtmd != DTMD_HELP || !wpe_window_read_only(f))
    return(c);
   e_help_next(f, 1);
   return(0);
  default:
   return(c);
 }
}

/**
 * e_cursor_move_key - A key that moves the cursor in the text of @f, and does nothing else.
 * @f: the window; @c: the key.
 *
 * What the user gets: the arrows, Home, End, the page and word moves do what
 * the key table says for the style, and a move with Shift held extends the
 * selection instead of dropping it.  It draws no window but @f and opens
 * nothing, so it is safe while a question waits beside the file.
 * Return: 1 when the key was a move, else 0.
 */
static int e_cursor_move_key(FENSTER *f, int c)
{
 int style = wpe_binding_style(f->ed->edopt);

 if (!e_cursor_moves(f, wpe_binding_action(c, style, WPE_CTX_CURSOR)))
  return(0);
 if (wpe_binding_extends_selection(c, style))
 {
  e_shift_extend_block(e_window_text(f), e_window_screen(f));
  e_schirm(f, 1);
 }
 else
  e_selection_collapse(f);
 return(1);
}

/**
 * e_tst_cur - The cursor keys, in either key style.
 * @c: the key; @e: the editor.
 *
 * What the user gets: the moves of e_cursor_move_key, the deletes that stand
 * on a key of their own, the insert-mode switches and, in the Help viewer,
 * its links do what the key table says for the style.
 * Return: 0 when the key was one of these, else the key.
 */
int e_tst_cur(int c, ECNT *e)
{
   FENSTER *f = e->f[e->mxedt];
   int action = wpe_binding_action(c, wpe_binding_style(e->edopt), WPE_CTX_CURSOR);

   if (e_cursor_letter_deletes(f, action))
      return(0);
   if (e_cursor_toggles_mode(f, c, action))
      return(0);
   if (e_cursor_move_key(f, c))
      return(0);
   return(e_cursor_help_key(c, f));
}

/**
 * e_menu_key_to_editor - Run a key the editor takes before the menu bar does.
 * @f: the current window; @c: the key.
 *
 * The windows' keys come first, then, in the programming editor, the build,
 * run and debugger keys.  A key typed while a menu is open goes through the
 * same two steps, so a Run or Compile shortcut works with the menu open and
 * the menu and the editor can never read the same key two ways.
 * Return: 0 when a command ran, else the key was not one of these.
 */
int e_menu_key_to_editor(FENSTER *f, int c)
{
 if (e_tst_dfkt(f, c) == 0)
  return(0);
#ifdef PROG
 if (WpeIsProg() && e_prog_switch(f, c) == 0)
  return(0);
#endif
 return(1);
}

/*   function key (F1-F12) evaluation, editor only */
int e_tst_fkt(int c, ECNT *e)
{
 extern OPT opt[];
 int i;
 FENSTER *f = e->f[e->mxedt];

 if (e_menu_key_to_editor(f, c) == 0)
 {
  f = e->f[e->mxedt];
  fk_cursor(1);
  if (e->mxedt > 0)
   e_cursor(f, 1);
  return(0);
 }

 for (i = 0; i < MENOPT; i++)
  if (c == opt[i].as)
  {
   WpeHandleMainmenu(i, f);
   /* Menu draws over a saved PIC; redraw active window chrome and
      status bar so project state (blst, project name) survives. */
   e_ed_rahmen(e->f[e->mxedt], 1);
   e_refresh_area(0, MAXSLNS - 1, MAXSCOL, 1);
   /* WpeHandleMainmenu may close the active window (Window > Close, ^W,
      Clear Desktop, ...).  Our cached `f = e->f[mxedt]` is then a freed
      pointer, so subsequent dispatch (`switch (c)` below, return value
      consumers) would use-after-free.  Refresh from the editor state. */
   f = e->mxedt > 0 ? e->f[e->mxedt] : NULL;
   if (!f)
    return(0);
  }

 switch (wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_EDIT))
 {
  case WPE_ACT_K_PREFIX:
   e_ctrl_k(f);
   break;
  case WPE_ACT_O_PREFIX:
   e_ctrl_o(f);
   break;
  case WPE_ACT_GOTO_LINE:
   e_goto_line(f);
   break;
  case WPE_ACT_SHOW_CLIPBOARD:    /* emacs M-y: browse the paste buffer (kill ring) */
   e_show_clipboard(f);
   break;
  case WPE_ACT_BLOCK_DELETE:
   e_blck_del(f);
   break;
  case WPE_ACT_EDIT_UNDO:
   e_make_undo(f);
   break;
  case WPE_ACT_EDIT_REDO:
   e_make_redo(f);
   break;
  case WPE_ACT_EDIT_CUT:          /*  Delete to the clipboard  */
   e_edt_del(f);
   break;
  case WPE_ACT_EDIT_PASTE:
   e_edt_einf(f);
   break;
  case WPE_ACT_EDIT_COPY:
   e_edt_copy(f);
   break;
  case WPE_ACT_SAVE:
   e_m_save(f);
   break;
  case WPE_ACT_FIND:
   e_find(f);
   break;
  case WPE_ACT_REPLACE:
   e_replace(f);
   break;
  case WPE_ACT_SEARCH_AGAIN:
   e_rep_search(f);
   break;
  case WPE_ACT_SEARCH_PREVIOUS:
   e_rep_search_previous(f);
   break;
  case WPE_ACT_NEW_FILE:
   e_new(f);
   break;
  case WPE_ACT_SAVE_AS:
   WpeSaveAsManager(f);
   break;
  case WPE_ACT_GREP:
   WpeGrepWindow(f);
   break;
  case WPE_ACT_BLOCK_INDENT:
   e_blck_to_right(f);
   break;
  case WPE_ACT_BLOCK_UNINDENT:
   e_blck_to_left(f);
   break;
  case WPE_ACT_BLOCK_ALL:
   e_buffer_block_all(e_window_text(f));
   e_schirm(f, 1);
   break;
  case WPE_ACT_BLOCK_LINE:
   e_buffer_block_line(e_window_text(f));
   e_schirm(f, 1);
   break;
  case WPE_ACT_SELECT_WORD:
   e_select_word_at_cursor(e_window_text(f));
   e_schirm(f, 1);
   break;
  case WPE_ACT_UNINDENT:
   e_unindent(f);
   break;
  case WPE_ACT_COMMENT_TOGGLE:
   e_comment_toggle(f);
   break;
  case WPE_ACT_MOVE_LINE_UP:
   e_line_move_up(f);
   break;
  case WPE_ACT_MOVE_LINE_DOWN:
   e_line_move_down(f);
   break;
  case WPE_ACT_DUPLICATE_LINE_UP:
   e_line_duplicate_up(f);
   break;
  case WPE_ACT_DUPLICATE_LINE:
   e_line_duplicate_down(f);
   break;
  default:
   return(c);
 }
 fk_cursor(1);
 return(0);
}

/**
 * e_prefix_read_letter - Read the letter that follows a prefix key.
 *
 * Ctrl-K and Ctrl-O read their command's letter here, so a test watching
 * the editor's state knows the key it sends next is that letter and not
 * text to type.
 * Return: the key, upper case.
 */
static int e_prefix_read_letter(void)
{
 int c;

 wpe_test_ctx_enter(WPE_TEST_CTX_PREFIX, NULL);
 c = e_toupper(wpe_paint_letter_getch());
 wpe_test_ctx_leave();
 return(c);
}

/**
 * e_ctrl_k - Ctrl-K: read the block command's letter and run it.
 * @f: the window the prefix was pressed in.
 *
 * While the prefix waits for its letter, a stop, a build's end or a reply
 * that comes is shown after the command, on the window the user then sees.
 * Return: 0.
 */
int e_ctrl_k(FENSTER *f)
{
 BUFFER *b = e_window_text(f->ed->f[f->ed->mxedt]);
 SCHIRM *s = e_window_screen(f->ed->f[f->ed->mxedt]);
 int c;

 c = e_prefix_read_letter();
 if (c < 32 && wpe_binding_prefix_folds_control(wpe_binding_style(f->ed->edopt)))
  c = c + 'A' - 1;
 switch (wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_PREFIX_K))
 {
  case WPE_ACT_BLOCK_GOTO_BEGIN:
   e_buffer_cursor_from(b, E_BUFFER_MARK_BEGIN);
   e_schirm(f, 1);
   break;
  case WPE_ACT_BLOCK_BEGIN:
   /* Route the keyboard Begin-Mark through e_blck_begin so it honours the
      block-marking mode (ED_BLOCK_WORDSTAR): modern resets begin AND end so
      re-marking leaves no stale block; WordStar moves only begin.  Setting
      mark_begin inline here bypassed that, so the mode flag had no effect
      from the keyboard (only from the Block menu). */
   e_blck_begin(f);
   break;
  case WPE_ACT_BLOCK_COPY:
   e_blck_copy(f);
   break;
  case WPE_ACT_BLOCK_CASE:
   e_changecase_dialog(f);
   break;
  case WPE_ACT_BLOCK_BEAUTIFY:
   e_mk_beauty(1, 3, f);
   break;
  case WPE_ACT_BLOCK_HIDE:
   e_blck_hide(f);
   break;
  case WPE_ACT_BLOCK_INDENT:
   e_blck_to_right(f);
   break;
  case WPE_ACT_BLOCK_END:
   e_buffer_mark_from(b, E_BUFFER_MARK_END, E_BUFFER_POS_CURSOR);
   e_schirm(f, 1);
   break;
  case WPE_ACT_BLOCK_LINE:
   e_buffer_block_line(b);
   e_schirm(f, 1);
   break;
  case WPE_ACT_BLOCK_READ:
   e_blck_read(f);
   break;
  case WPE_ACT_BLOCK_UNINDENT:
   e_blck_to_left(f);
   break;
  case WPE_ACT_BLOCK_MOVE:
   e_blck_move(f);
   break;
  case WPE_ACT_BLOCK_WRITE:
   e_blck_write(f);
   break;
  case WPE_ACT_BLOCK_ALL:
   e_buffer_block_all(b);
   e_schirm(f, 1);
   break;
  case WPE_ACT_BLOCK_DELETE:
   e_blck_del(f);
   break;
  case WPE_ACT_BLOCK_GOTO_END:
   e_buffer_cursor_from(b, E_BUFFER_MARK_END);
   e_schirm(f, 1);
   break;
  case WPE_ACT_MARKER_SET:
   e_buffer_marker_set(b, c - '0');
   e_schirm(f, 1);
   break;
  case WPE_ACT_DELETE_TO_EOL:    /* Ctrl-K Ctrl-K, the Modern style's chord */
   e_delete_to_eol_command(f);
   break;
  case WPE_ACT_CLOSE_ALL:        /* Ctrl-K Ctrl-W */
   e_clear_desk(f);
   break;
  case WPE_ACT_COMMENT_ADD:      /* Ctrl-K Ctrl-C */
   e_comment_add(f);
   break;
  case WPE_ACT_COMMENT_REMOVE:   /* Ctrl-K Ctrl-U */
   e_comment_remove(f);
   break;
  case WPE_ACT_LSP_HOVER:        /* Ctrl-K Ctrl-I: only where the language server is */
#ifdef PROG
   if (WpeIsProg())
    e_lsp_ui_direct(f, WPE_ACT_LSP_HOVER);
#endif
   break;
  default:
   break;
 }
 return 0;
}

/* The bytes of the line Ctrl-O E puts in: the end-of-page mark, then the
   line break. */
#define E_HELP_PAGE_END_BYTES 2

/**
 * e_help_page_end_insert - Ctrl-O E: put the help file's end-of-page mark on
 * a line of its own above the cursor's line.
 * @b: the buffer.
 *
 * The new line ends with a line break, so the mark never runs into the
 * user's line; one Ctrl-U takes the whole line away and one Ctrl-R brings it
 * back, and the user's lines stay as they were.
 * Return: E_BUFFER_OK, or the owner's refusal, said on the status row.
 */
static int e_help_page_end_insert(BUFFER *b)
{
 STRING line;
 int r, off;
 int y = e_cursor_line(b, &off);       /* the mark is a line of its own: never a row in the middle of one */

 if (e_buffer_line_new(b, &line) != E_BUFFER_OK)
 {
  wpe_buffer_say_nomem(b, "a new line");
  return(E_BUFFER_NOMEM);
 }
 line.s[0] = HFE;
 line.s[1] = WPE_WR;
 line.s[E_HELP_PAGE_END_BYTES] = '\0';
 line.len = 1;
 line.nrc = E_HELP_PAGE_END_BYTES;
 r = e_buffer_splice(b, y, 0, &line, 1, NULL, 0, E_BUFFER_STEP_NEW);
 if (r != E_BUFFER_OK)
 {
  free(line.s);
  if (r == E_BUFFER_NOMEM)
   wpe_buffer_say_nomem(b, "a new line");
  return(r);
 }
 e_buffer_record_cursor_after(b, y, line.len);
 return(E_BUFFER_OK);
}

/**
 * e_is_help_mark - Is @c one of the control bytes a help file marks its
 * buttons, headlines, highlights and page ends with?
 */
static int e_is_help_mark(unsigned char c)
{
 return(c == HBG || c == HED || c == HHD || c == HBB || c == HFE || c == HFB);
}

/**
 * e_help_marks_before - How many help marks the line that begins on row @first
 * has in its first @bytes bytes.
 */
static int e_help_marks_before(BUFFER *b, int first, int bytes)
{
 int y = first, x = 0, n = 0;

 for (; bytes > 0; bytes--, x++)
 {
  while (x >= wpe_row_len(b, y))
  {
   y++;
   x = 0;
  }
  n += e_is_help_mark(wpe_row_byte(b, y, x));
 }
 return(n);
}

/**
 * e_help_marks_delete_pieces - Take the help marks out of the line that begins on
 * row *@plan of the user's text, on however many rows it stands.
 * @b: the owner's copy of its rows, whose row 0 is row @top.
 */
static void e_help_marks_delete_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 int first = *(const int *)plan - top, y = first, x = 0;

 for (;;)
 {
  if (x >= wpe_row_len(b, y))
  {
   if (!wpe_row_has(b, y + 1) || !wpe_row_is_continuation(b, y + 1))
    break;
   y++;
   x = 0;
  }
  else if (!e_is_help_mark(wpe_row_byte(b, y, x)))
   x++;
  else if (e_del_nchar(b, s, x, y, 1) == E_CHAR_REFUSED)
   return;
 }
 (void) e_wrap_settle(b, first, y);
}

/**
 * e_help_marks_delete - Ctrl-O L: delete the help file's marks from the
 * cursor's line, so a line copied from a help page reads as plain text.
 * @b: the text.
 *
 * All of the line, whatever rows the window wraps it over, as one action made
 * whole or not at all; the cursor stays on its character.
 */
static void e_help_marks_delete(BUFFER *b)
{
 POINT before = b->b, after;
 int off, first = e_buffer_line_place(b, &before, &off);
 int gone = e_help_marks_before(b, first, off);

 if (e_help_marks_before(b, first, e_lines_len_at(b, first)) == 0)
  return;
 e_buffer_step_begin(b);
 if (e_edit_action_run(b, first, wpe_line_last_row(b, first), E_BUFFER_FAULT_HELP_MARKS,
                       "the deletion of the help marks", e_help_marks_delete_pieces, &first) == E_BUFFER_OK)
 {
  e_buffer_cursor_from_offset(b, first, off - gone);
  after = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before, &after);
 }
 e_buffer_step_end(b);
}

/**
 * e_help_mark_block_fits - Can Ctrl-O U, M or H mark the block?  Only a
 * block inside one row, at least one character long, is a button, a
 * highlight or a headline.
 */
static int e_help_mark_block_fits(SCHIRM *s)
{
 if (s->mark_begin.y != s->mark_end.y || s->mark_begin.y < 0)
  return(0);
 return(s->mark_begin.x < s->mark_end.x);
}

/**
 * e_help_mark_pieces - The two marks of Ctrl-O U, M or H, put in around
 * the block of @s.
 * @plan: the mark that opens it (HBG, HBB or HHD).
 *
 * Runs on the owner's copy of the block's row, so a wrap refused for want
 * of memory leaves no Ctrl-U behind for a mark that never went in.  The end
 * mark can wrap a full row and take the block's end to the next row, so the
 * other mark goes in where the block begins, read after it.
 */
static void e_help_mark_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 unsigned char end = HED;
 unsigned char *start = plan;

 e_ins_nchar(b, s, &end, s->mark_end.x, s->mark_end.y, 1);
 e_ins_nchar(b, s, start, s->mark_begin.x, s->mark_begin.y, 1);
}

/**
 * e_help_mark_block - Ctrl-O U, M and H: make the block a button, a
 * highlight or a headline of a help file.
 * @f: the window; @start: the help mark that opens it (HBG, HBB or HHD);
 * @action: the command the user invoked.
 *
 * The end mark goes behind the block and @start in front of it, as one
 * action: one Ctrl-U takes both marks away, one Ctrl-R puts both back.  On
 * a full row the end mark makes it wrap; when memory runs out for that,
 * neither mark goes in and the status row says so.
 */
static void e_help_mark_block(FENSTER *f, unsigned char start, int action)
{
 BUFFER *b;
 SCHIRM *s;

 f = e_edit_window(f, wpe_action_name(action));
 if (f == NULL)
  return;
 b = e_window_text(f);
 s = e_window_screen(f);
 if (!e_help_mark_block_fits(s))
  return;
 e_edit_action_run(b, s->mark_end.y, s->mark_end.y, E_BUFFER_FAULT_HELP_MARKS,
                   "the help marks", e_help_mark_pieces, &start);
 e_schirm(f, 1);
}

/**
 * e_delete_word_left - Ctrl-O T: delete from the start of the word before the
 * cursor up to the cursor; at the start of a line, only go to the end of the
 * line above.
 * @b, @s: the buffer and its screen.
 *
 * The word's start is where Ctrl-Left would stop, so the two keys agree and
 * the cursor never stands inside a character.  In a wrapped line that can be on
 * a row above the cursor's: all that is between the two goes, on however many
 * rows it stands.
 */
static void e_delete_word_left(BUFFER *b, SCHIRM *s)
{
 POINT from = b->b;
 int in_line;

 e_buffer_line_place(b, &from, &in_line);
 e_cursor_word_left(b);
 if (in_line > 0)
  e_delete_from_cursor(b, s, from, &from, "the deletion of the word");
}

/**
 * e_delete_to_eol_command - Ctrl-O Y: delete to the end of the cursor's line.
 * @f: the window the prefix was pressed in.
 *
 * A closed window says why its text stays unchanged before the row is read.
 */
int e_delete_to_eol_command(FENSTER *f)
{
 BUFFER *b;
 SCHIRM *s;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_DELETE_TO_EOL));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 s = e_window_screen(f);
 e_delete_to_end_of_line(b, s);
 e_schirm(f, 1);
 e_cursor(f, 1);
 return(0);
}

/**
 * e_delete_word_left_command - Ctrl-O T: delete the word before the cursor.
 * @f: the window the prefix was pressed in.
 *
 * A closed window says why its text stays unchanged before the cursor moves.
 * Return: 0.
 */
int e_delete_word_left_command(FENSTER *f)
{
 BUFFER *b;
 SCHIRM *s;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_DELETE_WORD_LEFT));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 s = e_window_screen(f);
 e_delete_word_left(b, s);
 e_schirm(f, 1);
 return(0);
}

/**
 * e_delete_word_right_command - Ctrl-Delete: delete from the cursor to the
 * start of the next word.
 * @f: the window the command came from.
 * Return: 0.
 */
int e_delete_word_right_command(FENSTER *f)
{
 e_cursor_letter_deletes(f, WPE_ACT_DELETE_WORD_RIGHT);
 return(0);
}

/**
 * e_delete_line_command - Delete the cursor's line.
 * @f: the window the command came from.
 * Return: 0.
 */
int e_delete_line_command(FENSTER *f)
{
 e_cursor_letter_deletes(f, WPE_ACT_DELETE_LINE);
 return(0);
}

/**
 * e_cursor_window_top - Put the cursor on the first row the window shows.
 * @f: the window the command came from.
 *
 * What the user gets where the style gives the key to the start of the text
 * (the Modern style's Ctrl-Home): the command by name, in the palette.
 * Return: 0.
 */
int e_cursor_window_top(FENSTER *f)
{
 f = e_action_text_window(f, wpe_action_name(WPE_ACT_WINDOW_TOP));
 if (f == NULL)
  return(0);
 e_buffer_cursor_set(e_window_text(f), e_window_screen(f)->c.y, 0);
 e_schirm(f, 1);
 return(0);
}

/**
 * e_cursor_window_bottom - Put the cursor at the end of the last row the
 * window shows.
 * @f: the window the command came from.
 * Return: 0.
 */
int e_cursor_window_bottom(FENSTER *f)
{
 f = e_action_text_window(f, wpe_action_name(WPE_ACT_WINDOW_BOTTOM));
 if (f == NULL)
  return(0);
 e_cursor_screen_bottom_end(f);
 e_schirm(f, 1);
 return(0);
}

/**
 * e_help_page_end_command - Ctrl-O E: insert a help page-end mark.
 * @f: the window the prefix was pressed in.
 *
 * The closed-window refusal comes before the mark or a screen change.
 * Return: 0.
 */
int e_help_page_end_command(FENSTER *f)
{
 BUFFER *b;

 f = e_edit_window(f, wpe_action_name(WPE_ACT_HELP_MARK_END));
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 e_help_page_end_insert(b);
 e_schirm(f, 1);
 return(0);
}

/**
 * e_help_marks_delete_command - Ctrl-O L: remove the help marks from this line.
 * @f: the window the prefix was pressed in.
 *
 * A closed window says why its row stays unchanged before any mark is read.
 * Return: 0.
 */
int e_help_marks_delete_command(FENSTER *f)
{
 f = e_edit_window(f, wpe_action_name(WPE_ACT_HELP_MARKS_DELETE));
 if (f == NULL)
  return(0);
 e_help_marks_delete(e_window_text(f));
 e_schirm(f, 1);
 return(0);
}

/**
 * e_help_mark_button - Ctrl-O U: make the block a help button.
 * @f: the window the command came from.
 * Return: 0.
 */
int e_help_mark_button(FENSTER *f)
{
 e_help_mark_block(f, HBG, WPE_ACT_HELP_MARK_BUTTON);
 return(0);
}

/** e_help_mark_highlight - Ctrl-O M: make the block a help highlight.  Return: 0. */
int e_help_mark_highlight(FENSTER *f)
{
 e_help_mark_block(f, HBB, WPE_ACT_HELP_MARK_LINE);
 return(0);
}

/** e_help_mark_header - Ctrl-O H: make the block a help header.  Return: 0. */
int e_help_mark_header(FENSTER *f)
{
 e_help_mark_block(f, HHD, WPE_ACT_HELP_MARK_HEADER);
 return(0);
}

/**
 * e_ctrl_o - Ctrl-O: read the editing command's letter and run it.
 * @f: the window the prefix was pressed in.
 *
 * Like Ctrl-K, what comes while the prefix waits is shown after the command.
 * Return: 0.
 */
int e_ctrl_o(FENSTER *f)
{
 BUFFER *b;
 int i, c;

 c = e_prefix_read_letter();
 if (c < 32) c = c + 'A' - 1;
 switch (wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_PREFIX_O))
 {
  case WPE_ACT_DELETE_TO_EOL:
   e_delete_to_eol_command(f);
   break;
  case WPE_ACT_DELETE_WORD_LEFT:     /*  up to beginning of the word  */
   e_delete_word_left_command(f);
   break;
  case WPE_ACT_FIND:
   e_find(f);
   break;
  case WPE_ACT_REPLACE:
   e_replace(f);
   break;
#ifdef PROG
  case WPE_ACT_SHOW_DEFINITION:
   e_sh_def(f);
   break;
  case WPE_ACT_NEXT_DEFINITION:
   e_sh_nxt_def(f);
   break;
  case WPE_ACT_MATCH_BRACKET:
   e_nxt_brk(f);
   break;
  case WPE_ACT_BEAUTIFY:
   e_p_beautify(f);
   break;
#endif
  case WPE_ACT_HELP_MARK_BUTTON:     /*   for help file: create button */
   e_help_mark_block(f, HBG, WPE_ACT_HELP_MARK_BUTTON);
   break;
  case WPE_ACT_HELP_MARK_LINE:       /*   for help file: Mark-Line  */
   e_help_mark_block(f, HBB, WPE_ACT_HELP_MARK_LINE);
   break;
  case WPE_ACT_HELP_MARK_HEADER:     /*   for help file: create Header  */
   e_help_mark_block(f, HHD, WPE_ACT_HELP_MARK_HEADER);
   break;
  case WPE_ACT_HELP_MARK_END:        /*   for help file: create end mark  */
   e_help_page_end_command(f);
   break;
  case WPE_ACT_HELP_MARKS_DELETE:    /*   for help file: delete "help" special chars  */
   e_help_marks_delete_command(f);
   break;
  case WPE_ACT_HELP_CHECK:           /*   for help file: check help file   */
   e_help_comp(f);
   break;
  case WPE_ACT_MARKER_GOTO:
   b = e_window_text(f->ed->f[f->ed->mxedt]);
   e_buffer_marker_goto(b, c - '0');
   e_cursor(f, 1);
   break;
  default:
   break;
 }
 return(0);
}

/* general function key dispatcher 
   basically, every time when it returns with zero
   something has happened */
int e_tst_dfkt(FENSTER *f, int c)
{
 int number = wpe_binding_window_number(c);

 if (number > 0)
 {
  e_switch_window(number, f);
  return(0);
 }
 switch (wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_WINDOW))
 {
  case WPE_ACT_HELP_EDITOR:
   e_help_loc(f, 0);
   break;
#if defined(PROG)
  case WPE_ACT_TOPIC_SEARCH:
   if (WpeIsProg())
    e_topic_search(f);
   break;
  case WPE_ACT_FUNCTION_INDEX:
   if (WpeIsProg())
    e_funct_in(f);
   break;
#endif
  case WPE_ACT_ESCAPE:
   /* Borland/Turbo Vision faithful: a bare Esc opens nothing.  F10 (and
      Alt-Space) enter the menu; Esc only CANCELS an already-open dialog or
      menu, and those have their own input loops that consume it -- so here,
      with the editor on top and nothing open, Esc is a no-op.  (It must not
      fall through to the default branch, which would insert it as text.)
      In Messages it lets go of the list, back to the source window. */
   if (e_selection_active(f))
   {
    e_selection_collapse(f);   /* Esc drops a selection and is used up by it */
    break;
   }
#if defined(PROG)
   if (WpeIsProg())
    e_messages_return(f);
#endif
   break;
  case WPE_ACT_MENU_BAR:
   WpeHandleMainmenu(-1, f);
   break;
  case WPE_ACT_LIST_WINDOWS:
   e_list_all_win(f);
   break;
  case WPE_ACT_QUICK_OPEN:
   e_quick_open(f);
   break;
  case WPE_ACT_PALETTE:
   e_palette_commands(f);
   break;
  case WPE_ACT_USER_SCREEN:
   e_user_screen(f);
   break;
  case WPE_ACT_SIZE_MOVE:
   e_size_move(f);
   break;
  case WPE_ACT_FILE_MANAGER:
   WpeManager(f);
   break;
  case WPE_ACT_FILE_MANAGER_FIRST:
   WpeManagerFirst(f);
   break;
  case WPE_ACT_CLOSE_WINDOW:
   e_window_close_top(f);
   break;
  case WPE_ACT_CASCADE:
   e_ed_cascade(f);
   break;
  case WPE_ACT_TILE:
   e_ed_tile(f);
   break;
  case WPE_ACT_ZOOM:
   e_ed_zoom(f);
   break;
  case WPE_ACT_NEXT_WINDOW:
   e_ed_next(f);
   break;
  case WPE_ACT_PREV_WINDOW:
   e_ed_prev(f);
   break;
  case WPE_ACT_QUIT:
   e_quit(f);
   break;
  default:
   return(c);
 }
 return(0);
}

/****************************************/

/* Where e_line_byte is in the line it reads: on row @y, with @before bytes of the
   line on the rows above.  It starts as {the line's first row, 0} and goes on from
   where it was, so a line of many rows is read once and not once a byte. */
typedef struct {
 int y;
 int before;
} ELineReader;

/* What e_line_byte gives past the end of the line. */
#define E_LINE_BYTE_NONE (-1)

/**
 * e_line_byte - Byte @k of the line that @r reads, on whichever row the
 * window shows it, or E_LINE_BYTE_NONE behind the line's last one.
 * @end: where the line is to end at the latest (the place Enter breaks it at), or
 * NULL.
 *
 * What the user gets: an indent is that of the line.  In a narrow window a long
 * word can leave nothing but the blanks on a line's first row, and that line is no
 * blank one.
 */
static int e_line_byte(const BUFFER *b, ELineReader *r, int k, const POINT *end)
{
 int len;

 while (k < r->before)
 {
  r->y--;
  r->before -= wpe_row_len(b, r->y);
 }
 for (;; r->y++)
 {
  len = wpe_row_len(b, r->y);
  if (end != NULL && r->y == end->y)
   len = end->x;
  if (k - r->before < len)
   return(wpe_row_byte(b, r->y, k - r->before));
  if ((end != NULL && r->y == end->y) || !wpe_row_is_continuation(b, r->y + 1))
   return(E_LINE_BYTE_NONE);
  r->before += len;
 }
}

/** e_line_indent - How many blanks the line that starts at row @y begins with. */
static int e_line_indent(const BUFFER *b, int y)
{
 ELineReader r = {y, 0};
 int k = 0;

 while (isspace(e_line_byte(b, &r, k, NULL)))
  k++;
 return(k);
}

/** e_line_first - The byte behind the @k blanks (e_line_indent) of the line that
    starts at row @y, or E_LINE_BYTE_NONE for a line of blanks. */
static int e_line_first(const BUFFER *b, int y, int k)
{
 ELineReader r = {y, 0};

 return(e_line_byte(b, &r, k, NULL));
}

/**
 * e_line_indent_col - The column behind the first @k bytes of the line that starts
 * at row @y, a tab counted to the next tab stop, as if the line stood on one row.
 */
static int e_line_indent_col(const BUFFER *b, int y, int k)
{
 ELineReader r = {y, 0};
 int i, col = 0;

 for (i = 0; i < k; i++)
  col = wpe_col_behind_blank(col, e_line_byte(b, &r, i, NULL), b->cn->tabn);
 return(col);
}

/**
 * e_cursor_indent_col - The column the cursor stands at in its line, however
 * many rows show it, so that Tab indents the same in any window.
 */
static int e_cursor_indent_col(BUFFER *b)
{
 POINT at = b->b;
 int in_line, first = e_buffer_line_place(b, &at, &in_line);

 return(e_buffer_col_in_line(b, first, in_line));
}

/**
 * e_tab_a_ind_above_col - The screen column where the nearest line above
 * row @line that has text starts its text.
 *
 * What Tab with auto-indent lines up with: every line above counts, the
 * first line of the text too, and one of blanks does not, nor does a row
 * that goes on with the line of the row above it.
 * Return: the column, 0 when no line above has text.
 */
static int e_tab_a_ind_above_col(BUFFER *b, int line)
{
 int row, k;

 for (row = line - 1; row >= 0; row--)
 {
  if (wpe_row_is_continuation(b, row))
   continue;
  k = e_line_indent(b, row);
  if (e_line_first(b, row, k) == E_LINE_BYTE_NONE)
   continue;
  if (k < wpe_row_len(b, row))
   return(e_buffer_col_of(b, row, k));
  return(e_line_indent_col(b, row, k));
 }
 return(0);
}

/**
 * e_edit_action_run - Make an editing action of several pieces whole, or
 * not at all.
 * @b: the user's buffer; @y0, @y1: the rows its pieces work on; @point:
 * its test fault point (E_BUFFER_FAULT_*); @what: the action, in the
 * user's words; @pieces: the action's own code; @plan: what the action
 * read from the user's text before, handed to @pieces.
 *
 * The pieces run on the owner's copy of those rows and the copy becomes
 * the user's text in one change.  When memory runs out in the middle, the
 * user keeps the text, cursor and block exactly as they were and reads one
 * status line, never most of an action with no Ctrl-U for it.  The pieces
 * are one step: one Ctrl-U takes them all back.
 * Return: E_BUFFER_OK; E_BUFFER_NOTHING when there are no rows to work on;
 * E_BUFFER_LOCKED, E_BUFFER_NOMEM or E_BUFFER_RANGE when nothing changed.
 */
int e_edit_action_run(BUFFER *b, int y0, int y1, int point, const char *what,
                      EEditPieces pieces, void *plan)
{
 WpeBufferAction a;
 int r;

 e_buffer_step_begin(b);
 r = e_buffer_action_begin(&a, b, y0, y1, point, what);
 if (r == E_BUFFER_OK)
 {
  pieces(a.shell, e_window_screen(a.shell->f),a.y0 - a.g_top, plan);
  r = e_buffer_action_commit(&a);
 }
 e_buffer_step_end(b);
 return(r);
}

/**
 * e_edit_action_row - The row an action at the cursor's row @y works on.
 *
 * The cursor can stand on the row past the last one (a deletion that took
 * the last row); the action then works on the last row and the piece opens
 * the row it needs on the copy, as it would on the user's text.
 */
static int e_edit_action_row(BUFFER *b, int y)
{
 if (y >= b->mxlines)
  return(b->mxlines - 1);
 return(y);
}

/**
 * e_line_spot - The place @off bytes into the line that starts at row @row,
 * on whatever row it stands now; where one row ends and the line goes on, the
 * start of the row below.
 *
 * What the user gets: an indent wider than the window is edited like any other.
 */
static POINT e_line_spot(BUFFER *b, int row, int off)
{
 POINT p;

 e_buffer_line_point(b, row, off, &p);
 return(p);
}

/**
 * e_record_cursor_in_line - Leave the cursor @off bytes into the line from row
 * @row, on the row where that byte is drawn, and have Ctrl-R bring it there.
 */
static void e_record_cursor_in_line(BUFFER *b, int row, int off)
{
 POINT at = e_line_spot(b, row, off);

 e_buffer_record_cursor_after(b, at.y, at.x);
}

/**
 * e_ins_blanks - Put @n blanks in at (@x, @y): the indent Tab, Backspace
 * and Enter with auto-indent write.
 */
static void e_ins_blanks(BUFFER *b, SCHIRM *s, int x, int y, int n)
{
 char *str = MALLOC(n * sizeof(char));
 int i;

 for (i = 0; i < n; i++)
  str[i] = ' ';
 e_ins_nchar(b, s, (unsigned char *)str, x, y, n);
 FREE(str);
}

/* What Tab with auto-indent does to the cursor's row, read before it is
   changed: the blanks behind the cursor it erases, then what it puts in. */
typedef struct {
 int erase;        /* 1: erase @erase_n bytes of the line at the cursor */
 int erase_n;
 int over_rows;    /* 1: the line stands on several rows and bytes of it go */
 int ins_tab;      /* 1: a TAB character goes in; 0: @ins_n blanks */
 int ins_n;
} ETabPlan;

/**
 * e_line_blank_from - How long is the line that starts at row @y, and are its
 * bytes from @off on all blanks?
 * @len: receives its length.
 */
static int e_line_blank_from(const BUFFER *b, int y, int off, int *len)
{
 ELineReader r = {y, 0};
 int k, byte, blank = 1;

 for (k = 0; (byte = e_line_byte(b, &r, k, NULL)) != E_LINE_BYTE_NONE; k++)
  if (k >= off && !isspace(byte))
   blank = 0;
 *len = k;
 return(blank);
}

/**
 * e_tab_a_ind_plan - Read what Tab with auto-indent will do on the cursor's
 * line of @b: the rows above give the indent the line takes.
 *
 * Every read happens before the first change, and the change on the
 * cursor's line moves no row above it, so the plan holds for the pieces
 * that follow.
 */
static void e_tab_a_ind_plan(BUFFER *b, ETabPlan *p)
{
 int a_indent = b->cn->autoindent;
 int line, x, cursor_col, do_auto_indent;
 int indent, off, len, blank_from;

 p->erase = 0;
 p->erase_n = 0;
 p->over_rows = 0;
 p->ins_tab = 1;
 p->ins_n = 1;

 /* If at the right of current pos there are only space chars, tab up to
    first nospace position (auto-indent pos) of previous lines. 
    Tail spaces of current line are erased.
    If left current pos there are only spaces and even if there
    are nospaces at the right, tab up to auto-indent pos.
    Otherwise, insert TAB char.
    The line is meant, on however many rows the window shows it: its indent
    and its tail spaces, not those of the cursor's row.
 */

 line = e_cursor_line(b, &off);
 indent = e_line_indent(b, line);
 blank_from = e_line_blank_from(b, line, off, &len);

 if (e_line_first(b, line, indent) != E_LINE_BYTE_NONE && off > indent)
 {
  /* nospace char before curr pos: are there none under and after it? */
  do_auto_indent = blank_from;
  p->erase = blank_from;
 }
 else
 {
  /* only space chars in front of the cursor */
  do_auto_indent = 1;
  p->erase = len > 0 && e_line_first(b, line, indent) == E_LINE_BYTE_NONE;
 }
 if (p->erase)
 {
  p->erase_n = len - off;
  p->over_rows = p->erase_n > 0 && wpe_row_is_continuation(b, line + 1);
 }

 if (!do_auto_indent)
  return;                       /* insert TAB char */

 /* the columns, not the bytes, are compared: a tab in the indent covers
    several columns and one byte */
 cursor_col = e_cursor_indent_col(b);
 x = e_tab_a_ind_above_col(b, line);

 if (cursor_col < x)
 {
  /* indent to x with spaces */
  p->ins_tab = 0;
  p->ins_n = x - cursor_col;
 }
 else if (cursor_col < (x + a_indent))
 {
  /* indent to x + a_indent with spaces */
  p->ins_tab = 0;
  p->ins_n = x + a_indent - cursor_col;
 }
}

/* e_indent_replace puts a TAB in, not blanks. */
#define E_INDENT_TAB 0

/**
 * e_indent_replace - Take @out bytes out at (@x, @y) of @b and put @blanks
 * blanks in there, or a TAB for E_INDENT_TAB: how Tab and Backspace indent a
 * line again.
 *
 * A last row with no line break goes with its last byte, and the new indent
 * would have no row to go in: there it goes in first, behind the old one.
 */
static void e_indent_replace(BUFFER *b, SCHIRM *s, int x, int y, int out, int blanks)
{
 unsigned char tab = '\t';
 int put_first = out > 0 && x == 0 && out >= wpe_row_len(b, y) && y == b->mxlines - 1 &&
                 !wpe_row_ends_line(b, y);
 int at = x, cursor_x;

 if (put_first)
 {
  at = x + out;
  e_buffer_cursor_set(b, y, at);
 }
 else if (out > 0)
  e_del_nchar(b, s, x, y, out);
 if (blanks == E_INDENT_TAB)
  e_ins_nchar(b, s, &tab, at, y, 1);
 else
  e_ins_blanks(b, s, at, y, blanks);
 if (!put_first)
  return;
 cursor_x = b->b.x - out;
 e_del_nchar(b, s, x, y, out);
 e_buffer_record_cursor_after(b, y, cursor_x);
}

/**
 * e_line_take_out - Take @n bytes of the line that starts at row @line out,
 * from its byte @off on, over however many rows they stand.
 */
static void e_line_take_out(BUFFER *b, SCHIRM *s, int line, int off, int n)
{
 int take;
 POINT at;

 for (; n > 0; n -= take)
 {
  at = e_line_spot(b, line, off);
  take = wpe_row_len(b, at.y) - at.x;
  if (wpe_row_ends_line(b, at.y))
   take++;                       /* the line break counts when @n reaches it */
  if (take > n)
   take = n;
  if (take <= 0 || e_del_nchar(b, s, at.x, at.y, take) == E_CHAR_REFUSED)
   break;
 }
}

/**
 * e_tab_line_pieces - e_tab_a_ind_pieces for a line on several rows: the
 * indent goes in first, so the line always has a row, then the blanks behind
 * it go.
 */
static void e_tab_line_pieces(BUFFER *b, SCHIRM *s, const ETabPlan *p)
{
 int off, line = e_cursor_line(b, &off), put = p->ins_n;
 unsigned char tab = '\t';
 POINT at = e_line_spot(b, line, off);

 if (p->ins_tab)
  e_ins_nchar(b, s, &tab, at.x, at.y, 1);
 else
  e_ins_blanks(b, s, at.x, at.y, put);
 e_line_take_out(b, s, line, off + put, p->erase_n);
 e_record_cursor_in_line(b, line, off + put);
}

/**
 * e_tab_a_ind_pieces - Erase the blanks behind the cursor of @b and put the
 * indent or the TAB in, as @plan says.
 */
static void e_tab_a_ind_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 ETabPlan *p = plan;
 int out = 0, blanks = p->ins_n;

 if (p->over_rows)
 {
  e_tab_line_pieces(b, s, p);
  return;
 }
 if (p->erase)
  out = p->erase_n;
 if (p->ins_tab)
  blanks = E_INDENT_TAB;
 e_indent_replace(b, s, b->b.x, b->b.y, out, blanks);
 /* where what went in made the line wrap, the change did not end at the cursor */
 e_record_cursor_in_line(b, b->b.y, b->b.x);
}

/**
 * e_tab_a_ind - Tab with auto-indent: indent the line like the ones above.
 * @b: the buffer; @s: its screen.
 *
 * Erasing the blanks behind the cursor and putting the indent in are one
 * action: one Ctrl-U gives the line back as it was before the Tab, one
 * Ctrl-R indents it again.  When memory runs out, the line stays as it was
 * and the status row says so.
 * Return: the cursor's column, or E_CHAR_REFUSED when nothing changed.
 */
int e_tab_a_ind(BUFFER *b, SCHIRM *s)
{
 ETabPlan p;
 int y = e_edit_action_row(b, b->b.y), from = y, off;

 e_tab_a_ind_plan(b, &p);
 if (p.over_rows)
  from = e_cursor_line(b, &off);
 if (e_edit_action_run(b, from, y, E_BUFFER_FAULT_INDENT, "the indent", e_tab_a_ind_pieces,
                       &p) != E_BUFFER_OK)
  return(E_CHAR_REFUSED);
 return(b->b.x);
}

/**
 * e_char_is_blank_at - Is the character at (@x, @y) a blank or a tab?
 *
 * A byte of text that is not ASCII is never a blank, so Backspace with
 * auto-indent over a Latin-1 letter or half of a cut character takes just
 * that byte.
 */
static int e_char_is_blank_at(BUFFER *b, int x, int y)
{
 if (e_char_bytes_at(b, x, y) != E_CHAR_ONE_BYTE)
  return(0);
 return(isspace(wpe_row_byte(b, y, x)) != 0);
}

/* The last deletion of Backspace with auto-indent takes the character at
   the cursor, however many bytes it has. */
#define E_DEL_A_IND_CHAR (-1)

/**
 * e_indent_above - The column where the text of the nearest line above row
 * @y starts, of those that start no further right than column @col.
 *
 * What Backspace with auto-indent goes back to.  A blank line, a '#' line and
 * a row that goes on with the line of the row above are not looked at.
 * Return: the column, or -1 when no line above starts there.
 */
static int e_indent_above(const BUFFER *b, int y, int col)
{
 int row, k, first, found;

 for (row = y - 1; row >= 0; row--)
 {
  if (wpe_row_is_continuation(b, row))
   continue;
  k = e_line_indent(b, row);
  first = e_line_first(b, row, k);
  found = e_line_indent_col(b, row, k);
  if (first != E_LINE_BYTE_NONE && first != '#' && found <= col)
   return(found);
 }
 return(-1);
}

/** e_cursor_line - The row the cursor's line starts on, and in @off the byte of the line the cursor stands at. */
static int e_cursor_line(const BUFFER *b, int *off)
{
 POINT at = b->b;

 return(e_buffer_line_place(b, &at, off));
}

/* What Backspace with auto-indent does to the cursor's row, read before it
   is changed. */
typedef struct {
 int in_line;      /* 1: the cursor is in an indent that runs on below the line's first row */
 int blanks_kept;  /* then: the blanks the line is to begin with, */
 int bytes_gone;   /* in the place of this many of its first bytes, */
 int cursor_at;    /* and the byte of the line the cursor ends on */
 int take_at;      /* when that indent has no tab to turn into blanks: the
                      byte of the line @bytes_gone bytes go from, else -1 */
 int reindent;     /* 1: the indent's tabs become blanks first */
 int del0;         /* the bytes deleted at column 0 for that */
 int blanks;       /* the blanks put back there */
 int x;            /* the column of the last deletion */
 int n;            /* its bytes, or E_DEL_A_IND_CHAR */
 int taken;        /* the bytes the last deletion took, once made */
} EDelAIndPlan;

/**
 * e_cursor_in_indent - Is the cursor of @b, @off bytes into the line that
 * starts at row @line, inside that line's indent?
 *
 * The line break of a line of blanks counts, so Backspace below such a line
 * does the same however many rows show it.
 */
static int e_cursor_in_indent(BUFFER *b, int line, int off)
{
 int k = e_line_indent(b, line);

 if (off != k)
  return(off < k);
 return(e_line_first(b, line, k) == E_LINE_BYTE_NONE && e_char_is_blank_at(b, b->b.x, b->b.y));
}

/**
 * e_del_a_ind_plan - Read what Backspace with auto-indent will do on the
 * cursor's row of @b: the rows above give the indent the line goes back to.
 *
 * The pieces change only the cursor's line, so the rows above read here are
 * the rows the line is indented like, a '#' line or a far indent between
 * them included.  On a row that goes on with the line above, Backspace takes
 * one character, unless the line's indent reaches the cursor there.
 */
static void e_del_a_ind_plan(BUFFER *b, EDelAIndPlan *p)
{
 int i = 1, j = -1, k, x = b->b.x, y = b->b.y, line, off, col, above;

 p->in_line = 0;
 p->reindent = 0;
 p->del0 = 0;
 p->blanks = 0;
 if (y > 0 && !wpe_row_is_continuation(b, y))
 {
  for (i = 0; i < wpe_row_len(b, y) && i < x && isspace(wpe_row_byte(b, y, i)); i++)
   ;
  if (i == x && e_char_is_blank_at(b, x, y))
  {
   for (j = 0, i = 0; j <= x; j++)
    i = wpe_row_byte(b, y, j) == '\t' ? (i / b->cn->tabn + 1) * b->cn->tabn : i + 1;
   if (i != j)
   {
    p->reindent = 1;
    p->del0 = j;
    p->blanks = i;
    x = i - 1;
   }
   k = e_indent_above(b, y, x);
   j = k < 0 ? -1 : 0;
   if (k >= 0)
   {
    i = x - k + 1;
    x = k;
   }
   else
    x = 0;
  }
 }
 p->x = x;
 p->n = i;
 if (j < 0)
  p->n = E_DEL_A_IND_CHAR;
 /* Below the first row, and where tabs that become blanks can carry the indent past it,
    the line is indented as one, not the row. */
 if (!wpe_row_is_continuation(b, y) && !p->reindent)
  return;
 line = e_cursor_line(b, &off);
 if (line == 0 || !e_cursor_in_indent(b, line, off))
  return;
 col = e_line_indent_col(b, line, off + 1) - 1;
 above = e_indent_above(b, line, col);
 p->in_line = 1;
 p->blanks_kept = above < 0 ? col : above;
 p->bytes_gone = off + 1;
 p->cursor_at = above < 0 ? 0 : above;
 p->take_at = -1;
 if (col != off)
  return;                       /* a tab covers several columns: blanks take the indent's place */
 p->take_at = p->cursor_at;     /* a column a byte: the bytes go and the others stay, as on one row */
 p->bytes_gone = above < 0 ? 1 : off - above + 1;
}

/**
 * e_del_a_ind_line_pieces - Give the cursor's line of @b the indent @p says,
 * over however many rows the old one runs.
 *
 * The blanks it already begins with stay; the rest of what is kept goes in
 * behind them before the old bytes go, so the line always has a row.
 */
static void e_del_a_ind_line_pieces(BUFFER *b, SCHIRM *s, EDelAIndPlan *p)
{
 int off, line = e_cursor_line(b, &off), lead = 0;
 ELineReader r = {line, 0};
 POINT at;

 if (p->take_at >= 0)
 {
  e_line_take_out(b, s, line, p->take_at, p->bytes_gone);
  e_record_cursor_in_line(b, line, p->cursor_at);
  p->taken = p->bytes_gone;
  return;
 }
 while (lead < p->blanks_kept && lead < p->bytes_gone && e_line_byte(b, &r, lead, NULL) == ' ')
  lead++;
 if (p->blanks_kept > lead)
 {
  at = e_line_spot(b, line, lead);
  e_ins_blanks(b, s, at.x, at.y, p->blanks_kept - lead);
 }
 e_line_take_out(b, s, line, p->blanks_kept, p->bytes_gone - lead);
 e_record_cursor_in_line(b, line, p->cursor_at);
 p->taken = p->bytes_gone - lead;
}

/**
 * e_del_a_ind_pieces - Turn the indent's tabs of the cursor's row of @b
 * into blanks when @plan says so, then make the deletion it names.
 */
static void e_del_a_ind_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 EDelAIndPlan *p = plan;

 if (p->in_line)
 {
  e_del_a_ind_line_pieces(b, s, p);
  return;
 }
 if (p->reindent)
  e_indent_replace(b, s, 0, b->b.y, p->del0, p->blanks);
 e_buffer_cursor_set(b, b->b.y, p->x);
 p->taken = p->n;
 if (p->n == E_DEL_A_IND_CHAR)
  p->taken = e_char_bytes_at(b, b->b.x, b->b.y);
 e_del_nchar(b, s, b->b.x, b->b.y, p->taken);
}

/**
 * e_del_a_ind - Backspace with auto-indent.
 * @b: the buffer; @s: its screen.
 *
 * Inside the indent, with the cursor among the leading blanks, the line is
 * re-indented like the last line that started before the cursor: its tabs
 * become blanks and the blanks past that line's indent go.  Those pieces
 * are one action: one Ctrl-U gives the line back as it was before the
 * Backspace, one Ctrl-R deletes again.  When memory runs out the line stays
 * as it was and the status row says so.
 * Elsewhere, and over a character that is not a blank (the first letter
 * after the indent, a character of several bytes), Backspace takes the
 * whole character at the cursor, as it does without auto-indent.
 * Return: how many bytes the last deletion took, or E_CHAR_REFUSED when
 * nothing changed.
 */
int e_del_a_ind(BUFFER *b, SCHIRM *s)
{
 EDelAIndPlan p;
 int y = e_edit_action_row(b, b->b.y), from = y, off;

 e_del_a_ind_plan(b, &p);
 if (p.in_line)
  from = e_cursor_line(b, &off);
 if (e_edit_action_run(b, from, y, E_BUFFER_FAULT_INDENT, "the deletion", e_del_a_ind_pieces,
                       &p) != E_BUFFER_OK)
  return(E_CHAR_REFUSED);
 return(p.taken);
}

/**
 * e_backspace_a_ind - Backspace in a window that indents by itself, the
 * key having moved the cursor of @b onto what it deletes.
 * @at_key: where the cursor was when the key came.
 *
 * Refused (memory ran out), the text is unchanged and so is the cursor:
 * the user sees nothing move, and the status row says why.
 */
static void e_backspace_a_ind(BUFFER *b, SCHIRM *s, POINT at_key)
{
 if (e_del_a_ind(b, s) == E_CHAR_REFUSED)
  e_buffer_cursor_set(b, at_key.y, at_key.x);
}

/**
 * e_car_a_ind_width - How far Enter indents the line it makes when it
 * breaks row @y at byte @head_len.
 *
 * The line above the new one is the head the break leaves: row @y's first
 * @head_len bytes, and the rows above it when the line runs over several,
 * whose first row holds the indent.  A '#' line takes the indent from the
 * line above it, and a '{' that ends the line gives one column less.  Read on
 * the user's text before the break, so every line above counts, however far
 * up.
 * Return: the blanks to put in, 0 for none.
 */
static int e_car_a_ind_width(BUFFER *b, int y, int head_len)
{
 int i, j = y + 1, k;
 ELineReader at, at_col;        /* for byte @k, and for the byte of column @i */
 POINT head;

 head.y = y;
 head.x = head_len;
 do
 {
  j--;
  while (wpe_row_is_continuation(b, j))
   j--;
  at.y = at_col.y = j;
  at.before = at_col.before = 0;
  for (i = 0, k = 0; isspace(e_line_byte(b, &at, k, &head)) || e_line_byte(b, &at_col, i, &head) == '{'; k++)
   i = e_line_byte(b, &at, k, &head) == '\t' ? (i / b->cn->tabn + 1) * b->cn->tabn : i + 1;
 } while (j > 0 && e_line_byte(b, &at, k, &head) == '#');
 if (k > 0 && e_line_byte(b, &at, k, &head) == E_LINE_BYTE_NONE && e_line_byte(b, &at, k - 1, &head) == '{')
  i--;
 return(i);
}

/**
 * e_blk - Write blanks over a run of cells.
 * @anz: how many; @xa, @ya: the first cell; @col: the colour.
 *
 * What the user gets: a row written anew, as the bottom row is for each line
 * said on it, keeps nothing of the row before; the outlines of its buttons go
 * with its text, where the display draws outlines.
 */
int e_blk(int anz, int xa, int ya, int col)
{
 e_drop_outlines(xa, ya, anz);
 for (anz--; anz >= 0 ; anz--)
  e_pr_char(xa+anz, ya, ' ', col);
 return(anz);
}

/**
 * e_char_count_change - Count @n changed characters toward the window's
 * modified mark.
 * @b: the buffer written.
 *
 * The mark lands on the window that owns the buffer, never on the one on
 * top, and a view the editor writes (Messages, a man page) never reads as
 * modified.
 */
static void e_char_count_change(BUFFER *b, int n)
{
 if (b->f != NULL && b->history == E_BUFFER_HISTORY_FULL)
  b->f->save += n;
}

/**
 * e_char_row_missing - Is there no row at @y for @n bytes to go into?
 * @b: the buffer; @what: what the status row names if memory runs out.
 *
 * A deletion that emptied the last row of the text took the row with it,
 * and the change that puts text back there (Undo of Ctrl-T on the last
 * word, the replacement Search > Replace writes where it deleted) names
 * the row it was on.  The owner opens that row again, so the text goes
 * back on a line of its own and never into memory the row no longer has.
 * Nothing to put there needs no row.
 * Return: 1 when the change must not go on (nothing was written).
 */
static int e_char_row_missing(BUFFER *b, int y, int n, const char *what)
{
 int r;

 if (y < b->mxlines)
  return(0);
 if (n <= 0)
  return(1);
 r = e_buffer_open_row(b, y);
 if (r == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, what);
 return(r != E_BUFFER_OK);
}

/**
 * e_char_change_open - Open the bracket that records one text change of a
 * character primitive for Ctrl-U.
 * @y, @x: where the change starts; @n_out, @n_in: bytes it takes out and
 * puts in; @change: 'a' typed, 'r' deleted.
 *
 * The user's Undo gives back the rows the change found, wrapped as they were.
 * When memory cannot keep that record the change is not made and the status
 * row says so, so Undo never has a hole in it.
 * Return: E_BUFFER_OK to go on; else the code the owner gave (E_BUFFER_NOMEM
 * or E_BUFFER_RANGE) and the primitive must refuse (nothing changed).
 */
static int e_char_change_open(BUFFER *b, int y, int x, int n_out, int n_in, int change)
{
 int r = e_buffer_change_begin(b, y, x, n_out, n_in, change);

 if (r == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the undo record");
 return(r);
}

/**
 * e_char_change_close - Close the bracket of a change that was made and
 * count its @n bytes toward the window's modified mark.
 *
 * A change that left every row as it found it counts nothing, so a window
 * does not read as modified for a key that changed no byte.
 */
static void e_char_change_close(BUFFER *b, int n)
{
 if (e_buffer_change_end(b) != E_BUFFER_CHANGE_NONE)
  e_char_count_change(b, n);
}

/**
 * e_car_ret_split - Break the line at the cursor, without auto-indent.
 * @b: the buffer; @s: its screen.
 *
 * The line break the user typed, and what Undo of a joined line puts back:
 * the line keeps its breakpoint and the text behind the cursor moves down
 * with its marks.  At the end of a row without a line break the row gets
 * its break and the row below becomes a line of its own, a full row of
 * Max. Columns bytes included.  Undo never indents again, so Redo of an
 * undone Enter gives the same text.  Return: E_BUFFER_OK, or E_BUFFER_NOMEM
 * when the line could not be split, E_BUFFER_LOCKED in a window the user
 * cannot change (nothing changed either way, the status row says so).
 */
int e_car_ret_split(BUFFER *b, SCHIRM *s)
{
 return(e_car_ret_split_open(b, s, 0));
}

/**
 * e_car_ret_at_text_end - Is the cursor at the end of a last line that has no
 * line break?
 */
static int e_car_ret_at_text_end(BUFFER *b)
{
 return(b->b.y == b->mxlines - 1 && b->b.x >= wpe_row_len(b, b->b.y) && !wpe_row_ends_line(b, b->b.y));
}

/**
 * e_car_ret_split_open - e_car_ret_split, and with @opens the user's Enter at
 * the end of a last line that has no line break: the line gets its break and
 * an empty line opens below it, as at the end of any other last line.
 */
static int e_car_ret_split_open(BUFFER *b, SCHIRM *s, int opens)
{
 int x = b->b.x, y = b->b.y, r;
 unsigned at_end = 0;

 (void) s;
 if (opens)
  opens = e_car_ret_at_text_end(b);
 if (opens || (x == wpe_row_len(b, y) && wpe_row_is_continuation(b, y + 1)))
  at_end = e_buffer_markers_at(b, y, x);      /* they go down with the character behind the break */
 if (e_buffer_change_refused(b))
  return(E_BUFFER_LOCKED);
 r = e_char_change_open(b, y, x, 0, 1 + opens, 'a');
 if (r != E_BUFFER_OK)
  return(r);
 if (e_char_row_missing(b, y, 1, "a line break"))
 {
  e_buffer_change_end(b);
  return(E_BUFFER_RANGE);
 }
 r = e_buffer_split_line(b, y, x, E_BUFFER_STEP_COVERED, E_BUFFER_HEAD_WR);
 if (r == E_BUFFER_OK && opens)
  r = e_buffer_insert_blank(b, y + 1, E_BUFFER_STEP_COVERED);
 if (r != E_BUFFER_OK)
 {
  e_buffer_change_refuse(b);
  if (r == E_BUFFER_NOMEM)
   wpe_buffer_say_nomem(b, "a line break");
  else
   wpe_buffer_say_shape(b, "a line break");
  return(r);
 }
 if (y < b->mxlines - 1)
  e_buffer_cursor_set(b, y + 1, 0);
 e_buffer_markers_put_at(b, at_end, y + 1, 0);
 e_char_change_close(b, 1 + opens);
 return(E_BUFFER_OK);
}

/* f->flg: the window indents automatically (a program's text). */
#define E_FLG_AUTO_INDENT 1

/**
 * e_window_auto_indents - Does window @f indent a new line by itself?
 *
 * Read from the user's window, never from the owner's copy the pieces run
 * on, which has no settings of its own.
 */
static int e_window_auto_indents(FENSTER *f)
{
 return(f != NULL && (f->flg & E_FLG_AUTO_INDENT) != 0);
}

/**
 * e_car_ret_head_len - How many bytes of the cursor's row of @b Enter
 * leaves above the new line: the bytes before the cursor.
 */
static int e_car_ret_head_len(BUFFER *b)
{
 if (b->b.x > wpe_row_len(b, b->b.y))
  return(wpe_row_len(b, b->b.y));
 return(b->b.x);
}

/* What Enter does, read from the user's text before it is changed. */
typedef struct {
 int indent;       /* the blanks the new line is indented by */
 int trim_above;   /* when the cursor's line holds only the indent a previous
                      Enter left (Options: Trim): how many of its rows are
                      above the cursor's, else -1 */
 int trim_below;   /* and how many are below it */
} ECarRetPlan;

/**
 * e_car_ret_pieces - Take the indent a previous Enter left off the cursor's
 * line when @plan says it is still only that, break the line at the cursor
 * and, when the break was made, indent the new line by the blanks @plan
 * counts.
 *
 * A last row with no line break goes with its last byte, and Enter would
 * have no row to break: there the break is made first, and the indent comes
 * off the row above the new one.
 */
static void e_car_ret_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 ECarRetPlan *p = plan;
 int first = b->b.y - p->trim_above, last = b->b.y + p->trim_below, y;
 int trims = p->trim_above >= 0 && wpe_row_len(b, last) > 0;
 int break_first = trims && last == b->mxlines - 1 && !wpe_row_ends_line(b, last);
 POINT at;

 if (trims && !break_first)
 {
  e_auto_indent_empty_line(b, s, first, last);
  e_buffer_cursor_set(b, first, 0);
 }
 if (break_first)
  e_buffer_cursor_set(b, last, wpe_row_len(b, last));
 if (e_car_ret_split_open(b, s, 1) != E_BUFFER_OK)
  return;
 if (break_first)
 {
  e_auto_indent_empty_line(b, s, first, last);
  e_buffer_cursor_set(b, first + 1, 0);
 }
 if (p->indent <= 0)
  return;
 y = b->b.y;
 e_ins_blanks(b, s, 0, y, p->indent);
 e_record_cursor_in_line(b, y, p->indent);
}

/**
 * e_auto_indent_pending_row - The row that ends a line which still holds only
 * the indent auto-indent put on it, in a window that takes such an indent off
 * again.
 * @b: the buffer.
 *
 * The indent is pending while nothing was typed on its line: its last row
 * still ends where the owner marked it (E_BUFFER_MARK_AUTO_INDENT), all its
 * rows are blanks and Options > Editor > Trim Auto-indent is on.  An indent
 * wider than the window stands on several rows.  A mark the owner could not
 * keep true (a change in the row, the row gone) is not set.
 * Return: the line's last row, or -1.
 */
static int e_auto_indent_pending_row(BUFFER *b)
{
 ELineReader r = {0, 0};
 POINT mark;
 int k, c;

 if (b->f == NULL || b->f->ed == NULL || !(b->f->ed->edopt & ED_TRIM_AUTO_INDENT))
  return(-1);
 mark = e_window_screen(b->f)->ai;
 if (!wpe_row_has(b, mark.y) || wpe_row_len(b, mark.y) != mark.x ||
     wpe_row_is_continuation(b, mark.y + 1))
  return(-1);
 r.y = e_auto_indent_first_row(b, mark.y);
 for (k = 0; (c = e_line_byte(b, &r, k, NULL)) != E_LINE_BYTE_NONE; k++)
  if (c != ' ' && c != '\t')
   return(-1);
 return(mark.y);
}

/** e_auto_indent_first_row - The row the line that holds row @y starts on. */
static int e_auto_indent_first_row(const BUFFER *b, int y)
{
 while (y > 0 && wpe_row_is_continuation(b, y))
  y--;
 return(y);
}

/**
 * e_auto_indent_empty_line - Take the blanks of the line on rows @first to
 * @last away, on however many rows they stand: the line is left as one empty
 * row @first (or goes, a last one with no line break).
 */
static void e_auto_indent_empty_line(BUFFER *b, SCHIRM *s, int first, int last)
{
 int y;

 for (y = first; y <= last; y++)
  e_del_nchar(b, s, 0, first, wpe_row_len(b, first));
}

/**
 * e_auto_indent_mark_new_line - Enter indented the line the cursor is on:
 * the owner remembers that indent, so it can be taken off again when the
 * cursor leaves the line with nothing typed on it.
 * @b: the buffer, its cursor at the end of the new indent; @indent: the
 * blanks Enter put in (0: none, nothing to remember).
 *
 * Only when Options > Editor > Trim Auto-indent is on.
 */
static void e_auto_indent_mark_new_line(BUFFER *b, int indent)
{
 int off = 0;

 if (b->f == NULL || b->f->ed == NULL || !(b->f->ed->edopt & ED_TRIM_AUTO_INDENT))
  return;
 if (indent > 0)
  (void) e_cursor_line(b, &off);
 if (indent > 0 && off == indent)
  e_buffer_mark_set(b, E_BUFFER_MARK_AUTO_INDENT, b->b.y, b->b.x);
 else
  e_buffer_mark_unset(b, E_BUFFER_MARK_AUTO_INDENT);
}

/**
 * e_auto_indent_key_begin - A key is about to be handled in window @f: note
 * where the cursor is, for an Undo of what the key does, and open the Undo step
 * the key and the taking off of a pending indent share.
 *
 * Nothing is opened when no auto-indent is pending, which is almost always.
 */
static void e_auto_indent_key_begin(FENSTER *f, EAutoIndentStep *step)
{
 step->b = NULL;
 step->keyed = e_window_text(f);
 e_buffer_key_begin(step->keyed);
 if (e_auto_indent_pending_row(e_window_text(f)) < 0)
  return;
 e_buffer_step_begin(e_window_text(f));
 step->b = e_window_text(f);
}

/**
 * e_auto_indent_window_has - Does the editor still have a window on buffer
 * @b?  A key can close the window it came from.
 */
static int e_auto_indent_window_has(ECNT *e, BUFFER *b)
{
 int i;

 for (i = 1; i <= e->mxedt; i++)
  if (e_window_text(e->f[i]) == b)
   return(1);
 return(0);
}

/**
 * e_auto_indent_key_close - Close the key's step without taking an indent
 * off: the key left the loop before it was handled (a scroll, a refused
 * edit, a key that went to another window).
 */
static void e_auto_indent_key_close(ECNT *e, EAutoIndentStep *step)
{
 if (step->b != NULL && e_auto_indent_window_has(e, step->b))
  e_buffer_step_end(step->b);
 step->b = NULL;
 if (step->keyed != NULL && e_auto_indent_window_has(e, step->keyed))
  e_buffer_key_end(step->keyed);
 step->keyed = NULL;
}

/**
 * e_auto_indent_key_done - The key was handled: take the pending indent off
 * if the key left its line, fill the rows of the lines the key changed, then
 * close the key's step.
 * Return: 1 when an indent went (the end mark of the now empty line moves to its
 * first column) or rows were wrapped again, so they have to be drawn; else 0.
 */
static int e_auto_indent_key_done(ECNT *e, EAutoIndentStep *step)
{
 FENSTER *f = e->f[e->mxedt];
 int taken = 0, filled = 0;

 if (step->b != NULL && e_window_text(f) == step->b)
  taken = e_auto_indent_take_off(step->b, e_window_screen(f));
 if (step->keyed != NULL && e_window_text(f) == step->keyed && !e_paste_text_streams())
  filled = e_buffer_key_settle(step->keyed);
 e_auto_indent_key_close(e, step);
 return(taken || filled);
}

/**
 * e_key_leaves - The key was handled: what stood only as long as the cursor was
 * there goes when it has left, the unused indent of its line and the mark an
 * Undo put on the text it brought back.
 * Return: 1 when something went, so the window has to be drawn; else 0.
 */
static int e_key_leaves(ECNT *e, BUFFER *b, EAutoIndentStep *step)
{
 int indent = e_auto_indent_key_done(e, step);
 int sign = e_buffer_block_sign_end(b);

 return(indent || sign);
}

/**
 * e_auto_indent_take_off - The key left the line auto-indent indented: the
 * indent goes, if nothing was typed on it.
 * @b: the buffer; @s: its screen.
 *
 * Called after every key while an indent is pending.  The cursor still on
 * the line keeps the indent (the user may type there); once it stands on
 * another line the line is emptied, inside the key's own step, so one Ctrl-U
 * brings the indent back with the key's move.  A last row with no line break
 * goes with its indent; the cursor stays where the key put it.  When the key
 * changed the text too (Duplicate Line), a block marked then is the step's:
 * Ctrl-U and Ctrl-R give it back, not the run of text they bring.  So are the
 * places of the cursor, when the key named them (Ctrl-K I).
 * Return: 1 when the row was emptied, else 0.
 */
static int e_auto_indent_take_off(BUFFER *b, SCHIRM *s)
{
 int y = e_auto_indent_pending_row(b), first;
 int cursor_y = b->b.y, cursor_x = b->b.x;

 if (y < 0)
  return(0);
 first = e_auto_indent_first_row(b, y);
 if (cursor_y >= first && cursor_y <= y)
  return(0);
 e_buffer_mark_unset(b, E_BUFFER_MARK_AUTO_INDENT);
 if (wpe_row_len(b, y) == 0)
  return(0);
 e_auto_indent_empty_line(b, s, first, y);
 if (cursor_y > y)
  cursor_y -= y - first;            /* the line stands on one row now */
 if (wpe_row_has(b, cursor_y))
  e_buffer_cursor_set(b, cursor_y, cursor_x);
 e_buffer_cursor_view_grow(b);
 if (e_buffer_step_pieces(b) > 1 && s != NULL && !e_block_marks_nothing(b, s))
  e_buffer_selection_block_keep(b, e_buffer_step_pieces(b));
 return(1);
}

/**
 * e_break_settle - A break was put in in front of the cursor's line: fill the
 * rows of the new line, and then those at the end of the line above, whose
 * last word may have become short enough for the row before it.
 *
 * What the user gets: Return inside a wrapped paragraph leaves no row that
 * ends early.  The lines of a paste into the terminal come through here one by
 * one, and are left alone: each would wrap the rest of the paragraph again.
 */
static void e_break_settle(BUFFER *b)
{
 int y = b->b.y;

 if (e_paste_text_streams())
  return;
 (void) e_wrap_settle(b, y, y);
 if (y > 0)
  (void) e_wrap_settle(b, y - 1, y - 1);
}

/**
 * e_car_ret - Enter: break the line at the cursor, then auto-indent.
 * @b: the buffer; @s: its screen.
 *
 * The break and its indent are one action: one Ctrl-U takes both back.
 * When memory runs out for either, the line stays as it was and the status
 * row says so.  Whether the new line is indented is the user's window's
 * setting, and how far is read from the lines above before the break.
 *
 * The start of a wrapped row is the end of the row above it, and the break
 * goes in there: no empty row shows that the file does not have.
 * Return: the cursor's new line.
 */
int e_car_ret(BUFFER *b, SCHIRM *s)
{
 ECarRetPlan plan;
 POINT before = b->b;
 int y, top, pending, at_wrap = (before.x == 0 && wpe_row_is_continuation(b, before.y));

 if (at_wrap)
 {
  e_buffer_cursor_set(b, before.y - 1, wpe_row_len(b, before.y - 1));
  e_buffer_block_ends_to_cursor(b, &before);     /* so the break falls on the side it falls on in one row */
 }
 y = e_edit_action_row(b, b->b.y);
 top = y;
 plan.indent = 0;
 plan.trim_above = -1;
 plan.trim_below = 0;
 if (e_window_auto_indents(b->f) && !e_paste_text_streams() && b->b.y < b->mxlines)
  plan.indent = e_car_a_ind_width(b, b->b.y, e_car_ret_head_len(b));
 pending = e_auto_indent_pending_row(b);
 if (pending >= 0 && b->b.y <= pending && b->b.y >= e_auto_indent_first_row(b, pending))
 {
  top = e_auto_indent_first_row(b, pending);
  plan.trim_above = b->b.y - top;
  plan.trim_below = pending - b->b.y;
 }
 e_buffer_step_begin(b);
 if (e_edit_action_run(b, top, y, E_BUFFER_FAULT_ENTER, "a line break", e_car_ret_pieces,
                       &plan) == E_BUFFER_OK)
  e_auto_indent_mark_new_line(b, plan.indent);     /* the rows of both lines are filled as the key ends */
 else if (at_wrap)
  e_buffer_cursor_set(b, before.y, before.x);
 e_buffer_step_end(b);
 return(b->b.y);
}

/* ---- the selection block mode (Options > Editor > SelEction blocK) ----

   With the mode on, the block the user marked is a selection: a move
   without Shift collapses it, and typing, Enter, Tab inside one line,
   Delete and Backspace replace or delete it as one Undo step.  The whole
   step runs through e_edit_action_run, so a replacement the owner could not
   make leaves the text, the cursor and the selection exactly as they were. */

/* The character a Tab puts in the text. */
#define E_TAB_CHAR '\t'

/* What takes the selection's place once its text is deleted. */
#define E_SEL_PIECE_NONE   0   /* Delete and Backspace: nothing */
#define E_SEL_PIECE_TEXT   1   /* a typed character or a Tab */
#define E_SEL_PIECE_BREAK  2   /* Enter */

/* The words the status row uses when a replacement could not be made. */
#define E_SEL_WHAT_REPLACE "the replacement of the selection"
#define E_SEL_WHAT_DELETE  "the deletion of the selection"

/* A selection replacement, read before anything changes. */
typedef struct {
 POINT begin, end;                      /* the selection, on the user's rows */
 int piece;                             /* E_SEL_PIECE_* */
 unsigned char text[E_UTF8_CHAR_MAX];   /* E_SEL_PIECE_TEXT: its bytes */
 int n;
 int indent;                            /* E_SEL_PIECE_BREAK: the new line's blanks */
} ESelReplacePlan;

/**
 * e_selection_bounds - The selection of window @f, when it has one.
 * @begin, @end: receive the selection's ends, the end inside the text.
 *
 * A selection exists when the window is in selection mode and its block
 * holds at least one character.
 * Return: 1 and the ends, or 0.
 */
static int e_selection_bounds(FENSTER *f, POINT *begin, POINT *end)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

 if (!(f->ed->edopt & ED_BLOCK_SELECTION) || b->mxlines < 1)
  return(0);
 if (s->mark_begin.y < 0 || s->mark_end.y < 0 || s->mark_begin.y >= b->mxlines)
  return(0);
 *begin = s->mark_begin;
 *end = s->mark_end;
 if (end->y >= b->mxlines)
 {
  end->y = b->mxlines - 1;
  end->x = wpe_row_len(b, end->y);
 }
 if (end->y < begin->y || (end->y == begin->y && end->x <= begin->x))
  return(0);
 return(1);
}

/**
 * e_selection_range - The selection of window @f a paste replaces, when it
 * has one: the same selection typing replaces.
 * Return: 1 and the ends in @begin and @end, or 0.
 */
int e_selection_range(FENSTER *f, POINT *begin, POINT *end)
{
 return(e_selection_bounds(f, begin, end));
}

/**
 * e_selection_active - Does window @f have a selection a key replaces?
 *
 * Typing, Enter, Delete and Backspace ask this first; a window outside the
 * selection mode, or with nothing marked, edits as it always did.
 */
static int e_selection_active(FENSTER *f)
{
 POINT begin, end;

 return(e_selection_bounds(f, &begin, &end));
}

/**
 * e_selection_takes_char - Does the typed character @c replace the
 * selection of window @f?
 *
 * Every character does; a Tab over several lines takes it too, to indent
 * them (e_selection_tab).
 */
static int e_selection_takes_char(FENSTER *f, int c)
{
 POINT begin, end;

 return(e_selection_bounds(f, &begin, &end));
}

/** e_sel_row_bytes - The bytes of row @y of @b, its line break included. */
static int e_sel_row_bytes(BUFFER *b, int y)
{
 if (wpe_row_ends_line(b, y))
  return(wpe_row_len(b, y) + 1);
 return(wpe_row_len(b, y));
}

/**
 * e_sel_span_bytes - How many bytes lie between the selection's ends, the
 * line breaks included, on a shell whose row 0 is row @top of the text.
 */
static int e_sel_span_bytes(BUFFER *b, const ESelReplacePlan *p, int top)
{
 int y0 = p->begin.y - top, y1 = p->end.y - top, y, n;

 if (y0 == y1)
  return(p->end.x - p->begin.x);
 n = e_sel_row_bytes(b, y0) - p->begin.x;
 for (y = y0 + 1; y < y1; y++)
  n += e_sel_row_bytes(b, y);
 return(n + p->end.x);
}

/**
 * e_sel_insert_piece - Put what replaces the selection in at the cursor of
 * the shell, which stands where the selection began.
 */
static void e_sel_insert_piece(BUFFER *b, SCHIRM *s, int top, ESelReplacePlan *p)
{
 ECarRetPlan breaking;

 if (p->piece == E_SEL_PIECE_TEXT)
 {
  if (e_ins_nchar(b, s, p->text, b->b.x, b->b.y, p->n) == E_CHAR_REFUSED)
   e_buffer_shell_refused(b);
 }
 else if (p->piece == E_SEL_PIECE_BREAK)
 {
  breaking.indent = p->indent;
  breaking.trim_above = -1;
  breaking.trim_below = 0;
  e_car_ret_pieces(b, s, top, &breaking);
 }
}

/**
 * e_sel_past_last_row - The selection was the whole of a last line with no
 * line break, and that row went with it: find where the action goes on.
 * @b: the shell; @piece: what comes in; @y, @x: in and out, the place.
 *
 * What the user gets: a letter typed over that line stands on a line of its
 * own again, as over any other line, and Delete leaves the cursor where the
 * text now ends.  Returns E_BUFFER_OK, or what refused the new row.
 */
static int e_sel_past_last_row(BUFFER *b, int piece, int *y, int *x)
{
 int r;

 if (piece != E_SEL_PIECE_NONE)
 {
  r = e_buffer_insert_blank(b, b->mxlines, E_BUFFER_STEP_NEW);
  if (r != E_BUFFER_OK)
   return(r);
  *y = b->mxlines - 1;
  *x = 0;
  return(E_BUFFER_OK);
 }
 *y = b->mxlines - 1;
 *x = wpe_row_len(b, *y);
 return(E_BUFFER_OK);
}

/**
 * e_sel_replace_pieces - Delete the selection's bytes row by row, then put
 * the replacement in where it began.
 *
 * Deleting the bytes up to a row's end takes its line break with them, and
 * the owner's deletion pulls the next row up into the place, so a selection
 * over many rows is a run of deletions at one place.  A piece the owner
 * refuses refuses the whole action.
 *
 * Enter over a selection that ends where a line starts leaves that line as it
 * was, below the new break, so its breakpoint stays on it.
 */
static void e_sel_replace_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 ESelReplacePlan *p = plan;
 int y = p->begin.y - top, x = p->begin.x;
 int left = e_sel_span_bytes(b, p, top), n;
 int line_stays = (p->piece == E_SEL_PIECE_BREAK && p->end.x == 0 &&
                   e_buffer_row_has_breakpoint(b, p->end.y - top));
 unsigned on_first_byte = e_buffer_markers_between(b, y, x, p->end.y - top, p->end.x);
 unsigned behind = e_buffer_markers_at(b, p->end.y - top, p->end.x);

 e_buffer_cursor_set(b, y, x);
 while (left > 0 && y < b->mxlines)
 {
  n = e_sel_row_bytes(b, y) - x;
  if (n == 0)                  /* at the end of a soft row: the text goes on in the next */
  {
   y++;
   x = 0;
   continue;
  }
  if (n > left)
   n = left;
  if (n < 0 || e_del_nchar(b, s, x, y, n) == E_CHAR_REFUSED)
   break;
  left -= n;
 }
 if (left > 0)
 {
  e_buffer_shell_refused(b);
  return;
 }
 if (y >= b->mxlines && e_sel_past_last_row(b, p->piece, &y, &x) != E_BUFFER_OK)
 {
  e_buffer_shell_refused(b);
  return;
 }
 e_buffer_cursor_set(b, y, x);
 e_sel_insert_piece(b, s, top, p);
 if (line_stays)
  e_buffer_breakpoint_hand_down(b, b->b.y);
 e_buffer_markers_put_at(b, on_first_byte, y, x);
 e_buffer_markers_put_at(b, behind, b->b.y, b->b.x);     /* what stood behind the selection stands behind the piece */
}

/**
 * e_span_replace - Replace the text between the two places of @p by its piece,
 * whole or not at all, inside the Undo step its caller has begun.
 * @what: the change in the user's words, for the status row when it is refused.
 *
 * The user's markers go with their text, and Ctrl-U knows their places,
 * whatever equal text stands beside them.
 * Return: 1 when it was made, 0 when it was refused and nothing changed.
 */
static int e_span_replace(BUFFER *b, ESelReplacePlan *p, const char *what)
{
 WpeMarkerCarry markers;

 e_buffer_markers_carry_begin(b, &p->begin, &p->end, &p->begin, E_BUFFER_MARKERS_CLOSE_UP, &markers);
 if (e_edit_action_run(b, p->begin.y, p->end.y, E_BUFFER_FAULT_REPLACE, what,
                       e_sel_replace_pieces, p) != E_BUFFER_OK)
  return(0);
 e_buffer_markers_carry_end(b, &markers);
 return(1);
}

/**
 * e_delete_from_cursor - Delete the text from the cursor of @b to @end, a later
 * place of its line, on however many rows it stands.
 * @was: where the cursor was when the key came; @what: the action, as the status
 * row names it when there is no memory for it.
 *
 * One Undo step, made whole or not at all: refused for memory, the text and the
 * cursor are as before the key.  One Ctrl-U gives the text back with the
 * cursor behind it, as after a deletion inside a row, one Ctrl-R takes it out
 * again.
 */
static void e_delete_from_cursor(BUFFER *b, SCHIRM *s, POINT end, const POINT *was, const char *what)
{
 ESelReplacePlan p;
 POINT behind = end, after;

 while (end.x == 0 && end.y > b->b.y && wpe_row_is_continuation(b, end.y))
 {
  end.y--;                        /* the start of a wrapped row is the end of the one above */
  end.x = wpe_row_len(b, end.y);
 }
 if (end.y == b->b.y)
 {
  if (end.x > b->b.x)
   e_del_nchar(b, s, b->b.x, b->b.y, end.x - b->b.x);
  return;
 }
 memset(&p, 0, sizeof p);
 p.begin = b->b;
 p.end = end;
 p.piece = E_SEL_PIECE_NONE;
 e_buffer_step_begin(b);
 if (e_span_replace(b, &p, what))
 {
  after = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &behind, &after);
  e_buffer_deleted_mark(b, e_buffer_step_pieces(b), &p.begin, &p.end);
 }
 else
  e_buffer_cursor_set(b, was->y, was->x);
 e_buffer_step_end(b);
}

/**
 * e_selection_run - Replace the selection of window @f by @piece, as one
 * Undo step that is made whole or not at all.
 * @text, @n: the bytes of E_SEL_PIECE_TEXT; @what: the change in the user's
 * words, for the status row when it is refused.
 *
 * Afterwards the block collapses to the cursor, still inside the step, so
 * one Ctrl-U gives back the text and the selection that was replaced, with the
 * cursor at the end of it where it was, whatever rows the text stands on; one
 * Ctrl-R puts the cursor where the change had left it.
 */
static void e_selection_run(FENSTER *f, int piece, const unsigned char *text, int n,
                            const char *what)
{
 BUFFER *b = e_window_text(f);
 POINT before = b->b, after;
 ESelReplacePlan p;

 if (!e_selection_bounds(f, &p.begin, &p.end))
  return;
 p.piece = piece;
 p.n = n;
 if (n > 0)
  memcpy(p.text, text, (size_t)n);
 p.indent = 0;
 if (piece == E_SEL_PIECE_BREAK && e_window_auto_indents(f))
  p.indent = e_car_a_ind_width(b, p.begin.y, p.begin.x);
 e_buffer_step_begin(b);
 if (e_span_replace(b, &p, what))
 {
  if (piece == E_SEL_PIECE_BREAK)
  {
   int pieces = e_buffer_step_pieces(b);

   e_break_settle(b);
   if (e_buffer_step_pieces(b) > pieces)
    e_selection_redo_ends_here(f, e_buffer_step_pieces(b));
  }
  e_buffer_block_between(b, E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
  e_buffer_selection_block_keep(b, e_buffer_step_pieces(b));   /* Ctrl-U marks what was selected */
  after = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before, &after);
  if (piece == E_SEL_PIECE_BREAK)
   e_auto_indent_mark_new_line(b, p.indent);
 }
 e_buffer_step_end(b);
}

/**
 * e_selection_type - A typed character (or a Tab) replaces the selection.
 * @c: the character as the key loop read it (a codepoint past ASCII).
 */
static void e_selection_type(FENSTER *f, int c)
{
 unsigned char u8[E_UTF8_CHAR_MAX];
 int n;

 if (c == E_TAB_CHAR)
 {
  e_selection_tab(f);
  return;
 }
 if (c < 0x80)
 {
  u8[0] = (unsigned char)c;
  n = 1;
 }
 else
  n = e_codepoint_to_utf8(c, u8);
 e_selection_run(f, E_SEL_PIECE_TEXT, u8, n, E_SEL_WHAT_REPLACE);
}

/** e_selection_break - Enter replaces the selection by a line break. */
static void e_selection_break(FENSTER *f)
{
 e_selection_run(f, E_SEL_PIECE_BREAK, NULL, 0, E_SEL_WHAT_REPLACE);
}

/** e_selection_delete - Delete and Backspace delete the selection only. */
static void e_selection_delete(FENSTER *f)
{
 e_selection_run(f, E_SEL_PIECE_NONE, NULL, 0, E_SEL_WHAT_DELETE);
}

/**
 * e_selection_tab - Tab with a selection inside one line replaces it by a
 * tab.  Over several lines it indents them, as Block > Indent (Ctrl-K I)
 * does, and the selection stays on them, so a user who selected lines and
 * pressed Tab gets them indented and not a tab typed over them.
 * Return: 1 when the key was taken, 0 for the ordinary Tab.
 */
static int e_selection_tab(FENSTER *f)
{
 POINT begin, end;
 unsigned char tab = E_TAB_CHAR;

 if (!e_selection_bounds(f, &begin, &end))
  return(0);
 if (wpe_line_first_row(e_window_text(f), begin.y) != wpe_line_first_row(e_window_text(f), end.y))
 {
  e_blck_to_right(f);
  return(1);
 }
 e_selection_run(f, E_SEL_PIECE_TEXT, &tab, 1, E_SEL_WHAT_REPLACE);
 return(1);
}

/**
 * e_selection_end - Pointing with the mouse ends the selection: the block
 * becomes empty at the cursor, a block Ctrl-K B left open included.  In a
 * window outside the selection mode nothing happens.
 */
void e_selection_end(FENSTER *f)
{
 if (f->ed->edopt & ED_BLOCK_SELECTION)
  e_buffer_block_between(e_window_text(f),E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
}

/**
 * e_selection_redo_ends_here - A paste in the selection mode leaves the cursor
 * after the pasted text and nothing selected; its Redo must leave the same.
 * @n: how many of the newest Undo records are the paste.
 */
void e_selection_redo_ends_here(FENSTER *f, int n)
{
 if (f->ed->edopt & ED_BLOCK_SELECTION)
  e_buffer_redo_view_keep(e_window_text(f), n);
}

/**
 * e_selection_collapse - A cursor key without Shift ends the selection a
 * Shift key or the mouse made.  A block Ctrl-K B started stays open, so the
 * user can move to where it ends and press Ctrl-K K.
 */
void e_selection_collapse(FENSTER *f)
{
 if (e_buffer_block_is_open(e_window_text(f)))
  return;
 e_selection_end(f);
}

/*   cursor placement */
/**
 * e_cursor_visual_adjust - The cells the characters of the cursor's row take
 * beyond one per byte, before the cursor of @f.
 *
 * What the user gets: the cursor stands on the character they see, however
 * many cells the tabs, controls, wide characters and the marks of a help
 * text before it take.  It is the buffer's own column of the cursor's byte,
 * so the painted cursor, a click and a drag of the scroll bar all count the
 * same columns as the painter draws.
 */
static int e_cursor_visual_adjust(FENSTER *f)
{
 BUFFER *b = e_window_text(f);

 return(e_buffer_col_of(b, b->b.y, b->b.x) - b->b.x);
}

/**
 * e_cursor_display_col - The screen column the cursor of @f is shown in, in
 * the text's own columns (before the window's scroll is taken off).
 *
 * What a drag of the scroll bar compares with the visible columns to tell
 * whether the cursor is still on screen: tabs, control characters and wide
 * characters make it differ from the byte column.
 */
int e_cursor_display_col(FENSTER *f)
{
 return(e_window_text(f)->b.x + e_cursor_visual_adjust(f));
}

static int e_cursor_in_viewport(FENSTER *f, int sx, int sy)
{
 return sx > f->a.x && sx < f->e.x && sy > f->a.y && sy < f->e.y;
}

/**
 * e_cursor_keep_on_text - Before the cursor is drawn, make sure it stands on
 * a place of the text.
 * @b: the buffer whose cursor is about to be painted.
 *
 * Every key, click and replay should put the cursor on a place through the
 * owner of the text; this is the last defence for a writer that did not.  A
 * cursor off the text or between the bytes of a character is put on the
 * nearest place (the start of that character), so the user never sees it
 * wrong, and it is traced.  The trace line is how a test sees the writer
 * that was missed.
 */
static void e_cursor_keep_on_text(BUFFER *b)
{
 int len = -1;

 if (e_buffer_cursor_fits(b))
  return;
 if (wpe_row_has(b, b->b.y))
  len = wpe_row_len(b, b->b.y);
 wpe_buffer_trace("buffer position off a glyph y=%d x=%d len=%d", b->b.y, b->b.x, len);
 e_buffer_cursor_set(b, b->b.y, b->b.x);
}

/**
 * e_row_lead - The cells the painter leaves at the head of row @y of window @f (the assistant pane's mark).
 *
 * The caret is drawn after them, on the letter the text has there.  0 for every other window.
 */
static int e_row_lead(FENSTER *f, int y)
{
#ifdef WPE_AI
 return wpe_ai_pane_row_lead(f, y);
#else
 (void)f;
 (void)y;
 return 0;
#endif
}

void e_cursor_pos_only(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int j, sx, sy;
 extern int cur_on;

 if (!DTMD_ISTEXT(f->dtmd)) return;
 e_cursor_keep_on_text(b);

 j = e_cursor_visual_adjust(f);
 b->cl = b->b.x + j;
 sx = f->a.x + b->b.x - s->c.x + j + 1 + e_row_lead(f, b->b.y);
 sy = f->a.y + b->b.y - s->c.y + 1;

 if (e_cursor_in_viewport(f, sx, sy))
  fk_locate(sx, sy);
 else
 {
  int visible = f->e.y - f->a.y - 1;
  e_buffer_cursor_set(b, s->c.y + visible / 2, 0);
  j = e_cursor_visual_adjust(f);
  b->cl = b->b.x + j;
  fk_locate(f->a.x + b->b.x - s->c.x + j + 1 + e_row_lead(f, b->b.y),
    f->a.y + b->b.y - s->c.y + 1);
 }
}

/** The cell the terminal's thumb was last drawn in, on each bar. */
static int e_thumb_cell_v = 0, e_thumb_cell_h = 0;

/**
 * e_window_thumb_axis - Draw the terminal's thumb of one bar of a window.
 * @x, @y, @n, @sw, @frb: the bar as e_mouse_bar draws it;
 * @total, @visible, @pos: the text's size along it, how much shows and the
 * first line (or column) shown;
 * @old_cell: where the thumb was drawn before.
 * Return: the cell the thumb is in now.
 *
 * The thumb sits where the view is, from the same geometry the graphical
 * bars and a drag use, so what the user drags is what the bar shows.
 */
static int e_window_thumb_axis(int x, int y, int n, int sw, int frb,
                               int total, int visible, int pos, int old_cell)
{
 int start, len;

 if (n < 3)
  return 1;
 wpe_thumb_geometry(1, n - 2, total, visible, pos,
                    WPE_THUMB_CELL, WPE_THUMB_CELL, &start, &len);
 e_thumb_draw(x, y, n, sw, frb, old_cell, start);
 return start;
}

/**
 * e_window_thumbs_show - Draw the thumbs of a text window's two bars where
 * its view is.
 * @f: a text window.
 *
 * Used after the view moved, by the cursor's repaint and by a thumb dragged
 * with the button held, so the terminal's thumb follows the view line by
 * line of travel and not only when the button comes up.
 */
void e_window_thumbs_show(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

 e_thumb_cell_v = e_window_thumb_axis(f->e.x, f->a.y + 1, f->e.y - f->a.y - 1,
   0, f->fb->em.fb, b->mxlines, f->e.y - f->a.y - 1, s->c.y, e_thumb_cell_v);
 e_thumb_cell_h = e_window_thumb_axis(f->a.x + 19, f->e.y, f->e.x - f->a.x - 20,
   1, f->fb->em.fb, b->mx.x, f->e.x - f->a.x - 1, s->c.x, e_thumb_cell_h);
}

/**
 * e_paint_after_close_box - Paint the window on top again once the quit that
 * a window manager's close request ran has been answered.
 *
 * The close request runs the quit's boxes inside the read of events, where the
 * loop that waits for a key does not paint.  Cancel gave the screen back as the
 * box saved it, with the window's bars as plain cells and no cursor.  The
 * frame, the bars and the cursor are drawn as a key would leave them, so a user
 * who gives the question up finds the screen whole.  Called by every display
 * that takes the close request in its event read (X11, Wayland).
 */
void e_paint_after_close_box(void)
{
 FENSTER *top;

 /* A close request that arrives while a box is open (the quit's own question,
    Find, a file dialog, an approval) is answered at once or asks over that box;
    either way the box is what is on the screen and what takes the next key, so
    nothing is painted over it: it is only shown again. */
 if (wpe_paint_modal_depth() > 0)
 {
  e_refresh();
  return;
 }
 if (WpeEditor == NULL || WpeEditor->mxedt < 1)
  return;
 top = WpeEditor->f[WpeEditor->mxedt];
 if (top == NULL || !e_window_is_text(top))
 {
  e_refresh();
  return;
 }
 e_ed_rahmen(top, 1);
 fk_cursor(1);                  /* the box hid it */
 e_cursor(top, 1);
 e_refresh();
}

/**
 * e_cursor_view - Keep the cursor on the text and move the window's view so
 * that it shows it.  Nothing is drawn.
 * @f: a text window; @adjust: receives the screen columns the cursor stands
 * away from its byte.
 * Return: 1 when the view moved and the window has to be drawn again.
 */
static int e_cursor_view(FENSTER *f, int *adjust)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int j;

 e_cursor_keep_on_text(b);
 j = *adjust = e_cursor_visual_adjust(f);
 if (b->b.y - s->c.y < 0 || b->b.y - s->c.y >= NUM_LINES_ON_SCREEN - 1 ||
   s->c.y < 0 || s->c.y >= b->mxlines ||
   b->b.x + j - s->c.x < 0 ||
   b->b.x + j- s->c.x >= NUM_COLS_ON_SCREEN - 1 )
 {
#if defined(UNIX)
      /*if(b->b.y - s->c.y < 0) s->c.y = b->b.y - (f->e.y - f->a.y)/2;
      else if(b->b.y - s->c.y >= f->e.y - f->a.y -1)
      s->c.y = b->b.y - (f->e.y - f->a.y)/2;*/
  if (b->b.y - s->c.y < -1)
  {
   s->c.y = b->b.y - (NUM_LINES_ON_SCREEN)/2;
  }
  else if (b->b.y - s->c.y == -1)
  {
   s->c.y -= 1;
  }
  else if (b->b.y - s->c.y > NUM_LINES_ON_SCREEN -1)
  {
   s->c.y = b->b.y - (NUM_LINES_ON_SCREEN)/2;
  }
  else if (b->b.y - s->c.y == NUM_LINES_ON_SCREEN -1)
  {
   s->c.y += 1;
  }
#else
  if (b->b.y - s->c.y < 0) s->c.y = b->b.y;
  else if (b->b.y - s->c.y >= NUM_LINES_ON_SCREEN -1)
   (s->c.y) = b->b.y - f->e.y + f->a.y + 2;
#endif
  if (s->c.y >= b->mxlines - 1) s->c.y = b->mxlines - 2 ;
  if (s->c.y < 0) s->c.y = 0 ;

  if (b->b.x + j - s->c.x < 0)
   (s->c.x) = b->b.x + j - (NUM_COLS_ON_SCREEN)/2 ;
  else if (b->b.x + j - s->c.x >= NUM_COLS_ON_SCREEN - 1)
   (s->c.x) = b->b.x + j - (NUM_COLS_ON_SCREEN)/2 ;
  if (s->c.x < 0) s->c.x = 0 ;
  else if (s->c.x >= wpe_row_len(b, b->b.y) + j) s->c.x = wpe_row_len(b, b->b.y) + j;
  return(1);
 }
 return(0);
}

/**
 * e_cursor_place - e_cursor without a drawing: the view follows the cursor as
 * it would, for a key of a paste whose paint comes later.
 * @f: a text window.
 */
static void e_cursor_place(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 int j;

 (void)e_cursor_view(f, &j);
 b->cl = b->b.x+j;
}

void e_cursor(FENSTER *f, int sw)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int j;

 if (!DTMD_ISTEXT(f->dtmd)) return;
 if (e_cursor_view(f, &j))
  e_schirm(f, sw);
 if (e_buffer_find_mark_erase_due(b))
 {
  e_schirm(f, sw);
  e_buffer_find_mark_erased(b);
 }
 else
  e_buffer_find_mark_shown(b);
 if (sw != 0)
  e_window_thumbs_show(f);
 b->cl = b->b.x+j;
 fk_locate(f->a.x+b->b.x-s->c.x+j+1+e_row_lead(f, b->b.y), f->a.y+b->b.y-s->c.y+1);
}

/**
 * e_del_line - Delete row @yd (Backspace on an empty line, a row a deletion
 * emptied).  Ctrl-Y, which takes a whole line, is e_delete_line_key.
 * @b: the buffer; @s: its screen (the owner keeps the window's own marks).
 *
 * One Ctrl-U brings the line back with its breakpoint, the cursor and the
 * block where they were; the only line of a file is undoable too.
 * Return: the number of lines left.
 */
static int e_del_line(int yd, BUFFER *b, SCHIRM *s)
{
 if (e_buffer_delete_lines(b, yd, 1, E_BUFFER_STEP_NEW) == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the line deletion");
 return(b->mxlines);
}

/**
 * e_char_record - Compose and keep the record of a character change.
 * Return: the record as kept (the cover's pocket), or NULL when covered,
 * on a view, or out of memory.
 */
static Undo *e_char_record(int sw, BUFFER *b, int x, int y, int n);

/**
 * e_del_pull_bytes - How many bytes of the soft row below row @y come up into row @y after a deletion left it
 * @kept bytes.
 * @b: the buffer; @y: the row, which goes on in the row below.
 *
 * What the user gets: the words of the row below that fit the room the delete left come up, cut after the last blank
 * or dash that fits in Max. Columns, as the file reader cuts, so a word that fits comes up whole and one that does
 * not stays down whole.  Only the bytes below the delete are looked at: a word an earlier change left split over
 * two rows, or one that would fit on the row above, stays as it is until the file is opened again.
 * Return: the bytes to take from the start of row @y + 1 (0 when none fits, or when the cut falls before @kept).
 */
static int e_del_pull_bytes(BUFFER *b, int y, int kept)
{
 int below = wpe_row_len(b, y + 1), total = kept + below, cut, pulled = 0;
 unsigned char *joined = malloc((size_t)total + 1);

 if (joined == NULL)
  return(0);
 (void)wpe_row_copy(b, y, 0, joined, kept);
 (void)wpe_row_copy(b, y + 1, 0, joined + kept, below);
 joined[total] = '\0';
 cut = e_buffer_wrap_cut(joined, total, e_buffer_row_width(b));
 if (cut > kept)
  pulled = cut - kept;
 free(joined);
 return(pulled);
}

/**
 * e_del_pull_up - Bring the first @n bytes of the row below row @y up, to
 * column @at of row @y.
 *
 * Without the memory for it the words stay below: nothing is lost, the row is
 * only shorter than it could be, and the status row says so.
 * Return: the bytes brought up, @n or 0.
 */
static int e_del_pull_up(BUFFER *b, int y, int at, int n)
{
 if (n <= 0)
  return(0);
 if (e_buffer_row_bytes_put(b, y, at, wpe_row_from(b, y + 1, 0), n) != E_BUFFER_OK)
 {
  wpe_buffer_say_nomem(b, "the line pulled up");
  return(0);
 }
 return(n);
}

/**
 * e_del_nchar - Delete @n bytes at (@x, @y), pulling the words of the soft
 * rows below up behind them.
 * @b, @s: the buffer and its screen.
 *
 * One Ctrl-U gives the user back the text and the rows it was on, wrapped
 * as they were.
 * Return: the column the deletion started at plus @n, or E_CHAR_REFUSED
 * (nothing changed).
 */
int e_del_nchar(BUFFER *b, SCHIRM *s, int x, int y, int n)
{
 int len, i, ended_line, hands;

 if (e_buffer_change_refused(b))
  return(E_CHAR_REFUSED);
 if (!e_buffer_change_fits(b, y, x, n, "delete"))
  return(E_CHAR_REFUSED);
 if (e_char_change_open(b, y, x, n, 0, 'r'))
  return(E_CHAR_REFUSED);
 len = wpe_row_len(b, y);
 ended_line = wpe_row_ends_line(b, y);
 if (ended_line) len++;
 hands = (len <= n && !ended_line && e_buffer_row_has_breakpoint(b, y) &&
          (y == 0 || wpe_row_ends_line(b, y - 1)));
 e_buffer_row_bytes_drop(b, y, x, n);   /* a count past the row moves nothing */
 e_buffer_text_removed(b, y, x, n);

 if (len <= n)
 {
  e_del_line(y, b, s);
  if (hands)
   e_buffer_breakpoint_hand_down(b, y);       /* the line goes on: its next row is now its first */
  if (b->change_depth == 1 && x == 0 && y > 0 && y >= b->mxlines)
  {
   /* The last row went: the text now ends at the end of the row above, and that is where the
      cursor stands after the key, and after Ctrl-R. */
   e_buffer_cursor_set(b, b->mxlines - 1, wpe_row_len(b, b->mxlines - 1));
   e_buffer_change_cursor_after(b);
  }
  /* The line break of a wrapped line's last row went with it: the line below
     now goes on that line, so its first row is no line and keeps no
     breakpoint. */
  if (ended_line && y > 0 && y < b->mxlines && wpe_row_byte(b, y - 1, wpe_row_len(b, y - 1)) == '\0')
   e_buffer_row_became_continuation(b, y);
 }
 else if (y < b->mxlines - 1 && wpe_row_byte(b, y, len-n-1) != WPE_WR )
 {
  /* A next row that fits the room left, exactly filling it included, comes
     up whole with its line break; a longer one only up to its last word. */
  i = e_del_pull_bytes(b, y, len - n);
  if (wpe_row_byte(b, y+1, i) == WPE_WR) i++;
  i = e_del_pull_up(b, y, len - n, i);
  if (i > 0)
  {
   /* Row y has its new length before the row below is taken out: the
      deletion of that row pulls marks that stand past a row's length back
      inside it, and a block end carried up here must keep its place. */
   e_buffer_row_head_joined(b, y, len - n, i);
   e_del_nchar(b, s, 0, y+1, i);
  }
  /* Two lines were joined and the row below survived (the line wrapped): it
     was a line and now goes on row y. */
  if (ended_line && y + 1 < b->mxlines && wpe_row_byte(b, y, wpe_row_len(b, y)) == '\0')
   e_buffer_row_became_continuation(b, y + 1);
 }
 if (y < b->mxlines)
  e_buffer_row_positions_snap(b, y);
 e_char_change_close(b, n);
 sc_txt_4(y, b, 0);
 return(x+n);
}

/* A wrap that keeps nothing on its row: the run takes the row by itself and
   what the row held goes to a new row below it. */
#define E_INS_CUT_NONE 0
/* The fewest bytes a row must keep beside a run for a cut to be looked for. */
#define E_INS_ROOM_MIN 1

/**
 * e_ins_wrap_tail_down - Typing past the margin of a row: the text behind
 * column @c goes to a new row below it.
 *
 * The breakpoints and marks below move down with their rows, so a wrapped
 * paragraph never leaves a breakpoint on the wrong code.  The new row ends
 * as the wrapped one did: with its line break, or without one when it was
 * the last row of a text that ends without a line break or the line goes
 * on below, so the file written keeps its bytes.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM when no row could be added (the
 * text is unchanged and the status row says why).
 */
static int e_ins_wrap_tail_down(BUFFER *b, int ya, int c)
{
 int moved = wpe_row_len(b, ya) - c + wpe_row_ends_line(b, ya);  /* the tail, its break */

 if (e_buffer_insert_room(b, ya + 1, moved, E_BUFFER_STEP_COVERED) != E_BUFFER_OK)
 {
  wpe_buffer_say_nomem(b, "the line wrap");
  return(E_BUFFER_NOMEM);
 }
 return(e_buffer_row_bytes_put(b, ya + 1, 0, wpe_row_from(b, ya, c), moved));
}

/**
 * e_ins_tail_needs_new_row - Must the text a wrap moves get a row of its
 * own?  It must when the row ends its line or the text, so nothing else
 * can take it, and when the whole row moves to make room for the run.
 */
static int e_ins_tail_needs_new_row(BUFFER *b, int ya, int c)
{
 if (c == E_INS_CUT_NONE || ya == b->mxlines - 1)
  return(1);
 return(wpe_row_ends_line(b, ya));
}

/**
 * e_ins_cut_row - Wrap row @ya at column @c: the text behind @c goes to the
 * row below, through a new row or into the start of the next row of the
 * same line, and row @ya ends there without a line break.
 * @b, @sch: the buffer and its screen.
 *
 * The moved text keeps its marks, so a block the user marked stays on the
 * same characters when typing pushes them down.
 * Return: E_BUFFER_OK, or a refusal with the text unchanged.
 */
static int e_ins_cut_row(BUFFER *b, SCHIRM *sch, int ya, int c)
{
 int tail = wpe_row_len(b, ya) - c;

 if (e_ins_tail_needs_new_row(b, ya, c))
 {
  if (e_ins_wrap_tail_down(b, ya, c) != E_BUFFER_OK)
   return(E_BUFFER_NOMEM);
 }
 else if (tail > 0)
 {
  if (e_ins_nchar(b, sch, (unsigned char *)wpe_row_from(b, ya, c), 0, ya + 1, tail) == E_CHAR_REFUSED)
   return(E_BUFFER_RANGE);
 }
 e_buffer_row_bytes_put(b, ya, c, (const unsigned char *)"", 0);   /* the row ends at the cut */
 e_buffer_row_cut(b, ya, c);
 return(E_BUFFER_OK);
}

/**
 * e_ins_cut_at_blank - Does the cut of row @ya at @c come after a blank or a
 * dash, the places a word wrap prefers?
 */
static int e_ins_cut_at_blank(const BUFFER *b, int ya, int c)
{
 if (c <= 0)
  return(0);
 return(wpe_row_byte(b, ya, c - 1) == ' ' || wpe_row_byte(b, ya, c - 1) == '-');
}

/* The top bits of a byte that continues a UTF-8 character, and their mask. */
#define E_INS_UTF8_CONT      0x80
#define E_INS_UTF8_CONT_MASK 0xC0

/**
 * e_ins_cut_inside_char - Would a cut of row @ya at @c split a UTF-8
 * character?  The owner's cut keeps at least one byte, so with no room for a
 * whole first character it can fall inside one.
 */
static int e_ins_cut_inside_char(const BUFFER *b, int ya, int c)
{
 return((wpe_row_byte(b, ya, c) & E_INS_UTF8_CONT_MASK) == E_INS_UTF8_CONT);
}

/* The room on the stack for a row joined with a run. */
#define E_INS_JOINED_ROOM 512

/**
 * e_ins_fits - Is the first @upto bytes of row @ya, with the @n bytes of @s
 * put in at @xa, one row?  Asked of the wrap rule with the bytes joined, as
 * the reader would see them.
 * Return: 1 or 0, or -1 when there is no memory to join them.
 */
static int e_ins_fits(const BUFFER *b, int ya, int upto, const unsigned char *s,
                      int xa, int n)
{
 unsigned char small[E_INS_JOINED_ROOM], *joined = small;
 int total = upto + n, fits;

 if (total > E_BUFFER_ROW_TEXT_MAX(b))
  return(0);
 if (total > E_INS_JOINED_ROOM && (joined = malloc((size_t)total)) == NULL)
  return(-1);
 (void)wpe_row_copy(b, ya, 0, joined, xa);
 memcpy(joined + xa, s, (size_t)n);
 (void)wpe_row_copy(b, ya, xa, joined + xa + n, upto - xa);
 fits = (e_buffer_wrap_cut(joined, total, e_buffer_row_width(b)) == total);
 if (joined != small)
  free(joined);
 return(fits);
}

/**
 * e_ins_wrap_point - Where a row that the @n bytes of @s typed at @xa would
 * make wider than Max. Columns is cut.
 * @b: the buffer; @ya: the row.
 *
 * The owner's rule for every row: after the last blank or dash that leaves
 * room for the run, else at the last character that does, never inside a
 * character.  A word being typed goes down with its start; an unbroken run
 * is never cut before the cursor, it is cut at the cursor and what is typed
 * starts the next row.
 * Return: the column the row keeps up to; the run stays on the row when it
 * starts before it.
 */
static int e_ins_wrap_point(BUFFER *b, int ya, const unsigned char *s, int xa,
                            int n)
{
 WpeRowWidth w = e_buffer_row_width(b);
 int at = e_ins_column(b, ya, xa), c;

 w.cols -= wpe_bytes_end_col(s, n, at, w.tabn, w.bytes_are_cells) - at;
 if (w.cols < E_INS_ROOM_MIN)
  return(xa);
 c = e_buffer_wrap_cut(wpe_row_bytes(b, ya, NULL), wpe_row_len(b, ya), w);
 if (!e_ins_cut_at_blank(b, ya, c) &&
     (c <= xa || e_ins_cut_inside_char(b, ya, c)))
  return(xa);
 /* a tab behind the run may move to a further stop */
 if (xa < c && e_ins_fits(b, ya, c, s, xa, n) != 1)
  return(xa);
 return(c);
}

/**
 * e_ins_run_stays - Does a run typed at @xa stay on the row cut at @c?  It
 * does when it starts before the cut, and when the whole row moved down to
 * make room for it.
 */
static int e_ins_run_stays(int xa, int c)
{
 return(xa < c || c == E_INS_CUT_NONE);
}

/**
 * e_char_record_place - Keep a character record where the bytes it is about
 * stand once their line has wrapped.
 * @rec: the record (NULL under a cover: the caller's record replays it);
 * @x, @y: where the run starts now.
 *
 * Typing or a replacement past the margin moves the new text to the next
 * row with the word it belongs to; Ctrl-U takes back that text there and
 * nothing else, and Ctrl-R puts it in again at the same place.  The rows of
 * breakpoints the record keeps stay on the lines they belong to.
 */
static void e_char_record_place(Undo *rec, int x, int y)
{
 int i;

 if (rec == NULL)
  return;
 for (i = 0; i < rec->nbrk; i++)
  rec->brk[i] -= y - rec->b.y;
 e_buffer_record_at(rec, y, x);
}

/**
 * e_ins_refused_wide - Refuse a change that would leave a row wider than
 * Max. Columns, before any byte moves.
 * @what: the bytes the row would have held.
 *
 * Typing wraps a row before it would overflow, so this never refuses a key;
 * when it does, the text is as it was and the trace names the row, so a test
 * sees the refusal instead of a corrupted heap or a lost byte.
 * Return: 1 (refused).
 */
static int e_ins_refused_wide(BUFFER *b, int ya, int n)
{
 wpe_buffer_trace("buffer row wider than the window y=%d len=%d n=%d width=%d",
                  ya, wpe_row_len(b, ya), n, b->mx.x);
 return(1);
}

/**
 * e_ins_run_is_long - Is the run of the @n bytes of @s longer than any row
 * can hold?  Then it goes in over several rows (e_ins_long_run).
 */
static int e_ins_run_is_long(BUFFER *b, const unsigned char *s, int n)
{
 return(e_buffer_wrap_cut(s, n, e_buffer_row_width(b)) < n);
}

/**
 * e_ins_run_refused - Can @n bytes not go into row @ya at all?  A row
 * already wider than Max. Columns (a view's compiler line) has no room for
 * one more byte.  A run longer than a row always goes in (e_ins_long_run),
 * except under another change's cover, whose record could not give it back:
 * no caller puts one there.  The bracket of a replacement is no such cover:
 * it keeps the rows the run takes, so the replacement goes in under it.
 * Return: 1 when refused (traced, the text unchanged).
 */
static int e_ins_run_refused(BUFFER *b, const unsigned char *s, int ya, int n)
{
 if (wpe_row_len(b, ya) > E_BUFFER_ROW_TEXT_MAX(b))
  return(e_ins_refused_wide(b, ya, n));
 if (e_ins_run_is_long(b, s, n) && e_buffer_covered(b) &&
     !e_buffer_covered_by_change_only(b))
  return(e_ins_refused_wide(b, ya, n));
 return(0);
}

/* The pieces a long run is joined from: the row before it, the run, the
   rest of the row with its line break. */
#define E_INS_LONG_PARTS 3
/* A block mark the long run does not move: not behind it on its row. */
#define E_INS_MARK_BEFORE (-1)

/**
 * e_ins_point_at - The row and column @off bytes into the line that starts
 * at row @y, its soft rows followed: where a run's end or a mark lands
 * after the line was wrapped again, and where a replacement that wrapped
 * now starts, so Replace searching back goes on from there.
 */
void e_ins_point_at(BUFFER *b, int y, int off, POINT *p)
{
 while (y < b->mxlines - 1 && off > wpe_row_len(b, y)
        && !wpe_row_ends_line(b, y))
 {
  off -= wpe_row_len(b, y);
  y++;
 }
 if (off > wpe_row_len(b, y))
  off = wpe_row_len(b, y);
 p->y = y;
 p->x = off;
}

/**
 * e_ins_mark_column_behind - The column of block mark @m when it stands on
 * row @ya at or behind column @xa, where a run put in there moves it, or
 * E_INS_MARK_BEFORE when it does not.
 */
static int e_ins_mark_column_behind(POINT m, int ya, int xa)
{
 if (m.y == ya && m.x >= xa)
  return(m.x);
 return(E_INS_MARK_BEFORE);
}

/**
 * e_ins_long_run_marks_behind - After a run was put in over several rows,
 * the block marks that stood behind it stand behind it again, on the rows
 * the text was wrapped onto.
 * @behind: the columns the begin and the end of the block had, or
 * E_INS_MARK_BEFORE for one that was not behind the run; @n: its bytes.
 */
static void e_ins_long_run_marks_behind(BUFFER *b, int ya, const int *behind, int n)
{
 static const int WHICH[2] = { E_BUFFER_MARK_BEGIN, E_BUFFER_MARK_END };
 POINT at;
 int i;

 for (i = 0; i < 2; i++)
 {
  if (behind[i] == E_INS_MARK_BEFORE)
   continue;
  e_buffer_pos_from_offset(b, &at, ya, behind[i] + n);
  e_buffer_mark_set(b, WHICH[i], at.y, at.x);
 }
}

/**
 * e_ins_long_run_cursor - After a run was put in over several rows, the
 * cursor stands behind it: @off bytes into the line that starts at row @ya.
 */
static void e_ins_long_run_cursor(BUFFER *b, int ya, int off)
{
 POINT at;

 e_buffer_pos_from_offset(b, &at, ya, off);
 e_buffer_cursor_set(b, at.y, at.x);
}

/**
 * e_ins_long_run - Put in a run longer than a row (a replacement or a
 * completion wider than Max. Columns): the row is built again from the text
 * before the run, the run and the rest of the row, wrapped by the owner over
 * as many rows as it needs and never inside a UTF-8 character.
 * @b, @sch: the buffer and its screen.
 *
 * The change is one line record of its own, so Ctrl-U gives the row back
 * exactly and Ctrl-R puts every byte in again.  The cursor ends behind the
 * run and a block mark behind the insertion stays on its character.
 * Return: the column behind the run, or E_CHAR_REFUSED when memory ran out
 * (nothing changed, the status row says so).
 */
static int e_ins_long_run(BUFFER *b, SCHIRM *sch, const unsigned char *s,
                          int xa, int ya, int n)
{
 STRING *lines;
 WpeBufferPart parts[E_INS_LONG_PARTS];
 int behind[2], k;

 parts[0].s = wpe_row_from(b, ya, 0);
 parts[0].n = xa;
 parts[1].s = s;
 parts[1].n = n;
 parts[2].s = wpe_row_from(b, ya, xa);
 parts[2].n = wpe_row_len(b, ya) - xa + wpe_row_ends_line(b, ya);
 lines = e_buffer_lines_from_parts(e_buffer_row_width(b), parts, E_INS_LONG_PARTS, &k);
 if (k < 0)
 {
  wpe_buffer_say_nomem(b, "the text put in");
  return(E_CHAR_REFUSED);
 }
 behind[0] = e_ins_mark_column_behind(sch->mark_begin, ya, xa);
 behind[1] = e_ins_mark_column_behind(sch->mark_end, ya, xa);
 if (e_buffer_splice(b, ya, 1, lines, k, NULL, 0, E_BUFFER_STEP_NEW) != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, k);
  wpe_buffer_say_nomem(b, "the text put in");
  return(E_CHAR_REFUSED);
 }
 FREE(lines);
 e_ins_long_run_marks_behind(b, ya, behind, n);
 e_ins_long_run_cursor(b, ya, xa + n);
 sc_txt_4(ya, b, 0);
 return(b->b.x);
}

/**
 * e_ins_row_overflows - Would the @n bytes of @s put in at @xa make row @ya
 * wider than Max. Columns?  Then it wraps first.
 * Return: 1 or 0, or -1 when there is no memory to tell.
 */
static int e_ins_row_overflows(BUFFER *b, const unsigned char *s, int xa,
                               int ya, int n)
{
 int fits = e_ins_fits(b, ya, wpe_row_len(b, ya), s, xa, n);

 return(fits < 0 ? fits : !fits);
}

/**
 * e_ins_run_here - Put the @n bytes of @s into row @ya at @xa, which has
 * room for them, and leave the cursor behind them.
 *
 * The block marks behind the insertion move right with their text.
 * Return: E_BUFFER_OK, or the refusal with the row as it was.
 */
static int e_ins_run_here(BUFFER *b, SCHIRM *sch, const unsigned char *s,
                          int xa, int ya, int n)
{
 int r;

 if (e_ins_row_overflows(b, s, xa, ya, n) && e_ins_refused_wide(b, ya, n))
  return(E_BUFFER_RANGE);
 if ((r = e_buffer_row_bytes_insert(b, ya, xa, s, n)) != E_BUFFER_OK)
  return(r);
 e_buffer_text_inserted(b, ya, xa, n);
 e_buffer_cursor_set(b, ya, xa + n);
 return(E_BUFFER_OK);
}

/**
 * e_ins_wrapped_run - Put a run that does not fit on row @ya in, wrapping
 * the row first.
 *
 * The row is cut at its wrap point and its tail goes down; the run then
 * goes in on this row, or, when it starts at or after the cut, on the row
 * below through the same wrapping insert, which may wrap that row in turn.
 * The run is never split, so what the user typed stands together in one
 * row; the bracket of the change keeps every row it touched for Ctrl-U.
 *
 * A refusal goes up to the caller: a wrap moves the tail of a row down
 * through this insert, and only a tail that went in may be cut off its row.
 * Return: E_BUFFER_OK, or the refusal with every byte of the text there and
 * the run not put in.
 */
static int e_ins_wrapped_run(BUFFER *b, SCHIRM *sch, unsigned char *s,
                             int xa, int ya, int n)
{
 int c = e_ins_wrap_point(b, ya, s, xa, n), r;

 if ((r = e_ins_cut_row(b, sch, ya, c)) != E_BUFFER_OK)
  return(r);
 if (e_ins_run_stays(xa, c))
  return(e_ins_run_here(b, sch, s, xa, ya, n));
 if (e_ins_nchar(b, sch, s, xa - c, ya + 1, n) == E_CHAR_REFUSED)
  return(E_BUFFER_NOMEM);
 return(E_BUFFER_OK);
}

/**
 * e_ins_refused_here - Must the insert of @n bytes at (@xa, @ya) be refused
 * for the row it names?  Opens the row past the text when the change puts
 * text there.
 * Return: 1 when refused (nothing written).
 */
static int e_ins_refused_here(BUFFER *b, const unsigned char *s, int xa,
                              int ya, int n)
{
 if (e_char_row_missing(b, ya, n, "the text put back"))
  return(1);
 if (!e_buffer_change_fits(b, ya, xa, 0, "insert"))
  return(1);
 return(e_ins_run_refused(b, s, ya, n));
}

/**
 * e_ins_long_nchar - Put in a run longer than a row.  The bracket of the
 * change records where it went in and how much, so Ctrl-R marks what it
 * brings back.
 * Return: as e_ins_nchar.
 */
static int e_ins_long_nchar(BUFFER *b, SCHIRM *sch, unsigned char *s, int xa,
                            int ya, int n)
{
 int behind;

 if (e_char_change_open(b, ya, xa, 0, n, 'a'))
  return(E_CHAR_REFUSED);
 if (e_ins_refused_here(b, s, xa, ya, n))
 {
  e_buffer_change_end(b);
  return(E_CHAR_REFUSED);
 }
 behind = e_ins_long_run(b, sch, s, xa, ya, n);
 e_char_change_close(b, n);
 return(behind);
}

/**
 * e_ins_row_shut_again - Take away the empty row a refused insert opened
 * past the text, so the refusal leaves the text as it found it and Undo
 * gets no step for a key that changed nothing.
 * @b: the buffer; @ya: the row the insert named; @was_missing: it was past
 * the text when the insert began.
 */
static void e_ins_row_shut_again(BUFFER *b, int ya, int was_missing)
{
 if (was_missing && ya == b->mxlines - 1)
  e_buffer_delete_lines(b, ya, 1, E_BUFFER_STEP_COVERED);
}

/**
 * e_ins_row_need - The bytes row @y may hold while @n bytes go in at row
 * @ya: its own, the run, its break and zero, and below @ya the row above,
 * whose tail a wrap moves down.
 */
static int e_ins_row_need(const BUFFER *b, int y, int ya, int n)
{
 int need = wpe_row_len(b, y) + n + 2;

 if (y > ya)
  need += wpe_row_len(b, y - 1);
 return(need);
}

/**
 * e_ins_rows_trim - After a wrap, give back the room the rows of the line
 * from @ya on did not use.  The row with the cursor keeps it: it is the one
 * typed into.
 */
static void e_ins_rows_trim(BUFFER *b, int ya)
{
 int y = ya;

 do
 {
  if (y != b->b.y)
   e_buffer_row_trim(b, y);
 } while (!wpe_row_ends_line(b, y) && ++y < b->mxlines);
}

/**
 * e_ins_rows_reserved - Do the rows the @n bytes of @s put in at @xa of row
 * @ya write have their room?  Row @ya, and when it must wrap every row below
 * of the same line, which may each take the tail of the one above.
 *
 * Asked before a byte moves, so when memory runs out the text stays as it
 * was and the status row says so.  Return: 1 when they have.
 */
static int e_ins_rows_reserved(BUFFER *b, const unsigned char *s, int xa,
                               int ya, int n)
{
 int y = ya;
 int wraps = e_ins_row_overflows(b, s, xa, ya, n);

 do
 {
  if (wraps < 0 ||
      e_buffer_row_reserve(b, y, e_ins_row_need(b, y, ya, n)) != E_BUFFER_OK)
  {
   wpe_buffer_say_nomem(b, "the text put in");
   return(0);
  }
 } while (wraps && !wpe_row_ends_line(b, y) && ++y < b->mxlines);
 return(1);
}

/**
 * e_ins_short_nchar - Put in a run of at most one row inside the change
 * bracket, so one Ctrl-U gives the text and its rows back.
 * Return: as e_ins_nchar.
 */
static int e_ins_short_nchar(BUFFER *b, SCHIRM *sch, unsigned char *s, int xa,
                             int ya, int n)
{
 int was_missing = (ya >= b->mxlines), wraps = 0, r;

 if (e_char_change_open(b, ya, xa, 0, n, 'a'))
  return(E_CHAR_REFUSED);
 if (e_ins_refused_here(b, s, xa, ya, n) ||
     !e_ins_rows_reserved(b, s, xa, ya, n))
  r = E_BUFFER_RANGE;
 else if ((wraps = e_ins_row_overflows(b, s, xa, ya, n)) != 0)
  r = e_ins_wrapped_run(b, sch, s, xa, ya, n);
 else
  r = e_ins_run_here(b, sch, s, xa, ya, n);
 if (r != E_BUFFER_OK)
 {
  e_ins_row_shut_again(b, ya, was_missing);
  e_buffer_change_refuse(b);
  return(E_CHAR_REFUSED);
 }
 e_char_change_close(b, n);
 if (wraps)
  e_ins_rows_trim(b, ya);
 sc_txt_4(ya, b, 0);
 return(b->b.x);
}

/* The most rows a word goes down row by row, each into the next. */
#define E_INS_ROWS_BY_ROW 1000

/**
 * e_ins_line_is_long - Does the line of row @ya go on for more rows than a
 * wrap may push its words through one by one?  Then the row is built again
 * as for a long run and the rows below are filled when the key ends, so a
 * letter typed at the start of a file that is one line of many megabytes
 * goes in as in any other line.
 *
 * A step that holds the rows open for itself keeps the row by row way.
 */
static int e_ins_line_is_long(BUFFER *b, int ya)
{
 int y = ya;

 if (e_buffer_covered(b) && !e_buffer_covered_by_change_only(b))
  return(0);
 while (y < b->mxlines && y - ya <= E_INS_ROWS_BY_ROW && !wpe_row_ends_line(b, y))
  y++;
 return(y - ya > E_INS_ROWS_BY_ROW);
}

/**
 * e_ins_nchar - Insert the @n bytes of @s at (@xa, @ya), wrapping the row at
 * Max. Columns as the manual says.
 * @b, @sch: the buffer and its screen.
 *
 * Typing, the indent of Enter and Tab, a replacement and Undo of a deletion
 * all come here: every byte goes in, every row stays within Max. Columns
 * and no UTF-8 character is cut.  A run longer than a row goes in over as
 * many rows as it needs, as one line record (e_ins_long_run).
 * Return: the column behind the run, or E_CHAR_REFUSED (nothing changed).
 */
int e_ins_nchar(BUFFER *b, SCHIRM *sch, unsigned char *s, int xa, int ya,
  int n)
{
 if (e_buffer_change_refused(b))
  return(E_CHAR_REFUSED);
 if (e_ins_run_is_long(b, s, n) ||
     (e_ins_line_is_long(b, ya) && e_ins_row_overflows(b, s, xa, ya, n)))
  return(e_ins_long_nchar(b, sch, s, xa, ya, n));
 return(e_ins_short_nchar(b, sch, s, xa, ya, n));
}

int e_codepoint_to_utf8(int cp, unsigned char *out)
{
 return(wpe_codepoint_utf8(cp, out));
}

/**
 * e_char_bytes_at - How many bytes the place at (@x, @y) takes: a letter
 * with the accents typed after it, a character, or one byte that starts no
 * UTF-8 character; never past the row's end.
 */
static int e_char_bytes_at(BUFFER *b, int x, int y)
{
 int len = wpe_row_len(b, y);

 if (x >= len)
  return(1);                     /* the row's end: the line break is the one byte there */
 return(e_utf8_place_end(wpe_row_from(b, y, 0), x, len) - x);
}

/**
 * e_put_char_over_wide - Overwrite a character of several bytes (an `é`,
 * a `€`) with the one byte typed.
 * @b, @s: the buffer and its screen; @cc: the byte; @k: the bytes replaced.
 *
 * The whole character goes, so the row stays valid UTF-8, and the change
 * keeps the rows it touched: Ctrl-U gives the character back whole and
 * Ctrl-R types over it again.  The cursor ends after the byte typed, as for
 * any overwrite.
 */
static void e_put_char_over_wide(BUFFER *b, SCHIRM *s, unsigned char cc, int k)
{
 if (e_char_change_open(b, b->b.y, b->b.x, k, 1, 'p') != E_BUFFER_OK)
  return;
 e_replace_occurrence(b, s, b->b.x, b->b.y, k, &cc, 1);
 e_buffer_change_end(b);
}

/**
 * e_put_char_over_byte - Overwrite the one byte at the cursor with @cc and
 * step behind it.
 * @b: the buffer; @cc: the byte.
 *
 * The change is one record of the row it is on, so Ctrl-U gives the byte
 * back and Ctrl-R types it again, with the cursor where the key left it.  A
 * key that types the byte that is already there changes nothing and counts
 * as no change.  When memory cannot keep the record the byte stays as it was
 * and the status row says so.
 * Return: E_BUFFER_OK, or the refusal of the change owner (nothing changed).
 */
static int e_put_char_over_byte(BUFFER *b, unsigned char cc)
{
 int r = e_char_change_open(b, b->b.y, b->b.x, 1, 1, 'p');

 if (r != E_BUFFER_OK)
  return(r);
 e_buffer_row_byte_over(b, b->b.y, b->b.x, cc);
 e_buffer_cursor_step(b, 1);
 e_char_change_close(b, 1);
 return(E_BUFFER_OK);
}

/*     Overwriting of a character       */
int e_put_char(int c, BUFFER *b, SCHIRM *s)
{
 unsigned char cc = c;
 int k;

 if (e_buffer_change_refused(b))
  return(E_CHAR_REFUSED);
 e_cursor_off_wrap(b);          /* the letter to replace is the first of the next row */
 if (!e_buffer_change_fits(b, b->b.y, b->b.x, 0, "overwrite"))
  return(E_CHAR_REFUSED);
 if (b->b.x == wpe_row_len(b, b->b.y))
 {
  /* the insert leaves the cursor behind the character, on the row a
     wrap took it to: it is not stepped again */
  e_ins_nchar(b, s, &cc, b->b.x, b->b.y, 1);
  return(b->b.x);
 }
 k = e_char_bytes_at(b, b->b.x, b->b.y);
 if (k > 1)
  e_put_char_over_wide(b, s, cc, k);
 else if (e_put_char_over_byte(b, cc) != E_BUFFER_OK)
  return(E_CHAR_REFUSED);
 return(b->b.x);
}

/**
 * e_su_lblk - Search right for the start of the next word.
 * @xa: where the search starts, in bytes; @s: the text.
 *
 * Ctrl-Right and Ctrl-T land on the start of the next word.  The walk steps
 * over one character at a time, by the rule Left and Right use, so the
 * position it returns is a place between characters, never inside one.
 * Return: the byte where the next word starts, or the text's length.
 */
int e_su_lblk(int xa, char *s)
{
 int len = strlen(s);
 const unsigned char *u = (const unsigned char *) s;

 if (len == 0)
  return(0);
 if (xa >= len)
  xa = e_utf8_place_before(u, len, len);
 for (; xa < len && wpe_word_at(u, len, xa); xa = e_utf8_place_end(u, xa, len))
  ;
 for (; xa < len && !wpe_word_at(u, len, xa); xa = e_utf8_place_end(u, xa, len))
  ;
 return(xa);
}

/* What e_utf8_seq_len answers for a character of one byte. */
#define E_SU_ONE_BYTE 1

/**
 * e_su_rblk - Search left for the start of a word.
 * @xa: where the search starts, in bytes; @s: the text.
 *
 * Ctrl-Left and Ctrl-O T in the editor, in a dialog field, and the rows that
 * come up when a line is joined, all land on the start of a word.  The walk
 * steps over one character at a time, by the rule Left and Right use, so
 * the position it returns is never inside a character of several bytes or
 * between the halves of a cut one.  What a letter is says wpe_word_at.  A word
 * behind a character of several bytes at the start of the row that is no letter
 * (`¿Qué`) starts after that character, as it always did; when that character
 * is a letter, or is one byte, the walk ends at 0, as it always did too.
 * Return: the byte where the word starts, 0 for the start of the text.
 */
int e_su_rblk(int xa, char *s)
{
 int len = strlen(s);
 const unsigned char *u = (const unsigned char *) s;

 if (xa <= 0)
  return(xa);
 if (xa > len)
  xa = len;
 for (xa = e_utf8_place_before(u, xa, len); xa > 0 && !wpe_word_at(u, len, xa);
      xa = e_utf8_place_before(u, xa, len))
  ;
 if (!xa)
  return(xa);
 for (; xa > 0 && wpe_word_at(u, len, xa); xa = e_utf8_place_before(u, xa, len))
  ;
 if (!xa && (wpe_word_at(u, len, 0) || e_utf8_place_end(u, 0, len) == E_SU_ONE_BYTE))
  return(xa);
 return(e_utf8_place_end(u, xa, len));
}

/**
 * e_select_word_at_cursor - Select the word under the cursor: its letters on
 * both sides (wpe_word_at), on however many rows the line wraps over.
 *
 * The one owner of "which word": a click that does not move the cursor and
 * the keyboard's select-word key both end here, so the two cannot disagree
 * about where a word starts.
 */
void e_select_word_at_cursor(BUFFER *b)
{
 POINT at = b->b, first, last;
 int row, from, to, len;
 unsigned char *text = e_line_text(b, &at, &row, &from, &len);

 if (text == NULL)
  return;
 to = from;
 while (from > 0 && wpe_word_at(text, len, e_utf8_place_before(text, from, len)))
  from = e_utf8_place_before(text, from, len);
 while (to < len && wpe_word_at(text, len, to))
  to = e_utf8_place_end(text, to, len);
 FREE(text);
 e_buffer_pos_from_offset(b, &first, row, from);
 e_buffer_pos_from_offset(b, &last, row, to);
 if (last.x == 0 && to > from)       /* the end of a wrapped row, not the start of the next */
 {
  last.y--;
  last.x = wpe_row_len(b, last.y);
 }
 e_buffer_block_set(b, &first, &last);
}

/* Prints out the line number and column of cursor */
void e_zlsplt(FENSTER *f)
{
 char str[E_LINECOL_ROOM];

 if (!DTMD_ISTEXT(f->dtmd))
  return;
 if (e_linecol_text(str, sizeof str, e_buffer_line_of_row(e_window_text(f), e_window_text(f)->b.y),
                    e_window_text(f)->cl + 1) == WPE_FMT_OK)
  e_puts(str,f->a.x+5,f->e.y,f->fb->er.fb);
 if (f->save)
  e_pr_char(f->a.x+3, f->e.y, '*', f->fb->er.fb);
 else
  e_pr_char(f->a.x+3, f->e.y, ' ', f->fb->er.fb);
#ifdef NEWSTYLE
 if (WpeIsXwin())
 {
  e_make_xrect(f->a.x + 1, f->e.y, f->e.x - 1, f->e.y, 0);
  e_make_xrect(f->a.x + 5, f->e.y, f->a.x + 14, f->e.y, 0);
 }
#endif
}

void WpeFilenameToPathFile(char *filename, char **path, char **file)
{
 char *tmp;
 char *cur_dir;
 int len;

 *path = NULL;
 tmp = strrchr(filename, DIRC);
 if (tmp)
 {
  *file = WpeStrdup(tmp + 1);
 }
 else
 {
  *file = WpeStrdup(filename);
 }
 if ((!tmp) || ((filename + 1 == tmp) && (*filename == '.')))
 {
  *path = WpeGetCurrentDir(WpeEditor);
 }
 else
 {
  if (*filename != DIRC)
  {
   if ((cur_dir = WpeGetCurrentDir(WpeEditor)) == NULL)
   {
    WpeFree(*file);
    *file = NULL;
    return ;
   }
   /* Delete the slash at the end. */
   len = strlen(cur_dir);
   cur_dir[len - 1] = 0;
   len = tmp - filename + 1;
   while (strncmp(filename, "../", 3) == 0)
   {
    tmp = strrchr(cur_dir, DIRC);
    if (tmp == cur_dir)
    {
     cur_dir[1] = 0;
    }
    else
    {
     *tmp = 0;
    }
    len -= 3;
    filename += 3;
   }
   *path = WpeMalloc((strlen(cur_dir) + len + 2) * sizeof(char));
   strcpy(*path, cur_dir);
   strcat(*path, DIRS);
   strncat(*path, filename, len);
   if ((*path)[strlen(cur_dir) + len] != DIRC)
   {
    (*path)[strlen(cur_dir) + len + 1] = 0;
   }
   else
   {
    (*path)[strlen(cur_dir) + len] = DIRC;
    (*path)[strlen(cur_dir) + len + 1] = 0;
   }
   WpeFree(cur_dir);
  }
  else
  {
   len = tmp - filename + 1;
   *path = WpeMalloc(len + 1 * sizeof(char));
   strncpy(*path, filename, len);
   (*path)[len] = 0;
  }
 }
}

/**
 * e_thumb_draw - Put a bar's thumb mark in its cell and take the old one away.
 * @x, @y, @n, @sw, @frb: the bar as e_mouse_bar draws it;
 * @iold, @inew: the cell the mark was in and the one it goes to, counted
 * from the bar's first cell (the first track cell is 1).
 */
void e_thumb_draw(int x, int y, int n, int sw, int frb, int iold, int inew)
{
 if (iold < 1)
  iold = 1;
 if (inew < 1)
  inew = 1;

 if (sw == 0)
 {
  if (iold < n-1)
   e_pr_char(x, y+iold, MCI, frb);
  e_pr_char(x, y+inew, MCA, frb);
  e_make_xrect(x, y+1, x, y+n-2, 0);
  e_make_xrect(x, y+inew, x, y+inew, 0);
 }
 else
 {
  if (iold < n-1) e_pr_char(x+iold, y, MCI, frb);
   e_pr_char(x+inew, y, MCA, frb);
  e_make_xrect(x+1, y, x+n-2, y, 0);
  e_make_xrect(x+inew, y, x+inew, y, 0);
 }
}

/*   draw mouse slider cursor of a list: @new of @max items, from the bar's cells */
int e_lst_zeichen(int x, int y, int n, int sw, int frb, int max, int iold,
  int new)
{
 int inew;
 double d = max ? 1./(float)max : 0;

 if (n < 3)
  return(1);

 if ((inew = (int) (new*(n-2)*d + 1.5)) > n-2)
  inew = n-2;
 if (inew < 1)
  inew = 1;
 e_thumb_draw(x, y, n, sw, frb, iold, inew);
 return(inew);
}

/*   draw mouse slider bar */
void e_mouse_bar(int x, int y, int n, int sw, int frb)
{
 int sv = n;

 if (sw == 0)
 {
  e_pr_char(x, y, MCU, frb);
  e_pr_char(x, y+n-1, MCD, frb);
  for (; n > 2; n--)
   e_pr_char(x, y+n-2, MCI, frb);
  e_make_xrect(x, y+1, x, y+sv-2, 0);
  e_make_xrect(x, y, x, y, 0);
  e_make_xrect(x, y+sv-1, x, y+sv-1, 0);
 }
 else
 {
  e_pr_char(x, y, MCL, frb);
  e_pr_char(x+n-1, y, MCR, frb);
  for (; n > 2; n--)
   e_pr_char(x+n-2, y, MCI, frb);
  e_make_xrect(x+1, y, x+sv-2, y, 0);
  e_make_xrect(x, y, x, y, 0);
  e_make_xrect(x+sv-1, y, x+sv-1, y, 0);
 }
}

/** The shortest file-name limit that can hold an .ASV or .ESV name; below it
    the file system is a DOS one, where the suffix would replace the
    extension. */
#define E_COPY_MIN_NAME_MAX 12

/**
 * e_copy_path - The full path of a window's autosave or emergency copy.
 * @f: the window; @suffix: ".ASV" or ".ESV".
 * Return: the path in the window's own folder, on the heap, or NULL when the
 * name with its ending does not fit or the file system cannot hold such a
 * name (a DOS one), so that nothing is saved and nothing removed under a name
 * cut short.
 *
 * The one place the names of the editor's copies are made, for the autosave,
 * the emergency save and the removal when the window closes.
 */
char *e_copy_path(FENSTER *f, const char *suffix)
{
 char name[WPE_PATH_SIZE];
 long maxname = pathconf(f->dirct, _PC_NAME_MAX);

 if (maxname < (long)(strlen(f->datnam) + strlen(suffix)) || maxname <= E_COPY_MIN_NAME_MAX)
  return(NULL);
 if (!e_make_postf(name, sizeof name, f->datnam, suffix))
  return(NULL);
 return(e_mkfilename(f->dirct, name));
}

/**
 * e_copy_path_numbered - The n-th name of a window's autosave or emergency copy.
 * @f: the window; @suffix: ".ASV" or ".ESV"; @n: 1 for NAME.ASV, 2 for
 * NAME.ASV.2, and so on.
 * Return: the path on the heap, or NULL as e_copy_path.
 *
 * Two windows that would keep a copy under one name (two new windows, which
 * are both Noname, or two windows on one file) each get a name of their own,
 * so no copy replaces another's.  The number comes after the ending, so a
 * name that ends in .ESV or .ASV is always the first copy of the file named
 * before it (mount.8.ESV is mount.8), and a number after the ending is always
 * the editor's: the name can be read back without a guess.
 */
char *e_copy_path_numbered(FENSTER *f, const char *suffix, int n)
{
 char numbered[WPE_NAME_SIZE];

 if (n <= 1)
  return(e_copy_path(f, suffix));
 if (WPE_FMT_SHOWN(numbered, "%s.%d", suffix, n) != 0)
  return(NULL);
 return(e_copy_path(f, numbered));
}

/**
 * e_asv_path - The name this window's autosave copy is written under.
 * @f: the window.
 * Return: NAME.ASV, or the next NAME.N.ASV when that name holds a file that
 * is not this window's own copy (another window's, or one an earlier session
 * left), on the heap; NULL when none is free or the name does not fit.
 */
static char *e_asv_path(FENSTER *f)
{
 WpeSeen seen;
 char *path;
 int n;

 for (n = 1; n <= E_COPY_NAMES_MAX; n++)
 {
  path = e_copy_path_numbered(f, ".ASV", n);
  if (path == NULL)
   return(NULL);
  if (wpe_seen_look_name(path, 0, &seen) != 0)
   return(path);                              /* nothing is there */
  if (wpe_write_identity_is(&f->copies.asv, &seen))
   return(path);                              /* this window's own copy */
  if (wpe_seen_kind(&seen) != S_IFREG)
   return(path);                              /* a link or a pipe: the write refuses it and says so */
  FREE(path);
 }
 return(NULL);
}

/** The room for the autosave's one-line sentence. */
#define E_AUTOSAVE_SAY_MAX (WPE_NAME_SIZE + 128)

/**
 * e_autosave_say_failed - Say on the bottom row that the autosave copy was
 * not written.
 * @f: the window; @o: the outcome of the failed copy.
 *
 * Leads with what it is and which file ("Autosave: t.txt.ASV not written:
 * ..."), short enough that an 80-column row keeps the head, so the user
 * learns what was refused and not only why.  The owner's full sentence is
 * for boxes and the exit report.
 */
static void e_autosave_say_failed(FENSTER *f, const WpeWriteOutcome *o)
{
 char say[E_AUTOSAVE_SAY_MAX];
 const char *slash = strrchr(o->path, '/');
 const char *name = (slash != NULL ? slash + 1 : o->path);

 if (o->planted)
  snprintf(say, sizeof say, "Autosave: %s not written: a file that is not ours is in its place.",
           name);
 else
  snprintf(say, sizeof say, "Autosave: %s not written: %s.", name, strerror(o->err));
 e_status_say(f, say);
}

/**
 * e_autosave_copy - Write the window's autosave copy and say on the status
 * row when it cannot be made.
 * @f: the window.
 *
 * The autosave is not the user's action, so a copy that cannot be made (a
 * link or another user's file at the .ASV name, a full disk) is said in
 * one line on the bottom row and never in a box that would stop the user at
 * every interval.  A folder that does not answer is said once, and is left
 * alone for a while (wpe_write_autosave_folder).
 */
static void e_autosave_copy(FENSTER *f)
{
 WpeWriteOutcome o;
 WpeAutosaveFolder folder = wpe_write_autosave_folder(f, wpe_far_answers);
 char *path;

 if (folder == WPE_AUTOSAVE_SILENT_SAID)
  return;
 if (folder == WPE_AUTOSAVE_SILENT)
 {
  memset(&o, 0, sizeof o);
  o.err = ETIMEDOUT;
  (void)WPE_FMT_SHOWN(o.path, "%s.ASV", f->datnam);   /* for the sentence only: cut is good enough */
  e_autosave_say_failed(f, &o);
  return;
 }
 path = e_asv_path(f);
 if (path == NULL)
  return;
 WpeMouseChangeShape(WpeWorkingShape);
 if (wpe_write_copy(f, path, &o) == 0)
  wpe_write_identity_set(&f->copies.asv, &o.written);
 else
  e_autosave_say_failed(f, &o);
 WpeMouseRestoreShape();
 wpe_test_dump_note_autosave();
 FREE(path);
}

int e_autosave(FENSTER *f)
{
 f->save = 1;
 if (!(f->ed->autosv & 2)) return(0);
 if (!wpe_write_window_is_a_file(f))
  return(0);                   /* no file behind it: no copy beside one */
 e_autosave_copy(f);
 f->save = 1;
 return(0);
}

/**
 * e_undo_record_compose - Fill a character record of kind @sw.
 * Return: 0, or -1 when memory ran out (the record is then incomplete).
 */
static int e_undo_record_compose(Undo *next, int sw, BUFFER *b, int x, int y, int n)
{
 e_buffer_record_at(next, y, x);
 next->a.x = n;
 if (sw == 'p')
  next->u.c = wpe_row_byte(b, y, x);
 else if (sw == 'r' || sw == 's')
 {
  if (e_buffer_record_text(next, wpe_row_from(b, y, x), n) != E_BUFFER_OK)
   return(-1);
  /* For type 's' (search/replace undo), a.y must store the length
     of the OTHER string -- the one that will be re-inserted when this
     undo entry is later undone/redone.  Kruse's original code read
     this from b->f->fd.rn (the global replace-string length), but
     that value can change between operations, causing Redo to use
     a wrong length and crash with SIGSEGV.
     Fix: during undo/redo, the replay sets b->f->fd.rn to the correct
     length before it records its inverse. */
  next->a.y = b->f->fd.rn;
 }
 return(0);
}

static Undo *e_char_record(int sw, BUFFER *b, int x, int y, int n)
{
 Undo *next;

 if (e_buffer_covered(b))
  return(NULL);
 if ((next = e_buffer_record_new(sw)) == NULL)
 {
  wpe_buffer_say_nomem(b, "the undo record");
  return(NULL);
 }
 if (e_undo_record_compose(next, sw, b, x, y, n) != 0)
 {
  e_buffer_record_free(next);
  wpe_buffer_say_nomem(b, "the undo record");
  return(NULL);
 }
 return(e_buffer_record_push(b, next));
}

/**
 * e_add_undo - Record a character change of kind @sw for Ctrl-U.
 * @b: the buffer; @x, @y, @n: where and how much.
 *
 * 'a' 'r' 's' 'p' are the character kinds; the block kinds 'c' 'v' 'd' are
 * composed by the block code (we_block.c).  A whole-buffer swap ('B') needs
 * no record of its own: the swap records exactly the lines it changes.
 * Nothing is recorded under a cover.
 * Return: 0, or -1 when memory ran out.
 */
int e_add_undo(int sw, BUFFER *b, int x, int y, int n)
{
 if (sw == 'B' || e_buffer_covered(b))
  return(0);
 if (e_char_record(sw, b, x, y, n) == NULL && b->history == E_BUFFER_HISTORY_FULL)
  return(-1);
 return(0);
}

/**
 * e_replace_swap_across - e_replace_swap for an occurrence the wrap cuts: the
 * new text goes in first, then the old bytes behind it go, row by row.
 */
static int e_replace_swap_across(BUFFER *b, SCHIRM *s, int x, int y, int sn,
                                 unsigned char *text, int rn)
{
 POINT at;
 int off, line;

 at.y = y;
 at.x = x;
 line = e_buffer_line_place(b, &at, &off);
 if (rn > 0 && e_ins_nchar(b, s, text, x, y, rn) == E_CHAR_REFUSED)
  return(0);
 e_line_take_out(b, s, line, off + rn, sn);
 at = e_line_spot(b, line, off + rn);       /* behind the new text, where the search goes on */
 e_buffer_cursor_set(b, at.y, at.x);
 return(1);
}

/**
 * e_replace_swap - Take @sn characters out at (@x, @y) and put the @rn bytes
 * of @text in their place, inside the bracket of the replacement.
 * @b, @s: the buffer and its screen.
 *
 * What Search > Replace does with one hit.  The text goes in only when the
 * old text came out, so a replacement is never left as an insertion beside
 * the text it was to replace.
 * Return: 1 when the old text came out and the new went in, else 0.
 */
static int e_replace_swap(BUFFER *b, SCHIRM *s, int x, int y, int sn,
                          unsigned char *text, int rn)
{
 if (x + sn > wpe_row_len(b, y) && wpe_row_is_continuation(b, y + 1))
  return(e_replace_swap_across(b, s, x, y, sn, text, rn));
 if (e_del_nchar(b, s, x, y, sn) == E_CHAR_REFUSED)
  return(0);
 return(e_ins_nchar(b, s, text, x, y, rn) != E_CHAR_REFUSED);
}

/**
 * e_replace_bracketed - Replace @sn characters at (@x, @y) by the @rn bytes
 * of @text as one change of the rows, however many rows the new text takes.
 * @b, @s: the buffer and its screen.
 *
 * One Ctrl-U gives the old text back on the rows it stood on, wrapped as
 * they were; one Ctrl-R puts the new text in again, every byte.  When memory
 * cannot keep that record nothing is replaced and the status row says so.
 * Return: 1 when replaced, 0 when the window refused the replacement.
 */
static int e_replace_bracketed(BUFFER *b, SCHIRM *s, int x, int y, int sn,
                               unsigned char *text, int rn)
{
 int done;
 unsigned on_text = e_buffer_markers_between(b, y, x, y, x + sn);

 if (e_char_change_open(b, y, x, sn, rn, 's') != E_BUFFER_OK)
  return(0);
 done = e_replace_swap(b, s, x, y, sn, text, rn);
 e_buffer_markers_put_at(b, on_text, y, x);     /* on the first letter of what took its place */
 e_buffer_change_end(b);
 return(done);
}

/**
 * e_replace_occurrence - Replace @sn characters at (@x, @y) by the @rn
 * bytes of @text, as one Ctrl-U: what Search > Replace does with each
 * occurrence it changes.
 * @b, @s: the buffer and its screen.
 *
 * The whole replacement is one change of the rows it touches (the bracket
 * of the change owner), so one Ctrl-U gives the old text back on the rows it
 * stood on, and the breakpoints below a replacement that made its line wrap
 * go back with their code.  A replacement longer than a row takes several
 * rows, still one change.
 * An occurrence of no characters (a `^` or `$` that matched empty) is a
 * place: the replacement is put in there and nothing is taken out, and an
 * empty replacement changes nothing at all, not even the modified mark.
 * Return: 1 when the occurrence was replaced, 0 when the window refused it.
 */
int e_replace_occurrence(BUFFER *b, SCHIRM *s, int x, int y, int sn,
                         unsigned char *text, int rn)
{
 if (sn == 0 && rn == 0)
  return(1);                 /* an empty place made empty: nothing to record */
 if (e_buffer_change_refused(b))
  return(0);
 if (sn == 0)
  return(e_ins_nchar(b, s, text, x, y, rn) != E_CHAR_REFUSED);
 if (!e_buffer_change_fits(b, y, x, sn, "replace"))
 {
  wpe_buffer_say_partial(b);
  return(0);
 }
 return(e_replace_bracketed(b, s, x, y, sn, text, rn));
}

/* What the screen's owner calls the paint of a window's new text. */
#define E_REPLACED_TEXT_WHAT "a window's new text"

/**
 * e_window_paint_replaced_text - Draw a window whose lines were just replaced.
 * @f: the window.
 *
 * The window is opened over its new lines and the desk is drawn again, so
 * the user sees the new text, with the cursor where they were working,
 * instead of the old rows until the next key.  A window behind another (a
 * language server's format that came after the user went to another file)
 * is drawn only where it shows, the caret stays in the window in front,
 * and closing or moving that window shows the new lines, not the old ones.
 */
static void e_window_paint_replaced_text(FENSTER *f)
{
 if (e_window_slot(f->ed, f) != f->ed->mxedt)
 {
  e_window_show_written(f);
  return;
 }
 e_firstl(f, 1);                    /* re-open the view over the new lines */
 e_schirm(f, 1);
 e_rep_win_tree(f->ed);             /* full repaint */
 e_refresh();                       /* flush to the terminal now, not next key */
}

/* The screen's owner's turn for a window's new text that waited behind a
   box.  The window may have closed meanwhile: it is looked up, never
   followed. */
static void e_window_replaced_text_replay(void *data)
{
 int i;

 for (i = 1; i <= WpeEditor->mxedt; i++)
  if (WpeEditor->f[i] == (FENSTER *)data)
  {
   e_window_paint_replaced_text((FENSTER *)data);
   return;
  }
}

/**
 * e_window_show_replaced_text - Show the new text of a window a tool rewrote.
 * @f: the window whose lines an accepted Edit, a language server's edit or a
 * reload just replaced.
 *
 * What the user gains: the rewritten file is on the screen at once when
 * nothing is in the way, and under a box or a menu it is drawn the moment
 * that closes, on the window the user then sees.
 */
void e_window_show_replaced_text(FENSTER *f)
{
 wpe_paint_request(e_window_replaced_text_replay, f, E_REPLACED_TEXT_WHAT);
}

int e_make_undo(FENSTER *f)
{
 return(e_make_rudo(f, 0));
}

int e_make_redo(FENSTER *f)
{
 return(e_make_rudo(f, 1));
}

/**
 * e_record_text_ends_line - Does the text an 'r' or 's' record keeps end
 * with a line break?  Putting it back then breaks the line, and the cursor
 * is no longer behind the text.
 */
static int e_record_text_ends_line(const Undo *rec)
{
 const unsigned char *text = (const unsigned char *) rec->u.pt;

 return(rec->a.x > 0 && text[rec->a.x - 1] == '\n');
}

/**
 * e_rudo_text_back - Put back the characters a record removed, a line
 * break as a line break (never auto-indented again), and mark them.
 * @b, @s: the buffer and its screen; @rec: an 'r' or 's' record.
 *
 * The block is the text as it now stands: where the characters went in,
 * on the row a wrap took them to, up to the cursor behind them, which is
 * the start of the next row when a line break came back.  So Ctrl-K C or
 * Ctrl-K V right after the Undo copies exactly that text.
 */
static void e_rudo_text_back(BUFFER *b, SCHIRM *s, Undo *rec)
{
 unsigned char *text = (unsigned char *) rec->u.pt;
 int n = rec->a.x, chars = n;
 POINT begin = rec->b, end;

 if (n <= 0)
  return;                 /* a record of no characters puts nothing back */
 if (e_record_text_ends_line(rec))
  chars = n - 1;
 if (chars > 0 && e_ins_nchar(b, s, text, rec->b.x, rec->b.y, chars) != E_CHAR_REFUSED)
 {
  begin.y = b->b.y;
  begin.x = b->b.x - chars;
 }
 if (chars < n)
  e_car_ret_split(b, s);
 end = b->b;
 e_buffer_block_set(b, &begin, &end);
}

/**
 * e_rudo_replace_back - Undo or redo one replacement of Search > Replace.
 *
 * The inverse is recorded first, then the swap of the two strings runs
 * covered, so one Ctrl-R gives the replacement back; when the text put back
 * makes its line wrap, the inverse follows it to the row it went to.
 */
static void e_rudo_replace_back(BUFFER *b, SCHIRM *s, Undo *rec)
{
 Undo *inv;

 /* Set b->f->fd.rn to the length of the string being re-inserted
    (rec->a.x).  e_add_undo reads b->f->fd.rn to store as a.y in
    the reverse entry, so the next undo/redo knows the correct
    length of the OTHER string.  Kruse's original code assumed
    b->f->fd.rn was always current, but it was never synced from
    f->ed->fd.rn (the global search/replace state), causing a.y
    to contain uninitialized garbage (e.g. 189 instead of 5). */
 b->f->fd.rn = rec->a.x;
 inv = e_char_record('s', b, rec->b.x, rec->b.y, rec->a.y);
 e_buffer_cover_begin(b, NULL);
 e_del_nchar(b, s, rec->b.x, rec->b.y, rec->a.y);
 e_rudo_text_back(b, s, rec);
 if (!e_record_text_ends_line(rec))
  e_char_record_place(inv, b->b.x - rec->a.x, b->b.y);
 e_buffer_cover_end(b);
}

/**
 * e_overwrite_back - Undo or Redo one character typed over another.
 * @b: the buffer; @rec: the 'p' record, which keeps the character to write.
 *
 * The character that stands there now is kept first, on the other list, so
 * Ctrl-U of overwrite typing is followed by a Ctrl-R that types it again.
 */
static void e_overwrite_back(BUFFER *b, const Undo *rec)
{
 e_add_undo('p', b, rec->b.x, rec->b.y, 1);
 e_buffer_row_byte_over(b, rec->b.y, rec->b.x, rec->u.c);
}

/**
 * wpe_buffer_replay_kind - Replay a record of a kind of its own: none is
 * made any more.  Block commands keep the rows they replaced in the
 * records every key makes, so Ctrl-U and Ctrl-R of them are replayed by the
 * buffer owner like those of every other key.
 * @b: the buffer; @s: its screen; @rec: the record.
 * Return: E_BUFFER_RANGE, the record is refused.
 */
int wpe_buffer_replay_kind(BUFFER *b, SCHIRM *s, Undo *rec)
{
 wpe_buffer_trace("buffer replay of a record of kind %c refused", rec->type);
 return(E_BUFFER_RANGE);
}

/**
 * wpe_buffer_replay_on_shell - Replay character record @rec on a shell
 * whose row 0 is row @y0 of the buffer the record belongs to.
 * @shell: the shell, filled with copies of the rows the replay may touch;
 * @s: its screen; @rec: an 'a' 'r' 's' or 'p' record, read only.
 *
 * The same primitive that made the change replays it, so an Undo joins
 * and wraps exactly as typing did; on the shell, a refusal for want of
 * memory counts there (wpe_buffer_say_nomem) and the user's text is never
 * touched.  The inverses the primitives record stay on the shell's list
 * until the owner moves them onto the buffer's.  An overwrite ('p') puts
 * the other character back and records the one it replaces, so Redo of an
 * undone overwrite types it over again; that record is memory too, so the
 * Undo of overwrite typing is refused whole when it cannot be had, never
 * made without its Redo.
 */
void wpe_buffer_replay_on_shell(BUFFER *shell, SCHIRM *s, const Undo *rec, int y0)
{
 Undo at = *rec;

 e_buffer_record_at(&at, at.b.y - y0, at.b.x);
 at.next = NULL;
 if (at.type == 'r')
  e_rudo_text_back(shell, s, &at);
 else if (at.type == 's')
  e_rudo_replace_back(shell, s, &at);
 else if (at.type == 'a')
  e_del_nchar(shell, s, at.b.x, at.b.y, at.a.x);
 else if (at.type == 'p')
  e_overwrite_back(shell, &at);
}

int e_make_rudo(FENSTER *f, int sw)
{
 BUFFER *b;
 SCHIRM *s;
 const char *action;
 WpeWork work;
 char said[E_SAY_STOPPED_ROOM];
 int i, r, eol;

 /* Undo and Redo act on the window the user is looking at, or say why not:
    they used to reach down to the first text window and undo a change in a
    file the user could not see. */
 if (sw)
  action = "Redo";
 else
  action = "Undo";
 f = e_edit_window(f, action);
 if (f == NULL)
  return(0);
 b = e_window_text(f);  s = e_window_screen(f);
 eol = b->eol;
 e_work_begin(&work, action, 0);
 if (!sw)
  r = e_buffer_undo(b, s);
 else
  r = e_buffer_redo(b, s);
 e_work_end(&work);
 if (r == E_BUFFER_STOPPED)
 {
  e_work_stopped_line(said, sizeof said, sw ? E_SAY_REDO_STOPPED : E_SAY_UNDO_STOPPED);
  e_status_say_until_key(f, said);
  return(-1);
 }
 if (r == E_BUFFER_NOTHING)
 {
  if (!sw)
   e_status_say_until_key(f, E_SAY_NO_UNDO);
  else
   e_status_say_until_key(f, E_SAY_NO_REDO);
  return(-1);
 }
 e_schirm(f, 1);
 if (b->eol != eol)
  e_pr_filetype(f);           /* the step was a change of the line breaks: the frame letter follows */
 e_cursor(f, 1);
 wpe_test_replay_done();     /* the step is replayed and drawn: a test may read it now */
#ifdef DEBUGGER
 {
  /* The buffer just changed wholesale (undo or redo).  The per-keystroke LSP
     hook debounces on Enter, which an undo never sends -- so push the restored
     text to the server now, or its diagnostics/inlays would describe the
     pre-undo text (e.g. the errors vanish after undoing a quick-fix). */
  extern void e_lsp_after_bulk_edit(FENSTER *f);
  e_lsp_after_bulk_edit(f);
 }
#endif
 return(0);
}

/**
 * e_make_postf - Name the autosave or emergency-save file of a window.
 * @out/@n: receive @name followed by @pf (".ASV", ".ESV"); @name, @pf: the
 * window's name and the ending.
 *
 * The file saved beside the user's own must be that file's name with an
 * ending, never a cut of it: a name that does not fit leaves nothing saved
 * and nothing removed.
 * Return: @out, or NULL (with @out empty) when the name does not fit.
 */
char *e_make_postf(char *out, size_t n, const char *name, const char *pf)
{
 if (wpe_path_copy(out, n, name) || wpe_path_cat(out, n, pf))
  return(NULL);
 return(out);
}

/* ---- the editor's side of the buffer owner (we_buffer.h) ---- */

/**
 * wpe_buffer_syntax_changed - Recompute the colours of a window from line @y.
 * @b: the buffer whose lines changed.
 *
 * Every line the change touched is recomputed, then on to the first line
 * whose starting state did not change: after a tool rewrote the file, its
 * colours are the ones the same text has when opened fresh.
 */
void wpe_buffer_syntax_changed(BUFFER *b, int y)
{
 int i, before, until;

 if (b->f == NULL || b->f->c_sw == NULL || b->f->c_st == NULL || y >= b->mxlines)
  return;
 if (y < 0)
  y = 0;
 until = b->syn_hi;
 if (wpe_syn_rule_marks_continued_rows(b->f->c_st) && y > 0)
  b->f->c_sw[y] = e_syntax_state_after(b, y - 1, b->f->c_sw[y - 1]);
 for (i = y; i < b->mxlines - 1; i++)
 {
  before = b->f->c_sw[i+1];
  b->f->c_sw[i+1] = e_syntax_state_after(b, i, b->f->c_sw[i]);
  if (before == b->f->c_sw[i+1] && i + 1 > until)
   break;
 }
 wpe_buffer_trace("syntax walk from=%d rows=%d", y, i - y);
}

/**
 * wpe_buffer_say_nomem - Say on the status row that a change was refused
 * for want of memory; the text is as it was.
 * @what: the change, in the user's words.
 *
 * It stays until the next key: a command picked from a menu says it before
 * the menu closes, and the closing draws the function keys over a line that
 * does not stay.
 */
void wpe_buffer_say_nomem(BUFFER *b, const char *what)
{
 char line[E_BUFFER_SAY_MAX];

 if (e_buffer_is_shell(b))
 {
  e_buffer_shell_refused(b);
  wpe_buffer_trace("buffer shell nomem %s", what);
  return;
 }
 snprintf(line, sizeof line, E_BUFFER_SAY_FMT, what);
 wpe_buffer_trace("buffer nomem %s", what);
 if (WpeEditor != NULL && WpeEditor->mxedt >= 0)
  e_status_say_until_key(WpeEditor->f[WpeEditor->mxedt], line);
}

/**
 * wpe_buffer_say_shape - Say on the status row that a change was refused
 * because the rows it would make do not fit a line (wider than Max.
 * Columns, or past the text); the text is as it was.
 * @what: the change, in the user's words.
 *
 * Without it the key would seem to do nothing, and the user would not know
 * whether to try again or to look for another way.
 */
void wpe_buffer_say_shape(BUFFER *b, const char *what)
{
 char line[E_BUFFER_SAY_MAX];

 if (e_buffer_is_shell(b))
 {
  e_buffer_shell_refused(b);
  wpe_buffer_trace("buffer shell shape %s", what);
  return;
 }
 snprintf(line, sizeof line, E_BUFFER_SAY_SHAPE_FMT, what);
 wpe_buffer_trace("buffer shape %s", what);
 if (WpeEditor != NULL && WpeEditor->mxedt >= 0)
  e_status_say_until_key(WpeEditor->f[WpeEditor->mxedt], line);
}

/**
 * wpe_buffer_say_undo - Say on the status row why Undo lost steps.
 * @why: E_BUFFER_SAY_UNDO_MOVED (a Ctrl-U or Ctrl-R found other rows than the
 * ones its record left, and was not made) or E_BUFFER_SAY_UNDO_EMPTIED (a
 * change could not keep its record, so the steps before it were dropped).
 *
 * Without the line the key would seem to do nothing and the user would not
 * know that older steps are gone.  A shell counts the refusal and says
 * nothing: the action it belongs to says it once.
 */
void wpe_buffer_say_undo(BUFFER *b, int why)
{
 const char *line = E_BUFFER_SAY_UNDO_EMPTIED_TEXT;

 if (e_buffer_is_shell(b))
 {
  e_buffer_shell_refused(b);
  wpe_buffer_trace("buffer shell undo said %d", why);
  return;
 }
 if (why == E_BUFFER_SAY_UNDO_MOVED)
  line = E_BUFFER_SAY_UNDO_MOVED_TEXT;
 wpe_buffer_trace("buffer undo said %d", why);
 if (WpeEditor != NULL && WpeEditor->mxedt >= 0)
  e_status_say(WpeEditor->f[WpeEditor->mxedt], line);
}

/** wpe_buffer_work_stop - The text's owner asks the user's stop of a long work (we_cancel.c). */
int wpe_buffer_work_stop(void)
{
 return(e_work_stop());
}

/** wpe_buffer_work_finish - The text's owner asks the last time, before it changes the text. */
int wpe_buffer_work_finish(void)
{
 return(e_work_finish());
}

/**
 * wpe_buffer_say_partial - Say on the status row that a replacement was
 * skipped because the match covers only part of a character.
 *
 * A regular expression such as "." can match one byte of an accented
 * letter; replacing it would leave bytes that are no text, so the hit is
 * left as it is.  Without the line the user would see the hit stepped over
 * and not know why it was not replaced.  Replace All goes on to the next hit.
 */
void wpe_buffer_say_partial(BUFFER *b)
{
 (void) b;
 wpe_buffer_trace("buffer replace refused: the match is part of a character");
 if (WpeEditor != NULL && WpeEditor->mxedt >= 0)
  e_status_say(WpeEditor->f[WpeEditor->mxedt], E_BUFFER_SAY_PARTIAL);
}

/**
 * e_say_nomem_until_key - As wpe_buffer_say_nomem, with the line kept on
 * the status row until the user presses a key.
 * @what: the action, in the user's words.
 *
 * For a refusal the editor goes on drawing over: a file named on the
 * command line that could not be opened is followed at once by the File
 * Manager, which would put its key hints back before the line was read.
 */
static void e_say_nomem_until_key(const char *what)
{
 wpe_buffer_trace("buffer nomem %s", what);
 e_status_keep_nomem(what);
}

/**
 * e_status_keep_nomem - Keep the line that says @what was not made for want
 * of memory on the status row until the user presses a key.
 *
 * For a command run from a menu: the redraw that follows it would take the
 * line away before the user read it.  The refusal itself was already said
 * and traced.
 */
void e_status_keep_nomem(const char *what)
{
 char line[E_BUFFER_SAY_MAX];

 snprintf(line, sizeof line, E_BUFFER_SAY_FMT, what);
 if (WpeEditor != NULL && WpeEditor->mxedt >= 0)
  e_status_say_until_key(WpeEditor->f[WpeEditor->mxedt], line);
}

/**
 * wpe_buffer_trace - Write one line about the buffer owner to the file
 * $XWPE_UI_TRACE names, so a test can count the records of one action.
 * The line goes through the one trace writer, so a trace past the session's
 * file size limit costs the line and not the editor.
 */
void wpe_buffer_trace(const char *fmt, ...)
{
 va_list ap;

 va_start(ap, fmt);
 wpe_trace_vline(getenv("XWPE_UI_TRACE"), fmt, ap);
 va_end(ap);
}

