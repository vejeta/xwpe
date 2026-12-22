/* test_ai_loop.c -- how an agent run notices that it goes round in circles.
 *
 * A pure read repeated with nothing written is skipped and counted, a write
 * or a command makes the same read new again, a command is never skipped but
 * prints "same output" when it printed it before with no write between, the
 * run is stuck at the fourth call in a row or the sixth of ten, and eight
 * reads without a write earn one nudge per fifteen calls.
 */
#include <stdio.h>
#include <string.h>

#include "linebuf.h"
#include "../we_ai_loop.h"

static int fail;

static void check(int cond, const char *what)
{
 if (cond) return;
 printf("FAIL: %s\n", what);
 fail++;
}

/* A read of a file whose state the caller knows (and it has not changed). */
static enum wpe_ai_loop_verdict look(struct wpe_ai_loop *l, const char *arg)
{
 return wpe_ai_loop_begin_read(l, WPE_AI_LOOP_LOOK, "read_file", arg, NULL, 1);
}

static int command(struct wpe_ai_loop *l, const char *cmd, const char *out)
{
 wpe_ai_loop_begin(l, WPE_AI_LOOP_COMMAND, "run_command", cmd);
 return wpe_ai_loop_end(l, WPE_AI_LOOP_COMMAND, out, strlen(out), 0);
}

static void write_ok(struct wpe_ai_loop *l, const char *path)
{
 wpe_ai_loop_begin(l, WPE_AI_LOOP_WRITE, "apply_patch", path);
 wpe_ai_loop_end(l, WPE_AI_LOOP_WRITE, "(written)", 9, 1);
}

static void test_reads(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 check(look(&l, "a.c") == WPE_AI_LOOP_RUN, "the first read runs");
 check(look(&l, "a.c") == WPE_AI_LOOP_SKIP, "the same read again is skipped");
 check(look(&l, "  a.c ") == WPE_AI_LOOP_SKIP, "white space does not make a read new");
 check(look(&l, "b.c") == WPE_AI_LOOP_RUN, "another argument runs");
 write_ok(&l, "a.c");
 check(look(&l, "a.c") == WPE_AI_LOOP_RUN, "a write makes the read new again");
 command(&l, "make", "ok");
 check(look(&l, "a.c") == WPE_AI_LOOP_RUN, "a command makes the read new again");
 check(look(&l, "a.c") == WPE_AI_LOOP_SKIP, "and then it repeats");
}

static void test_recent_window(void)
{
 struct wpe_ai_loop l;
 char arg[8];
 int i;
 wpe_ai_loop_init(&l);
 look(&l, "first");
 for (i = 0; i < WPE_AI_LOOP_RECENT; i++) {
  snprintf(arg, sizeof arg, "f%d", i);
  look(&l, arg);
 }
 check(look(&l, "first") == WPE_AI_LOOP_RUN, "a read older than the last six runs again");
}

static void test_long_arguments(void)
{
 struct wpe_ai_loop l;
 char a[WPE_AI_LOOP_SIG_CHARS + 40], b[WPE_AI_LOOP_SIG_CHARS + 40];
 wpe_ai_loop_init(&l);
 memset(a, 'x', sizeof a); a[sizeof a - 1] = 0;
 memset(b, 'x', sizeof b); b[sizeof b - 1] = 0;
 b[WPE_AI_LOOP_SIG_CHARS + 10] = 'y';
 look(&l, a);
 check(look(&l, b) == WPE_AI_LOOP_RUN, "a read's signature holds every character: a long path and its range differ");
 wpe_ai_loop_init(&l);
 check(command(&l, a, "same") == 0, "a long command prints something new");
 check(command(&l, b, "same") == 1, "a command differing past 300 characters is one call: its output is named");
}

/* A read whose state the caller cannot give runs every time and is judged by what it prints. */
static void test_unknown_state(void)
{
 struct wpe_ai_loop l;
 int ago;
 wpe_ai_loop_init(&l);
 check(wpe_ai_loop_begin_read(&l, WPE_AI_LOOP_LOOK, "grep", "foo", NULL, 0) == WPE_AI_LOOP_RUN, "a search runs");
 wpe_ai_loop_end(&l, WPE_AI_LOOP_LOOK, "a.c:1: foo", 10, 0);
 check(wpe_ai_loop_begin_read(&l, WPE_AI_LOOP_LOOK, "grep", "foo", NULL, 0) == WPE_AI_LOOP_RUN,
       "the same search runs again, never answered from memory");
 ago = wpe_ai_loop_end(&l, WPE_AI_LOOP_LOOK, "a.c:1: foo", 10, 0);
 check(ago == 1, "and printing the same is named, one call back");
 wpe_ai_loop_begin_read(&l, WPE_AI_LOOP_LOOK, "grep", "foo", NULL, 0);
 check(wpe_ai_loop_end(&l, WPE_AI_LOOP_LOOK, "a.c:1: foo\nb.c:2: foo", 20, 0) == 0,
       "a search that finds more is new: a file changed");
 wpe_ai_loop_begin_read(&l, WPE_AI_LOOP_LOOK, "grep", "bar", NULL, 0);
 check(wpe_ai_loop_end(&l, WPE_AI_LOOP_LOOK, "a.c:1: foo\nb.c:2: foo", 20, 0) == 0,
       "another search that prints the same text is not a repeat");
 wpe_ai_loop_init(&l);
 wpe_ai_loop_begin_read(&l, WPE_AI_LOOP_LOOK, "list_dir", "d", NULL, 0);
 wpe_ai_loop_end(&l, WPE_AI_LOOP_LOOK, "x", 1, 0);
 command(&l, "touch d/y", "");
 wpe_ai_loop_begin_read(&l, WPE_AI_LOOP_LOOK, "list_dir", "d", NULL, 0);
 check(wpe_ai_loop_end(&l, WPE_AI_LOOP_LOOK, "x", 1, 0) == 0, "after a command the same listing is new");
 wpe_ai_loop_init(&l);
 check(wpe_ai_loop_begin(&l, WPE_AI_LOOP_WEB, "web_fetch", "http://h/") == WPE_AI_LOOP_RUN, "a page is fetched");
 check(wpe_ai_loop_begin(&l, WPE_AI_LOOP_WEB, "web_fetch", "http://h/") == WPE_AI_LOOP_SKIP,
       "and a repeat of it is still answered from memory");
}

static void test_commands(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 check(command(&l, "make test", "FAIL 1") == 0, "the first run prints something new");
 check(command(&l, "make test", "FAIL 1") == 1, "the same output is named, one call back");
 check(command(&l, "make test", "FAIL 2") == 0, "other output is new");
 write_ok(&l, "a.c");
 check(command(&l, "make test", "FAIL 2") == 0, "no repeat across a write");
 check(command(&l, "make test", "FAIL 2") == 1, "but again with none");
}

static void test_edit_test_cycle(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 write_ok(&l, "a.c");
 command(&l, "make test", "FAIL");
 write_ok(&l, "a.c");
 check(command(&l, "make test", "FAIL") == 0, "edit, test, edit, test is not a repeat");
 check(!wpe_ai_loop_stuck(&l), "and the run is not stuck");
}

static void test_stuck(void)
{
 struct wpe_ai_loop l;
 int i;
 wpe_ai_loop_init(&l);
 for (i = 1; i <= WPE_AI_LOOP_STUCK_RUN; i++) {
  look(&l, "same");
  check(wpe_ai_loop_stuck(&l) == (i == WPE_AI_LOOP_STUCK_RUN), "stuck at the fourth call in a row, not before");
 }
 wpe_ai_loop_init(&l);
 look(&l, "a"); look(&l, "b");
 for (i = 0; i < 4; i++) { look(&l, "a"); look(&l, "b"); look(&l, "c"); look(&l, "d"); }
 check(wpe_ai_loop_stuck(&l), "six counted repeats among the last ten stick the run");
}

/* Two repeats, then a new read, again and again: never three counted repeats
 * in a row, so only "six of the last ten" can end the run, and it does, on
 * the ninth call (counted: calls 2, 3, 5, 6, 8, 9). */
static void test_stuck_six_of_ten(void)
{
 static const char *calls[] = { "a", "a", "a", "n1", "a", "a", "n2", "a", "a", "n3" };
 struct wpe_ai_loop l;
 int i;
 wpe_ai_loop_init(&l);
 for (i = 0; i < 9; i++) {
  look(&l, calls[i]);
  check(wpe_ai_loop_stuck(&l) == (i == 8), "six counted of the last ten, and not before");
 }
}

/* A read of the file @path as the caller sees it: the state it looked at
 * (@stamp) and the text it showed. */
static int file_read(struct wpe_ai_loop *l, const char *arg, const char *path,
                     unsigned long stamp, const char *text)
{
 if (wpe_ai_loop_begin_read(l, WPE_AI_LOOP_LOOK, "read_file", arg, path, stamp) == WPE_AI_LOOP_SKIP)
  return -1;
 return wpe_ai_loop_end(l, WPE_AI_LOOP_LOOK, text, strlen(text), 0);
}

static void test_changed_file_is_read_again(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 check(file_read(&l, "a.c", "/w/a.c", 11, "one") == 0, "the first read shows new text");
 check(file_read(&l, "a.c", "/w/a.c", 11, "one") == -1, "the same file in the same state is skipped");
 check(file_read(&l, "a.c", "/w/a.c", 12, "two") == 0, "a file changed since is read again, not skipped");
 check(file_read(&l, "a.c", "/w/a.c", 12, "two") == -1, "and then it repeats");
}

static void test_same_text_under_another_range(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 check(file_read(&l, "a.c", "/w/a.c", 5, "x\ny\n") == 0, "the whole file is new");
 check(file_read(&l, "a.c:1-50", "/w/a.c", 5, "x\ny\n") == 1,
       "another range that shows the same text is named, one call back");
 check(file_read(&l, "a.c:1-60", "/w/a.c", 5, "x\ny\n") == 1, "and again");
 check(file_read(&l, "a.c:1-70", "/w/a.c", 5, "x\ny\n") == 1, "and again");
 check(wpe_ai_loop_stuck(&l), "the original and three repeats stick the run");
}

static void test_a_file_read_in_parts_is_not_a_loop(void)
{
 struct wpe_ai_loop l;
 char arg[24], text[24];
 int i, again = 0;
 wpe_ai_loop_init(&l);
 for (i = 0; i < 12; i++) {
  snprintf(arg, sizeof arg, "big.c:%d-%d", i * 200 + 1, i * 200 + 200);
  snprintf(text, sizeof text, "lines %d", i);
  again += file_read(&l, arg, "/w/big.c", 9, text);
  check(!wpe_ai_loop_stuck(&l), "parts that differ are honest work");
 }
 check(again == 0, "no part is named a repeat");
}

static void test_another_file_with_the_same_text_is_not_a_repeat(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 file_read(&l, "a.c", "/w/a.c", 1, "(empty)");
 check(file_read(&l, "b.c", "/w/b.c", 2, "(empty)") == 0, "two files that print the same are two reads");
}

static void test_a_write_makes_the_same_text_new(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 file_read(&l, "a.c", "/w/a.c", 3, "x");
 wpe_ai_loop_note_write(&l);
 check(file_read(&l, "a.c:1-9", "/w/a.c", 3, "x") == 0, "after a write the same text counts as new");
}

static void test_output_nobody_saw(void)
{
 struct wpe_ai_loop l;
 wpe_ai_loop_init(&l);
 wpe_ai_loop_begin(&l, WPE_AI_LOOP_COMMAND, "Bash", "make");
 check(wpe_ai_loop_end(&l, WPE_AI_LOOP_COMMAND, NULL, 0, 0) == 0, "a command with no output seen");
 wpe_ai_loop_begin(&l, WPE_AI_LOOP_COMMAND, "Bash", "make");
 check(wpe_ai_loop_end(&l, WPE_AI_LOOP_COMMAND, NULL, 0, 0) == 0,
       "two commands whose output nobody saw are not called the same");
}

static void test_nudge(void)
{
 struct wpe_ai_loop l;
 char arg[8];
 int i, said = 0;
 wpe_ai_loop_init(&l);
 for (i = 0; i < WPE_AI_LOOP_READS - 1; i++) {
  snprintf(arg, sizeof arg, "f%d", i);
  look(&l, arg);
  check(!wpe_ai_loop_wants_nudge(&l), "no nudge before eight reads");
 }
 look(&l, "f7");
 check(wpe_ai_loop_wants_nudge(&l), "the eighth read earns the nudge");
 for (i = 0; i < WPE_AI_LOOP_WINDOW - 1; i++) {
  snprintf(arg, sizeof arg, "g%d", i);
  look(&l, arg);
  said += wpe_ai_loop_wants_nudge(&l);
 }
 check(said == 0, "not said again within fifteen calls");
 look(&l, "h");
 check(wpe_ai_loop_wants_nudge(&l), "said again after fifteen");
 wpe_ai_loop_init(&l);
 write_ok(&l, "a.c");
 for (i = 0; i < WPE_AI_LOOP_READS + 2; i++) {
  snprintf(arg, sizeof arg, "f%d", i);
  look(&l, arg);
 }
 check(!wpe_ai_loop_wants_nudge(&l), "a write in the window means no nudge");
}

int main(void)
{
 test_reads();
 test_recent_window();
 test_long_arguments();
 test_commands();
 test_edit_test_cycle();
 test_stuck();
 test_stuck_six_of_ten();
 test_unknown_state();
 test_changed_file_is_read_again();
 test_same_text_under_another_range();
 test_a_file_read_in_parts_is_not_a_loop();
 test_another_file_with_the_same_text_is_not_a_repeat();
 test_a_write_makes_the_same_text_new();
 test_output_nobody_saw();
 test_nudge();
 if (fail) {
  printf("%d failed\n", fail);
  return 1;
 }
 printf("ok\n");
 return 0;
}
