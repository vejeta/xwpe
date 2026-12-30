/* test_ai_kept.c -- unit test for the list of a review that was not answered (we_ai_kept.c).
 *
 * Covers: a list with every kind of entry and names of any bytes reads back the same, the empty list,
 * and what is no list: a text cut at any byte, another version, a relative name, a changed file with no
 * copy, and numbers, bits and digests that are not whole.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_ai_kept.h"
#include "linebuf.h"

#define SHA "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define OLD "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"
#define HEAD "xwpe-review 1\nroot /w\n"          /* the first form, which an earlier editor wrote */
#define HEAD2 "xwpe-review 2\nroot /w\n"
#define SETUID_PROGRAM 2541L       /* the number the octal digits 4755 write; no file gets it here */

static int fails, rows;

static void check(const char *row, int ok)
{
 rows++;
 if (ok) return;
 fails++;
 fprintf(stderr, "FAIL: %s\n", row);
}

static const WpeKeptFile files[] = {
 { .what = WPE_KEPT_CHANGED, .image = 0, .copy = OLD, .mode = 0644, .after = SHA, .path = "/w/a.c" },
 { .what = WPE_KEPT_MADE, .image = WPE_KEPT_NO_IMAGE, .mode = WPE_KEPT_NO_MODE, .after = SHA, .path = "/w/with a space" },
 { .what = WPE_KEPT_REMOVED, .image = 12, .copy = OLD, .mode = 0750, .path = "/w/two\nlines\\n" },
 { .what = WPE_KEPT_ALONE, .image = WPE_KEPT_NO_IMAGE, .mode = WPE_KEPT_NO_MODE, .path = "/w/\xff\xfe" },
 { .what = WPE_KEPT_CHANGED, .asks = 1, .image = 3, .copy = OLD, .mode = WPE_KEPT_NO_MODE, .path = "/w/maybe his" },
 { .what = WPE_KEPT_MADE, .asks = 1, .image = WPE_KEPT_NO_IMAGE, .mode = WPE_KEPT_NO_MODE, .path = "/w/maybe his too" },
 { .what = WPE_KEPT_REMOVED, .asks = 1, .image = 4, .copy = OLD, .mode = 0600, .left = WPE_KEPT_NO_MODE, .path = "/w/missing" },
 { .what = WPE_KEPT_BITS, .image = WPE_KEPT_NO_IMAGE, .mode = 0755, .left = 0, .path = "/w/made unreadable" },
 { .what = WPE_KEPT_ALONE, .pending = 1, .image = WPE_KEPT_NO_IMAGE, .mode = 0644, .left = WPE_KEPT_NO_MODE, .after = SHA, .path = "/w/in git still" },
 { .what = WPE_KEPT_ALONE, .pending = 1, .asks = 1, .image = WPE_KEPT_NO_IMAGE, .mode = 0644, .left = WPE_KEPT_NO_MODE, .path = "/w/in git, maybe his" },
 { .what = WPE_KEPT_BITS, .asks = 1, .image = WPE_KEPT_NO_IMAGE, .mode = 0644, .left = SETUID_PROGRAM, .after = SHA, .path = "/w/setuid" },
 { .what = WPE_KEPT_MADE, .linked_in = 1, .image = WPE_KEPT_NO_IMAGE, .mode = WPE_KEPT_NO_MODE, .after = SHA, .path = "/w/from a store" },
 { .what = WPE_KEPT_MADE, .linked_in = 1, .asks = 1, .image = WPE_KEPT_NO_IMAGE, .mode = WPE_KEPT_NO_MODE, .path = "/w/from a store, maybe his" },
 { .what = WPE_KEPT_BITS, .image = WPE_KEPT_NO_IMAGE, .mode = 0755, .left = 0, .mark = SHA, .path = "/w/closed folder" },
 { .what = WPE_KEPT_BITS, .asks = 1, .image = WPE_KEPT_NO_IMAGE, .mode = 0755, .left = 0, .mark = SHA, .path = "/w/closed folder, maybe by him" },
 { .what = WPE_KEPT_MADE, .link = 1, .image = WPE_KEPT_NO_IMAGE, .mode = WPE_KEPT_NO_MODE, .after = SHA, .path = "/w/a link that a way back made" },
 { .what = WPE_KEPT_CHANGED, .link = 1, .was_link = 1, .image = 5, .copy = OLD, .mode = WPE_KEPT_NO_MODE, .after = SHA, .path = "/w/a link over a link" },
};
#define FILES ((int)(sizeof files / sizeof files[0]))

static int same(const WpeKeptFile *a, const WpeKeptFile *b)
{
 return a->what == b->what && a->asks == b->asks && a->pending == b->pending && a->linked_in == b->linked_in && a->link == b->link && a->was_link == b->was_link && a->image == b->image && a->mode == b->mode && a->left == b->left &&
        strcmp(a->copy, b->copy) == 0 && strcmp(a->after, b->after) == 0 && strcmp(a->mark, b->mark) == 0 && strcmp(a->path, b->path) == 0;
}

static char *whole_list(void)
{
 WpeKeptList l;
 char *text;
 int i;

 if (wpe_kept_begin(&l, "/w\nx") != 0) exit(2);
 for (i = 0; i < FILES; i++) if (wpe_kept_add(&l, &files[i]) != 0) exit(2);
 text = wpe_kept_text(&l);
 wpe_kept_free(&l);
 if (!text) exit(2);
 return text;
}

static void row_reads_back(void)
{
 WpeKeptList l;
 char *text = whole_list();
 int i;

 check("a whole list is read", wpe_kept_read(&l, text) == 0);
 check("the workspace reads back", l.root && strcmp(l.root, "/w\nx") == 0);
 check("every file reads back", l.n == FILES);
 for (i = 0; i < l.n && i < FILES; i++) check(files[i].path, same(&l.file[i], &files[i]));
 check("a file is found by its name", wpe_kept_find(&l, "/w/a.c") == &l.file[0]);
 check("a name that is not in it is not found", wpe_kept_find(&l, "/w/b.c") == NULL);
 wpe_kept_free(&l);
 free(text);
}

static void row_cut(void)
{
 char *text = whole_list();
 size_t len = strlen(text), at;
 int read = 0;
 WpeKeptList l;

 for (at = 0; at < len; at++) {
  char kept = text[at];

  text[at] = '\0';
  if (wpe_kept_read(&l, text) == 0) { read++; wpe_kept_free(&l); }
  text[at] = kept;
 }
 check("a list cut at any byte is no list", read == 0);
 free(text);
}

static void row_no_list(const char *row, const char *text)
{
 WpeKeptList l;
 int rc = wpe_kept_read(&l, text);

 check(row, rc == -1 && l.n == 0 && l.root == NULL);
 if (rc == 0) wpe_kept_free(&l);
}

int main(void)
{
 WpeKeptList l;
 char *text;

 row_reads_back();
 row_cut();
 check("a list with no file", wpe_kept_read(&l, HEAD "end\n") == 0 && l.n == 0);
 wpe_kept_free(&l);
 check("a setuid program's bits are read whole",
       wpe_kept_read(&l, HEAD "e 1 " OLD " 4755 " SHA " /w/a\nend\n") == 0 && l.n == 1 && l.file[0].mode == SETUID_PROGRAM);
 wpe_kept_free(&l);
 row_no_list("another version", "xwpe-review 3\nroot /w\nend\n");
 /* @scenario SC-ai-revert-bits-U04: the bits before the run and as it left them; a list with no word for them is still read */
 check("a list of the first form has no bits the run left",
       wpe_kept_read(&l, HEAD "e 1 " OLD " 644 " SHA " /w/a\nend\n") == 0 && l.n == 1 && l.file[0].left == WPE_KEPT_NO_MODE);
 wpe_kept_free(&l);
 check("bits alone",
       wpe_kept_read(&l, HEAD2 "m - - 644 755 " SHA " /w/a\nend\n") == 0 && l.n == 1 && l.file[0].what == WPE_KEPT_BITS &&
       l.file[0].mode == 0644 && l.file[0].left == 0755);
 wpe_kept_free(&l);
 /* @scenario SC-ai-revert-basket-U01: his file in the place of an old one is known at the next start */
 check("his file over an old one",
       wpe_kept_read(&l, HEAD2 "o 1 " OLD " 644 - " SHA " /w/a\nO 1 " OLD " 644 - " SHA " /w/b\nend\n") == 0 && l.n == 2 &&
       l.file[0].what == WPE_KEPT_CHANGED && l.file[0].his_over && !l.file[0].asks && l.file[1].his_over && l.file[1].asks);
 text = wpe_kept_text(&l);
 check("and it is written back", text && strstr(text, "\no 1 ") && strstr(text, "\nO 1 "));
 free(text);
 wpe_kept_free(&l);
 row_no_list("his file over an old one with no copy", HEAD2 "o - - 644 - " SHA " /w/a\nend\n");
 /* @scenario SC-ai-revert-tree-U01: the folders the run made are known at the next start */
 check("the run's folders",
       wpe_kept_read(&l, HEAD2 "folder /w/x\nFOLDER /w/a\\nb\nn - - - - " SHA " /w/x/a\nend\n") == 0 && l.n == 1 && l.folders == 2 &&
       wpe_kept_find_folder(&l, "/w/x") && !wpe_kept_find_folder(&l, "/w/x")->asks &&
       wpe_kept_find_folder(&l, "/w/a\nb") && wpe_kept_find_folder(&l, "/w/a\nb")->asks && !wpe_kept_find_folder(&l, "/w"));
 text = wpe_kept_text(&l);
 check("and they are written back", text && strstr(text, "\nfolder /w/x\nFOLDER /w/a\\nb\n"));
 free(text);
 wpe_kept_free(&l);
 row_no_list("a folder that is no whole name", HEAD2 "folder w/x\nend\n");
 /* @scenario SC-ai-revert-bits-U05: a look that stopped at its limit is said again at the next start */
 check("a look that stopped at its limit",
       wpe_kept_read(&l, HEAD2 "stopped 0 2000\nn - - - - " SHA " /w/a\nend\n") == 0 && l.n == 1 && l.stopped[0] == 0 && l.stopped[1] == 2000);
 text = wpe_kept_text(&l);
 check("and it is written back", text && strstr(text, "\nstopped 0 2000\nn "));
 free(text);
 wpe_kept_free(&l);
 row_no_list("a limit with one number", HEAD2 "stopped 2000\nend\n");
 row_no_list("a limit that is no number", HEAD2 "stopped 0 x\nend\n");
 row_no_list("a closed folder with no mark", HEAD2 "f - - 755 0 - /w/d\nend\n");
 row_no_list("bits alone, with none before", HEAD2 "m - - - 755 " SHA " /w/a\nend\n");
 row_no_list("bits alone, with none after", HEAD2 "m - - 644 - " SHA " /w/a\nend\n");
 row_no_list("bits alone in the first form", HEAD "m - - 644 " SHA " /w/a\nend\n");
 row_no_list("bits the run left past the twelve", HEAD2 "e 1 " OLD " 644 17777 " SHA " /w/a\nend\n");
 row_no_list("a relative workspace", "xwpe-review 1\nroot w\nend\n");
 row_no_list("a relative name", HEAD "n - - - " SHA " a.c\nend\n");
 row_no_list("no name", HEAD "n - - - " SHA " \nend\n");
 row_no_list("a kind nobody knows", HEAD "q - - - " SHA " /w/a\nend\n");
 row_no_list("changed, with no copy", HEAD "e - - - " SHA " /w/a\nend\n");
 row_no_list("removed, with no copy", HEAD "d - - - - /w/a\nend\n");
 row_no_list("the same when it may be his", HEAD "D - - - - /w/a\nend\n");
 row_no_list("a letter nobody knows, in upper case", HEAD "Q - - - " SHA " /w/a\nend\n");
 row_no_list("a copy's number that is none", HEAD "e 1x " OLD " - " SHA " /w/a\nend\n");
 row_no_list("a negative number", HEAD "e -1 " OLD " - " SHA " /w/a\nend\n");
 row_no_list("a copy with no digest", HEAD "e 1 - - " SHA " /w/a\nend\n");
 row_no_list("a digest with no copy", HEAD "n - " OLD " - " SHA " /w/a\nend\n");
 row_no_list("bits past the twelve", HEAD "e 1 " OLD " 17777 " SHA " /w/a\nend\n");
 row_no_list("a short digest", HEAD "e 1 " OLD " - 0123 /w/a\nend\n");
 row_no_list("a copy's short digest", HEAD "e 1 0123 - " SHA " /w/a\nend\n");
 row_no_list("a backslash that escapes nothing", HEAD "n - - - " SHA " /w/\\q\nend\n");
 row_no_list("words after the end", HEAD "end\nn - - - " SHA " /w/a\n");
 printf("test_ai_kept: %d rows, %d failed\n", rows, fails);
 return fails ? 1 : 0;
}
