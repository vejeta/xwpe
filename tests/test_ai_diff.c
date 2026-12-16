/* Unit test: the AI line diff (we_ai_diff.c).  No editor, no network. */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>
#include <stdlib.h>
#include "we_ai.h"

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

int main(void)
{
 char *d;

 /* @scenario SC-ai-edit-35 */
 /* identical texts -> only context (space) lines, no +/- */
 d = wpe_ai_diff("a\nb\nc\n", "a\nb\nc\n");
 check(d != NULL, "identical: non-null");
 check(d && !strchr(d, '+') && !strchr(d, '-'), "identical: no +/- lines");
 free(d);

 /* a changed middle line -> one '-' and one '+', context kept */
 d = wpe_ai_diff("a\nb\nc\n", "a\nB\nc\n");
 check(d && strstr(d, "-b") != NULL, "middle: removes old line");
 check(d && strstr(d, "+B") != NULL, "middle: adds new line");
 check(d && strstr(d, " a") != NULL && strstr(d, " c") != NULL, "middle: keeps context");
 free(d);

 /* pure addition */
 d = wpe_ai_diff("a\n", "a\nb\n");
 check(d && strstr(d, "+b") != NULL, "addition: adds line");
 free(d);

 /* pure deletion */
 d = wpe_ai_diff("a\nb\n", "a\n");
 check(d && strstr(d, "-b") != NULL, "deletion: removes line");
 free(d);

 /* --- structured segments (per-hunk accept) --- */
 {
  wpe_ai_seg *segs;
  int n, i, changes = 0;
  n = wpe_ai_diff_segments("a\nb\nc\n", "a\nB\nc\n", &segs);
  for (i = 0; i < n; i++) if (segs[i].is_change) changes++;
  check(changes == 1, "segments: exactly one change hunk");
  for (i = 0; i < n; i++)
   if (segs[i].is_change) {
    check(segs[i].an == 1 && !strcmp(segs[i].a[0], "b"), "segments: old line b");
    check(segs[i].bn == 1 && !strcmp(segs[i].b[0], "B"), "segments: new line B");
   }
  wpe_ai_segs_free(segs, n);
 }
 {
  wpe_ai_seg *segs;
  int n, i, changes = 0;
  n = wpe_ai_diff_segments("a\nb\n", "a\nb\n", &segs);
  for (i = 0; i < n; i++) if (segs[i].is_change) changes++;
  check(changes == 0, "segments: identical has no change hunk");
  wpe_ai_segs_free(segs, n);
 }

 /* @scenario SC-line-endings-28
  * A line of the window that ends in a carriage return (it is text there)
  * is the same line as the reply's, which was cleaned of CR LF: only the
  * line the reply changed is a hunk, and the unchanged part is taken from
  * the window's side, carriage return and all. */
 {
  wpe_ai_seg *segs;
  int n, i, changes = 0;
  n = wpe_ai_diff_reply_segments("a\r\nb\nc\r\n", "a\nB\nc\n", &segs);
  for (i = 0; i < n; i++) if (segs[i].is_change) changes++;
  check(changes == 1, "carriage return: exactly one change hunk");
  check(n >= 1 && !segs[0].is_change && !strcmp(segs[0].a[0], "a\r"),
        "carriage return: the unchanged line keeps the window's carriage return");
  check(n == 3 && !segs[2].is_change && !strcmp(segs[2].a[0], "c\r"),
        "carriage return: so does the one after the change");
  wpe_ai_segs_free(segs, n);
  n = wpe_ai_diff_reply_segments("a\nb\n", "a\r\nb\r\n", &segs);
  for (i = 0, changes = 0; i < n; i++) if (segs[i].is_change) changes++;
  check(changes == 0, "carriage return: a reply with extra carriage returns changes nothing");
  wpe_ai_segs_free(segs, n);
  n = wpe_ai_diff_reply_segments("a\rb\n", "ab\n", &segs);
  for (i = 0, changes = 0; i < n; i++) if (segs[i].is_change) changes++;
  check(changes == 1, "carriage return: one inside a line is a real difference");
  wpe_ai_segs_free(segs, n);
 }

 /* @scenario SC-line-endings-33
  * Two texts that will be written as they are (a file and what a tool writes
  * over it) are compared byte for byte: a tool that takes the carriage
  * returns away shows its change. */
 {
  wpe_ai_seg *segs;
  char *d;
  int n, i, changes = 0;
  n = wpe_ai_diff_segments("a\r\nb\r\n", "a\nb\n", &segs);
  for (i = 0; i < n; i++) if (segs[i].is_change) changes++;
  check(changes == 1, "strict: a CRLF to LF rewrite is a change hunk");
  wpe_ai_segs_free(segs, n);
  d = wpe_ai_diff("a\r\nb\r\n", "a\nb\n");
  check(d && strchr(d, '-') != NULL && strchr(d, '+') != NULL,
        "strict: and the line diff shows it");
  free(d);
  n = wpe_ai_diff_segments("a\r\n", "a\r\n", &segs);
  check(n == 1 && !segs[0].is_change, "strict: identical text is one unchanged hunk");
  wpe_ai_segs_free(segs, n);
 }

 /* @scenario SC-ai-edit-34
  * Either side past the size guard (AI_DIFF_MAX_LINES = 4000, we_ai_diff.c:17)
  * falls back to one all-encompassing hunk instead of running the line diff
  * (we_ai_diff.c:91-99, 151-164).  Built with IDENTICAL text on both sides so
  * the two code paths disagree on the answer: a real line diff would find no
  * change at all, while the fallback always proposes the whole text as one
  * hunk regardless of content.  Seeing exactly one change hunk here can only
  * come from the fallback firing. */
 {
  enum { BIG_LINES = 4001 };   /* one past the guard */
  char *big = NULL;
  size_t cap = 0, len = 0;
  int k;
  char *d;
  wpe_ai_seg *segs;
  int n, i, changes = 0;

  for (k = 0; k < BIG_LINES; k++) {
   char line[32];
   size_t ll;
   snprintf(line, sizeof line, "line%d\n", k);
   ll = strlen(line);
   if (len + ll + 1 > cap) { cap = cap ? cap * 2 : 4096; while (len + ll + 1 > cap) cap *= 2; big = realloc(big, cap); }
   memcpy(big + len, line, ll);
   len += ll;
  }
  big[len] = '\0';

  d = wpe_ai_diff(big, big);
  check(d != NULL, "huge identical text: diff non-null");
  check(d && strstr(d, "large change:") != NULL,
        "huge identical text: falls back to the compact summary, not a line diff");
  free(d);

  n = wpe_ai_diff_segments(big, big, &segs);
  for (i = 0; i < n; i++) if (segs[i].is_change) changes++;
  check(n == 1 && changes == 1,
        "huge identical text: exactly one change hunk (the fallback), not zero");
  if (n == 1) {
   check(segs[0].an == BIG_LINES && segs[0].bn == BIG_LINES,
         "huge identical text: the one hunk carries the whole text on both sides");
  }
  wpe_ai_segs_free(segs, n);
  {
   int olds = -1, news = -1;

   check(wpe_ai_diff_is_large(big, big, &olds, &news) == 1 && olds == BIG_LINES && news == BIG_LINES,
         "huge text: wpe_ai_diff_is_large says so and counts the lines of both texts");
   check(wpe_ai_diff_is_large("a\nb\n", "a\nb", &olds, &news) == 0 && olds == 2 && news == 2,
         "small text: not large, a last line without a newline still counts");
   check(wpe_ai_diff_is_large("", "\n", &olds, &news) == 0 && olds == 0 && news == 1,
         "small text: an empty text has no lines, a lone newline has one");
  }
  free(big);
 }

 /* a last line that gains or loses its newline is a change, as git shows it */
 d = wpe_ai_diff("int x;\n", "int x;");
 check(d && strstr(d, "-int x;\n+int x;\n\\ No newline at end of file\n") != NULL,
       "lost final newline: one changed line and git's own marker after the new side");
 free(d);
 d = wpe_ai_diff("int x;", "int x;\n");
 check(d && strstr(d, "-int x;\n\\ No newline at end of file\n+int x;\n") != NULL,
       "gained final newline: the marker follows the old side");
 free(d);
 d = wpe_ai_diff("a\nb", "a\nb");
 check(d && strstr(d, " b\n\\ No newline at end of file\n") != NULL && !strchr(d, '+') && !strchr(d, '-'),
       "both without the final newline: no change, the marker after the context line");
 free(d);
 d = wpe_ai_diff("a\nb\n", "a\nb\n");
 check(d && !strchr(d, '\\'), "both with it: no marker");
 free(d);

 /* the text an engine's Edit leaves: literal, left to right, never searched again */
 {
  char *out = NULL;
  size_t times = 99;
  enum wpe_ai_replace r;

  r = wpe_ai_text_replace("a b c\n", "b", "BB", 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && times == 1 && out && !strcmp(out, "a BB c\n"),
        "replace: one place, replaced");
  free(out); out = NULL;
  r = wpe_ai_text_replace("a b c\n", "zz", "Q", 0, &times, &out);
  check(r == WPE_AI_REPLACE_ABSENT && times == 0 && out == NULL, "replace: absent text is ABSENT, no output");
  r = wpe_ai_text_replace("x x\n", "x", "y", 0, &times, &out);
  check(r == WPE_AI_REPLACE_MANY && times == 2 && out == NULL,
        "replace: twice without all is MANY, counted, no output");
  r = wpe_ai_text_replace("x x\n", "x", "y", 1, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && times == 2 && out && !strcmp(out, "y y\n"), "replace: twice with all, both");
  free(out); out = NULL;
  r = wpe_ai_text_replace("aaaa", "aa", "b", 1, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && times == 2 && out && !strcmp(out, "bb"),
        "replace: places do not overlap, left to right");
  free(out); out = NULL;
  r = wpe_ai_text_replace("a\n", "a", "aa", 1, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && out && !strcmp(out, "aa\n"),
        "replace: a new text holding the old one is not replaced again");
  free(out); out = NULL;
  r = wpe_ai_text_replace("", "", "new\n", 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && out && !strcmp(out, "new\n"), "replace: empty old on an empty file creates");
  free(out); out = NULL;
  r = wpe_ai_text_replace("text\n", "", "new\n", 0, &times, &out);
  check(r == WPE_AI_REPLACE_NOTHING && out == NULL, "replace: empty old on a file with text replaces nothing");
  r = wpe_ai_text_replace("cost\n", "cost", "$&$$", 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && out && !strcmp(out, "$&$$\n"), "replace: the new text is literal");
  free(out); out = NULL;
 }

 /* a new text an engine that replaces by pattern would expand is told apart */
 check(wpe_ai_replacement_expands("a$&b") == 1, "expands: dollar ampersand");
 check(wpe_ai_replacement_expands("a$`b") == 1, "expands: dollar backquote");
 check(wpe_ai_replacement_expands("a$'b") == 1, "expands: dollar quote");
 check(wpe_ai_replacement_expands("a$$b") == 1, "expands: dollar dollar");
 check(wpe_ai_replacement_expands("a$") == 0 && wpe_ai_replacement_expands("$x ${y} $1 plain") == 0 &&
       wpe_ai_replacement_expands("") == 0, "expands: other dollars and no dollar are plain");

 printf(fail ? "SOME TESTS FAILED\n" : "ALL OK\n");
 return fail;
}
