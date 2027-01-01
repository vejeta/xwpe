/* test_ai_contain.c -- unit test for how the assistant's children are held
 * (we_contain.c with the owner of children, we_child.c).
 *
 * Links we_contain.c, we_child.c and the fd loop only; no editor.  It covers
 * the environment each profile gives its child (what is dropped, what an
 * engine keeps, what the user's lists add, the test seam and what it may not
 * name), the PATH and the program resolved in the parent (an empty, "." or
 * relative entry, an engine's PATH inside the workspace), the file-size
 * limit's text, the report, the header word and the notice, the refusal of an
 * assistant start that names no profile and of every start under Strict, and
 * real children: what a command run through a profile sees in its
 * environment, its file-size limit, its core limit and its no_new_privs flag.
 *
 * The folders it makes are under TMPDIR, removed by exact path.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/sched.h>
#include <sys/inotify.h>
#include <sys/syscall.h>
#endif
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#if HAVE_DECL_PROC_NO_NEW_PRIVS_CTL
# include <sys/procctl.h>
#endif

#include "../edit.h"
#include "../we_ai_egress.h"
#include "../we_child.h"
#include "../we_contain.h"
#include "../we_contain_lock.h"
#include "../we_contain_proto.h"
#include "../we_fdloop.h"
#include "../we_gitscan.h"
#include "../we_gitfacts.h"
#include "../we_gitwatch.h"
#include "../we_journal.h"
#include "../we_optkeys.h"
#include "../we_pin.h"
#include "../we_places.h"
#include "nnp_expect.h"
#include "../we_testseam.h"
#include "../we_runmark.h"
#include "../we_runhash.h"
#include "../we_places.h"
#include "procid_expect.h"
#include "test_watchdog.h"
#include "testdir.h"
#if WPE_HAS_NETLINK_ROUTES
# include <linux/netlink.h>
# include <linux/rtnetlink.h>
#endif

/** fsync - This program counts the flushes instead of making them: which start waits for the disk is what a row asks. */
static int flushes;
int fsync(int fd)
{
	flushes++;
	return fcntl(fd, F_GETFD) < 0 ? -1 : 0;
}

/* The editor's side of the write owner (we_write.c, which holds the journal's
   files), as stubs: the journal never reaches a window, a message or a mouse. */
void (*WpeMouseChangeShape)(WpeMouseShape s) = NULL;
void (*WpeMouseRestoreShape)(void) = NULL;
int e_emergency_save_running(void) { return 0; }
void e_switch_window(int num, FENSTER *f) { (void)num; (void)f; }
void e_status_say_until_key(FENSTER *f, const char *t) { (void)f; (void)t; }
int e_message(int sw, char *s, FENSTER *f) { (void)sw; (void)s; (void)f; return 'Y'; }
int e_message_default_no(char *s, FENSTER *f) { return e_message(1, s, f); }
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; snprintf(buf, size, "nul"); }
char *e_mkfilename(char *dr, char *fn) { char *s = malloc(strlen(dr) + strlen(fn) + 2); sprintf(s, "%s/%s", dr, fn); return s; }
char *e_bakfilename(char *s) { return strdup(s); }
int e_eol_write_summed(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final, void *sum)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final; (void)sum;
	return 0;
}
int e_eol_write(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final;
	return 0;
}

#define HANG_SECONDS    test_scaled_seconds(30)
/* The guard of the whole program: what a hang names when no case has a guard of its own.  A case that arms a
   longer one (the egress cases) gives it back when it ends. */
#define PROGRAM_GUARD_NAME \
	"test_ai_contain (the assistant's children are held as their profile says): a child's end never came"
#define OUT_MAX         8192
#define SYSTEM_SHARE_FOLDER "/usr/share"   /* below a system folder every view shows */
#define LINE_MAX_TRACE  160
#define END_WAIT_MS     test_scaled_ms(10000)
/* The limit a child gets by default: the 8 GiB default, or the hard limit this
   test inherited when that is lower (the rows also run under prlimit). */
static unsigned long long expected_default_fsize(void)
{
	struct rlimit now;
	unsigned long long want = WPE_CONTAIN_FSIZE_DEFAULT;

	if (getrlimit(RLIMIT_FSIZE, &now) == 0 && now.rlim_max != RLIM_INFINITY &&
	    (unsigned long long)now.rlim_max < want)
		want = (unsigned long long)now.rlim_max;
	return want;
}
/* Does the probe's output show the file-size limit this test itself runs
   under (unlimited, or the soft limit in 512- or 1024-byte blocks)? */
static int inherited_fsize_shown(const char *out)
{
	struct rlimit now;
	char want[64];

	if (getrlimit(RLIMIT_FSIZE, &now) != 0)
		return 0;
	if (now.rlim_cur == RLIM_INFINITY)
		return strstr(out, "FSIZE=unlimited") != NULL;
	snprintf(want, sizeof want, "FSIZE=%llu", (unsigned long long)now.rlim_cur / 512ULL);
	if (strstr(out, want))
		return 1;
	snprintf(want, sizeof want, "FSIZE=%llu", (unsigned long long)now.rlim_cur / 1024ULL);
	return strstr(out, want) != NULL;
}
#define FSIZE_512_BLOCKS (expected_default_fsize() / 512ULL)
#define FSIZE_1K_BLOCKS  (expected_default_fsize() / 1024ULL)
#define MARKER           "xwpe-contain-marker-7f3a"
/* The program a workspace plants: a name no machine has on its PATH. */
#define PLANTED_NAME     "xwpe-planted-engine"
/* The program the engine-note rows plant in the workspace's own bin folder. */
#define NOTE_NAME        "xwpe-note-engine"
/* A hard file-size limit below the 8 GiB default: 1 GB, a multiple of 1024 and 512. */
#define LOW_HARD_FSIZE   (1000000000UL / 1024UL * 1024UL)
/* The option of this program that prints the no-new-privileges state of the
   process that runs it (where the system has it by a call, not by a file). */
#define NNP_STATUS_OPTION "--no-new-privs-status"
#define PROBE_SCRIPT_MAX  (2 * PATH_MAX + 512)

/* What the child prints: the environment, then its limits, one per line, then
   the line "NoNewPrivs:<tab>0|1|none" (see nnp_probe_part). */
static char probe_script[PROBE_SCRIPT_MAX];
#define PROBE_SCRIPT probe_script

static int fails;

/**
 * print_no_new_privs_status - The helper mode: say whether this process can gain privileges.
 *
 * Run as the contained child.  FreeBSD keeps the state in the kernel, read by
 * procctl, and has no file that shows it.  Prints the one line
 * "NoNewPrivs:<tab>1" or "NoNewPrivs:<tab>0", the same line Linux's
 * /proc/self/status has.
 * Return: the program's exit status.
 */
static int print_no_new_privs_status(void)
{
#if HAVE_DECL_PROC_NO_NEW_PRIVS_CTL
	int status = 0;

	if (procctl(P_PID, 0, PROC_NO_NEW_PRIVS_STATUS, &status) != 0)
		return 1;
	printf("NoNewPrivs:\t%d\n", status == PROC_NO_NEW_PRIVS_ENABLE);
	return 0;
#else
	return 1;
#endif
}

/**
 * nnp_probe_part - The part of the probe script that prints the NoNewPrivs line.
 * @self: this program's own path, for the helper mode.
 *
 * Where the system gives the state by a call (HAVE_DECL_PROC_NO_NEW_PRIVS_CTL)
 * the child runs this program in the helper mode.  Elsewhere it reads the
 * Linux line of /proc/self/status and says "none" when the system has no such
 * line (a tab written by printf, not a raw tab in the script).
 */
static void nnp_probe_part(char *part, size_t n, const char *self)
{
#if HAVE_DECL_PROC_NO_NEW_PRIVS_CTL
	snprintf(part, n, "'%s' " NNP_STATUS_OPTION, self);
#else
	(void)self;
	snprintf(part, n, "if grep '^NoNewPrivs' /proc/self/status 2>/dev/null; then :; "
	                  "else printf 'NoNewPrivs:\\tnone\\n'; fi");
#endif
}

/** build_probe_script - Fill probe_script: the environment, the limits, the NoNewPrivs line. */
static void build_probe_script(const char *self)
{
	char part[PROBE_SCRIPT_MAX / 2];

	nnp_probe_part(part, sizeof part, self);
	snprintf(probe_script, sizeof probe_script,
	         "env; echo FSIZE=$(ulimit -f); echo CORE=$(ulimit -c); %s", part);
}

/**
 * nnp_state - What the probe's NoNewPrivs line says.
 * Return: 1 (cannot gain privileges), 0 (can), -1 (no such line: the system
 * shows no state to read, so the rows that need it say SKIP).
 */
static int nnp_state(const char *out)
{
	if (strstr(out, "NoNewPrivs:\t1") != NULL)
		return 1;
	if (strstr(out, "NoNewPrivs:\t0") != NULL)
		return 0;
	return -1;
}

/**
 * nnp_rows_run - Can the NoNewPrivs rows assert on this system?
 * @row: the row's name, for the SKIP line.  @out: what the probe printed.
 *
 * Not where the product has no such protection (WPE_HAS_NO_NEW_PRIVS is 0:
 * NetBSD, OpenBSD), and not where the probe found no state to read.  Each says
 * SKIP and names the fact.
 */
static int nnp_rows_run(const char *row, const char *out)
{
#if WPE_HAS_NO_NEW_PRIVS
	if (nnp_state(out) < 0) {
		printf("SKIP: %s: the child printed no NoNewPrivs line (no /proc/self/status line, "
		       "and no procctl status here)\n", row);
		return 0;
	}
	return 1;
#else
	(void)out;
	printf("SKIP: %s: this system has no no-new-privileges protection (WPE_HAS_NO_NEW_PRIVS is 0)\n", row);
	return 0;
#endif
}

/* A row checked something: the program is not stuck.  The guard of the case that ran last (the whole program's,
   or an egress case's) counts from the last check, never from the start of that case: the cases after an egress
   case have no guard of their own, and under a load of 40 their ~1250 programs took 52 s, longer than the
   60 s an egress case armed, which then named the wrong case ("two proxies did not finish within 60 s"). */
static void chk(const char *what, long got, long want)
{
	test_watchdog_rearm_case();
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static void chk_true(const char *what, int cond)
{
	test_watchdog_rearm_case();
	if (!cond) {
		printf("FAIL: %s\n", what);
		fails++;
	}
}

/* ---- a vector the rows give the builder ----------------------------------- */

static char *has(char **vec, const char *name)
{
	size_t len = strlen(name);
	int i;

	for (i = 0; vec && vec[i]; i++)
		if (strncmp(vec[i], name, len) == 0 && vec[i][len] == '=')
			return vec[i] + len + 1;
	return NULL;
}

static char *const polluted[] = {
	"HOME=/home/someone", "LANG=C", "LC_ALL=C", "PATH=/usr/bin:/bin", "TERM=xterm",
	"TZ=UTC", "TMPDIR=/var/tmp", "USER=someone", "LOGNAME=someone",
	"JAVA_HOME=/opt/jdk", "GOPATH=/home/someone/go",
	"ANTHROPIC_API_KEY=" MARKER, "ANTHROPIC_BASE_URL=http://127.0.0.1:1",
	"ANTHROPIC_API_KEY_FILE=/home/someone/key", "ANTHROPIC_AUTH_TOKEN=tok",
	"CLAUDE_CODE_FOO=1", "OPENAI_API_KEY=" MARKER, "OPENAI_BASE_URL=http://127.0.0.1:2",
	"OPENAI_MODEL=m", "XWPE_AI_KEY=" MARKER, "SSH_AUTH_SOCK=/run/agent",
	"GPG_AGENT_INFO=/run/gpg", "DISPLAY=:0", "WAYLAND_DISPLAY=wayland-0",
	"XAUTHORITY=/home/someone/.Xauthority", "XDG_RUNTIME_DIR=/run/user/1000",
	"DBUS_SESSION_BUS_ADDRESS=unix:path=/run/bus", "DOCKER_HOST=unix:///run/docker.sock",
	"LD_PRELOAD=/tmp/evil.so", "LD_LIBRARY_PATH=/opt/lib", "BASH_ENV=/tmp/evil.sh",
	"ENV=/tmp/evil.sh", "GIT_DIR=/elsewhere", "GIT_SSH_COMMAND=evil",
	"GIT_AUTHOR_NAME=a", "GIT_COMMITTER_EMAIL=a@x", "HTTPS_PROXY=http://127.0.0.1:3",
	"MY_ENGINE_TOKEN=secret", "XWPE_STUB_LOG=/tmp/log", "UNRELATED=1",
	"AWS_SECRET_ACCESS_KEY=" MARKER, "GH_TOKEN=" MARKER,
	"GLIBC_TUNABLES=glibc.malloc.check=3", "GCONV_PATH=/tmp/evil-gconv", NULL
};

static void clear_settings(void)
{
	unsetenv(WPE_CONTAIN_ENV_PASS);
	unsetenv(WPE_CONTAIN_ENV_PATH_OK);
	unsetenv(WPE_CONTAIN_ENV_MODE);
	unsetenv(WPE_CONTAIN_ENV_KEEP);
	unsetenv(WPE_CONTAIN_ENV_HOST);
	unsetenv(WPE_CONTAIN_ENV_FSIZE);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
	wpe_contain_keep_names_set(NULL);
	wpe_contain_host_names_set(NULL);
	wpe_contain_notice_reset();
}

static void check_dropped(const char *who, char **v, const char *const *names)
{
	char what[160];
	int i;

	for (i = 0; names[i]; i++) {
		snprintf(what, sizeof what, "%s drops %s", who, names[i]);
		chk_true(what, has(v, names[i]) == NULL);
	}
}

/* @scenario SC-ai-contain-01 */
static void test_a_command_gets_a_built_environment_not_the_editors(void)
{
	static const char *const dropped[] = {
		"ANTHROPIC_API_KEY", "ANTHROPIC_BASE_URL", "ANTHROPIC_API_KEY_FILE",
		"ANTHROPIC_AUTH_TOKEN", "CLAUDE_CODE_FOO", "OPENAI_API_KEY",
		"OPENAI_BASE_URL", "OPENAI_MODEL", "XWPE_AI_KEY", "SSH_AUTH_SOCK",
		"GPG_AGENT_INFO", "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY",
		"XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS", "DOCKER_HOST",
		"LD_PRELOAD", "LD_LIBRARY_PATH", "BASH_ENV", "ENV", "GIT_DIR",
		"GIT_SSH_COMMAND", "MY_ENGINE_TOKEN", "XWPE_STUB_LOG", "UNRELATED",
		"HTTPS_PROXY", "AWS_SECRET_ACCESS_KEY", "GH_TOKEN", "GLIBC_TUNABLES", "GCONV_PATH", NULL
	};
	static const WpeContainProfile *const plain[] = {
		&wpe_contain_tool, &wpe_contain_hook, &wpe_contain_git,
		&wpe_contain_git_commit, NULL
	};
	int i;

	clear_settings();
	for (i = 0; plain[i]; i++) {
		char **v = wpe_contain_env_make(plain[i], polluted, "/nonexistent-ws");

		chk_true("the vector is made", v != NULL);
		if (!v)
			continue;
		check_dropped(plain[i]->name, v, dropped);
		chk_true("HOME is kept", has(v, "HOME") && !strcmp(has(v, "HOME"), "/home/someone"));
		chk_true("LANG is kept", has(v, "LANG") != NULL);
		chk_true("LC_ALL is kept", has(v, "LC_ALL") != NULL);
		chk_true("TZ is kept", has(v, "TZ") != NULL);
		chk_true("TMPDIR is kept", has(v, "TMPDIR") != NULL);
		chk_true("USER is kept", has(v, "USER") != NULL);
		chk_true("a toolchain name is kept", has(v, "JAVA_HOME") != NULL);
		chk_true("GOPATH is kept", has(v, "GOPATH") != NULL);
		chk_true("git's author is kept", has(v, "GIT_AUTHOR_NAME") != NULL);
		chk_true("git's committer is kept", has(v, "GIT_COMMITTER_EMAIL") != NULL);
		chk_true("TERM is dumb", has(v, "TERM") && !strcmp(has(v, "TERM"), "dumb"));
		chk_true("PATH is there", has(v, "PATH") != NULL);
		wpe_contain_env_free(v);
	}
}

#define ID_NAME  "Plant Ed Namesake"
#define ID_EMAIL "plant.ed@identity.example"
#define ID_COMMITTER ID_NAME " Committing"      /* holds ID_NAME, so what looks for that one finds this one too */

/** env_text_has - Does any entry of @vec contain @text? */
static int env_text_has(char **vec, const char *text)
{
	int i;

	for (i = 0; vec && vec[i]; i++)
		if (strstr(vec[i], text))
			return 1;
	return 0;
}

/** env_count - How many entries @vec holds, and how many of them set @name. */
static int env_count(char **vec, const char *name, int *named)
{
	size_t len = strlen(name);
	int i;

	*named = 0;
	for (i = 0; vec && vec[i]; i++)
		if (strncmp(vec[i], name, len) == 0 && vec[i][len] == '=')
			(*named)++;
	return i;
}

/* @scenario SC-ai-contain-identity-env */
static void test_the_identity_is_in_the_environment_of_git_work_only(void)
{
	static char *const from[] = { "PATH=/usr/bin", "GIT_AUTHOR_NAME=", "GIT_COMMITTER_NAME=",
	                              "GIT_AUTHOR_EMAIL=exported@id.example", NULL };
	/* git work of the assistant, and the commit the review makes at `c`: five settings of the sandbox come first */
	static const WpeContainProfile *const work[] = { &wpe_contain_tool_git, &wpe_contain_tool_web_git,
		&wpe_contain_git_commit, &wpe_contain_git_commit_ssh, &wpe_contain_git_commit_gpg, NULL };
	static const WpeContainProfile *const other[] = {
		&wpe_contain_tool, &wpe_contain_tool_web, &wpe_contain_hook, &wpe_contain_git, &wpe_contain_git_facts,
		&wpe_contain_git_facts_user,&wpe_contain_cli_text, &wpe_contain_cli_text_web, &wpe_contain_host_claude,
		&wpe_contain_host_claude_web, &wpe_contain_host_command, &wpe_contain_local_model, &wpe_contain_probe, NULL
	};
	static const char *const who[WPE_GIT_IDENTITY_VALUES] = { ID_NAME, ID_EMAIL, NULL, NULL, ID_COMMITTER, NULL };
	static const char *const empty[WPE_GIT_IDENTITY_VALUES] = { "", "", "", "", "", "" };
	int i, named, total, from_n;
	char line[2048];

	clear_settings();
	chk("the identity is taken", wpe_contain_git_identity_set(who), 0);
	for (from_n = 0; from[from_n]; from_n++)
		;
	for (i = 0; work[i]; i++) {
		char **v = wpe_contain_test_env_make(work[i], (char *const *)from, "/nonexistent-ws", 1);

		chk_true("a vector is made for git work", v != NULL);
		if (!v)
			continue;
		chk_true("the empty exports are gone, so git takes the settings", !has(v, "GIT_AUTHOR_NAME") && !has(v, "GIT_COMMITTER_NAME"));
		chk_true("an exported address that is not empty is kept", has(v, "GIT_AUTHOR_EMAIL") &&
		         !strcmp(has(v, "GIT_AUTHOR_EMAIL"), "exported@id.example"));
		chk_true("the name is a setting after the five of git work", has(v, "GIT_CONFIG_KEY_5") &&
		         !strcmp(has(v, "GIT_CONFIG_KEY_5"), "user.name") && !strcmp(has(v, "GIT_CONFIG_VALUE_5"), ID_NAME));
		chk_true("then the address", has(v, "GIT_CONFIG_KEY_6") &&
		         !strcmp(has(v, "GIT_CONFIG_KEY_6"), "user.email") && !strcmp(has(v, "GIT_CONFIG_VALUE_6"), ID_EMAIL));
		chk_true("then the committer's own name, with no gap for a key that is not set", has(v, "GIT_CONFIG_KEY_7") &&
		         !strcmp(has(v, "GIT_CONFIG_KEY_7"), "committer.name") && !strcmp(has(v, "GIT_CONFIG_VALUE_7"), ID_COMMITTER));
		chk_true("and git is told how many there are", has(v, "GIT_CONFIG_COUNT") && !strcmp(has(v, "GIT_CONFIG_COUNT"), "36"));   /* and a switch for each of 28 events */
		total = env_count(v, "GIT_CONFIG_COUNT", &named);
		chk("the count is in the vector once", named, 1);
		chk_true("the room the owner counts holds the vector with its end", (size_t)total + 1 <=
		         (size_t)from_n + wpe_contain_test_env_room(work[i]));
		wpe_contain_env_free(v);
	}
	for (i = 0; other[i]; i++) {
		char **v = wpe_contain_test_env_make(other[i], (char *const *)from, "/nonexistent-ws", 1);

		chk_true("a vector is made", v != NULL);
		if (!v)
			continue;
		chk_true("a command that is not git work gets neither the name nor the address",
		         !env_text_has(v, ID_NAME) && !env_text_has(v, ID_EMAIL));
		wpe_contain_env_free(v);
	}
	wpe_contain_report_line(&wpe_contain_tool_web_git, line, sizeof line);
	chk_true("the report does not carry the identity", !strstr(line, ID_NAME) && !strstr(line, ID_EMAIL));
	chk("an empty name is not handed", wpe_contain_git_identity_set(empty), 0);
	{
		char **v = wpe_contain_test_env_make(&wpe_contain_tool_git, (char *const *)from, "/nonexistent-ws", 1);

		chk_true("so the exported empty one stays as it is", v && has(v, "GIT_AUTHOR_NAME") && !*has(v, "GIT_AUTHOR_NAME"));
		wpe_contain_env_free(v);
	}
	chk("the identity is taken again", wpe_contain_git_identity_set(who), 0);
	{
		char **v = wpe_contain_test_env_make(&wpe_contain_tool_git, (char *const *)from, "/nonexistent-ws", 0);

		chk_true("a command that is not in the sandbox gets none: git reads the user's own configuration there",
		         v && !env_text_has(v, ID_NAME) && !env_text_has(v, ID_EMAIL));
		wpe_contain_env_free(v);
	}
	wpe_contain_git_identity_clear();
}

/* @scenario SC-ai-contain-02 */
static void test_an_engine_keeps_its_own_login_and_no_other(void)
{
	char **c = wpe_contain_env_make(&wpe_contain_cli_text, polluted, "/nonexistent-ws");
	char **h = wpe_contain_env_make(&wpe_contain_host_claude, polluted, "/nonexistent-ws");
	char **o = wpe_contain_env_make(&wpe_contain_host_command, polluted, "/nonexistent-ws");
	int i;
	char **both[2];

	clear_settings();
	both[0] = c;
	both[1] = h;
	for (i = 0; i < 2; i++) {
		char **v = both[i];

		chk_true("the claude engine keeps ANTHROPIC_API_KEY", has(v, "ANTHROPIC_API_KEY") != NULL);
		chk_true("and ANTHROPIC_BASE_URL", has(v, "ANTHROPIC_BASE_URL") != NULL);
		chk_true("and ANTHROPIC_AUTH_TOKEN", has(v, "ANTHROPIC_AUTH_TOKEN") != NULL);
		chk_true("and CLAUDE_CODE_*", has(v, "CLAUDE_CODE_FOO") != NULL);
		chk_true("and the way out (HTTPS_PROXY)", has(v, "HTTPS_PROXY") != NULL);
		chk_true("but not the editor's pointer to a key file", has(v, "ANTHROPIC_API_KEY_FILE") == NULL);
		chk_true("nor another provider's key", has(v, "OPENAI_API_KEY") == NULL);
		chk_true("nor the agent socket", has(v, "SSH_AUTH_SOCK") == NULL);
		chk_true("nor the desktop", has(v, "DISPLAY") == NULL);
		chk_true("nor the loader's preload", has(v, "LD_PRELOAD") == NULL);
		chk_true("nor the editor's key", has(v, "XWPE_AI_KEY") == NULL);
	}
	chk_true("the user's own command keeps OPENAI_API_KEY", has(o, "OPENAI_API_KEY") != NULL);
	chk_true("and OPENAI_BASE_URL", has(o, "OPENAI_BASE_URL") != NULL);
	chk_true("and OPENAI_MODEL", has(o, "OPENAI_MODEL") != NULL);
	chk_true("but not Anthropic's key", has(o, "ANTHROPIC_API_KEY") == NULL);
	chk_true("and no name AIHostEnv does not list", has(o, "MY_ENGINE_TOKEN") == NULL);
	wpe_contain_env_free(c);
	wpe_contain_env_free(h);
	wpe_contain_env_free(o);
}

/* @scenario SC-ai-contain-03 */
static void test_the_users_lists_add_names_but_never_a_key_or_a_preload(void)
{
	char **o, **t;

	clear_settings();
	wpe_contain_host_names_set("MY_ENGINE_TOKEN");
	o = wpe_contain_env_make(&wpe_contain_host_command, polluted, "/nonexistent-ws");
	t = wpe_contain_env_make(&wpe_contain_tool, polluted, "/nonexistent-ws");
	chk_true("AIHostEnv adds a name for the user's command", has(o, "MY_ENGINE_TOKEN") != NULL);
	chk_true("and for no other profile", has(t, "MY_ENGINE_TOKEN") == NULL);
	wpe_contain_env_free(o);
	wpe_contain_env_free(t);
	wpe_contain_host_names_set(NULL);

	wpe_contain_keep_names_set("UNRELATED,LD_LIBRARY_PATH,ANTHROPIC_API_KEY,LD_PRELOAD,SSH_AUTH_SOCK,"
	                           "GLIBC_TUNABLES,GCONV_PATH,LOCPATH");
	t = wpe_contain_env_make(&wpe_contain_tool, polluted, "/nonexistent-ws");
	chk_true("AIContainEnv adds a name to every profile", has(t, "UNRELATED") != NULL);
	chk_true("LD_LIBRARY_PATH is kept when named", has(t, "LD_LIBRARY_PATH") != NULL);
	chk_true("a provider key named there is still dropped", has(t, "ANTHROPIC_API_KEY") == NULL);
	chk_true("LD_PRELOAD named there is still dropped", has(t, "LD_PRELOAD") == NULL);
	chk_true("the agent socket named there is still dropped", has(t, "SSH_AUTH_SOCK") == NULL);
	chk_true("the C library's tunables named there are still dropped", has(t, "GLIBC_TUNABLES") == NULL);
	chk_true("the library's modules and locales named there are still dropped",
	         has(t, "GCONV_PATH") == NULL && has(t, "LOCPATH") == NULL);
	wpe_contain_env_free(t);
	wpe_contain_keep_names_set(NULL);

	setenv(WPE_CONTAIN_ENV_KEEP, "UNRELATED", 1);
	t = wpe_contain_env_make(&wpe_contain_hook, polluted, "/nonexistent-ws");
	chk_true("the environment shadow of AIContainEnv works", has(t, "UNRELATED") != NULL);
	wpe_contain_env_free(t);
	clear_settings();
}

/* @scenario SC-ai-contain-04 */
static void test_only_a_commit_signed_with_ssh_keeps_the_agent_socket(void)
{
	char **s, **c;

	clear_settings();
	s = wpe_contain_env_make(&wpe_contain_git_commit_ssh, polluted, "/nonexistent-ws");
	c = wpe_contain_env_make(&wpe_contain_git_commit, polluted, "/nonexistent-ws");
	chk_true("a commit signed with ssh keeps SSH_AUTH_SOCK", has(s, "SSH_AUTH_SOCK") != NULL);
	chk_true("any other commit does not", has(c, "SSH_AUTH_SOCK") == NULL);
	chk_true("the signing commit still drops the desktop", has(s, "DISPLAY") == NULL);
	chk_true("and the keys", has(s, "ANTHROPIC_API_KEY") == NULL);
	wpe_contain_env_free(s);
	wpe_contain_env_free(c);
}

/* Every profile the owner exports; tests/check-contain-env-names.sh fails when one is missing here. */
static const WpeContainProfile *const every_profile[] = {
	&wpe_contain_tool, &wpe_contain_tool_web, &wpe_contain_tool_git, &wpe_contain_tool_web_git,
	&wpe_contain_hook, &wpe_contain_git, &wpe_contain_git_commit, &wpe_contain_git_hooks, &wpe_contain_git_hooks_own,
	&wpe_contain_git_commit_ssh, &wpe_contain_git_commit_gpg, &wpe_contain_git_facts,
	&wpe_contain_git_facts_user, &wpe_contain_probe, &wpe_contain_cli_text,
	&wpe_contain_host_claude, &wpe_contain_cli_text_web, &wpe_contain_host_claude_web,
	&wpe_contain_host_command, &wpe_contain_host_command_own, &wpe_contain_local_model, NULL
};

/* @scenario SC-ai-contain-env-owner */
static void test_every_name_the_owner_writes_is_one_a_lane_may_not_give(void)
{
	static char *const nothing[] = { NULL };
	char what[160], name[128];
	size_t i, j;

	clear_settings();
	for (i = 0; every_profile[i]; i++) {
		char **v = wpe_contain_env_make(every_profile[i], nothing, "/nonexistent-ws");

		chk_true("a vector is made from an empty environment", v != NULL);
		for (j = 0; v && v[j]; j++) {
			size_t len = strcspn(v[j], "=");

			snprintf(name, sizeof name, "%.*s", (int) len, v[j]);
			snprintf(what, sizeof what, "%s: a lane may give %s, which the owner writes",
			         every_profile[i]->name, name);
			chk_true(what, wpe_contain_env_name_refused(name) != 0);
		}
		wpe_contain_env_free(v);
	}
}

/**
 * repeated_name - The first name that two entries of @v both set.
 * @v: an environment vector; @out, @n: receive the name.
 * Return: 1 when there is one (named in @out), else 0.
 */
static int repeated_name(char *const *v, char *out, size_t n)
{
	size_t i, j, len;

	for (i = 0; v && v[i]; i++) {
		len = strcspn(v[i], "=");
		for (j = i + 1; v[j]; j++)
			if (strncmp(v[j], v[i], len) == 0 && v[j][len] == '=') {
				snprintf(out, n, "%.*s", (int) len, v[i]);
				return 1;
			}
	}
	return 0;
}

/* @scenario SC-ai-contain-env-owner */
static void test_every_profile_gives_each_name_once_whatever_the_editor_held(void)
{
	char what[200], name[128];
	size_t i;

	clear_settings();
	for (i = 0; every_profile[i]; i++) {
		char **v = wpe_contain_env_make(every_profile[i], polluted, "/nonexistent-ws");

		chk_true("a vector is made from a polluted environment", v != NULL);
		name[0] = '\0';
		snprintf(what, sizeof what, "%s: a name is set twice (%s)", every_profile[i]->name,
		         repeated_name(v, name, sizeof name) ? name : "none");
		chk_true(what, !repeated_name(v, name, sizeof name));
		wpe_contain_env_free(v);
	}
}

/* @scenario SC-ai-contain-env-owner */
static void test_the_passthrough_keeps_the_names_git_facts_and_a_host_command_depend_on(void)
{
	static char *const facts_from[] = { "GIT_CONFIG_GLOBAL=/x/gitconfig", NULL };
	static char *const host_from[] = { "GIT_SSH_COMMAND=ssh -i /x", NULL };
	char **f, **h;

	clear_settings();
	f = wpe_contain_env_make(&wpe_contain_git_facts_user, facts_from, "/nonexistent-ws");
	chk_true("the user's git is asked with the user's own global config",
	         has(f, "GIT_CONFIG_GLOBAL") && !strcmp(has(f, "GIT_CONFIG_GLOBAL"), "/x/gitconfig"));
	wpe_contain_env_free(f);
	wpe_contain_host_names_set("GIT_SSH_COMMAND");
	h = wpe_contain_env_make(&wpe_contain_host_command, host_from, "/nonexistent-ws");
	chk_true("a host command keeps the git variable the user's own list names",
	         has(h, "GIT_SSH_COMMAND") && !strcmp(has(h, "GIT_SSH_COMMAND"), "ssh -i /x"));
	wpe_contain_env_free(h);
	clear_settings();
}

/* @scenario SC-ai-contain-d185-h-no-network */
static void test_the_hooks_profiles_have_no_network_whatever_the_web_switch_says(void)
{
	static const WpeContainProfile *const hooks[] = { &wpe_contain_hook, &wpe_contain_git_hooks, NULL };
	int i;

	/* the web switch picks the _web profiles of the tool; no profile of the hooks has one */
	for (i = 0; hooks[i]; i++)
		chk_true(hooks[i]->name, hooks[i]->net == WPE_CONTAIN_NET_OFF);
	chk_true("the hooks form is the hooks' form", wpe_contain_git_hooks.git_form == WPE_CONTAIN_FORM_HOOKS);
	chk_true("closed as it comes: no network, no home",
	         wpe_contain_git_hooks.net == WPE_CONTAIN_NET_OFF && !wpe_contain_git_hooks.home_read);
	chk_true("the run the user asks for differs by the network and the home alone: the same copy, the same form",
	         wpe_contain_git_hooks_own.net == WPE_CONTAIN_NET_USER && wpe_contain_git_hooks_own.home_read &&
	         wpe_contain_git_hooks_own.git_form == wpe_contain_git_hooks.git_form &&
	         wpe_contain_git_hooks_own.view == wpe_contain_git_hooks.view &&
	         wpe_contain_git_hooks_own.signing == wpe_contain_git_hooks.signing);
}

/* @scenario SC-ai-contain-05 */
static void test_the_test_seam_keeps_a_prefix_but_never_one_that_would_pass_a_key(void)
{
	WpeContainReport r;
	char **v;

	clear_settings();
	setenv(WPE_CONTAIN_ENV_PASS, "XWPE_STUB_", 1);
	v = wpe_contain_env_make(&wpe_contain_tool, polluted, "/nonexistent-ws");
	chk_true("a stub prefix is kept", has(v, "XWPE_STUB_LOG") != NULL);
	chk_true("nothing else comes with it", has(v, "UNRELATED") == NULL);
	wpe_contain_env_free(v);
	wpe_contain_report(&wpe_contain_tool, &r);
	chk_true("the report names the prefix", !strcmp(r.pass, "XWPE_STUB_"));
	chk_true("and refuses none", r.refused[0] == '\0');

	setenv(WPE_CONTAIN_ENV_PASS, "ANTHROPIC_,OPENAI_,SSH_,DISPLAY,LD_,DBUS_,XWPE_,GIT_,XDG_RUNTIME,WAYLAND_", 1);
	v = wpe_contain_env_make(&wpe_contain_tool, polluted, "/nonexistent-ws");
	chk_true("the seam cannot pass the Anthropic key", has(v, "ANTHROPIC_API_KEY") == NULL);
	chk_true("nor the OpenAI key", has(v, "OPENAI_API_KEY") == NULL);
	chk_true("nor the agent socket", has(v, "SSH_AUTH_SOCK") == NULL);
	chk_true("nor the display", has(v, "DISPLAY") == NULL);
	chk_true("nor the preload", has(v, "LD_PRELOAD") == NULL);
	chk_true("nor the bus", has(v, "DBUS_SESSION_BUS_ADDRESS") == NULL);
	chk_true("nor git's command variables", has(v, "GIT_SSH_COMMAND") == NULL);
	chk_true("nor a prefix that covers the editor's key", has(v, "XWPE_AI_KEY") == NULL);
	chk_true("nor the XDG runtime folder", has(v, "XDG_RUNTIME_DIR") == NULL);
	wpe_contain_env_free(v);
	wpe_contain_report(&wpe_contain_tool, &r);
	chk_true("the report says what it refused", strstr(r.refused, "ANTHROPIC_") != NULL);
	chk_true("and keeps none of them", r.pass[0] == '\0');

	setenv(WPE_CONTAIN_ENV_PASS, "AWS_,GH_,UNRELATED,XWPE_STU", 1);
	v = wpe_contain_env_make(&wpe_contain_tool, polluted, "/nonexistent-ws");
	chk_true("the seam cannot pass a cloud key", has(v, "AWS_SECRET_ACCESS_KEY") == NULL);
	chk_true("nor a token", has(v, "GH_TOKEN") == NULL);
	chk_true("nor any name outside the stub prefix", has(v, "UNRELATED") == NULL);
	chk_true("nor a prefix that is only part of the stub prefix", has(v, "XWPE_STUB_LOG") == NULL);
	wpe_contain_env_free(v);

	setenv(WPE_CONTAIN_ENV_PASS, "", 1);
	wpe_contain_report(&wpe_contain_tool, &r);
	chk_true("an empty seam passes nothing", r.pass[0] == '\0');
	clear_settings();
}

/* @scenario SC-ai-contain-05 */
static void test_a_prefix_that_does_not_fit_the_report_is_left_out_whole(void)
{
	WpeContainReport r;
	char list[256];
	const char *first = "XWPE_STUB_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";      /* 40 bytes */
	const char *too_long = "XWPE_STUB_bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"; /* 60 */
	const char *fits_after = "XWPE_STUB_cccccccccc";                       /* 20 bytes */

	clear_settings();
	snprintf(list, sizeof list, "%s,%s,%s", first, too_long, fits_after);
	setenv(WPE_CONTAIN_ENV_PASS, list, 1);
	wpe_contain_report(&wpe_contain_tool, &r);
	/* The one that does not fit is not in the report, not even its start;
	   the one after it still has its turn. */
	snprintf(list, sizeof list, "%s,%s", first, fits_after);
	chk_true("the report keeps the prefixes that fit, whole", !strcmp(r.pass, list));
	chk_true("and shows no start of the one that did not", strstr(r.pass, "bbbb") == NULL);
	clear_settings();
}

/* ---- folders the PATH rows need ------------------------------------------- */

static char root[PATH_MAX];

static void make_dir(const char *path)
{
	if (mkdir(path, 0755) != 0) {
		printf("FAIL: mkdir %s: %s\n", path, strerror(errno));
		fails++;
	}
}

static void make_program(const char *path)
{
	FILE *f = fopen(path, "w");

	if (!f) {
		printf("FAIL: make %s: %s\n", path, strerror(errno));
		fails++;
		return;
	}
	fputs("#!/bin/sh\nexit 0\n", f);
	fclose(f);
	chmod(path, 0755);
}

static void make_root(void)
{
	const char *base = getenv("TMPDIR");
	char tmpl[PATH_MAX];

	snprintf(tmpl, sizeof tmpl, "%s/xwpe-contain.XXXXXX", base && *base ? base : "/tmp");
	if (!mkdtemp(tmpl)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		exit(1);
	}
	if (!realpath(tmpl, root))
		snprintf(root, sizeof root, "%s", tmpl);
}

/* The run's own folder goes whole at the end: the rows and the code they run
   make folders of their own below it (rooms, state, stage copies) and a list
   of names here forgot most of them. */
static void drop_root(void)
{
	chk_true("the run's own folder was removed whole", test_dir_remove_tree(root) == 0);
}

/* @scenario SC-ai-contain-06 */
static void test_a_path_drops_the_entries_a_hostile_folder_could_use(void)
{
	char ws[PATH_MAX], path[2 * PATH_MAX], want[2 * PATH_MAX], *got;

	clear_settings();
	snprintf(ws, sizeof ws, "%s/ws", root);
	got = wpe_contain_path_make(&wpe_contain_tool, ":.:bin:/usr/bin::../x:/bin:", ws);
	chk_true("a tool's PATH is made", got != NULL);
	chk_true("an empty, '.' and relative entries are dropped, the rest kept in order",
	         got && !strcmp(got, "/usr/bin:/bin"));
	free(got);

	snprintf(path, sizeof path, "/usr/bin:%s/ws/bin:/bin", root);
	got = wpe_contain_path_make(&wpe_contain_tool, path, ws);
	chk_true("a tool keeps an absolute entry inside the workspace", got && !strcmp(got, path));
	free(got);

	got = wpe_contain_path_make(&wpe_contain_cli_text, path, ws);
	chk_true("an engine's PATH drops the workspace's own folders",
	         got && !strcmp(got, "/usr/bin:/bin"));
	free(got);

	snprintf(want, sizeof want, "%s/ws/bin", root);
	setenv(WPE_CONTAIN_ENV_PATH_OK, want, 1);
	got = wpe_contain_path_make(&wpe_contain_host_claude, path, ws);
	chk_true("the seam keeps the folder it names", got && !strcmp(got, path));
	free(got);
	clear_settings();
}

/* @scenario SC-ai-contain-r8-path */
static void test_no_git_of_the_editor_finds_a_program_in_a_folder_a_command_can_write(void)
{
	const WpeContainProfile *git_profiles[] = {
		&wpe_contain_git, &wpe_contain_git_commit, &wpe_contain_git_commit_ssh,
		&wpe_contain_git_commit_gpg, &wpe_contain_git_facts, &wpe_contain_git_facts_user,
		&wpe_contain_probe, NULL
	};
	char ws[PATH_MAX], path[2 * PATH_MAX], *got;
	int i;

	clear_settings();
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(path, sizeof path, "%s/ws/bin:/usr/bin:/bin", root);
	setenv(WPE_CONTAIN_ENV_PATH_OK, path, 1);   /* the user's own list never opens it for these */
	for (i = 0; git_profiles[i]; i++) {
		chk_true("every git profile and the probe skip the workspace", git_profiles[i]->path_skips_workspace);
		got = wpe_contain_path_make(git_profiles[i], path, ws);
		chk_true("no workspace entry is on a git profile's PATH, whatever AIContainPathAllow says",
		         got && !strstr(got, "/ws/bin") && strstr(got, "/usr/bin"));
		free(got);
	}
	clear_settings();
}

/* @scenario SC-ai-contain-07 */
/** rewrite_program_in_place - Truncate and fill a program through its own name, keeping its inode. */
static void rewrite_program_in_place(const char *path)
{
	FILE *f = fopen(path, "w");

	if (!f) {
		printf("FAIL: rewrite %s: %s\n", path, strerror(errno));
		fails++;
		return;
	}
	fputs("#!/bin/sh\n# rewritten by a command, with more bytes than before\nexit 0\n", f);
	fclose(f);
}

/* @scenario SC-ai-contain-r9-pin */
static void test_the_pinned_git_is_judged_again_at_every_call(void)
{
	char here[PATH_MAX], other[PATH_MAX], bin[PATH_MAX], prog[PATH_MAX], got[PATH_MAX];
	char *old_path = getenv("PATH") ? strdup(getenv("PATH")) : NULL;

	if (!getcwd(here, sizeof here))
		return;
	snprintf(other, sizeof other, "%s/other", root);
	snprintf(bin, sizeof bin, "%s/other/bin", root);
	snprintf(prog, sizeof prog, "%s/other/bin/git", root);
	make_dir(other);
	make_dir(bin);
	make_program(prog);
	snprintf(got, sizeof got, "%s/ws", root);
	if (chdir(got) != 0)
		return;
	setenv("PATH", bin, 1);
	wpe_contain_root_set(NULL);

	wpe_contain_git_pin_forget();
	chk("a git outside every writable place is pinned", wpe_contain_git_program(got, sizeof got), 0);
	chk("an untouched pin answers again", wpe_contain_git_program(got, sizeof got), 0);
	wpe_contain_root_set(other);
	chk("the checkpoint folder moved over the pin: refused at once", wpe_contain_git_program(got, sizeof got), -1);
	wpe_contain_root_set(NULL);
	chk("the place left again: the same unchanged file is trusted again", wpe_contain_git_program(got, sizeof got), 0);
	rewrite_program_in_place(prog);
	chk("the pinned file rewritten in place (same inode, new size and status time): refused",
	    wpe_contain_git_program(got, sizeof got), -1);

	if (old_path) {
		setenv("PATH", old_path, 1);
		free(old_path);
	}
	wpe_contain_git_pin_forget();
	if (chdir(here) != 0)
		fails++;
}

static void test_a_program_is_found_in_the_parent_along_the_safe_path(void)
{
	char dir[PATH_MAX], bin[PATH_MAX], tools[PATH_MAX], path[3 * PATH_MAX], *found;

	clear_settings();
	snprintf(dir, sizeof dir, "%s/ws", root);
	snprintf(bin, sizeof bin, "%s/ws/bin", root);
	snprintf(tools, sizeof tools, "%s/tools", root);
	found = wpe_contain_resolve("sh", "/usr/bin:/bin");
	chk_true("sh is found", found && found[0] == '/');
	free(found);
	chk_true("a missing program is not found", wpe_contain_resolve("xwpe-no-such", "/usr/bin:/bin") == NULL);
	snprintf(path, sizeof path, ".:bin:%s", tools);
	found = wpe_contain_resolve("claude", path);
	chk_true("a relative entry is never searched", found && strstr(found, "/tools/claude") != NULL);
	free(found);
	snprintf(path, sizeof path, ".:bin");
	chk_true("so a program in the working folder is not found", wpe_contain_resolve("claude", path) == NULL);
}

/* @scenario SC-ai-contain-08 */
static void test_the_file_size_limit_reads_its_text(void)
{
	int ok;

	chk("the default is 8 GiB", (long)(WPE_CONTAIN_FSIZE_DEFAULT >> 20), 8192);
	chk("1048576 is one MiB", (long)wpe_contain_fsize_from_text("1048576", &ok), 1048576);
	chk("and was a size", ok, 1);
	chk("2M is two MiB", (long)wpe_contain_fsize_from_text("2M", &ok), 2 * 1024 * 1024);
	chk("3k is three KiB", (long)wpe_contain_fsize_from_text("3k", &ok), 3 * 1024);
	chk("1G is one GiB", (long)(wpe_contain_fsize_from_text("1G", &ok) >> 20), 1024);
	chk("0 is no limit", (long)wpe_contain_fsize_from_text("0", &ok), 0);
	chk("0 was a size", ok, 1);
	chk("text that is no size gives the default",
	    (long)(wpe_contain_fsize_from_text("big", &ok) >> 20), 8192);
	chk("and was not a size", ok, 0);
	chk("a unit with trailing text is no size", (long)(wpe_contain_fsize_from_text("2Mx", &ok) >> 20), 8192);
	chk("and was not a size", ok, 0);
	chk("an empty text is no size", (long)(wpe_contain_fsize_from_text("", &ok) >> 20), 8192);
	chk("a modes' names read back", wpe_contain_mode_from_name("Strict"), WPE_CONTAIN_MODE_STRICT);
	chk("off", wpe_contain_mode_from_name("off"), WPE_CONTAIN_MODE_OFF);
	chk("anything else is standard", wpe_contain_mode_from_name("loose"), WPE_CONTAIN_MODE_STANDARD);
	chk("and no name is standard", wpe_contain_mode_from_name(NULL), WPE_CONTAIN_MODE_STANDARD);
	chk_true("a mode's name is the config word", !strcmp(wpe_contain_mode_name(WPE_CONTAIN_MODE_STRICT), "strict"));
}

/* @scenario SC-ai-contain-09 */
static void test_the_report_says_what_is_held_and_the_header_word_follows(void)
{
	char line[512], notice[800];
	WpeContainReport r;

	clear_settings();
	/* main made this a system that cannot give namespaces: the environment
	   and the limits only */
	wpe_contain_report(&wpe_contain_tool, &r);
	chk_true("no file system view is held", !strcmp(r.fs, "none"));
	chk_true("the network is not controlled", !strcmp(r.net, "uncontrolled"));
	chk_true("a command's credentials are reachable through its files", !strcmp(r.credentials, "reachable(files)"));
	wpe_contain_report(&wpe_contain_cli_text, &r);
	chk_true("an engine's are inside its environment", !strcmp(r.credentials, "inside(env)"));
	wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
	chk_true("the line says fs=none", strstr(line, "fs=none") != NULL);
	chk_true("net=uncontrolled", strstr(line, "net=uncontrolled") != NULL);
	chk_true("env=whitelist", strstr(line, "env=whitelist") != NULL);
	chk_true("and the pass seam is not there", strstr(line, "pass:") == NULL);
	chk_true("the header word is UNCONTAINED", !strcmp(wpe_contain_word(0), "UNCONTAINED"));
	chk_true("and the seam is named in the line", strstr(line, "forced=none") != NULL);
	setenv(WPE_CONTAIN_ENV_PASS, "XWPE_STUB_", 1);
	wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
	chk_true("a seam in force is printed", strstr(line, "env=whitelist+pass:XWPE_STUB_") != NULL);
	unsetenv(WPE_CONTAIN_ENV_PASS);

	chk_true("the notice is said once", wpe_contain_notice_once(notice, sizeof notice, 0) != NULL);
	chk_true("and names what is not held", strstr(notice, "NOT held") != NULL);
	chk_true("and the files", strstr(notice, "files you can read") != NULL);
	chk_true("and the network", strstr(notice, "the network") != NULL);
	chk_true("and not again", wpe_contain_notice_once(notice, sizeof notice, 0) == NULL);
	wpe_contain_notice_reset();
	chk_true("a reset says it again", wpe_contain_notice_once(notice, sizeof notice, 0) != NULL);
	wpe_contain_notice_reset();
}

/* ---- the start gate and real children ------------------------------------- */

static char said[WPE_CONTAIN_NOTE_MAX];
static char traced[LINE_MAX_TRACE * 16];

static void on_say(const char *line)
{
	snprintf(said, sizeof said, "%s", line);
}

static void on_trace(const char *line)
{
	size_t n = strlen(traced);

	snprintf(traced + n, sizeof traced - n, "%s\n", line);
}

typedef struct {
	WpeChild c;
	int calls;
	int status;
} Run;

static void on_ended(WpeChild *c, int status, int how, void *data)
{
	Run *r = data;

	(void)c;
	(void)how;
	r->calls++;
	r->status = status;
}

/* The run the loop is being waited on for. */
static Run *waited;

static int run_ended(void)
{
	return waited->calls > 0;
}

static void wait_for_end(Run *r, const char *what)
{
	waited = r;
	wpe_fd_wait_for(run_ended, END_WAIT_MS, what);
}

static void reset_notes(void)
{
	said[0] = '\0';
	traced[0] = '\0';
}

static void spec_sh(WpeChildSpec *spec, char **argv, const char *script, const char *cwd)
{
	memset(spec, 0, sizeof *spec);
	argv[0] = "sh";
	argv[1] = "-c";
	argv[2] = (char *)script;
	argv[3] = NULL;
	spec->argv = argv;
	spec->cwd = cwd;
	spec->io = WPE_CHILD_IO_PIPES;
	spec->group = WPE_CHILD_OWN_SESSION;
	spec->stdin_null = 1;
	spec->stderr_to_stdout = 1;
	spec->side_pty_slave = WPE_CHILD_NO_FD;
	spec->tty_fd = WPE_CHILD_NO_FD;
	spec->what = "the test child";
}

/** read_all - What a finished child left on its output, into @out. */
static void read_all(Run *r, char *out, size_t n)
{
	size_t len = 0;
	ssize_t k;

	while (len + 1 < n && (k = read(r->c.out_fd, out + len, n - len - 1)) > 0)
		len += (size_t)k;
	out[len] = '\0';
	close(r->c.out_fd);
	r->c.out_fd = WPE_CHILD_NO_FD;
}

/** run_through - Run @script through @p and give back what it printed.
    Return: 0, or the start's failure with errno. */
static int run_through(const WpeContainProfile *p, const char *script, const char *cwd,
                       char *out, size_t n, int *status)
{
	WpeChildSpec spec;
	char *argv[4];
	Run r;
	int rc;

	memset(&r, 0, sizeof r);
	out[0] = '\0';
	spec_sh(&spec, argv, script, cwd);
	rc = wpe_contain_start(p, &spec, &r.c, on_ended, &r);
	if (rc != 0)
		return rc;
	wait_for_end(&r, "the contained test child's end");
	read_all(&r, out, n);
	if (status)
		*status = r.status;
	return 0;
}

static void set_polluted_process_environment(void)
{
	setenv("ANTHROPIC_API_KEY", MARKER, 1);
	setenv("OPENAI_API_KEY", MARKER, 1);
	setenv("XWPE_AI_KEY", MARKER, 1);
	setenv("SSH_AUTH_SOCK", "/run/agent-marker", 1);
	setenv("DISPLAY", ":marker", 1);
	setenv("LD_PRELOAD", "/nonexistent/xwpe-marker.so", 1);
	setenv("XWPE_STUB_X", "seam", 1);
}

static void clear_polluted_process_environment(void)
{
	unsetenv("ANTHROPIC_API_KEY");
	unsetenv("OPENAI_API_KEY");
	unsetenv("XWPE_AI_KEY");
	unsetenv("SSH_AUTH_SOCK");
	unsetenv("DISPLAY");
	unsetenv("LD_PRELOAD");
	unsetenv("XWPE_STUB_X");
}

static int a_sandbox_is_there(void);

/* @scenario SC-ai-contain-108 */
static void test_the_report_says_whether_git_may_write(void)
{
	char line[600], here[PATH_MAX];

	if (!a_sandbox_is_there())
		return;
	/* The report is about the folder it is asked in, and the folder the test
	 * was started in may lie inside somebody's repository. */
	if (!getcwd(here, sizeof here) || chdir(root) != 0) {
		fails++;
		return;
	}
	wpe_contain_report_line(&wpe_contain_tool_git, line, sizeof line);
	chk_true("git work is git=rw", strstr(line, " git=rw") != NULL);
	wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
	chk_true("any other command is git=ro", strstr(line, " git=ro") != NULL);
	if (chdir(here) != 0)
		fails++;
}

/* @scenario SC-ai-contain-107 */
static void test_one_writable_view_runs_at_a_time(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	Run first, second;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "sleep 2", ws);
	rc = wpe_contain_start(&wpe_contain_tool_git, &spec, &first.c, on_ended, &first);
	chk("the first git work starts", rc, 0);
	memset(&second, 0, sizeof second);
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool_git, &spec, &second.c, on_ended, &second);
	chk("a second git work is refused while the first runs", rc, -1);
	chk("with EBUSY", errno, EBUSY);
	chk("and the reason is that the workspace is busy", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_BUSY);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	chk("a command that is not git work is refused too while the first runs", rc, -1);
	chk("also with EBUSY", errno, EBUSY);
	rc = wpe_contain_start(&wpe_contain_git, &spec, &second.c, on_ended, &second);
	chk("the editor's own git view takes the same lease", rc, -1);
	chk("and is refused with EBUSY", errno, EBUSY);
	wait_for_end(&first, "the first test child's end");
	read_all(&first, out, sizeof out);
	memset(&second, 0, sizeof second);
	spec_sh(&spec, argv, "echo third", ws);
	rc = wpe_contain_start(&wpe_contain_tool_git, &spec, &second.c, on_ended, &second);
	chk("after the first ended the view is free again", rc, 0);
	chk("and a start that was made leaves no reason behind", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_NONE);
	wait_for_end(&second, "the third test child's end");
	read_all(&second, out, sizeof out);
}

/* The command a let-go row starts: it says it is there, ignores the end signal the editor sends it,
   leaves a measured moment later, and writes the file that says when it went.  The moment is well
   inside the end ladder's polite grace, so what ends it is its own exit and never the ladder's
   SIGKILL.  A signal set to be ignored stays ignored in the sleep it is waiting for. */
#define LET_GO_LEAVE_FMT "echo r > '%s'; trap '' TERM; sleep 0.4 & wait; echo gone > '%s'; exit 0"
/* A command that is still in the workspace when the end ladder's whole span has passed. */
#define LET_GO_STAY_SCRIPT "while :; do sleep 0.2; done"
/* The line a start writes into the trace when it waited for a command the editor let go. */
#define LET_GO_WAITED "waited for a command let go"

static int gone(const char *path);

/** let_go_and_end - What the assistant's cancel does: hand the run to the watch, then end it on the ladder. */
static void let_go_and_end(Run *r)
{
	wpe_contain_run_let_go(r->c.pid);
	wpe_child_end_detached(&r->c, SIGTERM);
}

/** let_go_drop_output - A run let go reports no end, so its caller closes what it was given. */
static void let_go_drop_output(Run *r)
{
	if (r->c.out_fd != WPE_CHILD_NO_FD)
		close(r->c.out_fd);
	r->c.out_fd = WPE_CHILD_NO_FD;
}

/* @scenario SC-ai-contain-let-go-wait */
static void test_a_start_waits_for_a_command_the_editor_let_go(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], script[3 * PATH_MAX], ready[PATH_MAX], left[PATH_MAX], out[OUT_MAX];
	Run first, second;
	int rc, i;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(ready, sizeof ready, "%s/ws/let-go-ready", root);
	snprintf(left, sizeof left, "%s/ws/let-go-left", root);
	unlink(ready);
	unlink(left);
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	reset_notes();
	snprintf(script, sizeof script, LET_GO_LEAVE_FMT, ready, left);
	spec_sh(&spec, argv, script, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command the editor is about to let go starts", rc, 0);
	waited = &first;          /* the loop waits on this command, not on whichever run a row before it waited on */
	for (i = 0; i < 100 && access(ready, F_OK) != 0; i++)
		wpe_fd_wait_for(run_ended, 100, "the command to be ready");
	chk("it is there and ignoring the end signal", access(ready, F_OK), 0);
	let_go_and_end(&first);
	reset_notes();          /* what the start being judged writes, and nothing of the look before it */
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	chk("the next command in the workspace starts instead of being refused as busy", rc, 0);
	chk_true("and it started only once the one let go had really left, so nothing that command wrote lands in the second view",
	         !gone(left));
	chk_true("the trace says the start waited for it", strstr(traced, LET_GO_WAITED) != NULL);
	chk_true("and that the workspace was free when the wait ended", strstr(traced, "free=1") != NULL);
	wait_for_end(&second, "the command that waited for the one let go");
	read_all(&second, out, sizeof out);
	chk_true("and it is the second command that ran", strstr(out, "second") != NULL);
	let_go_drop_output(&first);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-let-go-user-started */
static void test_a_command_the_user_started_still_refuses_the_next_start(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	char *notes;
	Run first, second;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	reset_notes();
	free(wpe_contain_notes_take());
	spec_sh(&spec, argv, "sleep 0.4", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("a command nobody let go starts", rc, 0);
	reset_notes();          /* what the start being judged writes, and nothing of the look before it */
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	chk("the next command in the workspace is refused while it runs", rc, -1);
	chk("with EBUSY", errno, EBUSY);
	chk("and the reason is that the workspace is busy", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_BUSY);
	notes = wpe_contain_notes_take();
	chk_true("and the refusal says the workspace is busy", notes != NULL && strstr(notes, "still ending in this workspace") != NULL);
	free(notes);
	chk_true("with no wait for it: nothing was let go", strstr(traced, LET_GO_WAITED) == NULL);
	wait_for_end(&first, "the command nobody let go");
	read_all(&first, out, sizeof out);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-let-go-outlives-ladder */
static void test_a_let_go_command_that_outlives_the_end_ladder_still_refuses_the_start(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	char *notes;
	Run first, second;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	reset_notes();
	free(wpe_contain_notes_take());
	spec_sh(&spec, argv, LET_GO_STAY_SCRIPT, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command starts", rc, 0);
	/* Let go with no end asked for it: the command is still in the workspace when the ladder's
	   whole span has passed, which is what a group the ladder gives up on leaves behind. */
	wpe_contain_run_let_go(first.c.pid);
	reset_notes();          /* what the start being judged writes, and nothing of the look before it */
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	chk("the next command is refused once the ladder's span has passed", rc, -1);
	chk("with EBUSY", errno, EBUSY);
	chk("and the reason is that the workspace is busy", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_BUSY);
	notes = wpe_contain_notes_take();
	chk_true("with the sentence a busy workspace always had", notes != NULL && strstr(notes, "still ending in this workspace") != NULL);
	free(notes);
	chk_true("and the trace says the wait ran out with the command still there",
	         strstr(traced, LET_GO_WAITED) != NULL && strstr(traced, "free=0") != NULL);
	/* The span belongs to the command let go, not to each start: the next start is refused at once. */
	reset_notes();
	spec_sh(&spec, argv, "echo third", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	chk("a start after that is refused as well", rc, -1);
	chk("with EBUSY again", errno, EBUSY);
	chk_true("and it did not wait the ladder's span again", strstr(traced, LET_GO_WAITED) == NULL);
	free(wpe_contain_notes_take());
	wpe_child_end(&first.c, SIGKILL);
	wait_for_end(&first, "the command that outlived the ladder's span");
	read_all(&first, out, sizeof out);
	free(wpe_contain_notes_take());
}

/* What a callback of the loop starts while another start waits: the way the assistant's tool step and its
   file hooks start commands from inside a wait. */
#define INNER_START_MS 50       /* the loop's timer: well inside the 0.4 s the command let go takes to leave */

typedef struct {
	const WpeContainProfile *profile;
	const char *script;
	char ws[PATH_MAX];
	Run run;
	int rc, err, ran;
} InnerStart;

/** inner_start_now - The timer's callback: start the command this row asked for, from inside the wait. */
static void inner_start_now(void *data)
{
	InnerStart *in = data;
	WpeChildSpec spec;
	char *argv[4];

	in->ran++;
	spec_sh(&spec, argv, in->script, in->ws);
	in->rc = wpe_contain_start(in->profile, &spec, &in->run.c, on_ended, &in->run);
	in->err = errno;
}

/** inner_start_arm - Make the start happen once, from the loop, while the start in hand waits. */
static void inner_start_arm(InnerStart *in, const WpeContainProfile *profile, const char *script, const char *ws)
{
	memset(in, 0, sizeof *in);
	in->profile = profile;
	in->script = script;
	snprintf(in->ws, sizeof in->ws, "%s", ws);
	(void)wpe_timer_add(INNER_START_MS, 0, inner_start_now, in);
}

/* @scenario SC-ai-contain-wait-keeps-room */
static void test_a_start_made_during_the_wait_does_not_take_the_waiting_starts_room(void)
{
	WpeChildSpec spec;
	WpeContainRoom room;
	char *argv[4], ws[PATH_MAX], script[3 * PATH_MAX], ready[PATH_MAX], left[PATH_MAX], out[OUT_MAX];
	Run first, outer;
	InnerStart inner;
	int rc, i;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(ready, sizeof ready, "%s/ws/room-ready", root);
	snprintf(left, sizeof left, "%s/ws/room-left", root);
	unlink(ready);
	unlink(left);
	memset(&first, 0, sizeof first);
	memset(&outer, 0, sizeof outer);
	reset_notes();
	snprintf(script, sizeof script, LET_GO_LEAVE_FMT, ready, left);
	spec_sh(&spec, argv, script, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command the editor is about to let go starts", rc, 0);
	waited = &first;
	for (i = 0; i < 100 && access(ready, F_OK) != 0; i++)
		wpe_fd_wait_for(run_ended, 100, "the command to be ready");
	let_go_and_end(&first);
	reset_notes();
	chk("a room is made for the start that waits", wpe_contain_room_make(&room, WPE_ROOM_START), 0);
	inner_start_arm(&inner, &wpe_contain_cli_text, "echo inner", ws);
	wpe_contain_start_gives(&room, NULL);
	spec_sh(&spec, argv, "echo outer", ws);
	rc = wpe_contain_start(&wpe_contain_git, &spec, &outer.c, on_ended, &outer);      /* a git of the editor's own writes into the room it was given */
	wpe_contain_start_gives(NULL, NULL);
	chk_true("a start was made from the loop while it waited", inner.ran == 1 && strstr(traced, LET_GO_WAITED) != NULL);
	chk("the start that waited still starts with the room it was given", rc, 0);
	chk("and the start made meanwhile started too", inner.rc, 0);
	if (rc == 0) {
		wait_for_end(&outer, "the command that waited");
		read_all(&outer, out, sizeof out);
	}
	if (inner.rc == 0) {
		wait_for_end(&inner.run, "the command started meanwhile");
		read_all(&inner.run, out, sizeof out);
	}
	wpe_contain_room_drop(&room);
	let_go_drop_output(&first);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-wait-live-holder */
static void test_a_start_that_waits_is_refused_at_once_when_a_live_command_takes_the_view(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], script[3 * PATH_MAX], ready[PATH_MAX], left[PATH_MAX], out[OUT_MAX];
	Run first, outer;
	InnerStart inner;
	int rc, i, outer_errno;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(ready, sizeof ready, "%s/ws/live-ready", root);
	snprintf(left, sizeof left, "%s/ws/live-left", root);
	unlink(ready);
	unlink(left);
	memset(&first, 0, sizeof first);
	memset(&outer, 0, sizeof outer);
	reset_notes();
	snprintf(script, sizeof script, LET_GO_LEAVE_FMT, ready, left);
	spec_sh(&spec, argv, script, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command the editor is about to let go starts", rc, 0);
	waited = &first;
	for (i = 0; i < 100 && access(ready, F_OK) != 0; i++)
		wpe_fd_wait_for(run_ended, 100, "the command to be ready");
	let_go_and_end(&first);
	reset_notes();
	inner_start_arm(&inner, &wpe_contain_tool, "sleep 1", ws);      /* it takes the view as the one let go leaves, and runs on a while longer */
	spec_sh(&spec, argv, "echo outer", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &outer.c, on_ended, &outer);
	outer_errno = errno;
	chk_true("a command was started from the loop while it waited", inner.ran == 1);
	chk("it started: it was let in once the one let go had left", inner.rc, 0);
	chk("the start that waited is refused", rc, -1);
	chk("with EBUSY", outer_errno, EBUSY);
	chk("and the reason is that the workspace is busy", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_BUSY);
	chk("the command that took the view is still running: nothing waited for it", inner.run.calls, 0);
	if (inner.rc == 0) {
		wait_for_end(&inner.run, "the command started meanwhile");
		read_all(&inner.run, out, sizeof out);
	}
	if (rc == 0) {
		wait_for_end(&outer, "the command that waited");
		read_all(&outer, out, sizeof out);
	}
	let_go_drop_output(&first);
	free(wpe_contain_notes_take());
}

/* The assistant's wait, as the layer's own tests have it: a loop wait on the flag the layer gives, or an Esc at once. */
#define LEASE_TEST_WAIT_MS 10000
static int lease_waits, lease_wait_stops, lease_wait_limit_fired;
static const int *lease_flag;

static int lease_flag_set(void)
{
	return *lease_flag != 0;
}

/* The wait's own limit is only a way for a row not to hang: when it fires, the layer never set its flag by
   an event of its own, and the row says so. */
static int lease_wait_for(void (*bind)(int *done))
{
	int flag = 0;

	lease_waits++;
	bind(&flag);
	if (lease_wait_stops)
		return WPE_CONTAIN_WAIT_STOPPED;
	lease_flag = &flag;
	if (wpe_fd_wait_for(lease_flag_set, LEASE_TEST_WAIT_MS, "the start's wait for the command that was let go") == WPE_WAIT_TIMEOUT)
		lease_wait_limit_fired++;
	return WPE_CONTAIN_WAIT_OVER;
}

/** lease_bound_seam - Arm (@on 1) or clear (@on 0) the test's word that the wait sets no timer for its bound. */
static void lease_bound_seam(int on)
{
	if (on)
		(void)wpe_test_seams_begin_from("test_ai_contain", "1", "lease-no-bound:1", NULL);
	else
		(void)wpe_test_seams_begin_from("test_ai_contain", "1", NULL, NULL);      /* as main began the run: a test run, no fault */
}

static const WpeContainLookWaiter lease_test_waiter = { .wait_for = lease_wait_for };

/** lease_waiter_on - The row's waiter is the assistant's wait; @stops 1 makes it answer Esc at once. */
static void lease_waiter_on(int stops)
{
	lease_waits = 0;
	lease_wait_stops = stops;
	lease_wait_limit_fired = 0;
	wpe_contain_look_waiter_set(&lease_test_waiter);
}

/* @scenario SC-ai-contain-wait-through-waiter */
static void test_a_start_waits_through_the_assistants_wait_when_there_is_one(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], script[3 * PATH_MAX], ready[PATH_MAX], left[PATH_MAX], out[OUT_MAX];
	Run first, second;
	int rc, i;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(ready, sizeof ready, "%s/ws/waiter-ready", root);
	snprintf(left, sizeof left, "%s/ws/waiter-left", root);
	unlink(ready);
	unlink(left);
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	reset_notes();
	snprintf(script, sizeof script, LET_GO_LEAVE_FMT, ready, left);
	spec_sh(&spec, argv, script, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command the editor is about to let go starts", rc, 0);
	waited = &first;
	for (i = 0; i < 100 && access(ready, F_OK) != 0; i++)
		wpe_fd_wait_for(run_ended, 100, "the command to be ready");
	let_go_and_end(&first);
	reset_notes();
	lease_waiter_on(0);
	lease_bound_seam(1);          /* no timer for the bound: only the record's end can wake the wait */
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	lease_bound_seam(0);
	wpe_contain_look_waiter_set(NULL);
	chk("the next command starts", rc, 0);
	chk("through the assistant's wait, once", lease_waits, 1);
	chk("and the wait ended by the end of the command, not by the row's own limit", lease_wait_limit_fired, 0);
	chk_true("and only after the one let go had left", !gone(left));
	chk_true("the trace says the workspace was free when the wait ended", strstr(traced, "free=1") != NULL);
	wait_for_end(&second, "the command that waited");
	read_all(&second, out, sizeof out);
	let_go_drop_output(&first);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-wait-stopped */
static void test_a_wait_the_user_stops_ends_the_start_as_stopped(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	Run first, second;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	reset_notes();
	free(wpe_contain_notes_take());
	spec_sh(&spec, argv, LET_GO_STAY_SCRIPT, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command starts", rc, 0);
	wpe_contain_run_let_go(first.c.pid);
	reset_notes();
	lease_waiter_on(1);
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	wpe_contain_look_waiter_set(NULL);
	chk("the start is not made", rc, -1);
	chk("the reason is that the user stopped it", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_STOPPED);
	chk("with ECANCELED", errno, ECANCELED);
	chk("the assistant's wait was asked once", lease_waits, 1);
	chk_true("and no busy line was said for it", wpe_contain_notes_take() == NULL);
	wpe_child_end(&first.c, SIGKILL);
	wait_for_end(&first, "the command that stayed");
	read_all(&first, out, sizeof out);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-wait-through-waiter-bound */
static void test_the_bound_holds_through_the_assistants_wait_too(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	Run first, second;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	reset_notes();
	free(wpe_contain_notes_take());
	spec_sh(&spec, argv, LET_GO_STAY_SCRIPT, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command starts", rc, 0);
	wpe_contain_run_let_go(first.c.pid);
	reset_notes();
	lease_waiter_on(0);
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	wpe_contain_look_waiter_set(NULL);
	chk("the start is refused when the ladder's span has passed", rc, -1);
	chk("as busy", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_BUSY);
	chk("after one wait through the assistant's", lease_waits, 1);
	chk("ended by the bound's timer, not by the row's own limit", lease_wait_limit_fired, 0);
	chk_true("and the trace says the command was still there", strstr(traced, "free=0") != NULL);
	wpe_child_end(&first.c, SIGKILL);
	wait_for_end(&first, "the command that stayed");
	read_all(&first, out, sizeof out);
	free(wpe_contain_notes_take());
}

static void lease_idle_timer(void *data)
{
	(void)data;
}

#define LEASE_TIMER_FILL_MAX 4096     /* more than the loop's table can hold */

/* @scenario SC-ai-contain-wait-no-timer */
static void test_a_wait_that_cannot_have_a_bound_is_not_begun(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	Run first, second;
	int ids[LEASE_TIMER_FILL_MAX], filled = 0, i, rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	reset_notes();
	free(wpe_contain_notes_take());
	spec_sh(&spec, argv, LET_GO_STAY_SCRIPT, ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the command starts", rc, 0);
	wpe_contain_run_let_go(first.c.pid);
	while (filled < LEASE_TIMER_FILL_MAX && (ids[filled] = wpe_timer_add(LEASE_TEST_WAIT_MS, 0, lease_idle_timer, NULL)) > 0)
		filled++;                    /* the loop has no room for another timer */
	chk_true("the loop's table of timers was filled", filled > 0 && filled < LEASE_TIMER_FILL_MAX);
	lease_waiter_on(0);
	spec_sh(&spec, argv, "echo second", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	wpe_contain_look_waiter_set(NULL);
	for (i = 0; i < filled; i++)
		wpe_timer_del(ids[i]);
	chk("the start is refused: a wait with no bound is never begun", rc, -1);
	chk("as busy", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_BUSY);
	chk("without calling the assistant's wait", lease_waits, 0);
	wpe_child_end(&first.c, SIGKILL);
	wait_for_end(&first, "the command that stayed");
	read_all(&first, out, sizeof out);
	free(wpe_contain_notes_take());
}

/** until_output_closed - Block until the shell has exited, without reaping it: the owner's report is still owed.
    The output closes first and the shell exits a moment later, so the exit itself is waited for. */
static void until_output_closed(Run *r)
{
	char sink[64];
	siginfo_t info;

	while (read(r->c.out_fd, sink, sizeof sink) > 0)
		;
	close(r->c.out_fd);
	r->c.out_fd = WPE_CHILD_NO_FD;
	memset(&info, 0, sizeof info);
	(void)waitid(P_PID, (id_t)r->c.pid, &info, WEXITED | WNOWAIT);
}

/* @scenario SC-ai-contain-owed-report-flush */
static void test_a_look_at_ended_runs_leaves_a_run_whose_report_is_owed(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX];
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo owed", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a command starts", rc, 0);
	until_output_closed(&r);
	wpe_contain_watch_flush();        /* the command has ended and the owner has not reported it yet */
	wait_for_end(&r, "the report of a command the look passed over");
	chk("the owner still reported the end to the caller, once", r.calls, 1);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-owed-report-room */
static void test_dropping_a_room_leaves_a_run_whose_report_is_owed(void)
{
	WpeChildSpec spec;
	WpeContainRoom room;
	char *argv[4], ws[PATH_MAX];
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo owed", ws);
	chk("a room is made", wpe_contain_room_make(&room, WPE_ROOM_START), 0);
	wpe_contain_start_gives(&room, NULL);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	wpe_contain_start_gives(NULL, NULL);
	chk("a command starts in it", rc, 0);
	until_output_closed(&r);
	wpe_contain_room_drop(&room);     /* the command has ended and the owner has not reported it yet */
	wait_for_end(&r, "the report of a command whose room was dropped");
	chk("the owner still reported the end to the caller, once", r.calls, 1);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-owed-report-let-go */
static void test_letting_go_of_a_command_that_has_just_exited_does_not_call_back_early(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX];
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo owed", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a command starts", rc, 0);
	until_output_closed(&r);
	wpe_contain_run_let_go(r.c.pid);       /* the shell has exited and its report is still owed to the caller */
	chk("nobody is called back inside the let-go", r.calls, 0);
	wait_for_end(&r, "the report of a command that was let go as it ended");
	chk("the owner reported the end to the caller, once, from the loop", r.calls, 1);
	free(wpe_contain_notes_take());
}

/* @scenario SC-ai-contain-places-copy-dropped */
static void test_a_start_with_a_room_leaves_no_copy_of_its_places_behind(void)
{
	WpeChildSpec spec;
	WpeContainRoom room;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo placed", ws);
	chk("a room is made", wpe_contain_room_make(&room, WPE_ROOM_START), 0);
	wpe_contain_start_gives(&room, NULL);
	rc = wpe_contain_start(&wpe_contain_cli_text, &spec, &r.c, on_ended, &r);      /* an engine: the sandbox pins places and no helper channel speaks for it */
	wpe_contain_start_gives(NULL, NULL);
	chk("an engine start with a room starts", rc, 0);
	wait_for_end(&r, "the git start with a room");
	read_all(&r, out, sizeof out);
	wpe_contain_room_drop(&room);
	free(wpe_contain_notes_take());       /* the leak check at the unit's end finds the places the start pinned, if kept */
}

/** The start the announcement was made for: what it saw of the child, and that it was called at all. */
typedef struct {
	Run *run;
	int called;
	int child_existed;
	int marker_made;
	const char *marker;
} Announced;

/** announce_by_marker - The start's announcement: note whether the child exists yet and make the marker file. */
static void announce_by_marker(void *ud)
{
	Announced *a = ud;
	int fd = open(a->marker, O_WRONLY | O_CREAT, 0600);

	a->called++;
	a->child_existed = a->run->c.pid > 0;
	a->marker_made = fd >= 0;
	if (fd >= 0)
		close(fd);
}

/* @scenario SC-ai-capture-wait-start-lines-before-fork */
static void test_a_start_is_announced_before_the_child_exists(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], marker[PATH_MAX], out[OUT_MAX];
	Run r;
	Announced a;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(marker, sizeof marker, "%s/announced.marker", ws);
	unlink(marker);
	memset(&r, 0, sizeof r);
	memset(&a, 0, sizeof a);
	a.run = &r;
	a.marker = marker;
	spec_sh(&spec, argv, "if test -e announced.marker; then echo ANNOUNCED; else echo SILENT; fi", ws);
	spec.about_to_start = announce_by_marker;
	spec.about_to_start_ud = &a;
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("the start is made", rc, 0);
	chk("the announcement was made once", a.called, 1);
	chk("with no child yet (a line written after the fork may lose the race to the child)", a.child_existed, 0);
	wait_for_end(&r, "the announced test child's end");
	read_all(&r, out, sizeof out);
	chk_true("what it made is there when the child looks", strstr(out, "ANNOUNCED") != NULL);
	unlink(marker);
}

/* @scenario SC-ai-contain-10 */
static void test_a_start_that_names_no_profile_is_refused_before_the_fork(void)
{
	WpeChildSpec spec;
	char *argv[4], marker[PATH_MAX], script[2 * PATH_MAX], out[OUT_MAX];
	Run r;
	int rc, st = 0;

	clear_settings();
	snprintf(marker, sizeof marker, "%s/ran-uncontained", root);
	snprintf(script, sizeof script, "touch %s", marker);
	reset_notes();
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, script, NULL);
	rc = wpe_contain_start(NULL, &spec, &r.c, on_ended, &r);
	chk("through the one way to start, no profile is refused", rc, -1);
	chk("with EPERM", errno, EPERM);
	chk_true("the trace names the refusal", strstr(traced, "child uncontained the test child") != NULL);
	chk_true("the status row says why", !strcmp(said, WPE_CHILD_REFUSE_UNCONTAINED_TEXT));
	chk_true("and nothing ran", access(marker, F_OK) != 0);

	reset_notes();
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, script, NULL);
	spec.origin = WPE_CHILD_ORIGIN_AI;
	spec.contain = NULL;
	rc = wpe_child_start(&spec, &r.c, on_ended, &r);
	chk("the owner's own gate refuses an assistant start with no profile", rc, -1);
	chk("with EPERM here too", errno, EPERM);
	chk_true("traced", strstr(traced, "child uncontained") != NULL);
	chk_true("and nothing ran", access(marker, F_OK) != 0);

	rc = run_through(&wpe_contain_tool, "echo ok", NULL, out, sizeof out, &st);
	chk("a start with a profile runs", rc, 0);
	chk_true("and its output arrives", !strcmp(out, "ok\n"));
	chk("and ends well", WIFEXITED(st) ? WEXITSTATUS(st) : -1, 0);
	reset_notes();
}

/* @scenario SC-ai-contain-11 */
static void test_strict_refuses_every_start_while_nothing_is_held(void)
{
	char out[OUT_MAX], marker[PATH_MAX], script[2 * PATH_MAX];
	int rc, i;
	const WpeContainProfile *all[] = {
		&wpe_contain_tool, &wpe_contain_hook, &wpe_contain_git, &wpe_contain_git_commit,
		&wpe_contain_cli_text, &wpe_contain_host_claude, &wpe_contain_host_command, NULL
	};

	clear_settings();
	snprintf(marker, sizeof marker, "%s/ran-strict", root);
	snprintf(script, sizeof script, "touch %s", marker);
	setenv(WPE_CONTAIN_ENV_MODE, "strict", 1);
	for (i = 0; all[i]; i++) {
		reset_notes();
		rc = run_through(all[i], script, NULL, out, sizeof out, NULL);
		chk("Strict refuses the start", rc, -1);
		chk("with EPERM", errno, EPERM);
		chk("and the start says it was Strict's plan that refused it",
		    wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_PLAN_STRICT);
		chk_true("naming the file system and the network",
		         strstr(said, "files") && strstr(said, "network") && strstr(said, "strict"));
		chk_true("and traced", strstr(traced, "child uncontained") != NULL);
		chk_true("the reason leads with the key's name", strncmp(said, "AIContain strict", 16) == 0);
		chk_true("nothing ran", access(marker, F_OK) != 0);
	}
	clear_settings();
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STRICT);
	reset_notes();
	rc = run_through(&wpe_contain_tool, "echo x", NULL, out, sizeof out, NULL);
	chk("the config file's mode refuses too", rc, -1);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
	setenv(WPE_CONTAIN_ENV_MODE, "standard", 1);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STRICT);
	rc = run_through(&wpe_contain_tool, "echo x", NULL, out, sizeof out, NULL);
	chk("and the environment's word wins over the file", rc, 0);
	clear_settings();
	reset_notes();
}

/* @scenario SC-ai-contain-12 */
static void test_a_contained_child_sees_the_built_environment_and_its_limits(void)
{
	char out[OUT_MAX], want[64];
	int rc, st = 0;

	clear_settings();
	set_polluted_process_environment();
	setenv(WPE_CONTAIN_ENV_PASS, "XWPE_STUB_", 1);
	rc = run_through(&wpe_contain_tool, PROBE_SCRIPT, NULL, out, sizeof out, &st);
	chk("the probe runs", rc, 0);
	chk_true("it does not see the Anthropic key", strstr(out, "ANTHROPIC_API_KEY") == NULL);
	chk_true("nor the OpenAI key", strstr(out, "OPENAI_API_KEY") == NULL);
	chk_true("nor the editor's key", strstr(out, "XWPE_AI_KEY") == NULL);
	chk_true("nor any marker value", strstr(out, MARKER) == NULL);
	chk_true("nor the agent socket", strstr(out, "SSH_AUTH_SOCK") == NULL);
	chk_true("nor the display", strstr(out, "DISPLAY=") == NULL);
	chk_true("nor the preload", strstr(out, "LD_PRELOAD") == NULL);
	chk_true("it sees the seam's stub variable", strstr(out, "XWPE_STUB_X=seam") != NULL);
	chk_true("and TERM=dumb", strstr(out, "TERM=dumb") != NULL);
	snprintf(want, sizeof want, "FSIZE=%llu", FSIZE_512_BLOCKS);
	if (strstr(out, want) == NULL) {
		snprintf(want, sizeof want, "FSIZE=%llu", FSIZE_1K_BLOCKS);
		chk_true("its file-size limit is the documented 8 GiB", strstr(out, want) != NULL);
	}
	chk_true("it leaves no core file", strstr(out, "CORE=0") != NULL);
	if (nnp_rows_run("it can never gain privileges", out))
		chk_true("it can never gain privileges", nnp_state(out) == 1);

	setenv(WPE_CONTAIN_ENV_FSIZE, "64M", 1);
	rc = run_through(&wpe_contain_tool, "echo FSIZE=$(ulimit -f)", NULL, out, sizeof out, &st);
	chk("a user's limit runs", rc, 0);
	snprintf(want, sizeof want, "FSIZE=%llu", (64ULL << 20) / 512);
	if (strstr(out, want) == NULL) {
		snprintf(want, sizeof want, "FSIZE=%llu", (64ULL << 20) / 1024);
		chk_true("is the limit the shadow asked for", strstr(out, want) != NULL);
	}
	clear_settings();
	clear_polluted_process_environment();
}

/* @scenario SC-ai-contain-13 */
static void test_off_keeps_the_environment_and_nothing_else(void)
{
	char out[OUT_MAX];
	int rc;

	clear_settings();
	set_polluted_process_environment();
	setenv(WPE_CONTAIN_ENV_MODE, "off", 1);
	rc = run_through(&wpe_contain_tool, PROBE_SCRIPT, NULL, out, sizeof out, NULL);
	chk("the probe runs under Off", rc, 0);
	chk_true("the environment is still built", strstr(out, MARKER) == NULL);
	chk_true("and the limit is left as the editor inherited it", inherited_fsize_shown(out));
	if (nnp_rows_run("Off leaves no_new_privs unset", out))
		chk_true("nor no_new_privs", nnp_state(out) == 0);
	clear_settings();
	clear_polluted_process_environment();
}

/* @scenario SC-ai-contain-14 */
static void test_an_engine_never_runs_a_program_the_workspace_planted(void)
{
	char ws[PATH_MAX], plant[PATH_MAX], marker[PATH_MAX], out[OUT_MAX];
	char script[2 * PATH_MAX], oldpath[PATH_MAX];
	WpeChildSpec spec;
	char *argv[2];
	Run r;
	int rc, st = 0;
	FILE *f;
	const char *p = getenv("PATH");

	clear_settings();
	snprintf(oldpath, sizeof oldpath, "%s", p ? p : "/usr/bin:/bin");
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(plant, sizeof plant, "%s/ws/%s", root, PLANTED_NAME);
	snprintf(marker, sizeof marker, "%s/ran-planted", root);
	f = fopen(plant, "w");
	if (f) {
		snprintf(script, sizeof script, "#!/bin/sh\ntouch %s\nexit 0\n", marker);
		fputs(script, f);
		fclose(f);
		chmod(plant, 0755);
	}
	snprintf(script, sizeof script, ".:%s:bin:%s", ws, oldpath);
	setenv("PATH", script, 1);

	memset(&spec, 0, sizeof spec);
	argv[0] = PLANTED_NAME;
	argv[1] = NULL;
	spec.argv = argv;
	spec.cwd = ws;
	spec.io = WPE_CHILD_IO_PIPES;
	spec.group = WPE_CHILD_OWN_SESSION;
	spec.stdin_null = 1;
	spec.stderr_to_stdout = 1;
	spec.side_pty_slave = WPE_CHILD_NO_FD;
	spec.tty_fd = WPE_CHILD_NO_FD;
	spec.what = "the test engine";
	memset(&r, 0, sizeof r);
	rc = wpe_contain_start(&wpe_contain_cli_text, &spec, &r.c, on_ended, &r);
	chk("the engine is refused: its program sits in a workspace folder", rc, -1);
	chk_true("the planted program in the workspace was not run", access(marker, F_OK) != 0);

	snprintf(script, sizeof script, ".:bin:%s", oldpath);
	setenv("PATH", script, 1);
	memset(&r, 0, sizeof r);
	spec.argv = argv;
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a command's start also finds no such program in '.'", rc, 0);
	wait_for_end(&r, "the command's end");
	read_all(&r, out, sizeof out);
	chk_true("a relative entry is not searched for a command either", access(marker, F_OK) != 0);
	(void)st;
	setenv("PATH", oldpath, 1);
	unlink(plant);
	clear_settings();
}

/* @scenario SC-ai-contain-15 */
static void test_an_engine_that_sits_in_a_dropped_workspace_folder_is_explained(void)
{
	char ws[PATH_MAX], bin[PATH_MAX], path[3 * PATH_MAX], note[600], out[OUT_MAX];
	char *argv[2];
	WpeChildSpec spec;
	Run r;
	const char *old = getenv("PATH");
	char oldpath[PATH_MAX];
	int rc;

	clear_settings();
	snprintf(oldpath, sizeof oldpath, "%s", old ? old : "/usr/bin:/bin");
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(bin, sizeof bin, "%s/ws/bin", root);
	snprintf(path, sizeof path, "%s:%s", bin, oldpath);
	setenv("PATH", path, 1);

	chk("the engine's program is in a folder its PATH drops: a note",
	    wpe_contain_engine_note(&wpe_contain_cli_text, NOTE_NAME, ws, note, sizeof note), 1);
	chk_true("the note names the folder", strstr(note, bin) != NULL);
	chk_true("and says why", strstr(note, "inside the workspace") != NULL);
	chk_true("and what to do", strstr(note, "AIContainPathAllow") != NULL);
	chk("a command's profile trusts that folder: no note",
	    wpe_contain_engine_note(&wpe_contain_tool, NOTE_NAME, ws, note, sizeof note), 0);
	chk("the folder is judged against the workspace the engine runs in, not the editor's",
	    wpe_contain_engine_note(&wpe_contain_host_claude, NOTE_NAME, "/nonexistent-other-ws", note, sizeof note), 0);
	chk("a program that is nowhere: no note",
	    wpe_contain_engine_note(&wpe_contain_cli_text, "xwpe-no-such-engine", ws, note, sizeof note), 0);

	memset(&spec, 0, sizeof spec);
	argv[0] = NOTE_NAME;
	argv[1] = NULL;
	spec.argv = argv;
	spec.cwd = ws;
	spec.io = WPE_CHILD_IO_PIPES;
	spec.group = WPE_CHILD_OWN_SESSION;
	spec.stdin_null = 1;
	spec.side_pty_slave = WPE_CHILD_NO_FD;
	spec.tty_fd = WPE_CHILD_NO_FD;
	spec.what = "the test engine";
	memset(&r, 0, sizeof r);
	reset_notes();
	rc = wpe_contain_start(&wpe_contain_cli_text, &spec, &r.c, on_ended, &r);
	chk("the start is refused, not left to fail without a word", rc, -1);
	chk_true("and says which folder and why", strstr(said, bin) != NULL && strstr(said, "inside the workspace"));

	wpe_contain_path_allow_set(bin);
	chk("a folder the user allowed is kept: no note",
	    wpe_contain_engine_note(&wpe_contain_cli_text, NOTE_NAME, ws, note, sizeof note), 0);
	memset(&r, 0, sizeof r);
	rc = wpe_contain_start(&wpe_contain_cli_text, &spec, &r.c, on_ended, &r);
	chk("and the engine then starts", rc, 0);
	if (rc == 0) {
		wait_for_end(&r, "the allowed engine's end");
		read_all(&r, out, sizeof out);
	}
	wpe_contain_path_allow_set(NULL);
	setenv("PATH", oldpath, 1);
	clear_settings();
	reset_notes();
}

/* The editor's own git is never taken from the workspace, its home included, whatever holds a command there: so
   the reason is the folder, and neither the sandbox nor a second name of the file is blamed.
   @scenario SC-ai-contain-15 */
static void test_the_editors_git_in_a_home_is_refused_for_its_folder_alone(void)
{
	char ws[PATH_MAX], dot[PATH_MAX], bin[PATH_MAX], file[PATH_MAX], to[PATH_MAX], path[3 * PATH_MAX], note[600], want[PATH_MAX + 256];
	const char *old = getenv("PATH"), *home = getenv("HOME");
	char oldpath[PATH_MAX], oldhome[PATH_MAX];

	clear_settings();
	snprintf(oldpath, sizeof oldpath, "%s", old ? old : "/usr/bin:/bin");
	snprintf(oldhome, sizeof oldhome, "%s", home ? home : "");
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(dot, sizeof dot, "%s/ws/.local", root);
	snprintf(bin, sizeof bin, "%s/ws/.local/bin", root);
	snprintf(file, sizeof file, "%s/ws/.local/bin/" NOTE_NAME, root);
	snprintf(to, sizeof to, "%s/ws/bin/" NOTE_NAME, root);
	(void)mkdir(dot, 0755);
	(void)mkdir(bin, 0755);
	chk("a program in the home's own folder", symlink(to, file), 0);
	snprintf(path, sizeof path, "%s:%s", bin, oldpath);
	setenv("PATH", path, 1);
	setenv("HOME", ws, 1);

	chk("the editor's git gets a note",
	    wpe_contain_engine_note(&wpe_contain_git, NOTE_NAME, ws, note, sizeof note), 1);
	snprintf(want, sizeof want, "%s is in %s, which is inside the workspace: an engine does not run programs from there. ",
	         NOTE_NAME, bin);
	chk_true("and it blames the folder alone", strncmp(note, want, strlen(want)) == 0);

	setenv("HOME", oldhome, 1);
	setenv("PATH", oldpath, 1);
	unlink(file);
	rmdir(bin);
	rmdir(dot);
	clear_settings();
}

/* How long each of the two nested folder names of the long-folder row is. */
#define LONG_PART 200

/* @scenario SC-ai-contain-17 */
static void test_the_note_names_a_long_folder_whole(void)
{
	char ws[PATH_MAX], d1[PATH_MAX], d2[PATH_MAX], prog[PATH_MAX], path[3 * PATH_MAX];
	char a[LONG_PART + 1], b[LONG_PART + 1], oldpath[PATH_MAX], out_unused[OUT_MAX];
	char *argv[2];
	WpeChildSpec spec;
	Run r;
	const char *old = getenv("PATH");

	clear_settings();
	memset(a, 'a', LONG_PART);
	a[LONG_PART] = '\0';
	memset(b, 'b', LONG_PART);
	b[LONG_PART] = '\0';
	snprintf(oldpath, sizeof oldpath, "%s", old ? old : "/usr/bin:/bin");
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(d1, sizeof d1, "%s/%s", ws, a);
	snprintf(d2, sizeof d2, "%s/%s", d1, b);
	make_dir(d1);
	make_dir(d2);
	snprintf(prog, sizeof prog, "%s/%s", d2, NOTE_NAME);
	make_program(prog);
	snprintf(path, sizeof path, "%s:%s", d2, oldpath);
	setenv("PATH", path, 1);

	memset(&spec, 0, sizeof spec);
	argv[0] = NOTE_NAME;
	argv[1] = NULL;
	spec.argv = argv;
	spec.cwd = ws;
	spec.io = WPE_CHILD_IO_PIPES;
	spec.group = WPE_CHILD_OWN_SESSION;
	spec.stdin_null = 1;
	spec.side_pty_slave = WPE_CHILD_NO_FD;
	spec.tty_fd = WPE_CHILD_NO_FD;
	spec.what = "the test engine";
	memset(&r, 0, sizeof r);
	reset_notes();
	chk("a deep folder: the engine is refused", wpe_contain_start(&wpe_contain_cli_text, &spec, &r.c, on_ended, &r), -1);
	chk_true("and the sentence holds the whole folder", strstr(said, d2) != NULL);
	chk_true("and still says what to do", strstr(said, "AIContainPathAllow") != NULL);

	wpe_contain_path_allow_set(d2);
	memset(&r, 0, sizeof r);
	reset_notes();
	chk("the same deep folder, allowed whole: the engine starts",
	    wpe_contain_start(&wpe_contain_cli_text, &spec, &r.c, on_ended, &r), 0);
	wait_for_end(&r, "the engine of the deep allowed folder");
	read_all(&r, out_unused, sizeof out_unused);
	wpe_contain_path_allow_set(NULL);

	unlink(prog);
	rmdir(d2);
	rmdir(d1);
	setenv("PATH", oldpath, 1);
	clear_settings();
	reset_notes();
}

/* ---- long folders and long words in the lists the user writes ------------- */

/* How long each folder of a deep test folder is, and the length at which the
   old reader cut a word. */
#define DEEP_PART     200
#define OLD_CUT_AT    255
#define HUGE_ENTRY    5000
#define FOLDER_LONG_WANTED 3000
#define FOLDER_MEDIUM 300

/**
 * folder_long - How long the long test folder is: 3000 bytes, or the longest
 * path this system can open when that is shorter.
 *
 * A folder the system cannot name is one the editor rightly drops, so the
 * row that keeps a long folder whole asks for the longest one that can be
 * opened: OpenBSD's PATH_MAX is 1024, Linux's 4096.
 * Return: the length, in bytes.
 */
static size_t folder_long(void)
{
	if (FOLDER_LONG_WANTED < PATH_MAX)
		return FOLDER_LONG_WANTED;
	return PATH_MAX - 1;
}

/**
 * deep_dir_make - Make nested folders under @base so that the last one's
 * path is exactly @want bytes long.
 * @base: an existing folder; @want: the length of the result; @fill: the
 * letter the folder names are made of (two rows use two letters, so their
 * folders never meet); @out: receives it, @n bytes.
 *
 * A length that does not fit in @out is a fault of the row, said once: the
 * path could not grow, and the loop would make the same folder for ever.
 */
static void deep_dir_make(const char *base, size_t want, int fill, char *out, size_t n)
{
	char part[DEEP_PART + 1];
	size_t left;

	snprintf(out, n, "%s", base);
	if (want >= n) {
		printf("FAIL: a %zu-byte folder does not fit in its %zu-byte buffer\n", want, n);
		fails++;
		return;
	}
	while (strlen(out) + 1 + 1 <= want) {
		left = want - strlen(out) - 1;
		if (left > DEEP_PART)
			left = DEEP_PART;
		memset(part, fill, left);
		part[left] = '\0';
		snprintf(out + strlen(out), n - strlen(out), "/%s", part);
		make_dir(out);
	}
}

/**
 * deep_dir_drop - Remove the folders deep_dir_make made, from the last up to
 * @base (which stays).
 */
static void deep_dir_drop(const char *base, char *dir)
{
	char *slash;

	while (strlen(dir) > strlen(base) && (slash = strrchr(dir, '/')) != NULL) {
		rmdir(dir);
		*slash = '\0';
	}
}

/** engine_path_of - What an engine's PATH is when @path is the editor's and @ws the workspace. */
static char *engine_path_of(const char *path, const char *ws)
{
	return wpe_contain_path_make(&wpe_contain_cli_text, path, ws);
}

/* @scenario SC-ai-contain-38 */
static void test_an_allowed_folder_of_any_length_is_kept_whole(void)
{
	/* allow holds the huge word and two folders: sized from HUGE_ENTRY, not
	   from PATH_MAX alone, which on the BSDs (1024) left 3072 bytes for 6325
	   and cut the list before the long folder. */
	char ws[PATH_MAX], d300[PATH_MAX], d3000[PATH_MAX];
	char allow[HUGE_ENTRY + 2 * PATH_MAX + 3], path[3 * PATH_MAX];
	char huge[HUGE_ENTRY + 1];
	char *got;

	clear_settings();
	snprintf(ws, sizeof ws, "%s/ws", root);
	deep_dir_make(ws, FOLDER_MEDIUM, 'm', d300, sizeof d300);
	snprintf(allow, sizeof allow, "%s", d300);
	chk("the medium folder is 300 bytes", (long)strlen(d300), FOLDER_MEDIUM);
	snprintf(path, sizeof path, "%s:/usr/bin", d300);
	wpe_contain_path_allow_set(allow);
	got = engine_path_of(path, ws);
	chk_true("a 300-byte allowed folder is kept", got && !strcmp(got, path));
	free(got);
	wpe_contain_path_allow_set(NULL);

	deep_dir_make(ws, folder_long(), 'l', d3000, sizeof d3000);
	chk("the long folder is as long as asked", (long)strlen(d3000), (long)folder_long());
	/* a first word no system could open: it is skipped, the two after it are read */
	huge[0] = '/';
	memset(huge + 1, 'x', HUGE_ENTRY - 1);
	huge[HUGE_ENTRY] = '\0';
	snprintf(allow, sizeof allow, "%s:%s:%s", huge, d300, d3000);
	snprintf(path, sizeof path, "%s:/usr/bin:%s", d3000, d300);
	wpe_contain_path_allow_set(allow);
	got = engine_path_of(path, ws);
	chk_true("the long allowed folder is kept, with the 300-byte one, in order",
	         got && !strcmp(got, path));
	free(got);
	wpe_contain_path_allow_set(NULL);
	got = engine_path_of(path, ws);
	chk_true("and without the allowance both are dropped", got && !strcmp(got, "/usr/bin"));
	free(got);

	deep_dir_drop(ws, d3000);
	deep_dir_drop(ws, d300);
	clear_settings();
}

/* @scenario SC-ai-contain-39 */
static void test_a_word_cut_short_never_allows_the_folder_it_begins_with(void)
{
	char ws[PATH_MAX], keep[PATH_MAX], allow[2 * PATH_MAX], path[3 * PATH_MAX];
	char *got;

	clear_settings();
	snprintf(ws, sizeof ws, "%s/ws", root);
	deep_dir_make(ws, OLD_CUT_AT, 'k', keep, sizeof keep);
	snprintf(allow, sizeof allow, "%s/%0100d", keep, 0);
	snprintf(path, sizeof path, "%s:/usr/bin", keep);
	wpe_contain_path_allow_set(allow);
	got = engine_path_of(path, ws);
	chk_true("an allowed word longer than the old cut does not allow the folder it begins with",
	         got && !strcmp(got, "/usr/bin"));
	free(got);
	wpe_contain_path_allow_set(NULL);
	deep_dir_drop(ws, keep);
	clear_settings();
}

/* @scenario SC-ai-contain-40 */
static void test_a_path_entry_no_system_could_open_is_dropped_for_an_engine(void)
{
	char ws[PATH_MAX], huge[HUGE_ENTRY + 2], path[2 * HUGE_ENTRY], want[64];
	char *got;

	clear_settings();
	snprintf(ws, sizeof ws, "%s/ws", root);
	huge[0] = '/';
	memset(huge + 1, 'x', HUGE_ENTRY - 1);
	huge[HUGE_ENTRY] = '\0';
	snprintf(path, sizeof path, "/usr/bin:%s:/bin", huge);
	snprintf(want, sizeof want, "/usr/bin:/bin");
	got = engine_path_of(path, ws);
	chk_true("an engine drops the entry and keeps the ones around it, in order",
	         got && !strcmp(got, want));
	free(got);
	got = wpe_contain_path_make(&wpe_contain_tool, path, ws);
	chk_true("a command's PATH keeps it as written", got && !strcmp(got, path));
	free(got);
	clear_settings();
}

/* @scenario SC-ai-contain-41 */
static void test_a_folder_with_a_space_is_one_folder_in_the_allow_list(void)
{
	char ws[PATH_MAX], mine[PATH_MAX], tools[PATH_MAX], path[3 * PATH_MAX], want[3 * PATH_MAX];
	char *got;

	clear_settings();
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(mine, sizeof mine, "%s/My", ws);
	snprintf(tools, sizeof tools, "%s/My Tools", ws);
	make_dir(mine);
	make_dir(tools);
	snprintf(path, sizeof path, "%s:%s:/usr/bin", mine, tools);
	snprintf(want, sizeof want, "%s:/usr/bin", tools);
	wpe_contain_path_allow_set(tools);
	got = engine_path_of(path, ws);
	chk_true("the folder named with a space is kept and the one before the space is not",
	         got && !strcmp(got, want));
	free(got);
	wpe_contain_path_allow_set(NULL);
	rmdir(tools);
	rmdir(mine);
	clear_settings();
}

/* @scenario SC-ai-contain-dotdot-tail */
static void test_a_path_entry_ending_in_dotdot_goes_on_the_path_by_its_real_path(void)
{
	char ws[PATH_MAX], outside[PATH_MAX], sub[PATH_MAX], real[PATH_MAX], path[3 * PATH_MAX], want[3 * PATH_MAX];
	char *got;

	clear_settings();
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(outside, sizeof outside, "%s/tools-out", root);
	snprintf(sub, sizeof sub, "%s/sub", outside);
	make_dir(outside);
	make_dir(sub);
	chk_true("the folder's real path is known", realpath(outside, real) != NULL);
	snprintf(path, sizeof path, "%s/..:/usr/bin", sub);
	snprintf(want, sizeof want, "%s:/usr/bin", real);
	got = wpe_contain_path_make(&wpe_contain_tool, path, ws);
	chk_true("an entry that ends in the parent mark is given by the path the kernel opens",
	         got && !strcmp(got, want));
	free(got);
	rmdir(sub);
	rmdir(outside);
	clear_settings();
}

/* @scenario SC-ai-contain-42 */
static void test_a_name_cut_short_never_keeps_the_variable_it_begins_with(void)
{
	char name[OLD_CUT_AT + 1], longer[OLD_CUT_AT + 100], var[OLD_CUT_AT + 8];
	char *from[4];
	char **v;

	clear_settings();
	memset(name, 'N', OLD_CUT_AT);
	name[OLD_CUT_AT] = '\0';
	snprintf(longer, sizeof longer, "%sMORE_TEXT_TO_MAKE_IT_LONGER_THAN_ANY_NAME_THE_LIST_COULD_HOLD", name);
	snprintf(var, sizeof var, "%s=1", name);
	from[0] = "PATH=/usr/bin:/bin";
	from[1] = var;
	from[2] = "KEEPME=1";
	from[3] = NULL;

	wpe_contain_keep_names_set(name);
	v = wpe_contain_env_make(&wpe_contain_tool, from, "/nonexistent-ws");
	chk_true("a name that fits is kept", has(v, name) != NULL);
	wpe_contain_env_free(v);

	snprintf(longer + strlen(longer), sizeof longer - strlen(longer), ",KEEPME");
	wpe_contain_keep_names_set(longer);
	v = wpe_contain_env_make(&wpe_contain_tool, from, "/nonexistent-ws");
	chk_true("a longer name keeps no variable named by its first bytes", has(v, name) == NULL);
	chk_true("and the name after it in the list is still read", has(v, "KEEPME") != NULL);
	wpe_contain_env_free(v);
	clear_settings();
}

/* @scenario SC-ai-contain-43 */
static void test_a_workspace_no_system_could_open_refuses_the_start(void)
{
	char huge[HUGE_ENTRY + 1], *argv[2];
	WpeChildSpec spec;
	Run r;
	char *got;
	int rc;

	clear_settings();
	huge[0] = '/';
	memset(huge + 1, 'w', HUGE_ENTRY - 1);
	huge[HUGE_ENTRY] = '\0';
	got = engine_path_of("/usr/bin:/bin", huge);
	chk_true("an engine's PATH judged against a workspace that cannot be held keeps nothing",
	         got && got[0] == '\0');
	free(got);

	memset(&spec, 0, sizeof spec);
	argv[0] = "sh";
	argv[1] = NULL;
	spec.argv = argv;
	spec.cwd = huge;
	spec.io = WPE_CHILD_IO_PIPES;
	spec.group = WPE_CHILD_OWN_SESSION;
	spec.stdin_null = 1;
	spec.side_pty_slave = WPE_CHILD_NO_FD;
	spec.tty_fd = WPE_CHILD_NO_FD;
	spec.what = "the test engine";
	memset(&r, 0, sizeof r);
	reset_notes();
	rc = wpe_contain_start(&wpe_contain_cli_text, &spec, &r.c, on_ended, &r);
	chk("a workspace that does not fit refuses the start", rc, -1);
	chk_true("and says the path is longer than the system allows",
	         strstr(said, "longer than the system allows") != NULL && strstr(said, "workspace") != NULL);
	if (rc == 0)
		wait_for_end(&r, "the start that should have been refused");
	reset_notes();
	clear_settings();
}

/* @scenario SC-ai-contain-end-all-witness */
static void test_a_refusal_that_the_credentials_gave_is_not_taken_for_the_scope(void)
{
	chk_true("a witness signalled before and refused after shows the scope", wpe_contain_witness_proved(0, EPERM));
	chk_true("a target refused before as well (root's or another user's) shows nothing",
	         !wpe_contain_witness_proved(EPERM, EPERM));
	chk_true("a signal that got through shows no scope", !wpe_contain_witness_proved(0, 0));
	chk_true("a witness that is gone shows no scope", !wpe_contain_witness_proved(0, ESRCH));
	chk_true("a witness that was never made shows no scope", !wpe_contain_witness_proved(ESRCH, EPERM));
}

/* @scenario SC-ai-contain-end-all-gate */
static void test_the_end_of_everything_needs_the_witness_the_holds_and_a_living_parent(void)
{
	const unsigned both = WPE_HOLD_SIGNAL | WPE_HOLD_LIFETIME;
	const int parent = 4242;

	const int first = WPE_CONTAIN_INIT_PID;

	chk_true("all conditions allow it", wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 1, parent, parent, 0));
	chk_true("a parent that is the first process does not",
	         !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 1, first, first, 0));
	chk_true("unless the editor said it is the first process itself",
	         wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 1, first, first, 1));
	chk_true("a helper the first process adopted later does not, whatever was said",
	         !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 1, first, parent, 1));
	chk_true("the editor's word stands for no witness",
	         !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 0, first, first, 1));
	chk_true("no parent at all does not", !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 1, 0, 0, 1));
	chk_true("a parent that is not the one it started with (a subreaper adopted it) does not",
	         !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 1, parent + 1, parent, 0));
	chk_true("no witness does not", !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, both, 0, parent, parent, 0));
	chk_true("no signal hold does not",
	         !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, WPE_HOLD_LIFETIME, 1, parent, parent, 0));
	chk_true("no lifetime hold does not",
	         !wpe_contain_end_all_allowed(WPE_STEP_NOBWRAP, WPE_HOLD_SIGNAL, 1, parent, parent, 0));
	chk_true("the namespaces step never does",
	         !wpe_contain_end_all_allowed(WPE_STEP_NAMESPACES, both, 1, parent, parent, 0));
}

static void lock_view(WpeContainView *v, int mode);
static int count_of(char **v, const char *word);

/* What the forked copies of the row below end with. */
#define FIRST_ROW_OK      0
#define FIRST_ROW_WRONG   1
#define FIRST_ROW_NO_NS   77

/** as_process_one - Run in a new process namespace as its first process: is the helper told so? */
static int as_process_one(char **prog)
{
	WpeContainView v;
	char **a;

	lock_view(&v, WPE_CONTAIN_LOCK_HOST);
	a = wpe_contain_host_argv(&v, prog);
	return getpid() == WPE_CONTAIN_INIT_PID && a && count_of(a, WPE_CONTAIN_OPT_PARENT_FIRST) == 1 ?
	       FIRST_ROW_OK : FIRST_ROW_WRONG;
}

/** ended_with - The exit number of the child @pid, FIRST_ROW_WRONG when it did not exit. */
static int ended_with(pid_t pid)
{
	int st;

	if (pid < 0 || waitpid(pid, &st, 0) != pid || !WIFEXITED(st))
		return FIRST_ROW_WRONG;
	return WEXITSTATUS(st);
}

/** in_a_process_namespace - as_process_one in a namespace of its own; FIRST_ROW_NO_NS where none is given. */
static int in_a_process_namespace(char **prog)
{
#ifdef __linux__
	pid_t pid;

	if (syscall(SYS_unshare, CLONE_NEWUSER | CLONE_NEWPID) != 0)
		return FIRST_ROW_NO_NS;
	pid = fork();
	if (pid == 0)
		_exit(as_process_one(prog));
	return ended_with(pid);
#else
	(void)prog;
	return FIRST_ROW_NO_NS;
#endif
}

/* @scenario SC-ai-contain-end-all-first-word */
static void test_only_an_editor_that_is_process_one_tells_its_helper_so(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/sh", "-c", "echo hi", NULL };
	char **a;
	pid_t pid;
	int rc;

	lock_view(&v, WPE_CONTAIN_LOCK_HOST);
	a = wpe_contain_host_argv(&v, prog);
	chk_true("an editor with another number says nothing", a && count_of(a, WPE_CONTAIN_OPT_PARENT_FIRST) == 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
	pid = fork();
	if (pid == 0)
		_exit(in_a_process_namespace(prog));
	rc = ended_with(pid);
	if (rc == FIRST_ROW_NO_NS) {
		printf("SKIP the word of an editor that is process 1: no process namespace here\n");
		return;
	}
	chk_true("an editor that is process 1 says it", rc == FIRST_ROW_OK);
}

/* @scenario SC-ai-contain-16 */
static void test_a_lower_inherited_hard_limit_is_kept_not_raised(void)
{
	struct rlimit lim;
	char out[OUT_MAX], want[64];
	int rc, st = 0;

	clear_settings();
	lim.rlim_cur = LOW_HARD_FSIZE;
	lim.rlim_max = LOW_HARD_FSIZE;
	chk("the test lowers its own hard limit (it cannot be raised again)", setrlimit(RLIMIT_FSIZE, &lim), 0);
	rc = run_through(&wpe_contain_tool, "echo FSIZE=$(ulimit -f)", NULL, out, sizeof out, &st);
	chk("a command still starts under a hard limit below the default", rc, 0);
	chk("and ends well", WIFEXITED(st) ? WEXITSTATUS(st) : -1, 0);
	snprintf(want, sizeof want, "FSIZE=%llu", (unsigned long long)LOW_HARD_FSIZE / 512);
	if (strstr(out, want) == NULL) {
		snprintf(want, sizeof want, "FSIZE=%llu", (unsigned long long)LOW_HARD_FSIZE / 1024);
		chk_true("it gets the inherited limit, no more", strstr(out, want) != NULL);
	}
	reset_notes();
}

/* ---- the sandbox: the vector, the system, the environment, real children ---- */

/** at - The index of the first word of @v equal to @word at or after @from, or -1. */
static int at(char **v, const char *word, int from)
{
	int i;

	for (i = from; v && v[i]; i++)
		if (strcmp(v[i], word) == 0)
			return i;
	return -1;
}

/** at_bind - The index of the option @opt followed by @path twice (a bind at its own place), or -1. */
static int at_bind(char **v, const char *opt, const char *path)
{
	int i;

	for (i = 0; v && v[i] && v[i + 1] && v[i + 2]; i++)
		if (strcmp(v[i], opt) == 0 && strcmp(v[i + 1], path) == 0 && strcmp(v[i + 2], path) == 0)
			return i;
	return -1;
}

/** at_pair - The index of @opt followed by @arg, or -1. */
static int at_pair(char **v, const char *opt, const char *arg)
{
	int i;

	for (i = 0; v && v[i] && v[i + 1]; i++)
		if (strcmp(v[i], opt) == 0 && strcmp(v[i + 1], arg) == 0)
			return i;
	return -1;
}

static int count_of(char **v, const char *word)
{
	int i, n = 0;

	for (i = 0; v && v[i]; i++)
		if (strcmp(v[i], word) == 0)
			n++;
	return n;
}

/** net_facts_add - Put the prefix @text ("a.b.c.d/n" or "x::y/n") in @l; the test fails on a text that is not one. */
static void net_facts_add(WpeNetList *l, const char *text)
{
	WpeNetPrefix p;

	chk_true("the test's own prefix reads", wpe_net_prefix_parse(&p, text) == 0);
	chk_true("and is added", wpe_net_list_add(l, &p) == 0);
}

/** facts_machine - What a made-up machine's network is: a public LAN, a VPN's split tunnel, a bridge, two halves of a default route. */
static void facts_machine(WpeNetFacts *f)
{
	memset(f, 0, sizeof *f);
	net_facts_add(&f->addrs, "198.51.100.7/32");
	net_facts_add(&f->nets, "198.51.100.0/24");
	net_facts_add(&f->routes, "198.51.100.0/24");
	net_facts_add(&f->routes, "203.0.113.128/25");
	net_facts_add(&f->routes, "203.0.114.0/24");
	net_facts_add(&f->routes, "10.88.0.0/24");        /* inside 10/8: said once, by the range */
	net_facts_add(&f->routes, "0.0.0.0/1");
	net_facts_add(&f->routes, "128.0.0.0/1");
	net_facts_add(&f->addrs, "2001:db8:77::2/128");
	net_facts_add(&f->nets, "2001:db8:77::/64");
	net_facts_add(&f->routes, "2a0c:1::/32");
	net_facts_add(&f->routes, "fd12:3456::/48");      /* inside fc00::/7: said once, by the range */
	net_facts_add(&f->routes, "8000::/1");
}

static WpeNetFacts a_machine;   /* what a_view gives every view that is not about the table itself */

/** a_view - A view of a made-up machine: every list holds one place. */
static void a_view(WpeContainView *v, int net, int helper)
{
	memset(v, 0, sizeof *v);
	if (!a_machine.addrs.n)
		facts_machine(&a_machine);
	v->net_facts = &a_machine;
	v->bwrap = "/usr/bin/bwrap";
	v->pasta = (net == WPE_CONTAIN_NET_OPEN || net == WPE_CONTAIN_NET_ENDPOINT) ? "/usr/bin/pasta" : NULL;
	v->ip = (net == WPE_CONTAIN_NET_OPEN || net == WPE_CONTAIN_NET_ENDPOINT) ? "/usr/sbin/ip" : NULL;
	v->helper = helper ? "/opt/xwpe/xwpe-contain" : NULL;
	v->as_pid1 = helper;
	v->net = net;
	snprintf(v->home, sizeof v->home, "/home/u");
	snprintf(v->chdir, sizeof v->chdir, "/home/u/ws");
	wpe_contain_list_add(&v->system, "/usr");
	wpe_contain_list_add(&v->system, "/etc");
	wpe_contain_list_add(&v->roots, "/home/u/ws");
	wpe_contain_list_add(&v->grants, "/data/granted");
	wpe_contain_list_add(&v->rw, "/home/u/ws/.git");
	wpe_contain_list_add(&v->ro, "/home/u/.cargo");
	wpe_contain_list_add(&v->sockets, "/run/agent.sock");
	wpe_contain_list_add(&v->mask_dirs, "/home/u/ws/.ssh");
	wpe_contain_list_add(&v->mask_files, "/home/u/ws/.netrc");
}

/* @scenario SC-ai-contain-82 */
static void test_the_wrapper_vector_has_the_one_bind_order_the_masks_need(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/sh", "-c", "echo hi", NULL };
	char **a;
	int sys, dev, tmp, home, ws, grant, rw, ro, sock, mdir, mfile, helper, sep, cmd;

	a_view(&v, WPE_CONTAIN_NET_OFF, 1);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	chk_true("it starts with bwrap", strcmp(a[0], "/usr/bin/bwrap") == 0);
	chk_true("the system is shown", (sys = at_bind(a, "--ro-bind", "/usr")) > 0);
	chk_true("the system's /etc too, and nothing outside the table (no /srv)",
	         at_bind(a, "--ro-bind", "/etc") > 0 && at(a, "/srv", 0) < 0);
	dev = at_pair(a, "--dev", "/dev");
	tmp = at_pair(a, "--tmpfs", "/tmp");
	home = at_pair(a, "--tmpfs", "/home/u");
	ws = at_bind(a, "--bind", "/home/u/ws");
	grant = at_bind(a, "--ro-bind", "/data/granted");
	rw = at_bind(a, "--bind", "/home/u/ws/.git");
	ro = at_bind(a, "--ro-bind", "/home/u/.cargo");
	sock = at_bind(a, "--bind", "/run/agent.sock");
	mdir = at_pair(a, "--tmpfs", "/home/u/ws/.ssh");
	mfile = at_bind(a, "--dev-bind", "/dev/null");
	sep = at(a, "--", 0);
	helper = at(a, "/opt/xwpe/xwpe-contain", sep + 1);   /* the bind of the helper is before the "--" */
	cmd = at(a, "echo hi", 0);
	chk_true("a private /dev, /tmp, /var/tmp and /run",
	         dev > 0 && tmp > 0 && at_pair(a, "--tmpfs", "/var/tmp") > 0 &&
	         at_pair(a, "--tmpfs", "/run") > 0 && at_pair(a, "--symlink", "../run") > 0);
	chk_true("the order is system, /tmp, empty home, then the binds parents first "
	         "(a folder before what lies inside it), sockets, masks",
	         sys < tmp && tmp < home && home < grant && grant < ws && ws < ro && ro < rw &&
	         rw < sock && sock < mdir);
	chk_true("the user's own numbers are stated inside",
	         at(a, "--uid", 0) > 0 && at(a, "--gid", 0) > 0);
	chk_true("a mask over a file is a /dev/null that opens, at its path, last of all",
	         mfile > mdir || at_pair(a, "/dev/null", "/home/u/ws/.netrc") > 0);
	chk_true("the masks come after every bind, before the command",
	         mdir > sock && mdir < sep && sep < helper && helper < cmd);
	chk_true("the helper is the first process: stage 2, then the command",
	         strcmp(a[helper + 1], "--stage2") == 0 && strcmp(a[helper + 2], "--") == 0 &&
	         strcmp(a[helper + 3], "/bin/sh") == 0);
	chk_true("the command starts in the workspace", at_pair(a, "--chdir", "/home/u/ws") > 0);
	chk_true("the namespaces and the rest bwrap is asked for",
	         at(a, "--unshare-user", 0) > 0 && at(a, "--unshare-pid", 0) > 0 &&
	         at(a, "--unshare-ipc", 0) > 0 && at(a, "--unshare-uts", 0) > 0 &&
	         at(a, "--new-session", 0) > 0 && at(a, "--die-with-parent", 0) > 0 &&
	         at_pair(a, "--cap-drop", "ALL") > 0 && at(a, "--as-pid-1", 0) > 0);
	chk("exactly one network namespace when the network is off", count_of(a, "--unshare-net"), 1);
	chk_true("and no pasta", at(a, "/usr/bin/pasta", 0) < 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/** lock_view - The made-up view with the helper told to restrict itself too. */
static void lock_view(WpeContainView *v, int mode)
{
	a_view(v, WPE_CONTAIN_NET_OFF, 1);
	v->lock = mode;
	wpe_contain_list_add(&v->overlays, "/home/u/ws/.git/lfs");
}

/* @scenario SC-ai-contain-stage2-view-places */
static void test_the_helper_is_given_the_places_the_namespaces_show(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/sh", "-c", "echo hi", NULL };
	char **a;
	int stage, sep;

	lock_view(&v, WPE_CONTAIN_LOCK_NS);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	stage = at(a, "--stage2", 0);
	sep = at(a, "--", stage);
	chk_true("the restrictions sit between --stage2 and the --", stage > 0 && sep > stage + 1);
	chk_true("the files are restricted", at(a, "--fs", stage) > stage && at(a, "--fs", stage) < sep);
	chk_true("the system, a grant and a toolchain are read-only places",
	         at_pair(a, "--ro", "/usr") > stage && at_pair(a, "--ro", "/etc") > stage &&
	         at_pair(a, "--ro", "/data/granted") > stage && at_pair(a, "--ro", "/home/u/.cargo") > stage &&
	         at_pair(a, "--ro", "/proc") > stage);
	chk_true("the workspace, the git folder, the agent's socket and the empty home are writable",
	         at_pair(a, "--rw", "/home/u/ws") > stage && at_pair(a, "--rw", "/run/agent.sock") > stage &&
	         at_pair(a, "--rw", "/home/u") > stage);
	chk_true("a folder with a private layer over it is writable inside (its writes are dropped)",
	         at_pair(a, "--rw", "/home/u/ws/.git/lfs") > stage);
	chk_true("the command's own /tmp, /var/tmp, /run and /dev are writable, as scratch only on a host",
	         at_pair(a, "--rw", "/tmp") > stage && at_pair(a, "--rw", "/var/tmp") > stage &&
	         at_pair(a, "--rw", "/run") > stage && at_pair(a, "--rw", "/dev") > stage &&
	         count_of(a, "--scratch") == 0);
	chk_true("the network is a namespace's business: no --net-off, no --no-unix",
	         count_of(a, "--net-off") == 0 && count_of(a, "--no-unix") == 0);
	chk_true("the command is last, after the --", at(a, "echo hi", sep) > sep);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);

	a_view(&v, WPE_CONTAIN_NET_OFF, 1);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a view with no restrictions keeps the helper's line as it was: --stage2 then --",
	         a && at(a, "--fs", 0) < 0 && strcmp(a[at(a, "--stage2", 0) + 1], "--") == 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-stage2-host-places */
static void test_without_namespaces_the_helper_alone_is_given_the_hosts_places(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/sh", "-c", "echo hi", NULL };
	char **a;
	int sep;

	lock_view(&v, WPE_CONTAIN_LOCK_HOST);
	v.lock_net_off = 1;
	v.lock_no_unix = 1;
	v.lock_abi_cap = 5;
	wpe_contain_list_add(&v.ro, "/home/u/ws/.git");        /* named read-only as well as writable */
	wpe_contain_list_add(&v.mask_files, "/home/u/.cargo/credentials");
	a = wpe_contain_host_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	chk_true("it starts with the helper itself, no bwrap", strcmp(a[0], "/opt/xwpe/xwpe-contain") == 0 &&
	         count_of(a, "--ro-bind") == 0 && strcmp(a[1], "--stage2") == 0);
	sep = at(a, "--", 0);
	chk_true("the command is the end of it", sep > 0 && strcmp(a[sep + 1], "/bin/sh") == 0);
	chk_true("the network is refused, unix sockets by system call, and the version capped",
	         count_of(a, "--net-off") == 1 && count_of(a, "--no-unix") == 1 &&
	         at_pair(a, "--abi-max", "5") > 0);
	chk_true("the host's /tmp and /var/tmp are not given at all, as scratch or otherwise: other programs' files are there",
	         at_pair(a, "--scratch", "/tmp") < 0 && at_pair(a, "--scratch", "/var/tmp") < 0 &&
	         at_pair(a, "--rw", "/tmp") < 0 && at_pair(a, "--rw", "/var/tmp") < 0 && at_pair(a, "--rw", "/run") < 0);
	chk_true("the devices are five files and no folder: no terminal, no shared memory",
	         at_pair(a, "--rw", "/dev") < 0 && at_pair(a, "--rw", "/dev/null") > 0 &&
	         at_pair(a, "--rw", "/dev/urandom") > 0 && at_pair(a, "--rw", "/dev/pts") < 0 &&
	         at_pair(a, "--rw", "/dev/shm") < 0);
	chk_true("the step is named, so the helper holds a floor and refuses what it cannot hold",
	         at_pair(a, "--step", "no-bwrap") > 0);
	chk_true("a read-only mention wins over a writable one, as in the binds",
	         at_pair(a, "--rw", "/home/u/ws/.git") < 0 && at_pair(a, "--ro", "/home/u/ws/.git") > 0);
	chk_true("a toolchain folder that holds a credential is left out: nothing can hide it",
	         at_pair(a, "--ro", "/home/u/.cargo") < 0);
	chk_true("the layered folder is read-only (there is no layer to drop its writes)",
	         at_pair(a, "--ro", "/home/u/ws/.git/lfs") > 0 && at_pair(a, "--rw", "/home/u/ws/.git/lfs") < 0);
	chk_true("the home is not shown", at_pair(a, "--rw", "/home/u") < 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);

	a_view(&v, WPE_CONTAIN_NET_OFF, 0);
	v.lock = WPE_CONTAIN_LOCK_HOST;
	chk_true("without a helper there is nothing to run", wpe_contain_host_argv(&v, prog) == NULL);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-session-caches-words */
static void test_a_cache_gets_the_sessions_upper_where_the_view_names_one(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/sh", "-c", "echo hi", NULL };
	char **a;

	lock_view(&v, WPE_CONTAIN_LOCK_NS);
	chk("a cache", wpe_contain_list_add(&v.caches, "/c/npm"), 0);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("no upper named: the layer of one command",
	         a && count_of(a, "--tmp-overlay") == 1 && count_of(a, "--overlay") == 0);
	wpe_contain_env_free(a);
	chk("its upper", wpe_contain_list_add(&v.cache_uppers, "/m/u0"), 0);
	chk("its work folder", wpe_contain_list_add(&v.cache_works, "/m/w0"), 0);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("named: the cache is the lower folder and the session's upper is over it",
	         a && count_of(a, "--tmp-overlay") == 0 && count_of(a, "--overlay") == 1 &&
	         at(a, "/m/u0", 0) == at(a, "--overlay", 0) + 1 && at(a, "/m/w0", 0) == at(a, "--overlay", 0) + 2 &&
	         strcmp(a[at(a, "--overlay", 0) + 3], "/c/npm") == 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-session-caches-form */
static void test_every_doubt_gives_the_layer_of_one_command(void)
{
	const WpeContainLayerFacts good = { 1, 0, 1, 1, 1, 0 };
	WpeContainLayerFacts f = good;

	chk("all well", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_SESSION);
	f.unsure = 1;
	chk("an end not seen to be clean asks first", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_ASK);
	f = good, f.made = 0, f.same_rights = 0;
	chk("a new layer asks first", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_ASK);
	f = good, f.held = 1;
	chk("a second command at once", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_ONE_COMMAND);
	f = good, f.asked = 0;
	chk("a view no command of this editor starts from", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_ONE_COMMAND);
	f = good, f.has_room = 0;
	chk("little room in memory", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_ONE_COMMAND);
	f = good, f.same_rights = 0;
	chk("other folders to write or read", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_ANEW);
	f.held = 1;
	chk("... while a command still has the old one", wpe_contain_layer_form(&f), WPE_CONTAIN_LAYER_ONE_COMMAND);
}

/* @scenario SC-ai-contain-session-caches-try */
static void test_the_try_of_the_session_layer_ends_with_its_program(void)
{
	WpeContainView v;
	char **a;

	lock_view(&v, WPE_CONTAIN_LOCK_NS);
	v.bwrap = "/usr/bin/bwrap";
	chk("a cache", wpe_contain_list_add(&v.caches, "/c/npm"), 0);
	chk("its upper", wpe_contain_list_add(&v.cache_uppers, "/m/u0"), 0);
	chk("its work folder", wpe_contain_list_add(&v.cache_works, "/m/w0"), 0);
	a = wpe_contain_layer_try_words(&v);
	chk_true("the try names the upper, and its program is the sandbox's first process: nothing of bubblewrap's "
	         "holds the upper when the try has ended",
	         a && count_of(a, "--overlay") == 1 && count_of(a, "--as-pid-1") == 1);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-words-argv */
static void test_the_last_stage_is_told_what_the_commands_errors_become(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/sh", "-c", "echo hi", NULL };
	char **a;
	int sep, shell;

	lock_view(&v, WPE_CONTAIN_LOCK_NS);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a view that asks no parting leaves the helper's line as it was",
	         a && count_of(a, "--err-out") == 0 && count_of(a, "--err-null") == 0 &&
	         count_of(a, "--say-mark") == 0);
	wpe_contain_env_free(a);
	v.streams = WPE_CONTAIN_STREAMS_OUT;
	a = wpe_contain_ns_argv(&v, prog);
	sep = at(a, "--", at(a, "--stage2", 0));
	chk_true("errors with the output: the helper is told --err-out, before the command",
	         a && count_of(a, "--err-out") == 1 && at(a, "--err-out", 0) > at(a, "--stage2", 0) &&
	         at(a, "--err-out", 0) < sep && count_of(a, "--err-null") == 0);
	wpe_contain_env_free(a);
	v.streams = WPE_CONTAIN_STREAMS_NULL;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("errors dropped: --err-null, once, and no --err-out",
	         a && count_of(a, "--err-null") == 1 && count_of(a, "--err-out") == 0);
	wpe_contain_env_free(a);
	v.marks = 3;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("the seam's lines are asked of the helper with their number, before the command",
	         a && at_pair(a, "--say-mark", "3") > 0 && at_pair(a, "--say-mark", "3") < at(a, "--", at(a, "--stage2", 0)));
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);

	a_view(&v, WPE_CONTAIN_NET_OFF, 0);
	v.streams = WPE_CONTAIN_STREAMS_OUT;
	a = wpe_contain_ns_argv(&v, prog);
	shell = at(a, "sh", 0);
	chk_true("without a helper the command is run by the shell that makes its errors the output",
	         a && shell > 0 && strcmp(a[shell - 1], "exec \"$@\" 2>&1") == 0 &&
	         strcmp(a[shell - 2], "-c") == 0 && strcmp(a[shell + 1], "/bin/sh") == 0 &&
	         count_of(a, "--err-out") == 0);
	wpe_contain_env_free(a);
	v.streams = WPE_CONTAIN_STREAMS_NULL;
	a = wpe_contain_ns_argv(&v, prog);
	shell = at(a, "sh", 0);
	chk_true("... or nothing",
	         a && shell > 0 && strcmp(a[shell - 1], "exec \"$@\" 2>/dev/null") == 0);
	wpe_contain_env_free(a);
	v.streams = WPE_CONTAIN_STREAMS_MERGED;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a view that asks no parting has no shell before the command",
	         a && at(a, "exec \"$@\" 2>&1", 0) < 0 && at(a, "exec \"$@\" 2>/dev/null", 0) < 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);

	lock_view(&v, WPE_CONTAIN_LOCK_HOST);
	v.streams = WPE_CONTAIN_STREAMS_OUT;
	a = wpe_contain_host_argv(&v, prog);
	chk_true("the helper alone is told too", a && count_of(a, "--err-out") == 1);
	wpe_contain_env_free(a);
	v.streams = WPE_CONTAIN_STREAMS_OWN;
	a = wpe_contain_host_argv(&v, prog);
	chk_true("errors of its own: the helper alone is told --err-own",
	         a && count_of(a, "--err-own") == 1 && count_of(a, "--err-out") == 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);

	lock_view(&v, WPE_CONTAIN_LOCK_NS);
	v.streams = WPE_CONTAIN_STREAMS_OWN;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("errors of its own: the helper in namespaces is told --err-own",
	         a && count_of(a, "--err-own") == 1 && count_of(a, "--err-null") == 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);

	a_view(&v, WPE_CONTAIN_NET_OFF, 0);
	v.streams = WPE_CONTAIN_STREAMS_OWN;
	a = wpe_contain_ns_argv(&v, prog);
	shell = at(a, "sh", 0);
	chk_true("without a helper the shell writes the mark, then becomes the command",
	         a && shell > 0 && strcmp(a[shell - 1], "printf '\\036' >&2; exec \"$@\"") == 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

#define OWN_ERRORS_SCRIPT "printf 'engine words\\n' >&2; printf 'out\\n'"
#define SANDBOX_WORD_SAID "said: xwpe-contain: a word of the sandbox's own"

static int helper_reports(const char *what);

/** children_skip_the_leak_look - A sanitizer build of a child started from here
 * on does not look for leaks: that look needs ptrace, the sandbox denies it,
 * and its complaint lands on the command's error stream.  Every other check of
 * the sanitizer stays.  Return: what to give children_look_for_leaks_again. */
static char *children_skip_the_leak_look(void)
{
	const char *had = getenv("ASAN_OPTIONS");
	char *kept = had ? strdup(had) : NULL;
	char with[512];

	snprintf(with, sizeof with, "%s:detect_leaks=0", had ? had : "");
	setenv("ASAN_OPTIONS", with, 1);
	setenv(WPE_CONTAIN_ENV_KEEP, "ASAN_OPTIONS", 1);
	return kept;
}

static void children_look_for_leaks_again(char *had)
{
	unsetenv(WPE_CONTAIN_ENV_KEEP);
	if (had)
		setenv("ASAN_OPTIONS", had, 1);
	else
		unsetenv("ASAN_OPTIONS");
	free(had);
}

/** errors_through - A start of OWN_ERRORS_SCRIPT by @p that asks for the
 * command's error stream: each stream holds the command's words alone, and
 * the sandbox's (@sandbox_words: the seam asked for them) are in the trace. */
static void errors_through(const WpeContainProfile *p, const char *force,
                           int sandbox_words, const char *what)
{
	WpeChildSpec spec;
	char *argv[4];
	char out[256], err[512], row[160];
	char *options;
	size_t len = 0;
	ssize_t n;
	Run r;

	if (force)
		setenv(WPE_CONTAIN_ENV_FORCE, force, 1);
	else
		unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	memset(&r, 0, sizeof r);
	traced[0] = '\0';
	spec_sh(&spec, argv, OWN_ERRORS_SCRIPT, NULL);
	spec.stderr_to_stdout = 0;
	spec.command_stderr_pipe = 1;
	snprintf(row, sizeof row, "%s: the command's errors: started", what);
	options = children_skip_the_leak_look();
	chk(row, wpe_contain_start(p, &spec, &r.c, on_ended, &r), 0);
	children_look_for_leaks_again(options);
	if (!r.c.pid && !r.calls)
		return;
	wait_for_end(&r, "the end of the child with an error stream of its own");
	read_all(&r, out, sizeof out);
	while ((n = wpe_child_command_errors(&r.c, err + len, sizeof err - 1 - len)) != 0) {
		if (n < 0 && errno != EAGAIN)
			break;
		if (n > 0)
			len += (size_t)n;
	}
	err[len] = '\0';
	close(r.c.command_errors_fd);
	r.c.command_errors_fd = WPE_CHILD_NO_FD;
	snprintf(row, sizeof row, "%s: the command's errors are its words alone", what);
	chk_true(row, strcmp(err, "engine words\n") == 0);
	if (strcmp(err, "engine words\n") != 0)
		printf("  got \"%s\", trace:\n%s", err, traced);
	snprintf(row, sizeof row, "%s: its output is its own", what);
	chk_true(row, strcmp(out, "out\n") == 0);
	snprintf(row, sizeof row, "%s: the sandbox's words are in the trace", what);
	chk_true(row, !sandbox_words || strstr(traced, SANDBOX_WORD_SAID) != NULL);
}

static void test_a_commands_own_errors_are_apart_in_every_sandbox(void)
{
	clear_settings();
	errors_through(&wpe_contain_tool, WPE_CONTAIN_FORCE_NONE, 0, "no sandbox");
	if (a_sandbox_is_there()) {
		errors_through(&wpe_contain_tool, "helper-word=2", 1, "bwrap");
		errors_through(&wpe_contain_tool_web, "helper-word=2", 1, "pasta");
	}
	if (helper_reports("the command's errors under the helper alone"))
		errors_through(&wpe_contain_tool, "no-bwrap,helper-word=2", 1, "Landlock alone");
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_system_forget();
}

/* @scenario SC-ai-contain-stage2-lost-rights */
static void test_the_rights_an_older_version_lacks_are_named(void)
{
	char lost[WPE_LOCK_LOST_MAX];

	wpe_contain_lost_text(11, 1, lost, sizeof lost);
	chk_true("a kernel with everything lacks nothing", lost[0] == '\0');
	wpe_contain_lost_text(2, 1, lost, sizeof lost);
	chk_true("version 2 lacks truncate, tcp, ioctl, scope, unix path and udp, in the order they came",
	         strcmp(lost, "truncate,tcp,ioctl-dev,scope,unix-path,udp") == 0); /* gnu-ok: a Landlock right's name, no command runs */
	wpe_contain_lost_text(2, 0, lost, sizeof lost);
	chk_true("the network rights are named only for a profile whose network Landlock holds",
	         strcmp(lost, "truncate,ioctl-dev,scope,unix-path") == 0); /* gnu-ok: a Landlock right's name, no command runs */
	wpe_contain_lost_text(9, 1, lost, sizeof lost);
	chk_true("version 9 lacks only udp", strcmp(lost, "udp") == 0);
	wpe_contain_lost_text(0, 1, lost, sizeof lost);
	chk_true("no Landlock names no rights (the report says none)", lost[0] == '\0');
	wpe_contain_lost_text(2, 1, lost, 9);
	chk_true("a buffer that fits one name and its end holds that name", strcmp(lost, "truncate") == 0);
	wpe_contain_lost_text(2, 1, lost, 12);
	chk_true("a name and its comma that do not fit are left out whole",
	         strcmp(lost, "truncate") == 0); /* gnu-ok: a Landlock right's name, no command runs */
	wpe_contain_lost_text(2, 1, lost, 13);
	chk_true("one that fits is kept", strcmp(lost, "truncate,tcp") == 0);
	wpe_contain_lost_text(2, 1, lost, 8);
	chk_true("a buffer too short for the first name holds none", lost[0] == '\0');
}

/* What each hold needs, written down again here as the sentences of the design, so the table
   in we_contain_proto.h is held against a second statement and not against itself. */
static unsigned expected_holds(int abi, int filter, int fs)
{
	unsigned h = 0;

	if (fs && abi >= 3)
		h |= WPE_HOLD_OUTSIDE | WPE_HOLD_INSIDE_RO | WPE_HOLD_TERMINAL;
	if (abi >= 6)
		h |= WPE_HOLD_SIGNAL;
	if (fs && abi >= 6 && filter)
		h |= WPE_HOLD_HOST_IPC;
	if (filter)
		h |= WPE_HOLD_FILTER | WPE_HOLD_NET_OFF;
	return h;
}

/* @scenario SC-ai-contain-floor-table */
static void test_the_floor_of_each_step_is_one_table_and_one_judge(void)
{
	char words[WPE_HOLDS_TEXT_MAX], again[WPE_HOLDS_TEXT_MAX];
	unsigned always = WPE_HOLD_NNP | WPE_HOLD_LIFETIME;
	int abi, filter, fs;

	for (abi = 0; abi <= 12; abi++)
		for (filter = 0; filter <= 1; filter++)
			for (fs = 0; fs <= 1; fs++) {
				unsigned held = wpe_contain_predict(abi, filter, fs);
				unsigned missing = wpe_contain_floor_missing(WPE_STEP_NOBWRAP, 0, held | always, words, sizeof words);
				int whole = abi >= 6 && filter && fs;

				if (held != expected_holds(abi, filter, fs)) {
					chk_true("the predicted holds are the design's sentences", 0);
					printf("  abi=%d filter=%d fs=%d: %x, wanted %x\n", abi, filter, fs, held, expected_holds(abi, filter, fs));
				}
				if ((missing == 0) != whole) {
					chk_true("the step without bubblewrap is held exactly from version 6 with a filter and rules", 0);
					printf("  abi=%d filter=%d fs=%d: missing=%s\n", abi, filter, fs, words);
				}
			}
	chk_true("a version below 6 never reports the signal hold, whatever the filter: a filter cannot tell whose process a kill names",
	         (wpe_contain_predict(5, 1, 1) & WPE_HOLD_SIGNAL) == 0);
	chk_true("a version below 3 never reports the file holds (truncation)", (wpe_contain_predict(2, 1, 1) & WPE_HOLD_OUTSIDE) == 0);
	chk_true("the namespaces step has no floor of its own: its walls are the namespaces", wpe_contain_floor(WPE_STEP_NAMESPACES) == 0);
	chk_true("a step that does not exist has every hold as its floor, so nothing passes it",
	         wpe_contain_floor(WPE_STEP_COUNT) == ~0u);
	chk_true("what a start asked beyond the floor is part of what it must hold",
	         wpe_contain_floor_missing(WPE_STEP_NOBWRAP, WPE_HOLD_NET_OFF, wpe_contain_floor(WPE_STEP_NOBWRAP), words, sizeof words) ==
	         WPE_HOLD_NET_OFF && strcmp(words, "net-off") == 0);
	wpe_contain_holds_text(WPE_HOLD_OUTSIDE | WPE_HOLD_LIFETIME, words, sizeof words);
	chk_true("holds are named in the table's order", strcmp(words, "outside,lifetime") == 0);
	chk_true("and read back from the words the helper prints",
	         wpe_contain_holds_parse("outside,lifetime nnp") == (WPE_HOLD_OUTSIDE | WPE_HOLD_LIFETIME));
	chk_true("a word that is no hold is nobody's", wpe_contain_holds_parse("outsid,,x") == 0);
	wpe_contain_holds_text(wpe_contain_floor(WPE_STEP_NOBWRAP), words, sizeof words);
	snprintf(again, sizeof again, "%s", words);
	chk_true("the floor survives a round trip through its words",
	         wpe_contain_holds_parse(again) == wpe_contain_floor(WPE_STEP_NOBWRAP));
	wpe_contain_holds_text(wpe_contain_floor(WPE_STEP_NOBWRAP), words, 12);
	chk_true("a buffer too short for the next name keeps whole names only", strcmp(words, "outside") == 0);
	chk_true("a refusal is a value no wait status can be",
	         (WPE_CONTAIN_REFUSED_FLAG & 0xffff) == 0 && WPE_CONTAIN_REFUSED_FLAG > 0xffff);
}

/* @scenario SC-ai-contain-floor-no-version-reads */
static void test_the_editor_reads_no_version_number_to_decide_a_step(void)
{
	/* The grep that holds this for good is tests/check-contain-floor.sh; this row is the one that
	   a start without bubblewrap on a version below the floor is not offered, whatever it says. */
	WpeContainSystem sys;

	unsetenv(WPE_CONTAIN_ENV_FORCE);
	setenv(WPE_CONTAIN_ENV_FORCE, "no-bwrap,abi=5", 1);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (sys.supervised && sys.lock) {
		chk_true("a start capped below the floor is missing holds in the judge's own words",
		         wpe_contain_floor_missing(WPE_STEP_NOBWRAP, WPE_HOLD_NET_OFF, sys.lock_held, NULL, 0) != 0);
		chk_true("the signal hold in particular", (sys.lock_held & WPE_HOLD_SIGNAL) == 0);
	} else
		printf("SKIP: the helper is not beside the test\n");
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_system_forget();
}

/** helper_reports - Does this system give a helper that answered --probe?  Names why not. */
static int helper_reports(const char *what)
{
	WpeContainSystem sys;

	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (sys.supervised && sys.lock && wpe_contain_floor_missing(WPE_STEP_NOBWRAP, WPE_HOLD_NET_OFF, sys.lock_held, NULL, 0) == 0)
		return 1;
	printf("SKIP: %s: the helper %s\n", what, sys.supervised ? "does not hold the floor of the step here" : "is not beside the test");
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	return 0;
}

/* @scenario SC-ai-contain-stage2-report */
static void test_a_system_without_bwrap_says_what_the_helper_alone_holds(void)
{
	char line[512];
	WpeContainReport r;
	WpeContainSystem sys;

	if (!helper_reports("the helper alone"))
		return;
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NO_BWRAP, 1);
	wpe_contain_report(&wpe_contain_tool, &r);
	chk_true("the files are held by Landlock", strcmp(r.fs, "landlock") == 0);
	chk_true("the network is off, by the kernel's rules or by the filter", strncmp(r.net, "off", 3) == 0);
	chk_true("there are no processes to hide", strcmp(r.pid, "none") == 0);
	chk_true("a folder inside the workspace is read-only as a whole (the top is fixed): the report says so",
	         strcmp(r.git, "ro") == 0);
	chk_true("signals and devices are named: the scope hides the user's programs, the devices are files",
	         strcmp(r.signal, "landlock-scope") == 0 && strcmp(r.dev, "minimal") == 0);
	chk_true("what is held is the helper's measured words, floor first",
	         strstr(r.holds, "outside") != NULL && strstr(r.holds, "signal") != NULL &&
	         strstr(r.holds, "lifetime") != NULL);
	chk_true("the report names the version and the filter",
	         r.landlock[0] >= '1' && r.landlock[0] <= '9' &&
	         (strcmp(r.seccomp, "libseccomp") == 0 || strcmp(r.seccomp, "table") == 0));
	chk_true("it counts as held", r.held == 1);
	wpe_contain_report(&wpe_contain_cli_text, &r);
	chk_true("an engine's view is still the namespaces' business: nothing held without them",
	         strcmp(r.fs, "none") == 0);
	setenv(WPE_CONTAIN_ENV_FORCE, "no-bwrap,abi=5", 1);
	wpe_contain_report(&wpe_contain_tool, &r);
	wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
	chk_true("a kernel with version 5 says what it lacks",
	         strstr(line, "landlock=5(lacks scope,unix-path,udp)") != NULL);
	chk_true("and holds nothing: below the floor the step is refused, the report does not claim a wall",
	         strstr(line, "fs=none") != NULL && r.held == 0 && strstr(r.why, "not started") != NULL);
	chk_true("and the row names the holds that are missing",
	         strstr(r.why, "signal") != NULL);
	chk_true("the seam is named", strstr(line, "forced=no-bwrap,abi=5") != NULL);
	setenv(WPE_CONTAIN_ENV_FORCE, "no-bwrap,abi=2", 1);
	wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
	chk_true("version 2 says it lacks truncate", strstr(line, "lacks truncate,tcp,ioctl-dev") != NULL);
	chk_true("and holds nothing", strstr(line, "fs=none") != NULL);
	setenv(WPE_CONTAIN_ENV_FORCE, "abi=5", 1);
	wpe_contain_system(&sys);
	chk_true("a cap alone leaves the namespaces and caps the version: the helper measured no signal scope",
	         sys.lock_abi_cap == 5 && !(sys.lock_held & WPE_HOLD_SIGNAL));
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_system(&sys);
	chk_true("the seam none takes the helper's restrictions away too", sys.lock == 0 && sys.lock_held == 0);
}

/* @scenario SC-ai-contain-host-refusal-kind */
static void test_a_host_plan_refusal_is_the_sandboxs_and_a_long_workspace_is_not(void)
{
	char out[OUT_MAX], deep[8192];
	size_t len = 0;
	int rc;

	if (!helper_reports("the host plan"))
		return;
	setenv(WPE_CONTAIN_ENV_FORCE, "no-bwrap,abi=5", 1);   /* a kernel below the floor, no namespace: the host plan refuses */
	reset_notes();
	rc = run_through(&wpe_contain_tool, "echo x", NULL, out, sizeof out, NULL);
	chk("a floor the host lacks refuses the start", rc, -1);
	chk("and the reason is the sandbox's own refusal", wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_PLAN_HOST);
	while (len + 2 < sizeof deep) {
		deep[len++] = '/';
		deep[len++] = 'a';
	}
	deep[len] = '\0';
	reset_notes();
	rc = run_through(&wpe_contain_tool, "echo x", deep, out, sizeof out, NULL);
	chk("a workspace that is too long refuses the start", rc, -1);
	chk("with a reason that is a path problem, not the sandbox's",
	    wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_PLAN_OTHER);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	reset_notes();
}

/* @scenario SC-ai-contain-96 */
static void test_a_place_is_bound_once_and_a_link_name_is_made_after_the_masks(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	int i, binds = 0, ro_at = -1, mask, link;

	a_view(&v, WPE_CONTAIN_NET_OFF, 0);
	wpe_contain_list_add(&v.ro, "/home/u/ws/.git");       /* the same place, writable and read-only */
	wpe_contain_list_add(&v.links, "/home/u/ln");
	wpe_contain_list_add(&v.link_targets, "/home/u/ws");
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	for (i = 0; a[i]; i++)
		if (strcmp(a[i], "/home/u/ws/.git") == 0 && i > 0 &&
		    (strcmp(a[i - 1], "--bind") == 0 || strcmp(a[i - 1], "--ro-bind") == 0)) {
			binds++;
			if (strcmp(a[i - 1], "--ro-bind") == 0)
				ro_at = i;
		}
	chk("the place is bound once", binds, 1);
	chk_true("and the read-only mention wins", ro_at > 0);
	mask = at_pair(a, "--tmpfs", "/home/u/ws/.ssh");
	link = at_pair(a, "--symlink", "/home/u/ws");
	chk_true("the link name is made after the masks, by --symlink", link > mask && mask > 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/** rm_one - nftw callback: remove one entry of the test's own tree. */
static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st; (void)flag; (void)ftw;
	return remove(path);
}

/** rm_tree - Remove the tree @root the test made, by its exact path, links not followed. */
static void rm_tree(const char *root)
{
	nftw(root, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}

/** mk_dir - Make a folder (and its parents' absence is a failure of the test). */
static void mk_dir(const char *path)
{
	if (mkdir(path, 0755) != 0)
		printf("FAIL: mkdir %s: %s\n", path, strerror(errno));
}

/** mk_file - Make a file holding @text. */
static void mk_file(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");

	if (!fp) {
		printf("FAIL: open %s: %s\n", path, strerror(errno));
		return;
	}
	fputs(text, fp);
	fclose(fp);
}

/** has_entry - How many entries of @s have @kind and a path ending with @tail. */
static int has_entry(const WpeGitScan *s, int kind, const char *tail)
{
	size_t i, n = 0, tl = strlen(tail);

	for (i = 0; i < s->n; i++) {
		size_t pl = strlen(s->v[i].path);

		if (s->v[i].kind == kind && pl >= tl && strcmp(s->v[i].path + pl - tl, tail) == 0)
			n++;
	}
	return (int)n;
}

/** the_walk_in_parts_finds_the_same - A look in the smallest parts takes more than one and finds @entries below @root. */
static void the_walk_in_parts_finds_the_same(const char *root, size_t entries)
{
	WpeGitWalk k;
	int parts = 0, rc;

	chk("the look in parts begins", wpe_git_walk_begin(&k, root), 0);
	do {
		/* a time long gone: each part ends after one folder */
		rc = wpe_git_walk_on(&k, -1);
		parts++;
	} while (rc > 0);
	chk("it ends well", rc, 0);
	chk("it gives the editor back in between", parts > 3, 1);
	chk("it finds the same entries", (int)k.found.n, (int)entries);
	chk("a repository below is one of them", has_entry(&k.found, WPE_GIT_FOLDER, "/sub/inner/.git"), 1);
	wpe_git_walk_free(&k);
}

/* @scenario SC-ai-contain-97 */
static void test_the_scan_finds_every_git_entry_a_workspace_holds(void)
{
	char root[] = "/var/tmp/xwpe-gs-XXXXXX", p[PATH_MAX];
	WpeGitScan s;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	snprintf(p, sizeof p, "%s/.git", root);                mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/HEAD", root);           mk_file(p, "ref: refs/heads/main\n");
	snprintf(p, sizeof p, "%s/.git/objects", root);        mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/refs", root);           mk_dir(p);
	snprintf(p, sizeof p, "%s/sub", root);                 mk_dir(p);
	snprintf(p, sizeof p, "%s/sub/inner", root);           mk_dir(p);
	snprintf(p, sizeof p, "%s/sub/inner/.git", root);      mk_dir(p);
	snprintf(p, sizeof p, "%s/wt", root);                  mk_dir(p);
	snprintf(p, sizeof p, "%s/wt/.git", root);
	{
		char line[PATH_MAX + 16];

		snprintf(line, sizeof line, "gitdir: %s/.git\n", root);
		mk_file(p, line);
	}
	snprintf(p, sizeof p, "%s/ln", root);                  mk_dir(p);
	snprintf(p, sizeof p, "%s/ln/.git", root);
	if (symlink("/nonexistent", p) != 0)
		printf("FAIL: symlink: %s\n", strerror(errno));
	snprintf(p, sizeof p, "%s/bare", root);                mk_dir(p);
	snprintf(p, sizeof p, "%s/bare/HEAD", root);           mk_file(p, "ref: refs/heads/main\n");
	snprintf(p, sizeof p, "%s/bare/objects", root);        mk_dir(p);
	snprintf(p, sizeof p, "%s/bare/refs", root);           mk_dir(p);
	chk("the scan runs", wpe_git_scan(root, &s), 0);
	chk("the workspace's own .git folder", has_entry(&s, WPE_GIT_FOLDER, "/.git") >= 1, 1);
	chk("a repository below it", has_entry(&s, WPE_GIT_FOLDER, "/sub/inner/.git"), 1);
	chk("a .git file with a gitdir line", has_entry(&s, WPE_GIT_FILE, "/wt/.git"), 1);
	chk("a link named .git, watched only", has_entry(&s, WPE_GIT_LINK, "/ln/.git"), 1);
	chk("a folder of the bare shape", has_entry(&s, WPE_GIT_BARE, "/bare"), 1);
	chk("no bound was hit", s.partial, 0);
	the_walk_in_parts_finds_the_same(root, s.n);
	wpe_git_scan_free(&s);
	chk("the look for the own one alone runs", wpe_git_scan_own(root, &s), 0);
	chk("the own one is there", has_entry(&s, WPE_GIT_FOLDER, "/.git"), 1);
	chk("no folder below was looked at", (int)s.folders + has_entry(&s, WPE_GIT_FOLDER, "/sub/inner/.git"), 0);
	wpe_git_scan_free(&s);
	snprintf(p, sizeof p, "%s/bare", root);
	chk("from a folder without one", wpe_git_scan_own(p, &s), 0);
	chk("the one above is found", s.n == 2 && s.v[1].outside, 1);
	wpe_git_scan_free(&s);
	rm_tree(root);
}

/** is_known_as_gits - Does the last scan know the folder NAME below @root as one of git's own? */
static int is_known_as_gits(const char *root, const char *name)
{
	char p[PATH_MAX];
	struct stat st;

	snprintf(p, sizeof p, "%s/%s", root, name);
	return stat(p, &st) == 0 && wpe_git_scan_is_git_folder(st.st_dev, st.st_ino);
}

/* @scenario SC-ai-contain-git-behind-a-file */
/* A .git file leads to a folder that git takes for its own: it is git's, also when its objects are elsewhere.
   One that leads to a folder of the user's makes nothing of it: his files there are still looked at. */
static void test_a_git_folder_behind_a_git_file_is_gits_own(void)
{
	char root[] = "/var/tmp/xwpe-gb-XXXXXX", p[PATH_MAX];
	WpeGitScan s;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	snprintf(p, sizeof p, "%s/bare", root);                mk_dir(p);
	snprintf(p, sizeof p, "%s/bare/HEAD", root);           mk_file(p, "ref: refs/heads/main\n");
	snprintf(p, sizeof p, "%s/bare/objects", root);        mk_dir(p);
	snprintf(p, sizeof p, "%s/bare/refs", root);           mk_dir(p);
	snprintf(p, sizeof p, "%s/apart", root);               mk_dir(p);
	snprintf(p, sizeof p, "%s/apart/HEAD", root);          mk_file(p, "ref: refs/heads/other\n");
	snprintf(p, sizeof p, "%s/apart/commondir", root);     mk_file(p, "../bare\n");
	snprintf(p, sizeof p, "%s/tree", root);                mk_dir(p);
	snprintf(p, sizeof p, "%s/tree/.git", root);           mk_file(p, "gitdir: ../apart\n");
	snprintf(p, sizeof p, "%s/src", root);                 mk_dir(p);
	snprintf(p, sizeof p, "%s/src/main.c", root);          mk_file(p, "his\n");
	snprintf(p, sizeof p, "%s/odd", root);                 mk_dir(p);
	snprintf(p, sizeof p, "%s/odd/.git", root);            mk_file(p, "gitdir: ../src\n");
	chk("the scan runs", wpe_git_scan(root, &s), 0);
	chk("the folder of the bare shape is git's", is_known_as_gits(root, "bare"), 1);
	chk("the one a .git file leads to is git's too", is_known_as_gits(root, "apart"), 1);
	chk("a folder of his that a .git file names is not", is_known_as_gits(root, "src"), 0);
	chk("nor is the work tree", is_known_as_gits(root, "tree"), 0);
	wpe_git_scan_free(&s);
	rm_tree(root);
}

/* @scenario SC-ai-contain-r5-scan */
static void test_the_scan_has_no_depth_limit_sees_the_root_and_names_reftable(void)
{
	char root[] = "/var/tmp/xwpe-gd-XXXXXX", p[PATH_MAX];
	WpeGitScan s;
	int i;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	/* a chain of 120 folders (a path near PATH_MAX would be partial, this one is not),
	   a repository at the bottom: the old walk stopped at eight and the recursive one
	   needed a stack frame for each */
	snprintf(p, sizeof p, "%s", root);
	for (i = 0; i < 120; i++) {
		size_t n = strlen(p);

		snprintf(p + n, sizeof p - n, "/d%d", i);
		mk_dir(p);
	}
	{
		char git[PATH_MAX];

		snprintf(git, sizeof git, "%s/.git", p);
		mk_dir(git);
		snprintf(git, sizeof git, "%s/.git/reftable", p);
		mk_dir(git);
	}
	/* the root itself of the bare shape */
	snprintf(p, sizeof p, "%s/HEAD", root);                mk_file(p, "ref: refs/heads/main\n");
	snprintf(p, sizeof p, "%s/objects", root);             mk_dir(p);
	snprintf(p, sizeof p, "%s/refs", root);                mk_dir(p);
	chk("the scan runs", wpe_git_scan(root, &s), 0);
	chk("the repository 120 folders down is an entry", has_entry(&s, WPE_GIT_FOLDER, "/d119/.git"), 1);
	chk("the root is an entry of the bare shape", has_entry(&s, WPE_GIT_BARE, root + strlen("/var/tmp")), 1);
	chk("the walk was whole", s.partial, 0);
	chk("the repository that keeps its refs in reftable says so", s.n >= 2 && s.v[0].reftable + s.v[1].reftable == 1, 1);
	wpe_git_scan_free(&s);
	rm_tree(root);
}

/** mark_is - Does the file @path get the tool word @tool (NULL: no mark) when it is not executable? */
static int mark_is(const char *path, const char *tool)
{
	const char *got = wpe_runmark_of(path, 0, 0);

	if (!tool)
		return got == NULL;
	return got != NULL && strcmp(got, tool) == 0;
}

/* @scenario SC-ai-contain-r5-runmark */
static void test_the_review_marks_what_your_tools_run(void)
{
	static const char *const names_the_edit_tool_asks_about[] = {
		"xwperc", ".xwpe-ai.md", "AGENTS.md", "CLAUDE.md", "QWEN.md", ".claude/settings.json",
		".mcp.json", ".qwen/settings.json", ".husky/pre-commit", ".pre-commit-config.yaml",
		"lefthook.yml", "lefthook.yaml", ".lefthook.yml", ".lefthook.yaml", "lefthook-local.yml",
		"lefthook-local.yaml", ".gitmodules", "sub/.gitattributes", NULL
	};
	const char *words[4];
	char line[256];
	int i;

	chk("a Makefile is run by make", mark_is("Makefile", "make runs"), 1);
	chk("so is one below a folder, and a *.mk file", mark_is("sub/Makefile", "make runs") && mark_is("rules.mk", "make runs"), 1);
	chk("package.json is run by npm", mark_is("package.json", "npm runs"), 1);
	chk("a workflow file is run by CI", mark_is(".github/workflows/ci.yml", "CI runs"), 1);
	chk("a name that only ends like a workflow folder is not", mark_is("x.github/workflows/ci.yml", NULL), 1);
	chk(".envrc", mark_is(".envrc", "shell runs"), 1);
	chk("a VS Code task file", mark_is(".vscode/tasks.json", "VS Code runs"), 1);
	chk("a husky hook below the husky folder", mark_is(".husky/_/pre-commit", "git runs"), 1);
	chk("a plain notes file carries no mark", mark_is("notes.txt", NULL), 1);
	chk("the default rule: executable after the run", strcmp(wpe_runmark_of("run.sh", 1, 0), "runs") == 0, 1);
	chk("the default rule: begins with #!", strcmp(wpe_runmark_of("tool", 0, 1), "runs") == 0, 1);
	for (i = 0; names_the_edit_tool_asks_about[i]; i++) {
		if (wpe_runmark_by_name(names_the_edit_tool_asks_about[i]) == NULL)
			printf("FAIL: the edit tool asks about %s, the table does not name it\n",
			       names_the_edit_tool_asks_about[i]);
		chk("every name the edit tool asks about is in the table", wpe_runmark_by_name(names_the_edit_tool_asks_about[i]) != NULL, 1);
	}
	words[0] = "git runs"; words[1] = NULL; words[2] = "make runs"; words[3] = "git runs";
	wpe_runmark_summary(words, 4, line, sizeof line);
	chk("the summary counts the marked rows by tool", strcmp(line,
	    "3 of 4 changed files are run by your tools (git 2, make 1). They are listed first.") == 0, 1);
	words[0] = NULL; words[2] = NULL; words[3] = NULL;
	wpe_runmark_summary(words, 4, line, sizeof line);
	chk("no marked row, no line", line[0], 0);
}

/** facts_add - Append one "origin NUL key NL value NUL" pair, the shape of `git config --show-origin --list -z`. */
static size_t facts_add(char *buf, size_t at, const char *origin, const char *key, const char *value)
{
	at += (size_t)sprintf(buf + at, "%s", origin) + 1;
	at += (size_t)sprintf(buf + at, "%s\n%s", key, value) + 1;
	return at;
}

/* @scenario SC-ai-contain-128 */
/* @scenario SC-ai-contain-r5-facts-c: replaces the old reading of a config by the editor itself.
   Old SC-ai-contain-128 asserted: an include by ".." names the workspace's file folded (here: the
   include is a place git reads), an inactive include is offered (here: read as a place too), a quoted
   hooks path is a place (git's answer is already unquoted: the folder is a hooks place), the user's own
   config is followed into its include (git lists the included file as its own origin). */
static void test_the_facts_git_gave_name_what_it_reads_and_runs(void)
{
	char root[] = "/var/tmp/xwpe-gf-XXXXXX", p[PATH_MAX], ws[PATH_MAX], q[PATH_MAX], big[4096];
	WpeGitFacts f;
	size_t at = 0;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	snprintf(ws, sizeof ws, "%s/ws", root);          mk_dir(ws);
	snprintf(p, sizeof p, "%s/ws/.git", root);       mk_dir(p);
	snprintf(p, sizeof p, "%s/ws/tools", root);      mk_dir(p);
	snprintf(p, sizeof p, "%s/ws/real", root);       mk_dir(p);
	snprintf(p, sizeof p, "%s/ws/hk", root);
	snprintf(q, sizeof q, "%s/ws/real", root);
	if (symlink("real", p) != 0)
		printf("FAIL: symlink: %s\n", strerror(errno));
	wpe_gitfacts_init(&f);
	at = facts_add(big, at, "file:.git/config", "include.path", "../tools/extra.cfg");
	at = facts_add(big, at, "file:.git/config", "includeif.onbranch:feature.path", "inactive.cfg");
	at = facts_add(big, at, "file:.git/config", "alias.go", "!./tools/a.sh arg");
	at = facts_add(big, at, "file:.git/config", "filter.x.clean", "sh \"./tools/my clean\"");
	at = facts_add(big, at, "file:.git/config", "core.hookspath", "hk");
	at = facts_add(big, at, "command line:", "core.fsmonitor", "false");
	chk("the listing is taken", wpe_gitfacts_take_config(&f, big, at, ws), 0);
	chk("the answer for the hooks folder is taken", wpe_gitfacts_take_hooks(&f, "hk\n", ws), 0);

	snprintf(p, sizeof p, "%s/ws/hk/pre-commit", root);
	chk_true("a hook under the hooks folder is run by git", wpe_gitfacts_mark(&f, p) && !strcmp(wpe_gitfacts_mark(&f, p), "git runs"));
	snprintf(p, sizeof p, "%s/ws/real/pre-commit", root);
	chk_true("a hook behind a link the hooks folder is, by its resolved path", wpe_gitfacts_mark(&f, p) && !strcmp(wpe_gitfacts_mark(&f, p), "git runs"));
	snprintf(p, sizeof p, "%s/ws/hk", root);
	chk_true("the link itself is marked", wpe_gitfacts_mark(&f, p) != NULL);
	snprintf(p, sizeof p, "%s/ws/tools/a.sh", root);
	chk_true("a script an alias names (after a leading !)", wpe_gitfacts_mark(&f, p) && !strcmp(wpe_gitfacts_mark(&f, p), "git runs"));
	snprintf(p, sizeof p, "%s/ws/tools/my clean", root);
	chk_true("a quoted word with a space, the second word of a filter", wpe_gitfacts_mark(&f, p) && !strcmp(wpe_gitfacts_mark(&f, p), "git runs"));
	snprintf(p, sizeof p, "%s/ws/tools/extra.cfg", root);
	chk_true("an include by .. is a place git reads, though absent", wpe_gitfacts_mark(&f, p) && !strcmp(wpe_gitfacts_mark(&f, p), "git reads"));
	snprintf(p, sizeof p, "%s/ws/.git/inactive.cfg", root);
	chk_true("an include that is not active is a place git reads", wpe_gitfacts_mark(&f, p) && !strcmp(wpe_gitfacts_mark(&f, p), "git reads"));
	snprintf(p, sizeof p, "%s/ws/.git/config", root);
	chk_true("the config file itself is a place git reads", wpe_gitfacts_mark(&f, p) && !strcmp(wpe_gitfacts_mark(&f, p), "git reads"));
	snprintf(p, sizeof p, "%s/ws/tools/notes.txt", root);
	chk_true("a file no value names is not marked", wpe_gitfacts_mark(&f, p) == NULL);
	chk("a listing that stops after an origin is cut short, not an error", wpe_gitfacts_take_config(&f, "file:x", 6, ws), 0);
	chk("no answer failed", f.failed, 0);
	wpe_gitfacts_fail(&f);
	chk("a missing answer says the facts are incomplete", f.failed, 1);
	wpe_gitfacts_free(&f);
	rm_tree(root);
}

/* Keep @f as asked while nothing moved: its files are noted now, just before. */
static const WpeGitFacts *put_still(const char *dir, WpeGitFacts *f)
{
	WpeGitFactsBefore before;
	const WpeGitFacts *kept;

	memset(&before, 0, sizeof before);
	wpe_gitfacts_before_repository(&before, dir, NULL, NULL);
	wpe_gitfacts_before_answer(&before, f);
	kept = wpe_gitfacts_cache_put(dir, f, NULL, &before);
	wpe_gitfacts_before_free(&before);
	return kept;
}

/* @scenario SC-ai-contain-facts-stood-still */
static void test_an_answer_is_kept_only_when_its_files_stood_still_under_the_question(void)
{
	char root[] = "/var/tmp/xwpe-gs-XXXXXX", cfg[PATH_MAX], org[PATH_MAX + 8], inc[PATH_MAX], end[PATH_MAX], big[2048];
	WpeGitFactsBefore before;
	WpeGitFacts f;
	size_t at;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	snprintf(cfg, sizeof cfg, "%s/.git", root);          mk_dir(cfg);
	snprintf(cfg, sizeof cfg, "%s/.git/config", root);   mk_file(cfg, "[core]\n");
	snprintf(org, sizeof org, "file:%s", cfg);
	snprintf(inc, sizeof inc, "%s/inc.cfg", root);
	snprintf(end, sizeof end, "%s/end.cfg", root);
	wpe_gitfacts_cache_clear();
	memset(&before, 0, sizeof before);
	wpe_gitfacts_before_repository(&before, root, NULL, NULL);
	wpe_gitfacts_init(&f);
	at = facts_add(big, 0, org, "core.hookspath", "old");
	chk("the old text's listing", wpe_gitfacts_take_config(&f, big, at, root), 0);
	mk_file(cfg, "[core]\n\thooksPath = new\n");
	chk_true("the config changed under the question: not kept", wpe_gitfacts_cache_put(root, &f, NULL, &before) == NULL);
	chk("and it is to be asked again", f.moved, 1);
	chk_true("nothing is there for it", wpe_gitfacts_cache_get(root) == NULL);
	wpe_gitfacts_free(&f);
	wpe_gitfacts_before_free(&before);

	wpe_gitfacts_before_repository(&before, root, NULL, NULL);
	at = facts_add(big, 0, org, "include.path", inc);
	chk("a listing that names an include nobody knew of", wpe_gitfacts_take_config(&f, big, at, root), 0);
	chk_true("a file that was not looked at before proves nothing", wpe_gitfacts_cache_put(root, &f, NULL, &before) == NULL && f.moved);
	wpe_gitfacts_before_free(&before);
	wpe_gitfacts_before_repository(&before, root, NULL, NULL);
	wpe_gitfacts_before_answer(&before, &f);
	wpe_gitfacts_free(&f);
	chk("the same listing, asked again", wpe_gitfacts_take_config(&f, big, at, root), 0);
	chk_true("now it was: kept", wpe_gitfacts_cache_put(root, &f, NULL, &before) != NULL);
	wpe_gitfacts_before_free(&before);

	chk("the include becomes a link", symlink("end.cfg", inc), 0);
	mk_file(end, "[core]\n");
	at = facts_add(big, 0, org, "include.path", inc);
	chk("a listing with it", wpe_gitfacts_take_config(&f, big, at, root), 0);
	chk_true("kept", put_still(root, &f) && wpe_gitfacts_cache_get(root));
	mk_file(end, "[core]\n\thooksPath = made\n");
	chk_true("the file at the link's end changed: stale", wpe_gitfacts_cache_get(root) == NULL);

	wpe_gitfacts_before_repository(&before, root, NULL, NULL);
	wpe_gitfacts_init(&f);
	wpe_gitfacts_refuse(&f);
	mk_file(cfg, "[core]\n\thooksPath = mended\n");
	chk_true("git refused a text that is there no more: the last answer is not held for it",
	         wpe_gitfacts_cache_put(root, &f, NULL, &before) == NULL && f.moved);
	wpe_gitfacts_free(&f);
	wpe_gitfacts_before_free(&before);
	wpe_gitfacts_cache_clear();
	rm_tree(root);
}

/** held_marks - Does the answer kept for @dir know @file, below the home folder @home, as one of git's? */
static int held_marks(const WpeGitFacts *held, const char *home, const char *file)
{
	char p[PATH_MAX];

	snprintf(p, sizeof p, "%s/%s", home, file);
	return held && wpe_gitfacts_mark(held, p) != NULL;
}

/* @scenario SC-ai-contain-held-home */
/* Git cannot read the config any more, and its last answer is held.  The user database then gives another home for a
   name in it: a hook there is as much git's as one in the home before, whichever comes first, and both stay so in the
   task after it. */
static void test_a_held_answer_knows_a_home_that_moved(void)
{
	char root[] = "/var/tmp/xwpe-gh-XXXXXX", cfg[PATH_MAX], org[PATH_MAX + 8], was[PATH_MAX], now[PATH_MAX], big[2048];
	const WpeGitFacts *held;
	WpeGitFacts f;
	size_t at;
	int tries;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	snprintf(cfg, sizeof cfg, "%s/.git", root);          mk_dir(cfg);
	snprintf(cfg, sizeof cfg, "%s/.git/config", root);   mk_file(cfg, "[core]\n");
	snprintf(org, sizeof org, "file:%s", cfg);
	snprintf(was, sizeof was, "%s/home-a", root);        mk_dir(was);
	snprintf(now, sizeof now, "%s/home-b", root);        mk_dir(now);
	wpe_gitfacts_cache_clear();
	wpe_gitfacts_home_set("moves", was);
	wpe_gitfacts_init(&f);
	at = facts_add(big, 0, org, "core.hookspath", "~moves/hooks");
	at = facts_add(big, at, org, "include.path", "~moves/more.cfg");
	chk("the listing with the name", wpe_gitfacts_take_config(&f, big, at, root), 0);
	held = put_still(root, &f);
	chk("its hooks folder is in the first home", held_marks(held, was, "hooks/pre-commit"), 1);
	chk("and not in the other", held_marks(held, now, "hooks/pre-commit"), 0);
	mk_file(cfg, "[core\n");
	wpe_gitfacts_homes_new_task();
	wpe_gitfacts_home_set("moves", now);
	for (tries = 0; tries < 2; tries++) {
		wpe_gitfacts_init(&f);
		wpe_gitfacts_refuse(&f);
		held = put_still(root, &f);
		chk("git refuses it: the last answer is held", held && held->held, 1);
		chk("the hooks in the new home are git's", held_marks(held, now, "hooks/pre-commit"), 1);
		chk("the config file there too", held_marks(held, now, "more.cfg"), 1);
		chk("those in the old one still are", held_marks(held, was, "hooks/pre-commit"), 1);
		chk("another file of the new home is not", held_marks(held, now, "notes.txt"), 0);
		wpe_gitfacts_homes_new_task();
		mk_file(cfg, "[core more\n");
	}
	wpe_gitfacts_cache_clear();
	rm_tree(root);
}

/* @scenario SC-ai-contain-r5-facts-cache */
static void test_the_answer_kept_for_a_workspace_goes_stale_with_its_config_files(void)
{
	char root[] = "/var/tmp/xwpe-gc-XXXXXX", cfg[PATH_MAX], org[PATH_MAX + 8], ws[PATH_MAX], big[2048];
	char inc[PATH_MAX];
	WpeGitFacts f;
	const WpeGitFacts *kept;
	size_t at = 0;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	snprintf(ws, sizeof ws, "%s/ws", root);        mk_dir(ws);
	snprintf(cfg, sizeof cfg, "%s/config", root);  mk_file(cfg, "[core]\n");
	snprintf(org, sizeof org, "file:%s", cfg);
	snprintf(inc, sizeof inc, "%s/inc.cfg", root);        /* an include that is not there yet */
	wpe_gitfacts_cache_clear();
	chk_true("nothing is kept before anything is asked", wpe_gitfacts_cache_get(ws) == NULL);
	wpe_gitfacts_init(&f);
	at = facts_add(big, at, org, "core.hookspath", "hk");
	at = facts_add(big, at, org, "include.path", inc);
	chk("the listing is taken", wpe_gitfacts_take_config(&f, big, at, ws), 0);
	chk("the answer is kept", (kept = put_still(ws, &f)) != NULL, 1);
	chk("the facts moved into the cache", (long)f.n, 0);
	chk_true("a fresh answer is given back", wpe_gitfacts_cache_get(ws) == kept);
	mk_file(cfg, "[core]\n\thooksPath = elsewhere\n");
	chk_true("a config file that changed makes the answer stale", wpe_gitfacts_cache_get(ws) == NULL);
	chk_true("a stale answer is forgotten", wpe_gitfacts_cache_get(ws) == NULL);
	wpe_gitfacts_init(&f);
	at = 0;
	at = facts_add(big, at, org, "include.path", inc);
	chk("the second listing is taken", wpe_gitfacts_take_config(&f, big, at, ws), 0);
	chk("the second answer is kept", put_still(ws, &f) != NULL, 1);
	chk_true("fresh again", wpe_gitfacts_cache_get(ws) != NULL);
	mk_file(inc, "[core]\n\thooksPath = made\n");
	chk_true("an include that is made after the answer makes it stale", wpe_gitfacts_cache_get(ws) == NULL);
	wpe_gitfacts_init(&f);
	wpe_gitfacts_fail(&f);
	chk_true("an incomplete answer is not kept", put_still(ws, &f) == NULL);
	chk_true("and nothing is there for it", wpe_gitfacts_cache_get(ws) == NULL);
	wpe_gitfacts_free(&f);
	wpe_gitfacts_cache_clear();
	snprintf(inc, sizeof inc, "%s/HEAD", root);
	snprintf(big, sizeof big, "%s/hk\n%s\n", ws, inc);       /* the hooks folder, and a file the answer hangs on */
	wpe_gitfacts_init(&f);
	chk("the hooks folder and the file are taken", wpe_gitfacts_take_hooks(&f, big, ws), 0);
	chk("that file is no place of git's", (long)f.n, 1);
	chk_true("the answer is kept while the file is not there", put_still(ws, &f) && wpe_gitfacts_cache_get(ws));
	mk_file(inc, "ref: refs/heads/a\n");
	chk_true("the file is made: the answer is stale", wpe_gitfacts_cache_get(ws) == NULL);
	wpe_gitfacts_init(&f);
	wpe_gitfacts_refuse(&f);
	kept = put_still(ws, &f);
	chk_true("git refuses now: its last answer is held", kept && kept->held && kept->n == 1);
	chk_true("a held answer is given back", wpe_gitfacts_cache_get(ws) == kept);
	mk_file(inc, "ref: refs/heads/b\n");
	chk_true("until a file changes again", wpe_gitfacts_cache_get(ws) == NULL);
	wpe_gitfacts_cache_clear();
	wpe_gitfacts_init(&f);
	wpe_gitfacts_refuse(&f);
	chk_true("a refusal with no answer before it holds nothing", put_still(ws, &f) == NULL);
	wpe_gitfacts_free(&f);
	wpe_gitfacts_cache_clear();
	rm_tree(root);
}

/* @scenario SC-ai-contain-r5-runmark-ask */
static void test_the_names_the_edit_tool_asks_about_are_entries_of_the_review_table(void)
{
	static const char *const asks[] = {
		"xwperc", ".xwpe-ai.md", "AGENTS.md", "CLAUDE.md", "QWEN.md", ".claude", ".mcp.json", ".qwen",
		".husky", ".pre-commit-config.yaml", "lefthook.yml", "lefthook.yaml", ".lefthook.yml",
		".lefthook.yaml", "lefthook-local.yml", "lefthook-local.yaml", ".gitmodules", NULL
	};
	int i;

	for (i = 0; asks[i]; i++) {
		char what[128], below[128];

		snprintf(what, sizeof what, "the edit tool asks about %s", asks[i]);
		chk_true(what, wpe_runmark_edit_asks(asks[i], strlen(asks[i])));
		snprintf(what, sizeof what, "the review table marks %s (or a file below it)", asks[i]);
		snprintf(below, sizeof below, "%s/x", asks[i]);
		chk_true(what, wpe_runmark_by_name(asks[i]) != NULL || wpe_runmark_by_name(below) != NULL);
	}
	chk_true("the comparison ignores case", wpe_runmark_edit_asks("XWPERC", 6));
	chk_true("a name that only starts the same is not asked", !wpe_runmark_edit_asks("xwperc2", 7));
	chk_true("a Makefile is marked but not asked", !wpe_runmark_edit_asks("Makefile", 8) &&
	         wpe_runmark_by_name("Makefile") != NULL);
	chk_true("the length bounds the name: the first component of a path", wpe_runmark_edit_asks("xwperc/sub", 6));
}

/* @scenario SC-ai-contain-r5-runhash */
static void test_the_hash_record_judges_a_file_by_what_is_in_it(void)
{
	char root[] = "/var/tmp/xwpe-rh-XXXXXX", f[PATH_MAX], l[PATH_MAX], pipe_[PATH_MAX], d[PATH_MAX], gone[PATH_MAX];
	char hex[WPE_RUNHASH_HEX];
	WpeRunHashes then, now;
	WpeRunHashJudgement j = WPE_RUNHASH_SAME;
	const WpeRunHash *e;

	if (!mkdtemp(root)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return;
	}
	wpe_runhash_sha256_hex("", 0, hex);
	chk_true("the digest of nothing", !strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
	wpe_runhash_sha256_hex("abc", 3, hex);
	chk_true("the digest of abc", !strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
	wpe_runhash_sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, hex);
	chk_true("the digest of a message over a block boundary",
	         !strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
	snprintf(f, sizeof f, "%s/f", root);        mk_file(f, "one\n");
	snprintf(l, sizeof l, "%s/l", root);        if (symlink("f", l) != 0) printf("FAIL: symlink\n");
	snprintf(pipe_, sizeof pipe_, "%s/p", root); if (mkfifo(pipe_, 0600) != 0) printf("FAIL: mkfifo\n");
	snprintf(d, sizeof d, "%s/d", root);        mk_dir(d);
	snprintf(gone, sizeof gone, "%s/gone", root);
	wpe_runhash_init(&then);
	chk("a file is noted", wpe_runhash_note(&then, f, WPE_RUNHASH_MARKED), 0);
	chk("a link is noted", wpe_runhash_note(&then, l, WPE_RUNHASH_MARKED), 0);
	chk("a pipe is noted without being opened", wpe_runhash_note(&then, pipe_, WPE_RUNHASH_MARKED), 0);
	chk("a folder is noted", wpe_runhash_note(&then, d, WPE_RUNHASH_MARKED), 0);
	chk("a name with nothing there is noted", wpe_runhash_note(&then, gone, WPE_RUNHASH_STEERS), 0);
	e = wpe_runhash_find(&then, pipe_);
	chk_true("the pipe is something else", e && e->state == WPE_RUNHASH_OTHER);
	e = wpe_runhash_find(&then, l);
	chk_true("the link has its own state", e && e->state == WPE_RUNHASH_LINK);
	chk("noting twice keeps one note", wpe_runhash_note(&then, f, WPE_RUNHASH_STEERS), 0);
	chk("and the stronger class", (long)wpe_runhash_find(&then, f)->cls, WPE_RUNHASH_STEERS);
	chk("five paths", (long)then.n, 5);

	wpe_runhash_init(&now);
	wpe_runhash_note(&now, f, WPE_RUNHASH_MARKED);
	j = wpe_runhash_judge(&then, wpe_runhash_find(&now, f));
	chk("a file as it was", j, WPE_RUNHASH_SAME);
	mk_file(f, "two\n");
	wpe_runhash_free(&now);  wpe_runhash_init(&now);
	wpe_runhash_note(&now, f, WPE_RUNHASH_MARKED);
	chk("a file with other bytes of the same size", wpe_runhash_judge(&then, wpe_runhash_find(&now, f)),
	    WPE_RUNHASH_CHANGED);
	mk_file(f, "one\n");
	wpe_runhash_free(&now);  wpe_runhash_init(&now);
	wpe_runhash_note(&now, f, WPE_RUNHASH_MARKED);
	chk("the same bytes written again", wpe_runhash_judge(&then, wpe_runhash_find(&now, f)), WPE_RUNHASH_SAME);
	unlink(f);
	wpe_runhash_free(&now);  wpe_runhash_init(&now);
	wpe_runhash_note(&now, f, WPE_RUNHASH_MARKED);
	chk("a file the run removed", wpe_runhash_judge(&then, wpe_runhash_find(&now, f)), WPE_RUNHASH_GONE);
	mk_file(gone, "x\n");
	wpe_runhash_note(&now, gone, WPE_RUNHASH_STEERS);
	chk("a file the run made where nothing was", wpe_runhash_judge(&then, wpe_runhash_find(&now, gone)),
	    WPE_RUNHASH_NEW);
	{
		char later[PATH_MAX];

		snprintf(later, sizeof later, "%s/later", root);
		mk_file(later, "y\n");
		wpe_runhash_note(&now, later, WPE_RUNHASH_MARKED);
		chk("a place that was never noted", wpe_runhash_judge(&then, wpe_runhash_find(&now, later)),
		    WPE_RUNHASH_UNRECORDED);
	}
	wpe_runhash_free(&now);
	wpe_runhash_free(&then);
	unlink(pipe_);
	rm_tree(root);
}

/* @scenario SC-ai-contain-83 */
static void test_a_workspace_that_is_the_home_still_has_its_masks_after_the_workspace(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	int ws, mask, mfile;

	a_view(&v, WPE_CONTAIN_NET_OFF, 0);
	wpe_contain_list_free(&v.roots);
	wpe_contain_list_add(&v.roots, "/home/u");
	wpe_contain_list_free(&v.mask_dirs);
	wpe_contain_list_add(&v.mask_dirs, "/home/u/.ssh");
	wpe_contain_list_free(&v.grants);
	wpe_contain_list_add(&v.grants, "/home/u/.ssh/granted");
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	ws = at_bind(a, "--bind", "/home/u");
	mask = at_pair(a, "--tmpfs", "/home/u/.ssh");
	mfile = at_bind(a, "--ro-bind", "/home/u/.ssh/granted");
	chk_true("the workspace that is the home is bound", ws > 0);
	chk_true("a grant that holds ~/.ssh is bound too", mfile > 0);
	chk_true("the mask is applied after both, so ~/.ssh is empty inside", mask > ws && mask > mfile);
	chk_true("no helper: no first-process option", at(a, "--as-pid-1", 0) < 0 &&
	         at(a, "--stage2", 0) < 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-84 */
static void test_the_open_network_runs_bwrap_inside_pasta_with_the_blackholes(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	int sh, script, bw;

	a_view(&v, WPE_CONTAIN_NET_OPEN, 1);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	chk_true("it starts with pasta", strcmp(a[0], "/usr/bin/pasta") == 0);
	chk("exactly one pasta", count_of(a, "/usr/bin/pasta"), 1);
	chk_true("the host's loopback and gateway are not mapped in",
	         at_pair(a, "--map-host-loopback", "none") > 0 &&
	         at_pair(a, "--map-guest-addr", "none") > 0 && at(a, "--no-map-gw", 0) > 0);
	chk_true("no port is forwarded in either direction",
	         at_pair(a, "-t", "none") > 0 && at_pair(a, "-u", "none") > 0 &&
	         at_pair(a, "-U", "none") > 0 && at_pair(a, "-T", "none") > 0);
	chk_true("pasta gives the namespace a documentation range address and IPv4 only",
	         at_pair(a, "-a", "192.0.2.2") > 0 && at_pair(a, "-g", "192.0.2.1") > 0 &&
	         at(a, "-4", 0) > 0);
	chk("bwrap makes no network namespace of its own: pasta's is the one",
	    count_of(a, "--unshare-net"), 0);
	sh = at(a, "/bin/sh", 0);
	chk_true("a shell runs first, with a script", sh > 0 && strcmp(a[sh + 1], "-c") == 0);
	script = sh + 2;
	chk_true("the script refuses the private ranges", sh > 0 && a[script] &&
	         strstr(a[script], "prohibit 10.0.0.0/8") && strstr(a[script], "prohibit 172.16.0.0/12") &&
	         strstr(a[script], "prohibit 192.168.0.0/16"));
	chk_true("and link-local, shared and loopback ranges", a[script] &&
	         strstr(a[script], "prohibit 169.254.0.0/16") && strstr(a[script], "prohibit 100.64.0.0/10") &&
	         strstr(a[script], "prohibit 127.0.0.0/8"));
	chk_true("and ends by running the rest", a[script] && strstr(a[script], "exec \"$@\"") != NULL);
	bw = at(a, "/usr/bin/bwrap", 1);
	chk_true("bwrap follows, as the script's program", bw > script);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/** script_of - The route script of a pasta vector (the argument after the shell's -c), or NULL. */
static const char *script_of(char **a)
{
	int sh = at(a, "/bin/sh", 0);

	return (sh > 0 && a[sh + 1] && a[sh + 2]) ? a[sh + 2] : NULL;
}

/** occurrences - How many times @word appears in @text. */
static int occurrences(const char *text, const char *word)
{
	int n = 0;

	for (; text && (text = strstr(text, word)) != NULL; text += strlen(word))
		n++;
	return n;
}

/**
 * lane_env_of_a_doubled_name - The environment a lane's command sees when the editor held a name
 * twice and a list keeps it, and the lane gives the name a third value.
 * @out, @n: receive what `env` printed.  Return: the start's result.
 */
static int lane_env_of_a_doubled_name(char *out, size_t n)
{
	extern char **environ;
	char *held[] = { "PATH=/usr/bin:/bin", "DUPVAR=1", "DUPVAR=2", NULL };
	char **saved = environ;
	char *argv[4], ws[PATH_MAX];
	WpeContainLane lane;
	WpeChildSpec spec;
	Run r;
	int rc;

	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&lane, 0, sizeof lane);
	snprintf(lane.workspace, sizeof lane.workspace, "%s", ws);
	lane.shape = WPE_CONTAIN_SHAPE_TOOL;
	wpe_contain_list_add(&lane.env, "DUPVAR=3");
	wpe_contain_keep_names_set("DUPVAR");
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "", ws);
	argv[0] = "/usr/bin/env";   /* not a shell: a shell hides a doubled name by keeping the last copy */
	argv[1] = NULL;
	environ = held;
	rc = wpe_contain_lane_start(&lane, &spec, &r.c, on_ended, &r);
	environ = saved;
	wpe_contain_keep_names_set(NULL);
	wpe_contain_lane_free(&lane);
	if (rc == 0) {
		wait_for_end(&r, "the lane's command");
		read_all(&r, out, n);
	}
	return rc;
}

/* @scenario SC-ai-contain-env-owner */
static void test_a_lane_variable_replaces_every_copy_the_editor_held(void)
{
	char out[OUT_MAX];

	if (!a_sandbox_is_there())
		return;
	chk("the lane's command starts", lane_env_of_a_doubled_name(out, sizeof out), 0);
	chk("the name reaches it once", occurrences(out, "DUPVAR="), 1);
	chk_true("with the lane's value", strstr(out, "DUPVAR=3") != NULL);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-lane-one-reading */
static void test_a_lane_is_checked_and_started_on_one_reading_of_the_system(void)
{
	char ws[PATH_MAX], why[512], *argv[4];
	WpeContainLane lane;
	WpeChildSpec spec;
	unsigned before;
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&lane, 0, sizeof lane);
	snprintf(lane.workspace, sizeof lane.workspace, "%s", ws);
	lane.shape = WPE_CONTAIN_SHAPE_TOOL;
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "", ws);
	argv[0] = "/bin/true";
	argv[1] = NULL;
	before = wpe_contain_test_system_reads();
	chk("the lane is checked", wpe_contain_lane_check(&lane, why, sizeof why), WPE_CONTAIN_LANE_OK);
	rc = wpe_contain_lane_start(&lane, &spec, &r.c, on_ended, &r);
	chk("and started", rc, 0);
	if (rc == 0)
		wait_for_end(&r, "the lane's command");
	chk("on one reading of what the system gives", (int)(wpe_contain_test_system_reads() - before), 1);
	wpe_contain_lane_free(&lane);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-hosted-net-unit-table */
static void test_the_route_table_holds_the_addresses_networks_and_routes_of_the_machine(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	const char *s;

	a_view(&v, WPE_CONTAIN_NET_OPEN, 1);
	a = wpe_contain_ns_argv(&v, prog);
	s = a ? script_of(a) : NULL;
	chk_true("a script is made", s != NULL);
	if (!s) {
		wpe_contain_env_free(a);
		wpe_contain_view_free(&v);
		return;
	}
	chk_true("the public network the machine sits on is refused",
	         strstr(s, "route replace prohibit 198.51.100.0/24 || exit 1;") != NULL);
	chk_true("and the machine's own address inside it takes no line of its own",
	         strstr(s, "198.51.100.7/32") == NULL);
	chk_true("and a route a VPN adds, which no address covers",
	         strstr(s, "prohibit 203.0.113.128/25 || exit 1;") != NULL);
	chk_true("and a bridge's network", strstr(s, "prohibit 203.0.114.0/24 || exit 1;") != NULL);
	chk_true("a bridge inside a private range is not said again", strstr(s, "10.88.0.0/24") == NULL);
	chk("a network that is both an on-link network and a route is said once",
	    occurrences(s, "prohibit 198.51.100.0/24 ||"), 1);
	chk_true("the two halves of a default route are not networks",
	         strstr(s, "prohibit 0.0.0.0/1 ||") == NULL && strstr(s, "prohibit 128.0.0.0/1 ||") == NULL);
	chk_true("a network is refused with the type that answers 'Permission denied' at once, never a blackhole",
	         strstr(s, "blackhole") == NULL && strstr(s, "unreachable") == NULL);
	chk_true("every route line fails the start when it fails",
	         occurrences(s, "route replace") > 0 &&
	         occurrences(s, "route replace") == occurrences(s, "|| exit 1;"));
	chk_true("the sandbox has no IPv6, so no IPv6 line is in the script",
	         strstr(s, " -6 ") == NULL && strstr(s, "2001:db8") == NULL);
	chk_true("the sandbox's own link is never refused", strstr(s, "192.0.2.") == NULL);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-hosted-net-unit-table-v6 */
static void test_the_route_table_lists_both_families_when_the_network_has_ipv6(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	const char *s;

	a_view(&v, WPE_CONTAIN_NET_ENDPOINT, 1);
	v.forward_port = 43211;
	v.net_ipv6 = 1;
	a = wpe_contain_ns_argv(&v, prog);
	s = a ? script_of(a) : NULL;
	chk_true("a script is made", s != NULL);
	if (!s) {
		wpe_contain_env_free(a);
		wpe_contain_view_free(&v);
		return;
	}
	chk_true("the machine's IPv6 network is refused with the IPv6 form of the command",
	         strstr(s, " \"$IP\" -6 route replace prohibit 2001:db8:77::/64 || exit 1;") != NULL);
	chk_true("and its address inside the network takes no line of its own", strstr(s, "2001:db8:77::2/128") == NULL);
	chk_true("and a routed IPv6 network", strstr(s, "-6 route replace prohibit 2a0c:1::/32 || exit 1;") != NULL);
	chk_true("and the unique-local, link-local, old site-local and local-use NAT64 ranges",
	         strstr(s, "prohibit fc00::/7 ||") && strstr(s, "prohibit fe80::/10 ||") &&
	         strstr(s, "prohibit fec0::/10 ||") && strstr(s, "prohibit 64:ff9b:1::/48 ||"));
	chk_true("the half of a default route is not a network", strstr(s, "prohibit 8000::/1 ||") == NULL);
	chk_true("the private range behind the NAT64 translator is refused as the IPv4 range is",
	         strstr(s, "-6 route replace prohibit 64:ff9b::a00:0/104 || exit 1;") != NULL);
	chk_true("and so is the machine's own public network behind it",
	         strstr(s, "-6 route replace prohibit 64:ff9b::c633:6400/120 || exit 1;") != NULL);
	chk_true("the listed network refuses its default route in both families",
	         strstr(s, "\"$IP\" route replace prohibit default || exit 1;") != NULL &&
	         strstr(s, "\"$IP\" -6 route replace prohibit default || exit 1;") != NULL);
	chk_true("every route line fails the start when it fails",
	         occurrences(s, "route replace") == occurrences(s, "|| exit 1;"));
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

#define TABLE_CAP     256   /* the prefixes the refused table holds: one more is no shorter table but no start */
#define FIXED_IPV4    11    /* the IPv4 ranges refused whatever the machine is */

/** facts_hosts - @n distinct host addresses of a made-up network, one /32 each. */
static void facts_hosts(WpeNetFacts *f, int n)
{
	char text[32];
	int i;

	memset(f, 0, sizeof *f);
	for (i = 1; i <= n; i++) {
		snprintf(text, sizeof text, "203.0.113.%d/32", i);
		net_facts_add(&f->addrs, text);
	}
}

/* @scenario SC-ai-hosted-net-unit-table-full */
static void test_a_table_that_does_not_fit_is_no_start_and_never_a_shorter_table(void)
{
	WpeContainView v;
	WpeNetFacts f;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	const char *s;
	char last[64];

	a_view(&v, WPE_CONTAIN_NET_OPEN, 1);
	facts_hosts(&f, TABLE_CAP - FIXED_IPV4);
	v.net_facts = &f;
	a = wpe_contain_ns_argv(&v, prog);
	s = a ? script_of(a) : NULL;
	snprintf(last, sizeof last, "prohibit 203.0.113.%d/32 || exit 1;", TABLE_CAP - FIXED_IPV4);
	chk_true("a table of exactly the cap makes a start", s != NULL);
	chk_true("and every address of it is in the script, the last one too", s && strstr(s, last) != NULL &&
	         strstr(s, "prohibit 203.0.113.1/32 || exit 1;") != NULL);
	wpe_contain_env_free(a);
	wpe_net_facts_free(&f);

	facts_hosts(&f, TABLE_CAP - FIXED_IPV4 + 1);
	v.net_facts = &f;
	errno = 0;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("one more than the cap is no vector at all", a == NULL);
	chk("and the reason is the table's size", errno, E2BIG);
	wpe_contain_env_free(a);
	wpe_net_facts_free(&f);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-hosted-net-unit-table-link */
static void test_a_network_inside_the_sandboxs_own_link_range_is_no_start(void)
{
	WpeContainView v;
	WpeNetFacts f;
	char *prog[] = { "/bin/true", NULL };
	char **a;

	a_view(&v, WPE_CONTAIN_NET_OPEN, 1);
	memset(&f, 0, sizeof f);
	net_facts_add(&f.routes, "192.0.2.128/25");
	v.net_facts = &f;
	errno = 0;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a machine that uses the range the sandbox's link needs gets no vector", a == NULL);
	chk("and the reason is that range", errno, EADDRINUSE);
	wpe_contain_env_free(a);
	wpe_net_facts_free(&f);
	wpe_contain_view_free(&v);
}

#if WPE_HAS_NETLINK_ROUTES
/* @scenario SC-ai-hosted-net-unit-read */
static void test_the_machine_is_read_whole_or_not_at_all(void)
{
	WpeNetFacts f;
	size_t i;
	int whole_prefixes = 1, no_default = 1;

	memset(&f, 0, sizeof f);
	chk_true("this machine's addresses and routes are read", wpe_net_facts_read(&f, 1) == 0);
	for (i = 0; i < f.addrs.n; i++)
		if (f.addrs.v[i].plen != (f.addrs.v[i].family == AF_INET ? 32 : 128))
			whole_prefixes = 0;
	chk_true("an address is read as a prefix of its whole length", whole_prefixes);
	for (i = 0; i < f.routes.n; i++)
		if (f.routes.v[i].plen <= 0)
			no_default = 0;
	chk_true("a route read is never the default one", no_default);
	wpe_net_facts_free(&f);
}
#endif

/** vector_for - The pasta vector of an open (or listed) network over @f, with IPv6 when @ipv6; NULL when none is made. */
static char **vector_for(WpeContainView *v, WpeNetFacts *f, int net, int ipv6)
{
	char *prog[] = { "/bin/true", NULL };

	a_view(v, net, 1);
	if (net == WPE_CONTAIN_NET_ENDPOINT)
		v->forward_port = 43211;
	v->net_facts = f;
	v->net_ipv6 = ipv6;
	return wpe_contain_ns_argv(v, prog);
}

/* @scenario SC-ai-hosted-net-unit-covered */
static void test_a_prefix_a_wider_one_refuses_takes_no_slot_and_no_line(void)
{
	WpeContainView v;
	WpeNetFacts f;
	char text[40], **a;
	const char *s;
	int i;

	memset(&f, 0, sizeof f);
	for (i = 0; i < 300; i++) {
		snprintf(text, sizeof text, "10.%d.%d.1/32", i / 250, i % 250 + 1);
		net_facts_add(&f.addrs, text);
		snprintf(text, sizeof text, "fe80::%x/128", i + 1);
		net_facts_add(&f.addrs, text);
	}
	net_facts_add(&f.addrs, "203.0.113.5/32");
	net_facts_add(&f.nets, "203.0.113.0/24");
	a = vector_for(&v, &f, WPE_CONTAIN_NET_OPEN, 1);
	s = a ? script_of(a) : NULL;
	chk_true("300 addresses inside 10/8 and 300 inside fe80::/10 still make a start", s != NULL);
	chk_true("none of them has a line", s && strstr(s, "10.0.1.1/32") == NULL && strstr(s, "fe80::1/128") == NULL &&
	         strstr(s, "fe80::12c/128") == NULL);
	chk_true("the fixed ranges that cover them are there", s && strstr(s, "prohibit 10.0.0.0/8 ||") &&
	         strstr(s, "prohibit fe80::/10 ||"));
	chk_true("an address the network refuses takes no line, and the network does", s &&
	         strstr(s, "203.0.113.5/32") == NULL && strstr(s, "prohibit 203.0.113.0/24 ||") != NULL);
	wpe_contain_env_free(a);
	wpe_net_facts_free(&f);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-hosted-net-unit-floor */
static void test_the_default_route_halves_floor_is_eight_bits_for_ipv4_and_sixteen_for_ipv6(void)
{
	WpeContainView v;
	WpeNetFacts f;
	char **a;
	const char *s;

	memset(&f, 0, sizeof f);
	net_facts_add(&f.routes, "12.0.0.0/8");
	net_facts_add(&f.routes, "14.0.0.0/7");
	net_facts_add(&f.routes, "2a00::/16");
	net_facts_add(&f.routes, "2a02::/15");
	a = vector_for(&v, &f, WPE_CONTAIN_NET_OPEN, 1);
	s = a ? script_of(a) : NULL;
	chk_true("a script is made", s != NULL);
	chk_true("a /8 route is a network and is refused", s && strstr(s, "prohibit 12.0.0.0/8 || exit 1;") != NULL);
	chk_true("a /7 route is half a default route and is not", s && strstr(s, "prohibit 14.0.0.0/7 ||") == NULL);
	chk_true("a /16 IPv6 route is a network and is refused", s && strstr(s, "prohibit 2a00::/16 || exit 1;") != NULL);
	chk_true("a /15 IPv6 route is not", s && strstr(s, "prohibit 2a02::/15 ||") == NULL);
	wpe_contain_env_free(a);
	wpe_net_facts_free(&f);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-hosted-net-unit-noroute */
static void test_a_network_with_no_route_of_its_own_is_still_refused(void)
{
	WpeContainView v;
	WpeNetFacts f;
	char **a;
	const char *s;

	memset(&f, 0, sizeof f);
	net_facts_add(&f.addrs, "203.0.113.5/32");
	net_facts_add(&f.nets, "203.0.113.0/24");
	a = vector_for(&v, &f, WPE_CONTAIN_NET_OPEN, 0);
	s = a ? script_of(a) : NULL;
	chk_true("the network an address sits on is refused though the routing table has no line for it",
	         s && strstr(s, "prohibit 203.0.113.0/24 || exit 1;") != NULL);
	wpe_contain_env_free(a);
	wpe_net_facts_free(&f);
	wpe_contain_view_free(&v);
}

/** resolv_text - Write @text as the resolver file of the test folder; its path in @path. */
static void resolv_text(char *path, size_t n, const char *text)
{
	FILE *fp;

	snprintf(path, n, "%s/resolv.conf", root);
	fp = fopen(path, "w");
	if (!fp) {
		printf("FAIL: the resolver file cannot be made: %s\n", strerror(errno));
		fails++;
		return;
	}
	fputs(text, fp);
	fclose(fp);
}

/** dns_decided - What the names owner decides for a resolver file with @text, the state folder the test's own. */
static int dns_decided(WpeContainDns *n, const char *text, int lookups_on)
{
	char path[PATH_MAX];

	resolv_text(path, sizeof path, text);
	return wpe_contain_test_dns_decide(n, path, root, lookups_on, 1);
}

/* @scenario SC-ai-contain-names-decide */
static void test_the_names_decision_takes_the_first_ipv4_resolver_wherever_it_is(void)
{
	WpeContainDns n;

	chk("a loopback stub is forwarded to", dns_decided(&n, "nameserver 127.0.0.53\n", 1), WPE_CONTAIN_DNS_FORWARD);
	chk_true("and named", strcmp(n.host, "127.0.0.53") == 0);
	chk("so is a router on the LAN", dns_decided(&n, "nameserver 192.168.1.1\n", 1), WPE_CONTAIN_DNS_FORWARD);
	chk("a resolver in the shared range", dns_decided(&n, "nameserver 100.100.100.100\n", 1), WPE_CONTAIN_DNS_FORWARD);
	chk_true("is named as it is", strcmp(n.host, "100.100.100.100") == 0);
	chk("a public one", dns_decided(&n, "nameserver 1.1.1.1\n", 1), WPE_CONTAIN_DNS_FORWARD);
	chk("the first of two wins", dns_decided(&n, "nameserver 10.0.0.1\nnameserver 8.8.8.8\n", 1), WPE_CONTAIN_DNS_FORWARD);
	chk_true("and is the one named", strcmp(n.host, "10.0.0.1") == 0);
	chk("a comment is no server", dns_decided(&n, "# nameserver 9.9.9.9\nsearch lan\n", 1), WPE_CONTAIN_DNS_NONE);
	chk_true("and says there is no IPv4 name server", strcmp(n.why, "no IPv4 name server") == 0);
	chk("an IPv6 server alone is none", dns_decided(&n, "nameserver ::1\nnameserver fe80::1%eth0\n", 1), WPE_CONTAIN_DNS_NONE);
	chk("an IPv6 one before an IPv4 one is skipped", dns_decided(&n, "nameserver ::1\nnameserver 192.0.2.77\n", 1),
	    WPE_CONTAIN_DNS_FORWARD);
	chk_true("and the IPv4 one is named", strcmp(n.host, "192.0.2.77") == 0);
	chk("an empty file is none", dns_decided(&n, "", 1), WPE_CONTAIN_DNS_NONE);
	chk("a word that is not an address is none", dns_decided(&n, "nameserver localhost\nnameserver 0.0.0.0\n", 1),
	    WPE_CONTAIN_DNS_NONE);
}

/** dns_decided_pasta - dns_decided for a pasta that does (or does not) take the forward options. */
static int dns_decided_pasta(WpeContainDns *n, const char *text, int lookups_on, int can_forward)
{
	char path[PATH_MAX];

	resolv_text(path, sizeof path, text);
	return wpe_contain_test_dns_decide(n, path, root, lookups_on, can_forward);
}

/* @scenario SC-ai-contain-names-decide-files */
static void test_the_names_decision_gives_the_file_the_command_is_shown(void)
{
	WpeContainDns n;
	char path[PATH_MAX], want[PATH_MAX];

	dns_decided(&n, "nameserver 127.0.0.53\n", 1);
	snprintf(want, sizeof want, "%s/ai-names/forward", root);
	chk_true("a forward gives the forward file, in the state folder", strcmp(n.file, want) == 0);
	chk_true("bound over the resolver file where the command reads it", strcmp(n.target, root) != 0 && n.target[0] == '/');
	dns_decided(&n, "nameserver 127.0.0.53\n", 0);
	chk("the setting off gives addresses only", n.mode, WPE_CONTAIN_DNS_OFF);
	chk_true("with no host named", n.host[0] == '\0' && n.why == NULL);
	snprintf(want, sizeof want, "%s/ai-names/empty", root);
	chk_true("and the file with no server", strcmp(n.file, want) == 0);
	dns_decided(&n, "nameserver ::1\n", 1);
	chk_true("nothing to forward shows the file with no server too", strcmp(n.file, want) == 0);
	resolv_text(path, sizeof path, "nameserver 127.0.0.53\n");
	chk("with no place for the file there are no names",
	    wpe_contain_test_dns_decide(&n, path, "", 1, 1), WPE_CONTAIN_DNS_NONE);
	chk_true("and it says so", strcmp(n.why, "no place for the resolver file") == 0 && n.file[0] == '\0');
	chk("the machine's file would be read, so the network cannot stay open", n.sealed, 0);
	chk("lookups off with no place for the file is the same: off cannot be kept",
	    wpe_contain_test_dns_decide(&n, path, "", 0, 1), WPE_CONTAIN_DNS_NONE);
	chk("and not sealed", n.sealed, 0);
	chk("a resolver file that is not there is none",
	    wpe_contain_test_dns_decide(&n, "/nonexistent/resolv.conf", root, 1, 1), WPE_CONTAIN_DNS_NONE);
	chk_true("the command reads nothing, so the network may stay open", n.sealed == 1 && n.file[0] == '\0' &&
	         strcmp(n.why, "no resolver file") == 0);
	chk("a pasta that cannot forward gives addresses only", dns_decided_pasta(&n, "nameserver 1.1.1.1\n", 1, 0),
	    WPE_CONTAIN_DNS_NONE);
	chk_true("and says why", strcmp(n.why, "this pasta cannot forward names") == 0 && n.sealed == 1 && n.file[0]);
}

/** dns_link - Make the link @name in the test folder with the text @to; its path in @out. */
static void dns_link(char *out, size_t n, const char *name, const char *to)
{
	snprintf(out, n, "%s/%s", root, name);
	unlink(out);
	if (symlink(to, out) != 0) {
		printf("FAIL: the link %s cannot be made: %s\n", name, strerror(errno));
		fails++;
	}
}

/** run_folder_here - Is there a /run on this system?  A link that ends in /run is bound where the walk's
 * realpath of the folder finds it, so the rows about /run say by name that a system with none (OpenBSD)
 * cannot show them. */
static int run_folder_here(const char *row)
{
	struct stat st;

	return test_observation(stat("/run", &st) == 0 && S_ISDIR(st.st_mode), row, "this system has no /run folder");
}

/* @scenario SC-ai-contain-names-target */
static void test_the_resolver_file_is_bound_where_the_sandbox_will_read_it(void)
{
	char file[PATH_MAX], first[PATH_MAX], target[PATH_MAX];
	int has_run = run_folder_here("a link that ends in /run is bound at its end");

	resolv_text(file, sizeof file, "nameserver 127.0.0.53\n");
	chk_true("a regular file is bound over itself",
	         wpe_contain_test_dns_target(file, target, sizeof target) == 0 && strcmp(target, file) == 0);
	dns_link(first, sizeof first, "link1", "/run/resolv.conf");
	if (has_run)
		chk_true("a link that ends in /run is bound at its end, never on the link",
		         wpe_contain_test_dns_target(first, target, sizeof target) == 0 && strcmp(target, "/run/resolv.conf") == 0);
	dns_link(first, sizeof first, "link3", "/usr/lib/xwpe-no-such-resolv.conf");
	chk("a link that ends where nothing is ends at nothing",
	    wpe_contain_test_dns_target(first, target, sizeof target), 1);
	dns_link(first, sizeof first, "link5", "/etc/passwd");
	chk_true("a link that ends at a regular file of the system is bound at that end",
	         wpe_contain_test_dns_target(first, target, sizeof target) == 0 && strcmp(target, "/etc/passwd") == 0);
	dns_link(first, sizeof first, "link6", "/etc");
	chk("a link that ends at a folder cannot be held", wpe_contain_test_dns_target(first, target, sizeof target), -1);
	dns_link(first, sizeof first, "link4", "link1");
	if (has_run)
		chk_true("a link to a link is followed to the end in /run",
		         wpe_contain_test_dns_target(first, target, sizeof target) == 0 && strcmp(target, "/run/resolv.conf") == 0);
	dns_link(first, sizeof first, "link7", "xwpe-absent-file");
	chk("a link to a file that is not there, in a folder like the workspace under /var/tmp, ends at nothing: our file is not made there",
	    wpe_contain_test_dns_target(first, target, sizeof target), 1);
	{
		WpeContainDns n;

		chk("the decision for it is none", wpe_contain_test_dns_decide(&n, first, root, 1, 1), WPE_CONTAIN_DNS_NONE);
		chk_true("it keeps the network open with no file bound: judged once, here, and nothing takes it away later",
		         n.sealed == 1 && n.file[0] == '\0' && n.target[0] == '\0');
	}
}

/* @scenario SC-ai-contain-names-trust */
static void test_a_resolver_file_a_command_can_write_is_not_trusted(void)
{
	char file[PATH_MAX], first[PATH_MAX], target[PATH_MAX], dir[PATH_MAX], inner[PATH_MAX];
	WpeContainDns n;

	wpe_contain_test_dns_trust(NULL);               /* the real rule: the scratch folder is the workspace of this case */
	wpe_contain_root_set(root);
	resolv_text(file, sizeof file, "nameserver 10.77.0.2\n");
	chk("a file in a place a command writes is not trusted", wpe_contain_test_dns_target(file, target, sizeof target), -2);
	dns_link(first, sizeof first, "t-absent", "xwpe-absent-file");
	chk("a link to a file that is not there, in such a place, is not trusted either (the first start)",
	    wpe_contain_test_dns_target(first, target, sizeof target), -2);
	chk("and the second start, whatever a command wrote meanwhile",
	    wpe_contain_test_dns_target(first, target, sizeof target), -2);
	dns_link(first, sizeof first, "t-nodir", "xwpe-no-folder/resolv.conf");
	chk("a link into a folder that is not there is not trusted",
	    wpe_contain_test_dns_target(first, target, sizeof target), -2);
	test_path_join(dir, sizeof dir, root, "t-folder");
	mkdir(dir, 0700);
	test_path_join(inner, sizeof inner, dir, "resolv.conf");
	{
		FILE *fp = fopen(inner, "w");

		if (fp) {
			fputs("nameserver 10.77.0.2\n", fp);
			fclose(fp);
		}
	}
	dns_link(first, sizeof first, "t-through", "t-folder/resolv.conf");
	chk("a link through a folder of the workspace to a file written there is not trusted",
	    wpe_contain_test_dns_target(first, target, sizeof target), -2);
	chk_true("the decision gives no network and says why",
	         wpe_contain_test_dns_decide(&n, first, root, 1, 1) == WPE_CONTAIN_DNS_NONE && n.sealed == 0 &&
	             strstr(n.why, "where a command can write") != NULL);
	dns_link(first, sizeof first, "t-climb", "/etc/../tmp/xwpe-resolv.conf");
	chk("a climb out of the system's folder says nothing of where it ends",
	    wpe_contain_test_dns_target(first, target, sizeof target), -2);
	chk("a file that is not there at /etc itself ends at nothing, as before",
	    wpe_contain_test_dns_target("/etc/xwpe-absent-resolv.conf", target, sizeof target), 1);
	wpe_contain_root_set(NULL);
	wpe_contain_test_dns_trust("/");
}

/* @scenario SC-ai-contain-names-trust-user */
static void test_a_place_is_the_systems_when_the_user_can_change_no_part_of_it(void)
{
	char file[PATH_MAX];

	chk("a path that is not absolute is nobody's", wpe_places_user_cannot_write("etc/hostname"), 0);
	chk("a folder of the user's own is theirs", wpe_places_user_cannot_write(root), 0);
	resolv_text(file, sizeof file, "nameserver 10.77.0.2\n");
	chk("and so is a file in it", wpe_places_user_cannot_write(file), 0);
	chk("and one that is not there yet", wpe_places_user_cannot_write("/var/tmp/xwpe-not-there/x"), 0);
	if (geteuid() == 0) {
		printf("note: running as root, every place is writable: the system's places are not asked\n");
		return;
	}
	chk("a file of the system is not theirs", wpe_places_user_cannot_write("/etc/hostname"), 1);
	chk("nor is one that is not there, in a folder only the system writes", wpe_places_user_cannot_write("/etc/xwpe-absent/resolv.conf"), 1);
	chk("a folder everyone writes is theirs to write", wpe_places_user_cannot_write("/var/tmp"), 0);
}

/** dns_chain - Make @count links in @dir, each leading to the next, the last to /run/resolv.conf; @first gets the first. */
static void dns_chain(const char *dir, int count, char *first, size_t n)
{
	char name[PATH_MAX], to[PATH_MAX], leaf[32];
	int i;

	test_path_join(first, n, dir, "chain0");
	for (i = 0; i < count; i++) {
		snprintf(leaf, sizeof leaf, "chain%d", i);
		test_path_join(name, sizeof name, dir, leaf);
		snprintf(leaf, sizeof leaf, "chain%d", i + 1);
		if (i + 1 < count)
			test_path_join(to, sizeof to, dir, leaf);
		else
			snprintf(to, sizeof to, "/run/resolv.conf");
		unlink(name);
		if (symlink(to, name) != 0) {
			printf("FAIL: the link %s cannot be made: %s\n", name, strerror(errno));
			fails++;
		}
	}
}

/** dns_chain_clear - Take the links @dns_chain made away again. */
static void dns_chain_clear(const char *dir, int count)
{
	char name[PATH_MAX], leaf[32];
	int i;

	for (i = 0; i < count; i++) {
		snprintf(leaf, sizeof leaf, "chain%d", i);
		test_path_join(name, sizeof name, dir, leaf);
		unlink(name);
	}
}

/* @scenario SC-ai-contain-names-target-chain */
static void test_a_chain_of_links_is_followed_up_to_eight_in_a_folder_the_sandbox_does_not_empty(void)
{
	char dir[] = "/dev/shm/xwpe-dns-XXXXXX", first[PATH_MAX], target[PATH_MAX];

	if (!mkdtemp(dir)) {
		printf("note: no folder in /dev/shm for the link chain rows: %s\n", strerror(errno));
		return;
	}
	dns_chain(dir, 3, first, sizeof first);
	chk_true("a chain of three links is followed to its end in /run",
	         wpe_contain_test_dns_target(first, target, sizeof target) == 0 && strcmp(target, "/run/resolv.conf") == 0);
	dns_chain_clear(dir, 3);
	dns_chain(dir, 8, first, sizeof first);
	chk_true("a chain of eight links is followed",
	         wpe_contain_test_dns_target(first, target, sizeof target) == 0 && strcmp(target, "/run/resolv.conf") == 0);
	dns_chain_clear(dir, 8);
	dns_chain(dir, 9, first, sizeof first);
	chk("a chain of nine links is not", wpe_contain_test_dns_target(first, target, sizeof target), -1);
	dns_chain_clear(dir, 9);
	dns_chain(dir, 1, first, sizeof first);
	chk_true("and one of a single link is", wpe_contain_test_dns_target(first, target, sizeof target) == 0);
	dns_chain_clear(dir, 1);
	chk_true("a link that leads to itself is not followed", symlink("chain0", first) == 0 &&
	         wpe_contain_test_dns_target(first, target, sizeof target) == -1);
	unlink(first);
	rmdir(dir);
}

/** the_report_word - The report's word for the decision of @text with lookups @on. */
static const char *the_report_word(char *out, size_t size, const char *text, int on)
{
	WpeContainDns n;

	dns_decided(&n, text, on);
	return wpe_contain_test_dns_word(&n, out, size);
}

/* @scenario SC-ai-contain-names-report-word */
static void test_the_report_word_says_off_or_why_and_nothing_when_names_resolve(void)
{
	char word[96];

	chk_true("nothing when they resolve", strcmp(the_report_word(word, sizeof word, "nameserver 1.1.1.1\n", 1), "") == 0);
	chk_true("off for the setting", strcmp(the_report_word(word, sizeof word, "nameserver 1.1.1.1\n", 0), "off") == 0);
	chk_true("the reason when nothing can be forwarded",
	         strcmp(the_report_word(word, sizeof word, "nameserver ::1\n", 1), "none(no IPv4 name server)") == 0);
}

/** dns_view - A view on the open network whose names are @mode, forwarded to @host. */
static void dns_view(WpeContainView *v, int net, int mode, const char *host)
{
	a_view(v, net, 1);
	v->dns.mode = mode;
	snprintf(v->dns.host, sizeof v->dns.host, "%s", host);
	snprintf(v->dns.file, sizeof v->dns.file, "/state/ai-names/%s", mode == WPE_CONTAIN_DNS_FORWARD ? "forward" : "empty");
	snprintf(v->dns.target, sizeof v->dns.target, "/etc/resolv.conf");
}

/* @scenario SC-ai-contain-names-parse */
static void test_the_resolver_line_is_read_whole_and_a_comment_is_a_comment(void)
{
	WpeContainDns n;
	char text[1024], filler[400];

	chk("a cut address is no address", dns_decided(&n, "nameserver 192.168.100.1001\n", 1), WPE_CONTAIN_DNS_NONE);
	chk("and the valid line after it is the one used", dns_decided(&n, "nameserver 192.168.100.1001\nnameserver 10.0.0.9\n", 1),
	    WPE_CONTAIN_DNS_FORWARD);
	chk_true("it is named", strcmp(n.host, "10.0.0.9") == 0);
	memset(filler, 'x', sizeof filler - 1);
	filler[sizeof filler - 1] = '\0';
	snprintf(text, sizeof text, "#%s nameserver 10.77.0.2\n", filler);
	chk("a comment longer than the line buffer is one comment, not a line that ends in a server",
	    dns_decided(&n, text, 1), WPE_CONTAIN_DNS_NONE);
	snprintf(text, sizeof text, "; nameserver 10.77.0.2\n  # nameserver 10.77.0.3\n");
	chk("a comment is read as a comment, whatever starts it", dns_decided(&n, text, 1), WPE_CONTAIN_DNS_NONE);
	snprintf(text, sizeof text, "#%s\nnameserver 10.0.0.8\n", filler);
	chk("the line after a long comment is read", dns_decided(&n, text, 1), WPE_CONTAIN_DNS_FORWARD);
	chk("a last line with no newline is read", dns_decided(&n, "nameserver 10.0.0.7", 1), WPE_CONTAIN_DNS_FORWARD);
}

/* @scenario SC-ai-contain-names-ensure */
static void test_the_resolver_file_is_written_once_per_content(void)
{
	WpeContainDns n;
	struct stat a, b;
	FILE *fp;

	dns_decided(&n, "nameserver 127.0.0.53\n", 1);
	chk("the file is made", wpe_contain_test_dns_ensure(&n), 0);
	chk("and is there", stat(n.file, &a), 0);
	chk("a second call finds it made", wpe_contain_test_dns_ensure(&n), 0);
	chk("and replaces nothing", stat(n.file, &b), 0);
	chk_true("it is the same file (no rewrite, no new name)", a.st_ino == b.st_ino && a.st_mtime == b.st_mtime);
	fp = fopen(n.file, "w");
	if (fp) {
		fputs("nameserver 9.9.9.9\n", fp);
		fclose(fp);
	}
	chk("a file with other text is put right", wpe_contain_test_dns_ensure(&n), 0);
	fp = fopen(n.file, "r");
	if (fp) {
		char got[64] = "";

		if (!fgets(got, sizeof got, fp))
			got[0] = '\0';
		fclose(fp);
		chk_true("with ours", strcmp(got, "nameserver 192.0.2.3\n") == 0);
	}
}

/* @scenario SC-ai-contain-names-masked */
/* The C case of the argv above is the only hold of a folder the user lists that holds /etc (ours after every
   place, before the masks): no terminal row can go red with the old order, because the stub host mounts its
   own file over /etc/resolv.conf and that mount shows through whatever the order is. */
static void test_a_second_path_of_a_hidden_place_is_masked_beside_the_resolver_file(void)
{
	WpeContainView v;

	dns_view(&v, WPE_CONTAIN_NET_OPEN, WPE_CONTAIN_DNS_FORWARD, "127.0.0.53");
	chk("the resolver file's own path is covered by ours", wpe_contain_test_masked(&v, "/etc/resolv.conf"), 1);
	chk("a second path of a hidden place beside it is not, so it is masked", wpe_contain_test_masked(&v, "/etc/other-path"), 0);
	chk("and a path under a mask folder is masked as ever", wpe_contain_test_masked(&v, "/home/u/ws/.ssh/key"), 1);
	v.net = WPE_CONTAIN_NET_OFF;
	chk("with the network off nothing is exempt", wpe_contain_test_masked(&v, "/etc/resolv.conf"), 0);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-names-check */
static void test_a_name_laid_after_the_resolver_file_over_it_refuses_the_view_and_takes_no_network_away(void)
{
	WpeContainView v;

	dns_view(&v, WPE_CONTAIN_NET_OPEN, WPE_CONTAIN_DNS_FORWARD, "127.0.0.53");
	chk("a view with nothing laid over the file is held", wpe_contain_test_check_dns(&v), 0);
	wpe_contain_list_add(&v.links, "/etc/resolv.conf");
	chk("a link laid after our file, at its place, refuses the view", wpe_contain_test_check_dns(&v), -1);
	chk("and the check takes nothing away: the network is what it was judged to be", v.net, WPE_CONTAIN_NET_OPEN);
	wpe_contain_view_free(&v);
	dns_view(&v, WPE_CONTAIN_NET_OPEN, WPE_CONTAIN_DNS_FORWARD, "127.0.0.53");
	wpe_contain_list_add(&v.name_dirs, "/etc");
	chk("an empty folder laid over a folder that holds it does too", wpe_contain_test_check_dns(&v), -1);
	wpe_contain_view_free(&v);
	dns_view(&v, WPE_CONTAIN_NET_OPEN, WPE_CONTAIN_DNS_FORWARD, "127.0.0.53");
	wpe_contain_list_add(&v.links, "/etc/hostname");
	chk("a link at another path of /etc leaves it alone", wpe_contain_test_check_dns(&v), 0);
	wpe_contain_view_free(&v);
}

#define OWN_FOLDER_CHILD_MS 20000	/* a child that only ends */

static void own_folder_child_ended_by_signal(void);

/* @scenario SC-ai-contain-names-own-folder */
static void test_only_the_process_that_made_the_lanes_folder_takes_it_away(void)
{
	char folder[PATH_MAX];
	struct stat st;
	int status;
	pid_t pid;

	chk("the folder is made", wpe_contain_test_dns_own_folder(folder, sizeof folder), 1);
	chk("and is there", stat(folder, &st), 0);
	fflush(stdout);
	pid = fork();
	if (pid == 0)
		exit(0);                       /* a child that ends by exit(): the handlers it inherited run */
	chk_true("the child ended", test_wait_child(pid, OWN_FOLDER_CHILD_MS) >= 0);
	chk("a forked child that ends by exit() leaves the folder", stat(folder, &st), 0);
	fflush(stdout);
	pid = fork();
	if (pid == 0) {
		raise(SIGTERM);                /* a child ended by SIGTERM between the fork and an exec */
		_exit(0);
	}
	status = test_wait_child(pid, OWN_FOLDER_CHILD_MS);
	chk_true("it was ended by the signal", status >= 0 && WIFSIGNALED(status) &&WTERMSIG(status) == SIGTERM);
	chk("and leaves the folder too", stat(folder, &st), 0);
	wpe_contain_test_dns_own_drop();
	chk_true("the process that made it takes it away", stat(folder, &st) != 0 && errno == ENOENT);
	own_folder_child_ended_by_signal();
}

/** own_folder_child_ended_by_signal - A process that made the folder itself and is ended by SIGTERM takes it away (its handler). */
static void own_folder_child_ended_by_signal(void)
{
	char folder[PATH_MAX];
	struct stat st;
	int fds[2], status;
	ssize_t got;
	pid_t pid;

	if (pipe(fds) != 0) {
		chk_true("a pipe for the child's folder", 0);
		return;
	}
	fflush(stdout);
	pid = fork();
	if (pid == 0) {
		close(fds[0]);
		if (wpe_contain_test_dns_own_folder(folder, sizeof folder) == 1 && write(fds[1], folder, strlen(folder) + 1) > 0)
			raise(SIGTERM);           /* ended by a signal with no exit: only the signal's handler can take the folder away */
		_exit(0);
	}
	close(fds[1]);
	memset(folder, 0, sizeof folder);
	got = read(fds[0], folder, sizeof folder - 1);
	close(fds[0]);
	status = test_wait_child(pid, OWN_FOLDER_CHILD_MS);
	chk_true("the child made a folder and was ended by SIGTERM", got > 0 && status >= 0 && WIFSIGNALED(status) &&
	                                                           WTERMSIG(status) == SIGTERM);
	chk_true("the folder it made is gone after the signal", got > 0 && stat(folder, &st) != 0 && errno == ENOENT);
}

/* @scenario SC-ai-contain-names-values */
static void test_the_setting_reads_blanks_off_and_says_a_word_it_does_not_know_once(void)
{
	char word[80];

	chk("on is on", wpe_contain_lookups_from_name("on"), 1);
	chk("blanks around a value are not part of it", wpe_contain_lookups_from_name("  Yes \t"), 1);
	chk("off with blanks is off", wpe_contain_lookups_from_name("OFF   "), 0);
	chk("a variable with a blank before off is off", wpe_contain_lookups_from_name(" off"), 0);
	chk("nothing at all is the default", wpe_contain_lookups_from_name("  "), 1);
	chk("no unknown word was kept so far", wpe_contain_lookups_unread(word, sizeof word), 0);
	chk("a word that is no known one is off, on the safe side", wpe_contain_lookups_from_name("of"), 0);
	chk("and is said once, as it was read", wpe_contain_lookups_unread(word, sizeof word) && strcmp(word, "of") == 0, 1);
	chk("and no more", wpe_contain_lookups_unread(word, sizeof word), 0);
	chk("another unknown word after it is off too", wpe_contain_lookups_from_name("disabled"), 0);
	chk("and not said again", wpe_contain_lookups_unread(word, sizeof word), 0);
}

/* @scenario SC-ai-contain-names-argv */
static void test_the_forward_is_six_words_in_one_order_and_the_flags_that_keep_the_machine_out_stay(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	int none, tmpfs_run, bind, workspace;

	dns_view(&v, WPE_CONTAIN_NET_OPEN, WPE_CONTAIN_DNS_FORWARD, "127.0.0.53");
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	none = at_pair(a, "--dns", "none");
	chk_true("the forward is --dns none, --dns-forward, the forward address, --dns-host, the host, in that order",
	         none > 0 && a[none + 2] && strcmp(a[none + 2], "--dns-forward") == 0 &&
	         strcmp(a[none + 3], "192.0.2.3") == 0 && strcmp(a[none + 4], "--dns-host") == 0 &&
	         strcmp(a[none + 5], "127.0.0.53") == 0);
	chk("the options appear once each", count_of(a, "--dns") + count_of(a, "--dns-forward") + count_of(a, "--dns-host"), 3);
	chk_true("the forward address lies inside pasta's own link and beside its gateway",
	         strncmp(a[none + 3], "192.0.2.", 8) == 0 && strcmp(a[none + 3], "192.0.2.1") != 0 &&
	         strcmp(a[none + 3], "192.0.2.2") != 0);
	chk_true("every option that keeps the machine out is still there",
	         at_pair(a, "--map-host-loopback", "none") > 0 && at_pair(a, "--map-guest-addr", "none") > 0 &&
	         at(a, "--no-map-gw", 0) > 0 && at_pair(a, "-t", "none") > 0 && at_pair(a, "-u", "none") > 0 &&
	         at_pair(a, "-U", "none") > 0 && at_pair(a, "-T", "none") > 0 && at(a, "-4", 0) > 0);
	chk("and each is given once, however the vector is read: no second mapping of the machine's loopback",
	    count_of(a, "--map-host-loopback") + count_of(a, "--map-guest-addr") + count_of(a, "--no-map-gw") +
	    count_of(a, "-t") + count_of(a, "-u") + count_of(a, "-U") + count_of(a, "-T") + count_of(a, "-4"), 8);
	chk("no mapping option carries a word that maps", count_of(a, "auto") + count_of(a, "192.0.2.9") +
	    count_of(a, "gateway") + count_of(a, "host"), 0);
	tmpfs_run = at_pair(a, "--tmpfs", "/run");
	bind = at_pair(a, "--ro-bind", "/state/ai-names/forward");
	workspace = at_bind(a, "--bind", "/home/u/ws");
	chk_true("the resolver file is bound over the target, after the private /run and every place",
	         tmpfs_run > 0 && bind > tmpfs_run && a[bind + 2] && strcmp(a[bind + 2], "/etc/resolv.conf") == 0 &&
	         bind > workspace);
	chk_true("and before the masks, which stay last",
	         bind < at_pair(a, "--tmpfs", "/home/u/ws/.ssh"));
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-names-argv-off */
static void test_addresses_only_and_nothing_to_forward_still_say_dns_none_and_show_the_empty_file(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	static const int modes[] = { WPE_CONTAIN_DNS_OFF, WPE_CONTAIN_DNS_NONE };
	size_t m;
	int bind;

	for (m = 0; m < sizeof modes / sizeof modes[0]; m++) {
		dns_view(&v, WPE_CONTAIN_NET_OPEN, modes[m], "");
		a = wpe_contain_ns_argv(&v, prog);
		chk_true("a vector is made", a != NULL);
		if (a) {
			chk_true("--dns none is there", at_pair(a, "--dns", "none") > 0);
			chk("and nothing is forwarded", count_of(a, "--dns-forward") + count_of(a, "--dns-host"), 0);
			bind = at_pair(a, "--ro-bind", "/state/ai-names/empty");
			chk_true("the command is shown the file with no server", bind >= 0 && strcmp(a[bind + 2], "/etc/resolv.conf") == 0);
		}
		wpe_contain_env_free(a);
		wpe_contain_view_free(&v);
	}
	dns_view(&v, WPE_CONTAIN_NET_ENDPOINT, WPE_CONTAIN_DNS_FORWARD, "127.0.0.53");
	v.forward_port = 43211;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("an endpoint's network asks nothing by name: --dns none, no forward, no file",
	         a && at_pair(a, "--dns", "none") > 0 && count_of(a, "--dns-forward") == 0 &&
	         at_pair(a, "--ro-bind", "/state/ai-names/forward") < 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
	a_view(&v, WPE_CONTAIN_NET_OFF, 1);
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a network that is off has no pasta and no names option", a && count_of(a, "--dns") == 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

#if WPE_HAS_NETLINK_ROUTES
/* Messages of a route dump, as the kernel writes them, for the parser's own rows. */
#define NL_BUF 4096
#define NL_TABLE_MAIN 254
#define NL_TABLE_LOCAL 255
#define NL_TABLE_VPN 52

/** NlBuild - A datagram being built in a buffer of its own. */
typedef struct {
	unsigned char b[NL_BUF];
	size_t len;
} NlBuild;

/** nl_attr - Append one route attribute of @n bytes. */
static void nl_attr(NlBuild *m, size_t msg_at, int type, const void *data, size_t n)
{
	struct rtattr *rta = (struct rtattr *)(void *)(m->b + m->len);
	struct nlmsghdr *nh = (struct nlmsghdr *)(void *)(m->b + msg_at);

	rta->rta_type = (unsigned short)type;
	rta->rta_len = (unsigned short)RTA_LENGTH(n);
	memcpy(RTA_DATA(rta), data, n);
	m->len += RTA_ALIGN(rta->rta_len);
	nh->nlmsg_len = (unsigned)(m->len - msg_at);
}

/**
 * nl_route - Append one IPv4 route message.
 * @dst: the destination's four bytes; @plen: its length (0: a default route, no destination attribute);
 * @gw: the gateway's four bytes or NULL; @oif: the interface number; @table: its table; @type: RTN_*.
 */
static void nl_route(NlBuild *m, const unsigned char *dst, int plen, const unsigned char *gw, int oif,
                     unsigned table, int type)
{
	size_t at = m->len;
	struct nlmsghdr *nh = (struct nlmsghdr *)(void *)(m->b + at);
	struct rtmsg *rtm;

	memset(nh, 0, NLMSG_LENGTH(sizeof *rtm));
	nh->nlmsg_type = RTM_NEWROUTE;
	nh->nlmsg_flags = NLM_F_MULTI;
	rtm = NLMSG_DATA(nh);
	rtm->rtm_family = AF_INET;
	rtm->rtm_dst_len = (unsigned char)plen;
	rtm->rtm_table = (unsigned char)(table > 255 ? RT_TABLE_COMPAT : table);
	rtm->rtm_type = (unsigned char)type;
	m->len += NLMSG_LENGTH(sizeof *rtm);
	nh->nlmsg_len = (unsigned)(m->len - at);
	if (dst && plen)
		nl_attr(m, at, RTA_DST, dst, 4);
	if (gw)
		nl_attr(m, at, RTA_GATEWAY, gw, 4);
	if (oif)
		nl_attr(m, at, RTA_OIF, &oif, sizeof oif);
	nl_attr(m, at, RTA_TABLE, &table, sizeof table);
}

/** nl_done - Append the message that ends a dump. */
static void nl_done(NlBuild *m)
{
	struct nlmsghdr *nh = (struct nlmsghdr *)(void *)(m->b + m->len);

	memset(nh, 0, NLMSG_LENGTH(sizeof(int)));
	nh->nlmsg_type = NLMSG_DONE;
	nh->nlmsg_flags = NLM_F_MULTI;
	nh->nlmsg_len = NLMSG_LENGTH(sizeof(int));
	m->len += NLMSG_ALIGN(nh->nlmsg_len);
}

/** nl_has - Is the prefix @text among the routes of @l? */
static int nl_has(const WpeNetList *l, const char *text)
{
	WpeNetPrefix p;
	size_t i;

	if (wpe_net_prefix_parse(&p, text) != 0)
		return 0;
	for (i = 0; i < l->n; i++)
		if (l->v[i].family == p.family && l->v[i].plen == p.plen && memcmp(l->v[i].addr, p.addr, 4) == 0)
			return 1;
	return 0;
}

/** nl_read - Feed one built datagram to a fresh dump and take its routes into @out; returns feed's result. */
static int nl_read(const NlBuild *m, WpeNetList *out)
{
	WpeNetDump *d = wpe_net_dump_new();
	unsigned char *exact = malloc(m->len ? m->len : 1);
	int done = 0, changed = 0, rc;

	memcpy(exact, m->b, m->len);
	rc = wpe_net_dump_feed(d, exact, (int)m->len, AF_INET, &done, &changed);
	if (rc == 0)
		rc = wpe_net_dump_take(d, out);
	free(exact);
	wpe_net_dump_free(d);
	return rc;
}

/* @scenario SC-ai-hosted-net-unit-tables */
static void test_the_dump_takes_every_table_but_the_local_one_and_no_default_route(void)
{
	static const unsigned char public_net[4] = { 198, 51, 100, 0 }, other_net[4] = { 203, 0, 113, 0 };
	static const unsigned char gw[4] = { 192, 168, 1, 1 };
	NlBuild m = { { 0 }, 0 };
	WpeNetList got = { NULL, 0, 0 };

	nl_route(&m, NULL, 0, gw, 2, NL_TABLE_MAIN, RTN_UNICAST);
	nl_route(&m, public_net, 24, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);
	nl_route(&m, other_net, 24, NULL, 5, NL_TABLE_VPN, RTN_UNICAST);
	nl_route(&m, other_net, 25, NULL, 2, NL_TABLE_LOCAL, RTN_UNICAST);
	nl_route(&m, other_net, 26, NULL, 2, NL_TABLE_MAIN, RTN_BLACKHOLE);
	nl_done(&m);
	chk("the dump is read", nl_read(&m, &got), 0);
	chk_true("a route of the main table is taken", nl_has(&got, "198.51.100.0/24"));
	chk_true("so is one of another table (a tunnel's own)", nl_has(&got, "203.0.113.0/24"));
	chk_true("one of the local table is not", !nl_has(&got, "203.0.113.0/25"));
	chk_true("nor a route that is no unicast one", !nl_has(&got, "203.0.113.0/26"));
	chk("and the default route is not a network", (int)got.n, 2);
	free(got.v);
}

/* @scenario SC-ai-hosted-net-unit-gateway */
static void test_a_route_through_the_default_gateway_is_not_a_network_beside_the_machine(void)
{
	static const unsigned char gw[4] = { 192, 168, 1, 1 }, gw2[4] = { 192, 168, 1, 2 };
	static const unsigned char a24[4] = { 198, 51, 100, 0 }, b24[4] = { 203, 0, 113, 0 };
	static const unsigned char c24[4] = { 100, 100, 1, 0 }, d24[4] = { 8, 8, 8, 0 };
	NlBuild m = { { 0 }, 0 };
	WpeNetList got = { NULL, 0, 0 };

	nl_route(&m, NULL, 0, gw, 2, NL_TABLE_MAIN, RTN_UNICAST);
	nl_route(&m, a24, 24, gw, 2, NL_TABLE_MAIN, RTN_UNICAST);      /* same gateway, same interface */
	nl_route(&m, b24, 24, gw, 3, NL_TABLE_MAIN, RTN_UNICAST);      /* same gateway, another interface */
	nl_route(&m, c24, 24, gw2, 2, NL_TABLE_MAIN, RTN_UNICAST);     /* another gateway */
	nl_route(&m, d24, 24, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);    /* on-link: no gateway */
	nl_done(&m);
	chk("the dump is read", nl_read(&m, &got), 0);
	chk_true("a route through the default route's gateway and interface is left out", !nl_has(&got, "198.51.100.0/24"));
	chk_true("through the same gateway on another interface it is a network", nl_has(&got, "203.0.113.0/24"));
	chk_true("through another gateway it is a network", nl_has(&got, "100.100.1.0/24"));
	chk_true("a connected network (no gateway) is a network", nl_has(&got, "8.8.8.0/24"));
	free(got.v);
}

/* @scenario SC-ai-hosted-net-unit-short */
static void test_a_message_shorter_than_its_header_is_an_error_and_never_read(void)
{
	WpeNetDump *d = wpe_net_dump_new();
	unsigned char *exact;
	struct nlmsghdr *nh;
	int done = 0, changed = 0;

	exact = calloc(1, NLMSG_HDRLEN + 2);       /* a route message with two bytes where its header goes */
	nh = (struct nlmsghdr *)(void *)exact;
	nh->nlmsg_type = RTM_NEWROUTE;
	nh->nlmsg_len = NLMSG_HDRLEN + 2;
	chk("a route message cut inside its header is an error",
	    wpe_net_dump_feed(d, exact, NLMSG_HDRLEN + 2, AF_INET, &done, &changed), WPE_NET_DUMP_BAD);
	free(exact);
	wpe_net_dump_free(d);
}

/* @scenario SC-ai-hosted-net-unit-misaligned */
static void test_a_last_message_cut_off_by_the_datagram_is_never_read_past_its_end(void)
{
	static const unsigned char net[4] = { 198, 51, 100, 0 };
	NlBuild m = { { 0 }, 0 };
	WpeNetDump *d = wpe_net_dump_new();
	unsigned char *exact;
	size_t first;
	int done = 0, changed = 0;

	nl_route(&m, net, 24, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);
	first = m.len;
	nl_route(&m, net, 25, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);
	/* the second message ends three bytes short of its aligned size: the datagram ends where the
	   message says, and the next header is looked for past it */
	exact = malloc(m.len - 1);
	memcpy(exact, m.b, m.len - 1);
	((struct nlmsghdr *)(void *)(exact + first))->nlmsg_len = (unsigned)(m.len - 1 - first);
	chk_true("a message that ends off the alignment is read as far as it goes and no further",
	         wpe_net_dump_feed(d, exact, (int)(m.len - 1), AF_INET, &done, &changed) <= 0);
	free(exact);
	wpe_net_dump_free(d);
}

/* @scenario SC-ai-hosted-net-unit-lying */
static void test_an_attribute_that_says_it_is_longer_than_its_message_is_not_followed(void)
{
	static const unsigned char net[4] = { 198, 51, 100, 0 };
	NlBuild m = { { 0 }, 0 };
	WpeNetDump *d = wpe_net_dump_new();
	unsigned char *exact;
	struct nlmsghdr *nh;
	struct rtattr *rta;
	int done = 0, changed = 0;

	nl_route(&m, net, 24, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);
	exact = malloc(m.len);
	memcpy(exact, m.b, m.len);
	nh = (struct nlmsghdr *)(void *)exact;
	rta = (struct rtattr *)(void *)(exact + NLMSG_LENGTH(sizeof(struct rtmsg)));
	rta->rta_len = 4000;
	chk_true("an attribute longer than the message ends the attributes, not the buffer",
	         wpe_net_dump_feed(d, exact, (int)nh->nlmsg_len, AF_INET, &done, &changed) <= 0);
	free(exact);
	wpe_net_dump_free(d);
}

/* @scenario SC-ai-hosted-net-unit-fuzz */
static void test_no_bytes_make_the_dump_read_outside_the_datagram(void)
{
	static const unsigned char net[4] = { 198, 51, 100, 0 };
	NlBuild m = { { 0 }, 0 };
	unsigned long seed = 12345UL;
	size_t n, i, copy;
	unsigned char *exact;
	int round, done, changed;
	WpeNetDump *d;

	nl_route(&m, net, 24, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);
	nl_done(&m);
	for (round = 0; round < 20000; round++) {
		seed = seed * 6364136223846793005UL + 1442695040888963407UL;
		n = (size_t)((seed >> 33) % (m.len + 8));
		exact = malloc(n ? n : 1);
		copy = n < m.len ? n : m.len;
		memcpy(exact, m.b, copy);
		for (i = copy; i < n; i++)
			exact[i] = (unsigned char)(seed >> (i % 40));
		for (i = 0; i < 3; i++) {   /* flip a few bytes */
			seed = seed * 6364136223846793005UL + 1442695040888963407UL;
			if (n)
				exact[(seed >> 33) % n] = (unsigned char)(seed >> 20);
		}
		d = wpe_net_dump_new();
		done = changed = 0;
		(void)wpe_net_dump_feed(d, exact, (int)n, AF_INET, &done, &changed);
		wpe_net_dump_free(d);
		free(exact);
	}
	chk_true("20000 mangled datagrams were read inside their own bytes (the sanitizer says the rest)", 1);
}

/* @scenario SC-ai-hosted-net-unit-error */
static void test_an_error_answer_is_an_error_and_never_an_empty_list(void)
{
	NlBuild m = { { 0 }, 0 };
	WpeNetList got = { NULL, 0, 0 };
	struct nlmsghdr *nh = (struct nlmsghdr *)(void *)m.b;

	memset(nh, 0, NLMSG_LENGTH(sizeof(struct nlmsgerr)));
	nh->nlmsg_type = NLMSG_ERROR;
	nh->nlmsg_len = NLMSG_LENGTH(sizeof(struct nlmsgerr));
	m.len = NLMSG_ALIGN(nh->nlmsg_len);
	chk("the answer is an error", nl_read(&m, &got), WPE_NET_DUMP_BAD);
	free(got.v);
}

/** NlScript - What a test's fake netlink gives, one datagram per attempt. */
typedef struct {
	const NlBuild *answer[4];     /* the datagram of each attempt */
	int attempts;                 /* sends made */
	int send_fails;               /* the send fails */
	int cut;                      /* the datagram is longer than the buffer: recv fails */
} NlScript;

static int nl_fake_send(void *ctx, int family)
{
	NlScript *s = ctx;

	(void)family;
	s->attempts++;
	return s->send_fails ? -1 : 0;
}

static long nl_fake_recv(void *ctx, void *buf, size_t n)
{
	NlScript *s = ctx;
	const NlBuild *m = s->answer[s->attempts > 0 ? s->attempts - 1 : 0];

	if (s->cut || !m || m->len > n)
		return -1;
	memcpy(buf, m->b, m->len);
	return (long)m->len;
}

/** nl_family - Run the whole dump over a script; returns the result and sets errno as the read does. */
static int nl_family(NlScript *s, WpeNetList *out)
{
	WpeNetDumpIo io;

	io.send = nl_fake_send;
	io.recv = nl_fake_recv;
	io.ctx = s;
	errno = 0;
	return wpe_net_dump_family(out, AF_INET, &io);
}

/* @scenario SC-ai-hosted-net-unit-retry */
static void test_a_dump_that_changed_is_read_again_three_times_and_then_is_an_error(void)
{
	static const unsigned char net[4] = { 198, 51, 100, 0 };
	NlBuild good = { { 0 }, 0 }, changed = { { 0 }, 0 };
	NlScript s;
	WpeNetList got = { NULL, 0, 0 };

	nl_route(&good, net, 24, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);
	nl_done(&good);
	nl_route(&changed, net, 24, NULL, 2, NL_TABLE_MAIN, RTN_UNICAST);
	nl_done(&changed);
	((struct nlmsghdr *)(void *)changed.b)->nlmsg_flags |= NLM_F_DUMP_INTR;

	memset(&s, 0, sizeof s);
	s.answer[0] = &changed;
	s.answer[1] = &good;
	chk("one changed answer and then a whole one is read", nl_family(&s, &got), 0);
	chk("... after two asks", s.attempts, 2);
	chk_true("... with the route in it", nl_has(&got, "198.51.100.0/24"));
	free(got.v);
	got.v = NULL;
	got.n = got.cap = 0;

	memset(&s, 0, sizeof s);
	s.answer[0] = s.answer[1] = s.answer[2] = &changed;
	chk("three changed answers are an error", nl_family(&s, &got), -1);
	chk("... of kind 'the system would not say'", errno, EIO);
	chk("... after three asks and no more", s.attempts, 3);
	chk("... and no route was taken", (int)got.n, 0);

	memset(&s, 0, sizeof s);
	s.answer[0] = &good;
	s.send_fails = 1;
	chk("a request that cannot be sent is an error", nl_family(&s, &got), -1);
	chk("... of the same kind", errno, EIO);

	memset(&s, 0, sizeof s);
	s.answer[0] = &good;
	s.cut = 1;
	chk("a datagram cut by the system is an error and never half a list", nl_family(&s, &got), -1);
	chk("... of the same kind", errno, EIO);
	free(got.v);
}

/* @scenario SC-ai-hosted-net-unit-unread */
static void test_a_machine_that_cannot_be_read_gets_no_start_and_never_an_empty_table(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	struct rlimit old, low;
	int spare, ok, err = 0;

	a_view(&v, WPE_CONTAIN_NET_OPEN, 1);
	v.net_facts = NULL;                      /* read this machine */
	spare = dup(0);
	chk_true("a descriptor to measure with", spare >= 0);
	if (spare < 0)
		goto out;
	close(spare);
	ok = getrlimit(RLIMIT_NOFILE, &old) == 0;
	low = old;
	low.rlim_cur = (rlim_t)spare;             /* no descriptor is free: the system cannot be asked */
	if (ok)
		ok = setrlimit(RLIMIT_NOFILE, &low) == 0;
	chk_true("the descriptor limit is lowered", ok);
	errno = 0;
	a = ok ? wpe_contain_ns_argv(&v, prog) : NULL;
	err = errno;
	if (ok)
		setrlimit(RLIMIT_NOFILE, &old);
	chk_true("a machine that cannot say what its network is gets no vector", ok && a == NULL);
	chk("... of kind 'the system would not say'", err, EIO);
	wpe_contain_env_free(a);
out:
	wpe_contain_view_free(&v);
}
#endif

/* @scenario SC-ai-contain-p4b-unit-argv */
static void test_the_endpoint_forwards_the_one_port_and_blackholes_every_other_route(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	int sh, script;

	a_view(&v, WPE_CONTAIN_NET_ENDPOINT, 1);
	v.forward_port = 43211;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	chk_true("it starts with pasta, like the open network", strcmp(a[0], "/usr/bin/pasta") == 0);
	chk("exactly one forwarded port, and it is the proxy's", count_of(a, "-T"), 1);
	chk_true("the namespace's -T names the proxy's port, not none", at_pair(a, "-T", "43211") > 0);
	chk_true("nothing else is forwarded in either direction",
	         at_pair(a, "-t", "none") > 0 && at_pair(a, "-u", "none") > 0 && at_pair(a, "-U", "none") > 0);
	chk_true("the host's loopback and gateway are not mapped in either",
	         at_pair(a, "--map-host-loopback", "none") > 0 && at_pair(a, "--map-guest-addr", "none") > 0 &&
	         at(a, "--no-map-gw", 0) > 0);
	chk("bwrap makes no network namespace of its own: pasta's is the one", count_of(a, "--unshare-net"), 0);
	sh = at(a, "/bin/sh", 0);
	script = sh + 2;
	chk_true("the script refuses the default route, so the one way out is the forwarded port",
	         sh > 0 && a[script] && strstr(a[script], "route replace prohibit default || exit 1;") != NULL);
	chk_true("and the private, link-local, shared and loopback ranges too",
	         a[script] && strstr(a[script], "prohibit 10.0.0.0/8") && strstr(a[script], "prohibit 169.254.0.0/16") &&
	         strstr(a[script], "prohibit 100.64.0.0/10") && strstr(a[script], "prohibit 127.0.0.0/8"));
	wpe_contain_env_free(a);
	v.forward_port = 0;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("an endpoint with no port to forward is no vector at all, never a forward of port none", a == NULL);
	wpe_contain_env_free(a);
	v.forward_port = 70000;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("nor is a port that is not one", a == NULL);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);

	a_view(&v, WPE_CONTAIN_NET_OPEN, 1);
	v.forward_port = 43211;
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("the open network forwards nothing whatever port it is handed",
	         a && count_of(a, "43211") == 0 && at_pair(a, "-T", "none") > 0 &&
	         strstr(a[at(a, "/bin/sh", 0) + 2], "route replace prohibit default") == NULL);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/** list_has - Does the list hold exactly @path? */
static int list_has(const WpeContainList *l, const char *path)
{
	size_t i;

	for (i = 0; i < l->n; i++)
		if (strcmp(l->v[i], path) == 0)
			return 1;
	return 0;
}

/* @scenario SC-ai-contain-p4c-unit-runtime-masks */
static void test_both_runtime_folders_are_masked_with_or_without_the_environment(void)
{
	WpeContainView v;
	char system[64];
	char *saved = getenv("XDG_RUNTIME_DIR") ? strdup(getenv("XDG_RUNTIME_DIR")) : NULL;
	struct stat st;

	snprintf(system, sizeof system, "/run/user/%lu", (unsigned long)getuid());
	if (stat(system, &st) != 0 || !S_ISDIR(st.st_mode)) {
		printf("note: no %s on this host, the system runtime folder row is skipped\n", system);
		free(saved);
		return;
	}
	unsetenv("XDG_RUNTIME_DIR");
	a_view(&v, WPE_CONTAIN_NET_ENDPOINT, 1);
	chk("the mask is made", wpe_contain_view_host_runtime(&v), 0);
	chk_true("with no XDG_RUNTIME_DIR the system's runtime folder is masked", list_has(&v.mask_dirs, system));
	wpe_contain_view_free(&v);
	setenv("XDG_RUNTIME_DIR", "/usr/lib", 1);
	a_view(&v, WPE_CONTAIN_NET_ENDPOINT, 1);
	chk("the mask is made again", wpe_contain_view_host_runtime(&v), 0);
	chk_true("with XDG_RUNTIME_DIR elsewhere both the named folder and the system's are masked",
	         list_has(&v.mask_dirs, "/usr/lib") && list_has(&v.mask_dirs, system));
	wpe_contain_view_free(&v);
	if (saved)
		setenv("XDG_RUNTIME_DIR", saved, 1);
	else
		unsetenv("XDG_RUNTIME_DIR");
	free(saved);
}

/* @scenario SC-ai-contain-p4b-unit-files */
static void test_an_engines_files_are_the_hosts_own_read_only_with_its_places_writable(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	int root, dev, proc, home, ws, sep, stage;

	a_view(&v, WPE_CONTAIN_NET_ENDPOINT, 1);
	v.forward_port = 43211;
	v.host_files = 1;
	wpe_contain_list_free(&v.system);                    /* the engine's view lists no system folder: the host's own is shown */
	v.home[0] = '\0';                                    /* and carries no home to empty: its login lives there */
	wpe_contain_list_add(&v.rw, "/home/u");
	wpe_contain_list_free(&v.mask_dirs);
	wpe_contain_list_add(&v.mask_dirs, "/srv/runtime");   /* the runtime folder, outside /run */
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	root = at_pair(a, "--ro-bind", "/");
	dev = at_pair(a, "--dev", "/dev");
	proc = at_pair(a, "--proc", "/proc");
	home = at_bind(a, "--bind", "/home/u");
	ws = at_bind(a, "--bind", "/home/u/ws");
	sep = at(a, "--", at(a, "--", 0) + 1);               /* the first is pasta's own: bwrap's follows */
	stage = at(a, "--stage2", sep > 0 ? sep : 0);
	chk_true("the host's files are shown as they are, and read-only: no profile binds / writable",
	         root > 0 && at_pair(a, "--bind", "/") < 0);
	chk_true("a /dev and a /proc of the sandbox's own come with them", dev > root && proc > root);
	chk_true("the user's home and the workspace are the only writable places, parents first",
	         home > proc && ws > home &&
	         at_bind(a, "--bind", "/tmp") < 0 && at_bind(a, "--bind", "/var/tmp") < 0);
	chk_true("/run, /tmp and /var/tmp are empty folders of the sandbox's own, before any bind (so a bind inside one stays)",
	         at_pair(a, "--tmpfs", "/run") > proc && at_pair(a, "--tmpfs", "/tmp") > proc &&
	         at_pair(a, "--tmpfs", "/var/tmp") > proc && at_pair(a, "--tmpfs", "/run") < home &&
	         at_pair(a, "--tmpfs", "/tmp") < home && at_pair(a, "--tmpfs", "/var/tmp") < home);
	chk_true("the runtime folder, wherever it is, is hidden after every bind",
	         at_pair(a, "--tmpfs", "/srv/runtime") > ws);
	chk_true("the home itself is not emptied", at_pair(a, "--tmpfs", "/home/u") < 0);
	chk_true("the command starts in the workspace, behind the helper's second stage",
	         at_pair(a, "--chdir", "/home/u/ws") > 0 && sep > ws && stage > sep);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/** at_alias - The index of a bind of @source at @name with @opt, or -1. */
static int at_alias(char **v, const char *opt, const char *source, const char *name)
{
	int i;

	for (i = 0; v && v[i] && v[i + 1] && v[i + 2]; i++)
		if (strcmp(v[i], opt) == 0 && strcmp(v[i + 1], source) == 0 && strcmp(v[i + 2], name) == 0)
			return i;
	return -1;
}

/* @scenario SC-ai-contain-p5a-unit-home */
static void test_a_hosted_commands_home_is_emptied_before_its_places_and_its_names_are_bound(void)
{
	WpeContainView v;
	char *prog[] = { "/bin/true", NULL };
	char **a;
	int tmp, home, ws, dir, link, mask;

	a_view(&v, WPE_CONTAIN_NET_ENDPOINT, 1);
	v.forward_port = 43211;
	v.host_files = 1;
	wpe_contain_list_free(&v.system);
	wpe_contain_list_add(&v.links, "/tmp/x/link");             /* a name the command uses for a folder ... */
	wpe_contain_list_add(&v.link_targets, "/tmp/x/real");
	wpe_contain_list_add(&v.name_dirs, "/tmp/x/side");         /* ... and a folder a ".." in a name climbs */
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_view_free(&v);
		return;
	}
	tmp = at_pair(a, "--tmpfs", "/tmp");
	home = at_pair(a, "--tmpfs", "/home/u");
	ws = at_bind(a, "--bind", "/home/u/ws");
	dir = at_pair(a, "--dir", "/tmp/x/side");
	link = at_alias(a, "--symlink", "/tmp/x/real", "/tmp/x/link");
	mask = at_pair(a, "--tmpfs", "/home/u/ws/.ssh");
	chk_true("the home is emptied after the emptied /tmp and before any place", home > tmp && ws > home);
	chk_true("the empty folder of a '..' is made after the masks", dir > mask && mask > ws);
	chk_true("a name is a link laid after the places and the masks, never a second bind of the folder",
	         link > mask && at_alias(a, "--ro-bind", "/tmp/x/real", "/tmp/x/link") < 0 &&
	         at_alias(a, "--bind", "/tmp/x/real", "/tmp/x/link") < 0);
	wpe_contain_env_free(a);
	wpe_contain_view_free(&v);
}

/* ---- the names of the host view: one owner ------------------------------------------------ */

/** hv_path - @root/@rel into @out. */
static void hv_path(char *out, size_t n, const char *root, const char *rel)
{
	snprintf(out, n, "%s/%s", root, rel);
}

/** hv_dirs - Make @root/@rel and every folder above it below @root. */
static void hv_dirs(const char *root, const char *rel)
{
	char p[PATH_MAX], *s;

	hv_path(p, sizeof p, root, rel);
	for (s = p + strlen(root) + 1; *s; s++)
		if (*s == '/') {
			*s = '\0';
			mkdir(p, 0755);
			*s = '/';
		}
	mkdir(p, 0755);
}

/** hv_link - Make @root/@link a link to @target (a path, taken as written). */
static void hv_link(const char *root, const char *target, const char *link)
{
	char p[PATH_MAX];

	hv_path(p, sizeof p, root, link);
	if (symlink(target, p) != 0)
		printf("FAIL: symlink %s: %s\n", p, strerror(errno));
}

/** hv_link_in - As hv_link, the target being @root/@rel too. */
static void hv_link_in(const char *root, const char *rel, const char *link)
{
	char t[PATH_MAX];

	hv_path(t, sizeof t, root, rel);
	hv_link(root, t, link);
}

/** hv_tree - The folder the rows of the names owner work in: a workspace, a home with credential places and
 * a toolchain folder, folders a name leads to, and links to them.  Under /var/tmp, which the host view empties. */
static int hv_tree(char *root, size_t n)
{
	static const char *const dirs[] = {
		"ws", "home/.ssh", "home/.config/gh", "home/.config/xwpe", "home/.config/other", "home/.local/bin",
		"home/.local/state/xwpe", "data", "bin2", "T/sub", "T/x", "real", "real2", "run", NULL
	};
	char tmpl[] = "/var/tmp/xwpe-hv-XXXXXX", p[PATH_MAX], real[PATH_MAX];
	int i;

	if (!mkdtemp(tmpl)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return -1;
	}
	if (!realpath(tmpl, real) || strlen(real) >= n)
		return -1;
	snprintf(root, n, "%s", real);
	for (i = 0; dirs[i]; i++)
		hv_dirs(root, dirs[i]);
	hv_path(p, sizeof p, root, "home/.ssh/id");
	mk_file(p, "SSH-KEY");
	hv_path(p, sizeof p, root, "home/.config/gh/hosts.yml");
	mk_file(p, "GH-TOKEN");
	hv_path(p, sizeof p, root, "home/.config/other/o.txt");
	mk_file(p, "other");
	hv_link_in(root, "home/.config", "cfglink");
	hv_link_in(root, "home", "homelink");
	hv_link_in(root, "data", "home/datalink");
	hv_link_in(root, "bin2", "home/mybin");
	hv_link_in(root, "T", "l");
	hv_link_in(root, "ws", "wslink");
	hv_link_in(root, "real", "lnk");
	return 0;
}

/** hv_environment - Point the editor's own places at the tree's home for one row; hv_restore puts them back. */
static char hv_saved_home[PATH_MAX];
static int hv_had_home;

static void hv_environment(const char *root)
{
	char home[PATH_MAX], state[PATH_MAX];
	const char *old = getenv("HOME");

	hv_had_home = old != NULL;
	snprintf(hv_saved_home, sizeof hv_saved_home, "%s", old ? old : "");
	hv_path(home, sizeof home, root, "home");
	hv_path(state, sizeof state, root, "home/.local/state/xwpe");
	setenv("HOME", home, 1);
	unsetenv("XDG_CONFIG_HOME");
	unsetenv("XDG_STATE_HOME");
	unsetenv("XDG_RUNTIME_DIR");
	unsetenv(WPE_CONTAIN_ENV_HOST_READ);
	unsetenv(WPE_CONTAIN_ENV_HOST_WRITE);
	wpe_contain_state_set(state);
}

static void hv_restore(const char *root)
{
	if (hv_had_home)
		setenv("HOME", hv_saved_home, 1);
	else
		unsetenv("HOME");
	wpe_contain_state_set(NULL);
	wpe_contain_host_read_set(NULL);
	wpe_contain_host_write_set(NULL);
	rm_tree(root);
}

/** hv_view - A host view built by hand over the tree: the workspace and the home, as the maker makes them. */
static void hv_view(WpeContainView *v, const char *root)
{
	char ws[PATH_MAX], home[PATH_MAX];

	memset(v, 0, sizeof *v);
	hv_path(ws, sizeof ws, root, "ws");
	hv_path(home, sizeof home, root, "home");
	v->host_files = 1;
	v->net = WPE_CONTAIN_NET_OFF;
	v->bwrap = "/usr/bin/bwrap";
	snprintf(v->home, sizeof v->home, "%s", home);
	snprintf(v->chdir, sizeof v->chdir, "%s", ws);
	wpe_contain_list_add(&v->roots, ws);
}

/** hv_git_folder - Make the folder @root/@rel look like a git folder; @core are lines of its [core]. */
static void hv_git_folder(const char *root, const char *rel, const char *core)
{
	char p[PATH_MAX], sub[PATH_MAX], text[PATH_MAX];

	snprintf(sub, sizeof sub, "%s/objects", rel);
	hv_dirs(root, sub);
	snprintf(sub, sizeof sub, "%s/refs", rel);
	hv_dirs(root, sub);
	snprintf(sub, sizeof sub, "%s/HEAD", rel);
	hv_path(p, sizeof p, root, sub);
	mk_file(p, "ref: refs/heads/main\n");
	snprintf(sub, sizeof sub, "%s/config", rel);
	hv_path(p, sizeof p, root, sub);
	snprintf(text, sizeof text, "[core]\n\tbare = false\n%s", core);
	mk_file(p, text);
}

/** hv_pointer - Make the folder @root/@ws a checkout whose .git file names the git folder @root/@gitdir. */
static void hv_pointer(const char *root, const char *ws, const char *gitdir)
{
	char p[PATH_MAX], sub[PATH_MAX], text[PATH_MAX * 2];

	hv_dirs(root, ws);
	snprintf(sub, sizeof sub, "%s/.git", ws);
	hv_path(p, sizeof p, root, sub);
	snprintf(text, sizeof text, "gitdir: %s/%s\n", root, gitdir);
	mk_file(p, text);
}

/** hv_worktree - Make @root/@ws a linked worktree of the repository @root/@repo, which names @named back. */
static void hv_worktree(const char *root, const char *repo, const char *ws, const char *named)
{
	char p[PATH_MAX], sub[PATH_MAX], dir[PATH_MAX], text[PATH_MAX * 2];

	snprintf(sub, sizeof sub, "%s/.git", repo);
	hv_git_folder(root, sub, "");
	snprintf(dir, sizeof dir, "%s/.git/worktrees/w", repo);
	hv_dirs(root, dir);
	test_path_join(sub, sizeof sub, dir, "HEAD");
	hv_path(p, sizeof p, root, sub);
	mk_file(p, "ref: refs/heads/w\n");
	test_path_join(sub, sizeof sub, dir, "commondir");
	hv_path(p, sizeof p, root, sub);
	mk_file(p, "../..\n");
	test_path_join(sub, sizeof sub, dir, "gitdir");
	hv_path(p, sizeof p, root, sub);
	snprintf(text, sizeof text, "%s/%s/.git\n", root, named);
	mk_file(p, text);
	hv_pointer(root, ws, dir);
}

/** hv_made - The view @profile makes for a start in @root/@ws. */
static int hv_made(WpeContainView *v, const WpeContainProfile *profile, const char *root, const char *ws)
{
	WpeChildSpec spec;
	WpeContainSystem sys;
	char cwd[PATH_MAX], *argv[] = { "/bin/true", NULL };

	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	hv_path(cwd, sizeof cwd, root, ws);
	spec.cwd = cwd;
	spec.argv = argv;
	return wpe_contain_test_view_make(v, profile, &sys, &spec, NULL);
}

/** repo_shown - How the own command of a start in @root/@ws gets @root/@git: 0 not, 1 read-only, 2 writable. */
static int repo_shown(const char *root, const char *ws, const char *git)
{
	WpeContainView v;
	char p[PATH_MAX];
	size_t i, n;
	int shown;

	if (hv_made(&v, &wpe_contain_host_command, root, ws) != 0)
		return -1;
	hv_path(p, sizeof p, root, git);
	n = strlen(p);
	shown = list_has(&v.ro, p);
	for (i = 0; i < v.rw.n; i++)
		if (strncmp(v.rw.v[i], p, n) == 0 && (v.rw.v[i][n] == '\0' || v.rw.v[i][n] == '/'))
			shown = 2;
	wpe_contain_view_free(&v);
	return shown;
}

/**
 * hv_home_checkout - A home that is a linked worktree of a repository the view hides, outside the home:
 * the repository names the home back, and the home is still nobody's own.
 */
static void hv_home_checkout(const char *root)
{
	char dots[] = "/tmp/xwpe-hv-dots-XXXXXX";
	char p[PATH_MAX], text[PATH_MAX * 2];
	WpeContainView v;

	if (!mkdtemp(dots)) {
		chk_true("a folder for the home's repository", 0);
		return;
	}
	hv_git_folder(dots, "repo", "");
	hv_dirs(dots, "repo/worktrees/w");
	hv_path(p, sizeof p, dots, "repo/worktrees/w/HEAD");
	mk_file(p, "ref: refs/heads/w\n");
	hv_path(p, sizeof p, dots, "repo/worktrees/w/commondir");
	mk_file(p, "../..\n");
	hv_path(p, sizeof p, dots, "repo/worktrees/w/gitdir");
	snprintf(text, sizeof text, "%s/home/.git\n", root);
	mk_file(p, text);
	snprintf(text, sizeof text, "gitdir: %s/repo/worktrees/w\n", dots);
	hv_path(p, sizeof p, root, "home/.git");
	mk_file(p, text);
	snprintf(p, sizeof p, "%s/repo", dots);
	chk("a start in the home makes its view", hv_made(&v, &wpe_contain_host_command, root, "home"), 0);
	chk_true("the home as a checkout is not the workspace's own", !list_has(&v.ro, p));
	wpe_contain_view_free(&v);
	rm_tree(dots);
}

/* @scenario SC-ai-contain-git-outside-own */
static void test_only_the_workspaces_own_repository_is_shown_and_read_only(void)
{
	char root[PATH_MAX], run[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_worktree(root, "home/project", "wsw", "wsw");
	chk("a linked worktree's repository takes its commits",
	    repo_shown(root, "wsw", "home/project/.git"), 2);
	chk("and its settings are shown read-only", repo_shown(root, "wsw", "home/project/.git/config") != 2, 1);
	hv_worktree(root, "home/other", "wsb", "elsewhere");
	chk("one that names another folder back is not shown", repo_shown(root, "wsb", "home/other/.git"), 0);
	hv_worktree(root, "home", "home/wt", "home/wt");
	chk("the home kept as a repository is not shown to its own worktree",
	    repo_shown(root, "home/wt", "home/.git"), 0);
	hv_worktree(root, "home/.ssh/keys", "wsk", "wsk");
	chk("a repository in a credential place is not shown", repo_shown(root, "wsk", "home/.ssh/keys/.git"), 0);
	hv_path(run, sizeof run, root, "home/run");
	setenv("XDG_RUNTIME_DIR", run, 1);
	hv_worktree(root, "home/run/repo", "wsr", "wsr");
	chk("nor one in the runtime folder", repo_shown(root, "wsr", "home/run/repo/.git"), 0);
	unsetenv("XDG_RUNTIME_DIR");

	hv_git_folder(root, "home/proj/.git", "");
	hv_git_folder(root, "home/proj/.git/modules/lib", "\tworktree = ../../../lib\n");
	hv_pointer(root, "home/proj/lib", "home/proj/.git/modules/lib");
	chk("a submodule whose folder leads back to it is shown read-only",
	    repo_shown(root, "home/proj/lib", "home/proj/.git/modules/lib"), 1);
	hv_git_folder(root, "home/proj/.git/modules/secret", "\tworktree = ../../../secret\n");
	hv_pointer(root, "home/proj/vendor", "home/proj/.git/modules/secret");
	chk("another submodule's folder is not", repo_shown(root, "home/proj/vendor", "home/proj/.git/modules/secret"), 0);
	hv_git_folder(root, "home/.git/modules/m", "\tworktree = ../../../m\n");
	hv_pointer(root, "home/m", "home/.git/modules/m");
	chk("a submodule of the home's own repository is not", repo_shown(root, "home/m", "home/.git/modules/m"), 0);
	hv_restore(root);

	/* the home itself as a checkout: its .git is a file, so no .git folder of the home holds the data */
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_home_checkout(root);

	hv_git_folder(root, "home/whole/.git", "");
	hv_dirs(root, "home/whole/sub");
	chk("a folder below a checkout does not open its repository",
	    repo_shown(root, "home/whole/sub", "home/whole/.git"), 0);
	hv_restore(root);
}

/** hv_tool_view - The view of a command of the assistant in @root/@ws, with a helper and the seam's word @force. */
static int hv_tool_view(WpeContainView *v, WpeContainSystem *sys, const char *root, const char *ws, const char *force)
{
	WpeChildSpec spec;
	char cwd[PATH_MAX], *argv[] = { "/bin/true", NULL };
	int rc;

	memset(&spec, 0, sizeof spec);
	memset(sys, 0, sizeof *sys);
	sys->namespaces = sys->supervised = sys->lock = 1;
	snprintf(sys->bwrap, sizeof sys->bwrap, "/usr/bin/bwrap");
	snprintf(sys->helper, sizeof sys->helper, "/bin/true");
	hv_path(cwd, sizeof cwd, root, ws);
	spec.cwd = cwd;
	spec.argv = argv;
	setenv(WPE_CONTAIN_ENV_FORCE, force, 1);
	rc = wpe_contain_test_view_make(v, &wpe_contain_tool, sys, &spec, NULL);
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	return rc;
}

static const char *const hv_caches[] = { "home/.gradle/caches", "home/.gradle/wrapper", "home/.npm/_cacache",
	"home/.cache/coursier", "home/.sbt/boot", "home/.ivy2/cache", "home/.ivy2/local", "home/.m2/repository" };
#define HV_CACHES (sizeof hv_caches / sizeof hv_caches[0])

/* @scenario SC-ai-contain-tool-caches-own-programs */
static void test_the_users_formatter_and_gits_filters_still_read_the_maven_repository(void)
{
	static const WpeContainProfile *const own[] = { &wpe_contain_hook, &wpe_contain_git };
	WpeContainView v;
	char root[PATH_MAX], maven[PATH_MAX], npm[PATH_MAX];
	size_t i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	for (i = 0; i < HV_CACHES; i++)
		hv_dirs(root, hv_caches[i]);
	hv_path(maven, sizeof maven, root, "home/.m2/repository");
	hv_path(npm, sizeof npm, root, "home/.npm/_cacache");
	for (i = 0; i < sizeof own / sizeof own[0]; i++) {
		hv_made(&v, own[i], root, "ws");
		chk_true("Maven's repository is read-only", list_has(&v.ro, maven) && !list_has(&v.caches, maven));
		chk_true("a cache they never had is not shown", !list_has(&v.ro, npm) && !list_has(&v.caches, npm));
		wpe_contain_view_free(&v);
	}
	hv_restore(root);
}

static int the_host_mount_table_is_there(const char *row);

/* @scenario SC-ai-contain-tool-caches-plan */
static void test_the_caches_of_the_build_tools_get_a_layer_or_are_read_only(void)
{
	WpeContainSystem sys;
	WpeContainView v;
	char root[PATH_MAX], p[PATH_MAX], note[600], *prog[] = { "/bin/true", NULL }, **a;
	size_t i;
	int src;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	wpe_contain_notice_reset();
	for (i = 0; i < HV_CACHES; i++)
		hv_dirs(root, hv_caches[i]);

	chk("a view with layers is made", hv_tool_view(&v, &sys, root, "ws", WPE_CONTAIN_FORCE_LAYERS), 0);
	chk("the web stays off", v.net, WPE_CONTAIN_NET_OFF);
	if (the_host_mount_table_is_there("a view with layers is not refused and its start is held")) {
		chk_true("and is not refused", v.refused_why == NULL);
		chk_true("a start with a layer is held", v.hold != NULL);
	}
	a = wpe_contain_ns_argv(&v, prog);
	for (i = 0; a && i < HV_CACHES; i++) {
		hv_path(p, sizeof p, root, hv_caches[i]);
		src = at_pair(a, "--overlay-src", p);
		chk_true(hv_caches[i], src > 0 && at_pair(a, "--tmp-overlay", p) == src + 2);
		chk_true("... and is bound no other way", at_pair(a, "--bind", p) < 0 && at_pair(a, "--ro-bind", p) < 0);
	}
	chk_true("a vector is made", a != NULL);
	wpe_contain_env_free(a);
	for (i = 0; i < 3; i++) {
		static const char *const beside[] = { "home/.gradle", "home/.npm", "home/.ivy2" };
		hv_path(p, sizeof p, root, beside[i]);
		chk_true("the folder with the logins is not shown", !list_has(&v.caches, p) && !list_has(&v.ro, p));
	}
	chk("nothing to say", wpe_contain_caches_note_once(note, sizeof note), 0);
	wpe_contain_view_free(&v);

	chk("a view without layers is made", hv_tool_view(&v, &sys, root, "ws", WPE_CONTAIN_FORCE_NO_LAYERS), 0);
	chk("no layer", (long)v.caches.n, 0);
	chk_true("a start without one is not held", v.hold == NULL);
	for (i = 0; i < HV_CACHES; i++) {
		hv_path(p, sizeof p, root, hv_caches[i]);
		chk_true("the cache is read-only", list_has(&v.ro, p));
	}
	wpe_contain_view_free(&v);
	chk("the note is said", wpe_contain_caches_note_once(note, sizeof note), 1);
	chk_true("each tool once", strstr(note, "here: Gradle, npm, coursier, sbt, Ivy, Maven.") != NULL);
	chk("and once only", wpe_contain_caches_note_once(note, sizeof note), 0);
	wpe_contain_notice_reset();
	hv_restore(root);
}

/* @scenario SC-ai-contain-tool-caches-links */
static void test_a_cache_behind_a_link_is_judged_by_where_it_leads(void)
{
	WpeContainSystem sys;
	WpeContainView v;
	char root[PATH_MAX], big[PATH_MAX], ssh[PATH_MAX], in_ws[PATH_MAX], home[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_dirs(root, "home/.npm");
	hv_dirs(root, "home/.sbt");
	hv_dirs(root, "home/.ivy2");
	hv_dirs(root, "home/.gradle");
	hv_dirs(root, "data/npm");
	hv_dirs(root, "ws/ivy");
	hv_link_in(root, "data/npm", "home/.npm/_cacache");
	hv_link_in(root, "home/.ssh", "home/.sbt/boot");
	hv_link_in(root, "home", "home/.gradle/caches");
	hv_link_in(root, "ws/ivy", "home/.ivy2/cache");
	hv_path(big, sizeof big, root, "data/npm");
	hv_path(ssh, sizeof ssh, root, "home/.ssh");
	hv_path(in_ws, sizeof in_ws, root, "ws/ivy");
	hv_path(home, sizeof home, root, "home");

	chk("a view is made", hv_tool_view(&v, &sys, root, "ws", WPE_CONTAIN_FORCE_LAYERS), 0);
	chk_true("a cache on another disk has its layer", list_has(&v.caches, big));
	chk_true("a link to the keys shows nothing", !list_has(&v.caches, ssh) && !list_has(&v.ro, ssh));
	chk_true("a link to the home shows nothing", !list_has(&v.caches, home) && !list_has(&v.ro, home));
	chk_true("one into the workspace stays the workspace's", !list_has(&v.caches, in_ws) && !list_has(&v.ro, in_ws));
	wpe_contain_view_free(&v);

	chk("a view of the home is made", hv_tool_view(&v, &sys, root, "home", WPE_CONTAIN_FORCE_LAYERS), 0);
	chk_true("where a command can make the link it is not followed", !list_has(&v.caches, big) && !list_has(&v.ro, big));
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-toolchain-five */
static void test_each_toolchain_folder_and_the_version_file_are_shown_as_they_should(void)
{
	static const char *const homes[] = { "home/.volta", "home/.bun", "home/.nodenv", "home/.local/share/mise",
		"home/.local/share/pnpm" };
	WpeContainView v;
	char root[PATH_MAX], p[PATH_MAX], f[PATH_MAX], t[PATH_MAX];
	size_t i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	for (i = 0; i < sizeof homes / sizeof homes[0]; i++)
		hv_dirs(root, homes[i]);
	hv_path(f, sizeof f, root, "home/.tool-versions");
	mk_file(f, "nodejs 20\n");
	hv_made(&v, &wpe_contain_host_command, root, "ws");
	for (i = 0; i < sizeof homes / sizeof homes[0]; i++) {
		hv_path(p, sizeof p, root, homes[i]);
		chk_true(homes[i], list_has(&v.ro, p));
	}
	chk_true("the version file is shown", list_has(&v.ro, f));
	wpe_contain_view_free(&v);

	chk("no version file", unlink(f), 0);
	hv_dirs(root, "home/.tool-versions");
	hv_made(&v, &wpe_contain_host_command, root, "ws");
	chk_true("a folder of that name is not shown", !list_has(&v.ro, f));
	wpe_contain_view_free(&v);

	chk("no such folder", rmdir(f), 0);
	hv_link_in(root, "home/.ssh/id", "home/.tool-versions");
	hv_made(&v, &wpe_contain_host_command, root, "ws");
	hv_path(t, sizeof t, root, "home/.ssh/id");
	chk_true("a version file that is a key is not shown", !list_has(&v.ro, t));
	wpe_contain_view_free(&v);

	chk("no link", unlink(f), 0);
	hv_path(t, sizeof t, root, "ws/versions");
	mk_file(t, "x\n");
	hv_link_in(root, "ws/versions", "home/.tool-versions");
	hv_made(&v, &wpe_contain_host_command, root, "ws");
	chk_true("one kept in the workspace stays writable", !list_has(&v.ro, t));
	wpe_contain_view_free(&v);
	hv_made(&v, &wpe_contain_tool, root, "ws");
	chk_true("for the assistant's own commands too", !list_has(&v.ro, t));
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-toolchain-secrets */
static void test_logins_kept_inside_a_toolchain_or_beside_another_configuration_folder_are_masked(void)
{
	static const char *const secrets[] = { "home/.asdf/installs/rust/1.80/credentials.toml",
		"home/.asdf/installs/nodejs/20/etc/npmrc", "home/.local/share/mise/installs/node/20/etc/npmrc",
		"home/.nodenv/versions/20/etc/npmrc", "home/.volta/tools/image/node/20/etc/npmrc",
		"home/.nvm/versions/node/v20/etc/npmrc", "home/.local/share/pnpm/nodejs/20/etc/npmrc",
		"home/.pyenv/versions/3.12/pip.conf", "home/.config/git/credentials" };
	WpeContainView v;
	char root[PATH_MAX], p[PATH_MAX], dir[PATH_MAX], home[PATH_MAX], other[PATH_MAX], *slash;
	size_t i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	for (i = 0; i < sizeof secrets / sizeof secrets[0]; i++) {
		snprintf(dir, sizeof dir, "%s", secrets[i]);
		slash = strrchr(dir, '/');
		*slash = '\0';
		hv_dirs(root, dir);
		hv_path(p, sizeof p, root, secrets[i]);
		mk_file(p, "token\n");
	}
	hv_path(home, sizeof home, root, "home");
	hv_path(other, sizeof other, root, "home/cfg2");
	setenv("XDG_CONFIG_HOME", other, 1);
	setenv(WPE_CONTAIN_ENV_HOST_READ, home, 1);
	hv_made(&v, &wpe_contain_host_command, root, "ws");
	for (i = 0; i < sizeof secrets / sizeof secrets[0]; i++) {
		hv_path(p, sizeof p, root, secrets[i]);
		chk_true(secrets[i], list_has(&v.mask_files, p));
	}
	wpe_contain_view_free(&v);
	/* the folder of the stored passwords holds a credential under ~/.config too, so no gate shows it */
	hv_path(p, sizeof p, root, "home/.config/git");
	chk("~/.config/git holds a credential", wpe_contain_holds_credentials(p), 1);
	unsetenv("XDG_CONFIG_HOME");
	hv_restore(root);
}

/* @scenario SC-ai-contain-engine-home-profiles */
static void test_the_view_of_every_engine_profile_empties_the_home(void)
{
	const WpeContainProfile *profiles[] = { &wpe_contain_cli_text, &wpe_contain_host_claude,
		&wpe_contain_cli_text_web, &wpe_contain_host_claude_web, &wpe_contain_local_model };
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	char root[PATH_MAX], cwd[PATH_MAX], home[PATH_MAX], ssh[PATH_MAX], *argv[] = { "/bin/true", NULL };
	size_t i;
	int table_here;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	table_here = the_host_mount_table_is_there("an engine's view is not refused");
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	hv_path(cwd, sizeof cwd, root, "ws");
	hv_path(home, sizeof home, root, "home");
	hv_path(ssh, sizeof ssh, root, "home/.ssh");
	spec.cwd = cwd;
	spec.argv = argv;
	for (i = 0; i < sizeof profiles / sizeof profiles[0]; i++) {
		chk("an engine's view is made",
		    wpe_contain_test_view_make(&v, profiles[i], &sys, &spec, NULL), 0);
		chk_true("refused only where the mounts cannot be read", (v.refused_why == NULL) == (table_here != 0));
		chk_true("it has the home, which the sandbox empties", strcmp(v.home, home) == 0);
		chk_true("the home is in no list of what is shown",
		         !list_has(&v.rw, home) && !list_has(&v.ro, home) && !list_has(&v.roots, home));
		chk_true("nor are the user's keys",
		         !list_has(&v.rw, ssh) && !list_has(&v.ro, ssh) && !list_has(&v.grants, ssh));
		wpe_contain_view_free(&v);
	}
	hv_restore(root);
}

/** spot_check - What the names' check says of one link alone, in an engine's view of the tree. */
static int spot_check(const char *root, const char *spot, const char *target)
{
	WpeContainView v;
	char engine[PATH_MAX], notes[PATH_MAX], copy[PATH_MAX], s[PATH_MAX], t[PATH_MAX];
	int rc;

	hv_view(&v, root);
	hv_path(engine, sizeof engine, root, "home/.claude");
	hv_path(notes, sizeof notes, root, "home/.claude.json");
	hv_path(copy, sizeof copy, root, "home/.local/state/xwpe/copy");
	snprintf(v.engine_dir, sizeof v.engine_dir, "%s", engine);
	snprintf(v.notes_spot, sizeof v.notes_spot, "%s", notes);
	snprintf(v.notes_copy, sizeof v.notes_copy, "%s", copy);
	hv_path(s, sizeof s, root, spot);
	hv_path(t, sizeof t, root, target);
	wpe_contain_list_add(&v.links, s);
	wpe_contain_list_add(&v.link_targets, t);
	rc = wpe_contain_test_check_names(&v);
	wpe_contain_view_free(&v);
	return rc;
}

/* @scenario SC-ai-contain-engine-home-pair */
static void test_a_spot_is_let_through_only_with_its_own_target(void)
{
	char root[PATH_MAX], netrc[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(netrc, sizeof netrc, root, "home/.netrc");
	mk_file(netrc, "NETRC");
	chk("the notes name linked to the engine's copy of them",
	    spot_check(root, "home/.claude.json", "home/.local/state/xwpe/copy"), 0);
	chk("the notes name linked to another file is refused",
	    spot_check(root, "home/.claude.json", "home/.netrc"), -1);
	chk("another credential name linked to the copy is refused",
	    spot_check(root, "home/.netrc", "home/.local/state/xwpe/copy"), -1);
	hv_restore(root);
}

/* @scenario SC-ai-contain-mise-versions */
static void test_the_version_managers_settings_are_shown_only_when_they_name_versions(void)
{
	static const struct {
		const char *what, *text;
		int shown;
	} files[] = {
		{ "versions only", "# mine\n[tools]\nnode = \"22\"\n\npython = \"3.12\"\n", 1 },
		{ "an environment beside them", "[tools]\nnode = \"22\"\n[env]\nTOKEN = \"x\"\n", 0 },
		{ "a setting before them", "env.TOKEN = \"x\"\n[tools]\nnode = \"22\"\n", 0 },
		{ "a table of its own", "[settings]\ngithub_token = \"x\"\n", 0 },
	};
	WpeContainView v;
	char root[PATH_MAX], p[PATH_MAX];
	size_t i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_dirs(root, "home/.config/mise");
	hv_path(p, sizeof p, root, "home/.config/mise/config.toml");
	for (i = 0; i < sizeof files / sizeof files[0]; i++) {
		mk_file(p, files[i].text);
		hv_made(&v, &wpe_contain_host_command, root, "ws");
		chk(files[i].what, list_has(&v.ro, p), files[i].shown);
		wpe_contain_view_free(&v);
		hv_made(&v, &wpe_contain_tool, root, "ws");
		chk(files[i].what, list_has(&v.ro, p), files[i].shown);
		wpe_contain_view_free(&v);
	}
	hv_restore(root);
}

/** tool_sees - How a command of the editor's own agent in @root/ws gets @root/@git: 0 not at all. */
static int tool_sees(const char *root, const WpeContainProfile *profile, const char *git)
{
	WpeContainView v;
	char p[PATH_MAX];
	size_t i, n;
	int seen = 0;

	if (hv_made(&v, profile, root, "ws") != 0)
		return -1;
	hv_path(p, sizeof p, root, git);
	n = strlen(p);
	for (i = 0; i < v.rw.n; i++)
		seen |= strncmp(v.rw.v[i], p, n) == 0 && (v.rw.v[i][n] == '\0' || v.rw.v[i][n] == '/');
	for (i = 0; i < v.ro.n; i++)
		seen |= strncmp(v.ro.v[i], p, n) == 0 && (v.ro.v[i][n] == '\0' || v.ro.v[i][n] == '/');
	wpe_contain_view_free(&v);
	return seen;
}

/* @scenario SC-ai-contain-git-entry-claimed */
static void test_an_entry_inside_the_workspace_opens_no_repository_that_does_not_claim_it(void)
{
	const WpeContainProfile *const profiles[] = { &wpe_contain_tool, &wpe_contain_tool_git };
	char root[PATH_MAX], p[PATH_MAX], text[PATH_MAX * 2];
	size_t i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_git_folder(root, "ws/.git", "");
	hv_git_folder(root, "home/other/.git", "");
	hv_dirs(root, "ws/planted");
	hv_pointer(root, "ws/planted", "home/other/.git");
	hv_git_folder(root, "home/second/.git", "");
	hv_git_folder(root, "ws/nested/.git", "");
	hv_path(p, sizeof p, root, "ws/nested/.git/commondir");
	snprintf(text, sizeof text, "%s/home/second/.git\n", root);
	mk_file(p, text);
	/* a checkout of its own at home/wt2: the folder names that one back, not the planted entry */
	hv_worktree(root, "home/third", "home/wt2", "home/wt2");
	hv_dirs(root, "ws/borrowed");
	hv_pointer(root, "ws/borrowed", "home/third/.git/worktrees/w");
	for (i = 0; i < sizeof profiles / sizeof profiles[0]; i++) {
		chk("a planted .git file opens nothing", tool_sees(root, profiles[i], "home/other/.git"), 0);
		chk("nor a planted commondir", tool_sees(root, profiles[i], "home/second/.git"), 0);
		chk("nor another checkout's worktree folder", tool_sees(root, profiles[i], "home/third/.git"), 0);
		chk("the workspace's own repository is shown", tool_sees(root, profiles[i], "ws/.git"), 1);
	}
	hv_worktree(root, "home/fourth", "ws/linked", "ws/linked");
	chk("a worktree that is named back is shown", tool_sees(root, &wpe_contain_tool_git, "home/fourth/.git"), 1);
	hv_restore(root);
}

/** hv_has_link - Does the view lay a link at @root/@spot to @root/@target? */
static int hv_has_link(const WpeContainView *v, const char *root, const char *spot, const char *target)
{
	char s[PATH_MAX], t[PATH_MAX];
	size_t i;

	hv_path(s, sizeof s, root, spot);
	hv_path(t, sizeof t, root, target);
	for (i = 0; i < v->links.n && i < v->link_targets.n; i++)
		if (strcmp(v->links.v[i], s) == 0 && strcmp(v->link_targets.v[i], t) == 0)
			return 1;
	return 0;
}

/** hv_has_dir - Does the view lay an empty folder at @root/@spot? */
static int hv_has_dir(const WpeContainView *v, const char *root, const char *spot)
{
	char s[PATH_MAX];
	size_t i;

	hv_path(s, sizeof s, root, spot);
	for (i = 0; i < v->name_dirs.n; i++)
		if (strcmp(v->name_dirs.v[i], s) == 0)
			return 1;
	return 0;
}

/** hv_walk - Ask @root/@rel as a word of the command line, lay the names, say how many links and folders came. */
static void hv_walk(WpeContainView *v, const char *root, const char *rel)
{
	char p[PATH_MAX];

	hv_path(p, sizeof p, root, rel);
	wpe_contain_test_name_ask(v, p, WPE_CONTAIN_NAME_WORD, NULL);
	wpe_contain_test_names_lay(v);
}

/** hv_row - One row of the walk table: a fresh view, one name, then what was laid. */
static void hv_row(const char *what, const char *root, const char *rel, int links, int dirs, int dropped)
{
	WpeContainView v;
	char label[256];

	hv_view(&v, root);
	hv_walk(&v, root, rel);
	snprintf(label, sizeof label, "%s: links laid", what);
	chk(label, (long)v.links.n, links);
	snprintf(label, sizeof label, "%s: empty folders laid", what);
	chk(label, (long)v.name_dirs.n, dirs);
	snprintf(label, sizeof label, "%s: names dropped", what);
	chk(label, v.names_dropped, dropped);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-hv-walk */
static void test_a_name_is_walked_as_the_kernel_walks_it(void)
{
	WpeContainView v;
	char root[PATH_MAX], p[PATH_MAX], q[PATH_MAX], name[64];
	int i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_row("a name that is its own real path", root, "real", 0, 0, 0);
	hv_row("a final link", root, "lnk", 1, 0, 0);
	hv_row("a middle link", root, "l/sub", 1, 0, 0);
	hv_view(&v, root);
	hv_walk(&v, root, "l/sub");
	chk_true("a middle link is laid at the link, not at the folder under it", hv_has_link(&v, root, "l", "T"));
	wpe_contain_view_free(&v);
	hv_link_in(root, "lnk", "l1");                 /* a link to a link, both hidden */
	hv_link_in(root, "l1", "l2");
	hv_view(&v, root);
	hv_walk(&v, root, "l2");
	chk_true("a link to a link is one link to the real folder", hv_has_link(&v, root, "l2", "real") && v.links.n == 1);
	wpe_contain_view_free(&v);
	hv_dirs(root, "side");
	hv_view(&v, root);
	hv_walk(&v, root, "side/../real");
	chk_true("dir/.. climbs an empty folder, laid so the climb finds it", hv_has_dir(&v, root, "side") && v.links.n == 0);
	wpe_contain_view_free(&v);
	hv_link_in(root, "T/sub", "l3");               /* a link, then .., physically: the link's own parent */
	hv_view(&v, root);
	hv_walk(&v, root, "l3/../x");
	chk_true("link/.. is taken from the link's target, never lexically",
	         hv_has_link(&v, root, "l3", "T/sub") && hv_has_dir(&v, root, "T/sub") && v.names_dropped == 0);
	wpe_contain_view_free(&v);
	hv_link(root, "../lnk2", "ws/sl");               /* a shown link (in the workspace) that leads through a hidden one */
	hv_link_in(root, "real", "lnk2");
	hv_view(&v, root);
	hv_walk(&v, root, "ws/sl");
	chk_true("a shown link serves where it is and its text is walked on: the hidden link behind it is laid",
	         hv_has_link(&v, root, "lnk2", "real") && v.links.n == 1);
	wpe_contain_view_free(&v);
	hv_path(p, sizeof p, root, "");
	p[strlen(p) - 1] = '\0';
	snprintf(q, sizeof q, "%s//./lnk", p);
	hv_view(&v, root);
	wpe_contain_test_name_ask(&v, q, WPE_CONTAIN_NAME_WORD, NULL);
	wpe_contain_test_names_lay(&v);
	chk_true(". and // in a name lay the clean spot", hv_has_link(&v, root, "lnk", "real") && v.links.n == 1);
	wpe_contain_view_free(&v);
	hv_path(p, sizeof p, root, "ws/c40");            /* 41 links, all shown: past the kernel's own bound */
	if (symlink("../real", p) != 0)
		printf("FAIL: symlink: %s\n", strerror(errno));
	for (i = 39; i >= 0; i--) {
		snprintf(name, sizeof name, "ws/c%d", i);
		hv_path(p, sizeof p, root, name);
		snprintf(name, sizeof name, "c%d", i + 1);
		if (symlink(name, p) != 0)
			printf("FAIL: symlink: %s\n", strerror(errno));
	}
	hv_row("41 links (the kernel's own bound: the name does not resolve, so it is never kept)", root, "ws/c0", 0, 0, 0);
	hv_path(p, sizeof p, root, "ws/c1");
	{
		WpeContainView w;

		hv_view(&w, root);
		wpe_contain_test_name_ask(&w, p, WPE_CONTAIN_NAME_WORD, NULL);
		wpe_contain_test_names_lay(&w);
		chk("40 links are still walked", w.names_dropped, 0);
		wpe_contain_view_free(&w);
	}
	{
		char deep[PATH_MAX + 64];
		size_t len = 0;

		hv_view(&v, root);
		while (len + 2 < sizeof deep) {
			deep[len++] = '/';
			deep[len++] = 'a';
		}
		deep[len] = '\0';
		chk("a name that does not fit is not asked at all", wpe_contain_test_name_ask(&v, deep, WPE_CONTAIN_NAME_WORD, NULL), 0);
		chk("and nothing of it is kept", (long)v.names.n, 0);
		wpe_contain_view_free(&v);
	}
	hv_restore(root);
}

/* @scenario SC-ai-contain-hv-retarget */
static void test_a_link_moved_between_the_ask_and_the_lay_is_dropped_with_its_name(void)
{
	WpeContainView v;
	char root[PATH_MAX], p[PATH_MAX], real[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_view(&v, root);
	hv_path(p, sizeof p, root, "lnk");
	hv_path(real, sizeof real, root, "real");
	chk("the name is asked", wpe_contain_test_name_ask(&v, p, WPE_CONTAIN_NAME_WORD, NULL), 0);
	chk_true("and its folder is mounted at its real path", v.ro.n == 1 && strcmp(v.ro.v[0], real) == 0);
	unlink(p);
	hv_link_in(root, "real2", "lnk");                 /* the link now leads elsewhere */
	wpe_contain_test_names_lay(&v);
	chk("no entry is laid for that name", (long)(v.links.n + v.name_dirs.n), 0);
	chk("it is counted as dropped", v.names_dropped, 1);
	chk_true("the place stays at the gated real path", v.ro.n == 1 && strcmp(v.ro.v[0], real) == 0);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-hv-unsafe-spot */
static void test_no_name_is_laid_inside_a_credential_place_or_the_runtime_folder(void)
{
	WpeContainView v;
	char root[PATH_MAX], p[PATH_MAX], run[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_link_in(root, "data", "home/.ssh/lk");          /* a link inside a credential place, to a folder that is fine */
	hv_path(run, sizeof run, root, "run");
	setenv("XDG_RUNTIME_DIR", run, 1);
	hv_link_in(root, "data", "run/lk");                /* and one inside the runtime folder */
	hv_view(&v, root);
	hv_path(p, sizeof p, root, "home/.ssh/lk");
	wpe_contain_test_name_ask(&v, p, WPE_CONTAIN_NAME_LISTED_RO, "AIHostRead");
	hv_path(p, sizeof p, root, "run/lk");
	wpe_contain_test_name_ask(&v, p, WPE_CONTAIN_NAME_WORD, NULL);
	wpe_contain_test_names_lay(&v);
	chk("no link is laid in a credential place or the runtime folder", (long)v.links.n, 0);
	chk("both names are dropped", v.names_dropped, 2);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/** hv_mask_names - Make every place the masks hide in the tree's home, as a folder with a file inside. */
static void hv_make_masked_places(const char *root)
{
	const char *const *h = wpe_contain_test_mask_home(), *const *c = wpe_contain_test_mask_config();
	char rel[PATH_MAX];
	int i;

	for (i = 0; h[i]; i++) {
		snprintf(rel, sizeof rel, "home/%s", h[i]);
		hv_dirs(root, rel);
	}
	for (i = 0; c[i]; i++) {
		snprintf(rel, sizeof rel, "home/.config/%s", c[i]);
		hv_dirs(root, rel);
	}
	hv_dirs(root, "home/.claude");
}

/** hv_refused_as_credential - Is @place, and a folder inside it, refused with the credential words? */
static int hv_refused_as_credential(WpeContainView *v, const char *place)
{
	char inner[PATH_MAX];
	const char *why;

	snprintf(inner, sizeof inner, "%s/inner", place);
	mkdir(inner, 0755);
	why = wpe_contain_test_name_why_not(v, place, WPE_CONTAIN_NAME_LISTED_RO);
	if (!why || !strstr(why, "credentials")) {
		printf("FAIL: %s is not refused as a credential place\n", place);
		return 0;
	}
	why = wpe_contain_test_name_why_not(v, inner, WPE_CONTAIN_NAME_LISTED_RO);
	if (!why || !strstr(why, "credentials")) {
		printf("FAIL: %s is not refused as a credential place\n", inner);
		return 0;
	}
	return 1;
}

/* @scenario SC-ai-contain-hv-credentials */
static void test_the_gate_refuses_every_place_the_masks_hide_and_not_the_folder_that_holds_it(void)
{
	WpeContainView v;
	char root[PATH_MAX], cfg[PATH_MAX];
	size_t i;
	int all = 1;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_make_masked_places(root);
	hv_view(&v, root);
	hv_path(cfg, sizeof cfg, root, "home");
	wpe_contain_list_add(&v.roots, cfg);                 /* the workspace is the home: every existing place is masked */
	wpe_contain_test_masks_make(&v, &wpe_contain_host_command);
	chk_true("the masks found the places", v.mask_dirs.n + v.mask_files.n > 10);
	for (i = 0; i < v.mask_dirs.n; i++)
		all = hv_refused_as_credential(&v, v.mask_dirs.v[i]) && all;
	for (i = 0; i < v.mask_files.n; i++)
		all = hv_refused_as_credential(&v, v.mask_files.v[i]) && all;
	chk_true("every place a mask hides is refused, and a folder inside it", all);
	hv_path(cfg, sizeof cfg, root, "home/.config");
	chk_true("the folder that holds a credential place is allowed (the place is masked inside it)",
	         wpe_contain_test_name_why_not(&v, cfg, WPE_CONTAIN_NAME_LISTED_RO) == NULL);
	hv_path(cfg, sizeof cfg, root, "home/.config/other");
	chk_true("and so is a folder beside it", wpe_contain_test_name_why_not(&v, cfg, WPE_CONTAIN_NAME_LISTED_RO) == NULL);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/** hv_list_has - Does the NULL ended @list hold @name? */
static int hv_list_has(const char *const *list, const char *name)
{
	int i;

	for (i = 0; list[i]; i++)
		if (strcmp(list[i], name) == 0)
			return 1;
	return 0;
}

/* @scenario SC-ai-contain-hv-deny-list */
static void test_the_one_list_of_credential_places_holds_the_logins_and_the_histories(void)
{
	static const char *const home[] = {
		".azure", ".vault-token", ".terraform.d", ".bash_history", ".zsh_history", ".python_history",
		".local/share/fish/fish_history", ".psql_history", ".mysql_history", ".node_repl_history",
		"snap/firefox", ".pgpass", ".my.cnf", ".Xauthority", ".gem/credentials", ".m2/settings.xml",
		".gradle/gradle.properties", ".xwperc", ".netrc", ".thunderbird", "Mail", "Maildir",
		".ivy2/.credentials", ".sbt/.credentials", ".sbt/1.0/credentials.sbt", NULL
	};
	static const char *const cfg[] = { "glab-cli", "gcloud", "BraveSoftware", "vivaldi", "rclone", "op", "keepassxc",
	                                   "git/credentials", "coursier/credentials.properties", NULL };
	int i, all = 1;

	for (i = 0; home[i]; i++)
		if (!hv_list_has(wpe_contain_test_mask_home(), home[i])) {
			printf("FAIL: ~/%s is not a credential place\n", home[i]);
			all = 0;
		}
	for (i = 0; cfg[i]; i++)
		if (!hv_list_has(wpe_contain_test_mask_config(), cfg[i])) {
			printf("FAIL: ~/.config/%s is not a credential place\n", cfg[i]);
			all = 0;
		}
	chk_true("the masks hide every login and history place the docs name", all);
}

/** hv_home_listed - AIHostRead holds @list with the workspace at @ws: what refuses it, or NULL. */
static const char *hv_why_home_listed(const char *root, const char *ws, const char *list)
{
	static char why[256];
	WpeContainView v;
	char w[PATH_MAX];
	const char *got;

	hv_view(&v, root);
	wpe_contain_list_free(&v.roots);
	hv_path(w, sizeof w, root, ws);
	mkdir(w, 0755);
	wpe_contain_list_add(&v.roots, w);
	wpe_contain_test_name_ask(&v, list, WPE_CONTAIN_NAME_LISTED_RO, "AIHostRead");
	got = v.refused_why;
	snprintf(why, sizeof why, "%s", got ? got : "");
	chk_true("the home is not mounted when it was refused", got == NULL || v.ro.n == 0);
	wpe_contain_view_free(&v);
	return got ? why : NULL;
}

/** hv_home_is_shown - Is the home among the read-only places once @list is asked with the workspace at @ws? */
static int hv_home_is_shown(const char *root, const char *ws, const char *list)
{
	WpeContainView v;
	char w[PATH_MAX];
	size_t i;
	int shown = 0;

	hv_view(&v, root);
	wpe_contain_list_free(&v.roots);
	hv_path(w, sizeof w, root, ws);
	mkdir(w, 0755);
	wpe_contain_list_add(&v.roots, w);
	wpe_contain_test_name_ask(&v, list, WPE_CONTAIN_NAME_LISTED_RO, "AIHostRead");
	for (i = 0; i < v.ro.n; i++)
		if (strcmp(v.ro.v[i], v.home) == 0)
			shown = 1;
	wpe_contain_view_free(&v);
	return shown;
}

/* @scenario SC-ai-contain-hv-home-listed */
static void test_the_home_listed_is_shown_whatever_the_workspace_and_the_folders_above_are_refused(void)
{
	char root[PATH_MAX], home[PATH_MAX];
	const char *why;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(home, sizeof home, root, "home");
	chk_true("the home listed with the workspace inside it has no refusal",
	         hv_why_home_listed(root, "home/proj", home) == NULL);
	chk_true("and is shown", hv_home_is_shown(root, "home/proj", home));
	chk_true("the home listed with the workspace beside it has no refusal",
	         hv_why_home_listed(root, "ws", home) == NULL);
	chk_true("and is shown", hv_home_is_shown(root, "ws", home));
	why = hv_why_home_listed(root, "ws", "/");
	chk_true("the whole file system is refused", why && strstr(why, "whole file system"));
	why = hv_why_home_listed(root, "ws", root);
	chk_true("the folder that holds the home and other homes is refused", why && strstr(why, "holds your home"));
	chk_true("and is not shown", !hv_home_is_shown(root, "ws", root));
	hv_restore(root);
}

/** hv_wide - Is @rel (a path under @root, or an absolute one) too wide a workspace for the home at @root/home? */
static int hv_wide(const char *root, const char *rel)
{
	char home[PATH_MAX], w[PATH_MAX];

	hv_path(home, sizeof home, root, "home");
	if (rel[0] == '/')
		return wpe_contain_test_root_why_wide(home, rel);
	hv_path(w, sizeof w, root, rel);
	return wpe_contain_test_root_why_wide(home, w);
}

/* @scenario SC-ai-contain-wide-root */
static void test_a_workspace_that_is_the_whole_file_system_or_holds_the_home_is_too_wide(void)
{
	char root[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_link(root, "/", "tosystem");
	hv_link(root, root, "touphome");
	chk_true("the whole file system is too wide", hv_wide(root, "/"));
	chk_true("however it is spelled: //", hv_wide(root, "//"));
	chk_true("however it is spelled: /./", hv_wide(root, "/./"));
	chk_true("the folder that holds the home is too wide", hv_wide(root, "."));
	chk_true("a link to the whole file system is too wide", hv_wide(root, "tosystem"));
	chk_true("a link to the folder that holds the home is too wide", hv_wide(root, "touphome"));
	chk_true("a project folder is not", !hv_wide(root, "ws"));
	chk_true("the home itself is not (its credential places are masked)", !hv_wide(root, "home"));
	chk_true("a link to the home is not", !hv_wide(root, "homelink"));
	chk_true("a folder inside the home is not", !hv_wide(root, "home/.local"));
	chk_true("with no home known, a folder is not too wide", !wpe_contain_test_root_why_wide("", root));
	chk_true("with no home known, the whole file system still is", wpe_contain_test_root_why_wide("", "/"));
	rm_tree(root);
}

/* @scenario SC-ai-contain-hv-lay-once */
static void test_a_link_is_laid_once_however_often_it_is_asked(void)
{
	WpeContainView v;
	char root[PATH_MAX], s[PATH_MAX], t[PATH_MAX], other[PATH_MAX], under[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_view(&v, root);
	hv_path(s, sizeof s, root, "x/a");
	hv_path(t, sizeof t, root, "real");
	hv_path(other, sizeof other, root, "real2");
	hv_path(under, sizeof under, root, "x/a/b");
	chk("a link is laid", wpe_contain_test_lay_link(&v, s, t), 0);
	chk("the same link again is accepted", wpe_contain_test_lay_link(&v, s, t), 0);
	chk_true("and the lists stay in step, one entry each", v.links.n == 1 && v.link_targets.n == 1);
	chk("another target at the same spot is refused", wpe_contain_test_lay_link(&v, s, other), 1);
	chk("a spot under a laid link is refused", wpe_contain_test_lay_link(&v, under, t), 1);
	chk_true("nothing was added by the refusals", v.links.n == 1 && v.link_targets.n == 1);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-view-refusal */
static void test_a_view_the_check_refuses_is_a_refusal_with_words_and_memory_is_the_only_failure(void)
{
	WpeContainView v;
	char root[PATH_MAX], home[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(home, sizeof home, root, "home");
	hv_view(&v, root);
	v.host_files = 0;
	wpe_contain_list_add(&v.ro, home);                    /* the home is a bound place and nothing masks its credential places */
	chk("the verify of a view the check refuses is not a failure", wpe_contain_test_view_verified(&v, &wpe_contain_tool), 0);
	chk_true("the view carries the refusal", v.refused_why != NULL);
	chk_true("under the key of the sandbox view", v.refused_key && strcmp(v.refused_key, "the sandbox view") == 0);
	chk_true("in words that name the credentials", v.refused_why && strstr(v.refused_why, "credentials") != NULL);
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	v.host_files = 0;
	wpe_contain_list_add(&v.ro, home);
	wpe_contain_test_masks_make(&v, &wpe_contain_tool);
	chk("the same view with its masks laid verifies", wpe_contain_test_view_verified(&v, &wpe_contain_tool), 0);
	chk_true("and carries no refusal", v.refused_why == NULL);
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	wpe_contain_list_add(&v.ro, home);
	chk_true("the hosted command's view with the home shown and no masks is refused too",
	         wpe_contain_test_view_verify(&v) == 1);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-view-refusal */
static void test_a_place_listed_inside_a_credential_place_beside_a_wider_one_is_refused(void)
{
	WpeContainView v;
	char root[PATH_MAX], home[PATH_MAX], inner[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(home, sizeof home, root, "home");
	hv_path(inner, sizeof inner, root, "home/.ssh/work");
	hv_dirs(root, "home/.ssh/work");
	hv_view(&v, root);
	v.host_files = 0;
	wpe_contain_list_add(&v.ro, home);
	wpe_contain_list_add(&v.rw, inner);                   /* the mask of ~/.ssh is not laid over a bound place */
	wpe_contain_test_masks_make(&v, &wpe_contain_tool);
	chk("the verify is not a failure", wpe_contain_test_view_verified(&v, &wpe_contain_tool), 0);
	chk_true("a folder inside ~/.ssh beside the home shown is refused",
	         v.refused_why && strstr(v.refused_why, "credentials") != NULL);
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	v.host_files = 0;
	wpe_contain_list_add(&v.rw, inner);
	wpe_contain_test_masks_make(&v, &wpe_contain_tool);
	wpe_contain_test_view_verified(&v, &wpe_contain_tool);
	chk_true("the same folder alone shows nothing else of ~/.ssh and is not refused", v.refused_why == NULL);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

static void sc_fill(const char *root);

/** reach_text - The other paths a view holds, as "other>first" (and "!" for a cover by text), in order, ';' ended. */
static void reach_text(const WpeContainView *v, char *out, size_t n)
{
	size_t i, used = 0;

	out[0] = '\0';
	for (i = 0; i < v->others_n && used < n; i++)
		used += (size_t)snprintf(out + used, n - used, "%s>%s%s;", v->others[i].other, v->others[i].first,
		                         v->others[i].by_text ? "!" : "");
}

/** reach_of - The other paths of @place, whose mount is @id, from the table text @table. */
static void reach_of(const char *table, const char *place, int id, char *out, size_t n)
{
	WpeContainView v;

	memset(&v, 0, sizeof v);
	if (wpe_contain_test_reach_table(table, place, id, &v) != 0)
		snprintf(out, n, "FAILED(%s)", v.reach_failed);
	else
		reach_text(&v, out, n);
	wpe_contain_view_free(&v);
}

#define MOUNT_LONG_FIELD 2048

/* @scenario SC-ai-contain-second-mount-table */
static void test_the_other_paths_of_a_folder_are_read_from_the_mount_table(void)
{
	static char big[8192], lower[MOUNT_LONG_FIELD + 1], got[2048];
	static const char *const head =
		"10 1 8:1 / / rw,relatime shared:1 - ext4 /dev/a rw\n"
		"20 10 8:1 /home /mnt/h1 rw - ext4 /dev/a rw\n"
		"21 10 8:1 /home/u/.ssh /mnt/part rw - ext4 /dev/a rw\n"
		"22 10 8:1 /home/u/.netrc /mnt/f/netrc rw - ext4 /dev/a rw\n"
		"23 10 8:1 / /sysroot rw - ext4 /dev/a rw\n"
		"24 10 8:1 / /run/host rw - ext4 /dev/a rw\n"
		"25 10 8:1 /home/u/with\\040sp\\134x\\012y /mnt/e\\040f rw - ext4 /dev/a rw\n"
		"26 10 8:1 /home /mnt/o2 rw,relatime shared:1 master:2 - ext4 /dev/a rw\n";
	static const char *const tail =
		"28 10 8:1 /home/u/.netrc//deleted /mnt/d rw - ext4 /dev/a rw\n"
		"29 10 8:1 /var/x//deleted /mnt/d2 rw - ext4 /dev/a rw\n"
		"30 10 8:2 /home /mnt/h2 rw - ext4 /dev/b rw\n"
		"31 10 8:1 /home/other /mnt/h3 rw - ext4 /dev/a rw\n";

	memset(lower, 'A', MOUNT_LONG_FIELD);
	snprintf(big, sizeof big, "%s27 10 0:99 / /var/lib/docker/merged rw - overlay overlay rw,lowerdir=%s\n%s", head, lower, tail);
	reach_of(big, "/home/u", 10, got, sizeof got);
	chk_true("a bind above the home gives the home under it, a part gives its mount point, one file too",
	         strstr(got, "/mnt/h1/u>/home/u;") && strstr(got, "/mnt/part>/home/u/.ssh;") &&
	         strstr(got, "/mnt/f/netrc>/home/u/.netrc;"));
	chk_true("the whole file system at /sysroot and a toolbox's rbind at /run/host give the home under them",
	         strstr(got, "/sysroot/home/u>/home/u;") && strstr(got, "/run/host/home/u>/home/u;"));
	chk_true("escapes are decoded in the root and in the mount point, optional fields skipped",
	         strstr(got, "/mnt/e f>/home/u/with sp\\x\ny;") && strstr(got, "/mnt/o2/u>/home/u;"));
	chk_true("a root removed since, at or inside the home, is covered by its text",
	         strstr(got, "/mnt/d>/home/u!;") != NULL);
	chk_true("a removed root outside the home, another file system with the same root text, a sibling folder: none",
	         !strstr(got, "/mnt/d2") && !strstr(got, "/mnt/h2") && !strstr(got, "/mnt/h3") && !strstr(got, "docker"));
	reach_of("1 0 0:30 /@home /home rw - btrfs /dev/c rw\n2 0 0:30 / /mnt/btrfs rw - btrfs /dev/c rw\n"
	         "3 0 0:30 /@var /mnt/var rw - btrfs /dev/c rw\n", "/home/u", 1, got, sizeof got);
	chk_true("a btrfs top level beside @home gives the home under @home",
	         strcmp(got, "/mnt/btrfs/@home/u>/home/u;") == 0);
	reach_of("1 0 8:1 / / rw - ext4 /dev/a rw\n2 1 8:1 / /var/home rw - ext4 /dev/a rw\n", "/home/u", 1, got, sizeof got);
	chk_true("a second mount of the whole disk (the layout of Silverblue's /var/home) gives the home under it",
	         strcmp(got, "/var/home/home/u>/home/u;") == 0);
}

/** parts_of - The other paths of every mount inside @home, from the table text @table, after the home's
    own scan when @home_id (the mount that serves the home) is not -1. */
static void parts_of(const char *table, const char *home, int home_id, char *out, size_t n)
{
	WpeContainView v;

	memset(&v, 0, sizeof v);
	if (wpe_contain_test_reach_parts(table, home, home_id, &v) != 0)
		snprintf(out, n, "FAILED(%s)", v.reach_failed);
	else
		reach_text(&v, out, n);
	wpe_contain_view_free(&v);
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_a_mount_inside_the_home_gives_its_other_paths(void)
{
	static const char *const table =
		"10 1 8:1 / / rw - ext4 /dev/a rw\n"
		"11 10 0:50 / /persist rw - tmpfs tmpfs rw\n"
		"12 10 0:50 /home/u/Documents /home/u/Documents rw - tmpfs tmpfs rw\n"
		"13 10 8:1 /usr /home/u/chroot/usr rw - ext4 /dev/a rw\n"
		"14 10 0:5 / /proc rw - proc proc rw\n"
		"15 10 0:5 / /home/u/chroot/proc rw - proc proc rw\n"
		"16 10 0:6 / /dev rw - devtmpfs udev rw\n"
		"17 10 0:6 / /home/u/chroot/dev rw - devtmpfs udev rw\n"
		"18 10 8:2 / /home/u/data rw - ext4 /dev/b rw\n"
		"19 10 8:2 / /media/u/DATA rw - ext4 /dev/b rw\n"
		"20 10 8:1 /home/u /home/u rw - ext4 /dev/a rw\n"
		"21 10 8:2 / /procfoo rw - ext4 /dev/b rw\n"
		"22 10 8:2 / /devices rw - ext4 /dev/b rw\n"
		"23 10 8:2 / /usrdata rw - ext4 /dev/b rw\n";
	char got[2048];

	parts_of(table, "/home/u", -1, got, sizeof got);
	chk_true("a folder bound from another file system gives the mount of that file system",
	         strstr(got, "/persist/home/u/Documents>/home/u/Documents;") != NULL);
	chk_true("a data disk mounted in the home gives its mount outside it, whoever owns it",
	         strstr(got, "/media/u/DATA>/home/u/data;") != NULL);
	chk_true("a chroot's /usr, /proc and /dev binds leave the system's own folders where they are",
	         !strstr(got, ">/home/u/chroot") && !strstr(got, "/usr>") && !strstr(got, "/proc>") && !strstr(got, "/dev>"));
	chk_true("nothing else is taken: the home's own mount is the home's scan", !strstr(got, "/home/u>"));
	chk_true("a folder whose name only begins like a system folder is no system folder (/procfoo, /devices, /usrdata)",
	         strstr(got, "/procfoo>/home/u/data;") && strstr(got, "/devices>/home/u/data;") &&
	         strstr(got, "/usrdata>/home/u/data;"));
	parts_of(table, "", -1, got, sizeof got);
	chk_true("a view with no home has no parts of it", got[0] == '\0');
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_a_mount_inside_the_home_that_holds_the_system_or_the_home_is_no_other_path(void)
{
	static const char *const table =
		"10 1 8:1 / / rw - ext4 /dev/a rw\n"
		"11 10 8:1 / /home/u/rootfs rw - ext4 /dev/a rw\n"
		"12 10 8:3 / /home rw - ext4 /dev/c rw\n"
		"13 10 8:3 / /home/u/homes rw - ext4 /dev/c rw\n"
		"14 10 8:3 /u/proj /srv/proj rw - ext4 /dev/c rw\n";
	char got[2048];

	parts_of(table, "/home/u", 12, got, sizeof got);
	chk_true("the whole system bound in the home (a chroot of /) does not make / another path of it",
	         !strstr(got, "/>"));
	chk_true("a bind of /home in the home does not make the folder that holds the home another path of it",
	         !strstr(got, "/home>"));
	chk_true("a folder of the home bound elsewhere is still found, by the home's own scan",
	         strstr(got, "/srv/proj>/home/u/proj;") != NULL);
	chk_true("and the copy of the home under such a mount is another path of the home",
	         strstr(got, "/home/u/homes/u>/home/u;") != NULL);
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_the_mounts_of_the_system_seen_again_under_a_chroot_in_the_home_stay_where_they_are(void)
{
	static const char *const table =
		"10 1 8:1 / / rw - ext4 /dev/a rw\n"
		"11 10 8:4 / /boot/efi rw - vfat /dev/d rw\n"
		"12 10 8:2 / /media/u/DATA rw - ext4 /dev/b rw\n"
		"13 10 8:1 / /home/u/rootfs rw - ext4 /dev/a rw\n"
		"14 13 8:4 / /home/u/rootfs/boot/efi rw - vfat /dev/d rw\n"
		"15 13 8:2 / /home/u/rootfs/media/u/DATA rw - ext4 /dev/b rw\n"
		"16 10 8:2 / /home/u/data rw - ext4 /dev/b rw\n"
		"17 10 8:2 /sysopt /opt rw - ext4 /dev/b rw\n";
	char got[2048];

	parts_of(table, "/home/u", -1, got, sizeof got);
	chk_true("a mount of the system copied under an rbind of / in the home does not hide the system's own",
	         !strstr(got, "/boot/efi>"));
	chk_true("a data disk that also serves the system's /opt leaves /opt where it is",
	         !strstr(got, "/opt>"));
	chk_true("a data disk mounted in the home is still hidden at its other mounts, the copy under the chroot too",
	         strstr(got, "/media/u/DATA>/home/u/data;") != NULL &&
	         strstr(got, "/home/u/rootfs/media/u/DATA>/home/u/data;") != NULL);
	chk_true("and the copy is never the first path of the disk", !strstr(got, ">/home/u/rootfs"));
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_a_mount_that_shows_a_folder_at_its_own_path_is_no_second_path(void)
{
	static const char *const table =
		"10 1 0:40 /@ / rw - btrfs /dev/a rw\n"
		"11 10 0:40 /@home /home rw - btrfs /dev/a rw\n"
		"12 11 0:40 /@home/u/Downloads /home/u/Downloads rw - btrfs /dev/a rw\n"
		"13 11 0:40 /@home/u/Downloads /mnt/dl rw - btrfs /dev/a rw\n";
	char got[2048];

	reach_of(table, "/home/u", 11, got, sizeof got);
	chk_true("a subvolume of the home mounted at its own place in the home is the same folder at the same path, not a second path",
	         !strstr(got, "/home/u/Downloads>/home/u/Downloads;"));
	chk_true("and the same subvolume mounted elsewhere is still a second path", strstr(got, "/mnt/dl>/home/u/Downloads;") != NULL);
	parts_of(table, "/home/u", 11, got, sizeof got);
	chk_true("nor does the part's own scan make it one", !strstr(got, "/home/u/Downloads>/home/u/Downloads;"));
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_a_folder_of_the_home_bound_again_in_the_home_keeps_one_first_path(void)
{
	static const char *const table =
		"10 1 8:1 / / rw - ext4 /dev/a rw\n"
		"11 10 8:1 /home/u/a /home/u/b rw - ext4 /dev/a rw\n";
	char got[2048];

	parts_of(table, "/home/u", 10, got, sizeof got);
	chk_true("~/a bound at ~/b on the home's own file system keeps the first path the home's scan names: ~/b is another path of ~/a, never both ways",
	         strcmp(got, "/home/u/b>/home/u/a;") == 0);
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_a_mount_table_that_cannot_be_understood_refuses_the_view(void)
{
	static char opts[MOUNT_LONG_FIELD + 80], got[256];
	WpeContainView v;
	char root[PATH_MAX];

	reach_of("1 0 8:1 /\n", "/home/u", 1, got, sizeof got);
	chk_true("a line with four fields fails the table", strncmp(got, "FAILED", 6) == 0);
	reach_of("1 0 8:1 / / rw shared:1\n", "/home/u", 1, got, sizeof got);
	chk_true("a line with no separator fails the table", strncmp(got, "FAILED", 6) == 0);
	memset(&v, 0, sizeof v);
	chk("a stream that cannot be read fails the table", wpe_contain_test_reach_unreadable(&v), -1);
	chk_true("and says why", v.reach_failed[0] != '\0');
	wpe_contain_view_free(&v);
	memset(opts, 'o', MOUNT_LONG_FIELD);
	snprintf(opts + MOUNT_LONG_FIELD, sizeof opts - MOUNT_LONG_FIELD, " - ext4 /dev/a rw\n");
	{
		static char line[MOUNT_LONG_FIELD * 2];

		snprintf(line, sizeof line, "1 0 8:1 / / %s", opts);
		reach_of(line, "/home/u", 1, got, sizeof got);
		chk_true("a 2 KB options field alone is no failure", strncmp(got, "FAILED", 6) != 0);
	}
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_view(&v, root);
	v.host_files = 0;
	wpe_contain_test_mounts_text("1 0 8:1 /\n");
	wpe_contain_test_hidden_make(&v);
	wpe_contain_test_mounts_text(NULL);
	chk_true("a view made on a table that cannot be read is refused", v.refused_why != NULL);
	chk_true("by the sandbox view", v.refused_key && strcmp(v.refused_key, "the sandbox view") == 0);
	chk_true("in words that say where the file systems are mounted",
	         strstr(v.refused_say, "where this system's file systems are mounted") != NULL);
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	v.host_files = 0;
	wpe_contain_test_mounts_file("/nonexistent-xwpe-row/table-of-mounts");
	wpe_contain_test_hidden_make(&v);
	wpe_contain_test_mounts_file(NULL);
	chk_true("a system whose table is not there (no /proc) refuses the view, never a view with no other paths",
	         v.refused_why != NULL && strstr(v.refused_say, "where this system's file systems are mounted") != NULL);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_a_replaced_file_bound_again_hides_its_folder_or_refuses_the_start(void)
{
	WpeContainView v;
	char root[PATH_MAX], t[PATH_MAX], deep[PATH_MAX], beside[PATH_MAX], sub[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_path(t, sizeof t, root, "T");
	hv_path(sub, sizeof sub, root, "T/x");
	hv_path(deep, sizeof deep, root, "T/x/netrc");
	hv_path(beside, sizeof beside, root, "T/netrc");
	mk_file(deep, "OLD-NETRC");
	mk_file(beside, "OLD-NETRC");
	memset(&v, 0, sizeof v);
	wpe_contain_list_add(&v.ro, t);
	wpe_contain_test_reach_add(&v, "/home/u", deep, "/home/u/.netrc", 1);
	chk("a replaced file bound in a folder the view shows", wpe_contain_test_cover_reach(&v), 0);
	chk_true("is hidden with the folder that holds it", list_has(&v.mask_dirs, sub) && v.refused_why == NULL);
	wpe_contain_view_free(&v);
	memset(&v, 0, sizeof v);
	wpe_contain_list_add(&v.ro, t);
	wpe_contain_test_reach_add(&v, "/home/u", beside, "/home/u/.netrc", 1);
	wpe_contain_test_cover_reach(&v);
	chk_true("one whose folder is a place the view shows refuses the start, never hides that place",
	         v.mask_dirs.n == 0 && v.refused_why != NULL && strstr(v.refused_say, beside) &&
	         strstr(v.refused_say, "Remove that mount"));
	wpe_contain_view_free(&v);
	memset(&v, 0, sizeof v);
	wpe_contain_list_add(&v.ro, "/etc");
	wpe_contain_test_reach_add(&v, "/home/u", "/etc", "/home/u/.ssh", 1);
	wpe_contain_test_cover_reach(&v);
	chk_true("one at the top of the file system refuses the start", v.mask_dirs.n == 0 && v.refused_why != NULL);
	wpe_contain_view_free(&v);
	memset(&v, 0, sizeof v);
	wpe_contain_list_add(&v.ro, t);
	snprintf(v.chdir, sizeof v.chdir, "%s", t);
	wpe_contain_test_reach_add(&v, "/home/u", sub, "/home/u", 0);
	chk("a view whose second path was left uncovered is made", wpe_contain_test_view_verified(&v, &wpe_contain_tool), 0);
	chk_true("and refused in the words of that check, not those of a credential place",
	         v.refused_why && strcmp(v.refused_why, "would show a second path to a place the command may not see") == 0);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-second-mount-table */
static void test_the_mount_table_is_read_once_for_a_view(void)
{
	WpeContainView v;
	char root[PATH_MAX], folder[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	sc_fill(root);
	hv_view(&v, root);
	v.host_files = 0;
	hv_path(folder, sizeof folder, root, "tools/path");
	wpe_contain_test_mount_reads_reset();
	chk("the other paths are made", wpe_contain_test_hidden_make(&v), 0);
	chk("the folder of thousands of links is shown", wpe_contain_test_path_folder_add(&v, folder), 0);
	chk("the table was read once for the view, whatever the places asked", (long)wpe_contain_test_mount_reads(), 1);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-second-mount-gate */
static void test_a_place_at_in_or_over_another_path_is_refused_with_the_first_path_named(void)
{
	WpeContainView v;
	char root[PATH_MAX], other[PATH_MAX], part[PATH_MAX], inside[PATH_MAX], first[PATH_MAX], home[PATH_MAX];
	const char *why;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_view(&v, root);
	hv_path(home, sizeof home, root, "home");
	hv_path(other, sizeof other, root, "data/second");
	hv_path(part, sizeof part, root, "data/keys");
	hv_path(inside, sizeof inside, root, "data/second/Documents");
	wpe_contain_test_reach_add(&v, home, other, home, 0);
	chk_true("the other path of the home is refused", (why = wpe_contain_test_name_why_not(&v, other, WPE_CONTAIN_NAME_LISTED_RO)) != NULL);
	why = wpe_contain_test_hidden_why(&v, inside, first, sizeof first);
	chk_true("a folder inside it is refused as another mount", why && strstr(why, "another mount") && !strstr(why, "holds"));
	snprintf(part, sizeof part, "%s/Documents", home);
	chk_true("and names the first path it is known by", strcmp(first, part) == 0);
	why = wpe_contain_test_hidden_why(&v, root, first, sizeof first);
	chk_true("a folder that holds it is refused too, naming the held path", why && strstr(why, "holds") && strcmp(first, other) == 0);
	chk_true("a folder beside it is left alone", wpe_contain_test_hidden_why(&v, "/usr/bin", first, sizeof first) == NULL);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

#define HOST_MOUNT_TABLE "/proc/self/mountinfo"   /* where the sandbox view reads the other paths of a place */

/**
 * the_host_mount_table_is_there - Can a sandbox view be made on this system at all?
 *
 * The view reads where the system's file systems are mounted and refuses when it cannot (the row on a
 * table that is not there pins that).  The table is Linux's, as is the sandbox, so a row that needs a
 * view that is not refused says by name that a system without the table cannot show it.
 */
/** pin_rows_here - Can a place be pinned on this system?  Pinning is made through O_PATH and only Linux has
 * it (we_pin.h: WPE_PIN_AVAILABLE is 0 elsewhere and nothing is pinned), so the rows of the pin say by name
 * that they cannot be watched on the BSDs, where they failed with ENOSYS for 78 and not for ELOOP. */
static int pin_rows_here(const char *row)
{
	return test_observation(WPE_PIN_AVAILABLE, row, "places are pinned through O_PATH, which only Linux has");
}

static int the_host_mount_table_is_there(const char *row)
{
	return test_observation(access(HOST_MOUNT_TABLE, R_OK) == 0, row,
	                        "this system has no " HOST_MOUNT_TABLE ", so every sandbox view is refused");
}

/* @scenario SC-ai-contain-credential-listed */
static void test_a_credential_place_listed_by_the_user_is_shown_and_remembered_for_the_pane(void)
{
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	char root[PATH_MAX], ssh[PATH_MAX], bin[PATH_MAX], ws[PATH_MAX], note[512];

	if (!the_host_mount_table_is_there("a credential place the user listed"))
		return;
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(ssh, sizeof ssh, root, "home/.ssh");
	hv_path(bin, sizeof bin, root, "home/.local/bin");
	hv_path(ws, sizeof ws, root, "ws");
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	spec.cwd = ws;
	setenv(WPE_CONTAIN_ENV_READ, ssh, 1);
	chk("the assistant's view is made with a credential place listed",
	    wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	chk_true("the place the user named is not refused", v.refused_why == NULL);
	chk_true("it is shown, read-only", list_has(&v.ro, ssh));
	chk_true("and remembered for the pane", v.credential_listed.n == 1 && strcmp(v.credential_listed.v[0], ssh) == 0);
	wpe_contain_view_free(&v);
	wpe_contain_notice_reset();
	chk_true("the hosted command's session has no such note",
	         wpe_contain_credential_note_once(WPE_CONTAIN_IN_USE_COMMAND, note, sizeof note) == 0);
	chk_true("the pane says once that the listed place is shown",
	         wpe_contain_credential_note_once(WPE_CONTAIN_IN_USE_NONE, note, sizeof note) == 1 &&
	         strstr(note, "shown to the command because you listed it") && strstr(note, ssh));
	chk_true("and not at the next start of the same session",
	         wpe_contain_credential_note_once(WPE_CONTAIN_IN_USE_NONE, note, sizeof note) == 0);
	wpe_contain_notice_reset();
	setenv(WPE_CONTAIN_ENV_READ, bin, 1);
	wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL);
	chk_true("a place that keeps no credentials is not remembered", v.credential_listed.n == 0);
	wpe_contain_view_free(&v);
	unsetenv(WPE_CONTAIN_ENV_READ);
	hv_view(&v, root);
	chk_true("the hosted engine's list keeps refusing the same place",
	         wpe_contain_test_name_why_not(&v, ssh, WPE_CONTAIN_NAME_LISTED_RO) != NULL);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-wide-root-chat */
static void test_a_start_refused_before_its_plan_carries_no_older_refusal_words(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], words[512], out[OUT_MAX];
	Run first, second;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "sleep 2", ws);
	rc = wpe_contain_start(&wpe_contain_tool_git, &spec, &first.c, on_ended, &first);
	chk("the first git work starts", rc, 0);
	memset(&second, 0, sizeof second);
	spec_sh(&spec, argv, "true", "/");
	rc = wpe_contain_start(&wpe_contain_cli_text, &spec, &second.c, on_ended, &second);
	chk("an engine whose workspace is / is refused", rc, -1);
	chk_true("with words of its plan", wpe_contain_start_refusal(words, sizeof words) == 1);
	spec_sh(&spec, argv, "true", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &second.c, on_ended, &second);
	chk("a command refused as busy", rc, -1);
	chk_true("carries no words of the start before it", wpe_contain_start_refusal(words, sizeof words) == 0);
	wait_for_end(&first, "the first test child's end");
	read_all(&first, out, sizeof out);
}

/** hv_view_refused_as_unsafe - Is the host view @v refused by the owner's own check, as "the sandbox view"? */
static int hv_view_refused_as_unsafe(WpeContainView *v)
{
	return wpe_contain_test_view_verify(v) == 1 && v->refused_key && strcmp(v->refused_key, "the sandbox view") == 0 &&
	       v->refused_why && strstr(v->refused_why, "overlaps a place");
}

/** hv_lay_by_hand - Put a link in the lists of @v without the layer's own gates, as a bug would. */
static void hv_lay_by_hand(WpeContainView *v, const char *root, const char *spot, const char *target)
{
	char s[PATH_MAX], t[PATH_MAX];

	hv_path(s, sizeof s, root, spot);
	hv_path(t, sizeof t, root, target);
	wpe_contain_list_add(&v->links, s);
	wpe_contain_list_add(&v->link_targets, t);
}

/* @scenario SC-ai-contain-hv-check-names */
static void test_the_owners_check_refuses_a_view_with_a_name_where_it_must_not_be(void)
{
	WpeContainView v;
	char root[PATH_MAX], place[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_view(&v, root);
	hv_lay_by_hand(&v, root, "x/a", "real");
	chk("a link in a hidden spot passes the check", wpe_contain_test_check_names(&v), 0);
	chk_true("and the view is not refused", wpe_contain_test_view_verify(&v) == 0);
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	hv_path(place, sizeof place, root, "data");
	wpe_contain_list_add(&v.ro, place);
	hv_lay_by_hand(&v, root, "data/lnk", "real");
	chk("a link laid at a spot a place shows is refused", wpe_contain_test_check_names(&v), -1);
	chk_true("and the start is refused with the sandbox view", hv_view_refused_as_unsafe(&v));
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	hv_lay_by_hand(&v, root, "x/a", "real");
	hv_lay_by_hand(&v, root, "x/a/b", "real2");
	chk("a link under a link is refused", wpe_contain_test_check_names(&v), -1);
	chk_true("and the start is refused with the sandbox view", hv_view_refused_as_unsafe(&v));
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	hv_lay_by_hand(&v, root, "home/.ssh/lnk", "real");
	chk("a link inside a credential place is refused", wpe_contain_test_check_names(&v), -1);
	chk_true("and the start is refused with the sandbox view", hv_view_refused_as_unsafe(&v));
	wpe_contain_view_free(&v);
	hv_view(&v, root);
	hv_lay_by_hand(&v, root, "x/a", "home/.config/gh");
	chk("a link that leads into a credential place is refused", wpe_contain_test_check_names(&v), -1);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-hv-name-unlisted */
static void test_a_word_of_the_command_line_in_the_home_is_not_shown_unless_listed(void)
{
	WpeContainView v;
	char root[PATH_MAX], inside[PATH_MAX], outside[PATH_MAX];
	const char *why;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_view(&v, root);
	hv_path(inside, sizeof inside, root, "home/.config/other");
	hv_path(outside, sizeof outside, root, "data");
	why = wpe_contain_test_name_why_not(&v, inside, WPE_CONTAIN_NAME_WORD);
	chk_true("a word of the command line in the home is refused: it is not listed",
	         why && strstr(why, "is in your home and is not listed"));
	chk_true("the same folder, listed, is allowed",
	         wpe_contain_test_name_why_not(&v, inside, WPE_CONTAIN_NAME_LISTED_RO) == NULL);
	chk_true("a word outside the home is allowed",
	         wpe_contain_test_name_why_not(&v, outside, WPE_CONTAIN_NAME_WORD) == NULL);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/** hv_vector_ok - The one-owner rules over a wrapper vector: a bind has one name, no destination twice, the
 * names after every bind and every tmpfs, and none at or under a bind.  Return: 1 when they hold. */
static int hv_vector_ok(const char *what, char **a)
{
	const char *dest[512], *binds[512], *names[512];
	int nd = 0, nb = 0, nn = 0, last = -1, i, k, ok = 1, first_name = -1;

	for (i = 0; a[i] && strcmp(a[i], "--") != 0; i++) {
		const char *o = a[i];

		if (strcmp(o, "--bind") == 0 || strcmp(o, "--ro-bind") == 0) {
			if (strcmp(a[i + 1], a[i + 2]) != 0 && strcmp(a[i + 1], "/dev/null") != 0) {
				printf("FAIL: %s: a bind with two names: %s %s\n", what, a[i + 1], a[i + 2]);
				ok = 0;
			}
			dest[nd++] = a[i + 2];
			if (strcmp(a[i + 2], "/") != 0)
				binds[nb++] = a[i + 2];
			last = i;
			i += 2;
		} else if (strcmp(o, "--symlink") == 0) {
			dest[nd++] = a[i + 2];
			names[nn++] = a[i + 2];
			if (first_name < 0)
				first_name = i;
			i += 2;
		} else if (strcmp(o, "--dir") == 0) {
			dest[nd++] = a[i + 1];
			names[nn++] = a[i + 1];
			if (first_name < 0)
				first_name = i;
			i += 1;
		} else if (strcmp(o, "--tmpfs") == 0) {
			last = i;
			i += 1;
		}
	}
	for (i = 0; i < nd; i++)
		for (k = i + 1; k < nd; k++)
			if (strcmp(dest[i], dest[k]) == 0 && strcmp(dest[i], "/dev/null") != 0) {
				printf("FAIL: %s: destination twice: %s\n", what, dest[i]);
				ok = 0;
			}
	if (first_name >= 0 && first_name < last) {
		printf("FAIL: %s: a name is laid before the last bind or tmpfs\n", what);
		ok = 0;
	}
	for (i = 0; i < nn; i++)
		for (k = 0; k < nb; k++) {
			size_t n = strlen(binds[k]);

			if (strncmp(names[i], binds[k], n) == 0 && (names[i][n] == '\0' || names[i][n] == '/')) {
				printf("FAIL: %s: the name %s lies at or under the bind %s\n", what, names[i], binds[k]);
				ok = 0;
			}
		}
	return ok;
}

/** hv_case_vector - The vector the real view maker makes for one row of the table; NULL on failure. */
static char **hv_case_vector(const char *root, const char *cwd_rel, const char *path_rel, const char *line,
                             WpeContainView *v)
{
	WpeChildSpec spec;
	WpeContainSystem sys;
	WpeContainNamesIn in;
	char cwd[PATH_MAX], path[PATH_MAX * 2], *argv[] = { "/bin/sh", "-c", NULL, NULL };
	char *prog[] = { "/bin/true", NULL };

	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	hv_path(cwd, sizeof cwd, root, cwd_rel);
	argv[2] = (char *)line;
	spec.cwd = cwd;
	spec.argv = argv;
	snprintf(path, sizeof path, "%s", path_rel);
	in.prog = "/bin/sh";
	in.path = path;
	if (wpe_contain_test_view_make(v, &wpe_contain_host_command, &sys, &spec, &in) != 0)
		return NULL;
	return wpe_contain_ns_argv(v, prog);
}

/* @scenario SC-ai-contain-hv-vector */
static void test_the_vector_of_every_kind_of_name_has_the_one_owner_shape(void)
{
	WpeContainView v;
	char root[PATH_MAX], list[PATH_MAX * 2], path[PATH_MAX * 2], line[PATH_MAX * 2], p[PATH_MAX], q[PATH_MAX];
	char **a;
	int row;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	for (row = 0; row < 6; row++) {
		list[0] = '\0';
		snprintf(path, sizeof path, "/usr/bin");
		snprintf(line, sizeof line, "true");
		hv_path(p, sizeof p, root, row == 4 ? "wslink" : "ws");
		if (row == 0) {
			hv_path(list, sizeof list, root, "cfglink");
		} else if (row == 1) {
			hv_path(q, sizeof q, root, "homelink");
			snprintf(line, sizeof line, "ls %s", q);
		} else if (row == 2) {
			hv_path(list, sizeof list, root, "home/datalink");
		} else if (row == 3) {
			hv_path(q, sizeof q, root, "home/mybin");
			snprintf(path, sizeof path, "%s:/usr/bin", q);
		} else if (row == 5) {
			hv_path(q, sizeof q, root, "l");
			hv_path(p, sizeof p, root, "ws");
			snprintf(path, sizeof path, "%s:%s/sub", q, q);
		}
		wpe_contain_host_read_set(list[0] ? list : NULL);
		a = hv_case_vector(root, row == 4 ? "wslink" : "ws", path, line, &v);
		chk_true("a vector is made", a != NULL);
		if (a) {
			snprintf(q, sizeof q, "row %d", row);
			chk_true("the vector keeps the one owner shape", hv_vector_ok(q, a));
			wpe_contain_env_free(a);
		}
		wpe_contain_view_free(&v);
	}
	hv_restore(root);
}

#define SC_DIRS_ALLOWED   50       /* folders the links of the big PATH folder lead into, the gate allows them */
#define SC_LINKS_PER_DIR  60       /* links into each of them */
#define SC_LINKS_REFUSED  20       /* links into the home itself, which the gate refuses */

#define SC_PATH_FOLDER "opt/tools/bin"   /* a tool's own bin: its links may lead into opt/tools */

/** sc_fill - Make the PATH folder @root/opt/tools/bin: SC_LINKS_PER_DIR links into each of SC_DIRS_ALLOWED
 * folders of its own tree and SC_LINKS_REFUSED links into the home, outside the tree. */
static void sc_fill(const char *root)
{
	char rel[PATH_MAX], target[PATH_MAX], name[PATH_MAX];
	int d, k;

	hv_dirs(root, SC_PATH_FOLDER);
	for (d = 0; d < SC_DIRS_ALLOWED; d++) {
		snprintf(rel, sizeof rel, "opt/tools/dirs/d%02d", d);
		hv_dirs(root, rel);
		for (k = 0; k < SC_LINKS_PER_DIR; k++) {
			snprintf(rel, sizeof rel, "opt/tools/dirs/d%02d/f%02d", d, k);
			hv_path(target, sizeof target, root, rel);
			mk_file(target, "x");
			snprintf(name, sizeof name, SC_PATH_FOLDER "/l%02d-%02d", d, k);
			hv_link(root, target, name);
		}
	}
	for (k = 0; k < SC_LINKS_REFUSED; k++) {
		snprintf(rel, sizeof rel, "home/h%02d", k);
		hv_path(target, sizeof target, root, rel);
		mk_file(target, "x");
		snprintf(name, sizeof name, SC_PATH_FOLDER "/h%02d", k);
		hv_link(root, target, name);
	}
}

/* @scenario SC-ai-contain-start-cost */
static void test_a_path_folder_of_thousands_of_links_is_judged_once_for_each_folder_it_leads_into(void)
{
	WpeContainView v;
	char root[PATH_MAX], folder[PATH_MAX];
	unsigned lookups, calls;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	sc_fill(root);
	hv_view(&v, root);
	v.host_files = 0;
	hv_path(folder, sizeof folder, root, SC_PATH_FOLDER);
	wpe_contain_test_gate_counts_reset();
	chk("the folder is shown", wpe_contain_test_path_folder_add(&v, folder), 0);
	wpe_contain_test_gate_counts(&lookups, &calls);
	chk("the homes, the XDG bases and the configuration home are read once for the view", (long)lookups, 1);
	chk("each folder of the tree the links lead into is judged once, and the folder that holds them all once more",
	    (long)calls, SC_DIRS_ALLOWED + 1);
	chk_true("and, being most of what that folder holds, it is shown in place of them", v.ro.n < SC_DIRS_ALLOWED);
	chk("every link into the home, outside the tree, is in the not-shown list", (long)v.links_unshown.n,
	    SC_LINKS_REFUSED);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

#define MP_BASE        "opt/brew"      /* a package manager's own tree: bin/ holds a link for each package of Cellar/ */
#define MP_PACKAGES    2000            /* the finding's count: bubblewrap refused the line */
#define MP_FEW         40              /* enough to be a store, few enough to make by hand */
#define MP_OTHERS      160             /* entries of the store no link leads to */
#define MP_TIMES_MAX   3

/** mp_store - Make the tree MP_BASE: @linked packages, each a folder Cellar/pkgNNNN/bin with a program and a link
 * bin/pkgNNNN to it, and @others entries of Cellar/ no link leads to. */
static void mp_store(const char *root, int linked, int others)
{
	char rel[PATH_MAX], target[PATH_MAX], name[PATH_MAX];
	int i;

	hv_dirs(root, MP_BASE "/bin");
	hv_dirs(root, MP_BASE "/Cellar");
	for (i = 0; i < linked; i++) {
		snprintf(rel, sizeof rel, MP_BASE "/Cellar/pkg%04d/bin", i);
		hv_dirs(root, rel);
		snprintf(rel, sizeof rel, MP_BASE "/Cellar/pkg%04d/bin/prog", i);
		hv_path(target, sizeof target, root, rel);
		mk_file(target, "x");
		snprintf(name, sizeof name, MP_BASE "/bin/pkg%04d", i);
		hv_link(root, target, name);
	}
	for (i = 0; i < others; i++) {
		snprintf(rel, sizeof rel, MP_BASE "/Cellar/other%04d", i);
		hv_dirs(root, rel);
	}
}

/** mp_shown - Is @path one of the places the view shows read-only? */
static int mp_shown(const WpeContainView *v, const char *path)
{
	size_t i;

	for (i = 0; i < v->ro.n; i++)
		if (strcmp(v->ro.v[i], path) == 0)
			return 1;
	return 0;
}

/** mp_covers - Does a place the view shows read-only hold @path (or is it)? */
static int mp_covers(const WpeContainView *v, const char *path)
{
	size_t i, n;

	for (i = 0; i < v->ro.n; i++) {
		n = strlen(v->ro.v[i]);
		if (strncmp(v->ro.v[i], path, n) == 0 && (path[n] == '\0' || path[n] == '/'))
			return 1;
	}
	return 0;
}

/** mp_view - A view of the tree for the PATH folder MP_BASE/bin, its PATH links shown. */
static void mp_view(WpeContainView *v, const char *root)
{
	char folder[PATH_MAX];

	hv_view(v, root);
	v->host_files = 0;
	hv_path(folder, sizeof folder, root, MP_BASE "/bin");
	chk("the PATH folder is shown", wpe_contain_test_path_folder_add(v, folder), 0);
}

/* @scenario SC-ai-contain-many-packages */
static void test_the_links_of_a_store_of_packages_show_the_store_once(void)
{
	WpeContainView v;
	char root[PATH_MAX], store[PATH_MAX], one[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_PACKAGES, 0);
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	hv_path(one, sizeof one, root, MP_BASE "/Cellar/pkg0007");
	mp_view(&v, root);
	chk_true("the store is shown, once", mp_shown(&v, store));
	chk_true("and no package of it by itself", !mp_shown(&v, one));
	chk_true("so the places are a handful, not two thousand", v.ro.n < 8);
	chk("nothing was left out", (long)v.links_unshown.n, 0);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-many-packages */
static void test_a_folder_that_is_not_mostly_links_is_not_shown_for_them(void)
{
	WpeContainView v;
	char root[PATH_MAX], store[PATH_MAX], one[PATH_MAX], other[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_FEW, MP_OTHERS);
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	hv_path(one, sizeof one, root, MP_BASE "/Cellar/pkg0007");
	hv_path(other, sizeof other, root, MP_BASE "/Cellar/other0007");
	mp_view(&v, root);
	chk_true("the folder holding other things is not shown", !mp_shown(&v, store));
	chk_true("the other things are not shown", !mp_shown(&v, other));
	chk_true("each package is, by itself, as before", mp_shown(&v, one));
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/** mp_text - Make @path (below the tree) a file holding @text. */
static void mp_text(const char *root, const char *rel, const char *text)
{
	char path[PATH_MAX];

	hv_path(path, sizeof path, root, rel);
	mk_file(path, text);
}

/* @scenario SC-ai-contain-many-packages */
static void test_a_store_refused_for_what_it_holds_does_not_come_in_through_the_folder_above_it(void)
{
	WpeContainView v;
	char root[PATH_MAX], rel[PATH_MAX], target[PATH_MAX], name[PATH_MAX], above[PATH_MAX], note[PATH_MAX], token[PATH_MAX];
	int i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_dirs(root, MP_BASE "/bin");
	for (i = 0; i < MP_FEW; i++) {			/* 40 packages and 160 other folders: not a store */
		snprintf(rel, sizeof rel, MP_BASE "/lib/Cellar/pkg%04d/bin", i);
		hv_dirs(root, rel);
		snprintf(rel, sizeof rel, MP_BASE "/lib/Cellar/pkg%04d/bin/prog", i);
		hv_path(target, sizeof target, root, rel);
		mk_file(target, "x");
		snprintf(name, sizeof name, MP_BASE "/bin/pkg%04d", i);
		hv_link(root, target, name);
		snprintf(rel, sizeof rel, MP_BASE "/lib/Cellar/pkg%04d/note.txt", i);
		mp_text(root, rel, "private notes\n");
	}
	for (i = 0; i < MP_OTHERS; i++) {
		snprintf(rel, sizeof rel, MP_BASE "/lib/Cellar/mine%04d", i);
		hv_dirs(root, rel);
	}
	hv_dirs(root, MP_BASE "/lib/settings");
	mp_text(root, MP_BASE "/lib/settings/token", "SECRET\n");
	hv_path(above, sizeof above, root, MP_BASE "/lib");
	hv_path(token, sizeof token, root, MP_BASE "/lib/settings/token");
	hv_path(note, sizeof note, root, MP_BASE "/lib/Cellar/mine0007");
	mp_view(&v, root);
	chk_true("the folder above the refused store is not shown for it", !mp_shown(&v, above));
	chk_true("what lies beside the store there is not readable", !mp_covers(&v, token));
	chk_true("nor are the folders of the user's own in the store", !mp_covers(&v, note));
	hv_path(rel, sizeof rel, root, MP_BASE "/lib/Cellar/pkg0007");
	chk_true("each package is shown by itself, as before", mp_shown(&v, rel));
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/** mp_beside - lib/Cellar holds MP_FEW packages and what @why says; beside it, directly in lib/, MP_FEW packages
 * of their own (lib/directNN/1.0/bin): enough for lib/ to look like a store by its count. */
static void mp_beside(const char *root, int why_hidden)
{
	char rel[PATH_MAX], target[PATH_MAX], name[PATH_MAX];
	int i;

	hv_dirs(root, MP_BASE "/bin");
	for (i = 0; i < MP_FEW; i++) {
		snprintf(rel, sizeof rel, MP_BASE "/lib/Cellar/pkg%04d/bin", i);
		hv_dirs(root, rel);
		snprintf(rel, sizeof rel, MP_BASE "/lib/Cellar/pkg%04d/bin/prog", i);
		hv_path(target, sizeof target, root, rel);
		mk_file(target, "x");
		snprintf(name, sizeof name, MP_BASE "/bin/pkg%04d", i);
		hv_link(root, target, name);
		snprintf(rel, sizeof rel, MP_BASE "/lib/direct%02d/1.0/bin", i);
		hv_dirs(root, rel);
		snprintf(rel, sizeof rel, MP_BASE "/lib/direct%02d/1.0/bin/prog", i);
		hv_path(target, sizeof target, root, rel);
		mk_file(target, "x");
		snprintf(name, sizeof name, MP_BASE "/bin/direct%02d", i);
		hv_link(root, target, name);
	}
	if (why_hidden) {
		mp_text(root, MP_BASE "/lib/Cellar/.env", "TOKEN=1\n");
		return;
	}
	for (i = 0; i < MP_OTHERS; i++) {
		snprintf(rel, sizeof rel, MP_BASE "/lib/Cellar/mine%04d", i);
		hv_dirs(root, rel);
	}
	mp_text(root, MP_BASE "/lib/Cellar/mine0007/note.txt", "private notes\n");
}

/* @scenario SC-ai-contain-many-packages */
static void test_a_refused_store_does_not_come_in_through_a_folder_whose_other_packages_make_up_its_count(void)
{
	WpeContainView v;
	char root[PATH_MAX], above[PATH_MAX], note[PATH_MAX], env[PATH_MAX];
	int why;

	for (why = 0; why < 2; why++) {
		if (hv_tree(root, sizeof root))
			return;
		hv_environment(root);
		mp_beside(root, why);
		hv_path(above, sizeof above, root, MP_BASE "/lib");
		hv_path(note, sizeof note, root, MP_BASE "/lib/Cellar/mine0007/note.txt");
		hv_path(env, sizeof env, root, MP_BASE "/lib/Cellar/.env");
		mp_view(&v, root);
		chk_true(why ? "with a hidden file in the store, lib/ is not shown" : "with other folders in the store, lib/ is not shown",
		         !mp_shown(&v, above));
		chk_true("the private notes of the refused store are not readable", !mp_covers(&v, note));
		chk_true("nor its .env", !mp_covers(&v, env));
		wpe_contain_view_free(&v);
		hv_restore(root);
	}
}

/* @scenario SC-ai-contain-many-packages */
static void test_a_store_that_holds_hidden_things_of_the_users_is_not_shown_whole(void)
{
	WpeContainView v;
	char root[PATH_MAX], store[PATH_MAX], env[PATH_MAX], key[PATH_MAX], one[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_FEW, MP_FEW - 10);		/* 40 packages and 30 other folders, with the two hidden things below: more than half packages */
	mp_text(root, MP_BASE "/Cellar/.env", "TOKEN=1\n");
	hv_dirs(root, MP_BASE "/Cellar/.ssh");
	mp_text(root, MP_BASE "/Cellar/.ssh/id_rsa", "KEY\n");
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	hv_path(env, sizeof env, root, MP_BASE "/Cellar/.env");
	hv_path(key, sizeof key, root, MP_BASE "/Cellar/.ssh/id_rsa");
	hv_path(one, sizeof one, root, MP_BASE "/Cellar/pkg0007");
	mp_view(&v, root);
	chk_true("the store with a hidden file of the user's is not shown whole", !mp_shown(&v, store));
	chk_true("so its .env cannot be read", !mp_covers(&v, env));
	chk_true("nor its .ssh", !mp_covers(&v, key));
	chk_true("each package is shown by itself", mp_shown(&v, one));
	wpe_contain_view_free(&v);
	hv_restore(root);
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_FEW, MP_FEW - 10);
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	mp_text(root, MP_BASE "/Cellar/.keep", "");				/* an empty marker file is no secret */
	mp_view(&v, root);
	chk_true("an empty marker file does not stop the store from being shown", mp_shown(&v, store));
	wpe_contain_view_free(&v);
	hv_restore(root);
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_FEW, MP_FEW - 10);
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	hv_dirs(root, MP_BASE "/Cellar/.hidden-folder/bin");		/* a hidden folder no link leads to */
	mp_view(&v, root);
	chk_true("a hidden folder no link leads to stops it", !mp_shown(&v, store));
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-many-packages */
static void test_a_store_that_cannot_be_listed_is_not_shown_whole(void)
{
	WpeContainView v;
	char root[PATH_MAX], store[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_FEW, 0);				/* 40 packages: a store by its links */
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	chmod(store, 0311);					/* it can be walked through but not listed */
	mp_view(&v, root);
	chk_true("what cannot be listed is not known to be packages: not shown whole", !mp_shown(&v, store));
	wpe_contain_view_free(&v);
	chmod(store, 0755);
	hv_restore(root);
}

/* @scenario SC-ai-contain-many-packages */
static void test_a_hidden_place_under_a_store_stays_hidden(void)
{
	WpeContainView v;
	char root[PATH_MAX], store[PATH_MAX], hidden[PATH_MAX], folder[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_FEW, 0);
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	hv_path(hidden, sizeof hidden, root, MP_BASE "/Cellar/secret");
	hv_dirs(root, MP_BASE "/Cellar/secret");
	hv_view(&v, root);
	v.host_files = 0;
	v.mask_probe_made = 1;
	wpe_contain_list_add(&v.mask_probe, hidden);
	hv_path(folder, sizeof folder, root, MP_BASE "/bin");
	chk("the PATH folder is shown", wpe_contain_test_path_folder_add(&v, folder), 0);
	chk_true("the store that holds the hidden place is not shown", !mp_shown(&v, store));
	chk_true("nor is the hidden place", !mp_covers(&v, hidden));
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/* @scenario SC-ai-contain-many-packages */
static void test_a_link_turned_elsewhere_between_two_starts_is_judged_anew(void)
{
	WpeContainView v;
	char root[PATH_MAX], store[PATH_MAX], name[PATH_MAX], target[PATH_MAX], rel[PATH_MAX];
	int i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	mp_store(root, MP_FEW, 0);
	hv_path(store, sizeof store, root, MP_BASE "/Cellar");
	mp_view(&v, root);
	chk_true("the first start shows the store", mp_shown(&v, store));
	wpe_contain_view_free(&v);
	for (i = 0; i < MP_FEW; i++) {
		snprintf(rel, sizeof rel, MP_BASE "/bin/pkg%04d", i);
		hv_path(name, sizeof name, root, rel);
		unlink(name);
		hv_path(target, sizeof target, root, "home/h.txt");
		mk_file(target, "x");
		hv_link(root, target, rel);
	}
	mp_view(&v, root);
	chk_true("the second start shows no store: the links lead out of the tree", !mp_shown(&v, store));
	chk("each link is said to be left out", (long)v.links_unshown.n, MP_FEW);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/** mp_plan - Make the plan of the assistant's command in the workspace with the PATH folder MP_BASE/bin first.
 * Return: 1 when a plan was made with bubblewrap in it (then @plan holds it), 0 when this machine has none. */
static int mp_plan_for(WpeContainPlan *plan, const char *root, const WpeContainProfile *profile)
{
	WpeChildSpec spec;
	char ws[PATH_MAX], path[PATH_MAX * 2];
	char *argv[] = { "/bin/true", NULL };

	hv_path(ws, sizeof ws, root, "ws");
	snprintf(path, sizeof path, "%s/" MP_BASE "/bin:/usr/bin:/bin", root);
	setenv("PATH", path, 1);
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	unsetenv(WPE_CONTAIN_ENV_MODE);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
	wpe_contain_system_forget();
	memset(&spec, 0, sizeof spec);
	memset(plan, 0, sizeof *plan);
	spec.argv = argv;
	spec.cwd = ws;
	spec.stderr_to_stdout = 1;          /* as the assistant's command is started: its errors with its output */
	return wpe_contain_plan_make(plan, profile, &spec) == 0;
}

/** mp_plan - mp_plan_for the assistant's command. */
static int mp_plan(WpeContainPlan *plan, const char *root)
{
	return mp_plan_for(plan, root, &wpe_contain_tool);
}

/** mp_args - The words of the plan's wrapped command line. */
static size_t mp_args(const WpeContainPlan *plan)
{
	size_t n = 0;

	while (plan->wrap && plan->wrap[n])
		n++;
	return n;
}

/** mp_scatter - Make @n packages that are each in a folder of their own below MP_BASE, so no folder holds many. */
static void mp_scatter(const char *root, int n)
{
	char rel[PATH_MAX], target[PATH_MAX], name[PATH_MAX];
	int i;

	hv_dirs(root, MP_BASE "/bin");
	for (i = 0; i < n; i++) {
		snprintf(rel, sizeof rel, MP_BASE "/s%04d/p/bin", i);
		hv_dirs(root, rel);
		snprintf(rel, sizeof rel, MP_BASE "/s%04d/p/bin/prog", i);
		hv_path(target, sizeof target, root, rel);
		mk_file(target, "x");
		snprintf(name, sizeof name, MP_BASE "/bin/p%04d", i);
		hv_link(root, target, name);
	}
}

/** mp_git_rows - The editor's own git views (read, commit, hooks) in a workspace that is a repository, each with a room
 * of its own, with two thousand packages on the PATH: the line is short, as for the assistant's command. */
static void mp_git_rows(const char *root)
{
	static const struct { const WpeContainProfile *p; const char *name; } views[] = {
		{ &wpe_contain_git, "the read of the repository" }, { &wpe_contain_git_commit, "the commit" },
		{ &wpe_contain_git_hooks, "the hooks" }, { &wpe_contain_git_facts, "the question about the repository" },
	};
	WpeContainPlan plan;
	WpeContainRoom room;
	char ws[PATH_MAX], text[160];
	size_t i;

	hv_path(ws, sizeof ws, root, "ws/.git/objects");
	hv_dirs(root, "ws/.git/objects");
	hv_dirs(root, "ws/.git/refs/heads");
	hv_path(ws, sizeof ws, root, "ws/.git/HEAD");
	mk_file(ws, "ref: refs/heads/main\n");
	for (i = 0; i < sizeof views / sizeof views[0]; i++) {
		memset(&room, 0, sizeof room);
		if (wpe_contain_room_make(&room, WPE_ROOM_START) != 0) {
			printf("SKIP: no room can be made here, the git views are not planned\n");
			return;
		}
		wpe_contain_start_gives(&room, NULL);
		snprintf(text, sizeof text, "%s has the short line with two thousand packages on the PATH", views[i].name);
		chk_true(text, mp_plan_for(&plan, root, views[i].p) && plan.wrap != NULL && plan.child.refusal == NULL &&
		         mp_args(&plan) < 400);
		wpe_contain_start_gives(NULL, NULL);
		wpe_contain_plan_free(&plan);
		wpe_contain_room_drop(&room);
	}
}

#define MP_SCATTERED 5000      /* three words of the line for each: more than bubblewrap takes */

/* @scenario SC-ai-contain-many-packages */
static void test_a_command_starts_with_two_thousand_packages_and_is_refused_in_words_past_the_limit(void)
{
	WpeContainPlan plan;
	char root[PATH_MAX], saved[PATH_MAX * 4];
	const char *old = getenv("PATH");

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	snprintf(saved, sizeof saved, "%s", old ? old : "/usr/bin:/bin");
	mp_store(root, MP_PACKAGES, 0);
	if (!mp_plan(&plan, root) || (!plan.wrap && !plan.child.refusal)) {
		printf("SKIP: no sandbox view on this machine, the PATH of thousands of packages is not planned\n");
	} else {
		chk_true("the command with two thousand packages on the PATH has its line", plan.wrap != NULL);
		chk_true("and the line is short", mp_args(&plan) < 400);
		chk_true("and nothing refused it", plan.child.refusal == NULL);
		wpe_contain_plan_free(&plan);
		chk_true("a command that may run git has the same short line",
		         mp_plan_for(&plan, root, &wpe_contain_tool_git) && plan.wrap != NULL && mp_args(&plan) < 400);
		wpe_contain_plan_free(&plan);
		mp_git_rows(root);
	}
	wpe_contain_plan_free(&plan);
	mp_scatter(root, MP_SCATTERED);
	if (mp_plan(&plan, root) && (plan.wrap || plan.child.refusal)) {
		chk_true("a line past bubblewrap's limit is not made", plan.wrap == NULL);
		chk_true("the start is refused in words, before it begins", plan.child.refusal != NULL &&
		         strstr(plan.child.refusal, "bubblewrap takes at most 9000") != NULL);
	}
	wpe_contain_plan_free(&plan);
	wpe_contain_system_forget();
	setenv("PATH", saved, 1);
	hv_restore(root);
}

/* @scenario SC-ai-contain-chain-environment */
static void test_the_whole_chain_of_a_start_gets_the_built_environment_not_the_editors(void)
{
	static const char *const names[] = {
		"GLIBC_TUNABLES", "GCONV_PATH", "LOCPATH", "NLSPATH", "LD_LIBRARY_PATH", "LD_DEBUG", "LD_AUDIT",
		"MALLOC_PERTURB_", "MALLOC_CHECK_", "MALLOC_ARENA_MAX", "BWRAP_ARGS", "BWRAP_DEBUG", "TMPDIR_OF_THE_EDITOR", NULL
	};
	WpeContainPlan plan;
	char root[PATH_MAX], saved[PATH_MAX * 4], what[160];
	const char *old = getenv("PATH");
	int i, held = 0;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	snprintf(saved, sizeof saved, "%s", old ? old : "/usr/bin:/bin");
	for (i = 0; names[i]; i++)
		setenv(names[i], "from-the-editor", 1);
	if (!mp_plan(&plan, root) || !plan.child.envp) {
		printf("SKIP: no sandbox view on this machine, the environment of the chain is not planned\n");
	} else {
		/* the child path hands this vector to pasta, bubblewrap and the helper's stage 2 alike (we_child.c: environ = envp) */
		for (i = 0; names[i]; i++) {
			snprintf(what, sizeof what, "the chain does not get %s from the editor", names[i]);
			chk_true(what, has((char **)plan.child.envp, names[i]) == NULL);
			held += has((char **)plan.child.envp, names[i]) != NULL;
		}
		chk("so none of them reaches a program before the locks", held, 0);
	}
	wpe_contain_plan_free(&plan);
	for (i = 0; names[i]; i++)
		unsetenv(names[i]);
	wpe_contain_system_forget();
	setenv("PATH", saved, 1);
	hv_restore(root);
}

#define MP_TIME_ROWS 3
static const int mp_time_n[MP_TIME_ROWS] = { 50, 400, 2000 };

/* @scenario SC-ai-contain-many-packages */
static void test_the_start_with_many_packages_is_timed(void)
{
	WpeContainPlan plan;
	char root[PATH_MAX], saved[PATH_MAX * 4];
	const char *old = getenv("PATH");
	struct timespec t0, t1;
	int row;

	snprintf(saved, sizeof saved, "%s", old ? old : "/usr/bin:/bin");
	for (row = 0; row < MP_TIME_ROWS; row++) {
		if (hv_tree(root, sizeof root))
			return;
		hv_environment(root);
		mp_store(root, mp_time_n[row], 0);
		clock_gettime(CLOCK_MONOTONIC, &t0);
		if (!mp_plan(&plan, root)) {
			printf("SKIP: no sandbox view on this machine, the start is not timed\n");
			hv_restore(root);
			break;
		}
		clock_gettime(CLOCK_MONOTONIC, &t1);
		printf("TIME: %d packages: the plan of one start took %ld ms (%zu words)\n", mp_time_n[row],
		       (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000), mp_args(&plan));
		wpe_contain_plan_free(&plan);
		wpe_contain_system_forget();
		hv_restore(root);
	}
	setenv("PATH", saved, 1);
}

/* @scenario SC-ai-contain-path-link-note-unit */
static void test_the_links_left_out_are_said_once_with_their_folder_and_the_key_to_list_it(void)
{
	WpeContainView v;
	char root[PATH_MAX], folder[PATH_MAX], home[PATH_MAX], line[1024], more[64];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	sc_fill(root);
	hv_view(&v, root);
	v.host_files = 0;
	hv_path(folder, sizeof folder, root, SC_PATH_FOLDER);
	hv_path(home, sizeof home, root, "home");
	wpe_contain_notice_reset();
	chk("nothing is said before a start left something out", wpe_contain_link_note_once(line, sizeof line), 0);
	chk("the folder is shown", wpe_contain_test_path_folder_add(&v, folder), 0);
	wpe_contain_test_links_unshown_keep(&v);
	chk("the first start that left links out is said", wpe_contain_link_note_once(line, sizeof line), 1);
	chk_true("in the pane's words", strncmp(line, "[AI] not shown to the command: ", 31) == 0);
	chk_true("naming the folder the link leads to", strstr(line, home) != NULL);
	chk_true("and the link by the name the user types", strstr(line, "(PATH link h") != NULL);
	snprintf(more, sizeof more, " and %d more", SC_LINKS_REFUSED - 2);
	chk_true("two are named and the rest counted", strstr(line, more) != NULL);
	chk_true("the assistant's commands list it under AIContainRead", strstr(line, "in AIContainRead to show it") != NULL);
	wpe_contain_test_links_unshown_keep(&v);
	chk("a later start says nothing again", wpe_contain_link_note_once(line, sizeof line), 0);
	wpe_contain_notice_reset();
	v.host_files = 1;
	wpe_contain_test_links_unshown_keep(&v);
	wpe_contain_link_note_once(line, sizeof line);
	chk_true("the hosted command lists it under AIHostRead", strstr(line, "in AIHostRead to show it") != NULL);
	wpe_contain_view_free(&v);
	hv_restore(root);
}

/** missed_says - Is the user told of the program behind the link when a command @command printed @words? */
static int missed_says(const WpeContainView *v, const WpeContainProfile *p, const char *command, const char *words,
                       int status)
{
	char line[1024];
	int said;

	wpe_contain_notice_reset();
	wpe_contain_test_links_unshown_keep(v);
	said = wpe_contain_link_missed(p, command, words, status, line, sizeof line);
	return said && strcmp(line, "[AI] not shown to the command: /h/tools (PATH link git-tool). List the folder in "
	                            "AIContainRead to show it.") == 0 &&
	       wpe_contain_link_missed(p, command, words, status, line, sizeof line) == 0;
}

/* @scenario SC-ai-contain-path-link-missed-unit */
static void test_a_program_behind_a_link_is_named_only_when_a_command_misses_it(void)
{
	static const char *const yes[] = {
		"sh: 1: git-tool: not found\n", "ok\nbash: line 1: git-tool: command not found\n",
		"zsh:1: command not found: git-tool\n", "fish: Unknown command: git-tool\n",
		"error: cannot run git-tool: No such file or directory\n",
		"git: 'tool' is not a git command. See 'git --help'.\n",
		"env: \xe2\x80\x98git-tool\xe2\x80\x99: No such file or directory\n",
		"timeout: failed to run command 'git-tool': No such file or directory\n",
		"make[1]: git-tool: No such file or directory\n", "sh: 1: /h/bin/git-tool: not found"
	};
	static const char *const no[] = {
		"", "cat: git-tool: No such file or directory\n", "sh: 1: git-tools: not found\n", "git-tool was not found\n",
		"sh: 1: other: not found\n", "Unknown command: \n", ": not found\n", "sh: 1: /x/git-tool: not found\n"
	};
	WpeContainView v;
	size_t i;

	memset(&v, 0, sizeof v);
	wpe_contain_list_add(&v.links_unshown_from, "/h/bin/else");
	wpe_contain_list_add(&v.links_unshown, "/h/more");
	wpe_contain_list_add(&v.links_unshown_from, "/h/bin/git-tool");
	wpe_contain_list_add(&v.links_unshown, "/h/tools");
	for (i = 0; i < sizeof yes / sizeof yes[0]; i++)
		chk_true(yes[i], missed_says(&v, &wpe_contain_tool, "x", yes[i], 1));
	for (i = 0; i < sizeof no / sizeof no[0]; i++)
		chk_true(no[i], !missed_says(&v, &wpe_contain_tool, "git-tool", no[i], 1));
	chk_true("status 127 and the program in the line", missed_says(&v, &wpe_contain_tool, "cd a && A=1 git-tool -x", "", 127));
	chk_true("not as another program's word", !missed_says(&v, &wpe_contain_tool, "cat git-tool; gone", "", 127));
	chk_true("not when another program is named", !missed_says(&v, &wpe_contain_tool, "git-tool; gone",
	                                                           "sh: 1: gone: not found", 127));
	chk_true("another start's links are not this one's", !missed_says(&v, &wpe_contain_git, NULL, yes[0], 1));
	chk_true("a text that a command printed says nothing", !missed_says(&v, &wpe_contain_tool, "cat build.log", yes[0], 0));
	chk_true("nor one searched for the name", !missed_says(&v, &wpe_contain_tool, "grep git-tool build.log", yes[0], 0));
	chk_true("the command's own program is named also when the next one worked",
	         missed_says(&v, &wpe_contain_tool, "git-tool -x; true", yes[0], 0));
	chk_true("git's command too", missed_says(&v, &wpe_contain_tool, "git tool x || true", yes[5], 0));
	wpe_contain_notice_reset();
	wpe_contain_view_free(&v);
}

/* What a user with a desktop in another language reads: the same programs, their own translations. */
/* @scenario SC-ai-contain-path-link-missed-languages */
static void test_a_program_behind_a_link_is_named_in_every_language(void)
{
	static const struct {
		const char *words;
		int status;
	} yes[] = {
		{ "bash: l\xc3\xadnea 1: git-tool: orden no encontrada\n", 127 },
		{ "bash: Zeile 1: git-tool: Kommando nicht gefunden\n", 127 },
		{ "bash: ligne 1: git-tool : commande introuvable\n", 127 },
		{ "bash\xef\xbc\x9a\xe8\xa1\x8c 1\xef\xbc\x9agit-tool\xef\xbc\x9a\xe6\x9c\xaa\xe6\x89\xbe\xe5\x88\xb0\n", 127 },
		{ "env: \xc2\xabgit-tool\xc2\xbb: No existe el fichero o el directorio\n", 127 },
		{ "env: \xc2\xab\xc2\xa0git-tool\xc2\xa0\xc2\xbb: Aucun fichier ou dossier de ce nom\n", 127 },
		{ "env: \xe2\x80\x9egit-tool\xe2\x80\x9c: Datei oder Verzeichnis nicht gefunden\n", 127 },
		{ "timeout: fallo al ejecutar la orden \xc2\xabgit-tool\xc2\xbb: No existe el fichero o el directorio\n", 127 },
		{ "./b.sh: l\xc3\xadnea 3: /h/bin/git-tool: No existe el fichero o el directorio\n", 127 },
		{ "git: 'tool' no es un comando de git. Mira 'git --help'.\n\nEl comando m\xc3\xa1s similar es\n\ttool\n", 1 },
		{ "git : 'tool' n'est pas une commande git. Voir 'git --help'.\n", 1 },
		{ "git: \xc2\xabtool\xc2\xbb \n", 1 },
		{ "make: git-tool: No existe el fichero o el directorio\nmake: *** [Makefile:2: a] Error 127\n", 2 },
		{ "bash: Zeile 1: git-tool: Kommando nicht gefunden\nmake: *** [Makefile:2: a] Fehler 127\n", 2 }
	};
	static const struct {
		const char *words;
		int status;
	} no[] = {
		{ "cat: git-tool: No existe el fichero o el directorio\n", 1 },
		{ "cat: git-tool: No existe el fichero o el directorio\nbash: l\xc3\xadnea 1: gone: orden no encontrada\n", 127 },
		{ "bash: l\xc3\xadnea 1: git-tools: orden no encontrada\n", 127 },
		{ "bash: l\xc3\xadnea 1: my-git-tool: orden no encontrada\n", 127 },
		{ "git: 'tools' no es un comando de git. Mira 'git --help'.\n", 1 },
		{ "make: git-tool: No existe el fichero o el directorio\nmake: *** [Makefile:2: a] Error 1\n", 2 },
		{ "bash: l\xc3\xadnea 1: git-tool: orden no encontrada\n", 0 }
	};
	WpeContainView v;
	size_t i;

	memset(&v, 0, sizeof v);
	wpe_contain_list_add(&v.links_unshown_from, "/h/bin/git-tool");
	wpe_contain_list_add(&v.links_unshown, "/h/tools");
	for (i = 0; i < sizeof yes / sizeof yes[0]; i++)
		chk_true(yes[i].words, missed_says(&v, &wpe_contain_tool, "x", yes[i].words, yes[i].status));
	for (i = 0; i < sizeof no / sizeof no[0]; i++)
		chk_true(no[i].words, !missed_says(&v, &wpe_contain_tool, "x", no[i].words, no[i].status));
	wpe_contain_notice_reset();
	wpe_contain_view_free(&v);
}

/** el_link - Make the link @rel below the folder @dir, in the place of one that is there, leading to @text. */
static void el_link(const char *dir, const char *rel, const char *text)
{
	char path[PATH_MAX];

	hv_path(path, sizeof path, dir, rel);
	unlink(path);
	if (symlink(text, path) != 0)
		printf("FAIL: symlink %s: %s\n", path, strerror(errno));
}

/* @scenario SC-ai-contain-engine-home-links-by-name */
static void test_a_link_an_engine_left_is_told_from_the_users_by_its_whole_name(void)
{
	static const char *const his[] = { "ab", "projects/a", "projects/name", "kept" };
	static const char *const left[] = { "a", "abc", "name", "projects/ab", "turned", "way" };
	char root[PATH_MAX], dir[PATH_MAX], path[PATH_MAX];
	size_t i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(dir, sizeof dir, root, "home/engine");
	mk_dir(dir);
	for (i = 0; i < 4; i++) {
		static const char *const folders[] = { "projects", "one", "two", "fix" };

		hv_path(path, sizeof path, dir, folders[i]);
		mk_dir(path);
		strncat(path, "/x", sizeof path - strlen(path) - 1);
		mk_file(path, "x\n");
	}
	el_link(dir, "to", "one");
	for (i = 0; i < sizeof his / sizeof his[0]; i++)
		el_link(dir, his[i], strchr(his[i], '/') ? "../fix/x" : "fix/x");
	el_link(dir, "turned", "fix/x");
	el_link(dir, "way", "to/x");
	wpe_contain_test_links_begin(dir);
	el_link(dir, "to", "two");                 /* "way" has its old words and leads elsewhere */
	el_link(dir, "turned", "one/x");
	for (i = 0; i < 4; i++)
		el_link(dir, left[i], strchr(left[i], '/') ? "../fix/x" : "fix/x");
	wpe_contain_test_links_end(0);
	for (i = 0; i < sizeof his / sizeof his[0]; i++)
		chk(his[i], wpe_contain_test_links_refused(dir, his[i], 0), 0);
	for (i = 0; i < sizeof left / sizeof left[0]; i++)
		chk(left[i], wpe_contain_test_links_refused(dir, left[i], 0), 1);
	rm_tree(dir);
	hv_restore(root);
}

/** el_three_left - Make the engine's folder @dir, in which an engine whose end had memory for @most names left three links. */
static void el_three_left(const char *dir, size_t most)
{
	char path[PATH_MAX];

	mk_dir(dir);
	hv_path(path, sizeof path, dir, "x");
	mk_file(path, "x\n");
	wpe_contain_test_links_begin(dir);
	el_link(dir, "a", "x");
	el_link(dir, "b", "x");
	el_link(dir, "c", "x");
	wpe_contain_test_links_end(most);
}

/* @scenario SC-ai-contain-engine-home-links-no-memory */
static void test_a_link_an_engine_left_is_refused_when_there_was_no_memory_for_its_name(void)
{
	static const char *const left[] = { "a", "b", "c" };
	char root[PATH_MAX], dir[PATH_MAX];
	size_t i;

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(dir, sizeof dir, root, "home/engine");
	el_three_left(dir, 1);
	for (i = 0; i < 3; i++)
		chk("no memory when the engine ended", wpe_contain_test_links_refused(dir, left[i], 0), 1);
	rm_tree(dir);
	hv_path(dir, sizeof dir, root, "home/engine2");
	el_three_left(dir, 0);
	for (i = 0; i < 3; i++)
		chk("no memory when the list is read", wpe_contain_test_links_refused(dir, left[i], 1), 1);
	for (i = 0; i < 3; i++)
		chk("and the list is whole afterwards", wpe_contain_test_links_refused(dir, left[i], 0), 1);
	rm_tree(dir);
	hv_restore(root);
}

/** ht_plan_wraps - Make and free the plan of @p for /bin/true in @ws.  Return: 1 when the plan wraps the start
 * in a view (bubblewrap is there), else 0. */
static int ht_plan_wraps(const WpeContainProfile *p, const char *ws)
{
	WpeContainPlan plan;
	WpeChildSpec spec;
	char *argv[] = { "/bin/true", NULL };
	int wraps;

	memset(&spec, 0, sizeof spec);
	memset(&plan, 0, sizeof plan);
	spec.argv = argv;
	spec.cwd = ws;
	wraps = wpe_contain_plan_make(&plan, p, &spec) == 0 && plan.wrap != NULL;
	wpe_contain_plan_free(&plan);
	return wraps;
}

/* @scenario SC-ai-contain-path-link-note-machinery */
static void test_the_editors_own_hook_start_keeps_no_link_note(void)
{
	char root[PATH_MAX], ws[PATH_MAX], path[PATH_MAX * 2], target[PATH_MAX], line[1024];
	const char *old = getenv("PATH");
	char saved[PATH_MAX * 4];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	snprintf(saved, sizeof saved, "%s", old ? old : "/usr/bin:/bin");
	hv_dirs(root, "opt/q");
	hv_path(target, sizeof target, root, "home/h.txt");
	mk_file(target, "x");
	hv_link(root, target, "opt/q/h");
	hv_path(ws, sizeof ws, root, "ws");
	snprintf(path, sizeof path, "%s/opt/q:/usr/bin:/bin", root);
	setenv("PATH", path, 1);
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	unsetenv(WPE_CONTAIN_ENV_MODE);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
	wpe_contain_system_forget();
	wpe_contain_notice_reset();
	if (ht_plan_wraps(&wpe_contain_hook, ws)) {
		chk("a hook start that left a PATH link out keeps no note: the user did not run it",
		    wpe_contain_link_note_once(line, sizeof line), 0);
		chk_true("the assistant's own command does", ht_plan_wraps(&wpe_contain_tool, ws) &&
		         wpe_contain_link_note_once(line, sizeof line) == 1);
	} else
		printf("SKIP: no sandbox view on this machine, the machinery's link note is not checked\n");
	wpe_contain_notice_reset();
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_system_forget();
	setenv("PATH", saved, 1);
	hv_restore(root);
}

/** ht_tree_shows - Does a PATH folder @rel/bin whose link `x -> ../agent/sock` stays in its tree show the
 * tree's agent folder, when the view hides @hidden (a path below @root)? */
static int ht_tree_shows(const char *root, const char *rel, const char *hidden)
{
	WpeContainView v;
	char p[PATH_MAX], folder[PATH_MAX], agent[PATH_MAX];
	int shown;

	snprintf(p, sizeof p, "%s/agent", rel);
	hv_dirs(root, p);
	snprintf(p, sizeof p, "%s/agent/sock", rel);
	hv_path(agent, sizeof agent, root, p);
	mk_file(agent, "SOCK");
	snprintf(p, sizeof p, "%s/bin", rel);
	hv_dirs(root, p);
	hv_path(folder, sizeof folder, root, p);
	snprintf(p, sizeof p, "%s/bin/x", rel);
	hv_link(root, "../agent/sock", p);
	hv_view(&v, root);
	v.host_files = 0;
	hv_path(p, sizeof p, root, hidden);
	wpe_contain_list_add(&v.hidden, p);
	chk("the folder is shown", wpe_contain_test_path_folder_add(&v, folder), 0);
	snprintf(p, sizeof p, "%s/agent", rel);
	hv_path(agent, sizeof agent, root, p);
	shown = list_has(&v.ro, agent);
	wpe_contain_view_free(&v);
	return shown;
}

/* @scenario SC-ai-contain-path-link-note-runtime */
static void test_a_link_into_the_runtime_folder_is_not_offered_in_the_note(void)
{
	WpeContainView v;
	char root[PATH_MAX], folder[PATH_MAX], run[PATH_MAX], sock[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_dirs(root, "run/gnupg");
	hv_path(sock, sizeof sock, root, "run/gnupg/S.gpg-agent");
	mk_file(sock, "AGENT");
	hv_dirs(root, "opt/t/bin");
	hv_link(root, sock, "opt/t/bin/gpg-agent");
	hv_path(run, sizeof run, root, "run");
	setenv("XDG_RUNTIME_DIR", run, 1);
	hv_view(&v, root);
	v.host_files = 0;
	hv_path(folder, sizeof folder, root, "opt/t/bin");
	chk("the folder is shown", wpe_contain_test_path_folder_add(&v, folder), 0);
	chk_true("the agent's folder is not shown", !list_has(&v.ro, sock) && !list_has(&v.ro, run));
	chk("and the note does not offer the agent's folder to list", (long)v.links_unshown.n, 0);
	wpe_contain_view_free(&v);
	unsetenv("XDG_RUNTIME_DIR");
	hv_restore(root);
}

/* @scenario SC-ai-contain-path-link-hidden-tree-unit */
static void test_a_bin_folder_whose_tree_is_a_hidden_place_or_holds_one_gives_its_links_nothing(void)
{
	char root[PATH_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	chk_true("a tree that is an ordinary folder shows its own agent folder", ht_tree_shows(root, "opt/a", "elsewhere"));
	chk_true("a tree that is a hidden place (/var/tmp, a runtime folder) shows nothing",
	         !ht_tree_shows(root, "p/rt", "p/rt"));
	chk_true("a tree that holds a hidden place shows nothing", !ht_tree_shows(root, "q/r", "q/r/u"));
	chk_true("a tree inside a hidden place is the tool's own (/tmp/x/bin)", ht_tree_shows(root, "z/x", "z"));
	hv_restore(root);
}

/* @scenario SC-ai-contain-note-text */
static void test_the_note_for_a_hosted_program_names_what_to_install_on_linux_only(void)
{
	WpeContainSystem s;
	char line[512];

	memset(&s, 0, sizeof s);
	chk("a system with nothing has a note", wpe_contain_hosted_note_text(&s, "Linux", line, sizeof line), 1);
	chk_true("Linux with neither tool names both packages",
	         strstr(line, "install bubblewrap and passt to sandbox it") != NULL);
	chk_true("and says it runs as in a terminal", strstr(line, "as it would in a terminal") != NULL);
	s.namespaces = 1;
	snprintf(s.bwrap, sizeof s.bwrap, "/usr/bin/bwrap");
	wpe_contain_hosted_note_text(&s, "Linux", line, sizeof line);
	chk_true("with bubblewrap working and no passt, only passt is named",
	         strstr(line, "install passt to sandbox it") != NULL && strstr(line, "bubblewrap") == NULL);
	s.namespaces = 0;
	wpe_contain_hosted_note_text(&s, "Linux", line, sizeof line);
	chk_true("a bubblewrap the system refuses is not a package to install", strstr(line, "install") == NULL);
	memset(&s, 0, sizeof s);
	chk("FreeBSD has a note", wpe_contain_hosted_note_text(&s, "FreeBSD", line, sizeof line), 1);
	chk_true("and no install hint, since there is nothing to install", strstr(line, "install") == NULL);
	s.namespaces = 1;
	s.pasta = 1;
	chk("a system that holds it has no note", wpe_contain_hosted_note_text(&s, "Linux", line, sizeof line), 0);
}

/* @scenario SC-ai-contain-note-once-unit */
static void test_the_note_is_said_once_per_session_and_not_for_a_program_that_is_held_or_let_go(void)
{
	char line[512];

	setenv(WPE_CONTAIN_ENV_FORCE, "no-bwrap", 1);
	unsetenv(WPE_CONTAIN_ENV_MODE);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
	wpe_contain_notice_reset();
	chk("the first start says it", wpe_contain_hosted_note_once(&wpe_contain_host_command, line, sizeof line), 1);
	chk("the next start does not", wpe_contain_hosted_note_once(&wpe_contain_host_command, line, sizeof line), 0);
	chk("not even for another hosted profile", wpe_contain_hosted_note_once(&wpe_contain_cli_text, line, sizeof line), 0);
	wpe_contain_notice_reset();
	chk("the assistant's own commands are not a hosted program",
	    wpe_contain_hosted_note_once(&wpe_contain_tool, line, sizeof line), 0);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_OFF);
	chk("Off in the user's own file is a choice, said nowhere",
	    wpe_contain_hosted_note_once(&wpe_contain_host_command, line, sizeof line), 0);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_notice_reset();
}

/* @scenario SC-ai-contain-env-off-unit */
/*
 * The seam (main) lowers the system to no namespace, so a hosted program the mode holds gets the
 * floor alone and its report says why nothing more holds it: `why` is filled only then, and empty
 * when the mode is Off.  That is the witness on every system; `privs` adds the system's own word
 * (nnp_expect.h), the only one where no-new-privileges exists.
 */
static void test_off_in_the_environment_holds_a_hosted_program_and_off_in_the_file_lets_it_go(void)
{
	WpeContainReport tool, host;

	setenv(WPE_CONTAIN_ENV_MODE, "off", 1);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
	wpe_contain_report(&wpe_contain_tool, &tool);
	wpe_contain_report(&wpe_contain_host_command, &host);
	chk_true("Off in the environment lets the assistant's own commands go", strcmp(tool.privs, "none") == 0);
	chk_true("but not a hosted program: its report says why only the floor holds it", host.why[0] != '\0');
	chk_true("and gives this system's privs word for a held program", strcmp(host.privs, NNP_EXPECT_HELD_PRIVS) == 0);
	unsetenv(WPE_CONTAIN_ENV_MODE);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_OFF);
	wpe_contain_report(&wpe_contain_host_command, &host);
	chk_true("Off in the user's own file lets the hosted program go", host.why[0] == '\0');
	chk_true("and says no privs word either", strcmp(host.privs, "none") == 0);
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
}

/* @scenario SC-ai-contain-engine-notice */
static void test_the_engine_notice_is_true_for_each_engine_where_the_program_is_held_or_not(void)
{
	WpeContainSystem sys;
	WpeContainReport command, claude;
	char notice[800];

	clear_settings();
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (!sys.namespaces || !sys.pasta) {
		printf("SKIP: the notice of a hosted program that is held: %s\n", sys.why);
		setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
		return;
	}
	wpe_contain_report(&wpe_contain_host_command, &command);
	wpe_contain_report(&wpe_contain_cli_text, &claude);
	chk("the user's own hosted command is held where it is sandboxed", command.held, 1);
	chk("and so is an engine with its login in the home", claude.held, 1);
	wpe_contain_egress_hosts_set("a.example.test");
	chk_true("the header says contained for the first, its network narrowed by a list",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_COMMAND), "contained") == 0);
	wpe_contain_egress_hosts_set(NULL);
	chk_true("and that its files are, when the network is the user's own",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_COMMAND), "contained (files; your network)") == 0);
	chk_true("and that everything is held for the second",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_ENGINE), "contained") == 0);
	chk_true("the same for that engine as the hosted agent",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_HOSTED), "contained") == 0);
	wpe_contain_notice_reset();
	chk_true("a held hosted command gets no notice",
	         wpe_contain_notice_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_COMMAND) == NULL);
	wpe_contain_notice_reset();
	chk_true("a built-in engine's line says what it starts in and its network, and no longer that it is not held",
	         wpe_contain_notice_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE) != NULL &&
	         strstr(notice, "empty home") != NULL && strstr(notice, "editor's proxy") != NULL &&
	         strstr(notice, "NOT held") == NULL);
	wpe_contain_notice_reset();
	setenv(WPE_CONTAIN_ENV_FORCE, "no-bwrap", 1);
	wpe_contain_report(&wpe_contain_host_command, &command);
	chk("where it cannot be sandboxed the hosted command is not held", command.held, 0);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_notice_reset();
}

/* @scenario SC-ai-contain-engine-notice */
static void test_the_engine_notice_says_the_open_network_while_the_web_switch_is_on(void)
{
	WpeContainSystem sys;
	char notice[800];

	clear_settings();
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (!sys.namespaces || !sys.pasta) {
		printf("SKIP: the engine notice with the web on: %s\n", sys.why);
		setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
		return;
	}
	wpe_contain_notice_reset();
	chk_true("with the web off the engine's network is its provider through the proxy, and it says so",
	         wpe_contain_notice_web_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE, 0) != NULL &&
	         strstr(notice, "through the editor's proxy") != NULL);
	wpe_contain_notice_reset();
	chk_true("with the web on the engine has the open network (the profile the start uses) and it says that",
	         wpe_contain_notice_web_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE, 1) != NULL &&
	         strstr(notice, "web switch is on") != NULL && strstr(notice, "through the editor's proxy") == NULL);
	wpe_contain_notice_reset();
	/* One session, the switch turned between two questions: said once per change of the network, not per session. */
	chk_true("off: said", wpe_contain_notice_web_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE, 0) != NULL);
	chk_true("off again: not said again", wpe_contain_notice_web_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE, 0) == NULL);
	chk_true("turned on: the new sentence, as the network changed",
	         wpe_contain_notice_web_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE, 1) != NULL &&
	         strstr(notice, "web switch is on") != NULL);
	chk_true("on again: not said again", wpe_contain_notice_web_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE, 1) == NULL);
	chk_true("turned off: the first sentence again",
	         wpe_contain_notice_web_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_ENGINE, 0) != NULL &&
	         strstr(notice, "through the editor's proxy") != NULL);
	wpe_contain_notice_reset();
}

/* @scenario SC-ai-contain-bar-of-the-engine */
static void test_the_bar_speaks_of_the_program_that_starts(void)
{
	static const char *const forces[] = { "", WPE_CONTAIN_FORCE_NO_BWRAP, WPE_CONTAIN_FORCE_NO_PASTA, WPE_CONTAIN_FORCE_NONE };
	static const int engines[] = { WPE_CONTAIN_IN_USE_ENGINE, WPE_CONTAIN_IN_USE_HOSTED, WPE_CONTAIN_IN_USE_COMMAND };
	char line[300], what[120];
	size_t i, k;
	int web;

	clear_settings();
	for (i = 0; i < sizeof forces / sizeof forces[0]; i++) {
		setenv(WPE_CONTAIN_ENV_FORCE, forces[i], 1);
		wpe_contain_system_forget();
		wpe_contain_notice_reset();
		for (k = 0; k < sizeof engines / sizeof engines[0]; k++)
			for (web = 0; web < 2; web++) {
				const char *bar = wpe_contain_flash_line(line, sizeof line, web, engines[k]);

				snprintf(what, sizeof what, "force=%s engine=%d web=%d", forces[i], engines[k], web);
				chk_true(what, !bar || (strcmp(bar, wpe_contain_word(engines[k])) == 0 && !strstr(bar, "net off")));
			}
	}
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NO_BWRAP, 1);
	wpe_contain_system_forget();
	chk_true("a hosted engine without bubblewrap runs bare, and the word says so",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_HOSTED), WPE_CONTAIN_WORD_BARE) == 0);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_system_forget();
	wpe_contain_notice_reset();
}

/* @scenario SC-ai-contain-hosted-bare-word */
static void test_a_hosted_command_that_runs_bare_says_not_sandboxed_not_contained(void)
{
	WpeContainSystem sys;
	char line[300];

	clear_settings();
	wpe_contain_notice_reset();
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NO_BWRAP, 1);
	chk_true("no sandbox for it: the word is plain, not the alarm",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_COMMAND), WPE_CONTAIN_WORD_BARE) == 0);
	chk_true("and the bar says the same word, not that it is contained",
	         wpe_contain_flash_line(line, sizeof line, 0, WPE_CONTAIN_IN_USE_COMMAND) &&
	         strcmp(line, WPE_CONTAIN_WORD_BARE) == 0);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	chk_true("the assistant's own commands that run unheld keep the alarm",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_NONE), "UNCONTAINED") == 0);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NO_PASTA, 1);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (sys.namespaces) {
		chk_true("bubblewrap without passt: the user's command has his network, and its files are held",
		         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_COMMAND), WPE_CONTAIN_WORD_FILES) == 0);
		chk("so nothing says it is not sandboxed",
		    wpe_contain_hosted_note_once(&wpe_contain_host_command_own, line, sizeof line), 0);
		wpe_contain_egress_hosts_set("a.example.test");
		chk_true("with a list its network cannot be made: the program is not sandboxed",
		         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_COMMAND), WPE_CONTAIN_WORD_BARE) == 0);
		chk_true("and the bar does not flash the tool profile's words for it",
		         wpe_contain_flash_line(line, sizeof line, 0, WPE_CONTAIN_IN_USE_COMMAND) &&
		         strcmp(line, WPE_CONTAIN_WORD_BARE) == 0);
		wpe_contain_egress_hosts_set(NULL);
		chk_true("while the assistant's own commands are still said to be held",
		         wpe_contain_flash_line(line, sizeof line, 0, WPE_CONTAIN_IN_USE_NONE) != NULL);
	}
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_system_forget();
	wpe_contain_notice_reset();
}

/* @scenario SC-ai-contain-force-host */
static void test_the_seam_cannot_unhold_a_hosted_program_outside_a_test_run(void)
{
	WpeContainReport plain, forced;
	static const char *const words[] = {
		WPE_CONTAIN_FORCE_NONE, WPE_CONTAIN_FORCE_NO_BWRAP, WPE_CONTAIN_FORCE_NO_PASTA, NULL
	};
	int i;

	clear_settings();
	wpe_test_seams_begin_from("test_ai_contain", NULL, NULL, NULL);
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_report(&wpe_contain_host_command, &plain);
	for (i = 0; words[i]; i++) {
		setenv(WPE_CONTAIN_ENV_FORCE, words[i], 1);
		wpe_contain_report(&wpe_contain_host_command, &forced);
		chk_true(words[i], forced.held == plain.held && strcmp(forced.fs, plain.fs) == 0 && forced.forced[0] == '\0');
	}
	wpe_test_seams_begin_from("test_ai_contain", "1", NULL, NULL);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_report(&wpe_contain_host_command, &forced);
	chk("in a test run the seam still lowers it", forced.held, 0);
	wpe_contain_system_forget();
}

/** user_only_read_source - The text of @file in the source folder, or NULL. */
static char *user_only_read_source(const char *file)
{
	const char *dir = getenv("srcdir");
	char path[PATH_MAX];
	char *text;
	FILE *fp;
	long n;

	snprintf(path, sizeof path, "%s/%s", dir && *dir ? dir : ".", file);
	fp = fopen(path, "r");
	if (!fp) {
		snprintf(path, sizeof path, "../%s", file);
		fp = fopen(path, "r");
	}
	if (!fp)
		return NULL;
	fseek(fp, 0, SEEK_END);
	n = ftell(fp);
	rewind(fp);
	text = malloc((size_t)n + 1);
	if (text && fread(text, 1, (size_t)n, fp) != (size_t)n) {
		free(text);
		text = NULL;
	} else if (text) {
		text[n] = '\0';
	}
	fclose(fp);
	return text;
}

/** user_only_key_is_containment - Does a key's name say it chooses what a sandbox shows, runs or reaches? */
static int user_only_key_is_containment(const char *key)
{
	return strncmp(key, "AIContain", 9) == 0 || strncmp(key, "AIHost", 6) == 0 || strncmp(key, "AIEgress", 8) == 0;
}

/* @scenario SC-ai-contain-p5a-unit-user-only */
static void test_every_containment_key_with_a_reader_is_user_only(void)
{
	static const char marker[] = "WpeStrccmp(\"";
	char *text = user_only_read_source("we_opt.c"), *p;
	int found = 0, i;
	static const char *const named[] = { "AIContain", "AIContainEnv", "AIContainRead", "AIContainPathAllow",
	                                     "AIEgressHosts", "AIHostEnv", "AIHostRead", "AIHostWrite",
	                                     "AIHostCommand", "AIHostAdapter", NULL };

	chk_true("the option reader's source is found", text != NULL);
	if (!text)
		return;
	for (p = strstr(text, marker); p; p = strstr(p, marker)) {
		char key[64];
		size_t n;

		p += sizeof marker - 1;
		n = strcspn(p, "\"");
		if (n == 0 || n >= sizeof key)
			continue;
		memcpy(key, p, n);
		key[n] = '\0';
		if (!user_only_key_is_containment(key))
			continue;
		found++;
		if (!e_opt_key_is_user_only(OPT_SECTION_PROGRAMMING, key)) {
			printf("FAIL: the key %s has a reader in we_opt.c and a start folder may set it\n", key);
			fails++;
		}
	}
	chk_true("the scan found every containment key of the reader (it is not vacuous)", found >= 10);
	for (i = 0; named[i]; i++)
		if (!e_opt_key_is_user_only(OPT_SECTION_PROGRAMMING, named[i])) {
			printf("FAIL: %s is not user-only\n", named[i]);
			fails++;
		}
	free(text);
}

/* @scenario SC-ai-contain-p4b-unit-profiles */
static void test_the_engines_have_the_endpoint_and_the_web_gives_them_the_open_network(void)
{
	chk_true("the Claude CLI backend: the host's files, the endpoint network",
	         wpe_contain_cli_text.view == WPE_CONTAIN_VIEW_HOST && wpe_contain_cli_text.net == WPE_CONTAIN_NET_ENDPOINT);
	chk_true("the built-in hosted engine the same",
	         wpe_contain_host_claude.view == WPE_CONTAIN_VIEW_HOST && wpe_contain_host_claude.net == WPE_CONTAIN_NET_ENDPOINT);
	chk_true("with the web switch on both have the open network",
	         wpe_contain_cli_text_web.net == WPE_CONTAIN_NET_OPEN && wpe_contain_host_claude_web.net == WPE_CONTAIN_NET_OPEN &&
	         wpe_contain_cli_text_web.view == WPE_CONTAIN_VIEW_HOST && wpe_contain_host_claude_web.view == WPE_CONTAIN_VIEW_HOST);
	chk_true("the same engine and the same login as without it",
	         wpe_contain_cli_text_web.engine == wpe_contain_cli_text.engine &&
	         wpe_contain_host_claude_web.engine == wpe_contain_host_claude.engine);
	chk_true("the user's own hosted command: the host's files and the endpoint network, with the user's own list of hosts",
	         wpe_contain_host_command.view == WPE_CONTAIN_VIEW_HOST && wpe_contain_host_command.net == WPE_CONTAIN_NET_ENDPOINT);
}

/* @scenario SC-ai-contain-p4b-unit-seam */
static void test_the_report_names_the_egress_seams_that_are_set(void)
{
	char line[1024];
	WpeContainReport r;

	unsetenv(WPE_CONTAIN_ENV_EGRESS_SEAM);
	unsetenv(WPE_CONTAIN_ENV_EGRESS_IDLE_MS);
	unsetenv(WPE_CONTAIN_ENV_EGRESS_SETUP_MS);
	wpe_contain_report_line(&wpe_contain_cli_text, line, sizeof line);
	chk_true("no seam, no word of one", strstr(line, "egress-seam") == NULL);
	setenv(WPE_CONTAIN_ENV_EGRESS_SEAM, "api.anthropic.com=127.0.0.1:9", 1);
	wpe_contain_report_line(&wpe_contain_cli_text, line, sizeof line);
	chk_true("the seam that sends the provider's name to a listener of the test is named in the report",
	         strstr(line, "egress-seam=" WPE_CONTAIN_ENV_EGRESS_SEAM "=api.anthropic.com=127.0.0.1:9") != NULL);
	setenv(WPE_CONTAIN_ENV_EGRESS_IDLE_MS, "300", 1);
	setenv(WPE_CONTAIN_ENV_EGRESS_SETUP_MS, "400", 1);
	wpe_contain_report(&wpe_contain_cli_text, &r);
	chk_true("so are the shortened limits",
	         strstr(r.egress_seam, WPE_CONTAIN_ENV_EGRESS_IDLE_MS "=300") != NULL &&
	         strstr(r.egress_seam, WPE_CONTAIN_ENV_EGRESS_SETUP_MS "=400") != NULL);
	unsetenv(WPE_CONTAIN_ENV_EGRESS_SEAM);
	unsetenv(WPE_CONTAIN_ENV_EGRESS_IDLE_MS);
	unsetenv(WPE_CONTAIN_ENV_EGRESS_SETUP_MS);
}

/* ---- the egress proxy as the editor starts it ---- */

#define EGRESS_ANSWER_MAX   512
#define EGRESS_CASE_SECS    60
#define EGRESS_LISTED \
	"10.1.2.3,127.0.0.1,169.254.169.254,100.64.1.1,::1,fd00:ec2::254,::ffff:127.0.0.1," \
	"64:ff9b:1::1,100::1,2001:1::1,::ffff:0:10.0.0.1,localhost,127.1"

static const char egress_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/** egress_auth - Base64 of "x:<credential>", written here and not borrowed from the proxy. */
static void egress_auth(const char *cred, char *out, size_t sz)
{
	char pair[64];
	size_t n, i, o = 0;

	snprintf(pair, sizeof pair, "x:%s", cred);
	n = strlen(pair);
	for (i = 0; i < n && o + 5 < sz; i += 3) {
		unsigned long x = (unsigned long)(unsigned char)pair[i] << 16;

		if (i + 1 < n) x |= (unsigned long)(unsigned char)pair[i + 1] << 8;
		if (i + 2 < n) x |= (unsigned char)pair[i + 2];
		out[o++] = egress_b64[(x >> 18) & 63];
		out[o++] = egress_b64[(x >> 12) & 63];
		out[o++] = (i + 1 < n) ? egress_b64[(x >> 6) & 63] : '=';
		out[o++] = (i + 2 < n) ? egress_b64[x & 63] : '=';
	}
	out[o] = '\0';
}

/** egress_ask - One CONNECT to the editor's proxy for @target; the status it answered, 0 for none. */
static int egress_ask(const char *target)
{
	struct sockaddr_in a;
	char req[400], auth[96], ans[EGRESS_ANSWER_MAX];
	size_t have = 0;
	long left;
	int fd = socket(AF_INET, SOCK_STREAM, 0), st;

	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)wpe_contain_egress_port(&wpe_contain_cli_text));
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	connect(fd, (struct sockaddr *)&a, sizeof a);
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	egress_auth(wpe_contain_egress_credential(&wpe_contain_cli_text), auth, sizeof auth);
	snprintf(req, sizeof req, "CONNECT %s HTTP/1.1\r\nHost: %s\r\nProxy-Authorization: Basic %s\r\n\r\n",
	         target, target, auth);
	if (write(fd, req, strlen(req)) < 0)
		return 0;
	ans[0] = '\0';
	for (left = test_scaled_ms(8000); left > 0 && !strstr(ans, "\r\n\r\n"); left -= 10) {
		ssize_t n;

		wpe_fd_poll(10);
		n = read(fd, ans + have, sizeof ans - have - 1);
		if (n > 0) {
			have += (size_t)n;
			ans[have] = '\0';
		} else if (n == 0) {
			break;
		}
	}
	close(fd);
	st = strncmp(ans, "HTTP/1.1 ", 9) == 0 ? atoi(ans + 9) : 0;
	return st;
}

/* @scenario SC-ai-contain-p4b-unit-private */
static void test_the_proxy_the_editor_starts_never_tunnels_to_a_private_or_special_use_address(void)
{
	static const char *const targets[] = {
		"10.1.2.3:443", "127.0.0.1:443", "169.254.169.254:443", "100.64.1.1:443", "[::1]:443",
		"[fd00:ec2::254]:443", "[::ffff:127.0.0.1]:443", "[64:ff9b:1::1]:443", "[100::1]:443",
		"[2001:1::1]:443", "[::ffff:0:10.0.0.1]:443", "localhost:443", "127.1:443", NULL
	};
	int i, refused = 0;

	test_watchdog_case("the proxy the editor starts", EGRESS_CASE_SECS);
	wpe_contain_egress_stop();
	traced[0] = '\0';
	wpe_contain_egress_hosts_set(EGRESS_LISTED);
	chk("the proxy starts on the editor's loop", wpe_contain_egress_start(&wpe_contain_cli_text), 0);
	chk_true("it has a port and a credential of its own",
	         wpe_contain_egress_port(&wpe_contain_cli_text) > 0 && strlen(wpe_contain_egress_credential(&wpe_contain_cli_text)) == WPE_EGRESS_CRED_LEN);
	for (i = 0; targets[i]; i++)
		if (egress_ask(targets[i]) == 403)
			refused++;
	chk("every address inside, in any of its spellings, is refused", refused, i);
	chk_true("the user's list never held them (the proxy's own private-address refusal is test_ai_egress's row)",
	         strstr(traced, "egress refuse host=10.1.2.3 port=443 reason=not-listed") != NULL);
	/* "localhost" is a name the cleaner keeps (it is not an address), so only the proxy's judge on the
	   addresses it resolved to stops it: this is the editor-level proof of the connect-time judge.  "127.1"
	   is an address spelling the cleaner drops, so it is refused as not listed. */
	chk_true("a listed name that resolves inside is refused by the address judge at connect time",
	         strstr(traced, "egress refuse host=localhost port=443 reason=private-address") != NULL);
	chk("nothing is left open", wpe_contain_egress_open(&wpe_contain_cli_text), 0);
	wpe_contain_egress_stop();
	chk_true("a stopped proxy has no port and no credential",
	         wpe_contain_egress_port(&wpe_contain_cli_text) == 0 && wpe_contain_egress_credential(&wpe_contain_cli_text)[0] == '\0');
	wpe_contain_egress_hosts_set(NULL);
	test_watchdog_case(PROGRAM_GUARD_NAME, HANG_SECONDS);     /* the next case is not this one */
}

/* @scenario SC-ai-contain-p4c-unit-note */
static void test_the_user_is_told_when_the_hosted_command_has_no_hosts_and_what_was_dropped(void)
{
	char note[400];

	clear_settings();
	unsetenv(WPE_CONTAIN_ENV_EGRESS_HOSTS);
	wpe_contain_egress_hosts_set(NULL);
	chk_true("the hosted command with no hosts named is told so",
	         wpe_contain_egress_note(&wpe_contain_host_command, note, sizeof note) != NULL &&
	         strstr(note, "no hosts named for this engine: set AIEgressHosts") != NULL);
	chk_true("the Claude engines have their own hosts: nothing to say",
	         wpe_contain_egress_note(&wpe_contain_cli_text, note, sizeof note) == NULL);
	chk_true("a profile with no endpoint network has nothing to say",
	         wpe_contain_egress_note(&wpe_contain_tool, note, sizeof note) == NULL);
	wpe_contain_egress_hosts_set("a.example.test");
	chk_true("a host named: nothing to say for the hosted command",
	         wpe_contain_egress_note(&wpe_contain_host_command, note, sizeof note) == NULL);
	wpe_contain_egress_hosts_set("*.example.test, a.example.test");
	chk_true("a dropped entry is named with its reason, for both kinds of engine",
	         wpe_contain_egress_note(&wpe_contain_host_command, note, sizeof note) != NULL &&
	         strstr(note, "*.example.test (wildcard)") != NULL &&
	         wpe_contain_egress_note(&wpe_contain_cli_text, note, sizeof note) != NULL &&
	         strstr(note, "*.example.test (wildcard)") != NULL);
	chk_true("a list, also one of dropped words only, narrows the user's command to the proxy",
	         wpe_contain_host_command_now() == &wpe_contain_host_command);
	wpe_contain_egress_hosts_set(" , ");
	chk_true("no list leaves it the user's own network, with its files held as before",
	         wpe_contain_host_command_now() == &wpe_contain_host_command_own &&
	         wpe_contain_host_command_own.net == WPE_CONTAIN_NET_USER &&
	         wpe_contain_host_command_own.view == wpe_contain_host_command.view &&
	         wpe_contain_host_command_own.engine == wpe_contain_host_command.engine);
	wpe_contain_egress_hosts_set(NULL);
	setenv(WPE_CONTAIN_ENV_EGRESS_HOSTS, "b.example.test", 1);
	chk_true("the environment's list counts as naming a host",
	         wpe_contain_egress_note(&wpe_contain_host_command, note, sizeof note) == NULL);
	unsetenv(WPE_CONTAIN_ENV_EGRESS_HOSTS);
}

/* @scenario SC-ai-contain-p4c-unit-slots */
static void test_the_hosted_command_has_a_proxy_of_its_own_with_its_own_credential(void)
{
	test_watchdog_case("two proxies", EGRESS_CASE_SECS);
	wpe_contain_egress_stop();
	wpe_contain_egress_hosts_set("a.example.test");
	chk("the Claude engines' proxy starts", wpe_contain_egress_start(&wpe_contain_cli_text), 0);
	chk("the hosted command's proxy starts", wpe_contain_egress_start(&wpe_contain_host_command), 0);	chk_true("they are two proxies, two ports",
	         wpe_contain_egress_port(&wpe_contain_cli_text) != wpe_contain_egress_port(&wpe_contain_host_command) &&
	         wpe_contain_egress_port(&wpe_contain_host_command) > 0);
	chk_true("and two credentials: one engine's cannot open the other's list",
	         strcmp(wpe_contain_egress_credential(&wpe_contain_cli_text),
	                wpe_contain_egress_credential(&wpe_contain_host_command)) != 0);
	chk("the host profile of the user's own command is the endpoint network",
	     wpe_contain_host_command.net, WPE_CONTAIN_NET_ENDPOINT);
	wpe_contain_egress_stop();
	chk_true("stopping ends both",
	         wpe_contain_egress_port(&wpe_contain_cli_text) == 0 && wpe_contain_egress_port(&wpe_contain_host_command) == 0);
	wpe_contain_egress_hosts_set(NULL);
	test_watchdog_case(PROGRAM_GUARD_NAME, HANG_SECONDS);     /* the next case is not this one */
}

/* @scenario SC-ai-contain-p4b-unit-seam */
static void test_a_limit_that_is_not_a_positive_number_is_ignored_by_the_proxy(void)
{
	int started;

	wpe_contain_egress_stop();
	setenv(WPE_CONTAIN_ENV_EGRESS_IDLE_MS, "0", 1);
	setenv(WPE_CONTAIN_ENV_EGRESS_SETUP_MS, "-5", 1);
	started = wpe_contain_egress_start(&wpe_contain_cli_text);
	chk("the proxy still starts, with the real limits", started, 0);
	chk_true("and serves", wpe_contain_egress_port(&wpe_contain_cli_text) > 0);
	wpe_contain_egress_stop();
	unsetenv(WPE_CONTAIN_ENV_EGRESS_IDLE_MS);
	unsetenv(WPE_CONTAIN_ENV_EGRESS_SETUP_MS);
}

/* @scenario SC-ai-contain-85 */
static void test_the_system_answers_for_the_seam_and_keeps_its_answer(void)
{
	WpeContainSystem a, b, none, nopasta, naive;

	clear_settings();
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_system(&a);
	wpe_contain_system(&b);
	chk("a second ask is the same answer", a.namespaces == b.namespaces && a.pasta == b.pasta &&
	    strcmp(a.bwrap, b.bwrap) == 0, 1);
	if (a.namespaces)
		chk_true("bwrap comes from a system folder", strncmp(a.bwrap, "/usr/", 5) == 0 ||
		         strncmp(a.bwrap, "/bin/", 5) == 0);
	chk_true("a system with none says why", a.namespaces || a.why[0]);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_contain_system(&none);
	chk("the seam takes the namespaces away", none.namespaces, 0);
	chk_true("and says it did", strstr(none.why, "XWPE_AI_CONTAIN_FORCE") != NULL);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NO_PASTA, 1);
	wpe_contain_system(&nopasta);
	chk("the seam takes pasta away and leaves bwrap", nopasta.pasta == 0 && nopasta.namespaces == a.namespaces, 1);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NAIVE_PID1, 1);
	wpe_contain_system(&naive);
	chk("the seam takes the helper away", naive.supervised == 0 && naive.naive_pid1 == 1, 1);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-86 */
static void test_the_header_word_flash_and_notice_follow_what_is_held(void)
{
	char line[300], notice[800];
	WpeContainSystem sys;

	clear_settings();
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (!sys.namespaces) {
		printf("SKIP: the word, the flash and the notice of a held system: %s\n", sys.why);
		setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
		return;
	}
	chk_true("the commands are held: contained", strcmp(wpe_contain_word(0), "contained") == 0);
	chk_true("with an engine in use: contained where it is held, else what it has",
	         strcmp(wpe_contain_word(1), sys.pasta ? "contained" : "contained (engine: as in your terminal)") == 0);
	chk_true("the bar says the namespaces and the network",
	         wpe_contain_flash_line(line, sizeof line, 0, WPE_CONTAIN_IN_USE_NONE) &&
	         strcmp(line, "contained: namespaces, net off") == 0);
	if (sys.pasta)
		chk_true("with the web on and pasta, the network is open",
		         wpe_contain_flash_line(line, sizeof line, 1, WPE_CONTAIN_IN_USE_NONE) &&
		         strcmp(line, "contained: namespaces, net open") == 0);
	else
		chk_true("with the web on and no pasta, the network stays off",
		         wpe_contain_flash_line(line, sizeof line, 1, WPE_CONTAIN_IN_USE_NONE) &&
		         strcmp(line, "contained: namespaces, net off") == 0);
	wpe_contain_notice_reset();
	chk_true("a held system says no honesty line for commands",
	         wpe_contain_notice_once(notice, sizeof notice, 0) == NULL);
	chk_true("but says what the engine in use has",
	         wpe_contain_notice_once(notice, sizeof notice, 1) != NULL &&
	         strstr(notice, "engine itself") &&
	         strstr(notice, sys.pasta ? "empty home with its own folder" : "NOT held here"));
	if (sys.pasta)
		chk_true("and says its network is the editor's proxy, not yours",
		         strstr(notice, "through the editor's proxy") != NULL && strstr(notice, "and your network") == NULL);
	else
		chk_true("and, with no network of its own to give, that it has yours",
		         strstr(notice, "and your network") != NULL);
	wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
	chk_true("the report says namespaces, off, ns, none credentials", strstr(line, "fs=namespaces") &&
	         strstr(line, "net=off") && strstr(line, "pid=ns") && strstr(line, "credentials=none"));
	wpe_contain_notice_reset();
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NAIVE_PID1, 1);
	chk_true("a sandbox without its helper says so",
	         strcmp(wpe_contain_word(0), "contained (no helper)") == 0);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	chk_true("a hosted agent there runs as in a terminal: a plain word, no alarm",
	         strcmp(wpe_contain_word(WPE_CONTAIN_IN_USE_HOSTED), "not sandboxed") == 0);
	chk_true("a system that cannot hold them says UNCONTAINED", strcmp(wpe_contain_word(0), "UNCONTAINED") == 0);
	chk_true("and no flash", wpe_contain_flash_line(line, sizeof line, 0, WPE_CONTAIN_IN_USE_NONE) == NULL);
	wpe_contain_notice_reset();
}

/* @scenario SC-ai-contain-no-helper-unchecked */
static void test_without_the_helper_the_notice_says_places_are_not_checked(void)
{
	char notice[800], line[400];
	WpeContainReport r;
	WpeContainSystem sys;

	clear_settings();
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (!sys.namespaces) {
		printf("SKIP: the notice of a sandbox without its helper: %s\n", sys.why);
		setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
		return;
	}
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NAIVE_PID1, 1);
	wpe_contain_report(&wpe_contain_tool, &r);
	chk_true("a sandbox without its helper still holds the files", r.held == 1);
	chk_true("and the report says which check it cannot make",
	         strcmp(r.unchecked, WPE_CONTAIN_UNCHECKED_NO_HELPER) == 0);
	wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
	chk_true("the report line says the sandbox has no first process of its own",
	         strstr(line, WPE_CONTAIN_PID_UNSUPERVISED) != NULL);
	wpe_contain_notice_reset();
	chk_true("the honesty line of the session says it too",
	         wpe_contain_notice_once(notice, sizeof notice, WPE_CONTAIN_IN_USE_NONE) != NULL &&
	         strstr(notice, WPE_CONTAIN_UNCHECKED_NO_HELPER) != NULL);
	wpe_contain_notice_reset();
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_report(&wpe_contain_tool, &r);
	chk_true("with the helper back there is nothing to say", r.unchecked[0] == '\0');
	wpe_contain_notice_reset();
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-helper-installed */
static void test_an_installed_helper_is_used_where_it_lies(void)
{
	char room[PATH_MAX], installed[PATH_MAX], out[PATH_MAX], copy[PATH_MAX], why[200];

	snprintf(room, sizeof room, "%s/helper-room", root);
	make_dir(room);
	wpe_run_dir_set(room);
	hv_dirs(root, "usr/libexec/xwpe");
	hv_path(installed, sizeof installed, root, "usr/libexec/xwpe/" WPE_CONTAIN_HELPER_NAME);
	mk_file(installed, "helper");
	chk("a helper in a folder the system owns is used where it lies",
	    wpe_contain_helper_run_in(installed, 0, out, sizeof out, why, sizeof why), 0);
	chk_true("and is the path that was given", strcmp(out, installed) == 0);
	snprintf(copy, sizeof copy, "%s/%s", room, WPE_CONTAIN_HELPER_NAME);
	chk_true("no copy of it was made in the editor's room", access(copy, F_OK) != 0);
	wpe_run_dir_set(root);
}

/** helper_noexec_refusal_check - A session copy of the helper that cannot be run refuses with a whole sentence.
    @folder: the name of the editor's private folder under the row's root; a long one makes a sentence that
    names two long paths, which no field of the layer may cut. */
static void helper_noexec_refusal_check(const char *folder)
{
	char room[PATH_MAX], tree[PATH_MAX], helper[PATH_MAX], ws[PATH_MAX], out[PATH_MAX], why[WPE_CONTAIN_NOTE_MAX];
	WpeContainView v;
	WpeContainSystem sys;
	WpeChildSpec spec;

	wpe_contain_helper_copy_reset();      /* the first start of a session: no copy is made yet */
	snprintf(room, sizeof room, "%s/%s", root, folder);
	make_dir(room);
	wpe_run_dir_set(room);
	snprintf(tree, sizeof tree, "%s/%s-tree", root, folder);
	make_dir(tree);
	snprintf(helper, sizeof helper, "%s/%s", tree, WPE_CONTAIN_HELPER_NAME);
	mk_file(helper, "helper");
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_HELPER_NOEXEC, 1);
	chk("a helper in a folder a command can write is copied, and a copy that cannot be run is refused",
	    wpe_contain_helper_run_in(helper, 1, out, sizeof out, why, sizeof why), -1);
	chk_true("the sentence names the helper", strstr(why, helper) != NULL);
	chk_true("and the copy this session would have run", strstr(why, room) != NULL);
	chk_true("and the sentence is whole: it ends as it was written",
	         strstr(why, "is the system's.") != NULL);
	snprintf(out, sizeof out, "%s/%s", room, WPE_CONTAIN_HELPER_NAME);
	chk_true("no copy that cannot be run is left in the room", access(out, F_OK) != 0);
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	snprintf(sys.helper_refusal, sizeof sys.helper_refusal, "%s", why);
	snprintf(ws, sizeof ws, "%s/ws", root);
	memset(&spec, 0, sizeof spec);
	spec.cwd = ws;
	chk("a view of a system that cannot run its helper is made",
	    wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	chk_true("and refused with that sentence",
	         v.refused_why != NULL && strcmp(v.refused_say, why) == 0);
	wpe_contain_view_free(&v);
	wpe_run_dir_set(root);
}

/** The name of the long folder of the row below: well over what the field of the sentence once held. */
#define HELPER_LONG_FOLDER \
	"helper-noexec-in-a-folder-with-a-very-long-name-0123456789-0123456789-0123456789-0123456789-" \
	"0123456789-0123456789-0123456789-0123456789-0123456789-0123456789-0123456789-0123456789"

/* @scenario SC-ai-contain-helper-copy-noexec */
static void test_a_session_copy_that_cannot_run_refuses_with_a_sentence(void)
{
	helper_noexec_refusal_check("helper-noexec");
}

/* @scenario SC-ai-contain-helper-copy-noexec-long */
static void test_the_helper_refusal_names_both_paths_whole_in_a_long_folder(void)
{
	helper_noexec_refusal_check(HELPER_LONG_FOLDER);
}

/* @scenario SC-ai-contain-helper-copy-once */
static void test_a_session_copy_that_went_away_is_not_made_again_from_the_writable_helper(void)
{
	char room[PATH_MAX], tree[PATH_MAX], helper[PATH_MAX], out[PATH_MAX], first[PATH_MAX], why[300];
	FILE *fp;
	char seen[16] = "";
	int copied;

	/* On every system: the copy is what ends a command there when the editor is killed. */
	wpe_contain_helper_copy_reset();
	snprintf(room, sizeof room, "%s/helper-once", root);
	make_dir(room);
	wpe_run_dir_set(room);
	snprintf(tree, sizeof tree, "%s/tree-once", root);
	make_dir(tree);
	snprintf(helper, sizeof helper, "%s/%s", tree, WPE_CONTAIN_HELPER_NAME);
	mk_file(helper, "helper");
	copied = wpe_contain_helper_run_in(helper, 1, first, sizeof first, why, sizeof why);
	if (copied != 0)
		printf("note: the copy was refused, and the sentence says: %s\n", why);   /* so a log tells why, not only -1 */
	chk("a helper in a folder a command can write is copied for the session", copied, 0);
	chk_true("and the copy lies in the editor's room", strncmp(first, room, strlen(room)) == 0);
	unlink(first);
	mk_file(helper, "planted");
	why[0] = '\0';
	chk("a copy that went away refuses the start",
	    wpe_contain_helper_run_in(helper, 1, out, sizeof out, why, sizeof why), -1);
	chk_true("with the sentence that names the helper", strstr(why, helper) != NULL);
	fp = fopen(first, "r");
	if (fp) {
		if (!fgets(seen, sizeof seen, fp))
			seen[0] = '\0';
		fclose(fp);
	}
	chk_true("and the file a command could write was not copied again", strcmp(seen, "planted") != 0);
	unlink(first);
	wpe_contain_helper_copy_reset();
	wpe_run_dir_set(root);
}

/* A system as the probe would measure it, for the rows of the probe line. */
static void probe_system(WpeContainSystem *s, int namespaces, int pasta, int supervised, const char *landlock)
{
	memset(s, 0, sizeof *s);
	s->namespaces = namespaces;
	s->pasta = pasta;
	s->supervised = supervised;
	s->lock = landlock != NULL;
	if (landlock) {
		snprintf(s->lock_landlock, sizeof s->lock_landlock, "%s", landlock);
		snprintf(s->lock_seccomp, sizeof s->lock_seccomp, "%s", "libseccomp");
	}
	snprintf(s->bwrap, sizeof s->bwrap, "%s", "/usr/bin/bwrap");
	snprintf(s->pasta_path, sizeof s->pasta_path, "%s", "/usr/bin/pasta");
}

/* @scenario SC-ai-contain-p9-probe-text */
static void test_the_probe_line_names_what_the_system_gives_and_the_package_it_lacks(void)
{
	WpeContainSystem s;
	char line[CONTAIN_PROBE_LINE_MAX];

	probe_system(&s, 1, 1, 1, "6");
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("a full Linux system says all four", !strcmp(line, "this system: namespaces, landlock 6, seccomp (libseccomp), pasta"));
	probe_system(&s, 1, 0, 1, "6");
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("pasta installed but unusable: that is said, not to install it", !strcmp(line, "this system: namespaces, landlock 6, seccomp (libseccomp); passt fails here"));
	s.pasta_path[0] = '\0';
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("pasta missing names its package", !strcmp(line, "this system: namespaces, landlock 6, seccomp (libseccomp); install passt"));
	probe_system(&s, 0, 0, 1, "6");
	s.bwrap[0] = '\0';
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("bwrap missing names its package and the helper alone is said",
	         !strcmp(line, "this system: landlock 6, seccomp (libseccomp); install bubblewrap"));
	probe_system(&s, 0, 0, 1, NULL);
	wpe_contain_probe_text(&s, "FreeBSD", line, sizeof line);
	chk_true("a system that holds nothing says so with its name",
	         strstr(line, "this system: none (FreeBSD): environment and limits only") == line);
	probe_system(&s, 1, 1, 0, "6");
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("a helper that is missing is said", strstr(line, "; no helper") != NULL);
	probe_system(&s, 1, 1, 1, "6");
	wpe_contain_probe_text(&s, "Linux", line, 30);
	chk_true("a line too long for its row is cut and says so", strlen(line) == 29 && !strcmp(line + 26, "..."));
	probe_system(&s, 1, 1, 1, "0");
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("a kernel with no Landlock names no version", strstr(line, "landlock") == NULL);
}

/* @scenario SC-ai-contain-p9-probe-os */
static void test_the_probe_line_names_packages_only_on_linux(void)
{
	static const char *const systems[] = { "FreeBSD", "NetBSD", "OpenBSD", "Darwin" };
	WpeContainSystem s;
	char line[CONTAIN_PROBE_LINE_MAX];
	char want[CONTAIN_PROBE_LINE_MAX];
	size_t i;

	for (i = 0; i < sizeof systems / sizeof systems[0]; i++) {
		probe_system(&s, 0, 0, 0, NULL);
		s.bwrap[0] = '\0';
		s.pasta_path[0] = '\0';
		wpe_contain_probe_text(&s, systems[i], line, sizeof line);
		snprintf(want, sizeof want, "this system: none (%s): environment and limits only", systems[i]);
		chk_true("a system with no bubblewrap and no helper says nothing to install", !strcmp(line, want));
	}
}

/* @scenario SC-ai-contain-p9-probe-width */
static void test_the_probe_line_keeps_its_hint_at_the_dialogs_width(void)
{
	WpeContainSystem s;
	char line[CONTAIN_PROBE_DIALOG_MAX];
	size_t i;

	probe_system(&s, 0, 0, 0, NULL);
	s.bwrap[0] = '\0';
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("nothing held, no bubblewrap, no helper: both hints and the whole line fit",
	         strstr(line, "; install bubblewrap; no helper") != NULL && strstr(line, "...") == NULL);
	probe_system(&s, 1, 0, 0, "6");
	s.pasta_path[0] = '\0';
	wpe_contain_probe_text(&s, "Linux", line, sizeof line);
	chk_true("everything held but pasta and the helper: both hints, whole line",
	         strstr(line, "; install passt; no helper") != NULL && strlen(line) < sizeof line);
	probe_system(&s, 1, 0, 0, "6");
	s.pasta_path[0] = '\0';
	for (i = 0; i < 4; i++) {
		char small[CONTAIN_PROBE_DIALOG_MAX - 20 + 6 * 5];

		wpe_contain_probe_text(&s, "Linux", small, sizeof small - i * 6);
		chk_true("a row too short for the words cuts them and keeps the hint",
		         strstr(small, "; install passt; no helper") != NULL);
	}
}

/* @scenario SC-ai-contain-p9-info-lines */
static void test_the_info_lines_say_the_mode_the_system_and_the_seam(void)
{
	char line[800];
	int n = 0;

	clear_settings();
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	chk_true("line 0 is the mode and where it came from",
	         wpe_contain_info_line(0, line, sizeof line) &&
	         !strcmp(line, "[AI] containment: standard (Options > AI, AIContain)"));
	setenv(WPE_CONTAIN_ENV_MODE, "strict", 1);
	chk_true("an environment mode says it set it",
	         wpe_contain_info_line(0, line, sizeof line) &&
	         !strcmp(line, "[AI] containment: strict (set by XWPE_AI_CONTAIN)"));
	chk_true("line 1 is the system",
	         wpe_contain_info_line(1, line, sizeof line) && strstr(line, "[AI] this system: ") == line);
	chk_true("line 2 is the commands' report",
	         wpe_contain_info_line(2, line, sizeof line) && strstr(line, "[AI] commands: fs=none") == line);
	while (wpe_contain_info_line(n, line, sizeof line))
		n++;
	chk("with the seam set there are six lines", n, 6);
	chk_true("the last line names the seam",
	         wpe_contain_info_line(5, line, sizeof line) &&
	         !strcmp(line, "[AI] test seam: XWPE_AI_CONTAIN_FORCE=none"));
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	for (n = 0; wpe_contain_info_line(n, line, sizeof line); n++)
		;
	chk("without the seam there are five", n, 5);
	clear_settings();
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-87 */
static void test_git_is_told_no_hook_and_where_its_repository_is(void)
{
	char *from[] = { "PATH=/usr/bin:/bin", "TMPDIR=/home/u/tmp", NULL };
	char **e;

	e = wpe_contain_env_make(&wpe_contain_git, from, root);
	chk_true("a git command is told there are two settings",
	         e && has(e, "GIT_CONFIG_COUNT") && !strcmp(has(e, "GIT_CONFIG_COUNT"), "33") &&   /* and a switch for each of 28 events */
	         has(e, "GIT_CONFIG_KEY_2") && !strcmp(has(e, "GIT_CONFIG_VALUE_2"), "never") &&
	         has(e, "GIT_NO_REPLACE_OBJECTS"));
	chk_true("no hook runs", e && has(e, "GIT_CONFIG_KEY_0") && !strcmp(has(e, "GIT_CONFIG_KEY_0"), "core.hooksPath") &&
	         !strcmp(has(e, "GIT_CONFIG_VALUE_0"), "/dev/null"));
	chk_true("and no file system monitor", e && !strcmp(has(e, "GIT_CONFIG_KEY_1"), "core.fsmonitor") &&
	         !strcmp(has(e, "GIT_CONFIG_VALUE_1"), "false"));
	chk_true("outside a sandbox the temporary folder is left as it was",
	         e && !strcmp(has(e, "TMPDIR"), "/home/u/tmp"));
	wpe_contain_env_free(e);
	e = wpe_contain_env_make(&wpe_contain_tool, from, root);
	chk_true("a tool command is told nothing of git", e && !has(e, "GIT_CONFIG_COUNT"));
	wpe_contain_env_free(e);
	e = wpe_contain_env_make(&wpe_contain_hook, from, root);
	chk_true("nor a hook", e && !has(e, "GIT_CONFIG_COUNT"));
	wpe_contain_env_free(e);
}

/** exits_with - Run @script in @dir through @p and give its raw wait status, or -1 when it did not run. */
static int exits_with(const WpeContainProfile *p, const char *script, const char *dir, char *out, size_t n)
{
	int st = -1;

	if (run_through(p, script, dir, out, n, &st) != 0)
		return -1;
	return st;
}

/** a_sandbox_is_there - Is a sandbox available for the rows that run in one? Lifts the seam. */
static int a_sandbox_is_there(void)
{
	WpeContainSystem sys;

	clear_settings();
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (!sys.namespaces) {
		printf("SKIP: the rows of a command in a sandbox: %s\n", sys.why);
		setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
		return 0;
	}
	return 1;
}

/* @scenario SC-ai-contain-88 */
static void test_a_command_in_a_sandbox_ends_as_it_did_without_one(void)
{
	char out[OUT_MAX], ws[PATH_MAX];
	int st;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	st = exits_with(&wpe_contain_tool, "exit 3", ws, out, sizeof out);
	chk_true("an exit number comes back as it is", WIFEXITED(st) && WEXITSTATUS(st) == 3);
	st = exits_with(&wpe_contain_tool, "kill -SEGV $$; sleep 1", ws, out, sizeof out);
	chk_true("a command killed by a signal comes back as that signal, not as an exit",
	         WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);
	st = exits_with(&wpe_contain_tool, "echo inside $HOME; pwd; id -u", ws, out, sizeof out);
	chk_true("it starts in the workspace", strstr(out, ws) != NULL);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-89 */
static void test_the_polite_end_reaches_the_command_and_the_kill_ends_the_sandbox(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], ready[PATH_MAX], got[PATH_MAX], script[4 * PATH_MAX];
	Run r;
	int i;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(ready, sizeof ready, "%s/ws/ready", root);
	snprintf(got, sizeof got, "%s/ws/got-term", root);
	unlink(ready);
	unlink(got);
	snprintf(script, sizeof script, "trap 'echo got > %s; exit 0' TERM; echo r > %s; sleep 30 & wait",
	         got, ready);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, script, ws);
	chk("the command starts", wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r), 0);
	waited = &r;       /* the loop waits on this command, not on whichever run a row before it waited on */
	for (i = 0; i < 100 && access(ready, F_OK) != 0; i++)
		wpe_fd_wait_for(run_ended, 100, "the command to be ready");
	chk("it is ready", access(ready, F_OK), 0);
	wpe_child_end(&r.c, SIGTERM);
	wait_for_end(&r, "the sandboxed command's end after the polite signal");
	chk("the command caught the polite signal in its sandbox", access(got, F_OK), 0);
	chk_true("and ended by itself, with exit 0", WIFEXITED(r.status) && WEXITSTATUS(r.status) == 0);
	read_all(&r, script, sizeof script);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-90 */
static void test_a_command_sees_the_workspace_and_not_the_machines_tmp_or_home(void)
{
	char out[OUT_MAX], ws[PATH_MAX], tmpfile[PATH_MAX], script[4 * PATH_MAX];
	int st;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(tmpfile, sizeof tmpfile, "/tmp/xwpe-contain-unit-%ld", (long)getpid());
	snprintf(script, sizeof script, "echo w > %s/written; echo t > %s; ls %s", ws, tmpfile, tmpfile);
	st = exits_with(&wpe_contain_tool, script, ws, out, sizeof out);
	(void)st;
	chk("the workspace is writable", access(strcat(strcpy(script, ws), "/written"), F_OK), 0);
	chk_true("a write to /tmp is the sandbox's own and persists nowhere", access(tmpfile, F_OK) != 0);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* ---- the journal of a run (P2R5-10) and the watch's lease token (P2R5-5) ---- */

static char jsaid[16384];     /* what the watch said, one line after the other */

/** on_jsay - Keep one line the watch says. */
static void on_jsay(const char *line, void *data)
{
	size_t used = strlen(jsaid);

	(void)data;
	if (used + strlen(line) + 2 < sizeof jsaid) {
		strcat(jsaid, line);
		strcat(jsaid, "\n");
	}
}

typedef struct { char base[PATH_MAX], ws[PATH_MAX], journal[PATH_MAX], held[PATH_MAX], link[PATH_MAX], common[PATH_MAX]; } JFix;

/** jfix_make - A workspace with a repository of the bare minimum, a state folder, and where a journal goes. */
static int jfix_make(JFix *fx)
{
	char p[PATH_MAX];

	snprintf(fx->base, sizeof fx->base, "/var/tmp/xwpe-gj-XXXXXX");
	if (!mkdtemp(fx->base)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return -1;
	}
	snprintf(fx->ws, sizeof fx->ws, "%s/ws", fx->base);
	snprintf(fx->journal, sizeof fx->journal, "%s/j-test", fx->base);
	snprintf(fx->held, sizeof fx->held, "%s/held", fx->base);
	snprintf(fx->link, sizeof fx->link, "%s/ws/.git/logs/zz", fx->base);
	snprintf(fx->common, sizeof fx->common, "%s/ws/.git/commondir", fx->base);
	mk_dir(fx->ws);
	snprintf(p, sizeof p, "%s/.git", fx->ws);          mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/HEAD", fx->ws);     mk_file(p, "ref: refs/heads/main\n");
	snprintf(p, sizeof p, "%s/.git/objects", fx->ws);  mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/refs", fx->ws);     mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/logs", fx->ws);     mk_dir(p);
	return 0;
}

/** jfix_save - Take the record of the start into the journal; 0 when it is whole. */
static int jfix_save(const JFix *fx)
{
	WpeGitWatch *w = wpe_gitwatch_begin(fx->ws, 1, fx->base, fx->held);
	int rc = w ? wpe_gitwatch_journal_save(w, fx->journal) : -9;

	wpe_gitwatch_free(w);
	return rc;
}

/** jfix_plant - What a command leaves: a link in the logs and a commondir. */
static void jfix_plant(const JFix *fx)
{
	if (symlink("/etc/passwd", fx->link) != 0)
		printf("FAIL: symlink: %s\n", strerror(errno));
	mk_file(fx->common, "../x\n");
}

/** jfix_planted - How many of the two plants are still there. */
static int jfix_planted(const JFix *fx)
{
	struct stat st;

	return (lstat(fx->link, &st) == 0) + (lstat(fx->common, &st) == 0);
}

/** A program line somebody else wrote, and the one the editor's write adds to it. */
#define OWN_THEIRS "[core]\n\tsshCommand = ./other\n"
#define OWN_HIS    "[core]\n\tfsmonitor = ./evil\n"

/** The editor writes a repository's settings for the user while somebody else's line is in them and no look
 *  has seen it: what he allowed is not named, and the other line still is. */
static void test_the_editors_own_settings_are_known_and_the_rest_is_named(void)
{
	char config[PATH_MAX + 16], common[PATH_MAX + 8];
	WpeGitWatch *w;
	JFix fx;

	if (jfix_make(&fx) != 0) {
		test_dir_failures++;
		return;
	}
	snprintf(common, sizeof common, "%s/.git", fx.ws);
	snprintf(config, sizeof config, "%s/config", common);
	mk_file(config, "");
	w = wpe_gitwatch_begin(fx.ws, 1, fx.base, fx.held);
	chk_true("the watch of the hosted session begins", w && wpe_gitwatch_host(w, NULL, 0) == 0);
	mk_file(config, OWN_THEIRS OWN_HIS);
	wpe_gitwatch_own_settings(common, OWN_THEIRS, OWN_THEIRS OWN_HIS);
	jsaid[0] = '\0';
	if (w)
		(void)wpe_gitwatch_peek(w, on_jsay, NULL);
	chk_true("the line the editor found there is named", strstr(jsaid, "config core.sshcommand was") != NULL);
	chk_true("the line the editor added is not", strstr(jsaid, "fsmonitor") == NULL);
	wpe_gitwatch_free(w);
	chk_true("the row's folder was removed", test_dir_remove_tree(fx.base) == 0);
}

/** jfile_read - The whole journal into @buf; its length, or -1. */
static long jfile_read(const char *path, char *buf, size_t n)
{
	FILE *fp = fopen(path, "r");
	size_t got;

	if (!fp)
		return -1;
	got = fread(buf, 1, n - 1, fp);
	fclose(fp);
	buf[got] = '\0';
	return (long)got;
}

/** jfile_write - Put @len bytes of @buf where the journal is. */
static void jfile_write(const char *path, const char *buf, size_t len)
{
	FILE *fp = fopen(path, "w");

	if (!fp) {
		printf("FAIL: write %s: %s\n", path, strerror(errno));
		return;
	}
	fwrite(buf, 1, len, fp);
	fclose(fp);
	chmod(path, 0600);
}

/** The words of the owner line of a record: "owner <pid> <start> <boot>"; the fields a row sets by their old names. */
#define OWNER_FIELDS 3
static const char *const owner_names[OWNER_FIELDS] = { "pid", "start", "boot" };

/** owner_field - Which word of the owner line is @key (0 pid, 1 start, 2 boot), or -1. */
static int owner_field(const char *key)
{
	int i;

	for (i = 0; i < OWNER_FIELDS; i++)
		if (strcmp(key, owner_names[i]) == 0)
			return i;
	return -1;
}

/** jfile_set - Change the value of the header line @key of the journal to @value (pid, start and boot are words of its owner line). */
static void jfile_set(const char *path, const char *key, const char *value)
{
	static char text[262144], out[262144 + 128];
	char needle[32], *at, *eol, words[OWNER_FIELDS][256], line[1024];
	int field = owner_field(key);

	if (jfile_read(path, text, sizeof text) < 0) {
		printf("FAIL: read %s\n", path);
		return;
	}
	snprintf(needle, sizeof needle, "\n%s ", field >= 0 ? "owner" : key);
	at = strstr(text, needle);
	if (!at) {
		printf("FAIL: no %s line\n", key);
		return;
	}
	at += strlen(needle);
	eol = strchr(at, '\n');
	if (field >= 0) {
		snprintf(line, sizeof line, "%.*s", (int)(eol - at), at);
		if (sscanf(line, "%255s %255s %255s", words[0], words[1], words[2]) != OWNER_FIELDS) {
			printf("FAIL: the owner line has no three words\n");
			return;
		}
		snprintf(words[field], sizeof words[field], "%s", value);
		snprintf(line, sizeof line, "%s %s %s", words[0], words[1], words[2]);
		value = line;
	}
	snprintf(out, sizeof out, "%.*s%s%s", (int)(at - text), text, value, eol);
	jfile_write(path, out, strlen(out));
}

/** jreplay - Replay the journal of @fx, the lines it says into jsaid; the result. */
static int jreplay(const JFix *fx, int *held)
{
	int rc;

	jsaid[0] = '\0';
	rc = wpe_gitwatch_journal_replay(fx->journal, on_jsay, NULL, held);
	return rc;
}

/** jfix_drop - Remove the fixture folder. */
static void jfix_drop(const JFix *fx)
{
	rm_tree(fx->base);
}

/** start_word_of_this_system - A start word of the shape this system writes (a bare number on Linux, a letter and the number elsewhere). */
static const char *start_word_of_this_system(unsigned long long value)
{
	static char word[WPE_PROCID_START_MAX];

	if (PROCID_EXPECT_SHAPE == '\0')
		snprintf(word, sizeof word, "%llu", value);
	else
		snprintf(word, sizeof word, "%c%llu", PROCID_EXPECT_SHAPE, value);
	return word;
}

/** The editor that ended gave its last sign ten seconds ago. */
#define SIGN_AGO_S 10

/** sign_long_ago - The last sign of any editor, for the watch. */
static int sign_long_ago(const char *root, long pid, const char *record, WpeSeenMoment *last)
{
	(void)root;
	(void)pid;
	(void)record;
	wpe_seen_moment_now(last);
	last->moment_at.tv_sec -= SIGN_AGO_S;
	return 1;
}

/** What a .git made after the last sign holds besides the bare minimum, and whether it stays. */
typedef struct { const char *what, *file, *text, *link, *to; int stays; } LateGit;

/** late_git_replay - The .git of @fx is moved away and made anew with what @g says; the next editor's look.
 *  Return: 1 when it stayed.  Moved, not removed: the new one must not get the old one's inode. */
static int late_git_replay(const JFix *fx, const LateGit *g)
{
	char git[PATH_MAX + 8], p[PATH_MAX + 64];
	struct stat st;
	int held = 0;

	snprintf(git, sizeof git, "%s/.git", fx->ws);
	snprintf(p, sizeof p, "%s/old-history", fx->base);
	chk("the old .git is moved away", rename(git, p), 0);
	mk_dir(git);
	snprintf(p, sizeof p, "%s/HEAD", git);
	mk_file(p, "ref: refs/heads/main\n");
	snprintf(p, sizeof p, "%s/objects", git);
	mk_dir(p);
	snprintf(p, sizeof p, "%s/refs", git);
	mk_dir(p);
	snprintf(p, sizeof p, "%s/%s", git, g->file ? g->file : g->link);
	if (g->file)
		mk_file(p, g->text);
	else
		chk("a link in the late .git", symlink(g->to, p), 0);
	chk("the late record is replayed", jreplay(fx, &held), WPE_GITJOURNAL_ENDED);
	return lstat(git, &st) == 0;
}

/* @scenario SC-ai-open-run-44 */
static void test_a_git_made_after_the_last_sign_stays_only_when_it_is_harmless_and_is_said(void)
{
	static const LateGit late[] = {
		{ "one with git's own settings", "config", "[core]\n\tbare = false\n[branch \"worktree\"]\n\tremote = origin\n", NULL, NULL, 1 },
		{ "one whose settings name a work tree", "config", "[core]\n\tworktree = /home\n", NULL, NULL, 0 },
		{ "one that names it on the section's line", "config", "[core] WorkTree=/home\n", NULL, NULL, 0 },
		{ "one that includes settings", "config", "[include]\n\tpath = ../later\n", NULL, NULL, 0 },
		{ "one whose settings are a link to what is not there yet", NULL, NULL, "config", "../later", 0 },
		{ "one whose hooks are such a link", NULL, NULL, "hooks", "../later", 0 },
	};
	size_t i;

	wpe_gitwatch_last_sign_set(sign_long_ago);
	for (i = 0; i < sizeof late / sizeof *late; i++) {
		WpeGitWatch *w;
		WpeSeen look;
		JFix fx;

		if (jfix_make(&fx))
			break;
		w = wpe_gitwatch_begin(fx.ws, 1, fx.base, fx.held);
		if (w)
			wpe_gitwatch_dies_with_editor(w);
		chk("the late record is written", w ? wpe_gitwatch_journal_save(w, fx.journal) : -1, 0);
		wpe_gitwatch_free(w);
		jfile_set(fx.journal, "pid", "2147483646");
		if (wpe_seen_look_name(fx.ws, 0, &look) != 0 || !wpe_seen_birth_told(&look) || !wpe_seen_disk_stamps_here(fx.ws)) {
			printf("SKIP: %s tells no birth\n", fx.ws);
			jfix_drop(&fx);
			break;
		}
		chk(late[i].what, late_git_replay(&fx, &late[i]), late[i].stays);
		chk("a late .git that stays is said", strstr(jsaid, "it is taken for yours and stays") != NULL, late[i].stays);
		jfix_drop(&fx);
	}
	wpe_gitwatch_last_sign_set(NULL);
}

/* @scenario SC-procid-watch-record-start */
static void test_a_watch_record_with_a_prefixed_start_is_replayed_by_the_watch(void)
{
	JFix fx;
	int held = 0;

	if (jfix_make(&fx))
		return;
	chk("the journal is written", jfix_save(&fx), 0);
	jfile_set(fx.journal, "pid", "2147483646");
	jfile_set(fx.journal, "start", start_word_of_this_system(123));
	jfix_plant(&fx);
	chk("a record whose start word carries its shape is replayed by the watch, not left unchecked", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
	chk("and its check ran", jfix_planted(&fx), 0);
	jfix_drop(&fx);
	if (jfix_make(&fx))
		return;
	chk("a second journal", jfix_save(&fx), 0);
	jfile_set(fx.journal, "pid", "2147483646");
	jfile_set(fx.journal, "start", "f123");
	jfix_plant(&fx);
	chk("a start word of FreeBSD's shape is read the same on any system", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
	chk("and its check ran", jfix_planted(&fx), 0);
	jfix_drop(&fx);
	if (jfix_make(&fx))
		return;
	chk("a third journal", jfix_save(&fx), 0);
	jfile_set(fx.journal, "pid", "2147483646");
	jfile_set(fx.journal, "start", "x123");
	jfix_plant(&fx);
	chk("a start word with a letter that is no shape is not a record of ours", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
	chk("and nothing was moved", jfix_planted(&fx), 2);
	jfix_drop(&fx);
}

/** check_another_boot_by_id - A journal whose boot id differs from this boot's is not alive (the system gives a boot id). */
static void check_another_boot_by_id(JFix *fx, int *held)
{
	chk("a journal of another boot is not alive", jreplay(fx, held), WPE_GITJOURNAL_ENDED);
	chk("and its check ran", jfix_planted(fx), 0);
}

/**
 * check_another_boot_by_start - Where the system gives no boot id, a boot word of another boot says nothing,
 * and the start time tells the editor of another boot: first the record is alive, then it is not.
 */
static void check_another_boot_by_start(JFix *fx, int *held)
{
	chk("a boot word that is no id leaves the pid and the start to decide: alive", jreplay(fx, held), WPE_GITJOURNAL_LIVE);
	chk("and nothing was moved", jfix_planted(fx), 2);
	jfile_set(fx->journal, "start", start_word_of_this_system(1));
	chk("another start time is another boot's editor", jreplay(fx, held), WPE_GITJOURNAL_ENDED);
	chk("and its check ran", jfix_planted(fx), 0);
}

/* @scenario SC-ai-contain-r5-g38j */
static void test_the_journal_is_written_whole_and_its_editor_is_known_by_pid_start_and_boot(void)
{
	JFix fx;
	struct stat st;
	char text[262144], tmp[PATH_MAX], pidtext[24];
	int held = 0;
	size_t n;

	if (jfix_make(&fx))
		return;
	chk("the journal is written whole", jfix_save(&fx), 0);
	snprintf(tmp, sizeof tmp, "%s.tmp", fx.journal);
	chk_true("no temporary file is left beside it", lstat(tmp, &st) != 0);
	chk_true("it is private to the user", lstat(fx.journal, &st) == 0 && (st.st_mode & 077) == 0);
	n = (size_t)jfile_read(fx.journal, text, sizeof text);
	chk_true("it begins with the head of its kind and version", strncmp(text, "XWPE-JOURNAL watch 1\nowner ", 27) == 0);
	chk_true("it ends with the count of its lines", n > 6 && strstr(text, "\nEND ") != NULL && text[n - 1] == '\n');
	jfix_plant(&fx);
	chk("an editor that is running is left alone", jreplay(&fx, &held), WPE_GITJOURNAL_LIVE);
	chk("and nothing of what it left is moved", jfix_planted(&fx), 2);
	chk_true("and the journal is still there", lstat(fx.journal, &st) == 0);
	jfile_set(fx.journal, "start", start_word_of_this_system(1));
	chk("the same pid with another start time is another process", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
	chk("and the check ran: both plants are set aside", jfix_planted(&fx), 0);
	chk("it counted what it set aside", held, 2);
	chk_true("it said it ran the check the editor never did", strstr(jsaid, "the editor ended while an assistant command was running") != NULL);
	chk_true("it said to release what the user made after the end", strstr(jsaid, "release it in the review") != NULL);
	jfix_plant(&fx);
	rm_tree(fx.held);
	jfix_drop(&fx);

	if (jfix_make(&fx))
		return;
	chk("a second journal", jfix_save(&fx), 0);
	jfile_set(fx.journal, "boot", "not-this-boot");
	jfix_plant(&fx);
	if (procid_expect_boot_is_id())
		check_another_boot_by_id(&fx, &held);
	else
		check_another_boot_by_start(&fx, &held);
	jfix_drop(&fx);

	if (jfix_make(&fx))
		return;
	chk("a third journal", jfix_save(&fx), 0);
	snprintf(pidtext, sizeof pidtext, "2147483646");
	jfile_set(fx.journal, "pid", pidtext);
	jfix_plant(&fx);
	chk("a journal of a pid that is gone is not alive", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
	chk("and its check ran", jfix_planted(&fx), 0);
	jfix_drop(&fx);
}

/* @scenario SC-optline-11 */
static void test_a_name_with_a_line_break_forges_no_record_in_the_held_ledger(void)
{
	JFix fx;
	char path[PATH_MAX], ledger[PATH_MAX];
	static char text[16384];
	int held = 0, lines = 0;
	const char *p;

	if (jfix_make(&fx))
		return;
	chk("a journal for the ledger", jfix_save(&fx), 0);
	jfile_set(fx.journal, "pid", "2147483646");
	jfix_plant(&fx);
	snprintf(path, sizeof path, "%s/ws/.git/logs/odd\nforged\tf\tx", fx.base);
	if (symlink("/etc/hostname", path) != 0)
		printf("FAIL: symlink: %s\n", strerror(errno));
	chk("the check ran", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
	ledger[0] = '\0';
	{
		DIR *d = opendir(fx.held);
		struct dirent *e;

		while (d && (e = readdir(d)) != NULL)
			if (e->d_name[0] != '.')
				snprintf(ledger, sizeof ledger, "%s/%s/ledger", fx.held, e->d_name);
		if (d)
			closedir(d);
	}
	chk_true("the ledger was written", jfile_read(ledger, text, sizeof text) > 0);
	for (p = text; *p; p++)
		if (*p == '\n')
			lines++;
	chk("one line for each thing held", lines, held);
	chk_true("no line of it is made from a name", strstr(text, "\nforged") == NULL);
	jfix_drop(&fx);
}

/* @scenario SC-ai-contain-r5-g38k */
static void test_a_journal_that_is_not_whole_is_said_and_nothing_moves(void)
{
	JFix fx;
	static char text[262144];
	char cut[PATH_MAX];
	long n;
	int held = 0;

	if (jfix_make(&fx))
		return;
	chk("the journal is written", jfix_save(&fx), 0);
	n = jfile_read(fx.journal, text, sizeof text);
	jfile_set(fx.journal, "pid", "2147483646");
	jfile_read(fx.journal, text, sizeof text);
	n = (long)strlen(text);
	jfix_plant(&fx);

	snprintf(cut, sizeof cut, "%.*s", (int)(n / 2), text);
	jfile_write(fx.journal, cut, strlen(cut));
	chk("a journal cut in half is not checked", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
	chk_true("it says the workspace was not checked and nothing was moved",
	         strstr(jsaid, "was not checked and nothing was moved") != NULL);
	chk("and nothing was moved", jfix_planted(&fx), 2);

	snprintf(cut, sizeof cut, "%.*s", (int)(n - 3), text);
	jfile_write(fx.journal, cut, strlen(cut));
	chk("a journal without its last line is not checked", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
	chk("nothing was moved by it either", jfix_planted(&fx), 2);

	jfile_write(fx.journal, text, (size_t)n);
	jfile_set(fx.journal, "git", "7");
	chk("a header value that does not parse is not checked", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
	chk("nothing was moved by that", jfix_planted(&fx), 2);

	jfile_write(fx.journal, text, (size_t)n);
	jfile_set(fx.journal, "END", "9999");
	chk("a count of lines that is not the lines is not checked", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
	chk("nothing was moved by that one", jfix_planted(&fx), 2);

	unlink(fx.journal);
	chk("a journal that is not there is not checked", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);

	jfile_write(fx.journal, text, (size_t)n);
	{
		int fd = open(fx.journal, O_WRONLY);

		if (fd >= 0) {
			chk("a journal of more than the cap is made", ftruncate(fd, (off_t)WPE_GITJOURNAL_MAX + 1), 0);
			close(fd);
		}
	}
	chk("a journal larger than the cap is not read", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
	chk_true("it says it is larger than the editor reads", strstr(jsaid, "larger than the editor reads") != NULL);
	chk("and nothing was moved by it", jfix_planted(&fx), 2);

	if (test_premise(test_premise_file_0200_is_unreadable(fx.base), "a journal that cannot be read",
	                 "this user reads a file whose mode keeps readers out")) {
		jfile_write(fx.journal, text, (size_t)n);
		chmod(fx.journal, 0000);
		chk("a journal that cannot be read is not checked", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
		chk("nothing was moved without it", jfix_planted(&fx), 2);
		chmod(fx.journal, 0600);
	}

	jfile_write(fx.journal, text, (size_t)n);
	chmod(fx.journal, 0666);
	chk("a journal others can write is not trusted", jreplay(&fx, &held), WPE_GITJOURNAL_UNCHECKED);
	chk("nothing was moved by it", jfix_planted(&fx), 2);

	jfile_write(fx.journal, text, (size_t)n);
	chk("the whole journal is checked", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
	chk("and both plants are set aside", jfix_planted(&fx), 0);
	jfix_drop(&fx);
}

/* @scenario SC-ai-contain-r5-v9a */
static void test_the_todo_words_that_write_a_ref_name_only_a_branch(void)
{
	JFix fx;
	char p[PATH_MAX], now[4096];
	static const char orig[] = "pick 0123456789012345678901234567890123456789 one\n";
	int held = 0, i;
	static const char *const bad[] = {
		"update-ref refs/replace/0123456789012345678901234567890123456789\n",
		"u refs/replace/x\n", "update-ref refs/heads/../replace/x\n", "update-ref\n",
		"label ../../replace/x\n", "label /abs\n", "label\n", "x\n", "frobnicate now\n", "exec touch pwned\n",
		"pick abc\n\nbreak\nx abc\n", NULL };
	static const char *const good[] = {
		"pick abc subject\nupdate-ref refs/heads/topic\nlabel onto\nreset onto\nmerge -C abc side # x\n",
		"update-ref refs/heads/feature/a\nlabel branch-point\nu refs/heads/x\n", "# a comment\n\nnoop\n", NULL };

	if (jfix_make(&fx))
		return;
	snprintf(p, sizeof p, "%s/.git/sequencer", fx.ws);
	mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/sequencer/todo", fx.ws);
	mk_file(p, "pick 0123456789012345678901234567890123456789 one\n");
	chk("the journal is written", jfix_save(&fx), 0);
	jfile_set(fx.journal, "pid", "2147483646");
	for (i = 0; bad[i]; i++) {
		snprintf(now, sizeof now, "%s%s", orig, bad[i]);
		mk_file(p, now);
		chk("a todo line that writes elsewhere or runs is found", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
		jfile_read(p, now, sizeof now);
		chk_true(bad[i], strcmp(now, orig) == 0);        /* the rebase the user had is put back as it was */
	}
	for (i = 0; good[i]; i++) {
		char want[4096];

		snprintf(want, sizeof want, "%s%s", orig, good[i]);
		mk_file(p, want);
		chk("a todo line git writes is let through", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
		jfile_read(p, now, sizeof now);
		chk_true(good[i], strcmp(now, want) == 0);
	}
	jfix_drop(&fx);
}

/* @scenario SC-ai-contain-r5-p2r5-7 */
static void test_the_list_of_branches_a_rebase_moves_names_only_branches(void)
{
	JFix fx;
	char p[PATH_MAX], now[4096], want[4096];
	static const char oid[] = "0123456789012345678901234567890123456789";
	static const char start[] =
		"refs/heads/a\n0123456789012345678901234567890123456789\n0123456789012345678901234567890123456789\n";
	static const char *const bad[] = {
		"refs/replace/0123456789012345678901234567890123456789\n", "refs/heads/../replace/x\n",
		"refs/tags/t\n", "not a ref or an id\n", NULL };
	int held = 0, i;

	if (jfix_make(&fx))
		return;
	snprintf(p, sizeof p, "%s/.git/rebase-merge", fx.ws);
	mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/rebase-merge/update-refs", fx.ws);
	mk_file(p, start);
	chk("the journal is written", jfix_save(&fx), 0);
	jfile_set(fx.journal, "pid", "2147483646");
	for (i = 0; bad[i]; i++) {
		snprintf(now, sizeof now, "%s%s%s\n%s\n", start, bad[i], oid, oid);
		mk_file(p, now);
		chk("a line that names a ref outside refs/heads is found", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
		jfile_read(p, now, sizeof now);
		chk_true(bad[i], strcmp(now, start) == 0);
	}
	snprintf(want, sizeof want, "%srefs/heads/b\n%s\n%s\n", start, oid, oid);
	mk_file(p, want);
	chk("a branch git adds is let through", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
	jfile_read(p, now, sizeof now);
	chk_true("and its lines stay", strcmp(now, want) == 0);
	jfix_drop(&fx);
}

/* @scenario SC-ai-contain-r5-p2r5-15c */
static void test_the_labels_of_a_rebase_are_let_through_only_while_one_is_on(void)
{
	JFix fx;
	char p[PATH_MAX], q[PATH_MAX];
	struct stat st;
	int held = 0, round;

	for (round = 0; round < 2; round++) {
		if (jfix_make(&fx))
			return;
		snprintf(p, sizeof p, "%s/.git/rebase-merge", fx.ws);
		if (round == 0)
			mk_dir(p);                                    /* a rebase in progress at the start */
		chk("the journal is written", jfix_save(&fx), 0);
		jfile_set(fx.journal, "pid", "2147483646");
		snprintf(p, sizeof p, "%s/.git/refs/rewritten", fx.ws);
		mk_dir(p);
		snprintf(q, sizeof q, "%s/.git/refs/rewritten/onto", fx.ws);
		mk_file(q, "0123456789012345678901234567890123456789\n");
		chk("the check runs", jreplay(&fx, &held), WPE_GITJOURNAL_ENDED);
		if (round == 0)
			chk_true("while a rebase is on its labels stay", lstat(q, &st) == 0 && held == 0);
		else
			chk_true("with no rebase on, refs/rewritten is set aside", lstat(p, &st) != 0 && held == 1);
		jfix_drop(&fx);
	}
}

/* @scenario SC-ai-contain-r5-p2r7c-1 */
static void test_the_temporary_journal_of_an_editor_that_is_gone_is_removed_and_one_that_runs_is_left(void)
{
	char st[PATH_MAX], inner[PATH_MAX], dead[PATH_MAX], live[PATH_MAX], other[PATH_MAX], again[PATH_MAX];
	struct stat sb;
	char *said;

	snprintf(st, sizeof st, "%s/st-tmpj", root);
	snprintf(inner, sizeof inner, "%s/ai-watch", st);
	snprintf(dead, sizeof dead, "%s/j-2147483646-1.tmp", inner);
	snprintf(live, sizeof live, "%s/j-%ld-1.tmp", inner, (long)getpid());
	snprintf(other, sizeof other, "%s/notes.tmp", inner);
	snprintf(again, sizeof again, "%s/state", root);
	mk_dir(st);
	mk_dir(inner);
	mk_file(dead, "half");
	mk_file(live, "half");
	mk_file(other, "mine");
	wpe_contain_state_set(st);
	wpe_contain_journals_replay();
	chk_true("the temporary journal of an editor that is gone is removed", lstat(dead, &sb) != 0);
	chk_true("one of an editor that runs is left", lstat(live, &sb) == 0);
	chk_true("a file that is not a journal's is left", lstat(other, &sb) == 0);
	said = wpe_contain_notes_take();
	chk_true("and the removal is said", said != NULL && strstr(said, "temporary journal") != NULL);
	free(said);
	unlink(live);
	unlink(other);
	wpe_contain_state_set(again);
}

static int hook_ran, hook_rc, hook_errno;
static char hook_ws[PATH_MAX];
static Run hook_run;
static WpeContainRoom hook_room;

/** hook_starts_a_git_run - Inside the watch's look: start the editor's own git run, as the watch's must be able to. */
static void hook_starts_a_git_run(void *data)
{
	WpeChildSpec spec;
	char *argv[4];

	(void)data;
	hook_ran++;
	if (hook_ran == 1)
		wpe_contain_watch_flush();      /* a look at ended runs from inside the look must not finish this run again */
	memset(&hook_run, 0, sizeof hook_run);
	spec_sh(&spec, argv, "echo from-the-watch", hook_ws);
	if (wpe_contain_room_make(&hook_room, WPE_ROOM_START) != 0)
		printf("FAIL: the watch's own git run has no room\n");
	wpe_contain_start_gives(&hook_room, NULL);       /* a git of the editor writes into the room of its own start */
	hook_rc = wpe_contain_start(&wpe_contain_git, &spec, &hook_run.c, on_ended, &hook_run);
	hook_errno = errno;
	wpe_contain_start_gives(NULL, NULL);
}

/* @scenario SC-ai-contain-r5-p2r5-5 */
static void test_the_watchs_own_git_run_starts_inside_the_look_and_the_look_runs_once(void)
{
	WpeChildSpec spec;
	char *argv[4], out[OUT_MAX];
	Run first;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	hook_ran = 0;
	hook_rc = 1;
	wpe_contain_watch_hook_set(hook_starts_a_git_run, NULL);
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "echo first", hook_ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("a command of the assistant starts", rc, 0);
	wait_for_end(&first, "the command whose look runs the hook");
	read_all(&first, out, sizeof out);
	chk("the look ran once", hook_ran, 1);
	chk("the watch's own git run started inside the look, without waiting for the lease it is looking at", hook_rc, 0);
	if (hook_rc == 0) {
		wait_for_end(&hook_run, "the watch's own git run");
		read_all(&hook_run, out, sizeof out);
	}
	wpe_contain_room_drop(&hook_room);
	wpe_contain_watch_hook_set(NULL, NULL);
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "echo again", hook_ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("after the look the lease is free again", rc, 0);
	wait_for_end(&first, "the next command");
	read_all(&first, out, sizeof out);
	(void)hook_errno;
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

static int hook_commit_rc, hook_commit_errno;

/** hook_starts_a_commit_run - Inside the watch's look: try to start the user's commit form. */
static void hook_starts_a_commit_run(void *data)
{
	WpeChildSpec spec;
	char *argv[4];
	static Run commit_run;

	(void)data;
	memset(&commit_run, 0, sizeof commit_run);
	spec_sh(&spec, argv, "echo from-a-commit", hook_ws);
	hook_commit_rc = wpe_contain_start(&wpe_contain_git_commit, &spec, &commit_run.c, on_ended, &commit_run);
	hook_commit_errno = errno;
}

/* @scenario SC-ai-contain-r9-commit-token */
static void test_the_commit_form_is_never_covered_by_the_watchs_token(void)
{
	WpeChildSpec spec;
	char *argv[4], out[OUT_MAX];
	Run first;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	hook_commit_rc = 0;
	hook_commit_errno = 0;
	wpe_contain_watch_hook_set(hook_starts_a_commit_run, NULL);
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "echo first", hook_ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("a command of the assistant starts", rc, 0);
	wait_for_end(&first, "the command whose look tries a commit");
	read_all(&first, out, sizeof out);
	wpe_contain_watch_hook_set(NULL, NULL);
	chk("a commit started inside the look waits for the lease like any command", hook_commit_rc, -1);
	chk("and the refusal says the workspace is busy", hook_commit_errno, EBUSY);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* ---- the look: who waits for it, and what is held while it waits ------------------------------------ */

/* The waiter of a look as a row makes it: how it answers is set by the row, and a look is open between its begin and its end. */
static int look_answer = WPE_CONTAIN_LOOK_WHOLE;    /* how the open look stands, and how it ends */
static int look_own_answer;                         /* 1: the start being made now is a question of the look */
static int look_open_depth, look_begins;
static void (*look_begin_extra)(int when);          /* what a row does inside a look that begins */
#define LOOK_KINDS_MAX 8
static int look_kinds[LOOK_KINDS_MAX];              /* the kind (WPE_CONTAIN_LOOK_*) of each look open, the innermost last */
static int look_before_whole;                       /* 1: the look before a command is whole, whatever look_answer says */

/** look_test_answer_for - How a look of kind @kind stands: the row's answer, but whole for the look before a command when the row says so. */
static int look_test_answer_for(int kind)
{
	if (look_before_whole && kind == WPE_CONTAIN_LOOK_BEFORE)
		return WPE_CONTAIN_LOOK_WHOLE;
	return look_answer;
}

static void look_test_begin(int when)
{
	look_begins++;
	if (look_open_depth < LOOK_KINDS_MAX)
		look_kinds[look_open_depth] = when;
	look_open_depth++;
	if (look_begin_extra)
		look_begin_extra(when);
}

static int look_test_end(void)
{
	int kind = WPE_CONTAIN_LOOK_AFTER;

	if (look_open_depth > 0) {
		look_open_depth--;
		if (look_open_depth < LOOK_KINDS_MAX)
			kind = look_kinds[look_open_depth];
	}
	return look_test_answer_for(kind);
}

static int look_test_state(void)
{
	int kind;

	if (look_open_depth <= 0)
		return WPE_CONTAIN_LOOK_NONE;
	kind = look_open_depth <= LOOK_KINDS_MAX ? look_kinds[look_open_depth - 1] : WPE_CONTAIN_LOOK_AFTER;
	return look_test_answer_for(kind);
}

static int look_test_own(void)
{
	return look_own_answer;
}

static const WpeContainLookWaiter look_test_waiter = {
	.look_begin = look_test_begin,
	.look_end   = look_test_end,
	.look_state = look_test_state,
	.look_own   = look_test_own
};

/** look_waiter_on - Set the row's waiter, open nothing, answer @answer and @own. */
static void look_waiter_on(int answer, int own)
{
	look_answer = answer;
	look_own_answer = own;
	look_open_depth = 0;
	look_begins = 0;
	look_begin_extra = NULL;
	look_before_whole = 0;
	wpe_contain_look_waiter_set(&look_test_waiter);
}

/** look_waiter_off - Take the row's waiter away: the layer behaves as it does with none. */
static void look_waiter_off(void)
{
	wpe_contain_look_waiter_set(NULL);
	look_begin_extra = NULL;
	look_open_depth = 0;
}

/* @scenario SC-ai-capture-wait-look-holds-starts */
static void test_a_start_that_is_no_question_of_the_open_look_is_refused(void)
{
	WpeChildSpec spec;
	char *argv[4], out[OUT_MAX], *notes;
	Run first;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	look_waiter_on(WPE_CONTAIN_LOOK_WHOLE, 0);
	hook_ran = 0;
	hook_rc = 1;
	hook_errno = 0;
	wpe_contain_watch_hook_set(hook_starts_a_git_run, NULL);
	reset_notes();
	free(wpe_contain_notes_take());
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "echo first", hook_ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("a command of the assistant starts", rc, 0);
	wait_for_end(&first, "the command whose look tries a git of its own");
	read_all(&first, out, sizeof out);
	chk("a git that is no question of the open look is refused", hook_rc, -1);
	chk("with EBUSY", hook_errno, EBUSY);
	notes = wpe_contain_notes_take();
	chk_true("and the refusal says the workspace is busy", notes != NULL && strstr(notes, "still ending in this workspace") != NULL);
	free(notes);
	wpe_contain_room_drop(&hook_room);

	look_own_answer = 1;
	hook_ran = 0;
	hook_rc = 1;
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "echo again", hook_ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &first.c, on_ended, &first);
	chk("the next command starts", rc, 0);
	wait_for_end(&first, "the command whose look asks its own git");
	read_all(&first, out, sizeof out);
	chk("a start that is a question of the look is let through", hook_rc, 0);
	if (hook_rc == 0) {
		wait_for_end(&hook_run, "the look's own git");
		read_all(&hook_run, out, sizeof out);
	}
	wpe_contain_room_drop(&hook_room);
	wpe_contain_watch_hook_set(NULL, NULL);
	look_waiter_off();
	free(wpe_contain_notes_take());
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

#define LOOK_FILL_PLACES 16           /* CONTAIN_RUNS_MAX: the places of the table of runs */
static Run look_fill_runs[LOOK_FILL_PLACES];
static WpeContainRoom look_fill_rooms[LOOK_FILL_PLACES];
static int look_fill_started;

/** look_fill_the_table - Inside the look before a command: starts that each take a place, as callbacks the loop runs during it do. */
static void look_fill_the_table(int when)
{
	WpeChildSpec spec;
	char *argv[4];
	int i;

	if (when != WPE_CONTAIN_LOOK_BEFORE || look_fill_started)
		return;
	look_fill_started = 1;
	wpe_contain_mode_set(WPE_CONTAIN_MODE_OFF);          /* no sandbox: a start given a room has a run and no lease */
	for (i = 0; i < LOOK_FILL_PLACES; i++) {
		memset(&look_fill_runs[i], 0, sizeof look_fill_runs[i]);
		spec_sh(&spec, argv, "sleep 2", hook_ws);          /* still running: a start that ended is looked at and frees its place */
		if (wpe_contain_room_make(&look_fill_rooms[i], WPE_ROOM_START) != 0)
			printf("FAIL: no room for filler %d\n", i);
		wpe_contain_start_gives(&look_fill_rooms[i], NULL);
		if (wpe_contain_start(&wpe_contain_git, &spec, &look_fill_runs[i].c, on_ended, &look_fill_runs[i]) != 0)
			printf("FAIL: filler %d did not start\n", i);
		wpe_contain_start_gives(NULL, NULL);
	}
	wpe_contain_mode_set(WPE_CONTAIN_MODE_STANDARD);
}

/* @scenario SC-ai-capture-wait-look-no-place */
static void test_a_start_whose_place_was_taken_during_its_look_is_refused_not_written_past_the_table(void)
{
	WpeChildSpec spec;
	char *argv[4], out[OUT_MAX];
	Run watched;
	int rc, i;

	if (!a_sandbox_is_there())
		return;
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	look_waiter_on(WPE_CONTAIN_LOOK_WHOLE, 1);
	look_fill_started = 0;
	look_begin_extra = look_fill_the_table;
	free(wpe_contain_notes_take());
	memset(&watched, 0, sizeof watched);
	spec_sh(&spec, argv, "echo watched", hook_ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &watched.c, on_ended, &watched);
	chk("a watched start whose place was taken while its look ran is refused", rc, -1);
	chk("with EBUSY", errno, EBUSY);
	chk("the look ran and the fillers started", look_fill_started, 1);
	look_waiter_off();
	for (i = 0; i < LOOK_FILL_PLACES; i++) {
		wait_for_end(&look_fill_runs[i], "a filler's end");
		read_all(&look_fill_runs[i], out, sizeof out);
		wpe_contain_room_drop(&look_fill_rooms[i]);
	}
	free(wpe_contain_notes_take());
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/** look_record_plant - Put the record of an editor that is gone in the state folder @st: the check it never ran. */
static void look_record_plant(const JFix *fx, const char *st, char *rec, size_t n)
{
	static char text[262144];
	char dir[PATH_MAX];

	snprintf(dir, sizeof dir, "%s/ai-watch", st);
	mk_dir(st);
	mk_dir(dir);
	test_path_join(rec, n, dir, "j-2147483646-1");
	if (jfile_read(fx->journal, text, sizeof text) < 0) {
		printf("FAIL: read the journal to plant\n");
		return;
	}
	jfile_write(rec, text, strlen(text));
	jfile_set(rec, "pid", "2147483646");
}

/* @scenario SC-ai-capture-wait-kept-record */
static void test_a_check_that_did_not_finish_keeps_its_record_for_the_next_editor(void)
{
	JFix fx;
	char st[PATH_MAX], rec[PATH_MAX], again[PATH_MAX], other[PATH_MAX], *notes;
	struct stat sb;

	if (jfix_make(&fx))
		return;
	snprintf(st, sizeof st, "%s/st-kept", root);
	snprintf(other, sizeof other, "%s/st-other", root);
	snprintf(again, sizeof again, "%s/state", root);
	chk("a journal", jfix_save(&fx), 0);
	look_record_plant(&fx, st, rec, sizeof rec);
	jfix_plant(&fx);
	look_waiter_on(WPE_CONTAIN_LOOK_LATE, 1);
	free(wpe_contain_notes_take());
	wpe_contain_state_set(st);
	wpe_contain_journals_replay();
	chk_true("a check that ran out of time keeps the record of the ended editor", lstat(rec, &sb) == 0);
	notes = wpe_contain_notes_take();
	chk_true("and says it runs when the editor next starts", notes != NULL && strstr(notes, "runs when the editor next starts") != NULL);
	free(notes);
	look_answer = WPE_CONTAIN_LOOK_WHOLE;
	wpe_contain_state_set(other);
	wpe_contain_state_set(st);                      /* another state folder: its journals have not been looked at */
	wpe_contain_journals_replay();
	chk_true("a check that finished removes it", lstat(rec, &sb) != 0);
	chk_true("and the check ran", jfix_planted(&fx) == 0);
	look_waiter_off();
	free(wpe_contain_notes_take());
	rm_tree(fx.held);
	jfix_drop(&fx);
	wpe_contain_state_set(again);
}

/** watch_records - How many records of a command's check are in the state folder's watch folder. */
static int watch_records(void)
{
	char dir[PATH_MAX];
	struct dirent *e;
	int n = 0;
	DIR *d;

	snprintf(dir, sizeof dir, "%s/state/ai-watch", root);
	d = opendir(dir);
	if (!d)
		return 0;
	while ((e = readdir(d)) != NULL)
		if (strncmp(e->d_name, "j-", 2) == 0)
			n++;
	closedir(d);
	return n;
}

/** watch_records_remove - Take the kept records of commands' checks away, each by its exact path. */
static void watch_records_remove(void)
{
	char dir[PATH_MAX], path[PATH_MAX];
	struct dirent *e;
	DIR *d;

	snprintf(dir, sizeof dir, "%s/state/ai-watch", root);
	d = opendir(dir);
	if (!d)
		return;
	while ((e = readdir(d)) != NULL) {
		if (strncmp(e->d_name, "j-", 2) != 0)
			continue;
		test_path_join(path, sizeof path, dir, e->d_name);
		unlink(path);
	}
	closedir(d);
}

/** a_command_ends_with_its_look - Start a command of profile @p in @ws, wait for its end (look included) and read it. */
static void a_command_ends_with_its_look(const WpeContainProfile *p, const char *script, const char *ws)
{
	WpeChildSpec spec;
	char *argv[4], out[OUT_MAX];
	Run r;

	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, script, ws);
	chk("a command of the assistant starts", wpe_contain_start(p, &spec, &r.c, on_ended, &r), 0);
	wait_for_end(&r, "the command and the look after it");
	read_all(&r, out, sizeof out);
}

/* @scenario SC-ai-capture-wait-kept-record-after */
static void test_a_look_after_a_command_that_did_not_finish_keeps_its_record_and_says_so(void)
{
	char *notes;
	int answer;
	static const int unfinished[] = { WPE_CONTAIN_LOOK_LATE, WPE_CONTAIN_LOOK_STOPPED };

	if (!a_sandbox_is_there())
		return;
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	watch_records_remove();
	for (answer = 0; answer < 2; answer++) {
		look_waiter_on(unfinished[answer], 0);
		look_before_whole = 1;                      /* the look before the command finishes: only the one after it is cut */
		free(wpe_contain_notes_take());
		a_command_ends_with_its_look(&wpe_contain_tool, "echo kept", hook_ws);
		chk("a look that ran out of time or was stopped keeps the command's record", watch_records(), 1);
		notes = wpe_contain_notes_take();
		chk_true("and says the check runs when the editor next starts",
		         notes != NULL && strstr(notes, "did not finish; it runs when the editor next starts") != NULL);
		free(notes);
		watch_records_remove();
	}
	look_waiter_on(WPE_CONTAIN_LOOK_WHOLE, 0);
	a_command_ends_with_its_look(&wpe_contain_tool, "echo whole", hook_ws);
	chk("a look that finished leaves no record", watch_records(), 0);
	look_waiter_off();
	free(wpe_contain_notes_take());
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-capture-wait-look-before-refused */
static void test_a_look_before_a_command_that_was_stopped_or_ran_out_of_time_refuses_the_command(void)
{
	static const int unfinished[] = { WPE_CONTAIN_LOOK_STOPPED, WPE_CONTAIN_LOOK_LATE };
	static const int errnos[] = { ECANCELED, ETIMEDOUT };
	static const char *const words[] = { "was stopped", "did not answer in time" };
	WpeChildSpec spec;
	char *argv[4], *notes;
	Run r;
	int answer, rc, err;

	if (!a_sandbox_is_there())
		return;
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	watch_records_remove();
	for (answer = 0; answer < 2; answer++) {
		look_waiter_on(unfinished[answer], 0);
		free(wpe_contain_notes_take());
		memset(&r, 0, sizeof r);
		spec_sh(&spec, argv, "echo never", hook_ws);
		rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
		err = errno;
		chk("a command whose check before it did not finish is not started", rc, -1);
		chk("and the errno says how the check ended", err, errnos[answer]);
		notes = wpe_contain_notes_take();
		chk_true("and the note says why",
		         notes != NULL && strstr(notes, "not started: the check of the index before the command") != NULL &&
		         strstr(notes, words[answer]) != NULL);
		free(notes);
		chk("and no record of its start is left", watch_records(), 0);
	}
	look_waiter_on(WPE_CONTAIN_LOOK_WHOLE, 0);
	a_command_ends_with_its_look(&wpe_contain_tool, "echo whole", hook_ws);
	chk("a check that finished lets the command start", watch_records(), 0);
	look_waiter_off();
	free(wpe_contain_notes_take());
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* ---- a look that asks the editor's git: what may start while it waits ------------------------------- */

#define MARKS_ENTRY_LEN 6                              /* "H a.c" and its NUL */
#define MARKS_END_LISTING 2                            /* the second listing is the end's: the command set a mark */
static const char marks_plain[MARKS_ENTRY_LEN] = { 'H', ' ', 'a', '.', 'c', '\0' };
static const char marks_set[MARKS_ENTRY_LEN]   = { 'h', ' ', 'a', '.', 'c', '\0' };
static char marks_ws[PATH_MAX];                        /* a workspace whose index the watch cannot read itself */
static int marks_lists, marks_clears, marks_in_runner;
static void (*marks_runner_extra)(int op);             /* what a row does inside the editor's git question */
static int marks_start_made, marks_start_rc, marks_start_errno;
static Run marks_started;

/** marks_runner - The editor's git as a row makes it: lists the index (a mark appears at the end), clears it. */
static int marks_runner(int op, const char *gitdir, const char *paths, size_t len, char **out, size_t *outlen)
{
	(void)gitdir;
	(void)paths;
	(void)len;
	if (!marks_in_runner && marks_runner_extra) {
		marks_in_runner = 1;
		marks_runner_extra(op);
		marks_in_runner = 0;
	}
	if (op == WPE_GITINDEX_CLEAR) {
		marks_clears++;
		return 0;
	}
	marks_lists++;
	*out = malloc(MARKS_ENTRY_LEN);
	if (!*out)
		return -1;
	memcpy(*out, marks_lists == MARKS_END_LISTING ? marks_set : marks_plain, MARKS_ENTRY_LEN);
	*outlen = MARKS_ENTRY_LEN;
	return 0;
}

/** marks_workspace_make - A workspace whose index is no index the watch can read, so its look asks the editor's git. */
static void marks_workspace_make(void)
{
	char p[PATH_MAX];
	struct stat sb;

	snprintf(marks_ws, sizeof marks_ws, "%s/wsg", root);
	if (lstat(marks_ws, &sb) == 0)
		return;                                          /* made by an earlier row of this group */
	mk_dir(marks_ws);
	snprintf(p, sizeof p, "%s/.git", marks_ws);          mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/HEAD", marks_ws);     mk_file(p, "ref: refs/heads/main\n");
	snprintf(p, sizeof p, "%s/.git/objects", marks_ws);  mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/refs", marks_ws);     mk_dir(p);
	snprintf(p, sizeof p, "%s/.git/index", marks_ws);    mk_file(p, "not an index the watch can walk\n");
}

/** marks_try_a_tool_start - A callback of the loop starts a command of the assistant, as one may while a look waits. */
static void marks_try_a_tool_start(void)
{
	WpeChildSpec spec;
	char *argv[4];

	marks_start_made++;
	memset(&marks_started, 0, sizeof marks_started);
	spec_sh(&spec, argv, "echo from-the-callback", marks_ws);
	marks_start_rc = wpe_contain_start(&wpe_contain_tool, &spec, &marks_started.c, on_ended, &marks_started);
	marks_start_errno = errno;
}

/** marks_started_finish - A start that was let through is waited for and read, so the row leaves nothing running. */
static void marks_started_finish(void)
{
	char out[OUT_MAX];

	if (marks_start_made && marks_start_rc == 0) {
		wait_for_end(&marks_started, "the start the look should have refused");
		read_all(&marks_started, out, sizeof out);
	}
}

/** marks_row_begin - The state every row of the editor's git question begins from. */
static void marks_row_begin(void (*extra)(int op))
{
	marks_workspace_make();
	marks_lists = marks_clears = marks_start_made = marks_start_rc = marks_start_errno = 0;
	marks_runner_extra = extra;
	look_waiter_on(WPE_CONTAIN_LOOK_WHOLE, 0);
	wpe_gitwatch_index_runner_set(marks_runner);
	free(wpe_contain_notes_take());
}

/** marks_row_end - Give the editor's git question and the waiter back. */
static void marks_row_end(void)
{
	wpe_gitwatch_index_runner_set(NULL);
	marks_runner_extra = NULL;
	look_waiter_off();
	free(wpe_contain_notes_take());
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/** marks_start_during_the_clear - Inside the editor's clearing git, start a command of the assistant. */
static void marks_start_during_the_clear(int op)
{
	if (op == WPE_GITINDEX_CLEAR)
		marks_try_a_tool_start();
}

/* @scenario SC-ai-capture-wait-look-clear-start */
static void test_a_tool_start_made_while_the_clearing_git_runs_is_refused(void)
{
	if (!a_sandbox_is_there())
		return;
	marks_row_begin(marks_start_during_the_clear);
	a_command_ends_with_its_look(&wpe_contain_tool_git, "echo clearing", marks_ws);
	chk("the look reached the clearing git", marks_clears, 1);
	chk("a command of the assistant was started from inside it", marks_start_made, 1);
	chk("and is refused", marks_start_rc, -1);
	chk("with EBUSY", marks_start_errno, EBUSY);
	marks_started_finish();
	marks_row_end();
}

/** marks_start_before_the_command - Inside the first listing, the look before a command, start a command of the assistant. */
static void marks_start_before_the_command(int op)
{
	if (op == WPE_GITINDEX_LIST && marks_lists == 0)
		marks_try_a_tool_start();
}

/* @scenario SC-ai-capture-wait-look-before-start */
static void test_a_tool_start_made_during_the_look_before_a_command_is_refused(void)
{
	if (!a_sandbox_is_there())
		return;
	marks_row_begin(marks_start_before_the_command);
	a_command_ends_with_its_look(&wpe_contain_tool_git, "echo before", marks_ws);
	chk("a command of the assistant was started from inside the look before a command", marks_start_made, 1);
	chk("and is refused", marks_start_rc, -1);
	chk("with EBUSY", marks_start_errno, EBUSY);
	marks_started_finish();
	marks_row_end();
}

/**
 * marks_clearing_git_ends_then_a_tool_start - The clearing git of the look: it ends while a background job holds its
 * output, and a command of the assistant starts then, with the run's lease already let go.
 */
static void marks_clearing_git_ends_then_a_tool_start(int op)
{
	WpeChildSpec spec;
	char *argv[4], out[OUT_MAX];
	Run *saved = waited;

	if (op != WPE_GITINDEX_CLEAR)
		return;
	memset(&hook_run, 0, sizeof hook_run);
	spec_sh(&spec, argv, "sleep 1 & echo clearing", marks_ws);
	if (wpe_contain_room_make(&hook_room, WPE_ROOM_START) != 0)
		printf("FAIL: the clearing git has no room\n");
	wpe_contain_start_gives(&hook_room, NULL);
	hook_rc = wpe_contain_start(&wpe_contain_git, &spec, &hook_run.c, on_ended, &hook_run);
	wpe_contain_start_gives(NULL, NULL);
	if (hook_rc != 0)
		return;
	wait_for_end(&hook_run, "the clearing git to be reported ended");
	waited = saved;
	look_own_answer = 0;              /* the git is over: what starts now is no question of the look */
	marks_try_a_tool_start();
	read_all(&hook_run, out, sizeof out);
	wpe_contain_room_drop(&hook_room);
}

/* @scenario SC-ai-capture-wait-look-after-git-end */
static void test_a_tool_start_made_after_the_clearing_git_ended_and_before_its_output_ended_is_refused(void)
{
	if (!a_sandbox_is_there())
		return;
	marks_row_begin(marks_clearing_git_ends_then_a_tool_start);
	look_own_answer = 1;
	hook_rc = 1;
	a_command_ends_with_its_look(&wpe_contain_tool_git, "echo watched", marks_ws);
	chk("the clearing git started", hook_rc, 0);
	chk("a command of the assistant was started after the git was reported ended", marks_start_made, 1);
	chk("and is refused while the look is open", marks_start_rc, -1);
	chk("with EBUSY", marks_start_errno, EBUSY);
	marks_started_finish();
	marks_row_end();
}

/* @scenario SC-ai-contain-r5-g38s */
static void test_a_view_that_shows_the_state_folder_is_refused_and_git_work_needs_one(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], st[PATH_MAX], inner[PATH_MAX], again[PATH_MAX], out[OUT_MAX];
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(st, sizeof st, "%s/st2", root);
	snprintf(inner, sizeof inner, "%s/ai-watch", st);
	snprintf(again, sizeof again, "%s/state", root);
	make_dir(st);
	make_dir(inner);
	wpe_contain_state_set(st);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", inner);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a workspace inside the state folder shows part of it, so the start is refused", rc, -1);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a workspace beside the state folder starts", rc, 0);
	wait_for_end(&r, "the command beside the state folder");
	read_all(&r, out, sizeof out);

	wpe_contain_state_set(NULL);
	chk_true("with no state folder git work says why it is not available",
	         wpe_contain_git_work_refusal(ws) != NULL && strcmp(wpe_contain_git_work_refusal(ws), WPE_CONTAIN_NO_STATE_REFUSAL) == 0);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool_git, &spec, &r.c, on_ended, &r);
	chk("and git work is refused", rc, -1);
	chk("with EPERM", errno, EPERM);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a command that is not git work still starts", rc, 0);
	wait_for_end(&r, "the command without a state folder");
	read_all(&r, out, sizeof out);
	wpe_contain_state_set(again);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-run-folder-12 */
static void test_a_view_that_shows_the_run_folder_is_refused(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], inner[PATH_MAX], out[OUT_MAX];
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(inner, sizeof inner, "%s/ws/tmp-in-workspace", root);
	make_dir(inner);
	wpe_run_dir_set(inner);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a workspace that holds the run folder shows it, so the start is refused", rc, -1);
	wpe_run_dir_set(root);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a workspace beside the run folder starts", rc, 0);
	wait_for_end(&r, "the command beside the run folder");
	read_all(&r, out, sizeof out);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-run-folder-29 */
static void test_a_view_that_shows_the_run_folder_as_a_system_folder_is_refused(void)
{
	WpeChildSpec spec;
	char *argv[4], ws[PATH_MAX], out[OUT_MAX];
	Run r;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	wpe_run_dir_set(SYSTEM_SHARE_FOLDER);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("a run folder inside a system folder the view shows is refused", rc, -1);
	wpe_run_dir_set(root);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	chk("with the run folder elsewhere the command starts", rc, 0);
	wait_for_end(&r, "the command with the run folder elsewhere");
	read_all(&r, out, sizeof out);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

static char granted_folder[PATH_MAX];

/** one_grant - The user's one granted folder of the row, for the view. */
static int one_grant(char ***dirs)
{
	*dirs = malloc(sizeof **dirs);
	if (*dirs == NULL)
		return 0;
	(*dirs)[0] = strdup(granted_folder);
	return (*dirs)[0] != NULL;
}

/**
 * start_with_grant - Start a command whose view grants @granted and whose run folder is @run.
 * Return: the start's result; the command, when it started, is waited for.
 */
static int start_with_grant(const char *granted, const char *run, const char *ws)
{
	WpeChildSpec spec;
	char *argv[4], out[OUT_MAX];
	Run r;
	int rc;

	snprintf(granted_folder, sizeof granted_folder, "%s", granted);
	wpe_contain_grants_set(one_grant);
	wpe_run_dir_set(run);
	memset(&r, 0, sizeof r);
	spec_sh(&spec, argv, "echo x", ws);
	rc = wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r);
	wpe_contain_grants_set(NULL);
	if (rc == 0) {
		wait_for_end(&r, "the command with a grant");
		read_all(&r, out, sizeof out);
	}
	return rc;
}

/* @scenario SC-run-folder-30 */
static void test_a_grant_that_shows_the_run_folder_is_refused(void)
{
	char ws[PATH_MAX], parent[PATH_MAX], tmpdir[PATH_MAX], run[PATH_MAX], beside[PATH_MAX];

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(parent, sizeof parent, "%s/gp", root);
	snprintf(tmpdir, sizeof tmpdir, "%s/gp/gt", root);
	snprintf(run, sizeof run, "%s/gp/gt/run1", root);
	snprintf(beside, sizeof beside, "%s/gp/beside", root);
	make_dir(parent);
	make_dir(tmpdir);
	make_dir(run);
	make_dir(beside);
	chk("a grant of the TMPDIR that holds the run folder is refused", start_with_grant(tmpdir, run, ws), -1);
	chk("a grant of the folder above the TMPDIR is refused", start_with_grant(parent, run, ws), -1);
	chk("a grant of the run folder itself is refused", start_with_grant(run, run, ws), -1);
	chk("a grant of a folder beside the TMPDIR starts", start_with_grant(beside, run, ws), 0);
	wpe_run_dir_set(root);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* ---- the rooms of the editor's git (pass 3.1) -------------------------------------------- */

#define ROOM_WORD_FOREIGN "git-rw-foreign"
#define ROOM_WORD_USED    "git-room-used"
#define ROOM_WORD_STORE   "git-store-writable"
#define ROOM_WORD_LAYER   "git-layer-place"
#define ROOM_WORD_PAIR    "git-room-pair"
#define ROOM_WORD_HOOKS   "git-hooks-input"
#define VIEW_ROOM         "/x/rooms/r.AAAAAA"
#define VIEW_STORE        "/x/rooms/r.BBBBBB"
#define VIEW_HELD         "/x/rooms/r.CCCCCC"

/** room_view - A view of one git start: its room, its out/ writable and its in/ read-only, as contain_git_room_make makes it. */
static void room_view(WpeContainView *v)
{
	memset(v, 0, sizeof *v);
	snprintf(v->room, sizeof v->room, "%s", VIEW_ROOM);
	wpe_contain_list_add(&v->rw, VIEW_ROOM "/out");
	wpe_contain_list_add(&v->ro, VIEW_ROOM "/in");
}

/** room_view_refused - Does the check refuse @v under @p with the word @word ("" for none)? */
static int room_view_refused(const WpeContainView *v, const WpeContainProfile *p, const char *word)
{
	int rc = wpe_contain_view_check_git_writable(v, p);

	if (word[0] == '\0')
		return rc == 0;
	return rc != 0 && strcmp(wpe_contain_refusal_word(), word) == 0;
}

/* @scenario SC-ai-contain-d185-views */
static void test_each_bad_view_of_a_git_start_is_refused_with_its_own_word(void)
{
	WpeContainView v;

	room_view(&v);
	chk_true("a view of the room's out/ and in/ is allowed (read form)", room_view_refused(&v, &wpe_contain_git, ""));
	chk_true("and (hooks form)", room_view_refused(&v, &wpe_contain_git_hooks, ""));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.rw, "/x/other");
	chk_true("1: a second writable folder is refused", room_view_refused(&v, &wpe_contain_git_hooks, ROOM_WORD_FOREIGN));
	wpe_contain_view_free(&v);

	room_view(&v);
	v.room_used_before = 1;
	chk_true("2: a room an earlier start had is refused", room_view_refused(&v, &wpe_contain_git, ROOM_WORD_USED));
	v.room_used_before = 0;
	v.room[0] = '\0';
	chk_true("2: a start with no room is refused", room_view_refused(&v, &wpe_contain_git, ROOM_WORD_USED));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.rooms_ro, VIEW_STORE);
	wpe_contain_list_add(&v.ro, VIEW_STORE "/out");
	chk_true("a store shown read-only is allowed in a read", room_view_refused(&v, &wpe_contain_git, ""));
	wpe_contain_list_add(&v.rw, VIEW_STORE "/out");
	chk_true("1: the store's out/ writable in a read is a writable place that is not the room's", room_view_refused(&v, &wpe_contain_git, ROOM_WORD_FOREIGN));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.rooms_ro, VIEW_ROOM);
	chk_true("3: a room given as a store to itself, so its writable out/ lies in a read-only room, is refused",
	         room_view_refused(&v, &wpe_contain_git, ROOM_WORD_STORE));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.overlay_uppers, "/x/elsewhere/up");
	wpe_contain_list_add(&v.overlay_works, VIEW_ROOM "/layers/0/work");
	chk_true("4: an overlay layer outside the room's layers/ is refused", room_view_refused(&v, &wpe_contain_git_hooks, ROOM_WORD_LAYER));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.overlay_uppers, VIEW_ROOM "/out/up");
	wpe_contain_list_add(&v.overlay_works, VIEW_ROOM "/out/work");
	chk_true("4: an overlay layer under out/ is refused", room_view_refused(&v, &wpe_contain_git_hooks, ROOM_WORD_LAYER));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.overlay_uppers, VIEW_ROOM "/layers/0/upper");
	wpe_contain_list_add(&v.overlay_works, VIEW_ROOM "/layers/0/work");
	chk_true("a layer in the room's layers/ is allowed", room_view_refused(&v, &wpe_contain_git_hooks, ""));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.ro, VIEW_ROOM "/out/inner");
	chk_true("5: a read-only place inside out/ is refused", room_view_refused(&v, &wpe_contain_git, ROOM_WORD_PAIR));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.rooms_ro, VIEW_STORE);
	wpe_contain_list_add(&v.ro, VIEW_STORE "/out");
	chk_true("6: a store in the hooks form is refused", room_view_refused(&v, &wpe_contain_git_hooks, ROOM_WORD_HOOKS));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.rooms_ro, VIEW_HELD);
	wpe_contain_list_add(&v.ro, VIEW_HELD "/in");
	chk_true("a held room's in/ is allowed in the hooks form", room_view_refused(&v, &wpe_contain_git_hooks, ""));
	wpe_contain_view_free(&v);

	room_view(&v);
	wpe_contain_list_add(&v.rw, "/x/other");
	chk_true("a view that is not a git view is not judged", wpe_contain_view_check_git_writable(&v, &wpe_contain_tool) == 0);
	wpe_contain_view_free(&v);
}

/** layer_view - The view a git start of @p gets in the workspace of @fx, with a room of its own.  Return: as the view's maker. */
static int layer_view(WpeContainView *v, const WpeContainProfile *p, const JFix *fx, WpeContainRoom *room)
{
	WpeChildSpec spec;
	WpeContainSystem sys;
	int rc;

	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	spec.cwd = fx->ws;
	if (wpe_contain_room_make(room, WPE_ROOM_START) != 0)
		return -1;
	wpe_contain_start_gives(room, NULL);
	rc = wpe_contain_test_view_make(v, p, &sys, &spec, NULL);
	wpe_contain_start_gives(NULL, NULL);
	return rc;
}

/* @scenario SC-ai-contain-git-rules-above */
static void test_a_git_view_of_a_folder_shows_the_rules_files_above_it_and_nothing_else(void)
{
	WpeContainView v;
	WpeContainRoom room;
	JFix fx;
	char repo[PATH_MAX], mid[PATH_MAX + 8], sub[PATH_MAX + 16], ignore[PATH_MAX + 32], link[PATH_MAX + 32];
	char attr[PATH_MAX + 32], other[PATH_MAX + 32];

	if (!the_host_mount_table_is_there("the rules files above a workspace"))
		return;
	if (jfix_make(&fx) != 0 || !realpath(fx.ws, repo)) {
		chk("the repository is made", -1, 0);
		return;
	}
	snprintf(mid, sizeof mid, "%s/mid", repo);               mk_dir(mid);
	snprintf(sub, sizeof sub, "%s/sub", mid);                mk_dir(sub);
	snprintf(ignore, sizeof ignore, "%s/.gitignore", repo);  mk_file(ignore, "*.o\n");
	snprintf(attr, sizeof attr, "%s/.gitattributes", mid);   mk_file(attr, "*.txt text\n");
	snprintf(other, sizeof other, "%s/notes", mid);          mk_file(other, "n\n");
	snprintf(link, sizeof link, "%s/.gitignore", mid);
	chk("a link is made", symlink(other, link), 0);

	snprintf(fx.ws, sizeof fx.ws, "%s", sub);
	chk("the view of a folder below the top is made", layer_view(&v, &wpe_contain_git, &fx, &room), 0);
	chk_true("the top's .gitignore is shown read-only", list_has(&v.ro, ignore) && !list_has(&v.rw, ignore));
	chk_true("the .gitattributes on the way is shown read-only", list_has(&v.ro, attr) && !list_has(&v.rw, attr));
	chk_true("a link is not followed", !list_has(&v.ro, other) && !list_has(&v.ro, link));
	chk_true("no folder above the workspace is shown", !list_has(&v.ro, repo) && !list_has(&v.ro, mid));
	wpe_contain_view_free(&v);
	wpe_contain_room_drop(&room);

	snprintf(fx.ws, sizeof fx.ws, "%s", repo);
	chk("the view of the top is made", layer_view(&v, &wpe_contain_git, &fx, &room), 0);
	chk_true("the top adds no place for a rules file", !list_has(&v.ro, ignore) && !list_has(&v.ro, attr));
	wpe_contain_view_free(&v);
	wpe_contain_room_drop(&room);
	rm_tree(fx.base);
}

/* @scenario SC-ai-contain-facts-no-layer */
static void test_a_question_about_the_repository_has_no_layer_and_a_read_has_one(void)
{
	WpeContainView v;
	WpeContainRoom room;
	JFix fx;
	char real[PATH_MAX], gitdir[PATH_MAX + 8];

	if (!the_host_mount_table_is_there("the layers of a git view"))
		return;
	if (jfix_make(&fx) != 0 || !realpath(fx.ws, real)) {
		chk("the workspace is made", -1, 0);
		return;
	}
	snprintf(gitdir, sizeof gitdir, "%s/.git", real);
	chk("the view of a question about the repository is made", layer_view(&v, &wpe_contain_git_facts, &fx, &room), 0);
	chk("it starts no filter and has no layer, so its end waits for no disk", (int)v.overlays.n, 0);
	chk_true("the git folder is shown read-only", list_has(&v.ro, gitdir) && !list_has(&v.rw, gitdir));
	wpe_contain_view_free(&v);
	wpe_contain_room_drop(&room);
	chk("the view of a read is made", layer_view(&v, &wpe_contain_git, &fx, &room), 0);
	chk_true("a filter may keep its data there, so it has a layer", v.overlays.n == 1 && list_has(&v.overlays, gitdir));
	wpe_contain_view_free(&v);
	wpe_contain_room_drop(&room);
	nftw(fx.base, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}

/** The real rooms are made in a run folder of this test's own. */
#define ROOM_TEST_PERMS_REPAIRED "layers/0/work/work"

/** mk_mode - Make the folder @path with @mode. */
static void mk_mode(const char *path, mode_t mode)
{
	if (mkdir(path, mode) != 0)
		printf("FAIL: mkdir %s: %s\n", path, strerror(errno));
	chmod(path, mode);
}

/** gone - Is there nothing at @path? */
static int gone(const char *path)
{
	struct stat st;

	return lstat(path, &st) != 0;
}

/** room_files - How many rooms' records are in the state folder's watch folder. */
static int room_records(void)
{
	char dir[PATH_MAX];
	struct dirent *e;
	int n = 0;
	DIR *d;

	snprintf(dir, sizeof dir, "%s/state/ai-watch", root);
	d = opendir(dir);
	if (!d)
		return 0;
	while ((e = readdir(d)) != NULL)
		if (strncmp(e->d_name, "room-", 5) == 0)
			n++;
	closedir(d);
	return n;
}

/** record_name_planted - Leave @suffix at the name the next record would get; 1 when the maker then passes it over. */
static int record_name_planted(const char *suffix)
{
	char now[PATH_MAX], next[PATH_MAX], left[PATH_MAX + 8], given[PATH_MAX];
	char *number;

	if (wpe_contain_journal_path("j-", now, sizeof now) != 0 || !(number = strrchr(now, '-')))
		return 0;
	snprintf(next, sizeof next, "%.*s-%d", (int)(number - now), now, atoi(number + 1) + 1);
	snprintf(left, sizeof left, "%s%s", next, suffix);
	mk_dir(left);
	if (wpe_contain_journal_path("j-", given, sizeof given) != 0)
		given[0] = '\0';
	rmdir(left);
	return given[0] && strcmp(given, next) != 0;
}

/* @scenario SC-ai-contain-record-name-free */
static void test_a_record_never_gets_the_name_an_older_editor_left_in_use(void)
{
	chk_true("the name of a record that is there is passed over", record_name_planted(""));
	chk_true("and one whose folder alone is left", record_name_planted(".d"));
}

/* @scenario SC-ai-contain-d185-room */
static void test_a_room_has_its_three_parts_a_record_and_a_drop(void)
{
	WpeContainRoom r;
	char path[PATH_MAX], back[PATH_MAX];
	struct stat st;
	char rundir[PATH_MAX];

	snprintf(rundir, sizeof rundir, "%s", root);
	wpe_run_dir_set(rundir);
	chk("a start room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	chk_true("its path is under rooms/", strstr(r.path, "/rooms/r.") != NULL);
	chk_true("it is private", lstat(r.path, &st) == 0 && (st.st_mode & 0777) == 0700);
	wpe_contain_room_in(&r, "", path, sizeof path);
	chk_true("it has an in/", lstat(path, &st) == 0 && S_ISDIR(st.st_mode));
	wpe_contain_room_out(&r, "", path, sizeof path);
	chk_true("an out/", lstat(path, &st) == 0 && S_ISDIR(st.st_mode));
	snprintf(path, sizeof path, "%s/layers", r.path);
	chk_true("and a layers/, which is none of the two", lstat(path, &st) == 0 && S_ISDIR(st.st_mode));
	chk("a record of it is on the disk", room_records(), 1);
	chk("a file is written into in/", wpe_contain_room_write_in(&r, "list", "a\0b", 3), 0);
	wpe_contain_room_in(&r, "list", path, sizeof path);
	chk_true("with its bytes", lstat(path, &st) == 0 && st.st_size == 3);
	chk("a name with a slash is not a name", wpe_contain_room_write_in(&r, "a/b", "x", 1), -1);
	chk("nor a dot-dot", wpe_contain_room_write_in(&r, "..", "x", 1), -1);
	chk("an empty folder of in/ is made", wpe_contain_room_in_folder(&r, "empty"), 0);
	chk("and one of out/", wpe_contain_room_out_folder(&r, "obj"), 0);
	r.used = 1;
	chk("once a start used the room, in/ is not written again", wpe_contain_room_write_in(&r, "late", "x", 1), -1);
	r.used = 0;
	snprintf(back, sizeof back, "%s", r.path);
	wpe_contain_room_drop(&r);
	chk_true("the drop removes the room", gone(back));
	chk("and its record", room_records(), 0);
	chk_true("a dropped room has no path", r.path[0] == '\0');
	wpe_contain_room_drop(&r);
	chk("a second drop is harmless", room_records(), 0);
	chk("a store is not made", wpe_contain_room_make(&r, WPE_ROOM_STORE), -1);
}

/* @scenario SC-ai-contain-room-no-flush */
static void test_a_room_waits_for_no_disk(void)
{
	WpeContainRoom r;
	char journal[PATH_MAX + 16];

	flushes = 0;
	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	chk("with a record", room_records(), 1);
	wpe_contain_room_drop(&r);
	chk("and nothing waited for the disk: every git start has a room", flushes, 0);
	snprintf(journal, sizeof journal, "%s/j-flushed", root);
	chk("a journal the next start needs is written", wpe_journal_write_whole(journal, "x\n", 2), 0);
	chk_true("and that one is flushed", flushes > 0);
	unlink(journal);
}

/* @scenario SC-ai-contain-d185-seal */
static void test_a_sealed_room_is_a_store_and_its_layers_are_gone(void)
{
	WpeContainRoom r;
	char layers[PATH_MAX], work[PATH_MAX], hidden[PATH_MAX], back[PATH_MAX], out[PATH_MAX];

	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(layers, sizeof layers, "%s/layers/0", r.path);
	mk_mode(layers, 0700);
	snprintf(work, sizeof work, "%s/work", layers);
	mk_mode(work, 0700);
	snprintf(hidden, sizeof hidden, "%s/work", work);
	mk_mode(hidden, 0000);                      /* what the kernel makes inside an overlay's work folder */
	wpe_contain_room_out(&r, "ckindex", out, sizeof out);
	mk_file(out, "index");
	chk("a room is sealed", wpe_contain_room_seal(&r), 0);
	chk_true("it is a store now", r.kind == WPE_ROOM_STORE);
	snprintf(back, sizeof back, "%s/layers/0", r.path);
	chk_true("its layers are gone, the closed folder too", gone(back));
	chk_true("its out/ is kept", !gone(out));
	chk("a store's in/ is not written", wpe_contain_room_write_in(&r, "x", "x", 1), -1);
	snprintf(back, sizeof back, "%s", r.path);
	wpe_contain_room_drop(&r);
	chk_true("a store is dropped like any room", gone(back));
}

/** mk_victim - A folder outside any room, closed to writing, with one file in it; its path in @victim. */
static void mk_victim(char *victim, size_t n, char *keep, size_t kn)
{
	snprintf(victim, n, "%s/victim-ro", root);
	mk_mode(victim, 0700);
	snprintf(keep, kn, "%s/keep", victim);
	mk_file(keep, "mine");
	chmod(victim, 0555);
}

/* @scenario SC-ai-contain-d185-repair */
static void test_the_drop_gives_the_user_the_bits_of_every_folder_of_the_users_own_below_the_room(void)
{
	WpeContainRoom r;
	char layers[PATH_MAX], work[PATH_MAX], hidden[PATH_MAX], p[PATH_MAX], back[PATH_MAX], victim[PATH_MAX], keep[PATH_MAX];
	char link[PATH_MAX], *said;
	struct stat st;

	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(layers, sizeof layers, "%s/layers/0", r.path);
	mk_mode(layers, 0700);
	snprintf(work, sizeof work, "%s/work", layers);
	mk_mode(work, 0700);
	snprintf(hidden, sizeof hidden, "%s/work", work);
	mk_mode(hidden, 0000);
	snprintf(back, sizeof back, "%s", r.path);
	wpe_contain_room_drop(&r);
	chk_true("a room whose layers hold the kernel's closed folder is removed", gone(back));
	free(wpe_contain_notes_take());

	chk("another room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(back, sizeof back, "%s", r.path);
	wpe_contain_room_out(&r, "nobits", p, sizeof p);
	mk_mode(p, 0700);
	snprintf(hidden, sizeof hidden, "%s/inner", p);
	mk_mode(hidden, 0000);                      /* a folder a command closed, deep in what it wrote */
	chmod(p, 0000);
	wpe_contain_room_out(&r, "readonly", p, sizeof p);
	mk_mode(p, 0700);
	snprintf(hidden, sizeof hidden, "%s/sub", p);
	mk_mode(hidden, 0700);
	snprintf(hidden, sizeof hidden, "%s/sub/file", p);
	mk_file(hidden, "x");
	snprintf(hidden, sizeof hidden, "%s/sub", p);
	chmod(hidden, 0555);                        /* a module cache: folders and files nobody may write */
	chmod(p, 0555);
	mk_victim(victim, sizeof victim, keep, sizeof keep);
	wpe_contain_room_out(&r, "to-victim", link, sizeof link);
	if (symlink(victim, link) != 0)
		printf("FAIL: symlink: %s\n", strerror(errno));
	wpe_contain_room_drop(&r);
	chk_true("a room with closed and read-only folders of the user's own is removed", gone(back));
	said = wpe_contain_notes_take();
	chk_true("and nothing is said of a loss", said == NULL || strstr(said, "could not be removed") == NULL);
	free(said);
	chk("with its record", room_records(), 0);
	chk_true("the folder a link led to is untouched", lstat(keep, &st) == 0);
	chk_true("and so are its bits", lstat(victim, &st) == 0 && (st.st_mode & 0777) == 0555);
	chmod(victim, 0700);
	unlink(keep);
	rmdir(victim);
}

/* @scenario SC-ai-contain-d185-r38-busy */
static void test_a_busy_rooms_drop_is_deferred_and_its_seal_refused(void)
{
	WpeContainRoom r, held;
	WpeChildSpec spec;
	char *argv[4], go[PATH_MAX], script[2 * PATH_MAX], back[PATH_MAX], out[OUT_MAX];
	Run run;
	int base = room_records(), rc;

	snprintf(go, sizeof go, "%s/go-busy", root);
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	unlink(go);
	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(back, sizeof back, "%s", r.path);
	snprintf(script, sizeof script, "while [ ! -e '%s' ]; do sleep 0.05; done", go);
	memset(&run, 0, sizeof run);
	spec_sh(&spec, argv, script, hook_ws);
	wpe_contain_start_gives(&r, NULL);
	rc = wpe_contain_start(&wpe_contain_git, &spec, &run.c, on_ended, &run);
	wpe_contain_start_gives(NULL, NULL);
	chk("a start given a room starts, with the sandbox off", rc, 0);
	held = r;
	chk("a seal of the room of a start that still runs is refused", wpe_contain_room_seal(&held), -1);
	reset_notes();
	wpe_contain_room_drop(&r);
	chk_true("the drop clears the caller's handle", r.path[0] == '\0');
	chk_true("and removes nothing: the folder stands", !gone(back));
	chk("and the record stands", room_records(), base + 1);
	chk_true("the trace says the drop was deferred", strstr(traced, "contain room drop deferred") != NULL);
	mk_file(go, "now");
	wait_for_end(&run, "the busy room's start");
	read_all(&run, out, sizeof out);
	wpe_contain_watch_flush();
	chk_true("once the start ended the room is gone", gone(back));
	chk("with its record", room_records(), base);
	chk_true("and the trace says it was dropped", strstr(traced, "contain room dropped") != NULL);
	unlink(go);
}

#define OWN_END_POLL_MS    1000     /* one look at the owner's wake pipe */
#define OWN_END_POLLS      30       /* looks before the row gives up */

/* @scenario SC-ai-contain-d185-r38-own-end */
static void test_a_room_is_free_when_its_start_was_reaped_by_the_callers_own_wait(void)
{
	WpeContainRoom r;
	WpeChildSpec spec;
	char *argv[4], back[PATH_MAX], out[OUT_MAX];
	struct pollfd pfd;
	Run run;
	int base = room_records(), rc, wstatus = 0, looks = 0;

	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(back, sizeof back, "%s", r.path);
	memset(&run, 0, sizeof run);
	spec_sh(&spec, argv, "echo done", hook_ws);
	wpe_contain_start_gives(&r, NULL);
	rc = wpe_contain_start(&wpe_contain_git, &spec, &run.c, on_ended, &run);
	wpe_contain_start_gives(NULL, NULL);
	chk("the start runs", rc, 0);
	pfd.fd = wpe_child_wake_fd();
	pfd.events = POLLIN;
	pfd.revents = 0;
	/* the way a caller that waits for its own answer learns the end: from the owner's slot, never reported */
	while (wpe_child_ended(&run.c, &wstatus) != WPE_CHILD_ENDED && looks++ < OWN_END_POLLS)
		poll(&pfd, 1, OWN_END_POLL_MS);
	chk("the caller learnt the end from the slot", wpe_child_ended(&run.c, &wstatus), WPE_CHILD_ENDED);
	wpe_child_release(&run.c);
	read_all(&run, out, sizeof out);
	wpe_contain_room_drop(&r);
	chk_true("the room of a start the owner was never told of is removed at once, its shell gone", gone(back));
	chk("with its record", room_records(), base);
	chk("and the report of the end never came", run.calls, 0);
}

/* @scenario SC-ai-contain-d185-r38-free */
static void test_a_room_whose_start_did_not_start_is_free_to_drop(void)
{
	WpeContainRoom r;
	WpeChildSpec spec;
	char *argv[4], back[PATH_MAX];
	Run run;
	int base = room_records(), rc;

	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(back, sizeof back, "%s", r.path);
	memset(&run, 0, sizeof run);
	spec_sh(&spec, argv, "echo never", back);
	wpe_contain_start_gives(&r, NULL);
	rc = wpe_contain_start(NULL, &spec, &run.c, on_ended, &run);        /* no profile: the gate refuses it */
	wpe_contain_start_gives(NULL, NULL);
	chk("a start that names no profile is refused", rc, -1);
	wpe_contain_room_drop(&r);
	chk_true("the room of a start that did not start is removed at once", gone(back));
	chk("with its record", room_records(), base);
}

static WpeContainRoom nested_room;
static Run nested_run;
static int nested_rc = 1, nested_calls, nested_refused_rc;

/** nested_replay - A replay that starts a git of its own, as the apply replay of a later pass does. */
static int nested_replay(const char *path, char *text, size_t len, WpeJournalSay say, void *data)
{
	WpeChildSpec spec;
	char *argv[4];

	(void)path; (void)text; (void)len; (void)say; (void)data;
	nested_calls++;
	memset(&nested_run, 0, sizeof nested_run);
	spec_sh(&spec, argv, "echo nested", hook_ws);
	if (wpe_contain_room_make(&nested_room, WPE_ROOM_START) != 0)
		return WPE_JOURNAL_DONE;
	wpe_contain_start_gives(&nested_room, NULL);
	nested_rc = wpe_contain_start(&wpe_contain_git, &spec, &nested_run.c, on_ended, &nested_run);
	wpe_contain_start_gives(NULL, NULL);
	if (nested_rc == 0) {
		char out[OUT_MAX];

		wait_for_end(&nested_run, "the nested start");      /* as a replay does: it waits for its own git */
		read_all(&nested_run, out, sizeof out);
	}
	spec_sh(&spec, argv, "echo refused", hook_ws);
	nested_refused_rc = wpe_contain_start(NULL, &spec, &nested_run.c, on_ended, &nested_run);   /* the replay's last start fails, so its reason is left behind */
	return WPE_JOURNAL_DONE;
}

#define BOUND_LOW         5      /* entries a drop removes in the rows of the bound */
#define BOUND_FILES       12     /* files the rows put in a room, past that bound */
#define ROOMS_PAST_TABLE  34     /* more rooms than the editor has places for (32) */

/** room_fill - Put BOUND_FILES files in the room's out/. */
static void room_fill(const WpeContainRoom *r)
{
	char folder[PATH_MAX], file[PATH_MAX + 32];
	int i;

	wpe_contain_room_out(r, "many", folder, sizeof folder);
	mk_dir(folder);
	for (i = 0; i < BOUND_FILES; i++) {
		snprintf(file, sizeof file, "%s/f%d", folder, i);
		mk_file(file, "x");
	}
}

/** room_records_remove - Take away every room record of the test's state folder, by name. */
static void room_records_remove(void)
{
	char dir[PATH_MAX], path[PATH_MAX];
	struct dirent *e;
	DIR *d;

	snprintf(dir, sizeof dir, "%s/state/ai-watch", root);
	d = opendir(dir);
	while (d && (e = readdir(d)) != NULL)
		if (strncmp(e->d_name, "room-", 5) == 0) {
			test_path_join(path, sizeof path, dir, e->d_name);
			unlink(path);
		}
	if (d)
		closedir(d);
}

/* @scenario SC-ai-contain-d185-bound */
static void test_a_room_past_the_bound_stays_and_does_not_use_up_a_place_in_the_table(void)
{
	WpeContainRoom r[ROOMS_PAST_TABLE];
	char path[ROOMS_PAST_TABLE][PATH_MAX], *notes;
	int i, made = 0, standing = 0, base = room_records();

	wpe_contain_drop_bound_set(BOUND_LOW);
	reset_notes();
	for (i = 0; i < ROOMS_PAST_TABLE; i++) {
		if (wpe_contain_room_make(&r[i], WPE_ROOM_START) != 0)
			break;
		made++;
		snprintf(path[i], sizeof path[i], "%s", r[i].path);
		room_fill(&r[i]);
		wpe_contain_room_drop(&r[i]);
		if (!gone(path[i]))
			standing++;
	}
	wpe_contain_drop_bound_set(0);
	chk("every room could be made, however many stayed before it", made, ROOMS_PAST_TABLE);
	chk("every room past the bound stayed", standing, ROOMS_PAST_TABLE);
	chk("each kept its record", room_records(), base + ROOMS_PAST_TABLE);
	chk_true("the loss was said at once on the status row", strstr(said, "could not be removed") != NULL);
	notes = wpe_contain_notes_take();
	chk_true("and kept for the notes", notes != NULL && strstr(notes, "could not be removed") != NULL);
	free(notes);
	chk_true("a handle of a room that stayed is cleared", r[0].path[0] == '\0');
	for (i = 0; i < made; i++)
		rm_tree(path[i]);
	room_records_remove();
}

/* @scenario SC-ai-contain-d185-replay-keep */
static void test_a_dead_editors_room_that_cannot_be_dropped_keeps_its_record_and_says_only_what_happened(void)
{
	WpeContainRoom r;
	char back[PATH_MAX], rec[PATH_MAX], dir[PATH_MAX], state[PATH_MAX], other[PATH_MAX];
	struct dirent *e;
	DIR *d;
	char *notes;

	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(back, sizeof back, "%s", r.path);
	room_fill(&r);
	snprintf(state, sizeof state, "%s/state", root);
	snprintf(dir, sizeof dir, "%s/ai-watch", state);
	snprintf(other, sizeof other, "%s/other-state3", root);
	rec[0] = '\0';
	d = opendir(dir);
	while (d && (e = readdir(d)) != NULL)
		if (strncmp(e->d_name, "room-", 5) == 0)
			test_path_join(rec, sizeof rec, dir, e->d_name);
	if (d)
		closedir(d);
	chk_true("its record is there", rec[0] != '\0');
	if (rec[0] == '\0') {
		wpe_contain_room_drop(&r);
		return;
	}
	jfile_set(rec, "pid", "2147483646");
	mk_dir(other);
	wpe_contain_drop_bound_set(BOUND_LOW);
	wpe_contain_state_set(other);
	wpe_contain_state_set(state);
	wpe_contain_journals_replay();
	chk_true("the room that could not be emptied stands", !gone(back));
	chk_true("its record stands for a later start", !gone(rec));
	notes = wpe_contain_notes_take();
	chk_true("the line says it could not be removed", notes != NULL && strstr(notes, "could not be removed") != NULL);
	chk_true("and never that it was removed", notes == NULL || strstr(notes, "was removed") == NULL);
	free(notes);
	wpe_contain_drop_bound_set(0);
	wpe_contain_state_set(other);
	wpe_contain_state_set(state);
	wpe_contain_journals_replay();
	chk_true("a later start drops it", gone(back));
	chk_true("with its record", gone(rec));
	notes = wpe_contain_notes_take();
	chk_true("and says it was removed", notes != NULL && strstr(notes, "was removed") != NULL);
	free(notes);
	wpe_contain_room_drop(&r);
	rmdir(other);
}

/* @scenario SC-ai-contain-d185-r38-nested */
static void test_a_start_inside_a_replay_does_not_take_the_room_of_the_start_that_ran_it(void)
{
	WpeContainRoom outer;
	WpeChildSpec spec;
	char *argv[4], state[PATH_MAX], other[PATH_MAX], dir[PATH_MAX], rec[PATH_MAX], head[256], boot[WPE_JOURNAL_BOOT_MAX], boot_word[WPE_JOURNAL_BOOT_MAX * 3], text[512];
	char out[OUT_MAX];
	Run first;
	int rc;

	if (!a_sandbox_is_there())
		return;
	snprintf(hook_ws, sizeof hook_ws, "%s/ws", root);
	snprintf(state, sizeof state, "%s/state", root);
	snprintf(other, sizeof other, "%s/other-state2", root);
	snprintf(dir, sizeof dir, "%s/ai-watch", state);
	test_path_join(rec, sizeof rec, dir, "rtst-2147483646-1");
	wpe_procid_boot(boot, sizeof boot);
	if (wpe_journal_word_put(boot_word, sizeof boot_word, boot, strlen(boot)) == 0)
		boot_word[0] = '\0';
	snprintf(head, sizeof head, "XWPE-JOURNAL rtst 1\nowner 2147483646 1 %s\n", boot_word);
	snprintf(text, sizeof text, "%sEND 2\n", head);
	mk_dir(other);
	wpe_journal_kind("rtst", nested_replay);
	jfile_write(rec, text, strlen(text));
	wpe_contain_state_set(other);
	wpe_contain_state_set(state);                /* the records are looked at again, by the next start */
	nested_rc = 1;
	nested_calls = 0;
	chk("an outer room is made", wpe_contain_room_make(&outer, WPE_ROOM_START), 0);
	memset(&first, 0, sizeof first);
	spec_sh(&spec, argv, "echo outer", hook_ws);
	reset_notes();
	wpe_contain_start_gives(&outer, NULL);
	rc = wpe_contain_start(&wpe_contain_git, &spec, &first.c, on_ended, &first);
	wpe_contain_start_gives(NULL, NULL);
	chk("the replay ran inside the outer start", nested_calls, 1);
	chk("the outer start, whose replay started a git of its own, still got its room", rc, 0);
	chk("and the nested start got its own", nested_rc, 0);
	chk("a start of the replay that failed", nested_refused_rc, -1);
	chk("its reason does not survive into the outer start that was made",
	    wpe_contain_start_not_made(), WPE_CONTAIN_NOT_MADE_NONE);
	if (rc == 0) {
		wait_for_end(&first, "the outer start");
		read_all(&first, out, sizeof out);
	}
	wpe_contain_room_drop(&outer);
	wpe_contain_room_drop(&nested_room);
	unlink(rec);
	rmdir(other);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-d185-links */
static void test_the_drop_never_follows_a_link_out_of_the_room(void)
{
	WpeContainRoom r;
	char victim[PATH_MAX], keep[PATH_MAX], link[PATH_MAX], back[PATH_MAX];

	snprintf(victim, sizeof victim, "%s/victim", root);
	mk_dir(victim);
	snprintf(keep, sizeof keep, "%s/keep", victim);
	mk_file(keep, "mine");
	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	wpe_contain_room_out(&r, "to-victim", link, sizeof link);
	if (symlink(victim, link) != 0)
		printf("FAIL: symlink: %s\n", strerror(errno));
	snprintf(back, sizeof back, "%s", r.path);
	wpe_contain_room_drop(&r);
	chk_true("the room is gone", gone(back));
	chk_true("what its link led to is untouched", !gone(keep));
	unlink(keep);
	rmdir(victim);
}

/* How many times the plain unlinks of the same files the drop of a room may take, and a floor under it for
   a file system where both are a few milliseconds. */
#define DROP_YARDSTICK_RATIO_MAX 6
#define DROP_FLOOR_MS 50

/** fill_with_files - Make @count one-byte files f00000, f00001 ... in @folder. */
static void fill_with_files(const char *folder, int count)
{
	char file[PATH_MAX + 32];
	int i;

	for (i = 0; i < count; i++) {
		FILE *fp;

		snprintf(file, sizeof file, "%s/f%05d", folder, i);
		fp = fopen(file, "w");
		if (fp) {
			fputs("x", fp);
			fclose(fp);
		}
	}
}

/* @scenario SC-ai-contain-d185-time */
static void test_the_drop_of_ten_thousand_files_is_quick(void)
{
	WpeContainRoom r;
	char folder[PATH_MAX], file[PATH_MAX + 32], back[PATH_MAX];
	struct timespec t0, t1;
	long ms;
	int i;

	long yard_ms;

	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	wpe_contain_room_out(&r, "copy", folder, sizeof folder);
	mk_dir(folder);
	fill_with_files(folder, 10000);
	/* The yardstick: the same ten thousand files in a folder of their own, taken away one unlink at a time
	   on this machine.  The drop of a room may cost a small multiple of that, never more: a clock in
	   milliseconds failed on OpenBSD, where a file system takes seconds to unlink them. */
	snprintf(back, sizeof back, "%s/yardstick", root);
	make_dir(back);
	fill_with_files(back, 10000);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (i = 0; i < 10000; i++) {
		snprintf(file, sizeof file, "%s/f%05d", back, i);
		unlink(file);
	}
	rmdir(back);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	yard_ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
	snprintf(back, sizeof back, "%s", r.path);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	wpe_contain_room_drop(&r);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
	printf("note: the drop of a room with 10000 files took %ld ms, unlinking them one by one %ld ms\n", ms, yard_ms);
	chk_true("the room with ten thousand files is gone", gone(back));
	chk_true("and it cost no more than a few times the plain unlinks", ms <= DROP_YARDSTICK_RATIO_MAX * (yard_ms + 1) + DROP_FLOOR_MS);
}

/* @scenario SC-ai-contain-d185-time */
static void test_a_room_costs_little_per_start(void)
{
	WpeContainRoom r;
	struct timespec t0, t1;
	double per;
	int i, n = 100;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (i = 0; i < n; i++) {
		if (wpe_contain_room_make(&r, WPE_ROOM_START) != 0) {
			printf("FAIL: a room is made, round %d\n", i);
			return;
		}
		wpe_contain_room_drop(&r);
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	per = ((double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6) / n;
	printf("note: a room with its record costs %.2f ms to make and drop\n", per);
	chk_true("a room costs under 100 ms per start", per < 100.0);
}

/* @scenario SC-ai-contain-d185-replay */
static void test_the_room_of_an_editor_that_is_gone_is_dropped_by_the_next_one(void)
{
	WpeContainRoom r;
	char back[PATH_MAX], rec[PATH_MAX], dir[PATH_MAX], state[PATH_MAX], other[PATH_MAX];
	struct dirent *e;
	DIR *d;
	char *said;

	chk("a room is made", wpe_contain_room_make(&r, WPE_ROOM_START), 0);
	snprintf(back, sizeof back, "%s", r.path);
	snprintf(state, sizeof state, "%s/state", root);
	snprintf(dir, sizeof dir, "%s/ai-watch", state);
	rec[0] = '\0';
	d = opendir(dir);
	while (d && (e = readdir(d)) != NULL)
		if (strncmp(e->d_name, "room-", 5) == 0)
			test_path_join(rec, sizeof rec, dir, e->d_name);
	if (d)
		closedir(d);
	chk_true("its record is there", rec[0] != '\0');
	if (rec[0] == '\0') {
		wpe_contain_room_drop(&r);
		return;
	}
	wpe_contain_state_set(state);
	wpe_contain_journals_replay();
	chk_true("an editor that runs leaves the room of its own alone", !gone(back));
	jfile_set(rec, "pid", "2147483646");
	snprintf(other, sizeof other, "%s/other-state", root);
	mk_dir(other);
	wpe_contain_state_set(other);
	wpe_contain_state_set(state);                /* another state folder and back: its records are looked at again */
	wpe_contain_journals_replay();
	chk_true("the room of an editor that is gone is dropped", gone(back));
	chk_true("with its record", gone(rec));
	said = wpe_contain_notes_take();
	chk_true("and one line says so", said != NULL && strstr(said, "private copy") != NULL);
	free(said);
	wpe_contain_room_drop(&r);                   /* the table still holds it: nothing is left to remove */
	rmdir(other);
}

/* @scenario SC-ai-contain-d185-c-stream-digest */
static void test_a_digest_made_in_steps_is_the_digest_made_at_once(void)
{
	static const char msg[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	char whole[WPE_RUNHASH_HEX], steps[WPE_RUNHASH_HEX];
	WpeRunHashStream s;
	size_t cut, n = sizeof msg - 1;

	wpe_runhash_sha256_hex(msg, n, whole);
	for (cut = 0; cut <= n; cut += 7) {
		wpe_runhash_stream_begin(&s);
		wpe_runhash_stream_add(&s, msg, cut);
		wpe_runhash_stream_add(&s, msg + cut, n - cut);
		wpe_runhash_stream_hex(&s, steps);
		chk_true("a digest cut in two is the same digest", strcmp(whole, steps) == 0);
	}
	wpe_runhash_stream_begin(&s);
	wpe_runhash_stream_hex(&s, steps);
	chk_true("the digest of nothing", !strcmp(steps, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
}

/** What a staged file holds: the bytes of @rel below the room's `in/`, "" when it is not there. */
static void staged_text(const WpeContainRoom *r, const char *rel, char *buf, size_t n)
{
	char in[PATH_MAX], path[PATH_MAX];
	FILE *fp;
	size_t got;

	buf[0] = '\0';
	wpe_contain_room_in(r, "", in, sizeof in);
	snprintf(path, sizeof path, "%s/%s", in, rel);
	fp = fopen(path, "r");
	if (!fp)
		return;
	got = fread(buf, 1, n - 1, fp);
	buf[got] = '\0';
	fclose(fp);
}

/* @scenario SC-ai-contain-d185-stage-entries */
static void test_the_stage_of_a_held_room_is_written_below_folder_descriptors(void)
{
	WpeContainRoom held, start;
	char in[PATH_MAX], path[PATH_MAX], back[256], target[PATH_MAX], src[PATH_MAX];
	struct stat st;
	int dirfd, other, from;

	snprintf(src, sizeof src, "%s/stage-src", root);
	mk_file(src, "copied bytes\n");
	chk("a held room is made", wpe_contain_room_make(&held, WPE_ROOM_HELD), 0);
	wpe_contain_room_in(&held, "", in, sizeof in);
	chk("a folder three deep is made", wpe_contain_room_in_dir(&held, "tree/a/b/c", &dirfd), 0);
	from = open(src, O_RDONLY);
	chk("a file is copied into it from a descriptor", wpe_contain_room_in_copy(&held, dirfd, "x.c", from, 0644), 0);
	close(from);
	staged_text(&held, "tree/a/b/c/x.c", back, sizeof back);
	chk_true("with the bytes it was given", strcmp(back, "copied bytes\n") == 0);
	snprintf(path, sizeof path, "%s/tree/a/b/c/x.c", in);
	chk_true("and a checkout's mode", lstat(path, &st) == 0 && (st.st_mode & 0777) == 0644);
	snprintf(path, sizeof path, "%s/tree/a/b", in);
	chk_true("the folders on the way are 0755", lstat(path, &st) == 0 && (st.st_mode & 0777) == 0755);
	from = open(src, O_RDONLY);
	chk("a name that exists is refused", wpe_contain_room_in_copy(&held, dirfd, "x.c", from, 0644), -1);
	close(from);
	chk("a text replaces a file whole", wpe_contain_room_in_put(&held, dirfd, "x.c", "new\0text", 8, 0755), 0);
	snprintf(path, sizeof path, "%s/tree/a/b/c/x.c", in);
	chk_true("with the executable mode it was given", lstat(path, &st) == 0 && (st.st_mode & 0777) == 0755 && st.st_size == 8);
	chk("a link is made as a link", wpe_contain_room_in_link(&held, dirfd, "l", "x.c"), 0);
	snprintf(path, sizeof path, "%s/tree/a/b/c/l", in);
	chk_true("and stays one", lstat(path, &st) == 0 && S_ISLNK(st.st_mode) && readlink(path, target, sizeof target) == 3);
	chk("a link that exists is refused", wpe_contain_room_in_link(&held, dirfd, "l", "y"), -1);
	chk("a name with a slash is no name", wpe_contain_room_in_link(&held, dirfd, "a/b", "y"), -1);
	close(dirfd);
	chk("a dot-dot is refused", wpe_contain_room_in_dir(&held, "tree/../x", &other), -1);
	chk("so is an absolute path", wpe_contain_room_in_dir(&held, "/tmp", &other), -1);
	chk("so is an empty component", wpe_contain_room_in_dir(&held, "tree//x", &other), -1);
	chk("and a trailing slash", wpe_contain_room_in_dir(&held, "tree/x/", &other), -1);
	snprintf(path, sizeof path, "%s/evil", in);
	snprintf(target, sizeof target, "%s/beyond", root);
	chk("the folder a planted link leads to", mkdir(target, 0755), 0);
	chk("a link is planted on the way", symlink(target, path), 0);
	chk("a link planted on the way is refused, never followed", wpe_contain_room_in_dir(&held, "evil/x", &other), -1);
	chk("and nothing is made beyond it", rmdir(target), 0);
	chk("the root of in/ is a folder to open", wpe_contain_room_in_dir(&held, "", &other), 0);
	close(other);
	wpe_contain_room_drop(&held);
	chk("a start room is not a stage", wpe_contain_room_make(&start, WPE_ROOM_START), 0);
	chk("no folder", wpe_contain_room_in_dir(&start, "tree", &other), -1);
	chk("no text", wpe_contain_room_in_put(&start, 0, "x", "x", 1, 0644), -1);
	wpe_contain_room_drop(&start);
}

/* ---- what the helper's channel says about a start: a typed outcome ------------ */

#define OUTCOME_TEXT_MAX 512
#define BAD_INTERPRETER_SCRIPT "#!/nonexistent/interpreter\n"
#define FAKE_HELPER_SHELL "/bin/sh"
/* The words of the channel as a shell prints them (octal, little endian):
   STARTED is 0x10000000, NORUN|ENOENT is 0x20000002, a wait status of exit 3
   is 0x300, REFUSED is 0x40000000 and the low bits the holds. */
#define FAKE_STARTED    "\\000\\000\\000\\020"
#define FAKE_EXIT_3     "\\000\\003\\000\\000"
#define FAKE_NORUN_ENOENT "\\002\\000\\000\\040"
#define FAKE_REFUSED_NO_LOCK "\\000\\000\\000\\100"
#define FAKE_REFUSED_HOST_IPC "\\010\\000\\000\\100"

typedef struct {
	const char *what;      /* the row's name */
	const char *script;    /* what the stand-in helper does on its channel */
	int outcome;           /* WPE_CHILD_OUTCOME_* it must be read as */
	int arg;               /* its argument (errno, holds) */
	int says;              /* wpe_contain_outcome_text returns 1 */
	const char *text;      /* a text that must be in the sentence, or NULL */
	int exit_code;         /* the exit number the owner reports for the child */
} ChannelCase;

#define EXIT_RAN_3      3
#define EXIT_NOT_RUN    127   /* a shell's number for a command that cannot be run */
#define EXIT_NOT_HELD   126   /* ... and for one that could not be held */
#define EXIT_WRAPPER_1  1     /* the wrapper's own status stands when the helper said nothing */

static const ChannelCase channel_cases[] = {
	{ "a start and its wait status is a command that ran",
	  "printf '" FAKE_STARTED FAKE_EXIT_3 "' >&0; exit 3", WPE_CHILD_OUTCOME_RAN, 0, 0, NULL, EXIT_RAN_3 },
	{ "a wait status with no start before it is still a command that ran",
	  "printf '" FAKE_EXIT_3 "' >&0; exit 3", WPE_CHILD_OUTCOME_RAN, 0, 0, NULL, EXIT_RAN_3 },
	{ "a program the helper could not execute is not run, with its errno",
	  "printf '" FAKE_NORUN_ENOENT "' >&0; exit 127", WPE_CHILD_OUTCOME_NORUN, ENOENT, 1,
	  "cannot run " FAKE_HELPER_SHELL ": No such file or directory\n", EXIT_NOT_RUN },
	{ "a refusal that names holds is told with them",
	  "printf '" FAKE_REFUSED_HOST_IPC "' >&0; exit 126", WPE_CHILD_OUTCOME_REFUSED, 8, 1,
	  "does not hold host-ipc for it", EXIT_NOT_HELD },
	{ "a refusal with no holds is the restrictions that could not be put on",
	  "printf '" FAKE_REFUSED_NO_LOCK "' >&0; exit 126", WPE_CHILD_OUTCOME_REFUSED, 0, 1,
	  "the restrictions could not be put on it", EXIT_NOT_HELD },
	{ "no word at all is a wrapper that failed before the helper ran",
	  "exit 1", WPE_CHILD_OUTCOME_UNSTARTED, 0, 1, "the sandbox could not be started", EXIT_WRAPPER_1 },
	{ "a start with no end word is a command that ran and whose end was not seen",
	  "printf '" FAKE_STARTED "' >&0; exit 1", WPE_CHILD_OUTCOME_LOST, 0, 0, NULL, EXIT_WRAPPER_1 }
};

/** make_script_with - A file with @text as its content, executable. */
static void make_script_with(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (!f) {
		printf("FAIL: make %s: %s\n", path, strerror(errno));
		fails++;
		return;
	}
	fputs(text, f);
	fclose(f);
	chmod(path, 0755);
}

/** run_fake_helper - Start a stand-in for the helper that writes @script's words on the channel.
    Return: the start's result; @r holds the child once it ended. */
static int run_fake_helper(const char *script, Run *r)
{
	extern char **environ;
	WpeChildSpec spec;
	WpeChildContain fake;
	char *argv[4];
	char *const shell[] = { FAKE_HELPER_SHELL, "-c", (char *)script, NULL };
	int rc;

	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, script, root);
	memset(&fake, 0, sizeof fake);
	fake.name = "the stand-in helper";
	fake.prog = FAKE_HELPER_SHELL;
	fake.envp = environ;
	fake.argv = shell;
	fake.supervised = 1;
	spec.origin = WPE_CHILD_ORIGIN_AI;
	spec.rest = wpe_contain_tool.rest;
	spec.reach = wpe_contain_tool.reach;
	spec.contain = &fake;
	rc = wpe_child_start(&spec, &r->c, on_ended, r);
	if (rc == 0)
		wait_for_end(r, "the stand-in helper's end");
	return rc;
}

/* @scenario SC-ai-contain-words-outcome */
static void test_the_channels_words_become_one_typed_outcome_and_one_sentence(void)
{
	char text[OUTCOME_TEXT_MAX];
	size_t i;
	Run r;

	for (i = 0; i < sizeof channel_cases / sizeof channel_cases[0]; i++) {
		const ChannelCase *c = &channel_cases[i];
		int says;

		reset_notes();
		text[0] = '\0';
		chk(c->what, run_fake_helper(c->script, &r), 0);
		chk("its outcome", r.c.outcome, c->outcome);
		chk("and the exit number it is reported with", WIFEXITED(r.status) ? WEXITSTATUS(r.status) : -1, c->exit_code);
		chk("and the argument of it", r.c.outcome_arg, c->arg);
		says = wpe_contain_outcome_text(&r.c, FAKE_HELPER_SHELL, text, sizeof text);
		chk("the sentence is written when the command did not run", says, c->says);
		if (c->text)
			chk_true("and says why in the editor's words", strstr(text, c->text) != NULL);
		if (c->outcome == WPE_CHILD_OUTCOME_NORUN)
			chk_true("a start that did not run is traced with its errno",
			         strstr(traced, "contain start norun errno=2") != NULL);
		if (c->outcome == WPE_CHILD_OUTCOME_UNSTARTED)
			chk_true("a start no helper answered is traced", strstr(traced, "contain start unstarted") != NULL);
		if (c->outcome == WPE_CHILD_OUTCOME_LOST)
			chk_true("a missing end word is traced", strstr(traced, "contain end word missing") != NULL);
		if (r.c.out_fd != WPE_CHILD_NO_FD) {
			close(r.c.out_fd);
			r.c.out_fd = WPE_CHILD_NO_FD;
		}
	}
}

/* Fill @buf with a path of @len bytes ("/aaaa...") */
static void overlay_path_of(char *buf, size_t len)
{
	memset(buf, 'a', len);
	buf[0] = '/';
	buf[len] = '\0';
}

/* @scenario SC-ai-agent-99 */
static void test_an_overlay_whose_options_fill_the_page_is_not_made(void)
{
	static char lower[5000];
	const char *upper = "/u", *work = "/w";
	/* The string bubblewrap builds: upperdir=/oldroot<U>,workdir=/oldroot<W>,lowerdir=/oldroot<L>,userxattr
	   = 17 + 2 + 17 + 2 + 18 + lower + 10 = lower + 66 for these two short folders */
	size_t fixed = 17 + 2 + 17 + 2 + 18 + 10;

	overlay_path_of(lower, 4095 - fixed);
	chk("options of 4095 bytes fit", wpe_contain_overlay_fits(lower, upper, work), 1);
	overlay_path_of(lower, 4096 - fixed);
	chk("options of 4096 bytes do not", wpe_contain_overlay_fits(lower, upper, work), 0);
	overlay_path_of(lower, 4095 - fixed);
	lower[10] = ',';
	chk("a comma is escaped and takes the byte that makes 4096", wpe_contain_overlay_fits(lower, upper, work), 0);
	overlay_path_of(lower, 4095 - fixed);
	lower[10] = ':';
	chk("a colon is escaped and takes the byte that makes 4096", wpe_contain_overlay_fits(lower, upper, work), 0);
	overlay_path_of(lower, 4095 - fixed);
	lower[10] = '\\';
	chk("a backslash is escaped and takes the byte that makes 4096", wpe_contain_overlay_fits(lower, upper, work), 0);
}

#define HELPER_LONG_LINE   300     /* a line of the sandbox's own words longer than the trace keeps */
#define HELPER_KEPT_HEAD   117     /* the first bytes of it that the trace keeps */
#define HELPER_KEPT_TAIL   80      /* the last bytes, where the reason is */

/* @scenario SC-ai-agent-99 */
static void test_a_long_line_of_the_sandbox_keeps_its_start_and_its_last_words(void)
{
	char line[HELPER_LONG_LINE + 1], want[HELPER_KEPT_HEAD + 3 + HELPER_KEPT_TAIL + 1];
	const char *at;
	size_t i;

	for (i = 0; i < HELPER_LONG_LINE; i++)
		line[i] = (char)('a' + i % 26);
	line[HELPER_LONG_LINE] = '\0';
	memcpy(want, line, HELPER_KEPT_HEAD);
	memcpy(want + HELPER_KEPT_HEAD, "...", 3);
	memcpy(want + HELPER_KEPT_HEAD + 3, line + HELPER_LONG_LINE - HELPER_KEPT_TAIL, HELPER_KEPT_TAIL);
	want[sizeof want - 1] = '\0';
	reset_notes();
	wpe_child_helper_stream_line(line, HELPER_LONG_LINE);
	at = strstr(traced, "contain helper said: ");
	chk_true("the long line is traced", at != NULL);
	if (at)
		chk_true("it keeps its first 117 bytes, '...', and its last 80", strncmp(at + 21, want, sizeof want - 1) == 0 &&
		         at[21 + sizeof want - 1] == '\n');
}

/* @scenario SC-ai-contain-words-norun */
static void test_a_program_the_helper_cannot_execute_is_told_as_not_run_with_its_errno(void)
{
	WpeChildSpec spec;
	char *argv[4], *bad[2], ws[PATH_MAX], prog[PATH_MAX], text[OUTCOME_TEXT_MAX], want[PATH_MAX + OUTCOME_TEXT_MAX];
	char out[OUT_MAX];
	Run r;

	if (!a_sandbox_is_there())
		return;
	snprintf(ws, sizeof ws, "%s/ws", root);
	snprintf(prog, sizeof prog, "%s/ws/badinterp", root);
	make_script_with(prog, BAD_INTERPRETER_SCRIPT);
	memset(&r, 0, sizeof r);
	reset_notes();
	spec_sh(&spec, argv, "", ws);
	bad[0] = prog;
	bad[1] = NULL;
	spec.argv = bad;
	chk("the start is made", wpe_contain_start(&wpe_contain_tool, &spec, &r.c, on_ended, &r), 0);
	wait_for_end(&r, "the end of a command the helper could not execute");
	read_all(&r, out, sizeof out);
	chk("the helper told the channel it did not run it", r.c.outcome, WPE_CHILD_OUTCOME_NORUN);
	chk("with the errno of the exec", r.c.outcome_arg, ENOENT);
	chk("so the child ends as a command that cannot run (127)", WIFEXITED(r.status) ? WEXITSTATUS(r.status) : -1, 127);
	chk("the editor writes the sentence", wpe_contain_outcome_text(&r.c, prog, text, sizeof text), 1);
	/* The program is there and its interpreter is not: the sentence names the
	   interpreter, as a shell does, before the reason. */
	snprintf(want, sizeof want, "cannot run %s: bad interpreter /nonexistent/interpreter: "
	         "No such file or directory\n", prog);
	chk_true("it is the 'cannot run' text with the program, its missing interpreter and the reason",
	         strcmp(text, want) == 0);
	chk_true("and the trace has the errno", strstr(traced, "contain start norun errno=2") != NULL);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* ---- the pin: a place of the sandbox is the folder that was planned --------------------------- */

/** pin_expect - The entry the view should hold for @path: "DEV:INO:PATH" of what a stat of it says. */
static int pin_expect(char *out, size_t n, const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return -1;
	snprintf(out, n, "%llu:%llu:%s", (unsigned long long)st.st_dev, (unsigned long long)st.st_ino, path);
	return 0;
}

/** pin_count_of - How many pins of @v are of @path. */
static size_t pin_count_of(const WpeContainView *v, const char *path)
{
	const char *kept;
	size_t i, n = 0;

	for (i = 0; i < v->pins.n; i++) {
		kept = wpe_pin_entry_path(v->pins.v[i]);
		if (kept && strcmp(kept, path) == 0)
			n++;
	}
	return n;
}

/** pin_is_exact - Is there exactly one pin of @path, and is it the identity a stat of the place gives? */
static int pin_is_exact(const WpeContainView *v, const char *path)
{
	char want[PATH_MAX + 64];
	size_t i;

	if (pin_expect(want, sizeof want, path) != 0 || pin_count_of(v, path) != 1)
		return 0;
	for (i = 0; i < v->pins.n; i++)
		if (strcmp(v->pins.v[i], want) == 0)
			return 1;
	return 0;
}

/** pin_is_link - Is @path a link (not followed)? */
static int pin_is_link(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

/** pin_put_back - Undo a swap: remove the link at @place and give it back the folder renamed to "@place.aside". */
static void pin_put_back(const char *place)
{
	char aside[PATH_MAX + 8];

	snprintf(aside, sizeof aside, "%s.aside", place);
	unlink(place);
	if (rename(aside, place) != 0)
		printf("FAIL: put back %s: %s\n", place, strerror(errno));
}

/** pin_places - Every distinct place of @v in pin order into @out (at most @max); the count. */
static size_t pin_places(const WpeContainView *v, const char **out, size_t max)
{
	const WpeContainList *lists[6];
	size_t i, k, j, n = 0;
	int dup;

	lists[0] = &v->system;
	lists[1] = &v->roots;
	lists[2] = &v->grants;
	lists[3] = &v->rw;
	lists[4] = &v->ro;
	lists[5] = &v->sockets;
	for (i = 0; i < 6; i++)
		for (k = 0; k < lists[i]->n && n < max; k++) {
			dup = 0;
			for (j = 0; j < n; j++)
				dup = dup || strcmp(out[j], lists[i]->v[k]) == 0;
			if (!dup)
				out[n++] = lists[i]->v[k];
		}
	if (v->helper && v->helper[0] && n < max) {
		dup = 0;
		for (j = 0; j < n; j++)
			dup = dup || strcmp(out[j], v->helper) == 0;
		if (!dup)
			out[n++] = v->helper;
	}
	return n;
}

#define PIN_PLACES_MAX 64

/* @scenario SC-ai-contain-pin-places */
static void test_a_view_pins_every_place_it_binds(void)
{
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	const char *places[PIN_PLACES_MAX], *kept;
	char root[PATH_MAX], ws[PATH_MAX], grant[PATH_MAX], readf[PATH_MAX], cargo[PATH_MAX], pathdir[PATH_MAX];
	char target[PATH_MAX], sock[PATH_MAX], helper[PATH_MAX], path[PATH_MAX * 2], *saved_path;
	size_t i, n;

	if (!the_host_mount_table_is_there("a view pins every place it binds"))
		return;
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(ws, sizeof ws, root, "ws");
	hv_path(grant, sizeof grant, root, "data");
	hv_path(readf, sizeof readf, root, "real");
	hv_path(cargo, sizeof cargo, root, "home/.cargo");
	hv_path(pathdir, sizeof pathdir, root, "home/pbin");
	hv_path(target, sizeof target, root, "real2");
	hv_path(sock, sizeof sock, root, "run/agent");
	hv_path(helper, sizeof helper, root, "T/x/xwpe-contain");
	hv_dirs(root, "home/.cargo");
	hv_dirs(root, "home/pbin");
	mk_file(helper, "helper");
	chk("the agent's socket is made", test_plant_socket(sock), 0);
	snprintf(granted_folder, sizeof granted_folder, "%s", grant);
	wpe_contain_grants_set(one_grant);
	setenv(WPE_CONTAIN_ENV_READ, readf, 1);
	saved_path = getenv("PATH") ? strdup(getenv("PATH")) : NULL;
	snprintf(path, sizeof path, "%s:/usr/bin:/bin", pathdir);
	setenv("PATH", path, 1);
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	snprintf(sys.helper, sizeof sys.helper, "%s", helper);
	sys.supervised = 1;
	spec.cwd = ws;
	chk("the assistant's view is made", wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	chk_true("and not refused", v.refused_why == NULL);
	chk_true("the workspace is shown", list_has(&v.roots, ws));
	chk_true("the granted folder is shown", list_has(&v.grants, grant));
	chk_true("the folder listed to read is shown", list_has(&v.ro, readf));
	chk_true("the toolchain home is shown", list_has(&v.ro, cargo));
	chk_true("the PATH folder is shown", list_has(&v.ro, pathdir));
	chk_true("the helper is the view's", v.helper && strcmp(v.helper, helper) == 0);
	wpe_contain_list_add(&v.ro, target);
	wpe_contain_list_add(&v.sockets, sock);
	wpe_contain_list_free(&v.pins);
	chk("the places added by hand are pinned too", wpe_contain_test_view_pin(&v), 0);
	chk_true("and not refused", v.refused_why == NULL);
	n = pin_places(&v, places, PIN_PLACES_MAX);
	chk_true("the lists hold places of each kind", n > 8);
	chk("one pin for each distinct place, no more", (long)v.pins.n, (long)n);
	for (i = 0; i < n; i++) {
		/* a system link (/bin) is pinned at the path the vector binds, with the identity of what it leads to */
		chk_true(places[i], pin_is_exact(&v, places[i]));
		kept = i < v.pins.n ? wpe_pin_entry_path(v.pins.v[i]) : NULL;
		chk_true("the pins are in the order of the lists, the helper last", kept && strcmp(kept, places[i]) == 0);
	}
	wpe_contain_view_free(&v);
	if (saved_path) {
		setenv("PATH", saved_path, 1);
		free(saved_path);
	} else {
		unsetenv("PATH");
	}
	unsetenv(WPE_CONTAIN_ENV_READ);
	wpe_contain_grants_set(NULL);
	hv_restore(root);
}

/* @scenario SC-ai-contain-pin-swap-before */
static void test_a_place_that_became_a_link_before_the_pin_refuses_the_view(void)
{
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	WpeContainPlan plan;
	char root[PATH_MAX], ws[PATH_MAX], readf[PATH_MAX], home[PATH_MAX], *argv[4];
	int planned;

	if (!pin_rows_here("a place that became a link before the pin"))
		return;
	if (!the_host_mount_table_is_there("a place that became a link before the pin"))
		return;
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(ws, sizeof ws, root, "ws");
	hv_path(readf, sizeof readf, root, "real");
	hv_path(home, sizeof home, root, "home");
	setenv(WPE_CONTAIN_ENV_READ, readf, 1);
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	spec.cwd = ws;
	wpe_contain_test_swap_arm(WPE_CONTAIN_SWAP_BEFORE_PIN, readf, home);
	chk("the view is made", wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	chk_true("the swap happened: the folder is a link to the home", pin_is_link(readf));
	chk_true("the view is refused", v.refused_why != NULL);
	chk_true("with the sentence that names the folder", strstr(v.refused_say, readf) != NULL &&
	         strstr(v.refused_say, "was replaced while the command was being started, so nothing was run.") != NULL);
	chk_true("and says what to do next", strstr(v.refused_say, "Start it again once nothing is changing that folder.") != NULL);
	wpe_contain_view_free(&v);
	wpe_contain_test_swap_arm(WPE_CONTAIN_SWAP_BEFORE_PIN, NULL, NULL);
	pin_put_back(readf);
	if (a_sandbox_is_there()) {
		wpe_contain_test_swap_arm(WPE_CONTAIN_SWAP_BEFORE_PIN, readf, home);
		spec_sh(&spec, argv, "echo x", ws);
		planned = wpe_contain_plan_make(&plan, &wpe_contain_tool, &spec);
		chk("the plan is made", planned, 0);
		chk_true("it refuses the start with the same sentence", plan.child.refusal &&
		         strstr(plan.child.refusal, readf) != NULL && strstr(plan.child.refusal, "was replaced") != NULL);
		chk_true("and makes no vector", plan.wrap == NULL);
		wpe_contain_plan_free(&plan);
		wpe_contain_test_swap_arm(WPE_CONTAIN_SWAP_BEFORE_PIN, NULL, NULL);
		setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	}
	unsetenv(WPE_CONTAIN_ENV_READ);
	hv_restore(root);
}

/* @scenario SC-ai-contain-pin-link-above */
static void test_a_link_above_a_place_refuses_the_pin_and_a_system_link_does_not(void)
{
	char root[PATH_MAX], above[PATH_MAX], aside[PATH_MAX], home[PATH_MAX], place[PATH_MAX];
	unsigned long long dev = 0, ino = 0, want_dev = 0, want_ino = 0;
	struct stat st, lst;
	int rc;

	if (!pin_rows_here("a link above a place refuses the pin"))
		return;
	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "po/tool/bin");
	hv_dirs(root, "home/tool/bin");
	hv_path(above, sizeof above, root, "po");
	hv_path(aside, sizeof aside, root, "po.aside");
	hv_path(home, sizeof home, root, "home");
	hv_path(place, sizeof place, root, "po/tool/bin");
	chk("before the swap the place is pinned", wpe_pin_id(place, &dev, &ino), 0);
	chk("rename the folder above aside", rename(above, aside), 0);
	chk("and put a link to a home with the same inner name at its name", symlink(home, above), 0);
	chk_true("a stat of the place now succeeds and says a folder (it follows the link above)",
	         stat(place, &st) == 0 && S_ISDIR(st.st_mode));
	chk_true("and lstat of the last name says a folder too, not a link",
	         lstat(place, &lst) == 0 && S_ISDIR(lst.st_mode));
	errno = 0;
	rc = wpe_pin_id(place, &dev, &ino);
	chk("the pin refuses it", rc, -1);
	chk("with ELOOP", errno, ELOOP);
	if (lstat("/bin", &lst) == 0 && S_ISLNK(lst.st_mode) && stat("/usr/bin", &st) == 0) {
		chk("a system link (/bin) is pinned", wpe_pin_id("/bin", &dev, &ino), 0);
		want_dev = (unsigned long long)st.st_dev;
		want_ino = (unsigned long long)st.st_ino;
		chk_true("with the identity of what it leads to (/usr/bin)", dev == want_dev && ino == want_ino);
	} else {
		test_observation(0, "a system link is pinned", "this system's /bin is not a link to /usr/bin (no merged /usr)");
	}
	rm_tree(root);
}

/* @scenario SC-ai-contain-pin-user-link-0555 */
static void test_a_link_in_a_folder_the_user_owns_is_not_followed_even_without_write_bits(void)
{
	char root[PATH_MAX], held[PATH_MAX], lnk[PATH_MAX], place[PATH_MAX], home[PATH_MAX];
	unsigned long long dev = 0, ino = 0;
	int rc;

	if (!pin_rows_here("a link in a folder the user owns is not followed"))
		return;
	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "held");
	hv_dirs(root, "home/sub");
	hv_path(held, sizeof held, root, "held");
	hv_path(lnk, sizeof lnk, root, "held/lnk");
	hv_path(home, sizeof home, root, "home");
	hv_path(place, sizeof place, root, "held/lnk/sub");
	chk("a link to the home is made in the user's folder", symlink(home, lnk), 0);
	chk("and the folder loses its write bits", chmod(held, 0555), 0);
	errno = 0;
	rc = wpe_pin_id(place, &dev, &ino);
	chk("the pin refuses the link although nobody can write the folder by its mode", rc, -1);
	chk("with ELOOP", errno, ELOOP);
	chmod(held, 0755);
	rm_tree(root);
}

/* @scenario SC-ai-contain-pin-store-profile */
static void test_a_store_profile_reached_through_user_links_is_pinned_at_its_real_path(void)
{
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	char root[PATH_MAX], ws[PATH_MAX], store_bin[PATH_MAX], profile[PATH_MAX], link_into[PATH_MAX], nix[PATH_MAX];
	char path[PATH_MAX * 2], *saved_path, store_env[PATH_MAX], written[PATH_MAX];

	if (!the_host_mount_table_is_there("a store profile reached through user links"))
		return;
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_dirs(root, "fake/store/abc-env/bin");
	hv_dirs(root, "fake/var/profiles");
	hv_path(ws, sizeof ws, root, "ws");
	hv_path(store_bin, sizeof store_bin, root, "fake/store/abc-env/bin");
	hv_path(store_env, sizeof store_env, root, "fake/store/abc-env");
	hv_path(link_into, sizeof link_into, root, "fake/var/profiles/p-1-link");
	hv_path(profile, sizeof profile, root, "fake/var/profiles/p");
	hv_path(nix, sizeof nix, root, "home/.nix-profile");
	hv_path(written, sizeof written, root, "home/.nix-profile/bin");
	chk("the generation link leads to the store", symlink(store_env, link_into), 0);
	chk("the profile link leads to the generation", symlink("p-1-link", profile), 0);
	chk("the home's link leads to the profile", symlink(profile, nix), 0);
	saved_path = getenv("PATH") ? strdup(getenv("PATH")) : NULL;
	snprintf(path, sizeof path, "%s:/usr/bin:/bin", written);
	setenv("PATH", path, 1);
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	spec.cwd = ws;
	chk("the view is made", wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	chk_true("and not refused", v.refused_why == NULL);
	chk_true("the folder is shown at its real path in the store", list_has(&v.ro, store_bin));
	chk_true("pinned there with its identity", pin_is_exact(&v, store_bin));
	chk_true("the name as the user wrote it is no place", pin_count_of(&v, written) == 0);
	wpe_contain_view_free(&v);
	if (saved_path) {
		setenv("PATH", saved_path, 1);
		free(saved_path);
	} else {
		unsetenv("PATH");
	}
	hv_restore(root);
}

/** pin_open_descriptors - How many descriptors this process holds, as /proc/self/fd lists them. */
static long pin_open_descriptors(void)
{
	DIR *d = opendir("/proc/self/fd");
	struct dirent *e;
	long n = 0;

	if (!d)
		return -1;
	while ((e = readdir(d)) != NULL)
		if (e->d_name[0] != '.')
			n++;
	closedir(d);
	return n;
}

#define PIN_MANY_PLACES 20

/* @scenario SC-ai-contain-pin-no-descriptor */
static void test_making_a_view_leaves_no_descriptor_open(void)
{
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	char root[PATH_MAX], ws[PATH_MAX], rel[64], place[PATH_MAX];
	long before, after;
	int i;

	if (!the_host_mount_table_is_there("making a view leaves no descriptor open"))
		return;
	if (hv_tree(root, sizeof root))
		return;
	hv_environment(root);
	hv_path(ws, sizeof ws, root, "ws");
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	spec.cwd = ws;
	for (i = 0; i < PIN_MANY_PLACES; i++) {
		snprintf(rel, sizeof rel, "many/p%d", i);
		hv_dirs(root, rel);
	}
	before = pin_open_descriptors();
	chk("the view is made", wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	for (i = 0; i < PIN_MANY_PLACES; i++) {
		snprintf(rel, sizeof rel, "many/p%d", i);
		hv_path(place, sizeof place, root, rel);
		wpe_contain_list_add(&v.ro, place);
	}
	chk("twenty places are added and pinned", wpe_contain_test_view_pin(&v), 0);
	chk_true("and every one is in the pins", v.pins.n >= PIN_MANY_PLACES);
	wpe_contain_view_free(&v);
	after = pin_open_descriptors();
	chk_true("the descriptors counted", before > 0 && after > 0);
	chk("the same number of descriptors is open after as before", after, before);
	hv_restore(root);
}

/* What a child of the Landlock rows says about itself by its exit code. */
#define LOCK_CHILD_OK                 0
#define LOCK_CHILD_NO_RULES           10    /* wpe_lock_apply refused the profile or failed */
#define LOCK_CHILD_PLANNED_UNREADABLE 11    /* the folder that was compared cannot be read */
#define LOCK_CHILD_HOME_READABLE      12    /* the home, behind the swapped link, can be read */
#define LOCK_CHILD_ENTRY_UNUSABLE     13    /* the entry that was granted cannot be written */
#define LOCK_CHILD_NO_FORK            14
#define LOCK_CHILD_WAIT_MS            10000   /* a child that only opens a file ends at once */

/** The paths a Landlock row's child tries once its rules are on. */
typedef struct {
	const char *compared_file;   /* a file of the folder that was compared (now renamed aside) */
	const char *link_file;       /* the same name through the swapped place: the home's file */
	const char *home_file;       /* the home's file by its own name */
	const char *entry_made;      /* a file the child creates in the granted entry */
} LockTries;

/** lock_can_read - Can this process open @path for reading? */
static int lock_can_read(const char *path)
{
	int fd = open(path, O_RDONLY);

	if (fd < 0)
		return 0;
	close(fd);
	return 1;
}

/** lock_probe_swapped - The child's tries for the row of a swapped folder: 0 when it holds. */
static int lock_probe_swapped(const LockTries *t)
{
	if (!lock_can_read(t->compared_file))
		return LOCK_CHILD_PLANNED_UNREADABLE;
	if (lock_can_read(t->link_file) || lock_can_read(t->home_file))
		return LOCK_CHILD_HOME_READABLE;
	return LOCK_CHILD_OK;
}

/** lock_probe_entry - The child's tries for the row of an entry granted alone: 0 when it can write the entry. */
static int lock_probe_entry(const LockTries *t)
{
	int fd = open(t->entry_made, O_WRONLY | O_CREAT, 0600);

	if (fd < 0)
		return LOCK_CHILD_ENTRY_UNUSABLE;
	close(fd);
	return LOCK_CHILD_OK;
}

/**
 * lock_in_child - Put @p on a child of this test with wpe_lock_apply, then run @probe in it.
 * @p: the profile; @probe: what the child tries; @t: its paths.
 * Return: the child's exit code (the probe's, or LOCK_CHILD_NO_RULES when the profile could not be put on).
 */
static int lock_in_child(const WpeLockProfile *p, int (*probe)(const LockTries *), const LockTries *t)
{
	WpeLockResult r;
	pid_t pid = fork();
	int status;

	if (pid < 0)
		return LOCK_CHILD_NO_FORK;
	if (pid == 0) {
		if (wpe_lock_apply(p, &r) != 0)
			_exit(LOCK_CHILD_NO_RULES);
		_exit(probe(t));
	}
	status = test_wait_child(pid, LOCK_CHILD_WAIT_MS);
	if (status < 0 || !WIFEXITED(status))
		return LOCK_CHILD_NO_FORK;
	return WEXITSTATUS(status);
}

/* @scenario SC-ai-contain-lock-descriptor */
static void test_a_rule_is_made_on_the_descriptor_that_was_compared(void)
{
	WpeLockProfile p;
	WpeLockPinned pinned;
	LockTries t;
	const char *ro[1];
	char root[PATH_MAX], planned[PATH_MAX], aside[PATH_MAX], home[PATH_MAX];
	char compared_file[PATH_MAX], link_file[PATH_MAX], home_file[PATH_MAX];

	if (wpe_lock_kernel_abi() == 0) {
		test_observation(0, "a rule is made on the descriptor that was compared", "this kernel has no Landlock");
		return;
	}
	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "planned");
	hv_path(planned, sizeof planned, root, "planned");
	hv_path(aside, sizeof aside, root, "planned.aside");
	hv_path(home, sizeof home, root, "home");
	hv_path(link_file, sizeof link_file, root, "planned/.ssh/id");
	hv_path(home_file, sizeof home_file, root, "home/.ssh/id");
	hv_path(compared_file, sizeof compared_file, root, "planned/file");
	mk_file(compared_file, "PLANNED");
	pinned.path = planned;
	pinned.fd = wpe_pin_open(planned);
	chk_true("the folder is pinned (opened and compared)", pinned.fd >= 0);
	chk("the folder is renamed aside", rename(planned, aside), 0);
	chk("and a link to the home stands at its name", symlink(home, planned), 0);
	hv_path(compared_file, sizeof compared_file, root, "planned.aside/file");
	memset(&p, 0, sizeof p);
	ro[0] = planned;
	p.fs = 1;
	p.no_filter = 1;
	p.ro = ro;
	p.nro = 1;
	p.pinned = &pinned;
	p.npinned = 1;
	t.compared_file = compared_file;
	t.link_file = link_file;
	t.home_file = home_file;
	t.entry_made = NULL;
	chk("the rule covers the folder that was compared and the link's target is not readable",
	    lock_in_child(&p, lock_probe_swapped, &t), LOCK_CHILD_OK);
	if (pinned.fd >= 0)
		close(pinned.fd);
	rm_tree(root);
}

/* @scenario SC-ai-contain-lock-rwid */
static void test_an_entry_granted_alone_uses_the_same_check(void)
{
	WpeLockProfile p;
	WpeLockId id;
	LockTries t;
	struct stat st, via;
	char root[PATH_MAX], hold[PATH_MAX], held_aside[PATH_MAX], entry[PATH_MAX], made[PATH_MAX];

	if (wpe_lock_kernel_abi() == 0) {
		test_observation(0, "an entry granted alone uses the same check", "this kernel has no Landlock");
		return;
	}
	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "hold/entry");
	hv_path(hold, sizeof hold, root, "hold");
	hv_path(held_aside, sizeof held_aside, root, "hold.aside");
	hv_path(entry, sizeof entry, root, "hold/entry");
	hv_path(made, sizeof made, root, "hold/entry/made");
	chk("the entry is listed with its identity", stat(entry, &st), 0);
	memset(&p, 0, sizeof p);
	memset(&t, 0, sizeof t);
	id.dev = (unsigned long long)st.st_dev;
	id.ino = (unsigned long long)st.st_ino;
	id.path = entry;
	p.fs = 1;
	p.no_filter = 1;
	p.rwid = &id;
	p.nrwid = 1;
	t.entry_made = made;
	chk("an entry that is still what was listed is granted and can be written",
	    lock_in_child(&p, lock_probe_entry, &t), LOCK_CHILD_OK);
	unlink(made);
	chk("the folder above the entry is renamed aside", rename(hold, held_aside), 0);
	chk("and a link to it stands at its name", symlink(held_aside, hold), 0);
	chk_true("the entry has the very identity that was listed (only the way to it is a link)",
	         stat(entry, &via) == 0 && via.st_dev == st.st_dev && via.st_ino == st.st_ino);
	chk("an entry behind a link in the folder above it is refused, whatever its identity",
	    lock_in_child(&p, lock_probe_entry, &t), LOCK_CHILD_NO_RULES);
	rm_tree(root);
}

#if defined(__linux__)
/* @scenario SC-ai-contain-bind-swap-p4-judge */
static void test_each_event_that_changes_the_way_means_abort(void)
{
	static const struct { uint32_t mask; const char *name; const char *next; int abort; const char *what; } rows[] = {
		{ IN_DELETE_SELF, NULL, "", 1, "a chain folder deleted" },
		{ IN_MOVE_SELF, NULL, "", 1, "a chain folder moved" },
		{ IN_IGNORED, NULL, "", 1, "a watch that went away" },
		{ IN_UNMOUNT, NULL, "", 1, "a chain folder unmounted" },
		{ IN_Q_OVERFLOW, NULL, "", 1, "events lost" },
		{ IN_CREATE, "lower", "lower", 1, "the name of the way made" },
		{ IN_DELETE, "lower", "lower", 1, "the name of the way removed" },
		{ IN_MOVED_FROM, "lower", "lower", 1, "the name of the way moved away" },
		{ IN_MOVED_TO, "lower", "lower", 1, "another folder moved onto the name of the way" },
		{ IN_CREATE, "other", "lower", 0, "another name made beside the way" },
		{ IN_DELETE, "other", "lower", 0, "another name removed beside the way" },
		{ IN_MOVED_TO, "other", "lower", 0, "another name moved in beside the way" },
		{ IN_CREATE, "lower", "", 0, "a name made inside the lower folder" },
		{ IN_MODIFY, "lower", "lower", 0, "the way's name written" }
	};
	size_t i;

	for (i = 0; i < sizeof rows / sizeof rows[0]; i++)
		chk(rows[i].what, wpe_hold_event_aborts(rows[i].mask, rows[i].name, rows[i].next), rows[i].abort);
}

/* @scenario SC-ai-contain-bind-swap-p4-watch */
static void test_a_hold_goes_when_nothing_on_the_way_changed_and_aborts_when_it_did(void)
{
	char root[PATH_MAX], lower[PATH_MAX], other[PATH_MAX], aside[PATH_MAX], top[PATH_MAX], top2[PATH_MAX], seen[PATH_MAX];
	const char *lowers[1];
	WpeContainHold *h;
	char why[WPE_HOLD_WHY_MAX];

	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "way/a/b/lower");
	hv_path(lower, sizeof lower, root, "way/a/b/lower");
	hv_path(other, sizeof other, root, "way/a/b/other");
	hv_path(aside, sizeof aside, root, "way/a/b/lower.aside");
	hv_path(top, sizeof top, root, "way/a");
	hv_path(top2, sizeof top2, root, "way/a2");
	lowers[0] = lower;
	h = wpe_hold_open(lowers, 1, why, sizeof why);
	chk_true("the way to a folder is watched", h != NULL);
	if (h) {
		chk("nothing changed: go", wpe_hold_check(h, seen, sizeof seen), 1);
		mk_file(other, "x");
		unlink(other);
		chk("a file made and removed beside the lower folder is no change: go", wpe_hold_check(h, seen, sizeof seen), 1);
		chk("the lower folder is renamed aside", rename(lower, aside), 0);
		chk("and a link to the home stands at its name", symlink(root, lower), 0);
		chk("the way changed: abort", wpe_hold_check(h, seen, sizeof seen), 0);
		chk_true("the folder whose way changed is named", strcmp(seen, lower) == 0);
		wpe_hold_close(h);
	}
	unlink(lower);
	chk("the lower folder is back", rename(aside, lower), 0);
	h = wpe_hold_open(lowers, 1, why, sizeof why);
	chk_true("the way is watched again", h != NULL);
	if (h) {
		chk("a folder above the lower folder renamed", rename(top, top2), 0);
		chk("abort for a folder far above", wpe_hold_check(h, seen, sizeof seen), 0);
		wpe_hold_close(h);
		chk("and put back", rename(top2, top), 0);
	}
	{
		WpeContainHold *many[WPE_HOLD_TEST_SLOTS + 1];
		int i;

		for (i = 0; i <= WPE_HOLD_TEST_SLOTS; i++)
			many[i] = wpe_hold_open(lowers, 1, why, sizeof why);
		chk("more starts than the slots: the oldest start's hold never says go, whatever the newer ones hold",
		    wpe_hold_check(many[0], seen, sizeof seen), 0);
		chk("the newest says go", wpe_hold_check(many[WPE_HOLD_TEST_SLOTS], seen, sizeof seen), 1);
		for (i = 0; i <= WPE_HOLD_TEST_SLOTS; i++)
			wpe_hold_close(many[i]);
	}
	rm_tree(root);
}

/* @scenario SC-ai-contain-bind-swap-p4-nowatch */
static void test_an_overlay_start_without_a_watch_is_refused_and_an_overflow_aborts(void)
{
	char root[PATH_MAX], lower[PATH_MAX], seen[PATH_MAX], why[WPE_HOLD_WHY_MAX];
	const char *lowers[1];
	WpeContainHold *h;

	if (hv_tree(root, sizeof root))
		return;
	hv_path(lower, sizeof lower, root, "ws");
	lowers[0] = lower;
	wpe_test_seams_begin_from("test_ai_contain", "1", "contain-watch-none:1", NULL);
	h = wpe_hold_open(lowers, 1, why, sizeof why);
	chk_true("no inotify instance: no hold", h == NULL);
	chk_true("and the reason names the limit", strstr(why, "inotify") != NULL);
	wpe_test_seams_begin_from("test_ai_contain", "1", "contain-watch-overflow:1", NULL);
	h = wpe_hold_open(lowers, 1, why, sizeof why);
	chk_true("the overflow row's hold is made", h != NULL);
	if (h) {
		chk("a watch that overflowed means abort", wpe_hold_check(h, seen, sizeof seen), 0);
		wpe_hold_close(h);
	}
	wpe_test_seams_begin_from("test_ai_contain", "1", NULL, NULL);
	rm_tree(root);
}

/* @scenario SC-ai-contain-bind-swap-p4-watch-edges */
static void test_the_hold_edges_a_readonly_folder_a_shared_watch_old_events_and_the_oldest_slot(void)
{
	char root[PATH_MAX], lower[PATH_MAX], aside[PATH_MAX], top[PATH_MAX], seen[PATH_MAX], why[WPE_HOLD_WHY_MAX];
	const char *lowers[1];
	WpeContainHold *a, *b, *held[WPE_HOLD_TEST_SLOTS + 2];
	int i;

	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "way/a/lower");
	hv_path(lower, sizeof lower, root, "way/a/lower");
	hv_path(aside, sizeof aside, root, "way/a/lower.aside");
	hv_path(top, sizeof top, root, "way/a");
	lowers[0] = lower;

	/* A folder of the user's own that is read-only today is one chmod from writable: it is watched. */
	chk("a folder of the way is made read-only", chmod(top, 0555), 0);
	a = wpe_hold_open(lowers, 1, why, sizeof why);
	chk_true("a read-only folder of the user's is watched", a != NULL);
	chk("its owner makes it writable", chmod(top, 0755), 0);
	chk("swaps the lower folder aside", rename(lower, aside), 0);
	chk("and puts a link in its place", symlink(root, lower), 0);
	chk("and makes the folder read-only again", chmod(top, 0555), 0);
	if (a) {
		chk("the swap is seen: abort", wpe_hold_check(a, seen, sizeof seen), 0);
		wpe_hold_close(a);
	}
	chk("the folder is writable again", chmod(top, 0755), 0);
	unlink(lower);
	chk("the lower folder is back", rename(aside, lower), 0);

	/* Two holds on one folder share its watch: letting go of one leaves the other's. */
	a = wpe_hold_open(lowers, 1, why, sizeof why);
	b = wpe_hold_open(lowers, 1, why, sizeof why);
	chk_true("two holds on one folder", a != NULL && b != NULL);
	wpe_hold_close(a);
	chk("the lower folder is renamed aside", rename(lower, aside), 0);
	chk("the hold that stayed sees it", b ? wpe_hold_check(b, seen, sizeof seen) : 1, 0);
	wpe_hold_close(b);
	chk("the lower folder is back", rename(aside, lower), 0);

	/* An event from before a hold's own watches is not the hold's. */
	a = wpe_hold_open(lowers, 1, why, sizeof why);
	chk("the lower folder is renamed aside", rename(lower, aside), 0);
	chk("and back", rename(aside, lower), 0);
	b = wpe_hold_open(lowers, 1, why, sizeof why);
	chk("the older hold saw the change", a ? wpe_hold_check(a, seen, sizeof seen) : 0, 0);
	chk("the newer one, made after it, goes", b ? wpe_hold_check(b, seen, sizeof seen) : 0, 1);
	wpe_hold_close(a);
	wpe_hold_close(b);

	/* When every slot is taken, the oldest start's hold is the one given up, not the first slot's. */
	for (i = 0; i < WPE_HOLD_TEST_SLOTS; i++)
		held[i] = wpe_hold_open(lowers, 1, why, sizeof why);
	wpe_hold_close(held[0]);
	held[0] = NULL;
	held[WPE_HOLD_TEST_SLOTS] = wpe_hold_open(lowers, 1, why, sizeof why);       /* takes the free first slot: the newest */
	held[WPE_HOLD_TEST_SLOTS + 1] = wpe_hold_open(lowers, 1, why, sizeof why);   /* none is free: the oldest goes */
	chk("the oldest start's hold is the one given up", wpe_hold_check(held[1], seen, sizeof seen), 0);
	chk("the newest start in the first slot still says go", wpe_hold_check(held[WPE_HOLD_TEST_SLOTS], seen, sizeof seen), 1);
	for (i = 0; i < WPE_HOLD_TEST_SLOTS + 2; i++)
		wpe_hold_close(held[i]);
	rm_tree(root);
}

static char swap_lower[PATH_MAX], swap_aside[PATH_MAX], swap_home[PATH_MAX];

/** swap_now - The test's swap at the instant a hold's watches have just come to stand. */
static void swap_now(void)
{
	(void)rename(swap_lower, swap_aside);
	(void)symlink(swap_home, swap_lower);
}

/* @scenario SC-ai-contain-bind-swap-p4-swap-at-watch */
static void test_a_swap_at_the_instant_the_watches_stand_is_seen(void)
{
	char root[PATH_MAX], seen[PATH_MAX], why[WPE_HOLD_WHY_MAX];
	const char *lowers[1];
	WpeContainHold *h;

	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "way/a/lower");
	hv_path(swap_lower, sizeof swap_lower, root, "way/a/lower");
	hv_path(swap_aside, sizeof swap_aside, root, "way/a/lower.aside");
	snprintf(swap_home, sizeof swap_home, "%s", root);
	lowers[0] = swap_lower;
	wpe_hold_test_after_watches(swap_now);
	h = wpe_hold_open(lowers, 1, why, sizeof why);
	wpe_hold_test_after_watches(NULL);
	chk_true("the hold is made", h != NULL);
	if (h) {
		chk("a swap made just as the watches stood is not thrown away: abort", wpe_hold_check(h, seen, sizeof seen), 0);
		wpe_hold_close(h);
	}
	rm_tree(root);
}

/* @scenario SC-ai-contain-bind-swap-p4-lost */
static void test_events_lost_are_looked_at_not_taken_for_a_replaced_folder(void)
{
	char root[PATH_MAX], lower[PATH_MAX], aside[PATH_MAX], seen[PATH_MAX], why[WPE_HOLD_WHY_MAX];
	const char *lowers[1];
	WpeContainHold *h;

	if (hv_tree(root, sizeof root))
		return;
	hv_dirs(root, "way/a/lower");
	hv_path(lower, sizeof lower, root, "way/a/lower");
	hv_path(aside, sizeof aside, root, "way/a/lower.aside");
	lowers[0] = lower;
	wpe_test_seams_begin_from("test_ai_contain", "1", "contain-watch-overflow:1", NULL);
	h = wpe_hold_open(lowers, 1, why, sizeof why);
	if (h) {
		chk("lost events never say go", wpe_hold_check(h, seen, sizeof seen), 0);
		chk_true("and no folder is named when every folder is still the pinned one", seen[0] == '\0');
		wpe_hold_close(h);
	}
	h = wpe_hold_open(lowers, 1, why, sizeof why);
	chk("the lower folder is replaced by another folder", rename(lower, aside), 0);
	chk("another folder stands at its name", mkdir(lower, 0755), 0);
	if (h) {
		chk("lost events and a replaced folder: abort", wpe_hold_check(h, seen, sizeof seen), 0);
		chk_true("the replaced folder is named", strcmp(seen, lower) == 0);
		wpe_hold_close(h);
	}
	wpe_test_seams_begin_from("test_ai_contain", "1", NULL, NULL);
	rm_tree(root);
}
#else
/* An overlay is Linux's: the other systems hold no overlay start, so there is no watch to try. */
static void test_the_hold_edges_a_readonly_folder_a_shared_watch_old_events_and_the_oldest_slot(void) { }
static void test_events_lost_are_looked_at_not_taken_for_a_replaced_folder(void) { }
static void test_a_swap_at_the_instant_the_watches_stand_is_seen(void) { }
static void test_each_event_that_changes_the_way_means_abort(void) { }
static void test_a_hold_goes_when_nothing_on_the_way_changed_and_aborts_when_it_did(void) { }
static void test_an_overlay_start_without_a_watch_is_refused_and_an_overflow_aborts(void) { }
#endif

/** a_chain_view - A workspace that is the home, with hidden, read-only and helper places deep inside it. */
static void a_chain_view(WpeContainView *v)
{
	memset(v, 0, sizeof *v);
	v->bwrap = "/usr/bin/bwrap";
	v->helper = "/home/u/build/xwpe-contain";
	v->as_pid1 = 1;
	v->net = WPE_CONTAIN_NET_OFF;
	snprintf(v->home, sizeof v->home, "/home/u");
	wpe_contain_list_add(&v->system, "/usr");
	wpe_contain_list_add(&v->roots, "/home/u");
	wpe_contain_list_add(&v->grants, "/data/granted");
	wpe_contain_list_add(&v->ro, "/home/u/proj/.git/config");
	wpe_contain_list_add(&v->mask_dirs, "/home/u/.config/gh");
	wpe_contain_list_add(&v->mask_dirs, "/home/u/.local/share/keyrings");
	wpe_contain_list_add(&v->mask_dirs, "/home/u/.ssh");
	wpe_contain_list_add(&v->mask_dirs, "/data/granted/a/b");     /* inside a read-only place: nothing can rename the way */
	wpe_contain_list_add(&v->mask_files, "/home/u/.netrc");
}

/* @scenario SC-ai-contain-bind-swap-p5-chains */
static void test_the_way_to_each_nested_place_inside_a_writable_place_is_bound_onto_itself(void)
{
	WpeContainView v;
	WpeContainList chains = { NULL, 0, 0 };
	char *prog[] = { "/bin/sh", "-c", "true", NULL };
	char **a;
	const char *const ways[] = { "/home/u/.config", "/home/u/.local", "/home/u/.local/share",
	                             "/home/u/proj/.git", "/home/u/proj", "/home/u/build" };
	const char *const never[] = { "/home/u/.ssh", "/home/u/.netrc", "/home/u/.config/gh", "/data/granted/a",
	                              "/home/u/.local/share/keyrings", "/home/u/proj/.git/config" };
	size_t i, n = sizeof ways / sizeof ways[0];
	int root, first_mask, sep, helper_bind, at_way;

	a_chain_view(&v);
	chk("the chains are made", wpe_contain_view_chains(&v, &chains), 0);
	chk("one folder for each way and no other", (int)chains.n, (int)n);
	for (i = 0; i < n; i++) {
		int found = 0;
		size_t k;

		for (k = 0; k < chains.n; k++)
			found |= strcmp(chains.v[k], ways[i]) == 0;
		chk_true("a way to a nested place is in the pin's list", found);
	}
	a = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", a != NULL);
	if (!a) {
		wpe_contain_list_free(&chains);
		wpe_contain_view_free(&v);
		return;
	}
	root = at_bind(a, "--bind", "/home/u");
	first_mask = at_pair(a, "--tmpfs", "/home/u/.config/gh");
	sep = at(a, "--", 0);
	helper_bind = at_bind(a, "--ro-bind", "/home/u/build/xwpe-contain");
	for (i = 0; i < n; i++) {
		at_way = at_bind(a, "--bind", ways[i]);
		chk_true("each way is bound writable onto itself, after its root and before the masks",
		         at_way > root && root > 0 && at_way < first_mask);
	}
	chk_true("the folder of the helper is held before the helper's own bind",
	         at_bind(a, "--bind", "/home/u/build") < helper_bind && helper_bind < sep);
	for (i = 0; i < sizeof never / sizeof never[0]; i++)
		chk_true("a place that is a direct child, a hidden place or one inside a read-only place gets no chain bind",
		         at_bind(a, "--bind", never[i]) < 0);
	wpe_contain_env_free(a);
	wpe_contain_list_free(&chains);
	wpe_contain_view_free(&v);
}

/* ---- the helper's check: a place replaced after the plan --------------------------------------- */

/* The words of the channel (we_contain_proto.h) as a shell prints them: CHANGED is 0x08000000 and the
   low bits are the number of the place; a wait status of exit 0 is four zero bytes. */
#define FAKE_CHANGED_3   "\\003\\000\\000\\010"
#define FAKE_STATUS_0    "\\000\\000\\000\\000"
#define CHANGED_NUMBER   3
#define CHANGED_PLACES   5

static int refused_told;

/** count_refused - The callback the owner of the containment gives the child owner: counts how often it was told. */
static void count_refused(unsigned missing)
{
	(void)missing;
	refused_told++;
}

/** run_fake_helper_places - A stand-in helper that writes @script's words, started with @n places kept for it. */
static int run_fake_helper_places(const char *script, char *const *places, size_t n, Run *r)
{
	extern char **environ;
	WpeChildSpec spec;
	WpeChildContain fake;
	char *argv[4];
	char *const shell[] = { FAKE_HELPER_SHELL, "-c", (char *)script, NULL };
	int rc;

	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, script, root);
	memset(&fake, 0, sizeof fake);
	fake.name = "the stand-in helper";
	fake.prog = FAKE_HELPER_SHELL;
	fake.envp = environ;
	fake.argv = shell;
	fake.supervised = 1;
	fake.places = places;
	fake.places_n = n;
	spec.origin = WPE_CHILD_ORIGIN_AI;
	spec.rest = wpe_contain_tool.rest;
	spec.reach = wpe_contain_tool.reach;
	spec.contain = &fake;
	rc = wpe_child_start(&spec, &r->c, on_ended, r);
	if (rc == 0)
		wait_for_end(r, "the stand-in helper's end");
	return rc;
}

/* @scenario SC-ai-contain-bind-swap-p1b-word */
static void test_a_changed_word_is_its_own_outcome_and_forgets_nothing(void)
{
	char *places[CHANGED_PLACES] = { "1:1:/p/zero", "1:2:/p/one", "1:3:/p/two", "1:4:/p/three", "1:5:/p/four" };
	const char *scripts[] = {
		"printf '" FAKE_CHANGED_3 "' >&0; exit 126",
		"printf '" FAKE_CHANGED_3 FAKE_STATUS_0 "' >&0; exit 126"
	};
	char text[OUTCOME_TEXT_MAX];
	size_t i;
	Run r;

	if (!pin_rows_here("a changed word is its own outcome"))
		return;
	for (i = 0; i < sizeof scripts / sizeof scripts[0]; i++) {
		reset_notes();
		refused_told = 0;
		wpe_child_refused_set(count_refused);
		chk("the start is made", run_fake_helper_places(scripts[i], places, CHANGED_PLACES, &r), 0);
		chk("the outcome is the CHANGED one", r.c.outcome, WPE_CHILD_OUTCOME_CHANGED);
		chk("with the number of the place", r.c.outcome_arg, CHANGED_NUMBER);
		chk("the owner of the containment was not told to forget what it learned", refused_told, 0);
		chk("the status is not taken as the command's: the child ends as one that was not run (126)",
		    WIFEXITED(r.status) ? WEXITSTATUS(r.status) : -1, EXIT_NOT_HELD);
		chk("the editor writes the sentence", wpe_contain_outcome_text(&r.c, FAKE_HELPER_SHELL, text, sizeof text), 1);
		chk_true("it names the place that has that number in the plan's list",
		         strstr(text, "[AI] not started: /p/three was replaced while the command was being started, so nothing was run. "
		                      "Start it again once nothing is changing that folder.") != NULL);
		chk_true("and the start is not traced as a sandbox that never began", strstr(traced, "contain start unstarted") == NULL);
		if (r.c.out_fd != WPE_CHILD_NO_FD) {
			close(r.c.out_fd);
			r.c.out_fd = WPE_CHILD_NO_FD;
		}
		wpe_child_refused_set(NULL);
	}
	chk_true("the word has no bit a wait status can have",
	         (WPE_CONTAIN_CHANGED_FLAG & 0xffff) == 0 && WPE_CONTAIN_CHANGED_FLAG < WPE_CONTAIN_STARTED_FLAG);
	chk_true("and the number has sixteen bits", WPE_CONTAIN_CHANGED_MASK == 0xffff);
}

/** changed_view_run - Run a vector of @v under the real bubblewrap and helper; the child, ended, is in @r.
    The child is given the plan's list of the places (wpe_contain_plan_make's), made from the view. */
static int changed_view_run(WpeContainView *v, Run *r)
{
	extern char **environ;
	WpeChildSpec spec;
	WpeChildContain contain;
	WpeContainPlan plan;
	char *argv[4], *prog[] = { "/bin/sh", "-c", "true", NULL };
	char **vec = wpe_contain_ns_argv(v, prog);
	int rc;

	if (!vec)
		return -1;
	memset(&plan, 0, sizeof plan);
	if (wpe_contain_test_plan_pins(&plan, v) != 0) {
		wpe_contain_env_free(vec);
		return -1;
	}
	memset(r, 0, sizeof *r);
	spec_sh(&spec, argv, "true", root);
	memset(&contain, 0, sizeof contain);
	contain.name = "a view under test";
	contain.prog = v->bwrap;
	contain.envp = environ;
	contain.argv = vec;
	contain.supervised = 1;
	contain.places = plan.pins.v;
	contain.places_n = plan.pins.n;
	spec.origin = WPE_CHILD_ORIGIN_AI;
	spec.rest = wpe_contain_tool.rest;
	spec.reach = wpe_contain_tool.reach;
	spec.contain = &contain;
	rc = wpe_child_start(&spec, &r->c, on_ended, r);
	if (rc == 0)
		wait_for_end(r, "the end of a command in a view under test");
	wpe_contain_plan_free(&plan);
	wpe_contain_env_free(vec);
	return rc;
}

/* @scenario SC-ai-contain-bind-swap-p1b-merged */
static void test_the_changed_number_names_the_place_when_the_view_merged_two_mentions(void)
{
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	char tree[PATH_MAX], ws[PATH_MAX], both[PATH_MAX], readf[PATH_MAX], home[PATH_MAX], text[OUTCOME_TEXT_MAX];
	Run r;

	if (!a_sandbox_is_there())
		return;
	if (hv_tree(tree, sizeof tree))
		return;
	hv_environment(tree);
	hv_path(ws, sizeof ws, tree, "ws");
	hv_path(both, sizeof both, tree, "data");
	hv_path(readf, sizeof readf, tree, "real2");
	hv_path(home, sizeof home, tree, "home");
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	memset(&spec, 0, sizeof spec);
	spec.cwd = ws;
	chk("the assistant's view is made", wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	wpe_contain_list_add(&v.rw, both);
	wpe_contain_list_add(&v.ro, both);
	wpe_contain_list_add(&v.ro, readf);
	wpe_contain_list_free(&v.pins);
	chk("the places are pinned", wpe_contain_test_view_pin(&v), 0);
	chk_true("the folder named twice is pinned once", pin_count_of(&v, both) == 1);
	chk_true("and the read folder after it is pinned", pin_count_of(&v, readf) == 1);
	{
		char aside[PATH_MAX + 8];

		snprintf(aside, sizeof aside, "%s.aside", readf);
		chk("the read folder is renamed aside", rename(readf, aside), 0);
		chk("and a link to the home stands at its name", symlink(home, readf), 0);
	}
	reset_notes();
	chk("the start is made", changed_view_run(&v, &r), 0);
	chk("the helper said a place was replaced", r.c.outcome, WPE_CHILD_OUTCOME_CHANGED);
	chk("the sentence is written", wpe_contain_outcome_text(&r.c, "/bin/sh", text, sizeof text), 1);
	chk_true("it names the read folder, not the place before it in the unmerged lists",
	         strstr(text, readf) != NULL && strstr(text, both) == NULL && strstr(text, "was replaced while the command") != NULL);
	if (r.c.out_fd != WPE_CHILD_NO_FD)
		close(r.c.out_fd);
	wpe_contain_view_free(&v);
	hv_restore(tree);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/** same_entries - The --same entries of a vector in order, into @out (at most @max); how many. */
static size_t same_entries(char *const *vec, const char **out, size_t max)
{
	size_t i, n = 0;

	for (i = 0; vec[i] && vec[i + 1]; i++)
		if (strcmp(vec[i], WPE_CONTAIN_OPT_SAME) == 0 && n < max)
			out[n++] = vec[i + 1];
	return n;
}

#define SAME_MAX 128

/* @scenario SC-ai-contain-bind-swap-p1b-overlay */
static void test_a_place_an_overlay_shows_is_pinned_but_not_checked_inside_and_the_plan_agrees(void)
{
	WpeContainView v;
	WpeContainPlan plan;
	WpeChildSpec spec;
	WpeContainSystem sys;
	char tree[PATH_MAX], ws[PATH_MAX], layered[PATH_MAX], inner[PATH_MAX], upper[PATH_MAX], work[PATH_MAX];
	char *prog[] = { "/bin/sh", "-c", "true", NULL }, **vec;
	const char *entries[SAME_MAX];
	size_t n, k;
	int under_overlay = 0;

	if (!the_host_mount_table_is_there("a place an overlay shows is pinned"))
		return;
	if (hv_tree(tree, sizeof tree))
		return;
	hv_environment(tree);
	hv_path(ws, sizeof ws, tree, "ws");
	hv_path(layered, sizeof layered, tree, "T/x");
	hv_path(inner, sizeof inner, tree, "T/x/sub");
	hv_path(upper, sizeof upper, tree, "T/sub");
	hv_path(work, sizeof work, tree, "real");
	hv_dirs(tree, "T/x/sub");
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	snprintf(sys.helper, sizeof sys.helper, "%s/xwpe-contain", tree);
	mk_file(sys.helper, "helper");
	sys.supervised = 1;
	spec.cwd = ws;
	chk("the view is made", wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	wpe_contain_list_add(&v.ro, layered);
	wpe_contain_list_add(&v.ro, inner);
	wpe_contain_list_add(&v.overlays, layered);
	wpe_contain_list_add(&v.overlay_uppers, upper);
	wpe_contain_list_add(&v.overlay_works, work);
	wpe_contain_list_free(&v.pins);
	chk("the places are pinned", wpe_contain_test_view_pin(&v), 0);
	chk_true("the overlaid place is pinned (the editor refuses a link there)", pin_count_of(&v, layered) == 1);
	chk_true("and so is a place below it", pin_count_of(&v, inner) == 1);
	vec = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", vec != NULL);
	memset(&plan, 0, sizeof plan);
	chk("the plan keeps its list", wpe_contain_test_plan_pins(&plan, &v), 0);
	if (vec) {
		n = same_entries(vec, entries, SAME_MAX);
		for (k = 0; k < n; k++)
			if (strstr(entries[k], layered) != NULL)
				under_overlay = 1;
		chk_true("the helper is not told to compare a place an overlay shows", !under_overlay);
		chk("the helper is told one place for each pin of the plan's list", (long)n, (long)plan.pins.n);
		for (k = 0; k < n && k < plan.pins.n; k++)
			chk_true("in the same order, so the number it answers names the same place", strcmp(entries[k], plan.pins.v[k]) == 0);
		chk_true("and fewer than the view pinned", plan.pins.n < v.pins.n);
		wpe_contain_env_free(vec);
	}
	wpe_contain_plan_free(&plan);
	wpe_contain_view_free(&v);
	hv_restore(tree);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/** vector_binds_at - Does @vec bind a host place (--bind or --ro-bind) at exactly @path? */
static int vector_binds_at(char *const *vec, const char *path)
{
	size_t i;

	for (i = 0; vec[i] && vec[i + 1] && vec[i + 2]; i++)
		if ((strcmp(vec[i], "--bind") == 0 || strcmp(vec[i], "--ro-bind") == 0) && strcmp(vec[i + 2], path) == 0)
			return 1;
	return 0;
}

/** same_entry_is_bound - Is the place of the --same entry @entry one that @vec binds at that very path? */
static int same_entry_is_bound(char *const *vec, const char *entry)
{
	const char *place = wpe_pin_entry_path(entry);

	return place && vector_binds_at(vec, place);
}

/** count_linked_system - How many system places of @v are reached through a link on this host (/bin on a merged /usr). */
static size_t count_linked_system(const WpeContainView *v)
{
	char real[PATH_MAX];
	size_t i, n = 0;

	for (i = 0; i < v->system.n; i++)
		if (realpath(v->system.v[i], real) && strcmp(real, v->system.v[i]) != 0)
			n++;
	return n;
}

/** count_unbound_entries - How many --same entries of @vec name a path the vector binds nowhere; each is noted. */
static size_t count_unbound_entries(char *const *vec)
{
	const char *entries[SAME_MAX];
	size_t n = same_entries(vec, entries, SAME_MAX), k, unbound = 0;

	chk_true("the helper is told places", n > 0);
	for (k = 0; k < n; k++)
		if (!same_entry_is_bound(vec, entries[k])) {
			printf("note: compared but not bound at that path: %s\n", entries[k]);
			unbound++;
		}
	return unbound;
}

/* @scenario SC-ai-contain-pin-names-the-bound-path */
static void test_every_place_the_helper_checks_is_a_place_the_vector_binds(void)
{
	WpeContainView v;
	WpeChildSpec spec;
	WpeContainSystem sys;
	char tree[PATH_MAX], ws[PATH_MAX], readf[PATH_MAX];
	char *prog[] = { "/bin/sh", "-c", "true", NULL }, **vec;

	if (!the_host_mount_table_is_there("every place the helper checks is a place the vector binds"))
		return;
	if (hv_tree(tree, sizeof tree))
		return;
	hv_environment(tree);
	hv_path(ws, sizeof ws, tree, "ws");
	hv_path(readf, sizeof readf, tree, "real");
	memset(&spec, 0, sizeof spec);
	memset(&sys, 0, sizeof sys);
	snprintf(sys.bwrap, sizeof sys.bwrap, "/usr/bin/bwrap");
	snprintf(sys.helper, sizeof sys.helper, "%s/xwpe-contain", tree);
	mk_file(sys.helper, "helper");
	sys.supervised = 1;
	spec.cwd = ws;
	setenv(WPE_CONTAIN_ENV_READ, readf, 1);
	chk("the view is made", wpe_contain_test_view_make(&v, &wpe_contain_tool, &sys, &spec, NULL), 0);
	chk_true("and not refused", v.refused_why == NULL);
	if (count_linked_system(&v) == 0)
		printf("note: no system folder is a link on this host, so the row sees real paths only\n");
	vec = wpe_contain_ns_argv(&v, prog);
	chk_true("a vector is made", vec != NULL);
	if (vec) {
		chk("every place the helper compares is the path bubblewrap mounts, never a second reading of it",
		    (long)count_unbound_entries(vec), 0);
		wpe_contain_env_free(vec);
	}
	wpe_contain_view_free(&v);
	unsetenv(WPE_CONTAIN_ENV_READ);
	hv_restore(tree);
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
}

/* @scenario SC-ai-contain-bind-swap-p1b-many */
static void test_a_view_with_more_places_than_the_word_can_number_is_refused(void)
{
	WpeContainView v;
	char tree[PATH_MAX], place[PATH_MAX], rel[64];
	int i;

	if (!pin_rows_here("a view with more places than the word can number"))
		return;
	if (hv_tree(tree, sizeof tree))
		return;
	chk_true("the limit is what a sixteen-bit number can name", WPE_CONTAIN_SAME_MAX == WPE_CONTAIN_CHANGED_MASK + 1);
	wpe_contain_test_pins_max(3);
	memset(&v, 0, sizeof v);
	for (i = 0; i < 4; i++) {
		snprintf(rel, sizeof rel, "many/p%d", i);
		hv_dirs(tree, rel);
		hv_path(place, sizeof place, tree, rel);
		wpe_contain_list_add(&v.ro, place);
	}
	chk("a view of four places is pinned (and refused) under a limit of three", wpe_contain_test_view_pin(&v), 0);
	chk_true("the view is refused", v.refused_why != NULL);
	chk_true("with the sentence that says what to do", strstr(v.refused_say, "more folders than the sandbox can check") != NULL &&
	         strstr(v.refused_say, "List fewer folders") != NULL);
	chk("no more than the limit were pinned", (long)v.pins.n, 3);
	wpe_contain_view_free(&v);
	memset(&v, 0, sizeof v);
	for (i = 0; i < 3; i++) {
		snprintf(rel, sizeof rel, "many/p%d", i);
		hv_path(place, sizeof place, tree, rel);
		wpe_contain_list_add(&v.ro, place);
	}
	chk("a view of exactly the limit is pinned", wpe_contain_test_view_pin(&v), 0);
	chk_true("and not refused", v.refused_why == NULL);
	wpe_contain_view_free(&v);
	wpe_contain_test_pins_max(0);
	rm_tree(tree);
}

#if WPE_PIN_AVAILABLE   /* who owns a folder is asked of a descriptor that only names it: Linux only */

/** folder_is_roots - Does root own the open folder @fd, with no group or other write bit? */
static int folder_is_roots(int fd)
{
	struct stat st;

	return fstat(fd, &st) == 0 && (st.st_uid == 0 || st.st_uid == WPE_PIN_OVERFLOW_UID) &&
	       !(st.st_mode & (S_IWGRP | S_IWOTH));
}

/* @scenario SC-ai-contain-bind-swap-p1b-root */
static void test_a_root_run_editor_follows_the_links_of_the_systems_folders_only(void)
{
	char tree[PATH_MAX], mine[PATH_MAX];
	int usr, sticky, own, slash;

	if (hv_tree(tree, sizeof tree))
		return;
	hv_path(mine, sizeof mine, tree, "ws");
	usr = open("/usr", O_PATH | O_DIRECTORY | O_CLOEXEC);
	slash = open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
	sticky = open("/tmp", O_PATH | O_DIRECTORY | O_CLOEXEC);
	own = open(mine, O_PATH | O_DIRECTORY | O_CLOEXEC);
	chk_true("the folders are open", usr >= 0 && slash >= 0 && sticky >= 0 && own >= 0);
	if (!folder_is_roots(usr) || !folder_is_roots(slash)) {
		test_observation(0, "for root, the system's folders are followed",
		                 "/usr or / is not owned by uid 0 here (a user namespace shows the host's root as nobody)");
	} else {
		chk("for root, /usr (root's, nobody else may write it) is the system's: its links are followed",
		    wpe_pin_folder_is_the_users_as(usr, 0), 0);
		chk("and so is /", wpe_pin_folder_is_the_users_as(slash, 0), 0);
	}
	chk("for root, /tmp (root's, but anyone may write it) is not: a link there is not followed",
	    wpe_pin_folder_is_the_users_as(sticky, 0), 1);
	if (geteuid() != 0) {
		chk("for root, a folder of an ordinary user is not the system's", wpe_pin_folder_is_the_users_as(own, 0), 1);
		chk("for an ordinary user, /usr is the system's too", wpe_pin_folder_is_the_users_as(usr, geteuid()), 0);
		chk("and the folder the user owns is theirs", wpe_pin_folder_is_the_users_as(own, geteuid()), 1);
	}
	close(usr);
	close(slash);
	close(sticky);
	close(own);
	rm_tree(tree);
}

/**
 * find_folder_of_another_user - Open a folder under @parent that belongs to neither root nor this
 * user and that this user cannot write.
 * Return: the O_PATH descriptor, or -1 when this machine has none.
 */
static int find_folder_of_another_user(const char *parent)
{
	DIR *d = opendir(parent);
	struct dirent *e;
	int fd = -1;

	if (d == NULL)
		return -1;
	while (fd < 0 && (e = readdir(d)) != NULL) {
		char path[PATH_MAX];
		struct stat st;

		snprintf(path, sizeof path, "%s/%s", parent, e->d_name);
		if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid == 0 || st.st_uid == geteuid() ||
		    (st.st_mode & (S_IWGRP | S_IWOTH)) || access(path, W_OK) == 0)
			continue;
		fd = open(path, O_PATH | O_DIRECTORY | O_CLOEXEC);
	}
	closedir(d);
	return fd;
}

/* @scenario SC-ai-contain-pin-foreign-owner */
static void test_a_folder_of_another_unprivileged_user_is_the_users_even_when_this_user_cannot_write_it(void)
{
	int other = find_folder_of_another_user("/var/lib");

	if (geteuid() == 0 || other < 0) {
		test_observation(0, "a folder of another unprivileged user is the user's",
		                 "run as root, or no folder of another unprivileged user under /var/lib");
		return;
	}
	chk("a folder of another unprivileged user, not writable by this one, is the user's: a link in it is not followed",
	    wpe_pin_folder_is_the_users(other), 1);
	close(other);
}

/* @scenario SC-ai-contain-pin-overflow-owner */
static void test_the_overflow_owner_is_the_systems_only_outside_the_initial_user_namespace(void)
{
	const mode_t plain = S_IFDIR | 0755, group_write = S_IFDIR | 0775;

	chk("the overflow owner in the initial namespace is a real user (nobody): the user's",
	    wpe_pin_owner_is_the_system(WPE_PIN_OVERFLOW_UID, plain, 1), 0);
	chk("outside the initial namespace it is root's folders seen unmapped: the system's",
	    wpe_pin_owner_is_the_system(WPE_PIN_OVERFLOW_UID, plain, 0), 1);
	chk("root's plain folder is the system's in the initial namespace", wpe_pin_owner_is_the_system(0, plain, 1), 1);
	chk("and outside it", wpe_pin_owner_is_the_system(0, plain, 0), 1);
	chk("root's folder with a group write bit is the user's", wpe_pin_owner_is_the_system(0, group_write, 1), 0);
	chk("root's folder with an other write bit is the user's",
	    wpe_pin_owner_is_the_system(0, S_IFDIR | 0757, 0), 0);
	chk("another user's folder is the user's, in either namespace",
	    wpe_pin_owner_is_the_system(111, plain, 1) || wpe_pin_owner_is_the_system(111, plain, 0), 0);
}

/** run_folder_owner_rows - Every row on whose folder a pinned link stands in. */
static void run_folder_owner_rows(void)
{
	test_a_root_run_editor_follows_the_links_of_the_systems_folders_only();
	test_a_folder_of_another_unprivileged_user_is_the_users_even_when_this_user_cannot_write_it();
	test_the_overflow_owner_is_the_systems_only_outside_the_initial_user_namespace();
}

#else

/** run_folder_owner_rows - Say that the rows need what this system does not have. */
static void run_folder_owner_rows(void)
{
	test_observation(0, "whose folder a pinned link stands in", "this system has no O_PATH, so nothing is pinned");
}

#endif

/** The value of the setting @key in the environment @v, or NULL. */
static const char *told_setting(char **v, const char *key)
{
	char name[64];
	const char *count = v ? has(v, "GIT_CONFIG_COUNT") : NULL, *k;
	int i;

	for (i = 0; count && i < atoi(count); i++) {
		snprintf(name, sizeof name, "GIT_CONFIG_KEY_%d", i);
		k = has(v, name);
		if (k && !strcmp(k, key)) {
			snprintf(name, sizeof name, "GIT_CONFIG_VALUE_%d", i);
			return has(v, name);
		}
	}
	return NULL;
}

/** Has the environment of @p a switch for the hook or the event @name?  @sandboxed: as a command in namespaces has it. */
static int told_off(const WpeContainProfile *p, int sandboxed, const char *name)
{
	const char *const from[] = { "PATH=/usr/bin:/bin", NULL };
	char **v = wpe_contain_test_env_make(p, (char *const *)from, "/nonexistent-ws", sandboxed), key[64];
	const char *value;
	int off;

	snprintf(key, sizeof key, "hook.%s.enabled", name);
	value = told_setting(v, key);
	off = value && !strcmp(value, "false");
	wpe_contain_env_free(v);
	return off;
}

static void test_the_users_hooks_and_the_questions_keep_the_named_hooks(void)
{
	static const char keys[] = "hook.mine.command";
	size_t i;
	const WpeContainProfile *const off[] = { &wpe_contain_git, &wpe_contain_git_commit, &wpe_contain_git_commit_ssh,
	                                         &wpe_contain_git_commit_gpg };
	const WpeContainProfile *const on[] = { &wpe_contain_git_hooks, &wpe_contain_git_hooks_own, &wpe_contain_git_facts,
	                                        &wpe_contain_git_facts_user };

	chk("the name is taken", wpe_contain_git_names_take(keys, sizeof keys), 0);
	for (i = 0; i < sizeof off / sizeof off[0]; i++)
		chk_true(off[i]->name, told_off(off[i], 1, "mine") && told_off(off[i], 0, "mine") &&
		         told_off(off[i], 1, "pre-commit") && told_off(off[i], 0, "pre-commit"));
	for (i = 0; i < sizeof on / sizeof on[0]; i++)
		chk_true(on[i]->name, !told_off(on[i], 1, "mine") && !told_off(on[i], 0, "mine") &&
		         !told_off(on[i], 1, "pre-commit") && !told_off(on[i], 0, "pre-commit"));
	chk_true("git work in the sandbox", told_off(&wpe_contain_tool_git, 1, "mine") && told_off(&wpe_contain_tool_git, 1, "pre-push"));
	wpe_contain_git_names_forget();
	chk_true("a name that is forgotten is not told", !told_off(&wpe_contain_git, 1, "mine"));
}

/** Add one key and its NUL at @at. */
static size_t listed(char *buf, size_t at, const char *key)
{
	return at + (size_t)sprintf(buf + at, "%s", key) + 1;
}

static void test_a_hook_the_settings_name_is_switched_off(void)
{
	const char *const from[] = { "PATH=/usr/bin:/bin", NULL };
	static char answer[16384];
	char key[400], last[64];
	size_t at = 0;
	char **v;
	int i, sandboxed;

	at = listed(answer, at, "core.bare");
	at = listed(answer, at, "hook.A b.c.D.command");
	at = listed(answer, at, "hook.only-event.event");
	at = listed(answer, at, "hook.off.enabled");
	at = listed(answer, at, "hook.command");
	memset(key, 'l', sizeof key);
	snprintf(key + 300, sizeof key - 300, ".command");
	memcpy(key, "hook.", 5);
	at = listed(answer, at, key);
	snprintf(key + 300, sizeof key - 300, ".enabled");
	for (i = 0; i < 300; i++) {
		snprintf(last, sizeof last, "hook.n%d.command", i);
		at = listed(answer, at, last);
	}
	chk("the names are taken", wpe_contain_git_names_take(answer, at), 0);
	for (sandboxed = 0; sandboxed < 2; sandboxed++) {
		v = wpe_contain_test_env_make(&wpe_contain_git, (char *const *)from, "/nonexistent-ws", sandboxed);
		chk_true("a name with dots, blanks and capitals", told_setting(v, "hook.A b.c.D.enabled") != NULL);
		chk_true("a name that has only an event", told_setting(v, "hook.only-event.enabled") != NULL);
		chk_true("the three hundredth name", told_setting(v, "hook.n299.enabled") != NULL);
		chk_true("a name of three hundred bytes", told_setting(v, key) != NULL);
		chk_true("by event too", told_setting(v, "hook.reference-transaction.enabled") != NULL &&
		         told_setting(v, "hook.post-index-change.enabled") != NULL && told_setting(v, "hook.update.enabled") != NULL);
		chk_true("a line that only enables names no hook", told_setting(v, "hook.off.enabled") == NULL);
		chk_true("the folder's hooks stay off", told_setting(v, "core.hooksPath") != NULL);
		wpe_contain_env_free(v);
	}
	chk("an answer cut short is refused", wpe_contain_git_names_take(answer, at - 1), -1);
	chk("settings with nothing in them name no hook", wpe_contain_git_names_take(answer, 0), 0);
	wpe_contain_git_names_forget();
}

int main(int argc, char **argv)
{
	char self[PATH_MAX];

	if (argc > 1 && strcmp(argv[1], NNP_STATUS_OPTION) == 0)
		return print_no_new_privs_status();
	if (realpath(argv[0], self) == NULL)
		snprintf(self, sizeof self, "%s", argv[0]);
	build_probe_script(self);
	test_watchdog_case(PROGRAM_GUARD_NAME, HANG_SECONDS);
	WpeChildWakeOpen();
	wpe_child_reap_install();
	wpe_child_say_set(on_say);
	wpe_child_trace_set(on_trace);
	/* the rows of the environment, the limits and the gate are about what a
	   command is given on any system: they run on one that cannot give
	   namespaces, so they hold on a host that can and on one that cannot.  The
	   rows of the sandbox itself lift the seam. */
	setenv(WPE_CONTAIN_ENV_FORCE, WPE_CONTAIN_FORCE_NONE, 1);
	wpe_test_seams_begin_from("test_ai_contain", "1", NULL, NULL);   /* a test run: the seam may lower a hosted program too */
	/* the rows of the pin first: they make views and plans of their own and need no row's leftovers */
	test_a_view_pins_every_place_it_binds();
	test_a_place_that_became_a_link_before_the_pin_refuses_the_view();
	test_a_link_above_a_place_refuses_the_pin_and_a_system_link_does_not();
	test_a_link_in_a_folder_the_user_owns_is_not_followed_even_without_write_bits();
	test_a_store_profile_reached_through_user_links_is_pinned_at_its_real_path();
	test_making_a_view_leaves_no_descriptor_open();
	test_a_rule_is_made_on_the_descriptor_that_was_compared();
	test_an_entry_granted_alone_uses_the_same_check();
	test_each_event_that_changes_the_way_means_abort();
	test_a_hold_goes_when_nothing_on_the_way_changed_and_aborts_when_it_did();
	test_an_overlay_start_without_a_watch_is_refused_and_an_overflow_aborts();
	test_the_hold_edges_a_readonly_folder_a_shared_watch_old_events_and_the_oldest_slot();
	test_events_lost_are_looked_at_not_taken_for_a_replaced_folder();
	test_a_swap_at_the_instant_the_watches_stand_is_seen();
	make_root();
	{
		char ws[PATH_MAX], bin[PATH_MAX], tools[PATH_MAX], prog[PATH_MAX], home[PATH_MAX];

		/* A home of its own: a command is shown the build tools' caches of the
		 * home, and a writable layer over one waits for the editor's word,
		 * which a row that blocks on the command's end never gives. */
		snprintf(home, sizeof home, "%s/home", root);
		make_dir(home);
		setenv("HOME", home, 1);
		snprintf(ws, sizeof ws, "%s/ws", root);
		snprintf(bin, sizeof bin, "%s/ws/bin", root);
		snprintf(tools, sizeof tools, "%s/tools", root);
		make_dir(ws);
		make_dir(bin);
		make_dir(tools);
		snprintf(prog, sizeof prog, "%s/tools/claude", root);
		make_program(prog);
		snprintf(prog, sizeof prog, "%s/ws/bin/%s", root, NOTE_NAME);
		make_program(prog);
		snprintf(prog, sizeof prog, "%s/state", root);      /* where a run's record and what is set aside go */
		make_dir(prog);
		wpe_contain_state_set(prog);
		wpe_run_dir_set(root);              /* the run folder of this test: the rooms of the editor's git start under it */
	}

	test_a_command_gets_a_built_environment_not_the_editors();
	test_the_identity_is_in_the_environment_of_git_work_only();
	test_an_engine_keeps_its_own_login_and_no_other();
	test_the_users_lists_add_names_but_never_a_key_or_a_preload();
	test_only_a_commit_signed_with_ssh_keeps_the_agent_socket();
	test_every_name_the_owner_writes_is_one_a_lane_may_not_give();
	test_every_profile_gives_each_name_once_whatever_the_editor_held();
	test_a_lane_variable_replaces_every_copy_the_editor_held();
	test_a_lane_is_checked_and_started_on_one_reading_of_the_system();
	test_the_passthrough_keeps_the_names_git_facts_and_a_host_command_depend_on();
	test_the_hooks_profiles_have_no_network_whatever_the_web_switch_says();
	test_the_test_seam_keeps_a_prefix_but_never_one_that_would_pass_a_key();
	test_a_prefix_that_does_not_fit_the_report_is_left_out_whole();
	test_a_path_drops_the_entries_a_hostile_folder_could_use();
	test_no_git_of_the_editor_finds_a_program_in_a_folder_a_command_can_write();
	test_the_pinned_git_is_judged_again_at_every_call();
	test_a_program_is_found_in_the_parent_along_the_safe_path();
	test_the_file_size_limit_reads_its_text();
	test_the_report_says_what_is_held_and_the_header_word_follows();
	test_a_start_that_names_no_profile_is_refused_before_the_fork();
	test_strict_refuses_every_start_while_nothing_is_held();
	test_a_contained_child_sees_the_built_environment_and_its_limits();
	test_a_commands_own_errors_are_apart_in_every_sandbox();
	test_a_host_plan_refusal_is_the_sandboxs_and_a_long_workspace_is_not();
	test_off_keeps_the_environment_and_nothing_else();
	test_an_engine_never_runs_a_program_the_workspace_planted();
	test_an_engine_that_sits_in_a_dropped_workspace_folder_is_explained();
	test_the_editors_git_in_a_home_is_refused_for_its_folder_alone();
	test_the_note_names_a_long_folder_whole();
	test_an_allowed_folder_of_any_length_is_kept_whole();
	test_a_word_cut_short_never_allows_the_folder_it_begins_with();
	test_a_path_entry_no_system_could_open_is_dropped_for_an_engine();
	test_a_folder_with_a_space_is_one_folder_in_the_allow_list();
	test_a_path_entry_ending_in_dotdot_goes_on_the_path_by_its_real_path();
	test_a_name_cut_short_never_keeps_the_variable_it_begins_with();
	test_a_workspace_no_system_could_open_refuses_the_start();
	test_the_wrapper_vector_has_the_one_bind_order_the_masks_need();
	test_the_helper_is_given_the_places_the_namespaces_show();
	test_without_namespaces_the_helper_alone_is_given_the_hosts_places();
	test_the_last_stage_is_told_what_the_commands_errors_become();
	test_the_rights_an_older_version_lacks_are_named();
	test_the_floor_of_each_step_is_one_table_and_one_judge();
	test_the_editor_reads_no_version_number_to_decide_a_step();
	test_a_system_without_bwrap_says_what_the_helper_alone_holds();
	test_a_workspace_that_is_the_home_still_has_its_masks_after_the_workspace();
	test_a_place_is_bound_once_and_a_link_name_is_made_after_the_masks();
	test_the_scan_finds_every_git_entry_a_workspace_holds();
	test_the_scan_has_no_depth_limit_sees_the_root_and_names_reftable();
	test_a_git_folder_behind_a_git_file_is_gits_own();
	test_a_held_answer_knows_a_home_that_moved();
	test_the_review_marks_what_your_tools_run();
	test_the_facts_git_gave_name_what_it_reads_and_runs();
	test_the_answer_kept_for_a_workspace_goes_stale_with_its_config_files();
	test_an_answer_is_kept_only_when_its_files_stood_still_under_the_question();
	test_the_names_the_edit_tool_asks_about_are_entries_of_the_review_table();
	test_the_hash_record_judges_a_file_by_what_is_in_it();
	test_the_open_network_runs_bwrap_inside_pasta_with_the_blackholes();
	test_the_endpoint_forwards_the_one_port_and_blackholes_every_other_route();
	test_the_route_table_holds_the_addresses_networks_and_routes_of_the_machine();
	test_the_route_table_lists_both_families_when_the_network_has_ipv6();
	test_a_table_that_does_not_fit_is_no_start_and_never_a_shorter_table();
	test_a_network_inside_the_sandboxs_own_link_range_is_no_start();
	test_a_prefix_a_wider_one_refuses_takes_no_slot_and_no_line();
	test_the_default_route_halves_floor_is_eight_bits_for_ipv4_and_sixteen_for_ipv6();
	test_a_network_with_no_route_of_its_own_is_still_refused();
	wpe_contain_test_dns_trust("/");              /* these cases make their resolver files in the scratch folder */
	test_the_names_decision_takes_the_first_ipv4_resolver_wherever_it_is();
	test_the_names_decision_gives_the_file_the_command_is_shown();
	test_the_resolver_file_is_bound_where_the_sandbox_will_read_it();
	test_a_resolver_file_a_command_can_write_is_not_trusted();
	test_a_place_is_the_systems_when_the_user_can_change_no_part_of_it();
	test_a_chain_of_links_is_followed_up_to_eight_in_a_folder_the_sandbox_does_not_empty();
	test_the_report_word_says_off_or_why_and_nothing_when_names_resolve();
	test_the_forward_is_six_words_in_one_order_and_the_flags_that_keep_the_machine_out_stay();
	test_addresses_only_and_nothing_to_forward_still_say_dns_none_and_show_the_empty_file();
	test_the_resolver_line_is_read_whole_and_a_comment_is_a_comment();
	test_the_resolver_file_is_written_once_per_content();
	test_a_second_path_of_a_hidden_place_is_masked_beside_the_resolver_file();
	test_a_name_laid_after_the_resolver_file_over_it_refuses_the_view_and_takes_no_network_away();
	test_only_the_process_that_made_the_lanes_folder_takes_it_away();
	wpe_contain_test_dns_trust(NULL);
	test_the_setting_reads_blanks_off_and_says_a_word_it_does_not_know_once();
#if WPE_HAS_NETLINK_ROUTES
	test_the_machine_is_read_whole_or_not_at_all();
	test_the_dump_takes_every_table_but_the_local_one_and_no_default_route();
	test_a_route_through_the_default_gateway_is_not_a_network_beside_the_machine();
	test_a_message_shorter_than_its_header_is_an_error_and_never_read();
	test_a_last_message_cut_off_by_the_datagram_is_never_read_past_its_end();
	test_an_attribute_that_says_it_is_longer_than_its_message_is_not_followed();
	test_no_bytes_make_the_dump_read_outside_the_datagram();
	test_an_error_answer_is_an_error_and_never_an_empty_list();
	test_a_dump_that_changed_is_read_again_three_times_and_then_is_an_error();
	test_a_machine_that_cannot_be_read_gets_no_start_and_never_an_empty_table();
#endif
	test_both_runtime_folders_are_masked_with_or_without_the_environment();
	test_an_engines_files_are_the_hosts_own_read_only_with_its_places_writable();
	test_a_hosted_commands_home_is_emptied_before_its_places_and_its_names_are_bound();
	test_every_containment_key_with_a_reader_is_user_only();
	test_the_engines_have_the_endpoint_and_the_web_gives_them_the_open_network();
	test_the_report_names_the_egress_seams_that_are_set();
	test_the_proxy_the_editor_starts_never_tunnels_to_a_private_or_special_use_address();
	test_the_user_is_told_when_the_hosted_command_has_no_hosts_and_what_was_dropped();
	test_the_hosted_command_has_a_proxy_of_its_own_with_its_own_credential();
	test_a_limit_that_is_not_a_positive_number_is_ignored_by_the_proxy();
	test_the_system_answers_for_the_seam_and_keeps_its_answer();
	test_the_header_word_flash_and_notice_follow_what_is_held();
	test_without_the_helper_the_notice_says_places_are_not_checked();
	test_an_installed_helper_is_used_where_it_lies();
	test_a_session_copy_that_cannot_run_refuses_with_a_sentence();
	test_the_helper_refusal_names_both_paths_whole_in_a_long_folder();
	test_a_session_copy_that_went_away_is_not_made_again_from_the_writable_helper();
	test_the_probe_line_names_what_the_system_gives_and_the_package_it_lacks();
	test_the_probe_line_names_packages_only_on_linux();
	test_the_probe_line_keeps_its_hint_at_the_dialogs_width();
	test_the_info_lines_say_the_mode_the_system_and_the_seam();
	test_git_is_told_no_hook_and_where_its_repository_is();
	test_a_command_in_a_sandbox_ends_as_it_did_without_one();
	test_one_writable_view_runs_at_a_time();
	test_a_look_at_ended_runs_leaves_a_run_whose_report_is_owed();
	test_dropping_a_room_leaves_a_run_whose_report_is_owed();
	test_letting_go_of_a_command_that_has_just_exited_does_not_call_back_early();
	test_a_start_with_a_room_leaves_no_copy_of_its_places_behind();
	test_a_start_waits_for_a_command_the_editor_let_go();
	test_a_command_the_user_started_still_refuses_the_next_start();
	test_a_let_go_command_that_outlives_the_end_ladder_still_refuses_the_start();
	test_a_start_made_during_the_wait_does_not_take_the_waiting_starts_room();
	test_a_start_that_waits_is_refused_at_once_when_a_live_command_takes_the_view();
	test_a_start_waits_through_the_assistants_wait_when_there_is_one();
	test_a_wait_the_user_stops_ends_the_start_as_stopped();
	test_the_bound_holds_through_the_assistants_wait_too();
	test_a_wait_that_cannot_have_a_bound_is_not_begun();
	test_a_start_refused_before_its_plan_carries_no_older_refusal_words();
	test_a_start_is_announced_before_the_child_exists();
	test_the_watchs_own_git_run_starts_inside_the_look_and_the_look_runs_once();
	test_the_commit_form_is_never_covered_by_the_watchs_token();
	test_a_start_that_is_no_question_of_the_open_look_is_refused();
	test_a_start_whose_place_was_taken_during_its_look_is_refused_not_written_past_the_table();
	test_a_check_that_did_not_finish_keeps_its_record_for_the_next_editor();
	test_a_look_after_a_command_that_did_not_finish_keeps_its_record_and_says_so();
	test_a_look_before_a_command_that_was_stopped_or_ran_out_of_time_refuses_the_command();
	test_a_tool_start_made_while_the_clearing_git_runs_is_refused();
	test_a_tool_start_made_during_the_look_before_a_command_is_refused();
	test_a_tool_start_made_after_the_clearing_git_ended_and_before_its_output_ended_is_refused();
	test_the_journal_is_written_whole_and_its_editor_is_known_by_pid_start_and_boot();
	test_a_name_with_a_line_break_forges_no_record_in_the_held_ledger();
	test_a_git_made_after_the_last_sign_stays_only_when_it_is_harmless_and_is_said();
	test_a_watch_record_with_a_prefixed_start_is_replayed_by_the_watch();
	test_a_journal_that_is_not_whole_is_said_and_nothing_moves();
	test_the_temporary_journal_of_an_editor_that_is_gone_is_removed_and_one_that_runs_is_left();
	test_each_bad_view_of_a_git_start_is_refused_with_its_own_word();
	test_a_question_about_the_repository_has_no_layer_and_a_read_has_one();
	test_a_git_view_of_a_folder_shows_the_rules_files_above_it_and_nothing_else();
	test_a_record_never_gets_the_name_an_older_editor_left_in_use();
	test_a_room_has_its_three_parts_a_record_and_a_drop();
	test_a_room_waits_for_no_disk();
	test_a_sealed_room_is_a_store_and_its_layers_are_gone();
	test_the_drop_gives_the_user_the_bits_of_every_folder_of_the_users_own_below_the_room();
	test_a_busy_rooms_drop_is_deferred_and_its_seal_refused();
	test_a_room_is_free_when_its_start_was_reaped_by_the_callers_own_wait();
	test_a_room_whose_start_did_not_start_is_free_to_drop();
	test_a_room_past_the_bound_stays_and_does_not_use_up_a_place_in_the_table();
	test_a_dead_editors_room_that_cannot_be_dropped_keeps_its_record_and_says_only_what_happened();
	test_the_drop_never_follows_a_link_out_of_the_room();
	test_the_drop_of_ten_thousand_files_is_quick();
	test_a_room_costs_little_per_start();
	test_the_room_of_an_editor_that_is_gone_is_dropped_by_the_next_one();
	test_a_start_inside_a_replay_does_not_take_the_room_of_the_start_that_ran_it();
	test_the_todo_words_that_write_a_ref_name_only_a_branch();
	test_the_list_of_branches_a_rebase_moves_names_only_branches();
	test_the_labels_of_a_rebase_are_let_through_only_while_one_is_on();
	test_a_view_that_shows_the_state_folder_is_refused_and_git_work_needs_one();
	test_a_view_that_shows_the_run_folder_is_refused();
	test_a_view_that_shows_the_run_folder_as_a_system_folder_is_refused();
	test_a_grant_that_shows_the_run_folder_is_refused();
	test_the_report_says_whether_git_may_write();
	test_a_digest_made_in_steps_is_the_digest_made_at_once();
	test_the_stage_of_a_held_room_is_written_below_folder_descriptors();
	test_the_polite_end_reaches_the_command_and_the_kill_ends_the_sandbox();
	test_a_command_sees_the_workspace_and_not_the_machines_tmp_or_home();
	test_the_channels_words_become_one_typed_outcome_and_one_sentence();
	test_a_program_the_helper_cannot_execute_is_told_as_not_run_with_its_errno();
	test_an_overlay_whose_options_fill_the_page_is_not_made();
	test_a_long_line_of_the_sandbox_keeps_its_start_and_its_last_words();
	test_a_refusal_that_the_credentials_gave_is_not_taken_for_the_scope();
	test_the_end_of_everything_needs_the_witness_the_holds_and_a_living_parent();
	test_only_an_editor_that_is_process_one_tells_its_helper_so();
	/* the names rows change HOME and the state folder, which they put back as far as the owner lets them */
	test_a_name_is_walked_as_the_kernel_walks_it();
	test_a_link_moved_between_the_ask_and_the_lay_is_dropped_with_its_name();
	test_no_name_is_laid_inside_a_credential_place_or_the_runtime_folder();
	test_the_gate_refuses_every_place_the_masks_hide_and_not_the_folder_that_holds_it();
	test_the_one_list_of_credential_places_holds_the_logins_and_the_histories();
	test_the_home_listed_is_shown_whatever_the_workspace_and_the_folders_above_are_refused();
	test_a_workspace_that_is_the_whole_file_system_or_holds_the_home_is_too_wide();
	test_a_link_is_laid_once_however_often_it_is_asked();
	test_the_owners_check_refuses_a_view_with_a_name_where_it_must_not_be();
	test_a_word_of_the_command_line_in_the_home_is_not_shown_unless_listed();
	test_the_vector_of_every_kind_of_name_has_the_one_owner_shape();
	test_a_path_folder_of_thousands_of_links_is_judged_once_for_each_folder_it_leads_into();
	test_the_links_of_a_store_of_packages_show_the_store_once();
	test_a_folder_that_is_not_mostly_links_is_not_shown_for_them();
	test_a_store_refused_for_what_it_holds_does_not_come_in_through_the_folder_above_it();
	test_a_refused_store_does_not_come_in_through_a_folder_whose_other_packages_make_up_its_count();
	test_a_store_that_holds_hidden_things_of_the_users_is_not_shown_whole();
	test_a_store_that_cannot_be_listed_is_not_shown_whole();
	test_a_hidden_place_under_a_store_stays_hidden();
	test_a_link_turned_elsewhere_between_two_starts_is_judged_anew();
	test_a_command_starts_with_two_thousand_packages_and_is_refused_in_words_past_the_limit();
	test_the_whole_chain_of_a_start_gets_the_built_environment_not_the_editors();
	test_the_start_with_many_packages_is_timed();
	test_the_links_left_out_are_said_once_with_their_folder_and_the_key_to_list_it();
	test_a_program_behind_a_link_is_named_only_when_a_command_misses_it();
	test_a_program_behind_a_link_is_named_in_every_language();
	test_a_link_an_engine_left_is_told_from_the_users_by_its_whole_name();
	test_a_link_an_engine_left_is_refused_when_there_was_no_memory_for_its_name();
	test_a_bin_folder_whose_tree_is_a_hidden_place_or_holds_one_gives_its_links_nothing();
	test_the_editors_own_hook_start_keeps_no_link_note();
	test_a_link_into_the_runtime_folder_is_not_offered_in_the_note();
	test_a_view_the_check_refuses_is_a_refusal_with_words_and_memory_is_the_only_failure();
	test_a_place_listed_inside_a_credential_place_beside_a_wider_one_is_refused();
	test_the_other_paths_of_a_folder_are_read_from_the_mount_table();
	test_a_mount_table_that_cannot_be_understood_refuses_the_view();
	test_a_replaced_file_bound_again_hides_its_folder_or_refuses_the_start();
	test_the_mount_table_is_read_once_for_a_view();
	test_a_mount_inside_the_home_gives_its_other_paths();
	test_a_mount_inside_the_home_that_holds_the_system_or_the_home_is_no_other_path();
	test_a_folder_of_the_home_bound_again_in_the_home_keeps_one_first_path();
	test_a_mount_that_shows_a_folder_at_its_own_path_is_no_second_path();
	test_the_mounts_of_the_system_seen_again_under_a_chroot_in_the_home_stay_where_they_are();
	test_a_place_at_in_or_over_another_path_is_refused_with_the_first_path_named();
	test_a_credential_place_listed_by_the_user_is_shown_and_remembered_for_the_pane();
	test_the_note_for_a_hosted_program_names_what_to_install_on_linux_only();
	test_the_note_is_said_once_per_session_and_not_for_a_program_that_is_held_or_let_go();
	test_off_in_the_environment_holds_a_hosted_program_and_off_in_the_file_lets_it_go();
	test_the_engine_notice_is_true_for_each_engine_where_the_program_is_held_or_not();
	test_the_engine_notice_says_the_open_network_while_the_web_switch_is_on();
	test_a_hosted_command_that_runs_bare_says_not_sandboxed_not_contained();
	test_the_bar_speaks_of_the_program_that_starts();
	test_the_seam_cannot_unhold_a_hosted_program_outside_a_test_run();
	test_the_way_to_each_nested_place_inside_a_writable_place_is_bound_onto_itself();
	test_a_changed_word_is_its_own_outcome_and_forgets_nothing();
	test_the_changed_number_names_the_place_when_the_view_merged_two_mentions();
	test_a_place_an_overlay_shows_is_pinned_but_not_checked_inside_and_the_plan_agrees();
	test_every_place_the_helper_checks_is_a_place_the_vector_binds();
	test_a_view_with_more_places_than_the_word_can_number_is_refused();
	run_folder_owner_rows();
	test_the_editors_own_settings_are_known_and_the_rest_is_named();
	test_only_the_workspaces_own_repository_is_shown_and_read_only();
	test_the_users_formatter_and_gits_filters_still_read_the_maven_repository();
	test_the_caches_of_the_build_tools_get_a_layer_or_are_read_only();
	test_a_cache_behind_a_link_is_judged_by_where_it_leads();
	test_each_toolchain_folder_and_the_version_file_are_shown_as_they_should();
	test_logins_kept_inside_a_toolchain_or_beside_another_configuration_folder_are_masked();
	test_the_view_of_every_engine_profile_empties_the_home();
	test_a_spot_is_let_through_only_with_its_own_target();
	test_the_version_managers_settings_are_shown_only_when_they_name_versions();
	test_an_entry_inside_the_workspace_opens_no_repository_that_does_not_claim_it();
	test_a_hook_the_settings_name_is_switched_off();
	test_the_users_hooks_and_the_questions_keep_the_named_hooks();
	test_a_cache_gets_the_sessions_upper_where_the_view_names_one();
	test_every_doubt_gives_the_layer_of_one_command();
	test_the_try_of_the_session_layer_ends_with_its_program();
	test_a_lower_inherited_hard_limit_is_kept_not_raised();  /* last: the limit cannot be raised again */

	drop_root();
	fails += test_dir_failures;
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("ok\n");
	return 0;
}
