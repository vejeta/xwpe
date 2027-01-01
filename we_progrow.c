/* we_progrow.c -- the one owner of the program's unfinished line in Messages. */
/* Copyright (C) 2026 Juan Manuel Mendez Rey                    */
/* This is free software; you can redistribute it and/or        */
/* modify it under the terms of the                             */
/* GNU General Public License, see the file COPYING.            */
/*
   What the user gets: a program that prints "x = ", is stopped, stepped or
   continued, and then prints "5\n", shows one row "x = 5" in Messages, and
   news from the debugger or the language server that arrives in between is a
   row of its own above it, never typed into it and never cutting it.

   The rule that keeps it so (the rule of we_waitline.c, for one more row):
   the line is kept here as text, and the buffer is believed only while its
   last row reads exactly as that text.  There is no flag that a reset, a
   clear or another writer can leave wrong: a row that does not read as the
   line is not the program's, and the line is forgotten instead of typed onto
   it.  Every other writer of Messages brackets its append with wpe_wait_lift
   and wpe_wait_lay, and those two call wpe_progrow_aside and wpe_progrow_back,
   so the unfinished row leaves the buffer for the time of the other writer's
   append and comes back as the last row of output after it. */

#include <stdlib.h>
#include <string.h>

#include "edit.h"
#include "we_buffer.h"
#include "we_rowread.h"
#include "we_waitline.h"
#include "we_progrow.h"

/* The first size of the line's text, in bytes. */
#define PROGROW_FIRST_CAP 256

/* The most bytes of one UTF-8 character that starts with a given lead byte. */
#define PROGROW_LEAD_2 0xC0
#define PROGROW_LEAD_3 0xE0
#define PROGROW_LEAD_4 0xF0

/* A byte that goes on with a character: these of its bits read so. */
#define PROGROW_CONT_MASK 0xC0
#define PROGROW_CONT 0x80

/* The columns a row of Messages keeps free at its end, as the debugger's
   text always did, and the least room a row may be given. */
#define PROGROW_ROW_MARGIN 1
#define PROGROW_ROW_MIN 1

#define PROGROW_DEL 0x7F

/* The bytes that are not text (ECMA-48): the lowest printable byte, the
   escape that starts a terminal sequence, the byte after it that opens a
   control sequence, and the range of the byte that ends one. */
#define PROGROW_FIRST_PRINTABLE 0x20
#define PROGROW_ESC 0x1B
#define PROGROW_CSI_OPEN '['
#define PROGROW_CSI_FINAL_FIRST 0x40
#define PROGROW_CSI_FINAL_LAST 0x7E

/* After an escape: the bytes that open a string a terminal reads up to its
   end (a window title, a device control string), the bytes that end it
   (the bell, or an escape and a backslash), the range of the intermediate
   bytes of a short sequence like "ESC ( B", and the range of the byte that
   ends that sequence. */
#define PROGROW_OSC_OPEN ']'
#define PROGROW_DCS_OPEN 'P'
#define PROGROW_SOS_OPEN 'X'
#define PROGROW_PM_OPEN '^'
#define PROGROW_APC_OPEN '_'
#define PROGROW_BEL 0x07
#define PROGROW_ST_FINAL '\\'
#define PROGROW_INTER_LAST 0x2F
#define PROGROW_SEQ_FINAL_FIRST 0x30
#define PROGROW_SEQ_FINAL_LAST 0x7E

/* A tab shows as the spaces that reach the next multiple of this. */
#define PROGROW_TAB_STOP 8

/* Where the program is in a terminal escape sequence it prints. */
#define PROGROW_ESC_NONE 0
#define PROGROW_ESC_SEEN 1
#define PROGROW_ESC_CSI 2
#define PROGROW_ESC_SHORT 3        /* "ESC (" : intermediates, then a final */
#define PROGROW_ESC_STRING 4       /* "ESC ]" : a string up to BEL or ESC \ */
#define PROGROW_ESC_STRING_ESC 5   /* an escape inside that string */

/* The unfinished line: its text exactly as its row reads, how many bytes it
   has (0 = the program has no unfinished line), whether its row is out of the
   buffer inside another writer's bracket, whether the program's own write is
   in progress (the brackets it makes itself take nothing aside), and whether
   the program ended while the row was aside (it is laid, then forgotten).
   tail_empty says the owner added an empty row after the program's last
   line end and no byte has been typed on it: it is the program's row for
   the next byte, not a row of output, and another writer's line takes its
   place; tail_row is that row's place, so a blank row another writer adds
   around the bracket is never taken for it.  escape says the program is
   inside a terminal escape sequence, which may go on in the next write. */
static struct
{
 char *text;
 int len;
 int cap;
 int aside;
 int ending;
 int writing;
 int tail_empty;
 int tail_row;
 int escape;
} g_progrow;

/**
 * progrow_forget - The program has no unfinished line any more.
 *
 * What the user gets: the program's next byte starts a row of its own.
 */
static void progrow_forget(void)
{
 g_progrow.len = 0;
 g_progrow.aside = 0;
 g_progrow.ending = 0;
}

/**
 * progrow_reserve - Make room for one more byte in the line's text.
 * Return: 0, or -1 when memory is short and the text is as it was.
 */
static int progrow_reserve(void)
{
 char *grown;
 int cap;

 if (g_progrow.len < g_progrow.cap)
  return(0);
 cap = g_progrow.cap ? g_progrow.cap * 2 : PROGROW_FIRST_CAP;
 grown = realloc(g_progrow.text, (size_t)cap);
 if (grown == NULL)
  return(-1);
 g_progrow.text = grown;
 g_progrow.cap = cap;
 return(0);
}

/**
 * progrow_width - How wide the program's rows in @b are.
 * Return: the width of the rows of Messages, its cells less the margin and at
 * least one.
 */
static WpeRowWidth progrow_width(const BUFFER *b)
{
 WpeRowWidth w = e_buffer_row_width(b);

 w.cols -= PROGROW_ROW_MARGIN;
 if (w.cols < PROGROW_ROW_MIN)
  w.cols = PROGROW_ROW_MIN;
 return(w);
}

/**
 * progrow_char_need - The bytes a byte brings into the row's width.
 * @c: the byte the program printed.
 * Return: the length of the whole character when @c is a UTF-8 lead byte,
 * else 1.
 *
 * What the user gets: a character is never cut between two rows.
 */
static int progrow_char_need(unsigned char c)
{
 if (c >= PROGROW_LEAD_4)
  return(4);
 if (c >= PROGROW_LEAD_3)
  return(3);
 if (c >= PROGROW_LEAD_2)
  return(2);
 return(1);
}

/**
 * progrow_row_reads_text - Does row @y of @b read exactly as the line?
 * @b: the Messages text; @y: a row.
 *
 * Compared by length first and then byte for byte.  The line never holds a
 * NUL byte (the byte step drops it), so the C comparison reads all of it.
 */
static int progrow_row_reads_text(const BUFFER *b, int y)
{
 if (!wpe_row_stored(b, y) || wpe_row_len(b, y) != g_progrow.len)
  return(0);
 return(strncmp(wpe_row_text(b, y, 0), g_progrow.text, (size_t)g_progrow.len) == 0);
}

/**
 * progrow_refuse - A row could not be written: say so and forget the line.
 * @b: the Messages text.
 *
 * Output never goes missing in silence: the status row says memory is short.
 */
static void progrow_refuse(BUFFER *b)
{
 wpe_buffer_say_nomem(b, "the program's output");
 progrow_forget();
}

/**
 * progrow_add_row - Put an empty row at the end of @b.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int progrow_add_row(BUFFER *b)
{
 return(e_buffer_insert_blank(b, b->mxlines, E_BUFFER_STEP_NEW));
}

/**
 * progrow_store_last_row - Make the last row of @b read as the line.
 * @b: the Messages text.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int progrow_store_last_row(BUFFER *b)
{
 return(e_buffer_set_line(b, b->mxlines - 1, g_progrow.text, g_progrow.len));
}

/**
 * progrow_append_line_row - Add the line as one row at the end of @b, byte for
 * byte.
 * @b: the Messages text.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * It does not wrap, skip an empty row or normalise a line break: the row must
 * read exactly as the line so that the next write finds it again.
 */
static int progrow_append_line_row(BUFFER *b)
{
 int r = progrow_add_row(b);

 if (r != E_BUFFER_OK || g_progrow.len == 0)
  return(r);
 return(progrow_store_last_row(b));
}

/**
 * progrow_finish_row - End the program's row and start the next one.
 * @b: the Messages text; @dirty: the row has changed since it was stored.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * With the row out of the buffer the finished line is appended as a row of
 * its own, in order, and the line starts again empty.
 */
static int progrow_finish_row(BUFFER *b, int *dirty)
{
 int r;

 if (g_progrow.aside)
  r = progrow_append_line_row(b);
 else
 {
  r = E_BUFFER_OK;
  if (*dirty)
   r = progrow_store_last_row(b);
  if (r == E_BUFFER_OK)
   r = progrow_add_row(b);
  g_progrow.tail_empty = (r == E_BUFFER_OK);
  g_progrow.tail_row = b->mxlines - 1;
 }
 g_progrow.len = 0;
 *dirty = 0;
 return(r);
}

/**
 * progrow_erase_char - Backspace: take one whole character off the line.
 *
 * What the user gets: a program that erases with backspace removes what one
 * cell of a terminal held: a whole character, with its accents.  A letter of
 * two cells takes two backspaces, as programs write them, so its first one
 * leaves a blank in the cell that is still there and the letter before it is
 * not taken.
 */
static void progrow_erase_char(void)
{
 const unsigned char *text = (const unsigned char *)g_progrow.text;
 EUtf8Cluster letter;
 int start;

 if (g_progrow.len <= 0)
  return;
 start = e_utf8_cluster_before(text, g_progrow.len, g_progrow.len);
 e_utf8_cluster_at(text + start, g_progrow.len - start, &letter);
 g_progrow.len = start;
 if (letter.cols == E_CLUSTER_WIDE_COLS)
  g_progrow.text[g_progrow.len++] = ' ';
}

/**
 * progrow_column - The column the line ends at, as the screen shows it.
 *
 * What the user gets: the columns of a table a program prints with tabs line
 * up also behind words with accents or wide letters.
 */
static int progrow_column(void)
{
 return(wpe_bytes_end_col((const unsigned char *)g_progrow.text, g_progrow.len,
                          0, PROGROW_TAB_STOP, 0));
}

/**
 * progrow_erase_changes_row - Does a backspace have a character to take?
 *
 * What the user gets: a backspace on an empty line leaves the row alone, so
 * nothing is rewritten for it.
 */
static int progrow_erase_changes_row(void)
{
 return(g_progrow.len > 0);
}

/**
 * progrow_last_char_at - Where the character the program printed last starts.
 * Return: the byte its lead byte is at, -1 when the line is empty.
 */
static int progrow_last_char_at(void)
{
 int at = g_progrow.len - 1;

 while (at > 0 && ((unsigned char)g_progrow.text[at] & PROGROW_CONT_MASK) == PROGROW_CONT)
  at--;
 return(at);
}

/**
 * progrow_open_at - Where a character starts whose bytes have not all come.
 * Return: the byte its lead byte is at, or the line's length when the last
 * character is whole.
 */
static int progrow_open_at(void)
{
 int at = progrow_last_char_at();

 if (at >= 0 && at + progrow_char_need((unsigned char)g_progrow.text[at]) > g_progrow.len)
  return(at);
 return(g_progrow.len);
}

/**
 * progrow_wrap - Take what passed the width of the row to the next rows.
 * @b: the Messages text; @upto: the bytes of the line to judge, the whole
 * line or only its whole characters; @dirty: set when the rows changed.
 *
 * What the user gets: the program's lines are cut where the lines of a file
 * are cut, by the cells they are drawn in, after a blank where there is one
 * and never inside a letter and its accents.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int progrow_wrap(BUFFER *b, int upto, int *dirty)
{
 WpeRowWidth w = progrow_width(b);
 int cut, rest, r;

 while (upto > 0)
 {
  cut = e_buffer_wrap_cut((const unsigned char *)g_progrow.text, upto, w);
  if (cut >= upto)
   break;
  rest = g_progrow.len - cut;
  g_progrow.len = cut;
  *dirty = 1;
  r = progrow_finish_row(b, dirty);
  if (r != E_BUFFER_OK)
   return(r);
  memmove(g_progrow.text, g_progrow.text + cut, (size_t)rest);
  g_progrow.len = rest;
  g_progrow.tail_empty = 0;
  *dirty = 1;
  upto -= cut;
 }
 return(E_BUFFER_OK);
}

/** progrow_wrap_whole - progrow_wrap for the characters that have all come. */
static int progrow_wrap_whole(BUFFER *b, int *dirty)
{
 return(progrow_wrap(b, progrow_open_at(), dirty));
}

/**
 * progrow_end_line - The program ended its line.
 * @b: the Messages text; @dirty: as progrow_finish_row.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * What the user gets: a line that ends in the middle of a character at the
 * edge keeps its bytes, and no row is wider than the window.
 */
static int progrow_end_line(BUFFER *b, int *dirty)
{
 int r = progrow_wrap(b, g_progrow.len, dirty);

 if (r != E_BUFFER_OK)
  return(r);
 return(progrow_finish_row(b, dirty));
}

/**
 * progrow_type_byte - Type one byte at the end of the line.
 * @b: the Messages text; @c: the byte; @dirty: set when the row changed.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * What the user gets: a long line is shown whole, in rows, and nothing the
 * program printed is cut off at the width of the window.  The width is asked
 * when the line ends, at the end of the piece that came, or here when the
 * line has more bytes than a row may hold, so a program that prints much
 * does not wait for a walk of its line at every byte.
 */
static int progrow_type_byte(BUFFER *b, unsigned char c, int *dirty)
{
 if (progrow_reserve() != 0)
  return(E_BUFFER_NOMEM);
 g_progrow.text[g_progrow.len++] = (char)c;
 g_progrow.tail_empty = 0;
 *dirty = 1;
 /* No row may hold fewer bytes than this: the width need not be asked at every byte. */
 if (g_progrow.len <= E_BUFFER_ROW_MOST_OVER ||
     g_progrow.len <= e_buffer_row_most(progrow_width(b).cols))
  return(E_BUFFER_OK);
 return(progrow_wrap_whole(b, dirty));
}

/**
 * progrow_escape_end_at - End the sequence at a byte that is not part of it.
 * @c: the byte.
 * Return: 1 when the byte is itself an escape (a new sequence starts and the
 * byte shows nothing), 0 when it goes on to the byte step as text.
 *
 * What the user gets: a broken sequence costs no text after it.
 */
static int progrow_escape_end_at(unsigned char c)
{
 g_progrow.escape = PROGROW_ESC_NONE;
 if (c != PROGROW_ESC)
  return(0);
 g_progrow.escape = PROGROW_ESC_SEEN;
 return(1);
}

/** progrow_escape_done - The byte closed the sequence: it shows nothing. */
static int progrow_escape_done(void)
{
 g_progrow.escape = PROGROW_ESC_NONE;
 return(1);
}

/** progrow_is_string_open - Does @c, after an escape, open a terminal string? */
static int progrow_is_string_open(unsigned char c)
{
 return(c == PROGROW_OSC_OPEN || c == PROGROW_DCS_OPEN || c == PROGROW_SOS_OPEN ||
        c == PROGROW_PM_OPEN || c == PROGROW_APC_OPEN);
}

/**
 * progrow_escape_after_esc - Take the byte right after an escape.
 * @c: the byte.
 * Return: 1 when it belongs to the sequence, 0 when it is text.
 *
 * What the user gets: "ESC [" starts a colour or cursor sequence, "ESC ]" a
 * title, "ESC (" a character set switch, and a two-byte sequence ends here;
 * a line end or a byte above ASCII after a lone escape stays text.
 */
static int progrow_escape_after_esc(unsigned char c)
{
 if (c < PROGROW_FIRST_PRINTABLE || c > PROGROW_SEQ_FINAL_LAST)
  return(progrow_escape_end_at(c));
 if (c == PROGROW_CSI_OPEN)
  g_progrow.escape = PROGROW_ESC_CSI;
 else if (progrow_is_string_open(c))
  g_progrow.escape = PROGROW_ESC_STRING;
 else if (c <= PROGROW_INTER_LAST)
  g_progrow.escape = PROGROW_ESC_SHORT;
 else
  g_progrow.escape = PROGROW_ESC_NONE;
 return(1);
}

/**
 * progrow_escape_in_csi - Take a byte inside "ESC [ ... final".
 * @c: the byte.
 * Return: 1 when it belongs to the sequence, 0 when it is text.
 */
static int progrow_escape_in_csi(unsigned char c)
{
 if (c < PROGROW_FIRST_PRINTABLE || c > PROGROW_CSI_FINAL_LAST)
  return(progrow_escape_end_at(c));
 if (c >= PROGROW_CSI_FINAL_FIRST)
  return(progrow_escape_done());
 return(1);
}

/**
 * progrow_escape_in_short - Take a byte inside "ESC ( B" and the like.
 * @c: the byte.
 * Return: 1 when it belongs to the sequence, 0 when it is text.
 *
 * What the user gets: a program that resets its colours the way terminfo
 * writes it for xterm ("ESC ( B ESC [ m") leaves no stray "B".
 */
static int progrow_escape_in_short(unsigned char c)
{
 if (c < PROGROW_FIRST_PRINTABLE || c > PROGROW_SEQ_FINAL_LAST)
  return(progrow_escape_end_at(c));
 if (c >= PROGROW_SEQ_FINAL_FIRST)
  return(progrow_escape_done());
 return(1);
}

/**
 * progrow_escape_in_string - Take a byte inside "ESC ] ... BEL" or "ESC \".
 * @c: the byte.
 * Return: 1 when it belongs to the string, 0 when it is text.
 *
 * What the user gets: a program that sets its window title shows nothing of
 * it.  A line end still ends the string and is kept, so a string a program
 * never closed cannot swallow the rest of its output.
 */
static int progrow_escape_in_string(unsigned char c)
{
 if (g_progrow.escape == PROGROW_ESC_STRING_ESC)
 {
  if (c == PROGROW_ST_FINAL)
   return(progrow_escape_done());
  g_progrow.escape = PROGROW_ESC_SEEN;
  return(progrow_escape_after_esc(c));
 }
 if (c == PROGROW_BEL)
  return(progrow_escape_done());
 if (c == PROGROW_ESC)
 {
  g_progrow.escape = PROGROW_ESC_STRING_ESC;
  return(1);
 }
 if (c == '\n')
  return(progrow_escape_end_at(c));
 return(1);
}

/**
 * progrow_skip_escape - Take a byte that belongs to a terminal escape
 * sequence out of the program's text.
 * @c: the byte.
 * Return: 1 when the byte was part of a sequence (it shows nothing), 0 when
 * it is text and goes on to the byte step.
 *
 * What the user gets: a program that colours its words shows the words, not
 * "[31m" and "[0m" around them, and one that sets its window title or
 * resets its colours with "ESC ( B" shows neither.  A sequence that ends in
 * the next write is still skipped.  A byte that cannot belong to the
 * sequence (a line end, any other control byte, a byte above the ASCII
 * range) ends it and is text again, so a lone escape never glues two lines
 * together nor cuts a character in half.
 */
static int progrow_skip_escape(unsigned char c)
{
 switch (g_progrow.escape)
 {
  case PROGROW_ESC_SEEN:
   return(progrow_escape_after_esc(c));
  case PROGROW_ESC_CSI:
   return(progrow_escape_in_csi(c));
  case PROGROW_ESC_SHORT:
   return(progrow_escape_in_short(c));
  case PROGROW_ESC_STRING:
  case PROGROW_ESC_STRING_ESC:
   return(progrow_escape_in_string(c));
  default:
   break;
 }
 if (c != PROGROW_ESC)
  return(0);
 g_progrow.escape = PROGROW_ESC_SEEN;
 return(1);
}

/**
 * progrow_tab_room - The spaces a tab has room for at the line's column.
 * @b: the Messages text.
 * Return: the spaces that reach the next tab stop, or the room the row has
 * left when that is less, and nothing when the row is full.
 *
 * What the user gets: a tab that would run over the row's edge fills the row
 * and stops there, as a terminal shows it, so the text after it starts the
 * next row at its first column instead of eight columns in.
 */
static int progrow_tab_room(const BUFFER *b)
{
 int stop = PROGROW_TAB_STOP - (progrow_column() % PROGROW_TAB_STOP);
 int room = progrow_width(b).cols - progrow_column();

 if (room < 0)
  return(0);
 if (room < stop)
  return(room);
 return(stop);
}

/**
 * progrow_type_tab - Type the spaces a tab stands for.
 * @b: the Messages text; @dirty: set when the row changed.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * What the user gets: two words the program separated with a tab stay apart,
 * and the columns of a table it prints line up to the next multiple of eight,
 * up to the edge of the row.
 */
static int progrow_type_tab(BUFFER *b, int *dirty)
{
 int r = progrow_wrap_whole(b, dirty);
 int spaces;

 if (r != E_BUFFER_OK)
  return(r);
 spaces = progrow_tab_room(b);
 while (spaces > 0 && r == E_BUFFER_OK)
 {
  r = progrow_type_byte(b, ' ', dirty);
  spaces--;
 }
 return(r);
}

/**
 * progrow_type_erase - Apply a backspace to the row the line has come to.
 * @b: the Messages text; @dirty: set when the row changed.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * What the user gets: a backspace takes a character of the last row only, as
 * if the line had been cut at every byte.
 */
static int progrow_type_erase(BUFFER *b, int *dirty)
{
 int r = progrow_wrap_whole(b, dirty);

 if (r != E_BUFFER_OK)
  return(r);
 if (progrow_erase_changes_row())
  *dirty = 1;
 progrow_erase_char();
 return(E_BUFFER_OK);
}

/**
 * progrow_apply_byte - One byte the program printed.
 * @b: the Messages text; @c: the byte; @dirty: set when the row changed.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * The one byte step of the program's text, whatever it came from.  A carriage
 * return and a NUL byte are dropped: a row of Messages is read as a C string,
 * so a NUL would cut the row where the line goes on, and the row would no
 * longer read as the line.  The other control bytes (a bell, a form feed) and
 * terminal escape sequences show nothing; a tab is spaces.
 */
static int progrow_apply_byte(BUFFER *b, unsigned char c, int *dirty)
{
 if (progrow_skip_escape(c))
  return(E_BUFFER_OK);
 if (c == '\r' || c == '\0')
  return(E_BUFFER_OK);
 if (c == '\n')
  return(progrow_end_line(b, dirty));
 if (c == '\t')
  return(progrow_type_tab(b, dirty));
 if (c == '\b' || c == PROGROW_DEL)
  return(progrow_type_erase(b, dirty));
 if (c < PROGROW_FIRST_PRINTABLE)
  return(E_BUFFER_OK);
 return(progrow_type_byte(b, c, dirty));
}

/**
 * progrow_claim_row - Find the row the program's next byte goes on.
 * @b: the Messages text, its waiting lines out.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * With an unfinished line the last row must read as it, or the line is
 * forgotten (something wrote around the owner, or Messages is another text).
 * With no line the program starts a row of its own unless the last row is
 * empty already.  With the row aside there is nothing in the buffer to find.
 */
static int progrow_claim_row(BUFFER *b)
{
 int last = b->mxlines - 1;

 if (g_progrow.aside)
  return(E_BUFFER_OK);
 if (g_progrow.len > 0 && !progrow_row_reads_text(b, last))
  progrow_forget();
 if (g_progrow.len > 0)
  return(E_BUFFER_OK);
 if (b->mxlines == 0 || wpe_row_len(b, last) > 0)
  return(progrow_add_row(b));
 return(E_BUFFER_OK);
}

/**
 * progrow_apply_bytes - Apply every byte of one piece to the row and the line.
 * @b: the Messages text; @bytes, @n: the piece.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 *
 * The row is written when it ends and once at the end of the piece, not for
 * each byte.
 */
static int progrow_apply_bytes(BUFFER *b, const char *bytes, int n)
{
 int i, r, dirty = 0;

 for (i = 0; i < n; i++)
 {
  r = progrow_apply_byte(b, (unsigned char)bytes[i], &dirty);
  if (r != E_BUFFER_OK)
   return(r);
 }
 r = progrow_wrap_whole(b, &dirty);
 if (r != E_BUFFER_OK)
  return(r);
 if (!dirty || g_progrow.aside)
  return(E_BUFFER_OK);
 return(progrow_store_last_row(b));
}

/**
 * progrow_put_cursor - Put the cursor at the end of the program's row.
 * @b: the Messages text.
 *
 * Where what the user types is echoed.
 */
static void progrow_put_cursor(BUFFER *b)
{
 if (g_progrow.aside || b->mxlines < 1)
  return;
 e_buffer_cursor_set(b, b->mxlines - 1, wpe_row_len(b, b->mxlines - 1));
}

/**
 * wpe_progrow_write - The program printed.
 * @b: the Messages text; @bytes, @n: what it printed.
 *
 * What the user sees: the program's text at the end of its output in
 * Messages, a half line continued where it was left, the waiting lines below
 * it.
 */
void wpe_progrow_write(BUFFER *b, const char *bytes, int n)
{
 int was_writing = g_progrow.writing;
 int r;

 if (b == NULL || bytes == NULL || n <= 0)
  return;
 g_progrow.writing = 1;
 wpe_wait_lift(b);
 r = progrow_claim_row(b);
 if (r == E_BUFFER_OK)
  r = progrow_apply_bytes(b, bytes, n);
 if (r == E_BUFFER_OK)
  progrow_put_cursor(b);
 else
  progrow_refuse(b);
 wpe_wait_lay(b);
 g_progrow.writing = was_writing;
}

/**
 * wpe_progrow_end - The program can print no more.
 *
 * What the user sees: the row stays as it is and the next line, the program's
 * exit, comes below it.  A row that is out of the buffer at that moment is
 * laid first, then forgotten.
 */
void wpe_progrow_end(void)
{
 g_progrow.escape = PROGROW_ESC_NONE;
 if (g_progrow.aside)
  g_progrow.ending = 1;
 else
  progrow_forget();
}

/**
 * wpe_progrow_cursor - Where typed input is echoed.
 * @b: the Messages text; @row, @len: receive the row and its length.
 * Return: 1 when the program has an unfinished row in @b, else 0.
 */
int wpe_progrow_cursor(const BUFFER *b, int *row, int *len)
{
 int y;

 if (b == NULL || g_progrow.len == 0 || g_progrow.aside)
  return(0);
 y = b->mxlines - 1 - wpe_wait_foot_rows(b);
 if (!progrow_row_reads_text(b, y))
  return(0);
 *row = y;
 *len = g_progrow.len;
 return(1);
}

/**
 * progrow_take_back_tail - Take the empty row the owner added after the
 * program's last line end out of the way of another writer.
 * @b: the Messages text, its waiting lines out.
 *
 * What the user gets: the line that follows the program's output ("Program
 * exited") comes right under its last line, not under an empty row that
 * pushes the output out of the small Messages window.  The row is only taken
 * while it is still empty; a program that prints again adds its own.
 */
static void progrow_take_back_tail(BUFFER *b)
{
 int last = b->mxlines - 1;

 if (!g_progrow.tail_empty)
  return;
 g_progrow.tail_empty = 0;
 if (last < 1 || last != g_progrow.tail_row || wpe_row_len(b, last) != 0)
  return;
 if (e_buffer_delete_lines(b, last, 1, E_BUFFER_STEP_NEW) != E_BUFFER_OK)
  progrow_refuse(b);
}

/**
 * wpe_progrow_aside - Another writer is about to append to Messages.
 * @b: the Messages text, its waiting lines already out.
 *
 * What the user gets: the writer's line lands above the unfinished row, not
 * on it.  A last row that is not the line means the line is forgotten.
 */
void wpe_progrow_aside(BUFFER *b)
{
 int last;

 if (g_progrow.writing || g_progrow.aside || b == NULL)
  return;
 if (g_progrow.len == 0)
 {
  progrow_take_back_tail(b);
  return;
 }
 last = b->mxlines - 1;
 if (!progrow_row_reads_text(b, last))
 {
  progrow_forget();
  return;
 }
 if (e_buffer_delete_lines(b, last, 1, E_BUFFER_STEP_NEW) != E_BUFFER_OK)
 {
  progrow_refuse(b);
  return;
 }
 g_progrow.aside = 1;
}

/**
 * wpe_progrow_back - The other writer has appended; the row comes back.
 * @b: the Messages text, its waiting lines still out.
 *
 * What the user gets: the unfinished row is the last row of output again, so
 * the program's next bytes and the echo of the user's typing continue it.
 */
void wpe_progrow_back(BUFFER *b)
{
 if (!g_progrow.aside)
  return;
 g_progrow.aside = 0;
 if (g_progrow.len > 0 && progrow_append_line_row(b) != E_BUFFER_OK)
 {
  progrow_refuse(b);
  return;
 }
 if (g_progrow.ending)
  progrow_forget();
}

/**
 * wpe_progrow_rows_follow - The editor's lines in Messages were wrapped again.
 * @m: where the rows went.
 *
 * What the user gets: the empty row after a program's last line is still
 * taken back when the editor's next line comes.
 */
void wpe_progrow_rows_follow(const WpeRowMap *m)
{
 g_progrow.tail_row = e_buffer_row_followed(m, g_progrow.tail_row);
}

/**
 * wpe_progrow_cleared - Messages was emptied.
 *
 * What the user gets: the program's next byte starts a row in the empty
 * Messages, never a row typed over a stranger's text.
 */
void wpe_progrow_cleared(void)
{
 progrow_forget();
 g_progrow.tail_empty = 0;
 g_progrow.escape = PROGROW_ESC_NONE;
}
