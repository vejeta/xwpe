/* Unit test: the AI line diff (we_ai_diff.c).  No editor, no network. */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/resource.h>
#include "we_ai.h"
#include "../we_sanitize.h"

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

/* Lines in the texts of the allocation rows: past the split's first room (64) and the segment
   arrays' first room (8), so every place that grows is crossed. */
enum { OOM_LINES = 100, OOM_TEXT_MAX = 2048, OOM_TRIES_MAX = 4000 };

/* Fill @t with OOM_LINES lines; every seventh one carries @mark, so the change has many hunks. */
static void oom_text(char *t, const char *mark)
{
 size_t len = 0;
 int k;

 t[0] = '\0';
 for (k = 0; k < OOM_LINES; k++)
  len += (size_t)snprintf(t + len, OOM_TEXT_MAX - len, "l%d%s\n", k, k % 7 == 0 ? mark : "");
}

/* Count the lines of both sides of every segment, and the change hunks, as one fingerprint. */
static unsigned long oom_shape(const wpe_ai_seg *segs, int n)
{
 unsigned long shape = (unsigned long)n;
 int i;

 for (i = 0; i < n; i++)
  shape = shape * 31u + (unsigned long)(segs[i].an * 7 + segs[i].bn * 3 + segs[i].is_change);
 return shape;
}

/* @scenario SC-ai-edit-35 */
/* A diff short of memory at any allocation is no diff at all, never a diff that lacks lines: the
   split, the segments and the text diff each answer whole or answer the failure. */
static void test_a_diff_short_of_memory_is_none_never_part(void)
{
 static char a[OOM_TEXT_MAX], b[OOM_TEXT_MAX];
 wpe_ai_seg *segs;
 char **lines, *want_text, *d;
 unsigned long want_shape;
 int n, k, part = 0, refused = 0, whole = 0;

 oom_text(a, "");
 oom_text(b, " changed");
 n = wpe_ai_diff_segments(a, b, &segs);
 want_shape = oom_shape(segs, n);
 wpe_ai_segs_free(segs, n);
 want_text = wpe_ai_diff(a, b);

 for (k = 1; k < OOM_TRIES_MAX; k++) {
  wpe_ai_diff_test_fail_allocs(k);
  n = wpe_ai_split_lines(a, &lines);
  wpe_ai_diff_test_fail_allocs(0);
  if (n == WPE_AI_DIFF_NO_MEMORY) refused += lines == NULL;
  else if (n != OOM_LINES) part++;
  wpe_ai_free_lines(lines, n);

  wpe_ai_diff_test_fail_allocs(k);
  n = wpe_ai_diff_segments(a, b, &segs);
  wpe_ai_diff_test_fail_allocs(0);
  if (n == WPE_AI_DIFF_NO_MEMORY) refused += segs == NULL;
  else if (oom_shape(segs, n) != want_shape) part++;
  else whole++;
  wpe_ai_segs_free(segs, n);

  wpe_ai_diff_test_fail_allocs(k);
  d = wpe_ai_diff(a, b);
  wpe_ai_diff_test_fail_allocs(0);
  if (d && want_text && strcmp(d, want_text) != 0) part++;
  free(d);
  if (n != WPE_AI_DIFF_NO_MEMORY && d) break;     /* past every allocation: all three whole */
 }
 check(part == 0, "short of memory: no split, segment list or diff is answered with lines missing");
 check(refused > 0 && whole > 0, "short of memory: the failure is answered, and the run past it is whole");
 free(want_text);
}

int main(void)
{
 char *d;

 test_a_diff_short_of_memory_is_none_never_part();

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

  r = wpe_ai_text_replace("a b c\n", "b", "BB", 0, 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && times == 1 && out && !strcmp(out, "a BB c\n"),
        "replace: one place, replaced");
  free(out); out = NULL;
  r = wpe_ai_text_replace("a b c\n", "zz", "Q", 0, 0, &times, &out);
  check(r == WPE_AI_REPLACE_ABSENT && times == 0 && out == NULL, "replace: absent text is ABSENT, no output");
  r = wpe_ai_text_replace("x x\n", "x", "y", 0, 0, &times, &out);
  check(r == WPE_AI_REPLACE_MANY && times == 2 && out == NULL,
        "replace: twice without all is MANY, counted, no output");
  r = wpe_ai_text_replace("x x\n", "x", "y", 1, 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && times == 2 && out && !strcmp(out, "y y\n"), "replace: twice with all, both");
  free(out); out = NULL;
  r = wpe_ai_text_replace("aaaa", "aa", "b", 1, 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && times == 2 && out && !strcmp(out, "bb"),
        "replace: places do not overlap, left to right");
  free(out); out = NULL;
  r = wpe_ai_text_replace("a\n", "a", "aa", 1, 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && out && !strcmp(out, "aa\n"),
        "replace: a new text holding the old one is not replaced again");
  free(out); out = NULL;
  r = wpe_ai_text_replace("", "", "new\n", 0, 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && out && !strcmp(out, "new\n"), "replace: empty old on an empty file creates");
  free(out); out = NULL;
  r = wpe_ai_text_replace("text\n", "", "new\n", 0, 0, &times, &out);
  check(r == WPE_AI_REPLACE_NOTHING && out == NULL, "replace: empty old on a file with text replaces nothing");
  r = wpe_ai_text_replace("cost\n", "cost", "$&$$", 0, 0, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && out && !strcmp(out, "$&$$\n"), "replace: the new text is literal");
  free(out); out = NULL;
  /* a replacement that changes more bytes than the caller allows is refused before its text is made */
  r = wpe_ai_text_replace("aaaa", "a", "bb", 1, 11, &times, &out);
  check(r == WPE_AI_REPLACE_TOO_BIG && times == 4 && out == NULL,
        "replace: four places of 1+2 bytes are 12 changed bytes, over a limit of 11");
  r = wpe_ai_text_replace("aaaa", "a", "bb", 1, 12, &times, &out);
  check(r == WPE_AI_REPLACE_DONE && out && !strcmp(out, "bbbbbbbb"), "replace: 12 changed bytes fit a limit of 12");
  free(out); out = NULL;
  r = wpe_ai_text_replace("abc", "b", "XYZ", 0, 3, &times, &out);
  check(r == WPE_AI_REPLACE_TOO_BIG && out == NULL, "replace: one place whose two texts are over the limit");
 }

 /* the size of a replacement is checked at every step, so a wrapped size never reaches malloc */
 {
  size_t size = 0;
  check(wpe_ai_replace_size(10, 1, 2, 3, &size) && size == 10 - 3 + 6 + 1, "replace size: plain case");
  check(wpe_ai_replace_size(0, 0, 5, 0, &size) && size == 1, "replace size: nothing replaced is one end mark");
  /* the 32-bit case: 1 MiB file, one-letter old text everywhere, 4096-byte new text */
  check(!wpe_ai_replace_size(SIZE_MAX / 2048, 1, 4096, SIZE_MAX / 2048, &size), "replace size: times * nlen overflows");
  check(wpe_ai_replace_size(SIZE_MAX / 4096, 1, 4096, SIZE_MAX / 4096, &size) && size == SIZE_MAX / 4096 * 4096 + 1,
        "replace size: the largest that still fits is sized");
  check(!wpe_ai_replace_size((size_t)1 << (sizeof(size_t) * 8 - 12), 1, 4096,
                             (size_t)1 << (sizeof(size_t) * 8 - 12), &size), "replace size: product wraps to zero");
  check(!wpe_ai_replace_size(SIZE_MAX, 1, 1, SIZE_MAX, &size), "replace size: SIZE_MAX places do not fit");
  check(!wpe_ai_replace_size(SIZE_MAX - 1, 0, 1, 1, &size), "replace size: the end mark does not fit");
  check(!wpe_ai_replace_size(4, 3, 1, 2, &size), "replace size: more places than the text holds");
  check(wpe_ai_replace_size(SIZE_MAX - 1, 0, 0, 0, &size) && size == SIZE_MAX, "replace size: exactly SIZE_MAX fits");
 }

#ifndef WPE_BUILT_WITH_ASAN
/* The limit that makes an allocation fail: the address space where the
   system has one, else the data size, which OpenBSD (no RLIMIT_AS) applies
   to malloc's anonymous mappings too. */
#ifdef RLIMIT_AS
#define TEST_MEMORY_LIMIT RLIMIT_AS
#else
#define TEST_MEMORY_LIMIT RLIMIT_DATA
#endif
 /* a result that cannot be allocated is reported, not written */
 {
  struct rlimit old, lim;
  size_t n = (size_t)1 << 20, times = 0;
  char *text = malloc(n + 1), *out = NULL, *big = malloc(4097);
  enum wpe_ai_replace r = WPE_AI_REPLACE_DONE;
  memset(text, 'a', n); text[n] = '\0';
  memset(big, 'b', 4096); big[4096] = '\0';
  if (sizeof(size_t) > 4 && getrlimit(TEST_MEMORY_LIMIT, &old) == 0) {
   lim = old;
   lim.rlim_cur = (rlim_t)1 << 30;
   if (setrlimit(TEST_MEMORY_LIMIT, &lim) == 0) {
    r = wpe_ai_text_replace(text, "a", big, 1, 0, &times, &out);
    setrlimit(TEST_MEMORY_LIMIT, &old);
   }
  }
  check(sizeof(size_t) <= 4 || (r == WPE_AI_REPLACE_NO_MEMORY && out == NULL && times == n),
        "replace: a result too big to allocate is NO_MEMORY, counted, no output");
  free(out); free(text); free(big);
 }
#endif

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
