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
#include <stdio.h>
#include <string.h>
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

	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("test_debpath: all checks passed\n");
	return 0;
}
