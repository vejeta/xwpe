/* test_fieldview.c -- unit test for the part of a long text a one-line field shows (we_fieldview.h).
 *
 * What goes wrong if it breaks: a long prompt is typed or pasted slower the longer it gets, since every key
 * asks this; or the field shows the wrong part.  The rows count the characters an answer looks at, so they say the
 * same on a slow machine, and compare each answer with the plain rule, measured from the start of the text.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long looked;
#define WPE_FIELDVIEW_LOOKED() (looked++)
#include "../we_fieldview.h"
#include "linebuf.h"

#define WIDTH 40
#define LONG_TEXT 32768

static int fails;

static void chk(const char *row, long got, long want)
{
 if (got == want) return;
 fails++;
 printf("FAIL: %s: %ld and not %ld\n", row, got, want);
}

static void chk_at_most(const char *row, long got, long most)
{
 if (got <= most) return;
 fails++;
 printf("FAIL: %s: %ld, more than %ld\n", row, got, most);
}

/** The cells of [@from, @to), from its start, a character at a time. */
static int cells(const unsigned char *t, int l, int from, int to)
{
 int w = 0;
 while (from < to) {
  int next = e_utf8_place_end(t, from, l);
  w += wpe_fieldview_cells(t, from, next);
  from = next;
 }
 return w;
}

/** The plain rule: go back while everything from there to @at still fits. */
static int start_by_the_rule(const unsigned char *t, int l, int at, int width)
{
 int from = at;
 while (from > 0) {
  int prev = e_utf8_place_before(t, from, l);
  if (cells(t, l, prev, at) > width - WPE_FIELD_EDGES_AND_CARET) break;
  from = prev;
 }
 return from;
}

/* @scenario SC-dialog-field-long-U01: every letter typed looks at no more characters than a few fields hold, at any length and at any place. */
static void test_the_cost_of_a_key_does_not_grow_with_the_text(void)
{
 unsigned char *t = malloc(LONG_TEXT + 1);
 int l, from = 0;
 long most = 0;
 if (!t) { fails++; puts("FAIL: no memory"); return; }
 memset(t, 'a', LONG_TEXT);
 t[LONG_TEXT] = '\0';
 for (l = 1; l <= LONG_TEXT; l++) {
  looked = 0;
  t[l] = '\0';
  from = wpe_fieldview_first_shown(t, l, from, l, WIDTH);
  (void)wpe_fieldview_goes_on(t, l, from, WIDTH);
  if (looked > most) most = looked;
  t[l] = l < LONG_TEXT ? 'a' : '\0';
 }
 chk_at_most("characters looked at for one key at the end", most, 3 * WIDTH);
 looked = 0;
 from = wpe_fieldview_first_shown(t, LONG_TEXT, 0, LONG_TEXT / 2, WIDTH);
 chk("the text goes on behind the edge", wpe_fieldview_goes_on(t, LONG_TEXT, from, WIDTH), 1);
 chk_at_most("characters looked at for one key in the middle", looked, 3 * WIDTH);
 free(t);
}

/* Wide letters, letters with marks, control bytes and emoji: the answer is the plain rule's, at every place. */
static void test_the_answers_are_those_of_the_plain_rule(void)
{
 static const char *const part[] = { "a", "\xc3\xa9", "\xe6\xbc\xa2", "e\xcc\x81", "\x01", "\xf0\x9f\x98\x80", " ", "\xf0\x9f\x87\xaa\xf0\x9f\x87\xb8" };
 char text[2048] = "";
 const unsigned char *t = (const unsigned char *)text;
 int i, l, at, width;
 for (i = 0; i < 160; i++) strcat(text, part[(i * 7 + i / 5) % 8]);
 l = (int)strlen(text);
 for (width = 4; width <= WIDTH; width += 9)
  for (at = 0; at <= l; at = at < l ? e_utf8_place_end(t, at, l) : l + 1) {
   chk("the first byte before a place", wpe_fieldview_start_before(t, l, at, width), start_by_the_rule(t, l, at, width));
   chk("behind the edge", wpe_fieldview_goes_on(t, l, at, width), cells(t, l, at, l) > width - WPE_FIELD_EDGES);
  }
}

static void test_a_text_that_fits_is_shown_from_its_start(void)
{
 const unsigned char *t = (const unsigned char *)"short";
 chk("at its end", wpe_fieldview_first_shown(t, 5, 0, 5, WIDTH), 0);
 chk("after it was scrolled and cut", wpe_fieldview_first_shown(t, 5, 5, 5, WIDTH), 0);
 chk("nothing behind the edge", wpe_fieldview_goes_on(t, 5, 0, WIDTH), 0);
 chk("an empty text", wpe_fieldview_first_shown((const unsigned char *)"", 0, 0, 0, WIDTH), 0);
}

int main(void)
{
 test_the_cost_of_a_key_does_not_grow_with_the_text();
 test_the_answers_are_those_of_the_plain_rule();
 test_a_text_that_fits_is_shown_from_its_start();
 if (fails) return 1;
 puts("test_fieldview: ok");
 return 0;
}
