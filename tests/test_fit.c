/* test_fit.c -- unit test for the owner of a text wider than its cells
 * (we_fit.c).  Always runs; run it under ASan+UBSan too.
 *
 * What the user sees behind each group:
 *  - a path that fits is shown as it is; a path that does not fit keeps its
 *    file name first, then the folders next to it, then its start, and the
 *    home folder is written ~ before anything is cut;
 *  - two files with one name keep the folder that tells them apart;
 *  - a letter above ASCII costs one cell, a wide character two, and a cut
 *    never lands inside a character;
 *  - a file name never sends a control to the terminal: it is written out;
 *  - a sentence that holds a path keeps its words and gives up the path;
 *  - the storage is never written past its size.
 *
 * The case table tests/data/path-fit-cases.tsv is read here and by
 * tests/test_fit_oracle.py, so the C owner and the oracle the screen rows
 * compare with cannot drift apart.
 *
 * Every storage is followed by guard bytes of a known value, so a byte
 * written past its size fails here in a plain build, with no sanitizer.
 */
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linebuf.h"
#include "../we_fit.h"

#define GUARD 0x55
#define GUARD_ROOM 64
#define STORE_CELLS 256
#define STORE_BYTES (WPE_FIT_SIZE(STORE_CELLS))
#define CASE_LINE_MAX 4096
#define CASE_COLUMNS 7
#define CASE_PARTS_MAX 24
#define TAB '\t'

static int fails;
static unsigned char mem[STORE_BYTES + GUARD_ROOM];
static const char *out = (const char *)mem;

static void chk_int(const char *what, long got, long want)
{
 if (got != want) {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

static void chk_str(const char *what, const char *got, const char *want)
{
 if (strcmp(got, want) != 0) {
  printf("FAIL: %s: got [%s] want [%s]\n", what, got, want);
  fails++;
 }
}

static void chk_true(const char *what, int cond)
{
 if (!cond) {
  printf("FAIL: %s\n", what);
  fails++;
 }
}

/* The storage is set to the guard value before a call, and the bytes past
   the size @n it was given are the same after it. */
static void store_reset(void)
{
 memset(mem, GUARD, sizeof mem);
}

static void store_guard(const char *what, size_t n)
{
 size_t i;

 for (i = n; i < sizeof mem; i++)
  if (mem[i] != GUARD) {
   printf("FAIL: %s: byte %zu past the size was written\n", what, i - n);
   fails++;
   return;
  }
}

/* A strict UTF-8 reader of its own, so the check does not lean on the
   owner's classifier.  1 when every byte of @s is part of a whole character. */
static int utf8_is_whole(const char *s)
{
 const unsigned char *p = (const unsigned char *)s;
 int extra, i;

 while (*p) {
  if (*p < 0x80) extra = 0;
  else if (*p >= 0xc2 && *p <= 0xdf) extra = 1;
  else if (*p >= 0xe0 && *p <= 0xef) extra = 2;
  else if (*p >= 0xf0 && *p <= 0xf4) extra = 3;
  else return 0;
  for (i = 1; i <= extra; i++)
   if ((p[i] & 0xc0) != 0x80) return 0;
  p += extra + 1;
 }
 return 1;
}

static int has_byte(const char *s, int lo, int hi)
{
 for (; *s; s++)
  if ((unsigned char)*s >= lo && (unsigned char)*s <= hi) return 1;
 return 0;
}

/* The shown text holds a control byte or a byte above ASCII. */
static int has_raw_control(const char *s)
{
 for (; *s; s++)
  if ((unsigned char)*s < 0x20 || (unsigned char)*s == 0x7f) return 1;
 return 0;
}

static WpeFit run_path(const char *path, int cells, int keep)
{
 WpeFit f;

 store_reset();
 f = wpe_fit_path((char *)mem, WPE_FIT_SIZE(cells), path, cells, keep);
 store_guard("wpe_fit_path", WPE_FIT_SIZE(cells));
 return f;
}

static WpeFit run_start(const char *text, int cells)
{
 WpeFit f;

 store_reset();
 f = wpe_fit_start((char *)mem, WPE_FIT_SIZE(cells), text, cells);
 store_guard("wpe_fit_start", WPE_FIT_SIZE(cells));
 return f;
}

static WpeFit run_end(const char *text, int cells)
{
 WpeFit f;

 store_reset();
 f = wpe_fit_end((char *)mem, WPE_FIT_SIZE(cells), text, cells);
 store_guard("wpe_fit_end", WPE_FIT_SIZE(cells));
 return f;
}

static WpeFit run_line(int cells, const WpeFitPart *parts, int count)
{
 WpeFit f;

 store_reset();
 f = wpe_fit_line((char *)mem, WPE_FIT_SIZE(cells), cells, parts, count);
 store_guard("wpe_fit_line", WPE_FIT_SIZE(cells));
 return f;
}

static void chk_fit(const char *what, WpeFit f, const char *want, int want_cut)
{
 chk_str(what, out, want);
 chk_int(what, f.cut, want_cut);
}

/* --- rows ----------------------------------------------------------- */

/* A path that fits is shown untouched: no mark, no tilde. */
static void path_that_fits_is_untouched(void)
{
 WpeFit f = run_path("/usr/share/doc/a.txt", 20, 0);

 chk_fit("fits", f, "/usr/share/doc/a.txt", 0);
 chk_int("fits cells", f.cells, 20);
}

/* The file name and the nearest folders come first, the start after. */
static void path_keeps_leaf_then_near_folders_then_start(void)
{
 WpeFit f = run_path("/var/tmp/pytest-of-u/pytest-0/"
                     "test_plan_path_past_the_limit_0/o.plan", 50, 0);

 chk_fit("worked", f, "/var/.../test_plan_path_past_the_limit_0/o.plan", 1);
 chk_int("worked cells", f.cells, 47);
}

/* One more folder fits only when the head does not take its cells. */
static void path_head_never_takes_from_the_tail(void)
{
 WpeFit f = run_path("/hhh/xx/a/b/leaf", 15, 0);

 chk_fit("head after tail", f, ".../xx/a/b/leaf", 1);
}

/* A path below the home folder is written ~ when that is enough. */
static void path_home_becomes_tilde_and_is_not_a_cut(void)
{
 WpeFit f;

 wpe_fit_set_home("/home/u");
 f = run_path("/home/u/projects/xwpe/src/we_fit.c", 30, 0);
 chk_fit("tilde", f, "~/projects/xwpe/src/we_fit.c", 0);
 wpe_fit_set_home(NULL);
}

/* /home/user2 is not below /home/u. */
static void path_beside_home_gets_no_tilde(void)
{
 WpeFit f;

 wpe_fit_set_home("/home/u");
 f = run_path("/home/user2/projects/xwpe/src/we_fit.c", 30, 0);
 chk_fit("beside home", f, ".../projects/xwpe/src/we_fit.c", 1);
 chk_true("no tilde beside home", strchr(out, '~') == NULL);
 f = run_path("/home/user2/x.c", 12, 0);
 chk_fit("short beside home", f, ".../x.c", 1);
 wpe_fit_set_home(NULL);
}

/* The mark does not fit with the name: the bare name, never a cut name. */
static void path_leaf_alone_when_mark_does_not_fit(void)
{
 WpeFit f = run_path("/a/b/abcdefghij", 12, 0);

 chk_fit("leaf alone", f, "abcdefghij", 1);
}

/* A name wider than the room keeps its start and its end. */
static void path_leaf_wider_than_room_keeps_both_ends(void)
{
 WpeFit f = run_path("/a/abcdefghijklmnopqrstuvwxyz0123456789.txt", 20, 0);

 chk_fit("both ends", f, "abcdefghijkl...9.txt", 1);
 chk_int("both ends cells", f.cells, 20);
}

/* Below eight cells: the start and the mark; at three or fewer, no mark. */
static void path_below_eight_cells(void)
{
 chk_fit("w7", run_path("abcdefghij", 7, 0), "abcd...", 1);
 chk_fit("w3", run_path("abcdefghij", 3, 0), "abc", 1);
 chk_fit("w1", run_path("abcdefghij", 1, 0), "a", 1);
 chk_fit("w0", run_path("abcdefghij", 0, 0), "", 1);
}

/* A folder keeps its trailing slash. */
static void path_folder_keeps_its_trailing_slash(void)
{
 chk_fit("folder bare", run_path("/aaaa/bbbb/cccc/", 8, 0), "cccc/", 1);
 chk_fit("folder tail", run_path("/aaaa/bbbb/cccc/", 9, 0), ".../cccc/", 1);
}

/* A letter above ASCII is one cell: this fits by cells and not by bytes. */
static void two_byte_letters_cost_one_cell(void)
{
 WpeFit f = run_path("/x/a\xc3\xb1o\xc3\xb1\xc3\xa1/n\xc3\xbamero.c", 17, 0);

 chk_fit("two byte", f, "/x/a\xc3\xb1o\xc3\xb1\xc3\xa1/n\xc3\xbamero.c", 0);
 chk_int("two byte cells", f.cells, 17);
}

/* A wide character that would straddle the edge is left out. */
static void wide_character_is_whole_or_absent(void)
{
 WpeFit f = run_path("\xe5\x90\x8d\xe5\x89\x8d\xe5\x90\x8d\xe5\x89\x8d"
                     "\xe5\x90\x8d\xe5\x89\x8d", 8, 0);

 chk_fit("wide", f, "\xe5\x90\x8d\xe5\x89\x8d...", 1);
 chk_int("wide cells one short", f.cells, 7);
 chk_true("wide valid", utf8_is_whole(out));
}

/* The texts the cut rows run over: each at every width. */
static const char *const cut_texts[] = {
 "/usr/share/doc/some-package/readme.txt",
 "/x/a\xc3\xb1o\xc3\xb1\xc3\xa1/n\xc3\xbamero/archivo.c",
 "/\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e/\xe5\x90\x8d\xe5\x89\x8d.c",
 "\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80/\xf0\x9f\x98\x80.txt",
 "a/b/\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9",
 "word word w\xc3\xb6rd \xe5\x90\x8d\xe5\x90\x8d word"
};
#define CUT_TEXT_COUNT ((int)(sizeof cut_texts / sizeof cut_texts[0]))

/* No cut lands inside a character, at any width, by any of the rules. */
static void no_cut_lands_inside_a_character(void)
{
 int t, w;
 WpeFit f;

 for (t = 0; t < CUT_TEXT_COUNT; t++) {
  int total = wpe_fit_cells(cut_texts[t]);

  for (w = 0; w <= total + 1; w++) {
   f = run_path(cut_texts[t], w, 0);
   chk_true("path whole units", utf8_is_whole(out));
   chk_true("path no escape", strchr(out, '\\') == NULL);
   chk_true("path within width", f.cells <= w);
   f = run_start(cut_texts[t], w);
   chk_true("start whole units", utf8_is_whole(out));
   chk_true("start no escape", strchr(out, '\\') == NULL);
   chk_true("start within width", f.cells <= w);
   f = run_end(cut_texts[t], w);
   chk_true("end whole units", utf8_is_whole(out));
   chk_true("end no escape", strchr(out, '\\') == NULL);
   chk_true("end within width", f.cells <= w);
  }
 }
}

/* A control in a name is written out and never sent. */
static void control_bytes_are_written_out(void)
{
 const char *name = "/x/a\tb\nc\x1b\x7f" "d.c";
 int w;

 chk_fit("controls", run_path(name, 40, 0), "/x/a^Ib^Jc^[^?d.c", 0);
 for (w = 0; w <= 20; w++) {
  run_path(name, w, 0);
  chk_true("path no control", !has_raw_control(out));
  run_start(name, w);
  chk_true("start no control", !has_raw_control(out));
  run_end(name, w);
  chk_true("end no control", !has_raw_control(out));
 }
}

/* A byte that is no character and a C1 control are written \xnn. */
static void stray_and_c1_bytes_are_written_out(void)
{
 int w;

 chk_fit("stray", run_path("/x/caf\xe9", 40, 0), "/x/caf\\xe9", 0);
 chk_fit("c1", run_path("/x/\xc2\x9b", 40, 0), "/x/\\xc2\\x9b", 0);
 /* An overlong form, a surrogate, a lead above F4 and a cut sequence have
    the shape of a character and are none: each byte is written out. */
 chk_fit("no character", run_path("/x/\xc0\x80\xed\xa0\x80\xf5\x80\x80\x80\xe6\x97", 60, 0),
         "/x/\\xc0\\x80\\xed\\xa0\\x80\\xf5\\x80\\x80\\x80\\xe6\\x97", 0);
 for (w = 0; w <= 24; w++) {
  run_path("/x/\xc2\x9b" "ab\xe9", w, 0);
  chk_true("no raw high byte", !has_byte(out, 0x80, 0xff));
  chk_true("c1 whole or absent",
           (strstr(out, "\\xc2") != NULL) == (strstr(out, "\\x9b") != NULL));
 }
}

/* Words give way at their end; an end that matters gives way at its start. */
static void start_and_end_rules(void)
{
 const char *words = "the quick brown fox";

 chk_fit("start", run_start(words, 10), "the qui...", 1);
 chk_fit("end", run_end(words, 10), "...own fox", 1);
 chk_fit("start w3", run_start(words, 3), "the", 1);
 chk_fit("end w3", run_end(words, 3), "fox", 1);
 chk_fit("start fits", run_start("short", 20), "short", 0);
}

#define ACCENTED_COUNT 100     /* letters, each with an acute accent after it: one cell each */
#define ACCENTED_ROOM  56      /* the cells of a pick row */

/* A row of letters with accents is cut by the cells it takes, whole letters, with the mark. */
static void accented_letters_are_cut_with_the_mark(void)
{
 static char text[ACCENTED_COUNT * 3 + 1];
 char want[ACCENTED_ROOM * 3 + 1];
 WpeFit f;
 int i, kept = ACCENTED_ROOM - 3;

 for (i = 0; i < ACCENTED_COUNT; i++)
  memcpy(text + i * 3, "e\xcc\x81", 3);
 text[ACCENTED_COUNT * 3] = '\0';
 for (i = 0; i < kept; i++)
  memcpy(want + i * 3, "e\xcc\x81", 3);
 strcpy(want + kept * 3, "...");
 f = run_start(text, ACCENTED_ROOM);
 chk_str("accented letters", out, want);
 chk_int("accented letters cut", f.cut, 1);
 chk_int("accented letters cells", f.cells, ACCENTED_ROOM);
}

#define ENTER_PATH "/var/tmp/pytest-of-u/pytest-0/QQQQQQQQQQQQ/classes"

static WpeFit enter_line(int cells)
{
 WpeFitPart parts[4];

 parts[0].text = "cannot enter ";
 parts[0].how = WPE_FIT_KEEP;
 parts[0].keep_tail = 0;
 parts[1].text = ENTER_PATH;
 parts[1].how = WPE_FIT_PATH;
 parts[1].keep_tail = 0;
 parts[2].text = ": ";
 parts[2].how = WPE_FIT_KEEP;
 parts[2].keep_tail = 0;
 parts[3].text = "Permission denied";
 parts[3].how = WPE_FIT_KEEP;
 parts[3].keep_tail = 0;
 return run_line(cells, parts, 4);
}

/* The reason after the path survives; the path gives way. */
static void line_keeps_the_reason(void)
{
 WpeFit f = enter_line(60);

 chk_fit("w60", f, "cannot enter .../QQQQQQQQQQQQ/classes: Permission denied", 1);
 chk_int("w60 cells", f.cells, 60 - 4);
 f = enter_line(40);
 chk_fit("w40", f, "cannot enter classes: Permission denied", 1);
}

/* The words that must survive leave the path under four cells. */
static void line_keep_wins_over_the_giving_part(void)
{
 chk_fit("room 2", enter_line(34), "cannot enter : Permission denied", 1);
 chk_fit("room 3", enter_line(35), "cannot enter ...: Permission denied", 1);
}

/* The words that must survive are wider than the line: cut and said so. */
static void line_of_keep_parts_too_wide_is_cut_and_says_so(void)
{
 WpeFitPart part;
 WpeFit f;
 char wide[91];

 memset(wide, 'x', 90);
 wide[90] = '\0';
 part.text = wide;
 part.how = WPE_FIT_KEEP;
 part.keep_tail = 0;
 f = run_line(60, &part, 1);
 chk_int("keep cells", f.cells, 60);
 chk_int("keep cut", f.cut, 1);
 chk_true("keep ends in mark", strcmp(out + strlen(out) - 3, "...") == 0);
 chk_int("keep x count", (long)strspn(out, "x"), 57);
}

/* A line of many parts is written whole when it fits: no count of parts
   empties it. */
static void line_of_many_parts_is_whole(void)
{
 WpeFitPart parts[20];
 WpeFit f;
 int i;

 for (i = 0; i < 20; i++) {
  parts[i].text = "ab";
  parts[i].how = WPE_FIT_KEEP;
  parts[i].keep_tail = 0;
 }
 f = run_line(60, parts, 20);
 chk_fit("many parts", f, "abababababababababababababababababababab", 0);
 chk_int("many parts cells", f.cells, 40);
}

/* Two parts that give way: the second gets what the first left. */
static void line_with_two_giving_parts_is_defined(void)
{
 WpeFitPart parts[2];
 WpeFit f;

 parts[0].text = "aaaaaaaaaa";
 parts[0].how = WPE_FIT_START;
 parts[0].keep_tail = 0;
 parts[1].text = "bbbbbbbbbb";
 parts[1].how = WPE_FIT_START;
 parts[1].keep_tail = 0;
 f = run_line(15, parts, 2);
 chk_fit("two giving", f, "aaaaaaaaaabb...", 1);
 chk_int("two giving cells", f.cells, 15);
}

/* A storage smaller than the room bounds the text: whole units, ended. */
static void small_buffer_bounds_the_text(void)
{
 const char *path = "/\xc3\xb1\xc3\xb1\xc3\xb1\xc3\xb1\xc3\xb1\xc3\xb1\xc3\xb1\xc3\xb1";
 WpeFit f;

 store_reset();
 f = wpe_fit_path((char *)mem, 8, path, 40, 0);
 store_guard("small buffer", 8);
 chk_true("small ended", memchr(mem, '\0', 8) != NULL);
 chk_true("small whole units", utf8_is_whole(out));
 chk_int("small cut", f.cut, 1);
 chk_int("small cells", f.cells, wpe_fit_cells(out));
 store_reset();
 f = wpe_fit_start((char *)mem, 1, "abc", 40);
 store_guard("one byte", 1);
 chk_str("one byte is empty", out, "");
}

/* What the result says it took is what the text takes when drawn. */
static void cells_reported_are_cells_drawn(void)
{
 int t, w;
 WpeFit f;

 for (t = 0; t < CUT_TEXT_COUNT; t++) {
  for (w = 0; w <= wpe_fit_cells(cut_texts[t]) + 1; w++) {
   f = run_path(cut_texts[t], w, 0);
   chk_int("path cells", f.cells, wpe_fit_cells(out));
   f = run_start(cut_texts[t], w);
   chk_int("start cells", f.cells, wpe_fit_cells(out));
   f = run_end(cut_texts[t], w);
   chk_int("end cells", f.cells, wpe_fit_cells(out));
  }
 }
 f = enter_line(45);
 chk_int("line cells", f.cells, wpe_fit_cells(out));
}

/* Without a UTF-8 locale a wide character counts one cell and every wide row
   proves nothing: this row says so first. */
static void locale_gives_wide_characters_two_cells(void)
{
 chk_int("wide is two cells", wpe_fit_cells("\xe6\x97\xa5"), 2);
 chk_int("two byte is one cell", wpe_fit_cells("\xc3\xb1"), 1);
}

/* Two paths with one file name keep the folder that tells them apart. */
static void same_leaf_paths_keep_the_folder_that_tells_them_apart(void)
{
 const char *a = "/x/long/a/src/main.c";
 const char *b = "/x/long/b/src/main.c";
 char first[WPE_FIT_SIZE(16)];
 int keep = wpe_fit_tail_apart(a, b);
 WpeFit f;

 chk_int("apart", keep, 3);
 f = run_path(a, 16, keep);
 chk_fit("a w16", f, ".../a/src/main.c", 1);
 strcpy(first, out);
 f = run_path(b, 16, wpe_fit_tail_apart(b, a));
 chk_fit("b w16", f, ".../b/src/main.c", 1);
 chk_true("w16 differ", strcmp(first, out) != 0);
 chk_fit("a w14", run_path(a, 14, keep), "a/.../main.c", 1);
 chk_fit("b w14", run_path(b, 14, keep), "b/.../main.c", 1);
 chk_fit("keep ignored is the same", run_path(a, 14, 0), ".../src/main.c", 1);
 chk_fit("too wide for any form", run_path(a, 11, keep), ".../main.c", 1);
}

/* How many trailing segments reach the first that differs. */
static void tail_apart_counts_the_differing_segment(void)
{
 chk_int("leaves differ", wpe_fit_tail_apart("/a/b/x.c", "/a/b/y.c"), 1);
 chk_int("folder above", wpe_fit_tail_apart("/a/b/x.c", "/a/c/x.c"), 2);
 chk_int("same leaf one up", wpe_fit_tail_apart("/q/a/x.c", "/q/b/x.c"), 2);
 chk_int("three up", wpe_fit_tail_apart("/a/p/q/x.c", "/b/p/q/x.c"), 4);
 chk_int("identical", wpe_fit_tail_apart("/a/b/x.c", "/a/b/x.c"), 0);
 chk_int("shorter is a suffix", wpe_fit_tail_apart("b/x.c", "/a/b/x.c"), 3);
 chk_int("trailing slash", wpe_fit_tail_apart("/a/b/", "/a/c/"), 1);
}

/* The root and the empty home give no tilde. */
static void root_or_empty_home_gives_no_tilde(void)
{
 const char *homes[] = { "/", "", "relative" };
 int i;

 for (i = 0; i < 3; i++) {
  wpe_fit_set_home(homes[i]);
  run_path("/usr/share/doc/some-long-package-name/readme.txt", 30, 0);
  chk_true("no tilde", strchr(out, '~') == NULL);
  chk_str("root form", out, "/usr/share/doc/.../readme.txt");
 }
 wpe_fit_set_home(NULL);
}

/* A trailing slash on the home is dropped, and the home itself is ~. */
static void home_with_trailing_slash_and_home_itself(void)
{
 wpe_fit_set_home("/home/u/");
 chk_fit("slash home", run_path("/home/u/a.c", 6, 0), "~/a.c", 0);
 chk_fit("home itself", run_path("/home/u", 3, 0), "~", 0);
 wpe_fit_set_home(NULL);
}

/* A character that reorders or hides text is written out; a combining mark
   is not. */
static void reordering_characters_are_written_out(void)
{
 chk_fit("rlo", run_path("/x/\xe2\x80\xae" "ab", 40, 0), "/x/\\u202eab", 0);
 chk_fit("isolate", run_path("/x/\xe2\x81\xa6" "ab", 40, 0), "/x/\\u2066ab", 0);
 chk_fit("bom", run_path("/x/\xef\xbb\xbf" "ab", 40, 0), "/x/\\ufeffab", 0);
 chk_fit("combining", run_path("/x/cafe\xcc\x81", 40, 0), "/x/cafe\xcc\x81", 0);
 chk_fit("embedding", run_path("/x/\xe2\x80\xaa" "ab", 40, 0), "/x/\\u202aab", 0);
 chk_fit("last isolate", run_path("/x/\xe2\x81\xa9" "ab", 40, 0), "/x/\\u2069ab", 0);
 chk_fit("lrm", run_path("/x/\xe2\x80\x8e" "ab", 40, 0), "/x/\\u200eab", 0);
 chk_fit("rlm", run_path("/x/\xe2\x80\x8f" "ab", 40, 0), "/x/\\u200fab", 0);
 chk_fit("arabic mark", run_path("/x/\xd8\x9c" "ab", 40, 0), "/x/\\u061cab", 0);
}

/* The zero-width joiner and non-joiner are part of how emoji sequences,
   Persian and Indic words are written: they stay as they are, and so does
   every other character outside the reordering set. */
static void joiners_stay_raw(void)
{
 chk_fit("zwj emoji",
         run_path("/x/\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9", 40, 0),
         "/x/\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9", 0);
 chk_fit("zwnj persian",
         run_path("/x/\xd9\x85\xdb\x8c\xe2\x80\x8c\xd8\xae", 40, 0),
         "/x/\xd9\x85\xdb\x8c\xe2\x80\x8c\xd8\xae", 0);
 chk_fit("zero width space", run_path("/x/\xe2\x80\x8b" "ab", 40, 0),
         "/x/\xe2\x80\x8b" "ab", 0);
 chk_fit("word joiner", run_path("/x/\xe2\x81\xa0" "ab", 40, 0),
         "/x/\xe2\x81\xa0" "ab", 0);
 chk_fit("line separator", run_path("/x/\xe2\x80\xa8" "ab", 40, 0),
         "/x/\xe2\x80\xa8" "ab", 0);
}

/* A sentence that holds the path keeps its words and fits the path. */
static void around_keeps_the_words_and_fits_the_path(void)
{
 const char *path = "/srv/build/area/one/two/three/four/five/six/seven/"
                    "eight/nine/ten/eleven/twelve/thirteen/the_file.c";
 char sentence[512];
 WpeFit f;

 strcpy(sentence, "Saved ");
 strcat(sentence, path);
 strcat(sentence, " (120 lines)");
 store_reset();
 f = wpe_fit_around((char *)mem, WPE_FIT_SIZE(60), 60, sentence, path);
 store_guard("around", WPE_FIT_SIZE(60));
 chk_true("around starts", strncmp(out, "Saved ", 6) == 0);
 chk_true("around ends", strcmp(out + strlen(out) - 12, " (120 lines)") == 0);
 chk_true("around leaf", strstr(out, "the_file.c") != NULL);
 chk_true("around within", f.cells <= 60);
 chk_int("around cut", f.cut, 1);
 store_reset();
 f = wpe_fit_around((char *)mem, WPE_FIT_SIZE(20), 20,
                    "Saved nothing at all here", "/not/in/it");
 chk_fit("around no path", f, "Saved nothing at ...", 1);
}

/* --- the shared case table ------------------------------------------ */

/**
 * unescape - Decode \\, \t, \n and \xNN of a table column into raw bytes.
 * Return: the bytes written.
 */
static size_t unescape(const char *src, char *dst)
{
 size_t n = 0;

 while (*src) {
  if (src[0] == '\\' && src[1] == 'x' && src[2] && src[3]) {
   char hex[3];

   hex[0] = src[2];
   hex[1] = src[3];
   hex[2] = '\0';
   dst[n++] = (char)strtol(hex, NULL, 16);
   src += 4;
  } else if (src[0] == '\\' && src[1] == 't') {
   dst[n++] = TAB;
   src += 2;
  } else if (src[0] == '\\' && src[1] == 'n') {
   dst[n++] = '\n';
   src += 2;
  } else if (src[0] == '\\' && src[1] == '\\') {
   dst[n++] = '\\';
   src += 2;
  } else {
   dst[n++] = *src++;
  }
 }
 dst[n] = '\0';
 return n;
}

static int split_columns(char *line, char *col[], int max)
{
 int n = 0;

 col[n++] = line;
 for (; *line && n < max; line++)
  if (*line == TAB) {
   *line = '\0';
   col[n++] = line + 1;
  }
 return n;
}

/* A line of a line or around case: parts split at '|' before decoding. */
static WpeFit run_case_line(int cells, char *input, char decoded[][CASE_LINE_MAX])
{
 WpeFitPart parts[CASE_PARTS_MAX];
 int count = 0;
 char *piece = input;
 char *bar;

 while (piece && count < CASE_PARTS_MAX) {
  bar = strchr(piece, '|');
  if (bar) *bar = '\0';
  unescape(piece + 2, decoded[count]);
  parts[count].text = decoded[count];
  parts[count].keep_tail = 0;
  parts[count].how = WPE_FIT_KEEP;
  if (piece[0] == 'P') parts[count].how = WPE_FIT_PATH;
  if (piece[0] == 'S') parts[count].how = WPE_FIT_START;
  if (piece[0] == 'E') parts[count].how = WPE_FIT_END;
  count++;
  piece = bar ? bar + 1 : NULL;
 }
 return run_line(cells, parts, count);
}

static WpeFit run_case_around(int cells, char *input)
{
 char sentence[CASE_LINE_MAX], path[CASE_LINE_MAX];
 char *bar = strchr(input, '|');
 WpeFit f;

 if (bar) *bar = '\0';
 unescape(input, sentence);
 unescape(bar ? bar + 1 : "", path);
 store_reset();
 f = wpe_fit_around((char *)mem, WPE_FIT_SIZE(cells), cells, sentence, path);
 store_guard("table around", WPE_FIT_SIZE(cells));
 return f;
}

static WpeFit run_case(char *col[], int lineno)
{
 static char decoded[CASE_PARTS_MAX][CASE_LINE_MAX];
 char input[CASE_LINE_MAX];
 int cells = atoi(col[1]);
 int keep = atoi(col[2]);
 WpeFit none = { -1, -1 };

 unescape(col[3], input);
 if (strcmp(col[3], "-") == 0)
  wpe_fit_set_home(NULL);
 else
  wpe_fit_set_home(input);
 if (strcmp(col[0], "line") == 0)
  return run_case_line(cells, col[4], decoded);
 if (strcmp(col[0], "around") == 0)
  return run_case_around(cells, col[4]);
 unescape(col[4], input);
 if (strcmp(col[0], "path") == 0)
  return run_path(input, cells, keep);
 if (strcmp(col[0], "start") == 0)
  return run_start(input, cells);
 if (strcmp(col[0], "end") == 0)
  return run_end(input, cells);
 printf("FAIL: case table line %d: unknown function %s\n", lineno, col[0]);
 fails++;
 return none;
}

/* Every line of the shared table: the C fit equals its expected text. */
/* @scenario SC-bar-fit-04 */
/* A row of key words keeps what fits whole, the lowest ranks go first, and equal ranks go from the right. */
static void pack_by_rank_keeps_whole_words_and_the_best_ranks(void)
{
 const int cells[5] = { 7, 7, 8, 8, 10 };           /* F1 Help, F2 Save, F3 Files, Close, Alt-X Quit */
 const int rank[5] = { 1, 2, 3, 3, 0 };
 int shown[5];

 chk_int("all five fit in 45", wpe_fit_pack_by_rank(cells, rank, 5, 45, 1, shown), 5);
 chk_int("one of two Close words goes in 36: the right one", wpe_fit_pack_by_rank(cells, rank, 5, 36, 1, shown), 4);
 chk_true("the left of the equal ranks stays", shown[2] == 1 && shown[3] == 0);
 chk_int("only Quit and Help in 18", wpe_fit_pack_by_rank(cells, rank, 5, 18, 1, shown), 2);
 chk_true("Quit and Help are the two", shown[4] == 1 && shown[0] == 1);
 chk_int("Quit alone in 10", wpe_fit_pack_by_rank(cells, rank, 5, 10, 1, shown), 1);
 chk_true("it is Quit", shown[4] == 1);
 chk_int("Quit does not fit in 9, so Help goes first", wpe_fit_pack_by_rank(cells, rank, 5, 9, 1, shown), 1);
 chk_true("it is Help", shown[0] == 1 && shown[4] == 0);
 chk_int("nothing fits in 6", wpe_fit_pack_by_rank(cells, rank, 5, 6, 1, shown), 0);
}

static void shared_case_table_holds(void)
{
 const char *srcdir = getenv("srcdir") ? getenv("srcdir") : ".";
 char name[CASE_LINE_MAX], line[CASE_LINE_MAX], want[CASE_LINE_MAX];
 char *col[CASE_COLUMNS];
 FILE *fp;
 int lineno = 0, rows = 0;
 WpeFit f;
 char label[64];

 snprintf(name, sizeof name, "%s/tests/data/path-fit-cases.tsv", srcdir);
 fp = fopen(name, "r");
 if (!fp) {
  printf("FAIL: cannot open %s\n", name);
  fails++;
  return;
 }
 while (fgets(line, sizeof line, fp)) {
  size_t len = strlen(line);

  lineno++;
  while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
   line[--len] = '\0';
  if (len == 0 || line[0] == '#')
   continue;
  if (split_columns(line, col, CASE_COLUMNS) != CASE_COLUMNS) {
   printf("FAIL: case table line %d has no %d columns\n", lineno, CASE_COLUMNS);
   fails++;
   continue;
  }
  f = run_case(col, lineno);
  unescape(col[5], want);
  snprintf(label, sizeof label, "case table line %d", lineno);
  chk_fit(label, f, want, atoi(col[6]));
  rows++;
 }
 fclose(fp);
 wpe_fit_set_home(NULL);
 chk_true("case table has rows", rows >= 30);
}

typedef struct {
 const char *name;
 void (*run)(void);
} Row;

#define ROW(fn) { #fn, fn }

int main(void)
{
 static const Row rows[] = {
  ROW(locale_gives_wide_characters_two_cells),
  ROW(path_that_fits_is_untouched),
  ROW(path_keeps_leaf_then_near_folders_then_start),
  ROW(path_head_never_takes_from_the_tail),
  ROW(path_home_becomes_tilde_and_is_not_a_cut),
  ROW(path_beside_home_gets_no_tilde),
  ROW(path_leaf_alone_when_mark_does_not_fit),
  ROW(path_leaf_wider_than_room_keeps_both_ends),
  ROW(path_below_eight_cells),
  ROW(path_folder_keeps_its_trailing_slash),
  ROW(two_byte_letters_cost_one_cell),
  ROW(wide_character_is_whole_or_absent),
  ROW(no_cut_lands_inside_a_character),
  ROW(control_bytes_are_written_out),
  ROW(stray_and_c1_bytes_are_written_out),
  ROW(start_and_end_rules),
  ROW(accented_letters_are_cut_with_the_mark),
  ROW(line_keeps_the_reason),
  ROW(line_keep_wins_over_the_giving_part),
  ROW(line_of_keep_parts_too_wide_is_cut_and_says_so),
  ROW(line_of_many_parts_is_whole),
  ROW(line_with_two_giving_parts_is_defined),
  ROW(small_buffer_bounds_the_text),
  ROW(cells_reported_are_cells_drawn),
  ROW(same_leaf_paths_keep_the_folder_that_tells_them_apart),
  ROW(tail_apart_counts_the_differing_segment),
  ROW(root_or_empty_home_gives_no_tilde),
  ROW(home_with_trailing_slash_and_home_itself),
  ROW(reordering_characters_are_written_out),
  ROW(joiners_stay_raw),
  ROW(around_keeps_the_words_and_fits_the_path),
  ROW(pack_by_rank_keeps_whole_words_and_the_best_ranks),
  ROW(shared_case_table_holds)
 };
 int i, before;

 if (!setlocale(LC_ALL, "C.UTF-8") && !setlocale(LC_ALL, "en_US.UTF-8")) {
  printf("FAIL: no UTF-8 locale: the wide rows would prove nothing\n");
  return 1;
 }
 for (i = 0; i < (int)(sizeof rows / sizeof rows[0]); i++) {
  before = fails;
  rows[i].run();
  printf("ROW %s %s\n", rows[i].name, fails == before ? "ok" : "FAIL");
 }
 printf(fails ? "SOME TESTS FAILED\n" : "ALL OK\n");
 return fails != 0;
}
