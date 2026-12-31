/* test_rowroom.c -- typing, Delete, Backspace and Enter in wrapped lines, with
 * memory that runs out at every allocation in turn.
 *
 * What the user would see go wrong: a letter typed when memory is short that
 * takes the end of the line with it, or an Undo step for a key that changed
 * nothing.  Each change runs on a buffer of narrow rows, first with memory
 * and then refused at the first, second, ... allocation; a refused change
 * leaves the text, the rows, the marks, the breakpoints, the undo list and
 * the modified count as they were.
 *
 * It links the editor's own insert and delete (we_edit.c); tests/run-tests.sh
 * builds and runs it with the other units under AddressSanitizer.
 */
#include <locale.h>
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

#include "../we_buffer.h"
#include "../model.h"
#include "../we_winkind.h"
#include "../we_lineend.h"

#define ROOM_SEED     0x5eed2031u
#define ROOM_CHANGES  6000
#define ROOM_WIDTH    12
#define ROOM_TEXT     (64 * 1024)
#define ROOM_NUMUNDO  50
#define ROOM_FAIL_MAX 60

ECNT *WpeEditor;       /* no editor: a refusal is counted, no status row */

static int fails;
static BUFFER buf;
static SCHIRM scr;
static FENSTER win;
static ECNT cn;
static unsigned int state;

void wpe_buffer_lines_moved(BUFFER *b, int y, int n_del, int n_ins, int line_delta, const int *rows_removed,
                            int n_removed, const int *rows_added, int n_added)
{
 (void) b; (void) y; (void) n_del; (void) n_ins; (void) line_delta;
 (void) rows_removed; (void) n_removed; (void) rows_added; (void) n_added;
}

int e_work_stop(void) { return(0); }      /* no key ends a work here */
int e_work_finish(void) { return(0); }

static int below(int n)
{
 state = state * 1103515245u + 12345u;
 return((int) ((state >> 16) % (unsigned int) n));
}

/* The whole state a refused change must leave: rows, marks, breakpoints,
   undo depth, modified count. */
static void picture(char *out, int rows_too)
{
 int y, i, n = 0, depth = 0;
 Undo *u;

 for (y = 0; y < buf.mxlines && n < ROOM_TEXT / 2; y++) {
  memcpy(out + n, buf.bf[y].s, (size_t) buf.bf[y].len);
  n += buf.bf[y].len;
  if (buf.bf[y].s[buf.bf[y].len] == WPE_WR)
   out[n++] = '\n';
  else if (rows_too)
   out[n++] = '|';
 }
 out[n] = '\0';
 if (!rows_too)
  return;
 for (u = buf.ud; u != NULL; u = u->next)
  depth++;
 n += sprintf(out + n, "#%d,%d %d,%d %d,%d ud%d save%d brp", buf.b.y, buf.b.x, scr.mark_begin.y,
              scr.mark_begin.x, scr.mark_end.y, scr.mark_end.x, depth, win.save);
 for (i = 1; i <= scr.brp[0]; i++)
  n += sprintf(out + n, " %d", scr.brp[i]);
}

static int rows_in_their_room(void)
{
 int y;

 for (y = 0; y < buf.mxlines; y++) {
  STRING *l = &buf.bf[y];

  if (l->nrc >= l->room || l->s[l->room - 1] != '\0' || l->s[l->nrc] != '\0' ||
      e_buffer_wrap_cut(l->s, l->len, e_buffer_row_width(&buf)) != l->len ||
      l->nrc != l->len + (l->s[l->len] == WPE_WR))
   return(0);
 }
 return(1);
}

/* A column of row @y at the start of a character. */
static int column_in(int y)
{
 int x = below(buf.bf[y].len + 1);

 while (x > 0 && (buf.bf[y].s[x] & 0xC0) == 0x80)
  x--;
 return(x);
}

typedef struct {
 int kind, y, x, n;
 char run[64];
} RoomChange;

static void change_pick(RoomChange *c)
{
 static const char *piece[] = {"a", " ", "-", "\xc3\xa9", "\xe4\xb8\xad", "bc", "d ", "e"};
 int i, pieces = 1 + below(5);

 c->y = below(buf.mxlines);
 c->x = column_in(c->y);
 c->kind = below(buf.mxlines > 60 ? 6 : 10) >= 5 ? 0 : 1;
 if (below(8) == 0)
  c->kind = 2;
 c->run[0] = '\0';
 for (i = 0; i < pieces; i++)
  strcat(c->run, piece[below(8)]);
 c->n = (int) strlen(c->run);
 if (c->kind == 1) {
  c->n = 1 + below(6);
  if (c->x + c->n > buf.bf[c->y].len)
   c->n = buf.bf[c->y].len - c->x + (buf.bf[c->y].s[buf.bf[c->y].len] == WPE_WR);
  while (c->x + c->n < buf.bf[c->y].len && (buf.bf[c->y].s[c->x + c->n] & 0xC0) == 0x80)
   c->n++;
 }
}

/* Each row gets room for exactly what it holds, so a write that did not ask
   for more is past its memory. */
static void rows_tighten(void)
{
 int y;

 for (y = 0; y < buf.mxlines; y++) {
  STRING *l = &buf.bf[y];

  l->s = realloc(l->s, (size_t) l->nrc + 1);
  l->room = l->nrc + 1;
 }
}

/* Return: was the change refused? */
static int change_do(RoomChange *c)
{
 int got = 0;

 e_buffer_cursor_set(&buf, c->y, c->x);
 if (c->kind == 0)
  got = e_ins_nchar(&buf, &scr, (unsigned char *) c->run, c->x, c->y, c->n);
 else if (c->kind == 1 && c->n > 0)
  got = e_del_nchar(&buf, &scr, c->x, c->y, c->n);
 else if (c->kind == 2)
  return(e_car_ret_split(&buf, &scr) != E_BUFFER_OK);
 return(got == E_CHAR_REFUSED);
}

/* The text the change makes of @before, computed on plain bytes. */
static void change_model(const RoomChange *c, char *m)
{
 int i, off = c->x;
 size_t n;
 const char *put = c->kind == 0 ? c->run : c->kind == 2 ? "\n" : "";

 for (i = 0; i < c->y; i++)
  off += buf.bf[i].nrc;
 if (c->kind == 1) {
  memmove(m + off, m + off + c->n, strlen(m + off + c->n) + 1);
  return;
 }
 n = strlen(put);
 if (c->kind == 2 && c->x == buf.bf[c->y].len && buf.bf[c->y].s[c->x] != WPE_WR)
  n = 1;
 memmove(m + off + n, m + off, strlen(m + off) + 1);
 memcpy(m + off, put, n);
}

static void bad(const char *what, int i, int k, const RoomChange *c, const char *want, const char *got)
{
 if (fails++ < 8)
  printf("FAIL: %s: change %d fail %d kind %d at %d,%d n %d\n want %s\n got  %s\n", what, i, k, c->kind,
         c->y, c->x, c->n, want, got);
}

/* ---- whole texts: read, written, typed ---- */

#define TEXT_COUNT  200
#define TEXT_UNITS  300

typedef struct { BUFFER b; SCHIRM s; FENSTER w; } TextWin;

static TextWin *text_win(int cols)
{
 TextWin *t = calloc(1, sizeof(*t));

 t->w.ed = &cn;
 t->w.datnam = "t.txt";
 e_window_hold_text(&t->w, &t->b, &t->s);
 e_buffer_init(&t->b, &cn, &t->w, cols, E_BUFFER_HISTORY_FULL);
 t->s.brp = calloc(8, sizeof(int));
 return(t);
}

/* A random text of a few lines: ASCII, letters with accents, wide letters,
   letters with their marks and emoji, or (the last kind) all with bytes that
   are no UTF-8. */
static int text_make(char *t, int kind)
{
 static const char *units[] = {
  "a", "b", "c", " ", "-", ".",
  "\xc3\xa9", "\xc3\xb1", "\xce\xbb", " ", "o", "-",
  "\xe4\xb8\xad", "\xf0\x9f\x98\x80", "a", " ", "\xe6\x96\x87", "-",
  "e\xcc\x81", " \xcc\x81", "\xf0\x9f\x87\xaa\xf0\x9f\x87\xb8", "b", " ", "\xe2\x9d\xa4\xef\xb8\x8f",
  "\xc3", "\xff", "a", " ", "\x01", "\r" };
 int lines = 1 + below(4), i, k, n = 0, len;

 for (i = 0; i < lines; i++) {
  len = below(4) ? below(60) : below(TEXT_UNITS);
  for (k = 0; k < len; k++) {
   const char *u = units[6 * kind + below(6)];

   strcpy(t + n, u);
   n += (int) strlen(u);
  }
  if (i < lines - 1 || below(3))
   t[n++] = '\n';
 }
 t[n] = '\0';
 return(n);
}

/* The text the rows of @b hold, and behind it the length of every row. */
static void text_of(const BUFFER *b, char *text, char *rows)
{
 int y, n = 0, m = 0;

 for (y = 0; y < b->mxlines; y++) {
  memcpy(text + n, b->bf[y].s, (size_t) b->bf[y].len);
  n += b->bf[y].len;
  /* the last row's break is the reader's note, not text */
  if (b->bf[y].s[b->bf[y].len] == WPE_WR && y < b->mxlines - 1)
   text[n++] = '\n';
  if (b->bf[y].len > 0 || y < b->mxlines - 1)
   m += sprintf(rows + m, "%d,", b->bf[y].len);
 }
 text[n] = '\0';
 rows[m] = '\0';
}

/* The rows an ASCII text had when bytes were counted: each cut behind its
   last blank or dash in reach, else at the width. */
static void text_old_rows(const char *t, int cols, char *rows)
{
 int m = 0;

 while (*t) {
  int len = (int) strcspn(t, "\n"), at = 0;

  while (len - at > cols) {
   int cut = cols;

   while (cut > 0 && t[at + cut - 1] != ' ' && t[at + cut - 1] != '-')
    cut--;
   if (cut == 0)
    cut = cols;
   m += sprintf(rows + m, "%d,", cut);
   at += cut;
  }
  m += sprintf(rows + m, "%d,", len - at);
  t += len + (t[len] == '\n');
 }
 rows[m] = '\0';
}

/* Ends the unit, red, when a step the texts stand on did not work. */
static void text_need(int held, const char *what)
{
 if (held)
  return;
 printf("FAIL: the texts could not be played: %s\n", what);
 exit(1);
}

/* Types @t at the cursor, one character a key. */
static void text_type(TextWin *w, const char *t)
{
 int k, len;

 for (k = 0; t[k]; k += len) {
  len = 1;
  if (t[k] == '\n') {
   int y = w->b.b.y;

   text_need(e_car_ret_split(&w->b, &w->s) == E_BUFFER_OK, "Enter");
   if (y + 1 >= w->b.mxlines)
    e_buffer_insert_blank(&w->b, y + 1, E_BUFFER_STEP_NEW);
   e_buffer_cursor_set(&w->b, y + 1, 0);
   continue;
  }
  while ((t[k + len] & 0xC0) == 0x80)
   len++;
  e_buffer_key_begin(&w->b);
  e_buffer_step_begin(&w->b);
  e_ins_nchar(&w->b, &w->s, (unsigned char *) t + k, w->b.b.x, w->b.b.y, len);
  e_buffer_step_end(&w->b);
  e_buffer_key_settle(&w->b);
  e_buffer_key_end(&w->b);
 }
 /* a text that ends in a line break has no row behind it, typed or read */
 if (w->b.mxlines > 1 && w->b.bf[w->b.mxlines - 1].len == 0)
  e_buffer_delete_lines(&w->b, w->b.mxlines - 1, 1, E_BUFFER_STEP_COVERED);
}

/* Reads @t of @n bytes into @w and writes it out again. */
static void text_read_and_write(TextWin *w, const char *t, int n, char *out)
{
 WpeEolInfo info;
 POINT end;
 FILE *fp = tmpfile();
 long len;

 memset(&info, 0, sizeof(info));
 text_need(fp != NULL &&
           !e_eol_read_bytes_into((const unsigned char *) t, (size_t) n, &w->b, 0, 0, 0, &info, &end),
           "reading");
 if (w->b.mxlines > 1 && w->b.bf[w->b.mxlines - 1].s[0] == 0)
  e_buffer_delete_lines(&w->b, w->b.mxlines - 1, 1, E_BUFFER_STEP_COVERED);
 e_eol_buffer_adopt(&w->b, &cn, &info);
 text_need(!e_eol_write(fp, &w->b, 0, 0, w->b.mxlines - 1, E_BUFFER_ROW_END(&w->b), 1), "writing");
 len = ftell(fp);
 rewind(fp);
 text_need(len < ROOM_TEXT && fread(out, 1, (size_t) len, fp) == (size_t) len, "reading back");
 out[len] = '\0';
 fclose(fp);
}

/* What the user would see go wrong: a byte of a file lost, an ASCII file
   opened with other rows than before, or text typed that does not stand in
   the rows it has when the file is read. */
static void texts_read_typed_written(void)
{
 static char t[ROOM_TEXT], out[ROOM_TEXT], got[ROOM_TEXT], want[ROOM_TEXT];
 static char got_rows[ROOM_TEXT], want_rows[ROOM_TEXT];
 int i;

 for (i = 0; i < TEXT_COUNT && fails == 0; i++) {
  int kind = below(5), cols = below(3) == 0 ? 12 : below(2) ? 40 : 80, n = text_make(t, kind);
  TextWin *read, *typed;

  if (n == 0)
   continue;
  read = text_win(cols);
  text_read_and_write(read, t, n, out);
  if (strlen(out) != (size_t) n || memcmp(out, t, (size_t) n) != 0) {
   printf("FAIL: text %d, width %d: the bytes written are not the bytes read\n", i, cols);
   fails++;
  }
  text_of(&read->b, want, want_rows);
  if (kind == 0) {
   text_old_rows(t, cols, got_rows);
   if (strcmp(got_rows, want_rows) != 0) {
    printf("FAIL: text %d, width %d: ASCII rows %s, by bytes %s\n", i, cols, want_rows, got_rows);
    fails++;
   }
  }
  if (kind == 4)
   continue;
  typed = text_win(cols);
  text_type(typed, t);
  text_of(&typed->b, got, got_rows);
  if (strcmp(got, want) != 0) {
   printf("FAIL: text %d, width %d: the text typed is not the text read\n", i, cols);
   fails++;
  }
 }
 printf("test_rowroom: %d texts read, typed and written\n", i);
}

int main(void)
{
 static char before[ROOM_TEXT], model[ROOM_TEXT], now[ROOM_TEXT], plain[ROOM_TEXT], text[ROOM_TEXT];
 RoomChange c;
 int i, k, refused, refusals = 0;

 setlocale(LC_ALL, "C.UTF-8");
 state = ROOM_SEED;
 cn.numundo = ROOM_NUMUNDO;
 cn.tabn = 8;
 win.ed = &cn;
 win.datnam = "t.c";
 e_window_hold_text(&win, &buf, &scr);
 e_buffer_init(&buf, &cn, &win, ROOM_WIDTH, E_BUFFER_HISTORY_FULL);
 for (i = 0; i < ROOM_CHANGES && fails == 0; i++) {
  change_pick(&c);
  e_buffer_cursor_set(&buf, c.y, c.x);
  scr.brp = realloc(scr.brp, 8 * sizeof(int));
  if (below(4) == 0 && (c.y == 0 || buf.bf[c.y - 1].s[buf.bf[c.y - 1].len] == WPE_WR)) {
   scr.brp[0] = 1;
   scr.brp[1] = c.y;
  }
  for (k = 1; k <= ROOM_FAIL_MAX; k++) {
   rows_tighten();
   picture(before, 1);
   picture(model, 0);
   picture(text, 0);
   change_model(&c, model);
   e_buffer_test_fail_allocs(k);
   refused = change_do(&c);
   e_buffer_test_fail_allocs(0);
   picture(plain, 0);
   if (!rows_in_their_room())
    bad("a row out of its room", i, k, &c, before, plain);
   if (!refused) {
    if (strcmp(plain, model) != 0)
     bad("the text is not the plain array's", i, k, &c, model, plain);
    if (strcmp(model, text) != 0 && below(5) == 0) {
     e_buffer_undo(&buf, &scr);
     picture(plain, 0);
     if (strcmp(plain, text) != 0)
      bad("Undo does not give the text back", i, k, &c, text, plain);
    }
    break;
   }
   refusals++;
   picture(now, 1);
   if (strcmp(now, before) != 0) {
    bad("a refused change changed something", i, k, &c, before, now);
    break;
   }
  }
 }
 texts_read_typed_written();
 printf("test_rowroom: %d changes, %d refused, %d rows, %d failures\n", i, refusals, buf.mxlines, fails);
 return(fails ? 1 : 0);
}
