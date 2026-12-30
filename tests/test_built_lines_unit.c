/* test_built_lines_unit.c -- unit for we_builtlines.c, the lines of the text
 * a program was built from.
 *
 * What the user gets from each group: after he edits a source in a debug
 * session, a breakpoint, the mark of a stop and Go to cursor are on the line
 * the debugger means, or are said to have none.  Never another line.
 *
 * The text here is rows with an "ends its line" flag, edited by splices, each
 * followed by the notice the editor's buffer gives. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_builtlines.h"
#include "linebuf.h"

#define ROW_MAX 48
#define ROWS_MAX 200000

typedef struct
{
 char s[ROW_MAX];
 int ends;
} Row;

static Row rows[ROWS_MAX];
static int nrows;
static int fails;

static int t_rows(const void *t)
{
 (void)t;
 return(nrows);
}

static int t_len(const void *t, int y)
{
 (void)t;
 return((int)strlen(rows[y].s));
}

static int t_byte(const void *t, int y, int i)
{
 (void)t;
 return((unsigned char)rows[y].s[i]);
}

static int t_ends(const void *t, int y)
{
 (void)t;
 return(rows[y].ends);
}

static const WpeBuiltText TEXT = { rows, t_rows, t_len, t_byte, t_ends };

#define CHECK(cond, ...) \
 do { if (!(cond)) { fails++; printf("FAIL %s:%d: ", __func__, __LINE__); \
      printf(__VA_ARGS__); printf("\n"); } } while (0)

/* Rows @y .. @y+@n_del become the @n_ins rows @in, and the owner is told. */
static void splice(const char *path, int y, int n_del, const Row *in, int n_ins)
{
 memmove(rows + y + n_ins, rows + y + n_del,
         (size_t)(nrows - y - n_del) * sizeof *rows);
 if (n_ins)
  memcpy(rows + y, in, (size_t)n_ins * sizeof *rows);
 nrows += n_ins - n_del;
 wpe_built_moved(path, &TEXT, y, n_del, n_ins);
}

static Row line(const char *s)
{
 Row r;

 memset(&r, 0, sizeof r);
 snprintf(r.s, sizeof r.s, "%s", s);
 r.ends = 1;
 return(r);
}

static void load(const char *const *text, int n)
{
 int i;

 for (i = 0; i < n; i++)
  rows[i] = line(text[i]);
 nrows = n;
}

static const char *const PROG[] =
{
 "#include <stdio.h>", "int main(void)", "{", " puts(\"one\");", " puts(\"two\");",
 " {", " puts(\"three\");", " }", " puts(\"four\");", " return 0;", "}"
};
#define NPROG ((int)(sizeof PROG / sizeof *PROG))

static void start(const char *path)
{
 wpe_built_forget_all();
 load(PROG, NPROG);
 wpe_built_add(path, &TEXT);
}

/* The built line @b is now line @want. */
#define NOW(b, want) CHECK(wpe_built_to_now("p", &TEXT, b) == (want), \
 "built %d is now %d, not %d", b, wpe_built_to_now("p", &TEXT, b), want)
#define BUILT(l, want) CHECK(wpe_now_to_built("p", &TEXT, l) == (want), \
 "line %d is built %d, not %d", l, wpe_now_to_built("p", &TEXT, l), want)

static void test_the_line_edited_in_place_keeps_its_number(void)
{
 Row r = line(" puts(\"FOUR\");");

 start("p");
 splice("p", 8, 1, &r, 1);
 NOW(9, 9);
 BUILT(9, 9);
}

static void test_a_copy_above_itself_does_not_take_the_number(void)
{
 Row two[2];

 start("p");
 two[0] = two[1] = rows[8];
 splice("p", 8, 1, two, 2);          /* pasted at column 0 */
 NOW(9, 10);
 BUILT(9, WPE_BUILT_NONE);
}

static void test_enter_at_the_start_of_two_lines(void)
{
 Row three[3];

 start("p");
 three[0] = line("");                /* what Enter at column 0 tells */
 three[1] = rows[3];
 three[2] = rows[4];
 splice("p", 3, 2, three, 3);
 NOW(4, 5);
 NOW(5, 6);
 BUILT(4, WPE_BUILT_NONE);
}

static void test_enter_in_a_line_keeps_the_first_half(void)
{
 Row two[2];

 start("p");
 two[0] = line(" puts(");
 two[1] = line("\"four\");");
 splice("p", 8, 1, two, 2);
 NOW(9, 9);
 BUILT(10, WPE_BUILT_NONE);
 NOW(10, 11);
}

static void test_a_deletion_undone(void)
{
 Row cut[4];

 start("p");
 memcpy(cut, rows + 5, sizeof cut);
 splice("p", 5, 4, NULL, 0);
 NOW(7, WPE_BUILT_NONE);
 NOW(10, 6);
 splice("p", 5, 0, cut, 4);
 NOW(6, 6);                          /* the lone braces, in their gap */
 NOW(7, 7);
 NOW(8, 8);
 NOW(9, 9);
}

/* The number is back with the Undo itself, so an edit of the line that
   comes before any question does not lose it. */
static void test_a_deletion_undone_then_the_line_edited(void)
{
 Row cut[2], r = line(" puts(\"FOUR\");");

 start("p");
 memcpy(cut, rows + 8, sizeof cut);
 splice("p", 8, 2, NULL, 0);
 splice("p", 8, 0, cut, 2);
 splice("p", 8, 1, &r, 1);
 NOW(9, 9);
}

static void test_a_block_moved(void)
{
 Row cut[2];

 start("p");
 memcpy(cut, rows + 3, sizeof cut);
 splice("p", 9, 0, cut, 2);          /* a move is a copy, then a removal */
 splice("p", 3, 2, NULL, 0);
 NOW(4, 8);
 NOW(5, 9);
 NOW(9, 7);
}

static void test_a_lone_brace_is_not_taken_from_outside_its_gap(void)
{
 Row brace = line("}");

 start("p");
 splice("p", 10, 1, NULL, 0);
 splice("p", 0, 0, &brace, 1);
 BUILT(1, WPE_BUILT_NONE);
 NOW(11, WPE_BUILT_NONE);
}

/* Braces put back in the other order: only one can be its old self, or a
   later built line would stand above an earlier one. */
static void test_braces_put_back_the_other_way_round_do_not_cross(void)
{
 Row in[2];

 start("p");
 in[0] = rows[7];
 in[1] = rows[5];
 splice("p", 5, 3, NULL, 0);
 splice("p", 5, 0, in, 2);
 BUILT(6, WPE_BUILT_NONE);
 BUILT(7, 6);
}

/* A line joined to the one above, in as many rows as before, has no number;
   its text put in again elsewhere is that line. */
static void test_a_joined_line_gives_its_number_free(void)
{
 Row two;

 start("p");
 two = rows[4];
 rows[3].ends = 0;
 wpe_built_moved("p", &TEXT, 3, 1, 1);
 NOW(5, WPE_BUILT_NONE);
 NOW(6, 5);
 splice("p", 8, 0, &two, 1);
 NOW(5, 8);
 NOW(9, 9);
}

static void test_a_whole_file_replaced_with_three_lines_on_top(void)
{
 static Row all[NPROG + 3];
 int i;

 start("p");
 all[0] = line("/* a */");
 all[1] = line("");
 all[2] = line("#include <x.h>");
 for (i = 0; i < NPROG; i++)
  all[i + 3] = rows[i];
 splice("p", 0, NPROG, all, NPROG + 3);
 for (i = 1; i <= NPROG; i++)
  NOW(i, i + 3);
}

/* Beautify indents every line anew and puts a brace on a line of its own. */
static void test_lines_indented_anew_with_one_put_in(void)
{
 Row in[7];
 int i;

 start("p");
 in[0] = line("   {");
 for (i = 0; i < 6; i++)
 {
  in[i + 1] = line("  ");
  snprintf(in[i + 1].s + 2, sizeof in[i + 1].s - 2, "%.40s", rows[3 + i].s);
 }
 splice("p", 3, 6, in, 7);
 BUILT(4, WPE_BUILT_NONE);
 NOW(4, 5);
 NOW(5, 6);
 NOW(7, 8);
 NOW(9, 10);
 NOW(10, 11);
}

/* A second window's text of the same file, read from its own rows. */
static Row other[NPROG + 1];

static int o_rows(const void *t)
{
 (void)t;
 return(NPROG + 1);
}

static int o_len(const void *t, int y)
{
 return((int)strlen(((const Row *)t)[y].s));
}

static int o_byte(const void *t, int y, int i)
{
 return((unsigned char)((const Row *)t)[y].s[i]);
}

static int o_ends(const void *t, int y)
{
 return(((const Row *)t)[y].ends);
}

/* Each window has a line put in at a place of its own, so they have the same
   number of rows: each is asked about its own text. */
static void test_two_windows_on_one_file(void)
{
 const WpeBuiltText second = { other, o_rows, o_len, o_byte, o_ends };
 Row r = line("new();");
 int i;

 start("p");
 for (i = 0; i < NPROG; i++)
  other[i < 8 ? i : i + 1] = rows[i];
 other[8] = r;
 splice("p", 3, 0, &r, 1);
 NOW(5, 6);
 CHECK(wpe_built_to_now("p", &second, 5) == 5, "the second window's line 5");
 CHECK(wpe_now_to_built("p", &second, 9) == WPE_BUILT_NONE, "its new line");
 NOW(5, 6);
 wpe_built_moved("p", &second, 8, 1, 1);
 NOW(5, 6);
}

static void test_a_wrapped_line_is_one_line(void)
{
 Row two[2];

 start("p");
 two[0] = line(" puts(\"tw");
 two[0].ends = 0;
 two[1] = line("o\");");
 splice("p", 4, 1, two, 2);
 NOW(5, 5);
 NOW(9, 9);
 BUILT(6, 6);
}

static void test_rows_changed_without_a_notice_are_found_by_text(void)
{
 start("p");
 memmove(rows + 2, rows, (size_t)nrows * sizeof *rows);
 rows[0] = line("/* x */");
 rows[1] = line("/* y */");
 nrows += 2;
 wpe_built_rows_lost("p");
 NOW(4, 6);
 NOW(9, 11);
 NOW(8, 10);
}

static void test_a_closed_window_keeps_its_places(void)
{
 Row r = line("new();");

 start("p");
 splice("p", 3, 0, &r, 1);
 wpe_built_closed("p", &TEXT);
 CHECK(wpe_built_to_now("p", NULL, 9) == 10, "closed: built 9");
 CHECK(wpe_now_to_built("p", NULL, 10) == 9, "closed: line 10");
 CHECK(wpe_now_to_built("p", NULL, 4) == WPE_BUILT_NONE, "closed: new line");
}

static void test_forty_sources(void)
{
 char path[16];
 Row r = line("new();");
 int i;

 wpe_built_forget_all();
 load(PROG, NPROG);
 for (i = 0; i < 40; i++)
 {
  snprintf(path, sizeof path, "s%d", i);
  wpe_built_add(path, &TEXT);
 }
 splice("s39", 0, 0, &r, 1);
 CHECK(wpe_built_to_now("s39", &TEXT, 9) == 10, "the 40th source");
}

static void test_a_source_newer_than_the_start_is_not_known(void)
{
 struct timespec start_at = { 100, 5 }, older = { 100, 5 }, newer = { 100, 6 };

 wpe_built_forget_all();
 load(PROG, NPROG);
 wpe_built_add_late("old", &TEXT, &older, &start_at);
 wpe_built_add_late("new", &TEXT, &newer, &start_at);
 wpe_built_add("new", &TEXT);        /* the first taking wins */
 CHECK(wpe_built_to_now("old", &TEXT, 4) == 4, "not newer: known");
 CHECK(wpe_built_to_now("new", &TEXT, 4) == WPE_BUILT_NOT_KNOWN, "newer");
 CHECK(wpe_now_to_built("none", &TEXT, 4) == WPE_BUILT_NOT_KNOWN, "never taken");
}

/* Whichever allocation fails, each answer is right or not known. */
static void test_an_allocation_that_fails(void)
{
 Row three[3];
 int n, a, b, failed = 0;

 for (n = 0; n < 40; n++)
 {
  wpe_built_forget_all();
  load(PROG, NPROG);
  wpe_built_test_fail_after(n);
  wpe_built_add("p", &TEXT);
  three[0] = line("");
  three[1] = rows[3];
  three[2] = rows[4];
  splice("p", 3, 2, three, 3);
  a = wpe_built_to_now("p", &TEXT, 4);
  b = wpe_now_to_built("p", &TEXT, 6);
  wpe_built_test_fail_after(-1);
  CHECK(a == 5 || a == WPE_BUILT_NOT_KNOWN, "fail %d: built 4 is now %d", n, a);
  CHECK(b == 5 || b == WPE_BUILT_NOT_KNOWN, "fail %d: line 6 is built %d", n, b);
  failed += a == WPE_BUILT_NOT_KNOWN;
 }
 CHECK(failed > 5, "only %d failures reached an answer", failed);
}

/* ---- random edits with Undo against a plain model ---- */

#define EDITS 20000
#define BUILT_LINES 120
#define MODEL_MAX 600
#define UNDO_MAX 64

/* A line of the model: its text's id and the built line it is. */
typedef struct
{
 int id;                    /* 1..BUILT_LINES: a built text, else a newer one */
 int built;
} Line;

typedef struct
{
 int y, n_new, n_old;
 Line old[8];
} Step;

static Line model[MODEL_MAX + 16];
static int nmodel, next_id;
static Step undo[UNDO_MAX];
static int nundo;

static Row row_of(int id)
{
 char s[ROW_MAX];

 snprintf(s, sizeof s, "line %d;", id);
 return(line(s));
}

/* A built text that stands somewhere is that built line, and no other is. */
static void model_settle(void)
{
 static int present[BUILT_LINES + 1];
 int i;

 memset(present, 0, sizeof present);
 for (i = 0; i < nmodel; i++)
  if (model[i].id <= BUILT_LINES)
   present[model[i].id] = 1;
 for (i = 0; i < nmodel; i++)
  if (model[i].id <= BUILT_LINES)
   model[i].built = model[i].id;
  else if (model[i].built && present[model[i].built])
   model[i].built = 0;
}

static void model_splice(int y, int n_del, const Line *in, int n_ins, int record)
{
 Row r[8];
 Step *s;
 int i;

 if (record)
 {
  if (nundo == UNDO_MAX)
   memmove(undo, undo + 1, (size_t)--nundo * sizeof *undo);
  s = &undo[nundo++];
  s->y = y;
  s->n_new = n_ins;
  s->n_old = n_del;
  memcpy(s->old, model + y, (size_t)n_del * sizeof *model);
 }
 for (i = 0; i < n_ins; i++)
  r[i] = row_of(in[i].id);
 memmove(model + y + n_ins, model + y + n_del,
         (size_t)(nmodel - y - n_del) * sizeof *model);
 if (n_ins)
  memcpy(model + y, in, (size_t)n_ins * sizeof *model);
 nmodel += n_ins - n_del;
 splice("p", y, n_del, r, n_ins);
 model_settle();
}

/* @n_del lines at a random place become @n_ins newer ones, each keeping the
   built line of the one in its place. */
static void model_replace(int n_del, int n_ins)
{
 Line in[8];
 int y = rand() % (nmodel - n_del), i;

 for (i = 0; i < n_ins; i++)
 {
  in[i].id = ++next_id;
  in[i].built = i < n_del ? model[y + i].built : 0;
 }
 model_splice(y, n_del, in, n_ins, 1);
}

/* A block moved: copied to another place, then taken from where it was. */
static void model_move(void)
{
 Line in[8];
 int n = 1 + rand() % 4, from = rand() % (nmodel - n), to;

 do
  to = rand() % nmodel;
 while (to > from && to < from + n);
 memcpy(in, model + from, (size_t)n * sizeof *in);
 model_splice(to, 0, in, n, 0);
 model_splice(to <= from ? from + n : from, n, NULL, 0, 0);
 nundo = 0;                          /* the two steps are not undone here */
}

static void model_undo(void)
{
 Step *s;

 if (!nundo)
  return;
 s = &undo[--nundo];
 model_splice(s->y, s->n_new, s->old, s->n_old, 0);
}

/* Every built text that stands is found; no line gets a number that is not
   its own; no number is on two lines. */
static int model_check(int edit)
{
 static int seen[BUILT_LINES + 1];
 int i, got, before = fails;

 memset(seen, 0, sizeof seen);
 for (i = 0; i < nmodel; i++)
 {
  got = wpe_now_to_built("p", &TEXT, i + 1);
  if (model[i].id <= BUILT_LINES)
  {
   CHECK(got == model[i].id, "edit %d: line %d has text %d, got %d",
         edit, i + 1, model[i].id, got);
   NOW(model[i].id, i + 1);
  }
  else
   CHECK(got == WPE_BUILT_NONE || got == model[i].built,
         "edit %d: newer line %d got %d, is %d", edit, i + 1, got,
         model[i].built);
  if (got > 0)
  {
   CHECK(!seen[got], "edit %d: built %d on two lines", edit, got);
   seen[got] = 1;
  }
 }
 return(fails == before);
}

static void test_random_edits_keep_the_map(void)
{
 int e, i, what, kept = 0;

 srand(1);
 wpe_built_forget_all();
 for (i = 0; i < BUILT_LINES; i++)
 {
  model[i].id = model[i].built = i + 1;
  rows[i] = row_of(i + 1);
 }
 nmodel = nrows = BUILT_LINES;
 next_id = BUILT_LINES;
 nundo = 0;
 wpe_built_add("p", &TEXT);
 for (e = 0; e < EDITS; e++)
 {
  what = rand() % 10;
  if (nmodel < 20 || what >= 7)
   model_undo();
  else if (nmodel > MODEL_MAX || what == 0)
   model_replace(1 + rand() % 6, 0);
  else if (what == 1)
   model_replace(0, 1 + rand() % 3);
  else if (what == 2)
   model_replace(1, 1);
  else if (what == 3)
   model_replace(1 + rand() % 5, 1 + rand() % 5);
  else if (what == 4)
   model_move();
  else
   model_replace(1, 1 + rand() % 2);
  if (rand() % 4 == 0 && !model_check(e))
   break;
  if (e % 997 == 0)
   for (i = 0; i < nmodel; i++)
    kept += model[i].id <= BUILT_LINES;
 }
 model_check(EDITS);
 CHECK(kept > 100, "the run kept too few built lines to judge: %d", kept);
}

/* ---- what a notice costs on a long text ---- */

#define LONG_LINES 100000

static double seconds(void)
{
 struct timespec t;

 clock_gettime(CLOCK_MONOTONIC, &t);
 return((double)t.tv_sec + (double)t.tv_nsec / 1e9);
}

/* Printed, not judged: machines differ. */
static void report_cost(void)
{
 Row r = line("x = 1;"), blank = line("");
 double t0, take, letter, enter, ask;
 char s[ROW_MAX];
 int i;

 wpe_built_forget_all();
 for (i = 0; i < LONG_LINES; i++)
 {
  snprintf(s, sizeof s, "line %d;", i);
  rows[i] = line(s);
 }
 nrows = LONG_LINES;
 t0 = seconds();
 wpe_built_add("p", &TEXT);
 take = seconds() - t0;
 rows[50] = r;
 t0 = seconds();
 for (i = 0; i < 1000000; i++)
  wpe_built_moved("p", &TEXT, 50, 1, 1);
 letter = (seconds() - t0) / 1000000;
 enter = 0;
 for (i = 0; i < 200; i++)
 {
  memmove(rows + 1, rows, (size_t)nrows * sizeof *rows);
  rows[0] = blank;
  nrows++;
  t0 = seconds();
  wpe_built_moved("p", &TEXT, 0, 0, 1);
  enter += seconds() - t0;
 }
 t0 = seconds();
 CHECK(wpe_built_to_now("p", &TEXT, LONG_LINES) == LONG_LINES + 200,
       "the long text");
 ask = seconds() - t0;
 printf("100000 lines: taking %.1f ms, a letter %.0f ns, Enter in the first"
        " line %.1f us, first question after %.1f ms\n", take * 1e3,
        letter * 1e9, enter / 200 * 1e6, ask * 1e3);
}

int main(void)
{
 test_the_line_edited_in_place_keeps_its_number();
 test_a_copy_above_itself_does_not_take_the_number();
 test_enter_at_the_start_of_two_lines();
 test_enter_in_a_line_keeps_the_first_half();
 test_a_deletion_undone();
 test_a_deletion_undone_then_the_line_edited();
 test_a_block_moved();
 test_a_lone_brace_is_not_taken_from_outside_its_gap();
 test_a_whole_file_replaced_with_three_lines_on_top();
 test_braces_put_back_the_other_way_round_do_not_cross();
 test_a_joined_line_gives_its_number_free();
 test_lines_indented_anew_with_one_put_in();
 test_two_windows_on_one_file();
 test_a_wrapped_line_is_one_line();
 test_rows_changed_without_a_notice_are_found_by_text();
 test_a_closed_window_keeps_its_places();
 test_forty_sources();
 test_a_source_newer_than_the_start_is_not_known();
 test_an_allocation_that_fails();
 test_random_edits_keep_the_map();
 report_cost();
 wpe_built_forget_all();
 printf("test_built_lines_unit: %s\n", fails ? "FAIL" : "PASS");
 return(fails != 0);
}
