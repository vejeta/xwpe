/* we_symwin.c                                            */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* The window half of the symbols' owner: the scan of we_symbols.c run over
   the text of a window, kept for the life of the palette's box, and the jump
   to one symbol.  See we_symwin.h. */

#include <stdlib.h>

#include "we_buffer.h"
#include "we_rowread.h"
#include "we_symwin.h"
#include "we_winkind.h"

struct WpeSymbols {
 WpeSymbol *syms;       /* in file order */
 size_t n;
 const char **names;    /* names[i] is syms[i].name */
 int cut;               /* more symbols than WPE_SYMBOLS_MAX */
 int unlisted;          /* the editor lists nothing for this kind of file */
};

/* What the scan reads a row through: the text and a copy of the row asked
   for last, which the scan reads at once and never keeps. */
typedef struct {
 const BUFFER *b;
 unsigned char *copy;
 size_t cap;
} SymwinRows;

/**
 * symwin_row - Give the scan row @y of the window's text.
 * @ud: the SymwinRows; @y: the row; @len: out, its bytes.
 *
 * The row is copied out through the row readers, so the scan never holds a
 * pointer into the text.
 *
 * Return: the row's bytes, or NULL past the last row or with no memory.
 */
static const unsigned char *symwin_row(void *ud, int y, int *len)
{
 SymwinRows *r = ud;
 unsigned char *grown;
 int n;

 if (!wpe_row_has(r->b, y))
  return(NULL);
 n = wpe_row_len(r->b, y);
 if ((size_t) n + 1 > r->cap)
 {
  grown = realloc(r->copy, (size_t) n + 1);
  if (grown == NULL)
   return(NULL);
  r->copy = grown;
  r->cap = (size_t) n + 1;
 }
 *len = wpe_row_copy(r->b, y, 0, r->copy, n);
 return(r->copy);
}

/**
 * symwin_scan - Fill the list from the window's text and its rule.
 * @s: the list; @f: the text window it is of.
 *
 * A window with no rule keeps an empty list.  A scan that gets no memory
 * leaves the list empty too: the box shows its hint, never a half list.
 */
static void symwin_scan(WpeSymbols *s, FENSTER *f)
{
 const WpeSyntaxRule *rule = f->c_st;
 BUFFER *b = e_window_text(f);
 SymwinRows rows = { b, NULL, 0 };

 s->unlisted = (rule == NULL || wpe_symbols_kindless(rule));
 if (rule == NULL)
  return;
 s->syms = calloc(WPE_SYMBOLS_MAX, sizeof *s->syms);
 if (s->syms == NULL)
  return;
 s->n = wpe_symbols_scan(rule, symwin_row, &rows, b->mxlines, s->syms,
                         WPE_SYMBOLS_MAX, &s->cut);
 free(rows.copy);
}

/**
 * symwin_name_array - Build the array of names the palette ranks.
 * @s: the list, scanned.
 *
 * Return: 0, or -1 with no memory.
 */
static int symwin_name_array(WpeSymbols *s)
{
 size_t i;

 s->names = calloc(s->n + 1, sizeof *s->names);
 if (s->names == NULL)
  return(-1);
 for (i = 0; i < s->n; i++)
  s->names[i] = s->syms[i].name;
 return(0);
}

WpeSymbols *wpe_symbols_open(FENSTER *front)
{
 WpeSymbols *s;

 if (front == NULL || !e_window_is_text(front))
  return(NULL);
 s = calloc(1, sizeof *s);
 if (s == NULL)
  return(NULL);
 symwin_scan(s, front);
 if (symwin_name_array(s) != 0)
 {
  wpe_symbols_close(s);
  return(NULL);
 }
 return(s);
}

size_t wpe_symbols_count(const WpeSymbols *s)
{
 return(s->n);
}

const WpeSymbol *wpe_symbols_at(const WpeSymbols *s, size_t i)
{
 if (i >= s->n)
  return(NULL);
 return(&s->syms[i]);
}

const char *const *wpe_symbols_names(const WpeSymbols *s)
{
 return(s->names);
}

int wpe_symbols_cut(const WpeSymbols *s)
{
 return(s->cut);
}

int wpe_symbols_unlisted(const WpeSymbols *s)
{
 return(s->unlisted);
}

void wpe_symbols_jump(const WpeSymbols *s, FENSTER *f, size_t i)
{
 const WpeSymbol *sym = wpe_symbols_at(s, i);

 if (sym == NULL)
  return;
 e_buffer_cursor_set(e_window_text(f), sym->line, sym->col - sym->tail);
 e_cursor(f, 1);
}

void wpe_symbols_close(WpeSymbols *s)
{
 if (s == NULL)
  return;
 wpe_symbols_free(s->syms, s->n);
 free(s->syms);
 free(s->names);
 free(s);
}
