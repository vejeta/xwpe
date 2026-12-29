/* test_debpath.c -- unit test for the file names a debugger is started on.
 * Links we_debpath.c only; no editor, no curses -- always runs (no skip).
 *
 * A debugger started on a cut file name ends at once and the user is told
 * nothing useful, so a path that does not fit the start buffer is refused
 * whole and the editor says the path is too long.  No file system lets a
 * path that long be opened in the editor, so the refusal is checked here, at
 * the exact edge of the buffer, together with the bytes past it, which must
 * stay untouched.
 *
 * The same holds for the terminal's device name the debugger's helper script
 * sends: the editor reads it into an array of its own, and no terminal the
 * kernel names is long enough to fill it, so the rows at the end drive a pipe
 * with a name of exactly the array's size and one byte over.
 */
#include <errno.h>
#include <limits.h>
#include "linebuf.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../we_debpath.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* Bytes after the destination that must never be written. */
#define GUARD     16
#define GUARD_BYTE 'G'

static int fails;

static void chk(const char *what, int got, int want)
{
	if (got != want) {
		printf("FAIL: %s: got %d want %d\n", what, got, want);
		fails++;
	}
}

/* A destination of n bytes followed by a guard that must stay intact. */
static char area[PATH_MAX * 2 + GUARD];

static char *dest(size_t n)
{
	memset(area, 'x', sizeof area);
	memset(area + n, GUARD_BYTE, GUARD);
	return area;
}

static int guard_intact(size_t n)
{
	size_t k;

	for (k = 0; k < GUARD; k++)
		if (area[n + k] != GUARD_BYTE)
			return 0;
	return 1;
}

/* A path of exactly len bytes: '/' every 100 bytes, so no component comes
   near NAME_MAX, as on a real file system. */
static const char *path_of(size_t len)
{
	static char p[PATH_MAX * 2];
	size_t k;

	for (k = 0; k < len; k++)
		p[k] = (k % 100 == 0) ? '/' : 'd';
	p[len] = '\0';
	return p;
}

static void test_copy_that_fits_is_whole(void)
{
	const char *src = path_of(PATH_MAX - 1);
	char *out = dest(PATH_MAX);

	chk("a path of PATH_MAX-1 bytes fits", e_d_copy_arg(out, PATH_MAX, src), 0);
	chk("it is copied whole", strcmp(out, src), 0);
	chk("nothing past the buffer", guard_intact(PATH_MAX), 1);
}

static void test_copy_one_byte_too_long_is_refused(void)
{
	const char *src = path_of(PATH_MAX);
	char *out = dest(PATH_MAX);

	chk("a path of PATH_MAX bytes is refused",
	    e_d_copy_arg(out, PATH_MAX, src), -1);
	chk("the refused copy leaves an empty name", out[0], '\0');
	chk("nothing past the buffer", guard_intact(PATH_MAX), 1);
}

static void test_copy_into_a_small_buffer(void)
{
	char *out = dest(4);

	chk("three bytes fit in four", e_d_copy_arg(out, 4, "a.c"), 0);
	chk("copied", strcmp(out, "a.c"), 0);
	out = dest(4);
	chk("four bytes do not", e_d_copy_arg(out, 4, "ab.c"), -1);
	chk("refused leaves empty", out[0], '\0');
	chk("nothing past the small buffer", guard_intact(4), 1);
}

static void test_full_path_that_fits_is_whole(void)
{
	/* dir + '/' + name is exactly PATH_MAX - 1 bytes */
	const char *name = "p.py";
	size_t dlen = PATH_MAX - 1 - 1 - strlen(name);
	char dir[PATH_MAX];
	char want[PATH_MAX];
	char *out;

	memcpy(dir, path_of(dlen), dlen + 1);
	snprintf(want, sizeof want, "%s/%s", dir, name);
	out = dest(PATH_MAX);
	chk("dir/name of PATH_MAX-1 bytes fits",
	    e_d_debuggee_path(out, PATH_MAX, dir, name), 0);
	chk("it is built whole", strcmp(out, want), 0);
	chk("nothing past the buffer", guard_intact(PATH_MAX), 1);
}

static void test_full_path_one_byte_too_long_is_refused(void)
{
	const char *name = "p.py";
	size_t dlen = PATH_MAX - 1 - strlen(name);   /* one byte more */
	char dir[PATH_MAX];
	char *out;

	memcpy(dir, path_of(dlen), dlen + 1);
	out = dest(PATH_MAX);
	chk("dir/name of PATH_MAX bytes is refused",
	    e_d_debuggee_path(out, PATH_MAX, dir, name), -1);
	chk("the refused path is empty, not a cut one", out[0], '\0');
	chk("nothing past the buffer", guard_intact(PATH_MAX), 1);
}

static void test_a_directory_that_fits_alone_is_not_enough(void)
{
	/* The directory fits; only the name added to it does not. */
	char *out = dest(8);

	chk("dir fits, dir/name does not",
	    e_d_debuggee_path(out, 8, "/a/b", "long.py"), -1);
	chk("refused leaves empty", out[0], '\0');
	chk("nothing past the buffer", guard_intact(8), 1);
}

/* --- the terminal's device name the helper script sends --- */

/* The size of the editor's terminal-name array (we_debug.c: e_d_tty), and the
   byte that array holds before a row, so a write past the name's terminator
   shows in the plain build too.  The array below is exactly that size, so a
   byte read or written past its end is the sanitizer's to report. */
#define TTY_SIZE 80
#define TTY_FILL 'x'

static char tty[TTY_SIZE];

/**
 * name_len - How many bytes @s holds before its terminator, at most @n.
 * A name the reader left unterminated is counted, never followed into the
 * memory behind the array.
 */
static size_t name_len(const char *s, size_t n)
{
	size_t k = 0;

	while (k < n && s[k] != '\0')
		k++;
	return k;
}

/**
 * tty_of - A terminal's device name of exactly @len bytes, as the helper
 * script's `tty` or `echo` writes one.
 */
static const char *tty_of(size_t len)
{
	static const char prefix[] = "/dev/pts/";
	static char name[TTY_SIZE * 2];
	size_t k;

	memcpy(name, prefix, sizeof prefix - 1);
	for (k = sizeof prefix - 1; k < len; k++)
		name[k] = '0' + (char)(k % 10);
	name[len] = '\0';
	return name;
}

/**
 * tty_row - Send a name of @len bytes down a pipe and read it as the editor
 * does; @line_break says whether the script's line break follows it, and
 * @want_rc is the answer the reader must give.
 *
 * The user gets one of two answers and never a third: the name the script
 * sent, or a refusal.  A name cut short, left unterminated, or written past
 * the array would open some other file, or read memory the array does not
 * own.
 */
static void tty_row(size_t len, int line_break, int want_rc)
{
	char bytes[TTY_SIZE * 2];
	int fds[2];
	size_t sent, got_len, k;
	int got;

	memcpy(bytes, tty_of(len), len);
	sent = len;
	if (line_break)
		bytes[sent++] = '\n';
	if (pipe(fds) != 0) {
		printf("FAIL: pipe: %s\n", strerror(errno));
		fails++;
		return;
	}
	if (write(fds[1], bytes, sent) != (ssize_t)sent) {
		printf("FAIL: the pipe did not take the name\n");
		fails++;
	}
	close(fds[1]);
	bytes[len] = '\0';                 /* the name the reader must give back */
	memset(tty, TTY_FILL, sizeof tty);
	got = e_d_read_tty_name(fds[0], tty, sizeof tty);
	close(fds[0]);
	chk("the reader's answer", got, want_rc);
	got_len = name_len(tty, sizeof tty);
	chk("the name is terminated inside the array", got_len < sizeof tty, 1);
	if (got_len == sizeof tty)
		return;                      /* every check below would read past it */
	if (want_rc != 0) {
		/* A refused read has streamed the name into the array before it knew
		   the name did not fit; what it owes the editor is an empty name. */
		chk("the refused name is empty", (int)got_len, 0);
		return;
	}
	chk("the name it holds", strcmp(tty, bytes), 0);
	for (k = got_len + 1; k < sizeof tty; k++)
		if (tty[k] != TTY_FILL) {
			printf("FAIL: a byte past the name's terminator was written\n");
			fails++;
			break;
		}
}

static void test_an_ordinary_terminal_name_is_whole(void)
{
	tty_row(10, 1, 0);                 /* "/dev/pts/9" and the script's break */
	tty_row(10, 0, 0);
}

static void test_a_terminal_name_that_fits_is_whole(void)
{
	/* TTY_SIZE - 1 bytes is the longest name the array holds together with
	   its terminator, with the script's line break and without one. */
	tty_row(TTY_SIZE - 1, 1, 0);
	tty_row(TTY_SIZE - 1, 0, 0);
}

static void test_a_terminal_name_that_does_not_fit_is_refused(void)
{
	/* TTY_SIZE bytes and one more: no room for the terminator, so the name
	   is refused whole instead of cut into the name of some other file. */
	tty_row(TTY_SIZE, 1, -1);
	tty_row(TTY_SIZE, 0, -1);
	tty_row(TTY_SIZE + 1, 1, -1);
	tty_row(TTY_SIZE + 1, 0, -1);
}

/* --- the terminal's name while signals arrive, and a script that stops --- */

/* How often the timer interrupts the reader (ms), and how many ticks the
   writer waits for between the halves of the name: the reader is certain to
   have been interrupted in the middle, whatever the machine's speed. */
#define TICK_MS          5
#define TICKS_BETWEEN    3
#define MS_PER_S         1000L
/* Slack for a loaded machine, on top of the deadline the reader owes. */
#define DEADLINE_SLACK_MS 5000L

static int tick_fds[2];

/**
 * tick_handler - A signal handler without SA_RESTART that tells the writer
 * the reader was interrupted: one byte down the tick pipe.
 */
static void tick_handler(int sig)
{
	int saved = errno;
	char one = 1;
	ssize_t sent;

	(void)sig;
	sent = write(tick_fds[1], &one, 1);
	(void)sent;
	errno = saved;
}

static pid_t ticker;

/**
 * ticker_child - The signal source: a child that sends SIGUSR1 to @parent
 * every TICK_MS until the parent is gone or it is ended.
 */
static void ticker_child(pid_t parent)
{
	struct pollfd none;

	none.fd = -1;
	none.events = 0;
	for (;;) {
		poll(&none, 1, TICK_MS);
		if (kill(parent, SIGUSR1) != 0)
			_exit(0);
	}
}

/**
 * tick_start - Install the handler (no SA_RESTART) and start the child that
 * interrupts this process every TICK_MS.  A child, not a timer of this
 * process, so the test sets no alarm of its own.
 * Return: 0 on success.
 */
static int tick_start(void)
{
	struct sigaction sa;
	pid_t parent = getpid();

	memset(&sa, 0, sizeof sa);
	sa.sa_handler = tick_handler;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGUSR1, &sa, NULL) != 0)
		return (-1);
	ticker = fork();
	if (ticker == 0)
		ticker_child(parent);
	if (ticker < 0)
		return (-1);
	return (0);
}

/** tick_stop - End the source by its exact pid and ignore what is late. */
static void tick_stop(void)
{
	kill(ticker, SIGKILL);
	waitpid(ticker, NULL, 0);
	signal(SIGUSR1, SIG_IGN);
}

/**
 * writer_child - The script: send @first, wait until the reader has been
 * interrupted TICKS_BETWEEN times, send @second and close.
 */
static void writer_child(int data_wr, int tick_rd, const char *first,
                         size_t n1, const char *second, size_t n2)
{
	char one;
	int k;

	if (write(data_wr, first, n1) != (ssize_t)n1)
		_exit(1);
	for (k = 0; k < TICKS_BETWEEN; k++)
		if (read(tick_rd, &one, 1) != 1)
			_exit(1);
	if (write(data_wr, second, n2) != (ssize_t)n2)
		_exit(1);
	_exit(0);
}

/**
 * signal_row - Read a name sent in two halves while a timer interrupts the
 * reader without restarting it.  The user gets the whole name or a refusal,
 * never the first half taken for the name.
 */
static void signal_row(const char *first, size_t n1, const char *second,
                       size_t n2, int want_rc, const char *want_name)
{
	int data[2];
	pid_t pid;
	int got;

	if (pipe(data) != 0 || pipe(tick_fds) != 0) {
		printf("FAIL: pipe: %s\n", strerror(errno));
		fails++;
		return;
	}
	pid = fork();
	if (pid == 0) {
		close(data[0]);
		close(tick_fds[1]);
		writer_child(data[1], tick_fds[0], first, n1, second, n2);
	}
	close(data[1]);
	close(tick_fds[0]);
	memset(tty, TTY_FILL, sizeof tty);
	if (tick_start() != 0) {
		printf("FAIL: the timer did not start\n");
		fails++;
	}
	got = e_d_read_tty_name(data[0], tty, sizeof tty);
	tick_stop();
	chk("the reader's answer with signals", got, want_rc);
	chk("the name with signals", strcmp(tty, want_name), 0);
	close(data[0]);
	close(tick_fds[1]);
	waitpid(pid, NULL, 0);
}

/* @scenario SC-debug-139 */
static void test_a_signal_during_the_read_gets_the_whole_name(void)
{
	signal_row("/dev/pts/", 9, "12\n", 3, 0, "/dev/pts/12");
}

static void test_a_signal_at_the_probe_still_refuses_a_name_that_does_not_fit(void)
{
	char whole[TTY_SIZE + 2];

	memcpy(whole, tty_of(TTY_SIZE), TTY_SIZE);
	whole[TTY_SIZE] = '\n';
	signal_row(whole, TTY_SIZE - 1, whole + TTY_SIZE - 1, 2, -1, "");
}

/** now_ms - Milliseconds on the monotonic clock. */
static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * MS_PER_S + ts.tv_nsec / (1000000L);
}

/**
 * silent_reader - In a child: read the name from a pipe whose writer holds
 * it open and sends nothing.  Exits 0 when the reader refused, empty.
 */
static void silent_reader(int fd)
{
	char name[TTY_SIZE];
	int got;

	memset(name, TTY_FILL, sizeof name);
	got = e_d_read_tty_name(fd, name, sizeof name);
	if (got == -1 && name[0] == '\0')
		_exit(0);
	_exit(1);
}

/**
 * test_a_script_that_stops_writing_ends_at_the_deadline - The editor gives up
 * on a script that holds the pipe and writes nothing once the wait the
 * reader owes has passed, and says so with a refusal; it does not stay
 * frozen.  The reader runs in a child so a reader that never returns is
 * ended by this test, by its exact pid, and reported.
 */
static void test_a_script_that_stops_writing_ends_at_the_deadline(void)
{
	int data[2];
	pid_t pid;
	long start, elapsed;
	int status = 0, done = 0;

	if (pipe(data) != 0) {
		printf("FAIL: pipe: %s\n", strerror(errno));
		fails++;
		return;
	}
	start = now_ms();
	pid = fork();
	if (pid == 0)
		silent_reader(data[0]);
	do {
		if (waitpid(pid, &status, WNOHANG) == pid)
			done = 1;
		else {
			struct pollfd none;

			none.fd = -1;
			none.events = 0;
			poll(&none, 1, TICK_MS);
		}
		elapsed = now_ms() - start;
	} while (!done && elapsed < E_D_TTY_NAME_WAIT_MS + DEADLINE_SLACK_MS);
	if (!done) {
		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
		printf("FAIL: a silent script held the reader past its deadline\n");
		fails++;
	} else {
		chk("the silent script is refused, name empty",
		    WIFEXITED(status) && WEXITSTATUS(status) == 0, 1);
		chk("it did not give up early",
		    elapsed >= E_D_TTY_NAME_WAIT_MS - TICK_MS * 2, 1);
	}
	close(data[0]);
	close(data[1]);
}

/* ---- a place in a command to a debugger ---- */

#define PLACE_ROOM 256
#define PLACE_WHY  256
#define NO_PLACE   NULL

static void place_row(E_D_SYNTAX syntax, const char *file, int line,
                      const char *want)
{
	char out[PLACE_ROOM];
	char why[PLACE_WHY];
	int rc = e_d_cmd_place(syntax, file, line, out, sizeof out, why,
	                       sizeof why);

	if (want == NO_PLACE) {
		if (rc != 0 || out[0] != '\0' || why[0] == '\0' ||
		    strstr(why, file) == NULL) {
			printf("FAIL: syntax %d %s should be refused with a sentence "
			       "naming it; rc %d out '%s' why '%s'\n",
			       (int)syntax, file, rc, out, why);
			fails++;
		}
		return;
	}
	if (rc != 1 || strcmp(out, want) != 0) {
		printf("FAIL: syntax %d %s: got rc %d '%s' want '%s'\n",
		       (int)syntax, file, rc, out, want);
		fails++;
	}
}

static void test_gdb_plain_quoted_and_bare_names(void)
{
	place_row(E_D_SYNTAX_GDB, "p.c", 6, "p.c:6");
	place_row(E_D_SYNTAX_GDB, "a b.c", 6, "\"a b.c\":6");
	place_row(E_D_SYNTAX_GDB, "a,b.c", 6, "\"a,b.c\":6");
	place_row(E_D_SYNTAX_GDB, "a:b.c", 6, "\"a:b.c\":6");
	place_row(E_D_SYNTAX_GDB, "a if b.c", 6, "\"a if b.c\":6");
	place_row(E_D_SYNTAX_GDB, "-x.c", 6, "\"-x.c\":6");
	place_row(E_D_SYNTAX_GDB, "q\"x.c", 6, "q\"x.c:6");
	place_row(E_D_SYNTAX_GDB, "q'x.c", 6, "q'x.c:6");
	place_row(E_D_SYNTAX_GDB, "a,\"b.c", 6, NO_PLACE);
	place_row(E_D_SYNTAX_GDB, "a b.c ", 6, NO_PLACE);
	place_row(E_D_SYNTAX_GDB, "a\nb.c", 6, NO_PLACE);
	place_row(E_D_SYNTAX_GDB, "a\rb.c", 6, NO_PLACE);
	place_row(E_D_SYNTAX_GDB, "", 6, NO_PLACE);
}

static void test_gdb_mi_places_sit_inside_an_mi_string(void)
{
	place_row(E_D_SYNTAX_GDB_MI, "p.c", 6, "p.c:6");
	place_row(E_D_SYNTAX_GDB_MI, "a,b.c", 6, "\\\"a,b.c\\\":6");
	place_row(E_D_SYNTAX_GDB_MI, "q\"x.c", 6, "q\\\"x.c:6");
	place_row(E_D_SYNTAX_GDB_MI, "a,\"b.c", 6, NO_PLACE);
}

static void test_pdb_never_quotes_and_refuses_a_comma_and_double_semicolon(void)
{
	place_row(E_D_SYNTAX_PDB, "/x/a b/p.py", 3, "/x/a b/p.py:3");
	place_row(E_D_SYNTAX_PDB, "/x/a:b/p.py", 3, "/x/a:b/p.py:3");
	place_row(E_D_SYNTAX_PDB, "/x/a\"b/p.py", 3, "/x/a\"b/p.py:3");
	place_row(E_D_SYNTAX_PDB, "/x/a;b/p.py", 3, "/x/a;b/p.py:3");
	place_row(E_D_SYNTAX_PDB, "/x/a,b/p.py", 3, NO_PLACE);
	place_row(E_D_SYNTAX_PDB, "/x/c;;d/p.py", 3, NO_PLACE);
	place_row(E_D_SYNTAX_PDB, " /x/p.py", 3, NO_PLACE);
	place_row(E_D_SYNTAX_PDB, "/x/p.py ", 3, NO_PLACE);
}

static void test_the_legacy_debuggers_and_jdb(void)
{
	place_row(E_D_SYNTAX_DBX, "a b.c", 3, "\"a b.c\":3");
	place_row(E_D_SYNTAX_DBX, "a\"b.c", 3, NO_PLACE);
	place_row(E_D_SYNTAX_DBX, "a;b.c", 3, NO_PLACE);
	place_row(E_D_SYNTAX_JDB, "pkg.Main", 3, "pkg.Main:3");
	place_row(E_D_SYNTAX_JDB, "a\303\261b.\303\221", 3, "a\303\261b.\303\221:3");
	place_row(E_D_SYNTAX_JDB, "a b", 3, NO_PLACE);
	place_row(E_D_SYNTAX_XDB, "p.c", 3, "p.c:3");
	place_row(E_D_SYNTAX_XDB, "a b.c", 3, NO_PLACE);
	place_row(E_D_SYNTAX_SDB, "p.c", E_D_PLACE_NO_LINE, "p.c");
	place_row(E_D_SYNTAX_SDB, "a b.c", E_D_PLACE_NO_LINE, NO_PLACE);
}

static void test_a_place_that_does_not_fit_is_refused_whole(void)
{
	char out[8];
	char why[PLACE_WHY];

	/* "p.c:6" is five bytes and its terminator. */
	chk("fits exactly", e_d_cmd_place(E_D_SYNTAX_GDB, "p.c", 6, out, 6, why,
	                                  sizeof why), 1);
	chk("one byte short", e_d_cmd_place(E_D_SYNTAX_GDB, "p.c", 6, out, 5, why,
	                                    sizeof why), 0);
	chk("short leaves it empty", out[0], '\0');
	chk("short says why", why[0] != '\0', 1);
}

int main(void)
{
	test_gdb_plain_quoted_and_bare_names();
	test_gdb_mi_places_sit_inside_an_mi_string();
	test_pdb_never_quotes_and_refuses_a_comma_and_double_semicolon();
	test_the_legacy_debuggers_and_jdb();
	test_a_place_that_does_not_fit_is_refused_whole();
	test_copy_that_fits_is_whole();
	test_copy_one_byte_too_long_is_refused();
	test_copy_into_a_small_buffer();
	test_full_path_that_fits_is_whole();
	test_full_path_one_byte_too_long_is_refused();
	test_a_directory_that_fits_alone_is_not_enough();
	test_an_ordinary_terminal_name_is_whole();
	test_a_terminal_name_that_fits_is_whole();
	test_a_terminal_name_that_does_not_fit_is_refused();
	test_a_signal_during_the_read_gets_the_whole_name();
	test_a_signal_at_the_probe_still_refuses_a_name_that_does_not_fit();
	test_a_script_that_stops_writing_ends_at_the_deadline();

	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("test_debpath: all checks passed\n");
	return 0;
}
