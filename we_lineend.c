/* we_lineend.c -- the one owner of a file's line endings.      */
/* Copyright (C) 1993 Fred Kruse                                */
/* Copyright (C) 2026 Juan Manuel Mendez Rey                    */
/* This is free software; you can redistribute it and/or        */
/* modify it under the terms of the                             */
/* GNU General Public License, see the file COPYING.            */
/*
   The rules, in the words of a user who edits files from other systems:

   1. A buffer has one line-ending style, LF or CRLF, decided when its file
      is read and kept with it.
   2. A file is CRLF only when every line break in it is CR LF.  Otherwise it
      is LF, and every CR in it is a byte of the text (shown ^M), kept in
      its row and written back where it was.  A CR is never a line break on
      its own.
   3. A file with no line break at all (empty, or one line without one)
      takes the buffer's default style, as a new file does.
   4. Saving writes the style after every hard row, so a line the user did
      not change is written as it was read.

   Bytes become rows here and rows become bytes here, nowhere else.  A row
   is a C string, so a NUL byte of a file cannot be held in one: the reader
   drops it and says so in the info it returns. */

#include "edit.h"
#include "we_rowread.h"
#include "we_buffer.h"
#include "we_lineend.h"

/* How many bytes the reader asks the disk for at a time. */
#define E_EOL_READ_CHUNK   65536

/* What the help filter of a manual page is in the middle of. */
#define E_READ_BOLD_NONE   0   /* plain text */
#define E_READ_BOLD_OPEN   1   /* a backspace sequence started a bold run */
#define E_READ_BOLD_PEEKED 2   /* the byte after the run is read: it comes next */

/* The rows a text makes while it is read, and the line being read.  The
   reader only collects a line's bytes; the buffer's owner cuts each line
   into rows of the buffer's width (e_buffer_rows_push), as it does for a
   paste or a block moved. */
typedef struct
{
 STRING *line;           /* the rows made so far */
 int n, cap;
 BUFFER *b;              /* the buffer the rows go to (NULL for plain text) */
 WpeRowWidth width;      /* what a row of that window may hold */
 unsigned char *cur;     /* the bytes of the line being read */
 int cur_n, cur_cap;
} EolRows;

/* The bytes being read, and how far. */
typedef struct
{
 const unsigned char *p;
 size_t n, i;
} EolSrc;

/**
 * eol_src_get - Take the next byte of the source.
 * @s: the source; @c: receives the byte, and is left alone at the end.
 *
 * Return: 1 for a byte, 0 at the end (what fread counts).
 */
static int eol_src_get(EolSrc *s, signed char *c)
{
 if (s->i >= s->n)
  return(0);
 *c = (signed char) s->p[s->i++];
 return(1);
}

/**
 * eol_put - Add one byte to the line being read.
 * @rl: the rows and the line read so far; @c: the byte.
 *
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the line as it was.
 */
static int eol_put(EolRows *rl, unsigned char c)
{
 if (e_buffer_bytes_reserve(&rl->cur, &rl->cur_cap, rl->cur_n + 1) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 rl->cur[rl->cur_n++] = c;
 return(E_BUFFER_OK);
}

/**
 * eol_line_end - The line being read is complete: the owner makes its
 * rows, and the next line starts empty.
 * @rl: the rows and the line read so far; @term: WPE_WR for a line that
 * ends with a line break, '\0' for one that does not.
 *
 * A line of exactly Max. Columns bytes is one row with its line break; a
 * longer one is cut after the last blank or dash that fits.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int eol_line_end(EolRows *rl, int term)
{
 int r = e_buffer_rows_push(&rl->line, &rl->n, &rl->cap, rl->width, rl->cur, rl->cur_n, term);

 rl->cur_n = 0;
 return(r);
}

/**
 * eol_bold_start - A manual page's backspace sequence makes the byte
 * before it the start of a bold run.
 * @rl: the line being read.
 */
static void eol_bold_start(EolRows *rl)
{
 if (rl->cur_n > 0)
  rl->cur[rl->cur_n - 1] = HBB;
}

/**
 * eol_overstrike - A second backspace in a bold run: the byte after it
 * takes the place of the one before it.
 * @rl: the line being read.
 */
static void eol_overstrike(EolRows *rl)
{
 if (rl->cur_n > 0)
  rl->cur_n--;
}

/**
 * eol_file_end - The text ended: its last line, unless it ended on a line
 * break, becomes rows, and @end says where its text ends.
 * @rl: the rows and the line read so far; @y: the row of the buffer the text
 * goes to; @end: receives the end, as a row of the buffer once the text is
 * in (the row after the last, at column 0 after a final line break); may be
 * NULL.
 *
 * A last line without a line break gets one, as the editor has always
 * written a file; an empty file read at the top of a window is one empty
 * line.  Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int eol_file_end(EolRows *rl, int y, POINT *end)
{
 int ended_on_break = (rl->cur_n == 0 && y + rl->n > 0);

 if (!ended_on_break && eol_line_end(rl, WPE_WR) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 if (end != NULL)
 {
  end->x = 0;
  if (!ended_on_break)
   end->x = rl->line[rl->n - 1].len;
  end->y = y + rl->n;
 }
 return(E_BUFFER_OK);
}

/**
 * eol_help_byte - Filter one byte of a manual page through its backspace
 * sequences: "x\bx" makes a bold run, which the window shows highlighted.
 * @src: the text; @n: what the read of @c gave (1, or 0 at the end); @c: the
 * byte just read, replaced by the byte the line gets next; @cc: the byte
 * read ahead; @hb: the filter's state (E_READ_BOLD_*); @rl: the line being
 * read.
 *
 * Return: 1 while the text goes on, 0 at its end, -1 when memory ran out.
 */
static int eol_help_byte(EolSrc *src, int n, signed char *c, signed char *cc, int *hb,
                         EolRows *rl)
{
 if (*c == '\b')
 {
  if (*hb == E_READ_BOLD_NONE)
  {
   eol_bold_start(rl);
   *hb = E_READ_BOLD_OPEN;
  }
  else
   eol_overstrike(rl);
  return(eol_src_get(src, c));
 }
 if (*hb != E_READ_BOLD_OPEN)
  return(n);
 n = eol_src_get(src, cc);
 if (*cc != HBS)
 {
  if (eol_put(rl, HED) != E_BUFFER_OK)
   return(-1);
  *hb = E_READ_BOLD_PEEKED;
  return(n);
 }
 return(eol_src_get(src, c));
}

/**
 * eol_classify - Count what the line breaks of some bytes are.
 * @p, @n: the bytes; @info: receives the counts and the style they decide.
 *
 * The file is CRLF only when every line break in it is CR LF and there is at
 * least one; one bare LF makes it LF, and then every CR is text.
 */
static void eol_classify(const unsigned char *p, size_t n, WpeEolInfo *info)
{
 size_t i;
 int crlf = 0, bare = 0;

 memset(info, 0, sizeof(*info));
 for (i = 0; i < n; i++)
 {
  if (p[i] == WPE_WR)
  {
   if (i > 0 && p[i - 1] == '\r')
    crlf++;
   else
    bare++;
  }
  else if (p[i] == '\r' && (i + 1 >= n || p[i + 1] != WPE_WR))
   info->lone_cr++;
 }
 info->breaks = crlf + bare;
 info->mixed = (crlf > 0 && bare > 0);
 info->eol = (crlf > 0 && bare == 0) ? E_EOL_CRLF : E_EOL_LF;
 info->final_break = (n > 0 && p[n - 1] == WPE_WR) ? E_FINAL_BREAK_HAD : E_FINAL_BREAK_NONE;
}

/* The UTF-8 byte order mark, U+FEFF as the first bytes of a file. */
#define E_BOM_LEN E_EOL_SIGNATURE_BYTES
static const unsigned char eol_bom[E_BOM_LEN] = { 0xef, 0xbb, 0xbf };

/**
 * eol_bom_starts - Do a file's bytes start with the byte order mark?
 * @p, @n: the bytes.  The one place the signature is recognised.
 */
static int eol_bom_starts(const unsigned char *p, size_t n)
{
 return(n >= E_BOM_LEN && memcmp(p, eol_bom, E_BOM_LEN) == 0);
}

/**
 * e_eol_signature_len - How many bytes at the start of a file's text are its
 * byte order mark, which a window of the file does not hold.
 * @text: the file's text, NUL-ended.
 *
 * What the user gets: a column a tool counted over the file as it is on the
 * disk (a language server's location in another file) lands on the same
 * letter in the window, where the first line starts after the mark.
 * Return: E_BOM_LEN or 0.
 */
size_t e_eol_signature_len(const char *text)
{
 size_t n = 0;

 while (n < E_BOM_LEN && text[n] != '\0')
  n++;
 if (eol_bom_starts((const unsigned char *) text, n))
  return(E_BOM_LEN);
 return(0);
}

/**
 * eol_take_file_bytes - Read what a file's bytes say about themselves, and
 * step over the byte order mark that starts them.
 * @p, @n: the bytes; on return they no longer hold a leading mark.
 * @info: receives the line-break counts (eol_classify) and the mark.
 *
 * What the user gets: a file saved by an editor that writes the mark (the
 * Windows editors do) opens with its first line starting at its first
 * letter, as in every other editor: no stand-in before it, Home goes
 * before the letter, and a search for the line's first word finds it.  The
 * mark is the file's encoding signature, so it is kept with the buffer and
 * Save writes it back.  A mark anywhere else is a character of the text.
 */
static void eol_take_file_bytes(const unsigned char **p, size_t *n, WpeEolInfo *info)
{
 int bom = E_BOM_NONE;

 if (eol_bom_starts(*p, *n))
 {
  *p += E_BOM_LEN;
  *n -= E_BOM_LEN;
  bom = E_BOM_HAD;
 }
 eol_classify(*p, *n, info);
 info->bom = bom;
}

/**
 * eol_cr_is_break - Is the carriage return just read part of a line break?
 * @src: the text, positioned after that CR; @crlf: the file's style is CRLF;
 * @manpage: the text is a manual page.
 *
 * Only in a CRLF file, and only when an LF follows.  Every other CR is a byte
 * of the text.  A manual page has no use for one and drops it.
 * Return: 1 when the CR is left out of the line.
 */
static int eol_cr_is_break(const EolSrc *src, int crlf, int manpage)
{
 if (manpage)
  return(1);
 return(crlf && src->i < src->n && src->p[src->i] == WPE_WR);
}

/**
 * eol_read_bytes - Make the rows of a file's bytes, one line at a time.
 * @src: the bytes; @rl: the rows (with the front of the row the text goes
 * into already in the line being read); @crlf: the style the bytes have;
 * @manpage: filter the text as a manual page; @info: counts the NULs dropped;
 * @y, @end: as eol_file_end.
 *
 * Lines break at the file's line breaks, and the owner cuts a line wider
 * than the buffer at the last blank or dash that fits.  The buffer is not
 * touched.  Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int eol_read_bytes(EolSrc *src, EolRows *rl, int crlf, int manpage, WpeEolInfo *info,
                          int y, POINT *end)
{
 int n = 1, hb = E_READ_BOLD_NONE, r = E_BUFFER_OK;
 signed char cc = 0, c = 0;
 size_t since_ask = 0;

 for (;;)
 {
  if (++since_ask >= E_EOL_READ_CHUNK)
  {
   since_ask = 0;                 /* one very long line is asked about as often as many short ones */
   if (wpe_buffer_work_stop())
    return(E_BUFFER_STOPPED);
  }
  if (hb != E_READ_BOLD_PEEKED)
   n = eol_src_get(src, &c);
  else
  {
   c = cc;
   hb = E_READ_BOLD_NONE;
  }
  if (n == 1 && c == '\0')
  {
   info->nul++;
   continue;
  }
  if (n == 1 && c == '\r' && eol_cr_is_break(src, crlf, manpage))
   continue;
  if (manpage)
   n = eol_help_byte(src, n, &c, &cc, &hb, rl);
  if (n < 0)
   return(E_BUFFER_NOMEM);
  if (n != 1)
   break;
  if (c == WPE_WR && wpe_buffer_work_stop())
   return(E_BUFFER_STOPPED);
  if (c == WPE_WR)
   r = eol_line_end(rl, WPE_WR);
  else
   r = eol_put(rl, (unsigned char) c);
  if (r != E_BUFFER_OK)
   return(r);
 }
 return(eol_file_end(rl, y, end));
}

/**
 * eol_head_line - Start the first line of a file with the front of the
 * line it is put into.
 * @rl: the rows and the line read, empty so far; @y, @x: the line of the
 * buffer and the column the file goes in at.
 *
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int eol_head_line(EolRows *rl, int y, int x)
{
 if (x == 0)
  return(E_BUFFER_OK);          /* the file starts its line: no front to keep */
 if (e_buffer_bytes_reserve(&rl->cur, &rl->cur_cap, x) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 rl->cur_n = wpe_row_copy(rl->b, y, 0, rl->cur, x);
 return(E_BUFFER_OK);
}

/**
 * eol_tail_line - Make a row of the part of line @y of the buffer from
 * column @x on, ending as that row ends: what follows a file put in the
 * middle of a line.
 * @rl: the rows read.
 *
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
static int eol_tail_line(EolRows *rl, int y, int x)
{
 return(e_buffer_rows_push(&rl->line, &rl->n, &rl->cap, rl->width,
                           wpe_row_from(rl->b, y, x),
                           wpe_row_len(rl->b, y) - x,
                           wpe_row_byte(rl->b, y, wpe_row_len(rl->b, y))));
}

/**
 * eol_slurp - Read the rest of a file into memory.
 * @fp: the file; @bytes, @n: receive the bytes (the caller frees them) and
 * how many.
 *
 * The style of a file is known only after all of it has been seen, so it is
 * read whole before its lines are made.  Return: E_BUFFER_OK, or
 * E_BUFFER_NOMEM.
 */
static int eol_slurp(FILE *fp, unsigned char **bytes, size_t *n)
{
 int cap = 0;
 size_t used = 0, got;

 *bytes = NULL;
 for (;;)
 {
  if (wpe_buffer_work_stop())
  {
   free(*bytes);
   *bytes = NULL;
   return(E_BUFFER_STOPPED);
  }
  if (used > (size_t) INT_MAX - E_EOL_READ_CHUNK - 1 ||
      e_buffer_bytes_reserve(bytes, &cap, (int) used + E_EOL_READ_CHUNK + 1) != E_BUFFER_OK)
  {
   free(*bytes);
   *bytes = NULL;
   return(E_BUFFER_NOMEM);
  }
  got = fread(*bytes + used, sizeof(char), E_EOL_READ_CHUNK, fp);
  if (got == 0)
   break;
  used += got;
 }
 *n = used;
 return(E_BUFFER_OK);
}

/**
 * eol_free_rows - Free what a failed read made.
 * @rl: the rows and the line read so far.
 */
static void eol_free_rows(EolRows *rl)
{
 free(rl->cur);
 e_buffer_lines_free(rl->line, rl->n);
}

/**
 * e_eol_read_file_into - Put the lines of a file into a buffer at a place.
 * @fp: the file; @b: the buffer; @x, @y: the column and the line of the
 * cursor, where the file goes in; @manpage: filter the file as a manual page
 * (backspace sequences make bold runs, carriage returns are dropped);
 * @info: receives what the bytes said of their line endings (may be NULL);
 * @end: where the file's text ends in the buffer.
 *
 * Opened at its first line, a file arrives whole.  Put in the middle of a
 * line (Block > Read), it splits that line, and the lines of the file stand
 * between the two halves.  The window's undo takes the insert back in one
 * step, its modified mark shows it, and the breakpoints below it move down.
 * A CRLF file keeps its style in @info and a carriage return that is not
 * part of a CR LF break stays in its row, so saving the file writes back
 * what was read.  A byte order mark that starts the file is not text: @info
 * says it was there (eol_take_file_bytes); a file put into a line brings its
 * text only.  A refusal for want of memory leaves the buffer as it was.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
int e_eol_read_file_into(FILE *fp, BUFFER *b, int x, int y, int manpage, WpeEolInfo *info,
                         POINT *end)
{
 unsigned char *bytes;
 size_t n;
 int r;

 r = eol_slurp(fp, &bytes, &n);
 if (r != E_BUFFER_OK)
  return(r);
 r = e_eol_read_bytes_into(bytes, n, b, x, y, manpage, info, end);
 free(bytes);
 return(r);
}

/**
 * e_eol_read_bytes_into - Put the lines of some bytes into a buffer at a
 * place: the half of reading a file that does not touch the file.
 * @bytes, @n: the text as it came, not freed here; the other arguments and
 * the return as for e_eol_read_file_into.
 *
 * What the user gets: text that arrives from somewhere that is not a stream
 * the editor opened (the bytes a pipe delivered) is given the same line-end
 * style, the same carriage returns and the same dropped NUL bytes as a file
 * read from disk, because both end in this one function.  A caller that
 * holds the bytes itself reads them once and hands them over whole: the
 * style is known only after all of them have been seen.
 */
int e_eol_read_bytes_into(const unsigned char *bytes, size_t n, BUFFER *b, int x, int y,
                          int manpage, WpeEolInfo *info, POINT *end)
{
 EolRows rl;
 EolSrc src;
 WpeEolInfo mine;
 int r, n_del = 0;

 if (info == NULL)
  info = &mine;
 memset(&rl, 0, sizeof(rl));
 rl.b = b;
 rl.width = e_buffer_row_width(b);
 if (x > wpe_row_len(b, y))
  x = wpe_row_len(b, y);
 eol_take_file_bytes(&bytes, &n, info);
 src.p = bytes;
 src.n = n;
 src.i = 0;
 r = eol_head_line(&rl, y, x);
 if (r == E_BUFFER_OK)
  r = eol_read_bytes(&src, &rl, info->eol == E_EOL_CRLF, manpage, info, y, end);
 if (r == E_BUFFER_OK && x > 0)
  r = eol_tail_line(&rl, y, x);
 if (r == E_BUFFER_OK && wpe_buffer_work_finish())
  r = E_BUFFER_STOPPED;                 /* the last ask: the buffer is not touched yet */
 if (r != E_BUFFER_OK)
 {
  eol_free_rows(&rl);
  return(r == E_BUFFER_STOPPED ? r : E_BUFFER_NOMEM);
 }
 free(rl.cur);
 if (x > 0)
  n_del = 1;
 r = e_buffer_splice(b, y, n_del, rl.line, rl.n, NULL, 0, E_BUFFER_STEP_NEW);
 if (r == E_BUFFER_OK)
  FREE(rl.line);                /* the lines are the buffer's now */
 else
  e_buffer_lines_free(rl.line, rl.n);
 return(r);
}

/**
 * e_eol_normalize - Copy text, leaving out the carriage return of every
 * CR LF line break.
 * @out: room for @len bytes (it may be @in: the copy only shrinks);
 * @in: the text; @len: how many bytes.
 *
 * What the user gains: text from outside the buffer (the system clipboard, a
 * model's reply, a program's output) that uses Windows line breaks does not
 * put a carriage return at the end of every line, and a model that answers
 * in CR LF does not turn every line of the file into a change.  A carriage
 * return that is not followed by a line feed is text and is kept.
 * Return: the number of bytes written to @out.
 */
size_t e_eol_normalize(char *out, const char *in, size_t len)
{
 size_t i, n = 0;

 for (i = 0; i < len; i++)
 {
  if (in[i] == '\r' && i + 1 < len && in[i + 1] == WPE_WR)
   continue;
  out[n++] = in[i];
 }
 return(n);
}

/**
 * eol_rows_from_text - The lines of some text, split on LF only.
 * @bytes, @n: the text; @w: what a row may hold; @normalize: leave out the CR of
 * each CR LF first (E_EOL_NORMALIZE); @block: a line break that ends the
 * text is kept as an empty last row (E_EOL_CLIPBOARD); @count: receives the
 * number of lines.
 *
 * The first NUL ends the text, as it ends a row.  Return: as
 * e_buffer_lines_from_text.
 */
static STRING *eol_rows_from_text(const unsigned char *bytes, size_t n, WpeRowWidth w, int normalize,
                                  int block, int *count)
{
 STRING *lines;
 char *text = malloc(n + 1);
 int cap;

 if (text == NULL)
 {
  *count = -1;
  return(NULL);
 }
 if (normalize)
  n = e_eol_normalize(text, (const char *) bytes, n);
 else
  memcpy(text, bytes, n);
 text[n] = '\0';
 lines = e_buffer_lines_from_text(text, w, count);
 if (block && *count > 0 && strlen(text) > 0 && text[strlen(text) - 1] == '\n')
 {
  cap = *count;
  if (e_buffer_rows_push(&lines, count, &cap, w, (const unsigned char *) "", 0, WPE_WR) != E_BUFFER_OK)
  {
   e_buffer_lines_free(lines, *count);
   lines = NULL;
   *count = -1;
  }
 }
 free(text);
 return(lines);
}

/**
 * e_eol_lines - Make the rows of some bytes.
 * @bytes, @n: the bytes; @w: what a row may hold; @policy: how
 * the bytes were made (E_EOL_KEEP for a file's bytes, E_EOL_ROWS for text
 * the buffer's rows made, E_EOL_NORMALIZE for text from outside,
 * E_EOL_CLIPBOARD for text another program copied that is going to be
 * pasted: its last line break stays, as an empty row after it); @info:
 * receives what E_EOL_KEEP found (may be NULL); @count: receives the number
 * of rows.
 *
 * E_EOL_ROWS is the exact inverse of e_eol_text with E_EOL_LF: a text the
 * buffer made goes back into the buffer with every carriage return where it
 * was, so a whole-text replace does not change a line nobody touched.
 * E_EOL_NORMALIZE reads a CR LF as one break (see e_eol_normalize).
 * Return: rows the caller owns until a splice adopts them (NULL with
 * *count == 0 for empty text; *count < 0 for no memory).
 */
STRING *e_eol_lines(const unsigned char *bytes, size_t n, WpeRowWidth w, WpeEolPolicy policy,
                    WpeEolInfo *info, int *count)
{
 EolRows rl;
 EolSrc src;
 WpeEolInfo mine;

 *count = 0;
 if (policy == E_EOL_ROWS)
  return(eol_rows_from_text(bytes, n, w, 0, 0, count));
 if (policy == E_EOL_NORMALIZE)
  return(eol_rows_from_text(bytes, n, w, 1, 0, count));
 if (policy == E_EOL_CLIPBOARD)
  return(eol_rows_from_text(bytes, n, w, 1, 1, count));
 if (info == NULL)
  info = &mine;
 memset(&rl, 0, sizeof(rl));
 rl.width = w;
 eol_take_file_bytes(&bytes, &n, info);
 src.p = bytes;
 src.n = n;
 src.i = 0;
 if (eol_read_bytes(&src, &rl, info->eol == E_EOL_CRLF, 0, info, 0, NULL) != E_BUFFER_OK)
 {
  eol_free_rows(&rl);
  *count = -1;
  return(NULL);
 }
 free(rl.cur);
 *count = rl.n;
 return(rl.line);
}

/**
 * e_eol_replace_all - Make a buffer hold some text, changing only the lines
 * that differ.
 * @b: the buffer; @text: the whole new text; @step: how the change counts
 * for Ctrl-U; @policy: where the text came from (E_EOL_ROWS for text the
 * buffer's own rows made, E_EOL_NORMALIZE for text from outside,
 * E_EOL_CLIPBOARD for another program's copy that will be pasted).
 *
 * What the user gains: a tool's rewrite of a file (an accepted Edit, a
 * server's reformat) leaves every line it did not touch as it was, a
 * carriage return kept as text included, so the next Save does not change a
 * line nobody edited.  The text is text all through: a byte order mark at
 * its start (pasted from another program) is a character, and the file's
 * own signature stays as it was read.  A file's bytes go in with
 * e_eol_replace_with_file.  Return: as e_buffer_replace_all.
 */
int e_eol_replace_all(BUFFER *b, const char *text, WpeBufferStep step, WpeEolPolicy policy)
{
 STRING *lines;
 int n;

 if (text == NULL)
  text = "";
 lines = e_eol_lines((const unsigned char *) text, strlen(text), e_buffer_row_width(b), policy,
                     NULL, &n);
 if (n < 0)
  return(E_BUFFER_NOMEM);
 return(e_buffer_replace_rows(b, lines, n, step));
}

/**
 * eol_keeps_final_break - Does a Save of this buffer leave out a last line break the file did not have?
 * @b: the buffer.
 */
static int eol_keeps_final_break(const BUFFER *b)
{
 return(b->f != NULL && b->f->ed != NULL && (b->f->ed->edopt & ED_KEEP_FILE_ENDING) != 0);
}

/**
 * eol_file_rows_policy - How the line breaks of a file's bytes become rows of a buffer that takes them whole.
 * @b: the buffer; @info: what the bytes say; @policy, @kind: as e_eol_replace_with_file's.
 *
 * The CR of a CR LF is part of the break in a file whose every line has one, and in a window that saves with
 * CR LF a change whose lines are of both kinds is brought to one.  Else a CR is text, as @policy has it.
 */
static WpeEolPolicy eol_file_rows_policy(const BUFFER *b, const WpeEolInfo *info, WpeEolPolicy policy,
                                         WpeEolFileBytes kind)
{
 if (info->eol == E_EOL_CRLF)
  return(E_EOL_NORMALIZE);
 if (kind == E_EOL_FILE_TAKEN && b->eol == E_EOL_CRLF)
  return(E_EOL_NORMALIZE);
 return(policy);
}

/**
 * eol_file_form_take - Record the line breaks and the signature of a file's bytes a buffer has just taken.
 * @b: the buffer; @info: what the bytes say; @step, @kind: as e_eol_replace_with_file's.
 *
 * Bytes with no line break say nothing of a style: the buffer keeps its own.  What changes is part of the
 * step, so that Undo gives it back: a mark that came or went shows in no row, and a Save after the Undo would
 * write it wrong with no word.  A last line break is a change only where the next Save minds it.  With no
 * memory for the record the buffer still follows the file.
 */
static void eol_file_form_take(BUFFER *b, const WpeEolInfo *info, WpeBufferStep step, WpeEolFileBytes kind)
{
 int saved = kind == E_EOL_FILE_SAVED;
 int follows = info->breaks > 0 && (info->eol == E_EOL_CRLF || saved);
 int eol = follows ? info->eol : b->eol;
 int bom = saved || info->bom == E_BOM_HAD ? info->bom : b->bom;
 int final_break = saved ? info->final_break : b->final_break;
 int changes = eol != b->eol || bom != b->bom || (final_break != b->final_break && eol_keeps_final_break(b));

 if (changes && step == E_BUFFER_STEP_NEW)
  (void)e_buffer_file_form_set(b, eol, bom, final_break);
 b->eol = eol;
 b->bom = bom;
 b->final_break = final_break;
}

/**
 * e_eol_replace_with_file - Make a buffer hold its file's bytes again,
 * changing only the lines that differ.
 * @b: the buffer; @bytes: the whole file, as a string; @step, @policy: as
 * e_eol_replace_all's; @kind: E_EOL_FILE_SAVED when the window now shows
 * exactly what its file holds (a revert, a put-back), E_EOL_FILE_TAKEN when
 * it takes the bytes as a change of its own.
 *
 * What the user gets: a file put back from a checkpoint and shown again in
 * its window does not show its byte order mark as a character of the first
 * line, and the next save writes one mark, not two.  A window that shows
 * its file as saved writes the file back as it is on the disk, mark or no
 * mark; bytes without the mark taken as a change leave the signature the
 * file was read with.  Its line ends are treated alike: a file with CR LF
 * shows no ^M and is saved with one CR a line, and a window shown as saved
 * follows a command that changed the line ends of its file.  One Ctrl-U
 * brings the text, the line ends and the mark back.  Return: as
 * e_eol_replace_all.
 */
int e_eol_replace_with_file(BUFFER *b, const char *bytes, WpeBufferStep step,
                            WpeEolPolicy policy, WpeEolFileBytes kind)
{
 const char *file = bytes != NULL ? bytes : "";
 const unsigned char *text = (const unsigned char *) file;
 size_t n = strlen(file);
 WpeEolInfo info;
 int r;

 eol_take_file_bytes(&text, &n, &info);
 e_buffer_step_begin(b);
 r = e_eol_replace_all(b, (const char *) text, step, eol_file_rows_policy(b, &info, policy, kind));
 if (r != E_BUFFER_NOMEM)
  eol_file_form_take(b, &info, step, kind);
 e_buffer_step_end(b);
 return(r);
}

/**
 * e_eol_append_text - Add text after a buffer's last line.
 * @b: the buffer; @text: the text; @skip_blank: drop empty lines, as build
 * output in Messages does; @cols: the cells a row may take when the window is
 * narrower than its Max. Columns, or E_EOL_MAX_COLUMNS; @policy: as
 * e_eol_replace_all.
 *
 * What the user gains: output of a program that uses Windows line breaks
 * shows as lines in Messages and the debugger's views, with no ^M at the
 * end of each.  Return: as e_buffer_append_lines.
 */
int e_eol_append_text(BUFFER *b, const char *text, int skip_blank, int cols, WpeEolPolicy policy)
{
 WpeRowWidth width = e_buffer_row_width(b);
 STRING *lines;
 int n;

 if (cols > E_EOL_MAX_COLUMNS && cols < width.cols)
  width.cols = cols;
 lines = e_eol_lines((const unsigned char *) (text ? text : ""), text ? strlen(text) : 0,
                     width, policy, NULL, &n);
 if (n < 0)
  return(E_BUFFER_NOMEM);
 return(e_buffer_append_lines(b, lines, n, skip_blank));
}

/**
 * e_eol_append_rows - Add text after a buffer's last line, one row for each
 * of its lines however wide, the empty ones left out.
 * @b: the buffer of Messages or of an output window; @text: the text;
 * @policy: as e_eol_replace_all.
 *
 * What the user gains: a build or a program that writes Windows line breaks
 * shows its lines in Messages with no ^M at the end of each, and Alt-T reads
 * the file name and line number of a compiler's row as it would on an LF
 * line.  Return: as e_buffer_append_rows.
 */
int e_eol_append_rows(BUFFER *b, const char *text, WpeEolPolicy policy)
{
 char *copy;
 size_t len;
 int r;

 if (text == NULL || policy != E_EOL_NORMALIZE)
  return(e_buffer_append_rows(b, text));
 len = strlen(text);
 copy = malloc(len + 1);
 if (copy == NULL)
  return(E_BUFFER_NOMEM);
 copy[e_eol_normalize(copy, text, len)] = '\0';
 r = e_buffer_append_rows(b, copy);
 free(copy);
 return(r);
}

/* Where the bytes of rows go: a file, or memory. */
typedef struct
{
 FILE *fp;
 unsigned char *buf;
 size_t n, cap;
 int failed;
 WpeByteSum *sum;     /* the digest of the bytes that went to the file, or NULL */
} EolSink;

/**
 * eol_sink_put - Add bytes to a sink.
 * @k: the sink; @p, @n: the bytes.
 *
 * A failure is remembered, and later bytes are not tried.
 */
static void eol_sink_put(EolSink *k, const unsigned char *p, size_t n)
{
 unsigned char *more;

 if (k->failed || n == 0)
  return;
 if (k->fp != NULL)
 {
  if (fwrite(p, sizeof(char), n, k->fp) != n)
   k->failed = 1;
  else if (k->sum != NULL)
   wpe_byte_sum_add(k->sum, p, n);
  return;
 }
 if (k->n + n + 1 > k->cap)
 {
  size_t cap = (k->n + n + 1) * 2;

  if ((more = realloc(k->buf, cap)) == NULL)
  {
   k->failed = 1;
   return;
  }
  k->buf = more;
  k->cap = cap;
 }
 memcpy(k->buf + k->n, p, n);
 k->n += n;
}

/**
 * eol_break_put - Add one line break in a style to a sink.
 * @k: the sink; @eol: E_EOL_LF or E_EOL_CRLF.
 */
static void eol_break_put(EolSink *k, int eol)
{
 static const unsigned char crlf[2] = { '\r', WPE_WR };

 if (eol == E_EOL_CRLF)
  eol_sink_put(k, crlf, 2);
 else
  eol_sink_put(k, crlf + 1, 1);
}

/**
 * eol_row_out - Add the bytes of one row, from column @from up to column
 * @limit, and its line break when the row is hard and the break is in reach.
 * @k: the sink; @b: the buffer; @row: the row; @from, @limit: the columns
 * (@limit exclusive); @eol: the style of the break; @skip_break: leave out
 * the row's break (the file's last, when it had none).
 *
 * A row's bytes are written whatever they are, up to its length.  A soft row
 * (the buffer's wrap of a long line) has no break after it.
 */
static void eol_row_out(EolSink *k, BUFFER *b, int y, int from, int limit, int eol,
                        int skip_break)
{
 int stop = wpe_row_len(b, y);

 if (!wpe_row_stored(b, y))
  return;
 if (from < 0)
  from = 0;
 if (stop > limit)
  stop = limit;
 if (stop > from)
  eol_sink_put(k, wpe_row_from(b, y, from), (size_t)(stop - from));
 if (from <= wpe_row_len(b, y) && wpe_row_len(b, y) < limit &&
     wpe_row_ends_line(b, y) && !skip_break)
  eol_break_put(k, eol);
}

/**
 * eol_row_start - The column a range's row is written from.
 * @j: the row; @ya, @xa: where the range starts.
 *
 * What the user gets: a marked block is written from its first marked
 * column on its first row and from the row's start on every later row, so
 * Block > Write of "world" inside "hello world" writes "world".
 */
static int eol_row_start(int j, int ya, int xa)
{
 if (j == ya)
  return(xa);
 return(0);
}

/**
 * eol_walk - Hand the rows of a range of the buffer to a sink, in a style.
 * @k: the sink; @b: the buffer; @ya, @xa, @ye, @xe: the range: the rows
 * from @ya (from column @xa on) up to row @ye, which is written up to column
 * @xe.  A range that starts and ends on one row is that row from @xa to @xe,
 * so the block "world" inside "hello world" is written as "world".
 * @eol: the style; @keep_final: leave out the break of the buffer's last
 * row when the file had none.
 */
static void eol_walk(EolSink *k, BUFFER *b, int ya, int xa, int ye, int xe, int eol,
                     int keep_final)
{
 int j, last = b->mxlines - 1;
 int omit = (keep_final && b->final_break == E_FINAL_BREAK_NONE);

 for (j = ya; j < ye && j < b->mxlines; j++)
 {
  if (k->sum != NULL && k->sum->tick != NULL && (j - ya) % E_EOL_TICK_ROWS == 0)
   k->sum->tick(k->sum->tick_arg);
  (void)wpe_buffer_work_stop();   /* a long write keeps the user's keys and says it is alive */
  eol_row_out(k, b, j, eol_row_start(j, ya, xa), INT_MAX, eol, omit && j == last);
 }
 if (j < b->mxlines)
 {
  (void)wpe_buffer_work_stop();
  eol_row_out(k, b, j, eol_row_start(j, ya, xa), xe, eol, omit && j == last);
 }
}

/**
 * eol_sink_text - Hand back what a sink collected as a NUL-terminated string.
 * @k: the sink (it keeps nothing afterwards); @out: receives the text.
 *
 * Return: the number of bytes, 0 with *@out NULL when memory ran out.
 */
static size_t eol_sink_text(EolSink *k, char **out)
{
 if (k->failed)
 {
  free(k->buf);
  *out = NULL;
  return(0);
 }
 if (k->buf == NULL && (k->buf = malloc(1)) == NULL)
 {
  *out = NULL;
  return(0);
 }
 k->buf[k->n] = '\0';
 *out = (char *) k->buf;
 return(k->n);
}

/**
 * e_eol_text - The rows of a range of the buffer as bytes.
 * @b: the buffer; @ya, @xa, @ye, @xe: the range (see eol_walk); @eol: the
 * line-break style of the text; @keep_final: as eol_walk; @out: receives the
 * text, NUL-terminated, malloc'd (NULL when memory ran out).
 *
 * With E_EOL_LF it is what E_EOL_ROWS reads back into the same rows.
 * Return: the number of bytes (not counting the terminator); a caller that
 * treats the text as a C string stops at a NUL, as a row does.
 */
size_t e_eol_text(BUFFER *b, int ya, int xa, int ye, int xe, int eol, int keep_final,
                  char **out)
{
 EolSink k;

 memset(&k, 0, sizeof(k));
 eol_walk(&k, b, ya, xa, ye, xe, eol, keep_final);
 return(eol_sink_text(&k, out));
}

/**
 * e_eol_block_text - The text of a marked block, as the OS clipboard gets it.
 * @b: the buffer; @ya, @xa: where the block begins; @ye, @xe: where it ends;
 * @out: receives the text, malloc'd (NULL when memory ran out).
 *
 * LF breaks, a line folded over several rows joined, and the first row taken
 * from column @xa also when the block ends on that same row: a copy of
 * "world" out of "hello world" is "world".
 * Return: the number of bytes, as e_eol_text.
 */
size_t e_eol_block_text(BUFFER *b, int ya, int xa, int ye, int xe, char **out)
{
 return(e_eol_text(b, ya, xa, ye, xe, E_EOL_LF, 0, out));
}

/**
 * e_eol_buffer_text - The whole buffer as text, one '\n' after every line.
 * @b: the buffer.
 *
 * The same rows-to-bytes loop a Save runs, in LF: a line the editor folded
 * over several rows comes out as one line, so a copy of the text is the
 * lines the user sees and not the pieces the window keeps them in.  A
 * buffer with no rows gives "".
 * Return: a malloc'd string the caller frees, or NULL when memory ran out.
 */
char *e_eol_buffer_text(BUFFER *b)
{
 char *out = NULL;

 e_eol_text(b, 0, 0, b->mxlines, 0, E_EOL_LF, 0, &out);
 return(out);
}

/**
 * eol_range_is_whole - Is a range the buffer's whole text?
 * @b: the buffer; @ya, @xa, @ye, @xe: the range (see eol_walk).
 */
static int eol_range_is_whole(const BUFFER *b, int ya, int xa, int ye, int xe)
{
 return(xa == 0 && ya == 0 && xe >= E_BUFFER_ROW_END(b) && ye >= b->mxlines - 1);
}

/**
 * eol_bom_put - Start a file with the byte order mark its buffer was read
 * with, when the write is the whole text.
 * @k: the sink of the file; @b: the buffer; the range as e_eol_write's.
 *
 * What the user gets: Save keeps a file's encoding signature, so a file a
 * Windows tool wrote with one is saved byte for byte where the user changed
 * nothing.  A block written to another file is text, and gets no mark.
 */
static void eol_bom_put(EolSink *k, const BUFFER *b, int ya, int xa, int ye, int xe)
{
 if (b->bom == E_BOM_HAD && eol_range_is_whole(b, ya, xa, ye, xe))
  eol_sink_put(k, eol_bom, E_BOM_LEN);
}

/**
 * e_eol_signed_text - The bytes of a whole new text for a file, with the
 * byte order mark the file has.
 * @bom: E_BOM_HAD when the file has the mark (the buffer of its window, or
 * its bytes on the disk when no window holds it), else E_BOM_NONE; @text: the
 * file's whole new text, which a tool may have made without the mark.
 * @made: receives a malloc'd copy that starts with the mark when the file
 * needs one (the caller writes and frees it), else NULL: @text goes as it is.
 *
 * What the user gets: the assistant's write of a file keeps the file's
 * encoding signature, as the user's own Save does, though the model dropped
 * the mark.  A text that already starts with the mark gets no second.
 * Return: 0, or -1 when memory ran out (nothing is to be written).
 */
int e_eol_signed_text(int bom, const char *text, char **made)
{
 size_t n = strlen(text);

 *made = NULL;
 if (bom != E_BOM_HAD || e_eol_signature_len(text) > 0)
  return(0);
 if ((*made = malloc(E_BOM_LEN + n + 1)) == NULL)
  return(-1);
 memcpy(*made, eol_bom, E_BOM_LEN);
 memcpy(*made + E_BOM_LEN, text, n + 1);
 return(0);
}

/**
 * e_eol_write - Write a range of the buffer to a file in the buffer's own
 * line-break style.
 * @fp: the file; @b: the buffer; @ya, @xa, @ye, @xe: the range (see
 * eol_walk); @keep_final: leave out the last row's break when the file had
 * none.
 *
 * Saving changes only the lines the user changed: a CRLF file is written
 * CRLF, an LF file LF, a carriage return kept as text where it was, and a
 * file that started with a byte order mark starts with it again
 * (eol_bom_put).
 * Return: 0, or -1 when a write failed.
 */
int e_eol_write(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final)
{
 return(e_eol_write_summed(fp, b, ya, xa, ye, xe, keep_final, NULL));
}

/**
 * e_eol_write_summed - Write rows as e_eol_write does, and take the digest of
 * the bytes as they go.
 * @sum: begun by the caller, or NULL.
 *
 * What the user gets: the digest a window keeps of a file it saved is of the
 * bytes this call wrote, so a line another program adds right after the save
 * is not counted as seen.
 */
int e_eol_write_summed(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final,
                       WpeByteSum *sum)
{
 EolSink k;

 memset(&k, 0, sizeof(k));
 k.fp = fp;
 k.sum = sum;
 eol_bom_put(&k, b, ya, xa, ye, xe);
 eol_walk(&k, b, ya, xa, ye, xe, b->eol, keep_final);
 return(k.failed ? -1 : 0);
}

/**
 * e_eol_default - The style a new file gets.
 * @cn: the editor.
 *
 * What xwperc's Data key says (109, the original's MS-DOS file, is CRLF);
 * anything else is LF.
 */
int e_eol_default(const ECNT *cn)
{
 return(cn->eol_default == E_EOL_CRLF ? E_EOL_CRLF : E_EOL_LF);
}

/**
 * e_eol_set_default - Take the Data key of an options file as the default
 * style.
 * @cn: the editor; @data_key: the number after Data.
 *
 * The key never reaches a window's kind: a value that is not the original's
 * MS-DOS file is LF, so a hand-edited file cannot make a window a file
 * manager.
 */
void e_eol_set_default(ECNT *cn, int data_key)
{
 cn->eol_default = (data_key == DTMD_MSDOS) ? E_EOL_CRLF : E_EOL_LF;
}

/**
 * e_eol_data_key - The Data key to write to an options file for the
 * default style, as the original wrote it, so it reads the same there.
 * @cn: the editor.
 */
int e_eol_data_key(const ECNT *cn)
{
 return(e_eol_default(cn) == E_EOL_CRLF ? DTMD_MSDOS : DTMD_NORMAL);
}

/**
 * e_eol_buffer_fresh - Give a buffer made for a file that does not exist
 * the default style and no recorded final break.
 * @b: the buffer; @cn: the editor.
 */
void e_eol_buffer_fresh(BUFFER *b, const ECNT *cn)
{
 b->eol = e_eol_default(cn);
 b->final_break = E_FINAL_BREAK_NONE;
 b->nul_dropped = 0;
 b->bom = E_BOM_NONE;
}

/**
 * e_eol_nul_sentence - The sentence that tells how many NUL bytes of a file
 * were left out when it was read.
 * @count: how many; @buf, @size: where the sentence goes.
 *
 * One wording for the status line on open, the question before the first
 * Save and the line after Block > Read.
 */
void e_eol_nul_sentence(int count, char *buf, size_t size)
{
 if (count == 1)
  snprintf(buf, size, "1 NUL byte of the file was left out when it was read");
 else
  snprintf(buf, size, "%d NUL bytes of the file were left out when they were read", count);
}

/**
 * e_eol_buffer_adopt - Keep what a file's bytes said of their line endings
 * and of their byte order mark with the buffer they were read into.
 * @b: the buffer; @cn: the editor; @info: what the read found.
 *
 * A file with no line break at all (empty, or one line without one) says
 * nothing of a style and takes the default, as a new file does.
 */
void e_eol_buffer_adopt(BUFFER *b, const ECNT *cn, const WpeEolInfo *info)
{
 if (info->breaks == 0)
  b->eol = e_eol_default(cn);
 else
  b->eol = info->eol;
 b->final_break = info->final_break;
 b->nul_dropped = info->nul;
 b->bom = info->bom;
}

/**
 * e_eol_frame_letter - The letter that shows a window's line endings in the
 * left of its bottom frame.
 * @b: the window's buffer.
 *
 * It was always A, the ASCII mark of the original; it stays A for a file
 * whose lines end in LF and is D (the manual's word, DOS) for a file whose
 * every line ends in CR LF, so the user sees what Save will write.
 */
int e_eol_frame_letter(const BUFFER *b)
{
 if (b->eol == E_EOL_CRLF)
  return(E_EOL_LETTER_CRLF);
 return(E_EOL_LETTER_LF);
}

/**
 * e_eol_bom_letter - The frame's mark of a file that starts with a byte
 * order mark.
 * @b: the buffer.
 *
 * What the user gets: the mark the window does not show as text is named
 * beside the line-ending letter, as other editors name it in their status
 * line, so the user knows the next Save writes it.
 * Return: E_EOL_LETTER_BOM, or 0 when the file has no mark.
 */
int e_eol_bom_letter(const BUFFER *b)
{
 if (b->bom == E_BOM_HAD)
  return(E_EOL_LETTER_BOM);
 return(0);
}

/**
 * e_eol_bom_toggle - Give a buffer's file the byte order mark, or take it
 * away (File > UTF-8 BOM).
 * @b: the buffer.
 *
 * The window counts as modified, so the next Save writes the file with or
 * without the mark.  Like the line-ending style, it is not an undo step.
 */
void e_eol_bom_toggle(BUFFER *b)
{
 if (b->bom == E_BOM_HAD)
  b->bom = E_BOM_NONE;
 else
  b->bom = E_BOM_HAD;
 if (b->f != NULL)
  b->f->save += E_BUFFER_SAVE_PER_LINE;
}

/**
 * e_eol_other - The line-ending style a buffer does not have.
 * @b: the buffer.
 *
 * What File > Line Breaks and a click on the frame letter switch to.
 */
int e_eol_other(const BUFFER *b)
{
 if (b->eol == E_EOL_CRLF)
  return(E_EOL_LF);
 return(E_EOL_CRLF);
}

/**
 * e_eol_change - Give a buffer's file another line-ending style.
 * @b: the buffer; @eol: E_EOL_LF or E_EOL_CRLF.
 *
 * The next Save writes every line break the new way, so the buffer's window
 * counts as modified at once (the star on the frame and the question on
 * close).  It is one undo step: Ctrl-U gives the first style back, and goes
 * on from there to the changes before it.  The window layer repaints the
 * frame letter.
 * A file read as LF that held some CR LF breaks keeps their CR as text (^M at
 * the line's end); giving it CR LF makes that CR part of the new break, so the
 * window stops showing ^M and Save writes CR LF and not CR CR LF.  A CR inside
 * a line, or at the end of a row that wraps into the next, is text and stays.
 * Return: 1 when the style changed; 0 when the file has it already, or when
 * memory ran out (nothing changed, and the status row says so).
 */
int e_eol_change(BUFFER *b, int eol)
{
 if (b->eol == eol)
  return(0);
 if (e_buffer_eol_set(b, eol, eol == E_EOL_CRLF) != E_BUFFER_OK)
 {
  wpe_buffer_say_nomem(b, "the new line breaks");   /* short: the sentence fits a row of 80 */
  return(0);
 }
 return(1);
}

/**
 * e_eol_name - The style of a buffer as a word for the test dump.
 * @b: the buffer.
 */
const char *e_eol_name(const BUFFER *b)
{
 return(b->eol == E_EOL_CRLF ? "crlf" : "lf");
}
