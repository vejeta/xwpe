/* we_testdump.c -- the editor's state, written for a test each time the
   editor waits for a key (see we_testdump.h for the format).
   Copyright (C) 2026 Juan Manuel Méndez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Only the C library is used to write: the dump never draws, never moves
   the cursor and never changes what the editor holds.  It reads the
   windows, their buffers and the search strings, and it counts the keys the
   test sent. */

#include "edit.h"
#include "we_rowread.h"
#include "we_buffer.h"
#include "we_lineend.h"
#include "we_testdump.h"
#include "we_ai.h"
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

/* The variable that names the descriptor, and what it holds when unset. */
#define DUMP_FD_VAR           "XWPE_TEST_DUMP_FD"
#define DUMP_FD_NONE          (-1)
/* Nested places that read keys (a dialog opened from a dropdown, a message
   over a dialog); deeper ones are counted but not named. */
#define DUMP_CTX_MAX          16
/* The longest dialog title the header names; longer ones are cut. */
#define DUMP_TITLE_MAX        64
/* The dump buffer grows by at least this much. */
/* The first byte above printable ASCII, and the last printable one. */
#define DUMP_PRINT_FIRST      0x20
#define DUMP_PRINT_LAST       0x7e
/* A screen cell's code: DEL, the first code above the C1 controls, and what a
   cell that holds no character is written as. */
#define DUMP_DEL              0x7f
#define DUMP_NONCONTROL_FIRST 0xa0
#define DUMP_NOT_A_CHAR       '?'
/* No key has been dumped yet. */
#define DUMP_SEQ_NONE         (-1L)
/* How an L line says the line ends: with its line break, or as a soft row
   the next row continues. */
#define DUMP_END_HARD         'H'
#define DUMP_END_SOFT         'S'
/* The top window's number before the editor has its windows. */
#define DUMP_TOP_NONE         (-1)

/* One place the editor is reading keys from. */
typedef struct
{
 WpeTestCtx kind;
 char title[DUMP_TITLE_MAX];
 int asked;          /* a question is read here: the counts below are its own */
 int dropped;        /* presses the question ignored before it was shown */
 int pasted;         /* pasted text it ignored */
} DumpCtx;

/* The text of one dump, built before it is written in one go. */
typedef struct
{
 WpeFmtText text;         /* a heap text: it ends in memory out and the dump is not written */
} DumpBuf;

static int dump_fd = DUMP_FD_NONE;
static long dump_keys = 0;              /* keys the test sent, taken by the reader */
static long dump_last_seq = DUMP_SEQ_NONE;
static int dump_autosaved = 0;
static long dump_says = 0;              /* status lines said since the last dump */
static long dump_replays = 0;           /* Undos and Redos finished since the start */
static DumpCtx dump_ctx[DUMP_CTX_MAX];
static int dump_ctx_depth = 0;
static int (*dump_real_getch)(void);
static int (*dump_real_take)(int want);
static int (*dump_real_typed)(int *key);
static int (*dump_real_paste_take)(unsigned char *out, int room);
static const OPTK *dump_menu_rows = NULL;   /* the open dropdown's rows, or NULL */
static int dump_menu_bar = 0;               /* the bar entry it hangs from */
static int dump_menu_count = 0;             /* how many rows it has */

/* ---- the buffer ---- */

/**
 * dump_printf - Add formatted text to @d.
 * The dump has no bound: it grows with the text, and when memory runs out
 * the dump is dropped whole instead of being written cut.
 */
static void dump_printf(DumpBuf *d, const char *fmt, ...) WPE_FMT_PRINTF(2, 3);

static void dump_printf(DumpBuf *d, const char *fmt, ...)
{
 va_list ap;

 va_start(ap, fmt);
 wpe_fmt_vadd(&d->text, fmt, ap);
 va_end(ap);
}

/**
 * dump_byte_is_plain - May byte @c go into the dump as it is?
 * @space_plain: 0 where a space separates fields (a name, a search string).
 */
static int dump_byte_is_plain(unsigned char c, int space_plain)
{
 if (c == '\\')
  return 0;
 if (c == ' ')
  return space_plain;
 return c > DUMP_PRINT_FIRST && c <= DUMP_PRINT_LAST;
}

/**
 * dump_bytes - Add @n bytes of @s to @d, every byte a test could not read
 * back as itself written \xHH.
 * @space_plain: as dump_byte_is_plain.
 */
static void dump_bytes(DumpBuf *d, const unsigned char *s, int n, int space_plain)
{
 int i;

 for (i = 0; i < n; i++)
 {
  if (dump_byte_is_plain(s[i], space_plain))
   wpe_fmt_add_bytes(&d->text, (const char *)&s[i], 1);
  else
   dump_printf(d, "\\x%02x", s[i]);
 }
}

/**
 * dump_string - Add the C string @s (none: "-") to @d, spaces escaped.
 */
static void dump_string(DumpBuf *d, const char *s)
{
 if (s == NULL || *s == '\0')
 {
  dump_printf(d, "-");
  return;
 }
 dump_bytes(d, (const unsigned char *)s, (int)strlen(s), 0);
}

/**
 * dump_write - Write the whole dump to the test's descriptor.
 *
 * A test that stopped reading makes the editor wait here, as a terminal
 * that stopped reading does; a test that closed its end ends the dumps
 * (the editor ignores SIGPIPE) and the editor goes on.
 */
static void dump_write(const char *s, size_t len)
{
 size_t done = 0;
 ssize_t n;

 while (done < len)
 {
  n = write(dump_fd, s + done, len - done);
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
  {
   dump_fd = DUMP_FD_NONE;
   return;
  }
  done += (size_t)n;
 }
}

/* ---- what the dump says ---- */

/**
 * dump_ctx_top - The place the keys are read from now, or NULL for none.
 *
 * A depth over the stack's room is counted but not named, so it has no
 * record to give back.
 */
static DumpCtx *dump_ctx_top(void)
{
 if (dump_ctx_depth < 1 || dump_ctx_depth > DUMP_CTX_MAX)
  return NULL;
 return &dump_ctx[dump_ctx_depth - 1];
}

/**
 * dump_ctx_name - Add to @d the name of the place the editor reads keys
 * from, as the header gives it.
 * @waiting: the editor waits for something other than a key (a command it
 * runs, a program's output), and looks at the keyboard only in passing.
 */
static void dump_ctx_name(DumpBuf *d, int waiting)
{
 FENSTER *top;

 if (waiting)
 {
  dump_printf(d, "wait");
  return;
 }
 if (dump_ctx_depth > 0 && dump_ctx_depth <= DUMP_CTX_MAX)
 {
  DumpCtx *c = &dump_ctx[dump_ctx_depth - 1];

  if (c->kind == WPE_TEST_CTX_PREFIX)
   dump_printf(d, "prefix");
  else if (c->kind == WPE_TEST_CTX_MENU)
   dump_printf(d, "menu");
  else if (c->kind == WPE_TEST_CTX_MESSAGE)
   dump_printf(d, "message");
  else if (c->kind == WPE_TEST_CTX_QUESTION)
  {
   dump_printf(d, "question:");
   dump_string(d, c->title);
  }
  else
  {
   dump_printf(d, "dialog:");
   dump_string(d, c->title);
  }
  return;
 }
 if (WpeEditor == NULL || WpeEditor->mxedt < 1)
 {
  dump_printf(d, "menu");
  return;
 }
 top = WpeEditor->f[WpeEditor->mxedt];
 if (top != NULL && top->dtmd == DTMD_FILEMANAGER)
  dump_printf(d, "filemanager");
 else if (top != NULL && !DTMD_ISTEXT(top->dtmd))
  dump_printf(d, "window");
 else if (wpe_paint_modal_depth() > 0)
  dump_printf(d, "box");
 else
  dump_printf(d, "edit");
}

/**
 * dump_step_records - Add the records of the newest step of list @u: for
 * each, "<kind>:<row>:<column>:<bytes>" (a character record, its place and
 * the bytes it names) or "R:<span>:<old rows>:<new rows>:<change>" followed
 * by the four places a change record keeps (row and column of where the
 * change starts and ends in the rows a replay gives back, then in the rows
 * the change left; -1 for a plain line record), then what its replay will
 * restore: the block it found (begin, end), the cursor, its flags, and the
 * block the change left (begin, end); joined by commas; "-" for an empty
 * list.
 *
 * The newest step of the Undo list is what the last action recorded, that
 * of the Redo list what the last Undo replayed, and the other way round
 * after a Redo.  A test reads from it how the action was cut in pieces.
 */
static void dump_step_records(DumpBuf *d, const Undo *u)
{
 int first = 1;

 if (u == NULL)
 {
  dump_printf(d, "-");
  return;
 }
 for (;; u = u->next)
 {
  dump_printf(d, first ? "" : ",");
  first = 0;
  if (u->type == E_UNDO_LINES)
  {
   dump_printf(d, "R:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d", u->span, u->n_old, u->n_new,
               u->change, u->start_back.y, u->start_back.x, u->end_back.y, u->end_back.x,
               u->start_fwd.y, u->start_fwd.x, u->end_fwd.y, u->end_fwd.x);
   dump_printf(d, ":%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d", u->a.y, u->a.x, u->e.y, u->e.x,
               u->b.y, u->b.x, u->flags, u->blk_left[0].y, u->blk_left[0].x,
               u->blk_left[1].y, u->blk_left[1].x);
  }
  else
   dump_printf(d, "%c:%d:%d:%d", u->type, u->b.y, u->b.x, u->a.x);
  if (!(u->flags & E_UNDO_MORE) || u->next == NULL)
   break;
 }
}

/**
 * dump_steps - How many Ctrl-U (or Ctrl-R) presses list @u holds.
 *
 * A record flagged E_UNDO_MORE is part of the step of the record below it,
 * so every record without the flag ends one step.
 */
static int dump_steps(const Undo *u)
{
 int n = 0;

 for (; u != NULL; u = u->next)
  if (!(u->flags & E_UNDO_MORE))
   n++;
 return n;
}

/**
 * dump_window_is_text - Does window @f hold lines a test can read?
 */
static int dump_window_is_text(FENSTER *f)
{
 return f != NULL && DTMD_ISTEXT(f->dtmd) && e_window_text(f) != NULL
        && e_window_screen(f) != NULL && wpe_rows_exist(e_window_text(f));
}

/**
 * dump_window_locked - Does window @f refuse typing, as the padlock says?
 *
 * Asked through the owner's silent predicate: the dump must not draw.
 */
static int dump_window_locked(FENSTER *f)
{
 return wpe_window_closed(f);
}

/**
 * dump_breakpoints - Add the window's breakpoint rows ("-" for none).
 */
static void dump_breakpoints(DumpBuf *d, FENSTER *f)
{
#ifdef DEBUGGER
 int i, *brp = e_window_screen(f)->brp;

 if (brp != NULL && brp[0] > 0)
 {
  dump_printf(d, "%d", brp[1]);
  for (i = 2; i <= brp[0]; i++)
   dump_printf(d, ",%d", brp[i]);
  return;
 }
#endif
 (void)f;
 dump_printf(d, "-");
}

/**
 * dump_markers - Add the window's Ctrl-K 0..9 place markers as x,y pairs.
 */
static void dump_markers(DumpBuf *d, SCHIRM *s)
{
 int i, n = (int)(sizeof s->pt / sizeof s->pt[0]);

 dump_printf(d, "%d,%d", s->pt[0].x, s->pt[0].y);
 for (i = 1; i < n; i++)
  dump_printf(d, "/%d,%d", s->pt[i].x, s->pt[i].y);
}

/**
 * dump_find_mark - Add the window's find hit as its start and its end, row
 * and column each (-1,-1 for a hit that is not shown), the way mb= and me=
 * give the block.
 */
static void dump_find_mark(DumpBuf *d, SCHIRM *s)
{
 if (s->fa.y < 0)
  dump_printf(d, "-1,-1/-1,-1");
 else
  dump_printf(d, "%d,%d/%d,%d", s->fa.y, s->fa.x, s->fe.y, s->fe.x);
}

/**
 * dump_window_head - Add the W line of window @n.
 *
 * Its rows= field is the first row wider than Max. Columns or not
 * ended as a row ends (-1 for none), so a key that left a row past the
 * margin is seen at the key, even where the primitive wrote it in place.
 * Its pos= field names the first position that is not a place of the text
 * (-1 for none), and fm= gives the find hit's start and end.
 */
static void dump_window_head(DumpBuf *d, int n, FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);

 dump_printf(d, "W %d ", n);
 dump_string(d, f->datnam);
 dump_printf(d, " ro=%d mx=%d y=%d x=%d mb=%d,%d me=%d,%d ks=%d,%d",
             dump_window_locked(f), b->mx.x, b->b.y, b->b.x,
             s->mark_begin.y, s->mark_begin.x, s->mark_end.y, s->mark_end.x,
             s->ks.y, s->ks.x);
 dump_printf(d, " ins=%d flg=%d save=%d view=%d,%d,%d,%d,%d,%d pt=",
             f->ins, f->flg, f->save, s->c.y, s->c.x, f->a.y, f->a.x,
             f->e.y, f->e.x);
 dump_markers(d, s);
 dump_printf(d, " brp=");
 dump_breakpoints(d, f);
 dump_printf(d, " ud=%d rd=%d rows=%d pos=%d fm=", dump_steps(b->ud), dump_steps(b->rd),
             e_buffer_rows_check(b), e_buffer_first_misplaced(b));
 dump_find_mark(d, s);
 dump_printf(d, " recu=");
 dump_step_records(d, b->ud);
 dump_printf(d, " recr=");
 dump_step_records(d, b->rd);
 dump_printf(d, " eol=%s final=%d nul=%d\n", e_eol_name(b), b->final_break, b->nul_dropped);
}

/**
 * dump_window_lines - Add one L line per line of window @n.
 */
static void dump_window_lines(DumpBuf *d, int n, FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 int i;

 for (i = 0; i < b->mxlines; i++)
 {
  if (!wpe_row_stored(b, i))
  {
   dump_printf(d, "L %d %c \n", n, DUMP_END_SOFT);
   continue;
  }
  if (wpe_row_ends_line(b, i))
   dump_printf(d, "L %d %c ", n, DUMP_END_HARD);
  else
   dump_printf(d, "L %d %c ", n, DUMP_END_SOFT);
  dump_bytes(d, wpe_row_bytes(b, i, NULL), wpe_row_len(b, i), 1);
  dump_printf(d, "\n");
 }
}

/**
 * dump_windows - Add every text window, window 0 (the clipboard) first.
 */
static void dump_windows(DumpBuf *d)
{
 int i;

 if (WpeEditor == NULL)
  return;
 for (i = 0; i <= WpeEditor->mxedt && i <= MAXEDT; i++)
 {
  FENSTER *f = WpeEditor->f[i];

  if (!dump_window_is_text(f))
   continue;
  dump_window_head(d, i, f);
  dump_window_lines(d, i, f);
 }
}

/**
 * dump_screen_scalar - Add one code point of a screen cell to @d.
 * @ch: the code; below a blank or in the C1 range (the frame's line pieces)
 * it is written \xHH, above ASCII as its UTF-8 bytes.
 */
static void dump_screen_scalar(DumpBuf *d, int ch)
{
 unsigned char utf8[E_UTF8_MAX_BYTES];
 int bytes;

 if (ch >= DUMP_PRINT_FIRST && ch <= DUMP_PRINT_LAST)
 {
  unsigned char one = (unsigned char)ch;

  dump_bytes(d, &one, 1, 1);
  return;
 }
 if (ch < DUMP_PRINT_FIRST || (ch >= DUMP_DEL && ch < DUMP_NONCONTROL_FIRST))
 {
  dump_printf(d, "\\x%02x", ch & 0xff);
  return;
 }
 if (ch > E_UTF8_LAST_CODEPOINT ||
     (ch >= E_UTF8_SURROGATE_LO && ch <= E_UTF8_SURROGATE_HI))
 {
  dump_printf(d, "\\x%02x", DUMP_NOT_A_CHAR);
  return;
 }
 bytes = e_utf8_encode(ch, utf8);
 dump_bytes(d, utf8, bytes, 1);
}

/**
 * dump_screen_cell - Add the character of one screen cell to @d.
 * @cell: the cell; its code points are written as dump_screen_scalar does,
 * the base first and then its marks.
 *
 * What the reader gets: the cell as the grid holds it, a letter with its
 * accents as the bytes the file holds, and never a handle's number.
 */
static void dump_screen_cell(DumpBuf *d, const SCREENCELL *cell)
{
 int scalars[WPE_CELL_SCALARS_MAX];
 int n = wpe_cell_scalars(cell->ch, scalars);
 int i;

 for (i = 0; i < n; i++)
  dump_screen_scalar(d, scalars[i]);
}

/**
 * dump_screen_row - Add the R line of screen row @y, unless it is blank.
 *
 * What the reader gets: what the editor drew in that row, a wide character
 * once (its spacer skipped), without the blanks at its end, so a test reads
 * what the user sees from the cells and never from the fit's own answer.
 */
static void dump_screen_row(DumpBuf *d, int y)
{
 const SCREENCELL *row = schirm + (size_t)y * (size_t)MAXSCOL;
 int last = -1;
 int x;

 for (x = 0; x < MAXSCOL; x++)
  if (row[x].ch != ' ' && !(row[x].flags & CELL_WIDE_SPACER))
   last = x;
 if (last < 0)
  return;
 dump_printf(d, "R %d ", y);
 for (x = 0; x <= last; x++)
 {
  if (row[x].flags & CELL_WIDE_SPACER)
   continue;
  dump_screen_cell(d, &row[x]);
 }
 dump_printf(d, "\n");
}

/**
 * dump_screen - Add one R line per screen row that holds something.
 */
static void dump_screen(DumpBuf *d)
{
 int y;

 if (!wpe_grid_ready())
  return;
 for (y = 0; y < MAXSLNS; y++)
  dump_screen_row(d, y);
}

/**
 * dump_menu - Add the M line: the dropdown that is open, if one is.
 *
 * A test on a display with no text screen reads the menu's shape here, the
 * way a terminal test reads it from the screen: which entry of the bar it
 * hangs from, how many rows it has and the text of each, keys included.
 */
static void dump_menu(DumpBuf *d)
{
 int i;

 if (dump_menu_rows == NULL || dump_ctx_depth == 0 ||
     dump_ctx[dump_ctx_depth - 1].kind != WPE_TEST_CTX_MENU)
  return;
 dump_printf(d, "M %d %d ", dump_menu_bar, dump_menu_count);
 for (i = 0; i < dump_menu_count; i++)
 {
  if (i > 0)
   dump_printf(d, "|");
  dump_bytes(d, (const unsigned char *)dump_menu_rows[i].t,
             (int)strlen(dump_menu_rows[i].t), 1);
 }
 dump_printf(d, "\n");
}

/**
 * dump_find - Add the F line: what Find and Replace will look for.
 */
static void dump_find(DumpBuf *d)
{
 if (WpeEditor == NULL)
  return;
 dump_printf(d, "F ");
 dump_string(d, WpeEditor->fd.search);
 dump_printf(d, " ");
 dump_string(d, WpeEditor->fd.replace);
 dump_printf(d, " %u\n", WpeEditor->fd.sw);
}

/**
 * dump_ask_counts - Say what the question read now ignored, while one is read.
 * @d: the dump being written.
 *
 * A row that sent keys before a question was on the screen learns from these
 * two fields that the question threw them away, and whether pasted text was
 * among them, without reading a trace of its own.
 */
static void dump_ask_counts(DumpBuf *d)
{
 DumpCtx *c = dump_ctx_top();

 if (c == NULL || !c->asked)
  return;
 dump_printf(d, " dropped=%d pasted=%d", c->dropped, c->pasted);
}

/**
 * dump_state - Write one whole dump for the keys taken so far.
 * @waiting: as dump_ctx_name.
 */
static void dump_state(int waiting)
{
 DumpBuf d;
 char *text;
 size_t len;
 int top = DUMP_TOP_NONE;

 wpe_fmt_begin_heap(&d.text);
 if (WpeEditor != NULL)
  top = WpeEditor->mxedt;
 dump_printf(&d, "S %ld ctx=", dump_keys);
 dump_ctx_name(&d, waiting);
 dump_printf(&d, " top=%d autosaved=%d says=%ld replays=%ld", top, dump_autosaved, dump_says,
             dump_replays);
 dump_ask_counts(&d);
 dump_printf(&d, "\n");
 dump_windows(&d);
 dump_screen(&d);
 dump_menu(&d);
 dump_find(&d);
 dump_printf(&d, "E %ld\n", dump_keys);
 text = wpe_fmt_end_heap(&d.text, &len);
 if (text != NULL)
  dump_write(text, len);
 free(text);
 dump_autosaved = 0;
 dump_says = 0;
 dump_last_seq = dump_keys;
}

/**
 * dump_keyboard_pending - Has the terminal a key the editor has not read?
 *
 * Only the terminal's keyboard is looked at; under X11 or Wayland the
 * answer is "none" and each read is dumped, which costs time, not truth:
 * the test waits for the dump that counts all its keys.
 */
static int dump_keyboard_pending(void)
{
 int n = 0;

 if (e_u_keys_read_ahead != NULL && e_u_keys_read_ahead() > 0)
  return 1;
 if (ioctl(STDIN_FILENO, FIONREAD, &n) == 0 && n > 0)
  return 1;
 return 0;
}

/* ---- the reader ---- */

/**
 * wpe_test_dump_idle - The editor is about to block for a key: write what
 * it holds.
 *
 * The screen is brought up to date first, so a test that reads the dump's
 * end has the screen of the same moment in its terminal already.
 */
void wpe_test_dump_idle(void)
{
 if (dump_fd == DUMP_FD_NONE)
  return;
 if (e_u_refresh)
  e_refresh();
 dump_state(0);
}

/**
 * dump_return_is_sent_key - Is what the reader returned a key the test sent?
 * @c: what the display's key reader just returned.
 *
 * What the user gains: the count a dump carries keeps meaning "the keys the
 * test sent", so a test that sent two keys is answered by a dump that says
 * two and never waits for a key it did not write.  The editor tells itself
 * things with codes of its own: a build ending moves the window the user was
 * in back to the front and the wait that noticed it returns WPE_TOP_CHANGED,
 * a new terminal size returns WPE_RESIZE, a wheel step returns its own code.
 * The harness sent none of them, so counting one puts the dump's number ahead
 * of the test, which then reports a key that was split when nothing at all
 * was typed.
 *
 * The rule is the terminal reader's own (we_term.c, e_t_press_counts): a code
 * of the editor's own in the key space is no key the test sent.  A character
 * the user really typed never has such a number, so it still counts.
 * Return: non-zero when @c counts as a key the test sent.
 */
static int dump_return_is_sent_key(int c)
{
 if (wpe_key_is_notice(c))
  return 0;
 return 1;
}

/**
 * dump_getch - The display's key reader, with the dump before it blocks.
 *
 * Every key the editor reads, in the text, a prefix, a menu, a dialog or
 * the File Manager, passes here, so a test sees one dump per key it sends
 * (the last one counting all of them), wherever the key lands.
 */
static int dump_getch(void)
{
 int c;

 if (!dump_keyboard_pending())
  wpe_test_dump_idle();
 c = dump_real_getch();
 if (dump_return_is_sent_key(c))
  dump_keys++;
 return c;
}

/**
 * dump_take_key - The display's look at the keyboard without waiting, with
 * one dump the first time it finds no key for the keys taken so far.
 *
 * A loop that must not wait for keys (a program the Run menu started, a
 * short command Esc may end) asks here between other waits; the dump says
 * the editor has taken every key sent and is busy, once, not each time.
 */
static int dump_take_key(int want)
{
 int c = dump_real_take(want);

 if (c != 0)
 {
  if (dump_return_is_sent_key(c))
   dump_keys++;
  return c;
 }
 if (dump_fd != DUMP_FD_NONE && dump_last_seq != dump_keys)
 {
  if (e_u_refresh)
   e_refresh();
  dump_state(1);
 }
 return 0;
}

/**
 * dump_typed_take - The display's take of one thing typed, with the same
 * single dump as dump_take_key when it finds nothing for the keys counted so far.
 * @key: as the display's take.
 *
 * A waiting box takes its keys here (and keeps the keys typed before it):
 * the keys it takes are not counted, because they are not given to a reader.
 * A key a hold kept is counted once, when it is given back
 * (wpe_test_dump_key_given_back).
 */
static int dump_typed_take(int *key)
{
 int kind = dump_real_typed(key);

 if (kind == WPE_TYPED_NONE && dump_fd != DUMP_FD_NONE && dump_last_seq != dump_keys)
 {
  if (e_u_refresh)
   e_refresh();
  dump_state(1);
 }
 return kind;
}

/**
 * dump_paste_text_take - The display's take of a stretch of pasted text, its
 * characters counted as the keys they are.
 * @out, @room: as the display's take.
 *
 * The text does not pass the key reader, where a key the test sent is counted,
 * so each character is counted here.
 */
static int dump_paste_text_take(unsigned char *out, int room)
{
 int n = dump_real_paste_take(out, room), i;

 for (i = 0; i < n; i++)
  if (!e_utf8_is_continuation(out[i]))
   dump_keys++;
 return n;
}

/**
 * wpe_test_dump_key_given_back - A key a waiting box kept is given to a reader.
 * @c: the key.
 *
 * It did not pass the display's reader, which is where a key the test sent
 * is counted, so it is counted here, once.
 */
void wpe_test_dump_key_given_back(int c)
{
 if (dump_fd != DUMP_FD_NONE && dump_return_is_sent_key(c))
  dump_keys++;
}

/**
 * dump_fd_is_the_display - Is @fd one of the editor's standard streams, or a
 * terminal?
 *
 * A dump written there would draw on the user's screen, and closing it for
 * the programs the editor starts would take their output away; so a test
 * that names such a descriptor by mistake gets no dump instead.
 */
static int dump_fd_is_the_display(int fd)
{
 return fd <= STDERR_FILENO || isatty(fd);
}

/**
 * dump_fd_from_env - The descriptor $XWPE_TEST_DUMP_FD names, open for
 * writing and not the display, or DUMP_FD_NONE.
 */
static int dump_fd_from_env(void)
{
 const char *v = getenv(DUMP_FD_VAR);
 char *end;
 long fd;
 int fl;

 if (v == NULL || *v == '\0')
  return DUMP_FD_NONE;
 errno = 0;
 fd = strtol(v, &end, 10);
 if (errno != 0 || *end != '\0' || fd < 0 || fd > INT_MAX)
  return DUMP_FD_NONE;
 if (dump_fd_is_the_display((int)fd))
  return DUMP_FD_NONE;
 fl = fcntl((int)fd, F_GETFL);
 if (fl < 0 || (fl & O_ACCMODE) == O_RDONLY)
  return DUMP_FD_NONE;
 return (int)fd;
}

/**
 * wpe_test_dump_from_env - Start the dumps when $XWPE_TEST_DUMP_FD names
 * a descriptor open for writing.
 *
 * Called once at start, after the display has set its key reader.  The
 * descriptor is closed for the programs the editor starts, so a shell
 * command or a build never writes into the test's pipe or holds it open.
 * Unset, or not a writable descriptor, nothing changes.
 */
void wpe_test_dump_from_env(void)
{
 int fd = dump_fd_from_env();

 if (fd == DUMP_FD_NONE || e_u_getch == NULL)
  return;
 fcntl(fd, F_SETFD, FD_CLOEXEC);
 dump_fd = fd;
 dump_real_getch = e_u_getch;
 e_u_getch = dump_getch;
 if (e_u_key_take != NULL)
 {
  dump_real_take = e_u_key_take;
  e_u_key_take = dump_take_key;
 }
 if (e_u_typed_take != NULL)
 {
  dump_real_typed = e_u_typed_take;
  e_u_typed_take = dump_typed_take;
 }
 if (e_u_paste_text_take != NULL)
 {
  dump_real_paste_take = e_u_paste_text_take;
  e_u_paste_text_take = dump_paste_text_take;
 }
}

/**
 * wpe_test_dump_on - Is a test reading the dumps?
 */
int wpe_test_dump_on(void)
{
 return dump_fd != DUMP_FD_NONE;
}

/* ---- where the keys are read ---- */

/**
 * wpe_test_ctx_enter - The keys read from now on are for @kind.
 * @title: the dialog's title (for WPE_TEST_CTX_DIALOG), or NULL.
 *
 * A test that sends Alt-O then "e" learns from the dump that the next key
 * goes to the Editor Options dialog and not to the text.  Each enter has
 * its wpe_test_ctx_leave.
 */
void wpe_test_ctx_enter(WpeTestCtx kind, const char *title)
{
 if (dump_fd == DUMP_FD_NONE)
  return;
 if (dump_ctx_depth < DUMP_CTX_MAX)
 {
  DumpCtx *c = &dump_ctx[dump_ctx_depth];

  c->kind = kind;
  c->title[0] = '\0';
  c->asked = 0;
  c->dropped = 0;
  c->pasted = 0;
  if (title != NULL)
  {
   strncpy(c->title, title, sizeof c->title - 1);
   c->title[sizeof c->title - 1] = '\0';
  }
 }
 dump_ctx_depth++;
}

/**
 * wpe_test_ctx_leave - Back to where the keys were read before.
 */
void wpe_test_ctx_leave(void)
{
 if (dump_fd == DUMP_FD_NONE)
  return;
 if (dump_ctx_depth > 0)
  dump_ctx_depth--;
}

/**
 * dump_ctx_ask_note - Write what the question ignored on the record that is
 * open now.
 * @dropped: the presses; @pasted: whether pasted text was among them.
 */
static void dump_ctx_ask_note(DumpCtx *c, int dropped, int pasted)
{
 c->asked = 1;
 c->dropped = dropped;
 c->pasted = pasted;
}

/**
 * wpe_test_ctx_ask - A question is read: name it and say what it ignored.
 * @what: the question's name; @dropped: the key and button presses it
 * ignored; @pasted: whether pasted text was among them.
 *
 * A test learns that the keys it sends now answer a question, and what the
 * question threw away before it was shown.  A message box keeps its own place
 * in the dump: the box is what the user sees and what a row waits for, so a
 * question of its own inside it would hide it.  The box carries the counts
 * instead, and its name stays `message`.
 */
void wpe_test_ctx_ask(const char *what, int dropped, int pasted)
{
 DumpCtx *top;

 if (dump_fd == DUMP_FD_NONE)
  return;
 top = dump_ctx_top();
 if (top != NULL && top->kind == WPE_TEST_CTX_MESSAGE)
 {
  dump_ctx_ask_note(top, dropped, pasted);
  return;
 }
 wpe_test_ctx_enter(WPE_TEST_CTX_QUESTION, what);
 top = dump_ctx_top();
 if (top != NULL)
  dump_ctx_ask_note(top, dropped, pasted);
}

/**
 * wpe_test_ctx_ask_over - The question's read is over.
 *
 * The pair of wpe_test_ctx_ask: a message box keeps its place (its next read
 * writes the counts again), a question of its own leaves the stack.
 */
void wpe_test_ctx_ask_over(void)
{
 DumpCtx *top;

 if (dump_fd == DUMP_FD_NONE)
  return;
 top = dump_ctx_top();
 if (top != NULL && top->kind == WPE_TEST_CTX_MESSAGE)
 {
  top->asked = 0;
  return;
 }
 wpe_test_ctx_leave();
}

/**
 * wpe_test_status_said - The editor said a line on the status row.
 *
 * The next dump counts the lines said since the one before, so a test can
 * tell a command that said its refusal once from one that said it twice.
 */
void wpe_test_status_said(void)
{
 if (dump_fd != DUMP_FD_NONE)
  dump_says++;
}

/**
 * wpe_test_replay_done - An Undo or a Redo has replayed its step and drawn
 * it.  The next dump counts how many did since the editor started, so a test
 * that sent a Ctrl-U or a Ctrl-R reads, from the editor and not from a
 * clock, whether the step is over before it reads the text.
 */
void wpe_test_replay_done(void)
{
 dump_replays++;
}

/**
 * wpe_test_menu_enter - A dropdown is open: the dump names its rows.
 * @nm: the bar entry it hangs from (WPE_SUBMENU_NO_BAR_MENU for none);
 * @rows, @count: its rows.
 */
void wpe_test_menu_enter(int nm, const OPTK *rows, int count)
{
 if (dump_fd == DUMP_FD_NONE)
  return;
 dump_menu_rows = rows;
 dump_menu_bar = nm;
 dump_menu_count = count;
}

/**
 * wpe_test_menu_leave - The dropdown closed: the dump no longer names it.
 */
void wpe_test_menu_leave(void)
{
 dump_menu_rows = NULL;
}

/**
 * wpe_test_dump_note_autosave - An autosave wrote the .ASV file: the next
 * dump says so, so a test compares that file with the text of the same
 * moment.
 */
void wpe_test_dump_note_autosave(void)
{
 dump_autosaved = 1;
}

/**
 * wpe_test_slots_owned - How many slots own the screen now.
 *
 * What a test seam reads to say its piece from inside a callback at the
 * moment a row asks for: on the key loop, under a dialog, under a panel.
 */
int wpe_test_slots_owned(void)
{
 return wpe_paint_modal_depth();
}
