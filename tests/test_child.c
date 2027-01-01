/* test_child.c -- unit test for the editor's children's owner (we_child.c).
 * Links we_child.c and we_fdloop.c only; no editor -- always runs.
 *
 * Real children, a SIGCHLD handler that reaps as the editor's does, and the
 * editor's own fd loop: every end is reported once, from the loop, with the
 * child's own status, however many children end at once; a child that
 * ignores SIGTERM is killed after the grace, and the end returns at once
 * while the loop keeps serving its timers; a signal after the end, or
 * between the reap and the report, reaches nobody; a released child leaves
 * no callback or slot and is still followed and ended with the editor; what
 * a group leaves running keeps its record until a look finds nothing; a
 * group the editor did not start is never signalled; a full table or a full
 * loop starts nothing;
 * the whole group is ended, not only the shell; a wait started inside one
 * child's report gets the next child's end.  The waits are the loop's own, bounded; the alarm turns a hang
 * into a failure.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#ifdef __linux__
# include <stddef.h>
# include <sys/syscall.h>
# include <linux/filter.h>
# include <linux/seccomp.h>
# include <sched.h>
# include <sys/mount.h>
#endif
#ifdef F_GETPATH
# include <sys/param.h>   /* MAXPATHLEN: the room F_GETPATH writes into */
#endif
/* The interposer below needs glibc's ELF symbol interposition and its
 * openpty prototype; the configure fact that names glibc's header says
 * where that holds. */
#if defined(HAVE_PTY_H)
# include <pty.h>
# include "interpose.h"
#endif

#include "../we_child.h"
#include "../we_fdloop.h"
#include "seam_arm.h"
#define TEST_WANT_CHILD_STATE   /* the process table, for "has it ended" and "is it reaped" */
#include "test_watchdog.h"
#include "testdir.h"

extern char **environ;  /* the sandbox child's environment; macOS's unistd.h does not declare it */

#define HANG_SECONDS       30
#define ROWS_FD_TABLE      1024  /* the hard descriptor limit the rows run under */
#define MANY_WATCHED       16
#define MANY_UNWATCHED     4     /* ending together with the watched: twenty */
#define FD_LOOP_FILL_MAX   120  /* more than the loop has room for */
#define FD_SCAN_MAX        256   /* descriptors counted for a leak */
#define DID_NOT_END        "did not end"
#define NOT_STARTED        "not started"
#define LOOP_SLICE_MS      20
#define SLACK_BASE_MS      700   /* the loop's slack on an unloaded machine */
#define SLACK_MS           test_scaled_ms(SLACK_BASE_MS)   /* a wait's slack on a loaded machine */
/* An upper bound on "soon after" stays unscaled: scaled, it would let a late
 * end pass for an on-time one. */
#define SLACK_BOUND_MS     SLACK_BASE_MS
#define END_RETURNS_MS     50    /* wpe_child_end must not wait */
#define TIMER_DUE_MS       100   /* a timer set before the end */
#define QUICK_STARTS       20
#define HELD_STARTS        (2 * WPE_CHILD_MAX + 1)   /* one more than the owner has records */
#define CHANCE_MS          1000  /* how long starts are made with nothing holding them */
#define NO_SUCH_PROGRAM    "/nonexistent/xwpe-test-no-such-program"
#define EXEC_FAILED_EXIT   1     /* the child's exit when exec fails */
#define EARLY_EXIT         7
#define READ_PID_MAX       32
#define MS_PER_S           1000L
#define NS_PER_MS          1000000L
/* A child that ignores SIGTERM, and says so (its pid) once it does. */
#define DEAF_TO_TERM       "trap '' TERM; echo $$; sleep 30"
/* A shell that ends at SIGTERM, and a member of its group that does not and
 * says its pid once it ignores it: a pid said before the trap would let the
 * polite signal end a member the row takes for deaf. */
#define MEMBER_DEAF_TO_TERM "(trap '' TERM; exec sh -c 'echo $$; exec sleep 30') & wait"
/* A child on a pty: says "tty" when 0, 1 and 2 all are its terminal. */
#define PTY_PROBE          "test -t 0 && test -t 1 && test -t 2 && echo tty"
#define PTY_PROBE_SAYS     "tty\n"
#define DETACHED_GARBAGE   0xA5  /* what a freed owner's memory may hold */
/* Says whether descriptor %d (the program's side of a pty) is a terminal in
 * this process, and whether %d (the editor's master) is open at all. */
#define SIDE_PTY_PROBE \
 "if test -t %d; then s=held; else s=not; fi; " \
 "if { true >&%d; } 2>/dev/null; then m=master; else m=; fi; echo $s$m"
#define SIDE_PTY_HELD      "held"
#define SIDE_PTY_NOT_HELD  "not"
#define SIDE_PTY_SCRIPT_MAX 256
#define SIDE_PTY_NAME_MAX  64
#define NO_SUCH_DIR        "/nonexistent/xwpe-test-no-such-dir"
#define NO_SUCH_DIR_END    "/xwpe-test-no-such-dir"   /* its last name: what a fitted folder keeps */
#define SAID_FAILED_EXIT   127   /* the child named why it could not run */
#define TTY_PROBE_ARG      "--tty-probe"
#define TTY_WAIT_MS        test_scaled_ms(3000)
#define TTY_SAYS_FAILED    "cannot give the test child a terminal: "
#define TTY_SAYS_WITHOUT   "the test child runs without a controlling terminal: "
#define TTY_TAKEN_REASON   "Operation not permitted"
#define DEAD_FD            200   /* a descriptor number nothing opens */
/* A child that holds its pty as its controlling terminal until it is ended. */
#define TTY_HOLDER_SCRIPT  "echo up; sleep 30"
#define HOLDER_SAYS        "up"
/* A session's leader that writes and ends at once. */
#define LAST_WORDS         "last words"
#define LAST_WORDS_SCRIPT  "echo " LAST_WORDS
#define LAST_WORDS_WAIT_MS 300   /* it has ended: what is there is there */
/* A shell that starts a sleeper in its group, says its pid, and waits. */
#define BACKGROUND_SLEEPER "sleep 30 & echo $!; wait"
/* A child that ends after the first one's report has begun to wait. */
#define LATER_SCRIPT       "sleep 0.3; exit 4"
#define LATER_EXIT         4
#define LATER_WHAT         "the later child"
#define NESTED_WAIT_MS     5000

/* The owner's seam for the one case live slots cannot make (we_child.c, in
 * builds with WPE_CHILD_MECHANICS_TEST): every free record it keeps for
 * children whose owner let go looks in use (1), or is given back (0). */
void wpe_child_detached_fill_for_test(int fill);
/* The same, for the records of groups: every free one looks like a group whose
 * leader runs, whose end was asked, or that was killed (1), or they are dropped (0). */
void wpe_child_rest_fill_for_test(int fill);
/* The same, for groups of one policy that something was left running of, no end asked. */
void wpe_child_rest_fill_left_for_test(int fill, int policy);
/* Called by a start once its child runs and before the child has its slot. */
extern void (*wpe_child_forked_for_test)(pid_t pid);
/* Every open record of a group traced with where it is in its life (led, left,
 * ending, killed) when @say, and counted. */
int wpe_child_rest_census_for_test(int say);

static int fails;
static pid_t read_pid(int fd);
static void until_gone(pid_t pid);
static void reap_if_left(pid_t pid);
static int open_fds(void);
static void kill_known(pid_t pid);
static void kill_group_known(pid_t id);

/* A name the system's terminal calls say for every pty while a row sets it:
 * what a mount namespace's other instance of the terminal filesystem does
 * (the name leads to another terminal than the one just made).  The
 * executable's own definitions come before the library's in the lookup, so
 * the owner's calls reach these, which pass to the library's and then say
 * the name. */
#if defined(HAVE_PTY_H)
static const char *fake_tty_name;

int openpty(int *master, int *slave, char *name, const struct termios *tio,
            const struct winsize *ws)
{
	int (*real)(int *, int *, char *, const struct termios *,
	            const struct winsize *);
	int r;
	WPE_HOOK_GUARD(openpty);

	real = WPE_REAL(openpty);
	r = real(master, slave, name, tio, ws);

	if (r == 0 && name && fake_tty_name)
		strcpy(name, fake_tty_name);
	return r;
}

int ttyname_r(int fd, char *buf, size_t n)
{
	int (*real)(int, char *, size_t);
	WPE_HOOK_GUARD(ttyname_r);

	real = WPE_REAL(ttyname_r);
	if (!fake_tty_name)
		return real(fd, buf, n);
	if (strlen(fake_tty_name) >= n)
		return ERANGE;
	strcpy(buf, fake_tty_name);
	return 0;
}

WPE_HOOK_TWIN_TTYNAME_R
#endif /* HAVE_PTY_H */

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

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long)ts.tv_sec * MS_PER_S + ts.tv_nsec / NS_PER_MS;
}

/* What the callbacks saw, per child. */
typedef struct {
	WpeChild c;
	int calls;
	int status;
	int how;
	long at_ms;
} Run;

static void on_ended(WpeChild *c, int status, int how, void *data)
{
	Run *r = data;

	chk_true("the callback gets its own child", c == &r->c);
	chk("pid is 0 when the end is reported", c->pid, 0);
	r->calls++;
	r->status = status;
	r->how = how;
	r->at_ms = now_ms();
}

static char said[256];
/* Every line said since the row emptied it, one per line: a start that finds
 * the table full says so, and the leftover its program leaves says its own
 * line later, which would hide it in `said`. */
static char said_log[2048];

static void on_say(const char *line)
{
	size_t used = strlen(said_log);

	snprintf(said, sizeof said, "%s", line);
	if (used + strlen(line) + 2 < sizeof said_log)
		snprintf(said_log + used, sizeof said_log - used, "%s\n", line);
}

/* Run the loop until every run in @runs has been called back, or @ms. */
static void loop_until_ended(Run *runs, int n, long ms)
{
	long deadline = now_ms() + ms;
	int i, left;

	for (;;) {
		left = 0;
		for (i = 0; i < n; i++)
			left += runs[i].calls == 0;
		if (!left || now_ms() >= deadline)
			return;
		wpe_fd_poll(LOOP_SLICE_MS);
	}
}

static void spec_sh(WpeChildSpec *spec, char **argv, const char *script)
{
	memset(spec, 0, sizeof *spec);
	spec->rest = WPE_CHILD_REST_USERS;
	spec->reach = WPE_CHILD_REACH_GROUP;
	argv[0] = "sh";
	argv[1] = "-c";
	argv[2] = (char *)script;
	argv[3] = NULL;
	spec->argv = argv;
	spec->io = WPE_CHILD_IO_PIPES;
	spec->group = WPE_CHILD_OWN_SESSION;
	spec->stdin_null = 1;
	spec->stderr_to_stdout = 1;
	spec->what = "the test child";
}

static int start_sh(Run *r, const char *script)
{
	WpeChildSpec spec;
	char *argv[4];

	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, script);
	return wpe_child_start(&spec, &r->c, on_ended, r);
}

static void close_ends(Run *r)
{
	if (r->c.out_fd >= 0)
		close(r->c.out_fd);
	r->c.out_fd = WPE_CHILD_NO_FD;
}

/* Wait, reaping nothing, until the child @type and @id name has ended. */
static void until_one_exited(idtype_t type, id_t id)
{
	siginfo_t info;

	while (waitid(type, id, &info, WEXITED | WNOWAIT) < 0 && errno == EINTR)
		;
}

static void until_exited(pid_t pid)
{
	until_one_exited(P_PID, (id_t)pid);
}

static int exit_code(int status)
{
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* 1: sixteen children and four more processes end at the same moment
 * (SIGCHLD held until all twenty have exited): each owner gets its own
 * child's exit code.  @scenario SC-debug-58 */
static void test_twenty_children_ending_at_once_each_report_their_status(void)
{
	static Run runs[MANY_WATCHED];
	char script[64];
	pid_t other[MANY_UNWATCHED];
	sigset_t saved;
	int i;

	WpeChildSignalBlock(&saved);
	for (i = 0; i < MANY_WATCHED; i++) {
		snprintf(script, sizeof script, "exit %d", i + 1);
		chk("start", start_sh(&runs[i], script), 0);
	}
	for (i = 0; i < MANY_UNWATCHED; i++) {
		other[i] = fork();
		if (other[i] == 0)
			_exit(0);
	}
	for (i = 0; i < MANY_WATCHED; i++)
		until_exited(runs[i].c.pid);
	for (i = 0; i < MANY_UNWATCHED; i++)
		until_exited(other[i]);
	WpeChildSignalRestore(&saved);
	loop_until_ended(runs, MANY_WATCHED, SLACK_MS);
	for (i = 0; i < MANY_WATCHED; i++) {
		chk("called back once", runs[i].calls, 1);
		chk("its own exit code", exit_code(runs[i].status), i + 1);
		chk("ended, status known", runs[i].how, WPE_CHILD_ENDED);
		close_ends(&runs[i]);
	}
	/* The owner's reaper takes only the children it follows: the four the
	   test forked are the test's to wait for. */
	for (i = 0; i < MANY_UNWATCHED; i++)
		chk("an unwatched process is left for its own wait",
		    waitpid(other[i], NULL, WNOHANG) == other[i], 1);
}

/* 2: a child that ignores SIGTERM is killed after the grace; the callback
 * comes with SIGKILL's status, measured by the loop's own clock. */
static void test_a_child_that_ignores_sigterm_is_killed_after_the_grace(void)
{
	static Run r;
	long t0, took;

	chk("start", start_sh(&r, DEAF_TO_TERM), 0);
	chk_true("it said it is deaf to SIGTERM", read_pid(r.c.out_fd) > 0);
	t0 = now_ms();
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, WPE_CHILD_END_GRACE_MS + SLACK_MS);
	took = r.at_ms - t0;
	chk("called back", r.calls, 1);
	chk_true("killed by SIGKILL",
	         WIFSIGNALED(r.status) && WTERMSIG(r.status) == SIGKILL);
	chk_true("not before the grace", took >= WPE_CHILD_END_GRACE_MS);
	chk_true("soon after the grace",
	         took < WPE_CHILD_END_GRACE_MS + SLACK_BOUND_MS);
	close_ends(&r);
}

static int timer_fired;
static long timer_at;

static void on_timer(void *data)
{
	(void)data;
	timer_fired = 1;
	timer_at = now_ms();
}

/* 3: wpe_child_end returns at once, and a timer set before it fires on
 * time while the child is still being ended; a second end takes the next
 * step (SIGKILL) now. */
static void test_end_returns_at_once_and_the_loop_keeps_running(void)
{
	static Run r;
	long t0, t1, deadline;

	chk("start", start_sh(&r, DEAF_TO_TERM), 0);
	chk_true("it said it is deaf to SIGTERM", read_pid(r.c.out_fd) > 0);
	timer_fired = 0;
	t0 = now_ms();
	wpe_timer_add(TIMER_DUE_MS, 0, on_timer, NULL);
	wpe_child_end(&r.c, SIGTERM);
	t1 = now_ms();
	chk_true("wpe_child_end returns at once", t1 - t0 < END_RETURNS_MS);
	deadline = t0 + TIMER_DUE_MS + SLACK_MS;
	while (!timer_fired && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk("the timer fired", timer_fired, 1);
	chk_true("on time", timer_at - t0 < TIMER_DUE_MS + SLACK_BOUND_MS);
	chk("the child is still being ended", r.calls, 0);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("a second end kills it now", r.calls, 1);
	close_ends(&r);
}

/* One start of a program that does not exist: the child ends a moment after
 * the fork, at times before the parent has given it its slot.  Its end is
 * reported all the same, with the exit code of a command that could not run. */
static void start_one_that_cannot_run(Run *r)
{
	WpeChildSpec spec;
	char *argv[4];

	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, NULL);
	argv[0] = NO_SUCH_PROGRAM;
	argv[1] = NULL;
	chk("start", wpe_child_start(&spec, &r->c, on_ended, r), 0);
	loop_until_ended(r, 1, SLACK_MS);
	chk("called back, a program that cannot run", r->calls, 1);
	chk("could not run", exit_code(r->status), EXEC_FAILED_EXIT);
	close_ends(r);
}

/* One start of a shell that ends at once with a code of its own. */
static void start_one_that_ends_at_once(Run *r)
{
	chk("start", start_sh(r, "exit 7"), 0);
	loop_until_ended(r, 1, SLACK_MS);
	chk("called back", r->calls, 1);
	chk("its exit code", exit_code(r->status), EARLY_EXIT);
	close_ends(r);
}

/* 4: a child that ends before it could be watched still reports its end:
 * SIGCHLD is held across the start.  Each start waits between the fork and
 * the slot until its child has ended, so without that hold every one of them
 * loses its end.  No descriptor is left open by any of them. */
static void test_a_child_that_ends_before_it_has_its_slot_reports_its_end(void)
{
	static Run r;
	int i, before = open_fds();

	wpe_child_forked_for_test = until_exited;
	for (i = 0; i < HELD_STARTS; i++)
		start_one_that_cannot_run(&r);
	start_one_that_ends_at_once(&r);
	wpe_child_forked_for_test = NULL;
	chk("no descriptor is left open", open_fds(), before);
}

/* The same as the user has it, with nothing holding a start: the child ends
 * in that gap or behind it, as it comes.  A second of them, so that a loaded
 * machine makes fewer and does not take longer. */
static void test_a_child_that_ends_at_once_reports_its_end(void)
{
	static Run r;
	long until;
	int i;

	for (i = 0; i < QUICK_STARTS; i++)
		start_one_that_ends_at_once(&r);
	for (until = now_ms() + CHANCE_MS; now_ms() < until;)
		start_one_that_cannot_run(&r);
}

/* 5: once the end is reported, a signal reaches nobody. */
static void test_signal_after_the_end_reaches_nobody(void)
{
	static Run r;

	chk("start", start_sh(&r, "exit 0"), 0);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("called back", r.calls, 1);
	chk("pid is 0", r.c.pid, 0);
	chk("no signal", wpe_child_signal(&r.c, SIGKILL), -1);
	close_ends(&r);
}

/* Run the loop for @ms, whatever comes. */
static void loop_for(long ms)
{
	long deadline = now_ms() + ms;

	while (now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
}

/* 5, the window: reaped by the handler, not yet reported by the loop.  Its
 * number may already be another process's, so nothing is sent to it; an end
 * asked for in that window sends nothing either, and the callback still
 * comes once, with the real status, and no "did not end" after it. */
static void test_signal_between_reap_and_report_reaches_nobody(void)
{
	static Run r;
	sigset_t saved;

	WpeChildSignalBlock(&saved);
	chk("start", start_sh(&r, "exit 0"), 0);
	until_exited(r.c.pid);
	WpeChildSignalRestore(&saved);          /* the handler reaps it here */
	chk_true("reaped, not yet reported", r.calls == 0 && r.c.pid > 0);
	chk("no signal to the group", wpe_child_signal(&r.c, SIGKILL), -1);
	chk("no signal to the pid", wpe_child_signal_pid(&r.c, SIGINT), -1);
	said[0] = '\0';
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("called back", r.calls, 1);
	chk("with its status", r.how, WPE_CHILD_ENDED);
	chk("its exit code", exit_code(r.status), 0);
	chk("the ladder is over", r.c.end_stage, WPE_CHILD_END_NONE);
	loop_for(WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS + SLACK_MS);
	chk("called back only once", r.calls, 1);
	chk_true("no \"did not end\"", strstr(said, DID_NOT_END) == NULL);
	close_ends(&r);
}

/* After wpe_child_release the callback never comes and the caller's record is
 * free, but the owner still follows the child: an end already asked goes on
 * on the ladder, the child is reaped by the owner (not left for a wait of the
 * caller's: a number nobody follows can be signalled after the system gave it
 * to another process, and the editor's own end cannot reach it), its group's
 * record is closed once nothing is left, and its slot is free again. */
static void test_release_leaves_no_callback_and_the_owner_still_follows_the_child(void)
{
	static Run r;
	static Run runs[WPE_CHILD_MAX];
	pid_t pid, released;
	int i;

	chk("start", start_sh(&r, DEAF_TO_TERM), 0);
	pid = read_pid(r.c.out_fd);
	chk_true("it said it is deaf to SIGTERM", pid > 0);
	released = r.c.pid;
	wpe_child_end(&r.c, SIGTERM);
	wpe_child_release(&r.c);
	chk("pid is 0", r.c.pid, 0);
	chk("no ladder in the caller's record", r.c.end_stage, WPE_CHILD_END_NONE);
	chk("the end already asked goes on, in the owner's record", wpe_child_ending(), 1);
	kill_group_known(pid);          /* its session: the shell and its sleep */
	said[0] = '\0';
	loop_for(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	chk("no callback", r.calls, 0);
	chk_true("no line", said[0] == '\0');
	chk_true("the owner reaped it: it is not left for the caller's wait",
	         child_pid_reaped(released));
	chk("nothing of its group is left to follow", wpe_child_rest_gone(released), 1);
	close_ends(&r);
	for (i = 0; i < WPE_CHILD_MAX; i++)
		chk("every slot is free again", start_sh(&runs[i], "exit 0"), 0);
	loop_until_ended(runs, WPE_CHILD_MAX, SLACK_MS);
	for (i = 0; i < WPE_CHILD_MAX; i++)
		close_ends(&runs[i]);
}

/* A child of the sandbox: its standard error is the stream of the sandbox's own
 * words (words_apart) and its standard input the channel to a helper
 * (supervised), both ends of which the owner keeps for the child. */
#define SANDBOX_CHILD_SCRIPT "sleep 0.3; exit 0"
#define REUSE_PIPES 3                   /* more pipes than the two numbers a released child gave back */

static int start_sandbox_child(Run *r)
{
	static WpeChildContain contain;
	WpeChildSpec spec;
	char *argv[4];

	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, SANDBOX_CHILD_SCRIPT);
	memset(&contain, 0, sizeof contain);
	contain.name = "the test sandbox";
	contain.prog = "/bin/sh";
	contain.envp = environ;
	contain.supervised = 1;
	contain.words_apart = 1;
	spec.contain = &contain;
	return wpe_child_start(&spec, &r->c, on_ended, r);
}

static int fd_is_open(int fd)
{
	return fd >= 0 && fcntl(fd, F_GETFD) >= 0;
}

/* After wpe_child_release the owner follows the child in a record of its own.
 * That record must hold none of the descriptors the caller's record held (the
 * helper's channel, the stream of the sandbox's words): they are closed with
 * the release, and the numbers belong to whoever the system gives them to
 * next.  A record that kept them would read and close a pipe of some other
 * part of the editor when the child ends. */
static void test_a_released_sandbox_child_leaves_no_descriptor_to_its_record(void)
{
	static Run r;
	int mine[REUSE_PIPES][2], i, ctl, stream, flags;
	char byte;

	chk("start", start_sandbox_child(&r), 0);
	ctl = r.c.ctl_fd;
	stream = r.c.err_fd;
	chk_true("the owner holds the channel and the stream", ctl >= 0 && stream >= 0);
	wpe_child_release(&r.c);
	chk_true("the channel is closed with the release", !fd_is_open(ctl));
	chk_true("the stream is closed with the release", !fd_is_open(stream));
	close_ends(&r);
	for (i = 0; i < REUSE_PIPES; i++) {
		chk("a pipe", pipe(mine[i]), 0);
		flags = fcntl(mine[i][0], F_GETFL, 0);
		fcntl(mine[i][0], F_SETFL, flags | O_NONBLOCK);
		chk("a byte in it", (int)write(mine[i][1], "x", 1), 1);
	}
	loop_for(SLACK_BASE_MS);            /* the child ends; its record is delivered */
	for (i = 0; i < REUSE_PIPES; i++) {
		chk_true("the pipe's two ends are still open", fd_is_open(mine[i][0]) && fd_is_open(mine[i][1]));
		chk("its byte was not read by the owner", (int)read(mine[i][0], &byte, 1), 1);
		close(mine[i][0]);
		close(mine[i][1]);
	}
}

/* ... and the same where no record can follow the child: it is ended at once,
 * and the descriptors are closed all the same. */
static void test_a_released_sandbox_child_nobody_follows_closes_its_descriptors(void)
{
	static Run r;
	int ctl, stream;

	chk("start", start_sandbox_child(&r), 0);
	ctl = r.c.ctl_fd;
	stream = r.c.err_fd;
	wpe_child_detached_fill_for_test(1);
	wpe_child_release(&r.c);
	wpe_child_detached_fill_for_test(0);
	chk_true("the channel is closed", !fd_is_open(ctl));
	chk_true("the stream is closed", !fd_is_open(stream));
	close_ends(&r);
	loop_for(LOOP_SLICE_MS * 5);
}

/* A child the owner follows for its caller (wpe_child_end_detached) keeps the
 * helper's channel and the stream of the sandbox's words in the record that
 * follows it: the polite end still reaches the command through the channel and
 * the stream is read at the end.  The caller's record holds neither, and the
 * numbers are closed when the follower's end is delivered. */
static void test_an_ended_detached_sandbox_child_moves_its_descriptors_to_the_follower(void)
{
	static Run r;
	int ctl, stream;

	chk("start", start_sandbox_child(&r), 0);
	ctl = r.c.ctl_fd;
	stream = r.c.err_fd;
	chk_true("ED: the owner holds the channel and the stream", ctl >= 0 && stream >= 0);
	wpe_child_end_detached(&r.c, SIGTERM);
	chk_true("ED: caller record holds no channel", r.c.ctl_fd == WPE_CHILD_NO_FD);
	chk_true("ED: caller record holds no stream", r.c.err_fd == WPE_CHILD_NO_FD && !r.c.helper_stream);
	chk_true("ED: the follower still holds the channel and the stream", fd_is_open(ctl) && fd_is_open(stream));
	close_ends(&r);
	loop_for(SLACK_BASE_MS * 2);
	chk_true("ED: the channel is closed when the follower ends", !fd_is_open(ctl));
	chk_true("ED: the stream is closed when the follower ends", !fd_is_open(stream));
}

/* ... and where no record can follow the child it is ended at once, and the
 * descriptors are closed with it. */
static void test_an_ended_detached_sandbox_child_nobody_follows_closes_its_descriptors(void)
{
	static Run r;
	int ctl, stream;

	chk("start", start_sandbox_child(&r), 0);
	ctl = r.c.ctl_fd;
	stream = r.c.err_fd;
	wpe_child_detached_fill_for_test(1);
	wpe_child_end_detached(&r.c, SIGTERM);
	wpe_child_detached_fill_for_test(0);
	chk_true("EDU: the channel is closed", !fd_is_open(ctl));
	chk_true("EDU: the stream is closed", !fd_is_open(stream));
	close_ends(&r);
	loop_for(LOOP_SLICE_MS * 5);
}

/* A child released while it runs is still the editor's to end: the end of the
 * editor itself (its handlers) kills it and the group it leads, as it kills
 * any child, so closing a session never leaves a program the editor lost. */
static void test_a_released_child_is_still_ended_by_the_editors_end(void)
{
	static Run r;
	pid_t leader, bg;

	chk("start", start_sh(&r, BACKGROUND_SLEEPER), 0);
	leader = r.c.pid;
	bg = read_pid(r.c.out_fd);
	chk_true("the background child's pid", bg > 0);
	wpe_child_release(&r.c);
	close_ends(&r);
	wpe_child_end_from_handler();
	until_gone(leader);
	until_gone(bg);
	loop_for(LOOP_SLICE_MS * 5);          /* its end is served: the slot is free */
	chk_true("the released child is ended", child_pid_reaped(leader));
	chk_true("and the group it led", bg > 0 && child_pid_reaped(bg));
	if (!child_pid_reaped(leader))
		kill_group_known(leader);
	if (bg > 0 && !child_pid_reaped(bg))
		kill_known(bg);
}

/* SIGKILL to a process, or to a group, whose number a row read from a child.
 * A number that was not read (0 or less) would name the test's own group, or
 * every process the test may signal, so the row fails instead. */
static void kill_known(pid_t pid)
{
	chk_true("a pid was read to be killed", pid > 0);
	if (pid > 0)
		wpe_procid_kill(pid, SIGKILL);   /* the member may be on its way to its last program */
}

static void kill_group_known(pid_t id)
{
	chk_true("a group was read to be killed", id > 1);
	if (id > 1)
		wpe_procid_kill(-id, SIGKILL);
}

static void on_nothing(int fd, void *data)
{
	(void)fd;
	(void)data;
}

/* The open descriptors of this process. */
static int open_fds(void)
{
	int fd, n = 0;

	for (fd = 0; fd < FD_SCAN_MAX; fd++)
		n += fcntl(fd, F_GETFD) >= 0;
	return n;
}

/* 7, the other refusal: the loop has no room for the wake pipe.  Nothing is
 * started, no descriptor is left open, and the user reads why. */
static void test_a_full_loop_fails_the_start_with_nothing_left_open(void)
{
	static Run r;
	int fills[FD_LOOP_FILL_MAX][2];
	int n, i, before;

	for (n = 0; n < FD_LOOP_FILL_MAX; n++) {
		if (pipe(fills[n]) < 0)
			break;
		if (wpe_fd_add(fills[n][0], POLLIN, on_nothing, NULL) != 0) {
			close(fills[n][0]);
			close(fills[n][1]);
			break;
		}
	}
	chk_true("the loop is full", n < FD_LOOP_FILL_MAX);
	before = open_fds();
	said[0] = '\0';
	chk("the start is refused", start_sh(&r, "sleep 30"), -1);
	chk("with nothing running", r.c.pid, 0);
	chk("and no descriptor", r.c.out_fd, WPE_CHILD_NO_FD);
	chk("none left open", open_fds(), before);
	chk_true("the user reads why", strstr(said, NOT_STARTED) != NULL);
	for (i = 0; i < n; i++) {
		wpe_fd_del(fills[i][0]);
		close(fills[i][0]);
		close(fills[i][1]);
	}
}

static pid_t read_pid(int fd);

/* 7: a full table starts nothing and says why. */
static void test_no_slot_fails_the_start_with_nothing_left_running(void)
{
	static Run runs[WPE_CHILD_MAX + 1];
	int i;

	/* Each shell says it is running before the end is asked for, and then becomes the sleep (exec): a
	   shell signalled while it still starts (OpenBSD's does not leave on SIGTERM before it has forked its
	   command) is a row about the shell's start, and its end waits for the grace's SIGKILL. */
	for (i = 0; i < WPE_CHILD_MAX; i++) {
		chk("start", start_sh(&runs[i], "echo $$; exec sleep 30"), 0);
		chk_true("it is running", read_pid(runs[i].c.out_fd) > 0);
	}
	said[0] = '\0';
	chk("the next start is refused",
	    start_sh(&runs[WPE_CHILD_MAX], "sleep 30"), -1);
	chk("with nothing running", runs[WPE_CHILD_MAX].c.pid, 0);
	chk("and no descriptor", runs[WPE_CHILD_MAX].c.out_fd, WPE_CHILD_NO_FD);
	chk_true("the user reads why", strstr(said, "not started") != NULL);
	said[0] = '\0';
	for (i = 0; i < WPE_CHILD_MAX; i++)
		wpe_child_end(&runs[i].c, SIGTERM);
	loop_until_ended(runs, WPE_CHILD_MAX, SLACK_MS);
	for (i = 0; i < WPE_CHILD_MAX; i++) {
		chk("ended on SIGTERM", runs[i].calls, 1);
		chk("by SIGTERM, not given up on", runs[i].how, WPE_CHILD_ENDED);
		chk_true("by SIGTERM itself", WIFSIGNALED(runs[i].status) &&
		         WTERMSIG(runs[i].status) == SIGTERM);
		close_ends(&runs[i]);
	}
	chk_true("a full table ended at once: no \"did not end\"",
	         strstr(said, DID_NOT_END) == NULL);
}

static pid_t read_pid(int fd)
{
	char buf[READ_PID_MAX];
	long deadline = now_ms() + SLACK_MS;
	ssize_t n = 0, got;

	while (now_ms() < deadline && (n == 0 || buf[n - 1] != '\n')) {
		got = read(fd, buf + n, sizeof buf - 1 - n);
		if (got > 0)
			n += got;
		else
			wpe_fd_poll(LOOP_SLICE_MS);
	}
	buf[n] = '\0';
	return (pid_t)atol(buf);
}

/* 8: the shell and what it started in the background are both ended. */
static void test_the_group_not_only_the_shell_is_ended(void)
{
	static Run r;
	pid_t bg;
	long deadline;

	chk("start", start_sh(&r, "sleep 30 & echo $!; wait"), 0);
	bg = read_pid(r.c.out_fd);
	chk_true("the background child's pid", bg > 0);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell ended", r.calls, 1);
	deadline = now_ms() + SLACK_MS;
	while (bg > 0 && !child_pid_reaped(bg) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("the background child is gone too", bg > 0 && child_pid_reaped(bg));
	close_ends(&r);
}

/* 8, a leader that goes first: the shell ends at SIGTERM, what it started
 * ignores it and lives on.  The shell's end is reported at once, and the
 * rest of its group is killed when the grace is over, not left running. */
static void test_a_member_deaf_to_sigterm_is_killed_after_its_leader_ended(void)
{
	static Run r;
	pid_t bg;
	long t0, deadline, gone_ms;

	chk("start", start_sh(&r, MEMBER_DEAF_TO_TERM), 0);
	bg = read_pid(r.c.out_fd);
	chk_true("the member's pid", bg > 0);
	t0 = now_ms();
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell ended at SIGTERM", r.calls, 1);
	chk_true("before the grace", r.at_ms - t0 < WPE_CHILD_END_GRACE_MS);
	chk_true("the member outlives the polite signal",
	         bg > 0 && !child_pid_ended(bg));
	deadline = t0 + WPE_CHILD_END_GRACE_MS + SLACK_MS;
	while (bg > 0 && !child_pid_reaped(bg) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("the member is gone after the grace",
	         bg > 0 && child_pid_reaped(bg));
	gone_ms = now_ms() - t0;
	if (gone_ms < WPE_CHILD_END_GRACE_MS)
		printf("gone after %ld ms\n", gone_ms);
	chk_true("not before it", gone_ms >= WPE_CHILD_END_GRACE_MS);
	if (bg > 0)
		kill(bg, SIGKILL);
	close_ends(&r);
}

/* What a shell that leaves at once leaves behind: a member of its group,
 * deaf to SIGTERM, still holding the shell's output.  The member says its
 * PID once it is deaf, so no signal can reach it before. */
#define LEADER_GONE_MEMBER_DEAF "(trap '' TERM; exec sh -c 'echo $$; exec sleep 30') &"

/* A shell already reported ended, a member of its group still running (an
 * assistant's command that put something in the background): the rest of
 * the group gets the polite signal, then SIGKILL when the grace is over; a
 * group with nobody left is not signalled and costs no ladder. */
static void test_the_rest_of_a_group_whose_leader_ended_is_ended_after_the_grace(void)
{
	static Run r;
	pid_t bg, leader;
	long t0, deadline, gone_ms;

	chk("start", start_sh(&r, LEADER_GONE_MEMBER_DEAF), 0);
	leader = r.c.pid;
	bg = read_pid(r.c.out_fd);
	chk_true("the member's pid", bg > 0);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell's end was reported", r.calls, 1);
	chk_true("the member outlives its shell", bg > 0 && !child_pid_ended(bg));
	t0 = now_ms();
	wpe_child_rest_end(leader, SIGTERM);
	chk("its end is on the ladder", wpe_child_ending(), 1);
	wpe_fd_poll(0);
	chk_true("the member outlives the polite signal", !child_pid_ended(bg));
	deadline = t0 + WPE_CHILD_END_GRACE_MS + SLACK_MS;
	while (!child_pid_reaped(bg) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	gone_ms = now_ms() - t0;
	chk_true("the member is gone after the grace", child_pid_reaped(bg));
	if (gone_ms < WPE_CHILD_END_GRACE_MS)
		printf("gone after %ld ms\n", gone_ms);
	chk_true("not before it", gone_ms >= WPE_CHILD_END_GRACE_MS);
	wpe_child_rest_end(leader, SIGTERM);
	chk("an empty group costs no ladder", wpe_child_ending(), 0);
	if (bg > 0)
		kill(bg, SIGKILL);
	close_ends(&r);
}

/* What the owner traced since trace_begin, one line each, for the rows that
 * read its decisions about a group's record. */
#define TRACE_ALL_MAX      16384
#define TRACE_LINE_MAX     128
#define TEST_CHILD_WHAT    "the test child"
#define TEST_CHILD_POLICY  "users"
static char traced[TRACE_ALL_MAX];
static size_t traced_len;

static void on_trace(const char *line)
{
	size_t n = strlen(line);

	if (traced_len + n + 2 >= sizeof traced)
		return;
	memcpy(traced + traced_len, line, n);
	traced_len += n;
	traced[traced_len++] = '\n';
	traced[traced_len] = '\0';
}

static void trace_begin(void)
{
	traced_len = 0;
	traced[0] = '\0';
	wpe_child_trace_set(on_trace);
}

static void trace_end(void)
{
	wpe_child_trace_set(NULL);
}

/* Did the owner trace what became of the record of group @id? */
static int traced_rest(pid_t id, const char *decision)
{
	char want[TRACE_LINE_MAX];

	snprintf(want, sizeof want, "child rest " TEST_CHILD_WHAT " id=%ld "
	         TEST_CHILD_POLICY " -> %s", (long)id, decision);
	return strstr(traced, want) != NULL;
}

/* The instant the owner traced for the signal named @word ("term", "kill") on
 * the editor's clock; 0 when none was traced. */
static int traced_signal_at(const char *word, long *at)
{
	char want[TRACE_LINE_MAX];
	const char *line;

	snprintf(want, sizeof want, "child end signal %s at_ms=", word);
	line = strstr(traced, want);
	if (!line)
		return 0;
	return sscanf(line + strlen(want), "%ld", at) == 1;
}

/* A signal of the end ladder is traced with its instant on the editor's
 * clock, so a row can judge the grace from the editor and not from its own
 * clock: SIGTERM at the end, SIGKILL one grace later. */
static void test_the_ladder_traces_its_signals_on_the_editors_clock(void)
{
	static Run r;
	long t0, term_at = 0, kill_at = 0;

	trace_begin();
	chk("start", start_sh(&r, DEAF_TO_TERM), 0);
	chk_true("it said it is deaf to SIGTERM", read_pid(r.c.out_fd) > 0);
	t0 = now_ms();
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, WPE_CHILD_END_GRACE_MS + SLACK_MS);
	chk_true("SIGTERM is traced", traced_signal_at("term", &term_at));
	chk_true("SIGKILL is traced", traced_signal_at("kill", &kill_at));
	chk_true("SIGTERM went when the end was asked", term_at >= t0 && term_at - t0 < SLACK_BOUND_MS);
	chk_true("SIGKILL went a grace later", kill_at - term_at >= WPE_CHILD_END_GRACE_MS);
	chk_true("and not much later", kill_at - term_at < WPE_CHILD_END_GRACE_MS + SLACK_BOUND_MS);
	close_ends(&r);
	trace_end();
}

/* The same for the rest of a group whose leader has ended. */
static void test_the_ladder_of_a_group_left_behind_traces_its_signals(void)
{
	static Run r;
	pid_t leader, bg;
	long t0, deadline, term_at = 0, kill_at = 0;

	trace_begin();
	chk("start", start_sh(&r, LEADER_GONE_MEMBER_DEAF), 0);
	leader = r.c.pid;
	bg = read_pid(r.c.out_fd);
	chk_true("the member's pid", bg > 0);
	loop_until_ended(&r, 1, SLACK_MS);
	t0 = now_ms();
	wpe_child_rest_end(leader, SIGTERM);
	deadline = t0 + WPE_CHILD_END_GRACE_MS + SLACK_MS;
	while (!child_pid_reaped(bg) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("SIGTERM is traced", traced_signal_at("term", &term_at));
	chk_true("SIGKILL is traced", traced_signal_at("kill", &kill_at));
	chk_true("SIGTERM went when the end was asked", term_at >= t0 && term_at - t0 < SLACK_BOUND_MS);
	chk_true("SIGKILL went a grace later", kill_at - term_at >= WPE_CHILD_END_GRACE_MS);
	chk_true("and not much later", kill_at - term_at < WPE_CHILD_END_GRACE_MS + SLACK_BOUND_MS);
	close_ends(&r);
	trace_end();
}

/* What a shell that ends at once leaves behind, as an assistant's command
 * that put something in the background does. */
static void start_left_behind(Run *r, pid_t *leader, pid_t *member)
{
	chk("start", start_sh(r, LEADER_GONE_MEMBER_DEAF), 0);
	*leader = r->c.pid;
	*member = read_pid(r->c.out_fd);
	chk_true("the member's pid", *member > 0);
	loop_until_ended(r, 1, SLACK_MS);
	chk("the shell's end was reported", r->calls, 1);
}

/* The editor ends a group only when it started it and holds an open record
 * for it: a number it knows nothing of is never signalled, whatever group
 * that number names (a process of the user's, a group another program made). */
static void test_a_group_the_editor_did_not_start_is_never_signalled(void)
{
	pid_t stranger = fork();

	if (stranger == 0) {
		setpgid(0, 0);
		for (;;)
			pause();
	}
	chk_true("a process of the test's own", stranger > 0);
	if (stranger <= 0)
		return;
	setpgid(stranger, stranger);
	chk_true("it runs", !child_pid_ended(stranger));
	wpe_child_rest_end(stranger, SIGKILL);
	loop_for(LOOP_SLICE_MS * 5);
	chk_true("it is not signalled", !child_pid_ended(stranger));
	chk("and the owner says nothing of it is its", wpe_child_ending(), 0);
	kill_group_known(stranger);
	test_wait_child(stranger, SLACK_BASE_MS);   /* scaled by the helper */
}

/* A leader that ends by itself while a member of its group runs on leaves its
 * group's record open and says it is kept: nothing is ended (what a user's
 * program leaves is the user's) and nothing is on the ladder.  A look that
 * finds nothing left closes the record, and only then. */
static void test_a_group_left_running_keeps_its_record_until_a_look_finds_it_empty(void)
{
	static Run r;
	pid_t leader, member;

	trace_begin();
	start_left_behind(&r, &leader, &member);
	chk("something of the group is left: it is not gone", wpe_child_rest_gone(leader), 0);
	chk_true("the owner traced that it keeps it", traced_rest(leader, "kept"));
	chk_true("and traced no close", !traced_rest(leader, "closed"));
	chk("no end is on the ladder", wpe_child_ending(), 0);
	chk_true("the member runs on", !child_pid_ended(member));
	kill_known(member);
	until_gone(member);
	chk("once nothing is left a look closes the record", wpe_child_rest_gone(leader), 1);
	chk_true("the owner traced the close", traced_rest(leader, "closed"));
	close_ends(&r);
	trace_end();
}

#ifdef __linux__
/* What the owner says, in a process under a first process that waits for nobody,
 * of a group whose only member has ended. */
static void a_group_of_ended_members_is_gone(void)
{
	static Run r;
	pid_t leader, member;

	trace_begin();
	start_left_behind(&r, &leader, &member);
	chk("a member that runs keeps the group", wpe_child_group_gone(leader), 0);
	kill_known(member);
	while (!child_pid_ended(member))
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("it has ended and nobody waited for it", !child_pid_reaped(member));
	chk("the sandbox's watch hears that nobody is left", wpe_child_group_gone(leader), 1);
	chk("a look closes the record", wpe_child_rest_gone(leader), 1);
	chk_true("the owner traced the close", traced_rest(leader, "closed"));
	chk_true("the ended member is still in the table", !child_pid_reaped(member));
	close_ends(&r);
	trace_end();
}

/* A container's first process that waits for nobody: a member of a group whose
 * leader is gone becomes its child, and stays in the table, ended, for good.
 * Nothing of the group runs any more, so the group is gone; it was counted as
 * running, and the workspace it was started in stayed taken.  This process
 * plays the first one, and a child of it (which does not inherit the part)
 * plays the editor. */
/* @scenario SC-child-wait-15 */
static void test_a_group_of_ended_members_nobody_waits_for_is_gone(void)
{
	pid_t editor;
	int before = fails;

	chk("this process takes the orphans", prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0), 0);
	fflush(stdout);
	editor = fork();
	if (editor == 0) {
		a_group_of_ended_members_is_gone();
		fflush(stdout);
		_exit(fails != before);
	}
	chk("the editor's part found the group gone", test_wait_child(editor, 2 * SLACK_MS), 0);
	prctl(PR_SET_CHILD_SUBREAPER, 0, 0, 0, 0);
}
#else
static void test_a_group_of_ended_members_nobody_waits_for_is_gone(void)
{
	printf("SKIP: a first process that waits for nobody is met in containers, on Linux\n");
}
#endif

/* The editor's own end ends a group whose end was asked and whose leader went
 * first, at once, without waiting for the grace; what a user's program left
 * running without any end asked is not touched. */
static void test_the_editors_end_reaches_an_ending_group_and_spares_a_left_one(void)
{
	static Run r, q;
	pid_t member, other, left;
	long t0;

	start_left_behind(&q, &left, &other);
	chk("start", start_sh(&r, MEMBER_DEAF_TO_TERM), 0);
	member = read_pid(r.c.out_fd);
	chk_true("the member's pid", member > 0);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell ended at SIGTERM", r.calls, 1);
	chk_true("the member outlives the polite signal", member > 0 && !child_pid_ended(member));
	chk("its end is on the ladder", wpe_child_ending(), 1);
	t0 = now_ms();
	wpe_child_end_from_handler();
	until_gone(member);
	chk_true("the member of an ending group is killed at once", member > 0 && child_pid_reaped(member));
	chk_true("not after the grace", now_ms() - t0 < WPE_CHILD_END_GRACE_MS);
	loop_for(LOOP_SLICE_MS * 5);
	chk_true("what the user's program left, no end asked, is left", !child_pid_ended(other));
	chk("its group is still open", wpe_child_rest_gone(left), 0);
	if (other > 0)
		kill(other, SIGKILL);
	until_gone(other);
	chk("and closes once it is gone", wpe_child_rest_gone(left), 1);
	if (member > 0 && !child_pid_reaped(member))
		kill(member, SIGKILL);
	close_ends(&r);
	close_ends(&q);
}

/* A group whose end was asked and whose members have all gone since is no
 * end still to wait for: the editor's own end does not wait out the grace for
 * it. */
static void test_an_ending_group_that_emptied_is_not_waited_for(void)
{
	static Run r;
	pid_t member;

	chk("start", start_sh(&r, MEMBER_DEAF_TO_TERM), 0);
	member = read_pid(r.c.out_fd);
	chk_true("the member's pid", member > 0);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell's end was reported", r.calls, 1);
	chk("its end is on the ladder", wpe_child_ending(), 1);
	kill_known(member);
	until_gone(member);
	chk("once the member is gone nothing is left to wait for", wpe_child_ending(), 0);
	close_ends(&r);
}

/* A leader whose end was asked, reaped by the handler and not yet reported
 * (what a slow runner does between the reap and the loop's next turn), has
 * a group that still runs: the editor's own end must still wait for it.  The
 * hold keeps the order the same on any machine. */
static void test_an_end_reaped_and_not_yet_reported_is_still_owed(void)
{
	static Run r;
	pid_t member;
	sigset_t saved;

	chk("start", start_sh(&r, MEMBER_DEAF_TO_TERM), 0);
	member = read_pid(r.c.out_fd);
	chk_true("the member's pid", member > 0);
	WpeChildSignalBlock(&saved);
	wpe_child_end(&r.c, SIGTERM);
	until_exited(r.c.pid);
	WpeChildSignalRestore(&saved);        /* the handler reaps it; the loop has not reported it */
	chk("nothing has been reported", r.calls, 0);
	chk("its group's end is still owed", wpe_child_ending(), 1);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell's end was reported", r.calls, 1);
	chk("and still owed after the report", wpe_child_ending(), 1);
	kill_known(member);
	until_gone(member);
	chk("once the member is gone nothing is left to wait for", wpe_child_ending(), 0);
	close_ends(&r);
}

/* When no record is free to follow a child whose owner lets go of it (it
 * cannot happen with live slots alone: a test makes it), the child and its
 * group are killed at once and the group's record stays open, kept in sight,
 * until a look finds nothing left; nobody is called back. */
static void test_a_child_no_record_can_follow_is_killed_and_its_group_followed(void)
{
	static Run r;
	pid_t leader, bg;
	long deadline;

	chk("start", start_sh(&r, BACKGROUND_SLEEPER), 0);
	leader = r.c.pid;
	bg = read_pid(r.c.out_fd);
	chk_true("the background child's pid", bg > 0);
	trace_begin();
	wpe_child_detached_fill_for_test(1);
	wpe_child_end_detached(&r.c, SIGTERM);
	wpe_child_detached_fill_for_test(0);
	chk("the caller's record holds no process", r.c.pid, 0);
	/* No slot follows the leader any more, but it is still the owner's to
	   reap: nobody else will. */
	until_gone(leader);
	chk_true("the owner reaps the leader it killed", child_pid_reaped(leader));
	reap_if_left(leader);
	deadline = now_ms() + WPE_CHILD_END_KILL_MS + SLACK_MS;
	while (!wpe_child_rest_gone(leader) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk("a look found nothing left and closed the record", wpe_child_rest_gone(leader), 1);
	until_gone(bg);
	chk_true("the leader is gone", child_pid_reaped(leader));
	chk_true("and the member of its group", bg > 0 && child_pid_reaped(bg));
	chk_true("the owner traced the close", traced_rest(leader, "closed"));
	chk("nobody was called back", r.calls, 0);
	close_ends(&r);
	trace_end();
}

/* When the handler has reaped the leader of a child whose owner lets go of it
 * and no record is free to follow it, its slot sends it nothing any more: the
 * members of its group are killed through the group's record all the same,
 * not left running with the record saying they were. */
static void test_a_reaped_leader_unfollowed_still_has_its_group_killed(void)
{
	static Run r;
	pid_t leader, member;
	sigset_t held;

	WpeChildSignalBlock(&held);
	chk("start", start_sh(&r, LEADER_GONE_MEMBER_DEAF), 0);
	leader = r.c.pid;
	member = read_pid(r.c.out_fd);
	chk_true("the member's pid", member > 0);
	until_exited(leader);
	WpeChildSignalRestore(&held);        /* the handler reaps it; the loop has not reported it */
	chk_true("reaped, not yet reported", r.calls == 0 && r.c.pid > 0);
	chk_true("the member runs on", !child_pid_ended(member));
	wpe_child_detached_fill_for_test(1);
	wpe_child_end_detached(&r.c, SIGTERM);
	wpe_child_detached_fill_for_test(0);
	until_gone(member);
	chk_true("the member of the group is killed", member > 0 && child_pid_reaped(member));
	if (member > 0 && !child_pid_reaped(member))
		kill_known(member);
	close_ends(&r);
}

/* A look the editor's own end makes closes the record of a group that has
 * emptied, so the number it held is never signalled afterwards. */
static void test_the_editors_end_looks_before_it_kills(void)
{
	static Run r;
	pid_t leader, member;

	trace_begin();
	start_left_behind(&r, &leader, &member);
	kill_known(member);
	until_gone(member);
	chk_true("nothing has looked yet", !traced_rest(leader, "closed"));
	wpe_child_rest_look();
	chk_true("the look closed the emptied group", traced_rest(leader, "closed"));
	chk("and it is gone", wpe_child_rest_gone(leader), 1);
	close_ends(&r);
	trace_end();
}

/* With every record taken by a group that is led, being ended or killed, a
 * start is refused and says why; nothing is dropped to make room for it. */
static void test_a_table_of_groups_that_may_not_be_dropped_refuses_the_start(void)
{
	static Run r;

	trace_begin();
	wpe_child_rest_fill_for_test(1);
	said[0] = '\0';
	chk("the start is refused", start_sh(&r, "exit 0"), -1);
	chk_true("the user reads why", strstr(said, "too many programs running") != NULL);
	chk_true("nothing was said to be no longer followed", strstr(said, "no longer followed") == NULL);
	chk_true("nothing was dropped", strstr(traced, "evicted") == NULL);
	wpe_child_rest_fill_for_test(0);
	chk("with room again it starts", start_sh(&r, "exit 0"), 0);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("and ends", r.calls, 1);
	close_ends(&r);
	trace_end();
}

/* The longest an earlier row's group may still be on the owner's ladder when
 * a row begins: the polite signal's grace, then the kill grace. */
#define EARLIER_GROUP_END_MS (WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS)

/** loop_until_no_record - Run the loop, letting the owner look at its
 * records, until none is open or @ms; the number still open. */
static int loop_until_no_record(long ms)
{
	long deadline = now_ms() + ms;
	int open;

	for (;;) {
		wpe_child_rest_look();
		open = wpe_child_rest_census_for_test(0);
		if (!open || now_ms() >= deadline)
			return open;
		wpe_fd_poll(LOOP_SLICE_MS);
	}
}

/** print_open_records - The records still open, one trace line each, under
 * the line of the check that found them. */
static void print_open_records(void)
{
	trace_begin();
	wpe_child_rest_census_for_test(1);
	printf("%s", traced);
	trace_end();
}

/** begin_with_no_earlier_record - A row that counts the owner's records
 * begins only once no group of an earlier row holds one: a group still being
 * ended (its grace, its kill grace, a member its adopter has not reaped yet)
 * holds a record the row would count as its own.  One that stays past its
 * ladder's time is named, not waited for. */
static void begin_with_no_earlier_record(void)
{
	int open = loop_until_no_record(EARLIER_GROUP_END_MS + SLACK_MS);

	chk("no earlier group holds a record when the row begins", open, 0);
	if (open)
		print_open_records();
}

/* With every record taken by groups a user's programs left running, a start
 * drops the oldest of them and says so on the status row; before that nothing
 * is dropped.  What was dropped is no longer the editor's to signal. */
#define REST_RECORDS   (2 * WPE_CHILD_MAX)   /* the owner's open records: twice its slots */
/* Longer than the row takes on any machine: a leftover that ends by itself
 * makes room, and the row then sees a table that was never full.  The row
 * kills them all when it is done. */
#define LEFT_BEHIND    "sleep 600 & echo $!; exit 0"
#define EVICTED_SAYS   "no longer followed"
static void test_a_full_table_drops_the_oldest_leftover_and_says_so(void)
{
	static Run r;
	static pid_t leaders[REST_RECORDS + 1], members[REST_RECORDS + 1];
	int i;

	begin_with_no_earlier_record();
	trace_begin();
	for (i = 0; i <= REST_RECORDS; i++) {
		said[0] = '\0';
		said_log[0] = '\0';
		chk("start", start_sh(&r, LEFT_BEHIND), 0);
		leaders[i] = r.c.pid;
		members[i] = read_pid(r.c.out_fd);
		loop_until_ended(&r, 1, SLACK_MS);
		chk("the shell's end was reported", r.calls, 1);
		close_ends(&r);
		if (i < REST_RECORDS)
			chk_true("nothing is dropped while there is room", strstr(said_log, EVICTED_SAYS) == NULL);
	}
	chk_true("the start that found the table full said so", strstr(said_log, EVICTED_SAYS) != NULL);
	chk_true("naming what it was", strstr(said_log, TEST_CHILD_WHAT) != NULL);
	chk_true("the oldest was dropped", traced_rest(leaders[0], "evicted"));
	chk_true("and only it", !traced_rest(leaders[1], "evicted"));
	chk("it is no longer followed", wpe_child_rest_gone(leaders[0]), 1);
	chk("the next oldest still is", wpe_child_rest_gone(leaders[1]), 0);
	wpe_child_rest_end(leaders[0], SIGKILL);
	loop_for(LOOP_SLICE_MS * 5);
	chk_true("a group dropped is never signalled again", !child_pid_ended(members[0]));
	for (i = 0; i <= REST_RECORDS; i++)
		if (members[i] > 0)
			kill(members[i], SIGKILL);
	for (i = 0; i <= REST_RECORDS; i++)
		until_gone(members[i]);
	wpe_child_ending();
	trace_end();
}

/* Two members of one group, each deaf to SIGTERM, each saying its PID once
 * it is deaf; the shell that started them ends at once, so neither is the
 * test's child (as a debug adapter's program is not the editor's). */
#define TWO_DEAF_MEMBERS \
	"(trap '' TERM; exec sh -c 'echo $$; exec sleep 30') & " \
	"(trap '' TERM; exec sh -c 'echo $$; exec sleep 30') &"
#define TWO_PIDS_MAX       64

/** read_two_pids - The two PIDs TWO_DEAF_MEMBERS says, one per line. */
static void read_two_pids(int fd, pid_t *a, pid_t *b)
{
	char buf[TWO_PIDS_MAX];
	long deadline = now_ms() + SLACK_MS;
	ssize_t n = 0, got;
	long x = 0, y = 0;

	while (now_ms() < deadline &&
	       !(n > 0 && buf[n - 1] == '\n' && memchr(buf, '\n', n) != buf + n - 1)) {
		got = read(fd, buf + n, sizeof buf - 1 - n);
		if (got > 0)
			n += got;
		else
			wpe_fd_poll(LOOP_SLICE_MS);
	}
	buf[n] = '\0';
	if (sscanf(buf, "%ld %ld", &x, &y) != 2)
		x = y = 0;
	*a = (pid_t)x;
	*b = (pid_t)y;
}

/** until_gone - Run the loop until @pid, not the test's child, is reaped by
 * whoever adopted it, or SLACK_MS. */
static void until_gone(pid_t pid)
{
	long deadline = now_ms() + SLACK_MS;

	while (!child_pid_reaped(pid) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
}

/** reap_if_left - Reap this process's child @pid when the owner left it a
 * zombie, so a row that found it so leaves no group behind for the rows
 * after it to count. */
static void reap_if_left(pid_t pid)
{
	if (pid > 0 && !child_pid_reaped(pid))
		test_wait_child(pid, SLACK_BASE_MS);   /* scaled by the helper */
}

/** loop_while_ending - Run the loop until no end is on the ladder, or @ms. */
static long loop_while_ending(long ms)
{
	long t0 = now_ms(), deadline = t0 + ms;

	while (wpe_child_ending() > 0 && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	return now_ms() - t0;
}

/* A process the editor did not start but was told about (a debug adapter's
 * program) that ignores SIGTERM is killed when the grace is over, that
 * process alone: a member of its group is left running.  One that ends by
 * itself is let go at once, so the editor's end does not wait out the
 * grace; one that is gone already costs nothing. */
static void end_named_now(pid_t pid, int polite_sig);

static void test_a_named_process_is_ended_alone_after_the_grace(void)
{
	static Run r;
	pid_t named, other;
	long t0, gone_ms;

	chk("start", start_sh(&r, TWO_DEAF_MEMBERS), 0);
	read_two_pids(r.c.out_fd, &named, &other);
	chk_true("the two members' pids", named > 0 && other > 0);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell's end was reported", r.calls, 1);
	t0 = now_ms();
	end_named_now(named, SIGTERM);
	chk("its end is on the ladder", wpe_child_ending(), 1);
	wpe_fd_poll(0);
	chk_true("it outlives the polite signal", !child_pid_ended(named));
	loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	gone_ms = now_ms() - t0;
	chk_true("it was killed after the grace", gone_ms >= WPE_CHILD_END_GRACE_MS);
	until_gone(named);
	chk_true("it is gone", child_pid_reaped(named));
	chk_true("its group's other member is left running", !child_pid_ended(other));

	end_named_now(other, WPE_CHILD_NO_SIGNAL);
	chk("the other is on the ladder", wpe_child_ending(), 1);
	kill_known(other);                 /* it ends by itself, early */
	gone_ms = loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	chk_true("one that ended is let go before the grace",
	         gone_ms < WPE_CHILD_END_GRACE_MS);
	until_gone(other);
	end_named_now(other, SIGTERM);
	chk("one that is gone costs no ladder", wpe_child_ending(), 0);
	close_ends(&r);
}

/** end_named_now - Ask the owner to end @pid, marked at this moment. */
static void end_named_now(pid_t pid, int polite_sig)
{
	WpeProcidMark mark;

	wpe_procid_mark((long)pid, &mark);
	wpe_child_end_named(&mark, polite_sig);
}

/** named_sleeper - A process of the row's own that waits for a signal; @deaf: it ignores SIGTERM. */
static pid_t named_sleeper(int deaf)
{
	struct sigaction ignore, before;
	pid_t pid;

	memset(&ignore, 0, sizeof ignore);
	ignore.sa_handler = deaf ? SIG_IGN : SIG_DFL;
	sigaction(SIGTERM, &ignore, &before);   /* set before the fork: a signal right after it finds it */
	pid = fork();
	if (pid == 0) {
		for (;;)
			pause();
	}
	sigaction(SIGTERM, &before, NULL);
	chk_true("a sleeper was started", pid > 0);
	return pid;
}

/** died_of - End this process's child @pid with @probe and tell which signal it died of: one the
 * owner had sent before is the one that shows. */
static int died_of(pid_t pid, int probe)
{
	int st;

	if (pid <= 0)
		return -1;
	kill(pid, probe);
	st = test_wait_child(pid, SLACK_BASE_MS);
	return st != -1 && WIFSIGNALED(st) ? WTERMSIG(st) : -1;
}

/* What the editor heard does not name this process (its start is another's, or cannot be read):
 * nothing is sent.  And without what holds a process the right one still ends. */
static void test_a_number_that_does_not_name_the_marked_process_is_sent_nothing(void)
{
	WpeProcidMark mark;
	pid_t pid = named_sleeper(0);

	wpe_procid_mark((long)pid, &mark);
	mark.start.value += 1000;
	trace_begin();
	wpe_child_end_named(&mark, SIGTERM);
	trace_end();
	chk_true("another start: the trace says it", strstr(traced, "-> not signalled") != NULL);
	chk("another start: no ladder", wpe_child_ending(), 0);
	chk("another start: nothing was sent", died_of(pid, SIGKILL), SIGKILL);

	pid = named_sleeper(0);
	wpe_procid_mark((long)pid, &mark);
	chk("armed", test_seam_arm("test_child", "procid-start-unknown"), 0);
	wpe_child_end_named(&mark, SIGTERM);
	chk("an unreadable start: no ladder", wpe_child_ending(), 0);
	test_seam_lane_restore("test_child");
	chk("an unreadable start: nothing was sent", died_of(pid, SIGKILL), SIGKILL);

	pid = named_sleeper(1);
	chk("armed", test_seam_arm("test_child", "procid-no-pin"), 0);
	end_named_now(pid, SIGTERM);
	chk("without a hold it is on the ladder", wpe_child_ending(), 1);
	loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	test_seam_lane_restore("test_child");
	chk("without a hold the right process is killed", died_of(pid, SIGTERM), SIGKILL);
}

/* The editor's own end comes in a signal handler, where no start can be read: a named process is
 * killed only through what holds it. */
static void test_the_handler_sends_nothing_without_what_holds_the_named_process(void)
{
	WpeProcidMark mark;
	pid_t pid;

	pid = named_sleeper(0);   /* SIGTERM is the probe: it must end it */
	chk("armed", test_seam_arm("test_child", "procid-no-pin"), 0);
	end_named_now(pid, WPE_CHILD_NO_SIGNAL);
	wpe_child_end_from_handler();
	chk("nothing from the handler without a hold", died_of(pid, SIGTERM), SIGTERM);
	test_seam_lane_restore("test_child");
	loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);

	wpe_procid_mark((long)getpid(), &mark);
#ifdef __linux__
	pid = named_sleeper(0);
	end_named_now(pid, WPE_CHILD_NO_SIGNAL);
	wpe_child_end_from_handler();
	chk("the handler kills through the hold", died_of(pid, SIGTERM), SIGKILL);
	loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
#endif
}

#define OWN_TABLE_SKIP        77   /* no pid namespace of one's own here */
#define OWN_TABLE_MS          (3 * (WPE_CHILD_END_GRACE_MS + SLACK_BASE_MS))
#define A_LATER_START_MS      30   /* over one tick of the start time */

#ifdef __linux__
/** write_text - Write @text to the file @path of /proc: 0, or -1. */
static int write_text(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY), ok;

	if (fd < 0)
		return -1;
	ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	close(fd);
	return ok ? 0 : -1;
}

/** sleeper_at_number - A sleeper that gets the number @want, which a process before it had. */
static pid_t sleeper_at_number(pid_t want)
{
	char last[32];
	long later = now_ms() + A_LATER_START_MS;
	pid_t pid;

	while (now_ms() < later)     /* the two starts must differ: that is what tells them apart */
		wpe_fd_poll(LOOP_SLICE_MS);
	snprintf(last, sizeof last, "%ld", (long)want - 1);
	chk("the next number is chosen", write_text("/proc/sys/kernel/ns_last_pid", last), 0);
	pid = named_sleeper(0);
	chk("the number is used again", (long)pid, (long)want);
	return pid;
}

/** reused_before_the_end - The number goes to another process between the naming and Quit. */
static void reused_before_the_end(void)
{
	WpeProcidMark mark;
	pid_t pid = named_sleeper(0), other;

	wpe_procid_mark((long)pid, &mark);
	chk("the named one ends", died_of(pid, SIGKILL), SIGKILL);
	other = sleeper_at_number(pid);
	wpe_child_end_named(&mark, SIGTERM);
	chk("reused before Quit: no ladder", wpe_child_ending(), 0);
	chk("reused before Quit: the newcomer was sent nothing", died_of(other, SIGKILL), SIGKILL);
}

/** reused_during_the_grace - The named process ends and its number is used again while the ladder waits. */
static void reused_during_the_grace(void)
{
	pid_t pid = named_sleeper(1), other;

	end_named_now(pid, SIGTERM);
	chk("on the ladder", wpe_child_ending(), 1);
	chk("the named one ends", died_of(pid, SIGKILL), SIGKILL);
	other = sleeper_at_number(pid);
	wpe_child_end_from_handler();
	loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	chk("reused in the grace: the newcomer was sent nothing", died_of(other, SIGTERM), SIGTERM);
}

/** in_own_table - Run the rows as the first process of a pid table of their own, where the next
 * number can be chosen.  Never returns: 0, 1 for a failed check, OWN_TABLE_SKIP. */
static void in_own_table(void)
{
	char map[64];
	uid_t uid = getuid();
	gid_t gid = getgid();
	pid_t first;
	int st, fails_before = fails;

	if (unshare(CLONE_NEWUSER | CLONE_NEWPID | CLONE_NEWNS) != 0 || write_text("/proc/self/setgroups", "deny") != 0)
		_exit(OWN_TABLE_SKIP);
	snprintf(map, sizeof map, "%ld %ld 1", (long)uid, (long)uid);
	if (write_text("/proc/self/uid_map", map) != 0)
		_exit(OWN_TABLE_SKIP);
	snprintf(map, sizeof map, "%ld %ld 1", (long)gid, (long)gid);
	if (write_text("/proc/self/gid_map", map) != 0)
		_exit(OWN_TABLE_SKIP);
	first = fork();
	if (first != 0) {
		st = test_wait_child(first, OWN_TABLE_MS);
		_exit(st != -1 && WIFEXITED(st) ? WEXITSTATUS(st) : 1);
	}
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) != 0 || mount("proc", "/proc", "proc", 0, NULL) != 0)
		_exit(OWN_TABLE_SKIP);
	reused_before_the_end();
	reused_during_the_grace();
	test_seam_arm("test_child", "procid-no-pin");
	reused_before_the_end();
	reused_during_the_grace();
	fflush(stdout);
	_exit(fails == fails_before ? 0 : 1);
}
#endif /* __linux__ */

/* The real thing: a named process ends and the system gives its number to another, which
 * survives, with a hold on the process and by the start alone. */
static void test_a_named_number_used_again_is_left_alone(void)
{
#ifdef __linux__
	pid_t pid;
	int st;

	fflush(stdout);
	pid = fork();
	if (pid == 0)
		in_own_table();
	st = test_wait_child(pid, OWN_TABLE_MS);
	if (st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == OWN_TABLE_SKIP)
		printf("SKIP: a named number used again: no pid namespace of one's own here\n");
	else
		chk("a named number used again is left alone", st != -1 && WIFEXITED(st) ? WEXITSTATUS(st) : -1, 0);
#endif
}

/* A third end asked for at once (a key pressed again and again) changes
 * nothing once SIGKILL is out: the kernel is given its kill grace, the end is
 * reported with SIGKILL's status, and nobody reads "did not end". */
static void test_a_third_end_gives_the_kernel_its_kill_grace(void)
{
	static Run r;

	chk("start", start_sh(&r, DEAF_TO_TERM), 0);
	chk_true("it said it is deaf to SIGTERM", read_pid(r.c.out_fd) > 0);
	said[0] = '\0';
	wpe_child_end(&r.c, SIGTERM);
	wpe_child_end(&r.c, SIGTERM);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, WPE_CHILD_END_KILL_MS + SLACK_MS);
	chk("called back once", r.calls, 1);
	chk("ended, status known", r.how, WPE_CHILD_ENDED);
	chk_true("killed by SIGKILL",
	         WIFSIGNALED(r.status) && WTERMSIG(r.status) == SIGKILL);
	chk_true("no \"did not end\"", strstr(said, DID_NOT_END) == NULL);
	close_ends(&r);
}

/* A child whose owner went away (its WpeChild freed, here overwritten) is
 * still ended on the ladder: nobody is called back, and it is counted as
 * ending until it is gone. */
static void test_a_detached_child_is_ended_with_nobody_called_back(void)
{
	static Run r;
	pid_t pid;
	long deadline;

	chk("start", start_sh(&r, DEAF_TO_TERM), 0);
	pid = read_pid(r.c.out_fd);
	chk_true("it said it is deaf to SIGTERM", pid > 0);
	close_ends(&r);
	said[0] = '\0';
	wpe_child_end_detached(&r.c, SIGTERM);
	chk("the owner's record holds no process", r.c.pid, 0);
	memset(&r.c, DETACHED_GARBAGE, sizeof r.c);
	chk("it is being ended", wpe_child_ending(), 1);
	deadline = now_ms() + WPE_CHILD_END_GRACE_MS + SLACK_MS;
	while (wpe_child_ending() && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	loop_for(LOOP_SLICE_MS);
	chk("nothing is being ended any more", wpe_child_ending(), 0);
	chk_true("it is gone", pid > 0 && child_pid_reaped(pid));
	chk("nobody was called back", r.calls, 0);
	chk_true("no \"did not end\"", strstr(said, DID_NOT_END) == NULL);
}

/* A child on a pty has it as its terminal on 0, 1 and 2; raw, so its line
 * end reaches the editor's master as it wrote it. */
static void test_a_child_on_a_pty_has_it_as_its_terminal(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX];
	long deadline;
	ssize_t n = 0, got;

	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, PTY_PROBE);
	spec.io = WPE_CHILD_IO_PTY;
	spec.pty_raw = 1;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	chk_true("the master is the editor's", r.c.pty_fd >= 0);
	chk("no pipe", r.c.out_fd, WPE_CHILD_NO_FD);
	deadline = now_ms() + SLACK_MS;
	while (now_ms() < deadline && (n == 0 || buf[n - 1] != '\n')) {
		got = read(r.c.pty_fd, buf + n, sizeof buf - 1 - n);
		if (got > 0)
			n += got;
		else
			wpe_fd_poll(LOOP_SLICE_MS);
	}
	buf[n] = '\0';
	chk_true("0, 1 and 2 are its terminal, no \\r added",
	         strcmp(buf, PTY_PROBE_SAYS) == 0);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("called back", r.calls, 1);
	close(r.c.pty_fd);
}

/* A child started with signal_leader_only: its end reaches the leader only,
 * never what it started (the build server's launcher and the shared build
 * server it may have started). */
static void test_signals_reach_only_the_leader_when_asked(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];
	pid_t bg;

	memset(&r, 0, sizeof r);
	/* The shell leaves on SIGTERM through its own trap: OpenBSD's shell, left to its default, signals its
	   whole group (kill(0, SIGTERM)) as it dies, which would end what it started by the shell's doing and
	   not the editor's. */
	spec_sh(&spec, argv, "trap 'exit 143' TERM; sleep 30 & echo $!; wait");
	spec.signal_leader_only = 1;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	bg = read_pid(r.c.out_fd);
	chk_true("the background child's pid", bg > 0);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the leader ended at SIGTERM", r.calls, 1);
	loop_for(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	chk_true("what it started was never signalled",
	         bg > 0 && !child_pid_ended(bg));
	if (bg > 0)
		kill(bg, SIGKILL);
	close_ends(&r);
}

/* Read what a child wrote on @fd up to its first line end, into @buf. */
static void read_line(int fd, char *buf, size_t n)
{
	long deadline = now_ms() + SLACK_MS;
	ssize_t got;
	size_t len = 0;

	while (now_ms() < deadline && (len == 0 || buf[len - 1] != '\n')) {
		got = read(fd, buf + len, n - 1 - len);
		if (got > 0)
			len += got;
		else
			wpe_fd_poll(LOOP_SLICE_MS);
	}
	buf[len] = '\0';
}

/* A debugger's pty: the program's side stays open in the debugger it is
 * given to, and in no other child; the editor's master is in neither. */
static void test_a_side_pty_is_the_debuggers_and_no_other_childs(void)
{
	static Run dbg, other;
	WpeChildSpec spec;
	char *argv[4], script[SIDE_PTY_SCRIPT_MAX], buf[READ_PID_MAX];
	char name[SIDE_PTY_NAME_MAX];
	int master, slave;

	chk("a pty", wpe_child_pty_make(&master, &slave, name, sizeof name), 0);
	chk_true("it has a name", name[0] == '/');
	snprintf(script, sizeof script, SIDE_PTY_PROBE, slave, master);
	memset(&dbg, 0, sizeof dbg);
	spec_sh(&spec, argv, script);
	spec.io = WPE_CHILD_IO_PIPES_AND_PTY;
	spec.side_pty_slave = slave;
	chk("start", wpe_child_start(&spec, &dbg.c, on_ended, &dbg), 0);
	read_line(dbg.c.out_fd, buf, sizeof buf);
	chk_true("the debugger holds the program's side, not the master",
	         strcmp(buf, SIDE_PTY_HELD "\n") == 0);
	memset(&other, 0, sizeof other);
	spec_sh(&spec, argv, script);
	chk("start another", wpe_child_start(&spec, &other.c, on_ended, &other), 0);
	read_line(other.c.out_fd, buf, sizeof buf);
	chk_true("another child holds neither",
	         strcmp(buf, SIDE_PTY_NOT_HELD "\n") == 0);
	loop_until_ended(&dbg, 1, SLACK_MS);
	loop_until_ended(&other, 1, SLACK_MS);
	close_ends(&dbg);
	close_ends(&other);
	close(master);
	close(slave);
}

#define PROBE_LEAKS_MAX    400   /* room for the leak report on the probe line */
#define PROBE_PATH_MAX     128
#define PROBE_ENTRY_MAX    (PROBE_PATH_MAX + 96)

/** probe_fd_type - The kind of object a descriptor is, as one word, so a
 * leak in the CI log says whether it is a file, a socket or a terminal.
 * @st is NULL for a descriptor fstat refused (a kqueue on some systems):
 * it is still open and counted, so it is still named. */
static const char *probe_fd_type(const struct stat *st)
{
	if (st == NULL)
		return "nostat";
	if (S_ISREG(st->st_mode))
		return "reg";
	if (S_ISDIR(st->st_mode))
		return "dir";
	if (S_ISCHR(st->st_mode))
		return "chr";
	if (S_ISFIFO(st->st_mode))
		return "fifo";
	if (S_ISSOCK(st->st_mode))
		return "sock";
	return "other";
}

/** probe_fd_path - The path behind a descriptor where the system can say
 * it (F_GETPATH on macOS, /proc/self/fd on Linux); "-" where it cannot. */
static void probe_fd_path(int fd, char *out, size_t n)
{
	out[0] = '\0';
#ifdef F_GETPATH
	{
		char path[MAXPATHLEN];

		if (fcntl(fd, F_GETPATH, path) != -1)
			snprintf(out, n, "%s", path);
	}
#else
	{
		char link[PROBE_PATH_MAX];
		ssize_t len;

		snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
		len = readlink(link, out, n - 1);
		out[len > 0 ? len : 0] = '\0';
	}
#endif
	if (out[0] == '\0')
		snprintf(out, n, "-");
}

/** probe_fd_entry - One descriptor, described for the probe line. */
static void probe_fd_entry(int fd, int flags, const struct stat *st,
                           char *out, size_t n)
{
	char path[PROBE_PATH_MAX], dev[64];

	probe_fd_path(fd, path, sizeof path);
	dev[0] = '\0';
	if (st != NULL && S_ISCHR(st->st_mode))
		snprintf(dev, sizeof dev, " rdev=0x%lx ino=%lu",
		         (unsigned long)st->st_rdev, (unsigned long)st->st_ino);
	snprintf(out, n, " [fd=%d type=%s%s cloexec=%d path=%s]", fd,
	         probe_fd_type(st), dev, (flags & FD_CLOEXEC) != 0, path);
}

/** describe_extra_fds - Name every open descriptor above 2: its number,
 * type, device and inode for a terminal, close-on-exec flag and path.
 * When the probe line says extra is not 0, the log then says which
 * descriptor the child was handed and what it is, not only how many. */
static void describe_extra_fds(char *out, size_t n)
{
	char entry[PROBE_ENTRY_MAX];
	struct stat st;
	int fd, flags;

	out[0] = '\0';
	for (fd = 3; fd < FD_SCAN_MAX; fd++) {
		flags = fcntl(fd, F_GETFD);
		if (flags < 0)
			continue;
		if (fstat(fd, &st) == 0)
			probe_fd_entry(fd, flags, &st, entry, sizeof entry);
		else
			probe_fd_entry(fd, flags, NULL, entry, sizeof entry);
		if (strlen(out) + strlen(entry) + 1 > n)
			break;
		strcat(out, entry);
	}
}

/* The program the terminal rows start: this test, run again with
 * --tty-probe, says what its terminal is. */
static const char *self_path;

/** tty_probe_main - What a child learns of its terminal, on its stdout:
 * which of 0, 1 and 2 are terminals, whether it leads a session, whether
 * its terminal is its own (the foreground group of its controlling one),
 * whether /dev/tty opens (OpenSSH's proof of a controlling terminal), the
 * terminal's name, and how many descriptors it was handed besides 0, 1
 * and 2 (none: a copy of its terminal would keep the pty open after it
 * closed its own). */
static int tty_probe_main(void)
{
	char leaks[PROBE_LEAKS_MAX];
	int extra = open_fds() - 3;   /* counted before anything is opened */
	const char *name;
	int tty;

	describe_extra_fds(leaks, sizeof leaks);
	name = ttyname(STDIN_FILENO);
	tty = open("/dev/tty", O_RDWR | O_NOCTTY);
	/* The line ends with extra=N; a leak is named after it. */
	printf("isatty=%d%d%d leader=%d fg=%d devtty=%s name=%s extra=%d%s\n",
	       isatty(STDIN_FILENO), isatty(STDOUT_FILENO), isatty(STDERR_FILENO),
	       getsid(0) == getpid(), tcgetpgrp(STDIN_FILENO) == getpgrp(),
	       tty >= 0 ? "yes" : "no", name ? name : "-", extra, leaks);
	return 0;
}

static void spec_probe(WpeChildSpec *spec, char **argv)
{
	spec_sh(spec, argv, "");
	argv[0] = (char *)self_path;
	argv[1] = (char *)TTY_PROBE_ARG;
	argv[2] = NULL;
}

/* Read what a child wrote on @fd until @needle is in @buf, or @ms. */
static void read_until(int fd, char *buf, size_t n, const char *needle, long ms)
{
	long deadline = now_ms() + ms;
	size_t len = 0;
	ssize_t got;

	buf[0] = '\0';
	while (now_ms() < deadline && strstr(buf, needle) == NULL) {
		got = len + 1 < n ? read(fd, buf + len, n - 1 - len) : 0;
		if (got > 0) {
			len += got;
			buf[len] = '\0';
		} else
			wpe_fd_poll(LOOP_SLICE_MS);
	}
}

/* A start that should have been refused and was not: end what ran. */
static void end_if_started(Run *r, int rc)
{
	if (rc != 0)
		return;
	wpe_child_end(&r->c, SIGKILL);
	loop_until_ended(r, 1, WPE_CHILD_END_GRACE_MS + SLACK_MS);
	if (r->c.pty_fd >= 0)
		close(r->c.pty_fd);
}

/* A start refused before the fork: nothing runs, nothing is left open, and
 * the status row says why with @reason. */
static void check_refused_before_the_fork(const char *what, WpeChildSpec *spec,
                                          int want_errno)
{
	static Run r;
	char line[READ_PID_MAX * 8];
	int rc, err, before = open_fds();

	memset(&r, 0, sizeof r);
	said[0] = '\0';
	rc = wpe_child_start(spec, &r.c, on_ended, &r);
	err = errno;
	snprintf(line, sizeof line, "%s: refused", what);
	chk(line, rc, -1);
	snprintf(line, sizeof line, "%s: the reason", what);
	chk(line, err, want_errno);
	snprintf(line, sizeof line, TTY_SAYS_FAILED "%s", strerror(want_errno));
	chk_true("the status row says why", strcmp(said, line) == 0);
	chk("no process", r.c.pid, 0);
	end_if_started(&r, rc);
	chk("nothing left open", open_fds(), before);
}

/* @scenario SC-child-tty-01 */
static void test_a_pty_child_without_a_session_is_refused_before_the_fork(void)
{
	WpeChildSpec spec;
	char *argv[4];

	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_PTY;
	spec.group = WPE_CHILD_OWN_GROUP;
	check_refused_before_the_fork("in its own group", &spec, EINVAL);
	spec.group = WPE_CHILD_EDITORS_GROUP;
	check_refused_before_the_fork("in the editor's group", &spec, EINVAL);
}

/* A pty whose terminal a first child, the holder, has as its controlling
 * one: the master, the slave the test keeps, and the holder. */
typedef struct {
	int master, slave;
	Run holder;
} Taken;

static void taken_open(Taken *k)
{
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 4], name[SIDE_PTY_NAME_MAX];

	chk("a pty", wpe_child_pty_make(&k->master, &k->slave, name, sizeof name), 0);
	memset(&k->holder, 0, sizeof k->holder);
	spec_sh(&spec, argv, TTY_HOLDER_SCRIPT);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = k->slave;
	chk("the holder starts", wpe_child_start(&spec, &k->holder.c, on_ended,
	                                         &k->holder), 0);
	read_until(k->master, buf, sizeof buf, HOLDER_SAYS, TTY_WAIT_MS);
	chk_true("the holder runs on it", strstr(buf, HOLDER_SAYS) != NULL);
}

static void taken_close(Taken *k)
{
	wpe_child_end(&k->holder.c, SIGTERM);
	loop_until_ended(&k->holder, 1, WPE_CHILD_END_GRACE_MS + SLACK_MS);
	close(k->master);
	close(k->slave);
}

/* A second child on the taken pty, the probe: what its terminal (the
 * master) reads until @needle goes into @buf; @r is called back. */
static void taken_second(Taken *k, Run *r, int say_failed, int without,
                         char *buf, size_t n, const char *needle)
{
	WpeChildSpec spec;
	char *argv[4];

	memset(r, 0, sizeof *r);
	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = k->slave;
	spec.say_failed = say_failed;
	spec.tty_or_without = without;
	chk("the second starts", wpe_child_start(&spec, &r->c, on_ended, r), 0);
	read_until(k->master, buf, n, needle, TTY_WAIT_MS);
	loop_until_ended(r, 1, TTY_WAIT_MS);
}

/* A terminal the kernel refuses is said on that terminal and the child ends
 * as a command that cannot run, whatever say_failed says. */
static void check_taken_pty_is_said_on_it(int say_failed)
{
	static Run second;
	static Taken k;
	char buf[READ_PID_MAX * 16];

	taken_open(&k);
	taken_second(&k, &second, say_failed, 0, buf, sizeof buf, TTY_TAKEN_REASON);
	chk_true("the refusal is read on the terminal",
	         strstr(buf, TTY_SAYS_FAILED TTY_TAKEN_REASON) != NULL);
	chk("it ended as a command that cannot run", exit_code(second.status),
	    SAID_FAILED_EXIT);
	taken_close(&k);
}

/* @scenario SC-child-tty-02 */
static void test_a_child_whose_terminal_is_taken_says_so_on_it(void)
{
	check_taken_pty_is_said_on_it(1);
}

/* @scenario SC-child-tty-03 */
static void test_the_terminal_refusal_is_said_with_say_failed_off(void)
{
	check_taken_pty_is_said_on_it(0);
}

/* @scenario SC-child-tty-04 */
static void test_a_dead_tty_fd_is_refused_before_the_fork(void)
{
	WpeChildSpec spec;
	char *argv[4];

	/* A high number known to be closed: the lowest ones are reused by the
	 * owner's own first start (its wake pipe). */
	dup2(STDIN_FILENO, DEAD_FD);
	close(DEAD_FD);
	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = DEAD_FD;
	spec.say_failed = 1;
	check_refused_before_the_fork("a closed descriptor", &spec, EBADF);
}

/* A tty_fd that is open but no terminal (a pipe) is refused before the
 * fork too, with its own reason: the child would only fail on it. */
/* @scenario SC-child-tty-04 */
static void test_a_tty_fd_that_is_no_terminal_is_refused_before_the_fork(void)
{
	WpeChildSpec spec;
	char *argv[4];
	int p[2];

	chk("a pipe", pipe(p), 0);
	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = p[0];
	spec.say_failed = 1;
	check_refused_before_the_fork("a pipe", &spec, ENOTTY);
	chk("the caller's pipe is still open", fcntl(p[0], F_GETFD) >= 0, 1);
	close(p[0]);
	close(p[1]);
}

/* Start @spec and read what its probe says on the master (@master, or the
 * start's own pty when negative) into @buf, then wait for its end. */
static void run_probe_on_pty(WpeChildSpec *spec, Run *r, int master, char *buf,
                             size_t n)
{
	chk("start", wpe_child_start(spec, &r->c, on_ended, r), 0);
	if (master < 0)
		master = r->c.pty_fd;
	read_until(master, buf, n, "\n", TTY_WAIT_MS);
	loop_until_ended(r, 1, TTY_WAIT_MS);
}

/* The Run menu's program: its own session, the pty its controlling terminal
 * and its 0, 1 and 2, the name kept from the pair to the child.  Green where
 * the system accepts the parent's open of the slave, as Linux does; red on
 * the BSDs today, which is why the row exists.  On Linux it cannot tell a
 * child that acquired the terminal by the open from one that took it by the
 * ioctl, or one that used the carrier only: those mutations stay green here
 * and a BSD run catches them. */
/* @scenario SC-child-tty-05 */
static void test_a_run_menu_program_owns_its_terminal(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 16], want[SIDE_PTY_NAME_MAX + 16];

	memset(&r, 0, sizeof r);
	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_PTY;
	spec.pty_raw = 1;
	run_probe_on_pty(&spec, &r, -1, buf, sizeof buf);
	chk_true("a session leader whose terminal is its own, /dev/tty opens",
	         strstr(buf, "isatty=111 leader=1 fg=1 devtty=yes") != NULL);
	snprintf(want, sizeof want, "name=%s ", ptsname(r.c.pty_fd));
	chk_true("the terminal is the pty the editor made", strstr(buf, want) != NULL);
	chk_true("it holds 0, 1 and 2 and no other descriptor",
	         strstr(buf, " extra=0\n") != NULL);
	if (strstr(buf, " extra=0\n") == NULL)
		printf("probe said: %s", buf);
	chk("it ended well", exit_code(r.status), 0);
	close(r.c.pty_fd);
}

/* A name that leads to another terminal than the slave, neither the pair's
 * nor ttyname_r's provable by the parent, is still handed to the child,
 * which proves it by stat before it opens it: the other terminal (here one
 * nobody holds, which an open would give the leader) is not acquired, and
 * the child has its own through the carrier. */
/* @scenario SC-child-tty-10 */
#if !defined(HAVE_PTY_H)
static void test_a_name_of_another_terminal_is_never_opened_by_the_child(void)
{
	printf("SKIP: SC-child-tty-10: needs ELF symbol interposition of "
	       "openpty (glibc)\n");
}
#else
static void test_a_name_of_another_terminal_is_never_opened_by_the_child(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 16], other[SIDE_PTY_NAME_MAX];
	char want[SIDE_PTY_NAME_MAX + 16];
	int other_master, other_slave;

	chk("another pty", wpe_child_pty_make(&other_master, &other_slave, other,
	                                      sizeof other), 0);
	memset(&r, 0, sizeof r);
	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_PTY;
	spec.pty_raw = 1;
	fake_tty_name = other;
	run_probe_on_pty(&spec, &r, -1, buf, sizeof buf);
	fake_tty_name = NULL;
	chk_true("the child has a terminal of its own through the carrier",
	         strstr(buf, "isatty=111 leader=1 fg=1 devtty=yes") != NULL);
	snprintf(want, sizeof want, "name=%s ", ptsname(r.c.pty_fd));
	chk_true("it is the pty made for it", strstr(buf, want) != NULL);
	chk_true("the other terminal is no session's", tcgetsid(other_slave) < 0);
	chk("it ended well", exit_code(r.status), 0);
	close(r.c.pty_fd);
	close(other_slave);
	close(other_master);
}
#endif /* HAVE_PTY_H */

/* jdb's program: the pty slave the editor kept is its terminal on 0, 1 and
 * 2, and the editor's copy is closed once the start returned. */
/* @scenario SC-child-tty-06 */
static void test_a_tty_fd_child_has_the_editors_pty(void)
{
	static Run ok;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 4], name[SIDE_PTY_NAME_MAX];
	int master, slave;

	chk("a pty", wpe_child_pty_make(&master, &slave, name, sizeof name), 0);
	memset(&ok, 0, sizeof ok);
	spec_sh(&spec, argv, PTY_PROBE);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = slave;
	spec.say_failed = 1;
	chk("start", wpe_child_start(&spec, &ok.c, on_ended, &ok), 0);
	close(slave);
	read_line(master, buf, sizeof buf);
	chk_true("0, 1 and 2 are the pty", strstr(buf, "tty") != NULL);
	loop_until_ended(&ok, 1, SLACK_MS);
	close(master);
}

/* A directory it cannot enter is named on that terminal, and the child ends
 * as a shell ends a command it cannot run.  Its own pty: the editor never
 * gives two sessions one slave descriptor. */
/* @scenario SC-child-tty-06 */
static void test_a_tty_fd_child_names_the_directory_on_its_terminal(void)
{
	static Run bad;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 4], name[SIDE_PTY_NAME_MAX];
	int master, slave;

	chk("a pty", wpe_child_pty_make(&master, &slave, name, sizeof name), 0);
	memset(&bad, 0, sizeof bad);
	spec_sh(&spec, argv, PTY_PROBE);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = slave;
	spec.say_failed = 1;
	spec.cwd = NO_SUCH_DIR;
	chk("start in no directory", wpe_child_start(&spec, &bad.c, on_ended, &bad), 0);
	close(slave);
	read_line(master, buf, sizeof buf);
	chk_true("the directory is named on its terminal",
	         strstr(buf, "cannot enter " NO_SUCH_DIR) != NULL);
	loop_until_ended(&bad, 1, SLACK_MS);
	chk("it ended as a command that cannot run", exit_code(bad.status),
	    SAID_FAILED_EXIT);
	close(master);
}

/* The folder the sentence names is the one the maker fitted to the row the
 * words are read on (said_cwd), not the working folder as it is, and the
 * reason follows it on the same row.  The folder is a long one of two-byte
 * letters here: the head is made whole, never cut inside a letter. */
/* @scenario SC-child-tty-11 */
static void test_the_sentence_names_the_folder_fitted_for_its_row(void)
{
	static Run bad;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 4], name[SIDE_PTY_NAME_MAX];
	int master, slave;

	chk("a pty", wpe_child_pty_make(&master, &slave, name, sizeof name), 0);
	memset(&bad, 0, sizeof bad);
	spec_sh(&spec, argv, PTY_PROBE);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = slave;
	spec.say_failed = 1;
	spec.cwd = NO_SUCH_DIR;
	spec.said_cwd = "..." NO_SUCH_DIR_END;
	chk("start in no directory", wpe_child_start(&spec, &bad.c, on_ended, &bad), 0);
	close(slave);
	read_line(master, buf, sizeof buf);
	chk_true("the fitted folder is named, with the reason after it",
	         strstr(buf, "cannot enter ..." NO_SUCH_DIR_END ": ") != NULL);
	chk_true("the folder as it is is not named",
	         strstr(buf, NO_SUCH_DIR) == NULL);
	loop_until_ended(&bad, 1, SLACK_MS);
	close(master);
}

/* After a pty start the editor holds the master and nothing else: no copy
 * of the program's end.  Warmed by one start first, which opens the owner's
 * wake pipe. */
/* @scenario SC-child-tty-07 */
static void test_the_parent_keeps_no_slave_after_a_pty_start(void)
{
	static Run warm, r;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 16];
	int before;

	chk("the warm-up starts", start_sh(&warm, "exit 0"), 0);
	loop_until_ended(&warm, 1, SLACK_MS);
	close_ends(&warm);
	before = open_fds();
	memset(&r, 0, sizeof r);
	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_PTY;
	run_probe_on_pty(&spec, &r, -1, buf, sizeof buf);
	close(r.c.pty_fd);
	chk("no descriptor of the pty is left", open_fds(), before);
}

/* A tty_fd is the caller's: the owner never closes it, so the caller's own
 * close, as jdb does, cannot reach a descriptor that reused the number. */
/* @scenario SC-child-tty-09 */
static void test_a_tty_fd_is_left_open_for_its_caller(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4], buf[READ_PID_MAX * 16], name[SIDE_PTY_NAME_MAX];
	int master, slave, before;

	chk("a pty", wpe_child_pty_make(&master, &slave, name, sizeof name), 0);
	before = open_fds();
	memset(&r, 0, sizeof r);
	spec_probe(&spec, argv);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = slave;
	run_probe_on_pty(&spec, &r, master, buf, sizeof buf);
	chk("the caller's descriptor is still open", fcntl(slave, F_GETFD) >= 0, 1);
	chk("the owner opened and kept nothing", open_fds(), before);
	close(slave);
	close(master);
}

/* The text a session's leader wrote last, read only after its end: Linux
 * keeps it, FreeBSD throws it away.  What this system does is printed, a
 * REPORT line the CI shows, and never asserted: the editor cannot change it.
 * The slave stays open here, as it does in the editor under gdb. */
/* @scenario SC-child-tty-12 */
static void test_what_a_session_leader_wrote_last_is_measured(void)
{
	static Run r;
	WpeChildSpec spec;
	struct utsname u;
	char *argv[4], buf[READ_PID_MAX * 4], name[SIDE_PTY_NAME_MAX];
	const char *kept = "lost";
	int master, slave;

	chk("a pty", wpe_child_pty_make(&master, &slave, name, sizeof name), 0);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, LAST_WORDS_SCRIPT);
	spec.io = WPE_CHILD_IO_TTY_PATH;
	spec.tty_fd = slave;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	loop_until_ended(&r, 1, TTY_WAIT_MS);
	chk("it ended well", exit_code(r.status), 0);
	read_until(master, buf, sizeof buf, LAST_WORDS, LAST_WORDS_WAIT_MS);
	if (strstr(buf, LAST_WORDS) != NULL)
		kept = "kept";
	if (uname(&u) != 0)
		snprintf(u.sysname, sizeof u.sysname, "unknown");
	printf("REPORT leader-end sys=%s unread-text=%s\n", u.sysname, kept);
	close(slave);
	close(master);
}

/* The question the editor asks before it holds a program at its exit.  Linux
 * keeps the text and FreeBSD does not: there a wrong answer either loses the
 * user's last lines or holds his programs for nothing. */
static void test_the_question_about_last_words_is_answered_by_the_system(void)
{
	struct utsname u;
	int before = open_fds(), answer = wpe_child_last_words_kept(NULL);

	if (uname(&u) != 0)
		snprintf(u.sysname, sizeof u.sysname, "unknown");
	printf("REPORT last-words sys=%s answer=%d\n", u.sysname, answer);
	chk("it could be asked", answer >= 0, 1);
	if (strcmp(u.sysname, "Linux") == 0)
		chk("Linux keeps them", answer, 1);
	if (strcmp(u.sysname, "FreeBSD") == 0)
		chk("FreeBSD loses them", answer, 0);
	if (strcmp(u.sysname, "Darwin") == 0)
		chk("macOS keeps them", answer, 1);
	if (strcmp(u.sysname, "NetBSD") == 0)
		chk("NetBSD keeps them", answer, 1);
	if (strcmp(u.sysname, "OpenBSD") == 0)
		chk("OpenBSD keeps them", answer, 1);
	chk("it left nothing open", open_fds(), before);
}

/* The Run menu's program on a terminal the kernel refuses it still runs, on
 * the pty, and the refusal is read there first: Messages says why. */
/* @scenario SC-child-tty-08 */
static void test_a_program_that_may_run_without_says_so_and_runs(void)
{
	static Run second;
	static Taken k;
	char buf[READ_PID_MAX * 16];

	taken_open(&k);
	taken_second(&k, &second, 0, 1, buf, sizeof buf, "name=");
	chk_true("the refusal is read on the terminal first",
	         strstr(buf, TTY_SAYS_WITHOUT TTY_TAKEN_REASON) != NULL);
	chk_true("then the program runs on the pty without owning it",
	         strstr(buf, "isatty=111 leader=1 fg=0 devtty=no") != NULL);
	chk("it ended well", exit_code(second.status), 0);
	taken_close(&k);
}

/* The crash and end handlers' call: every child the editor follows is
 * killed with its group, without a wait, except the group of one whose
 * signals reach it alone (a build server other editors share). */
static void test_the_handlers_end_every_child_and_its_group(void)
{
	static Run grp, alone;
	WpeChildSpec spec;
	char *argv[4];
	pid_t bg_grp, bg_alone;

	chk("start", start_sh(&grp, BACKGROUND_SLEEPER), 0);
	bg_grp = read_pid(grp.c.out_fd);
	memset(&alone, 0, sizeof alone);
	spec_sh(&spec, argv, BACKGROUND_SLEEPER);
	spec.signal_leader_only = 1;
	chk("start leader only", wpe_child_start(&spec, &alone.c, on_ended, &alone), 0);
	bg_alone = read_pid(alone.c.out_fd);
	wpe_child_end_from_handler();
	loop_until_ended(&grp, 1, SLACK_MS);
	loop_until_ended(&alone, 1, SLACK_MS);
	chk_true("the child was killed", grp.calls == 1 &&
	         WIFSIGNALED(grp.status) && WTERMSIG(grp.status) == SIGKILL);
	chk_true("the leader-only child was killed", alone.calls == 1 &&
	         WIFSIGNALED(alone.status) && WTERMSIG(alone.status) == SIGKILL);
	loop_for(LOOP_SLICE_MS * 5);
	chk_true("its group went with it", bg_grp > 0 && child_pid_reaped(bg_grp));
	chk_true("the shared group was left alone", bg_alone > 0 && !child_pid_ended(bg_alone));
	if (bg_alone > 0)
		kill(bg_alone, SIGKILL);
	close_ends(&grp);
	close_ends(&alone);
}

/* The graphical editors' debugger script stays in the editor's group, and
 * no signal of the owner's goes to that group: ending the script never
 * reaches the editor. */
static void test_a_child_in_the_editors_group_is_signalled_alone(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];

	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo $$; exec sleep 30");
	spec.group = WPE_CHILD_EDITORS_GROUP;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	read_pid(r.c.out_fd);
	chk("it is in the editor's group", getpgid(r.c.pid), getpgrp());
	chk("its signals are its own", r.c.leads_group, 0);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk_true("it ended at SIGTERM", r.calls == 1 && WIFSIGNALED(r.status) &&
	         WTERMSIG(r.status) == SIGTERM);
	close_ends(&r);
}

/* Pause under the graphical editors reaches the debugger the script named,
 * only while the script runs. */
static void test_a_named_process_is_signalled_only_while_its_child_runs(void)
{
	static Run r;
	pid_t named;

	chk("start", start_sh(&r, BACKGROUND_SLEEPER), 0);
	named = read_pid(r.c.out_fd);
	chk("signalled while the child runs",
	    wpe_child_signal_named(&r.c, named, 0), 0);
	wpe_child_end(&r.c, SIGTERM);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("nothing once it ended", wpe_child_signal_named(&r.c, named, 0), -1);
	chk("nothing to no process", wpe_child_signal_named(&r.c, 0, 0), -1);
	close_ends(&r);
}

/* The child a report waits for, inside another child's report. */
static Run later_child;
static int later_wait;

static int later_child_ended(void)
{
	return later_child.calls > 0;
}

/* The first child's report waits on the loop for the second's end, as Run
 * does when it starts from the report of its build's end. */
static void on_ended_wait_for_the_later(WpeChild *c, int status, int how,
					void *data)
{
	on_ended(c, status, how, data);
	later_wait = wpe_fd_wait_for(later_child_ended, NESTED_WAIT_MS,
				     LATER_WHAT);
}

/* 21: a wait for a child's end, from inside the report of another child's
 * end, gets that end. */
static void test_a_wait_inside_an_end_report_gets_the_next_end(void)
{
	static Run first;
	WpeChildSpec spec;
	char *argv[4];

	chk("start the later", start_sh(&later_child, LATER_SCRIPT), 0);
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "exit 0");
	chk("start the first",
	    wpe_child_start(&spec, &first.c, on_ended_wait_for_the_later,
			    &first), 0);
	later_wait = 0;
	loop_until_ended(&first, 1, SLACK_MS);
	chk("the first reported", first.calls, 1);
	chk("the wait inside its report got the later end", later_wait,
	    WPE_WAIT_DONE);
	chk("the later reported once", later_child.calls, 1);
	chk("with its own exit code", exit_code(later_child.status),
	    LATER_EXIT);
	close_ends(&first);
	close_ends(&later_child);
}

#define RUNS_ON_SCRIPT "exec sleep 30"

/* 22: an end begun with no signal tells its owner whether the owner's own
 * SIGKILL ended the child: killed by someone else within the grace, it was
 * not; still running when the grace was over, it was. */
static void test_the_owner_says_when_its_own_kill_ended_the_child(void)
{
	static Run other, own;

	chk("start", start_sh(&other, RUNS_ON_SCRIPT), 0);
	wpe_child_end(&other.c, WPE_CHILD_NO_SIGNAL);
	kill(other.c.pid, SIGKILL);
	loop_until_ended(&other, 1, SLACK_MS);
	chk_true("killed by SIGKILL",
	         WIFSIGNALED(other.status) && WTERMSIG(other.status) == SIGKILL);
	chk("not by the owner's", other.c.killed_by_end, 0);
	close_ends(&other);

	chk("start", start_sh(&own, RUNS_ON_SCRIPT), 0);
	wpe_child_end(&own.c, WPE_CHILD_NO_SIGNAL);
	loop_until_ended(&own, 1, WPE_CHILD_END_GRACE_MS + SLACK_MS);
	chk_true("killed by SIGKILL",
	         WIFSIGNALED(own.status) && WTERMSIG(own.status) == SIGKILL);
	chk("by the owner's", own.c.killed_by_end, 1);
	close_ends(&own);
}

/* The deadlines and sizes of the short-command cases. */
#define CAPTURE_DEADLINE_MS  300
#define CAPTURE_MAX          64
#define BIG_OUTPUT_BYTES     (256 * 1024)  /* four pipe buffers or more */
#define BIG_OUT_MAX          (BIG_OUTPUT_BYTES + 16)
#define CAPTURE_ECHO_EXIT    5
#define FILE_CASE_DEADLINE   5000

/* 23: a command that does not end is ended at its deadline, and the answer
 * says so, with the status of the end the owner gave it; the loop's other
 * timers ran meanwhile. */
static int ticks_during_capture;

static void count_tick(void *data)
{
	(void)data;
	ticks_during_capture++;
}

static void test_capture_ends_a_command_at_its_deadline_with_a_status(void)
{
	char out[CAPTURE_MAX];
	char *hang[] = { "sh", "-c", "echo before; exec sleep 30", NULL };
	char *quick[] = { "sh", "-c", "echo said; exit 5", NULL };
	int status = 0, ran, id;
	long t0, took;

	id = wpe_timer_add(LOOP_SLICE_MS, 1, count_tick, NULL);
	t0 = now_ms();
	ran = wpe_child_capture(hang, out, sizeof out, CAPTURE_DEADLINE_MS,
				&status, NULL);
	took = now_ms() - t0;
	wpe_timer_del(id);
	chk("the deadline ended it", ran, WPE_CAPTURE_TIMED_OUT);
	chk_true("by SIGKILL", WIFSIGNALED(status) &&
		 WTERMSIG(status) == SIGKILL);
	chk_true("not before the deadline", took >= CAPTURE_DEADLINE_MS);
	chk_true("and soon after it", took < CAPTURE_DEADLINE_MS + SLACK_BOUND_MS);
	chk_true("the loop's timers ran meanwhile", ticks_during_capture > 3);
	chk_true("what it said before is kept", !strcmp(out, "before\n"));
	chk_true("not a success", !wpe_capture_succeeded(ran, status));

	ran = wpe_child_capture(quick, out, sizeof out, FILE_CASE_DEADLINE,
				&status, NULL);
	chk("a command that ends by itself", ran, WPE_CAPTURE_ENDED);
	chk("with its own exit code", WEXITSTATUS(status), CAPTURE_ECHO_EXIT);
	chk_true("and its output", !strcmp(out, "said\n"));
}

/* 24: an output larger than the pipe's buffer is read whole, and one larger
 * than the room is cut with the command left to end.  The producer is the
 * shell itself, one printf of 1024 bytes 256 times, so the exit status the
 * row checks is the producer's own (a pipeline would report its last stage
 * only) and no tool beyond sh is needed: OpenBSD's head has no -c. */
static void test_capture_reads_an_output_larger_than_a_pipe_buffer(void)
{
	static char big[BIG_OUT_MAX];
	char small[CAPTURE_MAX];
	char *gen[] = { "sh", "-c",
			"i=0; while [ $i -lt 256 ]; do "
			"printf '%01024d' 0 || exit 1; i=$((i+1)); done",
			NULL };
	int status = 0, ran;

	ran = wpe_child_capture(gen, big, sizeof big, FILE_CASE_DEADLINE,
				&status, NULL);
	chk("ended", ran, WPE_CAPTURE_ENDED);
	chk_true("exit 0", wpe_capture_succeeded(ran, status));
	chk("every byte", (long)strlen(big), BIG_OUTPUT_BYTES);
	ran = wpe_child_capture(gen, small, sizeof small, FILE_CASE_DEADLINE,
				&status, NULL);
	chk("a small room: still ended", ran, WPE_CAPTURE_ENDED);
	chk_true("a small room: still exit 0",
		 wpe_capture_succeeded(ran, status));
	chk("the room, less its end", (long)strlen(small), CAPTURE_MAX - 1);
}

/* 24b: a command nobody waits for whose end the loop serves before its output.
 * It has written and ended before the loop looks, so one look has both, and
 * the end reads the output to its end.  Nothing may stay watched: the loop
 * would call back into the record, which is gone by then. */
#define WATCHED_FD_LOOK 256

static int async_calls;
static int async_said_all;

static void async_ended(void *data, int status, const char *out, size_t len)
{
	(void)data;
	async_calls++;
	async_said_all = status == 0 && len == strlen("said\n") && !strcmp(out, "said\n");
}

/* How many descriptors the loop watches. */
static int watched_count(void)
{
	int fd, events, n = 0;

	for (fd = 0; fd < WATCHED_FD_LOOK; fd++) {
		events = wpe_fd_mute(fd);
		if (events < 0)
			continue;
		wpe_fd_unmute(fd, events);
		n++;
	}
	return n;
}

static void test_an_async_command_that_ended_before_it_was_read_leaves_nothing_watched(void)
{
	char *quick[] = { "sh", "-c", "echo said", NULL };
	int before = watched_count();
	long t0 = now_ms();

	async_calls = 0;
	async_said_all = 0;
	chk("started", wpe_child_capture_async(NULL, NULL, WPE_CAPTURE_NO_LIMIT, quick, CAPTURE_MAX, "a quick one", async_ended, NULL), 0);
	until_one_exited(P_ALL, 0);
	while (async_calls == 0 && now_ms() - t0 < FILE_CASE_DEADLINE)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk("the caller was told once", async_calls, 1);
	chk_true("with the whole output", async_said_all);
	chk("and the loop watches what it watched before", watched_count(), before);
}

/* 24c: a command nobody waits for that never answers is ended when its time is
 * over, and one that answers in time is told once and leaves no timer behind
 * that would call back into its record. */
#define ASYNC_LIMIT_MS 300L

static void test_an_async_command_that_hangs_is_ended_at_its_limit(void)
{
	char *hangs[] = { "sleep", "60", NULL };
	char *quick[] = { "sh", "-c", "echo said", NULL };
	long t0 = now_ms();

	async_calls = 0;
	async_said_all = 0;
	chk("started", wpe_child_capture_async(NULL, NULL, ASYNC_LIMIT_MS, hangs, CAPTURE_MAX, "a hanging one",
					       async_ended, NULL), 0);
	while (async_calls == 0 && now_ms() - t0 < FILE_CASE_DEADLINE)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk("the caller was told once", async_calls, 1);
	chk_true("not before its time was over", now_ms() - t0 >= ASYNC_LIMIT_MS);
	chk("and not that it answered", async_said_all, 0);

	async_calls = 0;
	chk("a quick one started", wpe_child_capture_async(NULL, NULL, ASYNC_LIMIT_MS, quick, CAPTURE_MAX,
							   "a quick one", async_ended, NULL), 0);
	t0 = now_ms();
	while (now_ms() - t0 < 2 * ASYNC_LIMIT_MS)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk("told once, also after its time", async_calls, 1);
	chk_true("with its whole output", async_said_all);
}

/* 24d: a command with a folder of its own runs there, not in the editor's. */
static void test_an_async_command_runs_in_the_folder_it_is_given(void)
{
	char *where[] = { "sh", "-c", "test \"$(pwd -P)\" = / && echo said", NULL };
	long t0 = now_ms();

	async_calls = 0;
	async_said_all = 0;
	chk("started", wpe_child_capture_async(NULL, "/", FILE_CASE_DEADLINE, where, CAPTURE_MAX, "where",
					       async_ended, NULL), 0);
	while (async_calls == 0 && now_ms() - t0 < FILE_CASE_DEADLINE)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("in the folder it was given", async_said_all);
}

/* 25: a command that cannot be run is not started; one whose output goes to a
 * file leaves the file whole, with no shell in between: a name with a space
 * and a ';' is one argument. */
static void test_a_command_into_a_file_takes_its_names_as_arguments(void)
{
	char *none[] = { NO_SUCH_PROGRAM, NULL };
	char *echo[] = { "sh", "-c", "printf '%s' \"$1\"", "sh",
			 "a b;c", NULL };
	char out[CAPTURE_MAX];
	char path[] = "xwpe-test-child-file-XXXXXX";  /* in the build folder */
	int status = 0, ran, fd;
	FILE *fp;

	ran = wpe_child_capture(none, out, sizeof out, FILE_CASE_DEADLINE,
				&status, NULL);
	chk("a missing program ends as one that cannot run", ran,
	    WPE_CAPTURE_ENDED);
	chk_true("and is not a success", !wpe_capture_succeeded(ran, status));

	fd = mkstemp(path);
	chk_true("a scratch name", fd >= 0);
	if (fd < 0)
		return;
	close(fd);
	ran = wpe_child_run_to_file(echo, path, FILE_CASE_DEADLINE, &status,
				    NULL);
	chk("into a file", ran, WPE_CAPTURE_ENDED);
	chk_true("exit 0", wpe_capture_succeeded(ran, status));
	out[0] = '\0';
	fp = fopen(path, "r");
	if (fp) {
		if (!fgets(out, sizeof out, fp))
			out[0] = '\0';
		fclose(fp);
	}
	chk_true("the file holds the one argument", !strcmp(out, "a b;c"));
	unlink(path);
}

/* 26: a command that takes longer than a moment is named on the status row
 * with the most the editor will wait; one that answers at once says nothing.
 * The deadline still ends it, and the line is taken back when the wait is
 * over, by the deadline or by the command's own end. */
#define SLOW_DEADLINE_MS     1500
#define SLOW_WHAT            "the probe"
#define SLOW_SAYS            "Waiting for the probe (at most 2 s)"
#define SLOW_ENDS_MS         10000
#define SAID_AFTER_MS        1000    /* a command is named once it takes this long */
#define SLOW_ENDS_SAYS       "Waiting for the probe (at most 10 s)"

static char taken_back[256];

static void on_over(const char *line)
{
	snprintf(taken_back, sizeof taken_back, "%s", line);
}

/** A group that is not closed at its leader's end: what the system says of it at that moment. */
static void on_trace_ask_group(const char *line)
{
	const char *id = strstr(line, " id=");
	int group = id ? atoi(id + strlen(" id=")) : 0;
	int answer;

	if (strncmp(line, "child rest ", strlen("child rest ")) || strstr(line, "closed") || group <= 1)
		return;
	errno = 0;
	answer = kill(-group, 0);
	printf("REPORT group sys-says=%d errno=%d: %s\n", answer, errno, line);
	test_sleep_ms(50);
	errno = 0;
	answer = kill(-group, 0);
	printf("REPORT group later sys-says=%d errno=%d\n", answer, errno);
}

static void test_a_slow_capture_is_named_with_its_deadline(void)
{
	char out[CAPTURE_MAX];
	char *hang[] = { "sh", "-c", "exec sleep 30", NULL };
	char *quick[] = { "true", NULL };
	char *slow[] = { "sh", "-c", "sleep 2", NULL };
	int status = 0, ran;
	long t0, took;

	said[0] = '\0';
	taken_back[0] = '\0';
	wpe_child_say_over_set(on_over);
	wpe_child_trace_set(on_trace_ask_group);
	t0 = now_ms();
	ran = wpe_child_capture(quick, out, sizeof out, SLOW_DEADLINE_MS,
				&status, SLOW_WHAT);
	took = now_ms() - t0;
	wpe_child_trace_set(NULL);
	chk("a quick one ends", ran, WPE_CAPTURE_ENDED);
	/* A loaded machine can need the whole moment to start a program. */
	if (took >= SAID_AFTER_MS)
		printf("SKIP: the quick command took %ld ms here, so it may be named\n", took);
	else
	{
		if (said[0] != '\0')
			printf("REPORT said during a quick command: %s\n", said);
		chk_true("and says nothing", said[0] == '\0');
		chk_true("and has nothing to take back", taken_back[0] == '\0');
	}
	taken_back[0] = '\0';

	ran = wpe_child_capture(slow, out, sizeof out, SLOW_ENDS_MS,
				&status, SLOW_WHAT);
	chk("one that takes its time ends by itself", ran, WPE_CAPTURE_ENDED);
	chk_true("it was named", !strcmp(said, SLOW_ENDS_SAYS));
	chk_true("and its line is taken back", !strcmp(taken_back, SLOW_ENDS_SAYS));
	taken_back[0] = '\0';

	t0 = now_ms();
	ran = wpe_child_capture(hang, out, sizeof out, SLOW_DEADLINE_MS,
				&status, SLOW_WHAT);
	took = now_ms() - t0;
	chk("a slow one is ended at its deadline", ran, WPE_CAPTURE_TIMED_OUT);
	chk_true("not before it", took >= SLOW_DEADLINE_MS);
	chk_true("and soon after it", took < SLOW_DEADLINE_MS + SLACK_BOUND_MS);
	if (strcmp(said, SLOW_SAYS) != 0)
		printf("  said: '%s'\n", said);
	chk_true("named with its deadline", !strcmp(said, SLOW_SAYS));
	chk_true("and taken back at it", !strcmp(taken_back, SLOW_SAYS));
	wpe_child_say_over_set(NULL);
}

/* @scenario SC-screen-08 */
/* 27: on a display that has a cancel key, the user who presses it while a
 * short command runs ends the command at once; the display is served first,
 * and the console, which sets no such key, waits as before. */
#define CANCEL_DEADLINE_MS   20000
/* A cancelled command is ended by SIGKILL: its end comes within the kill's
   grace, never near the deadline. */
#define CANCEL_ENDS_WITHIN_MS (WPE_CHILD_END_KILL_MS + SLACK_MS)
#define CANCEL_WHAT  "the probe"
#define CANCEL_SAYS  "Esc: stopped waiting for the probe"
static int served_before_cancel;

static void serve_display(void)
{
	served_before_cancel++;
}

static int cancel_pressed(void)
{
	return served_before_cancel > 0;
}

static void test_a_short_command_the_user_cancels_is_ended_at_once(void)
{
	char out[CAPTURE_MAX];
	char *hang[] = { "sh", "-c", "exec sleep 30", NULL };
	int status = 0, ran;
	long t0, took;

	served_before_cancel = 0;
	said[0] = '\0';
	wpe_child_capture_display_set(NULL, serve_display, cancel_pressed);
	t0 = now_ms();
	ran = wpe_child_capture(hang, out, sizeof out, CANCEL_DEADLINE_MS,
				&status, CANCEL_WHAT);
	took = now_ms() - t0;
	wpe_child_capture_display_set(NULL, NULL, NULL);
	chk("the user's cancel ended it", ran, WPE_CAPTURE_CANCELLED);
	if (strcmp(said, CANCEL_SAYS) != 0)
		printf("  said: '%s'\n", said);
	chk_true("and the editor says it stopped waiting",
		 !strcmp(said, CANCEL_SAYS));
	chk_true("by SIGKILL", WIFSIGNALED(status) &&
		 WTERMSIG(status) == SIGKILL);
	chk_true("long before the deadline", took < CANCEL_ENDS_WITHIN_MS);
	chk_true("the display was served first", served_before_cancel > 0);
	chk_true("not a success", !wpe_capture_succeeded(ran, status));
}

/* 28: a probe the editor made on its own does not take the user's Esc: the
 * cancel key is never asked, the probe ends at its deadline, and the editor
 * says nothing about a stop. */
#define PROBE_DEADLINE_MS  300
static int cancel_asked_of_probe;

static int cancel_counted(void)
{
	cancel_asked_of_probe++;
	return 1;
}

static void test_a_probe_is_not_ended_by_the_users_cancel(void)
{
	char out[CAPTURE_MAX];
	char *hang[] = { "sh", "-c", "exec sleep 30", NULL };
	int status = 0, ran;

	cancel_asked_of_probe = 0;
	said[0] = '\0';
	wpe_child_capture_display_set(NULL, serve_display, cancel_counted);
	ran = wpe_child_probe(hang, out, sizeof out, PROBE_DEADLINE_MS,
			      &status, CANCEL_WHAT);
	wpe_child_capture_display_set(NULL, NULL, NULL);
	chk("it ended at its deadline", ran, WPE_CAPTURE_TIMED_OUT);
	chk("the cancel key was not asked", cancel_asked_of_probe, 0);
	chk_true("and no stop was said", strstr(said, "Esc") == NULL);
}

/* @scenario SC-debug-72 */
/* @scenario SC-debug-82 */
/* @scenario SC-debug-103 */
/* ---- wpe_child_reap_install: a child's end wakes a loop with no editor ----
 *
 * What the sync layers and the C tests rely on: the owner's own SIGCHLD
 * reaper, so a followed child's end ends a wait on the loop at once, also
 * when a grandchild keeps the child's pipes open and no end of file comes.
 */
/* What the wait is given.  An end nobody notices lets the loop sleep all of
   it, so a wait that ends sooner was ended by the child's end: how much sooner
   is the machine's load and says nothing about the reaper. */
#define WAKE_DEADLINE_MS   test_scaled_ms(5000)
/* A shell that leaves a grandchild holding its output pipe, and ends.  The
   grandchild lives until the test closes the shell's input. */
#define HOLDER_SCRIPT      "exec 3<&0; cat <&3 & exit 0"
#define OWN_CHILD_EXIT     5

static Run reap_run;

static int reap_run_ended(void)
{
	return reap_run.calls > 0;
}

/** start_holder - Start HOLDER_SCRIPT with an input pipe the test holds. */
static int start_holder(Run *r)
{
	WpeChildSpec spec;
	char *argv[4];

	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, HOLDER_SCRIPT);
	spec.stdin_null = 0;
	return wpe_child_start(&spec, &r->c, on_ended, r);
}

/** pipe_is_open - Does somebody still hold the other end of the silent output
    @fd?  The editor's end does not block: a held pipe has nothing to read yet,
    one that everybody closed is at its end. */
static int pipe_is_open(int fd)
{
	char byte;

	return read(fd, &byte, 1) < 0 && errno == EAGAIN;
}

/** the_end_ends_the_wait - Wait on the loop for the end of reap_run's child;
    1 when that end was noticed before the wait's own deadline. */
static int the_end_ends_the_wait(void)
{
	long t0 = now_ms(), took;
	int said;

	said = wpe_fd_wait_for(reap_run_ended, WAKE_DEADLINE_MS,
			       "the test child's end");
	took = now_ms() - t0;
	if (said == WPE_WAIT_DONE && took < WAKE_DEADLINE_MS)
		return 1;
	printf("  the wait said %d after %ld ms\n", said, took);
	return 0;
}

/* @scenario SC-child-wait-06 */
static void test_a_reaper_for_the_loop_wakes_it_when_a_child_ends(void)
{
	struct sigaction first, again;
	pid_t own;
	int st = 0;

	chk("reap_install installs", wpe_child_reap_install(), 0);
	chk("and SIGCHLD has a handler now", sigaction(SIGCHLD, NULL, &first), 0);
	chk("not the default", first.sa_handler != SIG_DFL, 1);
	chk("a second call is accepted", wpe_child_reap_install(), 0);
	chk("and changes nothing", sigaction(SIGCHLD, NULL, &again), 0);
	chk("the same handler", again.sa_handler == first.sa_handler, 1);

	chk("a child that exits at once starts", start_sh(&reap_run, "exit 0"), 0);
	chk("and is noticed before its deadline", the_end_ends_the_wait(), 1);
	close_ends(&reap_run);

	/* The shell leaves a grandchild holding its output pipe: the pipe never
	   reaches its end, only the child's death can end the wait. */
	chk("a child that leaves a grandchild starts", start_holder(&reap_run), 0);
	chk("a child whose pipe a grandchild keeps open is noticed too",
	    the_end_ends_the_wait(), 1);
	chk("while the grandchild holds the pipe",
	    pipe_is_open(reap_run.c.out_fd), 1);
	close(reap_run.c.in_fd);
	reap_run.c.in_fd = WPE_CHILD_NO_FD;
	close_ends(&reap_run);

	/* A process the test forks and waits for itself keeps its status. */
	own = fork();
	if (own == 0)
		_exit(OWN_CHILD_EXIT);
	chk("a child the test forked", own > 0, 1);
	test_sleep_ms(2 * TEST_WAIT_STEP_MS);
	chk("is left for the test's own wait", waitpid(own, &st, 0) == own, 1);
	chk("with its status", exit_code(st), OWN_CHILD_EXIT);
}

/**
 * bound_the_descriptor_table - Run the rows under a hard descriptor limit of
 * ROWS_FD_TABLE where the system allows more.
 *
 * Where the owner closes a child's inherited descriptors with its loop
 * (macOS, or a system without close_range), every start walks the table up
 * to the hard limit, as far as 65536 closes; the quick starts of row 4 would
 * then be slow, and no longer race the reaper.  These rows are about the
 * start, the signal and the end of a child; test_childfds owns the loop and
 * its ceiling.  Every descriptor a row plants or scans is below ROWS_FD_TABLE.
 */
static void bound_the_descriptor_table(void)
{
	struct rlimit rl;

	if (getrlimit(RLIMIT_NOFILE, &rl) != 0)
		return;
	if (rl.rlim_max != RLIM_INFINITY && rl.rlim_max <= ROWS_FD_TABLE)
		return;
	rl.rlim_max = ROWS_FD_TABLE;
	if (rl.rlim_cur == RLIM_INFINITY || rl.rlim_cur > ROWS_FD_TABLE)
		rl.rlim_cur = ROWS_FD_TABLE;
	chk("the descriptor table is bounded for the rows",
	    setrlimit(RLIMIT_NOFILE, &rl), 0);
}

/* @scenario SC-debug-111 */
/* ---- what a start's policy makes of the leftover of its group -------------- */

#define LEFT_IS_THE_USERS    "they are yours to end"
#define LEFT_ENDS_WITH_EDITOR "they end with the editor"
#define LEFT_WAS_ENDED       "left programs running: ended"
#define UNSAID_SAYS          "must say what becomes of what it leaves running"

/** traced_rest_as - Did the owner trace @decision for group @id, whose
 * record has the policy named @policy ("with-editor", "users", ...)? */
static int traced_rest_as(pid_t id, const char *policy, const char *decision)
{
	char want[TRACE_LINE_MAX];

	snprintf(want, sizeof want, "child rest " TEST_CHILD_WHAT " id=%ld %s -> %s",
	         (long)id, policy, decision);
	return strstr(traced, want) != NULL;
}

/** start_with - Start @script as the test child, its policy @policy. */
static int start_with(Run *r, const char *script, WpeChildRestPolicy policy)
{
	WpeChildSpec spec;
	char *argv[4];

	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, script);
	spec.rest = policy;
	return wpe_child_start(&spec, &r->c, on_ended, r);
}

/* A shell that leaves a member of its group deaf to SIGTERM and ends only
 * once the member has said so: the member says its PID, tells the shell
 * (USR1), and the shell ends.  A policy that ends the leftover at the
 * leader's end then never signals a member that has not yet ignored SIGTERM. */
#define LEADER_LEAVES_DEAF_MEMBER \
	"trap 'exit 0' USR1; " \
	"(trap '' TERM; exec sh -c 'echo $$; kill -USR1 $PPID; exec sleep 30') & " \
	"while :; do wait; done"

void wpe_child_rest_open_ending_for_test(int id);
void wpe_child_rest_open_for_test(int id, int want);

static Run nested_inner;
static int nested_inner_started;
static pid_t nested_outer_pid;

/** nested_on_line - The trace hook of the row below: the owner says something of
 * the record under the outer child's number while that child's start is between
 * the take of its slot and the end of it; another start is made right there. */
static void nested_on_line(const char *line)
{
	static int done;

	if (done || !strstr(line, "a foreign group"))
		return;
	done = 1;
	nested_inner_started = start_sh(&nested_inner, "exit 0") == 0;
}

/** nested_open_record - In the gap before the outer child has its slot: a record
 * of its number is open already, so the start looks at it and says so. */
static void nested_open_record(pid_t pid)
{
	wpe_child_forked_for_test = NULL;
	nested_outer_pid = pid;
	wpe_child_rest_open_for_test((int)pid, 1);
}

/* A child started while another is being started is followed in a slot of its own. */
static void test_a_start_made_inside_a_start_takes_a_slot_of_its_own(void)
{
	static Run outer;

	nested_inner_started = 0;
	wpe_child_forked_for_test = nested_open_record;
	wpe_child_trace_set(nested_on_line);
	chk("start", start_sh(&outer, "exit 0"), 0);
	wpe_child_trace_set(NULL);
	chk_true("a start was made inside the start", nested_inner_started);
	loop_until_ended(&outer, 1, SLACK_MS);
	loop_until_ended(&nested_inner, 1, SLACK_MS);
	chk("the outer child's end was reported", outer.calls, 1);
	chk("the inner child's end was reported", nested_inner.calls, 1);
	close_ends(&outer);
	close_ends(&nested_inner);
}

/* A record of a child that another record follows gets no signal from a caller
 * that lets go of it: the owner does not follow it, and its number may be
 * another program's. */
static void test_a_child_the_owner_no_longer_follows_is_not_signalled(void)
{
	static Run r;
	static WpeChild stale;
	pid_t leader;

	chk("start", start_sh(&r, "echo $$; exec sleep 30"), 0);
	leader = read_pid(r.c.out_fd);
	stale = r.c;
	wpe_child_end_detached(&stale, SIGTERM);
	loop_for(SLACK_BASE_MS);
	chk("the child was not ended", r.calls, 0);
	chk_true("and runs", leader > 0 && !child_pid_ended(leader));
	wpe_child_end(&r.c, SIGKILL);
	loop_until_ended(&r, 1, SLACK_MS);
	close_ends(&r);
}

static volatile sig_atomic_t term_heard;

static void on_term_heard(int sig)
{
	(void)sig;
	term_heard = 1;
}

/** reused_holder - Fork a program of a session of its own that says, when asked
 * on @cmd, whether it heard SIGTERM.
 * Return: its pid; @cmd and @said are the test's ends of two pipes. */
static pid_t reused_holder(int *cmd, int *said_fd)
{
	int in[2], out[2];
	pid_t pid;
	char b;

	if (pipe(in) != 0 || pipe(out) != 0)
		return -1;
	pid = fork();
	if (pid == 0) {
		signal(SIGTERM, on_term_heard);
		setsid();
		close(in[1]);
		close(out[0]);
		if (write(out[1], "R", 1) != 1)        /* its own session is made */
			_exit(1);
		while (read(in[0], &b, 1) < 0 && errno == EINTR)
			;
		b = term_heard ? 'T' : 'N';
		_exit(write(out[1], &b, 1) != 1);
	}
	close(in[0]);
	close(out[1]);
	*cmd = in[1];
	*said_fd = out[0];
	return pid;
}

/* A group number the system gave to a living program is no group of the
 * editor's: neither an asked end nor the editor's own end reaches it. */
static void test_a_number_given_to_another_program_is_never_signalled(void)
{
	int cmd = -1, answers = -1, status = 0;
	char b = 'x';
	pid_t g = reused_holder(&cmd, &answers);
	void (*piped)(int);

	chk_true("the holder was started", g > 0);
	if (g <= 0)
		return;
	chk("the holder made its session", (int)read(answers, &b, 1), 1);
	piped = signal(SIGPIPE, SIG_IGN);      /* a holder that was killed makes the row fail, not end */
	wpe_child_rest_open_ending_for_test((int)g);
	wpe_child_end_from_handler();
	wpe_child_rest_end((int)g, SIGTERM);
	chk("the record is closed", wpe_child_rest_gone((int)g), 1);
	chk("the question reaches the holder", (int)write(cmd, "q", 1), 1);
	chk("the holder answers", (int)read(answers, &b, 1), 1);
	chk_true("the program that holds the number got no signal", b == 'N');
	waitpid(g, &status, 0);
	close(cmd);
	close(answers);
	signal(SIGPIPE, piped);
}

/** start_left_with - What a shell that leaves at once leaves behind (a member
 * deaf to SIGTERM), as a start of policy @policy. */
static void start_left_with(Run *r, pid_t *leader, pid_t *member,
                            WpeChildRestPolicy policy)
{
	chk("start", start_with(r, LEADER_LEAVES_DEAF_MEMBER, policy), 0);
	*leader = r->c.pid;
	*member = read_pid(r->c.out_fd);
	chk_true("the member's pid", *member > 0);
	loop_until_ended(r, 1, SLACK_MS);
	chk("the shell's end was reported", r->calls, 1);
}

/** end_left - Kill what a row left running, and let the loop reap it. */
static void end_left(Run *r, pid_t member)
{
	if (member > 0)
		kill(member, SIGKILL);
	until_gone(member);
	wpe_child_ending();
	close_ends(r);
}

/* A helper whose leader is reaped and not yet reported: its policy ends the
 * group with the leader, so the end is owed before the report (nothing asked
 * it yet) and after it (the ladder), and the editor's own end waits for both. */
static void test_a_helpers_end_is_owed_between_the_reap_and_the_report(void)
{
	static Run r;
	pid_t member;
	sigset_t saved;

	WpeChildSignalBlock(&saved);
	chk("start", start_with(&r, LEADER_LEAVES_DEAF_MEMBER, WPE_CHILD_REST_WITH_LEADER), 0);
	until_exited(r.c.pid);
	WpeChildSignalRestore(&saved);        /* the handler reaps it; the loop has not reported it */
	chk("nothing has been reported", r.calls, 0);
	chk("its group's end is owed before the report", wpe_child_ending(), 1);
	member = read_pid(r.c.out_fd);
	chk_true("the member's pid", member > 0);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell's end was reported", r.calls, 1);
	chk("and owed after it", wpe_child_ending(), 1);
	end_left(&r, member);
}

/** nothing_owed_within - Ask the owner, without running the loop (so no end
 * is reported meanwhile), until it says no end is owed, at most @ms.  A member
 * that was killed shows in its group until the system has reaped it, which
 * the owner's question is the one to see.
 * Return: 1 when wpe_child_ending() came to 0. */
static int nothing_owed_within(long ms)
{
	long left = ms;

	while (wpe_child_ending() != 0 && left > 0) {
		test_sleep_ms(TEST_WAIT_STEP_MS);
		left -= TEST_WAIT_STEP_MS;
	}
	return wpe_child_ending() == 0;
}

/* A leader whose end was asked, reaped and not yet reported, whose group has
 * emptied since: nothing is left to wait for, so the editor's own end does not
 * wait for a report that carries nothing. */
static void test_an_emptied_group_is_not_owed_between_the_reap_and_the_report(void)
{
	static Run r;
	pid_t member;
	sigset_t saved;

	chk("start", start_sh(&r, MEMBER_DEAF_TO_TERM), 0);
	member = read_pid(r.c.out_fd);
	chk_true("the member's pid", member > 0);
	WpeChildSignalBlock(&saved);
	wpe_child_end(&r.c, SIGTERM);
	until_exited(r.c.pid);
	kill_known(member);
	chk_true("the member is gone", test_wait_gone(member, SLACK_MS));
	WpeChildSignalRestore(&saved);        /* the handler reaps it; the loop has not reported it */
	chk("nothing has been reported", r.calls, 0);
	chk_true("nothing is owed before the report", nothing_owed_within(SLACK_MS));
	chk("and still nothing has been reported", r.calls, 0);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("the shell's end was reported", r.calls, 1);
	chk("and nothing after it", wpe_child_ending(), 0);
	close_ends(&r);
}

/* A spec that names no policy, or no reach, is refused before anything
 * runs: nothing says what becomes of what its group would leave. */
static void test_a_start_that_says_nothing_of_what_it_leaves_is_refused(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];

	trace_begin();
	said[0] = '\0';
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "exit 0");
	spec.rest = WPE_CHILD_REST_UNSET;
	errno = 0;
	chk("a start with no policy is refused", wpe_child_start(&spec, &r.c, on_ended, &r), -1);
	chk("with EPERM", errno, EPERM);
	chk_true("it is traced", strstr(traced, "child unsaid " TEST_CHILD_WHAT) != NULL);
	chk_true("and said", strstr(said, UNSAID_SAYS) != NULL);
	spec_sh(&spec, argv, "exit 0");
	spec.reach = WPE_CHILD_REACH_UNSET;
	errno = 0;
	chk("a start with no reach is refused", wpe_child_start(&spec, &r.c, on_ended, &r), -1);
	chk("with EPERM too", errno, EPERM);
	chk("nothing is followed", wpe_child_ending(), 0);
	trace_end();
}

/* A helper of the editor leaves nothing behind: what its shell left in the
 * background gets the polite signal at the shell's end and SIGKILL when the
 * grace is over, and the user reads that it was ended. */
static void test_what_a_helper_leaves_is_ended_at_its_leaders_end(void)
{
	static Run r;
	pid_t leader, member;
	long t0, deadline;

	trace_begin();
	said[0] = '\0';
	t0 = now_ms();
	start_left_with(&r, &leader, &member, WPE_CHILD_REST_WITH_LEADER);
	chk_true("the user reads it was ended", strstr(said, LEFT_WAS_ENDED) != NULL);
	chk_true("the owner traced the ladder", traced_rest_as(leader, "with-leader", "ending"));
	chk("its end is on the ladder", wpe_child_ending(), 1);
	chk_true("the member outlives the polite signal", member > 0 && !child_pid_ended(member));
	deadline = t0 + WPE_CHILD_END_GRACE_MS + SLACK_MS;
	while (member > 0 && !child_pid_reaped(member) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("the member is gone after the grace", member > 0 && child_pid_reaped(member));
	chk("and the group's record closes", wpe_child_rest_gone(leader), 1);
	end_left(&r, member);
	trace_end();
}

/* An assistant command's background job outlives the command and is kept:
 * said once, nothing on the ladder, the job still there after the grace and
 * the kill grace.  The editor's end asks it to end on the ladder, one that
 * ignores SIGTERM is killed at the grace, and a start's own end asked ends
 * it the same way. */
static void test_a_job_an_assistant_command_left_is_kept_until_the_editor_ends(void)
{
	static Run r;
	pid_t leader, member;
	long t0, deadline;

	trace_begin();
	said[0] = '\0';
	start_left_with(&r, &leader, &member, WPE_CHILD_REST_WITH_EDITOR);
	chk_true("the user reads it ends with the editor", strstr(said, LEFT_ENDS_WITH_EDITOR) != NULL);
	chk_true("the owner traced that it keeps it", traced_rest_as(leader, "with-editor", "kept"));
	chk("nothing is on the ladder", wpe_child_ending(), 0);
	loop_for(WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS + SLACK_MS);
	chk_true("the job is still there after the grace and the kill grace",
	         member > 0 && !child_pid_ended(member));
	wpe_child_rest_end_all(SIGTERM);
	t0 = now_ms();
	chk("the editor's end puts it on the ladder", wpe_child_ending(), 1);
	wpe_fd_poll(0);
	chk_true("the job outlives the polite signal", !child_pid_ended(member));
	deadline = t0 + WPE_CHILD_END_GRACE_MS + SLACK_MS;
	while (member > 0 && !child_pid_reaped(member) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("it is gone after the grace", member > 0 && child_pid_reaped(member));
	chk_true("not before it", now_ms() - t0 >= WPE_CHILD_END_GRACE_MS);
	end_left(&r, member);
	trace_end();
}

/* The same job, the editor ended by a signal: the handler kills it at once,
 * without the grace. */
static void test_a_signal_that_ends_the_editor_kills_a_job_an_assistant_command_left(void)
{
	static Run r;
	pid_t leader, member;
	long t0;

	start_left_with(&r, &leader, &member, WPE_CHILD_REST_WITH_EDITOR);
	chk_true("the job runs", member > 0 && !child_pid_ended(member));
	t0 = now_ms();
	wpe_child_end_from_handler();
	until_gone(member);
	chk_true("the job is killed", member > 0 && child_pid_reaped(member));
	chk_true("at once", now_ms() - t0 < WPE_CHILD_END_GRACE_MS);
	end_left(&r, member);
}

/* An end asked of the start ends its leftover, whatever the policy: the
 * assistant's deadline or Esc ends the command and what it left. */
static void test_an_asked_end_ends_what_an_assistant_command_left(void)
{
	static Run r;
	pid_t leader, member;
	long t0, deadline;

	start_left_with(&r, &leader, &member, WPE_CHILD_REST_WITH_EDITOR);
	t0 = now_ms();
	wpe_child_rest_end(leader, SIGTERM);
	chk("its end is on the ladder", wpe_child_ending(), 1);
	deadline = t0 + WPE_CHILD_END_GRACE_MS + SLACK_MS;
	while (member > 0 && !child_pid_reaped(member) && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	chk_true("the job is gone after the grace", member > 0 && child_pid_reaped(member));
	end_left(&r, member);
}

/* What the user's own program left is the user's: said once, and neither the
 * editor's end asking nor the handler touches it.  What others share is
 * never signalled and nothing is said of it. */
static void test_what_the_users_program_left_and_what_is_shared_are_spared(void)
{
	static Run r, q;
	pid_t leader, member, shared, shared_member;

	trace_begin();
	said[0] = '\0';
	start_left_with(&r, &leader, &member, WPE_CHILD_REST_USERS);
	chk_true("the user reads it is theirs to end", strstr(said, LEFT_IS_THE_USERS) != NULL);
	chk_true("the owner traced that it keeps it", traced_rest_as(leader, "users", "kept"));
	said[0] = '\0';
	start_left_with(&q, &shared, &shared_member, WPE_CHILD_REST_SHARED);
	chk_true("nothing is said of what others share", said[0] == '\0');
	chk_true("it is kept", traced_rest_as(shared, "shared", "kept"));
	wpe_child_rest_end_all(SIGTERM);
	chk("the editor's end puts neither on the ladder", wpe_child_ending(), 0);
	wpe_child_end_from_handler();
	loop_for(LOOP_SLICE_MS * 5);
	chk_true("the user's leftover is not touched", member > 0 && !child_pid_ended(member));
	chk_true("nor is what is shared", shared_member > 0 && !child_pid_ended(shared_member));
	end_left(&r, member);
	end_left(&q, shared_member);
	trace_end();
}

/* A table full of what assistant commands left refuses the next start and
 * drops none of them; one full of what a user's programs left makes room and
 * says so. */
static void test_a_table_of_kept_jobs_is_not_dropped_to_make_room(void)
{
	static Run r;

	trace_begin();
	wpe_child_rest_fill_left_for_test(1, WPE_CHILD_REST_WITH_EDITOR);
	said[0] = '\0';
	chk("the start is refused", start_sh(&r, "exit 0"), -1);
	chk_true("the user reads why", strstr(said, "too many programs running") != NULL);
	chk_true("nothing was dropped", strstr(traced, "evicted") == NULL);
	wpe_child_rest_fill_left_for_test(0, 0);
	wpe_child_rest_fill_left_for_test(1, WPE_CHILD_REST_USERS);
	said[0] = '\0';
	chk("with the user's leftovers a start makes room", start_sh(&r, "exit 0"), 0);
	chk_true("and says one is no longer followed", strstr(said, EVICTED_SAYS) != NULL);
	loop_until_ended(&r, 1, SLACK_MS);
	wpe_child_rest_fill_left_for_test(0, 0);
	close_ends(&r);
	trace_end();
}

/* A child that goes through the whole ladder and is given up on has its
 * group killed, not kept: the record says "killed" and the group is signalled.
 * SIGCHLD is held for the wait so the killed child stays a zombie the owner
 * has not reaped, which is how a child "does not end" for the ladder.  Once
 * it does end, the owner reaps it all the same, also with the reaper that
 * takes only its own children: a zombie nobody reaps would hold its group,
 * and so a record of the table, until the program ends. */
static void test_a_child_given_up_on_has_its_group_killed_not_kept(void)
{
	static Run r;
	pid_t leader;
	sigset_t held;
	long deadline;

	trace_begin();
	said[0] = '\0';
	WpeChildSignalBlock(&held);
	chk("start", start_sh(&r, DEAF_TO_TERM), 0);
	leader = r.c.pid;
	chk_true("it said it is deaf to SIGTERM", read_pid(r.c.out_fd) > 0);
	wpe_child_end(&r.c, SIGTERM);
	deadline = now_ms() + WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS + SLACK_MS;
	while (r.calls == 0 && now_ms() < deadline)
		wpe_fd_poll(LOOP_SLICE_MS);
	WpeChildSignalRestore(&held);
	chk("it was called back once", r.calls, 1);
	chk_true("as one given up on", r.how == WPE_CHILD_ENDED_UNKNOWN);
	chk_true("the owner said it did not end", strstr(said, DID_NOT_END) != NULL);
	chk_true("the group was killed", traced_rest(leader, "killed"));
	until_gone(leader);
	chk_true("the owner reaps what it gave up on once it has ended", child_pid_reaped(leader));
	reap_if_left(leader);
	chk("once it is reaped the group is gone", wpe_child_rest_gone(leader), 1);
	close_ends(&r);
	trace_end();
}

void wpe_child_rest_open_for_test(int id, int want);

/** foreign_group - A process group of another user, read from the system's
 * table, which this process (not root) may not signal; or 0.  Nothing is
 * ever sent to it. */
static pid_t foreign_group(void)
{
	char path[64], line[512];
	struct stat st;
	FILE *fp;
	int pid, pgrp;
	long found = 0;
	DIR *d = opendir("/proc");
	struct dirent *e;

	if (!d)
		return 0;
	while (!found && (e = readdir(d)) != NULL) {
		pid = atoi(e->d_name);
		if (pid <= 1)
			continue;
		snprintf(path, sizeof path, "/proc/%d/stat", pid);
		if (stat(path, &st) != 0 || st.st_uid == geteuid() || child_pid_ended(pid))
			continue;   /* a group with nobody left but the ended is an empty one */
		fp = fopen(path, "r");
		if (!fp)
			continue;
		if (fgets(line, sizeof line, fp) &&
		    sscanf(strrchr(line, ')') + 2, "%*c %*d %d", &pgrp) == 1 &&
		    pgrp > 1 && pgrp != getpgrp())
			found = pgrp;
		fclose(fp);
	}
	closedir(d);
	return (pid_t)found;
}

/* A group the owner may not signal is not an empty one: only "no such
 * process" means nothing is left, so the record of a group another user's
 * processes still hold stays open through a look. */
static void test_a_group_it_may_not_signal_is_not_empty(void)
{
	pid_t g = geteuid() == 0 ? 0 : foreign_group();

	if (g <= 0) {
		printf("SKIP: a group of another user to look at: none readable\n");
		return;
	}
	wpe_child_rest_open_for_test(g, 1);
	chk("the owner holds its record", wpe_child_rest_gone(g), 0);
	wpe_child_rest_open_for_test(g, 0);
}

/* ---- the keeper of an assistant command's group --------------------------- */

#define KEEPER_HELPER      "xwpe-contain"        /* built beside the test */
#define WAIT_ALL_PROBE_ARG "--wait-all-probe"
#define KEPT_JOB_SAYS_PID  "sleep 30 & echo $!; read go; exit 0"
#define KEPT_DEAF_JOB      "sh -c 'trap \"\" TERM; echo $$; exec sleep 30' & read go; exit 0"
/* bash where there is one: dash and NetBSD's sh have no job control without a
 * terminal, and FreeBSD and OpenBSD, whose sh has it, come without bash. */
#define JOB_IN_ITS_OWN_GROUP \
	"s=sh; command -v bash >/dev/null 2>&1 && s=bash; " \
	"$s -c 'set -m; sleep 30 >/dev/null 2>&1 & echo $!'; read go; exit 0"
#define NOT_KEPT_TRACE     "-> not kept\n"
#define WAITED_SAYS        "waited"
#define SAID_MAX           64

static char keeper_path[PATH_MAX];

/* What a command that waits for all its children does: with a child it did
 * not start it would wait for that one to end. */
static int wait_all_probe_main(void)
{
	while (wait(NULL) > 0 || errno == EINTR)
		;
	puts(WAITED_SAYS);
	return 0;
}

/* The sandbox record of an assistant child that is not sandboxed. */
static const WpeChildContain *unsandboxed(const char *prog)
{
	static WpeChildContain contain;

	memset(&contain, 0, sizeof contain);
	contain.name = "test";
	contain.prog = prog;
	contain.envp = environ;
	return &contain;
}

static void spec_ai(WpeChildSpec *spec, char **argv, const char *script)
{
	spec_sh(spec, argv, script);
	spec->origin = WPE_CHILD_ORIGIN_AI;
	spec->contain = unsandboxed("/bin/sh");
	spec->rest = WPE_CHILD_REST_WITH_LEADER;
	spec->stdin_null = 0;
	spec->keeper = keeper_path;
}

static int start_ai(Run *r, const char *script)
{
	WpeChildSpec spec;
	char *argv[4];

	memset(r, 0, sizeof *r);
	spec_ai(&spec, argv, script);
	return wpe_child_start(&spec, &r->c, on_ended, r);
}

/* Let the shell that reads a line go on and end, and take its report. */
static void release_leader(Run *r)
{
	chk("the shell was told to end", write(r->c.in_fd, "go\n", 3), 3);
	loop_until_ended(r, 1, SLACK_MS);
	chk("the shell's end was reported", r->calls, 1);
}

static void close_all_ends(Run *r)
{
	if (r->c.in_fd >= 0)
		close(r->c.in_fd);
	r->c.in_fd = WPE_CHILD_NO_FD;
	close_ends(r);
}

/* The keeper in the group @group, or 0; -1 where no process table says. */
static pid_t keeper_in_group(pid_t group)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	char path[PATH_MAX], line[512], *at;
	pid_t found = 0;
	long pgrp;
	FILE *f;

	if (!d || access("/proc/self/stat", R_OK) != 0) {
		if (d)
			closedir(d);
		return -1;
	}
	while (!found && (e = readdir(d)) != NULL) {
		if (atol(e->d_name) <= 0)
			continue;
		snprintf(path, sizeof path, "/proc/%ld/stat", atol(e->d_name));
		f = fopen(path, "r");
		if (!f)
			continue;
		if (fgets(line, sizeof line, f) && strstr(line, "(" KEEPER_HELPER ")") &&
		    (at = strrchr(line, ')')) != NULL &&
		    sscanf(at + 1, " %*c %*d %ld", &pgrp) == 1 && pgrp == (long)group)
			found = (pid_t)atol(e->d_name);
		fclose(f);
	}
	closedir(d);
	return found;
}

static int times_traced(const char *what)
{
	const char *at = traced;
	int n = 0;

	while ((at = strstr(at, what)) != NULL) {
		n++;
		at += strlen(what);
	}
	return n;
}

/* A group the user's `kill -STOP` or the command itself stopped has a keeper
 * that cannot answer: the editor waits a moment at most and takes the group
 * for one that has members, and the end it asks for is carried out when the
 * group goes on. */
static void test_a_stopped_group_never_holds_the_editor(void)
{
	static Run r;
	pid_t leader, job;
	long t0;

	begin_with_no_earlier_record();
	chk("start", start_ai(&r, KEPT_DEAF_JOB), 0);
	leader = r.c.pid;
	job = read_pid(r.c.out_fd);
	chk_true("the job's pid", job > 0);
	release_leader(&r);
	chk("the group is stopped", kill(-leader, SIGSTOP), 0);
	t0 = now_ms();
	chk("a stopped group has members", wpe_child_group_gone(leader), 0);
	chk_true("and the editor was not held", now_ms() - t0 < SLACK_BOUND_MS);
	wpe_child_rest_end(leader, SIGTERM);
	chk("the group goes on", kill(-leader, SIGCONT), 0);
	loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	until_gone(job);
	chk_true("and the end asked of it is carried out", child_pid_reaped(job));
	close_all_ends(&r);
}

/* The editor ends in order while a command's job is stopped: what the editor
 * asks of the group reaches it, though nobody else lets the group go on. */
static void test_an_end_asked_reaches_a_stopped_group(void)
{
	static Run r;
	pid_t leader, job;

	begin_with_no_earlier_record();
	chk("start", start_ai(&r, KEPT_DEAF_JOB), 0);
	leader = r.c.pid;
	job = read_pid(r.c.out_fd);
	chk_true("the job's pid", job > 0);
	release_leader(&r);
	chk("a look reads the keeper", wpe_child_group_gone(leader), 0);
	chk("the group is stopped", kill(-leader, SIGSTOP), 0);
	wpe_child_rest_end(leader, SIGTERM);
	loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	until_gone(job);
	chk_true("the stopped job was ended", child_pid_reaped(job));
	kill_known(job);
	close_all_ends(&r);
}

#define JOB_IN_THE_GROUP "sleep 30 >/dev/null 2>&1 & echo $!; read go; exit 0"

void wpe_child_rest_open_for_test(int id, int want);

/* A group the editor stops following is not a group whose editor is gone: the
 * keeper is let go before its socket is closed, and ends nothing. */
static void test_a_record_dropped_lets_its_keeper_go_and_ends_nothing(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];
	pid_t leader, job;

	begin_with_no_earlier_record();
	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, JOB_IN_THE_GROUP);
	spec.rest = WPE_CHILD_REST_WITH_EDITOR;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	leader = r.c.pid;
	job = read_pid(r.c.out_fd);
	chk_true("the job's pid", job > 0);
	release_leader(&r);
	chk("a look reads the keeper", wpe_child_group_gone(leader), 0);
	wpe_child_rest_open_for_test((int)leader, 0);
	loop_for(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	chk_true("the job still runs", !child_pid_reaped(job));
	chk_true("and its keeper has gone", keeper_in_group(leader) <= 0);
	kill_known(job);
	until_gone(job);
	close_all_ends(&r);
}

static int nothing_ending(void)
{
	return wpe_child_ending() == 0;
}

/* No signal tells the editor that the last member of a group whose leader went
 * first has ended, so its end looks again meanwhile: a job that ends at the
 * polite signal does not cost the user the whole grace. */
static void test_the_editors_end_goes_when_a_left_job_has_ended(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];
	pid_t job;
	long t0;

	begin_with_no_earlier_record();
	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, JOB_IN_THE_GROUP);
	spec.rest = WPE_CHILD_REST_WITH_EDITOR;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	job = read_pid(r.c.out_fd);
	chk_true("the job's pid", job > 0);
	release_leader(&r);
	wpe_child_rest_end_all(SIGTERM);
	/* the polite signal ends this job, perhaps before the look */
	chk_true("its end is on the ladder, or it has ended", wpe_child_ending() == 1 || child_pid_ended(job));
	t0 = now_ms();
	chk("the wait ends", wpe_fd_wait_for(nothing_ending, WPE_CHILD_END_GRACE_MS + SLACK_MS, "the job"),
	    WPE_WAIT_DONE);
	chk_true("well before the grace is over", now_ms() - t0 < WPE_CHILD_END_GRACE_MS / 2);
	until_gone(job);
	kill_known(job);
	close_all_ends(&r);
}

#define TIMERS_HELD     64      /* more than the loop has room for */
#define HELD_FOR_MS     60000

static void on_held_timer(void *data)
{
	(void)data;
}

/* A loop with no room for the ladder's timer cannot look again later, so the
 * group is killed at once and not asked about over and over until the grace. */
static void test_an_end_with_no_room_for_its_timer_kills_at_once(void)
{
	static Run r;
	pid_t leader, member;
	int held[TIMERS_HELD], n = 0;
	long t0;

	begin_with_no_earlier_record();
	trace_begin();
	start_left_behind(&r, &leader, &member);
	while (n < TIMERS_HELD && (held[n] = wpe_timer_add(HELD_FOR_MS, 0, on_held_timer, NULL)) > WPE_TIMER_NONE)
		n++;
	chk_true("the loop's timers are all taken", n < TIMERS_HELD);
	t0 = now_ms();
	wpe_child_rest_end(leader, SIGTERM);
	chk_true("it returns at once", now_ms() - t0 < WPE_CHILD_END_GRACE_MS / 2);
	chk_true("the group was killed", traced_rest(leader, "killed"));
	while (n > 0)
		wpe_timer_del(held[--n]);
	until_gone(member);
	chk("nothing is left", wpe_child_rest_gone(leader), 1);
	close_ends(&r);
	trace_end();
}

#define EXEC_CHAIN_ARG     "--exec-chain"
#define EXEC_CHAIN_LENGTH  400     /* programs one after the other: busy with it all through a round */
#define EXEC_CHAIN_ROUNDS  30
#define EXEC_CHAIN_STEP_MS 1

/** exec_chain_main - Replace this program by itself @left times, then wait for a signal. */
static int exec_chain_main(const char *self, const char *left)
{
	char next[16];
	int n = atoi(left);

	if (n <= 0)
		for (;;)
			pause();
	snprintf(next, sizeof next, "%d", n - 1);
	execl(self, self, EXEC_CHAIN_ARG, next, (char *)NULL);
	return 1;
}

/* A program ended in the very moment it starts another in its place does not
 * run on: NetBSD loses a SIGKILL that comes then. */
static void test_a_program_that_is_replacing_itself_is_ended_all_the_same(void)
{
	static Run r;
	char command[PATH_MAX + 64];
	int i, left = 0;

	snprintf(command, sizeof command, "exec '%s' %s %d", self_path, EXEC_CHAIN_ARG, EXEC_CHAIN_LENGTH);
	for (i = 0; i < EXEC_CHAIN_ROUNDS; i++) {
		pid_t pid;

		chk("start", start_sh(&r, command), 0);
		pid = r.c.pid;
		loop_for(LOOP_SLICE_MS + i * EXEC_CHAIN_STEP_MS);
		wpe_child_end(&r.c, WPE_CHILD_NO_SIGNAL);
		wpe_child_end(&r.c, WPE_CHILD_NO_SIGNAL);   /* a second end kills now */
		loop_until_ended(&r, 1, SLACK_MS);
		if (!child_pid_ended(pid)) {
			left++;
			kill_known(pid);
		}
		close_ends(&r);
	}
	chk("programs that ran on after their end", left, 0);
}

/* Signals that come closer together than one read of a keeper waits, for two
 * seconds and no longer. */
#define SIGNAL_EVERY_US    20000
#define SIGNALS_SENT       100
#define SIGNALLED_LOOK_MS  1000
static volatile sig_atomic_t signals_left;

static void on_repeated_signal(int sig)
{
	static const struct itimerval off;

	(void)sig;
	if (--signals_left <= 0)
		(void)setitimer(ITIMER_REAL, &off, NULL);
}

/* One look at @group while signals keep interrupting it: how long it took. */
static long look_under_signals_ms(pid_t group)
{
	const struct itimerval every = { { 0, SIGNAL_EVERY_US }, { 0, SIGNAL_EVERY_US } };
	struct itimerval held;	/* the hang guard's alarm() is this timer too */
	struct sigaction counted, before;
	long from;

	memset(&counted, 0, sizeof counted);
	counted.sa_handler = on_repeated_signal;
	sigemptyset(&counted.sa_mask);
	signals_left = SIGNALS_SENT;
	chk("the signals are taken", sigaction(SIGALRM, &counted, &before), 0);
	from = now_ms();
	chk("the signals start", setitimer(ITIMER_REAL, &every, &held), 0);
	chk("a stopped keeper's group is kept", wpe_child_group_gone(group), 0);
	from = now_ms() - from;
	chk("the signals stop and the guard's alarm is back", setitimer(ITIMER_REAL, &held, NULL), 0);
	sigaction(SIGALRM, &before, NULL);
	chk("the row's hang guard is still armed", getitimer(ITIMER_REAL, &held), 0);
	chk_true("its alarm is still to come", held.it_value.tv_sec > 0 || held.it_value.tv_usec > 0);
	return from;
}

/* A shell with job control gives its job a group of its own and ends: the
 * command's group is then empty, and only its keeper can say what is left.  A
 * keeper too slow to say it (stopped here, a loaded machine otherwise) keeps
 * the record, so the job is still reached. */
static void test_a_silent_keeper_keeps_what_left_the_group(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];
	pid_t leader, job, keeper;

	begin_with_no_earlier_record();
	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, JOB_IN_ITS_OWN_GROUP);
	spec.rest = WPE_CHILD_REST_WITH_EDITOR;	/* as a command of the assistant's is */
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	leader = r.c.pid;
	job = read_pid(r.c.out_fd);
	chk_true("the job's pid", job > 0);
	keeper = keeper_in_group(leader);
	if (keeper > 0) {
		chk("the keeper is stopped", kill(keeper, SIGSTOP), 0);
		release_leader(&r);
		chk("its silence is not the end", wpe_child_group_gone(leader), 0);
		chk_true("signals do not start the wait for it again",
		         look_under_signals_ms(leader) < SIGNALLED_LOOK_MS);
		chk("the keeper goes on", kill(keeper, SIGCONT), 0);
#ifdef __linux__
		chk("it says the job is there", wpe_child_group_gone(leader), 0);
		wpe_child_rest_end(leader, SIGTERM);
		loop_while_ending(WPE_CHILD_END_GRACE_MS + SLACK_MS);
		until_gone(job);
		chk_true("the job was ended", child_pid_reaped(job));
#else
		printf("SKIP: a keeper reaches a group beside its own on Linux only (xwpe-keep.c)\n");
#endif
	} else {
		printf("SKIP: no process table to find the keeper in\n");
		release_leader(&r);
	}
	kill_known(job);
	close_all_ends(&r);
}

#ifdef __linux__
/* Does a look find nobody left in @group within @ms? */
static int found_gone_within(pid_t group, long ms)
{
	long until = now_ms() + ms;

	while (!wpe_child_group_gone(group)) {
		if (now_ms() >= until)
			return 0;
		wpe_fd_poll(LOOP_SLICE_MS);
	}
	return 1;
}

/* The editor's part: a command of the assistant's, with its keeper, whose job
 * ends and is never waited for. */
static void a_kept_group_of_an_ended_job_is_gone(const char *script)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];
	pid_t leader, job;

	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, script);
	spec.rest = WPE_CHILD_REST_WITH_EDITOR;	/* as a command of the assistant's is */
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	leader = r.c.pid;
	job = read_pid(r.c.out_fd);
	chk_true("the job's pid", job > 0);
	chk_true("it has its keeper", keeper_in_group(leader) > 0);
	release_leader(&r);
	chk("a job that runs keeps the record", wpe_child_group_gone(leader), 0);
	if (job > 0) {
		chk("the job is ended", kill(job, SIGKILL), 0);
		while (!child_pid_ended(job))
			wpe_fd_poll(LOOP_SLICE_MS);
		chk_true("nobody waited for it", !child_pid_reaped(job));
		/* A keeper that is slow to answer counts as members, so look again. */
		chk_true("the keeper says nobody is left", found_gone_within(leader, SLACK_MS));
		chk("a look closes the record", wpe_child_rest_gone(leader), 1);
	}
	close_all_ends(&r);
}

/* Under a first process that waits for nobody (a container without an init) an
 * ended job stays in the table for good.  Its keeper counted it for good too,
 * and after as many commands as the owner has records none could run.  This
 * process plays the first one, and a child of it plays the editor: once for a
 * job in the command's group, once for one that took a group of its own. */
static void test_a_keeper_does_not_count_the_ended_nobody_waits_for(void)
{
	static const char *const jobs[] = { JOB_IN_THE_GROUP, JOB_IN_ITS_OWN_GROUP };
	size_t i;
	pid_t editor;
	int before;

	begin_with_no_earlier_record();
	chk("this process takes the orphans", prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0), 0);
	for (i = 0; i < sizeof jobs / sizeof *jobs; i++) {
		before = fails;
		fflush(stdout);
		editor = fork();
		if (editor == 0) {
			a_kept_group_of_an_ended_job_is_gone(jobs[i]);
			fflush(stdout);
			_exit(fails != before);
		}
		chk("the editor's part found the group gone", test_wait_child(editor, 2 * SLACK_MS), 0);
	}
	prctl(PR_SET_CHILD_SUBREAPER, 0, 0, 0, 0);
}
#else
static void test_a_keeper_does_not_count_the_ended_nobody_waits_for(void)
{
	printf("SKIP: a first process that waits for nobody is met in containers, on Linux\n");
}
#endif

#ifdef __linux__
#define SAME_NUMBER_ARG    "--same-number"
#define SAME_NUMBER_SKIP   77
#define LAST_NUMBER_FILE   "/proc/sys/kernel/ns_last_pid"   /* of a pid namespace of one's own: writable */
#define LEAVES_A_SESSION   "setsid sh -c 'echo $$; exec sleep 30' 2>/dev/null & read go; exit 0"

/** next_number - Have the system give @pid to the next process. */
static int next_number(pid_t pid)
{
	FILE *f = fopen(LAST_NUMBER_FILE, "w");

	if (!f)
		return 0;
	fprintf(f, "%ld", (long)pid - 1);
	return fclose(f) == 0;
}

/* Inside a pid namespace: the kept job of a command whose number a later child
 * got is not ended with that child, and still ends when the editor does. */
static int same_number_main(void)
{
	static Run command, later;
	WpeChildSpec spec;
	char *argv[4];
	pid_t leader, job;

	wpe_child_reap_install();
	wpe_child_say_set(on_say);
	memset(&command, 0, sizeof command);
	spec_ai(&spec, argv, LEAVES_A_SESSION);
	spec.rest = WPE_CHILD_REST_WITH_EDITOR;
	spec.reach = WPE_CHILD_REACH_TREE;
	spec.keeper = NULL;
	chk("a command that leaves a job in a session of its own", wpe_child_start(&spec, &command.c, on_ended, &command), 0);
	leader = command.c.pid;
	job = read_pid(command.c.out_fd);
	release_leader(&command);
	chk("its job is kept", wpe_child_rest_of_commands(), 1);

	memset(&later, 0, sizeof later);
	spec_sh(&spec, argv, "exec sleep 30");
	spec.group = WPE_CHILD_EDITORS_GROUP;
	if (!next_number(leader))
		return SAME_NUMBER_SKIP;
	chk("a later child", wpe_child_start(&spec, &later.c, on_ended, &later), 0);
	chk("has the command's number", later.c.pid, leader);
	wpe_child_end(&later.c, SIGTERM);
	loop_until_ended(&later, 1, SLACK_MS);
	loop_for(EARLIER_GROUP_END_MS);
	chk_true("the job runs on when that child was ended", !child_pid_ended(job));
	chk("and is still counted", wpe_child_rest_of_commands(), 1);
	wpe_child_rest_kill_commands();
	loop_until_no_record(SLACK_MS);
	chk("the editor's end ends it", wpe_child_rest_of_commands(), 0);
	return fails != 0;
}

static void test_a_later_child_with_a_commands_number_does_not_end_its_job(void)
{
	char line[PATH_MAX + 64];
	int status;

	fflush(stdout);
	snprintf(line, sizeof line, "unshare -Urpf --mount-proc '%s' " SAME_NUMBER_ARG, self_path);
	if (system("unshare -Urpf --mount-proc true 2>/dev/null") != 0) {
		printf("SKIP: a number given out again: no pid namespace here\n");
		return;
	}
	status = system(line);
	if (WIFEXITED(status) && WEXITSTATUS(status) == SAME_NUMBER_SKIP) {
		printf("SKIP: a number given out again: %s cannot be written\n", LAST_NUMBER_FILE);
		return;
	}
	chk("the part in the namespace", status, 0);
}
#else
static void test_a_later_child_with_a_commands_number_does_not_end_its_job(void)
{
	printf("SKIP: a number is given out again on purpose on Linux only\n");
}
#endif

/* A child that leads a group in the editor's own session gets no keeper: what
 * the keeper ends beside its group is its session's, which would be his. */
static void test_a_group_in_the_editors_session_has_no_keeper(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];

	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, "read go");
	spec.group = WPE_CHILD_OWN_GROUP;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	chk("no keeper beside it", keeper_in_group(r.c.pid) > 0, 0);
	release_leader(&r);
	close_all_ends(&r);
}

/* The keeper is all the editor has to reach a group whose shell is gone.
 * Killed (by the command, by the system), nothing is sent to a number that
 * may be another program's: the job is left running and the trace says it. */
static void test_a_lost_keeper_signals_nothing(void)
{
	static Run r;
	pid_t leader, job, keeper;

	begin_with_no_earlier_record();
	chk("start", start_ai(&r, KEPT_JOB_SAYS_PID), 0);
	leader = r.c.pid;
	job = read_pid(r.c.out_fd);
	chk_true("the job's pid", job > 0);
	keeper = keeper_in_group(leader);
	if (keeper < 0) {
		printf("SKIP: no process table to find the keeper in\n");
		wpe_child_end(&r.c, SIGKILL);
		loop_until_ended(&r, 1, SLACK_MS);
		close_all_ends(&r);
		return;
	}
	chk_true("the command has a keeper in its group", keeper > 0);
	trace_begin();
	if (keeper > 0)
		kill(keeper, SIGKILL);
	release_leader(&r);
	loop_for(WPE_CHILD_END_GRACE_MS + SLACK_BASE_MS);
	chk_true("the job was not signalled", !child_pid_ended(job));
	chk("the trace says once that it is not kept", times_traced(NOT_KEPT_TRACE), 1);
	chk("and the group is no longer followed", wpe_child_rest_census_for_test(0), 0);
	trace_end();
	kill_known(job);
	until_gone(job);
	close_all_ends(&r);
}

/* A helper that cannot be run costs the user nothing but the guarantee: the
 * command runs, and the next start has its keeper. */
static void test_a_command_without_a_keeper_runs_and_the_next_has_one(void)
{
	static Run r, next;
	WpeChildSpec spec;
	char *argv[4];
	pid_t job;

	begin_with_no_earlier_record();
	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, KEPT_JOB_SAYS_PID);
	spec.keeper = "/nonexistent/helper";
	trace_begin();
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	job = read_pid(r.c.out_fd);
	chk_true("the command runs", job > 0);
	release_leader(&r);
	loop_until_no_record(SLACK_MS);
	chk("the trace says it is not kept", times_traced(NOT_KEPT_TRACE), 1);
	chk_true("and nothing was sent to the job", !child_pid_ended(job));
	trace_end();
	kill_known(job);
	until_gone(job);
	close_all_ends(&r);

	chk("the next start", start_ai(&next, KEPT_JOB_SAYS_PID), 0);
	job = read_pid(next.c.out_fd);
	chk_true("has its keeper", keeper_in_group(next.c.pid) != 0);
	release_leader(&next);
	until_gone(job);
	chk_true("which ends what the shell leaves", child_pid_reaped(job));
	close_all_ends(&next);
}

/* What the user starts himself is his: no keeper, whatever the spec holds. */
static void test_a_command_of_the_users_has_no_keeper(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];

	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, "echo $$; read go");
	spec.origin = WPE_CHILD_ORIGIN_USER;
	spec.contain = NULL;
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	chk_true("it runs", read_pid(r.c.out_fd) > 0);
	chk_true("with no keeper beside it", keeper_in_group(r.c.pid) <= 0);
	release_leader(&r);
	close_all_ends(&r);
}

/* A command that waits for all its children, or reads its output to the end,
 * sees only what it started. */
static void test_the_keeper_is_no_child_of_the_command_and_holds_no_output(void)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4], said_out[SAID_MAX];
	size_t n = 0;
	ssize_t got = -1;
	long deadline;

	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, "");
	argv[0] = (char *)self_path;
	argv[1] = (char *)WAIT_ALL_PROBE_ARG;
	argv[2] = NULL;
	spec.argv = argv;
	spec.contain = unsandboxed(self_path);
	chk("start", wpe_child_start(&spec, &r.c, on_ended, &r), 0);
	deadline = now_ms() + SLACK_MS;
	while (got != 0 && n < sizeof said_out - 1 && now_ms() < deadline) {
		got = read(r.c.out_fd, said_out + n, sizeof said_out - 1 - n);
		if (got > 0)
			n += (size_t)got;
		else if (got < 0)
			wpe_fd_poll(LOOP_SLICE_MS);
	}
	said_out[n] = '\0';
	chk("its output came to its end", got, 0);
	chk_true("after it waited for its children", strstr(said_out, WAITED_SAYS) != NULL);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("and it ended", r.calls, 1);
	if (!r.calls) {
		wpe_child_end(&r.c, SIGKILL);
		loop_until_ended(&r, 1, SLACK_MS);
	}
	close_all_ends(&r);
}

/* The keeper is made while 0, 1 and 2 are still the editor's: an editor whose
 * output goes to a pipe must not have it held open by a command's keeper. */
static void test_the_keeper_holds_nothing_of_the_editors(void)
{
	static Run r;
	struct pollfd end;
	int out[2], mine;
	char byte;

	fflush(stdout);
	mine = dup(STDOUT_FILENO);
	chk("a pipe stands for the editor's output", pipe(out), 0);
	chk("it is the output now", dup2(out[1], STDOUT_FILENO), STDOUT_FILENO);
	close(out[1]);
	chk_true("start", start_ai(&r, "echo $$; read go") == 0);
	dup2(mine, STDOUT_FILENO);
	close(mine);
	chk_true("the command runs", read_pid(r.c.out_fd) > 0);
	end.fd = out[0];
	end.events = POLLIN;
	while (poll(&end, 1, (int)SLACK_MS) < 0 && errno == EINTR)
		;
	chk("the output of the editor came to its end", (end.revents & POLLHUP) != 0 && read(out[0], &byte, 1) == 0, 1);
	close(out[0]);
	release_leader(&r);
	close_all_ends(&r);
}

/* A command that stops its own group as its first act does not stop the
 * editor, and can still be ended. */
static void test_a_command_that_stops_its_group_can_be_ended(void)
{
	static Run r;
	long t0;

	chk("start", start_ai(&r, "echo $$; kill -STOP 0; sleep 30"), 0);
	chk_true("it runs", read_pid(r.c.out_fd) > 0);
	t0 = now_ms();
	chk("its group has members", wpe_child_group_gone(r.c.pid), 0);
	chk_true("the editor was not held", now_ms() - t0 < SLACK_BOUND_MS);
	wpe_child_end(&r.c, SIGKILL);
	loop_until_ended(&r, 1, SLACK_MS);
	chk("it ended", r.calls, 1);
	close_all_ends(&r);
}

/* The editor's end of the keeper's socket says by closing that the editor is
 * gone, so no program it starts may hold it too. */
static void test_the_keepers_socket_is_in_no_other_program(void)
{
	static Run r;
	char before[FD_SCAN_MAX];
	struct stat st;
	int fd, sockets = 0;

	for (fd = 0; fd < FD_SCAN_MAX; fd++)
		before[fd] = fcntl(fd, F_GETFD) >= 0;
	chk("start", start_ai(&r, KEPT_JOB_SAYS_PID), 0);
	for (fd = 0; fd < FD_SCAN_MAX; fd++) {
		if (before[fd] || fstat(fd, &st) != 0 || !S_ISSOCK(st.st_mode))
			continue;
		sockets++;
		chk("a socket of the start is closed on exec", fcntl(fd, F_GETFD) & FD_CLOEXEC, FD_CLOEXEC);
	}
	chk("the start left one socket", sockets, 1);
	chk_true("the job runs", read_pid(r.c.out_fd) > 0);
	release_leader(&r);
	loop_until_no_record(WPE_CHILD_END_GRACE_MS + SLACK_MS);
	close_all_ends(&r);
}

/* A commit whose hook waits for a word that never comes: git holds the lock on
 * its index and is the hook's parent, both below the shell of the command. */
#define COMMIT_IN_A_HOOK \
	"cd '%s' && git init -q . && mkdir -p .git/hooks && mkfifo word && " \
	"printf '#!/bin/sh\\necho $$ > pid\\n: > began\\nread x < word\\n: > ended\\nexit 1\\n' > .git/hooks/pre-commit && " \
	"chmod 755 .git/hooks/pre-commit && echo a > a && git add a && " \
	"git -c user.name=a -c user.email=a@b.invalid commit -a -m a >/dev/null 2>&1; : > after"

/* The editor's part: the command @script of the assistant's runs in a session
 * of its own; its leader's number goes to @tell, and the editor waits to be
 * killed. */
static void be_an_editor_with_a_command(const char *script, int tell)
{
	static Run r;
	WpeChildSpec spec;
	char *argv[4];

	memset(&r, 0, sizeof r);
	spec_ai(&spec, argv, script);
	spec.die_with_editor = 1;
	if (wpe_child_start(&spec, &r.c, on_ended, &r) != 0)
		r.c.pid = 0;
	if (write(tell, &r.c.pid, sizeof r.c.pid) != (ssize_t)sizeof r.c.pid)
		_exit(1);
	for (;;)
		pause();
}

static int in_dir(char *path, size_t size, const char *dir, const char *leaf)
{
	return test_path_join(path, size, dir, leaf) == 0 && access(path, F_OK) == 0;
}

/* Wait until the file @leaf of @dir is there (@there) or is not. */
static int file_within(const char *dir, const char *leaf, int there)
{
	char path[TEST_DIR_PATH_SIZE];
	long deadline = now_ms() + SLACK_MS;

	while (in_dir(path, sizeof path, dir, leaf) != there) {
		if (now_ms() >= deadline)
			return 0;
		wpe_fd_poll(LOOP_SLICE_MS);
	}
	return 1;
}

/* Wait until @pid, which some other process waits for or nobody does, has ended. */
static int ended_within(pid_t pid)
{
	long deadline = now_ms() + SLACK_MS;

	while (!child_pid_ended(pid)) {
		if (now_ms() >= deadline)
			return 0;
		wpe_fd_poll(LOOP_SLICE_MS);
	}
	return 1;
}

/* The number the hook wrote into the file @leaf of @dir, 0 for none. */
static pid_t pid_in(const char *dir, const char *leaf)
{
	char path[TEST_DIR_PATH_SIZE];
	long pid = 0;
	FILE *f;

	if (test_path_join(path, sizeof path, dir, leaf) != 0 || (f = fopen(path, "r")) == NULL)
		return 0;
	if (fscanf(f, "%ld", &pid) != 1)
		pid = 0;
	fclose(f);
	return (pid_t)pid;
}

/* The editor is killed outright while a commit stands in the user's hook, on
 * every system, with a parent-death signal or none: git and the hook end, and
 * git takes its lock away, so the user's next git command works. */
static void test_a_commit_and_its_hook_end_with_a_killed_editor(void)
{
	char dir[TEST_DIR_PATH_SIZE], script[TEST_DIR_PATH_SIZE + sizeof COMMIT_IN_A_HOOK];
	pid_t editor, leader = 0, hook;
	int tell[2];

	if (system("git --version >/dev/null 2>&1") != 0) {
		printf("SKIP: no git to commit with\n");
		return;
	}
	if (test_dir_make(dir, sizeof dir, "killed-commit") != 0)
		return;
	snprintf(script, sizeof script, COMMIT_IN_A_HOOK, dir);
	chk("a pipe for the number", pipe(tell), 0);
	fflush(stdout);
	editor = fork();
	if (editor == 0)
		be_an_editor_with_a_command(script, tell[1]);
	close(tell[1]);
	chk_true("the command runs", read(tell[0], &leader, sizeof leader) == (ssize_t)sizeof leader && leader > 0);
	close(tell[0]);
	chk_true("the hook runs", file_within(dir, "began", 1));
	chk_true("git holds its lock", file_within(dir, ".git/index.lock", 1));
	hook = pid_in(dir, "pid");
	chk("the editor is killed", kill(editor, SIGKILL), 0);
	reap_if_left(editor);
	chk_true("git took its lock away", file_within(dir, ".git/index.lock", 0));
	chk_true("the command ended", leader > 0 && ended_within(leader));
	chk_true("the hook ended", hook > 0 && ended_within(hook));
	chk_true("the hook did not go on", file_within(dir, "ended", 0));
	chk_true("nor did the command", file_within(dir, "after", 0));
	test_dir_remove_tree(dir);
}

/* A child that could not leave the editor's group gets no keeper: the keeper
 * signals the group it is in, which would be the user's shell job.  In a
 * process of its own, in a group of its own, which stands for that job; it
 * answers on a pipe, the reaper of the rows before it being installed. */
static void test_a_child_that_has_no_group_of_its_own_gets_no_keeper(void)
{
#ifdef __linux__
	static struct sock_filter filter[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_setsid, 1, 0),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_setpgid, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	static struct sock_fprog refuse = { sizeof filter / sizeof filter[0], filter };
	static Run r;
	int answer[2];
	struct pollfd heard;
	char verdict = 'n';
	pid_t editor;

	chk("a pipe for the answer", pipe(answer), 0);
	fflush(stdout);
	editor = fork();
	if (editor == 0) {
		fails = 0;
		chk("a group of its own", setpgid(0, 0), 0);
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
		    prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &refuse) != 0) {
			printf("SKIP: no system call filter here\n");
		} else {
			chk("start", start_ai(&r, "echo $$; read go"), 0);
			chk_true("it runs", read_pid(r.c.out_fd) > 0);
			chk("no keeper in the editor's group", keeper_in_group(getpgrp()), 0);
			release_leader(&r);
		}
		fflush(stdout);
		verdict = fails ? 'n' : 'y';
		_exit(write(answer[1], &verdict, 1) == 1 ? 0 : 1);
	}
	close(answer[1]);
	heard.fd = answer[0];
	heard.events = POLLIN;
	while (poll(&heard, 1, (int)SLACK_MS) < 0 && errno == EINTR)
		;
	chk_true("the editor in a group of its own answered",
	         read(answer[0], &verdict, 1) == 1 && verdict == 'y');
	close(answer[0]);
	until_gone(editor);
#endif
}

/** run_named_row - Run one row under a hang guard of its own, armed afresh: a
 * row that waits out the end ladder several times on a loaded machine is
 * given the whole time, never what the rows before it left over, and a row
 * that hangs is named. */
static void run_named_row(const char *name, void (*row)(void))
{
	char what[TEST_WATCHDOG_LINE_MAX / 2];

	snprintf(what, sizeof what, "test_child, %s: a child's end never came", name);
	test_watchdog_case(what, HANG_SECONDS);
	row();
}
#define run_row(row) run_named_row(#row, row)

/* The keeper is a helper program that only a build with the assistant has, as
   only an assistant command is given one. */
#ifdef WPE_AI
#define BUILD_HAS_A_KEEPER 1
#else
#define BUILD_HAS_A_KEEPER 0
#endif

/** run_keeper_named_row - Run a row that needs a kept group, or say by name
 * that this build has nothing that keeps one. */
static void run_keeper_named_row(const char *name, void (*row)(void))
{
	if (BUILD_HAS_A_KEEPER)
		run_named_row(name, row);
	else
		printf("SKIP: %s: no keeper in a build without the assistant\n", name);
}
#define run_keeper_row(row) run_keeper_named_row(#row, row)

/* A program named by a fifo is never opened to look for its interpreter: a
   plain open of a fifo with no writer waits for ever, and the editor looks at
   every program it says a sentence for.  The watchdog ends a row that waits. */
static void test_a_fifo_named_as_a_program_is_not_opened_to_look_for_its_interpreter(void)
{
	char dir[TEST_DIR_PATH_SIZE], path[TEST_DIR_PATH_SIZE], interp[PATH_MAX];
	FILE *fh;

	if (test_dir_make(dir, sizeof dir, "bad-interp") != 0)
		return;
	if (test_path_join(path, sizeof path, dir, "fifo") != 0)
		return;
	chk("the fifo is made", mkfifo(path, 0600), 0);
	chk("a fifo has no interpreter to look for",
	    wpe_child_bad_interpreter(path, interp, sizeof interp), 0);
	if (test_path_join(path, sizeof path, dir, "script") != 0)
		return;
	fh = fopen(path, "w");
	if (fh != NULL) {
		fputs("#!/nonexistent/interp\n", fh);
		fclose(fh);
	}
	chk("a script whose interpreter is absent is found",
	    wpe_child_bad_interpreter(path, interp, sizeof interp), 1);
	chk_true("and the interpreter is named", strcmp(interp, "/nonexistent/interp") == 0);
	test_dir_remove_tree(dir);
}

static void test_what_a_start_leaves_follows_its_policy(void)
{
	run_row(test_a_start_that_says_nothing_of_what_it_leaves_is_refused);
	run_row(test_what_a_helper_leaves_is_ended_at_its_leaders_end);
	run_row(test_a_job_an_assistant_command_left_is_kept_until_the_editor_ends);
	run_row(test_a_signal_that_ends_the_editor_kills_a_job_an_assistant_command_left);
	run_row(test_an_asked_end_ends_what_an_assistant_command_left);
	run_row(test_what_the_users_program_left_and_what_is_shared_are_spared);
	run_row(test_a_table_of_kept_jobs_is_not_dropped_to_make_room);
	run_row(test_a_child_given_up_on_has_its_group_killed_not_kept);
	run_row(test_a_group_it_may_not_signal_is_not_empty);
}

int main(int argc, char **argv)
{
	char resolved[PATH_MAX];

	if (argc > 1 && strcmp(argv[1], TTY_PROBE_ARG) == 0)
		return tty_probe_main();
	if (argc > 1 && strcmp(argv[1], WAIT_ALL_PROBE_ARG) == 0)
		return wait_all_probe_main();
	if (argc > 2 && strcmp(argv[1], EXEC_CHAIN_ARG) == 0)
		return exec_chain_main(argv[0], argv[2]);
#ifdef __linux__
	if (argc > 1 && strcmp(argv[1], SAME_NUMBER_ARG) == 0)
		return same_number_main();
#endif
	self_path = realpath(argv[0], resolved) ? strdup(resolved) : argv[0];
	if (BUILD_HAS_A_KEEPER)
		chk_true("the keeper's helper is built beside the test",
		         realpath(KEEPER_HELPER, keeper_path) != NULL);
	bound_the_descriptor_table();
	WpeChildWakeOpen();
	wpe_child_say_set(on_say);
	/* First, before anything installs a SIGCHLD handler: the reaper row
	   installs the owner's reaper (wpe_child_reap_install refuses where a
	   handler exists), and every row after it relies on that one. */
	run_row(test_a_reaper_for_the_loop_wakes_it_when_a_child_ends);
	/* Early: no other row's timers or children wake the loop for it yet. */
	run_keeper_row(test_the_editors_end_goes_when_a_left_job_has_ended);
	run_row(test_an_end_with_no_room_for_its_timer_kills_at_once);

	run_row(test_a_program_that_is_replacing_itself_is_ended_all_the_same);
	run_row(test_twenty_children_ending_at_once_each_report_their_status);
	run_row(test_a_child_that_ignores_sigterm_is_killed_after_the_grace);
	run_row(test_the_ladder_traces_its_signals_on_the_editors_clock);
	run_row(test_the_ladder_of_a_group_left_behind_traces_its_signals);
	run_row(test_end_returns_at_once_and_the_loop_keeps_running);
	run_row(test_a_child_that_ends_before_it_has_its_slot_reports_its_end);
	run_row(test_a_child_that_ends_at_once_reports_its_end);
	run_row(test_signal_after_the_end_reaches_nobody);
	run_row(test_signal_between_reap_and_report_reaches_nobody);
	run_row(test_release_leaves_no_callback_and_the_owner_still_follows_the_child);
	run_row(test_a_released_child_is_still_ended_by_the_editors_end);
	run_row(test_a_released_sandbox_child_leaves_no_descriptor_to_its_record);
	run_row(test_a_released_sandbox_child_nobody_follows_closes_its_descriptors);
	run_row(test_an_ended_detached_sandbox_child_moves_its_descriptors_to_the_follower);
	run_row(test_an_ended_detached_sandbox_child_nobody_follows_closes_its_descriptors);
	run_row(test_no_slot_fails_the_start_with_nothing_left_running);
	run_row(test_a_full_loop_fails_the_start_with_nothing_left_open);
	run_row(test_the_group_not_only_the_shell_is_ended);
	run_row(test_a_member_deaf_to_sigterm_is_killed_after_its_leader_ended);
	run_row(test_the_rest_of_a_group_whose_leader_ended_is_ended_after_the_grace);
	run_row(test_a_group_the_editor_did_not_start_is_never_signalled);
	run_row(test_a_group_left_running_keeps_its_record_until_a_look_finds_it_empty);
	run_row(test_a_group_of_ended_members_nobody_waits_for_is_gone);
	run_row(test_the_editors_end_reaches_an_ending_group_and_spares_a_left_one);
	run_row(test_an_ending_group_that_emptied_is_not_waited_for);
	run_row(test_an_end_reaped_and_not_yet_reported_is_still_owed);
	run_row(test_a_helpers_end_is_owed_between_the_reap_and_the_report);
	run_row(test_an_emptied_group_is_not_owed_between_the_reap_and_the_report);
	run_row(test_a_child_no_record_can_follow_is_killed_and_its_group_followed);
	run_row(test_a_reaped_leader_unfollowed_still_has_its_group_killed);
	run_row(test_the_editors_end_looks_before_it_kills);
	run_row(test_a_table_of_groups_that_may_not_be_dropped_refuses_the_start);
	run_row(test_a_full_table_drops_the_oldest_leftover_and_says_so);
	run_row(test_a_named_process_is_ended_alone_after_the_grace);
	run_row(test_a_third_end_gives_the_kernel_its_kill_grace);
	run_row(test_a_detached_child_is_ended_with_nobody_called_back);
	run_row(test_a_child_on_a_pty_has_it_as_its_terminal);
	run_row(test_signals_reach_only_the_leader_when_asked);
	run_row(test_a_side_pty_is_the_debuggers_and_no_other_childs);
	run_row(test_a_pty_child_without_a_session_is_refused_before_the_fork);
	run_row(test_a_child_whose_terminal_is_taken_says_so_on_it);
	run_row(test_a_fifo_named_as_a_program_is_not_opened_to_look_for_its_interpreter);
	run_row(test_the_terminal_refusal_is_said_with_say_failed_off);
	run_row(test_a_dead_tty_fd_is_refused_before_the_fork);
	run_row(test_a_tty_fd_that_is_no_terminal_is_refused_before_the_fork);
	run_row(test_a_run_menu_program_owns_its_terminal);
	run_row(test_a_name_of_another_terminal_is_never_opened_by_the_child);
	run_row(test_a_tty_fd_child_has_the_editors_pty);
	run_row(test_a_tty_fd_child_names_the_directory_on_its_terminal);
	run_row(test_the_sentence_names_the_folder_fitted_for_its_row);
	run_row(test_the_parent_keeps_no_slave_after_a_pty_start);
	run_row(test_a_tty_fd_is_left_open_for_its_caller);
	run_row(test_what_a_session_leader_wrote_last_is_measured);
	run_row(test_the_question_about_last_words_is_answered_by_the_system);
	run_row(test_a_program_that_may_run_without_says_so_and_runs);
	run_row(test_the_handlers_end_every_child_and_its_group);
	run_row(test_a_child_in_the_editors_group_is_signalled_alone);
	run_row(test_a_named_process_is_signalled_only_while_its_child_runs);
	run_row(test_a_number_that_does_not_name_the_marked_process_is_sent_nothing);
	run_row(test_the_handler_sends_nothing_without_what_holds_the_named_process);
	run_row(test_a_named_number_used_again_is_left_alone);
	run_row(test_a_wait_inside_an_end_report_gets_the_next_end);
	run_row(test_the_owner_says_when_its_own_kill_ended_the_child);
	run_row(test_capture_ends_a_command_at_its_deadline_with_a_status);
	run_row(test_capture_reads_an_output_larger_than_a_pipe_buffer);
	run_row(test_an_async_command_that_ended_before_it_was_read_leaves_nothing_watched);
	run_row(test_an_async_command_that_hangs_is_ended_at_its_limit);
	run_row(test_an_async_command_runs_in_the_folder_it_is_given);
	run_row(test_a_command_into_a_file_takes_its_names_as_arguments);
	run_row(test_a_slow_capture_is_named_with_its_deadline);
	run_row(test_a_short_command_the_user_cancels_is_ended_at_once);
	run_row(test_a_probe_is_not_ended_by_the_users_cancel);
	test_what_a_start_leaves_follows_its_policy();
	run_row(test_a_start_made_inside_a_start_takes_a_slot_of_its_own);
	run_row(test_a_child_the_owner_no_longer_follows_is_not_signalled);
	run_row(test_a_number_given_to_another_program_is_never_signalled);
	run_keeper_row(test_a_stopped_group_never_holds_the_editor);
	run_keeper_row(test_an_end_asked_reaches_a_stopped_group);
	run_row(test_a_record_dropped_lets_its_keeper_go_and_ends_nothing);
	run_keeper_row(test_a_silent_keeper_keeps_what_left_the_group);
	run_keeper_row(test_a_keeper_does_not_count_the_ended_nobody_waits_for);
	run_row(test_a_later_child_with_a_commands_number_does_not_end_its_job);
	run_row(test_a_group_in_the_editors_session_has_no_keeper);
	run_keeper_row(test_a_lost_keeper_signals_nothing);
	run_keeper_row(test_a_command_without_a_keeper_runs_and_the_next_has_one);
	run_row(test_a_command_of_the_users_has_no_keeper);
	run_row(test_the_keeper_is_no_child_of_the_command_and_holds_no_output);
	run_row(test_the_keeper_holds_nothing_of_the_editors);
	run_row(test_a_command_that_stops_its_group_can_be_ended);
	run_row(test_the_keepers_socket_is_in_no_other_program);
	run_keeper_row(test_a_commit_and_its_hook_end_with_a_killed_editor);
	run_row(test_a_child_that_has_no_group_of_its_own_gets_no_keeper);

	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("ok\n");
	return 0;
}
