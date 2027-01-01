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
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "../we_procid.c"
#include "child_state.h"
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
	own.value = me.start.value + PROCID_EXPECT_OTHER_STEP;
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
	chk("a process whose main thread alone ended parses",
	    parsed("4242 (x) Z 1 4242 4242 0 -1 4194560 100 0 0 0 1 2 0 0 20 0 3 0 99 123456 789\n", &state, &start), 1);
	chk("and runs", state, WPE_PROCID_RUNNING);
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

#define TRIES_WANTED    3                 /* the design: a moving boot time is read three times, then given up */
#define PLANT_PID       77L
#define PLANT_ROW_LEN   100
#define PLANT_BOOT_S    1700000000LL
#define PLANT_BOOT_US   250000LL
#define PLANT_UP_S      5LL
#define PLANT_UP_US     500000LL          /* the process started 5.5 s after the boot */
#define PLANT_UP_VALUE  5500000ULL
#define CLOCK_STEP_S    3600LL
#define WALL_START_S    1797629696LL
#define WALL_START_US   236098LL
#define WALL_START_VALUE 1797629696236098ULL

/** plant - Fill @r as a reader would after one good attempt at the row of @pid. */
static void plant(WpePlatformProcRow *r, long pid, long long start_s, long long start_us, long long boot_s, long long boot_us)
{
	memset(r, 0, sizeof *r);
	r->answer = WPE_PLATFORM_PROC_ROW;
	r->pid = pid;
	r->got_len = PLANT_ROW_LEN;
	r->want_len = PLANT_ROW_LEN;
	r->start_s = start_s;
	r->start_us = start_us;
	r->boot_s = boot_s;
	r->boot_us = boot_us;
}

/** plant_uptime - A row of a kernel that keeps the uptime at fork, @shift seconds after the boot's own. */
static void plant_uptime(WpePlatformProcRow *r, long long shift)
{
	plant(r, PLANT_PID, PLANT_BOOT_S + PLANT_UP_S + shift, PLANT_UP_US + PLANT_BOOT_US, PLANT_BOOT_S + shift, PLANT_BOOT_US);
}

/** from_row - What the owner makes of @r for a table of @shape, for pid PLANT_PID. */
static WpeProcid from_row(int shape, const WpePlatformProcRow *r)
{
	WpeProcid p;

	procid_from_row(shape, PLANT_PID, r, &p);
	return p;
}

/** start_of - The start @v of shape letter @shape, as a value. */
static WpeProcidStart start_of(char shape, unsigned long long v)
{
	WpeProcidStart s;

	s.shape = shape;
	s.value = v;
	return s;
}

/* @scenario SC-procid-uptime-start */
static void test_a_start_kept_as_uptime_does_not_move_with_the_clock(void)
{
	WpePlatformProcRow a, b;
	WpeProcid pa, pb;
	WpeProcidStart one, two;
	int shapes[2], i;
	char letters[2] = { PROCID_LETTER_FREEBSD, PROCID_LETTER_OPENBSD };

	shapes[0] = WPE_PLATFORM_PROC_KINFO_UPTIME;
	shapes[1] = WPE_PLATFORM_PROC_KINFO_UPTIME_CUT;
	for (i = 0; i < 2; i++) {
		plant_uptime(&a, 0);
		plant_uptime(&b, CLOCK_STEP_S);
		pa = from_row(shapes[i], &a);
		pb = from_row(shapes[i], &b);
		chk("an uptime start is the time since the boot", (long)pa.start.value, (long)PLANT_UP_VALUE);
		chk("the process is running", pa.state, WPE_PROCID_RUNNING);
		chk("its shape is its letter", pa.start.shape, letters[i]);
		chk("a step of the clock that moves the boot time moves the start with it", (long)pb.start.value, (long)pa.start.value);
	}
	plant(&a, PLANT_PID, WALL_START_S, WALL_START_US, PLANT_BOOT_S, PLANT_BOOT_US);
	plant(&b, PLANT_PID, WALL_START_S, WALL_START_US, PLANT_BOOT_S + CLOCK_STEP_S, PLANT_BOOT_US);
	pa = from_row(WPE_PLATFORM_PROC_KINFO2_WALL, &a);
	pb = from_row(WPE_PLATFORM_PROC_KINFO2_WALL, &b);
	chk_true("a wall clock start is the clock as written", pa.start.value == WALL_START_VALUE);
	chk_true("and the boot time is not part of it", pb.start.value == WALL_START_VALUE);
	chk("its shape is n", pa.start.shape, PROCID_LETTER_NETBSD);
	pa = from_row(WPE_PLATFORM_PROC_KINFO_WALL, &a);
	chk_true("the macOS shape reads it alike", pa.start.value == WALL_START_VALUE && pa.start.shape == PROCID_LETTER_MACOS);
	one = start_of(PROCID_LETTER_OPENBSD, PLANT_UP_VALUE);
	two = start_of(PROCID_LETTER_OPENBSD, PLANT_UP_VALUE + 1);
	chk("OpenBSD reads one process one microsecond apart: the same", wpe_procid_same_start(&one, &two), 1);
	chk("and the other way", wpe_procid_same_start(&two, &one), 1);
	two.value = PLANT_UP_VALUE + 2;
	chk("two microseconds apart is another process", wpe_procid_same_start(&one, &two), 0);
	one.shape = PROCID_LETTER_FREEBSD;
	two.shape = PROCID_LETTER_FREEBSD;
	two.value = PLANT_UP_VALUE + 1;
	chk("FreeBSD has no slack", wpe_procid_same_start(&one, &two), 0);
}

/** refused_row - A planted row of the kind @why: 0 refused, 1 short, 2 of another pid. */
static void refused_row(WpePlatformProcRow *r, int why)
{
	plant_uptime(r, 0);
	if (why == 0)
		r->answer = WPE_PLATFORM_PROC_REFUSED;
	if (why == 1)
		r->got_len = r->want_len - 1;
	if (why == 2)
		r->pid = PLANT_PID + 1;
}

/** arm_seam - Arm the seams @fault (NULL for none) for this run. */
static void arm_seam(const char *fault)
{
	chk("the seams are read", wpe_test_seams_begin_from("test_procid", "1", fault, NULL), 0);
}

/* @scenario SC-procid-refused */
static void test_a_read_the_system_refuses_is_unknown(void)
{
	WpePlatformProcRow r;
	WpeProcid p;
	int why;
	static const char *const names[] = { "a refused call", "a short answer", "the row of another pid" };
	WpeProcid me;

	for (why = 0; why < 3; why++) {
		refused_row(&r, why);
		p = from_row(WPE_PLATFORM_PROC_KINFO_UPTIME, &r);
		chk(names[why], p.state, WPE_PROCID_UNKNOWN);
		chk("and no start", (long)p.start.value, 0);
	}
	plant(&r, PLANT_PID, PLANT_BOOT_S, PLANT_BOOT_US, PLANT_BOOT_S, PLANT_BOOT_US);
	p = from_row(WPE_PLATFORM_PROC_KINFO_UPTIME, &r);
	chk("a start that is not above the boot time", p.state, WPE_PROCID_UNKNOWN);
	chk("has no start", (long)p.start.value, 0);
	plant(&r, PLANT_PID, PLANT_BOOT_S - PLANT_UP_S, PLANT_BOOT_US, PLANT_BOOT_S, PLANT_BOOT_US);
	p = from_row(WPE_PLATFORM_PROC_KINFO_UPTIME, &r);
	chk("a start before the boot time", p.state, WPE_PROCID_UNKNOWN);
	chk_true("is no start, not a wrapped number", p.start.value == 0);
	plant(&r, PLANT_PID, 0, 0, 0, 0);
	p = from_row(WPE_PLATFORM_PROC_KINFO2_WALL, &r);
	chk("a wall clock start of 0", p.state, WPE_PROCID_UNKNOWN);
	chk("is no start", (long)p.start.value, 0);
	plant(&r, PLANT_PID, 0, 0, 0, 0);
	r.ended = 1;
	p = from_row(WPE_PLATFORM_PROC_KINFO2_WALL, &r);
	chk("a zombie that kept no start is still ended", p.state, WPE_PROCID_ENDED);
	chk("without a start", (long)p.start.value, 0);
	memset(&r, 0, sizeof r);
	r.answer = WPE_PLATFORM_PROC_GONE;
	p = from_row(WPE_PLATFORM_PROC_KINFO_UPTIME, &r);
	chk("a pid the table does not list is gone", p.state, WPE_PROCID_GONE);
	chk("with no start", (long)p.start.value, 0);
	arm_seam("procid-start-unknown:1");
	wpe_procid_read((long)getpid(), &me);
	chk("the seam makes this process unknown", me.state, WPE_PROCID_UNKNOWN);
	chk("with no start", (long)me.start.value, 0);
	arm_seam(NULL);
	wpe_procid_read((long)getpid(), &me);
	chk("and disarmed it is read again", me.state, state_this_system_gives());
}

static int planted_moves;
static int planted_calls;

/** planted_reader - A reader whose boot time moves under the first @planted_moves attempts. */
static void planted_reader(long pid, WpePlatformProcRow *row)
{
	planted_calls++;
	plant(row, pid, PLANT_BOOT_S + PLANT_UP_S + planted_calls, PLANT_UP_US + PLANT_BOOT_US, PLANT_BOOT_S, PLANT_BOOT_US);
	row->boot_moved = planted_calls <= planted_moves;
}

/** settled_with - Read PLANT_PID through a reader that moves the boot time @moves times; the state and start of what it settles on. */
static WpeProcid settled_with(int moves, int *settled)
{
	WpePlatformProcRow row;
	WpeProcid p;

	planted_moves = moves;
	planted_calls = 0;
	*settled = procid_read_settled(planted_reader, PLANT_PID, &row);
	procid_from_row(WPE_PLATFORM_PROC_KINFO_UPTIME, PLANT_PID, &row, &p);
	return p;
}

/* @scenario SC-procid-boot-moves */
static void test_a_boot_time_that_keeps_moving_gives_no_start(void)
{
	WpeProcid p;
	int settled;

	p = settled_with(TRIES_WANTED, &settled);
	chk("a boot time that moves at every try does not settle", settled, 0);
	chk("so the state is unknown", p.state, WPE_PROCID_UNKNOWN);
	chk("and the start is none", (long)p.start.value, 0);
	chk("it tried three times and no more", planted_calls, TRIES_WANTED);
	p = settled_with(TRIES_WANTED - 1, &settled);
	chk("a boot time that moves twice and then holds settles", settled, 1);
	chk("on the third try's start", (long)p.start.value, (long)(PLANT_UP_VALUE + TRIES_WANTED * PROCID_USEC_PER_S));
	chk("it stopped at the first row that held", planted_calls, TRIES_WANTED);
	p = settled_with(0, &settled);
	chk("a boot time that never moves is read once", planted_calls, 1);
	chk("and settles", settled, 1);
	chk("on the first row's start", (long)p.start.value, (long)(PLANT_UP_VALUE + PROCID_USEC_PER_S));
}

static int planted_execs;

/** reader_in_exec - A reader whose process replaces its program under the first @planted_execs attempts. */
static void reader_in_exec(long pid, WpePlatformProcRow *row)
{
	planted_calls++;
	plant(row, pid, PLANT_BOOT_S + PLANT_UP_S, PLANT_UP_US + PLANT_BOOT_US, PLANT_BOOT_S, PLANT_BOOT_US);
	row->in_exec = planted_calls <= planted_execs;
	if (row->in_exec)
		row->start_s = row->start_us = 0;
}

/** test_a_process_in_the_middle_of_an_exec_is_read_again - The system does not tell the start of a
 * process that is replacing its program (NetBSD): it is asked again, not taken for unknown. */
static void test_a_process_in_the_middle_of_an_exec_is_read_again(void)
{
	WpePlatformProcRow row;
	WpeProcid p;

	planted_execs = 2;
	planted_calls = 0;
	chk("the row settles", procid_read_settled(reader_in_exec, PLANT_PID, &row), 1);
	procid_from_row(WPE_PLATFORM_PROC_KINFO2_WALL, PLANT_PID, &row, &p);
	chk("the process runs", p.state, WPE_PROCID_RUNNING);
	chk_true("its start is known", p.start.value != 0);
	chk("it was read until the exec was over", planted_calls, planted_execs + 1);
	planted_execs = PROCID_EXEC_TRIES * PROCID_BOOT_TRIES;
	planted_calls = 0;
	(void)procid_read_settled(reader_in_exec, PLANT_PID, &row);
	chk("an exec that does not end is not waited for without end", planted_calls, PROCID_EXEC_TRIES);
}

/** boot_word_is_this_systems - Is @boot what procid_expect.h says this system gives: a real id, or the word of no id? */
static int boot_word_is_this_systems(const char *boot)
{
	int is_id = boot[0] != '\0' && strcmp(boot, WPE_PROCID_NO_BOOT) != 0;

	if (procid_expect_boot_is_id())
		return is_id;
	return strcmp(boot, WPE_PROCID_NO_BOOT) == 0;
}

/* @scenario SC-procid-boot-errno */
static void test_a_boot_id_that_cannot_be_read_now_is_not_a_missing_one(void)
{
	char boot[WPE_PROCID_BOOT_MAX];

	chk_true("a kernel that does not know the name has no boot id", strcmp(procid_boot_from_errno(ENOENT), WPE_PROCID_NO_BOOT) == 0);
	chk_true("a kernel that cannot say yet (the random pool is not seeded) is not without one", strcmp(procid_boot_from_errno(ENXIO), "") == 0);
	chk_true("no memory is not a missing id either", strcmp(procid_boot_from_errno(ENOMEM), "") == 0);
	chk_true("nor is any other failure", strcmp(procid_boot_from_errno(EINVAL), "") == 0);
	chk("neither word tells another boot from an id", other("", "1111-aaaa") || other("1111-aaaa", WPE_PROCID_NO_BOOT), 0);
	arm_seam("procid-boot-unknown:1");
	wpe_procid_boot(boot, sizeof boot);
	chk_true("the seam makes the boot word empty", boot[0] == '\0');
	arm_seam(NULL);
	wpe_procid_boot(boot, sizeof boot);
	chk_true("and disarmed it is read again, in this system's form", boot_word_is_this_systems(boot));
}

/* @scenario SC-procid-shapes */
static void test_a_start_of_another_shape_is_never_compared(void)
{
	static const char *const letters = "fnom";
	WpeProcid me;
	WpeProcidStart recorded;
	char word[WPE_PROCID_START_MAX], digits[WPE_PROCID_START_MAX];
	int i, same_prefix;

	wpe_procid_read((long)getpid(), &me);
	snprintf(digits, sizeof digits, "%llu", me.start.value != 0 ? me.start.value : 4242ULL);
	chk("the bare word is a start", wpe_procid_start_take(digits, &recorded), 0);
	chk("of no letter", recorded.shape, 0);
	same_prefix = PROCID_EXPECT_SHAPE == '\0' && PROCID_EXPECT_START;
	chk("it is compared only where the system's own start is bare", wpe_procid_same_start(&recorded, &me.start),
	    same_prefix ? 1 : WPE_PROCID_NOT_COMPARED);
	for (i = 0; i < 4; i++) {
		snprintf(word, sizeof word, "%c%s", letters[i], digits);
		chk("a lettered word is a start", wpe_procid_start_take(word, &recorded), 0);
		chk("it keeps its letter", recorded.shape, letters[i]);
		chk("and its number", (long)recorded.value, (long)strtoull(digits, NULL, 10));
		chk("it is compared only with a start of the same letter", wpe_procid_same_start(&recorded, &me.start),
		    PROCID_EXPECT_START && PROCID_EXPECT_SHAPE == letters[i] ? 1 : WPE_PROCID_NOT_COMPARED);
	}
}

/* What an editor with no reader for its system wrote: the bare 0.  Beside a reader of any shape
   it is no start, so a record from before the update never tells "another program". */
/* @scenario SC-procid-shapes */
static void test_a_record_from_before_the_reader_is_never_another_program(void)
{
	static const int tables[] = { WPE_PLATFORM_PROC_KINFO_UPTIME, WPE_PLATFORM_PROC_KINFO2_WALL,
	                              WPE_PLATFORM_PROC_KINFO_UPTIME_CUT, WPE_PLATFORM_PROC_KINFO_WALL };
	WpePlatformProcRow row;
	WpeProcid now;
	WpeProcidStart recorded;
	size_t i;

	plant(&row, PLANT_PID, WALL_START_S, WALL_START_US, PLANT_BOOT_S, PLANT_BOOT_US);
	chk("the old record's word is a start", wpe_procid_start_take("0", &recorded), 0);
	for (i = 0; i < sizeof tables / sizeof tables[0]; i++) {
		now = from_row(tables[i], &row);
		chk_true("the reader gives a start now", now.start.value != 0);
		chk("the old record is not compared with it", wpe_procid_same_start(&recorded, &now.start), WPE_PROCID_NOT_COMPARED);
	}
}

/** word_is_no_start - Is @word refused as a start? */
static int word_is_no_start(const char *word)
{
	WpeProcidStart s;

	return wpe_procid_start_take(word, &s) == -1;
}

/* @scenario SC-procid-start-word */
static void test_a_start_is_written_and_read_as_its_word(void)
{
	char word[WPE_PROCID_START_MAX];
	WpeProcidStart s, back;
	static const char shapes[] = { 0, 'f', 'n', 'o', 'm' };
	size_t i;

	for (i = 0; i < sizeof shapes; i++) {
		s = start_of(shapes[i], WALL_START_VALUE);
		chk("a start is written", wpe_procid_start_put(word, sizeof word, &s), 0);
		chk("the bare word has no letter, any other has its own", (word[0] >= '0' && word[0] <= '9') ? 0 : word[0], shapes[i]);
		chk("it is read back", wpe_procid_start_take(word, &back), 0);
		chk_true("to the same shape and number", back.shape == s.shape && back.value == s.value);
	}
	s = start_of('f', 0);
	chk("an unknown start of a shape is written", wpe_procid_start_put(word, sizeof word, &s), 0);
	chk_true("with its letter, so an older editor cannot read it", strcmp(word, "f0") == 0);
	s = start_of('x', 5);
	chk("a letter that is no shape is not written", wpe_procid_start_put(word, sizeof word, &s), -1);
	s = start_of('f', 5);
	chk("a word that does not fit is not written", wpe_procid_start_put(word, 2, &s), -1);
	chk_true("an empty word is no start", word_is_no_start(""));
	chk_true("a letter alone is no start", word_is_no_start("f"));
	chk_true("an unknown letter is no start", word_is_no_start("x12"));
	chk_true("two letters are no start", word_is_no_start("ff12"));
	chk_true("trailing text is no start", word_is_no_start("12x"));
	chk_true("a sign is no start", word_is_no_start("-1") && word_is_no_start("+1") && word_is_no_start("f-1"));
	chk_true("a space is no start", word_is_no_start("1 2") && word_is_no_start(" 1"));
	chk_true("a number that does not fit is no start", word_is_no_start("99999999999999999999999"));
	chk("the biggest number is a start", wpe_procid_start_take("18446744073709551615", &back), 0);
	chk_true("and it is kept whole", back.value == 18446744073709551615ULL);
}

#define READ_REPEATS      200
#define TICKS_APART       2
#define MS_PER_S          1000
#define TICK_MARGIN_MS    20
#define BOOT_UUID_LEN     36
#define BOOT_HEX32_LEN    32
#define UUID_DASH_FIRST   8
#define UUID_DASH_SECOND  13
#define UUID_DASH_THIRD   18
#define UUID_DASH_FOURTH  23
#define OPENBSD_CARRY     1ULL

/** child_that_waits - The pid of a live child that does nothing until it is killed, or -1. */
static long child_that_waits(void)
{
	pid_t pid = fork();

	if (pid == 0) {
		pause();
		_exit(0);
	}
	return pid < 0 ? -1 : (long)pid;
}

/** child_stop - End the child @pid this test made, and wait for it. */
static void child_stop(long pid)
{
	int st;

	if (pid <= 0)
		return;
	kill((pid_t)pid, SIGKILL);
	waitpid((pid_t)pid, &st, 0);
}

/** clock_ticks_per_second - The rate at which the system's start time counts: kern.clockrate hz on FreeBSD, else CLK_TCK. */
static long clock_ticks_per_second(void)
{
	long hz = sysconf(_SC_CLK_TCK);
#if defined(__FreeBSD__)
	struct clockinfo ci;
	size_t len = sizeof ci;

	if (sysctlbyname("kern.clockrate", &ci, &len, NULL, 0) == 0 && ci.hz > 0)
		hz = ci.hz;
#endif
	return hz > 0 ? hz : 100;
}

/** wait_two_ticks - Let the system's start clock move on by two of its ticks, with a margin. */
static void wait_two_ticks(void)
{
	long ms = (TICKS_APART * MS_PER_S + clock_ticks_per_second() - 1) / clock_ticks_per_second() + TICK_MARGIN_MS;

	poll(NULL, 0, (int)ms);
}

/** reads_agree - Do READ_REPEATS reads of @pid all say it runs, with the start @first? */
static int reads_agree(long pid, const WpeProcidStart *first)
{
	WpeProcid p;
	int i, bad = 0;

	for (i = 0; i < READ_REPEATS; i++) {
		wpe_procid_read(pid, &p);
		if (p.state != WPE_PROCID_RUNNING || p.start.value != first->value || p.start.shape != first->shape)
			bad++;
	}
	return bad;
}

/* @scenario SC-procid-start-stable */
static void test_the_start_time_is_the_same_at_every_read(void)
{
	WpeProcid me, kid;
	long child = child_that_waits();

	chk_true("a live child was made", child > 0);
	wpe_procid_read((long)getpid(), &me);
	wpe_procid_read(child, &kid);
	chk_true("this process has a start to repeat", me.start.value != 0 || !PROCID_EXPECT_START);
	if (PROCID_EXPECT_START) {
		chk("200 reads of this process give one start", reads_agree((long)getpid(), &me.start), 0);
		chk_true("the child has a start to repeat", kid.start.value != 0);
		chk("200 reads of a live child give one start", reads_agree(child, &kid.start), 0);
	}
	child_stop(child);
}

/* @scenario SC-procid-start-later */
static void test_a_process_started_later_has_another_start_time(void)
{
	WpeProcid me, kid;
	long child;

	wait_two_ticks();
	child = child_that_waits();
	chk_true("a live child was made", child > 0);
	wpe_procid_read((long)getpid(), &me);
	wpe_procid_read(child, &kid);
	chk("a process that started two ticks after this one is another process", wpe_procid_same_start(&me.start, &kid.start),
	    PROCID_EXPECT_START ? 0 : WPE_PROCID_NOT_COMPARED);
	chk("and this process is the same as itself", wpe_procid_same_start(&me.start, &me.start),
	    PROCID_EXPECT_START ? 1 : WPE_PROCID_NOT_COMPARED);
	child_stop(child);
}

/** boot_usec - The boot time as the test reads it itself, in microseconds, where the system keeps its start as uptime; else 0. */
static long long boot_usec(void)
{
#if defined(__FreeBSD__) || defined(__OpenBSD__)
	int mib[2] = { CTL_KERN, KERN_BOOTTIME };
	struct timeval tv;
	size_t len = sizeof tv;

	memset(&tv, 0, sizeof tv);
	if (sysctl(mib, 2, &tv, &len, NULL, 0) != 0)
		return 0;
	return (long long)tv.tv_sec * 1000000LL + tv.tv_usec;
#else
	return 0;
#endif
}

/** apart - The distance between two unsigned numbers. */
static unsigned long long apart(unsigned long long a, unsigned long long b)
{
	return a > b ? a - b : b - a;
}

/* @scenario SC-procid-start-table */
static void test_the_start_agrees_with_the_systems_own_table(void)
{
	WpeProcid kid;
	long child = child_that_waits();
	ChildWatch w;
	unsigned long long want;

	chk_true("a live child was made", child > 0);
	w = child_watch((pid_t)child);
	wpe_procid_read(child, &kid);
	chk_true("the system's own table gives the child a start", w.has_start || !PROCID_EXPECT_START);
	if (PROCID_EXPECT_START) {
		want = (unsigned long long)(w.start - boot_usec());
		chk_true("the product's start is the table's start less the boot time where the table adds it",
		         apart(kid.start.value, want) <= (PROCID_EXPECT_SHAPE == 'o' ? OPENBSD_CARRY : 0));
	}
	child_stop(child);
}

/** hex_digit - Is @c a lower-case hex digit? */
static int hex_digit(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

/** boot_has_form - Is @boot written in the form procid_expect.h says this system gives? */
static int boot_has_form(const char *boot)
{
	size_t i, len = strlen(boot);

	if (PROCID_EXPECT_BOOT == PROCID_BOOT_NONE)
		return strcmp(boot, WPE_PROCID_NO_BOOT) == 0;
	if (PROCID_EXPECT_BOOT == PROCID_BOOT_HEX32) {
		for (i = 0; i < len; i++)
			if (!hex_digit(boot[i]))
				return 0;
		return len == BOOT_HEX32_LEN;
	}
	if (len != BOOT_UUID_LEN)
		return 0;
	for (i = 0; i < len; i++) {
		int dash = i == UUID_DASH_FIRST || i == UUID_DASH_SECOND || i == UUID_DASH_THIRD || i == UUID_DASH_FOURTH;
		if (dash ? boot[i] != '-' : !hex_digit(boot[i]))
			return 0;
	}
	return 1;
}

/* @scenario SC-procid-boot-form */
static void test_the_boot_id_has_this_systems_form_and_is_the_same_at_every_read(void)
{
	char first[WPE_PROCID_BOOT_MAX], again[WPE_PROCID_BOOT_MAX];
	int i, differ = 0;

	wpe_procid_boot(first, sizeof first);
	chk_true("the boot word has this system's form", boot_has_form(first));
	for (i = 0; i < READ_REPEATS; i++) {
		wpe_procid_boot(again, sizeof again);
		if (strcmp(first, again) != 0)
			differ++;
	}
	chk("200 reads give one boot word", differ, 0);
}

/** test_an_id_many_machines_share_is_no_id - What is taken as a machine's id: 32 hex digits that are not all one. */
static void test_an_id_many_machines_share_is_no_id(void)
{
	char id[WPE_PROCID_MACHINE_MAX];
	static const char *const none[] = {
		"", "-", "uninitialized", "00000000000000000000000000000000", "ffffffffffffffffffffffff" "ffffffff",
		"00000000-0000-0000-0000-000000000000", "0123456789abcdef0123456789abcde", "0123456789abcdef0123456789abcdef0",
		"0123456789abcdef0123456789abcdeg", "\n"
	};
	size_t i;

	for (i = 0; i < sizeof none / sizeof none[0]; i++)
		chk_true(none[i][0] ? none[i] : "(empty)", wpe_procid_machine_take(none[i], id, sizeof id) != 0);
	chk_true("32 digits are an id", wpe_procid_machine_take("0123456789abcdef0123456789abcdef\n", id, sizeof id) == 0 &&
		 strcmp(id, "0123456789abcdef0123456789abcdef") == 0);
	chk_true("a uuid has its dashes taken out and its letters lowered",
		 wpe_procid_machine_take("01234567-89AB-CDEF-0123-456789ABCDEF", id, sizeof id) == 0 &&
		 strcmp(id, "0123456789abcdef0123456789abcdef") == 0);
	chk_true("32 digits with one that differs are an id", wpe_procid_machine_take("00000000000000000000000000000001", id, sizeof id) == 0);
}

/* NetBSD shows its host uuid to root alone.  A machine without a name offers no review after a kill. */
static void test_the_user_can_tell_this_machine_where_a_call_names_it(void)
{
	char id[WPE_PROCID_MACHINE_MAX], again[WPE_PROCID_MACHINE_MAX];

	if (WPE_PLATFORM_BOOT_FILE)
		return;
	wpe_procid_machine(id, sizeof id);
	wpe_procid_machine(again, sizeof again);
	chk_true("the machine has an id for an ordinary user", id[0] != '\0');
	chk_true("it is the same id each time", strcmp(id, again) == 0);
}

/** test_a_pid_namespace_other_than_the_first_is_part_of_the_boot_word - Another namespace is a world of its own. */
static void test_a_pid_namespace_other_than_the_first_is_part_of_the_boot_word(void)
{
	char tag[WPE_PROCID_BOOT_MAX];

	wpe_procid_pidns_tag("pid:[4026531836]", tag, sizeof tag);
	chk_true("the first namespace of the boot has no tag", tag[0] == '\0');
	wpe_procid_pidns_tag("pid:[4026532001]", tag, sizeof tag);
	chk_true("another one is its inode", strcmp(tag, "4026532001") == 0);
	wpe_procid_pidns_tag("", tag, sizeof tag);
	chk_true("no namespace has none", tag[0] == '\0');
	wpe_procid_pidns_tag("net:[4026532001]", tag, sizeof tag);
	chk_true("a name of another kind is none", tag[0] == '\0');
	wpe_procid_pidns_tag("pid:[40x]", tag, sizeof tag);
	chk_true("a name with no number is none", tag[0] == '\0');
	chk("one boot, two worlds: the id is the same", wpe_procid_other_boot("0123/pid:[4026532001]", "0123"), 0);
	chk("they are two worlds", wpe_procid_other_world("0123/pid:[4026532001]", "0123"), 1);
	chk("the same world is one", wpe_procid_other_world("0123/pid:[4026532001]", "0123/pid:[4026532001]"), 0);
	chk("two ids are two boots", wpe_procid_other_boot("0124/pid:[4026532001]", "0123"), 1);
	chk("and not two worlds", wpe_procid_other_world("0124/pid:[4026532001]", "0123"), 0);
	chk("a word that is no id is never another world", wpe_procid_other_world("-", "0123/pid:[1]"), 0);
}

/* @scenario SC-procid-group-ended */
static void test_the_group_and_the_threads_are_read_from_the_stat_line(void)
{
	const char *ended = "7 (a) R 1) Z 1 42 7 0 -1 4 0 0 0 0 0 0 0 0 20 0 1 0 900 0";
	const char *threads = "7 (a) Z 1 42 7 0 -1 4 0 0 0 0 0 0 0 0 20 0 2 0 900 0";
	const char *runs = "7 (Z) S 1 42 7 0 -1 4 0 0 0 0 0 0 0 0 20 0 1 0 900 0";
	long group = 0;
	int gone = 0;

	chk("a whole line is read", procid_parse_member(ended, &group, &gone), 1);
	chk("its group", group, 42);
	chk("one that has ended", gone, 1);
	chk("a line of two threads is read", procid_parse_member(threads, &group, &gone), 1);
	chk("an ended main thread beside a running one is no end", gone, 0);
	chk("a line of one that runs is read", procid_parse_member(runs, &group, &gone), 1);
	chk("it has not ended", gone, 0);
	chk("a cut line is not read", procid_parse_member("7 (a) Z 1 42 7", &group, &gone), 0);
}

#if defined(__linux__) || WPE_PLATFORM_GROUP_ROWS
#define MEMBER_STEP_MS 5

/** member_of - A child in the group @pgid (0: a group of its own) that runs until it is killed. */
static pid_t member_of(pid_t pgid)
{
	pid_t pid = fork();

	if (pid == 0) {
		for (;;)
			pause();
	}
	setpgid(pid, pgid ? pgid : pid);
	return pid;
}

/** until_ended - Kill @pid and wait until it has ended, without waiting for it: it stays in the table. */
static void until_ended(pid_t pid)
{
	kill(pid, SIGKILL);
	while (!child_pid_ended(pid))
		poll(NULL, 0, MEMBER_STEP_MS);
}

#ifdef __linux__
static void *runs_on(void *unused)
{
	(void)unused;
	for (;;)
		pause();
	return NULL;
}

/** member_whose_main_thread_ended - A child, a group of its own, whose other thread runs on. */
static pid_t member_whose_main_thread_ended(void)
{
	pid_t pid = fork();
	pthread_t t;

	if (pid == 0) {
		if (pthread_create(&t, NULL, runs_on, NULL) != 0)
			_exit(1);
		pthread_exit(NULL);
	}
	setpgid(pid, pid);
	return pid;
}
#endif

/* A group is ended when members are in the table and none of them runs. */
/* @scenario SC-procid-group-ended */
static void test_a_group_is_ended_only_when_nobody_of_it_runs(void)
{
	pid_t a = member_of(0), b = member_of(a);
	long runs = 0;

	chk("both run", wpe_procid_group_ended(a, &runs, 0), 0);
	chk_true("one of them is noted", runs == a || runs == b);
	until_ended(a);
	runs = a;
	chk("the noted one has ended, the other runs", wpe_procid_group_ended(a, &runs, 0), 0);
	chk("and is noted now", runs, b);
	until_ended(b);
	chk("both have ended, nobody waited", wpe_procid_group_ended(a, &runs, 0), 1);
	chk("and none is noted", runs, 0);
	runs = getpid();
	chk("a note of a process of another group keeps nothing", wpe_procid_group_ended(a, &runs, 0), 1);
	arm_seam("procid-start-unknown:1");
	chk("a table that cannot be read says nobody has ended", wpe_procid_group_ended(a, &runs, 0), 0);
	arm_seam(NULL);
	waitpid(a, NULL, 0);
	waitpid(b, NULL, 0);
	/* A system that lists the members of a group vouches for an empty list; a walk over a table does not. */
	chk("a group with no member left", wpe_procid_group_ended(a, &runs, 0), WPE_PLATFORM_GROUP_ROWS);
	chk("nor is the group of no number", wpe_procid_group_ended(0, &runs, 0), 0);

#ifdef __linux__
	/* Only Linux shows the main thread's end as the process's state. */
	pid_t odd = member_whose_main_thread_ended();

	while (!child_pid_ended(odd))
		poll(NULL, 0, MEMBER_STEP_MS);
	chk("a process whose main thread alone ended runs", wpe_procid_group_ended(odd, &runs, 0), 0);
	kill(odd, SIGKILL);
	waitpid(odd, NULL, 0);
#endif
}

/* A member that does not count (the helper kept beside a command): a group
 * holding only it has ended, one with another member that runs has not. */
/* @scenario SC-procid-group-ended */
static void test_a_group_holding_only_the_excepted_member_has_ended(void)
{
	pid_t kept = member_of(0), other = member_of(kept);
	long runs = 0;

	chk("another member runs beside the excepted one", wpe_procid_group_ended(kept, &runs, kept), 0);
	chk("and it is the one noted", runs, other);
	until_ended(other);
	chk("the other has ended, the excepted one runs", wpe_procid_group_ended(kept, &runs, kept), 1);
	chk("nothing is excepted: the group runs", wpe_procid_group_ended(kept, &runs, 0), 0);
	waitpid(other, NULL, 0);
	runs = 0;
	chk("only the excepted one is left", wpe_procid_group_ended(kept, &runs, kept), 1);
	kill(kept, SIGKILL);
	waitpid(kept, NULL, 0);
}
#else
static void test_a_group_is_ended_only_when_nobody_of_it_runs(void)
{
	long runs = 0;

	chk("no reader of a group here, so nothing is said to have ended", wpe_procid_group_ended((long)getpgrp(), &runs, 0), 0);
}
static void test_a_group_holding_only_the_excepted_member_has_ended(void)
{
}
#endif

#ifdef __linux__
#define TAGGED_MAX      8
#define TAG_WAIT_S      "60"

/** started_with - A child in a group of its own, started with the one word @word (none for NULL);
 * returns when its program runs. */
static pid_t started_with(const char *word)
{
	char *argv[] = { "sleep", TAG_WAIT_S, NULL };
	char *env[] = { (char *)word, NULL };
	int gone[2];
	pid_t pid;
	char byte;

	if (pipe(gone) != 0 || fcntl(gone[1], F_SETFD, FD_CLOEXEC) != 0)
		exit(2);
	pid = fork();
	if (pid == 0) {
		setpgid(0, 0);
		execve("/bin/sleep", argv, env);
		_exit(1);
	}
	setpgid(pid, pid);
	close(gone[1]);
	while (read(gone[0], &byte, 1) < 0 && errno == EINTR)
		;
	close(gone[0]);
	return pid;
}

/** found_among - Is @pid one of the @n numbers? */
static int found_among(const long *pids, int n, pid_t pid)
{
	while (n > 0)
		if (pids[--n] == (long)pid)
			return 1;
	return 0;
}

/* A program is known by the whole word it was started with, and by no other. */
static void test_only_the_exact_word_a_program_was_started_with_names_it(void)
{
	char tag[64];
	long pids[TAGGED_MAX];
	pid_t with, without, longer, shorter;
	struct timespec from, to;
	int n;

	snprintf(tag, sizeof tag, "XWPE_START=%ld.1.7", (long)getpid());
	with = started_with(tag);
	without = started_with(NULL);
	snprintf(tag, sizeof tag, "XWPE_START=%ld.1.70", (long)getpid());
	longer = started_with(tag);
	snprintf(tag, sizeof tag, "XWPE_START=%ld.1.", (long)getpid());
	shorter = started_with(tag);
	snprintf(tag, sizeof tag, "XWPE_START=%ld.1.7", (long)getpid());

	clock_gettime(CLOCK_MONOTONIC, &from);
	n = wpe_procid_tagged(tag, 0, pids, TAGGED_MAX);
	clock_gettime(CLOCK_MONOTONIC, &to);
	printf("one walk: %.2f ms\n", (to.tv_sec - from.tv_sec) * 1e3 + (to.tv_nsec - from.tv_nsec) / 1e6);
	chk("one program carries the word", n, 1);
	chk_true("and it is the one started with it", found_among(pids, n, with));
	chk("a program started with no environment does not", wpe_procid_carries(without, tag), 0);
	chk("nor one with a longer word", wpe_procid_carries(longer, tag), 0);
	chk("nor one with a shorter word", wpe_procid_carries(shorter, tag), 0);
	chk("the editor itself is never named", wpe_procid_carries(getpid(), tag), 0);
	chk("nor the first process", wpe_procid_carries(1, tag), 0);
	chk("the group left out is left out", wpe_procid_tagged(tag, with, pids, TAGGED_MAX), 0);
	chk("no room, no number", wpe_procid_tagged(tag, 0, pids, 0), 0);
	until_ended(with);
	chk("one that has ended and waits is not named", wpe_procid_tagged(tag, 0, pids, TAGGED_MAX), 0);
	waitpid(with, NULL, 0);
	kill(without, SIGKILL);
	kill(longer, SIGKILL);
	kill(shorter, SIGKILL);
	waitpid(without, NULL, 0);
	waitpid(longer, NULL, 0);
	waitpid(shorter, NULL, 0);
}
#else
static void test_only_the_exact_word_a_program_was_started_with_names_it(void)
{
	long pids[1];

	chk("no walk here, so nothing is named", wpe_procid_tagged("XWPE_START=1.1.1", 0, pids, 1), 0);
}
#endif

int main(void)
{
	test_watchdog_case("test_procid (which process a pid is now): a step never finished", WATCHDOG_S);
	test_a_pid_namespace_other_than_the_first_is_part_of_the_boot_word();
	test_an_id_many_machines_share_is_no_id();
	test_the_user_can_tell_this_machine_where_a_call_names_it();
	test_this_process_has_a_start_time();
	test_a_pid_that_is_gone_has_no_start_time();
	test_the_linux_stat_line_is_read_from_its_last_parenthesis();
	test_a_boot_word_that_is_not_an_id_never_tells_another_boot();
	test_a_start_kept_as_uptime_does_not_move_with_the_clock();
	test_a_read_the_system_refuses_is_unknown();
	test_a_boot_time_that_keeps_moving_gives_no_start();
	test_a_process_in_the_middle_of_an_exec_is_read_again();
	test_a_boot_id_that_cannot_be_read_now_is_not_a_missing_one();
	test_a_start_of_another_shape_is_never_compared();
	test_a_record_from_before_the_reader_is_never_another_program();
	test_a_start_is_written_and_read_as_its_word();
	test_the_group_and_the_threads_are_read_from_the_stat_line();
	test_a_group_is_ended_only_when_nobody_of_it_runs();
	test_a_group_holding_only_the_excepted_member_has_ended();
	test_only_the_exact_word_a_program_was_started_with_names_it();
	test_the_start_time_is_the_same_at_every_read();
	test_a_process_started_later_has_another_start_time();
	test_the_start_agrees_with_the_systems_own_table();
	test_the_boot_id_has_this_systems_form_and_is_the_same_at_every_read();
	if (fails)
		printf("%d FAILED\n", fails);
	else
		printf("all passed\n");
	return fails ? 1 : 0;
}
