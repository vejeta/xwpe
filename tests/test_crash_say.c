/* test_crash_say.c -- unit test for the writer of the crash file's lines
 * (we_crash_say.h).  No editor, no curses, no file: the write the writer
 * makes reaches a recorder of this test, so a row can make a write come
 * short, come back interrupted, fail, or take nothing.  Those are the four
 * things a system does to a write made in a signal handler, and the writer
 * answers for all four in the file a user reads after a crash: every line in
 * it is whole, or the writing stopped.
 *
 * The seam, and the order it needs: the system headers the writer uses are
 * included first, then `write` is defined as the recorder, then
 * we_crash_say.h, so the writer's calls reach the recorder and nothing here
 * redefines a declaration.  The recorder is this program's only write.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>

#include "linebuf.h"

/** The descriptor the writer is given: a number no row opens. */
#define CRASH_FD 7
/** A line of a crash file: what the handler writes first. */
#define CRASH_LINE "CRASH: signal 11\n"
/** Bytes a short write takes at most, so one line needs several calls. */
#define SHORT_WRITE_BYTES 3
/** The call that is interrupted, and the call that fails: the first and the
    second, so the retry and the end are both after something was tried. */
#define INTERRUPTED_CALL 1
#define FAILED_CALL 2
/** How many empty writes a row lets the writer see before the recorder fails
    one: a writer that ignores an empty write is red, never endless. */
#define ZERO_WRITE_CALL_BOUND 8
/** Room for what the recorder is given: more than a crash file's longest
    line, so a writer that repeats itself is named, not a broken recorder. */
#define RECORDER_ROOM 256

/* What the recorder was armed to answer, and what it saw. */
static struct {
	char bytes[RECORDER_ROOM];	/* every byte the writer handed over, in order */
	size_t len;
	int calls;
	int fd;			/* the descriptor of the last call */
	int short_bytes;	/* >0: a call takes at most this many bytes */
	int interrupt_call;	/* the call that answers EINTR, 0 for none */
	int fail_call;		/* the call that fails, 0 for none */
	int fail_errno;		/* what the failed call answers with */
	int zero_bound;		/* >0: every call takes nothing, and one past this
				   bound fails, so a writer that ignores an empty
				   write ends */
} rec;

static int fails;

static void chk_int(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static void chk_str(const char *what, const char *got, size_t got_len, const char *want)
{
	if (got_len != strlen(want) || memcmp(got, want, got_len) != 0) {
		printf("FAIL: %s: got %zu bytes, want %zu\n", what, got_len, strlen(want));
		fails++;
	}
}

/** recorder_reset - Forget every call: each row arms the recorder for itself. */
static void recorder_reset(void)
{
	memset(&rec, 0, sizeof rec);
	rec.fd = -1;
}

/** recorder_arm_short - Answer every call with at most @bytes of the line, so
    the writer has to go on with the rest of it. */
static void recorder_arm_short(int bytes)
{
	rec.short_bytes = bytes;
}

/** recorder_arm_interrupt - Answer call number @call with EINTR and no byte,
    as a signal that arrives inside the write does. */
static void recorder_arm_interrupt(int call)
{
	rec.interrupt_call = call;
}

/** recorder_arm_fail - Answer call number @call with @err and no byte. */
static void recorder_arm_fail(int call, int err)
{
	rec.fail_call = call;
	rec.fail_errno = err;
}

/** recorder_arm_zero - Answer every call with no byte taken, and fail one past
    @bound calls, so a writer that ignores an empty write is red instead of
    endless. */
static void recorder_arm_zero(int bound)
{
	rec.zero_bound = bound;
}

/**
 * crash_say_write - The recorder the writer's write reaches: it keeps every
 * byte it was given, in order, and answers as the row armed it.
 * Return: what a write returns, so the writer cannot tell it from the system.
 */
static ssize_t crash_say_write(int fd, const void *buf, size_t n)
{
	size_t take = n;

	rec.calls++;
	rec.fd = fd;
	if (rec.calls == rec.interrupt_call) {
		errno = EINTR;
		return -1;
	}
	if (rec.calls == rec.fail_call) {
		errno = rec.fail_errno;
		return -1;
	}
	if (rec.zero_bound > 0) {
		if (rec.calls > rec.zero_bound) {
			errno = EIO;
			return -1;
		}
		return 0;
	}
	if (rec.short_bytes > 0 && take > (size_t)rec.short_bytes)
		take = (size_t)rec.short_bytes;
	if (take > sizeof rec.bytes - rec.len) {
		errno = EFBIG;
		return -1;
	}
	memcpy(rec.bytes + rec.len, buf, take);
	rec.len += take;
	return (ssize_t)take;
}

#define write crash_say_write
#include "../we_crash_say.h"
#undef write

/* @scenario SC-platform-crash-line-01 */
static void test_a_write_cut_short_goes_on_with_the_rest(void)
{
	size_t len = strlen(CRASH_LINE);
	long calls = (long)((len + SHORT_WRITE_BYTES - 1) / SHORT_WRITE_BYTES);

	recorder_reset();
	recorder_arm_short(SHORT_WRITE_BYTES);
	chk_int("a line a write took short is written whole",
	        wpe_crash_say(CRASH_FD, CRASH_LINE), 0);
	chk_str("the bytes are the line, in order", rec.bytes, rec.len, CRASH_LINE);
	chk_int("the writer went on with the rest of the line", rec.calls, calls);
	chk_int("the writer wrote to the crash file's descriptor", rec.fd, CRASH_FD);
}

/* @scenario SC-platform-crash-line-02 */
static void test_an_interrupted_write_is_tried_again(void)
{
	recorder_reset();
	recorder_arm_interrupt(INTERRUPTED_CALL);
	chk_int("an interrupted write is tried again",
	        wpe_crash_say(CRASH_FD, CRASH_LINE), 0);
	chk_str("the line is whole after the retry", rec.bytes, rec.len, CRASH_LINE);
	chk_int("the interrupt cost one call and the retry wrote the line",
	        rec.calls, INTERRUPTED_CALL + 1);
}

/* @scenario SC-platform-crash-line-03 */
static void test_a_write_that_fails_ends_the_line(void)
{
	recorder_reset();
	recorder_arm_short(SHORT_WRITE_BYTES);
	recorder_arm_fail(FAILED_CALL, EIO);
	chk_int("a write that fails ends the line",
	        wpe_crash_say(CRASH_FD, CRASH_LINE), -1);
	chk_int("no write was tried after the failure", rec.calls, FAILED_CALL);
	chk_int("only what the first write took is in the file", rec.len,
	        SHORT_WRITE_BYTES);
}

/* @scenario SC-platform-crash-line-04 */
static void test_a_write_of_zero_bytes_ends_the_line(void)
{
	recorder_reset();
	recorder_arm_zero(ZERO_WRITE_CALL_BOUND);
	chk_int("a write that takes nothing ends the line",
	        wpe_crash_say(CRASH_FD, CRASH_LINE), -1);
	chk_int("the writer stopped at the first empty write", rec.calls, 1);
	chk_int("nothing was written", rec.len, 0);
}

/* @scenario SC-platform-crash-line-05 */
static void test_a_line_is_built_without_printf_and_never_overflows(void)
{
	char line[16];
	size_t at;

	at = wpe_crash_add(line, sizeof line, 0, "sig ");
	at = wpe_crash_add_number(line, sizeof line, at, 0);
	at = wpe_crash_add(line, sizeof line, at, " ");
	at = wpe_crash_add_number(line, sizeof line, at, 1906);
	chk_str("words and numbers", line, at, "sig 0 1906");
	at = wpe_crash_add(line, sizeof line, at, " and more than fits");
	chk_str("cut at the room, ended", line, strlen(line), "sig 0 1906 and ");
	chk_int("the length is what is there", (long)at, (long)sizeof line - 1);
}

int main(void)
{
	test_a_line_is_built_without_printf_and_never_overflows();
	test_a_write_cut_short_goes_on_with_the_rest();
	test_an_interrupted_write_is_tried_again();
	test_a_write_that_fails_ends_the_line();
	test_a_write_of_zero_bytes_ends_the_line();
	if (fails)
		printf("%d FAILED\n", fails);
	else
		printf("all passed\n");
	return fails ? 1 : 0;
}
