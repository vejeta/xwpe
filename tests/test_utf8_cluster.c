/* test_utf8_cluster.c -- unit test for the rule that says what one character
 * of a row is (we_utf8.h: the cluster functions).  Always runs; run it under
 * ASan+UBSan too.
 *
 * What the user gets behind each group:
 *  - a letter and the accents typed after it are one character: one cell,
 *    one step of the cursor, taken whole (a letter and one mark, a wide
 *    letter and a mark, a letter with more marks than are drawn);
 *  - an accent with no letter before it is a character of its own on a
 *    blank, so it is seen, reached and deleted;
 *  - going right, going left and asking where a column falls always name the
 *    same places, on any row, however broken its bytes are;
 *  - a zero-width space, or any invisible character that joins nothing (a
 *    format control, a Hangul filler), does not join the letter before it,
 *    so it keeps its cell, while a joiner and a variation selector do join;
 *  - a screen that knows no accents (the C locale) gives every code point
 *    its own cell;
 *  - a number that is no character never gets columns or bytes.
 *
 * The locale is C.UTF-8 unless a row says otherwise: the width of a mark is
 * the locale's own answer, as the terminal's is.
 */
#include <stdio.h>
#include "linebuf.h"
#include <locale.h>
#include <string.h>

#include "../we_utf8.h"

#define UTF8_LOCALE "C.UTF-8"
#define MAX_ROW 64
#define MAX_PLACES 64
#define MARK_ACUTE 0x301
#define MARK_DOT_BELOW 0x323
#define CP_CJK 0x4E2D
#define CP_PAST_UNICODE 0x110000
#define CP_SURROGATE 0xD800
#define CP_LAST 0x10FFFF
/* How many marks the rows of a full unit put after a letter: more than the
   grid draws and more than one unit's text could hold if all were copied. */
#define MARKS_PAST_THE_UNIT (2 * E_CLUSTER_MAX_MARKS + 3)
#define CP_HEART 0x2764
#define CP_DEVA_KA 0x915
#define CP_ZWSP 0x200B
#define CP_WORD_JOINER 0x2060
#define CP_ZWJ 0x200D
#define CP_ZWNJ 0x200C

static int fails;

static void chk_int(const char *what, long got, long want)
{
  if (got != want)
  {
    printf("FAIL: %s: got %ld want %ld\n", what, got, want);
    fails++;
  }
}

/* The cluster at the start of @bytes (@n of them), by the owner. */
static int cluster_of(const char *bytes, int n, EUtf8Cluster *c)
{
  return e_utf8_cluster_at((const unsigned char *)bytes, n, c);
}

/** A letter and one accent are one cluster: three bytes, one column. */
static void test_a_letter_and_one_mark(void)
{
  static const char row[] = "e\xCC\x81x";
  EUtf8Cluster c;

  chk_int("cluster of a letter and one mark: bytes", cluster_of(row, 4, &c), 3);
  chk_int("cluster of a letter and one mark: cols", c.cols, 1);
  chk_int("cluster of a letter and one mark: base", c.base, 'e');
  chk_int("cluster of a letter and one mark: marks", c.nmarks, 1);
  chk_int("cluster of a letter and one mark: the mark", c.marks[0], MARK_ACUTE);
  chk_int("the letter after it is a cluster", cluster_of(row + 3, 1, &c), 1);
  chk_int("the letter after it has no mark", c.nmarks, 0);
}

/** A wide letter keeps its two columns whatever follows it. */
static void test_a_wide_letter_and_a_mark(void)
{
  static const char row[] = "\xE4\xB8\xAD\xCC\x81";
  EUtf8Cluster c;

  chk_int("cluster of a wide letter and a mark: bytes", cluster_of(row, 5, &c), 5);
  chk_int("cluster of a wide letter and a mark: cols", c.cols, 2);
  chk_int("cluster of a wide letter and a mark: base", c.base, CP_CJK);
  chk_int("cluster of a wide letter and a mark: marks", c.nmarks, 1);
}

/** Marks with no letter are one cluster on a blank, never 0 columns. */
static void test_marks_alone(void)
{
  static const char row[] = "\xCC\x81\xCC\x81x";
  EUtf8Cluster c;

  chk_int("marks alone are one cluster: bytes", cluster_of(row, 5, &c), 4);
  chk_int("marks alone are one cluster: cols", c.cols, 1);
  chk_int("marks alone are one cluster: drawn on a blank", c.base, ' ');
  chk_int("marks alone are one cluster: marks", c.nmarks, 2);
}

/** More marks than are drawn stay in the bytes, so none is left behind. */
static void test_marks_past_the_limit(void)
{
  char row[MAX_ROW];
  EUtf8Cluster c;
  int n = 0, k;

  row[n++] = 'a';
  for (k = 0; k < MARKS_PAST_THE_UNIT; k++)
  {
    row[n++] = (char)0xCC;
    row[n++] = (char)0x81;
  }
  chk_int("marks past the limit are kept, not drawn: bytes", cluster_of(row, n, &c), n);
  chk_int("marks past the limit are kept, not drawn: marks", c.nmarks, E_CLUSTER_MAX_MARKS);
  chk_int("marks past the limit are kept, not drawn: cols", c.cols, 1);
}

/* @lead (@lead_bytes of it) then MARKS_PAST_THE_UNIT acute accents in @row.
   Return: the bytes written. */
static int letter_with_many_marks(char *row, const char *lead, int lead_bytes)
{
  int n, k;

  memcpy(row, lead, (size_t)lead_bytes);
  n = lead_bytes;
  for (k = 0; k < MARKS_PAST_THE_UNIT; k++)
  {
    row[n++] = (char)0xCC;
    row[n++] = (char)0x81;
  }
  row[n] = '\0';
  return n;
}

/* The unit of @row read with every byte it has, checked against @want_len
   bytes of drawn text and @want_cells cells. */
static void chk_unit_of_many_marks(const char *what, const char *row, int n,
                                   int want_len, int want_cells)
{
  WpeShownUnit u = wpe_shown_cluster((const unsigned char *)row, n);
  char label[MAX_ROW * 2];

  snprintf(label, sizeof label, "%s: bytes read", what);
  chk_int(label, u.bytes, n);
  snprintf(label, sizeof label, "%s: text within the unit", what);
  chk_int(label, u.len <= (int)sizeof u.text, 1);
  snprintf(label, sizeof label, "%s: the letter and the marks drawn", what);
  chk_int(label, u.len, want_len);
  snprintf(label, sizeof label, "%s: cells", what);
  chk_int(label, u.cells, want_cells);
}

/** A unit of a shown text reads every mark of its letter but holds only the
    ones drawn, so a name with a pile of accents (a file name, a title, a
    message) is measured as one cell and never overruns the unit. */
static void test_a_unit_holds_the_marks_it_draws(void)
{
  char row[MAX_ROW];
  int n;

  n = letter_with_many_marks(row, "e", 1);
  chk_unit_of_many_marks("a letter with many marks", row, n,
                         1 + E_CLUSTER_MAX_MARKS * 2, 1);
  n = letter_with_many_marks(row, "\xE4\xB8\xAD", 3);
  chk_unit_of_many_marks("a wide letter with many marks", row, n,
                         3 + E_CLUSTER_MAX_MARKS * 2, 2);
  n = letter_with_many_marks(row, "", 0);
  chk_unit_of_many_marks("many marks alone", row, n,
                         E_CLUSTER_MAX_MARKS * 2, 1);
}

/* Rows of bytes the walks run over: stray and cut bytes, a tab, a control, a
   reordering character, an invisible one, overlong forms, wide letters and
   marks everywhere. */
static const char *const corpus[] = {
  "e\xCC\x81x",
  "\xCC\x81x",
  "\xCC\x81\xCC\x81",
  "a\xCC\x81\xCC\xA3x",
  "\xE4\xB8\xAD\xCC\x81x\xE4\xB8\xAD",
  "\x80\xCC\x81z",
  "ab\xE2\x82",
  "\xE2\x82\xCC\x81",
  "\t\xCC\x81x",
  "\x01\xCC\x81\xCC\x81x",
  "a\xE2\x80\xAE\xCC\x81z",
  "a\xE2\x80\x8B\xCC\x81z",
  "a\xE2\x81\xA0\xCC\x81z",
  "\xC0\x80\xCC\x81",
  "\xED\xA0\x80\xCC\x81q",
  "\xF4\x90\x80\x80\xCC\x81",
  "a\xCC\x81\xCC\x81\xCC\x81\xCC\x81\xCC\x81\xCC\x81" "b",
  "\xC2\x85\xCC\x81n",
  "\xE2\x9D\xA4\xEF\xB8\x8F\xCC\x81x",
  NULL
};

/* The places a walk by e_utf8_cluster_at visits, into @out; returns how many,
   the last being the row's length. */
static int places_forward(const unsigned char *s, int len, int *out)
{
  EUtf8Cluster c;
  int at = 0, n = 0;

  while (at < len && n < MAX_PLACES - 1)
  {
    out[n++] = at;
    at += e_utf8_cluster_at(s + at, len - at, &c);
  }
  out[n++] = len;
  return n;
}

/* The same places, found from the end by e_utf8_cluster_before. */
static int places_backward(const unsigned char *s, int len, int *out)
{
  int at = len, n = 0, tmp[MAX_PLACES], i;

  tmp[n++] = len;
  while (at > 0 && n < MAX_PLACES)
  {
    at = e_utf8_cluster_before(s, at, len);
    tmp[n++] = at;
  }
  for (i = 0; i < n; i++)
    out[i] = tmp[n - 1 - i];
  return n;
}

static int same_places(const int *a, int na, const int *b, int nb)
{
  int i;

  if (na != nb)
    return 0;
  for (i = 0; i < na; i++)
    if (a[i] != b[i])
      return 0;
  return 1;
}

/* The largest place of @places that is at or before @x. */
static int place_at_or_before(const int *places, int n, int x)
{
  int i, best = 0;

  for (i = 0; i < n; i++)
    if (places[i] <= x)
      best = places[i];
  return best;
}

/** Forward, backward and floor name the same places on every byte of the corpus. */
static void test_floor_before_and_at_agree(void)
{
  int k, x, nf, nb, fwd[MAX_PLACES], bwd[MAX_PLACES], len;
  const unsigned char *s;
  int all_same = 1, all_floors = 1, end_floor = 1;

  for (k = 0; corpus[k] != NULL; k++)
  {
    s = (const unsigned char *)corpus[k];
    len = (int)strlen(corpus[k]);
    nf = places_forward(s, len, fwd);
    nb = places_backward(s, len, bwd);
    if (!same_places(fwd, nf, bwd, nb))
    {
      printf("FAIL: walks differ on corpus row %d\n", k);
      all_same = 0;
    }
    for (x = 0; x < len; x++)
      if (e_utf8_cluster_floor(s, len, x) != place_at_or_before(fwd, nf, x))
      {
        printf("FAIL: floor of byte %d of corpus row %d is %d, a walk says %d\n",
               x, k, e_utf8_cluster_floor(s, len, x), place_at_or_before(fwd, nf, x));
        all_floors = 0;
      }
    if (e_utf8_cluster_floor(s, len, len) != len || e_utf8_cluster_floor(s, len, len + 3) != len)
      end_floor = 0;
  }
  chk_int("floor, before and at agree on every byte: forward and backward walks", all_same, 1);
  chk_int("floor, before and at agree on every byte: floor of every byte", all_floors, 1);
  chk_int("floor, before and at agree on every byte: the end is its own floor", end_floor, 1);
}

/** The next place of a row (Right, Delete) is the place the forward walk
 *  names, and the previous one (Left, Backspace) steps back over exactly it. */
static void test_the_next_place_is_the_one_the_walk_names(void)
{
  int k, i, n, places[MAX_PLACES], len, all_after = 1, all_back = 1;
  const unsigned char *s;

  for (k = 0; corpus[k] != NULL; k++)
  {
    s = (const unsigned char *)corpus[k];
    len = (int)strlen(corpus[k]);
    n = places_forward(s, len, places);
    for (i = 0; i + 1 < n; i++)
    {
      if (e_utf8_cluster_after(s, places[i], len) != places[i + 1])
      {
        printf("FAIL: the place after byte %d of corpus row %d\n", places[i], k);
        all_after = 0;
      }
      if (e_utf8_cluster_before(s, places[i + 1], len) != places[i])
      {
        printf("FAIL: the place before byte %d of corpus row %d\n", places[i + 1], k);
        all_back = 0;
      }
    }
    if (e_utf8_cluster_after(s, len, len) != len)
      all_after = 0;
  }
  chk_int("the next place: after names what the forward walk names", all_after, 1);
  chk_int("the next place: before steps back over the same place", all_back, 1);
}

/* The places of a row, forward by e_utf8_place_end and backward by
 * e_utf8_place_before, must be the same bytes. */
static int places_of(const unsigned char *s, int len, int *fwd, int *bwd, int *nbwd)
{
  int at = 0, n = 0, back = len, m = 0, tmp[MAX_PLACES], i;

  fwd[n++] = 0;
  while (at < len && n < MAX_PLACES)
  {
    at = e_utf8_place_end(s, at, len);
    fwd[n++] = at;
  }
  tmp[m++] = len;
  while (back > 0 && m < MAX_PLACES)
  {
    back = e_utf8_place_before(s, back, len);
    tmp[m++] = back;
  }
  for (i = 0; i < m; i++)
    bwd[i] = tmp[m - 1 - i];
  *nbwd = m;
  return n;
}

static void check_places(const char *what, const char *row, int want)
{
  int fwd[MAX_PLACES], bwd[MAX_PLACES], nb, n, x, floors_ok = 1;
  int len = (int)strlen(row);
  const unsigned char *s = (const unsigned char *)row;

  n = places_of(s, len, fwd, bwd, &nb);
  chk_int(what, n - 1, want);
  if (!same_places(fwd, n, bwd, nb))
  {
    printf("FAIL: %s: the places forward and backward differ\n", what);
    fails++;
  }
  for (x = 0; x < len; x++)
    if (e_utf8_place_floor(s, len, x) != place_at_or_before(fwd, n, x))
      floors_ok = 0;
  chk_int(what, floors_ok, 1);
}

/** An emoji sequence is one place; a broken one is the pieces it is. */
static void test_a_sequence_is_one_place(void)
{
  check_places("man joiner laptop is one place",
               "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x92\xBB", 1);
  check_places("a woman with a tone, a joiner and a laptop is one place",
               "\xF0\x9F\x91\xA9\xF0\x9F\x8F\xBD\xE2\x80\x8D\xF0\x9F\x92\xBB", 1);
  check_places("an accent on a letter of a flag leaves it one place",
               "\xF0\x9F\x87\xAA\xCC\x81\xF0\x9F\x87\xB8", 1);
  check_places("four regional letters with accents are two flags",
               "\xF0\x9F\x87\xAA\xCC\x81\xF0\x9F\x87\xB8\xF0\x9F\x87\xAB\xF0\x9F\x87\xB7\xCC\x81", 2);
  check_places("a family of three is one place",
               "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7", 1);
  check_places("a flag is one place", "\xF0\x9F\x87\xAA\xF0\x9F\x87\xB8", 1);
  check_places("four regional letters are two flags",
               "\xF0\x9F\x87\xAA\xF0\x9F\x87\xB8\xF0\x9F\x87\xAB\xF0\x9F\x87\xB7", 2);
  check_places("three regional letters are a flag and a letter",
               "\xF0\x9F\x87\xAA\xF0\x9F\x87\xB8\xF0\x9F\x87\xAB", 2);
  check_places("a lone regional letter is one place", "a\xF0\x9F\x87\xAAz", 3);
  check_places("a thumb with a skin tone is one place", "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", 1);
  check_places("a flag of a region (tag characters) is one place",
               "\xF0\x9F\x8F\xB4\xF3\xA0\x81\xA7\xF3\xA0\x81\xA2\xF3\xA0\x81\xA5"
               "\xF3\xA0\x81\xAE\xF3\xA0\x81\xA7\xF3\xA0\x81\xBF", 1);
  check_places("a heart with its selector is one place", "\xE2\x9D\xA4\xEF\xB8\x8F", 1);
  check_places("a joiner at the row's end stays with its emoji",
               "x\xF0\x9F\x91\xA8\xE2\x80\x8D", 2);
  check_places("a joiner between a letter and an emoji joins nothing",
               "a\xE2\x80\x8D\xF0\x9F\x92\xBB", 2);
  check_places("an emoji and a plain emoji are two places",
               "\xF0\x9F\x91\xA8\xF0\x9F\x92\xBB", 2);
}

/** A chain of joined emoji longer than a place may hold is cut in the same
 * places forward and backward: the first E_PLACE_MAX_UNITS clusters, then the
 * rest. */
static void test_a_long_chain_of_joined_emoji_is_cut_alike_both_ways(void)
{
 char row[4 + 7 * 60 + 1];
 int units, n, i;

 for (units = 30; units <= 70; units += 5)
 {
  char what[80];

  n = 0;
  memcpy(row + n, "\xF0\x9F\x91\xA8", 4);
  n += 4;
  for (i = 1; i < units; i++)
  {
   memcpy(row + n, "\xE2\x80\x8D\xF0\x9F\x92\xBB", 7);
   n += 7;
   if (n > (int) sizeof row - 8)
    break;
  }
  row[n] = '\0';
  snprintf(what, sizeof what, "a chain of %d joined emoji is cut alike both ways", i);
  check_places(what, row, i <= E_PLACE_MAX_UNITS ? 1 : (i + E_PLACE_MAX_UNITS - 1) / E_PLACE_MAX_UNITS);
 }
}

/** An emoji is two cells however many code points spell it, and all of them
    are there to be drawn. */
static void test_a_sequence_is_two_cells(void)
{
  static const struct { const char *what, *text; int marks, cols; } rows[] = {
    {"a family of four", "\U0001F468\u200d\U0001F469\u200d\U0001F467\u200d\U0001F466", 6, 2},
    {"a family of four with tones",
     "\U0001F468\U0001F3FB\u200d\U0001F469\U0001F3FC\u200d\U0001F467\U0001F3FD\u200d\U0001F466\U0001F3FE", 10, 2},
    {"a thumb with a tone", "\U0001F44D\U0001F3FD", 1, 2},
    {"a narrow hand with a tone", "\u261d\U0001F3FD", 1, 2},
    {"a heart as an emoji", "\u2764\ufe0f", 1, 2},
    {"a heart", "\u2764", 0, 1},
    {"a smile as text", "\U0001F600\ufe0e", 1, 2},
    {"a keycap as an emoji", "1\ufe0f\u20e3", 2, 2},
    {"a keycap", "1\u20e3", 1, 1},
    {"a digit with the selector alone", "1\ufe0f", 1, 1},
    {"a flag", "\U0001F1EA\U0001F1F8", 1, 2},
    {"half a flag", "\U0001F1EA", 0, 1},
    {"the flag of a region", "\U0001F3F4\U000E0067\U000E0062\U000E0065\U000E006E\U000E0067\U000E007F", 6, 2},
  };
  EUtf8Cluster c;
  unsigned i;
  int len;

  for (i = 0; i < sizeof rows / sizeof rows[0]; i++)
  {
    len = (int)strlen(rows[i].text);
    chk_int(rows[i].what, cluster_of(rows[i].text, len, &c), len);
    chk_int(rows[i].what, c.nmarks, rows[i].marks);
    chk_int(rows[i].what, c.cols, rows[i].cols);
    chk_int(rows[i].what, wpe_shown_cluster((const unsigned char *)rows[i].text, len).cells, rows[i].cols);
  }
}

/** A long run of regional letters is flags to its end, both ways. */
static void test_a_long_run_of_flags_is_flags_to_its_end(void)
{
  unsigned char row[4 * 200 + 1];
  int i, len = 4 * 100;

  for (i = 0; i < 100; i++)
  {
    row[4 * i] = 0xF0;
    row[4 * i + 1] = 0x9F;
    row[4 * i + 2] = 0x87;
    row[4 * i + 3] = (unsigned char)(0xA6 + i % 26);
  }
  chk_int("the last place of a long run is a flag",
          len - e_utf8_place_before(row, len, len), 8);
  chk_int("the last place of an odd run is one letter",
          len - 4 - e_utf8_place_before(row, len - 4, len - 4), 4);
  chk_int("a place inside a long run is a flag",
          e_utf8_place_end(row, 4 * 62, len) - 4 * 62, 8);
  chk_int("the first place of them is one flag", e_utf8_place_end(row, 0, len), 8);
}

/** Backspace's reader steps one code point back, inside a cluster. */
static void test_last_scalar_steps_into_a_cluster(void)
{
  static const unsigned char row[] = "a\xCC\x81\xCC\xA3x";

  chk_int("the last code point before the second mark", e_utf8_last_scalar(row, 5, 6), 3);
  chk_int("the last code point before the first mark", e_utf8_last_scalar(row, 3, 6), 1);
  chk_int("the cluster before the second mark starts at its base", e_utf8_cluster_before(row, 5, 6), 0);
}

/** A locale with no width-0 characters has no marks: each code point is a cell. */
static void test_no_mark_in_a_locale_that_knows_none(void)
{
  static const char row[] = "e\xCC\x81x";
  EUtf8Cluster c;
  const char *was = setlocale(LC_CTYPE, NULL);
  char saved[64];

  snprintf(saved, sizeof saved, "%s", was != NULL ? was : "C");
  if (setlocale(LC_CTYPE, "C") == NULL)
  {
    printf("FAIL: the C locale is missing\n");
    fails++;
    return;
  }
  chk_int("no mark in a locale that knows none: the letter alone", cluster_of(row, 4, &c), 1);
  chk_int("no mark in a locale that knows none: the accent is its own cluster",
          cluster_of(row + 1, 3, &c), 2);
  chk_int("no mark in a locale that knows none: it has no marks", c.nmarks, 0);
  chk_int("no mark in a locale that knows none: its base is the code point", c.base, MARK_ACUTE);
  chk_int("no mark in a locale that knows none: one column", c.cols, 1);
  setlocale(LC_CTYPE, saved);
}

/** A zero-width space and a word joiner keep a cell of their own. */
static void test_a_zero_width_space_is_not_a_mark(void)
{
  static const char zwsp[] = "a\xE2\x80\x8B" "b";
  static const char wj[] = "a\xE2\x81\xA0" "b";
  EUtf8Cluster c;

  chk_int("a zero-width space is not a mark: the letter", cluster_of(zwsp, 5, &c), 1);
  chk_int("a zero-width space is not a mark: the space is a cluster", cluster_of(zwsp + 1, 4, &c), 3);
  chk_int("a zero-width space is not a mark: it is drawn as itself", c.base, CP_ZWSP);
  chk_int("a zero-width space is not a mark: with one column", c.cols, 1);
  chk_int("a zero-width space is not a mark: the next letter", cluster_of(zwsp + 4, 1, &c), 1);
  chk_int("a word joiner is not a mark: the letter", cluster_of(wj, 5, &c), 1);
  chk_int("a word joiner is not a mark: the joiner is a cluster", cluster_of(wj + 1, 4, &c), 3);
  chk_int("a word joiner is not a mark: it is drawn as itself", c.base, CP_WORD_JOINER);
  chk_int("a word joiner is not a mark: the next letter", cluster_of(wj + 4, 1, &c), 1);
}

/** A joiner and a variation selector belong to the letter before them. */
static void test_a_joiner_and_a_selector_join(void)
{
  static const char heart[] = "\xE2\x9D\xA4\xEF\xB8\x8F";
  static const char virama[] = "\xE0\xA4\x95\xE0\xA5\x8D";
  static const char zwj[] = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9";
  static const char zwnj[] = "\xD9\x85\xE2\x80\x8C\xDB\x8C";
  EUtf8Cluster c;

  chk_int("a variation selector joins: one cluster", cluster_of(heart, 6, &c), 6);
  chk_int("a variation selector joins: the base", c.base, CP_HEART);
  chk_int("a variation selector joins: its mark", c.nmarks, 1);
  chk_int("a virama joins: one cluster", cluster_of(virama, 6, &c), 6);
  chk_int("a virama joins: the base", c.base, CP_DEVA_KA);
  chk_int("a virama joins: its mark", c.nmarks, 1);
  chk_int("a zero-width joiner joins the emoji before it", cluster_of(zwj, 7, &c), 7);
  chk_int("a zero-width joiner joins the emoji on both sides", cluster_of(zwj, 11, &c), 11);
  chk_int("a zero-width joiner joins: its mark", c.marks[0], CP_ZWJ);
  chk_int("a zero-width non-joiner joins the letter before it", cluster_of(zwnj, 7, &c), 5);
  chk_int("a zero-width non-joiner joins: its mark", c.marks[0], CP_ZWNJ);
}

/* Characters the locale gives no column that join nothing (Unicode's
   grapheme rules call them controls, or letters of their own): the symmetric
   swapping and digit shape controls, the shorthand and musical format
   controls, the language tag, and the Hangul fillers. */
static const int invisible_non_marks[] = {
  0x206A, 0x206F, 0x3164, 0xFFA0, 0x1BCA0, 0x1BCA3, 0x1D173, 0x1D17A, 0xE0001
};

/** Every invisible character that joins nothing keeps a cell of its own. */
static void test_an_invisible_character_is_not_a_mark(void)
{
  unsigned char row[MAX_ROW];
  EUtf8Cluster c;
  size_t k;
  int n, ok = 1;

  for (k = 0; k < sizeof invisible_non_marks / sizeof invisible_non_marks[0]; k++)
  {
    row[0] = 'a';
    n = 1 + e_utf8_encode(invisible_non_marks[k], row + 1);
    row[n++] = 'b';
    if (e_utf8_cluster_at(row, n, &c) != 1)
    {
      printf("FAIL: U+%04X joined the letter before it\n", invisible_non_marks[k]);
      ok = 0;
    }
    if (e_utf8_cluster_at(row + 1, n - 1, &c) != n - 2 || c.nmarks != 0)
    {
      printf("FAIL: U+%04X is not a cluster of its own\n", invisible_non_marks[k]);
      ok = 0;
    }
  }
  chk_int("an invisible character that joins nothing is not a mark", ok, 1);
}

/** A number that is no character has no columns and no bytes. */
static void test_nothing_past_unicode_has_columns(void)
{
  unsigned char out[E_UTF8_MAX_BYTES];

  chk_int("past Unicode has no columns", e_utf8_scalar_cols(CP_PAST_UNICODE), -1);
  chk_int("a negative number has no columns", e_utf8_scalar_cols(-1), -1);
  chk_int("a surrogate has no columns", e_utf8_scalar_cols(CP_SURROGATE), -1);
  chk_int("past Unicode has no bytes", e_utf8_encode(CP_PAST_UNICODE, out), 0);
  chk_int("a negative number has no bytes", e_utf8_encode(-1, out), 0);
  chk_int("the last code point is still four bytes", e_utf8_encode(CP_LAST, out), 4);
  chk_int("a mark has width 0", e_utf8_scalar_cols(MARK_DOT_BELOW), 0);
  chk_int("a wide letter has width 2", e_utf8_scalar_cols(CP_CJK), 2);
}

/* A whole string is valid UTF-8 only when every character in it is. */
static void test_a_whole_string_is_valid_utf8(void)
{
  chk_int("an empty string", e_utf8_string_is_valid(""), 1);
  chk_int("ascii", e_utf8_string_is_valid("/tmp/a b"), 1);
  chk_int("two, three and four byte characters",
          e_utf8_string_is_valid("caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80"), 1);
  chk_int("the last character, U+10FFFF", e_utf8_string_is_valid("\xf4\x8f\xbf\xbf"), 1);
  chk_int("a Latin-1 letter alone", e_utf8_string_is_valid("caf\xe9"), 0);
  chk_int("an overlong form", e_utf8_string_is_valid("a\xc0\x80z"), 0);
  chk_int("a surrogate", e_utf8_string_is_valid("a\xed\xa0\x80z"), 0);
  chk_int("a sequence cut at the end", e_utf8_string_is_valid("a\xe2\x82"), 0);
  chk_int("U+110000", e_utf8_string_is_valid("\xf4\x90\x80\x80"), 0);
  chk_int("a lead above F4", e_utf8_string_is_valid("\xf8\x88\x80\x80\x80"), 0);
}

int main(void)
{
  if (setlocale(LC_ALL, UTF8_LOCALE) == NULL)
  {
    printf("FAIL: the locale %s is missing\n", UTF8_LOCALE);
    return 1;
  }
  test_a_letter_and_one_mark();
  test_a_wide_letter_and_a_mark();
  test_marks_alone();
  test_marks_past_the_limit();
  test_a_unit_holds_the_marks_it_draws();
  test_floor_before_and_at_agree();
  test_the_next_place_is_the_one_the_walk_names();
  test_a_sequence_is_one_place();
  test_a_sequence_is_two_cells();
  test_a_long_run_of_flags_is_flags_to_its_end();
  test_a_long_chain_of_joined_emoji_is_cut_alike_both_ways();
  test_last_scalar_steps_into_a_cluster();
  test_a_zero_width_space_is_not_a_mark();
  test_a_joiner_and_a_selector_join();
  test_an_invisible_character_is_not_a_mark();
  test_nothing_past_unicode_has_columns();
  test_no_mark_in_a_locale_that_knows_none();
  test_a_whole_string_is_valid_utf8();
  if (fails)
  {
    printf("%d failures\n", fails);
    return 1;
  }
  printf("all ok\n");
  return 0;
}
