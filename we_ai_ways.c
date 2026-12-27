/* we_ai_ways.c -- the folders a revert opened for itself, and the bits each one is owed (we_ai_ways.h). */
#include "config.h"
#include <stdlib.h>
#include <string.h>
#include "we_ai_lines.h"
#include "we_ai_ways.h"
#include "we_fmt.h"

#define WAYS_CAP_FIRST 16
#define WAYS_TWELVE    07777
#define WAYS_LETTER    "w"

/** ways_at - Where a folder is in the list, or where it would be.  @found: 1 when it is there. */
static int ways_at(const WpeWays *w, const char *path, int *found)
{
 int low = 0, high = w->n;

 *found = 0;
 while (low < high) {
  int mid = low + (high - low) / 2, order = strcmp(w->way[mid].path, path);

  if (order == 0) {
   *found = 1;
   return mid;
  }
  if (order < 0) low = mid + 1;
  else high = mid;
 }
 return low;
}

/** wpe_ways_find - The entry of a folder (we_ai_ways.h). */
WpeWay *wpe_ways_find(const WpeWays *w, const char *path)
{
 int found, at = ways_at(w, path, &found);

 return found ? &w->way[at] : NULL;
}

/** wpe_ways_set - Note a folder, or what it is owed now (we_ai_ways.h). */
int wpe_ways_set(WpeWays *w, const char *path, mode_t gave, mode_t owed)
{
 int found, at = ways_at(w, path, &found);
 char *own;

 if (!found) {
  if (w->n == w->cap) {
   int cap = w->cap ? w->cap * 2 : WAYS_CAP_FIRST;
   WpeWay *grown = realloc(w->way, (size_t)cap * sizeof *grown);

   if (!grown) return -1;
   w->way = grown;
   w->cap = cap;
  }
  own = strdup(path);
  if (!own) return -1;
  memmove(&w->way[at + 1], &w->way[at], (size_t)(w->n - at) * sizeof *w->way);
  w->way[at].path = own;
  w->way[at].untouched = 0;
  w->n++;
 }
 w->way[at].gave = gave & WAYS_TWELVE;
 w->way[at].owed = owed & WAYS_TWELVE;
 return 0;
}

/** wpe_ways_drop - Forget one folder (we_ai_ways.h). */
void wpe_ways_drop(WpeWays *w, const char *path)
{
 int found, at = ways_at(w, path, &found);

 if (!found) return;
 free(w->way[at].path);
 w->n--;
 memmove(&w->way[at], &w->way[at + 1], (size_t)(w->n - at) * sizeof *w->way);
}

/** wpe_ways_line - The line about one folder (we_ai_ways.h). */
char *wpe_ways_line(const WpeWay *way)
{
 WpeFmtText t;

 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, WAYS_LETTER);
 wpe_line_add_number(&t, way->gave);
 wpe_line_add_number(&t, way->owed);
 wpe_line_add_word(&t, way->path);
 wpe_fmt_add(&t, "\n");
 return wpe_fmt_end_heap(&t, NULL);
}

/** ways_take_line - One line of the text.  Return: 0, or -1 when it says nothing. */
static int ways_take_line(WpeWays *w, const char *line, const char *root, const char *as)
{
 WpeLine l;
 int rc = -1;

 if (wpe_line_begin(&l, root, as, line) == 0) {
  int ours = strcmp(wpe_line_word(&l), WAYS_LETTER) == 0;
  mode_t gave = (mode_t)wpe_line_number(&l, 0, WAYS_TWELVE), owed = (mode_t)wpe_line_number(&l, 0, WAYS_TWELVE);
  const char *path = wpe_line_path(&l);

  if (ours && wpe_line_whole(&l)) rc = wpe_ways_set(w, path, gave, owed);
 }
 wpe_line_end(&l);
 return rc;
}

/** wpe_ways_read - The folders from the lines an editor left (we_ai_ways.h). */
int wpe_ways_read(WpeWays *w, const char *text, const char *root, const char *as)
{
 char *own = strdup(text), *line, *next;
 int bad = own ? 0 : 1;

 memset(w, 0, sizeof *w);
 for (line = own; line && *line; line = next) {
  next = strchr(line, '\n');
  if (!next) {                              /* cut in the middle: that folder was not opened yet */
   bad++;
   break;
  }
  *next++ = '\0';
  if (ways_take_line(w, line, root, as) != 0) bad++;
 }
 free(own);
 return bad;
}

void wpe_ways_free(WpeWays *w)
{
 int i;

 for (i = 0; i < w->n; i++) free(w->way[i].path);
 free(w->way);
 memset(w, 0, sizeof *w);
}
