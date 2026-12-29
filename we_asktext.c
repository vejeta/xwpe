/* we_asktext.c -- where the answers of a question written as text stand.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2).

   See we_asktext.h. */

#include "config.h"
#include <string.h>
#include "keys.h"
#include "messages.h"
#include "model.h"
#include "edit.h"
#include "we_buffer.h"
#include "we_rowread.h"
#include "we_askkey.h"
#include "we_asktext.h"

#define ASKTEXT_LINES       6      /* the rows one question names its answers in, one an answer in a narrow window */
#define ASKTEXT_PLACES      5      /* the answers of one row */
#define ASKTEXT_WORDS_MAX 160
#define ASKTEXT_GONE     (-1)
/* The answers are numbered apart from the editor's windows, for the owner of clicks. */
#define ASKTEXT_NUMBER_FROM 1000000UL

/* One line of the question: where it was written, and the answers it ends in. */
typedef struct {
 const BUFFER *b;                   /* one window shows it; compared with an open window's text, never followed when that is gone */
 int head;                         /* the line's first row, or ASKTEXT_GONE */
 char words[ASKTEXT_WORDS_MAX];
 int len;
 WpeNetPlace place[ASKTEXT_PLACES];
 int places;
} AskTextLine;

/* Cells side by side that show one answer, or the part of it that a row holds. */
typedef struct {
 int line, place;
 int at;                            /* the first cell's byte in the line's words */
 int x, y, w;
} AskTextCells;

static AskTextLine  s_line[ASKTEXT_LINES];
static int          s_lines;
static int          s_open;
static unsigned long s_question;    /* counts the questions */
static AskTextCells s_cells[WPE_ANSWER_SHOWN_MAX];
static int          s_runs;

/* The row that is being drawn: its line, and the byte of the line's words that its first byte would be. */
static int s_row_line, s_row_from;

/** asktext_rows_moved - The owner of a text took @n_del rows out at @y and put @n_ins there. */
static void asktext_rows_moved(const BUFFER *b, int y, int n_del, int n_ins)
{
 int i;

 for (i = 0; i < s_lines; i++)
 {
  AskTextLine *l = &s_line[i];

  if (l->b != b || l->head < y)
   continue;
  if (l->head >= y + n_del)
   l->head += n_ins - n_del;
  else if (l->head >= y + n_ins)
   l->head = ASKTEXT_GONE;
 }
}

/** asktext_forget - No question has rows here. */
static void asktext_forget(void)
{
 s_lines = 0;
 s_runs = 0;
 s_open = 0;
}

void wpe_asktext_begin(void)
{
 asktext_forget();
 s_question++;
 e_buffer_rows_moved_tell(asktext_rows_moved);
}

void wpe_asktext_line(FENSTER *wf, int row, const char *answers, const char *letters, const WpeNetWord *words)
{
 AskTextLine *l = &s_line[s_lines];
 size_t len = strlen(answers);
 const BUFFER *b;

 if (wf == NULL || s_lines == ASKTEXT_LINES || len >= sizeof l->words)
  return;
 b = e_window_text(wf);
 if (row < 0 || row >= b->mxlines)
  return;
 while (row > 0 && !wpe_row_ends_line(b, row - 1))
  row--;
 l->b = b;
 l->head = row;
 memcpy(l->words, answers, len + 1);
 l->len = (int)len;
 l->places = wpe_net_row_places(l->words, letters, words, l->place, ASKTEXT_PLACES);
 s_lines++;
}

void wpe_asktext_open(void)
{
 s_open = 1;
}

void wpe_asktext_end(void)
{
 if (s_open)
  asktext_forget();
}

/** asktext_from - The byte of @l's words that the first byte of its line would be (0 or less).
    Return: 1, or 0 when the line does not end in those words any more. */
static int asktext_from(const AskTextLine *l, int *from)
{
 int y, k, left = l->len, last = l->head, total = 0;

 while (last < l->b->mxlines - 1 && !wpe_row_ends_line(l->b, last))
  last++;
 for (y = l->head; y <= last; y++)
  total += wpe_row_len(l->b, y);
 *from = l->len - total;
 for (y = last; y >= l->head && left > 0; y--)
  for (k = wpe_row_len(l->b, y) - 1; k >= 0 && left > 0; k--)
   if (wpe_row_byte(l->b, y, k) != (unsigned char)l->words[--left])
    return 0;
 return left == 0;
}

/** asktext_runs_drop - Forget the cells of @wf that were noted, in the screen's row @sy or, with -1, in every one. */
static void asktext_runs_drop(const FENSTER *wf, int sy)
{
 int i, n = 0;

 for (i = 0; i < s_runs; i++)
  if (s_line[s_cells[i].line].b != e_window_text(wf) ||(sy >= 0 && s_cells[i].y != sy))
   s_cells[n++] = s_cells[i];
 s_runs = n;
}

void wpe_asktext_paint_begins(const FENSTER *f)
{
 asktext_runs_drop(f, -1);
}

int wpe_asktext_row_begins(const FENSTER *f, int y, int sy)
{
 int i, r, from;

 if (s_lines == 0)
  return 0;
 asktext_runs_drop(f, sy);
 for (i = 0; i < s_lines; i++)
 {
  const AskTextLine *l = &s_line[i];

  if (l->b != e_window_text(f) ||l->head == ASKTEXT_GONE || y < l->head)
   continue;
  for (r = l->head; r < y && !wpe_row_ends_line(l->b, r); r++)
   ;
  if (r < y || !asktext_from(l, &from))
   continue;
  for (r = l->head; r < y; r++)
   from += wpe_row_len(l->b, r);
  s_row_line = i;
  s_row_from = from;
  return 1;
 }
 return 0;
}

void wpe_asktext_cell(int at, int x, int sy)
{
 const AskTextLine *l = &s_line[s_row_line];
 AskTextCells *run = s_runs > 0 ? &s_cells[s_runs - 1] : NULL;
 int k;

 at += s_row_from;
 for (k = 0; k < l->places; k++)
  if (at >= l->place[k].at && at < l->place[k].at + l->place[k].len)
   break;
 if (at < 0 || k == l->places)
  return;
 if (run && run->line == s_row_line && run->place == k && run->y == sy && run->x + run->w == x &&
     run->at + run->w == at)
 {
  run->w++;
  return;
 }
 if (s_runs == WPE_ANSWER_SHOWN_MAX)
  return;
 run = &s_cells[s_runs++];
 run->line = s_row_line;
 run->place = k;
 run->at = at;
 run->x = x;
 run->y = sy;
 run->w = 1;
}

/** asktext_in_front - Is the window of the text @b in front of all that lie on the cell? */
static int asktext_in_front(const BUFFER *b, int x, int y)
{
 int i;

 for (i = WpeEditor ? WpeEditor->mxedt : 0; i > 0; i--)
 {
  const FENSTER *f = WpeEditor->f[i];

  if (x >= f->a.x && x <= f->e.x && y >= f->a.y && y <= f->e.y)
   return e_window_text(f) == b;
 }
 return 0;
}

/** asktext_run_at - The run at a cell whose words are on the screen there, all of them, or NULL. */
static const AskTextCells *asktext_run_at(int x, int y)
{
 int i, k;

 for (i = 0; i < s_runs; i++)
 {
  const AskTextCells *run = &s_cells[i];
  const AskTextLine *l = &s_line[run->line];

  if (y != run->y || x < run->x || x >= run->x + run->w)
   continue;
  for (k = 0; k < run->w; k++)
   if (e_gt_char(run->x + k, y) != (unsigned char)l->words[run->at + k])
    return NULL;
  return asktext_in_front(l->b, x, y) ? run : NULL;
 }
 return NULL;
}

int wpe_asktext_key_at(int x, int y)
{
 const AskTextCells *run = s_open ? asktext_run_at(x, y) : NULL;

 return run ? s_line[run->line].place[run->place].key : 0;
}

int wpe_asktext_nth(int i, int *key, int *x, int *y, int *w)
{
 const AskTextCells *run = &s_cells[i];

 if (i >= s_runs)
  return 0;
 *key = s_line[run->line].place[run->place].key;
 *x = run->x;
 *y = run->y;
 *w = run->w;
 return 1;
}

/** asktext_number - A number of its own for each answer of each question. */
static unsigned long asktext_number(const AskTextCells *run)
{
 return ASKTEXT_NUMBER_FROM + (s_question * ASKTEXT_LINES + (unsigned long)run->line) * ASKTEXT_PLACES +
        (unsigned long)run->place;
}

unsigned long wpe_asktext_stands_at(int x, int y)
{
 const AskTextCells *run = asktext_run_at(x, y);

 return run ? asktext_number(run) * (unsigned long)MAXSCOL + (unsigned long)run->x : 0;
}

int wpe_asktext_shown(const FENSTER *f, WpeBoxShown *out)
{
 int i, n = 0;

 for (i = 0; i < s_runs; i++)
 {
  const AskTextCells *run = &s_cells[i];

  if (s_line[run->line].b != e_window_text(f))
   continue;
  wpe_box_shown_window(&out[n], run->x, run->y, run->x + run->w - 1, run->y, 0, asktext_number(run));
  n++;
 }
 return n;
}
