/* test_ai_toolread.c -- how a file is cut into the lines the model asked for.
 *
 * A 500-line text gives 200 numbered lines and a note naming the next range;
 * "path:201-260" gives exactly lines 201 to 260; a name with a colon in it is
 * a name; a text that is only the start of a longer file says "at least"; a
 * few very long lines stay inside the byte bound.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linebuf.h"
#include "../we_ai_toolread.h"

static int fail;

static void check(int cond, const char *what)
{
 if (cond) return;
 printf("FAIL: %s\n", what);
 fail++;
}

/** make_text - @n lines "line <k>" each ending in a newline. */
static char *make_text(int n, size_t *len)
{
 char *t = malloc((size_t)n * 16 + 1);
 size_t used = 0;
 int i;
 for (i = 1; i <= n; i++)
  used += (size_t)sprintf(t + used, "line %d\n", i);
 *len = used;
 return t;
}

static void test_split(void)
{
 char path[64];
 WpeToolRange r;
 check(wpe_toolread_split("a.c:201-260", path, sizeof path, &r) == 0 && !strcmp(path, "a.c")
       && r.given && r.from == 201 && r.to == 260, "path:from-to");
 check(wpe_toolread_split("a.c:7", path, sizeof path, &r) == 0 && !strcmp(path, "a.c")
       && r.given && r.from == 7 && r.to == 7, "path:line");
 check(wpe_toolread_split("a:b.c", path, sizeof path, &r) == 0 && !strcmp(path, "a:b.c")
       && !r.given, "a colon inside a name is a name");
 check(wpe_toolread_split("a.c:9-3", path, sizeof path, &r) == 0 && !strcmp(path, "a.c:9-3")
       && !r.given, "a backwards range is not a range");
 check(wpe_toolread_split("a.c:0-3", path, sizeof path, &r) == 0 && !r.given, "line 0 is not a line");
 check(wpe_toolread_split("a.c", path, sizeof path, &r) == 0 && !r.given && r.from == 1, "no range");
 check(wpe_toolread_split("a.c:1-2", path, 3, &r) == -1, "a path that does not fit");
}

static void test_default_window(void)
{
 size_t len;
 char *t = make_text(500, &len);
 WpeToolRange r = { 0, 1, 0 };
 char *out = wpe_toolread_format(t, len, 1, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && strstr(out, "\n200\tline 200\n") != NULL, "line 200 is the last of the window");
 check(out && strstr(out, "201\t") == NULL, "no line 201");
 check(out && strstr(out, "1\tline 1\n") == out, "numbered from 1");
 check(out && strstr(out, "(file has 500 lines; read_file f:201-400 for more)") != NULL, "the note names the next range");
 free(out);
 free(t);
}

static void test_range(void)
{
 size_t len;
 char *t = make_text(500, &len);
 WpeToolRange r = { 1, 201, 260 };
 char *out = wpe_toolread_format(t, len, 1, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && strncmp(out, "201\tline 201\n", 13) == 0, "starts at 201");
 check(out && strstr(out, "260\tline 260\n") != NULL, "has 260");
 check(out && strstr(out, "261\t") == NULL, "stops at 260");
 free(out);
 r.from = 491;
 r.to = 900;
 out = wpe_toolread_format(t, len, 1, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && strstr(out, "500\tline 500") != NULL && strstr(out, "for more") == NULL,
       "a range past the end ends at the last line with no note");
 free(out);
 r.from = 600;
 r.to = 700;
 out = wpe_toolread_format(t, len, 1, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && strstr(out, "(file has 500 lines; there is nothing from line 600)") != NULL, "range after the end");
 free(out);
 free(t);
}

static void test_open_and_long(void)
{
 size_t len;
 char *t = make_text(10, &len);
 WpeToolRange r = { 0, 1, 0 };
 char *out = wpe_toolread_format(t, len, 0, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && strstr(out, "(file has at least 10 lines; read_file f:11-210 for more)") != NULL,
       "a text cut by the scan bound says at least");
 free(out);
 free(t);
 {
  char *big = malloc(100000);
  memset(big, 'x', 99999);
  big[99999] = '\0';
  out = wpe_toolread_format(big, 99999, 1, &r, WPE_AI_READ_LINES, 1000, "read_file f");
  check(out && strlen(out) < 1100 && strstr(out, "...(line cut)") != NULL, "one long line is cut inside the bound");
  free(out);
  free(big);
 }
}

/** count_of - How many times @what occurs in @s. */
static int count_of(const char *s, const char *what)
{
 int n = 0;
 const char *p = s;
 while ((p = strstr(p, what)) != NULL) {
  n++;
  p += strlen(what);
 }
 return n;
}

/** test_one_long_line_is_read_to_its_end - every byte of a one-line file is reachable by ranges. */
static void test_one_long_line_is_read_to_its_end(void)
{
 size_t len = 40000, got = 0, i;
 char *t = malloc(len + 1);
 WpeToolRange r = { 0, 1, 0 };
 char *out;
 int rounds = 0;
 for (i = 0; i < len; i++) t[i] = (char)('a' + i % 26);
 t[len] = '\0';
 while (rounds < 20) {
  const char *p, *nl;
  out = wpe_toolread_format(t, len, 1, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
  rounds++;
  p = strchr(out, '\t');
  while (p) {
   const char *row = p + 1;
   const char *cut = strstr(row, "...(line cut)\n");
   nl = strchr(row, '\n');
   if (cut && cut == nl - 13) got += (size_t)(cut - row);
   else if (nl) got += (size_t)(nl - row);
   else got += strlen(row);
   p = nl ? strchr(nl, '\t') : NULL;
  }
  if (strstr(out, "for more") == NULL) { free(out); break; }
  r.given = 1;
  r.from = r.from + 1;
  r.to = 0;
  free(out);
 }
 check(got == len, "a 40000-byte single line is given whole across its rows");
 check(rounds >= 2, "a 40000-byte single line needs more than one read");
 out = wpe_toolread_format(t, len, 1, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && count_of(out, "...(line cut)") == 0, "the last row is not marked cut");
 free(out);
 r.given = 0;
 r.from = 1;
 out = wpe_toolread_format(t, len, 1, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && count_of(out, "...(line cut)") == 1 && strstr(out, "read_file f:2-") != NULL,
       "the first row is cut and the note names the next row");
 free(out);
 free(t);
}

/** test_range_past_the_end_of_an_open_text - a text cut by the scan bound is never said to be empty. */
static void test_range_past_the_end_of_an_open_text(void)
{
 size_t len;
 char *t = make_text(10, &len);
 WpeToolRange r = { 1, 50, 60 };
 char *out = wpe_toolread_format(t, len, 0, &r, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, "read_file f");
 check(out && strstr(out, "nothing from line") != NULL && strstr(out, "at least 10 lines") != NULL
       && strstr(out, "(file has 10 lines;") == NULL, "an incomplete text says at least, not that the file ends");
 free(out);
 free(t);
}

int main(void)
{
 test_split();
 test_default_window();
 test_range();
 test_open_and_long();
 test_one_long_line_is_read_to_its_end();
 test_range_past_the_end_of_an_open_text();
 if (fail) return 1;
 printf("ok\n");
 return 0;
}
