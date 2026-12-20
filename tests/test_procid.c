/* test_procid.c -- unit test for the owner of process identity (we_procid.c).
 *
 * Covers what the journal asks of it: the start time of a process and the state the system gives
 * it, a pid that is gone, the Linux stat line read from its last parenthesis (planted lines, on
 * every system), and the boot words that are no id.  What each system must give is written per
 * system in procid_expect.h, never taken from the product, so a reader that is missing is red.
 *
 * The test includes we_procid.c itself: it reads the owner's pure functions, which are not
 * part of its header.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "../we_procid.c"
#include "procid_expect.h"
#include "test_watchdog.h"

#define WATCHDOG_S   30
#define NO_SUCH_PID  2147483646L

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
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

/** state_this_system_gives - The state a pid that runs has on this system: RUNNING where
    procid_expect.h says there is a reader, else UNKNOWN. */
static WpeProcidState state_this_system_gives(void)
{
	return PROCID_EXPECT_START ? WPE_PROCID_RUNNING : WPE_PROCID_UNKNOWN;
}

/** state_of_a_gone_pid - The state a pid that is gone has on this system. */
static WpeProcidState state_of_a_gone_pid(void)
{
	return PROCID_EXPECT_START ? WPE_PROCID_GONE : WPE_PROCID_UNKNOWN;
}

/** child_that_ended - The pid of a child that ended and was waited for, so it is in no table. */
static long child_that_ended(void)
{
	pid_t pid = fork();
	int st;

	if (pid == 0)
		_exit(0);
	if (pid < 0 || waitpid(pid, &st, 0) != pid)
		return -1;
	return (long)pid;
}

/* @scenario SC-procid-start */
static void test_this_process_has_a_start_time(void)
{
	WpeProcid me;
	WpeProcidStart own;
	char boot[WPE_PROCID_BOOT_MAX];

	wpe_procid_read((long)getpid(), &me);
	wpe_procid_own_start(&own);
	wpe_procid_boot(boot, sizeof boot);
	printf("procid: shape=%d start=%llu state=%d boot=%s\n", me.start.shape, me.start.value, (int)me.state, boot);
	chk("this process is in the table where the system has a reader", me.state, state_this_system_gives());
	chk_true("it has a start time exactly where the system has a reader", (me.start.value != 0) == (PROCID_EXPECT_START != 0));
	chk_true("the start of this editor for its record is the same", own.value == me.start.value && own.shape == me.start.shape);
	chk("two reads of one process agree", wpe_procid_same_start(&me.start, &own), PROCID_EXPECT_START ? 1 : WPE_PROCID_NOT_COMPARED);
	own.value = me.start.value + 1;
	chk("a start one tick later is another process", wpe_procid_same_start(&me.start, &own), PROCID_EXPECT_START ? 0 : WPE_PROCID_NOT_COMPARED);
	own.value = 0;
	chk("an unknown start is not compared", wpe_procid_same_start(&me.start, &own), WPE_PROCID_NOT_COMPARED);
	own.value = me.start.value + 1;
	own.shape = (char)(me.start.shape + 1);
	chk("a start of another shape is not compared", wpe_procid_same_start(&me.start, &own), WPE_PROCID_NOT_COMPARED);
}

/* @scenario SC-procid-gone */
static void test_a_pid_that_is_gone_has_no_start_time(void)
{
	WpeProcid p;
	long reaped = child_that_ended();

	chk_true("a child was made and waited for", reaped > 0);
	wpe_procid_read(reaped, &p);
	chk("a child that was waited for is gone", p.state, state_of_a_gone_pid());
	chk("and has no start time", (long)p.start.value, 0);
	wpe_procid_read(NO_SUCH_PID, &p);
	chk("a pid nobody has is gone", p.state, state_of_a_gone_pid());
	chk("and has no start time either", (long)p.start.value, 0);
	wpe_procid_read(0, &p);
	chk("pid 0 is no process", p.state, WPE_PROCID_GONE);
	wpe_procid_read(-5, &p);
	chk("a negative pid is no process", p.state, WPE_PROCID_GONE);
	chk("and has no start time", (long)p.start.value, 0);
}

/** stat_line - A planted line of /proc/PID/stat: pid, @comm in parentheses, @state, then 18 fields, then field 22. */
static void stat_line(char *out, size_t n, const char *comm, char state, const char *start)
{
	snprintf(out, n, "4242 (%s) %c 1 4242 4242 0 -1 4194560 100 0 0 0 1 2 0 0 20 0 1 0 %s 123456 789 18446744073709551615 1 1 0\n",
	         comm, state, start);
}

/** parsed - Parse @line; the state and start it gives, or the answer 0 with the start 0. */
static int parsed(const char *line, WpeProcidState *state, unsigned long long *start)
{
	*state = WPE_PROCID_UNKNOWN;
	*start = 0;
	return procid_parse_stat(line, state, start);
}

/* @scenario SC-procid-stat-line */
static void test_the_linux_stat_line_is_read_from_its_last_parenthesis(void)
{
	char line[512];
	WpeProcidState state;
	unsigned long long start;

	stat_line(line, sizeof line, "bash", 'R', "5555");
	chk("a plain line parses", parsed(line, &state, &start), 1);
	chk("its state is running", state, WPE_PROCID_RUNNING);
	chk("its start is field 22", (long)start, 5555);
	stat_line(line, sizeof line, "a) Z b", 'S', "777");
	chk("a name with a parenthesis and a letter parses", parsed(line, &state, &start), 1);
	chk("the letter in the name is not the state", state, WPE_PROCID_RUNNING);
	chk("the fields count from the last parenthesis", (long)start, 777);
	stat_line(line, sizeof line, "my prog (v2)", 'R', "31337");
	chk("a name with spaces and parentheses parses", parsed(line, &state, &start), 1);
	chk("its start is field 22", (long)start, 31337);
	stat_line(line, sizeof line, "x", 'Z', "99");
	chk("a zombie parses", parsed(line, &state, &start), 1);
	chk("a zombie has ended", state, WPE_PROCID_ENDED);
	chk("and keeps its start", (long)start, 99);
	stat_line(line, sizeof line, "x", 'X', "98");
	chk("a dead process parses", parsed(line, &state, &start), 1);
	chk("a dead process has ended", state, WPE_PROCID_ENDED);
	stat_line(line, sizeof line, "x", 'D', "97");
	chk("a process waiting on the disk runs", parsed(line, &state, &start) ? (long)state : -1, WPE_PROCID_RUNNING);
	chk("a line with no parenthesis gives nothing", parsed("4242 bash R 1 2 3\n", &state, &start), 0);
	chk("a line cut before field 22 gives nothing", parsed("4242 (bash) R 1 4242 4242 0 -1\n", &state, &start), 0);
	chk("a line that ends at the name gives nothing", parsed("4242 (bash)", &state, &start), 0);
	chk("an empty line gives nothing", parsed("", &state, &start), 0);
	chk("and no start", (long)start, 0);
}

/** other - Do the boot words @a and @b tell two boots? */
static int other(const char *a, const char *b)
{
	return wpe_procid_other_boot(a, b);
}

/* @scenario SC-procid-boot-words */
static void test_a_boot_word_that_is_not_an_id_never_tells_another_boot(void)
{
	static const char *const words[] = { "1111-aaaa", "2222-bbbb", WPE_PROCID_NO_BOOT, "" };
	size_t a, b;
	char what[96];

	for (a = 0; a < sizeof words / sizeof words[0]; a++)
		for (b = 0; b < sizeof words / sizeof words[0]; b++) {
			snprintf(what, sizeof what, "boot words '%s' and '%s'", words[a], words[b]);
			chk(what, other(words[a], words[b]), a < 2 && b < 2 && a != b);
		}
}

int main(void)
{
	test_watchdog_case("test_procid (which process a pid is now): a step never finished", WATCHDOG_S);
	test_this_process_has_a_start_time();
	test_a_pid_that_is_gone_has_no_start_time();
	test_the_linux_stat_line_is_read_from_its_last_parenthesis();
	test_a_boot_word_that_is_not_an_id_never_tells_another_boot();
	if (fails)
		printf("%d FAILED\n", fails);
	else
		printf("all passed\n");
	return fails ? 1 : 0;
}
