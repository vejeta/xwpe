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

static enum wpe_ai_loop_verdict look(struct wpe_ai_loop *l, const char *arg)
{
 return wpe_ai_loop_begin(l, WPE_AI_LOOP_LOOK, "read_file", arg);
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
 check(look(&l, b) == WPE_AI_LOOP_SKIP, "only the first 300 characters make the signature");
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
 test_nudge();
 if (fail) {
  printf("%d failed\n", fail);
  return 1;
 }
 printf("ok\n");
 return 0;
}
