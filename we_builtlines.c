/* we_builtlines.c                                        */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* Which built line each line of an edited source is (we_builtlines.h).
 *
 * For each source: built[row] is the built line whose first row this is, 0
 * for none, moved with every change of rows; hash[line] is the fingerprint of
 * each built line, for what a notice of moved rows cannot give back (Undo of
 * a deletion, a block moved, a window opened again).  A line replaced in its
 * place keeps its number.  A number is given back only to a line with the
 * same fingerprint, between the same two numbered neighbours, or anywhere
 * when that text is there once in both; never by likeness, and a blank line
 * or a lone brace only between its neighbours. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "we_builtlines.h"

/* The widest gap searched for a free built line before its text is read. */
#define E_BL_GAP_LOOKED 64

/* FNV-1a, 64 bits on every machine: with 32, two lines of a long source would
   now and then have one fingerprint. */
#define E_BL_HASH_START UINT64_C(14695981039346656037)
#define E_BL_HASH_PRIME UINT64_C(1099511628211)

/* A line's fingerprint beside where it stands (a row, an offset or a built
   line), sorted by both to be searched. */
typedef struct
{
 uint64_t hash;
 int at;
} E_BL_KEY;

typedef struct
{
 char *path;
 const void *of;            /* the text (WpeBuiltText.text) built[] is of */
 int known;
 int nlines;                /* built lines */
 uint64_t *hash;            /* [1..nlines] */
 uint64_t *bare;            /* [1..nlines] the same without its blanks */
 unsigned char *plain;      /* [1..nlines] blank or a lone brace */
 int *use;                  /* [1..nlines] rows that hold the number */
 E_BL_KEY *by_hash;         /* the built lines, by fingerprint */
 int *built;                /* [0..nrows) */
 int nrows, cap;
 int *closed;               /* [1..nlines] where each stood at the close */
 int dirty;                 /* lines may have their numbers to get back */
} E_BL_SRC;

static E_BL_SRC *e_bl_src;
static int e_bl_n, e_bl_cap;
static int e_bl_broken;     /* a source could not even be recorded */
static int e_bl_fail = -1;

void wpe_built_test_fail_after(int n)
{
 e_bl_fail = n;
}

static void *e_bl_alloc(void *old, size_t n)
{
 if (e_bl_fail >= 0 && e_bl_fail-- == 0)
  return(NULL);
 return(realloc(old, n ? n : 1));
}

static void e_bl_free_src(E_BL_SRC *s)
{
 free(s->path);
 free(s->hash);
 free(s->bare);
 free(s->plain);
 free(s->use);
 free(s->by_hash);
 free(s->built);
 free(s->closed);
}

void wpe_built_forget_all(void)
{
 int i;

 for (i = 0; i < e_bl_n; i++)
  e_bl_free_src(&e_bl_src[i]);
 free(e_bl_src);
 e_bl_src = NULL;
 e_bl_n = e_bl_cap = 0;
 e_bl_broken = 0;
}

static E_BL_SRC *e_bl_find(const char *path)
{
 int i;

 for (i = 0; i < e_bl_n; i++)
  if (!strcmp(e_bl_src[i].path, path))
   return(&e_bl_src[i]);
 return(NULL);
}

int wpe_built_any(void)
{
 return(e_bl_n > 0);
}

int wpe_built_has(const char *path)
{
 return(e_bl_find(path) != NULL);
}

int wpe_built_known(const char *path)
{
 const E_BL_SRC *s = e_bl_find(path);

 return(!e_bl_broken && s != NULL && s->known);
}

/* Does row @y begin a line of the file? */
static int e_bl_first(const WpeBuiltText *t, int y)
{
 return(y == 0 || t->ends(t->text, y - 1));
}

/* The fingerprint of the line that begins at row @y, whatever rows it is
   wrapped into; @bare (or NULL): the same without its blanks, which a line
   indented anew keeps; @plain (or NULL): set when it holds only blanks and
   punctuation that closes or opens a block. */
static uint64_t e_bl_line_hash(const WpeBuiltText *t, int y, uint64_t *bare,
                               int *plain)
{
 uint64_t h = E_BL_HASH_START, b = E_BL_HASH_START;
 int rows = t->rows(t->text), i, len, c, only = 1;

 do
 {
  len = t->len(t->text, y);
  for (i = 0; i < len; i++)
  {
   c = t->byte(t->text, y, i);
   h = (h ^ (uint64_t)c) * E_BL_HASH_PRIME;
   if (c != ' ' && c != '\t')
    b = (b ^ (uint64_t)c) * E_BL_HASH_PRIME;
   if (c == 0 || !strchr(" \t\r{}()[];,", c))
    only = 0;
  }
 } while (!t->ends(t->text, y) && ++y < rows);
 if (bare)
  *bare = b;
 if (plain)
  *plain = only;
 return(h);
}

static int e_bl_key_cmp(const void *a, const void *b)
{
 const E_BL_KEY *x = a, *y = b;

 if (x->hash != y->hash)
  return(x->hash < y->hash ? -1 : 1);
 return(x->at - y->at);
}

/* The first key of @k not before (@hash, @at). */
static int e_bl_lower(const E_BL_KEY *k, int n, uint64_t hash, int at)
{
 E_BL_KEY want;
 int lo = 0, hi = n, mid;

 want.hash = hash;
 want.at = at;
 while (lo < hi)
 {
  mid = lo + (hi - lo) / 2;
  if (e_bl_key_cmp(&k[mid], &want) < 0)
   lo = mid + 1;
  else
   hi = mid;
 }
 return(lo);
}

/* Room for @rows numbers. */
static int e_bl_reserve(E_BL_SRC *s, int rows)
{
 int *built, cap;

 if (rows <= s->cap)
  return(1);
 cap = rows + rows / 4 + 16;
 built = e_bl_alloc(s->built, (size_t)cap * sizeof *built);
 if (!built)
  return(0);
 s->built = built;
 s->cap = cap;
 return(1);
}

/* The arrays of a source that has @n built lines. */
static int e_bl_alloc_lines(E_BL_SRC *s, int n)
{
 size_t size = (size_t)n + 1;

 s->hash = e_bl_alloc(NULL, size * sizeof *s->hash);
 s->bare = e_bl_alloc(NULL, size * sizeof *s->bare);
 s->plain = e_bl_alloc(NULL, size);
 s->use = e_bl_alloc(NULL, size * sizeof *s->use);
 s->by_hash = e_bl_alloc(NULL, size * sizeof *s->by_hash);
 return(s->hash && s->bare && s->plain && s->use && s->by_hash);
}

/* Number the lines of @t and take their fingerprints. */
static int e_bl_take(E_BL_SRC *s, const WpeBuiltText *t)
{
 int rows = t->rows(t->text), y, n = 0, plain;

 for (y = 0; y < rows; y++)
  n += e_bl_first(t, y);
 if (!e_bl_reserve(s, rows) || !e_bl_alloc_lines(s, n))
  return(0);
 s->nrows = rows;
 s->of = t->text;
 for (y = 0; y < rows; y++)
 {
  s->built[y] = 0;
  if (!e_bl_first(t, y))
   continue;
  s->built[y] = ++s->nlines;
  s->hash[s->nlines] = e_bl_line_hash(t, y, &s->bare[s->nlines], &plain);
  s->plain[s->nlines] = (unsigned char)plain;
  s->use[s->nlines] = 1;
  s->by_hash[s->nlines - 1].hash = s->hash[s->nlines];
  s->by_hash[s->nlines - 1].at = s->nlines;
 }
 qsort(s->by_hash, (size_t)s->nlines, sizeof *s->by_hash, e_bl_key_cmp);
 return(1);
}

/* A new record for @path, not known until a text is taken. */
static E_BL_SRC *e_bl_new(const char *path)
{
 E_BL_SRC *s;
 char *name;
 size_t size = strlen(path) + 1;

 if (e_bl_n == e_bl_cap)
 {
  s = e_bl_alloc(e_bl_src, (size_t)(e_bl_cap + 8) * sizeof *s);
  if (!s)
   return(NULL);
  e_bl_src = s;
  e_bl_cap += 8;
 }
 name = e_bl_alloc(NULL, size);
 if (!name)
  return(NULL);
 s = &e_bl_src[e_bl_n++];
 memset(s, 0, sizeof *s);
 s->path = memcpy(name, path, size);
 return(s);
}

void wpe_built_add(const char *path, const WpeBuiltText *t)
{
 E_BL_SRC *s;

 if (e_bl_find(path))
  return;
 s = e_bl_new(path);
 if (!s)
 {
  e_bl_broken = 1;
  return;
 }
 s->known = e_bl_take(s, t);
}

void wpe_built_add_late(const char *path, const WpeBuiltText *t,
                        const struct timespec *file_time,
                        const struct timespec *start)
{
 int newer = file_time->tv_sec > start->tv_sec ||
             (file_time->tv_sec == start->tv_sec &&
              file_time->tv_nsec > start->tv_nsec);

 if (!newer)
  wpe_built_add(path, t);
 else if (!e_bl_find(path) && !e_bl_new(path))
  e_bl_broken = 1;
}

/* The highest built line with @hash, above @lo and below @hi, that no row
   holds; 0 for none. */
static int e_bl_free_line(const E_BL_SRC *s, uint64_t hash, int lo, int hi)
{
 int i = e_bl_lower(s->by_hash, s->nlines, hash, hi);

 while (--i >= 0 && s->by_hash[i].hash == hash && s->by_hash[i].at > lo)
  if (!s->use[s->by_hash[i].at])
   return(s->by_hash[i].at);
 return(0);
}

/* Has the gap between @lo and @hi a built line that no row holds?  A wide
   gap is taken to have one, so that asking costs no more than looking. */
static int e_bl_gap_open(const E_BL_SRC *s, int lo, int hi)
{
 int b;

 if (hi - lo > E_BL_GAP_LOOKED)
  return(1);
 for (b = lo + 1; b < hi; b++)
  if (!s->use[b])
   return(1);
 return(0);
}

/* Give the lines of rows @from .. @to, which have no number, those built
   lines between @lo and @hi that have their text, from the end up. */
static void e_bl_fill_run(E_BL_SRC *s, const WpeBuiltText *t, int from, int to,
                          int lo, int hi)
{
 int b, y;

 if (!e_bl_gap_open(s, lo, hi))
  return;                   /* nothing to give: no line is read */
 for (y = to - 1; y >= from; y--)
 {
  if (!e_bl_first(t, y))
   continue;
  b = e_bl_free_line(s, e_bl_line_hash(t, y, NULL, NULL), lo, hi);
  if (!b)
   continue;
  s->built[y] = b;
  s->use[b]++;
  hi = b;
 }
}

/* The same for every run of unnumbered lines of rows @from .. @to. */
static void e_bl_fill(E_BL_SRC *s, const WpeBuiltText *t, int from, int to)
{
 int y, run = from, lo = 0;

 for (y = from; y < to; y++)
 {
  if (!s->built[y] || !e_bl_first(t, y))
   continue;
  if (y > run)
   e_bl_fill_run(s, t, run, y, lo, s->built[y]);
  lo = s->built[y];
  run = y + 1;
 }
 if (to > run)
 {
  int hi = s->nlines + 1;

  if (to < s->nrows)
   hi = s->built[to];
  e_bl_fill_run(s, t, run, to, lo, hi);
 }
}

/* Fill around rows @y .. @y+@n, out to the numbered line on each side. */
static void e_bl_fill_around(E_BL_SRC *s, const WpeBuiltText *t, int y, int n)
{
 int from = y, to = y + n;

 while (from > 0 && !(s->built[from] && e_bl_first(t, from) && from < y))
  from--;
 while (to < s->nrows && !(s->built[to] && e_bl_first(t, to)))
  to++;
 e_bl_fill(s, t, from, to);
}

/* The rows that replaced others: the old numbers, the fingerprints of the new
   lines, and which old row each was found again as. */
typedef struct
{
 int *old;                  /* [n_del] the numbers the old rows had */
 int *match;                /* [n_del] the new offset with that text, or -1 */
 int *next;                 /* [n_del] the next old row with a match */
 E_BL_KEY *key;             /* the new lines, by fingerprint */
 unsigned char *taken;      /* [n_ins] */
 int y, n_del, n_ins, nkey;
} E_BL_BLOCK;

static void e_bl_block_free(E_BL_BLOCK *k)
{
 free(k->old);
 free(k->match);
 free(k->next);
 free(k->key);
 free(k->taken);
}

static int e_bl_block_alloc(E_BL_BLOCK *k)
{
 k->old = e_bl_alloc(NULL, (size_t)k->n_del * sizeof *k->old);
 k->match = e_bl_alloc(NULL, (size_t)k->n_del * sizeof *k->match);
 k->next = e_bl_alloc(NULL, (size_t)k->n_del * sizeof *k->next);
 k->key = e_bl_alloc(NULL, (size_t)k->n_ins * sizeof *k->key);
 k->taken = e_bl_alloc(NULL, (size_t)k->n_ins);
 return(k->old && k->match && k->next && k->key && k->taken);
}

static void e_bl_place(E_BL_SRC *s, E_BL_BLOCK *k, int i, int j)
{
 k->taken[j] = 1;
 s->built[k->y + j] = k->old[i];
 s->use[k->old[i]]++;
}

/* The highest new line not taken with @hash, below offset @bound; -1. */
static int e_bl_new_line(const E_BL_BLOCK *k, uint64_t hash, int bound)
{
 int i = e_bl_lower(k->key, k->nkey, hash, bound);

 while (--i >= 0 && k->key[i].hash == hash)
  if (!k->taken[k->key[i].at])
   return(k->key[i].at);
 return(-1);
}

/* Take the fingerprints of the new lines, with their blanks or (@bare)
   without. */
static void e_bl_block_keys(E_BL_BLOCK *k, const WpeBuiltText *t, int bare)
{
 uint64_t whole, without;
 int j;

 k->nkey = 0;
 for (j = 0; j < k->n_ins; j++)
 {
  if (!e_bl_first(t, k->y + j))
   continue;
  whole = e_bl_line_hash(t, k->y + j, &without, NULL);
  k->key[k->nkey].hash = bare ? without : whole;
  k->key[k->nkey++].at = j;
 }
 qsort(k->key, (size_t)k->nkey, sizeof *k->key, e_bl_key_cmp);
}

/* A new line with an old line's text (@hash: the built lines' fingerprints,
   as those of the keys) is that line, wherever in the block it went; taken
   from the end up, so of two copies the lower is the old one.  A line found
   already stays. */
static void e_bl_match_texts(E_BL_SRC *s, E_BL_BLOCK *k, const uint64_t *hash)
{
 int i, j, bound = k->n_ins, next = k->n_del;

 for (i = k->n_del - 1; i >= 0; i--)
 {
  k->next[i] = next;
  if (k->match[i] >= 0)
  {
   bound = k->match[i];
   next = i;
   continue;
  }
  if (!k->old[i] || s->plain[k->old[i]])
   continue;
  j = e_bl_new_line(k, hash[k->old[i]], bound);
  if (j < 0)
   j = e_bl_new_line(k, hash[k->old[i]], k->n_ins);
  if (j < 0)
   continue;
  k->match[i] = bound = j;
  next = i;
  e_bl_place(s, k, i, j);
 }
}

/* May old row @i, between the matches (@pi,@pj) and (@ni,@nj), be new row
   @j? */
static int e_bl_may_be(const E_BL_BLOCK *k, const WpeBuiltText *t, int j,
                       int pj, int nj)
{
 if (j < 0 || j >= k->n_ins || k->taken[j] || !e_bl_first(t, k->y + j))
  return(0);
 return(nj <= pj || (j > pj && j < nj));
}

/* The other old lines were replaced where they stood: each keeps its number
   at the same distance from the found line above, else from the one below. */
static void e_bl_match_places(E_BL_SRC *s, E_BL_BLOCK *k, const WpeBuiltText *t)
{
 int i, j, pi = -1, pj = -1, ni, nj;

 for (i = 0; i < k->n_del; i++)
 {
  if (k->match[i] >= 0)
  {
   pi = i;
   pj = k->match[i];
   continue;
  }
  if (!k->old[i])
   continue;
  ni = k->next[i];
  nj = k->n_ins;
  if (ni < k->n_del)
   nj = k->match[ni];
  j = pj + (i - pi);
  if (!e_bl_may_be(k, t, j, pj, nj) && ni < k->n_del)
   j = nj - (ni - i);
  if (e_bl_may_be(k, t, j, pj, nj))
   e_bl_place(s, k, i, j);
 }
}

static void e_bl_align(E_BL_SRC *s, E_BL_BLOCK *k, const WpeBuiltText *t)
{
 int i;

 memset(k->taken, 0, (size_t)k->n_ins);
 for (i = 0; i < k->n_del; i++)
  k->match[i] = -1;
 e_bl_block_keys(k, t, 0);
 e_bl_match_texts(s, k, s->hash);
 e_bl_block_keys(k, t, 1);    /* Beautify: the same lines, indented anew */
 e_bl_match_texts(s, k, s->bare);
 e_bl_match_places(s, k, t);
}

/* Move the numbers as the rows moved, then settle those of the block. */
static int e_bl_splice(E_BL_SRC *s, const WpeBuiltText *t, int y, int n_del,
                       int n_ins)
{
 E_BL_BLOCK k;
 int rows = s->nrows - n_del + n_ins, i, ok = 1;

 memset(&k, 0, sizeof k);
 k.y = y;
 k.n_del = n_del;
 k.n_ins = n_ins;
 if (!e_bl_reserve(s, rows))
  return(0);
 if (n_del && n_ins)
  ok = e_bl_block_alloc(&k);
 else if (n_del)
  ok = (k.old = e_bl_alloc(NULL, (size_t)n_del * sizeof *k.old)) != NULL;
 if (ok)
 {
  for (i = 0; i < n_del; i++)
  {
   k.old[i] = s->built[y + i];
   if (k.old[i] && s->use[k.old[i]])
    s->use[k.old[i]]--;
  }
  memmove(s->built + y + n_ins, s->built + y + n_del,
          (size_t)(s->nrows - y - n_del) * sizeof *s->built);
  memset(s->built + y, 0, (size_t)n_ins * sizeof *s->built);
  s->nrows = rows;
  if (n_del && n_ins)
   e_bl_align(s, &k, t);
  if (n_ins > n_del)
   e_bl_fill_around(s, t, y, n_ins);
 }
 e_bl_block_free(&k);
 return(ok);
}

int wpe_built_moved(const char *path, const WpeBuiltText *t, int y, int n_del,
                    int n_ins)
{
 E_BL_SRC *s = e_bl_find(path);

 if (!s || !s->known)
  return(0);
 s->dirty = 1;
 free(s->closed);
 s->closed = NULL;
 if (s->of != t->text || y < 0 || n_del < 0 || n_ins < 0 || y + n_del > s->nrows ||
     s->nrows - n_del + n_ins != t->rows(t->text))
 {
  s->nrows = 0;             /* a change nobody told, or another window's text:
                               found again by text */
  return(0);
 }
 if (n_del == n_ins && n_del <= 1)
  return(1);                /* a line changed in its place */
 if (!e_bl_splice(s, t, y, n_del, n_ins))
  s->known = 0;
 return(s->known);
}

void wpe_built_rows_lost(const char *path)
{
 E_BL_SRC *s = e_bl_find(path);

 if (!s)
  return;
 free(s->closed);
 s->closed = NULL;
 s->nrows = 0;
 s->dirty = 1;
}

/* A line whose text is there once in the built text and once now is that
   line, wherever it went. */
static int e_bl_fill_unique(E_BL_SRC *s, const WpeBuiltText *t)
{
 E_BL_KEY *now = e_bl_alloc(NULL, (size_t)s->nrows * sizeof *now);
 int y, i, n = 0, at;

 if (!now)
  return(0);
 for (y = 0; y < s->nrows; y++)
  if (e_bl_first(t, y))
  {
   now[n].hash = e_bl_line_hash(t, y, NULL, NULL);
   now[n++].at = y;
  }
 qsort(now, (size_t)n, sizeof *now, e_bl_key_cmp);
 for (i = 0; i < n; i++)
 {
  if ((i && now[i - 1].hash == now[i].hash) ||
      (i + 1 < n && now[i + 1].hash == now[i].hash) || s->built[now[i].at])
   continue;
  at = e_bl_lower(s->by_hash, s->nlines, now[i].hash, 0);
  if (at >= s->nlines || s->by_hash[at].hash != now[i].hash ||
      (at + 1 < s->nlines && s->by_hash[at + 1].hash == now[i].hash))
   continue;
  if (s->plain[s->by_hash[at].at] || s->use[s->by_hash[at].at])
   continue;
  s->built[now[i].at] = s->by_hash[at].at;
  s->use[s->by_hash[at].at] = 1;
 }
 free(now);
 return(1);
}

/* Give back what can be given back, before a question is answered. */
static int e_bl_resolve(E_BL_SRC *s, const WpeBuiltText *t)
{
 int rows = t->rows(t->text), y;

 if (s->of != t->text)
  s->nrows = 0;             /* another window on the file: its own text */
 if (!s->dirty && rows == s->nrows)
  return(1);
 if (rows != s->nrows)
 {
  if (!e_bl_reserve(s, rows))
   return(0);
  memset(s->built, 0, (size_t)rows * sizeof *s->built);
  s->nrows = rows;
  s->of = t->text;
  s->dirty = 1;             /* until every line is found: memory may run out */
 }
 memset(s->use, 0, ((size_t)s->nlines + 1) * sizeof *s->use);
 for (y = 0; y < rows; y++)
 {
  if (s->built[y] && !e_bl_first(t, y))
   s->built[y] = 0;         /* two lines were joined here */
  if (s->built[y])
   s->use[s->built[y]]++;
 }
 if (!e_bl_fill_unique(s, t))
  return(0);
 e_bl_fill(s, t, 0, rows);
 s->dirty = 0;
 return(1);
}

/* The source a question is about, ready to answer, or NULL. */
static E_BL_SRC *e_bl_ask(const char *path, const WpeBuiltText *t)
{
 E_BL_SRC *s = e_bl_find(path);

 if (e_bl_broken || !s || !s->known)
  return(NULL);
 if (!t)
  return(s->closed ? s : NULL);
 return(e_bl_resolve(s, t) ? s : NULL);
}

int wpe_built_to_now(const char *path, const WpeBuiltText *t, int line)
{
 E_BL_SRC *s = e_bl_ask(path, t);
 int y, n = 0;

 if (!s)
  return(WPE_BUILT_NOT_KNOWN);
 if (line < 1 || line > s->nlines)
  return(WPE_BUILT_NONE);
 if (!t)
  return(s->closed[line]);
 for (y = 0; y < s->nrows; y++)
 {
  n += e_bl_first(t, y);
  if (s->built[y] == line && e_bl_first(t, y))
   return(n);
 }
 return(WPE_BUILT_NONE);
}

int wpe_now_to_built(const char *path, const WpeBuiltText *t, int line)
{
 E_BL_SRC *s = e_bl_ask(path, t);
 int y, n = 0, b;

 if (!s)
  return(WPE_BUILT_NOT_KNOWN);
 if (line < 1)
  return(WPE_BUILT_NONE);
 if (!t)
 {
  for (b = 1; b <= s->nlines; b++)
   if (s->closed[b] == line)
    return(b);
  return(WPE_BUILT_NONE);
 }
 for (y = 0; y < s->nrows; y++)
  if (e_bl_first(t, y) && ++n == line)
   return(s->built[y]);
 return(WPE_BUILT_NONE);
}

void wpe_built_closed(const char *path, const WpeBuiltText *t)
{
 E_BL_SRC *s = e_bl_ask(path, t);
 int y, n = 0;

 if (!s || !t)
  return;
 s->of = NULL;              /* the next text may get this one's address */
 free(s->closed);
 s->closed = e_bl_alloc(NULL, ((size_t)s->nlines + 1) * sizeof *s->closed);
 if (!s->closed)
  return;
 memset(s->closed, 0, ((size_t)s->nlines + 1) * sizeof *s->closed);
 for (y = 0; y < s->nrows; y++)
 {
  n += e_bl_first(t, y);
  if (s->built[y] && e_bl_first(t, y))
   s->closed[s->built[y]] = n;
 }
}
