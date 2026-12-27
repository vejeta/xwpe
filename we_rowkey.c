/* we_rowkey.c -- the keys a line of the bottom row names, and the click on one.

   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2).

   See we_rowkey.h.  The row's painters say what they drew (e_row_keys_drawn)
   and the reader (e_key_wait in we_edit.c) asks about every click it takes, so
   a click on a key does what the key does in the editor, in a menu, in a box
   and at a question alike, on every display. */

#include <string.h>
#include "edit.h"
#include "we_fdloop.h"    /* wpe_clock_ms */
#include "we_fit.h"
#include "we_grid.h"
#include "we_rowkey.h"

#define E_ROW_LINES     6       /* lines whose keys are kept: the standing one, the kept one, the newest */
#define E_ROW_LINE_MAX  512     /* a line longer than this is told by its beginning */
#define E_ROW_CELLS_MAX 1024    /* cells of the row that are compared */

/** A key of a line, kept. */
typedef struct {
 char words[E_ROW_WORDS_MAX];
 int key, then, costs;
} ERowKey;

/** A line and its keys. */
typedef struct {
 char line[E_ROW_LINE_MAX];     /* "" for a free place */
 ERowKey key[E_ROW_KEYS_MAX];
 int n;
 unsigned long used;            /* when it was said or drawn last, in turns */
} ERowLine;

/** Where a key of the drawn line stands: [from, to) in columns. */
typedef struct {
 int from, to;
 int key, then, costs;
} ERowSpan;

static ERowLine row_line[E_ROW_LINES];
static unsigned long row_turn;

/* The line on the row now: the keys' cells, and every cell as it was drawn.
   A click compares them with the screen, so a line that something else has
   painted over since has no key. */
static ERowSpan row_span[E_ROW_KEYS_MAX];
static int row_span_n;
static int row_col, row_cells;
static int row_cell[E_ROW_CELLS_MAX];
static int64_t row_since;       /* since when that line stands there, drawn again or not */

static int row_then;            /* the second press still to be read, 0 for none */

/** row_line_find - The keys kept for @line, or NULL. */
static ERowLine *row_line_find(const char *line)
{
 int i;

 for (i = 0; i < E_ROW_LINES; i++)
  if (row_line[i].line[0] && strncmp(row_line[i].line, line, E_ROW_LINE_MAX - 1) == 0)
   return(&row_line[i]);
 return(NULL);
}

/** row_line_place - The place for a new line: a free one, else the one longest out of use. */
static ERowLine *row_line_place(void)
{
 ERowLine *oldest = &row_line[0];
 int i;

 for (i = 1; i < E_ROW_LINES; i++)
  if (row_line[i].used < oldest->used)
   oldest = &row_line[i];
 return(oldest);
}

/**
 * e_row_keys - Give the keys a line names, before the line is said.
 * @line: the line, as it will be said; @keys, @n: its keys.
 *
 * What the user gets: the words that name a key are a button, as the entries
 * of the bar are.  A line said again takes the keys given last.
 */
void e_row_keys(const char *line, const WpeRowKey *keys, int n)
{
 ERowLine *at;
 size_t len;
 int i;

 if (!line || !line[0])
  return;
 at = row_line_find(line);
 if (at == NULL)
  at = row_line_place();
 len = strnlen(line, E_ROW_LINE_MAX - 1);
 memcpy(at->line, line, len);
 at->line[len] = '\0';
 at->used = ++row_turn;
 at->n = 0;
 for (i = 0; i < n && at->n < E_ROW_KEYS_MAX; i++)
 {
  if (!keys[i].words || !keys[i].words[0] || keys[i].key == 0)
   continue;
  WPE_FMT_SHOWN(at->key[at->n].words, "%s", keys[i].words);
  at->key[at->n].key = keys[i].key;
  at->key[at->n].then = keys[i].then;
  at->key[at->n].costs = keys[i].costs;
  at->n++;
 }
}

/** row_words_last - Where @words stand last in @text: a reason or a name before them may hold the same letters. */
static const char *row_words_last(const char *text, const char *words)
{
 const char *found = NULL, *at = text;

 while ((at = strstr(at, words)) != NULL)
  found = at++;
 return(found);
}

/** row_cells_before - The cells @text takes up to @end. */
static int row_cells_before(const char *text, const char *end)
{
 char *part = WpeStrdup(text);
 int cells;

 if (part == NULL)
  return(-1);
 part[end - text] = '\0';
 cells = wpe_fit_cells(part);
 WpeFree(part);
 return(cells);
}

/* Where the words that say what a key does end: the next part of the sentence. */
#define E_ROW_PHRASE_ENDS ",;.()"

/**
 * row_span_add - Note the cells of one key of the drawn line; a key that was cut off has none.
 *
 * What the user gets: the button is the key and what it does ("Alt-A O to
 * answer"), as an entry of the bar is its key and its name.
 */
static void row_span_add(const ERowKey *k, const char *shown, int col)
{
 const char *at = row_words_last(shown, k->words), *end;
 int from, to;

 if (at == NULL)
  return;
 end = at + strlen(k->words);
 end += strcspn(end, E_ROW_PHRASE_ENDS);
 from = row_cells_before(shown, at);
 to = row_cells_before(shown, end);
 if (from < 0 || to < 0)
  return;
 row_span[row_span_n].from = col + from;
 row_span[row_span_n].to = col + to;
 row_span[row_span_n].key = k->key;
 row_span[row_span_n].then = k->then;
 row_span[row_span_n].costs = k->costs;
 row_span_n++;
}

/** row_spans_apart - A key's words end where the next key of the line begins ("F7 or F8"). */
static void row_spans_apart(void)
{
 int i, j;

 for (i = 0; i < row_span_n; i++)
  for (j = 0; j < row_span_n; j++)
   if (row_span[j].from > row_span[i].from && row_span[j].from < row_span[i].to)
    row_span[i].to = row_span[j].from;
}

/** row_cell_now - What the screen has at column @x of the bottom row. */
static int row_cell_now(int x)
{
 return(schirm[(MAXSLNS - 1) * MAXSCOL + x].ch);
}

/** row_still_drawn - Does the bottom row still show the line whose keys are noted? */
static int row_still_drawn(void)
{
 int i;

 if (row_span_n == 0 || row_col + row_cells > MAXSCOL)
  return(0);
 for (i = 0; i < row_cells; i++)
  if (row_cell[i] != row_cell_now(row_col + i))
   return(0);
 return(1);
}

/**
 * e_row_keys_drawn - A line was drawn on the bottom row: note where its keys stand.
 * @line: as it was said; @shown: as it was drawn; @col: its first column.
 */
void e_row_keys_drawn(const char *line, const char *shown, int col)
{
 ERowLine *said = row_line_find(line);
 int i, again = row_still_drawn() && row_col == col && row_cells == wpe_fit_cells(shown);

 row_span_n = 0;
 if (said == NULL)
  return;
 if (!again)
  row_since = wpe_clock_ms();
 said->used = ++row_turn;
 for (i = 0; i < said->n; i++)
  row_span_add(&said->key[i], shown, col);
 row_spans_apart();
 row_col = col;
 row_cells = wpe_fit_cells(shown);
 if (row_cells > MAXSCOL - col)
  row_cells = MAXSCOL - col;
 if (row_cells > E_ROW_CELLS_MAX)
  row_cells = E_ROW_CELLS_MAX;
 for (i = 0; i < row_cells; i++)
  row_cell[i] = row_cell_now(col + i);
}

/** e_row_keys_gone - The bar or a box's words are on the bottom row: the line that comes next is a new one. */
void e_row_keys_gone(void)
{
 row_span_n = 0;
}

#if MOUSE
/** row_span_under - The key under the pointer, or NULL. */
static const ERowSpan *row_span_under(void)
{
 extern struct mouse e_mouse;
 int i;

 if (e_mouse.y != MAXSLNS - 1 || !row_still_drawn())
  return(NULL);
 for (i = 0; i < row_span_n; i++)
  if (e_mouse.x >= row_span[i].from && e_mouse.x < row_span[i].to)
   return(&row_span[i]);
 return(NULL);
}

/* A click on the row is the key that stood there when he aimed.  The click
   before may have changed the row under a pointer that rests ("Alt-A O to
   answer" opened a review whose line has "r = REVERT all" there): one more
   click on the spot means the old line, however late it comes, so it chooses
   nothing until the pointer has been somewhere else.  No display tells of a
   pointer that moves with no button down, so "somewhere else" is the place of
   a click, and a key typed ends it too.  And a line that has just come takes
   no click at first, a key that costs something none before a second of
   silence, as the keys of a question have their second. */
#define E_ROW_SAME_CELLS   1       /* a hand that clicks again lands on the cell or beside it */
#define E_ROW_AGAIN_MS     500L    /* silence before the same key counts again: a double click is one */
#define E_ROW_AIM_MS       300L    /* a press this soon after the line came was aimed at what was there before */
#define E_ROW_COSTS_MS     1000L   /* silence, with the line there, before a key that costs something counts */

static struct {
 int known;                     /* a key was clicked, and no key typed and no other place clicked since */
 int x;                         /* where */
 ERowSpan key;                  /* the key that stood there then */
} row_last;

static int64_t row_quiet_from;  /* since when the reader has waited with nothing typed and no click */
static int row_user_acted = 1;  /* the reader's last answer was his key or click */

/** row_under_now - What stands under the pointer on the row, key 0 for no key. */
static ERowSpan row_under_now(void)
{
 static const ERowSpan none;
 const ERowSpan *under = row_span_under();

 return(under ? *under : none);
}

/** row_same_key - Are the two the same key at the same place? */
static int row_same_key(const ERowSpan *a, const ERowSpan *b)
{
 return(a->key == b->key && a->then == b->then && a->from == b->from);
}

/** row_click_note - A key of the row was clicked: remember it and the place. */
static void row_click_note(const ERowSpan *key)
{
 extern struct mouse e_mouse;

 row_last.known = 1;
 row_last.x = e_mouse.x;
 row_last.key = *key;
}

/** e_row_click_rests - Is this click where the last key of the row was clicked? */
int e_row_click_rests(void)
{
 extern struct mouse e_mouse;

 return(row_last.known && e_mouse.y == MAXSLNS - 1 && abs(e_mouse.x - row_last.x) <= E_ROW_SAME_CELLS);
}

/**
 * row_click_drop_why - Was this click aimed at something else than what stands under it?
 * @under: what does, key 0 for no key of a line.
 * Return: why it is dropped, for the trace, or NULL for a click that counts.
 */
static const char *row_click_drop_why(const ERowSpan *under)
{
 int64_t now = wpe_clock_ms();

 if (e_row_click_rests())
 {
  if (!row_same_key(under, &row_last.key))
   return("the row changed under the pointer");
  if (now - row_quiet_from < E_ROW_AGAIN_MS)
   return("one more of the one before");
 }
 if (under->key == 0)
  return(NULL);
 if (now - row_since < E_ROW_AIM_MS)
  return("the line has just come");
 if (under->costs && (now - row_since < E_ROW_COSTS_MS || now - row_quiet_from < E_ROW_COSTS_MS))
  return("the key costs something and the line is new");
 return(NULL);
}

/**
 * e_row_key_click - Is what the reader took a click on a key the row names?
 * @c: what it took; receives the key.
 *
 * The press waits for its release, as on the bar; a button let go somewhere
 * else chooses nothing, and so does a click that was aimed at what stood there
 * before.
 */
int e_row_key_click(int *c)
{
 ERowSpan pressed, now;
 const char *why;

 if (*c == 0 || *c == WPE_RESIZE || *c == WPE_TOP_CHANGED)
  return(0);                    /* a notice, nothing of his */
 row_user_acted = 1;
 pressed = row_under_now();
 why = *c < 0 ? row_click_drop_why(&pressed) : NULL;
 if (why != NULL)
 {
  e_hold_until_release("a click on the status row that is dropped");
  wpe_ui_trace("status row click dropped: %s", why);
  row_quiet_from = wpe_clock_ms();
  *c = 0;
  return(1);
 }
 row_last.known = 0;
 if (*c > 0 || pressed.key == 0)
  return(0);
 *c = 0;                        /* the row may be drawn again while the button is down */
 if (!e_hold_until_release("a click on a key the status row names"))
  return(1);
 now = row_under_now();
 if (!row_same_key(&now, &pressed))
  return(1);
 wpe_ui_trace("status row key clicked: %d %d", wpe_key_number(pressed.key), pressed.then);
 row_click_note(&pressed);
 *c = pressed.key;
 row_then = pressed.then;
 return(1);
}

/**
 * e_row_esc_pressed - Is a press that a running work finds a click on the Esc its line names?
 * @c: what was pressed.
 *
 * What the user gets: "Esc or Ctrl-C stops" is clicked to stop a long copy.  The work takes no other key, so
 * no other key of a line is pressed here, and it does not wait for the release: the work goes on meanwhile.
 * Return: WPE_ESC for such a click, else @c.
 */
int e_row_esc_pressed(int c)
{
 return(c < 0 && row_under_now().key == WPE_ESC ? WPE_ESC : c);
}

/**
 * e_row_reader_waits - The reader begins to wait for a key: the silence counts from here.
 *
 * A click that was made while the editor was busy is read at once when it is
 * free, so it comes after no silence, however long ago the one before was.
 */
void e_row_reader_waits(void)
{
 if (row_user_acted)
  row_quiet_from = wpe_clock_ms();
 row_user_acted = 0;
}
#else
int e_row_key_click(int *c)
{
 (void)c;
 return(0);
}

int e_row_esc_pressed(int c)
{
 return(c);
}

int e_row_click_rests(void)
{
 return(0);
}

void e_row_reader_waits(void)
{
}
#endif

/** e_row_key_second - The second press of a key of two (the O of Alt-A O), read next, once. */
int e_row_key_second(int *c)
{
 if (row_then == 0)
  return(0);
 *c = row_then;
 row_then = 0;
 return(1);
}

/** e_row_key_second_drop - A question opened before the second press was read: it is not its answer. */
void e_row_key_second_drop(void)
{
 row_then = 0;
}
