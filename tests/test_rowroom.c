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
 printf("test_rowroom: %d changes, %d refused, %d rows, %d failures\n", i, refusals, buf.mxlines, fails);
 return(fails ? 1 : 0);
}
