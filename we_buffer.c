/* we_buffer.c -- the one owner of the text a window shows.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Every change to the number of lines of a buffer is one splice: at line y,
   n_del lines go and n_ins lines come.  The splice keeps, for the window
   that owns the buffer and no other, its undo list, its dirty mark, its
   block marks, its breakpoint rows and its syntax state in step with the
   lines.  A buffer whose window has closed (b->f == NULL) keeps its lines
   alone.

   The file is pure by its imports: memory and string functions of the C
   library and the five seam functions of we_buffer.h, nothing else of the
   editor and the test seam owner (we_testseam.c, libc only), so the C test
   links it with that file alone. */

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include "we_buffer.h"
#include "we_rowread.h"    /* the one walk of a row: a unit and its cells */
#include "we_testseam.h"
#include "we_sanitize.h"

/* tests only: 0, or how many allocations from now the first refusal is */
static int buffer_fail_from = 0;

/* who keeps the place of a row outside this file, or NULL */
static WpeRowsMoved buffer_rows_told = NULL;

/** e_buffer_rows_moved_tell - See we_buffer.h. */
void e_buffer_rows_moved_tell(WpeRowsMoved told)
{
 buffer_rows_told = told;
}

/**
 * e_buffer_test_fail_allocs - From the @n-th allocation of the owner on,
 * every allocation fails (0: none fails).
 *
 * Only the C test calls it: it proves that a change refused for want of
 * memory at any point leaves the user's text, marks and undo exactly as
 * they were.
 */
void e_buffer_test_fail_allocs(int n)
{
 buffer_fail_from = n;
}

/* The test fault armed at startup and not yet fired, and from which
   allocation of its action on memory is refused. */
static int buffer_fault_armed = E_BUFFER_FAULT_NONE;
static int buffer_fault_n = 0;
/* How many entries of the armed point still run before it fires. */
static int buffer_fault_skip = 0;

/* The points of this owner are the first rows of the test seam table
   (we_testseam.h), in the order of E_BUFFER_FAULT_*, NONE excluded: the
   table's id is the point minus one.  The names a trace prints come from
   the table. */
#define BUFFER_FAULT_POINTS (E_BUFFER_FAULT_BEAUTIFY + 1)
#define BUFFER_FAULT_TIE(point, id) \
 _Static_assert((point) == (int)(id) + 1, "buffer fault point and test seam id differ")
BUFFER_FAULT_TIE(E_BUFFER_FAULT_BLOCK_MOVE, WPE_TEST_FAULT_BLOCK_MOVE);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_UNDO, WPE_TEST_FAULT_UNDO_ACTION);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_REDO, WPE_TEST_FAULT_REDO);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_BLOCK_COPY, WPE_TEST_FAULT_BLOCK_COPY);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_READ, WPE_TEST_FAULT_READ);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_INDENT, WPE_TEST_FAULT_INDENT);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_ENTER, WPE_TEST_FAULT_ENTER);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_SHIFT, WPE_TEST_FAULT_SHIFT);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_HELP_MARKS, WPE_TEST_FAULT_HELP_MARKS);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_CHANGE_ALL, WPE_TEST_FAULT_CHANGE_ALL);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_REPLACE, WPE_TEST_FAULT_REPLACE);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_COMMENT, WPE_TEST_FAULT_COMMENT);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_EOL, WPE_TEST_FAULT_LINE_BREAKS);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_CLIPBOARD, WPE_TEST_FAULT_CLIPBOARD);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_SETTLE, WPE_TEST_FAULT_SETTLE);
BUFFER_FAULT_TIE(E_BUFFER_FAULT_BEAUTIFY, WPE_TEST_FAULT_BEAUTIFY);

/**
 * buffer_fault_name - The name a trace line gives a fault point.
 * @point: E_BUFFER_FAULT_*, NONE excluded.
 *
 * Return: the test seam table's name for it, byte for byte.
 */
static const char *buffer_fault_name(int point)
{
 return wpe_test_fault_name((WpeTestFault)(point - 1));
}

/**
 * e_buffer_test_fault_arm_from_owner - Arm the point a test asked for.
 *
 * Called once at startup, after the test seam owner has read the
 * environment.  The point whose fault the test named is armed with its
 * count and its entry; without a test run (or for another fault) nothing is
 * armed.  A test of the running editor uses it to show that an action
 * refused for want of memory leaves the user's text as it was.
 */
void e_buffer_test_fault_arm_from_owner(void)
{
 int point;
 WpeTestFault id;

 for (point = E_BUFFER_FAULT_NONE + 1; point < BUFFER_FAULT_POINTS; point++)
 {
  id = (WpeTestFault)(point - 1);
  if (wpe_test_fault_count(id) != 0)
   e_buffer_test_fault_arm_at(point, wpe_test_fault_count(id), wpe_test_fault_entry(id));
 }
}

/**
 * e_buffer_test_fault_arm - Arm one fault point: the first action that
 * enters @point has every owner allocation from its @n-th on refused.
 *
 * Only the startup of a test run arms one, so a test can prove that an
 * action refused for want of memory leaves the user's text as it was.
 */
void e_buffer_test_fault_arm(int point, int n)
{
 e_buffer_test_fault_arm_at(point, n, 1);
}

/**
 * e_buffer_test_fault_arm_at - Arm one fault point for the @k-th action
 * that enters it: the @k - 1 before it run with all their memory.
 *
 * Lets a test show that a key is one action: armed for the second entry,
 * a key that enters its point once never meets the fault, and a key that
 * split its change into two actions has the second refused after the first
 * already changed the user's text, which the test then sees.
 */
void e_buffer_test_fault_arm_at(int point, int n, int k)
{
 if (point <= E_BUFFER_FAULT_NONE || point >= BUFFER_FAULT_POINTS || n < 1 || k < 1)
  return;
 buffer_fault_armed = point;
 buffer_fault_n = n;
 buffer_fault_skip = k - 1;
}

/**
 * e_buffer_test_fault_enter - An action that a test may starve of memory
 * begins.
 * @point: which one (E_BUFFER_FAULT_*).
 *
 * When the fault is armed for @point it fires now, once: memory is refused
 * from the armed allocation on, and the trace says so, so a test that named
 * the point wrongly cannot pass by accident.  An action entered again from
 * inside itself does not fire it a second time.
 * Return: E_BUFFER_FAULT_FIRED for the frame that fired it, else 0; the
 * caller hands it to e_buffer_test_fault_leave.
 */
int e_buffer_test_fault_enter(int point)
{
 if (point == E_BUFFER_FAULT_NONE || point != buffer_fault_armed)
  return(0);
 if (buffer_fault_skip > 0)
 {
  buffer_fault_skip--;
  wpe_buffer_trace("buffer fault %s passed, %d to go", buffer_fault_name(point),
                   buffer_fault_skip);
  return(0);
 }
 buffer_fail_from = buffer_fault_n;
 buffer_fault_armed = E_BUFFER_FAULT_NONE;
 wpe_buffer_trace("buffer fault %s armed n=%d", buffer_fault_name(point), buffer_fault_n);
 return(E_BUFFER_FAULT_FIRED);
}

/**
 * e_buffer_test_fault_leave - The action a fault was fired in ends: memory
 * is back.
 * @token: what e_buffer_test_fault_enter returned; only the frame that
 * fired the fault ends it.
 */
void e_buffer_test_fault_leave(int token)
{
 if (token == E_BUFFER_FAULT_FIRED)
  buffer_fail_from = 0;
}

static int buffer_alloc_refused(void)
{
 if (buffer_fail_from == 0)
  return(0);
 if (buffer_fail_from > 1)
 {
  buffer_fail_from--;
  return(0);
 }
 return(1);
}

static void *buffer_malloc(size_t n)
{
 if (buffer_alloc_refused())
  return(NULL);
 return(malloc(n ? n : 1));
}

static void *buffer_realloc(void *p, size_t n)
{
 if (buffer_alloc_refused())
  return(NULL);
 return(realloc(p, n ? n : 1));
}

/**
 * e_str_len - The number of bytes of a line before its end.
 * @s: a line as the buffer stores it.
 *
 * A line ends at its line break (WPE_WR) or at its terminating zero; every
 * column the user sees is counted with this.
 */
int e_str_len(const unsigned char *s)
{
 int i;

 for (i = 0; *(s+i) != '\0' && *(s+i) != WPE_WR; i++)
  ;
 return (i);
}

/* ---- the window the buffer belongs to ---- */

/* The buffer keeps a window's state in step: a file window, not a view and
   not a buffer whose window has closed. */
static int buffer_keeps_history(const BUFFER *b)
{
 return(b->f != NULL && b->history == E_BUFFER_HISTORY_FULL);
}

static int buffer_covered_now(BUFFER *b)
{
 return(b->covered > 0);
}

/**
 * e_buffer_covered - Would a change made now be left out of Undo?
 * @b: the buffer.
 *
 * The record of an operation is not taken while an outer record covers it
 * (a block operation, a character primitive), since replaying the outer one
 * recomputes the inner change.  Return: 1 when covered.
 */
int e_buffer_covered(BUFFER *b)
{
 return(buffer_covered_now(b));
}

/**
 * e_buffer_covered_by_change_only - Is the only cover over the buffer the
 * bracket of one text change?
 * @b: the buffer.
 *
 * The bracket keeps the rows it can touch, so a change inside it can still
 * be given back by Ctrl-U, however many rows a run of text takes.  Any other
 * cover leaves its records to its own replay.  Return: 1 when so.
 */
int e_buffer_covered_by_change_only(BUFFER *b)
{
 return(b->change_depth > 0 && b->covered == 1);
}

/* The clipboard (window 0) shown in front, in its viewer.  Behind other
   windows it is the editor's to fill: every Copy does. */
static int buffer_is_clipboard_in_front(BUFFER *b)
{
 ECNT *cn = b->f->ed;

 if (cn == NULL || cn->mxedt < 1)
  return(0);
 return(b->f == cn->f[0] && cn->f[cn->mxedt] == b->f);
}

/* A buffer the user's commands may not change: a file opened read-only, or
   the clipboard in its viewer.  The editor's own views (Help, Messages, the
   panes) are written by the editor, never by a command, and stay open to it. */
static int buffer_closed_to_user(BUFFER *b)
{
 if (b->shell || b->f == NULL || b->f->ins != WPE_INS_READONLY)
  return(0);
 if (b->history == E_BUFFER_HISTORY_FULL)
  return(1);
 return(buffer_is_clipboard_in_front(b));
}

/**
 * e_buffer_change_refused - Must a change of the user's to @b be refused?
 * @b: the buffer the change is about to touch.
 *
 * A file opened read-only and the clipboard viewer keep their text through
 * every command, a block command, a line command, a replacement or a
 * formatter alike: the one place every character primitive and every
 * recorded splice asks, so no command can get past it.  The status row
 * says why nothing happened.
 * Return: 1 when the change must not be made, 0 when it may.
 */
int e_buffer_change_refused(BUFFER *b)
{
 if (!buffer_closed_to_user(b))
  return(0);
 wpe_buffer_trace("buffer read-only refused");
 wpe_buffer_say_read_only(b);
 return(1);
}

static int *buffer_brp(const BUFFER *b)
{
#ifdef DEBUGGER
 if (buffer_keeps_history(b) && e_window_screen(b->f) != NULL)
  return(e_window_screen(b->f)->brp);
#endif
 return(NULL);
}

/* ---- lines ---- */

/* How much a byte buffer of the owner grows by at least, so a long line of
   a file being read is not copied once per byte. */
#define BUFFER_BYTES_STEP 128

/**
 * buffer_row_alloc - The memory of one empty row of a buffer @mx_x wide.
 * @bytes: the bytes of text the row will hold, 0 for an empty one; @out:
 * receives the row.
 *
 * A row has room of its own: Max. Columns bytes of text, or @bytes when that
 * is more, the line break after them and the terminating zero, all zero from
 * the start.  So a line exactly as long as Max. Columns is one row with its
 * line break, text put in whole is never clipped, and no byte past a row's
 * end is ever read as text.
 * Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
static int buffer_row_alloc(int mx_x, int bytes, STRING *out)
{
 int room = E_BUFFER_ROW_BYTES(bytes > mx_x ? bytes : mx_x);

 out->s = buffer_malloc((size_t)room);
 if (out->s == NULL)
  return(E_BUFFER_NOMEM);
 memset(out->s, 0, (size_t)room);
 out->room = room;
 out->len = 0;
 out->nrc = 0;
 out->reflows = 0;
 return(E_BUFFER_OK);
}

/**
 * e_buffer_line_new - Make one empty line the buffer can hold.
 * @b: the buffer (its width); @out: receives the line.
 *
 * Every line has room for the buffer's width and its line break, so typing
 * into it never outruns its memory.  Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
int e_buffer_line_new(BUFFER *b, STRING *out)
{
 return(buffer_row_alloc(b->mx.x, 0, out));
}

/**
 * e_buffer_bytes_reserve - Make room for @need bytes in a byte buffer the
 * owner's memory holds.
 * @bytes: the buffer (NULL for none yet); @cap: its room, updated.
 *
 * The file reader collects one line of the file here before the owner
 * wraps it into rows, so a test that starves the owner while a file is
 * read reaches this memory too.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the buffer as it was.
 */
int e_buffer_bytes_reserve(unsigned char **bytes, int *cap, int need)
{
 unsigned char *more;
 int room = *cap;

 if (need <= room)
  return(E_BUFFER_OK);
 while (room < need)
  room = room * 2 + BUFFER_BYTES_STEP;
 if ((more = buffer_realloc(*bytes, (size_t)room)) == NULL)
  return(E_BUFFER_NOMEM);
 *bytes = more;
 *cap = room;
 return(E_BUFFER_OK);
}

static void buffer_line_measure(STRING *l)
{
 l->len = e_str_len(l->s);
 l->nrc = (int)strlen((char *)l->s);
}

/**
 * e_buffer_lines_free - Free lines nobody adopted.
 * @lines: the array; @n: how many.
 */
void e_buffer_lines_free(STRING *lines, int n)
{
 int i;

 if (lines == NULL)
  return;
 for (i = 0; i < n; i++)
  free(lines[i].s);
 free(lines);
}

static int buffer_lines_equal(const STRING *a, const STRING *b)
{
 return(a->len == b->len && a->s[a->len] == b->s[b->len] &&
        memcmp(a->s, b->s, (size_t)a->len) == 0);
}

/* ---- the sum of rows: how a rows record knows its rows are still there ---- */

/* 64-bit FNV-1a: the offset basis and the prime. */
#define BUFFER_SUM_SEED  14695981039346656037ULL
#define BUFFER_SUM_PRIME 1099511628211ULL
#define BUFFER_SUM_INT_BYTES 4

static unsigned long long buffer_sum_byte(unsigned long long h, unsigned char c)
{
 return((h ^ c) * BUFFER_SUM_PRIME);
}

static unsigned long long buffer_sum_int(unsigned long long h, int v)
{
 int i;

 for (i = 0; i < BUFFER_SUM_INT_BYTES; i++)
  h = buffer_sum_byte(h, (unsigned char)(((unsigned) v) >> (8 * i)));
 return(h);
}

/* Mix one row in: its length, how it ends, its bytes. */
static unsigned long long buffer_sum_row(unsigned long long h, const STRING *l)
{
 int i;

 h = buffer_sum_int(h, l->len);
 h = buffer_sum_byte(h, l->s[l->len]);
 for (i = 0; i < l->len; i++)
  h = buffer_sum_byte(h, l->s[i]);
 return(h);
}

/* The sum of @n rows that lie one after the other in memory: their count,
   then each row's length, end and bytes.  A record's old rows and the
   buffer's rows are summed by this one function, so the two agree. */
static unsigned long long buffer_sum_rows(const STRING *rows, int n)
{
 unsigned long long h = buffer_sum_int(BUFFER_SUM_SEED, n);
 int i;

 for (i = 0; i < n; i++)
  h = buffer_sum_row(h, &rows[i]);
 return(h);
}

/* ---- the width of a row ---- */

/* Does the row width rule hold in @b?  It does in a file's buffer and in a
   shell; a view the editor writes (Messages, Help, the panes) keeps a
   compiler's long line as one row. */
static int buffer_rows_bounded(const BUFFER *b)
{
 return(b->shell || !b->view);
}

/**
 * buffer_row_fits - Does row @l keep the shape every row of @b has?
 *
 * At most Max. Columns bytes of text, ended by the line break or by the
 * zero (a row whose line goes on below), the zero right after the break,
 * all of it inside the row's own room, whose last byte is zero.  A row that
 * keeps it is saved with every byte.  Return: 1 when it fits.
 */
static int buffer_row_fits(const BUFFER *b, const STRING *l)
{
 int hard;

 if (l->s == NULL || l->len < 0 || l->len > E_BUFFER_ROW_TEXT_MAX(b))
  return(0);
 if (l->s[l->len] != WPE_WR && l->s[l->len] != '\0')
  return(0);
 hard = (l->s[l->len] == WPE_WR);
 if (l->nrc != l->len + hard || l->nrc >= l->room || l->s[l->nrc] != '\0')
  return(0);
 return(l->s[l->room - 1] == '\0');
}

/* Can every one of @n lines go into @b?  The first that cannot is traced,
   so a refused change names the row that was too wide.  @y: the row the
   first line would take.  Return: 1, or 0 for a refusal. */
static int buffer_lines_fit(const BUFFER *b, int y, const STRING *lines, int n)
{
 int i;

 if (!buffer_rows_bounded(b) || lines == NULL)
  return(1);
 for (i = 0; i < n; i++)
  if (!buffer_row_fits(b, &lines[i]))
  {
   wpe_buffer_trace("buffer row wider than the window y=%d len=%d nrc=%d width=%d",
                    y + i, lines[i].len, lines[i].nrc, b->mx.x);
   return(0);
  }
 return(1);
}

/**
 * e_buffer_rows_check - The first row of @b that does not keep the row
 * shape, or -1.
 *
 * The test dump writes it after every key, so a primitive that wrote a row
 * past Max. Columns in place, where no splice sees it, shows at once.  A
 * view is never checked.
 */
int e_buffer_rows_check(BUFFER *b)
{
 int y;

 if (!buffer_rows_bounded(b))
  return(-1);
 for (y = 0; y < b->mxlines; y++)
  if (!buffer_row_fits(b, &b->bf[y]))
   return(y);
 return(-1);
}

/* ---- the debugger's margin: brp[0] is the count, brp[1..] the rows ---- */

static int brp_has(const int *brp, int row)
{
 int i;

 for (i = 1; i <= brp[0]; i++)
  if (brp[i] == row)
   return(1);
 return(0);
}

static int brp_count_in(const int *brp, int lo, int hi)
{
 int i, n = 0;

 if (brp == NULL)
  return(0);
 for (i = 1; i <= brp[0]; i++)
  if (brp[i] >= lo && brp[i] < hi)
   n++;
 return(n);
}

/* ---- marks ---- */

/* The block, the find hit and the pending auto-indent, then the ten markers. */
#define BUFFER_MARKS_MAX (5 + E_MARKERS)
/* The place of the first marker in what buffer_marks() gives. */
#define BUFFER_MARK_FIRST_MARKER 5

/* The marks of a window, by their place in what buffer_marks() gives. */
#define BUFFER_MARK_BEGIN E_BUFFER_MARK_BEGIN
#define BUFFER_MARK_END   E_BUFFER_MARK_END
/* The pending auto-indent comes after the block and the find hit. */
#define BUFFER_MARK_AI    4
/* The block: its begin and its end. */
#define BUFFER_BLOCK_MARKS WPE_BLOCK_ENDS

/* The marks a splice keeps in step: the block, the last find and the ten
   markers, which follow their text as the block does.  A mark
   with a negative line is unset.  The debugger's current-line mark is not
   one: its end column means "to the end of the line" and the next stop
   sets it again. */
static int buffer_marks(BUFFER *b, POINT **m)
{
 SCHIRM *s;
 int n = 0, i;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return(0);
 m[n++] = &s->mark_begin;
 m[n++] = &s->mark_end;
 m[n++] = &s->fa;
 m[n++] = &s->fe;
 m[n++] = &s->ai;
 for (i = 0; i < E_MARKERS; i++)
  m[n++] = &s->pt[i];
 return(n);
}

/* ---- positions: one rule for where the cursor and the marks stand ---- */

/* What a position that is not set holds in its row and its column. */
#define BUFFER_POS_UNSET (-1)
/* The marker whose highlight Ctrl-K and Ctrl-O n set: the numbers there are. */
#define BUFFER_MARKER_COUNT E_MARKERS
/* What buffer_marker_place gives for a marker that is not set. */
#define BUFFER_NO_PLACE INT_MIN

static int buffer_marker_place(BUFFER *b, int span, const POINT *p);
static void buffer_span_point(BUFFER *b, int span, int offset, POINT *p);

/**
 * buffer_glyph_floor - The first byte of the place (a letter with the
 * accents typed after it, or a character of several bytes, or a byte that
 * is no character) that covers column @x of row @l: @x itself when a place
 * starts there or the row ends there.
 *
 * The rule is e_utf8_cluster_floor's (we_utf8.h), the one the search owner
 * uses for the places of a hit, so a mark and a hit agree: no cursor, block
 * end or hit stands between a letter and its accent.
 */
static int buffer_glyph_floor(const STRING *l, int x)
{
 return(e_utf8_glyph_floor((const unsigned char *)l->s, l->len, x));
}

/**
 * buffer_place_floor - The first byte of the place (see e_utf8_place_floor)
 * that covers column @x of row @l.
 *
 * A place is what the user sees and the keys step over; the ends of an Undo
 * record, of a splice and of a block a command works on are byte places
 * (buffer_glyph_floor), so a paste of an accent alone is taken back whole
 * and the letter before it is not taken with it.
 */
static int buffer_place_floor(const STRING *l, int x)
{
 return(e_utf8_place_floor((const unsigned char *)l->s, l->len, x));
}

/**
 * buffer_cursor_round - Bring the cursor of @b to the place it stands in:
 * to the place's end, so what was just typed, joined or pasted is behind it.
 *
 * What the user gets: typing "hello" before an accent that stood alone at
 * the row's start writes the letters in order, the accent staying with the
 * place the first letter made.
 */
static void buffer_cursor_round(BUFFER *b)
{
 const STRING *l;
 int start;

 if (b->mxlines == 0 || b->b.y < 0 || b->b.y >= b->mxlines)
  return;
 l = &b->bf[b->b.y];
 start = buffer_place_floor(l, b->b.x);
 if (start != b->b.x)
  b->b.x = e_utf8_place_end((const unsigned char *)l->s, start, l->len);
}

/**
 * e_buffer_pos_fits - Is @p a place of @b: a row of the text and a column
 * that is the first byte of a glyph or the end of the row?
 * @b: the buffer; @p: the position.
 *
 * Read only.  An empty text holds the place (0, 0) and no other, and no
 * row is read for it.  A mark that is not set (a negative row) is not a
 * place: the caller skips it.
 * Return: 1 or 0.
 */
int e_buffer_pos_fits(const BUFFER *b, const POINT *p)
{
 if (b->mxlines == 0)
  return(p->y == 0 && p->x == 0);
 if (p->y < 0 || p->y >= b->mxlines || p->x < 0 || p->x > b->bf[p->y].len)
  return(0);
 return(buffer_glyph_floor(&b->bf[p->y], p->x) == p->x);
}

/**
 * e_buffer_cursor_fits -Does the cursor of @b stand on a place of its text?
 *
 * The question the painter asks before it draws the cursor.
 * Return: 1 or 0.
 */
int e_buffer_cursor_fits(const BUFFER *b)
{
 return(e_buffer_pos_fits(b, &b->b));
}

/**
 * e_buffer_change_fits - May a change take @n bytes out of row @y at column
 * @x, or put bytes in there?  Every text primitive asks before it moves a
 * byte.
 * @b: the buffer; @y, @x: where the change starts; @n: the bytes it takes
 * out (0 for an insertion); @what: the change, for the trace.
 *
 * Both ends must be places: the start, and the byte after the last one taken
 * (the row's line break counts as one byte).  A change that starts or ends
 * between the bytes of a character would leave bytes that are no text, so it
 * is refused with the reason traced, and the text stays as it was.  Every
 * writer goes through the owner, so a user reaches the refusal only through
 * a match of a regular expression that covers part of a character.
 * Return: 1 when the change may go ahead, 0 when it is refused.
 */
int e_buffer_change_fits(const BUFFER *b, int y, int x, int n, const char *what)
{
 POINT at, to;
 int ok;

 at.y = y;
 at.x = x;
 ok = e_buffer_pos_fits(b, &at);
 if (ok && n > 0)
 {
  ok = b->mxlines > 0;
  to.y = y;
  to.x = x + n;
  /* the bytes taken out can run on to the rows the line goes on in */
  while (ok && to.y < b->mxlines - 1 && b->bf[to.y].s[b->bf[to.y].len] != WPE_WR && to.x > b->bf[to.y].len)
   to.x -= b->bf[to.y++].len;
  if (ok)
   ok = e_buffer_pos_fits(b, &to) ||
        (to.x == b->bf[y].len + 1 && b->bf[y].s[b->bf[y].len] == WPE_WR);
 }
 if (!ok)
  wpe_buffer_trace("buffer position inside a character y=%d x=%d n=%d what=%s",
                   y, x, n, what);
 return(ok);
}

/**
 * e_buffer_pos_set - The one write of a position: put @p at row @y, column
 * @x, brought to the nearest place of the text.
 * @b: the buffer; @p: the position to write; @y, @x: where it was asked to go.
 *
 * The row goes into the text, the column into its row, and a column that
 * falls between the bytes of one character goes back to the start of that
 * character, never forward: the user sees the character under the cursor,
 * and a block mark never takes in a character nobody marked.
 */
void e_buffer_pos_set(BUFFER *b, POINT *p, int y, int x)
{
 if (b->mxlines == 0)
 {
  p->y = 0;
  p->x = 0;
  return;
 }
 if (y >= b->mxlines)
  y = b->mxlines - 1;
 if (y < 0)
  y = 0;
 if (x < 0)
  x = 0;
 p->y = y;
 p->x = buffer_glyph_floor(&b->bf[y], x);
}

/* Is the byte one of the marks a help text carries inside its row (a button
   start, an end, a link), which take no column on the screen? */
static int buffer_is_help_mark(unsigned char c)
{
 return(c == HBG || c == HFB || c == HED || c == HHD || c == HFE || c == HBB ||
        c == HNF);
}

/* The columns a tab stop is apart in the window the buffer shows. */
static int buffer_tab_width(const BUFFER *b)
{
 if (b->f != NULL && b->f->ed != NULL && b->f->ed->tabn > 0)
  return(b->f->ed->tabn);
 if (b->cn != NULL && b->cn->tabn > 0)
  return(b->cn->tabn);
 return(E_BUFFER_TABN_DEFAULT);
}

/**
 * buffer_unit_cells - The cells the unit of row @y that starts at byte @i
 * takes on screen, and the unit itself in @u.
 * @col: the display column the unit starts at; @tabn: the columns a tab stop
 * is apart; @help: whether the window shows a help text.
 *
 * The marks a help file carries inside its rows (a button's start, a link,
 * an end) are bytes of the text the user never sees, so they take no cell:
 * the walker counts the two cells of their escape and this takes them back
 * off.
 * Return: the cells, 0 for a help mark.
 */
static int buffer_unit_cells(const BUFFER *b, int y, int i, int col, int tabn,
                             int help, WpeRowUnit *u)
{
 wpe_row_unit_at(b, y, i, col, tabn, u);
 if (help && buffer_is_help_mark(wpe_row_byte(b, y, i + u->bytes - 1)))
  return u->cells - WPE_SHOWN_CTRL_CELLS;
 return u->cells;
}

/**
 * e_buffer_pos_set_col - Put @p on row @y at the byte that stands under
 * display column @col.
 * @b: the buffer; @p: the position to write; @y: the row; @col: the column
 * as the screen counts it (tabs, control characters, wide characters).
 *
 * What Up, Down and a click do to find the byte under a column: a tab or a
 * wide character that covers @col puts the position on the character after
 * it, and the answer is a character's first byte by construction.  It is the
 * walk e_buffer_col_of reads back, so a click lands on the character the
 * user sees and the cursor goes to the column the click was in.
 */
void e_buffer_pos_set_col(BUFFER *b, POINT *p, int y, int col)
{
 WpeRowUnit u;
 int i, at, cells, tabn = buffer_tab_width(b);
 int help = (b->f != NULL && b->f->dtmd == DTMD_HELP);

 if (b->mxlines == 0)
 {
  p->y = 0;
  p->x = 0;
  return;
 }
 if (y >= b->mxlines)
  y = b->mxlines - 1;
 if (y < 0)
  y = 0;
 for (i = at = 0; at < col && i < wpe_row_len(b, y); i += u.bytes, at += cells)
  cells = buffer_unit_cells(b, y, i, at, tabn, help, &u);
 p->y = y;
 p->x = i;
}

/**
 * e_buffer_col_of - The display column of byte @x of row @y.
 * @b: the buffer; @y: the row; @x: a byte of it.
 *
 * What the cursor, a click and a drag of the scroll bar ask: the column the
 * character at that byte is drawn in, counting a tab up to its next stop, a
 * control as the two cells of its '^' and letter, a character as the cells
 * the walker of the row gives it, and no cell for the marks a help text
 * carries inside its rows.  It is e_buffer_pos_set_col read back, so the two
 * answers a user sees -- where the cursor stands and which column a click
 * means -- can never disagree.
 * Return: the column, 0 for a byte the row does not have.
 */
int e_buffer_col_of(const BUFFER *b, int y, int x)
{
 WpeRowUnit u;
 int i, at, cells, tabn = buffer_tab_width(b);
 int help = (b->f != NULL && b->f->dtmd == DTMD_HELP);

 if (!wpe_row_has(b, y) || x <= 0)
  return 0;
 for (i = at = 0; i < x && i < wpe_row_len(b, y); i += u.bytes, at += cells)
  cells = buffer_unit_cells(b, y, i, at, tabn, help, &u);
 return at;
}

/**
 * e_buffer_col_in_line - The column the first @off bytes of the line that
 * starts at row @y reach, counted as e_buffer_col_of counts a row but as if
 * the line stood on one, so a tab stop does not move with the window.
 */
int e_buffer_col_in_line(const BUFFER *b, int y, int off)
{
 WpeRowUnit u;
 int i, at = 0, cells = 0, tabn = buffer_tab_width(b);
 int help = (b->f != NULL && b->f->dtmd == DTMD_HELP);

 for (; off > 0 && wpe_row_has(b, y); y++)
 {
  for (i = 0; i < off && i < wpe_row_len(b, y); i += u.bytes, at += cells)
   cells = buffer_unit_cells(b, y, i, at, tabn, help, &u);
  off -= wpe_row_len(b, y);
  if (wpe_row_ends_line(b, y))
   break;
 }
 return(at);
}

/**
 * e_buffer_pos_from_offset - Put @p @off bytes into the line that starts at
 * row @y, its soft rows followed.
 *
 * Where a run's end or a mark lands after a line was wrapped again.
 */
void e_buffer_pos_from_offset(BUFFER *b, POINT *p, int y, int off)
{
 if (b->mxlines == 0)
 {
  e_buffer_pos_set(b, p, 0, 0);
  return;
 }
 if (y < 0)
  y = 0;
 while (y < b->mxlines - 1 && off > b->bf[y].len
        && b->bf[y].s[b->bf[y].len] != WPE_WR)
 {
  off -= b->bf[y].len;
  y++;
 }
 e_buffer_pos_set(b, p, y, off);
}

/**
 * e_buffer_pos_step - Move @p one place left (@dir < 0) or right (@dir > 0)
 * inside its row.
 *
 * What Left and Right do within a row: a letter with the accents typed after
 * it, a whole character, or one byte that is no character.  At the row's start or end the position stays: leaving
 * the row is the key's decision.
 */
void e_buffer_pos_step(BUFFER *b, POINT *p, int dir)
{
 const STRING *l;
 int x;

 e_buffer_pos_set(b, p, p->y, p->x);
 if (b->mxlines == 0)
  return;
 l = &b->bf[p->y];
 x = p->x;
 if (dir < 0 && x > 0)
  x = e_utf8_place_before(l->s, x, l->len);
 else if (dir > 0 && x < l->len)
  x = e_utf8_place_end(l->s, buffer_place_floor(l, x), l->len);
 p->x = x;
}

/**
 * e_buffer_line_of_row - The line of the file that row @row belongs to.
 * @b: the buffer; @row: a row, 0-based.
 *
 * What the user gets: a line longer than Max. Columns is several rows, and
 * the line number he reads in the frame, types in Go to Line and gets from a
 * compiler or a debugger counts the lines of the FILE, so a wrapped line
 * above a row does not move its number.  A row the text does not have is
 * read as the last one.
 * Return: the line, counted from 1.
 */
int e_buffer_line_of_row(const BUFFER *b, int row)
{
 int y, line = 1;

 if (row > b->mxlines - 1)
  row = b->mxlines - 1;
 for (y = 0; y < row; y++)
  if (wpe_row_ends_line(b, y))
   line++;
 return(line);
}

/**
 * e_buffer_row_of_line - The first row of line @line of the file.
 * @b: the buffer; @line: counted from 1, 0 or less is the first.
 *
 * The other direction of e_buffer_line_of_row: past the last line it is the
 * first row of the last line.
 * Return: the row, 0-based.
 */
int e_buffer_row_of_line(const BUFFER *b, int line)
{
 int y = 0, at = 1;

 if (line <= 1)
  return(0);
 while (at < line && y < b->mxlines - 1)
 {
  if (wpe_row_ends_line(b, y))
   at++;
  y++;
 }
 while (y > 0 && !wpe_row_ends_line(b, y - 1))
  y--;
 return(y);
}

/**
 * e_buffer_file_place - The place @p of the text as a line of the file and a
 * byte of that line.
 * @b: the text; @p: a row and a byte column; @lp: out.
 *
 * Whatever leaves the editor or outlives a change of the rows (a request to a
 * language server, a mark kept from its answer, the cursor over a command that
 * makes a line wrap) names its place this way, since where the editor wraps a
 * line is nobody else's business.  A place below the last row has the line
 * numbers after the last line.
 */
void e_buffer_file_place(const BUFFER *b, const POINT *p, WpeLinePlace *lp)
{
 int y, line = 0, byte = 0;

 for (y = 0; y < p->y && y < b->mxlines; y++)
 {
  if (wpe_row_ends_line(b, y))
  {
   line++;
   byte = 0;
  }
  else
   byte += wpe_row_len(b, y);
 }
 if (p->y > b->mxlines)
  line += p->y - b->mxlines;
 lp->line = line;
 lp->byte = (p->y >= b->mxlines) ? p->x : byte + p->x;
}

/**
 * e_buffer_row_place - The row and byte column the place @lp stands at in the
 * text as it is now: the other direction of e_buffer_file_place.
 * @b: the text; @lp: the place; @p: out.
 *
 * A byte at the end of a row that goes on in the row below is that row's
 * first one; a byte past the end of its line is the line's end.
 */
void e_buffer_row_place(const BUFFER *b, const WpeLinePlace *lp, POINT *p)
{
 int y = 0, line = 0, left = lp->byte, len;

 while (y < b->mxlines && line < lp->line)
 {
  if (wpe_row_ends_line(b, y))
   line++;
  y++;
 }
 if (y >= b->mxlines)
 {
  p->y = b->mxlines + (lp->line - line);
  p->x = lp->byte;
  return;
 }
 for (len = wpe_row_len(b, y); left >= len && !wpe_row_ends_line(b, y) && y < b->mxlines - 1;
      len = wpe_row_len(b, y))
 {
  left -= len;
  y++;
 }
 p->y = y;
 p->x = (left < len) ? left : len;
}

/**
 * e_buffer_line_table - The line of the file of every row of @b, made in one
 * walk of the rows.
 * @b: the text; @nrows: receives the number of rows.
 *
 * What the user gets: after an edit, many breakpoints in a long file are put
 * on their lines with one pass over the text, not one pass each.
 * Return: the table, row by row, which the caller frees; NULL when memory is
 * short.
 */
int *e_buffer_line_table(const BUFFER *b, int *nrows)
{
 int *table = MALLOC((size_t)(b->mxlines > 0 ? b->mxlines : 1) * sizeof(int));
 int y, line = 1;

 if (table == NULL)
  return(NULL);
 for (y = 0; y < b->mxlines; y++)
 {
  table[y] = line;
  if (wpe_row_ends_line(b, y))
   line++;
 }
 *nrows = b->mxlines;
 return(table);
}

/**
 * e_buffer_cursor_set - Put the cursor of @b at row @y, column @x.
 *
 * The cursor stands on a glyph of the text after any key, click or replay
 * that moves it; see e_buffer_pos_set.
 */
void e_buffer_cursor_set(BUFFER *b, int y, int x)
{
 e_buffer_pos_set(b, &b->b, y, x);
 buffer_cursor_round(b);
}

/**
 * e_buffer_cursor_set_col - Put the cursor of @b on row @y under display
 * column @col, as Up and Down land on the remembered column.
 */
void e_buffer_cursor_set_col(BUFFER *b, int y, int col)
{
 e_buffer_pos_set_col(b, &b->b, y, col);
 buffer_cursor_round(b);          /* a click or Up/Down inside an emoji sequence lands behind it */
}

/**
 * e_buffer_cursor_from_offset - Put the cursor @off bytes into the line that
 * starts at row @y, its soft rows followed: where a backward search goes on
 * after a replacement that wrapped the line again.
 */
void e_buffer_cursor_from_offset(BUFFER *b, int y, int off)
{
 e_buffer_pos_from_offset(b, &b->b, y, off);
 buffer_cursor_round(b);
}

/**
 * e_buffer_cursor_step - Move the cursor one glyph left (@dir < 0) or right
 * (@dir > 0) inside its row.
 */
void e_buffer_cursor_step(BUFFER *b, int dir)
{
 e_buffer_pos_step(b, &b->b, dir);
}

/* The position a name of E_BUFFER_MARK_* stands for in the window of @b, or
   NULL when the buffer has no window (a view nobody marks). */
static POINT *buffer_mark_at(BUFFER *b, int which)
{
 SCHIRM *s;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return(NULL);
 if (which == E_BUFFER_MARK_BEGIN)
  return(&s->mark_begin);
 if (which == E_BUFFER_MARK_END)
  return(&s->mark_end);
 if (which == E_BUFFER_MARK_FIND_A)
  return(&s->fa);
 if (which == E_BUFFER_MARK_FIND_E)
  return(&s->fe);
 if (which == E_BUFFER_MARK_ANCHOR)
  return(&s->ks);
 if (which == E_BUFFER_MARK_AUTO_INDENT)
  return(&s->ai);
 if (which >= E_BUFFER_MARKER_FIRST && which < E_BUFFER_MARKER_FIRST + BUFFER_MARKER_COUNT)
  return(&s->pt[which - E_BUFFER_MARKER_FIRST]);
 return(NULL);
}

/* A position that may stand outside the text, brought inside it and onto a
   glyph: its row into the text, its column from 0 to its row's end, back to
   the start of the character it falls in.  An unset mark (a negative row)
   stays unset.  What the splice, the replays and the shell's return do to
   every position they carry over text that may have changed. */
static void buffer_point_settle(BUFFER *b, POINT *p)
{
 if (p->y < 0)
  return;
 e_buffer_pos_set(b, p, p->y, p->x);
}

/* A mark past the end of row @p->y: just after a line break is the start
   of the next row, so a block that holds the break ends there; past the
   last row of the text, or past a row without a break, the row's end. */
static void buffer_mark_past_row_end(BUFFER *b, POINT *p)
{
 if (b->bf[p->y].s[b->bf[p->y].len] == WPE_WR && p->y < b->mxlines - 1)
 {
  p->y++;
  p->x = 0;
  return;
 }
 p->x = b->bf[p->y].len;
}

/* Pull one mark that is set back inside the text: a row past the end goes
   to the end of the last row, a column past its row as above.  A mark is
   never past its row's end, so the block commands read every block the
   same way.  It ends on a glyph, as every mark the owner writes does. */
static void buffer_mark_pull_inside(BUFFER *b, POINT *p)
{
 if (p->y < 0)
  return;
 if (b->mxlines == 0)
 {
  buffer_point_settle(b, p);
  return;
 }
 if (p->y >= b->mxlines)
 {
  p->y = b->mxlines - 1;
  p->x = b->bf[p->y].len;
 }
 if (p->x > b->bf[p->y].len)
  buffer_mark_past_row_end(b, p);
 if (p->x < 0)
  p->x = 0;
 buffer_point_settle(b, p);
}

/* Any write of a block end ends the "block started by Ctrl-K B" state and the
   "last line marked as a line" one (only e_buffer_block_open and
   e_buffer_block_line set them, after their own write), and makes a block that
   was only the mark of an Undo the user's own (only a replay sets that, at its
   end). */
static void buffer_block_close(BUFFER *b)
{
 if (b->f == NULL || e_window_screen(b->f) == NULL)
  return;
 e_window_screen(b->f)->block_open = 0;
 e_window_screen(b->f)->block_sign = 0;
 e_window_screen(b->f)->block_last_line = 0;
}

/**
 * e_buffer_block_open - Start a block at the cursor that stays open: an
 * empty block there which a move without Shift does not collapse, until
 * the next write of a block end (Ctrl-K K, a Shift move, a click, Hide).
 *
 * Ctrl-K B in Selection mode starts its block this way, so the user can
 * move to where it should end and mark it, as in Turbo Pascal.
 */
void e_buffer_block_open(BUFFER *b)
{
 e_buffer_block_between(b, E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
 if (b->f != NULL && e_window_screen(b->f) != NULL)
  e_window_screen(b->f)->block_open = 1;
}

/** e_buffer_block_is_open - Did Ctrl-K B start the block and nothing ended it? */
int e_buffer_block_is_open(BUFFER *b)
{
 return(b->f != NULL && e_window_screen(b->f) != NULL && e_window_screen(b->f)->block_open);
}

/**
 * e_buffer_mark_set - Put the mark @which (E_BUFFER_MARK_*) at row @y,
 * column @x; a negative row unsets it.
 *
 * A mark just past a hard row's break is the start of the next row, past
 * the last row or a soft row's end the row's end, and it stands on a glyph.
 */
void e_buffer_mark_set(BUFFER *b, int which, int y, int x)
{
 POINT *p = buffer_mark_at(b, which);

 if (p == NULL)
  return;
 if (which == E_BUFFER_MARK_BEGIN || which == E_BUFFER_MARK_END)
  buffer_block_close(b);
 p->y = y;
 p->x = x;
 if (y < 0)
 {
  p->y = BUFFER_POS_UNSET;
  p->x = BUFFER_POS_UNSET;
  return;
 }
 buffer_mark_pull_inside(b, p);
}

/**
 * e_buffer_mark_unset - The mark @which (E_BUFFER_MARK_*) is set nowhere.
 */
void e_buffer_mark_unset(BUFFER *b, int which)
{
 POINT *p = buffer_mark_at(b, which);

 if (p == NULL)
  return;
 p->y = BUFFER_POS_UNSET;
 p->x = BUFFER_POS_UNSET;
}

/**
 * e_buffer_mark_copy - Put the mark @which where @from is: a Shift key's
 * anchor is the cursor, the block's end is the cursor.
 *
 * @from may be the mark itself or another position of the window.
 */
void e_buffer_mark_copy(BUFFER *b, int which, const POINT *from)
{
 POINT at = *from;

 e_buffer_mark_set(b, which, at.y, at.x);
}

static int buffer_point_before(const POINT *a, const POINT *b);

/**
 * e_buffer_block_set - Mark the block from @begin to @end, begin first.
 *
 * Both ends are brought onto glyphs; given in the other order they are
 * swapped, so every block command reads one block.  The arguments may be
 * the window's own marks.
 */
void e_buffer_block_set(BUFFER *b, const POINT *begin, const POINT *end)
{
 POINT *mb = buffer_mark_at(b, E_BUFFER_MARK_BEGIN);
 POINT *me = buffer_mark_at(b, E_BUFFER_MARK_END);
 POINT first = *begin, last = *end;

 if (mb == NULL || me == NULL)
  return;
 e_buffer_mark_set(b, E_BUFFER_MARK_BEGIN, first.y, first.x);
 e_buffer_mark_set(b, E_BUFFER_MARK_END, last.y, last.x);
 if (mb->y >= 0 && me->y >= 0 && buffer_point_before(me, mb))
 {
  POINT swap = *mb;

  *mb = *me;
  *me = swap;
 }
}

/* Is the block only the mark an Undo put on the text it brought back? */
static int buffer_block_sign(const BUFFER *b)
{
 return(b->f != NULL && e_window_screen(b->f) != NULL && e_window_screen(b->f)->block_sign);
}

/* Did Ctrl-K L mark the last line, as far as the block's ends have not been written since? */
static int buffer_block_last_line(const BUFFER *b)
{
 return(b->f != NULL && e_window_screen(b->f) != NULL && e_window_screen(b->f)->block_last_line);
}

/* The block was taken along with its text: it stays what it was. */
static void buffer_block_kind_keep(BUFFER *b, int sign, int last_line)
{
 if (sign)
  e_window_screen(b->f)->block_sign = 1;
 if (last_line)
  e_window_screen(b->f)->block_last_line = 1;
}

/* What the block is besides its two ends: the mark of an Undo, the last line
   marked as a line, or 0. */
static int buffer_block_kind(BUFFER *b)
{
 if (buffer_block_sign(b))
  return(E_UNDO_BLOCK_SIGN);
 return(e_buffer_block_is_last_line(b) ? E_UNDO_BLOCK_LAST_LINE : 0);
}

/* The new record @rec notes the block, and what it was as the user's action
   began (buffer_block_kind). */
static void buffer_rec_block_note(BUFFER *b, Undo *rec)
{
 if (b->f == NULL || e_window_screen(b->f) == NULL)
  return;
 rec->a = e_window_screen(b->f)->mark_begin;
 rec->e = e_window_screen(b->f)->mark_end;
 rec->flags |= b->step_depth > 0 ? b->step_blk_kind : buffer_block_kind(b);
}

/**
 * e_buffer_mark_carry - Put a block end at row @y, column @x because the text
 * it stood on moved there: the command took the block along and marked none.
 *
 * As e_buffer_mark_set, but the block stays what it was: the user's own, the
 * mark of an Undo that ends when the cursor leaves it, or the last line of the
 * text marked as a line.
 */
void e_buffer_mark_carry(BUFFER *b, int which, int y, int x)
{
 int sign = buffer_block_sign(b), last_line = buffer_block_last_line(b);

 e_buffer_mark_set(b, which, y, x);
 buffer_block_kind_keep(b, sign, last_line);
}

/**
 * e_buffer_block_ends_to_cursor - The cursor went from @from, the start of a wrapped
 * row, to the end of the row above: an end of the block there goes along.
 *
 * It is the same place, so the block stays what it was: one Ctrl-K B left open, the
 * mark of an Undo, or the user's.
 */
void e_buffer_block_ends_to_cursor(BUFFER *b, const POINT *from)
{
 static const int ends[] = {E_BUFFER_MARK_BEGIN, E_BUFFER_MARK_END};
 POINT *p;
 int i;

 for (i = 0; i < WPE_BLOCK_ENDS; i++)
 {
  p = buffer_mark_at(b, ends[i]);
  if (p != NULL && p->y == from->y && p->x == from->x)
   *p = b->b;
 }
}

/**
 * e_buffer_block_carry - Put the block from @begin to @end because its lines
 * moved there (Move Line, Tab over the lines): e_buffer_block_set for a command
 * that took the block along, with the rule of e_buffer_mark_carry.
 */
void e_buffer_block_carry(BUFFER *b, const POINT *begin, const POINT *end)
{
 int sign = buffer_block_sign(b), last_line = buffer_block_last_line(b);

 e_buffer_block_set(b, begin, end);
 buffer_block_kind_keep(b, sign, last_line);
}

/**
 * e_buffer_block_all - Mark the whole text as the block: from the start of
 * the first row to the end of the last.
 */
void e_buffer_block_all(BUFFER *b)
{
 POINT first, last;

 if (b->mxlines == 0)
  return;
 first.y = first.x = 0;
 last.y = b->mxlines - 1;
 last.x = b->bf[last.y].len;
 e_buffer_block_set(b, &first, &last);
}

/**
 * e_buffer_block_line - Mark the line the cursor is on as the block, all the
 * rows it stands on, with its line break; on the last line, up to its end.
 */
void e_buffer_block_line(BUFFER *b)
{
 POINT first, last;

 if (b->mxlines == 0)
  return;
 first.y = wpe_line_first_row(b, b->b.y);
 first.x = 0;
 last.y = wpe_line_last_row(b, b->b.y);
 last.x = wpe_row_len(b, last.y);
 if (last.y < b->mxlines - 1)
 {
  last.y++;
  last.x = 0;
  e_buffer_block_set(b, &first, &last);
  return;
 }
 e_buffer_block_set(b, &first, &last);
 if (b->f != NULL && e_window_screen(b->f) != NULL)
  e_window_screen(b->f)->block_last_line = 1;
}

/**
 * e_buffer_block_is_last_line - Is the block the whole last line of the text, as
 * Ctrl-K L marked it?
 *
 * Its line break belongs to the block, though no row below shows it.  Letters
 * selected one by one up to the end of the text are letters: this says no.
 */
int e_buffer_block_is_last_line(BUFFER *b)
{
 const SCHIRM *s = b->f != NULL ? e_window_screen(b->f) : NULL;

 return(s != NULL && s->block_last_line && s->mark_begin.x == 0 &&
        !wpe_row_is_continuation(b, s->mark_begin.y) && s->mark_end.y == b->mxlines - 1 &&
        s->mark_end.x == wpe_row_len(b, s->mark_end.y));
}

/**
 * e_buffer_row_below_last - Put an empty row below the last line for the time
 * of one command, the last line ended by a line break: every line of the text
 * then has a line below it.  Part of the command's Undo step; the command takes
 * the row away again (e_buffer_row_below_last_drop).
 * Return: E_BUFFER_OK, or the refusal, with no row added.
 */
int e_buffer_row_below_last(BUFFER *b)
{
 int last = b->mxlines - 1, r = E_BUFFER_OK;

 if (!wpe_row_ends_line(b, last))
  r = e_buffer_split_line(b, last, wpe_row_len(b, last), E_BUFFER_STEP_NEW, E_BUFFER_HEAD_WR);
 if (r == E_BUFFER_OK && wpe_row_ends_line(b, b->mxlines - 1))
  r = e_buffer_insert_blank(b, b->mxlines, E_BUFFER_STEP_NEW);
 return(r);
}

/**
 * e_buffer_row_below_last_drop - Take the row of e_buffer_row_below_last away.
 * When memory does not allow it the row stays: it is empty and ends the text,
 * so the file is the same with it.
 */
void e_buffer_row_below_last_drop(BUFFER *b)
{
 if (b->mxlines > 1 && wpe_row_len(b, b->mxlines - 1) == 0)
  e_buffer_delete_lines(b, b->mxlines - 1, 1, E_BUFFER_STEP_NEW);
}

/* A position of the window of @b read by name: the cursor or one of its
   marks; NULL when the window has no such place. */
static const POINT *buffer_pos_named(BUFFER *b, int which)
{
 if (which == E_BUFFER_POS_CURSOR)
  return(&b->b);
 return(buffer_mark_at(b, which));
}

/**
 * e_buffer_mark_from - Put the mark @which where the position @from stands
 * (E_BUFFER_POS_CURSOR or another mark): a Shift key's anchor is the cursor.
 */
void e_buffer_mark_from(BUFFER *b, int which, int from)
{
 const POINT *p = buffer_pos_named(b, from);

 if (p != NULL)
  e_buffer_mark_copy(b, which, p);
}

/**
 * e_buffer_cursor_from - Put the cursor where the mark @from stands: Ctrl-K
 * Q B goes to the block's begin, a Shift click goes back to its anchor.
 */
void e_buffer_cursor_from(BUFFER *b, int from)
{
 const POINT *p = buffer_pos_named(b, from);

 if (p != NULL)
  e_buffer_cursor_set(b, p->y, p->x);
}

/**
 * e_buffer_block_between - Mark the block between two of the window's own
 * positions, whichever comes first: a Shift selection is the block between
 * its anchor and the cursor.
 */
void e_buffer_block_between(BUFFER *b, int from_a, int from_b)
{
 const POINT *a = buffer_pos_named(b, from_a);
 const POINT *z = buffer_pos_named(b, from_b);

 if (a != NULL && z != NULL)
  e_buffer_block_set(b, a, z);
}

/**
 * e_buffer_find_covers - Is column @x of row @y part of the found text, which
 * can start on one row and end on a later one?  No row is, once the hit's
 * row holds no row number.
 */
int e_buffer_find_covers(const SCHIRM *s, int y, int x)
{
 if (s->fa.y < 0 || y < s->fa.y || y > s->fe.y)
  return(0);
 return((y > s->fa.y || x >= s->fa.x) && (y < s->fe.y || x < s->fe.x));
}

/**
 * e_buffer_find_set - Mark the find hit from column @xa of row @y to column
 * @xe of row @y_end.
 *
 * The one place a position is brought outward: the hit starts at the start
 * of the place its first byte falls in and ends after the place its last
 * byte falls in, so a hit is shown whole and a search that goes on from its
 * end always moves on.
 */
void e_buffer_find_set(BUFFER *b, int y, int xa, int y_end, int xe)
{
 POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);
 POINT *fe = buffer_mark_at(b, E_BUFFER_MARK_FIND_E);
 int start, end;
 const STRING *l;

 if (fa == NULL || fe == NULL)
  return;
 e_buffer_pos_set(b, fa, y, xa);
 e_buffer_pos_set(b, fe, y_end, xe);
 if (b->mxlines == 0)
  return;
 l = &b->bf[fe->y];
 fa->x = buffer_place_floor(&b->bf[fa->y], fa->x);        /* the hit is shown whole: its places */
 fe->x = buffer_place_floor(l, fe->x);
 start = fe->x;
 end = (xe > l->len) ? l->len : xe;
 if (start < end)
  fe->x = e_utf8_place_end(l->s, start, l->len);
}

/* What the find mark's row holds besides a row: -1 is a hit shown once and
   to be erased by the next paint, -2 a hit already erased. */
#define BUFFER_FIND_ERASE_DUE   (-1)
#define BUFFER_FIND_ERASED      (-2)

/**
 * e_buffer_find_mark_erase_due - Has the last find hit been shown and is its
 * highlight to be erased by one more paint of the window?
 */
int e_buffer_find_mark_erase_due(BUFFER *b)
{
 const POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);

 return(fa != NULL && fa->y == BUFFER_FIND_ERASE_DUE);
}

/**
 * e_buffer_find_mark_erased - The paint that erased the hit's highlight is
 * done: the next one has nothing to erase.
 */
void e_buffer_find_mark_erased(BUFFER *b)
{
 POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);

 if (fa != NULL)
  fa->y = BUFFER_FIND_ERASED;
}

/**
 * e_buffer_find_mark_shown - A hit that is set was drawn: the next paint
 * erases it.  Nothing happens when no hit is set.
 */
void e_buffer_find_mark_shown(BUFFER *b)
{
 POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);

 if (fa != NULL && fa->y > BUFFER_FIND_ERASE_DUE)
  fa->y = BUFFER_FIND_ERASE_DUE;
}

/**
 * e_buffer_find_view_keep - Remember the cursor and the find hit of @b in
 * @v, to put them back when Change All is refused.
 */
void e_buffer_find_view_keep(BUFFER *b, WpeFindView *v)
{
 const POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);
 const POINT *fe = buffer_mark_at(b, E_BUFFER_MARK_FIND_E);

 v->cursor = b->b;
 v->fa.x = v->fa.y = BUFFER_POS_UNSET;
 v->fe.x = v->fe.y = BUFFER_POS_UNSET;
 if (fa != NULL)
  v->fa = *fa;
 if (fe != NULL)
  v->fe = *fe;
}

/**
 * e_buffer_find_view_back - Put the cursor and the find hit of @b back as
 * @v kept them: the text is as it was, so every place still fits.
 */
void e_buffer_find_view_back(BUFFER *b, const WpeFindView *v)
{
 POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);
 POINT *fe = buffer_mark_at(b, E_BUFFER_MARK_FIND_E);

 b->b = v->cursor;
 if (fa != NULL)
  *fa = v->fa;
 if (fe != NULL)
  *fe = v->fe;
}

/**
 * e_buffer_find_mark_restore - Put the find hit's row back to @row after a
 * paint of the cursor took it for its one-shot flag, so a hit that was found
 * stays shown until the next one.
 */
void e_buffer_find_mark_restore(BUFFER *b, int row)
{
 POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);

 if (fa != NULL)
  fa->y = row;
}

/**
 * buffer_marker_highlight - The find mark covers the glyph under the cursor:
 * what Ctrl-K n and Ctrl-O n show where the marker is.
 */
static void buffer_marker_highlight(BUFFER *b)
{
 POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);
 POINT *fe = buffer_mark_at(b, E_BUFFER_MARK_FIND_E);

 if (fa == NULL || fe == NULL)
  return;
 e_buffer_pos_set(b, fa, b->b.y, b->b.x);
 *fe = *fa;
 e_buffer_pos_step(b, fe, 1);
}

/**
 * e_buffer_markers_at - Which markers stand at (@y, @x): bit n for marker n.
 *
 * At the end of a text with no line break a marker stands on no character,
 * so nothing carries it: the change that puts text in there asks.
 */
unsigned e_buffer_markers_at(BUFFER *b, int y, int x)
{
 SCHIRM *s;
 POINT at;
 unsigned which = 0;
 int n;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return(0);
 at.y = y;
 at.x = x;
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  if (s->pt[n].y >= 0 && buffer_marker_place(b, y, &s->pt[n]) == buffer_marker_place(b, y, &at))
   which |= 1u << n;
 return(which);
}

/**
 * e_buffer_markers_between - Which markers stand from (@y0, @x0) up to,
 * not including, (@y1, @x1): bit n for marker n.
 *
 * A replaced selection asks before it takes its text out, so the markers on
 * the text it replaces stay at its first byte when the new text goes in.
 */
unsigned e_buffer_markers_between(BUFFER *b, int y0, int x0, int y1, int x1)
{
 SCHIRM *s;
 POINT end;
 unsigned which = 0;
 int n, place, end_place;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return(0);
 end.y = y1;
 end.x = x1;
 end_place = buffer_marker_place(b, y0, &end);
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
 {
  place = buffer_marker_place(b, y0, &s->pt[n]);     /* bytes, so a soft row's end is its next row's start */
  if (place != BUFFER_NO_PLACE && place >= x0 && place < end_place)
   which |= 1u << n;
 }
 return(which);
}

/**
 * e_buffer_markers_put_at - Put the markers of @which (bit n for marker n)
 * back on the byte @x bytes after the start of row @y, where typed text had
 * pushed them on; the rows may have wrapped since, the byte is the same.
 */
void e_buffer_markers_put_at(BUFFER *b, unsigned which, int y, int x)
{
 SCHIRM *s;
 int n;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  if (which & (1u << n))
   buffer_span_point(b, y, x, &s->pt[n]);     /* @x bytes from row @y: the rows may have wrapped */
}

/* Marker @n is the user's own now, set on purpose: no record of @list brings it
   back to where a step took it from. */
static void buffer_markers_notes_drop(Undo *list, int n)
{
 Undo *rec;
 int i, kept;

 for (rec = list; rec != NULL; rec = rec->next)
 {
  for (i = 0, kept = 0; i < rec->nmk; i++)
  {
   if (rec->mk_n[i] == n)
    continue;
   rec->mk_n[kept] = rec->mk_n[i];
   rec->mk_off[kept] = rec->mk_off[i];
   rec->mk_to[kept++] = rec->mk_to[i];
  }
  rec->nmk = kept;
  if (rec->mk_view != NULL)         /* set again at the very place a step left it, it is the user's all the same */
   rec->mk_view->before[n].y = rec->mk_view->after[n].y = BUFFER_POS_UNSET;
 }
}

/**
 * e_buffer_marker_set - Ctrl-K @n: marker @n is where the cursor is, and its
 * highlight is the glyph under the cursor.
 */
void e_buffer_marker_set(BUFFER *b, int n)
{
 SCHIRM *s;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL || n < 0 || n >= BUFFER_MARKER_COUNT)
  return;
 e_buffer_pos_set(b, &s->pt[n], b->b.y, b->b.x);
 buffer_markers_notes_drop(b->ud, n);
 buffer_markers_notes_drop(b->rd, n);
 buffer_marker_highlight(b);
}

/**
 * e_buffer_marker_goto - Ctrl-O @n: the cursor goes to marker @n, on the
 * glyph that stands there now, and the highlight shows it.
 *
 * A marker follows its text: it moves with the character it stands on when
 * lines come in or go above it, a line splits or joins, or text goes in
 * before it in its row.  A marker whose text was deleted stands where the
 * text was.
 */
void e_buffer_marker_goto(BUFFER *b, int n)
{
 SCHIRM *s;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL || n < 0 || n >= BUFFER_MARKER_COUNT)
  return;
 e_buffer_cursor_set(b, s->pt[n].y, s->pt[n].x);
 buffer_marker_highlight(b);
}

/**
 * e_buffer_marker_unset - Marker @n is set nowhere: a new window has none.
 */
void e_buffer_marker_unset(BUFFER *b, int n)
{
 SCHIRM *s;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL || n < 0 || n >= BUFFER_MARKER_COUNT)
  return;
 s->pt[n].y = BUFFER_POS_UNSET;
 s->pt[n].x = BUFFER_POS_UNSET;
}

/**
 * e_buffer_record_at - A record's own place: where Ctrl-U puts the cursor.
 *
 * The record is not a position of the text it was made on, so nothing is
 * snapped: it is brought onto a glyph of the text it is played over, when
 * it is played (the replay's own cursor_set).
 */
void e_buffer_record_at(Undo *rec, int y, int x)
{
 rec->b.y = y;
 rec->b.x = x;
}

/**
 * e_buffer_view_keep - Remember the cursor and the block of @b in @v, to put
 * them back when a block replay is refused.
 */
void e_buffer_view_keep(BUFFER *b, WpeReplayView *v)
{
 POINT *mb = buffer_mark_at(b, E_BUFFER_MARK_BEGIN);
 POINT *me = buffer_mark_at(b, E_BUFFER_MARK_END);

 v->cursor = b->b;
 v->mark_begin.x = v->mark_begin.y = BUFFER_POS_UNSET;
 v->mark_end.x = v->mark_end.y = BUFFER_POS_UNSET;
 if (mb != NULL)
  v->mark_begin = *mb;
 if (me != NULL)
  v->mark_end = *me;
}

/**
 * e_buffer_view_back - Put the cursor and the block of @b back as @v kept
 * them, for a block replay that was refused and changed nothing.
 *
 * The text is as it was when the view was kept, so every place still fits
 * and nothing is snapped.
 */
void e_buffer_view_back(BUFFER *b, const WpeReplayView *v)
{
 POINT *mb = buffer_mark_at(b, E_BUFFER_MARK_BEGIN);
 POINT *me = buffer_mark_at(b, E_BUFFER_MARK_END);

 b->b = v->cursor;
 if (mb != NULL)
  *mb = v->mark_begin;
 if (me != NULL)
  *me = v->mark_end;
}

/**
 * e_buffer_block_lend - Give @b the block of @from, as it stands in @from's
 * own text, for a block operation that reads the marks of its destination
 * window while it takes lines out of @from.
 *
 * These are places of @from, not of @b, so nothing is snapped against @b's
 * text; the caller puts the block back (e_buffer_view_back) or the operation
 * sets the marks again.
 */
void e_buffer_block_lend(BUFFER *b, const BUFFER *from)
{
 POINT *mb = buffer_mark_at(b, E_BUFFER_MARK_BEGIN);
 POINT *me = buffer_mark_at(b, E_BUFFER_MARK_END);
 const SCHIRM *sf = e_window_screen(from->f);

 if (mb == NULL || me == NULL || sf == NULL)
  return;
 *mb = sf->mark_begin;
 *me = sf->mark_end;
}

/* The positions that move with the text of their row, and are set again
   when it changes: the block's marks, the find hit and the anchor.  Replace
   reads the column its hit started at before the replacement goes in, so the
   hit moving with the text does not change what it searches next. */
static const int BUFFER_FOLLOW_MARKS[] = { E_BUFFER_MARK_BEGIN, E_BUFFER_MARK_END,
                                           E_BUFFER_MARK_FIND_A, E_BUFFER_MARK_FIND_E,
                                           E_BUFFER_MARK_ANCHOR };
#define BUFFER_FOLLOW_COUNT (sizeof BUFFER_FOLLOW_MARKS / sizeof BUFFER_FOLLOW_MARKS[0])

/* Every position of the window that stands on row @y, set again through the
   one write: the cursor, the block, the find hit, the anchor and the
   markers.  The markers are also set again once before the next key
   (e_buffer_markers_settle), for the rows a key's steps did not name. */
static void buffer_row_points_set(BUFFER *b, int y)
{
 POINT *p;
 SCHIRM *s;
 size_t i;
 int n;

 if (b->b.y == y)
 {
  e_buffer_pos_set(b, &b->b, b->b.y, b->b.x);
  buffer_cursor_round(b);
 }
 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (i = 0; i < BUFFER_FOLLOW_COUNT; i++)
 {
  p = buffer_mark_at(b, BUFFER_FOLLOW_MARKS[i]);
  if (p != NULL && p->y == y)
   e_buffer_pos_set(b, p, p->y, p->x);
 }
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  if (s->pt[n].y == y)
   e_buffer_pos_set(b, &s->pt[n], s->pt[n].y, s->pt[n].x);
}

/**
 * e_buffer_markers_settle - Every marker that is set goes onto a place of
 * the text as it is now.
 *
 * A marker keeps its place when the text around it changes, so after an
 * edit it may name a row that is gone, a column past the end of its row or
 * a column inside a character.  Settling them once, before the next key, puts
 * each on the row's last place or back to the start of its character, the
 * same wherever in the key the text changed.
 */
void e_buffer_markers_settle(BUFFER *b)
{
 SCHIRM *s;
 int n;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  if (s->pt[n].y >= 0)
   e_buffer_pos_set(b, &s->pt[n], s->pt[n].y, s->pt[n].x);
}

/* Is a find hit marked in the window of @b?  Its start's row is negative
   when none is (the painter also keeps a repaint flag there). */
static int buffer_find_mark_shown(BUFFER *b)
{
 const POINT *fa = buffer_mark_at(b, E_BUFFER_MARK_FIND_A);

 return(fa != NULL && fa->y >= 0);
}

/**
 * e_buffer_first_misplaced - Which position of the window of @b is not a
 * place of its text: 0 the cursor, 1 the block's begin, 2 its end, 3 the
 * find mark's start, 4 its end, 5 the anchor, 6 the pending auto-indent's end.
 *
 * What the test dump writes as pos=, so a test sees a position that no key
 * should have left off a glyph.  A mark that is not set is skipped, and so
 * is the find mark's end while its start is not set: no hit is shown then,
 * and the end is only what the last hit left behind.
 * Return: the first such position's number, or -1 when every one is a place.
 */
int e_buffer_first_misplaced(BUFFER *b)
{
 static const int ORDER[] = { E_BUFFER_MARK_BEGIN, E_BUFFER_MARK_END,
                              E_BUFFER_MARK_FIND_A, E_BUFFER_MARK_FIND_E,
                              E_BUFFER_MARK_ANCHOR, E_BUFFER_MARK_AUTO_INDENT };
 const POINT *p;
 size_t i;

 if (!e_buffer_cursor_fits(b))
  return(0);
 for (i = 0; i < sizeof ORDER / sizeof ORDER[0]; i++)
 {
  if (ORDER[i] == E_BUFFER_MARK_FIND_E && !buffer_find_mark_shown(b))
   continue;
  p = buffer_mark_at(b, ORDER[i]);
  if (p != NULL && p->y >= 0 && !e_buffer_pos_fits(b, p))
   return((int) i + 1);
 }
 return(-1);
}

/**
 * e_buffer_row_positions_snap - Every position on row @y goes back onto a
 * glyph of the row as it is now.
 *
 * After bytes of a row changed, a deletion or a join can fuse a lone lead
 * byte with the stray continuation bytes next to it into one character; a
 * position that was between two glyphs is then inside it, and goes back to
 * its start.
 */
void e_buffer_row_positions_snap(BUFFER *b, int y)
{
 buffer_row_points_set(b, y);
}

/* The positions that move with the text of their row, of the window of @b
   (BUFFER_FOLLOW_MARKS). */
static int buffer_follow_points(BUFFER *b, POINT **p)
{
 size_t i;
 int n = 0;

 for (i = 0; i < BUFFER_FOLLOW_COUNT; i++)
  if ((p[n] = buffer_mark_at(b, BUFFER_FOLLOW_MARKS[i])) != NULL)
   n++;
 for (i = 0; i < BUFFER_MARKER_COUNT; i++)
  if ((p[n] = buffer_mark_at(b, E_BUFFER_MARKER_FIRST + (int) i)) != NULL)
   n++;
 return(n);
}

/**
 * buffer_ai_mark_forget_row - A change other than the auto-indent's own
 * landed in row @y: if the pending auto-indent stands on it, it is gone.
 *
 * The indent is only ever taken off a line nothing has been typed on, so
 * the first byte put into, taken out of, cut from or joined onto its row
 * ends the claim, wherever in the row it falls.
 */
static void buffer_ai_mark_forget_row(BUFFER *b, int y)
{
 POINT *ai = buffer_mark_at(b, E_BUFFER_MARK_AUTO_INDENT);

 if (ai != NULL && ai->y == y)
 {
  ai->y = BUFFER_POS_UNSET;
  ai->x = BUFFER_POS_UNSET;
 }
}

/**
 * e_buffer_text_removed - @n bytes were taken out of row @y at column @x
 * (the bytes are already gone): the marks and the anchor behind the cut move
 * left with their text, those inside it go to its start.
 */
void e_buffer_text_removed(BUFFER *b, int y, int x, int n)
{
 POINT *p[BUFFER_MARKS_MAX];
 int i, k = buffer_follow_points(b, p);

 for (i = 0; i < k; i++)
  if (p[i]->y == y && p[i]->x > x)
   p[i]->x = (p[i]->x - n > x) ? p[i]->x - n : x;
 buffer_ai_mark_forget_row(b, y);
 buffer_row_points_set(b, y);
}

/**
 * e_buffer_text_inserted - @n bytes were put into row @y at column @x (the
 * bytes are already in): the marks and the anchor at or behind that place
 * move right with their text.
 */
void e_buffer_text_inserted(BUFFER *b, int y, int x, int n)
{
 POINT *p[BUFFER_MARKS_MAX];
 int i, k = buffer_follow_points(b, p);

 for (i = 0; i < k; i++)
  if (p[i]->y == y && p[i]->x >= x)
   p[i]->x += n;
 buffer_ai_mark_forget_row(b, y);
 buffer_row_points_set(b, y);
}

/**
 * e_buffer_row_cut - Row @y was cut at column @c and its tail went to the
 * row below: the marks and the anchor on the tail go with it.
 */
void e_buffer_row_cut(BUFFER *b, int y, int c)
{
 POINT *p[BUFFER_MARKS_MAX];
 int i, k = buffer_follow_points(b, p);

 for (i = 0; i < k; i++)
  if (p[i]->y == y && p[i]->x >= c)
  {
   p[i]->y++;
   p[i]->x -= c;
  }
 buffer_ai_mark_forget_row(b, y);
 buffer_row_points_set(b, y);
 buffer_row_points_set(b, y + 1);
}

/**
 * e_buffer_row_head_joined - The first @n bytes of row @y + 1 were copied
 * onto row @y at column @at: the marks and the anchor in those bytes go up
 * with them.
 *
 * Only the move is done here.  The caller measures row @y (e_row_remeasure)
 * BEFORE the row below is taken out: the splice that takes it out settles
 * every mark against the stored row lengths, and a mark carried up to
 * row @y would be pulled back to the old length of that row.  Once the
 * splice is done the caller sets the positions on row @y again
 * (e_buffer_row_positions_snap).
 */
void e_buffer_row_head_joined(BUFFER *b, int y, int at, int n)
{
 POINT *p[BUFFER_MARKS_MAX];
 int i, k = buffer_follow_points(b, p);

 for (i = 0; i < k; i++)
  if (p[i]->y == y + 1 && p[i]->x <= n)
  {
   p[i]->y--;
   p[i]->x += at;
  }
 buffer_ai_mark_forget_row(b, y);
 buffer_ai_mark_forget_row(b, y + 1);
#ifdef DEBUGGER
 {
  SCHIRM *s;

  if (b->f != NULL && (s = e_window_screen(b->f)) != NULL && s->da.y == y + 1)
   s->da.y = y;                 /* the stop's line went up with its bytes */
 }
#endif
}

/* Move one mark for a splice at y of n_del lines over n_ins, of which the
   first `changed` are the same rows changed in place. */
static void buffer_mark_move(BUFFER *b, POINT *p, int y, int n_del, int n_ins,
                             int changed)
{
 if (p->y < y)
  return;
 if (p->y < y + changed)
  return;
 if (p->y < y + n_del)
 {
  if (y + n_ins < b->mxlines)
  {
   p->y = y + n_ins;
   p->x = 0;
  }
  else
  {
   p->y = b->mxlines - 1;
   p->x = b->bf[p->y].len;
  }
  return;
 }
 p->y += n_ins - n_del;
}

static void buffer_marks_move(BUFFER *b, int y, int n_del, int n_ins, int changed)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, n = buffer_marks(b, m);

 for (i = 0; i < n; i++)
 {
  if (m[i]->y < 0)
   continue;
  if (i == BUFFER_MARK_AI && m[i]->y >= y && m[i]->y < y + n_del)
  {
   m[i]->y = BUFFER_POS_UNSET;       /* its row was rewritten or went */
   m[i]->x = BUFFER_POS_UNSET;
   continue;
  }
  buffer_mark_move(b, m[i], y, n_del, n_ins, changed);
  buffer_point_settle(b, m[i]);
 }
 buffer_point_settle(b, &b->b);
 buffer_cursor_round(b);
 for (i = 0; i < changed && y + i < b->mxlines; i++)
  buffer_row_points_set(b, y + i);
}

/**
 * buffer_block_get - The window's block, begin and end, into @blk.
 *
 * Used to remember the block a user's action started from, so its Undo can
 * give it back.  Return: 1, or 0 for a buffer without a window (@blk is
 * then left unset).
 */
static int buffer_block_get(BUFFER *b, POINT *blk)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i;

 for (i = 0; i < BUFFER_BLOCK_MARKS; i++)
 {
  blk[i].x = -1;
  blk[i].y = -1;
 }
 if (buffer_marks(b, m) < BUFFER_BLOCK_MARKS)
  return(0);
 blk[0] = *m[BUFFER_MARK_BEGIN];
 blk[1] = *m[BUFFER_MARK_END];
 return(1);
}

/**
 * buffer_block_set - Mark @blk as the window's block, pulled inside the
 * text: where a Ctrl-U or Ctrl-R of a step of several pieces leaves it.
 */
static void buffer_block_set(BUFFER *b, const POINT *blk)
{
 POINT *m[BUFFER_MARKS_MAX];

 if (buffer_marks(b, m) < BUFFER_BLOCK_MARKS)
  return;
 *m[BUFFER_MARK_BEGIN] = blk[0];
 *m[BUFFER_MARK_END] = blk[1];
 buffer_mark_pull_inside(b, m[BUFFER_MARK_BEGIN]);
 buffer_mark_pull_inside(b, m[BUFFER_MARK_END]);
}

/**
 * buffer_step_block_keep - Keep on @rec, the newest record of a step of
 * several pieces just closed, the block before the step began and the
 * block it left.
 *
 * So the Undo of an Enter with auto-indent, a Ctrl-K I or a Change All
 * gives the user back the block they had, and its Redo the block the
 * action left, whatever they marked in between.  A step that has named the
 * text it took out (e_buffer_deleted_mark) keeps that.
 */
static void buffer_step_block_keep(BUFFER *b, Undo *rec)
{
 if (rec->flags & E_UNDO_BLOCK_AS_STEP)
  return;
 if (!buffer_block_get(b, rec->blk_after))
  return;
 rec->blk_before[0] = b->step_blk[0];
 rec->blk_before[1] = b->step_blk[1];
 rec->flags |= E_UNDO_STEP_BLOCK;
}

/**
 * buffer_step_block_pass - The step a replay pushed onto the other list
 * (newest record @to) is the same action as the one it replayed (newest
 * record @from): it keeps the same block before and after, so Ctrl-U and
 * Ctrl-R in turn keep giving the same blocks.
 */
static void buffer_step_block_pass(const Undo *from, Undo *to)
{
 int i;

 if (to == NULL || !(from->flags & E_UNDO_STEP_BLOCK))
  return;
 for (i = 0; i < BUFFER_BLOCK_MARKS; i++)
 {
  to->blk_before[i] = from->blk_before[i];
  to->blk_after[i] = from->blk_after[i];
 }
 to->flags |= E_UNDO_STEP_BLOCK | (from->flags & E_UNDO_BLOCK_AS_STEP);
}

/**
 * buffer_replay_block_pass - The record a replay of the one record @from
 * pushed onto the other list (@to) keeps the block @from found as the block
 * its own replay gives back.
 *
 * A commit reads a record's block from the window, which during a replay is
 * the block the user had at the key, not the one the change it replays left.
 * Without this pass a Redo of a change of whole rows alone, which has no text
 * to mark, would give that block back instead of the block the action left.
 */
static void buffer_replay_block_pass(const Undo *from, Undo *to)
{
 if (to == NULL || !(from->flags & E_UNDO_BLOCK_KEPT))
  return;
 to->a = from->blk_left[0];
 to->e = from->blk_left[1];
}

/* ---- syntax state ---- */

static void buffer_syntax_note(BUFFER *b, int lo, int hi)
{
 if (b->syn_lo < 0 || lo < b->syn_lo)
  b->syn_lo = lo;
 if (hi > b->syn_hi)
  b->syn_hi = hi;
}

/* At cover and step depth 0: one recompute from the lowest line touched. */
static void buffer_syntax_flush(BUFFER *b)
{
 if (b->covered > 0 || b->step_depth > 0 || b->syn_lo < 0)
  return;
 if (b->f != NULL && b->f->c_sw != NULL)
  wpe_buffer_syntax_changed(b, b->syn_lo);
 b->syn_lo = -1;
 b->syn_hi = -1;
}

/* Move the syntax states with the lines: the first row of the new span
   starts in the state the old span started in, so the recompute begins
   from a true state. */
static void buffer_syntax_move(BUFFER *b, int y, int n_del, int n_ins, int old_mxlines)
{
 int *c_sw, seed, i, tail;

 if (b->f == NULL || (c_sw = b->f->c_sw) == NULL)
  return;
 if (y < old_mxlines)
  seed = c_sw[y];
 else if (y > 0)
  seed = c_sw[y-1];
 else
  seed = 0;
 tail = old_mxlines - y - n_del;
 if (tail > 0 && n_del != n_ins)
  memmove(c_sw + y + n_ins, c_sw + y + n_del, (size_t)tail * sizeof(int));
 for (i = y; i < y + n_ins; i++)
  c_sw[i] = seed;
 /* A pure delete moves the row below the span up into row y, with the state
    that row started in.  Row y now follows the rows above the span, so it
    starts where the first deleted row did. */
 if (n_ins == 0 && tail > 0)
  c_sw[y] = seed;
 buffer_syntax_note(b, y, y + n_ins);
}

/* ---- records ---- */

/**
 * e_buffer_record_new - A zeroed undo record of one kind.
 * @kind: 'a' 'r' 's' 'p' 'c' 'v' 'd' or E_UNDO_LINES.
 * Return: the record, or NULL when memory ran out.
 */
Undo *e_buffer_record_new(int kind)
{
 Undo *rec = buffer_malloc(sizeof(Undo));

 if (rec == NULL)
  return(NULL);
 memset(rec, 0, sizeof(Undo));
 rec->type = kind;
 return(rec);
}

/**
 * e_buffer_record_text - Keep in a character record the @n bytes it must
 * put back.
 * @rec: an 'r' or 's' record; @src: the bytes, read now.
 *
 * Undo of a deletion or a replacement types these bytes again.  The copy is
 * the owner's memory, so a test that starves the owner reaches it too.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the record unchanged.
 */
int e_buffer_record_text(Undo *rec, const unsigned char *src, int n)
{
 unsigned char *copy;

 if (n < 0)
  n = 0;
 if ((copy = buffer_malloc((size_t)n)) == NULL)
  return(E_BUFFER_NOMEM);
 if (n > 0)
  memcpy(copy, src, (size_t)n);
 rec->u.pt = copy;
 return(E_BUFFER_OK);
}

/* The window and screen a shell has of its own; the buffer itself comes
   from e_buffer_init.  Return: E_BUFFER_OK or E_BUFFER_NOMEM (nothing
   kept). */
static int buffer_shell_window(BUFFER *shell)
{
 FENSTER *fn = buffer_malloc(sizeof(FENSTER));
 SCHIRM *sn;

 if (fn == NULL)
  return(E_BUFFER_NOMEM);
 if ((sn = buffer_malloc(sizeof(SCHIRM))) == NULL)
 {
  free(fn);
  return(E_BUFFER_NOMEM);
 }
 memset(fn, 0, sizeof(FENSTER));
 memset(sn, 0, sizeof(SCHIRM));
 fn->ed = NULL;
 /* The shell's private window holds its text like any other window, so the
    buffer's own readers can ask the kind's owner instead of trusting that a
    window with a buffer pointer always has a screen beside it. */
 if (!e_window_hold_text(fn, shell, sn))
 {
  free(sn);
  free(fn);
  return(E_BUFFER_NOMEM);
 }
 shell->f = fn;
 return(E_BUFFER_OK);
}

/* Did e_buffer_init give the shell all it needs: its line and, with the
   debugger, its margin? */
static int buffer_shell_complete(BUFFER *shell)
{
 if (shell->mxlines != 1)
  return(0);
#ifdef DEBUGGER
 if (e_window_screen(shell->f)->brp == NULL)
  return(0);
#endif
 return(1);
}

/**
 * e_buffer_shell_new - A private buffer like @like, @width bytes wide, with
 * one empty line.
 * @like: the buffer whose lines the shell holds for a while (its editor
 * and colours); @width: the width of the shell's lines.
 *
 * A block delete moves the block's lines into a shell its Undo record
 * keeps, so the breakpoints of those lines wait in it until Undo brings
 * them back.  A character Undo replays its primitive on a shell holding
 * copies of the rows it may touch: refused there for want of memory, the
 * user's text was never touched.  Every piece is the owner's memory, so a
 * test that starves the owner reaches it.
 * Return: the shell, or NULL when memory ran out.
 */
BUFFER *e_buffer_shell_new(BUFFER *like, int width)
{
 BUFFER *shell = buffer_malloc(sizeof(BUFFER));

 if (shell == NULL)
  return(NULL);
 memset(shell, 0, sizeof(BUFFER));
 if (buffer_shell_window(shell) != E_BUFFER_OK)
 {
  free(shell);
  return(NULL);
 }
 e_buffer_init(shell, like->cn, shell->f, width, E_BUFFER_HISTORY_FULL);
 shell->shell = 1;
 if (!buffer_shell_complete(shell))
 {
  e_buffer_shell_free(shell);
  return(NULL);
 }
 shell->fb = like->fb;
 e_window_screen(shell->f)->fb = like->fb;
 return(shell);
}

/**
 * e_buffer_is_shell - Is @b a shell the owner made?
 *
 * A refusal inside a shell is counted there, not said on the status row:
 * the change it belongs to is refused whole and says so once.
 */
int e_buffer_is_shell(BUFFER *b)
{
 return(b != NULL && b->shell);
}

/**
 * e_buffer_shell_refused - A change inside shell @b was refused for want of
 * memory.
 *
 * The replay that ran on the shell is then refused whole, so the user's
 * text, breakpoints and both Undo lists stay as they were.
 */
void e_buffer_shell_refused(BUFFER *b)
{
 if (e_buffer_is_shell(b))
  b->refusals++;
}

/**
 * e_buffer_shell_free - Free a shell: its lines, its window and screen, and
 * whatever Undo records were pushed in it.
 * @shell: the buffer, with its window and screen.
 */
void e_buffer_shell_free(BUFFER *shell)
{
 int i;

 if (shell == NULL)
  return;
 e_buffer_history_drop(shell);
 if (shell->f != NULL)
 {
  if (e_window_screen(shell->f) != NULL)
  {
#ifdef DEBUGGER
   free(e_window_screen(shell->f)->brp);
#endif
   free(e_window_screen(shell->f));
  }
  e_window_drop(shell->f);
  free(shell->f);
 }
 if (shell->bf != NULL)
 {
  for (i = 0; i < shell->mxlines; i++)
   free(shell->bf[i].s);
  free(shell->bf);
 }
 free(shell);
}

/**
 * e_buffer_record_free - Free one undo record and what it holds.
 * @rec: a record no list holds any more.
 */
void e_buffer_record_free(Undo *rec)
{
 if (rec == NULL)
  return;
 if (rec->type == E_UNDO_LINES)
  e_buffer_lines_free(rec->old, rec->n_old);
 else if (rec->type == 'r' || rec->type == 's')
  free(rec->u.pt);
 else if (rec->type == 'd')
  e_buffer_shell_free(rec->u.pt);
 free(rec->brk);
 free(rec->mk_view);
 free(rec);
}

static void buffer_list_free(Undo *ud)
{
 Undo *next;

 for (; ud != NULL; ud = next)
 {
  next = ud->next;
  e_buffer_record_free(ud);
 }
}

/* tests only: how many records the bound on Ctrl-U walked since the last
   reset */
static long buffer_trim_walked;

/**
 * e_buffer_test_trim_walked - How many records the bound on Ctrl-U walked.
 * @reset: non-zero to start the count again.
 *
 * Only the C test calls it: it proves that the pieces of the action a user
 * is in cost the bound nothing, so a Change All over a long file stays as
 * fast as the change itself instead of walking its own records per piece.
 * Return: the records walked since the last call that reset the count.
 */
long e_buffer_test_trim_walked(int reset)
{
 long walked = buffer_trim_walked;

 if (reset)
  buffer_trim_walked = 0;
 return(walked);
}

/* Keep the user's last `steps` actions on the buffer's list, freeing older
   ones.  A step is one record without E_UNDO_MORE and the MORE records above
   it.  Only the push of a step's first record calls it, so the walk ends in
   the actions the user keeps and never crosses the action that is open. */
static void buffer_list_trim(BUFFER *b, int steps)
{
 Undo *ud;
 int seen = 0;

 if (steps < 1)
  steps = 1;
 for (ud = b->ud; ud != NULL; ud = ud->next)
 {
  buffer_trim_walked++;
  if (ud->flags & E_UNDO_MORE)
   continue;
  if (++seen == steps)
  {
   buffer_list_free(ud->next);
   ud->next = NULL;
   b->undo_steps = steps;
   return;
  }
 }
}

/* How many actions Ctrl-U can take back: the user's number of undo steps
   counts the actions before the newest one, as it always has, so a setting
   of 10 undoes 11 actions. */
static int buffer_undo_steps_kept(BUFFER *b)
{
 return(b->cn->numundo + 1);
}

/* Keep the user's bound on Ctrl-U after a record was linked on the undo
   list.  Only the first record of an action is one more action to take back,
   and only then can the list have grown past the bound; the records that
   follow inside the same action (a Change All pushes two per row it changes)
   add no action, so they never walk the list they were just linked on. */
static void buffer_undo_bound_keep(BUFFER *b, const Undo *rec)
{
 int kept;

 if (b->cn == NULL || (rec->flags & E_UNDO_MORE))
  return;
 kept = buffer_undo_steps_kept(b);
 b->undo_steps++;
 if (b->undo_steps > kept)
  buffer_list_trim(b, kept);
}

/* The record @rec knows where the cursor was as its key was pressed, @at; or, with
   @known 0, no key of the user made it. */
static void buffer_record_key_note(Undo *rec, int known, const POINT *at)
{
 rec->flags &= ~E_UNDO_KEY_AT;
 if (!known)
  return;
 rec->flags |= E_UNDO_KEY_AT;
 rec->key_at = *at;
}

/* The key being handled left the rows of @rec: they join the ones its earlier
   changes left, which moved by the rows this one added above their end. */
static void buffer_key_rows_note(BUFFER *b, const Undo *rec)
{
 int last = rec->span + (rec->n_new > 0 ? rec->n_new : 1) - 1;

 if (!b->key_held || b->replaying != E_BUFFER_REPLAY_NONE || rec->type != E_UNDO_LINES)
  return;
 if (b->key_first < 0)
 {
  b->key_first = rec->span;
  b->key_last = last;
  return;
 }
 if (b->key_last >= rec->span + rec->n_old)
  b->key_last += rec->n_new - rec->n_old;
 if (b->key_last < last)
  b->key_last = last;
 if (b->key_first > rec->span)
  b->key_first = rec->span;
}

/* Link a record that must be kept: on the list the replay names, MORE
   inside an open step, the redo list cleared by a fresh record, the undo
   list bounded by the user's number of undo steps.  A record the user's key
   made says where the cursor was as the key was pressed; one of a step that has
   begun already says what the step's first says. */
static int buffer_paste_joins(const BUFFER *b, const Undo *rec);
static int buffer_paste_join_rec(BUFFER *b, Undo *p, Undo *r);

static void buffer_paste_seal(BUFFER *b);
static void buffer_paste_seal_before(BUFFER *b, const Undo *r);

static void buffer_record_link(BUFFER *b, Undo *rec)
{
 const Undo *below = (b->step_depth > 0 && b->step_pushed > 0) ? b->ud : NULL;    /* of the same step */

 buffer_key_rows_note(b, rec);
 buffer_paste_seal_before(b, rec);   /* a paste's record that stops growing is summed before the next stands on it */
 b->text_serial++;          /* a token handed out before is stale */
 if (b->step_depth > 0)
 {
  if (b->step_pushed > 0)
   rec->flags |= E_UNDO_MORE;
  b->step_pushed++;
 }
 if (b->replaying == E_BUFFER_REPLAY_NONE && below != NULL)
  buffer_record_key_note(rec, (below->flags & E_UNDO_KEY_AT) != 0, &below->key_at);    /* its first key counts */
 else if (b->replaying == E_BUFFER_REPLAY_NONE)
  buffer_record_key_note(rec, b->key_held, &b->key_at);
 if (b->replaying == E_BUFFER_REPLAY_UNDO)
 {
  rec->next = b->rd;
  b->rd = rec;
  return;
 }
 if (b->replaying == E_BUFFER_REPLAY_NONE && b->rd != NULL)
 {
  buffer_list_free(b->rd);
  b->rd = NULL;
 }
 rec->next = b->ud;
 b->ud = rec;
 buffer_undo_bound_keep(b, rec);
}
/* Which list a record was pushed for, as the trace says it: a fresh change
   ("none"), or the inverse a Ctrl-U ("undo") or a Ctrl-R ("redo") left, so
   a test counts the user's own steps apart from what a replay pushes. */
static const char *buffer_replay_name(const BUFFER *b)
{
 if (b->replaying == E_BUFFER_REPLAY_UNDO)
  return("undo");
 if (b->replaying == E_BUFFER_REPLAY_REDO)
  return("redo");
 return("none");
}

/* 1 when the record goes on into the one pushed next, as the trace says it. */
static int buffer_record_more(const Undo *rec)
{
 if (rec->flags & E_UNDO_MORE)
  return(1);
 return(0);
}

/* Trace a record kept.  A shell's records are the inverses a replay records
   on its copies: they reach the user's list, traced there, only when the
   replay is made, so the lines a test counts as the user's steps and
   replays name only records of the user's buffer. */
static void buffer_record_trace(const BUFFER *b, const Undo *rec)
{
 if (b->shell)
 {
  wpe_buffer_trace("buffer shell record kind=%c", rec->type);
  return;
 }
 wpe_buffer_trace("buffer record kind=%c more=%d replay=%s", rec->type,
                  buffer_record_more(rec), buffer_replay_name(b));
}

/* Trace a line record a splice kept.  One made on a shell (a long New Text
   Change All put in on its copy) is traced as a shell's record: it reaches
   the user's list, traced there, only when the action is made, so a test
   counting the user's steps never sees it twice. */
static void buffer_line_record_trace(const BUFFER *b, const Undo *rec)
{
 if (b->shell)
 {
  wpe_buffer_trace("buffer shell record kind=%c", rec->type);
  return;
 }
 if (rec->change != 0)
 {
  wpe_buffer_trace("buffer record kind=R n_old=%d n_new=%d more=%d replay=%s change=%c",
                   rec->n_old, rec->n_new, buffer_record_more(rec), buffer_replay_name(b),
                   rec->change);
  return;
 }
 wpe_buffer_trace("buffer record kind=R n_old=%d n_new=%d more=%d replay=%s", rec->n_old,
                  rec->n_new, buffer_record_more(rec), buffer_replay_name(b));
}

/**
 * e_buffer_record_push - Keep the record of a change for Ctrl-U.
 * @b: the buffer; @rec: a record the caller composed.
 *
 * The character and block operations push here.  A record made under a
 * cover, or on a view the user does not save, is freed: replaying the outer
 * record recomputes the change, and a view has no undo.
 * Return: the record as kept, or NULL when it was freed.
 */
Undo *e_buffer_record_push(BUFFER *b, Undo *rec)
{
 if (rec == NULL)
  return(NULL);
 if (b->history != E_BUFFER_HISTORY_FULL || buffer_covered_now(b))
 {
  e_buffer_record_free(rec);
  return(NULL);
 }
 if (buffer_paste_joins(b, rec) && buffer_paste_join_rec(b, b->ud, rec))
  return(NULL);
 buffer_record_link(b, rec);
 buffer_record_trace(b, rec);
 return(rec);
}

/* ---- the splice ---- */

static void buffer_splice_mem_free(BufferSpliceMem *m)
{
 free(m->canon.s);
 if (m->rec != NULL)
 {
  free(m->rec->old);
  free(m->rec->brk);
  free(m->rec);
 }
 free(m->removed);
 free(m->added);
 free(m->goes);
 memset(m, 0, sizeof(*m));
}

/* (a) the table and the syntax states grow together: mx.y and c_sw change
   only when both could. */
static int buffer_grow(BUFFER *b, int new_count)
{
 int newy = b->mx.y;
 STRING *tmp;
 int *tmp2;

 while (new_count > newy - 2)
  newy += MAXLINES;
 if (newy == b->mx.y)
  return(E_BUFFER_OK);
 tmp = buffer_realloc(b->bf, (size_t)newy * sizeof(STRING));
 if (tmp == NULL)
  return(E_BUFFER_NOMEM);
 b->bf = tmp;
 if (b->f != NULL && b->f->c_sw != NULL)
 {
  tmp2 = buffer_realloc(b->f->c_sw, (size_t)newy * sizeof(int));
  if (tmp2 == NULL)
   return(E_BUFFER_NOMEM);
  b->f->c_sw = tmp2;
 }
 b->mx.y = newy;
 return(E_BUFFER_OK);
}

/* Room for the rows a splice adds to the margin. */
static int buffer_brp_reserve(BUFFER *b, int extra)
{
#ifdef DEBUGGER
 int *tmp;

 SCHIRM *s;
 int need;

 if (extra <= 0 || buffer_brp(b) == NULL)
  return(E_BUFFER_OK);
 s = e_window_screen(b->f);
 need = s->brp[0] + extra + 1;
 if (s->brp_room_for == s->brp && s->brp_room >= need)
  return(E_BUFFER_OK);          /* the room is there: it is never given back */
 tmp = buffer_realloc(s->brp, (size_t) need * sizeof(int));
 if (tmp == NULL)
  return(E_BUFFER_NOMEM);
 s->brp = tmp;
 s->brp_room_for = tmp;
 s->brp_room = need;
#endif
 return(E_BUFFER_OK);
}

/* Room in the pocket for rows a covered deletion removes. */
static int buffer_pocket_reserve(Undo *pocket, int extra)
{
 int *tmp;

 if (pocket == NULL || extra <= 0)
  return(E_BUFFER_OK);
 tmp = buffer_realloc(pocket->brk, (size_t)(pocket->nbrk + extra) * sizeof(int));
 if (tmp == NULL)
  return(E_BUFFER_NOMEM);
 pocket->brk = tmp;
 return(E_BUFFER_OK);
}

static int buffer_splice_records(BUFFER *b, WpeBufferStep step)
{
 if (b->history != E_BUFFER_HISTORY_FULL)
  return(0);
 if (step == E_BUFFER_STEP_REPLAY)
  return(1);
 return(step == E_BUFFER_STEP_NEW && !buffer_covered_now(b));
}

static Undo *buffer_splice_pocket(BUFFER *b, int records)
{
 if (records || !buffer_keeps_history(b))
  return(NULL);
 return(b->pocket);
}

/* An array of n items of size bytes, or NULL for none (n <= 0) or when
   memory ran out: the caller tells the two apart by n. */
static void *buffer_array(int n, size_t size)
{
 if (n <= 0)
  return(NULL);
 return(buffer_malloc((size_t)n * size));
}

/* The line record a recording splice keeps, with room for the n_del lines
   it replaces and the rows_out breakpoint rows those carry.  Return: the
   record, or NULL with nothing kept when memory ran out. */
static Undo *buffer_line_record_new(int n_del, int rows_out)
{
 Undo *rec = e_buffer_record_new(E_UNDO_LINES);

 if (rec == NULL)
  return(NULL);
 rec->old = buffer_array(n_del, sizeof(STRING));
 if (n_del > 0 && rec->old == NULL)
 {
  free(rec);
  return(NULL);
 }
 rec->brk = buffer_array(rows_out, sizeof(int));
 if (rows_out > 0 && rec->brk == NULL)
 {
  free(rec->old);
  free(rec);
  return(NULL);
 }
 return(rec);
}

/**
 * buffer_canon_new - Make the line a buffer keeps when a splice empties it.
 * @out: receives the line: no text, and its line break.
 *
 * The last line of a text always has its line break, so Ctrl-Y on the only
 * line of a file, and every other deletion of the whole text, leaves an
 * empty line the file saves as one newline and a character typed on it a
 * line of its own, not a row that goes on.
 * Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
static int buffer_canon_new(BUFFER *b, STRING *out)
{
 if (e_buffer_line_new(b, out) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 out->s[0] = WPE_WR;
 buffer_line_measure(out);
 return(E_BUFFER_OK);
}

/* Take the memory of one splice of n_del lines over n_ins, the buffer
   holding lines_now lines when it commits: the table's growth, the
   canonical line of a buffer emptied, the record, and room for rows_out
   removed and nbrk added breakpoint rows.  Nothing moves.  The margin and
   the pocket are not reserved here: they are reallocated to a size counted
   from now, so a change of several splices reserves them once. */
static int buffer_splice_take(BUFFER *b, int lines_now, int n_del, int n_ins, int nbrk,
                              int rows_out, int records, int detach, BufferSpliceMem *m)
{
 int *brp = buffer_brp(b);
 int n_total = n_ins;

 memset(m, 0, sizeof(*m));
 m->need_canon = (lines_now - n_del + n_ins == 0);
 if (m->need_canon)
  n_total = 1;
 if (buffer_grow(b, lines_now - n_del + n_total) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 if (m->need_canon && buffer_canon_new(b, &m->canon) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 if (records && !detach)
 {
  m->rec = buffer_line_record_new(n_del, rows_out);
  if (m->rec == NULL)
  {
   buffer_splice_mem_free(m);
   return(E_BUFFER_NOMEM);
  }
 }
 m->removed = buffer_array(rows_out, sizeof(int));
 if (brp != NULL)
  m->added = buffer_array(nbrk, sizeof(int));
 if ((rows_out > 0 && m->removed == NULL) ||
     (nbrk > 0 && brp != NULL && m->added == NULL))
 {
  buffer_splice_mem_free(m);
  return(E_BUFFER_NOMEM);
 }
 return(E_BUFFER_OK);
}

/* Take every allocation the splice needs; nothing moves yet.  pocket_room:
   the pocket to make room in for the rows the splice removes, or NULL when
   the caller made that room already. */
static int buffer_splice_prepare(BUFFER *b, int y, int n_del, int n_ins, int nbrk,
                                 int records, int detach, Undo *pocket_room,
                                 BufferSpliceMem *m)
{
 int rows_out = brp_count_in(buffer_brp(b), y, y + n_del + 1);   /* and the row below it */

 if (buffer_splice_take(b, b->mxlines, n_del, n_ins, nbrk, rows_out, records, detach, m)
     != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 if (buffer_brp_reserve(b, nbrk) != E_BUFFER_OK ||
     buffer_pocket_reserve(pocket_room, rows_out) != E_BUFFER_OK)
 {
  buffer_splice_mem_free(m);
  return(E_BUFFER_NOMEM);
 }
 return(E_BUFFER_OK);
}

static int buffer_row_ends_line(const STRING *row);
static int buffer_markers_get(const BUFFER *b, POINT *mk);
static void buffer_step_markers_keep(BUFFER *b);

/* A change with no step open is a step of its own: note where the markers
   stand before it (buffer_lone_change_end keeps both sides).  Return: the
   newest record then, or @b itself when the change is part of a step. */
static const void *buffer_lone_change_begin(BUFFER *b)
{
 if (b->step_depth > 0 || b->change_depth > 0 || b->covered > 0 || b->shell ||
     b->replaying != E_BUFFER_REPLAY_NONE || b->history != E_BUFFER_HISTORY_FULL)
  return(b);
 b->step_mk_named = 0;
 buffer_markers_get(b, b->step_mk);
 return(b->ud);
}

static void buffer_lone_change_end(BUFFER *b, const void *newest)
{
 if (newest != b && b->ud != newest)
  buffer_step_markers_keep(b);
}

/* Is row @rel of the span a line now and, once @lines stand there, a row
   that goes on the one above?  The row above the span stays as it is, so
   the first row of the span never changes from one to the other. */
static int buffer_row_stops_being_line(const BUFFER *b, int y, int rel, const STRING *lines)
{
 if (rel <= 0)
  return(0);
 return(buffer_row_ends_line(&b->bf[y + rel - 1]) && !buffer_row_ends_line(&lines[rel - 1]));
}

/* Is the row just below the span a line now and, once @lines stand in the
   span, a row that goes on the one above?  That happens when the span ends
   as a line did and ends as a row that goes on after it: a join whose line
   wraps, Ctrl-Y on the last row of a line, a Return at a wrap.  The row above
   the first row of an empty span, or of a span that puts in no row, is the
   row above the span. */
static int buffer_row_below_stops_being_line(const BUFFER *b, int y, int n_del, int n_ins,
                                             const STRING *lines)
{
 int above_old, above_new;

 if (y + n_del >= b->mxlines)
  return(0);
 above_old = n_del > 0 ? buffer_row_ends_line(&b->bf[y + n_del - 1])
                       : (y <= 0 || buffer_row_ends_line(&b->bf[y - 1]));
 above_new = n_ins > 0 ? buffer_row_ends_line(&lines[n_ins - 1])
                       : (y <= 0 || buffer_row_ends_line(&b->bf[y - 1]));
 if (n_ins > 0 && lines[n_ins - 1].len == 0)
  above_new = 1;       /* a row with nothing in it is a blank line the caller is about to fill */
 return(above_old && !above_new);
}

/* Is row @rel of the span to come a line, not a row that goes on the row
   above it?  The row above the span is the buffer's own (@y - 1).  A row with
   nothing in it is a blank the caller fills, and counts as a line. */
static int buffer_new_row_is_line(const BUFFER *b, int y, int rel, const STRING *lines)
{
 if (rel > 0)
  return(buffer_row_ends_line(&lines[rel - 1]) || lines[rel - 1].len == 0);
 return(y <= 0 || buffer_row_ends_line(&b->bf[y - 1]));
}

/* The margin: rows on removed lines leave it (into the record, the pocket,
   the detach's hands, or nobody), and so do the rows that stop being a line
   (a join whose line wraps), whatever joins them, the row below the span
   among them; rows below move, rows from brk[] arrive.  @lines: the rows of
   the span to come, not in the table yet.  @replaying: the record being
   replayed may name the row below the span. */
static void buffer_brp_move(BUFFER *b, int y, int n_del, int n_ins, int changed,
                            const STRING *lines, const int *brk, int nbrk, BufferSpliceMem *m,
                            Undo *pocket, int *brk_out, int *nbrk_out, int replaying)
{
 int *brp = buffer_brp(b);
 int i, k, row, goes, below_goes = 0;

 if (brp == NULL)
  return;
 if (brk_out == NULL && (m->rec != NULL || replaying))
  below_goes = buffer_row_below_stops_being_line(b, y, n_del, n_ins, lines);
 for (i = 1, k = 1; i <= brp[0]; i++)
 {
  row = brp[i];
  goes = (row >= y + changed && row < y + n_del);
  if (row >= y && row < y + changed)
   goes = buffer_row_stops_being_line(b, y, row - y, lines);
  if (row == y + n_del && below_goes)
   goes = 1;
  if (goes)
  {
   m->removed[m->nremoved++] = row;
   if (m->rec != NULL)
    m->rec->brk[m->rec->nbrk++] = row - y;
   else if (brk_out != NULL)
    brk_out[(*nbrk_out)++] = row - y;
   else if (pocket != NULL)
    pocket->brk[pocket->nbrk++] = row - pocket->b.y;
   continue;
  }
  if (row >= y + n_del)
   row += n_ins - n_del;
  brp[k++] = row;
 }
 brp[0] = k - 1;
 for (i = 0; i < nbrk && brk != NULL; i++)
 {
  row = y + brk[i];
  if (brk[i] < 0 || brk[i] > n_ins || brp_has(brp, row))
   continue;
  if (brk[i] == n_ins && !(replaying && row < b->mxlines + n_ins - n_del))
   continue;       /* only a replay gives back the row below the span, and it has one */
  if (brk[i] < n_ins && brk_out == NULL && !buffer_new_row_is_line(b, y, brk[i], lines))
   continue;       /* the row goes on the one above: a breakpoint is on a line, never on it;
                      the line it came from keeps it for Ctrl-U */
  brp[++brp[0]] = row;
  m->added[m->nadded++] = row;
 }
}

/* How a splice moves the breakpoint margin. */
#define BUFFER_ROWS_POSITIONAL 0   /* changed rows keep theirs: buffer_brp_move */
#define BUFFER_ROWS_REWRITE    1   /* the span's rows are brk[] alone: buffer_brp_rewrite */

/* Does brk[] (relative to the span) set row rel of a span of n_ins lines?
   Only its first k entries are looked at. */
static int buffer_brk_holds(const int *brk, int k, int rel, int n_ins)
{
 int i;

 if (rel < 0 || rel >= n_ins)
  return(0);
 for (i = 0; i < k && brk != NULL; i++)
  if (brk[i] == rel)
   return(1);
 return(0);
}

/* The margin after a rewrite: the span's new lines were made from copies,
   so no row of the old span stays by position; the rows the new lines
   carry, brk[] relative to y, arrive, and the rows below move.  For the
   debugger, which drops [y+k, y+n_del) itself and moves the rows below
   (k the lines kept in place), m->removed holds the rows in [y, y+k) that
   lose their breakpoint and m->added the rows of the span that hold one
   now and either lie past y+k or held none before. */
static void buffer_brp_rewrite(BUFFER *b, int y, int n_del, int n_ins, const int *brk,
                               int nbrk, BufferSpliceMem *m)
{
 int *brp = buffer_brp(b);
 int i, k, row, kept = n_del < n_ins ? n_del : n_ins;

 if (brp == NULL)
  return;
 for (i = 0; i < nbrk && brk != NULL; i++)
 {
  if (brk[i] < 0 || brk[i] >= n_ins || buffer_brk_holds(brk, i, brk[i], n_ins))
   continue;
  if (brk[i] >= kept || !brp_has(brp, y + brk[i]))
   m->added[m->nadded++] = y + brk[i];
 }
 for (i = 1, k = 1; i <= brp[0]; i++)
 {
  row = brp[i];
  if (row >= y && row < y + n_del)
  {
   if (row < y + kept && !buffer_brk_holds(brk, nbrk, row - y, n_ins))
    m->removed[m->nremoved++] = row;
   continue;
  }
  if (row >= y + n_del)
   row += n_ins - n_del;
  brp[k++] = row;
 }
 brp[0] = k - 1;
 for (i = 0; i < nbrk && brk != NULL; i++)
 {
  row = y + brk[i];
  if (brk[i] < 0 || brk[i] >= n_ins || brp_has(brp, row))
   continue;
  brp[++brp[0]] = row;
 }
}

static const char *buffer_step_name(WpeBufferStep step)
{
 if (step == E_BUFFER_STEP_NEW)
  return("new");
 if (step == E_BUFFER_STEP_COVERED)
  return("covered");
 return("replay");
}

/* How many of the @n rows of @b from row @y end a line of the file: what a
   breakpoint's line moves by when a change swaps rows for rows. */
static int buffer_line_ends_in(const BUFFER *b, int y, int n)
{
 int i, ends = 0;

 for (i = 0; i < n && y + i < b->mxlines; i++)
  if (wpe_row_ends_line(b, y + i))
   ends++;
 return(ends);
}

static int buffer_span_offset(const BUFFER *b, int span, const POINT *p);
static void buffer_span_point(BUFFER *b, int span, int offset, POINT *p);

/* Where the markers on rows a splice rewrites in place stand once the rows
   are replaced: the row text is not moved by the row arithmetic, so each
   marker is carried by its byte through the text of the rows replaced. */
typedef struct
{
 unsigned char set[E_MARKERS];
 POINT to[E_MARKERS];
} BufferMarkerMap;

/* The bytes of @n rows from @l, a line break after each row that ends its
   line, in a new block; @starts (n + 1 ints) gets the offset each row starts
   at.  NULL when memory is short. */
static unsigned char *buffer_rows_text(const STRING *l, int n, int *starts, int *len)
{
 size_t total = 1;
 unsigned char *text, *at;
 int i;

 for (i = 0; i < n; i++)
  total += (size_t) l[i].len + 1;
 text = malloc(total);        /* not the owner's counted memory: the commit takes none */
 if (text == NULL)
  return(NULL);
 at = text;
 for (i = 0; i < n; i++)
 {
  starts[i] = (int)(at - text);
  memcpy(at, l[i].s, (size_t) l[i].len);
  at += l[i].len;
  if (l[i].s[l[i].len] == WPE_WR)
   *at++ = WPE_WR;
 }
 starts[n] = (int)(at - text);
 *len = (int)(at - text);
 return(text);
}

/* The byte @off of the old text goes to in the new one: the longest common
   end is kept (so text put in at a place pushes a marker standing there on),
   then the longest common start; a byte between them stands where the text
   that went was. */
static void buffer_text_common(const unsigned char *o, int ol, const unsigned char *n,
                               int nl, int *head, int *tail)
{
 int s = 0, p = 0, least = ol < nl ? ol : nl;

 while (s < least && o[ol - 1 - s] == n[nl - 1 - s])
  s++;
 while (p < least - s && o[p] == n[p])
  p++;
 *head = p;
 *tail = s;
}

static int buffer_text_through(const unsigned char *o, int ol, const unsigned char *n,
                               int nl, int off)
{
 int s, p;

 buffer_text_common(o, ol, n, nl, &p, &s);
 if (off >= ol - s)
  return(off + nl - ol);
 if (off <= p)
  return(off);
 return(p);
}

/* Are rows @a and @b the same bytes and the same end? */
static int buffer_rows_same(const STRING *a, const STRING *b)
{
 return(a->len == b->len && memcmp(a->s, b->s, (size_t) a->len) == 0 &&
        a->s[a->len] == b->s[b->len]);
}

/* Row @r of the @n_old rows being replaced comes back whole, once and in one
   place only, among the @n_new rows that replace them (a line that moved):
   its index there, else -1.  A marker on it goes with it. */
static int buffer_row_moved_to(const STRING *old, int n_old, const STRING *new, int n_new, int r)
{
 int i, found = -1, count = 0;

 for (i = 0; i < n_old; i++)
  if (buffer_rows_same(&old[i], &old[r]))
   count++;
 if (count != 1)
  return(-1);
 for (i = 0; i < n_new; i++)
  if (buffer_rows_same(&new[i], &old[r]))
  {
   found = found < 0 ? i : -2;
  }
 return(found >= 0 ? found : -1);
}

/* Before rows [y, y + n_del) are replaced by @lines: where each marker on
   them will stand, by its byte: one behind a deletion of many rows goes up
   with its text.  Not in the map: a marker on a row past the first @changed
   when nothing of the new rows stands behind it (whole rows went), which the
   row below takes.  A map with nothing set when memory is short or no marker
   is there. */
static void buffer_markers_map(BUFFER *b, int y, int n_del, const STRING *lines, int n_ins,
                               int changed, int in_place, BufferMarkerMap *map)
{
 SCHIRM *s;
 unsigned char *old, *new;
 int *so, *sn, ol, nl, n, r, off, to, row;

 memset(map, 0, sizeof *map);
 if (changed <= 0 || b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  if (s->pt[n].y >= y && s->pt[n].y < y + n_del)
   break;
 if (n == BUFFER_MARKER_COUNT)
  return;
 if (in_place)
 {
  for (; n < BUFFER_MARKER_COUNT; n++)
   if (s->pt[n].y >= y && s->pt[n].y < y + n_del)
   {
    map->set[n] = 1;
    map->to[n] = s->pt[n];
    if (map->to[n].x >= b->bf[s->pt[n].y].len ||      /* on the line break: it stays on it */
        map->to[n].x > lines[s->pt[n].y - y].len)
     map->to[n].x = lines[s->pt[n].y - y].len;
   }
  return;
 }
 so = malloc(sizeof(int) * (size_t)(n_del + n_ins + 2));
 if (so == NULL)
  return;
 sn = so + n_del + 1;
 old = buffer_rows_text(b->bf + y, n_del, so, &ol);
 new = buffer_rows_text(lines, n_ins, sn, &nl);
 if (old != NULL && new != NULL)
  for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  {
   if (s->pt[n].y < y || s->pt[n].y >= y + n_del)
    continue;
   r = s->pt[n].y - y;
   off = s->pt[n].x < b->bf[y + r].len ? s->pt[n].x : b->bf[y + r].len;
   row = buffer_row_moved_to(b->bf + y, n_del, lines, n_ins, r);
   if (row >= 0 && row != r)        /* the row came back whole elsewhere: a line that moved */
   {
    map->set[n] = 1;
    map->to[n].y = y + row;
    map->to[n].x = off < lines[row].len ? off : lines[row].len;
    continue;
   }
   to = buffer_text_through(old, ol, new, nl, so[r] + off);
   if (r >= changed && to >= nl)    /* the rows at the end went whole: the row below takes it */
    continue;
   for (row = n_ins - 1; row > 0 && sn[row] > to; row--)
    ;
   map->set[n] = 1;
   map->to[n].y = y + row;
   map->to[n].x = to - sn[row] < lines[row].len ? to - sn[row] : lines[row].len;
  }
 free(old);
 free(new);
 free(so);
}

/* The rows are replaced and the marks moved: the markers the map names go to
   the places it holds. */
static void buffer_markers_apply(BUFFER *b, const BufferMarkerMap *map)
{
 SCHIRM *s;
 int n;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  if (map->set[n])
   s->pt[n] = map->to[n];
}


/* The byte marker point @p stands on once it is on a place of the text,
   counted from the first byte of row @span, a line break one byte: a byte,
   so the end of a soft row and the start of the next are one place. */
static int buffer_marker_place(BUFFER *b, int span, const POINT *p)
{
 POINT q = *p;
 int back = 0, y;

 if (q.y < 0)
  return(BUFFER_NO_PLACE);
 buffer_point_settle(b, &q);
 if (q.y >= span)
  return(buffer_span_offset(b, span, &q));
 for (y = q.y; y < span; y++)           /* above the span: a negative byte */
  back += b->bf[y].nrc;
 return(q.x - back);
}

/* Note on record @rec that marker @n stood on byte @off of its span. */
static void buffer_rec_marker_note(Undo *rec, int n, int off)
{
 rec->mk_n[rec->nmk] = (unsigned char) n;
 rec->mk_off[rec->nmk] = off;
 rec->mk_to[rec->nmk++] = BUFFER_NO_PLACE;
}

/* Note on record @rec each marker that stands on the @n_rows rows from row
   @span, by the byte it stands on counted from row @span.  The step moves or
   takes them; what the replay leaves of them is told apart afterwards. */
static void buffer_rec_markers_snapshot(BUFFER *b, Undo *rec, int span, int n_rows)
{
 SCHIRM *s;
 int n;

 rec->nmk = 0;
 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
  if (s->pt[n].y >= span && (s->pt[n].y < span + n_rows ||
                             (s->pt[n].y == span + n_rows && s->pt[n].x == 0)))
   buffer_rec_marker_note(rec, n, buffer_marker_place(b, span, &s->pt[n]));
}

/* The step is made: each marker noted on @rec stands where the step left
   it, counted from row @y. */
static void buffer_rec_markers_left(BUFFER *b, Undo *rec, int y)
{
 SCHIRM *s;
 int i;

 if (rec->nmk == 0 || b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (i = 0; i < rec->nmk; i++)
  rec->mk_to[i] = buffer_marker_place(b, y, &s->pt[rec->mk_n[i]]);
}

/* Before a replay of @rec: which of its noted markers (bit i for the i-th)
   still stand where the step left them.  One the user has set since stands
   elsewhere and is not moved. */
static unsigned buffer_rec_markers_standing(BUFFER *b, const Undo *rec)
{
 SCHIRM *s;
 unsigned mask = 0;
 int i;

 if (rec->nmk == 0 || b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return(0);
 for (i = 0; i < rec->nmk; i++)
  if (rec->mk_to[i] != BUFFER_NO_PLACE &&
      buffer_marker_place(b, rec->span, &s->pt[rec->mk_n[i]]) == rec->mk_to[i])
   mask |= 1u << i;
 return(mask);
}

/* After the rows of record @rec came back at row @y: each marker of @standing
   goes back to the byte it stood on. */
static void buffer_rec_markers_put(BUFFER *b, const Undo *rec, int y, unsigned standing)
{
 SCHIRM *s;
 int i;

 if (rec->nmk == 0 || b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (i = 0; i < rec->nmk; i++)
  if (standing & (1u << i))
   buffer_span_point(b, y, rec->mk_off[i], &s->pt[rec->mk_n[i]]);
}

/* Did the splice that took memory @m leave the rows as it found them and move
   no breakpoint (a block moved among equal blanks, a paste of the text it
   takes the place of, the only line deleted when it is empty)? */
static int buffer_splice_changed_nothing(const BUFFER *b, const BufferSpliceMem *m)
{
 const Undo *rec = m->rec;
 int i;

 if (rec->n_old != rec->n_new || m->nremoved > 0 || m->nadded > 0)
  return(0);
 for (i = 0; i < rec->n_old; i++)
  if (!buffer_lines_equal(&rec->old[i], &b->bf[rec->span+i]))
   return(0);
 return(1);
}

/* Ctrl-U brings whole lines back at row @y: a marker at that very place stays
   there, in front of them.  One the step itself moved goes back by the
   places the step keeps, once the replay is made. */
static void buffer_markers_hold_at(BUFFER *b, int y, BufferMarkerMap *map)
{
 POINT mk[E_MARKERS];
 int n;

 if (!buffer_markers_get(b, mk))
  return;
 for (n = 0; n < E_MARKERS; n++)
  if (mk[n].y == y && mk[n].x == 0)
  {
   map->set[n] = 1;
   map->to[n] = mk[n];
  }
}

/* The bytes a row takes of its text, its line break with them. */
static int buffer_row_span(const STRING *row)
{
 return(row->len + buffer_row_ends_line(row));
}

/* The bytes from the start of the first of @rows to place (@row, @x) on them. */
static int buffer_rows_offset(const STRING *rows, int row, int x)
{
 int i, off = 0;

 for (i = 0; i < row; i++)
  off += buffer_row_span(&rows[i]);
 return(off + (x < rows[row].len ? x : rows[row].len));
}

/* Is the place @off bytes into @row, or after it, one of a row below? */
static int buffer_place_is_below(const STRING *row, int off, int ends)
{
 if (off != row->len)
  return(off > row->len);
 return(!buffer_row_ends_line(row) && !(ends && off > 0));
}

/* The place @off bytes from the start of the first of the @n @rows, with
   @below rows of the text under them.  A byte at a wrap is the first of the
   row below, also of the row under the last one; the end of a line stays on
   its row; @ends: the place is the end of something, which stays at the end of
   the row. */
static POINT buffer_rows_place(const STRING *rows, int n, int below, int off, int ends)
{
 POINT p;
 int row = 0, stops = (below > 0 && !buffer_row_ends_line(&rows[n - 1])) ? n : n - 1;

 while (row < stops && buffer_place_is_below(&rows[row], off, ends))
  off -= buffer_row_span(&rows[row++]);
 p.y = row;
 p.x = off;
 return(p);
}

/* As buffer_markers_map, for rows that come back with the same bytes wrapped
   elsewhere: a marker stays on its byte. */
static void buffer_markers_rewrapped(BUFFER *b, int y, int n_del, const STRING *lines, int n_ins,
                                     BufferMarkerMap *map)
{
 SCHIRM *s;
 int n;

 memset(map, 0, sizeof *map);
 if (n_ins <= 0 || b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < BUFFER_MARKER_COUNT; n++)
 {
  if (s->pt[n].y < y || s->pt[n].y >= y + n_del)
   continue;
  map->set[n] = 1;
  map->to[n] = buffer_rows_place(lines, n_ins, b->mxlines - y - n_del,
                                 buffer_rows_offset(b->bf + y, s->pt[n].y - y, s->pt[n].x), 0);
  map->to[n].y += y;
 }
}

/* Where each marker stands once the splice of @n_ins @lines for @n_del rows
   at @y is made, for the markers the row arithmetic does not carry.
   A marker goes with the text of the rows replaced, also when the splice
   says the rows are not changed in place (@no_changed: a line moved) and when
   fewer rows come back than went (a block over many rows deleted).  At a
   replay, text that comes back at a marker stands behind it. */
#ifdef DEBUGGER
static void buffer_stop_mark_move(BUFFER *b, int y, int n_del,
                                  const STRING *lines, int n_ins, int changed);
#endif

static void buffer_splice_markers(BUFFER *b, int y, int n_del, const STRING *lines, int n_ins,
                                  WpeBufferStep step, int no_changed, const BufferSpliceMem *m,
                                  BufferMarkerMap *map)
{
 int i, kept = n_del < n_ins ? n_del : n_ins;

#ifdef DEBUGGER
 buffer_stop_mark_move(b, y, n_del, lines, n_ins, no_changed ? 0 : kept);
#endif
 if (m->rewrap)
 {
  buffer_markers_rewrapped(b, y, n_del, lines, n_ins, map);
  return;
 }
 buffer_markers_map(b, y, n_del, lines, n_ins, kept, m->in_place, map);
 if (step != E_BUFFER_STEP_REPLAY)
  return;
 if (n_del == 0 && b->replaying == E_BUFFER_REPLAY_UNDO)
  buffer_markers_hold_at(b, y, map);
 if (!no_changed || n_del != b->mxlines || n_del != 1 || b->bf[0].len != 0)
  return;
 for (i = 0; i < E_MARKERS; i++)     /* over the owner's empty line */
  if (map->set[i])
   map->to[i].y = map->to[i].x = 0;
}

#ifdef DEBUGGER
/* The first byte of row @r that is not an indent; its end on a blank row. */
static int buffer_row_text_at(const STRING *l)
{
 int i;

 for (i = 0; i < l->len && (l->s[i] == ' ' || l->s[i] == '\t'); i++)
  ;
 return(i);
}

/* Where row @r of the @n_del rows at @y, which @lines are about to replace,
   stands afterwards, counted from @y: WPE_STOP_ROW_TAKEN when its text is
   not among them.  The first @changed rows are changed in place. */
static int buffer_stop_row_through(BUFFER *b, int y, int n_del,
                                   const STRING *lines, int n_ins,
                                   int changed, int r)
{
 unsigned char *old, *new;
 int *so, *sn, ol, nl, head, tail, off, at, row;
 int to = r < changed ? r : WPE_STOP_ROW_TAKEN;

 if ((row = buffer_row_moved_to(b->bf + y, n_del, lines, n_ins, r)) >= 0)
  return(row);
 if (n_ins == 0 ||
     (so = malloc(sizeof(int) * (size_t)(n_del + n_ins + 2))) == NULL)
  return(to);
 sn = so + n_del + 1;
 old = buffer_rows_text(b->bf + y, n_del, so, &ol);
 new = buffer_rows_text(lines, n_ins, sn, &nl);
 if (old != NULL && new != NULL)
 {
  buffer_text_common(old, ol, new, nl, &head, &tail);
  off = so[r] + buffer_row_text_at(&b->bf[y + r]);
  at = off >= ol - tail ? off + nl - ol : off;
  if (off < head || off >= ol - tail)        /* its text is still there */
  {
   for (to = n_ins - 1; to > 0 && sn[to] > at; to--)
    ;
  }
 }
 free(old);
 free(new);
 free(so);
 return(to);
}

/* The mark of the line a debugger stopped on is a mark of the text too: it
   goes with its line, and is on no line when that was taken out. */
static void buffer_stop_mark_move(BUFFER *b, int y, int n_del,
                                  const STRING *lines, int n_ins, int changed)
{
 SCHIRM *s;
 int to;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL ||
     s->de.x <= s->da.x || s->da.y < y)
  return;
 if (s->da.y >= y + n_del)
  s->da.y += n_ins - n_del;
 else
 {
  to = buffer_stop_row_through(b, y, n_del, lines, n_ins, changed,
                               s->da.y - y);
  s->da.y = to < 0 ? to : y + to;
 }
}
#endif

/** buffer_rec_span - The record @rec notes where the splice is and how many rows went and came.
    @emptied: the text loses every row, and gets its empty one. */
static void buffer_rec_span(BUFFER *b, Undo *rec, int y, int n_del, int n_ins, int emptied)
{
 rec->b = b->b;
 rec->span = y;
 rec->n_old = n_del;
 rec->n_new = n_ins;
 if (emptied)
  rec->flags |= E_UNDO_EMPTIED;
 buffer_rec_block_note(b, rec);
}

/* The second half of a splice, with its memory taken: it cannot fail, so a
   change made of several splices whose memory was all taken first is made
   whole or not at all.  Arguments as buffer_splice; rows: BUFFER_ROWS_*;
   m: what buffer_splice_prepare took, used up and freed here.  A rewrite
   adds nothing to the modified mark here: its commit adds what the
   primitives counted on the shell, character by character. */
static void buffer_splice_commit(BUFFER *b, int y, int n_del, STRING *lines, int n_ins,
                                 const int *brk, int nbrk, WpeBufferStep step,
                                 int no_changed, STRING *out, int *brk_out, int *nbrk_out,
                                 Undo *pocket, int rows, BufferSpliceMem *m)
{
 int changed, brp_changed, old_mxlines, i, delta, ends_taken_out;
 int emptied = m->need_canon;       /* every row goes and the owner adds its empty one */
 BufferMarkerMap marker_map;

 if (m->need_canon)
 {
  lines = &m->canon;
  n_ins = 1;
  no_changed = 1;
 }
 changed = no_changed ? 0 : (n_del < n_ins ? n_del : n_ins);
 brp_changed = (m->keeps && changed > m->keep) ? m->keep : changed;
 if (m->rec != NULL)
  buffer_rec_span(b, m->rec, y, n_del, n_ins, no_changed);
 if (out != NULL && nbrk_out != NULL)
  *nbrk_out = 0;
 if (rows == BUFFER_ROWS_REWRITE)
  buffer_brp_rewrite(b, y, n_del, n_ins, brk, nbrk, m);
 else
  buffer_brp_move(b, y, n_del, n_ins, brp_changed, lines, brk, nbrk, m, pocket, brk_out,
                  nbrk_out, step == E_BUFFER_STEP_REPLAY);
 ends_taken_out = buffer_line_ends_in(b, y, n_del);
 buffer_splice_markers(b, y, n_del, lines, n_ins, step, no_changed, m, &marker_map);
 if (m->rec != NULL && m->rec->change == 0)    /* a change record's replay notes its own */
  buffer_rec_markers_snapshot(b, m->rec, y, n_del);
 for (i = 0; i < n_del; i++)
 {
  if (m->rec != NULL)
   m->rec->old[i] = b->bf[y+i];
  else if (out != NULL)
   out[i] = b->bf[y+i];
  else
   free(b->bf[y+i].s);
 }
 old_mxlines = b->mxlines;
 delta = n_ins - n_del;
 if (old_mxlines - y - n_del > 0 && delta != 0)
  memmove(b->bf + y + n_ins, b->bf + y + n_del,
          (size_t)(old_mxlines - y - n_del) * sizeof(STRING));
 for (i = 0; i < n_ins; i++)
  b->bf[y+i] = lines[i];
 m->canon.s = NULL;             /* adopted, when it was made */
 b->mxlines = old_mxlines + delta;
 buffer_syntax_move(b, y, n_del, n_ins, old_mxlines);
 if (buffer_rows_told != NULL && !m->mapped)
  buffer_rows_told(b, y, n_del, n_ins);
 buffer_marks_move(b, y, n_del, n_ins, changed);
 buffer_markers_apply(b, &marker_map);
 if (m->rec != NULL)
  buffer_rec_markers_left(b, m->rec, y);
 if (buffer_keeps_history(b) && rows != BUFFER_ROWS_REWRITE)
  b->f->save += E_BUFFER_SAVE_PER_LINE * (n_del + n_ins);
 if (buffer_keeps_history(b))
  wpe_buffer_lines_moved(b, y, n_del, n_ins,
                         buffer_line_ends_in(b, y, n_ins) - ends_taken_out,
                         m->removed, m->nremoved, m->added, m->nadded);
 if (m->rec != NULL)
 {
  /* the rows this record leaves: a replay finds out whether they are still
     there, so it never puts its old rows over other text */
  if (step == E_BUFFER_STEP_NEW && (!no_changed || emptied) && !(m->rec->flags & E_UNDO_EOL) &&
      !b->step_same_text && buffer_splice_changed_nothing(b, m))
  {
   /* nothing for Ctrl-U to give back, so no step, and Ctrl-R keeps what it had;
      lines that trade places come with no_changed and keep theirs */
   e_buffer_record_free(m->rec);
   m->rec = NULL;
  }
  else if (buffer_paste_joins(b, m->rec) && buffer_paste_join_rec(b, b->ud, m->rec))
   m->rec = NULL;
  else
  {
   m->rec->rows_now = buffer_sum_rows(&b->bf[y], n_ins);
   m->rec->flags |= E_UNDO_SUMMED;
   buffer_record_link(b, m->rec);
   buffer_line_record_trace(b, m->rec);
   m->rec = NULL;
  }
 }
 else
  b->text_serial++;   /* a change no record names: a token handed out before is stale */
 wpe_buffer_trace("buffer splice y=%d del=%d ins=%d step=%s covered=%d", y, n_del,
                  n_ins, buffer_step_name(step), b->covered);
 buffer_splice_mem_free(m);
 buffer_syntax_flush(b);
}

/* The splice itself.  no_changed: no row of the span is a changed row (a
   buffer emptied, or the replay of such a record).  detach: the removed
   lines go to out[] with their rows instead of being freed or recorded. */
static int buffer_splice(BUFFER *b, int y, int n_del, STRING *lines, int n_ins,
                         const int *brk, int nbrk, WpeBufferStep step,
                         int no_changed, STRING *out, int *brk_out, int *nbrk_out)
{
 BufferSpliceMem m;
 int records, i;
 Undo *pocket;
 const void *newest;

 if (y < 0 || n_del < 0 || n_ins < 0 || y > b->mxlines)
  return(E_BUFFER_RANGE);
 if (y == b->mxlines && n_del > 0)
  return(E_BUFFER_RANGE);
 if (n_del > b->mxlines - y)
  n_del = b->mxlines - y;
 if (n_del == 0 && n_ins == 0)
  return(E_BUFFER_OK);
 if (!no_changed && out == NULL && n_del == n_ins)
 {
  for (i = 0; i < n_del && buffer_lines_equal(&b->bf[y+i], &lines[i]); i++)
   ;
  if (i == n_del)
  {
   for (i = 0; i < n_ins; i++)
    free(lines[i].s);
   return(E_BUFFER_OK);
  }
 }
 if (!buffer_lines_fit(b, y, lines, n_ins))
  return(E_BUFFER_RANGE);
 records = buffer_splice_records(b, step);
 pocket = buffer_splice_pocket(b, records);
 if (buffer_splice_prepare(b, y, n_del, n_ins, nbrk, records, out != NULL, pocket, &m) != E_BUFFER_OK)
 {
  e_buffer_shell_refused(b);
  return(E_BUFFER_NOMEM);
 }
 newest = buffer_lone_change_begin(b);
 buffer_splice_commit(b, y, n_del, lines, n_ins, brk, nbrk, step, no_changed, out,
                      brk_out, nbrk_out, pocket, BUFFER_ROWS_POSITIONAL, &m);
 buffer_lone_change_end(b, newest);
 return(E_BUFFER_OK);
}

/* ---- the rows of a line, wrapped again ---- */

static int buffer_line_from_bytes(BUFFER *b, const unsigned char *src, int n, int term,
                                  STRING *out);
static int buffer_copy_ends_line(BUFFER *b, int y, STRING *copy);
static void buffer_block_kind_pass(BUFFER *from, BUFFER *to);

/* The rows of a part of a line as the file reader would cut them, and the
   rows of the buffer they stand for. */
typedef struct {
 STRING *lines;
 int n, cap;
 int y, n_del;
} BufferSettle;

/* The bytes of a line on their way from its old rows to its new ones: at most
   a few rows of it at a time, so a long line needs no more room than a short
   one. */
typedef struct {
 unsigned char *s;
 int cap, from, fill;     /* the bytes read and not cut yet are s[from] to s[fill] */
 int y;                   /* the next row to read */
 int term;                /* the byte behind the last row read, once @ended */
 int ended;
} BufferSettleText;

/* Are the @n bytes at @s all printable ASCII, each drawn in one cell?  Then
   bytes count cells and no walk of the row is needed. */
static int buffer_bytes_are_plain(const unsigned char *s, int n)
{
 int i;

 for (i = 0; i < n; i++)
  if (s[i] < WPE_SHOWN_BLANK || s[i] >= WPE_SHOWN_DEL)
   return(0);
 return(1);
}

/* The fewest cells row @y is drawn in wherever it stands on a row: a tab
   counts one. */
static int buffer_row_least_cells(const BUFFER *b, int y)
{
 int len;
 const unsigned char *s = wpe_row_bytes(b, y, &len);

 if (wpe_row_is_latin1_text(b) || buffer_bytes_are_plain(s, len))
  return(len);
 return(wpe_bytes_end_col(s, len, 0, 1, 0));
}

/* Read rows until two new rows can be cut without reading on, or the line ends. */
static int buffer_settle_read(const BUFFER *b, BufferSettleText *t)
{
 const STRING *l;

 if (t->from > 0)
 {
  memmove(t->s, t->s + t->from, (size_t)(t->fill - t->from));
  t->fill -= t->from;
  t->from = 0;
 }
 while (!t->ended && t->fill <= 2 * E_BUFFER_ROW_TEXT_MAX(b))
 {
  l = &b->bf[t->y];
  if (e_buffer_bytes_reserve(&t->s, &t->cap, t->fill + l->len + 1) != E_BUFFER_OK)
   return(E_BUFFER_NOMEM);
  memcpy(t->s + t->fill, l->s, (size_t)l->len);
  t->fill += l->len;
  t->term = l->s[l->len];
  t->y++;
  t->ended = (t->term == WPE_WR || t->y >= b->mxlines);
 }
 return(E_BUFFER_OK);
}

/* The row a settle starts at when row @y is the first that changed: a row
   that goes on may now fit on the one above, and a short row above that one may
   take it too.  Rows further up keep their cut, since the reader looks no
   further ahead than one row. */
static int buffer_settle_top(const BUFFER *b, int y)
{
 int held;

 if (y <= 0 || wpe_row_ends_line(b, y - 1))
  return(y);
 held = buffer_row_least_cells(b, --y);
 while (y > 0 && !wpe_row_ends_line(b, y - 1) &&
        held + buffer_row_least_cells(b, y - 1) <= b->mx.x)
  held += buffer_row_least_cells(b, --y);
 return(y);
}

/* The old row that ends @at bytes into the line from row @w->y, when one from
   row @last on does: from there on the old rows are cut as the reader cuts
   them.  @old, @end: the old row looked at last and where it ends, kept from
   call to call.  Return: that row, or -1. */
static int buffer_settle_meets(const BUFFER *b, int at, int last, int *old, int *end)
{
 while (*end < at || (*end == at && !wpe_row_ends_line(b, *old) && *old + 1 < b->mxlines &&
                      (b->bf[*old + 1].len == 0 || *old < last)))
 {
  if (*old + 1 >= b->mxlines || wpe_row_ends_line(b, *old))
   return(-1);
  (*old)++;
  *end += b->bf[*old].len;
 }
 return(*end == at && *old >= last ? *old : -1);
}

/* Cut the line again from row @w->y on, until a new row ends where an old one
   from row @last on does, or the line ends. */
static int buffer_settle_cut(BUFFER *b, int last, BufferSettle *w, BufferSettleText *t)
{
 int seg, whole, at = 0, old = w->y, end = b->bf[w->y].len, meets = -1;
 WpeRowWidth width = e_buffer_row_width(b);

 do
 {
  if (buffer_settle_read(b, t) != E_BUFFER_OK)
   return(E_BUFFER_NOMEM);
  seg = e_buffer_wrap_cut(t->s + t->from, t->fill - t->from, width);
  whole = (seg == t->fill - t->from);
  if (w->n == w->cap)
  {
   STRING *more = buffer_realloc(w->lines, (size_t)(w->cap * 2 + 8) * sizeof(STRING));

   if (more == NULL)
    return(E_BUFFER_NOMEM);
   w->lines = more;
   w->cap = w->cap * 2 + 8;
  }
  if (buffer_line_from_bytes(b, t->s + t->from, seg, whole ? t->term : '\0', &w->lines[w->n]) !=
      E_BUFFER_OK)
   return(E_BUFFER_NOMEM);
  w->n++;
  t->from += seg;
  at += seg;
  if (!whole)
   meets = buffer_settle_meets(b, at, last, &old, &end);
 } while (!whole && meets < 0);
 w->n_del = (whole ? t->y : meets + 1) - w->y;
 return(E_BUFFER_OK);
}

/* Are there fewer new rows in @w than old ones, and only @left = 1 of them left
   for the @left_old?  That one stays in, to take the place of the rows that go:
   a splice that puts nothing in would be a deletion. */
static int buffer_settle_drops_rows(const BufferSettle *w, int left, int left_old)
{
 return(left == 1 && left_old > 1 && w->n < w->n_del);
}

/* Leave out the rows at both ends that are the buffer's own already. */
static void buffer_settle_trim(const BUFFER *b, BufferSettle *w)
{
 int k = 0;

 while (k < w->n && k < w->n_del && !buffer_settle_drops_rows(w, w->n - k, w->n_del - k) &&
        buffer_lines_equal(&b->bf[w->y + k], &w->lines[k]))
  free(w->lines[k++].s);
 w->y += k;
 w->n -= k;
 w->n_del -= k;
 memmove(w->lines, w->lines + k, (size_t)w->n * sizeof(STRING));
 while (w->n > 0 && w->n_del > 0 && !buffer_settle_drops_rows(w, w->n, w->n_del) &&
        buffer_lines_equal(&b->bf[w->y + w->n_del - 1], &w->lines[w->n - 1]))
 {
  free(w->lines[--w->n].s);
  w->n_del--;
 }
}

/* Every place of the window that a settle keeps on its byte itself; the
   markers go with the splice, so that its Undo record knows them. */
static const int BUFFER_SETTLE_MARKS[] = { E_BUFFER_MARK_BEGIN, E_BUFFER_MARK_END, E_BUFFER_MARK_FIND_A,
                                           E_BUFFER_MARK_FIND_E, E_BUFFER_MARK_ANCHOR,
                                           E_BUFFER_MARK_AUTO_INDENT };
#define BUFFER_SETTLE_WINDOW (sizeof BUFFER_SETTLE_MARKS / sizeof BUFFER_SETTLE_MARKS[0] + 1)
/* The places the key's newest record says it left. */
#define BUFFER_SETTLE_RECORD 8
#define BUFFER_SETTLE_POINTS (BUFFER_SETTLE_WINDOW + BUFFER_SETTLE_RECORD)

/* One place a settle keeps on its byte. */
typedef struct {
 POINT *p, was;
 int off;                 /* its byte from the settle's first row, -1 outside its rows */
 int ends;                /* it stays behind the last letter of a row, and does not go to the next */
 int spliced;             /* the splice moves it itself when it stands below the rows */
} BufferSettlePoint;

static void buffer_settle_point(BufferSettlePoint *at, POINT *p, int spliced)
{
 at->p = p;
 at->off = -1;
 at->ends = 0;
 at->spliced = spliced;
}

/* The places to keep: those of the window, and those of @grown, the record the
   settle's rows join (or NULL).  Return: how many. */
static int buffer_settle_points(BUFFER *b, const BufferSettle *w, Undo *grown, BufferSettlePoint *at)
{
 POINT end = {BUFFER_POS_UNSET, BUFFER_POS_UNSET};
 int i, k, n = 0;

 for (i = 0; i < (int)BUFFER_SETTLE_WINDOW - 1; i++)
  buffer_settle_point(&at[n++], buffer_mark_at(b, BUFFER_SETTLE_MARKS[i]),
                      BUFFER_SETTLE_MARKS[i] != E_BUFFER_MARK_ANCHOR);
 buffer_settle_point(&at[n++], &b->b, 0);
 if (at[1].p != NULL)
  end = *at[1].p;                   /* the end of the block, and the cursor there, stay behind its last letter */
 for (i = 0; grown != NULL && i < WPE_BLOCK_ENDS; i++)
 {
  buffer_settle_point(&at[n++], &grown->blk_left[i], 0);
  buffer_settle_point(&at[n++], &grown->blk_after[i], 0);
 }
 if (grown != NULL)
 {
  buffer_settle_point(&at[n++], &grown->caret_left, 0);
  buffer_settle_point(&at[n++], &grown->redo_at, 0);
  buffer_settle_point(&at[n++], &grown->start_fwd, 0);
  buffer_settle_point(&at[n++], &grown->end_fwd, 0);
 }
 for (k = 0; k < n; k++)
 {
  if (at[k].p == NULL)
   continue;
  at[k].was = *at[k].p;
  if (at[k].p->y < w->y || at[k].p->y >= w->y + w->n_del)
   continue;
  at[k].off = buffer_rows_offset(b->bf + w->y, at[k].p->y - w->y, at[k].p->x);
  at[k].ends = (at[k].p->x > 0 && at[k].p->y == end.y && at[k].p->x == end.x);
 }
 return(n);
}

/* The rows are in: each place onto its byte again. */
static void buffer_settle_points_back(BUFFER *b, const BufferSettle *w, BufferSettlePoint *at, int n)
{
 int k;

 for (k = 0; k < n; k++)
 {
  if (at[k].p == NULL)
   continue;
  if (at[k].off >= 0)
  {
   *at[k].p = buffer_rows_place(b->bf + w->y, w->n, b->mxlines - w->y - w->n, at[k].off, at[k].ends);
   at[k].p->y += w->y;
  }
  else if (!at[k].spliced && at[k].was.y >= w->y + w->n_del)
  {
   *at[k].p = at[k].was;
   at[k].p->y += w->n - w->n_del;
  }
 }
}

/* The newest record of the key, when it is of the line the rows @w are on: the
   settle is part of that change and no piece of its own, so an Undo and a Redo
   mark the same text as after a key that leaves no row to fill.  Else NULL. */
static Undo *buffer_settle_record(const BUFFER *b, const BufferSettle *w)
{
 Undo *rec = b->ud;
 int y, from, to;

 if (rec == NULL || rec->type != E_UNDO_LINES)
  return(NULL);
 from = rec->span < w->y ? rec->span + rec->n_new : w->y + w->n_del;
 to = rec->span < w->y ? w->y : rec->span;
 for (y = from; y < to; y++)
  if (wpe_row_ends_line(b, y))
   return(NULL);
 return(rec);
}

/* The rows of the text above and below those of @rec that the settle @w changes
   too join the ones the record gives back, as they stand: the opposite of
   buffer_change_trim.  Return: E_BUFFER_OK, or E_BUFFER_NOMEM with @rec as it was. */
static int buffer_change_grow(BUFFER *b, Undo *rec, const BufferSettle *w)
{
 int above = rec->span > w->y ? rec->span - w->y : 0;
 int under = rec->span + rec->n_new, below = w->y + w->n_del > under ? w->y + w->n_del - under : 0;
 int i, y, bytes = 0, made = 0, n = above + below;
 STRING *old = buffer_array(rec->n_old + n, sizeof(STRING));

 if (old == NULL)
  return(E_BUFFER_NOMEM);
 for (; made < n; made++)
 {
  y = made < above ? w->y + made : under + made - above;
  i = made < above ? made : rec->n_old + made;
  if (e_buffer_row_copy(b, y, &old[i]) != E_BUFFER_OK)
   break;
  if (made < above)
   bytes += old[i].nrc;
 }
 if (made < n)
 {
  while (--made >= 0)
   free(old[made < above ? made : rec->n_old + made].s);
  free(old);
  return(E_BUFFER_NOMEM);
 }
 if (rec->n_old > 0)
  memcpy(old + above, rec->old, (size_t)rec->n_old * sizeof(STRING));
 free(rec->old);
 rec->old = old;
 rec->n_old += n;
 rec->n_new += n;
 rec->span -= above;
 rec->at += bytes;
 for (i = 0; i < rec->nbrk; i++)
  rec->brk[i] += above;
 for (i = 0; i < rec->nmk; i++)
 {
  rec->mk_off[i] += bytes;
  if (rec->mk_to[i] != BUFFER_NO_PLACE)
   rec->mk_to[i] += bytes;
 }
 return(E_BUFFER_OK);
}

/* The settle's rows @w are in, and @rec covers them. */
static void buffer_settle_record_close(BUFFER *b, Undo *rec, const BufferSettle *w)
{
 rec->n_new += w->n - w->n_del;
 rec->rows_now = buffer_sum_rows(&b->bf[rec->span], rec->n_new);
 rec->flags |= E_UNDO_SUMMED;
 if (rec->mk_view != NULL)
  buffer_markers_get(b, rec->mk_view->after);
}

/* Put the new rows @w in for the old ones: in the record @grown the key made, or
   with NULL as one change of the open step.  The text is the same, so what stands
   on it stays on its byte, the modified mark counts nothing, and the lines of the
   file have not moved. */
static int buffer_settle_put(BUFFER *b, BufferSettle *w, Undo *grown)
{
 BufferSpliceMem m;
 BufferSettlePoint at[BUFFER_SETTLE_POINTS];
 int n, r, save = 0, records;
 Undo *pocket;

 if (grown != NULL)
  e_buffer_cover_begin(b, NULL);
 records = buffer_splice_records(b, E_BUFFER_STEP_NEW);
 pocket = buffer_splice_pocket(b, records);
 r = buffer_splice_prepare(b, w->y, w->n_del, w->n, 0, records, 0, pocket, &m);
 if (r == E_BUFFER_OK && grown != NULL && (r = buffer_change_grow(b, grown, w)) != E_BUFFER_OK)
  buffer_splice_mem_free(&m);
 if (r == E_BUFFER_OK)
 {
  m.rewrap = 1;
  n = buffer_settle_points(b, w, grown, at);
  if (b->f != NULL)
   save = b->f->save;
  buffer_splice_commit(b, w->y, w->n_del, w->lines, w->n, NULL, 0, E_BUFFER_STEP_NEW, 0, NULL, NULL,
                       NULL, pocket, BUFFER_ROWS_POSITIONAL, &m);
  if (b->f != NULL)
   b->f->save = save;
  buffer_settle_points_back(b, w, at, n);
 }
 if (grown != NULL)
  e_buffer_cover_end(b);
 if (r == E_BUFFER_OK && grown != NULL)
  buffer_settle_record_close(b, grown, w);
 return(r == E_BUFFER_OK ? E_BUFFER_OK : E_BUFFER_NOMEM);
}

static void buffer_key_step_open(BUFFER *b);

/* Settle the rows from @first to @last, which are on one line.  @of_key: the key's
   step may be closed already, and is opened again if there is a row to change. */
static int buffer_settle_line(BUFFER *b, int first, int last, int of_key)
{
 BufferSettle w;
 BufferSettleText t;
 Undo *grown = NULL;
 int r;

 memset(&w, 0, sizeof w);
 memset(&t, 0, sizeof t);
 w.y = t.y = buffer_settle_top(b, first);
 r = buffer_settle_cut(b, last, &w, &t);
 free(t.s);
 if (r == E_BUFFER_OK)
 {
  buffer_settle_trim(b, &w);
  if (w.n > 0 && of_key)
   grown = buffer_settle_record(b, &w);
  if (w.n > 0 && of_key && grown == NULL)
   buffer_key_step_open(b);
  if (w.n > 0)
   r = buffer_settle_put(b, &w, grown);
 }
 if (r != E_BUFFER_OK)
  e_buffer_lines_free(w.lines, w.n);
 else
  free(w.lines);
 return(r);
}

/**
 * e_wrap_settle - The rows from @first to @last were just made by a change:
 * wrap their text again as the file reader would.
 * @b: the user's text, the change's Undo step still open; @last: the last row
 * the change wrote.
 *
 * What the user gets: a paragraph fills its rows after a move, a copy or a
 * Return as it does when the file is opened again; no row ends early in the
 * middle of it.  The cursor, the block, the markers and the breakpoints stay
 * on their text, and the one Ctrl-U of the change gives the rows back as they
 * were.  Only the first and the last line of the rows can need it, since the
 * lines between came whole; and of a line only the rows up to the first that
 * ends where it did before.  Without memory the rows stay as the change left
 * them: the text is right all the same.
 * Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
int e_wrap_settle(BUFFER *b, int first, int last)
{
 int line, r = E_BUFFER_OK, r_first;

 if (last >= b->mxlines)
  last = b->mxlines - 1;
 if (first < 0 || first > last)
  return(E_BUFFER_OK);
 for (line = last; line > first && !wpe_row_ends_line(b, line - 1); line--)
  ;
 if (line > first)
 {
  r = buffer_settle_line(b, line, last, 0);
  for (last = first; !wpe_row_ends_line(b, last); last++)
   ;
 }
 r_first = buffer_settle_line(b, first, last, 0);
 return(r != E_BUFFER_OK ? r : r_first);
}

/**
 * e_buffer_splice - Replace n_del lines at y with n_ins new ones.
 * @b: the buffer; @y: the first line; @n_del: lines that go (clamped to the
 * end); @lines: the lines that come, adopted on success (the array stays the
 * caller's); @n_ins: how many; @brk: breakpoint rows to set, relative to y
 * (NULL for none); @nbrk: how many; @step: how the change counts for Ctrl-U.
 *
 * The one way the number of lines of a buffer changes.  The user's block,
 * breakpoints, colours and modified mark follow the lines, and Ctrl-U gives
 * back exactly what was there.  A buffer is never left without a line: the
 * owner adds an empty one.  A change of its own (a new step) to a window the
 * user cannot change is refused, and the status row says why.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM (nothing changed, the lines stay the
 * caller's), E_BUFFER_LOCKED (the same) or E_BUFFER_RANGE.
 */
int e_buffer_splice(BUFFER *b, int y, int n_del, STRING *lines, int n_ins,
                    const int *brk, int nbrk, WpeBufferStep step)
{
 if (step == E_BUFFER_STEP_NEW && e_buffer_change_refused(b))
  return(E_BUFFER_LOCKED);
 return(buffer_splice(b, y, n_del, lines, n_ins, brk, nbrk, step, 0, NULL, NULL, NULL));
}

/* Which of the @n rows of @lines hold the offsets @at (ascending) of their
   text: each row once in @brk.  Return: how many. */
static int buffer_rows_holding(const STRING *lines, int n, const int *at, int nat, int *brk)
{
 int i, row = 0, off = 0, nbrk = 0;

 for (i = 0; i < nat; i++)
 {
  while (row < n - 1 && at[i] >= off + lines[row].len)
   off += lines[row++].len;
  if (nbrk == 0 || brk[nbrk - 1] != row)
   brk[nbrk++] = row;
 }
 return(nbrk);
}

/**
 * e_buffer_splice_text - Replace @n_del rows at @y with the rows the file
 * reader makes of the @len bytes of @text.
 * @brk_at: the offsets of @text whose rows carry a breakpoint, ascending
 * (the array is overwritten); @nbrk: how many; @step: as for e_buffer_splice.
 *
 * What the user gets: a long line rewritten in one change, wrapped as it is
 * when the file is opened again, with its breakpoints, and one Ctrl-U that
 * gives the old rows back.
 * Return: as e_buffer_splice.
 */
int e_buffer_splice_text(BUFFER *b, int y, int n_del, const unsigned char *text, int len,
                         int *brk_at, int nbrk, WpeBufferStep step)
{
 WpeBufferPart part;
 STRING *lines;
 int n, r;

 part.s = text;
 part.n = len;
 lines = e_buffer_lines_from_parts(e_buffer_row_width(b), &part, 1, &n);
 if (n < 0)
  return(E_BUFFER_NOMEM);
 nbrk = buffer_rows_holding(lines, n, brk_at, nbrk, brk_at);
 r = e_buffer_splice(b, y, n_del, lines, n, brk_at, nbrk, step);
 if (r != E_BUFFER_OK)
  e_buffer_lines_free(lines, n);
 else
  free(lines);
 return(r);
}

/* A splice the editor makes on its own account through the calls below that
   take whole texts (its views, the clipboard a Copy fills, a tool's rewrite):
   not a command of the user's, so never refused for a window the user
   cannot change. */
static int buffer_editor_splice(BUFFER *b, int y, int n_del, STRING *lines, int n_ins,
                                WpeBufferStep step)
{
 return(buffer_splice(b, y, n_del, lines, n_ins, NULL, 0, step, 0, NULL, NULL, NULL));
}

/**
 * e_buffer_insert_room - Put an empty line at y with room for @bytes of text.
 *
 * A wrap makes the row its tail goes to with the memory the tail needs, so
 * memory that runs out is said before a byte of the user's text moves.
 * Return: as e_buffer_splice.
 */
int e_buffer_insert_room(BUFFER *b, int y, int bytes, WpeBufferStep step)
{
 STRING line;
 int r;

 if (buffer_row_alloc(b->mx.x, bytes, &line) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 r = e_buffer_splice(b, y, 0, &line, 1, NULL, 0, step);
 if (r != E_BUFFER_OK)
  free(line.s);
 return(r);
}

/**
 * e_buffer_insert_blank - Put an empty line at y.
 * Return: as e_buffer_splice.
 */
int e_buffer_insert_blank(BUFFER *b, int y, WpeBufferStep step)
{
 return(e_buffer_insert_room(b, y, 0, step));
}

/**
 * e_buffer_row_reserve - Make row @y hold @bytes bytes: its text, its line
 * break and the terminating zero.
 *
 * Every write that makes a row longer asks first, so what the user types
 * never lands past the row's memory.  A row that is short of room grows to
 * what is asked and no more, the new bytes zero, so a change over every row
 * of a large file costs the memory of its text.  The row's bytes may move: no
 * pointer into row @y is good afterwards.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the row as it was.
 */
int e_buffer_row_reserve(BUFFER *b, int y, int bytes)
{
 STRING *l = &b->bf[y];
 unsigned char *s;

 if (bytes <= l->room)
  return(E_BUFFER_OK);
 if ((s = buffer_realloc(l->s, (size_t)bytes)) == NULL)
  return(E_BUFFER_NOMEM);
 memset(s + l->room, 0, (size_t)(bytes - l->room));
 l->s = s;
 l->room = bytes;
 return(E_BUFFER_OK);
}

/**
 * e_buffer_row_trim - Give back the room row @y got for a wrap that did not
 * fill it, so a paragraph typed into stays as small as one read from a file.
 * A row that cannot shrink keeps its room.
 */
void e_buffer_row_trim(BUFFER *b, int y)
{
 STRING *l = &b->bf[y];
 int keep = E_BUFFER_ROW_BYTES(b->mx.x);
 unsigned char *s;

 if (keep < l->nrc + 1)
  keep = l->nrc + 1;
 if (l->room <= keep || (s = buffer_realloc(l->s, (size_t)keep)) == NULL)
  return;
 /* what a wrap moved down is still behind the row's end: a row is zero there */
 memset(s + l->nrc, 0, (size_t)(keep - l->nrc));
 l->s = s;
 l->room = keep;
}

/* In a debug or sanitizer build: the bytes copied into a row must not be its
   own, which the reserve may move. */
static void buffer_row_source_is_apart(const STRING *l, const unsigned char *s)
{
#if defined(DEBUG) || defined(WPE_BUILT_WITH_ASAN)
 assert((uintptr_t)s < (uintptr_t)l->s || (uintptr_t)s >= (uintptr_t)l->s + (size_t)l->room);
#else
 (void)l;
 (void)s;
#endif
}

/**
 * e_buffer_row_bytes_insert - Put the @n bytes of @s into row @y at column
 * @x: the rest of the row, its line break and its zero move right.
 *
 * The bytes typed land where the cursor was and the row stays a row.  @s must
 * not point into row @y.
 * Return: E_BUFFER_OK, E_BUFFER_RANGE for a place outside the row, or
 * E_BUFFER_NOMEM; only E_BUFFER_OK changes the row.
 */
int e_buffer_row_bytes_insert(BUFFER *b, int y, int x, const unsigned char *s, int n)
{
 STRING *l = &b->bf[y];
 int end = l->nrc;

 if (x < 0 || x > end || n < 0)
  return(E_BUFFER_RANGE);
 buffer_row_source_is_apart(l, s);
 if (e_buffer_row_reserve(b, y, end + n + 1) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 memmove(l->s + x + n, l->s + x, (size_t)(end - x + 1));
 memcpy(l->s + x, s, (size_t)n);
 buffer_line_measure(l);
 return(E_BUFFER_OK);
}

/**
 * e_buffer_row_bytes_put - Make row @y end in the @n bytes of @s, written
 * from column @at on.
 *
 * What a wrap moves down and what a deletion pulls up comes in this way, its
 * line break with it when @s holds one.  @s must not point into row @y.
 * Return: as e_buffer_row_bytes_insert.
 */
int e_buffer_row_bytes_put(BUFFER *b, int y, int at, const unsigned char *s, int n)
{
 STRING *l = &b->bf[y];

 if (at < 0 || at > l->nrc || n < 0)
  return(E_BUFFER_RANGE);
 buffer_row_source_is_apart(l, s);
 if (e_buffer_row_reserve(b, y, at + n + 1) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 memmove(l->s + at, s, (size_t)n);
 l->s[at + n] = '\0';
 buffer_line_measure(l);
 return(E_BUFFER_OK);
}

/**
 * e_buffer_row_byte_over - Write @c over the byte at column @x of row @y.
 *
 * What the user gets: a letter typed over another, and the old one back with
 * Undo.  No undo record is made here; the caller keeps one.
 * Return: E_BUFFER_OK, or E_BUFFER_RANGE with nothing written when the text
 * has no byte at that place (the line break of a row is one of its bytes).
 */
int e_buffer_row_byte_over(BUFFER *b, int y, int x, int c)
{
 if (y < 0 || y >= b->mxlines || x < 0 || x >= b->bf[y].nrc)
  return(E_BUFFER_RANGE);
 b->bf[y].s[x] = (unsigned char)c;
 buffer_line_measure(&b->bf[y]);
 return(E_BUFFER_OK);
}

/**
 * e_buffer_row_bytes_drop - Take the @n bytes at column @x out of row @y: the
 * rest of the row, its line break and its zero move left.
 *
 * What the user gets: Delete inside a row.  No undo record is made here, and
 * the marks are the caller's to move.
 * Return: E_BUFFER_OK, or E_BUFFER_RANGE with the row as it was when the
 * bytes are not all in it.
 */
int e_buffer_row_bytes_drop(BUFFER *b, int y, int x, int n)
{
 STRING *l;

 if (y < 0 || y >= b->mxlines)
  return(E_BUFFER_RANGE);
 l = &b->bf[y];
 if (x < 0 || n < 0 || x > l->nrc || n > l->nrc - x)
  return(E_BUFFER_RANGE);
 memmove(l->s + x, l->s + x + n, (size_t)(l->nrc - x - n + 1));
 buffer_line_measure(l);
 return(E_BUFFER_OK);
}

/**
 * e_buffer_rows_free - Give back the rows of a buffer that is being closed.
 */
void e_buffer_rows_free(BUFFER *b)
{
 e_buffer_lines_free(b->bf, b->mxlines);
 b->bf = NULL;
}

/**
 * e_buffer_delete_lines - Take n lines away from y (to the end at most).
 * Return: as e_buffer_splice.
 */
int e_buffer_delete_lines(BUFFER *b, int y, int n, WpeBufferStep step)
{
 if (y >= b->mxlines && y > 0)
  return(E_BUFFER_RANGE);
 return(e_buffer_splice(b, y, n, NULL, 0, NULL, 0, step));
}

/* Two runs of lines traded places: the markers @was, noted before, go with
   their own line, also when the two lines hold the same text. */
static void buffer_markers_swapped(BUFFER *b, const POINT *was, int y, int n_first, int n_second)
{
 SCHIRM *s;
 int n;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < E_MARKERS; n++)
 {
  s->pt[n] = was[n];
  if (was[n].y >= y && was[n].y < y + n_first)
   s->pt[n].y += n_second;
  else if (was[n].y >= y + n_first && was[n].y < y + n_first + n_second)
   s->pt[n].y -= n_first;
 }
 if (b->step_depth == 0)
  return;
 b->step_mk_named = 1;
 memset(&b->step_places, 0, sizeof b->step_places);
 b->step_places.top = y;
 b->step_places.rows_before = b->step_places.rows_after = n_first + n_second;
 b->step_places.swap_first = n_first;
 b->step_places.swap_second = n_second;
}

/**
 * e_buffer_markers_copied - Copies of the @n rows from row @y went in right
 * below them, inside the step the caller has open.
 * @b: the text.
 *
 * What the user gets: a marker set since on a copy stands at the same column
 * of the line that remains when Ctrl-U takes the copy away, and goes back to
 * the copy with Ctrl-R.
 */
void e_buffer_markers_copied(BUFFER *b, int y, int n)
{
 if (b->step_depth == 0)
  return;
 b->step_mk_named = 1;
 memset(&b->step_places, 0, sizeof b->step_places);
 b->step_places.top = y;
 b->step_places.rows_before = n;
 b->step_places.rows_after = 2 * n;
 b->step_places.copied = n;
}

/**
 * e_buffer_swap_runs - Let two runs of whole lines that follow each other
 * trade places.
 * @b: the buffer; @y: the first line of the first run; @n_first: its length;
 * @n_second: the length of the run after it; @step: how it counts for Ctrl-U.
 *
 * What Alt-Up and Alt-Down do: a line moves past its neighbour, and each line
 * keeps its breakpoint, which a change of the text under it would leave
 * behind.  The lines are exchanged as one splice, so one Ctrl-U puts both
 * runs back and the breakpoints with them.
 * A last line without a line break gets one in the same splice: it is a line
 * below or above another now, and memory refused leaves it as it was.
 * Return: as e_buffer_splice; E_BUFFER_RANGE for runs that are not there.
 */
int e_buffer_swap_runs(BUFFER *b, int y, int n_first, int n_second, WpeBufferStep step)
{
 int n = n_first + n_second, i, from, nbrk = 0, got, r;
 int *brk, *brp;
 STRING *lines, *swapped;
 POINT markers[E_MARKERS];

 if (n_first <= 0 || n_second <= 0 || y < 0 || y + n > b->mxlines)
  return(E_BUFFER_RANGE);
 buffer_markers_get(b, markers);
 lines = e_buffer_lines_copy(b, y, n, b, &got);
 if (lines == NULL)
  return(E_BUFFER_NOMEM);
 if (got != n)
 {
  e_buffer_lines_free(lines, got);
  return(E_BUFFER_RANGE);
 }
 swapped = buffer_array(n, sizeof(STRING));
 brk = buffer_array(n, sizeof(int));
 if (swapped == NULL || brk == NULL || buffer_copy_ends_line(b, y + n - 1, &lines[n - 1]) != E_BUFFER_OK)
 {
  free(swapped);
  free(brk);
  e_buffer_lines_free(lines, n);
  return(E_BUFFER_NOMEM);
 }
 memcpy(swapped, lines + n_first, (size_t)n_second * sizeof(STRING));
 memcpy(swapped + n_second, lines, (size_t)n_first * sizeof(STRING));
 free(lines);
 brp = buffer_brp(b);
 for (i = 0; brp != NULL && i < n; i++)
 {
  from = (i < n_second) ? y + n_first + i : y + i - n_second;
  if (brp_has(brp, from))
   brk[nbrk++] = i;
 }
 /* no row of the span keeps its breakpoint by place: every line brings its own */
 if (step == E_BUFFER_STEP_NEW && e_buffer_change_refused(b))
  r = E_BUFFER_LOCKED;
 else
  r = buffer_splice(b, y, n, swapped, n, brk, nbrk, step, 1, NULL, NULL, NULL);
 if (r != E_BUFFER_OK)
  e_buffer_lines_free(swapped, n);
 else
 {
  free(swapped);
  buffer_markers_swapped(b, markers, y, n_first, n_second);
 }
 free(brk);
 return(r);
}

/**
 * e_buffer_open_row - Give a character change a row at @y to write in.
 * @b: the buffer; @y: the row the change, or the record it replays, names.
 *
 * A character record names the row its text goes back to.  When the
 * deletion it records emptied the last row of the text, that row went with
 * it, and the record (or the change still running under its cover) names
 * the row just past the text.  The owner opens that row again, empty and
 * with no line break, before anything is written there: Undo of Ctrl-T on
 * the last word of a file puts the word back on its own line, instead of
 * into memory the row no longer has.  A row inside the text needs nothing.
 * The new row has no record of its own: the record of the change that
 * fills it takes it away again.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM (nothing changed), or E_BUFFER_RANGE
 * for any row further out, which no record can rightly name (traced,
 * nothing written).
 */
int e_buffer_open_row(BUFFER *b, int y)
{
 if (y >= 0 && y < b->mxlines)
  return(E_BUFFER_OK);
 if (y != b->mxlines || y == 0)
 {
  wpe_buffer_trace("buffer change past the text y=%d lines=%d", y, b->mxlines);
  return(E_BUFFER_RANGE);
 }
 return(e_buffer_insert_blank(b, y, E_BUFFER_STEP_COVERED));
}

/* Row @y would get @n bytes of text, more than a row holds: traced, so the
   refused change names it. */
static int buffer_too_wide(int y, int n)
{
 wpe_buffer_trace("buffer row too wide y=%d bytes=%d", y, n);
 return(E_BUFFER_RANGE);
}

/* A copy of `n` bytes of `src` as a line of the buffer, with `term` as the
   byte after them (WPE_WR or '\0').  More than a row's text is refused: a
   copy never loses bytes.  Return: E_BUFFER_OK, E_BUFFER_RANGE or
   E_BUFFER_NOMEM. */
static int buffer_line_from_bytes(BUFFER *b, const unsigned char *src, int n, int term,
                                  STRING *out)
{
 if (n > E_BUFFER_ROW_TEXT_MAX(b))
  return(buffer_too_wide(b->mxlines, n));
 if (n < 0)
  n = 0;
 if (buffer_row_alloc(b->mx.x, n, out) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 memcpy(out->s, src, (size_t)n);
 out->s[n] = (unsigned char) term;
 out->s[n + (term ? 1 : 0)] = '\0';
 buffer_line_measure(out);
 return(E_BUFFER_OK);
}

/* Is (y, x) the end of a row whose line goes on in the row below, or ends
   the text without a line break? */
static int buffer_at_soft_end(BUFFER *b, int y, int x)
{
 return(x == b->bf[y].len && b->bf[y].s[x] != WPE_WR);
}

/* Is row @y the last of the text, and without a line break? */
static int buffer_last_row_open(BUFFER *b, int y)
{
 return(y == b->mxlines - 1 && buffer_at_soft_end(b, y, b->bf[y].len));
}

/* @copy is a copy of row @y.  When that is the last row of the text and has no
   line break, the copy gets one: it goes where other lines are below it.
   Return: E_BUFFER_OK, or the refusal with the copy as it was. */
static int buffer_copy_ends_line(BUFFER *b, int y, STRING *copy)
{
 STRING ended;
 int r;

 if (!buffer_last_row_open(b, y))
  return(E_BUFFER_OK);
 if ((r = buffer_line_from_bytes(b, copy->s, copy->len, WPE_WR, &ended)) != E_BUFFER_OK)
  return(r);
 free(copy->s);
 *copy = ended;
 return(E_BUFFER_OK);
}

/**
 * buffer_split_soft_end - Enter at the end of a row without a line break:
 * the row gets its break and the row below, the rest of its line, becomes a
 * line of its own; no row is added.
 * @b: the buffer; @y: the row; @step: how it counts.
 *
 * A row of exactly Max. Columns bytes takes the break inside its own room,
 * so every byte stays.  Return: as e_buffer_splice.
 */
static int buffer_split_soft_end(BUFFER *b, int y, WpeBufferStep step)
{
 STRING head;
 int r;

 if ((r = buffer_line_from_bytes(b, b->bf[y].s, b->bf[y].len, WPE_WR, &head)) != E_BUFFER_OK)
  return(r);
 r = e_buffer_splice(b, y, 1, &head, 1, NULL, 0, step);
 if (r != E_BUFFER_OK)
  free(head.s);
 return(r);
}

/**
 * e_buffer_split_line - Break line y at column x: its tail becomes line y+1.
 * @step: how it counts; @head_term: E_BUFFER_HEAD_WR ends the head with a
 * line break (Enter), E_BUFFER_HEAD_OPEN leaves it open (a block inserts
 * the rest next).
 *
 * The line keeps its breakpoint; marks behind the column move with the tail.
 * At column 0 the empty line goes above and the whole line, its breakpoint
 * and its marks move down one.  Enter at the end of a row without a line
 * break gives the row its break and adds no row: the row below already is
 * the rest of the line.  Return: as e_buffer_splice.
 */
int e_buffer_split_line(BUFFER *b, int y, int x, WpeBufferStep step, int head_term)
{
 STRING pair[2];
 POINT *m[BUFFER_MARKS_MAX], moved[BUFFER_MARKS_MAX];
 int nm, i, r, term, tail_n, len;

 if (y < 0 || y >= b->mxlines || x < 0)
  return(E_BUFFER_RANGE);
 term = head_term == E_BUFFER_HEAD_WR ? WPE_WR : '\0';
 len = b->bf[y].len;
 if (x > len)
  x = len;
 if (!e_buffer_change_fits(b, y, x, 0, "split"))
  return(E_BUFFER_RANGE);
 if (head_term == E_BUFFER_HEAD_WR && buffer_at_soft_end(b, y, x))
  return(buffer_split_soft_end(b, y, step));
 if (x == 0)
 {
  if ((r = buffer_line_from_bytes(b, (const unsigned char *) "", 0, term, &pair[0])) != E_BUFFER_OK)
   return(r);
  r = e_buffer_splice(b, y, 0, pair, 1, NULL, 0, step);
  if (r != E_BUFFER_OK)
   free(pair[0].s);
  return(r);
 }
 tail_n = (int)strlen((char *) b->bf[y].s + x);   /* the text and its line break */
 if (len - x > E_BUFFER_ROW_TEXT_MAX(b))
  return(buffer_too_wide(y, len - x));
 if ((r = buffer_line_from_bytes(b, b->bf[y].s, x, term, &pair[0])) != E_BUFFER_OK)
  return(r);
 if (buffer_row_alloc(b->mx.x, len - x, &pair[1]) != E_BUFFER_OK)
 {
  free(pair[0].s);
  return(E_BUFFER_NOMEM);
 }
 memcpy(pair[1].s, b->bf[y].s + x, (size_t)tail_n);
 pair[1].s[tail_n] = '\0';
 buffer_line_measure(&pair[1]);
 nm = buffer_marks(b, m);
 for (i = 0; i < nm; i++)
  moved[i].y = -1;
 for (i = 0; i < nm; i++)
  if (m[i]->y == y && m[i]->x > x)
  {
   moved[i].x = m[i]->x - x;
   moved[i].y = y + 1;
  }
 r = e_buffer_splice(b, y, 1, pair, 2, NULL, 0, step);
 if (r != E_BUFFER_OK)
 {
  free(pair[0].s);
  free(pair[1].s);
  return(r);
 }
 for (i = 0; i < nm; i++)
  if (moved[i].y >= 0)
   *m[i] = moved[i];
 return(E_BUFFER_OK);
}

/**
 * e_buffer_detach_lines - Take n lines out of the buffer without freeing them.
 * @out: receives the lines; @brk_out: receives their breakpoint rows,
 * relative to y (room for n); @nbrk: receives how many.
 *
 * A block move's first half: the lines and their breakpoints leave to be
 * spliced in elsewhere, so nothing is freed twice and no breakpoint is lost.
 * Nothing is recorded.  Only a test of the owner calls it (tests/test_splice.c:802);
 * a block move of the editor detaches through the transaction
 * (buffer_txn_detach), and a block delete keeps the breakpoint of the line
 * whose rest goes on a wrapped row in its own record, not here.  Return: as
 * e_buffer_splice.
 */
int e_buffer_detach_lines(BUFFER *b, int y, int n, STRING *out, int *brk_out, int *nbrk)
{
 int zero = 0;

 if (nbrk == NULL)
  nbrk = &zero;
 if (y < 0 || n < 0 || y >= b->mxlines)
  return(E_BUFFER_RANGE);
 if (n > b->mxlines - y)
  n = b->mxlines - y;
 return(buffer_splice(b, y, n, NULL, 0, NULL, 0, E_BUFFER_STEP_COVERED, 1, out,
                      brk_out, nbrk));
}

/* ---- text ---- */

/* The bytes of line y before its end; a slot with no string has none. */
static size_t buffer_line_bytes(BUFFER *b, int y)
{
 if (b->bf[y].s == NULL || b->bf[y].len < 0)
  return(0);
 return((size_t)b->bf[y].len);
}

/**
 * e_buffer_to_text - The buffer's rows as text, one '\n' after every row.
 * Return: a malloc'd string the caller frees, or NULL.
 *
 * A dump of the rows as the buffer keeps them (a line folded over several
 * rows is several lines here), for the buffer owner's own unit test.  No
 * editor path uses it: text that leaves the editor is written by the
 * line-ending owner (e_eol_text), which joins a folded line.
 */
char *e_buffer_to_text(BUFFER *b)
{
 size_t cap = 1, used = 0, len;
 char *out;
 int y;

 for (y = 0; y < b->mxlines; y++)
  cap += buffer_line_bytes(b, y) + 1;
 if ((out = buffer_malloc(cap)) == NULL)
  return(NULL);
 for (y = 0; y < b->mxlines; y++)
 {
  len = buffer_line_bytes(b, y);
  if (len > 0)
   memcpy(out + used, b->bf[y].s, len);
  used += len;
  out[used++] = '\n';
 }
 out[used] = '\0';
 return(out);
}

/**
 * buffer_wrap_place_floor - The start of the place (a letter with the
 * accents typed after it, a flag, an emoji joined to the next) that covers
 * byte @at of @str, so a row is never cut inside one.
 *
 * A place longer than a row (accents without end on one letter) has to be
 * cut, and is cut between two of its characters.
 *
 * Return: that start, or @at when the row holds not even one character (a
 * row must hold something).
 */
static int buffer_wrap_place_floor(const char *str, int len, int at, int maxc)
{
 STRING piece = {0};
 int start, end;

 start = e_utf8_place_floor((const unsigned char *) str, len, at);
 if (start > 0 || start == at)
  return(start > 0 ? start : at);
 /* the place starts the row: the cut goes after it when the row holds it */
 end = e_utf8_place_end((const unsigned char *) str, 0, len);
 if (end > 0 && end <= maxc)
  return(end);
 piece.s = (unsigned char *) str;
 piece.len = len;
 start = buffer_glyph_floor(&piece, at);
 return(start > 0 ? start : at);
}

/* Where to break a piece of `len` bytes of str that does not fit in `maxc`
   columns: just after a blank or a dash, else before maxc, never inside a
   UTF-8 character and never inside a place (a letter with its accent, a
   flag).  Only the @len bytes of the piece are read. */
static int buffer_wrap_cut(const char *str, int len, int maxc)
{
 int brk = maxc, cut = maxc;

 while (brk > 0 && str[brk - 1] != ' ' && str[brk - 1] != '-')
  brk--;
 if (brk > 0)
  return(buffer_wrap_place_floor(str, len, brk, maxc));
 return(buffer_wrap_place_floor(str, len, cut, maxc));
}

/**
 * e_buffer_row_width - What a row of window @b may hold: Max. Columns cells,
 * drawn at its editor's tab stops.
 *
 * A help page counts a byte as a cell: its rows carry marks that take none.
 */
WpeRowWidth e_buffer_row_width(const BUFFER *b)
{
 WpeRowWidth w;

 w.cols = b->mx.x;
 w.tabn = buffer_tab_width(b);
 w.bytes_are_cells = wpe_row_is_latin1_text(b);
 return(w);
}

/* The bytes of the whole units at the start of @row that are drawn within
   @cols cells and are no more than @most. */
static int buffer_wrap_fit(const unsigned char *row, int len, int cols,
                           int tabn, int most)
{
 WpeRowUnit u;
 int at = 0, col = 0;

 while (at < len)
 {
  u.cells = 1;
  u.bytes = e_utf8_plain_letter(row + at, len - at);
  if (u.bytes == 0)
   wpe_bytes_unit_at(row, len, at, col, tabn, 0, &u);
  if (u.cells > cols - col || u.bytes > most - at)
   break;
  col += u.cells;
  at += u.bytes;
 }
 return(at);
}

/* The first unit of @row is wider than the row: it stays whole.  Only one
   with more bytes than a row may hold is cut, between two characters. */
static int buffer_wrap_alone(const unsigned char *row, int len, int tabn,
                             int most)
{
 WpeRowUnit u;
 int bytes = wpe_bytes_unit_at(row, len, 0, 0, tabn, 0, &u);

 if (bytes <= most)
  return(bytes);
 return(buffer_wrap_cut((const char *) row, len, most));
}

/**
 * e_buffer_wrap_cut - How many of the @len bytes at @row the first row of
 * them keeps, in a window @w wide.
 *
 * All of them when they are drawn within Max. Columns cells.  Else the row is
 * cut just after its last blank or dash in reach, else behind the last
 * character in reach: never inside a character, a letter and its marks or an
 * emoji sequence.  A single character wider than the row stays whole.
 *
 * The one wrap rule: typing past Max. Columns cuts a row where reading,
 * pasting and rewrapping a file cut it, so the user sees the same rows
 * however the text got there.
 * Return: the bytes the row keeps, at least 1 when @len is.
 */
int e_buffer_wrap_cut(const unsigned char *row, int len, WpeRowWidth w)
{
 int cols = w.cols < 1 ? 1 : w.cols, most = e_buffer_row_most(cols);
 int head = len <= cols ? len : cols + 1, fit;

 if (w.bytes_are_cells || buffer_bytes_are_plain(row, head))
  return(len <= cols ? len : buffer_wrap_cut((const char *) row, len, cols));
 fit = buffer_wrap_fit(row, len, cols, w.tabn, most);
 if (fit == len)
  return(len);
 if (fit > 0)
  return(buffer_wrap_cut((const char *) row, len, fit));
 return(buffer_wrap_alone(row, len, w.tabn, most));
}

/* Append one logical line to lines[*n], soft-wrapped at Max. Columns: every
   piece but the last ends without a line break, the last with last_term
   (WPE_WR, or '\0' for a line that goes on in the next).  A line that fits
   the width to the last cell is one row with its break. */
static int buffer_lines_push(STRING **lines, int *n, int *cap, WpeRowWidth w,
                             const char *str, int len, int last_term)
{
 int start = 0;

 do
 {
  int seg, hard;
  STRING *l;

  seg = e_buffer_wrap_cut((const unsigned char *) str + start, len - start, w);
  hard = (seg == len - start);
  if (*n == *cap)
  {
   STRING *tmp = buffer_realloc(*lines, (size_t)(*cap * 2 + 8) * sizeof(STRING));
   if (tmp == NULL)
    return(E_BUFFER_NOMEM);
   *lines = tmp;
   *cap = *cap * 2 + 8;
  }
  l = &(*lines)[*n];
  if (buffer_row_alloc(w.cols, seg, l) != E_BUFFER_OK)
   return(E_BUFFER_NOMEM);
  if (seg > 0)                  /* an empty line may come with no bytes at all */
   memcpy(l->s, str + start, (size_t)seg);
  if (hard)
   l->s[seg] = (unsigned char) last_term;
  buffer_line_measure(l);
  (*n)++;
  start += seg;
 } while (start < len);
 return(E_BUFFER_OK);
}

/**
 * e_buffer_rows_push - Append one line of text to @lines as the rows of a
 * buffer @w wide.
 * @lines, @n, @cap: the rows so far, their count and room, all updated;
 * @str, @len: the line's bytes, without its line break; @term: WPE_WR for
 * a line that ends with a break, '\0' for one that does not.
 *
 * The one wrap rule of the editor: a file read, a paste, a block moved and
 * a tool's rewrite all cut a long line into rows here, after the last blank
 * or dash that fits in Max. Columns, else at Max. Columns and never inside
 * a UTF-8 character.  Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the rows
 * pushed so far left in @lines for the caller to free.
 */
int e_buffer_rows_push(STRING **lines, int *n, int *cap, WpeRowWidth w,
                       const unsigned char *str, int len, int term)
{
 return(buffer_lines_push(lines, n, cap, w, (const char *) str, len, term));
}

/**
 * e_buffer_lines_from_text - Split text into lines of a buffer @w wide.
 * @n: receives the number of lines.
 *
 * Lines split on '\n'; a trailing '\n' only ends the last line; a line wider
 * than the buffer is soft-wrapped at a word boundary, as the file reader
 * does, so saving gives back the same bytes.  Return: lines the caller owns
 * until a splice adopts them (NULL with *n == 0 for empty text or no memory;
 * *n < 0 for no memory).
 */
STRING *e_buffer_lines_from_text(const char *text, WpeRowWidth w, int *n)
{
 STRING *lines = NULL;
 int cap = 0;
 const char *p = text ? text : "", *nl;

 *n = 0;
 while (*p)
 {
  nl = strchr(p, '\n');
  if (buffer_lines_push(&lines, n, &cap, w, p, nl ? (int)(nl - p) : (int)strlen(p),
                        WPE_WR) != E_BUFFER_OK)
  {
   e_buffer_lines_free(lines, *n);
   *n = -1;
   return(NULL);
  }
  if (!nl)
   break;
  p = nl + 1;
 }
 return(lines);
}

/**
 * e_buffer_lines_from_parts - Join runs of bytes into one line of a buffer
 * @w wide, soft-wrapped as the file reader wraps it.
 * @parts: the runs, in order; @nparts: how many; @n: receives the number of
 * lines.
 *
 * A block move builds the lines where two texts meet (the part of a line
 * before the cursor and the block's first line, the block's last line and
 * the rest of the line) from the bytes as they stand before anything
 * moves.  A line break that ends the last run ends the last line; without
 * one the last line goes on in the next, as a soft-wrapped line does.
 * Return: the lines, the caller's until a splice adopts them, or NULL with
 * *n < 0 when memory ran out.
 */
STRING *e_buffer_lines_from_parts(WpeRowWidth w, const WpeBufferPart *parts, int nparts, int *n)
{
 STRING *lines = NULL;
 char *joined;
 int cap = 0, total = 0, used = 0, i, term = '\0';

 *n = 0;
 for (i = 0; i < nparts; i++)
  if (parts[i].n > 0)
   total += parts[i].n;
 if ((joined = buffer_malloc((size_t)total + 1)) == NULL)
 {
  *n = -1;
  return(NULL);
 }
 for (i = 0; i < nparts; i++)
  if (parts[i].n > 0)
  {
   memcpy(joined + used, parts[i].s, (size_t)parts[i].n);
   used += parts[i].n;
  }
 if (used > 0 && (unsigned char) joined[used - 1] == WPE_WR)
 {
  term = WPE_WR;
  used--;
 }
 if (buffer_lines_push(&lines, n, &cap, w, joined, used, term) != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, *n);
  lines = NULL;
  *n = -1;
 }
 free(joined);
 return(lines);
}

/* Does a row end its line of text (a line break), or does the line go on in
   the row below (a soft-wrapped row)? */
static int buffer_row_ends_line(const STRING *row)
{
 return(row->len >= 0 && row->s[row->len] == WPE_WR);
}

/* The bytes of a row before its end. */
static int buffer_row_bytes(const STRING *row)
{
 if (row->s == NULL || row->len < 0)
  return(0);
 return(row->len);
}

/**
 * buffer_rows_rewrapped - @n rows as lines of a buffer @w wide.
 * @rows: the rows, in order; @has_row: for each, whether it carries a
 * breakpoint (NULL: none do); @n_out: receives the number of lines;
 * @brk: room for @n rows, receives the line each marked line of text
 * starts on (NULL when @has_row is); @nbrk: receives how many.
 *
 * Each line of text, its soft-wrapped rows joined, is wrapped again at the
 * new width as the file reader would wrap it, so text that goes into a
 * window of another width keeps every byte and every line break.  The last
 * row keeps its own end: without a line break it goes on in the row that
 * follows it.  Return: the lines, or NULL with *n_out < 0 when memory ran
 * out.
 */
static STRING *buffer_rows_rewrapped(const STRING *const *rows, const int *has_row, int n,
                                     WpeRowWidth w, int *n_out, int *brk, int *nbrk)
{
 STRING *lines = NULL;
 char *joined;
 int cap = 0, total = 0, used = 0, marked = 0, first, term, i;

 *n_out = 0;
 if (nbrk != NULL)
  *nbrk = 0;
 for (i = 0; i < n; i++)
  total += buffer_row_bytes(rows[i]);
 if ((joined = buffer_malloc((size_t)total + 1)) == NULL)
 {
  *n_out = -1;
  return(NULL);
 }
 for (i = 0; i < n; i++)
 {
  memcpy(joined + used, rows[i]->s, (size_t)buffer_row_bytes(rows[i]));
  used += buffer_row_bytes(rows[i]);
  if (has_row != NULL && has_row[i])
   marked = 1;
  if (!buffer_row_ends_line(rows[i]) && i < n - 1)
   continue;
  term = '\0';
  if (buffer_row_ends_line(rows[i]))
   term = WPE_WR;
  first = *n_out;
  if (buffer_lines_push(&lines, n_out, &cap, w, joined, used, term) != E_BUFFER_OK)
  {
   e_buffer_lines_free(lines, *n_out);
   free(joined);
   *n_out = -1;
   return(NULL);
  }
  if (marked && brk != NULL)
   brk[(*nbrk)++] = first;
  used = 0;
  marked = 0;
 }
 free(joined);
 return(lines);
}

/* Copies of n rows of src from row `from`, each as it is: the buffer they
   go to is as wide as src and every one of them fits its rows
   (buffer_rows_copy_whole). */
static STRING *buffer_lines_copy_as_they_are(BUFFER *src, int from, int n, BUFFER *dst)
{
 STRING *out = buffer_array(n, sizeof(STRING));
 int i;

 if (out == NULL)
  return(NULL);
 for (i = 0; i < n; i++)
 {
  if (e_buffer_line_copy(dst, &src->bf[from + i], &out[i]) != E_BUFFER_OK)
  {
   e_buffer_lines_free(out, i);
   return(NULL);
  }
  buffer_line_measure(&out[i]);
 }
 return(out);
}

/* Is a row one the wrap rule would leave whole in a window @w wide, ended by
   its line break or by the zero of a row whose line goes on below? */
static int buffer_row_within(const STRING *row, WpeRowWidth w)
{
 if (row->s == NULL || row->len < 0 || row->len > e_buffer_row_most(w.cols) ||
     e_buffer_wrap_cut(row->s, row->len, w) != row->len)
  return(0);
 return(row->s[row->len] == WPE_WR || row->s[row->len] == '\0');
}

/* Can n rows of src from row `from` go into dst as they are?  Only when
   both are as wide and every row already fits a row of dst: a row of
   Messages or of the assistant's pane may be wider than the window, and is
   wrapped again instead of losing its tail. */
static int buffer_rows_copy_whole(BUFFER *src, int from, int n, BUFFER *dst)
{
 int i;

 if (src->mx.x != dst->mx.x)
  return(0);
 for (i = 0; i < n; i++)
  if (!buffer_row_within(&src->bf[from + i], e_buffer_row_width(dst)))
   return(0);
 return(1);
}

/**
 * e_buffer_lines_copy - Copies of @n lines of @src from row @from, as lines
 * of @dst.
 * @n_out: receives how many lines the copy has.
 *
 * Block Copy and Paste put copies of the block's whole lines in, so the copy
 * does not change with later edits of the original and carries none of its
 * breakpoints.  Into a window of another width (Max. Columns changed between
 * the two windows' opening), or from a row wider than the window (a long
 * line of Messages or of the assistant's pane), each line of text is
 * wrapped again at the new width, so the paste keeps every byte and every
 * line break; it may then take more rows than it had.  Return: the lines,
 * the caller's until a splice adopts them, or NULL when memory ran out (or
 * for n <= 0).
 */
STRING *e_buffer_lines_copy(BUFFER *src, int from, int n, BUFFER *dst, int *n_out)
{
 const STRING **rows;
 STRING *out;
 int i;

 *n_out = 0;
 if (n <= 0)
  return(NULL);
 if (buffer_rows_copy_whole(src, from, n, dst))
 {
  out = buffer_lines_copy_as_they_are(src, from, n, dst);
  if (out != NULL)
   *n_out = n;
  return(out);
 }
 if ((rows = buffer_array(n, sizeof(STRING *))) == NULL)
  return(NULL);
 for (i = 0; i < n; i++)
  rows[i] = &src->bf[from + i];
 out = buffer_rows_rewrapped(rows, NULL, n, e_buffer_row_width(dst), n_out, NULL, NULL);
 free((void *) rows);
 if (*n_out < 0)
  *n_out = 0;
 return(out);
}

/* ---- a view's own lines at another width ---- */

/**
 * e_buffer_view_reflows - The rows of view @b from row @from on are lines the
 * editor said: they wrap again when the window gets another width.
 *
 * A row of a compiler or of a program is never marked and stays one row, so
 * the jump to the place it names reads it as it was printed.
 */
void e_buffer_view_reflows(BUFFER *b, int from)
{
 for (; from < b->mxlines; from++)
  b->bf[from].reflows = 1;
}

/* The bytes of the rows from @y to @last, which are one line, in *@text, whose
   room is *@cap.  Return: how many, or E_BUFFER_NOMEM. */
static int buffer_view_line_join(const BUFFER *b, int y, int last, unsigned char **text, int *cap)
{
 int i, total = 0, used = 0;

 for (i = y; i <= last; i++)
  total += buffer_row_bytes(&b->bf[i]);
 if (e_buffer_bytes_reserve(text, cap, total + 1) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 for (i = y; i <= last; i++)
 {
  memcpy(*text + used, b->bf[i].s, (size_t)buffer_row_bytes(&b->bf[i]));
  used += buffer_row_bytes(&b->bf[i]);
 }
 return(used);
}

/* The line of rows @y to @last joins @w, wrapped at @width, and @map notes
   where each of those rows went. */
static int buffer_view_line_wrap(const BUFFER *b, int last, int y, WpeRowWidth width, BufferSettle *w,
                                 unsigned char **text, int *cap, WpeRowMap *map)
{
 int len = buffer_view_line_join(b, y, last, text, cap), first = w->n, i, r, off = 0;

 if (len < 0)
  return(E_BUFFER_NOMEM);
 r = buffer_lines_push(&w->lines, &w->n, &w->cap, width, (const char *) *text, len,
                       buffer_row_ends_line(&b->bf[last]) ? WPE_WR : '\0');
 for (i = first; i < w->n; i++)
  w->lines[i].reflows = 1;
 if (r != E_BUFFER_OK)
  return(r);
 for (i = y; i <= last; i++)
 {
  map->to[i - w->y] = w->y + first + buffer_rows_place(w->lines + first, w->n - first, 0, off, 0).y;
  off += buffer_row_bytes(&b->bf[i]);
 }
 return(E_BUFFER_OK);
}

/* Row @y, which a program wrote, joins @w as it is, its bytes not copied. */
static int buffer_view_row_keep(const BUFFER *b, int y, BufferSettle *w, WpeRowMap *map)
{
 STRING *more;

 if (w->n == w->cap)
 {
  if ((more = buffer_realloc(w->lines, (size_t)(w->cap * 2 + 8) * sizeof(STRING))) == NULL)
   return(E_BUFFER_NOMEM);
  w->lines = more;
  w->cap = w->cap * 2 + 8;
 }
 map->to[y - w->y] = w->y + w->n;
 w->lines[w->n++] = b->bf[y];
 return(E_BUFFER_OK);
}

/* Free the rows of @rows that were made for a wrap, or that one took the place
   of; those of a program are the buffer's.  The array goes too. */
static void buffer_view_rows_drop(STRING *rows, int n)
{
 int i;

 for (i = 0; rows != NULL && i < n; i++)
  if (rows[i].reflows)
   free(rows[i].s);
 free(rows);
}

/* Are the rows of @w the buffer's as they stand? */
static int buffer_view_rows_stand(const BUFFER *b, const BufferSettle *w)
{
 int i;

 if (w->n != w->n_del)
  return(0);
 for (i = 0; i < w->n && w->lines[i].len == b->bf[w->y + i].len; i++)
  ;
 return(i == w->n);
}

/* Every row of the span of @w as it is at @width. */
static int buffer_view_rows_wrap(const BUFFER *b, WpeRowWidth width, BufferSettle *w, WpeRowMap *map)
{
 unsigned char *text = NULL;
 int y, last, cap = 0, r = E_BUFFER_OK;

 for (y = w->y; r == E_BUFFER_OK && y < w->y + w->n_del; y = last + 1)
 {
  last = y;
  if (!b->bf[y].reflows)
  {
   r = buffer_view_row_keep(b, y, w, map);
   continue;
  }
  while (last + 1 < w->y + w->n_del && b->bf[last + 1].reflows && !buffer_row_ends_line(&b->bf[last]))
   last++;
  r = buffer_view_line_wrap(b, last, y, width, w, &text, &cap, map);
 }
 free(text);
 return(r);
}

/* Put the rows of @w in for the old ones in one splice: the cursor, the mark
   and the markers stay on their bytes. */
static int buffer_view_rows_put(BUFFER *b, BufferSettle *w)
{
 BufferSettlePoint at[BUFFER_SETTLE_POINTS];
 BufferSpliceMem m;
 STRING *old = buffer_array(w->n_del, sizeof(STRING));
 int n;

 if (old == NULL)
  return(E_BUFFER_NOMEM);
 if (buffer_splice_prepare(b, w->y, w->n_del, w->n, 0, 0, 0, NULL, &m) != E_BUFFER_OK)
 {
  free(old);
  return(E_BUFFER_NOMEM);
 }
 m.rewrap = m.mapped = 1;
 n = buffer_settle_points(b, w, NULL, at);
 buffer_splice_commit(b, w->y, w->n_del, w->lines, w->n, NULL, 0, E_BUFFER_STEP_COVERED, 0, old, NULL,
                      NULL, NULL, BUFFER_ROWS_POSITIONAL, &m);
 buffer_settle_points_back(b, w, at, n);
 buffer_view_rows_drop(old, w->n_del);
 return(E_BUFFER_OK);
}

/**
 * e_buffer_view_rewrap - Wrap the lines the editor said in view @b again, for
 * a window that shows @cols cells of a row.
 * @map: receives where the rows went; its to is the caller's to free.
 *
 * What the user gets: a line said while the window was wide is read whole
 * when it is narrow, and fills the rows again when it is wide.  The rows of a
 * compiler or a program stay as printed.  All of it is one change, so a long
 * Messages costs one pass.
 * Return: 1 when rows changed, 0 when all stand as they did (@map is empty),
 * or E_BUFFER_NOMEM with the view as it was.
 */
int e_buffer_view_rewrap(BUFFER *b, int cols, WpeRowMap *map)
{
 WpeRowWidth width = e_buffer_row_width(b);
 BufferSettle w;
 int r, end = b->mxlines;

 memset(map, 0, sizeof *map);
 memset(&w, 0, sizeof w);
 if (cols > 0 && cols < width.cols)
  width.cols = cols;
 while (w.y < end && !b->bf[w.y].reflows)
  w.y++;
 while (end > w.y && !b->bf[end - 1].reflows)
  end--;
 w.n_del = end - w.y;
 if (w.n_del == 0)
  return(0);
 if ((map->to = buffer_array(w.n_del, sizeof(int))) == NULL)
  return(E_BUFFER_NOMEM);
 r = buffer_view_rows_wrap(b, width, &w, map);
 if (r == E_BUFFER_OK && !buffer_view_rows_stand(b, &w))
 {
  r = buffer_view_rows_put(b, &w);
  if (r == E_BUFFER_OK)
  {
   map->b = b;
   map->y = w.y;
   map->n_old = w.n_del;
   map->n_new = w.n;
   free(w.lines);
   return(1);
  }
 }
 buffer_view_rows_drop(w.lines, w.n);
 free(map->to);
 map->to = NULL;
 return(r);
}

/* ---- a change of several splices, whole or not at all ---- */

/* The second half of a move lands what its first half took out: no line of
   its own until then. */
#define BUFFER_TXN_NOT_LANDED (-1)

/* No item before this one, in the chain of a buffer's items. */
#define BUFFER_TXN_NO_ITEM (-1)

/* tests only: how many items the view looked at, and whether it looks at
   every one (the walk it had before the span shortcut) */
static long buffer_view_walked;
static int buffer_view_exact;

/**
 * e_buffer_test_view_walked - How many items the transaction's view looked
 * at since the last reset.
 *
 * Only the C test calls it: an Undo of many rows is linear when each row
 * costs a step or two, and a count shows that without a clock.
 */
long e_buffer_test_view_walked(int reset)
{
 long walked = buffer_view_walked;

 if (reset)
  buffer_view_walked = 0;
 return(walked);
}

/**
 * e_buffer_test_view_exact - Make the view look at every item (@on), as it
 * did before the span shortcut, so a test can compare the two answers.
 */
void e_buffer_test_view_exact(int on)
{
 buffer_view_exact = on;
}

/**
 * e_buffer_txn_begin - Start a change of several splices.
 * @t: on the caller's stack, for one change.
 */
void e_buffer_txn_begin(WpeBufferTxn *t)
{
 memset(t, 0, sizeof(*t));
 t->sp = t->sp_inline;
 t->cap = E_BUFFER_TXN_SPLICES;
 t->refused = E_BUFFER_OK;
}

/* The change is over (made or given back): slots it took memory for go
   back, and the inline ones serve again. */
static void buffer_txn_release(WpeBufferTxn *t)
{
 if (t->sp != t->sp_inline)
  free(t->sp);
 t->sp = t->sp_inline;
 t->cap = E_BUFFER_TXN_SPLICES;
 t->nsp = 0;
}

/* Room for one more slot: past the inline ones the slots move to memory of
   their own, twice as many each time.  Return: E_BUFFER_OK or
   E_BUFFER_NOMEM (the slots as they were). */
static int buffer_txn_grow(WpeBufferTxn *t)
{
 WpeBufferTxnSplice *more;
 int cap = t->cap * 2;

 if (t->nsp < t->cap)
  return(E_BUFFER_OK);
 if (t->sp == t->sp_inline)
 {
  if ((more = buffer_malloc((size_t)cap * sizeof(WpeBufferTxnSplice))) == NULL)
   return(E_BUFFER_NOMEM);
  memcpy(more, t->sp_inline, (size_t)t->nsp * sizeof(WpeBufferTxnSplice));
 }
 else if ((more = buffer_realloc(t->sp, (size_t)cap * sizeof(WpeBufferTxnSplice))) == NULL)
  return(E_BUFFER_NOMEM);
 t->sp = more;
 t->cap = cap;
 return(E_BUFFER_OK);
}

/* The first refusal is the one the change reports: later items are not
   prepared at all. */
static int buffer_txn_refuse(WpeBufferTxn *t, int why)
{
 if (t->refused == E_BUFFER_OK)
  t->refused = why;
 return(t->refused);
}

/* The transaction's view of buffer b: its line count as the items so far
   leave it.  Return: the entry, or NULL when the change already touches as
   many buffers as a transaction holds. */
static WpeBufferTxnBuffer *buffer_txn_buffer(WpeBufferTxn *t, BUFFER *b)
{
 WpeBufferTxnBuffer *e;
 int i;

 for (i = 0; i < t->nbuf; i++)
  if (t->buf[i].b == b)
   return(&t->buf[i]);
 if (t->nbuf == E_BUFFER_TXN_BUFFERS)
  return(NULL);
 e = &t->buf[t->nbuf++];
 memset(e, 0, sizeof(*e));
 e->b = b;
 e->lines = b->mxlines;
 e->last = BUFFER_TXN_NO_ITEM;
 return(e);
}

/* The buffer one more item changes.  Return: the entry, or NULL with the
   change refused. */
static WpeBufferTxnBuffer *buffer_txn_room(WpeBufferTxn *t, BUFFER *b)
{
 WpeBufferTxnBuffer *e;

 e = buffer_txn_buffer(t, b);
 if (e == NULL)
  buffer_txn_refuse(t, E_BUFFER_RANGE);
 return(e);
}

/* Is a splice of n_del lines at y a place in a buffer of `lines` lines? */
static int buffer_txn_in_range(int lines, int y, int n_del, int n_ins)
{
 if (y < 0 || n_del < 0 || n_ins < 0 || y > lines)
  return(0);
 return(!(y == lines && n_del > 0));
}

/* The rows a splice of n_del lines may take off the margin: all of them,
   since the items before it decide which lines stand there. */
static int buffer_txn_rows_bound(BUFFER *b, int n_del)
{
 if (buffer_brp(b) == NULL)
  return(0);
 return(n_del + 1);       /* the row below the span may stop being a line */
}

static int buffer_txn_is_move(const WpeBufferTxnSplice *sp);
static int buffer_txn_item_lines(const WpeBufferTxnSplice *sp);

/* One more item of its buffer: the span of the items so far takes it in,
   and the item keeps the span as it was before it, so the view can stop
   its walk at any item.  A row of the view, below the item in the walk, is
   moved by the item alone (neither inside it nor above it) from the row
   where the item ends in its own coordinates, which the items before it
   moved by their growth: clear_from keeps the largest such row, counted
   back to the rows of the view as they stand after every item. */
static void buffer_txn_span_join(WpeBufferTxn *t, WpeBufferTxnBuffer *e, WpeBufferTxnSplice *sp)
{
 WpeBufferTxnSpan *s = &e->span;
 int lines = buffer_txn_item_lines(sp);
 int end;

 sp->before = *s;
 sp->prev = e->last;
 s->growth += lines - sp->n_del;
 end = sp->y + lines - s->growth;
 if (sp->below_goes)
  end++;                /* the row below the item is one the view must walk to */
 if (s->items == 0 || sp->y < s->min_y)
  s->min_y = sp->y;
 if (s->items == 0 || end > s->clear_from)
  s->clear_from = end;
 if (buffer_txn_is_move(sp))
  s->moves = 1;
 s->items++;
 e->last = t->nsp;
}

static int buffer_txn_decide_below(WpeBufferTxn *t, WpeBufferTxnBuffer *e,
                                   const WpeBufferTxnSplice *sp, int lines_before);
static int buffer_txn_decide_above(WpeBufferTxn *t, WpeBufferTxnBuffer *e,
                                   const WpeBufferTxnSplice *sp);
static int buffer_txn_decide_rows(WpeBufferTxn *t, WpeBufferTxnBuffer *e, WpeBufferTxnSplice *sp);

/* Prepare one splice of the change in the next free slot: its memory is
   taken, its buffer's count moves on.  Return: E_BUFFER_OK or
   E_BUFFER_NOMEM (nothing kept). */
static int buffer_txn_take(WpeBufferTxn *t, WpeBufferTxnBuffer *e, WpeBufferTxnSplice *sp,
                           int nbrk)
{
 int records = 0, rows = buffer_txn_rows_bound(sp->b, sp->n_del);

 if (!sp->detach)
  records = buffer_splice_records(sp->b, sp->step);
 sp->pocket = NULL;
 if (!sp->detach && sp->kind != E_BUFFER_ITEM_REWRITE)
  sp->pocket = buffer_splice_pocket(sp->b, records);
 if (buffer_splice_take(sp->b, e->lines, sp->n_del, sp->n_ins, nbrk, rows, records,
                        sp->detach, &sp->m) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 sp->below_goes = buffer_txn_decide_below(t, e, sp, e->lines);
 sp->above_goes_on = buffer_txn_decide_above(t, e, sp);
 if (buffer_txn_decide_rows(t, e, sp) != E_BUFFER_OK)
 {
  buffer_splice_mem_free(&sp->m);
  return(E_BUFFER_NOMEM);
 }
 e->lines += sp->n_ins - sp->n_del;
 if (sp->m.need_canon)
  e->lines++;
 if (buffer_brp(sp->b) != NULL)
  e->brp_rows += nbrk;
 if (sp->pocket != NULL)
 {
  e->pocket = sp->pocket;
  e->pocket_rows += rows;
 }
 buffer_txn_span_join(t, e, sp);
 t->nsp++;
 return(E_BUFFER_OK);
}

/* The next free splice slot, set up for a splice of b at y.  It counts
   only once buffer_txn_take prepared it.  Return: the slot, or NULL when
   no memory was left for one more. */
static WpeBufferTxnSplice *buffer_txn_slot(WpeBufferTxn *t, BUFFER *b, int y, int n_del,
                                           int n_ins, WpeBufferStep step)
{
 WpeBufferTxnSplice *sp;

 if (buffer_txn_grow(t) != E_BUFFER_OK)
  return(NULL);
 sp = &t->sp[t->nsp];
 memset(sp, 0, sizeof(*sp));
 sp->b = b;
 sp->y = y;
 sp->n_del = n_del;
 sp->n_ins = n_ins;
 sp->step = step;
 sp->landed_from = BUFFER_TXN_NOT_LANDED;
 sp->kind = E_BUFFER_ITEM_SPLICE;
 return(sp);
}

/**
 * e_buffer_txn_splice - Add a splice to the change: at line @y, @n_del lines
 * go and @lines[0..@n_ins) come.
 * @t: the change; @b: the buffer; @step: how it counts for Ctrl-U (a block
 * operation passes E_BUFFER_STEP_COVERED: its own record replays it).
 *
 * @y is where the splice meets the buffer once the items before it have
 * committed.  The lines (array and strings) are the transaction's from now
 * on, whatever this returns: committed they are the buffer's, refused or
 * aborted they are freed.  Return: E_BUFFER_OK, E_BUFFER_NOMEM or
 * E_BUFFER_RANGE (the change is then refused as a whole).
 */
int e_buffer_txn_splice(WpeBufferTxn *t, BUFFER *b, int y, int n_del, STRING *lines,
                        int n_ins, WpeBufferStep step)
{
 WpeBufferTxnBuffer *e;
 WpeBufferTxnSplice *sp;

 if (t->refused != E_BUFFER_OK || (e = buffer_txn_room(t, b)) == NULL)
 {
  e_buffer_lines_free(lines, n_ins);
  return(t->refused);
 }
 if (!buffer_txn_in_range(e->lines, y, n_del, n_ins) || !buffer_lines_fit(b, y, lines, n_ins))
 {
  e_buffer_lines_free(lines, n_ins);
  return(buffer_txn_refuse(t, E_BUFFER_RANGE));
 }
 if (n_del > e->lines - y)
  n_del = e->lines - y;
 if (n_del == 0 && n_ins == 0)
 {
  free(lines);
  return(E_BUFFER_OK);
 }
 if ((sp = buffer_txn_slot(t, b, y, n_del, n_ins, step)) == NULL)
 {
  e_buffer_lines_free(lines, n_ins);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 sp->lines = lines;
 if (buffer_txn_take(t, e, sp, 0) != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, n_ins);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 return(E_BUFFER_OK);
}

/**
 * e_buffer_txn_splice_parts - Add a splice whose new lines are the runs of
 * bytes @parts joined (and soft-wrapped at the buffer's width).
 *
 * The bytes are copied now, so they may be read from lines a later item
 * changes.  Return: how many lines it puts in (one or more), or
 * E_BUFFER_NOMEM / E_BUFFER_RANGE as e_buffer_txn_splice.
 */
int e_buffer_txn_splice_parts(WpeBufferTxn *t, BUFFER *b, int y, int n_del,
                              const WpeBufferPart *parts, int nparts, WpeBufferStep step)
{
 STRING *lines;
 int n, r;

 if (t->refused != E_BUFFER_OK)
  return(t->refused);
 lines = e_buffer_lines_from_parts(e_buffer_row_width(b), parts, nparts, &n);
 if (n < 0)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 r = e_buffer_txn_splice(t, b, y, n_del, lines, n, step);
 if (r != E_BUFFER_OK)
  return(r);
 return(n);
}

/* When row @y is the last of the text and has no line break, @t gives it one. */
static int buffer_txn_end_line(WpeBufferTxn *t, BUFFER *b, int y, WpeBufferStep step)
{
 STRING *line;

 if (t->refused != E_BUFFER_OK || !buffer_last_row_open(b, y))
  return(t->refused);
 if ((line = buffer_array(1, sizeof(STRING))) == NULL)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 int r = buffer_line_from_bytes(b, b->bf[y].s, b->bf[y].len, WPE_WR, line);

 if (r != E_BUFFER_OK)
 {
  free(line);
  return(buffer_txn_refuse(t, r));
 }
 return(e_buffer_txn_splice(t, b, y, 1, line, 1, step));
}

/**
 * e_buffer_txn_repeat_lines - Add copies of the @n whole lines from row @from
 * of @b, put in at row @y of the same text, above or below them.
 *
 * What Duplicate Line does.  A last line without a line break gets one, and so
 * does its copy: two lines, not one.  All of it is one change, so memory refused
 * leaves the text as it was.  Return: as e_buffer_txn_copy_lines.
 */
int e_buffer_txn_repeat_lines(WpeBufferTxn *t, BUFFER *b, int y, int from, int n, WpeBufferStep step)
{
 STRING *lines;
 int k, r;

 if (buffer_txn_end_line(t, b, from + n - 1, step) != E_BUFFER_OK || n <= 0)
  return(t->refused);
 if ((lines = e_buffer_lines_copy(b, from, n, b, &k)) == NULL)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 if (buffer_copy_ends_line(b, from + n - 1, &lines[k - 1]) != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, k);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 r = e_buffer_txn_splice(t, b, y, 0, lines, k, step);
 return(r == E_BUFFER_OK ? k : r);
}

/**
 * e_buffer_txn_copy_lines - Add copies of @n lines of @src from row @from,
 * put in at row @y of @to.
 *
 * A copy carries no breakpoint.  Into a buffer of another width the copy is
 * wrapped again at that width (e_buffer_lines_copy).  Return: how many lines
 * it puts in (@n, or more when wrapped again), or E_BUFFER_NOMEM /
 * E_BUFFER_RANGE as e_buffer_txn_splice.
 */
int e_buffer_txn_copy_lines(WpeBufferTxn *t, BUFFER *to, int y, BUFFER *src, int from,
                            int n, WpeBufferStep step)
{
 STRING *lines;
 int k, r;

 if (t->refused != E_BUFFER_OK || n <= 0)
  return(t->refused);
 if ((lines = e_buffer_lines_copy(src, from, n, to, &k)) == NULL)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 r = e_buffer_txn_splice(t, to, y, 0, lines, k, step);
 if (r != E_BUFFER_OK)
  return(r);
 return(k);
}

/**
 * e_buffer_txn_delete_lines - Add the deletion of @n lines at @y.
 * Return: as e_buffer_txn_splice.
 */
int e_buffer_txn_delete_lines(WpeBufferTxn *t, BUFFER *b, int y, int n, WpeBufferStep step)
{
 return(e_buffer_txn_splice(t, b, y, n, NULL, 0, step));
}

/* The first half of a move: n lines of `from` at y leave with their
   breakpoint rows, into the slot's own hands. */
static int buffer_txn_detach(WpeBufferTxn *t, WpeBufferTxnBuffer *e, BUFFER *from, int y, int n)
{
 WpeBufferTxnSplice *sp = buffer_txn_slot(t, from, y, n, 0, E_BUFFER_STEP_COVERED);

 if (sp == NULL)
  return(E_BUFFER_NOMEM);
 sp->detach = 1;
 sp->out = buffer_array(n, sizeof(STRING));
 if (sp->out == NULL)
  return(E_BUFFER_NOMEM);
 if (buffer_brp(from) != NULL && (sp->brk_out = buffer_array(n, sizeof(int))) == NULL)
 {
  free(sp->out);
  return(E_BUFFER_NOMEM);
 }
 if (buffer_txn_take(t, e, sp, 0) != E_BUFFER_OK)
 {
  free(sp->out);
  free(sp->brk_out);
  return(E_BUFFER_NOMEM);
 }
 return(E_BUFFER_OK);
}

/* The second half of a move: the lines the detach in slot `half` took out
   land at y of `to`, each with its breakpoint. */
static int buffer_txn_land(WpeBufferTxn *t, WpeBufferTxnBuffer *e, BUFFER *to, int y, int n,
                           int half)
{
 WpeBufferTxnSplice *sp = buffer_txn_slot(t, to, y, 0, n, E_BUFFER_STEP_COVERED);

 if (sp == NULL)
  return(E_BUFFER_NOMEM);
 sp->landed_from = half;
 return(buffer_txn_take(t, e, sp, n));
}

/* Undo the preparation of the slot just taken: its memory goes back. */
static void buffer_txn_untake(WpeBufferTxn *t, WpeBufferTxnBuffer *e)
{
 WpeBufferTxnSplice *sp = &t->sp[--t->nsp];

 e->span = sp->before;
 e->last = sp->prev;
 e->lines -= sp->n_ins - sp->n_del;
 if (sp->m.need_canon)
  e->lines--;
 buffer_splice_mem_free(&sp->m);
 free(sp->out);
 free(sp->brk_out);
}

static int buffer_txn_view(WpeBufferTxn *t, BUFFER *b, int y, const STRING **line,
                           int *has_row);

/* The n lines that stand at row y of b once the items so far commit, built
   again as lines mx_x wide, with the line each breakpoint goes to in brk
   (room for n).  Return: the lines, or NULL with *n_out < 0 for no memory
   and *n_out == 0 for a row the view cannot read. */
static STRING *buffer_txn_rows_rebuilt(WpeBufferTxn *t, BUFFER *b, int y, int n,
                                       WpeRowWidth w, int *n_out, int *brk, int *nbrk)
{
 const STRING **rows = buffer_array(n, sizeof(STRING *));
 int *has_row = buffer_array(n, sizeof(int));
 STRING *lines = NULL;
 int i;

 *n_out = -1;
 if (rows != NULL && has_row != NULL)
 {
  for (i = 0; i < n; i++)
   if (buffer_txn_view(t, b, y + i, &rows[i], &has_row[i]) != E_BUFFER_OK)
    break;
  *n_out = 0;
  if (i == n)
   lines = buffer_rows_rewrapped(rows, has_row, n, w, n_out, brk, nbrk);
 }
 free((void *) rows);
 free(has_row);
 return(lines);
}

/* Give back what a rebuilt move took before its landing could be added:
   the detach just prepared and the rebuilt lines.  Return: the refusal. */
static int buffer_txn_rebuilt_drop(WpeBufferTxn *t, WpeBufferTxnBuffer *ef, STRING *lines,
                                   int k, int *brk, int why)
{
 buffer_txn_untake(t, ef);
 e_buffer_lines_free(lines, k);
 free(brk);
 return(buffer_txn_refuse(t, why));
}

/* A move between buffers of different widths: the lines leave @from as a
   detach does (their breakpoints with them) and copies built at @to's width
   land, each line of text carrying the breakpoint one of its rows had; the
   originals are freed when the copies land. */
static int buffer_txn_move_rebuilt(WpeBufferTxn *t, WpeBufferTxnBuffer *ef, BUFFER *from,
                                   int y_from, int n, BUFFER *to, int y_to)
{
 WpeBufferTxnBuffer *et;
 WpeBufferTxnSplice *sp;
 STRING *lines;
 int *brk, nbrk = 0, k, half = t->nsp;

 if ((brk = buffer_array(n, sizeof(int))) == NULL)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 lines = buffer_txn_rows_rebuilt(t, from, y_from, n, e_buffer_row_width(to), &k, brk, &nbrk);
 if (lines == NULL)
 {
  free(brk);
  if (k < 0)
   return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
  return(buffer_txn_refuse(t, E_BUFFER_RANGE));
 }
 if (buffer_txn_detach(t, ef, from, y_from, n) != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, k);
  free(brk);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 et = buffer_txn_buffer(t, to);
 if (et == NULL || !buffer_txn_in_range(et->lines, y_to, 0, k))
  return(buffer_txn_rebuilt_drop(t, ef, lines, k, brk, E_BUFFER_RANGE));
 if ((sp = buffer_txn_slot(t, to, y_to, 0, k, E_BUFFER_STEP_COVERED)) == NULL)
  return(buffer_txn_rebuilt_drop(t, ef, lines, k, brk, E_BUFFER_NOMEM));
 sp->landed_from = half;
 sp->lines = lines;
 sp->brk = brk;
 sp->nbrk = nbrk;
 if (buffer_txn_take(t, et, sp, nbrk) != E_BUFFER_OK)
  return(buffer_txn_rebuilt_drop(t, ef, lines, k, brk, E_BUFFER_NOMEM));
 return(k);
}

/* Must a move build its lines again at the width of @to instead of handing
   them over?  When the widths differ, and when they leave a view, whose
   rows may be wider than the window, for a buffer whose rows may not. */
static int buffer_move_rebuilds(const BUFFER *from, const BUFFER *to)
{
 if (from->mx.x != to->mx.x)
  return(1);
 return(!buffer_rows_bounded(from) && buffer_rows_bounded(to));
}

/**
 * e_buffer_txn_copy_lines_with_breakpoints - Add copies of @n whole lines of
 * @src from row @from, put in at row @y of @to, each line with the breakpoint
 * its row has once the items so far commit.
 * @step: how the splice counts for Ctrl-U.
 *
 * The first half of a move that keeps the rows it replaced: the lines are
 * copied here and the originals deleted by their own item, so each is a
 * record of rows.  A copy into a buffer of another width is wrapped again and
 * carries no breakpoint.  Return: how many lines it puts in, or E_BUFFER_NOMEM
 * / E_BUFFER_RANGE as e_buffer_txn_splice.
 */
int e_buffer_txn_copy_lines_with_breakpoints(WpeBufferTxn *t, BUFFER *to, int y, BUFFER *src,
                                             int from, int n, WpeBufferStep step)
{
 WpeBufferTxnBuffer *e;
 WpeBufferTxnSplice *sp;
 const STRING *line;
 STRING *lines;
 int *brk = NULL, nbrk = 0, k, i, has;

 if (t->refused != E_BUFFER_OK || n <= 0)
  return(t->refused);
 if ((lines = e_buffer_lines_copy(src, from, n, to, &k)) == NULL)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 if (k == n && buffer_brp(src) != NULL && buffer_brp(to) != NULL)
 {
  if ((brk = buffer_array(n, sizeof(int))) == NULL)
  {
   e_buffer_lines_free(lines, k);
   return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
  }
  for (i = 0; i < n; i++)
   if (buffer_txn_view(t, src, from + i, &line, &has) == E_BUFFER_OK && has)
    brk[nbrk++] = i;
 }
 if ((e = buffer_txn_room(t, to)) == NULL || !buffer_txn_in_range(e->lines, y, 0, k))
 {
  e_buffer_lines_free(lines, k);
  free(brk);
  return(buffer_txn_refuse(t, E_BUFFER_RANGE));
 }
 if ((sp = buffer_txn_slot(t, to, y, 0, k, step)) == NULL)
 {
  e_buffer_lines_free(lines, k);
  free(brk);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 sp->lines = lines;
 sp->brk = brk;
 sp->nbrk = nbrk;
 if (buffer_txn_take(t, e, sp, nbrk) != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, k);
  free(brk);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 return(k);
}

/**
 * e_buffer_txn_move_lines - Add a move of @n whole lines from row @y_from of
 * @from to row @y_to of @to (the same buffer or another).
 *
 * Each line changes hands once, with its breakpoint: none is copied, none
 * freed, so none can be lost or freed twice.  Into a buffer of another width
 * the lines are built again at that width instead (their breakpoints go with
 * them), since a line is as wide as the buffer that holds it.  @y_to is a
 * row of @to once the lines have left @from.  Return: how many lines land
 * (@n, or more when built again), or E_BUFFER_NOMEM / E_BUFFER_RANGE as
 * e_buffer_txn_splice.
 */
int e_buffer_txn_move_lines(WpeBufferTxn *t, BUFFER *from, int y_from, int n,
                            BUFFER *to, int y_to)
{
 WpeBufferTxnBuffer *ef, *et;
 int half;

 if (t->refused != E_BUFFER_OK || n <= 0)
  return(t->refused);
 if ((ef = buffer_txn_room(t, from)) == NULL)
  return(t->refused);
 if (y_from < 0 || y_from >= ef->lines)
  return(buffer_txn_refuse(t, E_BUFFER_RANGE));
 if (n > ef->lines - y_from)
  n = ef->lines - y_from;
 if (buffer_move_rebuilds(from, to))
  return(buffer_txn_move_rebuilt(t, ef, from, y_from, n, to, y_to));
 half = t->nsp;
 if (buffer_txn_detach(t, ef, from, y_from, n) != E_BUFFER_OK)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 if ((et = buffer_txn_buffer(t, to)) == NULL || !buffer_txn_in_range(et->lines, y_to, 0, n))
 {
  buffer_txn_untake(t, ef);
  return(buffer_txn_refuse(t, E_BUFFER_RANGE));
 }
 if (buffer_txn_land(t, et, to, y_to, n, half) != E_BUFFER_OK)
 {
  buffer_txn_untake(t, ef);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 return(n);
}

/* ---- the items a step of Undo or Redo is made of ---- */

/* Free what a prepared item holds that nobody adopted: its memory, the
   lines it would have put in (unless they are a record's or a move's), and
   a rewrite's shell and its copy of the rows. */
static void buffer_txn_item_free(WpeBufferTxnSplice *sp)
{
 buffer_splice_mem_free(&sp->m);
 free(sp->out);
 free(sp->brk_out);
 sp->out = NULL;
 sp->brk_out = NULL;
 if (sp->kind == E_BUFFER_ITEM_REWRITE)
 {
  e_buffer_shell_free(sp->shell);
  sp->shell = NULL;
  free((void *) sp->brk);
  sp->brk = NULL;
  return;
 }
 if (sp->landed_from != BUFFER_TXN_NOT_LANDED && sp->lines != NULL)
 {
  e_buffer_lines_free(sp->lines, sp->n_ins);     /* a rebuilt move's own lines */
  free((void *) sp->brk);
  sp->lines = NULL;
  sp->brk = NULL;
  return;
 }
 if (sp->lines_kept || sp->detach || sp->landed_from != BUFFER_TXN_NOT_LANDED)
  return;
 e_buffer_lines_free(sp->lines, sp->n_ins);
 free((void *) sp->brk);         /* the breakpoints a copy of lines brought, when it did */
 sp->brk = NULL;
}

/* Is a slot one half of a move?  Its lines are known only once the detach
   committed, so the view cannot see through it. */
static int buffer_txn_is_move(const WpeBufferTxnSplice *sp)
{
 return(sp->detach || sp->landed_from != BUFFER_TXN_NOT_LANDED);
}

/* How many lines an item leaves in its span: the canonical empty line of a
   buffer it empties counts as one. */
static int buffer_txn_item_lines(const WpeBufferTxnSplice *sp)
{
 if (sp->m.need_canon)
  return(1);
 return(sp->n_ins);
}

/* How many rows at the top of an item's span are changed rows, which keep
   the breakpoint the line there had: none for a rewrite (its rows are its
   brk[] alone), an emptied buffer, or a replay of one. */
static int buffer_txn_item_changed(const WpeBufferTxnSplice *sp)
{
 if (sp->kind == E_BUFFER_ITEM_REWRITE || sp->no_changed || sp->m.need_canon)
  return(0);
 if (sp->n_del < sp->n_ins)
  return(sp->n_del);
 return(sp->n_ins);
}

/* Line rel of an item's span once it commits. */
static const STRING *buffer_txn_item_line(const WpeBufferTxnSplice *sp, int rel)
{
 if (sp->m.need_canon)
  return(&sp->m.canon);
 return(&sp->lines[rel]);
}

/* Does an item set a breakpoint row on line rel of its span? */
static int buffer_txn_item_row(const WpeBufferTxnSplice *sp, int rel)
{
 if (sp->m.need_canon || buffer_brp(sp->b) == NULL)
  return(0);
 if (!buffer_brk_holds(sp->brk, sp->nbrk, rel, sp->n_ins))
  return(0);
 if (sp->kind == E_BUFFER_ITEM_REWRITE || sp->detach)
  return(1);
 /* as the commit: a row that goes on the row above takes no breakpoint */
 if (rel > 0)
  return(buffer_row_ends_line(&sp->lines[rel - 1]) || sp->lines[rel - 1].len == 0);
 return(!sp->above_goes_on);
}

/* The entry of b in the transaction, or NULL while no item changes it. */
static WpeBufferTxnBuffer *buffer_txn_entry(WpeBufferTxn *t, BUFFER *b)
{
 int i;

 for (i = 0; i < t->nbuf; i++)
  if (t->buf[i].b == b)
   return(&t->buf[i]);
 return(NULL);
}

/* The line count of b as the items so far leave it. */
static int buffer_txn_lines_now(WpeBufferTxn *t, BUFFER *b)
{
 WpeBufferTxnBuffer *e = buffer_txn_entry(t, b);

 if (e != NULL)
  return(e->lines);
 return(b->mxlines);
}

/* Can the walk stop before the items @span covers?  Then every one of them
   leaves row *y where it is, or every one moves it by the growth of them
   all; *y is moved here.  A half of a move never lets it stop: the view
   cannot read behind one. */
static int buffer_txn_span_settles(const WpeBufferTxnSpan *span, int *y)
{
 if (span->items == 0 || buffer_view_exact)
  return(span->items == 0);
 if (*y < span->min_y)
  return(1);
 if (span->moves || *y - span->growth < span->clear_from)
  return(0);
 *y -= span->growth;
 return(1);
}

/* The line at row y of b once every item prepared so far commits, and
   whether a breakpoint stands on it then.  Walks the items of b from the
   newest down, each moving y to where the line stood before it; a changed
   row keeps the breakpoint of the line below it in that walk.  The walk
   stops as soon as the items left cannot touch the row (all start below
   it) or only move it (all end above it), so the rows of one Undo, which
   lie in order, cost a step or two each.  Return:
   E_BUFFER_OK, or E_BUFFER_RANGE for a row past the end or behind a move. */
static int buffer_txn_view_from(WpeBufferTxn *t, BUFFER *b, int i, const WpeBufferTxnSpan *span,
                                int y, const STRING **line, int *has_row);

/* How deep the view is asking for a line to decide a breakpoint: the row
   above only needs its bytes, so that look does not apply the rule again
   (it would walk the items again for every row above, and again for those). */
static int buffer_view_depth;

static int buffer_txn_view(WpeBufferTxn *t, BUFFER *b, int y, const STRING **line,
                           int *has_row);

/* Whether row @y of @b begins a line in what the items of @t so far leave:
   the first row always does, any other when the row above ends its line. */
static int buffer_txn_row_begins_line(WpeBufferTxn *t, BUFFER *b, int y)
{
 const STRING *above;
 int has, r;

 if (y <= 0)
  return(1);
 buffer_view_depth++;
 r = buffer_txn_view(t, b, y - 1, &above, &has);
 buffer_view_depth--;
 return(r == E_BUFFER_OK && buffer_row_ends_line(above));
}

static int buffer_txn_view(WpeBufferTxn *t, BUFFER *b, int y, const STRING **line,
                           int *has_row)
{
 WpeBufferTxnBuffer *e = buffer_txn_entry(t, b);

 if (y < 0 || y >= buffer_txn_lines_now(t, b))
  return(E_BUFFER_RANGE);
 if (e == NULL)
  return(buffer_txn_view_from(t, b, BUFFER_TXN_NO_ITEM, NULL, y, line, has_row));
 return(buffer_txn_view_from(t, b, e->last, &e->span, y, line, has_row));
}

/* Is any breakpoint at stake for @b in @t: one on the margin now, or one an
   item puts there?  When none is, no row can lose one and the rules below are
   not asked. */
static int buffer_txn_breakpoints_at_stake(const WpeBufferTxnBuffer *e, BUFFER *b)
{
 const int *brp = buffer_brp(b);

 return(brp != NULL && (brp[0] > 0 || (e != NULL && e->brp_rows > 0)));
}

/* Decide, once, when item @sp is prepared, whether the row above its span
   goes on the one above that, as the items before it leave them: then the
   first row it puts in goes on too, and takes no breakpoint. */
static int buffer_txn_decide_above(WpeBufferTxn *t, WpeBufferTxnBuffer *e,
                                   const WpeBufferTxnSplice *sp)
{
 const STRING *l;
 int hr, goes = 0;

 if (sp->y <= 0 || sp->detach || sp->nbrk <= 0 || !buffer_txn_breakpoints_at_stake(e, sp->b))
  return(0);
 buffer_view_depth++;
 if (buffer_txn_view(t, sp->b, sp->y - 1, &l, &hr) == E_BUFFER_OK)
  goes = !buffer_row_ends_line(l);
 buffer_view_depth--;
 return(goes);
}

/* Decide, once, when item @sp is prepared, which of the rows it changes in
   place stop being a line (the row above it ended a line before and does not
   once the item's lines stand): one flag for each, kept with the item, so
   the view reads a flag and walks nothing.  The rows above are read as the
   items before it leave them, one look each, in order.  Nothing is decided
   while no breakpoint is at stake.  Return: E_BUFFER_OK or E_BUFFER_NOMEM. */
static int buffer_txn_decide_rows(WpeBufferTxn *t, WpeBufferTxnBuffer *e, WpeBufferTxnSplice *sp)
{
 const STRING *l;
 int changed = buffer_txn_item_changed(sp), rel, hr;

 if (changed <= 1 || sp->detach || sp->kind == E_BUFFER_ITEM_REWRITE ||
     !buffer_txn_breakpoints_at_stake(e, sp->b))
  return(E_BUFFER_OK);
 sp->m.goes = calloc((size_t) changed, 1);
 if (sp->m.goes == NULL)
  return(E_BUFFER_NOMEM);
 buffer_view_depth++;
 for (rel = 1; rel < changed; rel++)
  if (buffer_txn_view(t, sp->b, sp->y + rel - 1, &l, &hr) == E_BUFFER_OK)
   sp->m.goes[rel] = buffer_row_ends_line(l) &&
                     !buffer_row_ends_line(buffer_txn_item_line(sp, rel - 1));
 buffer_view_depth--;
 return(E_BUFFER_OK);
}

/* Decide, once, when item @sp is prepared, whether it makes the row just
   below its span stop being a line, as the commit does
   (buffer_row_below_stops_being_line).  @lines_before: the lines the buffer
   has before the item.  The item is not yet one of the items of @t, so the
   rows above its span are read as the items before it leave them. */
static int buffer_txn_decide_below(WpeBufferTxn *t, WpeBufferTxnBuffer *e,
                                   const WpeBufferTxnSplice *sp, int lines_before)
{
 const STRING *l;
 int lines = buffer_txn_item_lines(sp), above_old = 1, above_new, y_above, hr, r;

 if (sp->detach || !buffer_txn_breakpoints_at_stake(e, sp->b) ||
     (sp->m.rec == NULL && sp->step != E_BUFFER_STEP_REPLAY) ||
     sp->y + sp->n_del >= lines_before)
  return(0);
 y_above = sp->n_del > 0 ? sp->y + sp->n_del - 1 : sp->y - 1;
 buffer_view_depth++;
 if (y_above >= 0 && buffer_txn_view(t, sp->b, y_above, &l, &hr) == E_BUFFER_OK)
  above_old = buffer_row_ends_line(l);
 above_new = above_old;
 if (lines == 0)
 {
  r = sp->y > 0 ? buffer_txn_view(t, sp->b, sp->y - 1, &l, &hr) : E_BUFFER_RANGE;
  above_new = (r == E_BUFFER_OK) ? buffer_row_ends_line(l) : 1;
 }
 buffer_view_depth--;
 if (lines > 0)
 {
  l = buffer_txn_item_line(sp, lines - 1);
  above_new = buffer_row_ends_line(l) || l->len == 0;
 }
 return(above_old && !above_new);
}

/* The walk of buffer_txn_view from item @i (the newest to look at) with the
   span the items up to it make, for row @y as they leave it.  A row an item
   changed in place keeps its breakpoint unless it stops being a line, the
   rule the commit has (buffer_row_stops_being_line): the view asks for the
   row above as it stood before the item. */
static int buffer_txn_view_from(WpeBufferTxn *t, BUFFER *b, int i, const WpeBufferTxnSpan *span,
                                int y, const STRING **line, int *has_row)
{
 const STRING *found = NULL;
 WpeBufferTxnSplice *sp;
 int rel, row = 0, *brp, dropped = 0, kept = 0, below = 0;
 int stake = buffer_txn_breakpoints_at_stake(buffer_txn_entry(t, b), b);
 int y_now = y, adjacent = 0, above_ends = -1;

 sp = NULL;
 for (; i >= 0; i = sp->prev)
 {
  if (buffer_txn_span_settles(span, &y))
   break;
  buffer_view_walked++;
  sp = &t->sp[i];
  span = &sp->before;
  if (y < sp->y)
   continue;
  if (buffer_txn_is_move(sp))
  {
   wpe_buffer_trace("buffer txn view meets a move");
   return(E_BUFFER_RANGE);
  }
  if (y >= sp->y + buffer_txn_item_lines(sp))
  {
   if (y == sp->y + buffer_txn_item_lines(sp) && !dropped && sp->below_goes)
   {
    dropped = 1;           /* the row below the item stops being a line */
    kept = row;
    below = 1;
    if (!adjacent && !sp->m.need_canon && buffer_txn_item_lines(sp) > 0)    /* the last row of the item is the row above */
     above_ends = buffer_row_ends_line(buffer_txn_item_line(sp, buffer_txn_item_lines(sp) - 1));
   }
   adjacent = 1;           /* an item that is not the newest of the walk may rewrite the row above */
   y += sp->n_del - buffer_txn_item_lines(sp);
   continue;
  }
  rel = y - sp->y;
  if (found == NULL)
   found = buffer_txn_item_line(sp, rel);
  if (buffer_txn_item_row(sp, rel))
   row = 1;
  if (buffer_view_depth > 0 && rel < buffer_txn_item_changed(sp))
  {
   *line = found;          /* a look for the bytes of a line only: the newest item has them */
   *has_row = 0;
   return(E_BUFFER_OK);
  }
  if (stake && rel > 0 && !dropped && sp->m.goes != NULL && rel < buffer_txn_item_changed(sp) &&
      sp->m.goes[rel])
  {
   dropped = 1;            /* the row stops being a line: its breakpoint is away */
   kept = row;
  }
  if (rel >= buffer_txn_item_changed(sp))
  {
   *line = found;
   *has_row = dropped ? kept : row;
   return(E_BUFFER_OK);
  }
 }
 if (y < 0 || y >= b->mxlines)
  return(E_BUFFER_RANGE);
 if (found == NULL)
  found = &b->bf[y];
 brp = buffer_brp(b);
 if (brp != NULL && brp_has(brp, y))
  row = 1;
 *line = found;
 if (below && kept != row && buffer_view_depth == 0 &&
     (above_ends >= 0 ? above_ends : buffer_txn_row_begins_line(t, b, y_now)))
  dropped = 0;            /* the row below is a line again in what the change leaves */
 *has_row = dropped ? kept : row;
 return(E_BUFFER_OK);
}

/**
 * e_buffer_txn_line - The line at row @y of @b once the items of @t so far
 * commit, and whether a breakpoint stands on it then.
 * @line: receives the line, to be read at once: a later item's preparation
 * may move the buffer's table; @has_row: receives 1 or 0.
 *
 * The second record of an Undo step (the join of an Enter with
 * auto-indent) is replayed against what the first leaves, before anything
 * is made, so the step is made whole or not at all.
 * Return: E_BUFFER_OK, or E_BUFFER_RANGE for a row past the end or behind a
 * block move's item.
 */
int e_buffer_txn_line(WpeBufferTxn *t, BUFFER *b, int y, const STRING **line, int *has_row)
{
 return(buffer_txn_view(t, b, y, line, has_row));
}

/* The sum of the @n rows at row @y of @b as the items of @t so far leave
   them: what a record's rows_now is compared with.  Return: E_BUFFER_OK or
   E_BUFFER_RANGE for a row the view cannot read. */
static int buffer_sum_view(WpeBufferTxn *t, BUFFER *b, int y, int n, unsigned long long *out)
{
 unsigned long long h = buffer_sum_int(BUFFER_SUM_SEED, n);
 const STRING *l;
 int i, row;

 for (i = 0; i < n; i++)
 {
  if (buffer_txn_view(t, b, y + i, &l, &row) != E_BUFFER_OK)
   return(E_BUFFER_RANGE);
  h = buffer_sum_row(h, l);
 }
 *out = h;
 return(E_BUFFER_OK);
}

/* Are the rows a line record left no longer where it left them?  Putting
   its old rows over other rows would give back text that never was, so the
   replay is refused whole.  A record without a sum is traced and passes as
   it always did.  @lines: the rows the transaction's view holds. */
static int buffer_replay_rows_moved(WpeBufferTxn *t, BUFFER *b, const Undo *rec, int lines)
{
 unsigned long long sum;
 WpeBufferTxnBuffer *e;

 if (!(rec->flags & E_UNDO_SUMMED))
 {
  wpe_buffer_trace("buffer replay record without a sum n_new=%d", rec->n_new);
  return(0);
 }
 /* A change that rewrote the very rows the replay item before it just put
    back (Change All over one line, step after step) is read off that item:
    walking every item for every row would cost the square of the steps. */
 e = buffer_txn_entry(t, b);
 if (e != NULL && e->last != BUFFER_TXN_NO_ITEM)
 {
  const WpeBufferTxnSplice *sp = &t->sp[e->last];

  if (!buffer_txn_is_move(sp) && sp->lines != NULL && !sp->m.need_canon && sp->y == rec->span &&
      sp->n_ins == rec->n_new && sp->n_ins > 0)
  {
   if (buffer_sum_rows(sp->lines, rec->n_new) == rec->rows_now)
    return(0);
   wpe_buffer_trace("buffer replay rows moved span=%d", rec->span);
   b->replay_moved = 1;
   return(1);
  }
 }
 if (rec->span + rec->n_new <= lines && buffer_sum_view(t, b, rec->span, rec->n_new, &sum) ==
     E_BUFFER_OK && sum == rec->rows_now)
  return(0);
 wpe_buffer_trace("buffer replay rows moved span=%d", rec->span);
 b->replay_moved = 1;
 return(1);
}

/* The kind of change that undoes a change of kind @change. */
static int buffer_change_inverse_kind(int change)
{
 if (change == 'a')
  return('r');
 if (change == 'r')
  return('a');
 return(change);
}

/* Tag the inverse a replay of change record @rec will push on the other
   list: the same place, the two byte counts swapped, and the sum of the
   rows the replay puts back, which its own replay will look for. */
static void buffer_change_inverse_tag(Undo *inv, const Undo *rec)
{
 if (inv == NULL)
  return;
 inv->change = buffer_change_inverse_kind(rec->change);
 inv->at = rec->at;
 inv->n_out = rec->n_in;
 inv->n_in = rec->n_out;
 inv->start_back = rec->start_fwd;
 inv->end_back = rec->end_fwd;
 inv->start_fwd = rec->start_back;
 inv->end_fwd = rec->end_back;
 inv->rows_now = buffer_sum_rows(rec->old, rec->n_old);
 inv->flags |= E_UNDO_SUMMED;
 if (rec->flags & E_UNDO_BLOCK_KEPT)
 {
  inv->a = rec->blk_left[0];
  inv->e = rec->blk_left[1];
  inv->blk_left[0] = rec->a;
  inv->blk_left[1] = rec->e;
  inv->flags |= E_UNDO_BLOCK_KEPT;
 }
}

/**
 * e_buffer_txn_replay_lines - Add the replay of line record @rec: the lines
 * it keeps come back in place of the ones that stand there now.
 * @t: the step's change; @b: the buffer; @rec: an E_UNDO_LINES record.
 *
 * Its inverse, for the other list, is taken now with the rest; the record's
 * lines stay the record's until the commit, so a step refused for memory
 * leaves the record whole for the next try.  A record that carries the sum
 * of the rows it left is refused when those rows are not there (the user's
 * Undo then says so instead of giving back other text).
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE.
 */
int e_buffer_txn_replay_lines(WpeBufferTxn *t, BUFFER *b, Undo *rec)
{
 WpeBufferTxnBuffer *e;
 WpeBufferTxnSplice *sp;
 int n_del = rec->n_new;

 if (t->refused != E_BUFFER_OK || (e = buffer_txn_room(t, b)) == NULL)
  return(t->refused);
 if (rec->type != E_UNDO_LINES || !buffer_lines_fit(b, rec->span, rec->old, rec->n_old))
  return(buffer_txn_refuse(t, E_BUFFER_RANGE));
 if (!buffer_txn_in_range(e->lines, rec->span, rec->n_new, rec->n_old) ||
     buffer_replay_rows_moved(t, b, rec, e->lines))
 {
  if (rec->flags & E_UNDO_SUMMED)
   b->replay_moved = 1;
  return(buffer_txn_refuse(t, E_BUFFER_RANGE));
 }
 if (n_del > e->lines - rec->span)
  n_del = e->lines - rec->span;
 if ((sp = buffer_txn_slot(t, b, rec->span, n_del, rec->n_old, E_BUFFER_STEP_REPLAY)) == NULL)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 sp->kind = E_BUFFER_ITEM_REPLAY;
 sp->rec = rec;
 sp->lines = rec->old;
 sp->lines_kept = 1;
 sp->brk = rec->brk;
 sp->nbrk = rec->nbrk;
 sp->no_changed = (rec->flags & E_UNDO_EMPTIED) != 0;
 if (buffer_txn_take(t, e, sp, rec->nbrk) != E_BUFFER_OK)
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 if (rec->change != 0)
  buffer_change_inverse_tag(sp->m.rec, rec);
 return(E_BUFFER_OK);
}

/* The bytes a copy of line l keeps: through its terminating zero, never
   past the row's own room. */
static size_t buffer_line_kept_bytes(const STRING *l)
{
 int n = l->nrc + 1;

 if (n > l->room)
  n = l->room;
 if (n < 1)
  n = 1;
 return((size_t)n);
}

/* Do two lines hold the same bytes, through the terminating zero? */
static int buffer_lines_same_bytes(const STRING *l, const STRING *c)
{
 if (l->len != c->len || l->nrc != c->nrc)
  return(0);
 return(memcmp(l->s, c->s, buffer_line_kept_bytes(l)) == 0);
}

/* Is a char record ('a' 'r' 's' 'p') one a shell's inverse may be? */
static int buffer_record_is_char(int kind)
{
 return(kind == 'a' || kind == 'r' || kind == 's' || kind == 'p');
}

/* Is a record one a shell may hand over to the user's list: a char kind,
   or a line record ('R', a New Text longer than a row put in on the copy)
   whose old lines are rows of the shell's width, the buffer's? */
static int buffer_record_moves_from_shell(int kind)
{
 return(buffer_record_is_char(kind) || kind == E_UNDO_LINES);
}

/* Did the pieces on a shell record only char kinds and line records?  A
   block kind would replay against the user's buffer as something it is
   not. */
static int buffer_shell_records_replayable(BUFFER *shell)
{
 Undo *rec;

 for (rec = shell->ud; rec != NULL; rec = rec->next)
  if (!buffer_record_moves_from_shell(rec->type))
  {
   wpe_buffer_trace("buffer shell recorded %c", rec->type);
   return(0);
  }
 return(1);
}

/* Did the replay stay inside its span?  A shell holds one row above the
   span and one below (when they exist) as guards: a primitive that touched
   one went past the rows the span rule allows. */
static int buffer_txn_guards_hold(WpeBufferTxn *t, BUFFER *b, int y, int n_del,
                                  BUFFER *shell, int g_top, int g_bot)
{
 const STRING *l;
 int row;

 if (g_top && (buffer_txn_view(t, b, y - 1, &l, &row) != E_BUFFER_OK ||
               !buffer_lines_same_bytes(l, &shell->bf[0])))
  return(0);
 if (g_bot && (buffer_txn_view(t, b, y + n_del, &l, &row) != E_BUFFER_OK ||
               !buffer_lines_same_bytes(l, &shell->bf[shell->mxlines - 1])))
  return(0);
 return(1);
}

/* Can a shell's rows replace rows [y, y + n_del) of a buffer of `lines`
   lines?  The shell must be as wide (its lines are adopted), its guards
   must have rows to guard, and the replay must have stayed inside its
   span and recorded only char kinds.  Return: E_BUFFER_OK or
   E_BUFFER_RANGE, traced. */
static int buffer_txn_rewrite_check(WpeBufferTxn *t, BUFFER *b, int lines, int y, int n_del,
                                    BUFFER *shell, int g_top, int g_bot)
{
 if (shell == NULL || shell->mx.x != b->mx.x || g_top < 0 || g_top > 1 || g_bot < 0 ||
     g_bot > 1 || shell->mxlines - g_top - g_bot < 0 || (g_top && y == 0) ||
     (g_bot && y + n_del >= lines))
 {
  wpe_buffer_trace("buffer rewrite does not fit y=%d del=%d", y, n_del);
  return(E_BUFFER_RANGE);
 }
 if (!buffer_txn_guards_hold(t, b, y, n_del, shell, g_top, g_bot))
 {
  wpe_buffer_trace("buffer replay span overrun");
  return(E_BUFFER_RANGE);
 }
 if (!buffer_shell_records_replayable(shell))
  return(E_BUFFER_RANGE);
 if (!buffer_lines_fit(b, y, shell->bf + g_top, shell->mxlines - g_top - g_bot))
  return(E_BUFFER_RANGE);
 return(E_BUFFER_OK);
}

/* The rows of a rewrite, the transaction's own copy.  Return: E_BUFFER_OK
   (NULL for none) or E_BUFFER_NOMEM. */
static int buffer_rows_copy(const int *brk, int nbrk, int **out)
{
 *out = NULL;
 if (nbrk <= 0 || brk == NULL)
  return(E_BUFFER_OK);
 if ((*out = buffer_array(nbrk, sizeof(int))) == NULL)
  return(E_BUFFER_NOMEM);
 memcpy(*out, brk, (size_t)nbrk * sizeof(int));
 return(E_BUFFER_OK);
}

/* Refuse a rewrite before its slot counted: the shell and the copy of its
   rows go. */
static int buffer_txn_rewrite_refused(WpeBufferTxn *t, BUFFER *shell, int *rows, int why)
{
 e_buffer_shell_free(shell);
 free(rows);
 return(buffer_txn_refuse(t, why));
}

static void buffer_txn_rewrite_rows_on_lines(WpeBufferTxnSplice *sp);

/**
 * e_buffer_txn_rewrite - Add a rewrite: rows [@y, @y + @n_del) of @b become
 * the rows shell @shell holds between its guards.
 * @shell: a shell filled from @b (e_buffer_shell_fill) with the span plus
 * @g_top guard rows above and @g_bot below (0 or 1 each), on which a
 * replay ran; taken by the transaction whatever this returns; @brk: the
 * breakpoint rows the new lines carry, relative to @y; @nbrk: how many.
 *
 * The replay of a character record runs its primitive on a copy, so it
 * joins and wraps exactly as typing does; only when every record of the
 * step could be replayed that way does the user's text change, all at once,
 * with the inverses the replay recorded going to the other list.  A replay
 * that reached past its span (a guard changed) or recorded something other
 * than a character change is refused.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE.
 */
int e_buffer_txn_rewrite(WpeBufferTxn *t, BUFFER *b, int y, int n_del, BUFFER *shell,
                         int g_top, int g_bot, const int *brk, int nbrk)
{
 WpeBufferTxnBuffer *e;
 WpeBufferTxnSplice *sp;
 int *rows = NULL, r;

 if (t->refused != E_BUFFER_OK || (e = buffer_txn_room(t, b)) == NULL)
  return(buffer_txn_rewrite_refused(t, shell, NULL, t->refused));
 if (!buffer_txn_in_range(e->lines, y, n_del, 0))
  return(buffer_txn_rewrite_refused(t, shell, NULL, E_BUFFER_RANGE));
 if (n_del > e->lines - y)
  n_del = e->lines - y;
 r = buffer_txn_rewrite_check(t, b, e->lines, y, n_del, shell, g_top, g_bot);
 if (r != E_BUFFER_OK)
  return(buffer_txn_rewrite_refused(t, shell, NULL, r));
 if (buffer_rows_copy(brk, nbrk, &rows) != E_BUFFER_OK)
  return(buffer_txn_rewrite_refused(t, shell, NULL, E_BUFFER_NOMEM));
 sp = buffer_txn_slot(t, b, y, n_del, shell->mxlines - g_top - g_bot, E_BUFFER_STEP_COVERED);
 if (sp == NULL)
  return(buffer_txn_rewrite_refused(t, shell, rows, E_BUFFER_NOMEM));
 sp->kind = E_BUFFER_ITEM_REWRITE;
 sp->shell = shell;
 sp->g_top = g_top;
 sp->g_bot = g_bot;
 sp->lines = shell->bf + g_top;
 sp->no_changed = 1;
 sp->brk = rows;
 sp->nbrk = (rows != NULL) ? nbrk : 0;
 if (buffer_txn_take(t, e, sp, sp->nbrk) != E_BUFFER_OK)
  return(buffer_txn_rewrite_refused(t, shell, rows, E_BUFFER_NOMEM));
 buffer_txn_rewrite_rows_on_lines(sp);
 return(E_BUFFER_OK);
}

/* A breakpoint is on a line, never on a row that goes on the one above: the
   rows a rewrite puts in that go on take none, as the commit of a splice
   takes none for the rows it puts in (the rows kept are the item's own copy). */
static void buffer_txn_rewrite_rows_on_lines(WpeBufferTxnSplice *sp)
{
 int *rows = (int *) sp->brk, i, k = 0, rel;

 for (i = 0; rows != NULL && i < sp->nbrk; i++)
 {
  rel = rows[i];
  if (rel > 0 ? (buffer_row_ends_line(&sp->lines[rel - 1]) || sp->lines[rel - 1].len == 0)
              : !sp->above_goes_on)
   rows[k++] = rel;
 }
 if (rows != NULL)
  sp->nbrk = k;
}

/* After a replay: the cursor and the block go back to where the record
   saw them, inside the text. */
static void buffer_replay_view_back(BUFFER *b, Undo *rec)
{
 e_buffer_cursor_set(b, rec->b.y, rec->b.x);
 if (b->f != NULL && e_window_screen(b->f) != NULL)
 {
  buffer_block_close(b);
  e_window_screen(b->f)->mark_begin = rec->a;
  e_window_screen(b->f)->mark_end = rec->e;
  buffer_point_settle(b, &e_window_screen(b->f)->mark_begin);
  buffer_point_settle(b, &e_window_screen(b->f)->mark_end);
 }
}

/* ---- the replay of a change record: its marks by their bytes ---- */

/* The marks a change record's replay carries: the block's two ends, the
   find hit's two and the ten markers, by their place in buffer_marks(); not
   the pending auto-indent.  The cursor is not carried: every kind of change
   names where it ends up. */
#define BUFFER_CARRY_MAX (BUFFER_MARKS_MAX - 1)

typedef struct
{
 int n;
 int slot[BUFFER_CARRY_MAX];   /* which mark: its place in buffer_marks() */
 int off[BUFFER_CARRY_MAX];    /* its byte from the span, moved as the change moves it */
 int block_kept;               /* the block is as the change left it: a replay gives back
                                  the block as the change found it */
} BufferCarry;

/* Are the two block ends @p and @q the same places? */
static int buffer_block_same(const POINT *p, const POINT *q)
{
 return(p[0].x == q[0].x && p[0].y == q[0].y && p[1].x == q[1].x && p[1].y == q[1].y);
}

/**
 * buffer_change_block_note - Keep on change record @rec the block as the
 * change left it, next to the block it found (a and e).
 *
 * A byte offset cannot tell the end of a row that a Backspace took away
 * from the start of the row below it, so the mark that stood on the removed
 * row would come back one row lower.  With both blocks kept, Ctrl-U and
 * Ctrl-R give the block back exactly while nobody has moved it since.
 */
static void buffer_change_block_note(BUFFER *b, Undo *rec)
{
 if (buffer_block_get(b, rec->blk_left))
  rec->flags |= E_UNDO_BLOCK_KEPT;
}

/* Is the block of @b the one change record @rec left?  Read before a replay
   moves any mark. */
static int buffer_change_block_untouched(BUFFER *b, const Undo *rec)
{
 POINT now[WPE_BLOCK_ENDS];

 return((rec->flags & E_UNDO_BLOCK_KEPT) && buffer_block_get(b, now) &&
        buffer_block_same(now, rec->blk_left));
}

/* The replay has marked the text it brought back.  Was that the block the user
   had, from @begin to @end, before the change (Ctrl-K Y on it, a letter typed
   over it)?  Then he has it back.  Else the mark only shows what came back. */
static void buffer_replay_marks(BUFFER *b, const POINT *begin, const POINT *end)
{
 POINT now[WPE_BLOCK_ENDS], had[WPE_BLOCK_ENDS];

 had[0] = *begin;
 had[1] = *end;
 b->replay_marked = (buffer_block_get(b, now) && !buffer_block_same(now, had));
}

/**
 * e_buffer_block_sign_end - A key is done: when the block is only the mark an
 * Undo or Redo put on the text it brought back, and the cursor has left that
 * text, the mark ends.
 *
 * What the user gets: a block command works on a block they marked, or on what
 * just came back under the cursor, never on text far away that they did not
 * mark: Ctrl-U, Down, Duplicate Line copies the line the cursor is on.  Any block
 * the user sets is theirs and stays (buffer_block_close).
 * Return: 1 when the mark ended and the window is to be drawn, else 0.
 */
int e_buffer_block_sign_end(BUFFER *b)
{
 SCHIRM *s = b->f != NULL ? e_window_screen(b->f) : NULL;
 POINT begin, end;

 if (s == NULL || !s->block_sign)
  return(0);
 if (!buffer_point_before(&s->mark_begin, &s->mark_end))
 {
  s->block_sign = 0;                  /* its text is gone: nothing is marked */
  return(0);
 }
 begin = s->mark_begin;
 end = s->mark_end;
 if (begin.x == 0 && begin.y > 0 && !buffer_row_ends_line(&b->bf[begin.y - 1]))
 {
  begin.y--;                          /* the end of a wrapped row and the start of the next */
  begin.x = b->bf[begin.y].len;
 }
 if (end.y < b->mxlines - 1 && end.x >= b->bf[end.y].len && !buffer_row_ends_line(&b->bf[end.y]))
 {
  end.y++;                            /* are one place */
  end.x = 0;
 }
 if (!buffer_point_before(&b->b, &begin) && !buffer_point_before(&end, &b->b))
  return(0);
 e_buffer_block_between(b, E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
 return(1);
}

/* Put the block the change found back, when the replay found it as the change
   left it. */
static void buffer_change_block_restore(BUFFER *b, const Undo *rec, const BufferCarry *c)
{
 POINT found[WPE_BLOCK_ENDS];

 if (!c->block_kept)
  return;
 found[0] = rec->a;
 found[1] = rec->e;
 buffer_block_set(b, found);
}

/**
 * buffer_change_rows_block_back - The block a replay of change record @rec
 * gives back when the change moved whole rows and no byte.
 *
 * A Backspace that takes an empty row away is such a change: its replay
 * brings a row back with nothing in it, so there is no text of its own to
 * mark, and what the carry leaves is the block the user made after the
 * action, grown or shrunk by the row the key moved.  The user gets their
 * block back where they had it before the action (Undo) or where the action
 * left it (Redo), as the replay of a row record with no change bracket
 * (Ctrl-Y) always has, so a selection made after a join never grows over the
 * row an Undo brings back.
 */
static void buffer_change_rows_block_back(BUFFER *b, const Undo *rec)
{
 POINT found[WPE_BLOCK_ENDS];

 if (rec->n_in != 0 || rec->n_out != 0 || !(rec->flags & E_UNDO_BLOCK_KEPT))
  return;
 found[0] = rec->a;
 found[1] = rec->e;
 buffer_block_set(b, found);
}

/* How many bytes from the first byte of row @span position @p lies, a line
   break one byte. */
static int buffer_span_offset(const BUFFER *b, int span, const POINT *p)
{
 int off = p->x, y;

 for (y = span; y < p->y; y++)
  off += b->bf[y].nrc;
 return(off);
}

/* The place @offset bytes after the first byte of row @span: soft rows
   run into one another and a line break is one byte, so the same offset
   names the same byte whatever the wrap. */
static void buffer_span_point(BUFFER *b, int span, int offset, POINT *p)
{
 int y = span;

 if (offset >= 0 && span > 0 && span >= b->mxlines)
 {
  /* the row went and none stands after it: the text ends at the row above */
  y = b->mxlines - 1;
  offset = b->bf[y].len;
 }
 /* A negative offset names a byte of the rows above the span (a change that
    began in a row the record cut off its head): the end of that row, where
    its line break stood, never the start of a row below it. */
 while (offset < 0 && y > 0)
 {
  y--;
  offset += b->bf[y].nrc;
 }
 if (offset < 0)
  offset = 0;
 while (y < b->mxlines - 1 && offset >= b->bf[y].nrc)
 {
  offset -= b->bf[y].nrc;
  y++;
 }
 e_buffer_pos_set(b, p, y, offset);
}

/* Where byte @off of the span stands once record @rec's replay has taken
   its n_in bytes out at `at` and put its n_out back: a byte behind the
   change goes back by n_in and forward by n_out, never before `at`. */
static int buffer_carry_offset(const Undo *rec, int off)
{
 if (off <= rec->at)
  return(off);
 if (off >= rec->at + rec->n_in)
  return(off - rec->n_in + rec->n_out);
 return(rec->at);
}

/* Is @p on a row above those of record @rec, behind the place its change starts at?
   The record leaves out a row that reads the same after the change, though its last
   letters came up from below.  @off: receives the byte, negative as rec->at is. */
static int buffer_carry_above(const BUFFER *b, const Undo *rec, const POINT *p, int *off)
{
 int y;

 if (rec->at >= 0 || p->y < 0 || p->y >= rec->span)
  return(0);
 *off = p->x;
 for (y = p->y; y < rec->span; y++)
  *off -= b->bf[y].nrc;
 return(*off > rec->at);
}

/* Before the splice: read every carried mark that stands on the rows the
   replay replaces, as a byte offset moved as the change moves it. */
static void buffer_carry_take(BUFFER *b, const Undo *rec, BufferCarry *c)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, off, n = buffer_marks(b, m);

 c->n = 0;
 for (i = 0; i < n && c->n < BUFFER_CARRY_MAX; i++)
 {
  if (i == BUFFER_MARK_AI)
   continue;
  if (buffer_carry_above(b, rec, m[i], &off))
  {
   c->slot[c->n] = i;
   c->off[c->n++] = buffer_carry_offset(rec, off);
   continue;
  }
  if (m[i]->y < rec->span || m[i]->y > rec->span + rec->n_new)
   continue;
  if (m[i]->y == rec->span + rec->n_new &&    /* only a marker at the start of the row below */
      (i < BUFFER_MARK_FIRST_MARKER || m[i]->x != 0))
   continue;
  c->slot[c->n] = i;
  c->off[c->n++] = buffer_carry_offset(rec, buffer_span_offset(b, rec->span, m[i]));
 }
}

/* After the splice: put each carried mark on the byte it stands for in the
   rows that came back. */
static void buffer_carry_put(BUFFER *b, const Undo *rec, const BufferCarry *c)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i;

 buffer_marks(b, m);
 for (i = 0; i < c->n; i++)
  buffer_span_point(b, rec->span, c->off[i], m[c->slot[i]]);
}

/* After the replay of change record @rec: the carried marks are on their
   bytes, and the cursor and the block stand where the kind of change puts
   them.  A typed or overwritten change ends with the cursor at the change
   and the block as it was; a deletion or a replacement ends with the cursor
   behind the text that came back, the block on it; a change of whole rows
   alone has no text to mark and gives the block the record kept back. */
static void buffer_change_view_back(BUFFER *b, const Undo *rec, const BufferCarry *c)
{
 POINT blk[WPE_BLOCK_ENDS];

 buffer_carry_put(b, rec, c);
 buffer_change_block_restore(b, rec, c);
 buffer_block_close(b);
 if (rec->change == 'a' || rec->change == 'p')
 {
  if (rec->change == 'p' && b->replaying == E_BUFFER_REPLAY_REDO)
   e_buffer_cursor_set(b, rec->end_back.y, rec->end_back.x);     /* behind the letter, as the key left it */
  else
   e_buffer_cursor_set(b, rec->start_back.y, rec->start_back.x);
  buffer_change_rows_block_back(b, rec);
  return;
 }
 e_buffer_cursor_set(b, rec->end_back.y, rec->end_back.x);
 if (rec->n_out > 0)
 {
  blk[0] = rec->start_back;
  blk[1] = rec->end_back;
  buffer_block_set(b, blk);
  buffer_replay_marks(b, &rec->a, &rec->e);
  return;
 }
 buffer_change_rows_block_back(b, rec);
}

/* A replay of a change record counts what the change did, the bytes taken
   out and put in, toward the modified mark, not the rate of a line. */
static void buffer_change_save_fix(BUFFER *b, const Undo *rec, int lines_counted)
{
 if (!buffer_keeps_history(b))
  return;
 b->f->save += (rec->n_out + rec->n_in) - E_BUFFER_SAVE_PER_LINE * lines_counted;
}

/* The change of change record @rec is made, or its replay: of the markers
   noted on it (the byte each stood on before), keep those that the carry
   of a replay of @rec would put on another byte than that one, with the byte
   the change left each on.  A marker the carry brings back exactly needs no
   note, so the many keys that only type are left alone. */
static void buffer_change_markers_misplaced(BUFFER *b, Undo *rec)
{
 SCHIRM *s;
 int i, to, kept = 0;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  rec->nmk = 0;
 for (i = 0; i < rec->nmk; i++)
 {
  to = buffer_marker_place(b, rec->span, &s->pt[rec->mk_n[i]]);
  if (to == BUFFER_NO_PLACE || buffer_carry_offset(rec, to) == rec->mk_off[i])
   continue;
  rec->mk_n[kept] = rec->mk_n[i];
  rec->mk_off[kept] = rec->mk_off[i];
  rec->mk_to[kept++] = to;
 }
 rec->nmk = kept;
}

/* Record @rec keeps how the file of @b is written now; @whole: its byte
   order mark and its last line break too, not the line break style alone. */
static void buffer_rec_file_form_keep(Undo *rec, const BUFFER *b, int whole)
{
 rec->flags |= E_UNDO_EOL;
 rec->eol_back = b->eol;
 if (!whole)
  return;
 rec->flags |= E_UNDO_FILE_FORM;
 rec->bom_back = b->bom;
 rec->final_break_back = b->final_break;
}

/* The rows of record @rec are back: a record of a change of the line break
   style gives the style back too, one of a change of the whole file also the
   byte order mark and the last break, and its inverse keeps what it found. */
static void buffer_replay_eol_back(BUFFER *b, const Undo *rec, Undo *inverse)
{
 int whole = (rec->flags & E_UNDO_FILE_FORM) != 0;

 if (!(rec->flags & E_UNDO_EOL))
  return;
 if (inverse != NULL)
  buffer_rec_file_form_keep(inverse, b, whole);
 b->eol = rec->eol_back;
 if (!whole)
  return;
 b->bom = rec->bom_back;
 b->final_break = rec->final_break_back;
}

/** buffer_caret_inverse - The replay of @inverse ends where the change of @rec left the caret, and the other way round. */
static void buffer_caret_inverse(Undo *inverse, const Undo *rec)
{
 if (!(rec->flags & E_UNDO_CARET_LEFT))
  return;
 inverse->b = rec->caret_left;
 inverse->caret_left = rec->b;
 inverse->flags |= E_UNDO_CARET_LEFT;
}

/* Commit a replay item: the record's lines are the buffer's, its inverse
   is on the other list, the cursor and the block are where it saw them
   (a plain line record) or where its kind of change puts them (a change
   record, which also carries the marks by their bytes). */
static void buffer_txn_commit_replay(WpeBufferTxnSplice *sp)
{
 BUFFER *b = sp->b;
 Undo *rec = sp->rec;
 BufferCarry carry;
 Undo *inverse = sp->m.rec;
 unsigned standing = buffer_rec_markers_standing(b, rec);
 int lines_counted = sp->n_del + (sp->m.need_canon ? 1 : sp->n_ins);


 /* The record's cursor is only where the splice's mark move starts from: the
    rows it names are not the rows of the old text until the commit below
    has run, so it is set on a glyph by buffer_replay_view_back after it. */
 b->b = rec->b;
 carry.n = 0;
 carry.block_kept = 0;
 if (rec->change != 0)
 {
  buffer_carry_take(b, rec, &carry);
  carry.block_kept = buffer_change_block_untouched(b, rec);
  if (inverse != NULL)
   buffer_rec_markers_snapshot(b, inverse, rec->span, rec->n_new);
 }
 sp->m.in_place = (rec->flags & E_UNDO_EOL) != 0;
 buffer_splice_commit(b, sp->y, sp->n_del, sp->lines, sp->n_ins, sp->brk, sp->nbrk,
                      E_BUFFER_STEP_REPLAY, sp->no_changed, NULL, NULL, NULL, sp->pocket,
                      BUFFER_ROWS_POSITIONAL, &sp->m);
 buffer_replay_eol_back(b, rec, inverse);
 free(rec->old);
 rec->old = NULL;
 rec->n_old = 0;
 if (rec->change == 0)
 {
  buffer_rec_markers_put(b, rec, sp->y, standing);
  buffer_replay_view_back(b, rec);
 }
 else
 {
  buffer_change_save_fix(b, rec, lines_counted);
  buffer_change_view_back(b, rec, &carry);
  buffer_rec_markers_put(b, rec, sp->y, standing);
 }
 if (inverse == NULL)
  return;
 buffer_caret_inverse(inverse, rec);
 if (rec->change != 0)
  buffer_change_markers_misplaced(b, inverse);
 else
  buffer_rec_markers_left(b, inverse, sp->y);
}

/* The shell gave its span's lines away: the guards (and the span, when the
   buffer took its canonical line instead) are freed, and it holds none. */
static void buffer_shell_lines_given(BUFFER *shell, int g_top, int n_span, int adopted)
{
 int i;

 for (i = 0; i < shell->mxlines; i++)
  if (!adopted || i < g_top || i >= g_top + n_span)
   free(shell->bf[i].s);
 shell->mxlines = 0;
}

/* A mark a line record keeps, moved from a shell's rows to the buffer's:
   an unset mark stays unset. */
static void buffer_record_mark_from_shell(POINT *p, int off)
{
 if (p->y >= 0)
  p->y += off;
}

/* A record made on a shell, put on the buffer's rows: row 0 of the shell is
   row @off.  A line record moves its span and the block it saw with it, so
   its Ctrl-U puts the old rows back where the user's text has them. */
static void buffer_record_from_shell(Undo *rec, int off)
{
 e_buffer_record_at(rec, rec->b.y + off, rec->b.x);
 if (rec->type != E_UNDO_LINES)
 {
  /* Its blocks are the shell's rows and are not moved: its Undo carries
     the marks instead of giving back a block it cannot place. */
  rec->flags &= ~E_UNDO_BLOCK_KEPT;
  return;
 }
 rec->span += off;
 buffer_record_mark_from_shell(&rec->a, off);
 buffer_record_mark_from_shell(&rec->e, off);
 buffer_record_mark_from_shell(&rec->blk_left[0], off);
 buffer_record_mark_from_shell(&rec->blk_left[1], off);
 buffer_record_mark_from_shell(&rec->caret_left, off);
 if (rec->flags & E_UNDO_REDO_CURSOR)
  buffer_record_mark_from_shell(&rec->redo_at, off);
 if (rec->change == 0)
  return;
 buffer_record_mark_from_shell(&rec->start_back, off);
 buffer_record_mark_from_shell(&rec->end_back, off);
 buffer_record_mark_from_shell(&rec->start_fwd, off);
 buffer_record_mark_from_shell(&rec->end_fwd, off);
}

/* The inverses a replay or an action pushed in its shell move onto the
   user's buffer, oldest first, each its own record of the step the buffer
   is in, on the row of the buffer: row 0 of the shell is row @off. */
static void buffer_shell_records_move(BUFFER *shell, BUFFER *b, int off)
{
 Undo *rec, *next, *oldest = NULL;

 for (rec = shell->ud; rec != NULL; rec = next)
 {
  next = rec->next;
  rec->next = oldest;
  oldest = rec;
 }
 shell->ud = NULL;
 for (rec = oldest; rec != NULL; rec = next)
 {
  next = rec->next;
  rec->next = NULL;
  rec->flags &= ~(E_UNDO_MORE | E_UNDO_STEP_BLOCK | E_UNDO_BLOCK_AS_STEP);
  buffer_record_from_shell(rec, off);
  e_buffer_record_push(b, rec);
 }
}

/* The marks the replay set or kept in its shell, and its cursor, are the
   buffer's now, on its rows; a mark the shell does not hold stays where
   the commit moved it.  A mark past the end of its row is pulled inside as
   every replay does it: just after a line break is the start of the next
   row, so the block an Undo of a join marks still holds the line break. */
static void buffer_shell_marks_back(BUFFER *shell, BUFFER *b, int off)
{
 POINT *in[BUFFER_MARKS_MAX], *out[BUFFER_MARKS_MAX];
 int n_in = buffer_marks(shell, in), n_out = buffer_marks(b, out), i;

 for (i = 0; i < n_in && i < n_out; i++)
 {
  if (in[i]->y < 0)
   continue;
  out[i]->x = in[i]->x;
  out[i]->y = in[i]->y + off;
  buffer_mark_pull_inside(b, out[i]);
 }
 e_buffer_cursor_set(b, shell->b.y + off, shell->b.x);
}

/* Commit a rewrite item: the shell's span lines are the buffer's with the
   rows the replay left them, its inverses on the buffer's list, its marks
   and cursor the window's, the characters its primitives changed on the
   modified mark; then the shell is freed. */
static void buffer_txn_commit_rewrite(WpeBufferTxnSplice *sp)
{
 BUFFER *b = sp->b, *shell = sp->shell;
 int off = sp->y - sp->g_top, adopted = !sp->m.need_canon;

 buffer_splice_commit(b, sp->y, sp->n_del, sp->lines, sp->n_ins, sp->brk, sp->nbrk,
                      E_BUFFER_STEP_COVERED, 1, NULL, NULL, NULL, NULL, BUFFER_ROWS_REWRITE,
                      &sp->m);
 if (buffer_keeps_history(b))
  b->f->save += shell->f->save;
 buffer_shell_lines_given(shell, sp->g_top, sp->n_ins, adopted);
 buffer_shell_records_move(shell, b, off);
 buffer_shell_marks_back(shell, b, off);
 buffer_block_kind_pass(shell, b);
 e_buffer_shell_free(shell);
 sp->shell = NULL;
 free((void *) sp->brk);
 sp->brk = NULL;
}

/**
 * e_buffer_line_copy - A copy of line @src as a row of @b.
 * @out: receives the copy, the caller's until a splice adopts it.
 *
 * Its bytes through the terminating zero, its length and count kept, so a
 * shell's guard row can be compared byte for byte afterwards, and a case
 * change or a block copy starts from exactly the row the user sees.  A line
 * wider than a row of @b is copied whole, so no byte of it is lost; the
 * splice then says whether @b takes it.
 * Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
int e_buffer_line_copy(BUFFER *b, const STRING *src, STRING *out)
{
 size_t n = buffer_line_kept_bytes(src);

 if (buffer_row_alloc(b->mx.x, src->len, out) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 memcpy(out->s, src->s, n);
 out->len = src->len;
 out->nrc = src->nrc;
 if ((int)n <= src->nrc)
 {
  out->s[n - 1] = '\0';
  buffer_line_measure(out);
 }
 return(E_BUFFER_OK);
}

/**
 * e_buffer_row_copy - A copy of row @y of @b as a line of its own, for a
 * change that is made on the copy and spliced back in (the block's case).
 * @out: receives the copy, the caller's until a splice adopts it.
 * Return: E_BUFFER_OK or E_BUFFER_NOMEM.
 */
int e_buffer_row_copy(BUFFER *b, int y, STRING *out)
{
 return(e_buffer_line_copy(b, &b->bf[y], out));
}

/**
 * e_buffer_row_became_continuation - Row @y goes on the row above after a
 * join that left it standing (the joined line wrapped): it is no line, so a
 * breakpoint it held leaves the margin.
 *
 * The row is put back as a copy of itself by a splice that keeps no
 * breakpoint, so Ctrl-U, which brings the line back, brings its breakpoint
 * back, and the debugger is told as for any line that goes.  Marks, the
 * anchor and the modified count stay as they were.
 * Return: E_BUFFER_OK (also when the row held none) or E_BUFFER_NOMEM.
 */
int e_buffer_row_became_continuation(BUFFER *b, int y)
{
 BufferSpliceMem mem;
 STRING line;
 Undo *pocket;
 int *brp = buffer_brp(b);
 int records, save = 0;

 if (brp == NULL || y < 0 || y >= b->mxlines || !brp_has(brp, y))
  return(E_BUFFER_OK);
 if (e_buffer_row_copy(b, y, &line) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 records = buffer_splice_records(b, E_BUFFER_STEP_NEW);
 pocket = buffer_splice_pocket(b, records);
 if (buffer_splice_prepare(b, y, 1, 1, 0, records, 0, pocket, &mem) != E_BUFFER_OK)
 {
  free(line.s);
  return(E_BUFFER_NOMEM);
 }
 mem.keeps = 1;
 mem.keep = 0;
 if (buffer_keeps_history(b))
  save = b->f->save;
 buffer_splice_commit(b, y, 1, &line, 1, NULL, 0, E_BUFFER_STEP_NEW, 0, NULL, NULL, NULL,
                      pocket, BUFFER_ROWS_POSITIONAL, &mem);
 if (buffer_keeps_history(b))
  b->f->save = save;
 return(E_BUFFER_OK);
}

/**
 * e_buffer_margin_resize - Give the margin of window screen @s room for @ints
 * ints (its count and its rows), the one place the debugger's own code asks
 * for it, so the owner's note of the room is always true of the array.
 * Return: the margin, or NULL when memory ran out (the margin is as it was).
 */
#ifdef DEBUGGER
int *e_buffer_margin_resize(SCHIRM *s, int ints)
{
 int *tmp;

 if (s->brp != NULL && s->brp_room_for == s->brp && s->brp_room >= ints)
  return(s->brp);                /* room kept for a command's Undo is never given back */
 tmp = realloc(s->brp, (size_t) ints * sizeof(int));
 if (tmp == NULL)
  return(NULL);
 s->brp = tmp;
 s->brp_room_for = tmp;
 s->brp_room = ints;
 return(tmp);
}
#endif

/* How many of rows [y0, y0 + n) of b carry a breakpoint once the items of
   t commit.  Return: the count, or -1 for a row the view cannot read. */
static int buffer_view_rows(WpeBufferTxn *t, BUFFER *b, int y0, int n)
{
 const STRING *l;
 int i, row, count = 0;

 for (i = 0; i < n; i++)
 {
  if (buffer_txn_view(t, b, y0 + i, &l, &row) != E_BUFFER_OK)
   return(-1);
  count += row;
 }
 return(count);
}

/* The shell's block marks and last find are unset: a replay that leaves
   one unset leaves the user's where it was. */
static void buffer_shell_marks_unset(BUFFER *shell)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, n = buffer_marks(shell, m);

 for (i = 0; i < n; i++)
 {
  m[i]->x = -1;
  m[i]->y = -1;
 }
}

/**
 * e_buffer_shell_fill - Fill a fresh shell with copies of rows [@y0, @y0 + @n)
 * of @b as the items of @t leave them, with their breakpoint rows.
 * @shell: from e_buffer_shell_new, holding its one empty line; @t: the
 * change being prepared (no items: the buffer as it stands).
 *
 * A character Undo then replays its primitive on the copies, so a replay
 * refused for want of memory changes nothing the user has.  Every byte of
 * each line is copied, through its terminating zero, so a row the replay
 * did not touch compares equal afterwards.  The shell's marks start unset
 * and its modified count at zero, so what the replay counts there is what
 * the user's window counts once the rewrite commits.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM (the shell as it was) or
 * E_BUFFER_RANGE.
 */
int e_buffer_shell_fill(BUFFER *shell, WpeBufferTxn *t, BUFFER *b, int y0, int n)
{
 const STRING *l;
 STRING *lines;
 int *rows = NULL, nrows, i, row, r;

 if (!e_buffer_is_shell(shell) || n < 1)
  return(E_BUFFER_RANGE);
 if ((nrows = buffer_view_rows(t, b, y0, n)) < 0)
  return(E_BUFFER_RANGE);
 if (buffer_brp(shell) == NULL)
  nrows = 0;
 if ((lines = buffer_array(n, sizeof(STRING))) == NULL)
  return(E_BUFFER_NOMEM);
 if (nrows > 0 && (rows = buffer_array(nrows, sizeof(int))) == NULL)
 {
  free(lines);
  return(E_BUFFER_NOMEM);
 }
 for (i = 0, nrows = 0; i < n; i++)
 {
  buffer_txn_view(t, b, y0 + i, &l, &row);
  if (e_buffer_line_copy(shell, l, &lines[i]) != E_BUFFER_OK)
  {
   e_buffer_lines_free(lines, i);
   free(rows);
   return(E_BUFFER_NOMEM);
  }
  if (row && rows != NULL)
   rows[nrows++] = i;
 }
 r = buffer_splice(shell, 0, shell->mxlines, lines, n, rows, nrows, E_BUFFER_STEP_COVERED, 1,
                   NULL, NULL, NULL);
 free(rows);
 if (r != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, n);
  return(r);
 }
 free(lines);
 buffer_shell_marks_unset(shell);
 shell->f->save = 0;                /* the copies are no change of the user's */
 return(E_BUFFER_OK);
}

/**
 * e_buffer_txn_record - The undo record of the operation, reserved with
 * the rest of the change.
 * @kind: 'c', 'v', 'd' and the like.
 *
 * An operation that could not be undone is not made: the record is taken
 * before anything moves.  After a commit it is the caller's to fill and to
 * push (e_buffer_record_push, which takes no memory); a refused or aborted
 * change frees it.  Return: the record, or NULL with the change refused.
 */
Undo *e_buffer_txn_record(WpeBufferTxn *t, int kind)
{
 if (t->refused != E_BUFFER_OK)
  return(NULL);
 if (t->rec == NULL && (t->rec = e_buffer_record_new(kind)) == NULL)
  buffer_txn_refuse(t, E_BUFFER_NOMEM);
 return(t->rec);
}

/**
 * e_buffer_txn_abort - Give back everything the change took: both buffers,
 * their marks, breakpoints and undo are as they were.
 */
void e_buffer_txn_abort(WpeBufferTxn *t)
{
 int i;

 for (i = 0; i < t->nsp; i++)
  buffer_txn_item_free(&t->sp[i]);
 e_buffer_record_free(t->rec);
 t->rec = NULL;
 buffer_txn_release(t);
}

/* Room on each buffer's margin and pocket for every row the items may add,
   reserved once per buffer with the sum. */
static int buffer_txn_reserve_rows(WpeBufferTxn *t)
{
 int i;

 for (i = 0; i < t->nbuf; i++)
  if (buffer_brp_reserve(t->buf[i].b, t->buf[i].brp_rows) != E_BUFFER_OK ||
      buffer_pocket_reserve(t->buf[i].pocket, t->buf[i].pocket_rows) != E_BUFFER_OK)
   return(E_BUFFER_NOMEM);
 return(E_BUFFER_OK);
}

/* The landing of a move between buffers of different widths: the lines
   built at the new width go in with their breakpoints, and the originals the
   detach took out are freed.  It cannot fail. */
static void buffer_txn_commit_rebuilt(WpeBufferTxnSplice *sp, WpeBufferTxnSplice *src)
{
 buffer_splice_commit(sp->b, sp->y, 0, sp->lines, sp->n_ins, sp->brk, sp->nbrk, sp->step, 0,
                      NULL, NULL, NULL, NULL, BUFFER_ROWS_POSITIONAL, &sp->m);
 free(sp->lines);
 free((void *) sp->brk);
 sp->lines = NULL;
 sp->brk = NULL;
 e_buffer_lines_free(src->out, src->n_del);
 free(src->brk_out);
 src->out = NULL;
 src->brk_out = NULL;
}

/* Commit one prepared splice: it cannot fail. */
static void buffer_txn_commit_one(WpeBufferTxn *t, WpeBufferTxnSplice *sp)
{
 WpeBufferTxnSplice *src;

 if (sp->kind == E_BUFFER_ITEM_REPLAY)
 {
  buffer_txn_commit_replay(sp);
  return;
 }
 if (sp->kind == E_BUFFER_ITEM_REWRITE)
 {
  buffer_txn_commit_rewrite(sp);
  return;
 }
 if (sp->detach)
 {
  buffer_splice_commit(sp->b, sp->y, sp->n_del, NULL, 0, NULL, 0, E_BUFFER_STEP_COVERED, 1,
                       sp->out, sp->brk_out, &sp->nbrk_out, NULL, BUFFER_ROWS_POSITIONAL,
                       &sp->m);
  return;
 }
 if (sp->landed_from == BUFFER_TXN_NOT_LANDED)
 {
  buffer_splice_commit(sp->b, sp->y, sp->n_del, sp->lines, sp->n_ins, sp->brk, sp->nbrk, sp->step,
                       0, NULL, NULL, NULL, sp->pocket, BUFFER_ROWS_POSITIONAL, &sp->m);
  free(sp->lines);
  free((void *) sp->brk);        /* the breakpoints of copied lines, when it brought some */
  sp->brk = NULL;
  return;
 }
 src = &t->sp[sp->landed_from];
 if (sp->lines != NULL)
 {
  buffer_txn_commit_rebuilt(sp, src);
  return;
 }
 buffer_splice_commit(sp->b, sp->y, 0, src->out, sp->n_ins, src->brk_out, src->nbrk_out,
                      sp->step, 0, NULL, NULL, NULL, NULL, BUFFER_ROWS_POSITIONAL, &sp->m);
 free(src->out);
 free(src->brk_out);
 src->out = NULL;
 src->brk_out = NULL;
}

/* The row below item @i's span, which the item's commit took the breakpoint
   off because it stood behind a soft row for the moment, begins a line again
   once the items after it have made their splices: its breakpoint is given
   back, and the record stops naming it: it stands on the margin like any
   other, so a breakpoint the user takes off afterwards stays off through
   Ctrl-U and Ctrl-R, and the replay of the record asks the same question
   at the end of its own step.  Whether a row begins a line is a
   question for the rows the whole change leaves, not for the half of it that
   is made so far, and within a change a splice only moves breakpoints. */
static void buffer_txn_below_given_back(WpeBufferTxn *t, int i)
{
 WpeBufferTxnSplice *sp = &t->sp[i], *later;
 BUFFER *b = sp->b;
 Undo *rec = sp->linked;
 int *brp = buffer_brp(b);
 int r = sp->y + (sp->m.need_canon ? 1 : sp->n_ins), j, k;

 if (!sp->below_taken || brp == NULL)
  return;                      /* the row below kept its breakpoint */
 for (j = i + 1; j < t->nsp; j++)
 {
  later = &t->sp[j];
  if (later->b != b)
   continue;
  if (r >= later->y + later->n_del)
   r += (later->m.need_canon ? 1 : later->n_ins) - later->n_del;
  else if (r >= later->y + (later->n_del < later->n_ins ? later->n_del : later->n_ins))
   return;                     /* a later item took that row out; one it only changed stays */
 }
 if (r < 0 || r >= b->mxlines || (r > 0 && !buffer_row_ends_line(&b->bf[r - 1])) ||
     brp_has(brp, r))
  return;                      /* row 0 always begins a line */
 brp[++brp[0]] = r;
 if (rec != NULL)
 {
  for (k = 0; k < rec->nbrk && rec->brk[k] != sp->n_del; k++)
   ;
  if (k < rec->nbrk)
   rec->brk[k] = rec->brk[--rec->nbrk];    /* it stands on the margin: Ctrl-U leaves it as the user has it */
 }
 if (buffer_keeps_history(b))
  wpe_buffer_lines_moved(b, r, 1, 1, 0, NULL, 0, &r, 1);
}

/**
 * e_buffer_txn_commit - Make the change: every item, in order, or none.
 *
 * The last memory (room on the margins for the breakpoints that arrive) is
 * taken first; then every splice commits, and a commit cannot fail.  A
 * change refused at any point, here or while its items were added, is
 * given back whole (e_buffer_txn_abort).  After success the record from
 * e_buffer_txn_record is the caller's.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE.
 */
int e_buffer_txn_commit(WpeBufferTxn *t)
{
 int i;

 if (t->refused == E_BUFFER_OK && buffer_txn_reserve_rows(t) != E_BUFFER_OK)
  buffer_txn_refuse(t, E_BUFFER_NOMEM);
 if (t->refused != E_BUFFER_OK)
 {
  e_buffer_txn_abort(t);
  return(t->refused);
 }
 for (i = 0; i < t->nsp; i++)
 {
  WpeBufferTxnSplice *sp = &t->sp[i];
  Undo *top = sp->b->ud;
  int recorded = (sp->kind == E_BUFFER_ITEM_SPLICE && !sp->detach && sp->m.rec != NULL);
  const int *brp = buffer_brp(sp->b);
  int had_below = (brp != NULL && sp->kind != E_BUFFER_ITEM_REWRITE && brp_has(brp, sp->y + sp->n_del));

  Undo *inverse = (sp->kind == E_BUFFER_ITEM_REPLAY) ? sp->m.rec : NULL;   /* a replay names the row in its inverse */

  buffer_txn_commit_one(t, sp);
  /* a record that joined a paste's is not a record of its own: the paste's
     one names no row below this item */
  sp->linked = recorded ? (sp->b->ud != top ? sp->b->ud : NULL) : inverse;
  brp = buffer_brp(sp->b);
  sp->below_taken = (had_below && brp != NULL && !brp_has(brp, sp->y + (sp->m.need_canon ? 1 : sp->n_ins)));
 }
 for (i = 0; i < t->nsp; i++)
  buffer_txn_below_given_back(t, i);
 buffer_txn_release(t);
 t->rec = NULL;
 return(E_BUFFER_OK);
}

/* ---- the diff of a whole-buffer swap ---- */

/* One splice of the swap: at old line old_at, n_del lines become the n_ins
   new lines from new_at.  Both positions count from the start of the middle,
   and the hunks come in order. */
typedef struct
{
 int old_at, n_del, new_at, n_ins;
} BufferHunk;

/* The lines being compared, one level at a time.  keyed: lines count as the
   same when they differ only in blanks and tabs (a re-indented line). */
typedef struct
{
 const STRING *a, *b;
 const unsigned long *ha, *hb;
 int keyed;
} BufferSeq;

/* The middle of a swap being diffed: both sides, their hashes, the hunks. */
typedef struct
{
 const STRING *old_lines, *new_lines;
 unsigned long *hx_old, *hx_new, *hk_old, *hk_new;
 BufferHunk *hunks;
 int nhunks, cap;
} BufferDiff;

#define BUFFER_HASH_SEED  5381UL

static int buffer_is_blank(unsigned char c)
{
 return(c == ' ' || c == '\t');
}

/* A hash of the bytes of a line, or of its bytes without blanks (keyed). */
static unsigned long buffer_hash_line(const STRING *l, int keyed)
{
 unsigned long h = BUFFER_HASH_SEED;
 int i;

 for (i = 0; i < l->len; i++)
 {
  if (keyed && buffer_is_blank(l->s[i]))
   continue;
  h = (h * 33UL) ^ l->s[i];
 }
 if (!keyed)
  h = (h * 33UL) ^ l->s[l->len];
 return(h);
}

static int buffer_keys_equal(const STRING *a, const STRING *b)
{
 int i = 0, j = 0;

 for (;;)
 {
  while (i < a->len && buffer_is_blank(a->s[i]))
   i++;
  while (j < b->len && buffer_is_blank(b->s[j]))
   j++;
  if (i == a->len || j == b->len)
   return(i == a->len && j == b->len);
  if (a->s[i++] != b->s[j++])
   return(0);
 }
}

static int buffer_seq_same(const BufferSeq *q, int i, int j)
{
 if (q->ha[i] != q->hb[j])
  return(0);
 if (q->keyed)
  return(buffer_keys_equal(&q->a[i], &q->b[j]));
 return(buffer_lines_equal(&q->a[i], &q->b[j]));
}

/* Walk back through the saved search states from the end of both sequences
   and write, for every line of a that is also in b, where it is. */
static void buffer_myers_trace_back(int *const *trace, int d, int na, int nb, int *match)
{
 int x = na, y = nb, k, prev_k, prev_x, prev_y, mid_x, mid_y;

 for (; d > 0; d--)
 {
  k = x - y;
  if (k == -d || (k != d && trace[d][k - 1 + d] < trace[d][k + 1 + d]))
   prev_k = k + 1;
  else
   prev_k = k - 1;
  prev_x = trace[d][prev_k + d];
  prev_y = prev_x - prev_k;
  if (prev_k == k + 1)
   mid_x = prev_x;
  else
   mid_x = prev_x + 1;
  mid_y = mid_x - k;
  while (x > mid_x && y > mid_y)
  {
   x--;
   y--;
   match[x] = y;
  }
  x = prev_x;
  y = prev_y;
 }
 while (x > 0 && y > 0)
 {
  x--;
  y--;
  match[x] = y;
 }
}

/* The furthest x reached on diagonal k after d edits, the new best on k. */
static int buffer_myers_reach(const BufferSeq *q, int na, int nb, const int *v, int d, int k)
{
 int x, y;

 if (k == -d || (k != d && v[k - 1] < v[k + 1]))
  x = v[k + 1];
 else
  x = v[k - 1] + 1;
 y = x - k;
 while (x < na && y < nb && buffer_seq_same(q, x, y))
 {
  x++;
  y++;
 }
 return(x);
}

/**
 * buffer_myers - Pair the lines two sequences share, in order.
 * @q: the sequences; @na, @nb: their lengths; @max_d: the most edits to look
 * for; @match: receives, for every line of a, its place in b or -1.
 *
 * The shortest edit script of Myers' O(ND) search, kept to @max_d edits so a
 * rewrite of the whole file costs a bounded time and memory.
 * Return: 1 when @match is filled; 0 when the sequences differ by more than
 * @max_d edits or memory ran out (the caller then takes them as one hunk).
 */
static int buffer_myers(const BufferSeq *q, int na, int nb, int max_d, int *match)
{
 int *v, **trace;
 int off, d, k, x, found = -1, i;

 if (max_d > na + nb)
  max_d = na + nb;
 off = max_d + 1;
 v = buffer_malloc((size_t)(2 * max_d + 3) * sizeof(int));
 trace = buffer_malloc((size_t)(max_d + 1) * sizeof(int *));
 if (v == NULL || trace == NULL)
 {
  free(v);
  free(trace);
  return(0);
 }
 memset(v, 0, (size_t)(2 * max_d + 3) * sizeof(int));
 memset(trace, 0, (size_t)(max_d + 1) * sizeof(int *));
 for (i = 0; i < na; i++)
  match[i] = -1;
 for (d = 0; d <= max_d && found < 0; d++)
 {
  if (d > 0)
  {
   trace[d] = buffer_malloc((size_t)(2 * d + 1) * sizeof(int));
   if (trace[d] == NULL)
    break;
   memcpy(trace[d], v + off - d, (size_t)(2 * d + 1) * sizeof(int));
  }
  for (k = -d; k <= d; k += 2)
  {
   x = buffer_myers_reach(q, na, nb, v + off, d, k);
   v[off + k] = x;
   if (k == na - nb && x >= na)
   {
    found = d;
    break;
   }
  }
 }
 if (found >= 0)
  buffer_myers_trace_back(trace, found, na, nb, match);
 for (i = 0; i <= max_d; i++)
  free(trace[i]);
 free(trace);
 free(v);
 return(found >= 0);
}

static int buffer_diff_emit(BufferDiff *d, int old_at, int n_del, int new_at, int n_ins)
{
 BufferHunk *tmp;

 if (n_del == 0 && n_ins == 0)
  return(1);
 if (d->nhunks == d->cap)
 {
  tmp = buffer_realloc(d->hunks, (size_t)(d->cap * 2 + 8) * sizeof(BufferHunk));
  if (tmp == NULL)
   return(0);
  d->hunks = tmp;
  d->cap = d->cap * 2 + 8;
 }
 d->hunks[d->nhunks].old_at = old_at;
 d->hunks[d->nhunks].n_del = n_del;
 d->hunks[d->nhunks].new_at = new_at;
 d->hunks[d->nhunks].n_ins = n_ins;
 d->nhunks++;
 return(1);
}

static int buffer_diff_gap(BufferDiff *d, int oa, int na, int ob, int nb);

/* Go through one level's pairing: what lies between two pairs is a gap, and
   a run of pairs is a run of lines that stand in both texts.  At the exact
   level the runs are lines that did not change and the gaps go on to the
   keyed level; at the keyed level the runs are lines changed in place (the
   same line re-indented) and the gaps are insertions, deletions or lines
   changed beyond recognition. */
static int buffer_diff_walk(BufferDiff *d, const int *match, int oa, int na, int ob,
                            int nb, int keyed)
{
 int i = 0, j = 0, next, end, run;

 while (i < na || j < nb)
 {
  next = i;
  while (next < na && match[next] < 0)
   next++;
  end = (next == na) ? nb : match[next];
  if (next > i || end > j)
  {
   if (keyed && !buffer_diff_emit(d, oa + i, next - i, ob + j, end - j))
    return(0);
   if (!keyed && !buffer_diff_gap(d, oa + i, next - i, ob + j, end - j))
    return(0);
  }
  if (next == na)
   break;
  run = 1;
  while (next + run < na && match[next + run] == match[next] + run)
   run++;
  if (keyed && !buffer_diff_emit(d, oa + next, run, ob + end, run))
   return(0);
  i = next + run;
  j = end + run;
 }
 return(1);
}

/* Pair the lines of one gap with the blanks left out, or take the gap whole. */
static int buffer_diff_gap(BufferDiff *d, int oa, int na, int ob, int nb)
{
 BufferSeq q;
 int *match, ok;

 if (na == 0 || nb == 0)
  return(buffer_diff_emit(d, oa, na, ob, nb));
 q.a = d->old_lines + oa;
 q.b = d->new_lines + ob;
 q.ha = d->hk_old + oa;
 q.hb = d->hk_new + ob;
 q.keyed = 1;
 match = buffer_malloc((size_t)na * sizeof(int));
 if (match == NULL || !buffer_myers(&q, na, nb, E_BUFFER_DIFF_MAX, match))
 {
  free(match);
  return(buffer_diff_emit(d, oa, na, ob, nb));
 }
 ok = buffer_diff_walk(d, match, oa, na, ob, nb, 1);
 free(match);
 return(ok);
}

/* The exact level over the whole middle; what it cannot pair goes on. */
static int buffer_diff_exact(BufferDiff *d, int na, int nb)
{
 BufferSeq q;
 int *match, ok;

 if (na == 0 || nb == 0)
  return(buffer_diff_emit(d, 0, na, 0, nb));
 q.a = d->old_lines;
 q.b = d->new_lines;
 q.ha = d->hx_old;
 q.hb = d->hx_new;
 q.keyed = 0;
 match = buffer_malloc((size_t)na * sizeof(int));
 if (match == NULL || !buffer_myers(&q, na, nb, E_BUFFER_DIFF_MAX, match))
 {
  free(match);
  return(buffer_diff_gap(d, 0, na, 0, nb));
 }
 ok = buffer_diff_walk(d, match, 0, na, 0, nb, 0);
 free(match);
 return(ok);
}

/**
 * buffer_diff_middle - Cut the middle of a swap into hunks.
 * @old_lines, @na: the lines now in the buffer; @new_lines, @nb: the lines
 * that are to be there.
 *
 * Two levels: Myers on exact lines first, then, inside every stretch it
 * cannot pair, Myers on the lines without their blanks.  A re-indented line
 * pairs with its old self and is a changed row; the lines left over are
 * insertions and deletions.  Return: the hunks in @d, 1; or 0 when memory
 * ran out (the caller takes the whole middle as one hunk).
 */
static int buffer_diff_middle(BufferDiff *d, const STRING *old_lines, int na,
                              const STRING *new_lines, int nb)
{
 int i;
 unsigned long *hashes;

 memset(d, 0, sizeof(*d));
 d->old_lines = old_lines;
 d->new_lines = new_lines;
 hashes = buffer_malloc((size_t)(2 * na + 2 * nb) * sizeof(unsigned long));
 if (hashes == NULL)
  return(0);
 d->hx_old = hashes;
 d->hk_old = hashes + na;
 d->hx_new = hashes + 2 * na;
 d->hk_new = hashes + 2 * na + nb;
 for (i = 0; i < na; i++)
 {
  d->hx_old[i] = buffer_hash_line(&old_lines[i], 0);
  d->hk_old[i] = buffer_hash_line(&old_lines[i], 1);
 }
 for (i = 0; i < nb; i++)
 {
  d->hx_new[i] = buffer_hash_line(&new_lines[i], 0);
  d->hk_new[i] = buffer_hash_line(&new_lines[i], 1);
 }
 if (buffer_diff_exact(d, na, nb))
 {
  free(hashes);
  return(1);
 }
 free(hashes);
 free(d->hunks);
 d->hunks = NULL;
 d->nhunks = 0;
 return(0);
}

/* The one hunk of the whole middle: what a swap does when it cannot diff. */
static int buffer_diff_one_hunk(BufferDiff *d, int na, int nb)
{
 d->hunks = NULL;
 d->nhunks = d->cap = 0;
 return(buffer_diff_emit(d, 0, na, 0, nb));
}

/* A finer cut is worth its search: the buffer keeps breakpoints, colours and
   undo.  Every splice, covered or not, moves the rows below it, so a hunk
   measured where it stands before any of them lands meets exactly the rows
   it measured, inside a block operation's cover too. */
static int buffer_swap_cuts_finely(BUFFER *b)
{
 return(buffer_keeps_history(b));
}

/**
 * buffer_cut_middle - The hunks of a swap: cut by the diff, or one.
 * @b: the buffer; @head: where the middle starts; @na, @nb: the lines it
 * has now and the lines it is to have; @new_lines: the new ones.
 *
 * A buffer that keeps no breakpoints, colours or undo (a view, or one whose
 * window has closed) has nothing a finer cut would keep, so it takes the
 * whole middle as one hunk and pays for no search.  Return: 1, or 0 when
 * memory ran out.
 */
static int buffer_cut_middle(BUFFER *b, BufferDiff *d, int head, int na,
                             const STRING *new_lines, int nb)
{
 if (buffer_swap_cuts_finely(b) && buffer_diff_middle(d, b->bf + head, na, new_lines, nb))
  return(1);
 return(buffer_diff_one_hunk(d, na, nb));
}

/* What one hunk of a swap needs, taken before the first hunk lands. */
typedef struct
{
 BufferSpliceMem m;
 int unchanged;       /* its new lines are the old ones byte for byte: no splice */
} BufferHunkMem;

static void buffer_swap_mem_free(BufferHunkMem *hm, int n)
{
 int h;

 for (h = 0; h < n; h++)
  buffer_splice_mem_free(&hm[h].m);
 free(hm);
}

/* The hunk's new lines are its old ones byte for byte (a pairing of
   re-indented lines can hold some that did not change at all). */
static int buffer_hunk_unchanged(BUFFER *b, int y, const BufferHunk *hk, const STRING *lines)
{
 int i;

 if (hk->n_del != hk->n_ins)
  return(0);
 for (i = 0; i < hk->n_del; i++)
  if (!buffer_lines_equal(&b->bf[y + i], &lines[i]))
   return(0);
 return(1);
}

/* Room for the swap as a whole: the table for the most lines it can reach
   on its way, the pocket for every row its hunks can take off. */
static int buffer_swap_reserve(BUFFER *b, int head, const BufferDiff *d, Undo *pocket)
{
 int h, grow = 0, rows = 0;
 const BufferHunk *hk;

 for (h = 0; h < d->nhunks; h++)
 {
  hk = &d->hunks[h];
  if (hk->n_ins > hk->n_del)
   grow += hk->n_ins - hk->n_del;
  rows += brp_count_in(buffer_brp(b), head + hk->old_at, head + hk->old_at + hk->n_del + 1);
 }
 if (buffer_grow(b, b->mxlines + grow) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 return(buffer_pocket_reserve(pocket, rows));
}

/**
 * buffer_swap_prepare - Take the memory of every hunk of a swap at once.
 * @b: the buffer; @lines: the new text's lines; @head: where the middle
 * starts; @d: the hunks; @records: whether the splices record; @pocket:
 * where removed rows go when they do not; @out: receives the hunks' memory.
 *
 * Every hunk is measured where it stands before any of them lands: the
 * hunks above it only move it, they bring no breakpoint row into it.  So
 * memory refused for any hunk leaves the text exactly as the user had it.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with nothing taken.
 */
static int buffer_swap_prepare(BUFFER *b, const STRING *lines, int head, const BufferDiff *d,
                               int records, Undo *pocket, BufferHunkMem **out)
{
 BufferHunkMem *hm;
 const BufferHunk *hk;
 int h;

 *out = NULL;
 if (d->nhunks == 0)
  return(E_BUFFER_OK);
 hm = buffer_malloc((size_t)d->nhunks * sizeof(BufferHunkMem));
 if (hm == NULL)
  return(E_BUFFER_NOMEM);
 memset(hm, 0, (size_t)d->nhunks * sizeof(BufferHunkMem));
 if (buffer_swap_reserve(b, head, d, pocket) != E_BUFFER_OK)
 {
  free(hm);
  return(E_BUFFER_NOMEM);
 }
 for (h = 0; h < d->nhunks; h++)
 {
  hk = &d->hunks[h];
  hm[h].unchanged = buffer_hunk_unchanged(b, head + hk->old_at, hk, lines + head + hk->new_at);
  if (hm[h].unchanged)
   continue;
  if (buffer_splice_prepare(b, head + hk->old_at, hk->n_del, hk->n_ins, 0, records, 0,
                            NULL, &hm[h].m) != E_BUFFER_OK)
  {
   buffer_swap_mem_free(hm, h);
   return(E_BUFFER_NOMEM);
  }
 }
 *out = hm;
 return(E_BUFFER_OK);
}

/**
 * buffer_swap_hunks - Land the hunks of a swap, all of them or none.
 * @b: the buffer; @lines: the new text's lines; @used: marks the lines a
 * hunk took in; @head: where the middle starts; @d: the hunks; @step: how
 * the swap counts for Ctrl-U.
 *
 * Top-down, each hunk at its old place moved by what the hunks above it
 * added or removed.  A swap that counts for Ctrl-U is one step, so one key
 * takes all of it back.  The memory of every hunk is taken first, so when
 * memory runs out the user's text, breakpoints and undo are as they were.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with nothing changed.
 */
static int buffer_swap_hunks(BUFFER *b, STRING *lines, char *used, int head,
                             const BufferDiff *d, WpeBufferStep step)
{
 int h, offset = 0, i, records = buffer_splice_records(b, step);
 Undo *pocket = buffer_splice_pocket(b, records);
 const BufferHunk *hk;
 BufferHunkMem *hm;

 if (buffer_swap_prepare(b, lines, head, d, records, pocket, &hm) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 if (step == E_BUFFER_STEP_NEW)
  e_buffer_step_begin(b);
 for (h = 0; h < d->nhunks; h++)
 {
  hk = &d->hunks[h];
  if (!hm[h].unchanged)
  {
   buffer_splice_commit(b, head + hk->old_at + offset, hk->n_del,
                        lines + head + hk->new_at, hk->n_ins, NULL, 0, step, 0,
                        NULL, NULL, NULL, pocket, BUFFER_ROWS_POSITIONAL, &hm[h].m);
   for (i = 0; i < hk->n_ins; i++)
    used[head + hk->new_at + i] = 1;
  }
  offset += hk->n_ins - hk->n_del;
 }
 if (step == E_BUFFER_STEP_NEW)
  e_buffer_step_end(b);
 free(hm);
 return(E_BUFFER_OK);
}

/* How many lines at the start, then at the end, the buffer and the new text
   have in common byte for byte. */
static int buffer_common_head(BUFFER *b, const STRING *lines, int n)
{
 int head = 0;

 while (head < n && head < b->mxlines && buffer_lines_equal(&b->bf[head], &lines[head]))
  head++;
 return(head);
}

static int buffer_common_tail(BUFFER *b, const STRING *lines, int n, int head)
{
 int tail = 0;

 while (tail < n - head && tail < b->mxlines - head &&
        buffer_lines_equal(&b->bf[b->mxlines - 1 - tail], &lines[n - 1 - tail]))
  tail++;
 return(tail);
}

/**
 * e_buffer_replace_all - Make the buffer hold `text`, changing only what differs.
 * @step: how the change counts for Ctrl-U.
 *
 * A tool's rewrite of the file (an accepted Edit, a rename, a format) leaves
 * the lines it did not touch where they were: their breakpoints, block
 * marks and colours stay on their code, and one Ctrl-U gives back the old
 * lines.  A line the tool only re-indented counts as the same line.  The
 * common leading and trailing lines are kept and the middle is cut into
 * hunks; a rewrite too different to cut (more than E_BUFFER_DIFF_MAX
 * edits) is one hunk, as a change to the whole middle always was.
 * Return: as e_buffer_splice; identical text changes nothing and records
 * nothing.
 */
int e_buffer_replace_all(BUFFER *b, const char *text, WpeBufferStep step)
{
 STRING *lines;
 int n;

 lines = e_buffer_lines_from_text(text, e_buffer_row_width(b), &n);
 if (n < 0)
  return(E_BUFFER_NOMEM);
 return(e_buffer_replace_rows(b, lines, n, step));
}

/* ---- the caret of a whole-buffer swap ---- */

/* A piece of a text cut into words: names, runs of blanks and line breaks,
   and single signs.  What a rename or a format does is seen word by word. */
typedef struct
{
 char   *text;              /* malloc'd */
 int     len;
 int     n;                 /* the words, */
 STRING *word;              /* as the diff reads them: every run of blanks is one blank, */
 int    *at;                /* and the byte each begins at, with the text's end behind the last */
 unsigned long *hash;
} BufferWords;

/** buffer_rows_end_line - Does row @y of @rows end in a line break? */
static int buffer_rows_end_line(const STRING *rows, int y)
{
 return(rows[y].s[rows[y].len] == WPE_WR);
}

/** buffer_is_gap_byte - Is @c a blank, a tab or a line break? */
static int buffer_is_gap_byte(unsigned char c)
{
 return(buffer_is_blank(c) || c == WPE_WR);
}

/** buffer_word_len - How long the word at the start of @t is. */
static int buffer_word_len(const char *t, int len)
{
 int (*same)(unsigned char) = NULL;
 int n = 1;

 if (e_utf8_is_name_byte((unsigned char)t[0]))
  same = e_utf8_is_name_byte;
 else if (buffer_is_gap_byte((unsigned char)t[0]))
  same = buffer_is_gap_byte;
 while (same != NULL && n < len && same((unsigned char)t[n]))
  n++;
 return(n);
}

static void buffer_words_free(BufferWords *w)
{
 free(w->text);
 free(w->word);
 free(w->at);
 free(w->hash);
 memset(w, 0, sizeof *w);
}

/** buffer_rows_join - The bytes of @n rows, a line break where a line ends.  NULL for no memory. */
static char *buffer_rows_join(const STRING *rows, int n, int *len)
{
 int y, size = 0;
 char *text;

 for (y = 0; y < n; y++)
  size += rows[y].len + 1;
 text = buffer_malloc((size_t)size + 1);
 if (text == NULL)
  return(NULL);
 for (*len = 0, y = 0; y < n; y++)
 {
  memcpy(text + *len, rows[y].s, (size_t)rows[y].len);
  *len += rows[y].len;
  if (buffer_rows_end_line(rows, y))
   text[(*len)++] = WPE_WR;
 }
 return(text);
}

/** buffer_words_of - Cut @n rows into words.  Return: 1, or 0 for no memory (@w is then empty). */
static int buffer_words_of(BufferWords *w, const STRING *rows, int n)
{
 static unsigned char blank[] = " ";
 int at, k;

 memset(w, 0, sizeof *w);
 w->text = buffer_rows_join(rows, n, &w->len);
 if (w->text == NULL)
  return(0);
 for (at = 0; at < w->len; at += buffer_word_len(w->text + at, w->len - at))
  w->n++;
 w->word = buffer_malloc((size_t)(w->n + 1) * sizeof *w->word);
 w->at = buffer_malloc((size_t)(w->n + 1) * sizeof *w->at);
 w->hash = buffer_malloc((size_t)(w->n + 1) * sizeof *w->hash);
 if (w->word == NULL || w->at == NULL || w->hash == NULL)
 {
  buffer_words_free(w);
  return(0);
 }
 memset(w->word, 0, (size_t)(w->n + 1) * sizeof *w->word);
 for (at = 0, k = 0; k < w->n; at += w->word[k].len, k++)
 {
  w->at[k] = at;
  w->word[k].s = (unsigned char *)w->text + at;
  w->word[k].len = buffer_word_len(w->text + at, w->len - at);
 }
 w->at[w->n] = w->len;
 for (k = 0; k < w->n; k++)
 {
  if (buffer_is_gap_byte(w->word[k].s[0]))
  {
   w->word[k].s = blank;
   w->word[k].len = 1;
  }
  w->hash[k] = buffer_hash_line(&w->word[k], 1);
 }
 return(1);
}

/** buffer_word_is_gap - Is word @k a run of blanks and line breaks? */
static int buffer_word_is_gap(const BufferWords *w, int k)
{
 return(buffer_is_gap_byte((unsigned char)w->text[w->at[k]]));
}

/**
 * buffer_gap_place - Where a caret @off bytes into a run of blanks and line breaks stands in the run that takes its place.
 * @a, @b: the two runs; @na, @nb: their lengths.
 *
 * The caret on an empty line or in an indent stays on the line it was on, counted from the run's start, at
 * its column or that line's last one.
 */
static int buffer_gap_place(const char *a, const char *b, int nb, int off)
{
 int i, col = 0, lines = 0, at = 0;

 for (i = 0; i < off; i++)
 {
  col++;
  if (a[i] == WPE_WR)
  {
   lines++;
   col = 0;
  }
 }
 for (i = 0; i < nb && lines > 0; i++)
  if (b[i] == WPE_WR)
  {
   lines--;
   at = i + 1;
  }
 if (lines > 0)
  return(nb);
 while (col-- > 0 && at < nb && b[at] != WPE_WR)
  at++;
 return(at);
}

/** buffer_word_pair - The word of @b in the place of word @k of @a, which @b does not have: the one of the same turn
 * between the words both have, when as many stand there.  Return: it, or -1; @end receives the byte that piece ends at. */
static int buffer_word_pair(const BufferWords *a, const BufferWords *b, const int *match, int k, int *end)
{
 int lo = k, hi = k, from, to;

 while (lo >= 0 && match[lo] < 0)
  lo--;
 while (hi < a->n && match[hi] < 0)
  hi++;
 from = lo < 0 ? 0 : match[lo] + 1;
 to = hi == a->n ? b->n : match[hi];
 *end = b->at[to];
 if (to - from != hi - lo - 1)
  return(-1);
 return(from + k - lo - 1);
}

/**
 * buffer_caret_through - Where byte @at of @a stands in @b, the text that takes its place.
 * @match: for each word of @a its word in @b, or -1.
 *
 * What the user gets: the caret behind a name is behind the name it became, one in front of a word is in
 * front of it still, and a line a formatter broke or joined takes the caret along with its word.
 */
static int buffer_caret_through(const BufferWords *a, const BufferWords *b, const int *match, int at)
{
 int k, off, pair, end;

 for (k = 0; k < a->n && a->at[k + 1] < at; k++)
  ;                                      /* the word the caret stands in or behind */
 if (k == a->n)
  return(b->len);
 off = at - a->at[k];
 if (off == 0)
  return(match[k] >= 0 ? b->at[match[k]] : 0);         /* in front of all the words */
 if (buffer_word_is_gap(a, k) && a->at[k + 1] == at && k + 1 < a->n && match[k + 1] >= 0)
  return(b->at[match[k + 1]]);           /* in front of a word that is still there */
 pair = match[k] >= 0 ? match[k] : buffer_word_pair(a, b, match, k, &end);
 if (pair < 0)
  return(end);
 end = b->at[pair + 1] - b->at[pair];
 if (a->at[k + 1] == at)
  return(b->at[pair] + end);
 if (buffer_word_is_gap(a, k) && buffer_word_is_gap(b, pair))
  return(b->at[pair] + buffer_gap_place(a->text + a->at[k], b->text + b->at[pair], end, off));
 return(b->at[pair] + (match[k] >= 0 && off < end ? off : end));
}

/** buffer_hunk_at - The hunk that takes out row @row of the middle, or NULL; @offset receives what the hunks above it add. */
static const BufferHunk *buffer_hunk_at(const BufferDiff *d, int row, int *offset)
{
 int h;

 for (*offset = 0, h = 0; h < d->nhunks && d->hunks[h].old_at <= row; h++)
 {
  if (row < d->hunks[h].old_at + d->hunks[h].n_del)
   return(&d->hunks[h]);
  *offset += d->hunks[h].n_ins - d->hunks[h].n_del;
 }
 return(NULL);
}

/* Rows of the buffer and the rows that take their place: whole lines on both sides. */
typedef struct
{
 int old_at, n_old, new_at, n_new;
} BufferRowsPair;

/**
 * buffer_pair_whole_lines - Let a pair of rows begin and end where a line does, on both sides.
 * @o, @mo: the rows of the buffer and how many; @w, @mw: the rows of the new text.
 *
 * The rows around the pair are the same in both, so each step takes one of each.
 */
static void buffer_pair_whole_lines(BufferRowsPair *p, const STRING *o, int mo, const STRING *w, int mw)
{
 while (p->old_at > 0 && p->new_at > 0 &&
        (!buffer_rows_end_line(o, p->old_at - 1) || !buffer_rows_end_line(w, p->new_at - 1)))
 {
  p->old_at--;
  p->new_at--;
  p->n_old++;
  p->n_new++;
 }
 while (p->old_at + p->n_old < mo && p->new_at + p->n_new < mw && p->n_old > 0 && p->n_new > 0 &&
        (!buffer_rows_end_line(o, p->old_at + p->n_old - 1) || !buffer_rows_end_line(w, p->new_at + p->n_new - 1)))
 {
  p->n_old++;
  p->n_new++;
 }
}

/** buffer_rows_byte_place - The row and column of byte @at of rows joined by buffer_rows_join; the end of a row that
 * goes on below is that row's first byte. */
static void buffer_rows_byte_place(const STRING *rows, int n, int at, POINT *p)
{
 int y, size;

 for (y = 0; y < n - 1; y++)
 {
  size = rows[y].len + (buffer_rows_end_line(rows, y) != 0);
  if (at < size)
   break;
  at -= size;
 }
 p->y = y;
 p->x = at < rows[y].len ? at : rows[y].len;
}

/** buffer_caret_in_pair - Find the caret's place in the rows that replace the ones it stands in.
 * Return: 1 with @to set, or 0 when the two differ too much or memory ran out. */
static int buffer_caret_in_pair(const BUFFER *b, const STRING *lines, int n, const BufferRowsPair *p, POINT *to)
{
 BufferWords a, w;
 BufferSeq q;
 int *match = NULL, at = b->b.x, y, ok;

 if (p->n_new == 0)                      /* the lines went: the line below them, or the end */
 {
  to->y = p->new_at < n ? p->new_at : n - 1;
  to->x = p->new_at < n ? 0 : lines[to->y].len;
  return(1);
 }
 for (y = p->old_at; y < b->b.y; y++)
  at += b->bf[y].len + (buffer_rows_end_line(b->bf, y) != 0);
 ok = buffer_words_of(&a, b->bf + p->old_at, p->n_old);
 ok = buffer_words_of(&w, lines + p->new_at, p->n_new) && ok;
 if (ok)
  match = buffer_malloc((size_t)(a.n + 1) * sizeof(int));
 q.a = a.word;
 q.b = w.word;
 q.ha = a.hash;
 q.hb = w.hash;
 q.keyed = 1;
 ok = match != NULL && buffer_myers(&q, a.n, w.n, E_BUFFER_DIFF_MAX, match);
 if (ok)
 {
  buffer_rows_byte_place(lines + p->new_at, p->n_new, buffer_caret_through(&a, &w, match, at), to);
  to->y += p->new_at;
 }
 free(match);
 buffer_words_free(&a);
 buffer_words_free(&w);
 return(ok);
}

/** buffer_lines_ended - How many lines end in the @n rows of @rows. */
static int buffer_lines_ended(const STRING *rows, int n)
{
 int y, ended = 0;

 for (y = 0; y < n; y++)
  ended += buffer_rows_end_line(rows, y) != 0;
 return(ended);
}

/** buffer_line_rows - Where line @line of the @n rows of @rows begins and how many rows it has. */
static void buffer_line_rows(const STRING *rows, int n, int line, int *at, int *count)
{
 int y;

 for (y = 0; y < n && line > 0; y++)
  line -= buffer_rows_end_line(rows, y) != 0;
 *at = y;
 while (y < n - 1 && !buffer_rows_end_line(rows, y))
  y++;
 *count = y < n ? y - *at + 1 : 0;
}

/**
 * buffer_caret_line_pair - Pair the caret's line with the line of the same turn in the text that takes its place.
 * @p: whole lines on both sides.  Return: 1 with @line set, or 0 when the two have different numbers of lines.
 *
 * What the user gets: after a rename in more lines than can be read together, the caret is still behind the
 * name it was behind, because a rename puts a line where each line was.
 */
static int buffer_caret_line_pair(const BUFFER *b, const STRING *lines, const BufferRowsPair *p, BufferRowsPair *line)
{
 const STRING *old = b->bf + p->old_at, *new = lines + p->new_at;
 int turn;

 if (buffer_lines_ended(old, p->n_old) != buffer_lines_ended(new, p->n_new))
  return(0);
 turn = buffer_lines_ended(old, b->b.y - p->old_at);
 buffer_line_rows(old, p->n_old, turn, &line->old_at, &line->n_old);
 buffer_line_rows(new, p->n_new, turn, &line->new_at, &line->n_new);
 line->old_at += p->old_at;
 line->new_at += p->new_at;
 return(1);
}

/**
 * buffer_caret_aim - Where the caret stands in the text that is about to take the place of the buffer's.
 * @lines, @n: the new rows; @d, @head, @tail: the swap's hunks and the rows alike at both ends; @to: receives the place.
 *
 * What the user gets: a rename, a format or a file read again leaves him at the character he was at,
 * whatever Max. Columns is and however the lines around it wrap.  All that changed is read together, so
 * the answer does not depend on where rows end; a change too large for that is read in the caret's own
 * hunk, line by line where the hunk puts a line where each line was.
 * Return: 1, or 0 when the caret is left to the row arithmetic.
 */
static int buffer_caret_aim(const BUFFER *b, const STRING *lines, int n, const BufferDiff *d, int head, int tail,
                            POINT *to)
{
 BufferRowsPair p = {head, b->mxlines - head - tail, head, n - head - tail}, line;
 const BufferHunk *hk;
 int offset;

 if (b->b.y < 0 || b->b.y >= b->mxlines)
  return(0);
 *to = b->b;
 buffer_pair_whole_lines(&p, b->bf, b->mxlines, lines, n);
 if (b->b.y < p.old_at)
  return(1);
 if (b->b.y >= p.old_at + p.n_old)
 {
  to->y += n - b->mxlines;
  return(1);
 }
 hk = buffer_hunk_at(d, b->b.y - head, &offset);
 if (hk == NULL)
 {
  to->y = b->b.y + offset;      /* the row is kept: no diff of words between equal rows may move it */
  return(1);
 }
 if (buffer_caret_in_pair(b, lines, n, &p, to))
  return(1);
 p.old_at = head + hk->old_at;
 p.n_old = hk->n_del;
 p.new_at = head + hk->new_at;
 p.n_new = hk->n_ins;
 buffer_pair_whole_lines(&p, b->bf, b->mxlines, lines, n);
 /* In its own hunk, not in all that changed: a line in above it and one out below keep the number of lines
    and shift every line between them. */
 if (buffer_caret_line_pair(b, lines, &p, &line) && buffer_caret_in_pair(b, lines, n, &line, to))
  return(1);
 return(buffer_caret_in_pair(b, lines, n, &p, to));
}

/**
 * buffer_caret_land - Put the caret where buffer_caret_aim said, and let the step's newest record know it.
 *
 * What the user gets: Undo gives him the place from before the change, and Redo this one.
 */
static void buffer_caret_land(BUFFER *b, const POINT *to, int recorded)
{
 e_buffer_cursor_set(b, to->y, to->x);
 if (!recorded || b->ud == NULL || b->ud->type != E_UNDO_LINES)
  return;
 if (b->ud->change != 0)         /* the record of a letter typed or deleted */
 {
  b->ud->start_fwd = b->b;
  return;
 }
 b->ud->caret_left = b->b;
 b->ud->flags |= E_UNDO_CARET_LEFT;
}

/**
 * e_buffer_record_cursor_after - Put the cursor where the key leaves it, its last change already made.
 *
 * For a key that moves the cursor behind the change that made the newest record.  Ctrl-R then brings the
 * cursor where the key left it, not where that change ended.
 */
void e_buffer_record_cursor_after(BUFFER *b, int y, int x)
{
 e_buffer_cursor_set(b, y, x);
 if (b->ud == NULL || b->ud->type != E_UNDO_LINES)
  return;
 /* the cursor alone: what Redo marks still begins where the change did */
 b->ud->redo_at = b->b;
 b->ud->flags |= E_UNDO_REDO_CURSOR;
}

/**
 * e_buffer_replace_rows - Make the buffer hold these rows, changing only
 * what differs.
 * @lines, @n: the rows, which the buffer owns from here on (taken on every
 * path, freed when not used); @step: how the change counts for Ctrl-U.
 *
 * The same swap as e_buffer_replace_all, for a caller that made its rows
 * itself: the line-ending owner turns the bytes of a clipboard or a tool's
 * text into rows by the rule of where the bytes came from.
 * Return: as e_buffer_replace_all.
 */
int e_buffer_replace_rows(BUFFER *b, STRING *lines, int n, WpeBufferStep step)
{
 const Undo *before;
 BufferDiff d;
 POINT caret;
 char *used;
 int head, tail, na, nb, r, i, aimed;

 if (n == 0)
 {
  if (b->mxlines == 1 && b->bf[0].len == 0)
   return(E_BUFFER_OK);         /* empty text over the one empty line */
  return(buffer_editor_splice(b, 0, b->mxlines, NULL, 0, step));
 }
 if (!buffer_lines_fit(b, 0, lines, n))
 {
  e_buffer_lines_free(lines, n);
  return(E_BUFFER_RANGE);
 }
 used = buffer_malloc((size_t)n);
 if (used == NULL)
 {
  e_buffer_lines_free(lines, n);
  return(E_BUFFER_NOMEM);
 }
 memset(used, 0, (size_t)n);
 head = buffer_common_head(b, lines, n);
 tail = buffer_common_tail(b, lines, n, head);
 na = b->mxlines - head - tail;
 nb = n - head - tail;
 if (!buffer_cut_middle(b, &d, head, na, lines + head, nb))
 {
  e_buffer_lines_free(lines, n);
  free(used);
  return(E_BUFFER_NOMEM);
 }
 before = b->ud;
 aimed = d.nhunks > 0 && buffer_caret_aim(b, lines, n, &d, head, tail, &caret);
 r = buffer_swap_hunks(b, lines, used, head, &d, step);
 if (r == E_BUFFER_OK && aimed)
  buffer_caret_land(b, &caret, b->ud != before);
 free(d.hunks);
 for (i = 0; i < n; i++)
  if (!used[i])
   free(lines[i].s);
 free(lines);
 free(used);
 return(r);
}

/**
 * e_buffer_append_text - Add text after the last line.
 * @skip_blank: drop empty lines, as build output in Messages does.
 * Return: as e_buffer_splice.
 */
int e_buffer_append_text(BUFFER *b, const char *text, int skip_blank)
{
 STRING *lines;
 int n;

 lines = e_buffer_lines_from_text(text, e_buffer_row_width(b), &n);
 if (n < 0)
  return(E_BUFFER_NOMEM);
 return(e_buffer_append_lines(b, lines, n, skip_blank));
}

/**
 * e_buffer_append_lines - Add rows after the last line.
 * @lines, @n: the rows, which the buffer owns from here on (taken on every
 * path); @skip_blank: drop empty lines, as build output in Messages does.
 * Return: as e_buffer_splice.
 */
int e_buffer_append_lines(BUFFER *b, STRING *lines, int n, int skip_blank)
{
 int k = 0, i, r;

 for (i = 0; i < n; i++)
 {
  if (skip_blank && lines[i].len == 0)
  {
   free(lines[i].s);
   continue;
  }
  lines[k++] = lines[i];
 }
 r = buffer_editor_splice(b, b->mxlines, 0, lines, k, E_BUFFER_STEP_NEW);
 if (r != E_BUFFER_OK)
  for (i = 0; i < k; i++)
   free(lines[i].s);
 free(lines);
 return(r);
}

/* How many non-empty lines `text` holds, split on '\n'. */
static int buffer_count_rows(const char *text)
{
 const char *p = text, *nl;
 int n = 0;

 while (*p)
 {
  nl = strchr(p, '\n');
  if (nl == NULL)
   return(n + 1);
  if (nl > p)
   n++;
  p = nl + 1;
 }
 return(n);
}

/* One row holding `len` bytes of `src` whole, ended with a line break.  It
   has the room of every row of the buffer, and room for the whole text when
   that is wider (a view's long line). */
static int buffer_row_ended(BUFFER *b, const char *src, int len, int term, STRING *out)
{
 size_t room = (size_t)len + 2;

 if (room < (size_t)E_BUFFER_ROW_BYTES(b->mx.x))
  room = (size_t)E_BUFFER_ROW_BYTES(b->mx.x);
 out->s = buffer_malloc(room);
 if (out->s == NULL)
  return(E_BUFFER_NOMEM);
 memset(out->s, 0, room);
 out->reflows = 0;
 out->room = (int)room;
 memcpy(out->s, src, (size_t)len);
 out->s[len] = (unsigned char) term;
 buffer_line_measure(out);
 return(E_BUFFER_OK);
}

static int buffer_row_whole(BUFFER *b, const char *src, int len, STRING *out)
{
 return(buffer_row_ended(b, src, len, WPE_WR, out));
}

/**
 * e_buffer_append_rows - Add text after the last line, one row for each of
 * its lines however wide, the empty ones left out.
 * @text: lines split on '\n'.
 *
 * A compiler's line in Messages stays one row, as it always did: the error
 * walk reads the file name and the line number from one row, and a long
 * path cut onto the next row would name no file to jump to.
 * Return: as e_buffer_splice; without memory nothing changes.
 */
int e_buffer_append_rows(BUFFER *b, const char *text)
{
 const char *p = text ? text : "", *nl;
 STRING *lines;
 int n = buffer_count_rows(p), k = 0, len, r;

 if (n == 0)
  return(E_BUFFER_OK);
 lines = buffer_malloc((size_t)n * sizeof(STRING));
 if (lines == NULL)
  return(E_BUFFER_NOMEM);
 while (*p && k < n)
 {
  nl = strchr(p, '\n');
  len = nl ? (int)(nl - p) : (int)strlen(p);
  if (len > 0 && buffer_row_whole(b, p, len, &lines[k++]) != E_BUFFER_OK)
  {
   e_buffer_lines_free(lines, k - 1);
   return(E_BUFFER_NOMEM);
  }
  if (nl == NULL)
   break;
  p = nl + 1;
 }
 r = buffer_editor_splice(b, b->mxlines, 0, lines, k, E_BUFFER_STEP_NEW);
 if (r != E_BUFFER_OK)
  e_buffer_lines_free(lines, k);
 else
  free(lines);
 return(r);
}

/**
 * e_buffer_clear - Leave the buffer with one empty line.
 * Return: as e_buffer_splice.
 */
int e_buffer_clear(BUFFER *b)
{
 return(buffer_editor_splice(b, 0, b->mxlines, NULL, 0, E_BUFFER_STEP_NEW));
}

/* Does row @l keep a CR right before its line break? */
static int buffer_row_break_cr(const STRING *l)
{
 return(l->len > 0 && l->s[l->len - 1] == '\r' && buffer_row_ends_line(l));
}

/* Take the CR before the break out of row @l, a row of the caller's own. */
static void buffer_row_fold_cr(STRING *l)
{
 l->s[l->len - 1] = WPE_WR;
 l->s[l->len] = '\0';
 l->len--;
 buffer_line_measure(l);
}

/* e_buffer_eol_set, whole or not at all.  @whole: the record keeps the byte
   order mark and the last line break too. */
static int buffer_eol_set(BUFFER *b, int eol, int fold_cr, int whole)
{
 BufferSpliceMem m;
 STRING *lines;
 POINT *mark[BUFFER_MARKS_MAX];
 int first = -1, last = 0, n, i, folded = 0, save = 0;

 for (i = 0; fold_cr && i < b->mxlines; i++)
  if (buffer_row_break_cr(&b->bf[i]))
  {
   if (first < 0)
    first = i;
   last = i;
   folded++;
  }
 if (first < 0)
  first = 0;
 n = last - first + 1;
 lines = buffer_lines_copy_as_they_are(b, first, n, b);
 if (lines == NULL)
  return(E_BUFFER_NOMEM);
 for (i = 0; folded > 0 && i < n; i++)
  if (buffer_row_break_cr(&lines[i]))
   buffer_row_fold_cr(&lines[i]);
 if (buffer_splice_prepare(b, first, n, n, 0, buffer_splice_records(b, E_BUFFER_STEP_NEW), 0,
                           buffer_splice_pocket(b, buffer_splice_records(b, E_BUFFER_STEP_NEW)),
                           &m) != E_BUFFER_OK)
 {
  e_buffer_lines_free(lines, n);
  return(E_BUFFER_NOMEM);
 }
 if (m.rec != NULL)
  buffer_rec_file_form_keep(m.rec, b, whole);
 m.in_place = 1;
 if (b->f != NULL)
  save = b->f->save;
 buffer_splice_commit(b, first, n, lines, n, NULL, 0, E_BUFFER_STEP_NEW, 0, NULL, NULL, NULL,
                      buffer_splice_pocket(b, buffer_splice_records(b, E_BUFFER_STEP_NEW)),
                      BUFFER_ROWS_POSITIONAL, &m);
 free(lines);
 b->eol = eol;
 for (i = 0, n = buffer_marks(b, mark); i < n; i++)     /* one behind a CR that went stays on its line */
  if (mark[i]->y >= first && mark[i]->y <= last && mark[i]->x > b->bf[mark[i]->y].len)
   mark[i]->x = b->bf[mark[i]->y].len;
 e_buffer_cursor_set(b, b->b.y, b->b.x);
 if (b->f != NULL)                /* the rows between them did not change */
  b->f->save = save + E_BUFFER_SAVE_PER_LINE * (1 + 2 * folded);
 return(E_BUFFER_OK);
}

/**
 * e_buffer_eol_set - Give the buffer line break style @eol, as one step.
 * @b: the buffer; @eol: the style its next Save writes; @fold_cr: the CR a
 * line keeps right before its break becomes part of the new break.
 *
 * What the user gets: Ctrl-U takes the change of style back, with the CRs
 * where they were, and goes on to the changes before it; Ctrl-R gives the
 * style again.  The rows are one record from the first to the last that
 * loses a CR (one row as it is when none does), so every other record finds
 * the text it knows.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with style and text as they were.
 */
int e_buffer_eol_set(BUFFER *b, int eol, int fold_cr)
{
 int fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_EOL);
 int r = buffer_eol_set(b, eol, fold_cr, 0);

 e_buffer_test_fault_leave(fault);
 return(r);
}

/**
 * e_buffer_file_form_set - Give the buffer the form its file has on the disk, as one step.
 * @b: the buffer; @eol: the line break style; @bom: E_BOM_HAD or E_BOM_NONE;
 * @final_break: E_FINAL_BREAK_HAD or E_FINAL_BREAK_NONE.
 *
 * What the user gets: Ctrl-U after another program rewrote his file gives back
 * the line breaks and the byte order mark it had, so the next Save writes the
 * file as it was.  Nothing in the rows shows that a mark went.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the form as it was.
 */
int e_buffer_file_form_set(BUFFER *b, int eol, int bom, int final_break)
{
 int fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_EOL);
 int r = buffer_eol_set(b, eol, 0, 1);

 e_buffer_test_fault_leave(fault);
 if (r != E_BUFFER_OK)
  return(r);
 b->bom = bom;
 b->final_break = final_break;
 return(r);
}

/**
 * e_buffer_set_line_ended - Replace the bytes of row y and say how it ends.
 * @text: the new bytes, without a line break; @n: how many, all kept even when
 * the row is wider than the buffer (the assistant's pane writes a long status
 * whole and wraps it when it paints); @term: WPE_WR for a row that ends with a
 * line break, '\0' for one that goes on in the row below (a wrapped line).
 *
 * A changed row: its breakpoint and the marks on it stay.  Recorded unless
 * covered or on a view.  Return: as e_buffer_splice.
 */
int e_buffer_set_line_ended(BUFFER *b, int y, const char *text, int n, int term)
{
 STRING line;
 int r;

 if (y < 0 || y >= b->mxlines || n < 0)
  return(E_BUFFER_RANGE);
 if (buffer_row_ended(b, text, n, term, &line) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 r = buffer_editor_splice(b, y, 1, &line, 1, E_BUFFER_STEP_NEW);
 if (r != E_BUFFER_OK)
  free(line.s);
 return(r);
}

/**
 * e_buffer_set_line - Replace the bytes of row y, keeping its line break.
 * @text: the new bytes; @n: how many, all kept.
 *
 * Return: as e_buffer_set_line_ended.
 */
int e_buffer_set_line(BUFFER *b, int y, const char *text, int n)
{
 if (y < 0 || y >= b->mxlines || n < 0)
  return(E_BUFFER_RANGE);
 return(e_buffer_set_line_ended(b, y, text, n, b->bf[y].s[b->bf[y].len]));
}

/**
 * buffer_row_edit - Replace row y by its own bytes with one change made.
 * @head/@head_n: bytes put in front of the row; @at: a byte column to set to @c, or -1 for none;
 * @term: the row's end: WPE_WR, '\0', or -1 to keep the row's own.
 * Return: as e_buffer_set_line_ended; the row is as it was when it fails.
 */
static int buffer_row_edit(BUFFER *b, int y, const char *head, int head_n, int at, int c, int term)
{
 int len, r;
 char *bytes;

 if (y < 0 || y >= b->mxlines)
  return(E_BUFFER_RANGE);
 len = b->bf[y].len;
 if (at >= len)
  return(E_BUFFER_RANGE);
 bytes = buffer_malloc((size_t)(head_n + len) + 1);
 if (bytes == NULL)
  return(E_BUFFER_NOMEM);
 memcpy(bytes, head, (size_t)head_n);
 memcpy(bytes + head_n, b->bf[y].s, (size_t)len);
 if (at >= 0)
  bytes[head_n + at] = (char) c;
 if (term < 0)
  term = b->bf[y].s[len];
 r = e_buffer_set_line_ended(b, y, bytes, head_n + len, term);
 free(bytes);
 return(r);
}

/**
 * e_buffer_row_set_byte - Set one byte of row y.
 * @x: the byte column, inside the row; @c: the byte.
 *
 * What the user gets: a mark or a highlight put on a row of a list is seen with the row's breakpoint
 * and marks where they were.  Return: as e_buffer_set_line_ended; E_BUFFER_RANGE when @x is not in the row.
 */
int e_buffer_row_set_byte(BUFFER *b, int y, int x, int c)
{
 if (x < 0)
  return(E_BUFFER_RANGE);
 return(buffer_row_edit(b, y, "", 0, x, c, -1));
}

/**
 * e_buffer_row_prepend - Put @n bytes in front of row y, keeping its end.
 * What the user gets: a row of Messages gets a mark before its text.
 */
int e_buffer_row_prepend(BUFFER *b, int y, const char *text, int n)
{
 if (n < 0)
  return(E_BUFFER_RANGE);
 return(buffer_row_edit(b, y, text, n, -1, 0, -1));
}

/**
 * e_buffer_row_mark_continues - Row y goes on in the row under it.
 * What the user gets: a wrapped line is one line to the block copy and the clipboard.
 * Return: as e_buffer_set_line_ended.
 */
int e_buffer_row_mark_continues(BUFFER *b, int y)
{
 return(buffer_row_edit(b, y, "", 0, -1, 0, '\0'));
}

/* ---- covers and steps ---- */

/**
 * e_buffer_cover_begin - Until cover_end, splices on b record nothing.
 * @pocket: the caller's own record, which keeps the breakpoint rows a
 * covered deletion removes so its Undo brings them back; NULL for none.
 *
 * Nests; the outermost cover's pocket wins.
 */
void e_buffer_cover_begin(BUFFER *b, Undo *pocket)
{
 if (b->covered == 0)
  b->pocket = pocket;
 b->covered++;
}

/**
 * e_buffer_cover_end - Close a cover; at depth 0 the colours are recomputed
 * once from the lowest line touched.
 */
void e_buffer_cover_end(BUFFER *b)
{
 if (b->covered > 0)
  b->covered--;
 if (b->covered == 0)
  b->pocket = NULL;
 buffer_syntax_flush(b);
}

/* ---- the change bracket: one rows record for one change of the text ----

   A character primitive wraps and joins rows as it types or deletes, so a
   record that names a row and a column does not survive the next change
   above it.  The bracket keeps the rows the change can touch as they stood
   and, at its end, the rows it left; Undo puts the old rows back as rows,
   whatever the wrap did in between. */

/* The first row at or after @y that ends its line, or the last row: how far
   a push or a pull of words through soft rows reaches. */
static int buffer_change_run_end(const BUFFER *b, int y)
{
 while (y < b->mxlines - 1 && !buffer_row_ends_line(&b->bf[y]))
  y++;
 return(y);
}

/* Is row @y an empty line right below a row that goes on without a break?
   Its line break keeps the next line apart from that row: when the empty
   line goes, the next line joins, and its breakpoint changes with it. */
static int buffer_change_row_parts_lines(const BUFFER *b, int y)
{
 return(y > 0 && y + 1 < b->mxlines && b->bf[y].len == 0 && buffer_row_ends_line(&b->bf[y]) &&
        !buffer_row_ends_line(&b->bf[y - 1]));
}

/* The last row a deletion of @n_out bytes from column @x of row @y can
   change.  It stays in row @y when that row ends its line and the deletion
   keeps clear of its line break; it pulls words up through the soft rows
   below the last byte taken, and joins the next line when it takes the
   line break. */
static int buffer_change_del_end(const BUFFER *b, int y, int x, int n_out)
{
 int r = y, off = x + n_out - 1;

 if (n_out <= 0 && buffer_change_row_parts_lines(b, y))
  return(buffer_change_run_end(b, y + 1));
 if (n_out <= 0)
  return(buffer_change_run_end(b, y));   /* taking nothing out may still wrap the rows again */
 while (r < b->mxlines - 1 && off >= b->bf[r].nrc)
 {
  off -= b->bf[r].nrc;
  r++;
 }
 if (!buffer_row_ends_line(&b->bf[r]))
  return(buffer_change_run_end(b, r));
 if (off >= b->bf[r].len && r + 1 < b->mxlines)
  return(buffer_change_run_end(b, r + 1));
 return(r);
}

/* The last row the change of kind @change can touch, or @y - 1 for a row
   opened past the text (the span is then empty).  An overwrite stays in its
   row, an insertion pushes down through the soft rows, a deletion pulls up,
   a replacement is both. */
static int buffer_change_span_end(const BUFFER *b, int y, int x, int n_out, int change)
{
 int end, del;

 if (y >= b->mxlines)
  return(y - 1);
 if (change == 'p' && n_out == 1)
  return(y);               /* a byte over a byte is written where it stands */
 del = buffer_change_del_end(b, y, x, n_out);
 if (change == 'r')
  return(del);
 end = buffer_change_run_end(b, y);
 if (change == 'p')
  return(end);             /* a letter over a several byte character changes the row's width */
 if (change == 's' && del > end)
  end = del;
 return(end);
}

/* Copy rows [@y, @y + @n) and the breakpoint rows on them into @rec, which
   holds them from now on (freed with it).  Return: E_BUFFER_OK, or
   E_BUFFER_NOMEM with @rec holding only what it can free. */
static int buffer_change_rows_keep(BUFFER *b, Undo *rec, int y, int n)
{
 const int *brp = buffer_brp(b);
 int i, nbrk = brp_count_in(brp, y, y + n);

 rec->old = buffer_array(n, sizeof(STRING));
 if (n > 0 && rec->old == NULL)
  return(E_BUFFER_NOMEM);
 for (i = 0; i < n; i++)
 {
  if (e_buffer_row_copy(b, y + i, &rec->old[i]) != E_BUFFER_OK)
   return(E_BUFFER_NOMEM);
  rec->n_old++;
 }
 rec->brk = buffer_array(nbrk, sizeof(int));
 if (nbrk > 0 && rec->brk == NULL)
  return(E_BUFFER_NOMEM);
 for (i = 0; i < n && nbrk > 0; i++)
  if (brp_has(brp, y + i))
   rec->brk[rec->nbrk++] = i;
 return(E_BUFFER_OK);
}

/* Remember every mark and the modified count, for a change refused half way
   (buffer_change_places_back). */
static void buffer_change_places_note(BUFFER *b)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, n = buffer_marks(b, m);

 _Static_assert(sizeof b->change_marks == BUFFER_MARKS_MAX * sizeof(POINT), "a change keeps every mark");
 for (i = 0; i < n; i++)
  b->change_marks[i] = *m[i];
 b->change_save = b->f != NULL ? b->f->save : 0;
}

/* The marks, the cursor and the modified count stand as they stood when the
   change that kept @rec began. */
static void buffer_change_places_back(BUFFER *b, const Undo *rec)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, n = buffer_marks(b, m);

 for (i = 0; i < n; i++)
  *m[i] = b->change_marks[i];
 b->b = rec->b;
 if (b->f != NULL)
  b->f->save = b->change_save;
}

/* Remember the rows next to the span and the row count: the change must
   leave them as they are, and the end of the bracket reads them again. */
static void buffer_change_guards_note(BUFFER *b, int y, int n)
{
 b->change_lines = b->mxlines;
 b->change_has_top = (y > 0);
 b->change_has_bot = (n > 0 && y + n < b->mxlines);
 b->change_top = 0;
 b->change_bot = 0;
 if (b->change_has_top)
  b->change_top = buffer_sum_rows(&b->bf[y - 1], 1);
 if (b->change_has_bot)
  b->change_bot = buffer_sum_rows(&b->bf[y + n], 1);
}

/* The place @n bytes after column @x of row @y, a line break one byte, as a
   row and a column.  Behind the last byte of a row a line break ends, the
   place is the start of the next row; behind the last byte of a soft row it
   stays at the end of that row, where the cursor stands when a key fills the
   row.  A row past the text names itself. */
static void buffer_change_point(BUFFER *b, int y, int x, int n, POINT *p)
{
 int off = (x > 0 ? x : 0) + n;

 if (y >= b->mxlines)
 {
  p->y = y;
  p->x = off;
  return;
 }
 while (y < b->mxlines - 1 &&
        (off > b->bf[y].nrc || (off == b->bf[y].nrc && buffer_row_ends_line(&b->bf[y]))))
 {
  off -= b->bf[y].nrc;
  y++;
 }
 e_buffer_pos_set(b, p, y, off);
}

/* The change's first byte and the end of the n_out bytes it takes out, in
   the rows as they stand before it: where Ctrl-U puts the cursor and the
   block. */
static void buffer_change_back_note(BUFFER *b, Undo *rec, int y, int x)
{
 rec->start_back.y = y;
 rec->start_back.x = (x > 0) ? x : 0;
 buffer_change_point(b, y, x, rec->n_out, &rec->end_back);
}

/* The same two places in the rows the change left, for the inverse record:
   where Ctrl-R puts the cursor and the block.  The start is the one the
   change had, read again in the rows it left, unless the change said that
   the cursor it leaves is where Ctrl-R puts it. */
static void buffer_change_fwd_note(BUFFER *b, Undo *rec)
{
 const POINT *s = &rec->start_back;

 buffer_change_point(b, s->y, s->x, 0, &rec->start_fwd);
 buffer_change_point(b, s->y, s->x, rec->n_in, &rec->end_fwd);
 if (b->change_cursor_after)
  e_buffer_pos_set(b, &rec->start_fwd, b->b.y, b->b.x);
}

/* Take the record of a change that starts at column @x of row @y: the rows
   it can touch, their breakpoints, the cursor and the block as they are.
   Return: E_BUFFER_OK (b->change_rec holds it) or E_BUFFER_NOMEM (nothing
   kept). */
static int buffer_change_open(BUFFER *b, int y, int x, int n_out, int n_in, int change)
{
 Undo *rec = e_buffer_record_new(E_UNDO_LINES);
 int n = buffer_change_span_end(b, y, x, n_out, change) - y + 1;

 if (rec == NULL)
  return(E_BUFFER_NOMEM);
 if (buffer_change_rows_keep(b, rec, y, n) != E_BUFFER_OK)
 {
  e_buffer_record_free(rec);
  return(E_BUFFER_NOMEM);
 }
 rec->span = y;
 rec->change = change;
 rec->at = (x > 0) ? x : 0;
 rec->n_out = n_out;
 rec->n_in = n_in;
 buffer_rec_markers_snapshot(b, rec, y, n);
 buffer_change_back_note(b, rec, y, x);
 rec->b = b->b;
 buffer_rec_block_note(b, rec);
 buffer_change_guards_note(b, y, n);
 buffer_change_places_note(b);
 b->change_rec = rec;
 return(E_BUFFER_OK);
}

/* May a bracket that could not take its record refuse the change?  Only
   while nothing of the user's action is made: on a shell (the action is
   then refused whole) or when no step is open, or the open one has pushed
   nothing.  Later the change goes on and Undo is emptied instead. */
static int buffer_change_may_refuse(const BUFFER *b)
{
 return(b->shell || b->step_depth == 0 || b->step_pushed == 0);
}

/* Did the open step's first change already go without its record?  Then the
   rest of the step is refused too, so an action of two changes (take the
   old text out, put the new in) is never left with only one of them. */
static int buffer_step_refused_now(const BUFFER *b)
{
 return(b->step_depth > 0 && b->step_refused);
}

/**
 * e_buffer_change_begin - Open the bracket of one change a character
 * primitive makes at column @x of row @y.
 * @b: the buffer; @n_out: bytes the change takes out; @n_in: bytes it puts
 * in; @change: 'a' typed, 'r' deleted, 's' replaced, 'p' overwrote.
 *
 * Until the matching e_buffer_change_end the splices inside record nothing
 * of their own, and the rows the change can touch are kept as they stand,
 * so Ctrl-U gives the user back the same rows, wrapped as they were, and
 * not only the same text.  A row @y opened past the end of the text is
 * allowed: the span is then empty and Undo takes the row away again.  The
 * bracket nests; only the outermost one keeps a record.
 * Return: E_BUFFER_OK; E_BUFFER_RANGE for a row past the text; or
 * E_BUFFER_NOMEM when the record could not be kept and the change may still
 * be refused (the caller makes none).  Where the change cannot be refused
 * any more, it is made, and its end empties both lists and says so.  When
 * the first change of an open step was refused, every later change of that
 * step is refused as well, so an action made of two changes is either done
 * or not done, never half.
 */
int e_buffer_change_begin(BUFFER *b, int y, int x, int n_out, int n_in, int change)
{
 int r;

 if (b->change_depth > 0)
 {
  b->change_depth++;
  return(E_BUFFER_OK);
 }
 if (y < 0 || y > b->mxlines)
  return(E_BUFFER_RANGE);
 b->change_lost = 0;
 b->change_cursor_after = 0;
 b->change_newest = buffer_lone_change_begin(b);
 if (b->history == E_BUFFER_HISTORY_FULL && !buffer_covered_now(b))
 {
  if (buffer_step_refused_now(b))
   return(E_BUFFER_NOMEM);
  r = buffer_change_open(b, y, x, n_out, n_in, change);
  if (r != E_BUFFER_OK && buffer_change_may_refuse(b))
  {
   b->step_refused = (b->step_depth > 0);
   return(r);
  }
  b->change_lost = (r != E_BUFFER_OK);
 }
 e_buffer_cover_begin(b, NULL);
 b->change_depth = 1;
 return(E_BUFFER_OK);
}

/* Is a row of the text still the one the bracket's guard remembers? */
static int buffer_change_guard_holds(const BUFFER *b, int y, unsigned long long sum)
{
 return(y >= 0 && y < b->mxlines && buffer_sum_rows(&b->bf[y], 1) == sum);
}

/* After the change: the rows above and below the span are the ones that
   stood there, shifted by the rows the change added, and no row is left
   past the last guard.  Anything else means the primitive went past the
   rows its kind may touch. */
static int buffer_change_guards_hold(const BUFFER *b, const Undo *rec)
{
 int below = rec->span + rec->n_new;

 if (rec->n_new < 0 || below > b->mxlines)
  return(0);
 if (b->change_has_top && !buffer_change_guard_holds(b, rec->span - 1, b->change_top))
  return(0);
 if (b->change_has_bot)
  return(buffer_change_guard_holds(b, below, b->change_bot));
 return(below == b->mxlines);
}

/* The record cannot be trusted or could not be kept, and the change is
   made: on a shell the action is refused whole (it is counted there); on
   the user's buffer both lists go and the status row says so once. */
static void buffer_change_lists_lost(BUFFER *b)
{
 if (b->shell)
 {
  e_buffer_shell_refused(b);
  wpe_buffer_trace("buffer shell change record lost");
  return;
 }
 e_buffer_history_drop(b);
 wpe_buffer_say_undo(b, E_BUFFER_SAY_UNDO_EMPTIED);
}

/* Is row @j of the rows the change left the row @i of the rows it found,
   bytes, end and breakpoint alike? */
static int buffer_change_row_same(BUFFER *b, const Undo *rec, int i, int j)
{
 const int *brp = buffer_brp(b);
 int had = buffer_brk_holds(rec->brk, rec->nbrk, i, rec->n_old);
 int has = (brp != NULL && brp_has(brp, rec->span + j));

 return(had == has && buffer_lines_equal(&rec->old[i], &b->bf[rec->span + j]));
}

/* How many rows at the head of the span the change left as it found them. */
static int buffer_change_head(BUFFER *b, const Undo *rec)
{
 int h = 0;

 while (h < rec->n_old && h < rec->n_new && buffer_change_row_same(b, rec, h, h))
  h++;
 return(h);
}

/* How many rows at the tail, past the @head rows already counted. */
static int buffer_change_tail(BUFFER *b, const Undo *rec, int head)
{
 int t = 0;

 while (t < rec->n_old - head && t < rec->n_new - head &&
        buffer_change_row_same(b, rec, rec->n_old - 1 - t, rec->n_new - 1 - t))
  t++;
 return(t);
}

/* Cut the @head and @tail rows the change left alone off the record: its
   span, counts, breakpoint rows and byte position follow. */
static void buffer_change_trim(Undo *rec, int head, int tail)
{
 int i, bytes = 0, kept = rec->n_old - head - tail, nbrk = 0;

 for (i = 0; i < head; i++)
 {
  bytes += rec->old[i].nrc;
  free(rec->old[i].s);
 }
 for (i = rec->n_old - tail; i < rec->n_old; i++)
  free(rec->old[i].s);
 if (kept > 0 && head > 0)
  memmove(rec->old, rec->old + head, (size_t) kept * sizeof(STRING));
 for (i = 0; i < rec->nbrk; i++)
  if (rec->brk[i] >= head && rec->brk[i] < head + kept)
   rec->brk[nbrk++] = rec->brk[i] - head;
 rec->nbrk = nbrk;
 rec->n_old = kept;
 rec->n_new -= head + tail;
 rec->span += head;
 rec->at -= bytes;
 for (i = 0; i < rec->nmk; i++)
 {
  rec->mk_off[i] -= bytes;
  if (rec->mk_to[i] != BUFFER_NO_PLACE)
   rec->mk_to[i] -= bytes;
 }
}

/* Take off the record the breakpoints of the rows the change left standing
   with theirs: the replay leaves those rows theirs too, so one the user
   takes off after the change does not come back with Undo.  What stays is
   what the change took from the margin. */
static void buffer_change_brk_kept_drop(BUFFER *b, Undo *rec)
{
 const int *brp = buffer_brp(b);
 int i, n = 0, changed = rec->n_old < rec->n_new ? rec->n_old : rec->n_new;

 for (i = 0; i < rec->nbrk; i++)
  if (rec->brk[i] >= changed || !brp_has(brp, rec->span + rec->brk[i]))
   rec->brk[n++] = rec->brk[i];
 rec->nbrk = n;
}

/**
 * buffer_rows_record_close - Make the record of a finished change: cut the
 * rows the change left as they were off its two ends, sum the rows it left,
 * and link it.
 * @rec: the record with the rows found (old, n_old) and the rows left
 * counted (n_new).
 *
 * The one constructor of a record of a text change, so Ctrl-U can tell
 * before it moves anything whether the rows it would replace are the rows
 * the change left.  A change that left every row as it found it makes no
 * record and no step.
 * Return: E_BUFFER_CHANGE_KEPT, or E_BUFFER_CHANGE_NONE with @rec freed.
 */
static int buffer_rows_record_close(BUFFER *b, Undo *rec)
{
 int head = buffer_change_head(b, rec);
 int tail = buffer_change_tail(b, rec, head);

 if (head == rec->n_old && head == rec->n_new)
 {
  wpe_buffer_trace("buffer change identical span=%d", rec->span);
  e_buffer_record_free(rec);
  return(E_BUFFER_CHANGE_NONE);
 }
 buffer_change_trim(rec, head, tail);
 if (rec->change != 0)                  /* the carry of its replay covers the trimmed rows */
  buffer_change_markers_misplaced(b, rec);
 buffer_change_brk_kept_drop(b, rec);
 if (b->mxlines == 1 && b->bf[0].len == 0 && rec->span == 0 && rec->nbrk > 0)
  rec->flags |= E_UNDO_EMPTIED;         /* the last line went, breakpoint and all: the row left is the owner's empty
                                           one, and a replay does not take it for the line */
 if (buffer_paste_joins(b, rec) && buffer_paste_join_rec(b, b->ud, rec))
  return(E_BUFFER_CHANGE_KEPT);
 rec->rows_now = buffer_sum_rows(&b->bf[rec->span], rec->n_new);
 rec->flags |= E_UNDO_SUMMED;
 buffer_record_link(b, rec);
 buffer_line_record_trace(b, rec);
 return(E_BUFFER_CHANGE_KEPT);
}

/* Is the record just made the next key of a paste that already has a record
   in this step, touching the rows that record left?  Then it grows that one. */
static int buffer_paste_joins(const BUFFER *b, const Undo *rec)
{
 const Undo *p = b->ud;
 int i, inside;

 if (!b->paste_join || b->shell || b->replaying != E_BUFFER_REPLAY_NONE ||
     b->step_depth <= 0 || b->step_pushed < 1 || p == NULL)
  return(0);
 if (p->type != E_UNDO_LINES || rec->type != E_UNDO_LINES ||
     (p->change != 'a' && p->change != 0) || (rec->change != 'a' && rec->change != 0))
  return(0);
 /* A record of rows (a line break) takes in the letters typed after it; the
    letters' record does not take a line break in: a replay of a typed
    change carries the marks by their bytes, a plain one gives back what it
    noted, so each keeps the rule of its own kind. */
 if (p->change == 'a' && rec->change != 'a')
  return(0);
 if ((p->flags | rec->flags) & (E_UNDO_REDO_VIEW | E_UNDO_CURSOR_VIEW | E_UNDO_REDO_CURSOR))
  return(0);
 if (p->nmk > 0 || rec->nmk > 0)      /* the markers a record notes are counted from its own span */
  return(0);
 if (rec->span < p->span || rec->span > p->span + p->n_new)
  return(0);
 /* A breakpoint on a row the paste made (it came along from a row of the
    text the paste found) is given back by an Undo that goes record by
    record: the record keeps it on its own. */
 inside = p->span + p->n_new - rec->span;
 for (i = 0; i < rec->nbrk; i++)
  if (rec->brk[i] < inside)
   return(0);
 /* A record of rows does not list the breakpoint that went along with the
    row it split: while one stands on the rows the paste made, each record
    keeps its own, as an Undo record by record gives it back.  Letters
    that add no row move no breakpoint. */
 if ((p->n_new != p->n_old || rec->n_new != rec->n_old) &&
     brp_count_in(buffer_brp(b), p->span, rec->span + rec->n_new) > 0)
  return(0);
 return(1);
}

/* Room for the rows and breakpoint rows @r adds to @p. */
static int buffer_paste_room(Undo *p, int rows, int brks)
{
 STRING *old;
 int *brk;

 if (rows > 0)
 {
  if ((old = realloc(p->old, (size_t)(p->n_old + rows) * sizeof(STRING))) == NULL)
   return(0);
  p->old = old;
 }
 if (brks > 0)
 {
  if ((brk = realloc(p->brk, (size_t)(p->nbrk + brks) * sizeof(int))) == NULL)
   return(0);
  p->brk = brk;
 }
 return(1);
}

/* Take the record @r of the next pasted key into the paste's record @p: the
   rows @r found that @p made itself are dropped, the rows below @p's span
   are kept, the counts grow.  A paste so costs its rows, not a record and a
   row copy for every letter.  Return: 1 when @r is gone into @p, else 0
   (nothing changed). */
static int buffer_paste_join_rec(BUFFER *b, Undo *p, Undo *r)
{
 int i, was = r->n_old, inside = p->span + p->n_new - r->span;
 int kept, tail, add = 0;
 Undo rows = *r;               /* its rows as it made them, for the settle at the paste's end */

 if (inside > was)
  inside = was;
 kept = was - inside;
 for (i = 0; i < r->nbrk; i++)
  if (r->brk[i] >= inside)
   add++;
 if (!buffer_paste_room(p, kept, add))
  return(0);
 buffer_key_rows_note(b, &rows);
 memcpy(p->old + p->n_old, r->old + inside, (size_t)kept * sizeof(STRING));
 for (i = 0; i < r->nbrk; i++)
  if (r->brk[i] >= inside)
   p->brk[p->nbrk++] = p->n_old + r->brk[i] - inside;
 p->n_old += kept;
 r->n_old = inside;
 tail = p->span + p->n_new - (r->span + was);
 if (tail < 0)
  tail = 0;
 p->n_new = r->span - p->span + r->n_new + tail;
 if (p->change == 'a' && r->change == 'a')
 {
  p->n_in += r->n_in;
  p->n_out += r->n_out;
  p->end_fwd = r->end_fwd;
  memcpy(p->blk_left, r->blk_left, sizeof(p->blk_left));
 }
 p->flags |= E_UNDO_JOINED;
 p->flags &= ~E_UNDO_SUMMED;
 b->step_pushed++;        /* the step is of several pieces: it keeps the block it found and left */
 b->text_serial++;
 e_buffer_record_free(r);
 return(1);
}

/* The sum a joined paste record owes when a record @r is about to stand on
   it: the text has changed by @r already, so the rows the paste's record
   left are the rows now with @r's old rows put back where @r's new ones
   stand.  Read from a table of the row pointers, nothing copied. */
static void buffer_paste_seal_before(BUFFER *b, const Undo *r)
{
 Undo *p = b->ud;
 STRING *rows;
 int k, at;

 if (p == NULL || !(p->flags & E_UNDO_JOINED) || r == NULL || r->type != E_UNDO_LINES)
  return;
 p->flags &= ~E_UNDO_JOINED;
 if (p->n_new < 0 || (rows = malloc((size_t)(p->n_new + 1) * sizeof(STRING))) == NULL)
  return;
 for (k = 0; k < p->n_new; k++)
 {
  at = p->span + k;
  if (at >= r->span && at < r->span + r->n_old)
   rows[k] = r->old[at - r->span];
  else
  {
   if (at >= r->span + r->n_old)
    at += r->n_new - r->n_old;
   if (at < 0 || at >= b->mxlines)
   {
    free(rows);
    return;
   }
   rows[k] = b->bf[at];
  }
 }
 p->rows_now = buffer_sum_rows(rows, p->n_new);
 p->flags |= E_UNDO_SUMMED;
 free(rows);
}

/**
 * e_buffer_paste_stretch - The change just made in the open step held the
 * letters of several keys of a paste.
 * @b: the buffer.
 *
 * The step is of several pieces then, as when each key made its own record:
 * Ctrl-U gives back the block the step found, also after a Ctrl-R.
 */
void e_buffer_paste_stretch(BUFFER *b)
{
 if (b->step_depth > 0 && b->step_pushed > 0)
  b->step_pushed++;
}

/* The sum a joined paste record owes, taken once. */
static void buffer_paste_seal(BUFFER *b)
{
 Undo *p = b->ud;

 if (p == NULL || !(p->flags & E_UNDO_JOINED))
  return;
 p->flags &= ~E_UNDO_JOINED;
 if (p->span < 0 || p->n_new < 0 || p->span + p->n_new > b->mxlines)
  return;
 p->rows_now = buffer_sum_rows(&b->bf[p->span], p->n_new);
 p->flags |= E_UNDO_SUMMED;
}

/**
 * e_buffer_paste_join - A paste streams into @b (@on), or it is over.
 * @b: the buffer; @on: 1 while keys of a paste come, 0 at its end.
 *
 * While on, the record each pasted key makes in the paste's one step grows the
 * paste's first record, so one paste of a megabyte keeps its rows once and not
 * a record for every letter.  Turning it off takes the sum of the rows the
 * record left, which Ctrl-U checks before it gives them back.
 */
void e_buffer_paste_join(BUFFER *b, int on)
{
 if (b == NULL)
  return;
 if (!on)
  buffer_paste_seal(b);
 b->paste_join = on;
}

/* The outermost bracket ends: count the rows the change left, check the
   guards, and make the record. */
/* How many lines of the file the rows a change found ended, and how many the
   rows it left end: a join that leaves as many rows still has one line less,
   and what the debugger was told of a line below it is another number. */
static int buffer_change_line_ends_delta(const BUFFER *b, const Undo *rec)
{
 int i, delta = 0;

 for (i = 0; i < rec->n_old; i++)
  if (rec->old[i].s != NULL && rec->old[i].s[rec->old[i].len] == WPE_WR)
   delta--;
 for (i = 0; i < rec->n_new && rec->span + i < b->mxlines; i++)
  if (wpe_row_ends_line(b, rec->span + i))
   delta++;
 return(delta);
}

/* Take the breakpoint off each row of the change that goes on the row above
   it now: a Backspace on the empty line below a wrapped row joins the next
   line to it, and a breakpoint is on a line.  @rec holds the ones that stood
   there, so Ctrl-U puts them back.  Asked once the change is made, since a
   row can stop being a line for a moment between its pieces. */
static void buffer_change_joined_brk_drop(BUFFER *b, const Undo *rec)
{
 int *brp = buffer_brp(b);
 int i, row;

 if (brp == NULL)
  return;
 for (row = rec->span; row < rec->span + rec->n_new; row++)
 {
  if (row <= 0 || buffer_row_ends_line(&b->bf[row - 1]))
   continue;
  for (i = 1; i <= brp[0] && brp[i] != row; i++)
   ;
  if (i > brp[0])
   continue;
  for (; i < brp[0]; i++)
   brp[i] = brp[i + 1];
  brp[0]--;
  wpe_buffer_lines_moved(b, row, 1, 1, 0, &row, 1, NULL, 0);
  brp = buffer_brp(b);
 }
}

static int buffer_change_close(BUFFER *b, Undo *rec)
{
 int line_delta;

 rec->n_new = rec->n_old + (b->mxlines - b->change_lines);
 if (!buffer_change_guards_hold(b, rec))
 {
  wpe_buffer_trace("buffer change span overrun y=%d", rec->span);
  e_buffer_record_free(rec);
  buffer_change_lists_lost(b);
  return(E_BUFFER_CHANGE_KEPT);
 }
 buffer_change_joined_brk_drop(b, rec);
 buffer_change_fwd_note(b, rec);
 buffer_change_block_note(b, rec);
 line_delta = buffer_change_line_ends_delta(b, rec);
 if (line_delta != 0 && buffer_keeps_history(b))
  wpe_buffer_lines_moved(b, rec->span, 0, 0, line_delta, NULL, 0, NULL, 0);
 return(buffer_rows_record_close(b, rec));
}

/**
 * e_buffer_change_cursor_after - Say that the cursor the open change leaves
 * is where Ctrl-R must put it.
 * @b: the buffer, its cursor already where the key leaves it.
 *
 * For a key whose cursor does not stand where the change started (Backspace
 * on an empty row ends at the end of the row above): Ctrl-R then brings the
 * cursor where the key left it, not where the deleted text began.
 */
void e_buffer_change_cursor_after(BUFFER *b)
{
 if (b->change_depth == 1)
  b->change_cursor_after = 1;
}

/* The breakpoints of the span the open change's record @rec kept stand as
   they stood: @n_now rows are there now.  The record holds as many as went,
   so the list needs no room it did not have. */
static void buffer_change_brk_back(BUFFER *b, const Undo *rec, int n_now)
{
 int *brp = buffer_brp(b);
 int i, k;

 if (brp == NULL)
  return;
 for (i = 1, k = 1; i <= brp[0]; i++)
 {
  if (brp[i] >= rec->span && brp[i] < rec->span + n_now)
   continue;
  brp[k++] = brp[i] < rec->span ? brp[i] : brp[i] + rec->n_old - n_now;
 }
 for (i = 0; i < rec->nbrk; i++)
  brp[k++] = rec->span + rec->brk[i];
 brp[0] = k - 1;
}

/* Put the rows the open change's record @rec kept back in place of the ones
   that stand there now.  Nothing is allocated: memory has just run out. */
static void buffer_change_rows_back(BUFFER *b, Undo *rec)
{
 int y = rec->span, was = b->mxlines, n_now = rec->n_old + was - b->change_lines, i;
 int ends = buffer_line_ends_in(b, y, n_now);

 buffer_change_brk_back(b, rec, n_now);
 for (i = 0; i < n_now; i++)
  free(b->bf[y + i].s);
 memmove(b->bf + y + rec->n_old, b->bf + y + n_now, (size_t)(was - y - n_now) * sizeof(STRING));
 for (i = 0; i < rec->n_old; i++)
  b->bf[y + i] = rec->old[i];
 b->mxlines = b->change_lines;
 buffer_syntax_move(b, y, n_now, rec->n_old, was);
 if (buffer_rows_told != NULL)
  buffer_rows_told(b, y, n_now, rec->n_old);
 buffer_change_places_back(b, rec);
 if (buffer_keeps_history(b))
  wpe_buffer_lines_moved(b, y, n_now, rec->n_old, buffer_line_ends_in(b, y, rec->n_old) - ends,
                         NULL, 0, NULL, 0);
 rec->n_old = 0;                        /* the buffer has them again */
 buffer_syntax_flush(b);
}

/**
 * e_buffer_change_refuse - Close the bracket of a change that could not be
 * finished: the rows, the marks, the breakpoints, the cursor and the
 * modified count are as they were before it.
 *
 * Typing that wraps moves the rest of a row down before the letters go in.
 * When memory runs out between the two, the user finds the line as it was,
 * with no step for Ctrl-U and no window that reads as changed.  An inner
 * bracket is only closed; the outermost one puts the rows back, and needs no
 * memory for it.
 */
void e_buffer_change_refuse(BUFFER *b)
{
 Undo *rec = b->change_rec;

 if (b->change_depth == 1 && rec != NULL)
  rec->n_new = rec->n_old + (b->mxlines - b->change_lines);
 if (b->change_depth == 1 && rec != NULL && buffer_change_guards_hold(b, rec))
 {
  b->change_rec = NULL;
  buffer_change_rows_back(b, rec);
  e_buffer_record_free(rec);
  wpe_buffer_trace("buffer change put back");
 }
 e_buffer_change_end(b);
}

/**
 * e_buffer_change_end - Close the bracket e_buffer_change_begin opened.
 * @b: the buffer.
 *
 * The outermost bracket keeps the change as one record for Ctrl-U.
 * Return: E_BUFFER_CHANGE_NONE when the rows came out as they went in (no
 * record, no step: the caller counts nothing as modified), else
 * E_BUFFER_CHANGE_KEPT.
 */
int e_buffer_change_end(BUFFER *b)
{
 Undo *rec;
 int kept;

 if (b->change_depth <= 0)
 {
  wpe_buffer_trace("buffer change end without begin");
  return(E_BUFFER_CHANGE_KEPT);
 }
 if (--b->change_depth > 0)
  return(E_BUFFER_CHANGE_KEPT);
 rec = b->change_rec;
 b->change_rec = NULL;
 e_buffer_cover_end(b);
 if (b->change_lost)
 {
  b->change_lost = 0;
  buffer_change_lists_lost(b);
  return(E_BUFFER_CHANGE_KEPT);
 }
 if (rec == NULL)
  return(E_BUFFER_CHANGE_KEPT);
 kept = buffer_change_close(b, rec);
 buffer_lone_change_end(b, b->change_newest);
 return(kept);
}

/**
 * e_buffer_key_begin - A key of the user is about to be handled in text @b.
 *
 * What the user gets: one Ctrl-U puts the cursor back where it was before the
 * key, whatever the key did and however its command makes its change (a letter,
 * a deletion to either side, a block, a line, Change All).  A change no key made,
 * one a server's or the assistant's answer brings, has no such place.
 */
void e_buffer_key_begin(BUFFER *b)
{
 b->key_held = 1;
 b->key_at = b->b;
 b->key_inside = b->typed_inside;
 b->typed_inside = 0;
 if (!b->paste_join)           /* the rows of a paste's keys are filled once, at its end */
  b->key_first = b->key_last = -1;
 buffer_block_get(b, b->key_blk);
 b->key_blk_kind = buffer_block_kind(b);
 buffer_markers_get(b, b->key_mk);
}

/* Open the step the key has just closed again, for the rows its settle wraps anew:
   nothing where it is still open. */
static void buffer_key_step_open(BUFFER *b)
{
 if (b->step_depth > 0)
  return;
 memcpy(b->step_blk, b->key_blk, sizeof b->step_blk);
 b->step_blk_kind = b->key_blk_kind;
 memcpy(b->step_mk, b->key_mk, sizeof b->step_mk);
 b->step_mk_named = 0;
 b->step_pushed = 1;
 b->step_refused = 0;
 b->step_depth = 1;
}

/* How many records the newest step of the Undo list has. */
static int buffer_newest_step_pieces(const BUFFER *b)
{
 const Undo *rec;
 int n = 0;

 for (rec = b->ud; rec != NULL; rec = rec->next)
 {
  n++;
  if (!(rec->flags & E_UNDO_MORE))
   break;
 }
 return(n);
}

/**
 * e_buffer_key_settle - The key has made its changes: wrap the lines it touched
 * again as the file reader would.
 * @b: the user's text.
 *
 * What the user gets: a letter typed or deleted in a wrapped paragraph leaves no
 * row that ends early, whatever the key, and the paragraph looks as it does when
 * the file is opened again.  The rows are part of the key's one Undo step.  A key
 * that leaves its rows as the reader makes them adds nothing to that step.
 * Return: 1 when rows were wrapped again and have to be drawn, else 0.
 */
int e_buffer_key_settle(BUFFER *b)
{
 int first, line, last = b->key_last, was_open = b->step_depth > 0, fault;
 const Undo *newest = b->ud;
 unsigned serial = b->text_serial;
 POINT before, after;

 if (b->key_first < 0 || newest == NULL)
  return(0);
 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_SETTLE);
 if (last >= b->mxlines)
  last = b->mxlines - 1;
 for (first = b->key_first; last >= first; last = line - 1)
 {
  for (line = last; line > first && !wpe_row_ends_line(b, line - 1); line--)
   ;
  if (line < last || !wpe_row_ends_line(b, line) || (line > 0 && !wpe_row_ends_line(b, line - 1)))
   (void) buffer_settle_line(b, line, last, 1);
 }
 e_buffer_test_fault_leave(fault);
 b->key_first = b->key_last = -1;
 if (b->ud == newest)
 {
  if (!was_open)
   b->step_depth = b->step_pushed = 0; /* opened for rows there was no memory for: the step is as the key closed it */
  return(b->text_serial != serial);
 }
 after = b->b;
 before = (newest->flags & E_UNDO_KEY_AT) ? newest->key_at : b->key_at;    /* a paste's first key */
 e_buffer_cursor_view_keep(b, buffer_newest_step_pieces(b), &before, &after);
 if (!was_open)
  e_buffer_step_end(b);
 return(1);
}

/** e_buffer_key_end - The key has been handled: see e_buffer_key_begin. */
void e_buffer_key_end(BUFFER *b)
{
 b->key_held = 0;
}

/**
 * e_buffer_step_begin - Every record pushed until step_end is one Ctrl-U.
 *
 * The bracket of one user action that changes the text in several pieces:
 * Enter and Tab with auto-indent, Backspace in an indent, Ctrl-K I and U,
 * Ctrl-O U, M and H, Change All, a tool's rewrite with its hook, and every
 * Undo or Redo of such a step.  A command opens it before its first change
 * and closes it after its last.  One Ctrl-U or Ctrl-R replays the whole
 * step, whole or not at all, and Num. Undo counts steps, never pieces, so
 * the list is never cut inside one.  Nests: an action that calls another
 * bracketed one stays one step.
 */
void e_buffer_step_begin(BUFFER *b)
{
 if (b->step_depth == 0)
 {
  b->step_pushed = 0;
  b->step_refused = 0;
  buffer_block_get(b, b->step_blk);
  b->step_blk_kind = buffer_block_kind(b);
  b->step_mk_named = 0;
  buffer_markers_get(b, b->step_mk);
 }
 b->step_depth++;
}

/**
 * e_buffer_step_token - Note the step an action has just closed, to join a
 * later change to it.
 * @b: the buffer; @t: receives the token.
 *
 * Called right after e_buffer_step_end.  The token is usable only when that
 * step added at least one record: an action that changed nothing leaves the
 * user's own newest step on the list, which no later change may join.  It
 * keeps the block as it was before the step.
 */
void e_buffer_step_token(BUFFER *b, WpeStepToken *t)
{
 t->usable = b->step_depth == 0 && b->step_pushed >= 1;
 t->serial = b->text_serial;
 t->blk[0] = b->step_blk[0];
 t->blk[1] = b->step_blk[1];
}

/**
 * e_buffer_step_resume - Open again the step an action just closed, so a
 * change made later joins it.
 * @b: the buffer; @t: the token e_buffer_step_token gave for that step.
 *
 * For a change that is applied in two moments with the user's keys refused
 * in between (an accepted assistant change and the reformatting its hook
 * makes when it ends): one Ctrl-U takes back both.  Nothing is kept open
 * across the key loop, whose check closes a step left open; the step is
 * opened here and closed by the caller in the same call.  The step keeps
 * the block it had before the action, so a Ctrl-U that brings back no text
 * gives the user that block.
 * Return: 1 when the step is open again; 0 when the token is not usable,
 * the text changed since (a record linked or taken off, or a change that
 * kept no record) or a step is open, and nothing was done.
 */
int e_buffer_step_resume(BUFFER *b, const WpeStepToken *t)
{
 if (!t->usable || t->serial != b->text_serial || b->step_depth != 0)
  return(0);
 b->step_blk[0] = t->blk[0];
 b->step_blk[1] = t->blk[1];
 b->step_mk_named = 0;
 buffer_markers_get(b, b->step_mk);
 if (b->ud != NULL && b->ud->mk_view != NULL)      /* where they stood when the step first began */
  memcpy(b->step_mk, b->ud->mk_view->before, sizeof b->step_mk);
 b->step_pushed = 1;
 b->step_refused = 0;
 b->step_depth = 1;
 return(1);
}

/**
 * e_buffer_step_text_same - Is the text still as the step left it?
 * @b: the buffer; @t: a token e_buffer_step_token gave for its last step.
 *
 * What the user gets: text that arrives in a second moment (a formatter's
 * copy of a file the assistant just changed) is not put over a change the
 * user made in between, and the caller asks the owner instead of reading the
 * buffer's counters.  A change that kept no record counts as a change, so a
 * rewrite no Ctrl-U takes back is seen too.
 * Return: 1 when nothing changed the text since the token, else 0.
 */
static int e_buffer_step_text_same(const BUFFER *b, const WpeStepToken *t)
{
 if (b == NULL || t == NULL)
  return(0);
 return(t->serial == b->text_serial);
}

/**
 * e_buffer_step_later_begin - Open the step a later change of the text
 * belongs to.
 * @b: the buffer; @t: the token of the step an action just closed.
 *
 * What the user gets: a change that arrives in a second moment (the text a
 * formatter made of a file the assistant just wrote) is one Ctrl-U with the
 * action it follows, and is refused instead when the user changed the text
 * themselves in between, so their change is never written over.  The caller
 * puts its text in and closes the step.
 * Return: E_BUFFER_STEP_JOINED or E_BUFFER_STEP_OWN with a step open,
 * E_BUFFER_STEP_REFUSED with nothing opened (also when a step is open
 * already: that one belongs to somebody else).
 */
int e_buffer_step_later_begin(BUFFER *b, const WpeStepToken *t)
{
 if (b == NULL || t == NULL)
  return(E_BUFFER_STEP_REFUSED);
 if (b->step_depth != 0 || !e_buffer_step_text_same(b, t))
  return(E_BUFFER_STEP_REFUSED);
 if (t->usable)
 {
  if (!e_buffer_step_resume(b, t))
   return(E_BUFFER_STEP_REFUSED);
  return(E_BUFFER_STEP_JOINED);
 }
 e_buffer_step_begin(b);
 return(E_BUFFER_STEP_OWN);
}

/* The places of the ten markers of @b's window.  Return: 0 for a buffer with
   no window of its own, whose markers are then all unset. */
static int buffer_markers_get(const BUFFER *b, POINT *mk)
{
 SCHIRM *s = b->f != NULL ? e_window_screen(b->f) : NULL;
 int n;

 for (n = 0; n < E_MARKERS; n++)
 {
  mk[n].x = -1;
  mk[n].y = -1;
  if (s != NULL)
   mk[n] = s->pt[n];
 }
 return(s != NULL);
}

/* Is any marker of @mk set? */
static int buffer_markers_any(const POINT *mk)
{
 int n;

 for (n = 0; n < E_MARKERS; n++)
  if (mk[n].y >= 0)
   return(1);
 return(0);
}

/* A view that holds no marker and names no places, or NULL with no memory. */
static WpeMarkerView *buffer_marker_view_new(void)
{
 WpeMarkerView *v = malloc(sizeof *v);
 int n;

 if (v == NULL)
  return(NULL);
 memset(v, 0, sizeof *v);
 v->places.top = -1;
 for (n = 0; n < E_MARKERS; n++)
  v->before[n].x = v->before[n].y = v->after[n].x = v->after[n].y = -1;
 return(v);
}

/* The step just closed made records: its newest record keeps where each
   marker stood before it and stands now, and the places its command named,
   when it did.  Equal rows are then never taken for one another at Ctrl-U.
   With no memory for it Ctrl-U carries the markers by the records alone. */
static void buffer_step_markers_keep(BUFFER *b)
{
 WpeMarkerView *v;
 POINT after[E_MARKERS];
 int named = b->step_mk_named;

 b->step_mk_named = 0;
 if (b->ud == NULL || b->shell || b->replaying != E_BUFFER_REPLAY_NONE || !buffer_markers_get(b, after))
  return;
 if (!named && !buffer_markers_any(b->step_mk) && !buffer_markers_any(after))
  return;                          /* the places it named are for a marker the user sets later, too */
 v = buffer_marker_view_new();
 if (v == NULL)
  return;
 memcpy(v->before, b->step_mk, sizeof v->before);
 memcpy(v->after, after, sizeof v->after);
 if (named)
  v->places = b->step_places;
 free(b->ud->mk_view);
 b->ud->mk_view = v;
}

/**
 * e_buffer_markers_carry_begin - A command is about to change the text at
 * places it knows: note the markers near them.
 * @b: the text; @from, @to: the text that goes, or NULL when none does;
 * @at: where text comes in, or NULL when none does; @travel: whether the
 * markers on the text that goes come in with it (E_BUFFER_MARKERS_TRAVEL, a
 * block moved) or stand where it was; @c: receives the note.
 *
 * What the user gets: a marker stays with its character.  A comparison of
 * the text before and after cannot tell which of two equal letters came in,
 * and never sees that a block moved, so the command says it.  Followed by
 * e_buffer_markers_carry_end once the change is made, inside the same step.
 */
void e_buffer_markers_carry_begin(BUFFER *b, const POINT *from, const POINT *to, const POINT *at,
                                  int travel, WpeMarkerCarry *c)
{
 POINT mk[E_MARKERS];
 const POINT *p[3];
 int i, n, hi = -1;

 memset(c, 0, sizeof *c);
 c->top = -1;
 if (!buffer_markers_get(b, mk) || b->mxlines <= 0)
  return;
 p[0] = from;
 p[1] = to;
 p[2] = at;
 for (i = 0; i < 3; i++)
 {
  if (p[i] == NULL)
   continue;
  if (p[i]->y < 0 || p[i]->y >= b->mxlines)
  {
   c->top = -1;
   return;
  }
  if (c->top < 0 || p[i]->y < c->top)
   c->top = p[i]->y;
  if (p[i]->y > hi)
   hi = p[i]->y;
 }
 if (c->top < 0)
  return;
 while (c->top > 0 && !buffer_row_ends_line(&b->bf[c->top - 1]))
  c->top--;
 while (hi < b->mxlines - 1 && !buffer_row_ends_line(&b->bf[hi]))
  hi++;
 c->end = hi;
 c->lines = b->mxlines;
 for (i = c->top; i <= c->end; i++)
  c->bytes += b->bf[i].nrc;
 c->fills = at != NULL;
 c->travel = travel;
 c->pushed = b->step_pushed;
 if (at != NULL)
  c->at = c->from = c->to = buffer_span_offset(b, c->top, at);
 if (from != NULL && to != NULL)
 {
  c->from = buffer_span_offset(b, c->top, from);
  c->to = buffer_span_offset(b, c->top, to);
 }
 for (n = 0; n < E_MARKERS; n++)
  c->off[n] = (mk[n].y >= c->top && mk[n].y <= c->end) ? buffer_marker_place(b, c->top, &mk[n])
                                                      : BUFFER_NO_PLACE;
}

/* The byte the marker on byte @off goes to, when @in bytes came in. */
static int buffer_marker_carried(const WpeMarkerCarry *c, int off, int in)
{
 int gone = c->to - c->from;

 if (c->travel == E_BUFFER_MARKERS_TRAVEL)
 {
  if (off >= c->from && off < c->to)
   return(off + (c->at < c->from ? c->at - c->from : c->at - c->to));
  if (off >= c->at && off < c->from)
   return(off + gone);
  if (off >= c->to && off < c->at)
   return(off - gone);
  return(off);
 }
 if (off >= c->from && off < c->to)
  return(c->from);                    /* its text went: the first byte of what stands there now */
 if (off < c->from)
  return(off);
 return(off - gone + in);             /* text put in at a marker pushes it on */
}

/**
 * e_buffer_markers_carry_end - The change noted by
 * e_buffer_markers_carry_begin is made: put each marker on its character.
 * @b: the text; @c: the note.
 *
 * The step then keeps the places of the markers on both sides, so Ctrl-U
 * and Ctrl-R give each one back, unless the user has set it again since.
 */
void e_buffer_markers_carry_end(BUFFER *b, const WpeMarkerCarry *c)
{
 SCHIRM *s;
 int i, n, end, bytes = 0, in = 0;

 if (c->top < 0 || b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 if (b->step_pushed == c->pushed && buffer_keeps_history(b))
  return;                          /* no text changed and no step was made: Ctrl-U could not bring a marker back */
 end = c->end + b->mxlines - c->lines;
 for (i = c->top; i <= end && i < b->mxlines; i++)
  bytes += b->bf[i].nrc;
 if (c->fills)
  in = bytes - c->bytes + c->to - c->from;
 for (n = 0; n < E_MARKERS; n++)
  if (c->off[n] != BUFFER_NO_PLACE)
   buffer_span_point(b, c->top, buffer_marker_carried(c, c->off[n], in), &s->pt[n]);
 b->step_mk_named = 1;
 memset(&b->step_places, 0, sizeof b->step_places);
 b->step_places.top = c->top;
 b->step_places.rows_before = c->end - c->top + 1;
 b->step_places.rows_after = end - c->top + 1;
 b->step_places.from = c->from;
 b->step_places.gone = c->to - c->from;
 b->step_places.at = c->at;
 b->step_places.in = in;
 b->step_places.travel = c->travel;
}

/* Does a step just closed on @b hold several pieces of the user's own
   action?  A replay's step and a shell's are not the user's: a replay
   carries the block of the step it replays, and a shell's records join
   a replay. */
static int buffer_step_closed_grouped(const BUFFER *b)
{
 return(b->step_depth == 0 && b->step_pushed > 1 && !b->shell &&
        b->replaying == E_BUFFER_REPLAY_NONE && b->ud != NULL);
}

/**
 * e_buffer_step_keeps_same_text - The open step is a change though its text
 * reads the same after it: a move among equal letters that takes a marker of
 * the user's along.  Its record is kept, so Ctrl-U brings the marker back.
 */
void e_buffer_step_keeps_same_text(BUFFER *b)
{
 b->step_same_text = 1;
}

/**
 * e_buffer_step_end - Close a step.
 *
 * A step of several pieces keeps, on its newest record, the block as it
 * was before the action and as the action left it: a Ctrl-U of the step
 * that brings no text back gives the user the block they had, and a
 * Ctrl-R the block the action left.
 */
void e_buffer_step_end(BUFFER *b)
{
 if (b->step_depth > 0)
  b->step_depth--;
 if (buffer_step_closed_grouped(b))
  buffer_step_block_keep(b, b->ud);
 if (b->step_depth == 0)
  b->step_same_text = 0;
 if (b->step_depth == 0 && b->step_pushed > 0)
  buffer_step_markers_keep(b);
 if (b->step_depth == 0)
  b->step_mk_named = 0;
 buffer_syntax_flush(b);
}

/**
 * e_buffer_depth_check - Before each key: no cover or step may be left open.
 *
 * A cover left open by a path that returned early would silently drop the
 * undo of every later key.  The key loop calls this; a leak is written to
 * the trace and closed.  Return: 1 when one was found.
 */
int e_buffer_depth_check(BUFFER *b)
{
 if (b == NULL || (b->covered == 0 && b->step_depth == 0 && b->change_depth == 0))
  return(0);
 wpe_buffer_trace("buffer depth leak covered=%d step=%d", b->covered, b->step_depth);
 b->covered = 0;
 b->step_depth = 0;
 b->step_refused = 0;
 b->pocket = NULL;
 e_buffer_record_free(b->change_rec);
 b->change_rec = NULL;
 b->change_depth = 0;
 b->change_lost = 0;
 buffer_syntax_flush(b);
 return(1);
}

/* ---- Undo and Redo ---- */

/* Say on the status row that an Undo or a Redo was refused. */
static void buffer_replay_refused(BUFFER *b, int replaying)
{
 if (replaying == E_BUFFER_REPLAY_UNDO)
  wpe_buffer_say_nomem(b, "Undo");
 else
  wpe_buffer_say_nomem(b, "Redo");
}

/* The test fault point of an Undo or a Redo. */
static int buffer_replay_fault_point(int replaying)
{
 if (replaying == E_BUFFER_REPLAY_UNDO)
  return(E_BUFFER_FAULT_UNDO);
 return(E_BUFFER_FAULT_REDO);
}

/* Does a replay of this kind put text back where its record names ('r' the
   characters a deletion took, 's' the other half of a replacement)? */
static int buffer_record_puts_text_back(int kind)
{
 return(kind == 'r' || kind == 's');
}

/* Is a record one of the block kinds ('c' 'v' 'd')?  Its replay runs the
   block operation itself, as a step of its own. */
static int buffer_record_is_block(int kind)
{
 return(kind == 'c' || kind == 'v' || kind == 'd');
}

/* The cursor and the marks of the window as the records of a step prepared
   so far leave them: what the next record of the step is replayed against,
   before anything of the step is made.  n: how many marks the window has
   (none without a screen). */
typedef struct
{
 POINT cursor;
 POINT mark[BUFFER_MARKS_MAX];
 int n;
} BufferRunView;

/* The rows a character replay works on: [y, y + n_del) of the text with
   g_top and g_bot guard rows above and below it (0 or 1 each); opens: the
   record's text goes back to the row just past the text, which its
   deletion took, and the row is opened again first. */
typedef struct
{
 int y, n_del, g_top, g_bot, opens;
} BufferReplaySpan;

/**
 * buffer_run_view_start - The cursor and the marks a step's replay starts
 * from: the window's own, as the user left them.
 */
static void buffer_run_view_start(BUFFER *b, BufferRunView *v)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i;

 v->cursor = b->b;
 v->n = buffer_marks(b, m);
 for (i = 0; i < v->n; i++)
  v->mark[i] = *m[i];
}

/* Move running mark @p for an item that puts @n_ins lines over @n_del at
   @y, the first @changed of them changed in place: as that item's commit
   will move the window's mark. */
static void buffer_run_point_move(POINT *p, int y, int n_del, int n_ins, int changed)
{
 if (p->y < 0 || p->y < y + changed)
  return;
 if (p->y < y + n_del)
 {
  p->y = y + n_ins;
  p->x = 0;
  return;
 }
 p->y += n_ins - n_del;
}

/* After a line record's item: its commit puts the cursor and the block back
   where the record saw them, and moves the last find with the lines. */
static void buffer_run_view_after_lines(BufferRunView *v, const WpeBufferTxnSplice *sp,
                                        const Undo *rec)
{
 int i;

 for (i = 0; i < v->n; i++)
  buffer_run_point_move(&v->mark[i], sp->y, sp->n_del, buffer_txn_item_lines(sp),
                        buffer_txn_item_changed(sp));
 v->cursor = rec->b;
 if (v->n > BUFFER_MARK_END)
 {
  v->mark[BUFFER_MARK_BEGIN] = rec->a;
  v->mark[BUFFER_MARK_END] = rec->e;
 }
}

/* Is running mark @p on one of the @n rows a shell holds from row @top? */
static int buffer_run_point_in(const POINT *p, int top, int n)
{
 return(p->y >= top && p->y < top + n);
}

/* A shell's mark back on the user's rows: unset when the replay unset it. */
static void buffer_run_point_from_shell(POINT *p, const POINT *in, int top)
{
 if (in->y < 0)
 {
  p->x = -1;
  p->y = -1;
  return;
 }
 p->x = in->x;
 p->y = in->y + top;
}

/**
 * buffer_shell_seed - Give a shell the cursor @cursor and the running marks
 * that lie on its @n rows from row @top, on its own rows.
 * @cursor: on the user's rows: the cursor a replayed record names, or the
 * window's own for an editing action.
 *
 * The pieces then move or set the block exactly as the primitive does on
 * the user's text: an Undo of a deletion marks the text it puts back, and
 * Ctrl-K I reads and moves the block it shifts.  A mark the shell does not
 * hold stays unset there, so the commit moves the window's with the lines.
 */
static void buffer_shell_seed(BUFFER *shell, const BufferRunView *v, const POINT *cursor,
                              int top, int n)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, k = buffer_marks(shell, m);

 /* These are places of the user's text carried onto the shell's rows by
    the span's offset: the pieces compare them with the span (a place outside
    it stays outside, which a clamp here would change), and the commit puts
    them back on the user's rows through the owner (buffer_shell_marks_back). */
 shell->b.x = cursor->x;
 shell->b.y = cursor->y - top;
 for (i = 0; i < k && i < v->n; i++)
  if (buffer_run_point_in(&v->mark[i], top, n))
  {
   m[i]->x = v->mark[i].x;
   m[i]->y = v->mark[i].y - top;
  }
}

/* What the block of @from is, @to's block is: an action runs on a copy of the
   rows.  Whether a last line marked as a line still is the last one is asked of
   the whole text, never of the copy, which has a few rows of it. */
static void buffer_block_kind_pass(BUFFER *from, BUFFER *to)
{
 if (to->f == NULL || e_window_screen(to->f) == NULL)
  return;
 e_window_screen(to->f)->block_sign = buffer_block_sign(from);
 e_window_screen(to->f)->block_last_line = buffer_block_last_line(from);
}

/* The running cursor and marks once a rewrite commits: those the shell held
   come back from it, the others below its span move with the lines. */
static void buffer_run_view_after_shell(BufferRunView *v, BUFFER *shell, int top, int n,
                                        const BufferReplaySpan *span, int n_ins)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, k = buffer_marks(shell, m);

 for (i = 0; i < k && i < v->n; i++)
 {
  if (buffer_run_point_in(&v->mark[i], top, n))
   buffer_run_point_from_shell(&v->mark[i], m[i], top);
  else
   buffer_run_point_move(&v->mark[i], span->y, span->n_del, n_ins, 0);
 }
 v->cursor.x = shell->b.x;
 v->cursor.y = shell->b.y + top;
}

/* Does row @y of @b end its line once the items of @t so far commit?
   Return: 1, 0, or -1 when the view cannot read the row. */
static int buffer_view_row_ends_line(WpeBufferTxn *t, BUFFER *b, int y)
{
 const STRING *l;
 int row;

 if (buffer_txn_view(t, b, y, &l, &row) != E_BUFFER_OK)
  return(-1);
 return(l->s[l->len] == WPE_WR);
}

/**
 * buffer_replay_span_end - The last row a character replay from row @y0 of
 * a text of @lines rows can change.
 *
 * A deletion pulls words up from the rows below only while the row it
 * shortens goes on without a line break, and a row it empties is the first
 * that ends its line; an insertion pushes words down the same way and gives
 * the row that ends its line a new row under it.  Neither passes the first
 * row at or after @y0 + 1 that ends its line, nor the last row.
 * Return: the row, or -1 when the view cannot read one.
 */
static int buffer_replay_span_end(WpeBufferTxn *t, BUFFER *b, int y0, int lines)
{
 int y, ends;

 for (y = y0 + 1; y < lines - 1; y++)
 {
  if ((ends = buffer_view_row_ends_line(t, b, y)) < 0)
   return(-1);
  if (ends)
   return(y);
 }
 return(lines - 1);
}

/* Does an overwrite record name a character of its row?  Its replay writes
   one byte there and nowhere else. */
static int buffer_overwrite_in_row(WpeBufferTxn *t, BUFFER *b, const Undo *rec)
{
 const STRING *l;
 int row;

 if (buffer_txn_view(t, b, rec->b.y, &l, &row) != E_BUFFER_OK)
  return(0);
 return(rec->b.x >= 0 && rec->b.x < l->len);
}

/**
 * buffer_replay_span - The rows the replay of character record @rec works
 * on, as the items of @t so far leave the text.
 * @span: receives them.
 *
 * Text that goes back to the row a deletion of the last row took gets that
 * row again, opened on the shell before the replay, so Undo and Redo of
 * such a deletion bring the line back.  A record that takes text away ('a')
 * or writes over it ('p') always names a row of the text, and an overwrite
 * a character of it; one that does not is refused and traced, never
 * replayed into memory the text no longer has.
 * Return: E_BUFFER_OK or E_BUFFER_RANGE.
 */
static int buffer_replay_span(WpeBufferTxn *t, BUFFER *b, const Undo *rec,
                              BufferReplaySpan *span)
{
 int lines = buffer_txn_lines_now(t, b), y0 = rec->b.y, y1;

 memset(span, 0, sizeof(*span));
 span->y = y0;
 if (y0 == lines && y0 > 0 && buffer_record_puts_text_back(rec->type))
 {
  span->g_top = 1;
  span->opens = 1;
  return(E_BUFFER_OK);
 }
 if (y0 < 0 || y0 >= lines)
 {
  wpe_buffer_trace("buffer replay %c names a row past the text y=%d lines=%d",
                   rec->type, y0, lines);
  return(E_BUFFER_RANGE);
 }
 if (rec->type == 'p' && !buffer_overwrite_in_row(t, b, rec))
 {
  wpe_buffer_trace("buffer replay p names no character x=%d y=%d", rec->b.x, y0);
  return(E_BUFFER_RANGE);
 }
 if ((y1 = buffer_replay_span_end(t, b, y0, lines)) < 0)
  return(E_BUFFER_RANGE);
 span->n_del = y1 - y0 + 1;
 span->g_top = (y0 > 0);
 span->g_bot = (y1 + 1 < lines);
 return(E_BUFFER_OK);
}

/* Add row @rel of a span of @n_ins lines to the @n rows in @rows, once. */
static void buffer_rows_add(int *rows, int *n, int rel, int n_ins)
{
 if (rel < 0 || rel >= n_ins || buffer_brk_holds(rows, *n, rel, n_ins))
  return;
 rows[(*n)++] = rel;
}

/**
 * buffer_shell_rows - The breakpoint rows a shell's margin holds between its
 * guards, relative to its span.
 * @g_top: the shell's guard rows above the span; @n_ins: the span's lines
 * now; @extra: room for that many more rows the caller adds; @rows, @nrows:
 * receive them.
 *
 * A breakpoint the pieces of an action or a replay moved on the shell's
 * rows (a split that took a line down, a join that took one up) stays on
 * its code when the shell's rows become the user's.
 * Return: E_BUFFER_OK (*rows NULL when there is no room to take) or
 * E_BUFFER_NOMEM.
 */
static int buffer_shell_rows(BUFFER *shell, int g_top, int n_ins, int extra, int **rows,
                             int *nrows)
{
 int *brp = buffer_brp(shell), room = extra, i;

 *rows = NULL;
 *nrows = 0;
 if (brp != NULL)
  room += brp[0];
 if (room <= 0)
  return(E_BUFFER_OK);
 if ((*rows = buffer_array(room, sizeof(int))) == NULL)
  return(E_BUFFER_NOMEM);
 for (i = 1; brp != NULL && i <= brp[0]; i++)
  buffer_rows_add(*rows, nrows, brp[i] - g_top, n_ins);
 return(E_BUFFER_OK);
}

/**
 * buffer_replay_rows - The breakpoint rows the lines a replay rebuilt carry,
 * relative to its span.
 * @shell: the shell the primitive ran on; @rec: the record replayed;
 * @g_top: the shell's guard rows above the span; @rec_rel: the record's row
 * in the span; @n_ins: the span's lines now; @rows, @nrows: receive them.
 *
 * The rows the shell's lines hold once the primitive ran, and the rows the
 * record parked when the change it undoes took lines away: an Undo of a
 * joined line puts the breakpoint back on the line it was on, and only when
 * the line is back.
 * Return: E_BUFFER_OK (*rows NULL when there are none) or E_BUFFER_NOMEM.
 */
static int buffer_replay_rows(BUFFER *shell, const Undo *rec, int g_top, int rec_rel,
                              int n_ins, int **rows, int *nrows)
{
 int i;

 if (buffer_shell_rows(shell, g_top, n_ins, rec->nbrk, rows, nrows) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 for (i = 0; i < rec->nbrk; i++)
  buffer_rows_add(*rows, nrows, rec_rel + rec->brk[i], n_ins);
 return(E_BUFFER_OK);
}

/**
 * buffer_replay_lands_on_glyphs - Does character record @rec name a place of
 * the shell's rows: its column a glyph start, and for an inserted run ('a')
 * or a replacement put back ('s') the end of the bytes Undo takes out one
 * too?
 * @shell: the rows the replay will run on, whose first row is the text's row
 * @top.
 *
 * A record put back over text that changed under it (a shell run, an
 * assistant edit) could name a column inside a character; replaying it would
 * cut that character, so the Undo is refused and the text stays.  A
 * replacement's delete refused half way would leave both texts in the row,
 * so its end is asked before anything runs.
 * Return: 1 when the replay may run.
 */
static int buffer_replay_lands_on_glyphs(const BUFFER *shell, const Undo *rec, int top)
{
 int n = 0;

 if (rec->type == 'a')
  n = rec->a.x;
 else if (rec->type == 's')
  n = rec->a.y;
 return(e_buffer_change_fits(shell, rec->b.y - top, rec->b.x, n, "replay"));
}

/**
 * buffer_replay_on_a_shell - Run the primitive of character record @rec on
 * a shell holding copies of rows [@top, @top + @n) of @b, as the items of
 * @t so far leave them.
 * @v: the running cursor and marks; @span: the rows (buffer_replay_span);
 * @out: receives the shell, the caller's from then on.
 *
 * The primitive runs as a step of its own on the shell, so the shell keeps
 * every inverse it records whatever Num. Undo is.  Refused there for want
 * of memory, the user's text was never touched.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM / E_BUFFER_RANGE with nothing kept.
 */
static int buffer_replay_on_a_shell(WpeBufferTxn *t, BUFFER *b, const Undo *rec,
                                    const BufferRunView *v, int top, int n,
                                    const BufferReplaySpan *span, BUFFER **out)
{
 BUFFER *shell = e_buffer_shell_new(b, b->mx.x);
 int r;

 *out = NULL;
 if (shell == NULL)
  return(E_BUFFER_NOMEM);
 r = e_buffer_shell_fill(shell, t, b, top, n);
 if (r == E_BUFFER_OK && span->opens)
  r = e_buffer_open_row(shell, rec->b.y - top);
 if (r == E_BUFFER_OK && !buffer_replay_lands_on_glyphs(shell, rec, top))
  r = E_BUFFER_RANGE;
 if (r != E_BUFFER_OK)
 {
  e_buffer_shell_free(shell);
  return(r);
 }
 buffer_shell_seed(shell, v, &rec->b, top, n);
 buffer_block_kind_pass(b, shell);      /* the record is to say whether the block was only the mark of an Undo */
 e_buffer_step_begin(shell);
 wpe_buffer_replay_on_shell(shell, e_window_screen(shell->f), rec, top);
 e_buffer_step_end(shell);
 if (shell->refusals > 0)
 {
  e_buffer_shell_free(shell);
  return(E_BUFFER_NOMEM);
 }
 *out = shell;
 return(E_BUFFER_OK);
}

/**
 * buffer_replay_chars_prepare - Add the replay of character record @rec
 * ('a' 'r' 's' 'p') to the step's change @t.
 * @v: the running cursor and marks, moved on past this record.
 *
 * The same primitive that made the change replays it, on a shell, so an
 * Undo joins and wraps exactly as typing did; the shell's lines then become
 * one rewrite item of the step, made with the step's other records or not
 * at all.  An Undo of a joined line whose memory runs out leaves the line
 * joined, its record whole and its breakpoint parked in it.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE (the step is then
 * refused whole).
 */
static int buffer_replay_chars_prepare(WpeBufferTxn *t, BUFFER *b, const Undo *rec,
                                       BufferRunView *v)
{
 BufferReplaySpan span;
 BUFFER *shell;
 int *rows, nrows, top, n, n_ins, r;

 if ((r = buffer_replay_span(t, b, rec, &span)) != E_BUFFER_OK)
  return(buffer_txn_refuse(t, r));
 top = span.y - span.g_top;
 n = span.g_top + span.n_del + span.g_bot;
 if ((r = buffer_replay_on_a_shell(t, b, rec, v, top, n, &span, &shell)) != E_BUFFER_OK)
  return(buffer_txn_refuse(t, r));
 n_ins = shell->mxlines - span.g_top - span.g_bot;
 if (buffer_replay_rows(shell, rec, span.g_top, rec->b.y - span.y, n_ins, &rows, &nrows)
     != E_BUFFER_OK)
 {
  e_buffer_shell_free(shell);
  return(buffer_txn_refuse(t, E_BUFFER_NOMEM));
 }
 buffer_run_view_after_shell(v, shell, top, n, &span, n_ins);
 r = e_buffer_txn_rewrite(t, b, span.y, span.n_del, shell, span.g_top, span.g_bot, rows,
                          nrows);
 free(rows);
 return(r);
}

/* Add the replay of line record @rec to the step's change @t, and move the
   running cursor and marks @v on past it. */
static int buffer_replay_lines_prepare(WpeBufferTxn *t, BUFFER *b, Undo *rec,
                                       BufferRunView *v)
{
 int r = e_buffer_txn_replay_lines(t, b, rec);

 if (r == E_BUFFER_OK)
  buffer_run_view_after_lines(v, &t->sp[t->nsp - 1], rec);
 return(r);
}

/* Add the replay of one record of a step to its change @t. */
static int buffer_replay_prepare(WpeBufferTxn *t, BUFFER *b, Undo *rec, BufferRunView *v)
{
 if (rec->type == E_UNDO_LINES)
  return(buffer_replay_lines_prepare(t, b, rec, v));
 if (buffer_record_is_char(rec->type))
  return(buffer_replay_chars_prepare(t, b, rec, v));
 wpe_buffer_trace("buffer replay of a record of kind %c", rec->type);
 return(buffer_txn_refuse(t, E_BUFFER_RANGE));
}

/* Does the step @rec belongs to go on with the record below it?  A block
   record is a step of its own: one met inside a step ends the step before
   it, traced. */
static int buffer_step_goes_on(const Undo *rec)
{
 if (!(rec->flags & E_UNDO_MORE) || rec->next == NULL)
  return(0);
 if (!buffer_record_is_block(rec->next->type))
  return(1);
 wpe_buffer_trace("buffer step holds a block record");
 return(0);
}

/* One side of a step's replay, read as one text: the rows as they stand
   (t NULL) or as the prepared items @t leave them, up to row @end. */
typedef struct
{
 WpeBufferTxn *t;
 BUFFER *b;
 int end;
} BufferTextSide;

/* The rows the prepared items of @t on @b can change: from row @top, up to
   @tail rows before the end of the text on either side; @lines_after: the
   row count once they commit.  No item changes a row above the highest
   one any item starts at, nor one below the fewest rows any item leaves
   under it. */
static void buffer_txn_changed_rows(WpeBufferTxn *t, BUFFER *b, int *top, int *tail,
                                    int *lines_after)
{
 const WpeBufferTxnSplice *sp;
 int i, lines = b->mxlines, under;

 *top = lines;
 *tail = lines;
 for (i = 0; i < t->nsp; i++)
 {
  sp = &t->sp[i];
  if (sp->b != b)
   continue;
  if (sp->y < *top)
   *top = sp->y;
  under = lines - sp->y - sp->n_del;
  if (under < *tail)
   *tail = under;
  lines += buffer_txn_item_lines(sp) - sp->n_del;
 }
 *lines_after = lines;
}

/* Row @y of side @sd.  Return: E_BUFFER_OK or E_BUFFER_RANGE. */
static int buffer_side_row(const BufferTextSide *sd, int y, const STRING **l)
{
 int has_row;

 if (sd->t == NULL)
 {
  *l = &sd->b->bf[y];
  return(E_BUFFER_OK);
 }
 return(buffer_txn_view(sd->t, sd->b, y, l, &has_row));
}

/* The bytes row @l adds to the text: its own and its line break, if any. */
static int buffer_row_text_bytes(const STRING *l)
{
 if (l->s[l->len] == WPE_WR)
  return(l->len + 1);
 return(l->len);
}

/* Byte @p of side @sd: the row's byte, or its line break just past it. */
static int buffer_side_byte(const BufferTextSide *sd, const POINT *p, int *c)
{
 const STRING *l;

 if (buffer_side_row(sd, p->y, &l) != E_BUFFER_OK)
  return(E_BUFFER_RANGE);
 if (p->x < l->len)
  *c = l->s[p->x];
 else
  *c = '\n';
 return(E_BUFFER_OK);
}

/* Settle @p on a byte side @sd has: a place past a row's last byte is the
   start of the next row, and past the last row compared is @sd->end. */
static int buffer_side_settle(const BufferTextSide *sd, POINT *p)
{
 const STRING *l;

 while (p->y < sd->end)
 {
  if (buffer_side_row(sd, p->y, &l) != E_BUFFER_OK)
   return(E_BUFFER_RANGE);
  if (p->x < buffer_row_text_bytes(l))
   return(E_BUFFER_OK);
  p->y++;
  p->x = 0;
 }
 p->x = 0;
 return(E_BUFFER_OK);
}

/* Step @p back to the byte before it on side @sd.  The caller knows there
   is one. */
static int buffer_side_back(const BufferTextSide *sd, POINT *p)
{
 const STRING *l;

 if (p->x > 0)
 {
  p->x--;
  return(E_BUFFER_OK);
 }
 do
 {
  if (--p->y < 0 || buffer_side_row(sd, p->y, &l) != E_BUFFER_OK)
   return(E_BUFFER_RANGE);
 } while (buffer_row_text_bytes(l) == 0);
 p->x = buffer_row_text_bytes(l) - 1;
 return(E_BUFFER_OK);
}

/* Is settled place @a before settled place @b? */
static int buffer_point_before(const POINT *a, const POINT *b)
{
 return(a->y < b->y || (a->y == b->y && a->x < b->x));
}

/* Walk both sides from @pa and @pb while their bytes agree; each stops on
   the first byte that differs or at the end of its side. */
static int buffer_sides_prefix(const BufferTextSide *a, const BufferTextSide *b, POINT *pa,
                               POINT *pb)
{
 int ca, cb;

 for (;;)
 {
  if (buffer_side_settle(a, pa) != E_BUFFER_OK || buffer_side_settle(b, pb) != E_BUFFER_OK)
   return(E_BUFFER_RANGE);
  if (pa->y >= a->end || pb->y >= b->end)
   return(E_BUFFER_OK);
  if (buffer_side_byte(a, pa, &ca) != E_BUFFER_OK || buffer_side_byte(b, pb, &cb) != E_BUFFER_OK)
   return(E_BUFFER_RANGE);
  if (ca != cb)
   return(E_BUFFER_OK);
  pa->x++;
  pb->x++;
 }
}

/* Walk both sides back from their ends while their bytes agree, never
   before where the common start stopped (@pa, @pb): @ea and @eb receive the
   first byte of the common end on each side. */
static int buffer_sides_suffix(const BufferTextSide *a, const BufferTextSide *b,
                               const POINT *pa, const POINT *pb, POINT *ea, POINT *eb)
{
 POINT na, nb;
 int ca, cb;

 ea->x = eb->x = 0;
 ea->y = a->end;
 eb->y = b->end;
 while (buffer_point_before(pa, ea) && buffer_point_before(pb, eb))
 {
  na = *ea;
  nb = *eb;
  if (buffer_side_back(a, &na) != E_BUFFER_OK || buffer_side_back(b, &nb) != E_BUFFER_OK)
   return(E_BUFFER_RANGE);
  if (buffer_side_byte(a, &na, &ca) != E_BUFFER_OK ||
      buffer_side_byte(b, &nb, &cb) != E_BUFFER_OK)
   return(E_BUFFER_RANGE);
  if (ca != cb)
   return(E_BUFFER_OK);
  *ea = na;
  *eb = nb;
 }
 return(E_BUFFER_OK);
}

/**
 * buffer_step_records_run - Do the @n records from @top only bring text
 * back, each right behind the one before it?
 * @blk: receives the begin of the first and the end of the last.
 *
 * Ctrl-R of an Enter with auto-indent brings the line break, then the
 * indent: the records say where, while a comparison of the rows would take
 * the new row for it when the line below is indented the same.
 * Return: 1 with @blk set, else 0.
 */
static int buffer_step_records_run(const Undo *top, int n, POINT *blk)
{
 const Undo *rec = top;
 int i;

 for (i = 0; i < n; i++, rec = rec->next)
 {
  if (rec == NULL || rec->type != E_UNDO_LINES || rec->change != 'r' || rec->n_out <= 0 || rec->n_in != 0)
   return(0);
  if (i == 0)
   blk[0] = rec->start_back;
  else if (rec->start_back.y != blk[1].y || rec->start_back.x != blk[1].x)
   return(0);
  blk[1] = rec->end_back;
 }
 return(n > 0);
}

/**
 * buffer_step_inserted_span - Where the text a prepared step replay @t
 * makes holds bytes the text before it lacks, when they are one run.
 * @blk: receives the run's begin and end, on the rows the replay leaves.
 *
 * An Undo of a step that deleted text in several pieces (Backspace in an
 * indent, Ctrl-K U) and a Redo of one that inserted it (Enter with
 * auto-indent, Ctrl-O U) mark exactly what came back, from its first byte
 * to its last, as the Undo of a single deletion does.  Read before the
 * replay commits, while the rows before it are still there.
 * Return: 1 with @blk set; 0 when the change is not one run of new bytes.
 */
static int buffer_step_inserted_span(WpeBufferTxn *t, BUFFER *b, POINT *blk)
{
 BufferTextSide before, after;
 POINT pa, pb, ea, eb;
 int top, tail, lines_after;

 buffer_txn_changed_rows(t, b, &top, &tail, &lines_after);
 before.t = NULL;
 before.b = b;
 before.end = b->mxlines - tail;
 after.t = t;
 after.b = b;
 after.end = lines_after - tail;
 pa.x = pb.x = 0;
 pa.y = pb.y = top;
 if (buffer_sides_prefix(&before, &after, &pa, &pb) != E_BUFFER_OK ||
     buffer_sides_suffix(&before, &after, &pa, &pb, &ea, &eb) != E_BUFFER_OK)
  return(0);
 if (buffer_point_before(&pa, &ea) || !buffer_point_before(&pb, &eb))
  return(0);
 blk[0] = pb;
 blk[1] = eb;
 return(1);
}

/**
 * buffer_step_block_after_replay - Where the block stands after a Ctrl-U
 * or Ctrl-R of a step of several pieces (newest record @top).
 * @inserted: the run of text the replay brought, or NULL when it brought
 * no single run.
 *
 * The block covers the whole run that came back, from its first byte to
 * its last, never only the piece replayed last.  A replay that brought no
 * single run gives the block the user had before the action (Undo) or the
 * one the action left (Redo).
 */
static void buffer_step_block_after_replay(BUFFER *b, const Undo *top, const POINT *inserted)
{
 if (inserted != NULL)
 {
  buffer_block_set(b, inserted);
  if (!(top->flags & E_UNDO_STEP_BLOCK))
   buffer_replay_marks(b, &top->a, &top->e);
  else if (b->replaying == E_BUFFER_REPLAY_UNDO)
   buffer_replay_marks(b, &top->blk_before[0], &top->blk_before[1]);
  else
   buffer_replay_marks(b, &top->blk_after[0], &top->blk_after[1]);
  return;
 }
 b->replay_marked = 0;               /* from here on the block is the user's, not that of a piece */
 if (!(top->flags & E_UNDO_STEP_BLOCK))
 {
  wpe_buffer_trace("buffer step without its block");
  return;
 }
 if (b->replaying == E_BUFFER_REPLAY_UNDO)
  buffer_block_set(b, top->blk_before);
 else
  buffer_block_set(b, top->blk_after);
}

/* The newest record a replay just pushed onto the other list. */
static Undo *buffer_replay_pushed_head(BUFFER *b)
{
 if (b->replaying == E_BUFFER_REPLAY_UNDO)
  return(b->rd);
 return(b->ud);
}

/**
 * buffer_replay_step - Replay the step of character and line records that
 * starts at @top as one change.
 * @taken: receives how many records the step held, 0 when it was refused.
 *
 * Every record of the step is prepared first, each against what the ones
 * before it leave (the join of an Enter with auto-indent against the
 * indent's deletion); then the room on the margin is taken once, and only
 * then is anything made.  So a Ctrl-U or Ctrl-R refused for want of memory
 * leaves the text, the block, the breakpoints and both lists as they were,
 * never one part of the step made and the other not.  The block of a step
 * of several pieces then covers what the whole step brought back
 * (buffer_step_block_after_replay).
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE.
 */
static int buffer_replay_step(BUFFER *b, Undo *top, int *taken)
{
 WpeBufferTxn t;
 BufferRunView v;
 Undo *rec = top, *pushed;
 POINT span[BUFFER_BLOCK_MARKS];
 int r, inserted = 0;

 *taken = 0;
 e_buffer_txn_begin(&t);
 buffer_run_view_start(b, &v);
 for (;;)
 {
  r = wpe_buffer_work_stop() ? E_BUFFER_STOPPED : buffer_replay_prepare(&t, b, rec, &v);
  if (r != E_BUFFER_OK)
  {
   e_buffer_txn_abort(&t);
   *taken = 0;
   return(r);
  }
  (*taken)++;
  if (!buffer_step_goes_on(rec))
   break;
  rec = rec->next;
 }
 if (*taken > 1 && buffer_step_records_run(top, *taken, span))
  inserted = 1;
 else if (*taken > 1 || (top->flags & E_UNDO_STEP_BLOCK))
  inserted = buffer_step_inserted_span(&t, b, span);
 r = wpe_buffer_work_finish() ? E_BUFFER_STOPPED : e_buffer_txn_commit(&t);
 if (r == E_BUFFER_STOPPED)
  e_buffer_txn_abort(&t);
 if (r != E_BUFFER_OK)
 {
  *taken = 0;
  return(r);
 }
 pushed = buffer_replay_pushed_head(b);
 buffer_step_block_pass(top, pushed);
 if (*taken == 1)
  buffer_replay_block_pass(top, pushed);   /* one record: its inverse is the one pushed */
 if (top->flags & (E_UNDO_CURSOR_VIEW | E_UNDO_BLOCK_AS_STEP))
 {
  buffer_step_block_after_replay(b, top, NULL);   /* the step's own block, not the text it brought */
  return(r);
 }
 if (*taken <= 1 && !(top->flags & E_UNDO_STEP_BLOCK))
  return(r);                    /* a paste's one record is a step: it keeps its block */
 if (inserted)
  buffer_step_block_after_replay(b, top, span);
 else
  buffer_step_block_after_replay(b, top, NULL);
 return(r);
}

/**
 * e_buffer_apply_chars - Make the character change that record @rec
 * describes, as one change that is whole or not made at all.
 * @b: the buffer; @s: its screen (the marks are read from the window of @b);
 * @rec: an 'a' 'r' 's' or 'p' record, read only, as its Undo would run it
 * ('a': @rec->a.x characters leave from @rec->b).
 *
 * The primitive that types or deletes runs on a shell holding copies of the
 * rows it can touch; the shell's lines replace the user's rows only when
 * everything it needs was had, and its Undo record goes on the buffer's list
 * with them.  So a deletion inside a line (Block > Delete, Edit > Cut) that
 * runs out of memory leaves the text, the block and the breakpoints as they
 * were, never made without a Ctrl-U to take it back.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM (nothing changed) or E_BUFFER_RANGE
 * (@rec names text the buffer does not have; nothing changed).
 */
int e_buffer_apply_chars(BUFFER *b, SCHIRM *s, const Undo *rec)
{
 WpeBufferTxn t;
 BufferRunView v;
 int r;

 (void) s;
 e_buffer_txn_begin(&t);
 e_buffer_step_begin(b);
 buffer_run_view_start(b, &v);
 r = buffer_replay_chars_prepare(&t, b, rec, &v);
 if (r == E_BUFFER_OK)
  r = e_buffer_txn_commit(&t);
 else
  e_buffer_txn_abort(&t);
 e_buffer_step_end(b);
 return(r);
}

/* ---- an editing action of several pieces ---- */

/**
 * buffer_action_span - The rows action @a may change when its pieces work
 * on rows @y0 to @y1 of its buffer, with the guard rows around them.
 *
 * The rule of a character replay, applied from the action's last row: a
 * deletion on @y1 pulls words up only while @y1 goes on without a line
 * break and takes a whole row only at the first hard one; an insertion
 * pushes words down while the rows are soft and opens a row only below a
 * full hard one; nothing above @y0 is touched.  So the copy the pieces run
 * on holds every row they can change, and the rows past it are checked
 * unchanged at the commit.
 * Return: E_BUFFER_OK, or E_BUFFER_RANGE (traced) for rows past the text.
 */
static int buffer_action_span(WpeBufferAction *a, int y0, int y1)
{
 int lines = buffer_txn_lines_now(&a->t, a->b), end;

 if (y0 < 0 || y1 >= lines)
 {
  wpe_buffer_trace("buffer action names rows past the text y0=%d y1=%d lines=%d", y0, y1,
                   lines);
  return(E_BUFFER_RANGE);
 }
 if ((end = buffer_replay_span_end(&a->t, a->b, y1, lines)) < 0)
  return(E_BUFFER_RANGE);
 a->y0 = y0;
 a->n_del = end - y0 + 1;
 a->g_top = (y0 > 0);
 a->g_bot = (end + 1 < lines);
 return(E_BUFFER_OK);
}

/**
 * buffer_action_shell - The shell action @a's pieces run on: copies of its
 * span and guards, with the window's cursor and the marks that lie on them.
 *
 * Its records are kept as one step whatever Num. Undo is, so every piece's
 * Undo reaches the user's list at the commit.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE, nothing kept on a
 * refusal.
 */
static int buffer_action_shell(WpeBufferAction *a)
{
 BufferRunView v;
 BUFFER *shell;
 int top = a->y0 - a->g_top, n = a->g_top + a->n_del + a->g_bot, r;

 if ((shell = e_buffer_shell_new(a->b, a->b->mx.x)) == NULL)
  return(E_BUFFER_NOMEM);
 if ((r = e_buffer_shell_fill(shell, &a->t, a->b, top, n)) != E_BUFFER_OK)
 {
  e_buffer_shell_free(shell);
  return(r);
 }
 buffer_run_view_start(a->b, &v);
 buffer_shell_seed(shell, &v, &v.cursor, top, n);
 buffer_block_kind_pass(a->b, shell);
 e_buffer_step_begin(shell);
 a->shell = shell;
 return(E_BUFFER_OK);
}

/**
 * buffer_action_end - Action @a is over, made or refused for @r.
 *
 * Refused for want of memory, the status row says so once, in the action's
 * own words; refused for the shape of the text (a piece that reached past
 * its span, a row wider than Max. Columns) it says that once, with that
 * reason, and the trace names the row.  Memory a test refused to the action
 * is back.
 * Return: @r.
 */
static int buffer_action_end(WpeBufferAction *a, int r)
{
 if (r == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(a->b, a->what);
 else if (r == E_BUFFER_RANGE)
  wpe_buffer_say_shape(a->b, a->what);
 e_buffer_test_fault_leave(a->fault);
 a->fault = 0;
 return(r);
}

/* Give back everything action @a took and end it, refused for @r. */
static int buffer_action_refused(WpeBufferAction *a, int r)
{
 e_buffer_shell_free(a->shell);
 a->shell = NULL;
 e_buffer_txn_abort(&a->t);
 return(buffer_action_end(a, r));
}

/**
 * e_buffer_action_begin - An editing action of several pieces begins on
 * rows @y0 to @y1 of @b.
 * @a: on the caller's stack, for this action; @point: its test fault point
 * (E_BUFFER_FAULT_*); @what: the action, in the user's words.
 *
 * The action then runs its pieces on (@a->shell, @a->shell->f->s) instead
 * of the user's buffer and screen, and calls e_buffer_action_commit.  A
 * window the user cannot change refuses it here, said once, where each
 * piece would say it again.  Rows @y1 < @y0 are an action with nothing to
 * do (Ctrl-K I over a block inside one row): nothing is begun, taken or
 * traced.
 * Return: E_BUFFER_OK with @a->shell set; E_BUFFER_NOTHING, E_BUFFER_LOCKED,
 * E_BUFFER_NOMEM (said) or E_BUFFER_RANGE (said and traced), with nothing kept and
 * the user's text, cursor and marks as they were.
 */
int e_buffer_action_begin(WpeBufferAction *a, BUFFER *b, int y0, int y1, int point,
                          const char *what)
{
 int r;

 a->b = b;
 a->shell = NULL;
 a->what = what;
 a->fault = 0;
 a->y0 = a->n_del = a->g_top = a->g_bot = 0;
 e_buffer_txn_begin(&a->t);           /* takes no memory: an abort is always safe */
 if (y1 < y0)
  return(E_BUFFER_NOTHING);
 if (e_buffer_change_refused(b))
  return(E_BUFFER_LOCKED);
 a->fault = e_buffer_test_fault_enter(point);
 r = buffer_action_span(a, y0, y1);
 if (r == E_BUFFER_OK)
  r = buffer_action_shell(a);
 if (r != E_BUFFER_OK)
  return(buffer_action_refused(a, r));
 return(E_BUFFER_OK);
}

/**
 * e_buffer_action_commit - Make action @a: the rows its pieces left on the
 * shell become the user's, whole, or nothing changes.
 *
 * The rows, the breakpoints the pieces moved, every piece's Undo record (one
 * Ctrl-U for the action, inside the step the caller keeps open), the cursor,
 * the marks and the modified count arrive in one change.  A piece refused
 * for want of memory on the shell refuses the whole action: the user's
 * text, marks, breakpoints and both Undo lists stay as they were, and the
 * status row says once that the action was not made.  The shell is freed
 * either way.
 * Return: E_BUFFER_OK, E_BUFFER_NOMEM or E_BUFFER_RANGE.
 */
int e_buffer_action_commit(WpeBufferAction *a)
{
 BUFFER *shell = a->shell;
 int *rows, nrows, n_ins, r;

 if (shell == NULL)
  return(buffer_action_refused(a, E_BUFFER_RANGE));
 e_buffer_step_end(shell);
 if (shell->refusals > 0)
  return(buffer_action_refused(a, E_BUFFER_NOMEM));
 if (wpe_buffer_work_finish())
  return(buffer_action_refused(a, E_BUFFER_STOPPED));
 n_ins = shell->mxlines - a->g_top - a->g_bot;
 if (buffer_shell_rows(shell, a->g_top, n_ins, 0, &rows, &nrows) != E_BUFFER_OK)
  return(buffer_action_refused(a, E_BUFFER_NOMEM));
 a->shell = NULL;                     /* the rewrite takes it, whatever it returns */
 e_buffer_txn_rewrite(&a->t, a->b, a->y0, a->n_del, shell, a->g_top, a->g_bot, rows, nrows);
 free(rows);
 r = e_buffer_txn_commit(&a->t);
 return(buffer_action_end(a, r));
}

/**
 * e_buffer_action_abort - Give action @a up before its commit: the shell
 * goes and nothing the user has changes.
 *
 * For a caller that finds, after e_buffer_action_begin, that it has nothing
 * to make after all; it can never leak the shell or leave a test's memory
 * fault on.
 */
void e_buffer_action_abort(WpeBufferAction *a)
{
 buffer_action_refused(a, E_BUFFER_OK);
}

/**
 * buffer_replay_block - Replay block record @rec ('c' 'v' 'd'), a step of
 * its own, through the block operation itself.
 *
 * The block operation is a change of its own, whole or not at all; refused,
 * the cursor goes back to where the user had it.
 * Return: as wpe_buffer_replay_kind.
 */
static int buffer_replay_block(BUFFER *b, SCHIRM *s, Undo *rec)
{
 POINT cursor = b->b;
 int r;

 e_buffer_cursor_set(b, rec->b.y, rec->b.x);
 r = wpe_buffer_replay_kind(b, s, rec);
 if (r != E_BUFFER_OK)
  e_buffer_cursor_set(b, cursor.y, cursor.x);
 return(r);
}

/* Replay the step at the top of a list.  @taken: receives how many records
   it used up. */
static int buffer_replay_records(BUFFER *b, SCHIRM *s, Undo *top, int *taken)
{
 int r;

 if (!buffer_record_is_block(top->type))
  return(buffer_replay_step(b, top, taken));
 r = buffer_replay_block(b, s, top);
 *taken = (r == E_BUFFER_OK);
 return(r);
}

/* Free the @n records of a step just replayed, from the top of its list. */
static void buffer_records_drop(Undo **list, int n)
{
 Undo *rec;

 for (; n > 0 && *list != NULL; n--)
 {
  rec = *list;
  *list = rec->next;
  e_buffer_record_free(rec);
 }
}

/**
 * buffer_marks_inside - Every mark set stands in the text after an Undo or
 * a Redo.
 * @b: the buffer just replayed.
 *
 * A replay sets the block from its record.  When the text it rebuilt is
 * shorter than the record remembers, a mark past the end would make the
 * next block command (Ctrl-K V, Ctrl-K Y) work on rows the text no longer
 * has; it is pulled back to the end of the text instead.
 */
static void buffer_marks_inside(BUFFER *b)
{
 POINT *m[BUFFER_MARKS_MAX];
 int i, n = buffer_marks(b, m);

 for (i = 0; i < n; i++)
  buffer_mark_pull_inside(b, m[i]);
}

/**
 * e_buffer_marks_inside - Every mark of the window, and the anchor a Shift
 * key selects from, stands inside the text, never past the end of its row.
 * @b: the buffer of the window the next key goes to.
 *
 * Called before each key is read.  A key that changed the text in place
 * (Backspace, a typed character in overwrite mode) does not move the anchor
 * the previous key left; a Shift key would then make a block that ends past
 * a line break, and Ctrl-O H, U or M would write a byte behind the break,
 * which Save loses.  Just after a line break is the start of the next row.
 */
void e_buffer_marks_inside(BUFFER *b)
{
 buffer_marks_inside(b);
 if (b->f != NULL && e_window_screen(b->f) != NULL)
  buffer_mark_pull_inside(b, &e_window_screen(b->f)->ks);
 e_buffer_markers_settle(b);
}

/**
 * e_buffer_step_pieces - How many records the open step holds so far.
 */
int e_buffer_step_pieces(const BUFFER *b)
{
 return(b->step_pushed);
}

/**
 * e_buffer_redo_view_keep - The @n newest records of the Undo list stand for
 * a step whose Redo ends with the cursor where it is now and the block
 * empty there.
 *
 * A paste in the selection mode leaves the cursor after the pasted text and
 * nothing selected; the records alone would give Redo the cursor from before
 * the paste, or the pasted text as the block.
 */
void e_buffer_redo_view_keep(BUFFER *b, int n)
{
 Undo *rec;

 for (rec = b->ud; rec != NULL && n > 0; rec = rec->next, n--)
 {
  rec->flags |= E_UNDO_REDO_VIEW;
  rec->redo_at = b->b;
 }
}

/**
 * e_buffer_cursor_view_keep - The @n newest records of the Undo list stand
 * for a step that has a place for the cursor on each side: Ctrl-U ends with
 * the cursor at @before, Ctrl-R with it at @after.
 *
 * A command that keeps the cursor on its text (the comment commands) changes
 * rows the cursor is not on; the records alone would put the cursor where
 * the first changed byte is, not where the user was.
 *
 * With a block marked, each record also gets E_UNDO_STEP_BLOCK: a replay of a
 * CURSOR_VIEW step takes its block from the step (buffer_step_block_after_replay),
 * not from the text it brought back, so the step must hold the block as it
 * began and as it ended.  With no block there is nothing to hold, and the
 * replay leaves the block empty.
 */
void e_buffer_cursor_view_keep(BUFFER *b, int n, const POINT *before, const POINT *after)
{
 Undo *rec;
 POINT blk_after[BUFFER_BLOCK_MARKS];
 int has_block = buffer_block_get(b, blk_after);

 for (rec = b->ud; rec != NULL && n > 0; rec = rec->next, n--)
 {
  rec->flags |= E_UNDO_CURSOR_VIEW;
  rec->undo_at = *before;
  rec->redo_at = *after;
  if (!has_block)
   continue;
  rec->blk_before[0] = b->step_blk[0];      /* the block of the open step, as it began */
  rec->blk_before[1] = b->step_blk[1];
  rec->blk_after[0] = blk_after[0];
  rec->blk_after[1] = blk_after[1];
  rec->flags |= E_UNDO_STEP_BLOCK;
 }
}

/**
 * e_buffer_line_place - Where place @p is on its line, whatever rows the
 * line wraps to: the row the line starts on, and in @off the byte from there.
 *
 * A change that makes the line wrap elsewhere leaves both as they were for
 * the text in front of it, so e_buffer_line_point finds the place again.
 */
int e_buffer_line_place(const BUFFER *b, const POINT *p, int *off)
{
 int y = p->y;

 while (y > 0 && y <= b->mxlines && !buffer_row_ends_line(&b->bf[y - 1]))
  y--;
 *off = buffer_span_offset(b, y, p);
 return(y);
}

/**
 * e_buffer_line_point - The place @off bytes behind the start of row @row,
 * on the row it stands on now; the end of the text when that row is gone.
 */
void e_buffer_line_point(BUFFER *b, int row, int off, POINT *p)
{
 if (row >= b->mxlines)
  e_buffer_pos_set(b, p, b->mxlines - 1, b->bf[b->mxlines - 1].len);
 else
  buffer_span_point(b, row, off, p);
}

/**
 * e_buffer_row_has_breakpoint - Does row @y of @b carry a breakpoint?
 */
int e_buffer_row_has_breakpoint(const BUFFER *b, int y)
{
 const int *brp = buffer_brp(b);

 return(brp != NULL && y >= 0 && brp_has(brp, y));
}

/**
 * e_buffer_breakpoint_hand_down - The first row of a line that goes on was
 * taken away and the next row of the line now stands at row @y: the line
 * keeps its breakpoint, which stands on that row.
 *
 * The row taken away left a place in the margin, so no memory is asked.
 */
void e_buffer_breakpoint_hand_down(BUFFER *b, int y)
{
 int *brp = buffer_brp(b);

 if (brp == NULL || y < 0 || y >= b->mxlines || brp_has(brp, y))
  return;
 brp[++brp[0]] = y;
 if (buffer_keeps_history(b))
  wpe_buffer_lines_moved(b, y, 1, 1, 0, NULL, 0, &y, 1);
}

/**
 * e_buffer_cursor_view_grow - The open step got one more record after its
 * command had named the cursor's places (e_buffer_cursor_view_keep): the step
 * keeps them, with the cursor as it stands now for Ctrl-R.
 *
 * A replay reads the places from the newest record.  Without this, Ctrl-U of an
 * indent that also took an unused auto-indent off left the cursor in the
 * indented line and not where the user had it, and Ctrl-R of a Cut that did so
 * ended in the line the indent went from.  A command that named no places gets
 * them here: where the cursor was as its key was pressed, and where it is now.
 */
void e_buffer_cursor_view_grow(BUFFER *b)
{
 const Undo *named = b->ud != NULL ? b->ud->next : NULL;
 POINT before, after = b->b;

 if (b->step_pushed < 2 || named == NULL)
  return;
 if (named->flags & E_UNDO_CURSOR_VIEW)
  before = named->undo_at;
 else if (named->flags & E_UNDO_KEY_AT)
  before = named->key_at;
 else
  return;
 e_buffer_cursor_view_keep(b, b->step_pushed, &before, &after);
}

/**
 * e_buffer_selection_block_keep - Make Ctrl-U give back the block the open
 * step began with, and Ctrl-R the one it ends with.
 * @n: how many records the step has made.
 *
 * What the user gets: a selection deleted or typed over comes back selected
 * as it was, from its first byte to its last, whatever bytes the text before
 * and after the change share.  The cursor places are not touched.
 */
void e_buffer_selection_block_keep(BUFFER *b, int n)
{
 Undo *rec;
 POINT blk_after[BUFFER_BLOCK_MARKS];

 if (!buffer_block_get(b, blk_after))
  return;
 for (rec = b->ud; rec != NULL && n > 0; rec = rec->next, n--)
 {
  rec->blk_before[0] = b->step_blk[0];
  rec->blk_before[1] = b->step_blk[1];
  rec->blk_after[0] = blk_after[0];
  rec->blk_after[1] = blk_after[1];
  rec->flags |= E_UNDO_STEP_BLOCK | E_UNDO_BLOCK_AS_STEP;
 }
}

/**
 * e_buffer_deleted_mark - Make Ctrl-U mark the text from @begin to @end, which the
 * @n newest records took out, and Ctrl-R leave nothing marked at @begin.
 *
 * What the user gets: a word or the end of a line that stood on several rows comes
 * back marked, as one that stood on a single row does.  It is the mark of an Undo
 * and goes when the cursor leaves it, not a block of the user's.
 */
void e_buffer_deleted_mark(BUFFER *b, int n, const POINT *begin, const POINT *end)
{
 const POINT text[WPE_BLOCK_ENDS] = {*begin, *end};
 Undo *rec;
 int flags = E_UNDO_STEP_BLOCK | E_UNDO_BLOCK_AS_STEP;

 if (!buffer_block_same(text, b->step_blk))      /* else the user had marked it, and gets the block back */
  flags |= E_UNDO_BLOCK_SIGN;
 for (rec = b->ud; rec != NULL && n > 0; rec = rec->next, n--)
 {
  rec->blk_before[0] = *begin;
  rec->blk_before[1] = *end;
  rec->blk_after[0] = *begin;
  rec->blk_after[1] = *begin;
  rec->flags |= flags;
 }
}

/* After a replay that made its step: the step it pushed onto the other list
   keeps both cursor places of the one it replayed, and the cursor goes to
   the place the replay's direction names. */
static void buffer_replay_cursor_pass(BUFFER *b, int replaying, const POINT *before,
                                      const POINT *after)
{
 Undo *rec = (replaying == E_BUFFER_REPLAY_UNDO) ? b->rd : b->ud;
 int n = b->step_pushed;
 const POINT *at = (replaying == E_BUFFER_REPLAY_UNDO) ? before : after;

 for (; rec != NULL && n > 0; rec = rec->next, n--)
 {
  rec->flags |= E_UNDO_CURSOR_VIEW;
  rec->undo_at = *before;
  rec->redo_at = *after;
 }
 e_buffer_cursor_set(b, at->y, at->x);
}

/* After a replay that made its step: the step it pushed onto the other
   list keeps the Redo view of the one it replayed, and a Redo ends in it. */
static void buffer_replay_view_pass(BUFFER *b, int replaying, const POINT *at)
{
 Undo *rec = (replaying == E_BUFFER_REPLAY_UNDO) ? b->rd : b->ud;
 int n = b->step_pushed;

 for (; rec != NULL && n > 0; rec = rec->next, n--)
 {
  rec->flags |= E_UNDO_REDO_VIEW;
  rec->redo_at = *at;
 }
 if (replaying != E_BUFFER_REPLAY_REDO)
  return;
 e_buffer_cursor_set(b, at->y, at->x);
 e_buffer_block_between(b, E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
}

/* As buffer_replay_view_pass for a step that only names the cursor of its Redo. */
static void buffer_replay_redo_cursor_pass(BUFFER *b, int replaying, const POINT *at)
{
 Undo *rec = (replaying == E_BUFFER_REPLAY_UNDO) ? b->rd : b->ud;
 int n = b->step_pushed;

 for (; rec != NULL && n > 0; rec = rec->next, n--)
 {
  rec->flags |= E_UNDO_REDO_CURSOR;
  rec->redo_at = *at;
 }
 if (replaying == E_BUFFER_REPLAY_REDO)
  e_buffer_cursor_set(b, at->y, at->x);
}

/* Before a replay: which markers (bit n for marker n) still stand where the
   step with view @v left them on this side.  One the user has set since is
   the user's, and the replay does not take it back. */
static unsigned buffer_markers_standing(BUFFER *b, const WpeMarkerView *v, int replaying)
{
 POINT now[E_MARKERS];
 const POINT *left;
 unsigned mask = 0;
 int n, y;

 if (v == NULL || !buffer_markers_get(b, now))
  return(0);
 left = (replaying == E_BUFFER_REPLAY_UNDO) ? v->after : v->before;
 for (n = 0; n < E_MARKERS; n++)
 {
  if (now[n].y < 0 || left[n].y < 0 || now[n].y > left[n].y + 1 || left[n].y > now[n].y + 1)
   continue;
  y = now[n].y < left[n].y ? now[n].y : left[n].y;
  if (buffer_marker_place(b, y, &now[n]) == buffer_marker_place(b, y, &left[n]))
   mask |= 1u << n;                     /* the end of a soft row is the start of the next */
 }
 return(mask);
}

/* The row a marker set since on row @r of two runs that traded places goes
   to when they trade back (Undo) or again (Redo). */
static int buffer_place_row_swapped(const WpeMarkerPlaces *p, int replaying, int r)
{
 int first = p->swap_first, second = p->swap_second;

 if (replaying == E_BUFFER_REPLAY_UNDO)
 {
  first = p->swap_second;
  second = p->swap_first;
 }
 return(r < p->top + first ? r + second : r - first);
}

/* The byte a marker set since on byte @off goes to when a replay moves the
   block back (Undo) or again (Redo). */
static int buffer_place_moved(const WpeMarkerPlaces *p, int replaying, int off)
{
 int from = p->from, at = p->at, landed = at < from ? at : at - p->gone;

 if (replaying == E_BUFFER_REPLAY_UNDO)
 {
  /* the way back is a move of the block from where it landed to where it was */
  at = at < from ? from + p->gone : from;
  from = landed;
  landed = p->from;
 }
 if (off >= from && off < from + p->gone)
  return(off - from + landed);
 if (off >= at && off < from)
  return(off + p->gone);
 if (off >= from + p->gone && off < at)
  return(off - p->gone);
 return(off);
}

/* The byte a marker set since on byte @off goes to when a replay takes @out
   bytes out at @from and puts @in back: one at the place stays where the user
   set it, one behind it keeps its letter. */
static int buffer_place_replaced(int from, int out, int in, int off)
{
 if (off <= from)
  return(off);
 if (off < from + out)
  return(from);
 return(off - out + in);
}

/* The bytes the markers the user has set since a step stand on before its
   replay, from the first row of its places; INT_MIN for the others. */
static void buffer_markers_since_note(BUFFER *b, const WpeMarkerView *v, int replaying,
                                      unsigned standing, POINT *now, int *off)
{
 int n, rows;

 for (n = 0; n < E_MARKERS; n++)
  off[n] = BUFFER_NO_PLACE;
 buffer_markers_get(b, now);
 if (v == NULL || v->places.top < 0)
  return;
 rows = (replaying == E_BUFFER_REPLAY_UNDO) ? v->places.rows_after : v->places.rows_before;
 for (n = 0; n < E_MARKERS; n++)
  if (!(standing & (1u << n)) && now[n].y >= v->places.top && now[n].y < v->places.top + rows)
   off[n] = buffer_marker_place(b, v->places.top, &now[n]);
}

/* After the replay: each of those markers goes on by the places the step
   names. */
static void buffer_markers_since_put(BUFFER *b, const WpeMarkerView *v, int replaying,
                                     const POINT *now, const int *off)
{
 const WpeMarkerPlaces *p = &v->places;
 SCHIRM *s;
 int n, to;

 if (b->f == NULL || (s = e_window_screen(b->f)) == NULL)
  return;
 for (n = 0; n < E_MARKERS; n++)
 {
  if (off[n] == BUFFER_NO_PLACE)
   continue;
  if (p->swap_first > 0)
  {
   s->pt[n].y = buffer_place_row_swapped(p, replaying, now[n].y);
   s->pt[n].x = now[n].x;
   continue;
  }
  if (p->copied > 0)
  {
   if (replaying == E_BUFFER_REPLAY_UNDO && now[n].y >= p->top + p->copied)
   {
    s->pt[n].y = now[n].y - p->copied;      /* from the copy to the line that remains */
    s->pt[n].x = now[n].x;
   }
   continue;                               /* rows go in below: nothing moves the others */
  }
  if (p->travel == E_BUFFER_MARKERS_TRAVEL)
   to = buffer_place_moved(p, replaying, off[n]);
  else if (replaying == E_BUFFER_REPLAY_UNDO)
   to = buffer_place_replaced(p->from, p->in, p->gone, off[n]);
  else if (p->gone == 0 && off[n] == p->from)
   to = off[n] + p->in;            /* text put in at a marker pushes it on, the second time too */
  else
   to = buffer_place_replaced(p->from, p->gone, p->in, off[n]);
  buffer_span_point(b, p->top, to, &s->pt[n]);
 }
}

/* Write down what a replay did with the markers the user has set since the
   step (@standing has the others): from where to where each went.  The
   replay the other way then takes it back while the user leaves the marker
   there, as for one the step itself moved. */
static void buffer_markers_since_keep(BUFFER *b, WpeMarkerView *v, int replaying, unsigned standing,
                                      const POINT *now)
{
 POINT then[E_MARKERS];
 int n;

 if (!buffer_markers_get(b, then))
  return;
 for (n = 0; n < E_MARKERS; n++)
 {
  if (standing & (1u << n))
   continue;
  v->before[n] = (replaying == E_BUFFER_REPLAY_UNDO) ? then[n] : now[n];
  v->after[n] = (replaying == E_BUFFER_REPLAY_UNDO) ? now[n] : then[n];
 }
}

/* After a replay that made its step: the markers of @standing go to their
   places on the side the replay reached, and the step it pushed keeps view
   @v for the way back. */
static void buffer_replay_markers_pass(BUFFER *b, int replaying, WpeMarkerView *v, unsigned standing,
                                       const POINT *now, const int *off)
{
 SCHIRM *s;
 Undo *rec;
 int n;

 if (v == NULL)
  return;
 if (b->f != NULL && (s = e_window_screen(b->f)) != NULL)
  for (n = 0; n < E_MARKERS; n++)
   if (standing & (1u << n))
    s->pt[n] = (replaying == E_BUFFER_REPLAY_UNDO) ? v->before[n] : v->after[n];
 buffer_markers_since_put(b, v, replaying, now, off);
 buffer_markers_since_keep(b, v, replaying, standing, now);
 rec = buffer_replay_pushed_head(b);
 if (rec == NULL || b->step_pushed == 0)
 {
  free(v);
  return;
 }
 free(rec->mk_view);
 rec->mk_view = v;
}

/* The action a Ctrl-U just took back left the undo list, and the count the
   bound keeps goes with it: the next action the user makes cuts the list by
   what it holds, never by a count that still names an action that is gone. */
static void buffer_undo_step_left(BUFFER *b, int replaying)
{
 if (replaying != E_BUFFER_REPLAY_UNDO || b->undo_steps == 0)
  return;
 b->undo_steps--;
}

/* A replay was refused because the rows its record left were not there.
   Its step and every older one on the same list go: undoing older steps
   under a newer one that stays would give text that never existed, and a
   list blocked at the step would refuse every key.  The other list stays,
   and the status row says so once. */
static void buffer_replay_cut(BUFFER *b, Undo **list, int replaying)
{
 buffer_list_free(*list);
 *list = NULL;
 if (replaying == E_BUFFER_REPLAY_UNDO)
  b->undo_steps = 0;
 b->text_serial++;
 b->replay_moved = 0;
 wpe_buffer_say_undo(b, E_BUFFER_SAY_UNDO_MOVED);
}

/* The step a replay took back or made again was made by a key (@keyed) pressed
   with the cursor at @key_at: an Undo puts the cursor there, and the records
   made for the other way keep the place. */
static void buffer_replay_key_pass(BUFFER *b, int replaying, int keyed, const POINT *key_at)
{
 Undo *rec = (replaying == E_BUFFER_REPLAY_UNDO) ? b->rd : b->ud;
 int n = b->step_pushed;

 for (; rec != NULL && n > 0; rec = rec->next, n--)
  buffer_record_key_note(rec, keyed, key_at);
 if (keyed && replaying == E_BUFFER_REPLAY_UNDO)
  e_buffer_cursor_set(b, key_at->y, key_at->x);
}

/* A replay is done: is the block, when there is one, only a mark, not one of the
   user's?  It is when the replay put it on the text it brought back (@marked),
   and when the step began with such a mark (@was, E_UNDO_BLOCK_KINDS).  The last
   line the user marked as a line is one again when an Undo gives it back.  The
   records the replay made for the other way are told what the block was. */
static void buffer_replay_block_kind(BUFFER *b, int replaying, int marked, int was)
{
 Undo *rec = (replaying == E_BUFFER_REPLAY_UNDO) ? b->rd : b->ud;
 POINT now[WPE_BLOCK_ENDS];
 int n;

 for (n = b->step_pushed; rec != NULL && n > 0; rec = rec->next, n--)
  rec->flags = (rec->flags & ~E_UNDO_BLOCK_KINDS) | was;
 if (b->f == NULL || e_window_screen(b->f) == NULL)
  return;
 e_window_screen(b->f)->block_sign = ((marked || (was & E_UNDO_BLOCK_SIGN)) && buffer_block_get(b, now) &&
                                      buffer_point_before(&now[0], &now[1]));
 e_window_screen(b->f)->block_last_line = (replaying == E_BUFFER_REPLAY_UNDO && (was & E_UNDO_BLOCK_LAST_LINE));
}

/* A replay is done: the cursor goes where the step's newest record, @says, puts
   it, the block is what it was, and the records made for the other way are told
   both. */
static void buffer_replay_places(BUFFER *b, int replaying, const Undo *says)
{
 int own_view = (says->flags & E_UNDO_CURSOR_VIEW) != 0;     /* such a step gave the block it saw */

 if (says->flags & E_UNDO_REDO_VIEW)
  buffer_replay_view_pass(b, replaying, &says->redo_at);
 if (own_view)
  buffer_replay_cursor_pass(b, replaying, &says->undo_at, &says->redo_at);
 buffer_replay_key_pass(b, replaying, (says->flags & E_UNDO_KEY_AT) != 0, &says->key_at);
 buffer_replay_block_kind(b, replaying, b->replay_marked && !own_view, says->flags & E_UNDO_BLOCK_KINDS);
 if (says->flags & E_UNDO_REDO_CURSOR)
  buffer_replay_redo_cursor_pass(b, replaying, &says->redo_at);
}

/* A replay begins: the mark an earlier one left on the text it brought ends, so
   each Ctrl-U and Ctrl-R shows only its own and none becomes a block that stays
   when the cursor leaves.  A step that began with such a mark (@kinds) finds it.
   @was: receives the block, for a replay that is refused.  Return: 1 if it ended. */
static int buffer_replay_sign_end(BUFFER *b, int kinds, POINT *was)
{
 SCHIRM *s = b->f != NULL ? e_window_screen(b->f) : NULL;

 if (s == NULL || !s->block_sign || (kinds & E_UNDO_BLOCK_SIGN) || !buffer_block_get(b, was))
  return(0);
 e_buffer_block_between(b, E_BUFFER_POS_CURSOR, E_BUFFER_POS_CURSOR);
 return(1);
}

/* The replay was refused: the mark stands as it did. */
static void buffer_replay_sign_back(BUFFER *b, const POINT *was)
{
 buffer_block_set(b, was);
 e_window_screen(b->f)->block_sign = 1;
}

/* One step back (Undo) or forward (Redo), whole or not at all.  Its
   records are taken off their list only once the step was made: a step
   refused for want of memory leaves them, the user's lines, marks,
   breakpoints and cursor where they were, and the next Ctrl-U or Ctrl-R
   tries it again. */
static int buffer_replay(BUFFER *b, SCHIRM *s, Undo **list, int replaying)
{
 int r, fault, taken;
 Undo says;                  /* what the step's newest record says of the places on both sides */
 WpeMarkerView *markers, *made = NULL;
 POINT now[E_MARKERS];
 int since[E_MARKERS], sign_ended;
 POINT sign[WPE_BLOCK_ENDS];
 unsigned standing;

 if (*list == NULL)
  return(E_BUFFER_NOTHING);
 buffer_paste_seal(b);
 b->replay_moved = 0;
 b->replay_marked = 0;
 says = **list;
 sign_ended = buffer_replay_sign_end(b, says.flags, sign);
 markers = says.mk_view;
 if (markers == NULL && buffer_markers_get(b, now) && buffer_markers_any(now))
  markers = made = buffer_marker_view_new();     /* no marker stood when the step was made */
 standing = buffer_markers_standing(b, markers, replaying);
 buffer_markers_since_note(b, markers, replaying, standing, now, since);
 e_buffer_mark_unset(b, E_BUFFER_MARK_AUTO_INDENT);   /* a replay is not typing: no claim survives it */
 fault = e_buffer_test_fault_enter(buffer_replay_fault_point(replaying));
 b->replaying = replaying;
 e_buffer_step_begin(b);
 r = buffer_replay_records(b, s, *list, &taken);
 if (r == E_BUFFER_OK)
 {
  (*list)->mk_view = NULL;   /* it goes on to the record of the other list */
  buffer_records_drop(list, taken);
  b->text_serial++;          /* records came off a list: a token handed out before is stale */
  buffer_undo_step_left(b, replaying);
  buffer_marks_inside(b);
  buffer_block_close(b);     /* the step set the block's ends: a block Ctrl-K B left open is ended */
  buffer_replay_places(b, replaying, &says);
  buffer_replay_markers_pass(b, replaying, markers, standing, now, since);
 }
 else
  free(made);                /* refused: the record is as it was */
 if (r != E_BUFFER_OK && sign_ended)
  buffer_replay_sign_back(b, sign);
 e_buffer_step_end(b);
 if (b->step_depth > 0)
  b->step_pushed = 0;        /* the key's own step made none of these: its end must not write on the user's older one */
 b->replaying = E_BUFFER_REPLAY_NONE;
 e_buffer_test_fault_leave(fault);
 if (r == E_BUFFER_NOMEM)
  buffer_replay_refused(b, replaying);
 if (r == E_BUFFER_RANGE && b->replay_moved)
  buffer_replay_cut(b, list, replaying);
 return(r);
}

/**
 * e_buffer_undo - Undo the user's last action: one step, however many
 * records it took.
 * Return: E_BUFFER_OK, E_BUFFER_NOTHING (nothing to undo) or E_BUFFER_NOMEM.
 */
int e_buffer_undo(BUFFER *b, SCHIRM *s)
{
 return(buffer_replay(b, s, &b->ud, E_BUFFER_REPLAY_UNDO));
}

/**
 * e_buffer_redo - Redo the last undone step.
 * Return: as e_buffer_undo.
 */
int e_buffer_redo(BUFFER *b, SCHIRM *s)
{
 return(buffer_replay(b, s, &b->rd, E_BUFFER_REPLAY_REDO));
}

/**
 * e_buffer_history_drop - Forget both lists: a file just read has nothing
 * to undo, and a closed buffer frees what it kept.
 */
void e_buffer_history_drop(BUFFER *b)
{
 buffer_list_free(b->ud);
 buffer_list_free(b->rd);
 b->ud = NULL;
 b->rd = NULL;
 b->undo_steps = 0;
 b->text_serial++;
}

/**
 * e_buffer_mark_view - The buffer is a view the editor writes.
 *
 * Messages, Help, the clipboard and the like: no undo, no modified mark, no
 * breakpoint rows; the user's marks are still kept so a copy from them works.
 * Its rows may be wider than Max. Columns, so a compiler's line stays one
 * row.  The rows Messages grows for a running program's output have no room
 * past their text: the editor runs a character primitive on a view only on
 * rows the file reader or e_buffer_line_new made (a manual page's buttons,
 * the "No Messages" row), and the key loop types into no view.
 */
void e_buffer_mark_view(BUFFER *b)
{
 b->view = 1;
 b->history = E_BUFFER_NO_HISTORY;
 e_buffer_history_drop(b);
}

/**
 * e_buffer_init - Make a fresh buffer: one empty line, nothing to undo.
 * @cn: the editor; @f: the window it belongs to (NULL for none); @mx_x: its
 * width; @history: E_BUFFER_HISTORY_FULL or E_BUFFER_NO_HISTORY.
 *
 * Every buffer starts the same way, so no field holds what an earlier use of
 * the memory left there.  The window's breakpoint rows start empty when it
 * has none yet, and its modified mark at zero.  The caller checks that the
 * buffer has its line (b->mxlines == 1) before using it.
 */
void e_buffer_init(BUFFER *b, struct CNT *cn, struct FNST *f, int mx_x, int history)
{
 memset(b, 0, sizeof(BUFFER));
 b->cn = cn;
 b->f = f;
 b->mx.x = mx_x;
 b->mx.y = MAXLINES;
 b->history = history;
 b->syn_lo = -1;
 b->syn_hi = -1;
 if (f != NULL)
 {
  f->save = 0;
#ifdef DEBUGGER
  SCHIRM *screen = e_window_screen(f);

  if (screen != NULL && screen->brp == NULL && (screen->brp = buffer_malloc(sizeof(int))) != NULL)
   screen->brp[0] = 0;
#endif
 }
 if ((b->bf = buffer_malloc(MAXLINES * sizeof(STRING))) == NULL)
  return;
 if (e_buffer_line_new(b, &b->bf[0]) == E_BUFFER_OK)
  b->mxlines = 1;
}
