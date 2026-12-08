/* we_commands.c                                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* The palette's commands and its search.  See we_commands.h.  Plain C: the
   menu table and the key table are all it reads. */

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_commands.h"
#include "we_fmt.h"
#include "we_number.h"

/* The most digits of a place read at all; more are too large before parsing. */
#define WPE_PLACE_DIGITS_MAX 15

/* A word found only as scattered letters costs more than any word found whole,
   whatever its place in the text. */
#define WPE_FUZZY_SCATTERED_BASE 10000

/* The system menu's title is "#", which names nothing. */
#define WPE_CMD_SYSTEM_TITLE "System"

/**
 * wpe_command_row_listed - Does the palette list this menu row?
 */
int wpe_command_row_listed(const WpeMenuRow *r)
{
 if (r->contexts == WPE_CTXM_HELP)
  return(0);
 if (strchr(r->stem, '<') != NULL)
  return(0);
 return(1);
}

/**
 * wpe_command_words - The words of a menu item, as a person would write them.
 * @stem: the item's text as the menu draws it, with its hot letter in capitals
 *   ("Mark WhOle", "FUnction Index") and padding after it.
 * @out, @n: the destination.
 *
 * A capital in the middle of a word is a hot letter, not part of the name, so
 * it is lowered; runs of spaces and the padding at the end go.
 */
static void wpe_command_words(const char *stem, char *out, size_t n)
{
 size_t used = 0;
 int prev_letter = 0, prev_space = 1;

 for (; *stem != '\0' && used + 1 < n; stem++)
 {
  unsigned char c = (unsigned char)*stem;

  if (c == ' ')
  {
   if (!prev_space)
    out[used++] = ' ';
   prev_space = 1;
   prev_letter = 0;
   continue;
  }
  if (isalpha(c) && prev_letter)
   c = (unsigned char)tolower(c);
  out[used++] = (char)c;
  prev_space = 0;
  prev_letter = isalpha(c) != 0;
 }
 while (used > 0 && out[used - 1] == ' ')
  used--;
 out[used] = '\0';
}

/**
 * wpe_command_menu_title - The name of the menu a row is in.
 * @menu: a WPE_MENU_* id.
 */
static const char *wpe_command_menu_title(int menu)
{
 size_t n;
 const WpeMenuHead *heads = wpe_menu_heads(&n);

 if (menu == WPE_MENU_SYSTEM)
  return(WPE_CMD_SYSTEM_TITLE);
 return(heads[menu].title);
}

/**
 * wpe_command_label - The name of a command: its menu, a colon, its words.
 * @r: its menu row; @out, @n: the destination.
 */
static void wpe_command_label(const WpeMenuRow *r, char *out, size_t n)
{
 char words[WPE_CMD_LABEL_MAX];

 wpe_command_words(r->stem, words, sizeof words);
 if (words[0] >= 'a' && words[0] <= 'z')
  words[0] = (char)toupper((unsigned char)words[0]);
 wpe_fmt_shown(out, n, "%s: %s", wpe_command_menu_title(r->menu), words);
}

const WpeMenuRow *wpe_command_menu_row(const WpeCommand *c)
{
 return(&(c->only ? wpe_palette_only_rows(NULL) : wpe_menu_rows(NULL))[c->row]);
}

/**
 * wpe_command_add_rows - List the commands of a table of rows.
 * @rows, @n: the table; @only: 1 for the palette-only table.
 * @facts, @out, @max, @need_function: as wpe_commands_build; @count: how many
 * are in @out already.
 * Return: how many are in @out now.
 */
static size_t wpe_command_add_rows(const WpeMenuRow *rows, size_t n, int only,
                                   const WpeMenuFacts *facts, WpeCommand *out, size_t max,
                                   int need_function, size_t count)
{
 const WpeMenuHead *heads = wpe_menu_heads(NULL);
 int composition = wpe_menu_bar_composition(facts->prog);
 size_t i;

 for (i = 0; i < n && count < max; i++)
 {
  if (!wpe_menu_head_shown(&heads[rows[i].menu], composition))
   continue;
  if (!wpe_menu_row_in_mode(&rows[i], facts) || !wpe_command_row_listed(&rows[i]))
   continue;
  if (need_function && rows[i].fkt == NULL)
   continue;
  wpe_command_label(&rows[i], out[count].label, sizeof out[count].label);
  out[count].row = i;
  out[count].only = only;
  count++;
 }
 return(count);
}

size_t wpe_commands_build(const WpeMenuFacts *facts, WpeCommand *out, size_t max,
                          int need_function)
{
 size_t n, count;
 const WpeMenuRow *rows = wpe_menu_rows(&n);

 count = wpe_command_add_rows(rows, n, 0, facts, out, max, need_function, 0);
 rows = wpe_palette_only_rows(&n);
 return(wpe_command_add_rows(rows, n, 1, facts, out, max, need_function, count));
}

const char *wpe_command_key(const WpeCommand *c, const WpeMenuFacts *facts,
                            char *buf, size_t n)
{
 const WpeMenuRow *r = wpe_command_menu_row(c);
 unsigned flag = c->only ? WPE_ROW_ANY : WPE_ROW_MENU;

 buf[0] = '\0';
 if (r->action == WPE_ACT_NONE)
  return(buf);
 wpe_binding_key_text(buf, n, (WpeAction)r->action, facts->style, r->contexts,
                      flag, WPE_NAME_DOC, r->sep, facts->prog);
 return(buf);
}

int wpe_palette_mode(const char *input, const char **rest)
{
 int mode = WPE_PALETTE_FILES;

 if (input[0] == '>')
  mode = WPE_PALETTE_COMMANDS;
 else if (input[0] == ':')
  mode = WPE_PALETTE_LINE;
 else if (input[0] == '#')
  mode = WPE_PALETTE_WINDOWS;
 else if (input[0] == '@')
  mode = WPE_PALETTE_SYMBOLS;
 *rest = (mode == WPE_PALETTE_FILES) ? input : input + 1;
 return(mode);
}

int wpe_palette_marker(const char *rest)
{
 if ((rest[0] != 'm' && rest[0] != 'M') || rest[1] < '0' || rest[1] > '9' || rest[2] != '\0')
  return(-1);
 return(rest[1] - '0');
}

/**
 * wpe_fuzzy_whole_cost - Where a word is in a text, found whole.
 * @word, @wl: the word; @text: the text.
 * Return: the offset of the first place the word is, ignoring case; -1 when
 * it is not there whole.
 */
static int wpe_fuzzy_whole_cost(const char *word, size_t wl, const char *text)
{
 size_t i, k, tl = strlen(text);

 for (i = 0; i + wl <= tl; i++)
 {
  for (k = 0; k < wl; k++)
   if (tolower((unsigned char)text[i + k]) != tolower((unsigned char)word[k]))
    break;
  if (k == wl)
   return((int)i);
 }
 return(-1);
}

/**
 * wpe_fuzzy_scattered_cost - How spread out a word's letters are in a text.
 * @word, @wl: the word; @text: the text.
 * Return: the span from its first letter to its last, plus the base that
 * puts it after every whole match; -1 when the letters are not there in order.
 */
static int wpe_fuzzy_scattered_cost(const char *word, size_t wl, const char *text)
{
 size_t k = 0, i, first = 0;

 for (i = 0; text[i] != '\0' && k < wl; i++)
  if (tolower((unsigned char)text[i]) == tolower((unsigned char)word[k]))
  {
   if (k == 0)
    first = i;
   k++;
  }
 if (k < wl)
  return(-1);
 return(WPE_FUZZY_SCATTERED_BASE + (int)(i - first));
}

/**
 * wpe_fuzzy_word_cost - The cost of one typed word against a text.
 */
static int wpe_fuzzy_word_cost(const char *word, size_t wl, const char *text)
{
 int whole = wpe_fuzzy_whole_cost(word, wl, text);

 if (whole >= 0)
  return(whole);
 return(wpe_fuzzy_scattered_cost(word, wl, text));
}

int wpe_fuzzy_cost(const char *query, const char *text)
{
 long total = 0;
 const char *p = query;

 for (;;)
 {
  const char *end;
  int cost;

  while (*p == ' ')
   p++;
  if (*p == '\0')
   break;
  end = p;
  while (*end != '\0' && *end != ' ')
   end++;
  cost = wpe_fuzzy_word_cost(p, (size_t)(end - p), text);
  if (cost < 0)
   return(-1);
  total += cost;
  p = end;
 }
 return(total > 0x7fffffff ? 0x7fffffff : (int)total);
}

typedef struct {
 int cost;
 size_t index;
} WpeFuzzyHit;

static int wpe_fuzzy_hit_cmp(const void *a, const void *b)
{
 const WpeFuzzyHit *x = a, *y = b;

 if (x->cost != y->cost)
  return(x->cost < y->cost ? -1 : 1);
 if (x->index != y->index)
  return(x->index < y->index ? -1 : 1);
 return(0);
}

size_t wpe_fuzzy_rank(const char *query, const char *const *texts, size_t n,
                      size_t *order)
{
 size_t i, found = 0;
 WpeFuzzyHit *hits = malloc((n ? n : 1) * sizeof *hits);

 if (hits == NULL)
  return(0);
 for (i = 0; i < n; i++)
 {
  int cost = wpe_fuzzy_cost(query, texts[i]);

  if (cost >= 0)
  {
   hits[found].cost = cost;
   hits[found].index = i;
   found++;
  }
 }
 qsort(hits, found, sizeof *hits, wpe_fuzzy_hit_cmp);
 for (i = 0; i < found; i++)
  order[i] = hits[i].index;
 free(hits);
 return(found);
}

/**
 * wpe_place_digits_value - The value of a run of digits, if it is a place.
 * @digits: the first digit; @count: how many digits.
 * @value: out.
 * Return: WPE_PLACE_FOUND, WPE_PLACE_REFUSED for 0, or WPE_PLACE_TOO_LARGE for
 * a number the editor's number parser says is out of range.
 *
 * The digits are read by wpe_number_parse, the one parser of a line number.
 */
static int wpe_place_digits_value(const char *digits, size_t count, int *value)
{
 char text[WPE_PLACE_DIGITS_MAX + 1];
 int v = 0;

 if (count > WPE_PLACE_DIGITS_MAX)
  return(WPE_PLACE_TOO_LARGE);
 memcpy(text, digits, count);
 text[count] = '\0';
 if (wpe_number_parse(text, WPE_NUM(WPE_NUM_LINE), &v) != WPE_NUMBER_OK)
  return(WPE_PLACE_TOO_LARGE);
 if (v == 0)
  return(WPE_PLACE_REFUSED);
 *value = v;
 return(WPE_PLACE_FOUND);
}

/**
 * wpe_place_number_at - Read a ':' and a number off the end of a name.
 * @text: the name; @len: its length; @end: out, where the ':' was (the
 *   shorter name's end); @value: out.
 * Return: WPE_PLACE_FOUND, WPE_PLACE_NONE when the name does not end in
 *   ':digits', WPE_PLACE_REFUSED when the digits are not a line or column.
 */
static int wpe_place_number_at(const char *text, size_t len, size_t *end, int *value)
{
 size_t i = len;

 while (i > 0 && text[i - 1] >= '0' && text[i - 1] <= '9')
  i--;
 if (i == len || i == 0 || text[i - 1] != ':')
  return(WPE_PLACE_NONE);
 *end = i - 1;
 return(wpe_place_digits_value(text + i, len - i, value));
}

/**
 * wpe_place_cut_name - Copy the name part of the text into the caller's room.
 */
static void wpe_place_cut_name(const char *text, size_t end, char *path, size_t n)
{
 if (end >= n)
  end = n - 1;
 memcpy(path, text, end);
 path[end] = '\0';
}

int wpe_place_split(const char *text, char *path, size_t n, int *line, int *col)
{
 size_t len = strlen(text), end = len, cut;
 int last = 0, before = 0, last_how, before_how = WPE_PLACE_NONE;

 *line = 0;
 *col = 0;
 last_how = wpe_place_number_at(text, len, &cut, &last);
 if (last_how == WPE_PLACE_NONE)
 {
  wpe_place_cut_name(text, end, path, n);
  return(WPE_PLACE_NONE);
 }
 end = cut;
 before_how = wpe_place_number_at(text, end, &cut, &before);
 if (before_how != WPE_PLACE_NONE)
  end = cut;
 wpe_place_cut_name(text, end, path, n);
 if (last_how == WPE_PLACE_TOO_LARGE || before_how == WPE_PLACE_TOO_LARGE)
  return(WPE_PLACE_TOO_LARGE);
 if (last_how == WPE_PLACE_REFUSED || before_how == WPE_PLACE_REFUSED)
  return(WPE_PLACE_REFUSED);
 if (before_how == WPE_PLACE_FOUND)
 {
  *line = before;
  *col = last;
 }
 else
  *line = last;
 return(WPE_PLACE_FOUND);
}
