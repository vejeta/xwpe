/* test_ai_ways.c -- unit test for the folders a revert opened for itself (we_ai_ways.c).
 *
 * What goes wrong if this breaks: a read-only folder of the user stays writable after a revert, a private one
 * stays open, or the next editor gives a folder bits that belong to another. */
#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "linebuf.h"
#include "we_ai_ways.h"

#define ROOT "/ws"

static int checks, failed;

static void chk(const char *what, int ok)
{
 checks++;
 if (ok) return;
 failed++;
 printf("FAIL: %s\n", what);
}

static int is(const WpeWays *w, const char *path, mode_t gave, mode_t owed)
{
 const WpeWay *way = wpe_ways_find(w, path);

 return way && way->gave == gave && way->owed == owed;
}

/* @scenario SC-ai-ways-U01: a folder stands before those in it, in whatever order they came; the last word about one counts. */
static void row_order(void)
{
 static const char *paths[] = { ROOT "/b/c/d", ROOT "/a", ROOT "/b", ROOT "/b-x", ROOT "/b/c", ROOT };
 WpeWays w = { NULL, 0, 0 };
 int i, j, ok = 1;

 for (i = 0; i < 6; i++) chk("a folder is noted", wpe_ways_set(&w, paths[i], 0700, 0555) == 0);
 for (i = 0; i < w.n; i++)
  for (j = 0; j < i; j++) {
   size_t len = strlen(w.way[i].path);

   if (strncmp(w.way[j].path, w.way[i].path, len) == 0 && w.way[j].path[len] == '/') ok = 0;
  }
 chk("no folder stands behind one that is in it", ok);
 chk("one more word about a folder", wpe_ways_set(&w, ROOT "/b", 0700, 0750) == 0);
 chk("is no second entry", w.n == 6 && is(&w, ROOT "/b", 0700, 0750));
 wpe_ways_drop(&w, ROOT "/b");
 wpe_ways_drop(&w, ROOT "/nothing");
 chk("a folder that is dropped is gone, and only that one", w.n == 5 && !wpe_ways_find(&w, ROOT "/b") && is(&w, ROOT "/b/c", 0700, 0555));
 wpe_ways_free(&w);
 chk("an empty list has nothing", wpe_ways_find(&w, ROOT) == NULL);
}

/* @scenario SC-ai-ways-U02: what an editor left is read back: the last line of a folder counts, a cut or foreign line counts for nothing. */
static void row_lines(void)
{
 WpeWays w = { NULL, 0, 0 }, r;
 char text[2048] = "", *line;
 int i;

 wpe_ways_set(&w, ROOT "/a b\n\"c", 0700, 0);
 wpe_ways_set(&w, ROOT "/d", 0755, 0555);
 for (i = 0; i < w.n; i++) {
  line = wpe_ways_line(&w.way[i]);
  if (line) strcat(text, line);
  free(line);
 }
 chk("the lines are read", wpe_ways_read(&r, text, ROOT, NULL) == 0 && r.n == 2);
 chk("a name of any bytes", is(&r, ROOT "/a b\n\"c", 0700, 0));
 wpe_ways_free(&r);
 strcat(text, "w 511 511 /ws/d\nw 448 0 /elsewhere/x\nx 448 0 /ws/y\nw 99999 0 /ws/z\nw 448 36");
 chk("four lines say nothing", wpe_ways_read(&r, text, ROOT, NULL) == 4);
 chk("the last word about a folder counts", r.n == 2 && is(&r, ROOT "/d", 0777, 0777));
 wpe_ways_free(&r);
 chk("no text is no folder", wpe_ways_read(&r, "", ROOT, NULL) == 0 && r.n == 0);
 wpe_ways_free(&r);
 wpe_ways_free(&w);
}

int main(void)
{
 row_order();
 row_lines();
 printf("test_ai_ways: %d checks, %d failed\n", checks, failed);
 return failed ? 1 : 0;
}
