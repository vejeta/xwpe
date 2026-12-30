/* Unit test: the rows of the question box (we_ai_box.c).  No screen, no keyboard.
 *
 * @scenario SC-ai-contain-d185-box
 * @scenario SC-ai-contain-d185-box-c
 * What it pins: a long line is wrapped and never cut, a wide character is not split at the edge, a
 * control byte and an invalid byte are made visible, a source line is shown only when every one of its
 * rows has been painted (on one page or on two), a new layout keeps a shown line and forgets the rows of
 * a line that was only partly painted, and the gate counts one section or all of them. */
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linebuf.h"
#include "../we_ai_box.h"
#include "../we_fit.h"

static int fail;

static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

static void put(WpeBoxRows *b, int sec, const char *text)
{
 (void)wpe_box_line(b, sec, text, strlen(text), 0);
}

/* The rows of one source line, joined by '|' without their padding. */
static void rows_text(const WpeBoxRows *b, int first, int n, char *out, size_t cap)
{
 int i;

 out[0] = '\0';
 for (i = first; i < first + n; i++) {
  const char *r = wpe_box_row(b, i, NULL);
  size_t len = r ? strlen(r) : 0;

  while (len > 0 && r[len - 1] == ' ') len--;
  if (strlen(out) + len + 2 >= cap) return;
  if (i > first) strcat(out, "|");
  strncat(out, r, len);
 }
}

static void test_wrap_widths(void)
{
 int widths[3] = { 10, 17, 40 }, k;
 const char *line = "0123456789abcdefghijklmnopqrstuvwxyz0123456789";
 size_t total = strlen(line);

 for (k = 0; k < 3; k++) {
  WpeBoxRows *b = wpe_box_rows_new();
  int sec = wpe_box_section(b, NULL), r, got = 0, ok = 1;
  char msg[96];

  put(b, sec, line);
  wpe_box_wrap(b, widths[k]);
  for (r = 0; r < wpe_box_row_count(b); r++) {
   const char *t = wpe_box_row(b, r, NULL);
   int off = r > 0;

   if ((int)strlen(t) != widths[k]) ok = 0;
   if (r > 0 && t[0] != WPE_BOX_CONT_MARK) ok = 0;
   if (r == 0 && t[0] == WPE_BOX_CONT_MARK) ok = 0;
   {
    size_t len = strlen(t);
    while (len > 0 && t[len - 1] == ' ') len--;
    got += (int)len - off;
   }
  }
  snprintf(msg, sizeof msg, "wrap at %d: every row is the width, marked after the first", widths[k]);
  check(ok, msg);
  snprintf(msg, sizeof msg, "wrap at %d: no byte is lost", widths[k]);
  check(got == (int)total, msg);
  wpe_box_rows_free(b);
 }
}

static void test_wide_character_at_the_edge(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec = wpe_box_section(b, NULL), r, ok = 1;

 put(b, sec, "abcd\xe4\xb8\xad" "efgh");           /* the middle character is two columns wide */
 wpe_box_wrap(b, 5);                              /* it cannot start in the fifth column */
 for (r = 0; r < wpe_box_row_count(b); r++) {
  const char *t = wpe_box_row(b, r, NULL);
  const char *p = strstr(t, "\xe4\xb8");

  if (p && strncmp(p, "\xe4\xb8\xad", 3) != 0) ok = 0;
 }
 check(ok, "a wide character is never split");
 check(strncmp(wpe_box_row(b, 0, NULL), "abcd ", 5) == 0, "a wide character that does not fit goes to the next row");
 check(wpe_box_row_count(b) >= 2, "the wide character makes a second row");
 wpe_box_rows_free(b);
}

static void test_control_and_invalid_bytes(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec = wpe_box_section(b, NULL), r, clean = 1;
 const char *src = "a\x1b[2Jb\tc\x7f\xff\xc3(d\xc2\x85" "e\r";
 char all[512];

 put(b, sec, src);
 wpe_box_wrap(b, 80);
 rows_text(b, 0, wpe_box_row_count(b), all, sizeof all);
 for (r = 0; r < (int)strlen(all); r++)
  if ((unsigned char)all[r] < ' ' || all[r] == 0x7f) clean = 0;
 check(clean, "no control byte reaches the rows");
 check(strstr(all, "^[[2J") != NULL, "Esc is shown as ^[");
 check(strstr(all, "^?") != NULL, "DEL is shown as ^?");
 check(strstr(all, "\\xff") != NULL, "an invalid byte is shown as \\xNN");
 check(strstr(all, "\\xc3(") != NULL, "a cut sequence shows its lead byte and keeps the next character");
 check(strstr(all, "\\xc2\\x85") != NULL, "a C1 control is shown, not sent");
 check(strstr(all, "^M") != NULL, "a carriage return is shown as ^M");
 check(strstr(all, "b c") != NULL, "a tab at column seven is one space, to the stop of eight");
 wpe_box_rows_free(b);
 b = wpe_box_rows_new();
 sec = wpe_box_section(b, NULL);
 put(b, sec, "ab\tc");
 wpe_box_wrap(b, 20);
 rows_text(b, 0, 1, all, sizeof all);
 check(strcmp(all, "ab      c") == 0, "a tab at column two goes to the stop of eight");
 wpe_box_rows_free(b);
}

/* The box and the fit owner write a control, a stray byte, a C1 control and a
   character that reorders text the same way: they ask one classifier. */
static void test_box_and_fit_escape_alike(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec = wpe_box_section(b, NULL);
 const char *src = "a\x1b" "b\xe9" "c\xc2\x9b" "d\x7f" "e\xe2\x80\xae" "f\xef\xbb\xbf" "g\xc3\xb1";
 char fitted[512], shown[512];

 put(b, sec, src);
 wpe_box_wrap(b, 120);
 rows_text(b, 0, wpe_box_row_count(b), shown, sizeof shown);
 (void)wpe_fit_start(fitted, sizeof fitted, src, 200);
 check(strcmp(shown, fitted) == 0, "box_and_fit_escape_alike: the box row is the fit's text");
 check(strstr(shown, "^[b\\xe9c\\xc2\\x9bd^?e\\u202ef\\ufeffg\xc3\xb1") != NULL,
       "box_and_fit_escape_alike: the escapes are the documented ones, an accented letter stays");
 wpe_box_rows_free(b);
}

/* The joiners an emoji sequence and a Persian word need are shown as they
   are, so both read right; a bidi override is still written out. */
static void test_box_keeps_joiners_raw(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec = wpe_box_section(b, NULL);
 const char *family = "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7";
 const char *persian = "\xd9\x85\xdb\x8c\xe2\x80\x8c\xd8\xae\xd9\x88\xd8\xa7\xd9\x87\xd9\x85";
 char src[256], shown[512];

 snprintf(src, sizeof src, "%s %s \xe2\x80\xae" "x", family, persian);
 put(b, sec, src);
 wpe_box_wrap(b, 120);
 rows_text(b, 0, wpe_box_row_count(b), shown, sizeof shown);
 check(strstr(shown, family) != NULL, "box_keeps_joiners_raw: the emoji ZWJ sequence is shown raw");
 check(strstr(shown, persian) != NULL, "box_keeps_joiners_raw: the Persian ZWNJ word is shown raw");
 check(strstr(shown, "\\u202ex") != NULL, "box_keeps_joiners_raw: a right-to-left override is written out");
 check(strstr(shown, "\\u200") == NULL, "box_keeps_joiners_raw: no joiner is written out");
 wpe_box_rows_free(b);
}

static void test_shown_over_two_pages(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec = wpe_box_section(b, NULL);

 put(b, sec, "0123456789012345678901234");        /* three rows at width 10 */
 put(b, sec, "short");
 wpe_box_wrap(b, 10);
 check(wpe_box_row_count(b) == 4 && wpe_box_unshown(b, WPE_BOX_ALL) == 2, "two source lines, none shown");
 wpe_box_painted(b, 0, 2);
 check(wpe_box_unshown(b, WPE_BOX_ALL) == 2, "two of three rows of a line do not show it");
 wpe_box_painted(b, 2, 2);
 check(wpe_box_unshown(b, WPE_BOX_ALL) == 0, "the rest on a second page shows both lines");
 wpe_box_rows_free(b);
}

static void test_rewrap_keeps_shown_and_forgets_partial(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec = wpe_box_section(b, NULL);

 put(b, sec, "short");
 put(b, sec, "0123456789012345678901234");
 wpe_box_wrap(b, 10);
 wpe_box_painted(b, 0, 2);                         /* the first line whole, two rows of three of the second */
 check(wpe_box_unshown(b, WPE_BOX_ALL) == 1, "one line shown, one partly painted");
 wpe_box_wrap(b, 7);
 check(wpe_box_unshown(b, WPE_BOX_ALL) == 1, "a new layout keeps the shown line");
 wpe_box_painted(b, 0, wpe_box_row_count(b) - 1);
 check(wpe_box_unshown(b, WPE_BOX_ALL) == 1, "the partly painted line starts again: its last row is new");
 wpe_box_painted(b, wpe_box_row_count(b) - 1, 1);
 check(wpe_box_unshown(b, WPE_BOX_ALL) == 0, "and is shown when all its rows were painted");
 wpe_box_rows_free(b);
}

static void test_sections(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int s0 = wpe_box_section(b, "summary"), s1;

 put(b, s0, "M t.c  +1 -1");
 s1 = wpe_box_section(b, "t.c");
 put(b, s1, "+new");
 put(b, s1, "-old");
 wpe_box_wrap(b, 20);
 check(wpe_box_section_first_row(b, s0) == 0 && wpe_box_section_rows(b, s0) == 2, "a heading is a line of its section");
 check(wpe_box_section_first_row(b, s1) == 2 && wpe_box_section_rows(b, s1) == 3, "the next section starts after it");
 check(wpe_box_unshown(b, s0) == 2 && wpe_box_unshown(b, s1) == 3 && wpe_box_unshown(b, WPE_BOX_ALL) == 5,
       "the gate counts one section or all");
 wpe_box_painted(b, 0, 2);
 check(wpe_box_unshown(b, s0) == 0 && wpe_box_unshown(b, s1) == 3, "painting one section opens only its gate");
 check(wpe_box_line(b, s0, "late", 4, 0) != 0, "a line can be added only to the newest section");
 wpe_box_rows_free(b);
}

static void test_empty_line_and_natural_width(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec = wpe_box_section(b, NULL);

 put(b, sec, "");
 put(b, sec, "twelve chars");
 wpe_box_wrap(b, 30);
 check(wpe_box_row_count(b) == 2, "an empty line is one row");
 check(wpe_box_natural_width(b) == 12, "the natural width is the widest line");
 check(wpe_box_row(b, 5, NULL) == NULL, "a row past the end is NULL");
 wpe_box_rows_free(b);
}

/* The rows a section is measured to have are the rows the layout gives it, for any text and width, and the
   measure goes over the lines of that section alone, so measuring item after item is not a square. */
#define TEN "0123456789"
static void test_measure_equals_layout_and_costs_its_section_only(void)
{
 static const char *const texts[] = {
  "", "short", "twelve chars", "a line that is longer than the narrowest box can hold in one row",
  "caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e wide and accented text going over several rows of a box",
  "tab\there and \x01 control and \xff invalid bytes", "e\xcc\x81\xcc\x82 marks after a letter",
  TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN
  " a line wider than every width tried"};
 const int n_texts = (int)(sizeof texts / sizeof *texts), n_widths = 200;
 int w, t, same = 1, items = 400;
 long before;
 WpeBoxRows *b;

 for (w = 0; w < n_widths; w++) {   /* the widths 1 to 200; the layout takes none below its minimum */
  b = wpe_box_rows_new();
  for (t = 0; t < n_texts; t++) {
   int sec = wpe_box_section(b, t % 2 ? "heading" : NULL);
   int again;

   for (again = 0; again <= t; again++) put(b, sec, texts[(t + again) % n_texts]);
  }
  for (t = 0; t < n_texts; t++) {
   int measured = wpe_box_section_rows_at(b, t, w + 1);
   wpe_box_wrap(b, w + 1);
   if (measured != wpe_box_section_rows(b, t)) same = 0;
  }
  wpe_box_rows_free(b);
 }
 check(same, "the rows a section is measured to have are the rows the layout gives it");

 b = wpe_box_rows_new();
 for (t = 0; t < items; t++) {
  int sec = wpe_box_section(b, "item");
  int line;

  before = wpe_box_lines_laid();
  for (line = 0; line < 20; line++) {
   put(b, sec, "+a diff line of an item that is long enough to take two rows of a narrow box");
   (void)wpe_box_section_rows_at(b, sec, 37);
  }
  if (wpe_box_lines_laid() - before != 20L * 21 / 2 + 20L) {   /* lines 1..20 of this section, plus its heading each time */
   check(0, "measuring an item goes over the lines of that item alone");
   wpe_box_rows_free(b);
   return;
  }
 }
 check(1, "measuring an item goes over the lines of that item alone, however many items came before");
 wpe_box_rows_free(b);
}

/* A question written in sentences: a row ends before a word that does not fit, a word wider than a row is cut,
   and what the box measures is what it lays. */
static void test_prose_breaks_between_words(void)
{
 WpeBoxRows *b = wpe_box_rows_new();
 int sec, width, same = 1;
 char got[200], want[200];

 wpe_box_prose(b);
 sec = wpe_box_section(b, NULL);
 put(b, sec, "alpha beta gamma");
 wpe_box_wrap(b, 9);
 rows_text(b, 0, wpe_box_row_count(b), got, sizeof got);
 snprintf(want, sizeof want, "alpha|%cbeta|%cgamma", WPE_BOX_CONT_MARK, WPE_BOX_CONT_MARK);
 check(strcmp(got, want) == 0, "prose: a word that does not fit starts the next row whole");
 wpe_box_rows_free(b);

 b = wpe_box_rows_new();
 wpe_box_prose(b);
 sec = wpe_box_section(b, NULL);
 put(b, sec, "to abcdefghijklmnop");
 wpe_box_wrap(b, 9);
 rows_text(b, 0, wpe_box_row_count(b), got, sizeof got);
 snprintf(want, sizeof want, "to abcdef|%cghijklmn|%cop", WPE_BOX_CONT_MARK, WPE_BOX_CONT_MARK);
 check(strcmp(got, want) == 0, "prose: a word wider than a row is cut");
 for (width = 5; width <= 24; width++) {
  int measured = wpe_box_section_rows_at(b, sec, width);

  wpe_box_wrap(b, width);
  if (measured != wpe_box_section_rows(b, sec)) same = 0;
 }
 check(same, "prose: the rows measured are the rows laid, at every width");
 wpe_box_rows_free(b);
}

int main(void)
{
 if (!setlocale(LC_ALL, "C.UTF-8")) setlocale(LC_ALL, "en_US.UTF-8");
 test_wrap_widths();
 test_wide_character_at_the_edge();
 test_control_and_invalid_bytes();
 test_box_and_fit_escape_alike();
 test_box_keeps_joiners_raw();
 test_shown_over_two_pages();
 test_rewrap_keeps_shown_and_forgets_partial();
 test_sections();
 test_empty_line_and_natural_width();
 test_measure_equals_layout_and_costs_its_section_only();
 test_prose_breaks_between_words();
 printf(fail ? "SOME TESTS FAILED\n" : "ALL OK\n");
 return fail;
}
