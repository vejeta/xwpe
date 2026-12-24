/* test_ai_contain_face.c -- the command line of xwpe-contain (we_contain_face.c).
 *
 * The line is read strictly: what a lane asks for is exactly what it typed, and
 * a word that cannot be understood stops the run before anything starts.  Each
 * case here is a command line and the sentence or the fields it must give;
 * nothing looks at the file system and nothing is started.
 *
 * The last two cases are about a stop signal that lands between the face's look
 * at its stop flag and the sleep that follows, the one moment a signal used to
 * be lost.  They need that moment on demand, so this file includes the face's
 * source and puts a hook in front of the two sleeps (poll, and the loop's
 * wait): the hook raises SIGTERM after the look at the flag and before the
 * sleep.  The first sleep is the wait for room in a full output pipe, the
 * second is the wait for the command's end; each must end at once.
 *
 * @scenario SC-ai-contain-face-parse
 * @scenario SC-ai-contain-face-strict
 * @scenario SC-ai-contain-face-env
 * @scenario SC-ai-contain-face-stop-before-sleep
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../edit.h"
#include "../we_write.h"
#include "../we_child.h"
#include "../we_contain.h"
#include "../we_contain_face.h"
#include "../we_fdloop.h"
#include "test_watchdog.h"
#include "testdir.h"

/* What the hooks do on their next call: raise one SIGTERM, once. */
static int raise_before_output_wait;
static int raise_before_loop_sleep;
static wpe_wait_pred loop_pred;

/** hooked_poll - poll(), after a stop signal that lands just before the wait for room on the output. */
static int hooked_poll(struct pollfd *fds, nfds_t n, int timeout)
{
	if (raise_before_output_wait && n >= 1 && fds[0].fd == STDOUT_FILENO && (fds[0].events & POLLOUT)) {
		raise_before_output_wait = 0;
		raise(SIGTERM);
	}
	return poll(fds, n, timeout);
}

/** raising_pred - The face's condition, then one SIGTERM when it does not hold yet: the loop sleeps next. */
static int raising_pred(void)
{
	int held = loop_pred();

	if (!held && raise_before_loop_sleep) {
		raise_before_loop_sleep = 0;
		raise(SIGTERM);
	}
	return held;
}

/** hooked_wait_for - wpe_fd_wait_for() whose condition raises the stop signal after it was looked at. */
static int hooked_wait_for(wpe_wait_pred pred, long deadline_ms, const char *what)
{
	loop_pred = pred;
	return wpe_fd_wait_for(raising_pred, deadline_ms, what);
}

#define poll hooked_poll
#define wpe_fd_wait_for hooked_wait_for
#include "../we_contain_face.c"
#undef poll
#undef wpe_fd_wait_for

#define LINE_MAX_WORDS 40
#define SENTENCE_MAX   512
#define HANG_SECONDS   test_scaled_seconds(30)

static int failures;

static void fail(const char *name, const char *why)
{
	printf("FAIL %s: %s\n", name, why);
	failures++;
}

/** parse_words - Parse a command line given as a NULL-terminated list of words (argv[0] is added). */
static int parse_words(WpeContainLane *lane, const char *const *words, int *first, char *err, size_t n)
{
	char *argv[LINE_MAX_WORDS];
	int argc = 0, i;

	argv[argc++] = "xwpe-contain";
	for (i = 0; words[i] && argc < LINE_MAX_WORDS - 1; i++)
		argv[argc++] = (char *)words[i];
	argv[argc] = NULL;
	return wpe_face_parse(lane, argc, argv, first, err, n);
}

/** expect_bad - A line that must be refused, with a sentence that names @fragment. */
static void expect_bad(const char *name, const char *const *words, const char *fragment)
{
	WpeContainLane lane;
	char err[SENTENCE_MAX];
	int first = 0;
	int rc = parse_words(&lane, words, &first, err, sizeof err);

	if (rc != WPE_FACE_BAD)
		fail(name, "the line was accepted");
	else if (!strstr(err, fragment))
		fail(name, "the sentence does not name the cause");
	wpe_contain_lane_free(&lane);
}

static void test_a_whole_line_is_read_into_its_fields(void)
{
	const char *words[] = { "--workspace", "/w", "--shape", "cli", "--rw", "/a", "--rw", "/b", "--ro", "/r",
	                        "--mask", "/m", "--discard", "/d", "--swap", "/s:/t", "--net", "open",
	                        "--forward", "8080", "--env", "A=1", "--env", "B=two words", "--report",
	                        "--", "prog", "arg one", "--rw", NULL };
	WpeContainLane lane;
	char err[SENTENCE_MAX];
	int first = 0;
	int rc = parse_words(&lane, words, &first, err, sizeof err);

	if (rc != WPE_FACE_PARSED) {
		fail("whole line", err);
		wpe_contain_lane_free(&lane);
		return;
	}
	if (strcmp(lane.workspace, "/w") != 0 || lane.shape != WPE_CONTAIN_SHAPE_CLI)
		fail("whole line", "workspace or shape");
	if (lane.rw.n != 2 || lane.ro.n != 1 || lane.mask.n != 1 || lane.discard.n != 1 || lane.swap.n != 1)
		fail("whole line", "the places");
	if (lane.net != WPE_CONTAIN_LANE_NET_OPEN || lane.forward_port != 8080 || !lane.report)
		fail("whole line", "net, forward or report");
	if (lane.env.n != 2 || strcmp(lane.env.v[1], "B=two words") != 0)
		fail("whole line", "the variables");
	if (first != 27 || strcmp(words[first - 1], "prog") != 0)
		fail("whole line", "the command starts after the first --, and its own options stay its own");
	wpe_contain_lane_free(&lane);
}

static void test_the_defaults_are_the_tool_shape_with_no_network(void)
{
	const char *words[] = { "--workspace", "/w", "--", "true", NULL };
	WpeContainLane lane;
	char err[SENTENCE_MAX];
	int first = 0;

	if (parse_words(&lane, words, &first, err, sizeof err) != WPE_FACE_PARSED)
		fail("defaults", err);
	else if (lane.shape != WPE_CONTAIN_SHAPE_TOOL || lane.net != WPE_CONTAIN_LANE_NET_OFF ||
	         lane.report || lane.forward_port != 0 || lane.rw.n != 0)
		fail("defaults", "a line with only a workspace asks for more than the tool shape with no network");
	wpe_contain_lane_free(&lane);
}

static void test_a_line_that_cannot_be_understood_is_refused(void)
{
	const char *no_end[] = { "--workspace", "/w", "true", NULL };
	const char *no_cmd[] = { "--workspace", "/w", "--", NULL };
	const char *empty_cmd[] = { "--workspace", "/w", "--", "", NULL };
	const char *no_ws[] = { "--", "true", NULL };
	const char *ws_twice[] = { "--workspace", "/w", "--workspace", "/x", "--", "true", NULL };
	const char *ws_rel[] = { "--workspace", "w", "--", "true", NULL };
	const char *unknown[] = { "--workspace", "/w", "--bogus", "1", "--", "true", NULL };
	const char *no_value[] = { "--workspace", "/w", "--rw", NULL };
	const char *value_is_end[] = { "--workspace", "/w", "--rw", "--", "true", NULL };
	const char *rw_rel[] = { "--workspace", "/w", "--rw", "rel/dir", "--", "true", NULL };
	const char *mask_rel[] = { "--workspace", "/w", "--mask", "x", "--", "true", NULL };
	const char *shape_bad[] = { "--workspace", "/w", "--shape", "full", "--", "true", NULL };
	const char *shape_twice[] = { "--workspace", "/w", "--shape", "cli", "--shape", "tool", "--", "true", NULL };
	const char *net_bad[] = { "--workspace", "/w", "--net", "on", "--", "true", NULL };
	const char *net_twice[] = { "--workspace", "/w", "--net", "off", "--net", "open", "--", "true", NULL };
	const char *swap_one[] = { "--workspace", "/w", "--swap", "/a", "--", "true", NULL };
	const char *swap_three[] = { "--workspace", "/w", "--swap", "/a:/b:/c", "--", "true", NULL };
	const char *swap_rel[] = { "--workspace", "/w", "--swap", "/a:b", "--", "true", NULL };
	const char *stray[] = { "--workspace", "/w", "stray", "--", "true", NULL };

	expect_bad("no -- before the command", no_end, "true");
	expect_bad("no command", no_cmd, "command");
	expect_bad("empty command", empty_cmd, "command");
	expect_bad("no workspace", no_ws, "--workspace");
	expect_bad("workspace twice", ws_twice, "twice");
	expect_bad("relative workspace", ws_rel, "absolute");
	expect_bad("unknown option", unknown, "--bogus");
	expect_bad("missing value", no_value, "value");
	expect_bad("-- is not a value", value_is_end, "value");
	expect_bad("relative --rw", rw_rel, "absolute");
	expect_bad("relative --mask", mask_rel, "absolute");
	expect_bad("bad shape", shape_bad, "tool or cli");
	expect_bad("shape twice", shape_twice, "twice");
	expect_bad("bad net", net_bad, "off, endpoint or open");
	expect_bad("net twice", net_twice, "twice");
	expect_bad("swap without a target", swap_one, "SRC:DST");
	expect_bad("swap with three parts", swap_three, "SRC:DST");
	expect_bad("swap with a relative target", swap_rel, "SRC:DST");
	expect_bad("a stray word", stray, "stray");
}

static void test_a_port_is_a_whole_number_in_range(void)
{
	const char *zero[] = { "--workspace", "/w", "--forward", "0", "--", "true", NULL };
	const char *big[] = { "--workspace", "/w", "--forward", "65536", "--", "true", NULL };
	const char *junk[] = { "--workspace", "/w", "--forward", "80x", "--", "true", NULL };
	const char *empty[] = { "--workspace", "/w", "--forward", "", "--", "true", NULL };
	const char *twice[] = { "--workspace", "/w", "--forward", "80", "--forward", "81", "--", "true", NULL };
	const char *edge[] = { "--workspace", "/w", "--forward", "65535", "--", "true", NULL };
	WpeContainLane lane;
	char err[SENTENCE_MAX];
	int first = 0;

	expect_bad("port 0", zero, "port");
	expect_bad("port 65536", big, "port");
	expect_bad("port 80x", junk, "port");
	expect_bad("empty port", empty, "port");
	expect_bad("port twice", twice, "twice");
	if (parse_words(&lane, edge, &first, err, sizeof err) != WPE_FACE_PARSED || lane.forward_port != 65535)
		fail("port 65535", "the largest port was not accepted");
	wpe_contain_lane_free(&lane);
}

/** expect_env_refused - A --env line that must be refused with a sentence that names the variable and says it cannot be given. */
static void expect_env_refused(const char *var, const char *const *words, const char *how)
{
	WpeContainLane lane;
	char err[SENTENCE_MAX], what[160];
	int first = 0;
	int rc = parse_words(&lane, words, &first, err, sizeof err);

	snprintf(what, sizeof what, "--env %s", var);
	if (rc != WPE_FACE_BAD)
		fail(what, "the line was accepted");
	else if (!strstr(err, what))
		fail(what, "the sentence does not name the variable");
	else if (!strstr(err, "cannot be given"))
		fail(what, "the sentence does not say it cannot be given");
	else if (how && !strstr(err, how))
		fail(what, "the sentence does not say why");
	wpe_contain_lane_free(&lane);
}

static void test_the_variables_the_sandbox_sets_for_git_are_refused_by_name(void)
{
	const char *count[] = { "--workspace", "/w", "--env", "GIT_CONFIG_COUNT=0", "--", "true", NULL };
	const char *params[] = { "--workspace", "/w", "--env", "GIT_CONFIG_PARAMETERS='core.hooksPath'='/x'", "--", "true", NULL };
	const char *dir[] = { "--workspace", "/w", "--env", "GIT_DIR=/x", "--", "true", NULL };
	const char *exec_path[] = { "--workspace", "/w", "--env", "GIT_EXEC_PATH=/x", "--", "true", NULL };
	const char *author[] = { "--workspace", "/w", "--env", "GIT_AUTHOR_NAME=a", "--", "true", NULL };
	const char *github[] = { "--workspace", "/w", "--env", "GITHUB_REF=x", "--", "true", NULL };
	WpeContainLane lane;
	char err[SENTENCE_MAX];
	int first = 0;

	expect_env_refused("GIT_CONFIG_COUNT", count, "set it inside the command");
	expect_env_refused("GIT_CONFIG_PARAMETERS", params, "git's variables belong to the sandbox");
	expect_env_refused("GIT_DIR", dir, "set it inside the command");
	expect_env_refused("GIT_EXEC_PATH", exec_path, "set it inside the command");
	if (wpe_contain_env_name_refused("GIT_CONFIG_COUNT") != WPE_CONTAIN_ENV_SANDBOX_SETS ||
	    wpe_contain_env_name_refused("GIT_DIR") != WPE_CONTAIN_ENV_SANDBOX_SETS)
		fail("reason", "a name the sandbox sets was not told apart");
	if (wpe_contain_env_name_refused("GIT_CONFIG_PARAMETERS") != WPE_CONTAIN_ENV_GIT_FAMILY ||
	    wpe_contain_env_name_refused("GIT_EXEC_PATH") != WPE_CONTAIN_ENV_GIT_FAMILY)
		fail("reason", "a name of git's family was not told apart");
	if (wpe_contain_env_name_refused("LD_PRELOAD") != WPE_CONTAIN_ENV_RUNS_CODE ||
	    wpe_contain_env_name_refused("1A") != WPE_CONTAIN_ENV_NOT_A_NAME)
		fail("reason", "the code-running and not-a-name reasons were not kept");
	if (wpe_contain_env_name_refused("MY_VAR_2") || wpe_contain_env_name_refused("GIT_AUTHOR_NAME") ||
	    wpe_contain_env_name_refused("GITHUB_REF") || wpe_contain_env_name_refused("GIT"))
		fail("controls", "a name that bends nothing the sandbox sets was refused");
	if (parse_words(&lane, author, &first, err, sizeof err) != WPE_FACE_PARSED)
		fail("GIT_AUTHOR_NAME", "the identity was refused");
	wpe_contain_lane_free(&lane);
	if (parse_words(&lane, github, &first, err, sizeof err) != WPE_FACE_PARSED)
		fail("GITHUB_REF", "a name that only looks like git's was refused");
	wpe_contain_lane_free(&lane);
}

/**
 * test_only_the_identity_git_reads_is_given_to_a_lane - The one exception of the GIT_ family is exactly
 * the author and committer name, email and date; a variable that makes git run a program is refused.
 */
static void test_only_the_identity_git_reads_is_given_to_a_lane(void)
{
	static const char *const identity[] = {
		"GIT_AUTHOR_NAME", "GIT_AUTHOR_EMAIL", "GIT_AUTHOR_DATE",
		"GIT_COMMITTER_NAME", "GIT_COMMITTER_EMAIL", "GIT_COMMITTER_DATE", NULL
	};
	static const char *const programs[] = {
		"GIT_SSH_COMMAND", "GIT_SSH", "GIT_ASKPASS", "GIT_PAGER", "GIT_EDITOR", "GIT_EXTERNAL_DIFF",
		"GIT_PROXY_COMMAND", "GIT_TEMPLATE_DIR", "GIT_AUTHOR_ANYTHING", "GIT_COMMITTER_ANYTHING", NULL
	};
	const char *ssh[] = { "--workspace", "/w", "--env", "GIT_SSH_COMMAND=ssh -i /x", "--", "true", NULL };
	const char *askpass[] = { "--workspace", "/w", "--env", "GIT_ASKPASS=/x", "--", "true", NULL };
	char what[160];
	int i;

	expect_env_refused("GIT_SSH_COMMAND", ssh, "set it inside the command");
	expect_env_refused("GIT_ASKPASS", askpass, "set it inside the command");
	for (i = 0; identity[i]; i++) {
		snprintf(what, sizeof what, "%s is given", identity[i]);
		if (wpe_contain_env_name_refused(identity[i]) != 0)
			fail(what, "the identity git reads was refused");
	}
	for (i = 0; programs[i]; i++) {
		snprintf(what, sizeof what, "%s is refused", programs[i]);
		if (wpe_contain_env_name_refused(programs[i]) != WPE_CONTAIN_ENV_GIT_FAMILY)
			fail(what, "a variable that is not the identity was given to a lane");
	}
}

/** test_a_refused_name_is_shown_without_its_control_bytes - The sentence is text, whatever the name held. */
static void test_a_refused_name_is_shown_without_its_control_bytes(void)
{
	const char *esc[] = { "--workspace", "/w", "--env", "A\033[2J=x", "--", "true", NULL };
	WpeContainLane lane;
	char err[SENTENCE_MAX];
	int first = 0;

	if (parse_words(&lane, esc, &first, err, sizeof err) != WPE_FACE_BAD)
		fail("a name with an escape", "the line was accepted");
	else if (strchr(err, '\033'))
		fail("a name with an escape", "the sentence holds the escape byte raw");
	else if (!strstr(err, "A\\x1b[2J"))
		fail("a name with an escape", "the sentence does not show the byte as \\x1b");
	else if (!strstr(err, "cannot be given"))
		fail("a name with an escape", "the sentence does not say it cannot be given");
	wpe_contain_lane_free(&lane);
}

static void test_a_variable_the_loader_or_a_shell_would_run_is_refused(void)
{
	const char *preload[] = { "--workspace", "/w", "--env", "LD_PRELOAD=/x.so", "--", "true", NULL };
	const char *ld_any[] = { "--workspace", "/w", "--env", "LD_LIBRARY_PATH=/x", "--", "true", NULL };
	const char *dyld[] = { "--workspace", "/w", "--env", "DYLD_INSERT_LIBRARIES=/x", "--", "true", NULL };
	const char *bash_env[] = { "--workspace", "/w", "--env", "BASH_ENV=/x", "--", "true", NULL };
	const char *path[] = { "--workspace", "/w", "--env", "PATH=/x", "--", "true", NULL };
	const char *home[] = { "--workspace", "/w", "--env", "HOME=/x", "--", "true", NULL };
	const char *tmpdir[] = { "--workspace", "/w", "--env", "TMPDIR=/x", "--", "true", NULL };
	const char *term[] = { "--workspace", "/w", "--env", "TERM=x", "--", "true", NULL };
	const char *env_name[] = { "--workspace", "/w", "--env", "ENV=/x", "--", "true", NULL };
	const char *gocache[] = { "--workspace", "/w", "--env", "GOCACHE=/x", "--", "true", NULL };
	const char *xdg_cache[] = { "--workspace", "/w", "--env", "XDG_CACHE_HOME=/x", "--", "true", NULL };
	const char *locks[] = { "--workspace", "/w", "--env", "GIT_OPTIONAL_LOCKS=1", "--", "true", NULL };
	const char *digit[] = { "--workspace", "/w", "--env", "1A=x", "--", "true", NULL };
	const char *dash[] = { "--workspace", "/w", "--env", "A-B=x", "--", "true", NULL };
	const char *empty_name[] = { "--workspace", "/w", "--env", "=x", "--", "true", NULL };
	const char *no_equals[] = { "--workspace", "/w", "--env", "NAME", "--", "true", NULL };
	const char *twice[] = { "--workspace", "/w", "--env", "A=1", "--env", "A=2", "--", "true", NULL };

	expect_bad("LD_PRELOAD", preload, "cannot be given");
	expect_bad("LD_LIBRARY_PATH", ld_any, "cannot be given");
	expect_bad("DYLD_INSERT_LIBRARIES", dyld, "cannot be given");
	expect_bad("BASH_ENV", bash_env, "cannot be given");
	expect_bad("PATH", path, "cannot be given");
	expect_bad("HOME", home, "cannot be given");
	expect_bad("TMPDIR", tmpdir, "cannot be given");
	expect_bad("TERM", term, "cannot be given");
	expect_bad("ENV", env_name, "cannot be given");
	expect_bad("GOCACHE", gocache, "cannot be given");
	expect_bad("XDG_CACHE_HOME", xdg_cache, "cannot be given");
	expect_bad("GIT_OPTIONAL_LOCKS", locks, "cannot be given");
	expect_bad("a name that starts with a digit", digit, "cannot be given");
	expect_bad("a name with a dash", dash, "cannot be given");
	expect_bad("an empty name", empty_name, "cannot be given");
	expect_bad("no equals sign", no_equals, "NAME=VALUE");
	expect_bad("the same name twice", twice, "twice");
	if (wpe_contain_env_name_refused("ANTHROPIC_API_KEY") || wpe_contain_env_name_refused("MY_VAR_2"))
		fail("plain names", "a plain name was refused");
}

static void test_help_asks_for_the_usage_and_nothing_else_is_read(void)
{
	const char *help[] = { "--help", NULL };
	const char *short_help[] = { "-h", NULL };
	WpeContainLane lane;
	char err[SENTENCE_MAX];
	int first = 0;

	if (parse_words(&lane, help, &first, err, sizeof err) != WPE_FACE_HELP)
		fail("--help", "not read as a request for the usage");
	wpe_contain_lane_free(&lane);
	if (parse_words(&lane, short_help, &first, err, sizeof err) != WPE_FACE_HELP)
		fail("-h", "not read as a request for the usage");
	wpe_contain_lane_free(&lane);
}

static void test_the_helpers_own_forms_are_not_the_faces(void)
{
	char *stage2[] = { "xwpe-contain", "--stage2", "--", "x", NULL };
	char *probe[] = { "xwpe-contain", "--probe", NULL };
	char *lane[] = { "xwpe-contain", "--workspace", "/w", "--", "x", NULL };
	char *bare[] = { "xwpe-contain", NULL };

	if (wpe_face_wanted(4, stage2) || wpe_face_wanted(2, probe))
		fail("dispatch", "the helper's own forms were taken for a lane's");
	if (!wpe_face_wanted(5, lane) || !wpe_face_wanted(1, bare))
		fail("dispatch", "a lane's line was not taken for the face's");
}

#define STOP_CASE_SECONDS test_scaled_seconds(10)
#define FILL_CHUNK        4096

/** fill_pipe - Write into the non-blocking @fd until the pipe has no room: a reader that never reads. */
static void fill_pipe(int fd)
{
	char chunk[FILL_CHUNK];

	memset(chunk, 'x', sizeof chunk);
	while (write(fd, chunk, sizeof chunk) > 0)
		;
}

/** full_output_pipe - Put a full non-blocking pipe in place of the standard output; return the saved one. */
static int full_output_pipe(int fds[2])
{
	int saved;

	if (pipe(fds) < 0 || fcntl(fds[1], F_SETFL, O_NONBLOCK) < 0)
		return -1;
	fill_pipe(fds[1]);
	fflush(stdout);
	saved = dup(STDOUT_FILENO);
	dup2(fds[1], STDOUT_FILENO);
	return saved;
}

/* @scenario SC-ai-contain-face-stop-before-sleep */
static void test_a_stop_before_the_wait_for_room_ends_the_wait(void)
{
	int fds[2], saved, put;

	test_watchdog_arm("test_ai_contain_face: a stop that landed before the wait for room is lost", STOP_CASE_SECONDS);
	saved = full_output_pipe(fds);
	if (saved < 0) {
		fail("full output", "no pipe could be made");
		return;
	}
	face_interrupted = 0;
	raise_before_output_wait = 1;
	put = face_put("y", 1);
	dup2(saved, STDOUT_FILENO);
	close(saved);
	close(fds[0]);
	close(fds[1]);
	if (put == 0)
		fail("write", "a byte was written into a pipe nobody reads");
	if (!face_interrupted)
		fail("flag", "the stop was not seen");
	test_watchdog_rearm_case();
}

/** ignore_bytes - The loop's callback for a descriptor whose bytes the case does not need. */
static void ignore_bytes(int fd, void *data)
{
	(void)fd;
	(void)data;
}

/* @scenario SC-ai-contain-face-stop-before-sleep */
static void test_a_stop_before_the_loops_sleep_ends_the_wait(void)
{
	FaceRun run;
	int quiet[2], waited;

	test_watchdog_arm("test_ai_contain_face: a stop that landed before the loop's sleep is lost", STOP_CASE_SECONDS);
	face_interrupted = 0;
	memset(&run, 0, sizeof run);
	face_waited = &run;
	if (pipe(quiet) < 0) {
		fail("quiet pipe", "no pipe could be made");
		return;
	}
	wpe_fd_add(quiet[0], POLLIN, ignore_bytes, NULL);	/* the command's output: it says nothing */
	raise_before_loop_sleep = 1;
	waited = hooked_wait_for(face_over, WPE_WAIT_FOREVER, "the lane's command");
	wpe_fd_del(quiet[0]);
	close(quiet[0]);
	close(quiet[1]);
	if (!face_interrupted)
		fail("flag", "the stop was not seen");
	if (waited != WPE_WAIT_DONE)
		fail("wait", "the wait did not end on the stop");
	test_watchdog_rearm_case();
}

#define KEPT_TEXT      "kept\n"
#define REPLACER_TEXT  "another file\n"
#define NUL_DROPPED    2
#define FILE_TEXT_MAX  64

/** read_whole - The text of @path, or an empty text when it cannot be opened. */
static void read_whole(const char *path, char *buf, size_t n)
{
	FILE *fp = fopen(path, "r");
	size_t got = 0;

	if (fp) {
		got = fread(buf, 1, n - 1, fp);
		fclose(fp);
	}
	buf[got] = '\0';
}

/** put_text - Make @path hold @text; false when it could not be made. */
static int put_text(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");
	int ok;

	if (!fp)
		return 0;
	ok = fputs(text, fp) != EOF;
	return fclose(fp) == 0 && ok;
}

/** window_free - Give back what window_of made: the held block, the desktop and the window itself. */
static void window_free(FENSTER *f)
{
	BUFFER *text = e_window_text(f);

	e_window_drop(f);
	free(text);
	free(f->ed);
	free(f);
}

/** window_of - A window of the owner's kind that holds the file @name of @folder, as a Save sees it. */
static FENSTER *window_of(const char *folder, const char *name)
{
	FENSTER *f = calloc(1, sizeof *f);

	f->ed = calloc(1, sizeof *f->ed);
	e_window_held_forget(f);
	e_window_hold_text(f, calloc(1, sizeof(BUFFER)), NULL);
	f->dirct = (char *)folder;
	f->datnam = (char *)name;
	f->dtmd = DTMD_NORMAL;
	f->filemode = -1;
	f->ed->mxedt = 1;
	f->ed->f[1] = f;
	wpe_write_identity_of_name(folder, name, &f->file_id);
	f->file_gen = wpe_write_window_generation(&f->file_id);
	return f;
}

/** check_declined - A Save the lane's stand-in answered "no" wrote nothing and says declined. */
static void check_declined(const char *name, FENSTER *f, const char *path, const char *must_stay)
{
	WpeWriteOutcome o;
	char now[FILE_TEXT_MAX];

	memset(&o, 0, sizeof o);
	if (wpe_write_file(f, &o) == 0)
		fail(name, "the save reported success after the stand-in said no");
	read_whole(path, now, sizeof now);
	if (o.status != WPE_WRITE_DECLINED)
		fail(name, "the save went on after the stand-in said no");
	if (strcmp(now, must_stay) != 0)
		fail(name, "the file was written after the stand-in said no");
}

/**
 * test_a_question_nobody_sees_is_answered_no - The face links the write owner, which asks a window's
 * questions through e_message; the lane has no window, so the stand-in answers "no" and nothing is written.
 */
static void test_a_question_nobody_sees_is_answered_no(void)
{
	char folder[TEST_DIR_PATH_SIZE], path[TEST_DIR_PATH_SIZE + 8], other[TEST_DIR_PATH_SIZE + 8];
	FENSTER *f;

	if (e_message(1, "Save anyway?", NULL) != 'N')
		fail("stand-in", "the stand-in did not answer no");
	if (test_dir_make(folder, sizeof folder, "face") != 0) {
		fail("folder", "no folder could be made");
		return;
	}
	snprintf(path, sizeof path, "%s/t.c", folder);
	snprintf(other, sizeof other, "%s/other", folder);
	if (!put_text(path, KEPT_TEXT)) {
		fail("file", "the file could not be made");
		return;
	}
	f = window_of(folder, "t.c");
	e_window_text(f)->nul_dropped = NUL_DROPPED;
	check_declined("nul question", f, path, KEPT_TEXT);
	window_free(f);
	f = window_of(folder, "t.c");
	if (!put_text(other, REPLACER_TEXT) || rename(other, path) != 0)
		fail("replacer", "the file could not be replaced");
	check_declined("replaced question", f, path, REPLACER_TEXT);
	window_free(f);
	test_dir_remove_tree(folder);
}

int main(void)
{
	test_watchdog_case("test_ai_contain_face (the lane's command line): a parse never ends", HANG_SECONDS);
	test_a_whole_line_is_read_into_its_fields();
	test_the_defaults_are_the_tool_shape_with_no_network();
	test_a_line_that_cannot_be_understood_is_refused();
	test_a_port_is_a_whole_number_in_range();
	test_a_variable_the_loader_or_a_shell_would_run_is_refused();
	test_the_variables_the_sandbox_sets_for_git_are_refused_by_name();
	test_only_the_identity_git_reads_is_given_to_a_lane();
	test_a_refused_name_is_shown_without_its_control_bytes();
	test_help_asks_for_the_usage_and_nothing_else_is_read();
	test_the_helpers_own_forms_are_not_the_faces();
	face_install_signals();
	test_a_stop_before_the_loops_sleep_ends_the_wait();
	test_a_stop_before_the_wait_for_room_ends_the_wait();
	test_a_question_nobody_sees_is_answered_no();
	if (failures || test_dir_failures)
		return 1;
	printf("test_ai_contain_face: all cases hold\n");
	return 0;
}
