/* we_ai_toolread.c -- see we_ai_toolread.h. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_fmt.h"
#include "we_ai_toolread.h"

/* The bytes the note and the line numbers need besides the lines' own bytes. */
#define TR_ROOM 4096
/* The most digits a line number is written with, and its separator. */
#define TR_NUMBER_ROOM 32
#define TR_NUMBER_SEP "\t"
/* What ends a line that was too long for the window by itself. */
#define TR_LINE_CUT "...(line cut)"
/* The notes the model reads after the window. */
#define TR_NOTE_MORE "(file has %ld lines; %s:%ld-%ld for more)"
#define TR_NOTE_MORE_OPEN "(file has at least %ld lines; %s:%ld-%ld for more)"
#define TR_NOTE_PAST "(file has %ld lines; there is nothing from line %ld)"
#define TR_NOTE_PAST_OPEN "(file has at least %ld lines; the part scanned has nothing from line %ld)"
/* The decimal base of a number the model wrote. */
#define TR_DECIMAL 10

/**
 * tr_digits_end - Where a run of decimal digits ends.
 * @s: the text.
 * Return: the first byte that is not a digit (@s itself when it starts with none).
 */
static const char *tr_digits_end(const char *s)
{
 while (isdigit((unsigned char)*s)) s++;
 return s;
}

/**
 * tr_range_suffix - Find the ":digits-digits" that ends an argument.
 * @arg: the argument.
 * Return: where the colon is, or NULL when the argument does not end so.
 */
static const char *tr_range_suffix(const char *arg)
{
 const char *colon = strrchr(arg, ':');
 const char *p;
 if (!colon || colon == arg) return NULL;
 p = colon + 1;
 if (tr_digits_end(p) == p) return NULL;
 p = tr_digits_end(p);
 if (*p == '\0') return colon;
 if (*p != '-') return NULL;
 p++;
 if (tr_digits_end(p) == p) return NULL;
 if (*tr_digits_end(p) != '\0') return NULL;
 return colon;
}

int wpe_toolread_split(const char *arg, char *path, size_t sz, WpeToolRange *r)
{
 const char *colon = tr_range_suffix(arg);
 char *end;
 size_t n;
 r->given = 0;
 r->from = 1;
 r->to = 0;
 if (colon) {
  long from = strtol(colon + 1, &end, TR_DECIMAL);
  long to = from;
  if (*end == '-') to = strtol(end + 1, NULL, TR_DECIMAL);
  if (from >= 1 && to >= from) {
   r->given = 1;
   r->from = from;
   r->to = to;
  } else {
   colon = NULL;
  }
 }
 if (colon) n = (size_t)(colon - arg);
 else n = strlen(arg);
 if (n + 1 > sz) return -1;
 memcpy(path, arg, n);
 path[n] = '\0';
 return 0;
}

long wpe_toolread_lines_in(const char *text, size_t len)
{
 long n = 0;
 size_t i;
 for (i = 0; i < len; i++)
  if (text[i] == '\n') n++;
 if (len > 0 && text[len - 1] != '\n') n++;
 return n;
}

/**
 * tr_line_end - Where the line that starts at @p ends.
 * @p: the line's first byte; @end: the end of the text.
 * Return: the newline, or @end when the last line has none.
 */
static const char *tr_line_end(const char *p, const char *end)
{
 const char *nl = memchr(p, '\n', (size_t)(end - p));
 if (nl) return nl;
 return end;
}

/**
 * tr_row_cap - The most bytes of one line a window row carries.
 * @byte_cap: the window's bound.
 * Return: the bytes; a line longer than this is shown as several rows.
 *
 * What the user gets: a file that is one very long line (a minified script,
 * a data dump) can still be read to its last byte, one row after another,
 * with the row numbers the note asks for.
 */
static size_t tr_row_cap(size_t byte_cap)
{
 size_t spare = TR_NUMBER_ROOM + sizeof TR_LINE_CUT + 1;
 if (byte_cap > spare) return byte_cap - spare;
 return 1;
}

/**
 * tr_row_end - Where the row that starts at @p ends.
 * @p: the row's first byte; @end: the end of the text; @row_cap: the row bound;
 * @split: set to 1 when the row stops inside its line, else 0.
 * Return: the row's end: the newline, @end, or @row_cap bytes on.
 */
static const char *tr_row_end(const char *p, const char *end, size_t row_cap, int *split)
{
 const char *le = tr_line_end(p, end);
 *split = 0;
 if ((size_t)(le - p) > row_cap) {
  *split = 1;
  return p + row_cap;
 }
 return le;
}

/**
 * tr_rows_in - How many rows the text has, a long line counting as several.
 * @text/@len: the text; @row_cap: the row bound.
 * Return: the rows; the line count when no line is longer than @row_cap.
 */
static long tr_rows_in(const char *text, size_t len, size_t row_cap)
{
 const char *p = text, *end = text + len;
 long n = 0;
 while (p < end) {
  int split;
  p = tr_row_end(p, end, row_cap, &split);
  if (p < end && !split) p++;
  n++;
 }
 return n;
}

/**
 * tr_put_line - Append one numbered row to the window, or say it does not fit.
 * @out/@used: the window; @byte_cap: its bound; @num: the row's number;
 * @p/@n: the row's bytes; @cut: 1 when the row stops inside its line.
 * Return: 1 when the row was added, 0 when it did not fit (and the window
 * already holds a row).
 */
static int tr_put_line(char *out, size_t *used, size_t byte_cap, long num, const char *p, size_t n, int cut)
{
 char head[TR_NUMBER_ROOM];
 size_t hl, need;
 if (WPE_FMT_WHOLE(head, "%ld" TR_NUMBER_SEP, num) != WPE_FMT_OK) return 0;
 hl = strlen(head);
 need = hl + n + 1;
 if (cut) need += sizeof TR_LINE_CUT - 1;
 if (*used > 0 && *used + need > byte_cap) return 0;
 memcpy(out + *used, head, hl);
 *used += hl;
 memcpy(out + *used, p, n);
 *used += n;
 if (cut) {
  memcpy(out + *used, TR_LINE_CUT, sizeof TR_LINE_CUT - 1);
  *used += sizeof TR_LINE_CUT - 1;
 }
 out[(*used)++] = '\n';
 return 1;
}

/**
 * tr_last_wanted - The last line a request asks for.
 * @r: the range; @from: its first line; @line_cap: the most lines one read gives.
 * Return: the line number.
 */
static long tr_last_wanted(const WpeToolRange *r, long from, long line_cap)
{
 long to = from + line_cap - 1;
 if (r->given && r->to > 0 && r->to < to) to = r->to;
 return to;
}

/**
 * tr_note - Append the closing note that says where the window ended.
 * @out/@used: the window; @total: the lines the text has; @complete: whether
 * the text was whole; @last: the last line given; @line_cap: the window size;
 * @from: the first line asked for; @more: the words that ask for more.
 */
static void tr_note(char *out, size_t room, size_t *used, long total, int complete, long last,
                    long line_cap, long from, const char *more)
{
 char *at = out + *used;
 size_t left = room - *used;
 int said;
 if (total > 0 && from > total && complete)
  said = wpe_fmt_whole(at, left, TR_NOTE_PAST, total, from);
 else if (total > 0 && from > total)
  said = wpe_fmt_whole(at, left, TR_NOTE_PAST_OPEN, total, from);
 else if (last >= total && complete)
  return;
 else if (complete)
  said = wpe_fmt_whole(at, left, TR_NOTE_MORE, total, more, last + 1, last + line_cap);
 else
  said = wpe_fmt_whole(at, left, TR_NOTE_MORE_OPEN, total, more, last + 1, last + line_cap);
 if (said == WPE_FMT_OK) *used += strlen(at);
}

char *wpe_toolread_format(const char *text, size_t len, int complete, const WpeToolRange *r,
                          long line_cap, size_t byte_cap, const char *more)
{
 size_t used = 0;
 size_t room = byte_cap + strlen(more) + TR_ROOM;
 char *out = malloc(room);
 const char *p = text, *end = text + len;
 long from = r->from > 0 ? r->from : 1;
 long to = tr_last_wanted(r, from, line_cap);
 size_t row_cap = tr_row_cap(byte_cap);
 long total = tr_rows_in(text, len, row_cap);
 long num = 1, last = from - 1;
 int split;
 if (!out) return NULL;
 while (p < end && num < from) {
  p = tr_row_end(p, end, row_cap, &split);
  if (p < end && !split) p++;
  num++;
 }
 while (p < end && num <= to) {
  const char *le = tr_row_end(p, end, row_cap, &split);
  if (!tr_put_line(out, &used, byte_cap, num, p, (size_t)(le - p), split)) break;
  last = num;
  p = le;
  if (p < end && !split) p++;
  num++;
 }
 tr_note(out, room, &used, total, complete, last, line_cap, from, more);
 if (used > 0 && out[used - 1] == '\n' && last >= total && complete) used--;
 out[used] = '\0';
 return out;
}

int wpe_toolread_word(const char *arg, char *word, size_t sz, const char **rest)
{
 const char *p = arg;
 size_t n;
 while (*p == ' ' || *p == '\t') p++;
 n = 0;
 while (p[n] && p[n] != ' ' && p[n] != '\t') n++;
 if (n == 0 || n + 1 > sz) return -1;
 memcpy(word, p, n);
 word[n] = '\0';
 p += n;
 while (*p == ' ' || *p == '\t') p++;
 *rest = p;
 return 0;
}
