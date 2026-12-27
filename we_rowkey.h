#ifndef WE_ROWKEY_H
#define WE_ROWKEY_H
/*-------------------------------------------------------------------------*\
  <we_rowkey.h> -- the keys a line of the bottom row names, and the click on one

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  A line on the bottom row may name a key ("The assistant asks: Alt-A O to
  answer").  Whoever says the line gives the key with it, and a click on the
  key, or on what the line says it does, is that key, as a click on an entry of
  the bar is.  A line that names two keys has cells for each.  The rest of the
  row does what it did.  tests/check-row-keys.sh finds a line that names a key
  and does not give it.
\*-------------------------------------------------------------------------*/

/** One key of a line: its name, as it stands in the line, and the key; @then
    is the second press of a key of two (the O of Alt-A O), 0 for none; @costs
    marks a key that keeps or takes back what he has (r = REVERT all): a click
    on it counts only when its line has stood for a second of silence. */
typedef struct {
 const char *words;
 int key;
 int then;
 int costs;
} WpeRowKey;

#define E_ROW_KEYS_MAX  4       /* the keys one line may name */
#define E_ROW_WORDS_MAX 48      /* room for the words of one key */
#define E_ROW_KEYS_N(keys) ((int)(sizeof (keys) / sizeof (keys)[0]))

/** Give the keys a line names, before the line is said. */
void e_row_keys(const char *line, const WpeRowKey *keys, int n);

/** A line was drawn on the bottom row.  @line: as it was said; @shown: as it
    was drawn, cut to the screen; @col: its first column. */
void e_row_keys_drawn(const char *line, const char *shown, int col);

/** Something that is no line with keys was drawn on the bottom row. */
void e_row_keys_gone(void);

/** The key reader took @c: is it a click on a key the row names?
    Return: 1 when @c was changed to that key, or to 0 when the button was not
    let go on it or the click is one more of the one before; 0 when the click is none of the row's. */
int e_row_key_click(int *c);

/** A running work looks at the keys: WPE_ESC for a click on the Esc its line
    names, else @c. */
int e_row_esc_pressed(int c);

/** Is the pointer where a key of the row was clicked last, with no key typed
    and no other place clicked since? */
int e_row_click_rests(void);

/** The key reader begins to wait: the silence before a click counts from here. */
void e_row_reader_waits(void);

/** The second press of a key of two, once.  Return: 1 with it in @c. */
int e_row_key_second(int *c);

/** A question opened: a second press still to come is not its answer. */
void e_row_key_second_drop(void);
#endif
