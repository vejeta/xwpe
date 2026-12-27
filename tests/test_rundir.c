/* test_rundir.c -- unit test for where the editor's temporary folder goes
 * (we_places.c wpe_tmp_base) and how it is made and named (we_rundir.c).
 *
 * Covers the placement rule: $TMPDIR when it is absolute, a folder of the
 * user, writable and safe to share (not writable by group or others without
 * the sticky bit), else /tmp with the refusal told; the folder made below it
 * (fresh, mode 0700, named for the rest of the editor, said in the trace);
 * a path built inside it that is whole or refused; and the answer of a run
 * that made none.
 *
 * Every folder it makes lies in one test folder made by testdir.h, and is
 * removed by its exact path.  The editor's trace and the debug folders' owner
 * are stand-ins.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "interpose.h"
#include "linebuf.h"
#include "test_pathlimit.h"
#include "test_watchdog.h"
#include "testdir.h"
#include "../we_journal.h"
#include "../we_path.h"
#include "../we_places.h"
#include "../we_procid.h"
#include "../we_rundir.h"
#include "../we_write.h"

#define WATCHDOG_S       120    /* the whole test, before the wait scale */
#define CHILD_WAIT_MS    20000  /* one child of a row */
#define LEAF_PREFIX      "xwpe_"
#define RUN_MODE         0700
#define ROOT_PREFIX      "test_rundir"
#define SAY_SIZE         (3 * WPE_PATH_SIZE)    /* a line may name two paths of the longest size */
#define TOO_LONG_SIZE    (WPE_PATH_SIZE + 64)
#define OWNER_ONLY       0700
#define GROUP_WRITABLE   0770
#define OTHERS_WRITABLE  0777
#define STICKY_OTHERS    01777
#define DEEP_FOLDER_NAME 200
#define DEEP_LEAF_SPARE  12   /* the deep folder leaves less room than the run folder's name takes */

static int fails;
static char said[SAY_SIZE];

/* Stand-ins for three calls of the system, to see what the editor asks of the disk, of the lock and of the
   machine's name: the test's own definitions win over the library's for every file linked in, and each
   hands the call on to the library's own (found by interpose.h, the one owner of that lookup).
   They count (fsync) or refuse (flock, gethostname) on request. */
static int fsync_calls;
static int flock_refused;
static int hostname_refused;

int fsync(int fd)
{
	static int (*real)(int);
	WPE_HOOK_GUARD(fsync);

	fsync_calls++;
	if (!real)
		real = WPE_REAL(fsync);
	return real(fd);
}

int flock(int fd, int operation)
{
	static int (*real)(int, int);
	WPE_HOOK_GUARD(flock);

	if (flock_refused) {
		errno = ENOLCK;
		return -1;
	}
	if (!real)
		real = WPE_REAL(flock);
	return real(fd, operation);
}

int gethostname(char *name, size_t n)
{
	static int (*real)(char *, size_t);
	WPE_HOOK_GUARD(gethostname);

	if (hostname_refused) {
		errno = EFAULT;
		return -1;
	}
	if (!real)
		real = WPE_REAL(gethostname);
	return real(name, n);
}
static char root[TEST_DIR_PATH_SIZE];     /* the test folder every other one is made in */

/* The editor's trace: the lines are kept so a row can read them. */
void wpe_ui_trace(const char *fmt, ...)
{
	va_list ap;
	size_t used = strlen(said);

	va_start(ap, fmt);
	vsnprintf(said + used, sizeof said - used, fmt, ap);
	va_end(ap);
	strncat(said, "\n", sizeof said - strlen(said) - 1);
}

/* The write owner is linked only so that the row for the sandbox's exit
   handler can ask it for a folder of the run after the end; the editor's side
   it calls for windows and messages is never reached by that row. */
void (*WpeMouseChangeShape)(int s) = NULL;
void (*WpeMouseRestoreShape)(void) = NULL;
int e_emergency_save_running(void) { return 0; }
void e_switch_window(int num, void *f) { (void)num; (void)f; }
void e_status_say_until_key(void *f, const char *t) { (void)f; (void)t; }
int e_message(int sw, char *s, void *f) { (void)sw; (void)s; (void)f; return 0; }
int e_message_default_no(char *s, void *f) { return e_message(1, s, f); }
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; (void)buf; (void)size; }
char *e_mkfilename(char *dr, char *fn) { (void)dr; (void)fn; return NULL; }
char *e_bakfilename(char *s) { (void)s; return NULL; }
int e_eol_write_summed(FILE *fp, void *b, int ya, int xa, int ye, int xe, int keep_final, void *sum)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final; (void)sum;
	return 0;
}
int e_eol_write(FILE *fp, void *b, int ya, int xa, int ye, int xe, int keep_final)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final;
	return 0;
}

/* The debug folders' owner is not linked: it only learns where its folders go. */
void wpe_startplan_debug_base_set(const char *base) { (void)base; }

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static void chk_str(const char *what, const char *got, const char *want)
{
	if (strcmp(got, want) != 0) {
		printf("FAIL: %s: got \"%s\" want \"%s\"\n", what, got, want);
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

/* The path of the folder @name of the test folder, made with @mode.  0, or -1 (counted). */
static int make_sub(char *path, size_t n, const char *name, mode_t mode)
{
	if (test_path_join(path, n, root, name) != 0)
		return -1;
	return test_mkdir_mode(root, name, mode);
}

/* The path with every link resolved: what the editor must answer for a folder it takes. */
static void real_of(const char *path, char *out, size_t n)
{
	char resolved[WPE_PATH_SIZE];

	if (realpath(path, resolved) == NULL) {
		printf("FAIL: cannot resolve %s: %s\n", path, strerror(errno));
		fails++;
		snprintf(out, n, "%s", path);
		return;
	}
	snprintf(out, n, "%s", resolved);
}

/* The account database is a stand-in, so a row says who is in a group and who has it as
   their primary group, whatever machine it runs on.  By default every group has no member
   and no other account has it as its primary group: a private group. */
#define FAKE_MEMBER_MAX 2
static const char *fake_members[FAKE_MEMBER_MAX];
static struct group fake_group;
static struct passwd fake_account;
static int fake_account_listed, fake_account_next;

/* Make the stand-in database the default again: a private group. */
static void fake_accounts_private(void)
{
	fake_members[0] = NULL;
	fake_account_listed = 0;
}

/* Put one account other than this user in every group. */
static void fake_accounts_member(void)
{
	fake_members[0] = "somebody";
	fake_members[1] = NULL;
}

/* List one account other than this user that has the user's group as its primary group. */
static void fake_accounts_other_primary(void)
{
	fake_account.pw_uid = geteuid() + 1;
	fake_account.pw_gid = getegid();
	fake_account_listed = 1;
}

struct group *getgrgid(gid_t gid)
{
	fake_group.gr_name = "stand-in";
	fake_group.gr_gid = gid;
	fake_group.gr_mem = (char **)fake_members;
	return &fake_group;
}

void setpwent(void) { fake_account_next = 0; }
void endpwent(void) { fake_account_next = 0; }

struct passwd *getpwent(void)
{
	if (fake_account_next >= fake_account_listed)
		return NULL;
	fake_account_next++;
	return &fake_account;
}

/* Can a row that needs a TMPDIR to be taken see one?  Not where "/" belongs to neither the
   user nor root (a user namespace that maps only the user): there every TMPDIR is refused. */
static int chain_can_be_safe(const char *row)
{
	struct stat st;
	int ours = stat("/", &st) == 0 && (st.st_uid == geteuid() || st.st_uid == 0);

	return test_observation(ours, row, "\"/\" belongs to neither this user nor root, so every TMPDIR is refused here");
}

static const char *last_why;     /* the reason of the last refusal, or NULL */

static void base_with_tmpdir(const char *value, char *out, size_t n, int *rc)
{
	if (value == NULL)
		unsetenv("TMPDIR");
	else
		setenv("TMPDIR", value, 1);
	*rc = wpe_tmp_base_why(out, n, &last_why);
}

/* The reason of the last refusal as text, "(none)" when there was none. */
static const char *why_text(void)
{
	return last_why != NULL ? last_why : "(none)";
}

/* @scenario SC-run-folder-13 */
static void test_the_base_without_a_usable_tmpdir_is_tmp(void)
{
	char out[WPE_PATH_SIZE], missing[TEST_DIR_PATH_SIZE];
	int rc;

	base_with_tmpdir(NULL, out, sizeof out, &rc);
	chk("TMPDIR unset is not a refusal", rc, WPE_TMP_BASE_TAKEN);
	chk_str("and the base is /tmp", out, "/tmp");
	base_with_tmpdir("", out, sizeof out, &rc);
	chk("TMPDIR empty is not a refusal", rc, WPE_TMP_BASE_TAKEN);
	chk_str("and the base is /tmp", out, "/tmp");
	base_with_tmpdir("relative/dir", out, sizeof out, &rc);
	chk("a relative TMPDIR is refused", rc, WPE_TMP_BASE_REFUSED);
	chk_str("and the base is /tmp", out, "/tmp");
	if (test_path_join(missing, sizeof missing, root, "no-such-folder") != 0)
		return;
	base_with_tmpdir(missing, out, sizeof out, &rc);
	chk("a TMPDIR that names no folder is refused", rc, WPE_TMP_BASE_REFUSED);
	chk_str("and the base is /tmp", out, "/tmp");
}

/* @scenario SC-run-folder-14 */
static void test_a_tmpdir_that_is_too_long_is_refused(void)
{
	char out[WPE_PATH_SIZE], *value = malloc(TOO_LONG_SIZE + 2);
	int rc;

	if (value == NULL)
		exit(2);
	value[0] = '/';
	memset(value + 1, 'a', TOO_LONG_SIZE);
	value[TOO_LONG_SIZE + 1] = '\0';
	base_with_tmpdir(value, out, sizeof out, &rc);
	free(value);
	chk("a TMPDIR longer than a path is refused", rc, WPE_TMP_BASE_REFUSED);
	chk_str("and the base is /tmp", out, "/tmp");
}

/* @scenario SC-run-folder-15 */
static void test_a_safe_tmpdir_is_taken(void)
{
	char dir[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
	int rc;

	if (make_sub(dir, sizeof dir, "safe", OWNER_ONLY) != 0)
		return;
	base_with_tmpdir(dir, out, sizeof out, &rc);
	real_of(dir, real, sizeof real);
	chk("a folder of the user that only the user can write is taken", rc, WPE_TMP_BASE_TAKEN);
	chk_str("and it is the base", out, real);
	rmdir(dir);
}

/* @scenario SC-run-folder-16 */
static void test_a_tmpdir_others_can_write_without_the_sticky_bit_is_refused(void)
{
	char dir[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
	int rc;

	if (make_sub(dir, sizeof dir, "shared", OTHERS_WRITABLE) != 0)
		return;
	base_with_tmpdir(dir, out, sizeof out, &rc);
	chk("a folder others can write, with no sticky bit, is refused", rc, WPE_TMP_BASE_REFUSED);
	chk_str("and the base is /tmp", out, "/tmp");
	chk_str("and the reason is that others can write", why_text(), WPE_TMP_WHY_OTHERS_WRITE);
	if (test_premise_special_bits(root, S_ISVTX, "a TMPDIR with the sticky bit", "the sticky bit on a folder")
	    && test_chmod_mode(root, "shared", STICKY_OTHERS) == 0) {
		base_with_tmpdir(dir, out, sizeof out, &rc);
		real_of(dir, real, sizeof real);
		chk("the same folder with the sticky bit is taken", rc, WPE_TMP_BASE_TAKEN);
		chk_str("and it is the base", out, real);
	}
	rmdir(dir);
}

/* @scenario SC-run-folder-26 */
static void test_a_tmpdir_a_group_of_others_can_write_is_refused(void)
{
	char dir[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE];
	gid_t other = test_other_group();
	int rc;

	if (!test_observation(other != TEST_DIR_NO_GROUP, "a TMPDIR written by another group",
	                      "the user is in no group besides the primary one"))
		return;
	if (make_sub(dir, sizeof dir, "grouped", GROUP_WRITABLE) != 0)
		return;
	if (chown(dir, (uid_t)-1, other) != 0) {
		printf("FAIL: cannot give %s the group %ld: %s\n", dir, (long)other, strerror(errno));
		fails++;
		rmdir(dir);
		return;
	}
	base_with_tmpdir(dir, out, sizeof out, &rc);
	chk("a folder another group can write, with no sticky bit, is refused", rc, WPE_TMP_BASE_REFUSED);
	chk_str("and the base is /tmp", out, "/tmp");
	rmdir(dir);
}

/* @scenario SC-run-folder-25 */
static void test_a_tmpdir_only_the_users_private_group_can_write_is_taken(void)
{
	char dir[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
	int rc;

	fake_accounts_private();
	if (make_sub(dir, sizeof dir, "private", GROUP_WRITABLE) != 0)
		return;
	base_with_tmpdir(dir, out, sizeof out, &rc);
	real_of(dir, real, sizeof real);
	chk("a folder only the user's private group can write is taken", rc, WPE_TMP_BASE_TAKEN);
	chk_str("and it is the base", out, real);
	rmdir(dir);
}

/* A group-writable folder of the user's own group, judged with the account database in
   whatever state the caller left it; the answer of wpe_tmp_base. */
static int group_folder_answer(const char *name, char *out, size_t n)
{
	char dir[TEST_DIR_PATH_SIZE];
	int rc = -1;

	if (make_sub(dir, sizeof dir, name, GROUP_WRITABLE) != 0)
		return -1;
	base_with_tmpdir(dir, out, n, &rc);
	rmdir(dir);
	return rc;
}

/* @scenario SC-run-folder-39 */
static void test_a_group_with_another_member_is_not_private(void)
{
	char out[WPE_PATH_SIZE];

	fake_accounts_member();
	chk("a folder the user's group can write is refused when another account is in the group",
	    group_folder_answer("member", out, sizeof out), WPE_TMP_BASE_REFUSED);
	fake_accounts_private();
}

/* @scenario SC-run-folder-40 */
static void test_a_group_that_is_another_accounts_primary_group_is_not_private(void)
{
	char out[WPE_PATH_SIZE];

	fake_accounts_other_primary();
	chk("a folder the user's group can write is refused when another account has it as its primary group",
	    group_folder_answer("primary", out, sizeof out), WPE_TMP_BASE_REFUSED);
	fake_accounts_private();
}

/* @scenario SC-run-folder-41 */
static void test_a_group_that_is_not_the_effective_group_is_not_private(void)
{
	char dir[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE];
	gid_t other = test_other_group();
	int rc;

	if (!test_observation(other != TEST_DIR_NO_GROUP, "a group that is not the effective one",
	                      "the user is in no group besides the primary one"))
		return;
	fake_accounts_private();
	if (make_sub(dir, sizeof dir, "other-group", GROUP_WRITABLE) != 0)
		return;
	if (chown(dir, (uid_t)-1, other) != 0) {
		printf("FAIL: cannot give %s the group %ld: %s\n", dir, (long)other, strerror(errno));
		fails++;
		rmdir(dir);
		return;
	}
	base_with_tmpdir(dir, out, sizeof out, &rc);
	chk("a folder a group other than the effective one can write is refused although that group looks private",
	    rc, WPE_TMP_BASE_REFUSED);
	rmdir(dir);
}

/* @scenario SC-run-folder-17 */
static void test_a_tmpdir_that_is_a_file_is_refused(void)
{
	char dir[TEST_DIR_PATH_SIZE], file[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE];
	int rc;

	if (make_sub(dir, sizeof dir, "holder", OWNER_ONLY) != 0)
		return;
	if (test_put_mode(dir, "a-file", "x\n", 0600) != 0 || test_path_join(file, sizeof file, dir, "a-file") != 0)
		return;
	base_with_tmpdir(file, out, sizeof out, &rc);
	chk("a TMPDIR that is a file is refused", rc, WPE_TMP_BASE_REFUSED);
	unlink(file);
	rmdir(dir);
}

/* @scenario SC-run-folder-18 */
static void test_a_run_that_made_no_folder_has_no_path(void)
{
	char path[WPE_PATH_SIZE], dir[WPE_PATH_SIZE];

	chk("before the begin there is no run folder", wpe_run_dir(dir, sizeof dir), -1);
	chk("so a path inside it is refused", wpe_run_path(path, sizeof path, "leaf"), -1);
	chk("and nobody made it", (long)wpe_run_folder_maker(), 0);
}

/* @scenario SC-run-folder-19 */
static void test_the_folder_is_made_below_tmpdir_and_named(void)
{
	char made[TEST_DIR_PATH_SIZE], base[WPE_PATH_SIZE], run[WPE_PATH_SIZE], path[WPE_PATH_SIZE], want[WPE_PATH_SIZE];
	struct stat st;

	if (make_sub(made, sizeof made, "below", OWNER_ONLY) != 0)
		return;
	real_of(made, base, sizeof base);
	setenv("TMPDIR", made, 1);
	said[0] = '\0';
	chk("the folder is made", wpe_run_folder_begin(), 0);
	chk("and named for the editor", wpe_run_dir(run, sizeof run), 0);
	chk("the prefix is joined", test_path_join(want, sizeof want, base, LEAF_PREFIX), 0);
	chk_true("it lies directly below TMPDIR with the editor's prefix", strncmp(run, want, strlen(want)) == 0);
	chk_true("and nothing deeper", strchr(run + strlen(base) + 1, '/') == NULL);
	chk("it is a folder of the user", stat(run, &st), 0);
	chk("with the mode only the user can enter", st.st_mode & 07777, RUN_MODE);
	snprintf(want, sizeof want, "run folder %s\n", run);
	chk_str("the trace says where it is", said, want);
	chk("the maker is this process", (long)wpe_run_folder_maker(), (long)getpid());
	chk("a path inside it is whole", wpe_run_path(path, sizeof path, "we_sys"), 0);
	chk("the expected path is joined", test_path_join(want, sizeof want, run, "we_sys"), 0);
	chk_str("below the folder", path, want);
	chk("a path that does not fit is refused", wpe_run_path(path, 8, "we_sys"), -1);
	wpe_run_folder_end();
	rmdir(made);
}

/** begin_below_root - Make the run folder below a fresh folder of the test.
 * @name: the fresh folder's name; @run: receives the run folder's path.
 * Return: 0, or -1 (and a failure counted) when the folder could not be made. */
static int begin_below_root(const char *name, char *run, size_t n)
{
	char made[TEST_DIR_PATH_SIZE];

	if (make_sub(made, sizeof made, name, OWNER_ONLY) != 0)
		return -1;
	setenv("TMPDIR", made, 1);
	if (wpe_run_folder_begin() != 0 || wpe_run_dir(run, n) != 0) {
		chk("the folder is made for the end rows", -1, 0);
		return -1;
	}
	return 0;
}

/** end_below_root - Remove the fresh folder begin_below_root made, by its path.
 * A test run leaves nothing in the user's TMPDIR: the run folder inside it is
 * removed by the editor's end, this removes the folder around it.
 * @name: the name given to begin_below_root. */
static void end_below_root(const char *name)
{
	char made[TEST_DIR_PATH_SIZE];

	if (test_path_join(made, sizeof made, root, name) != 0)
		return;
	if (rmdir(made) != 0) {
		printf("FAIL: the folder %s is not empty after its row: %s\n", made, strerror(errno));
		fails++;
	}
}

/** put_in_folder - Make a file, or a folder with no permission, below @dir. */
static void put_in_folder(const char *dir, const char *leaf, int as_locked_folder)
{
	char path[WPE_PATH_SIZE];
	int fd;

	if (test_path_join(path, sizeof path, dir, leaf) != 0)
		return;
	if (as_locked_folder) {
		mkdir(path, 0);
		return;
	}
	fd = open(path, O_WRONLY | O_CREAT, 0600);
	if (fd >= 0)
		close(fd);
}

/* @scenario SC-run-folder-24 */
static void test_the_end_removes_the_folder_with_what_a_command_left_in_it(void)
{
	char run[WPE_PATH_SIZE], below[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
	struct stat st;

	if (begin_below_root("end-all", run, sizeof run) != 0)
		return;
	put_in_folder(run, "we_sys", 0);
	put_in_folder(run, "overlay-work", 1);
	if (test_path_join(below, sizeof below, run, "rooms") == 0 && mkdir(below, OWNER_ONLY) == 0)
		put_in_folder(below, "r.1", 0);
	wpe_run_folder_end();
	chk("the folder and all that was in it are gone", lstat(run, &st) == 0, 0);
	chk("the name is cleared", wpe_run_dir(path, sizeof path), -1);
	chk("so a path inside it is refused", wpe_run_path(path, sizeof path, "we_sys"), -1);
	chk("and nobody is the maker", (long)wpe_run_folder_maker(), 0);
	chk("the owner of the editor's own folders cannot make one after the end (the exit handler of the sandbox runs here)",
	    wpe_own_dir(WPE_OWN_RUN, "rooms", WPE_OWN_MAKE, &(WpeOwnDir){{0}}, &(WpeWriteOutcome){0}), -1);
	wpe_run_folder_end();
	chk("a second end changes nothing", lstat(run, &st) == 0, 0);
	end_below_root("end-all");
}

/* @scenario SC-run-folder-25 */
static void test_a_forked_child_never_removes_its_parents_folder(void)
{
	char run[WPE_PATH_SIZE];
	struct stat st;
	pid_t pid;
	int status = 0;

	if (begin_below_root("end-child", run, sizeof run) != 0)
		return;
	pid = fork();
	if (pid == 0) {
		wpe_run_folder_end();
		wpe_run_folder_end_from_handler();
		_exit(0);
	}
	if (pid < 0 || (status = test_wait_child(pid, CHILD_WAIT_MS)) < 0) {
		chk("the child ran", -1, 0);
		return;
	}
	chk("the folder is still there after the child's end", lstat(run, &st), 0);
	wpe_run_folder_end();
	chk("the maker's end removes it", lstat(run, &st) == 0, 0);
	end_below_root("end-child");
}

/* @scenario SC-run-folder-26 */
static void test_the_handler_form_removes_an_empty_folder_and_leaves_a_full_one(void)
{
	char run[WPE_PATH_SIZE];
	struct stat st;

	if (begin_below_root("end-handler-empty", run, sizeof run) != 0)
		return;
	wpe_run_folder_end_from_handler();
	chk("an empty folder is removed", lstat(run, &st) == 0, 0);
	wpe_run_folder_end();
	end_below_root("end-handler-empty");
	if (begin_below_root("end-handler-full", run, sizeof run) != 0)
		return;
	put_in_folder(run, "left", 0);
	wpe_run_folder_end_from_handler();
	chk("a folder with a file in it is left for the sweep", lstat(run, &st), 0);
	wpe_run_folder_end();
	chk("the orderly end removes it", lstat(run, &st) == 0, 0);
	end_below_root("end-handler-full");
}

/* @scenario SC-run-folder-27 */
static void test_the_handler_form_before_the_begin_does_nothing(void)
{
	wpe_run_folder_end_from_handler();
	wpe_run_folder_end();
	chk("no folder was made, nobody is the maker", (long)wpe_run_folder_maker(), 0);
}

/* @scenario SC-run-folder-20 */
static void test_a_tmpdir_that_cannot_hold_it_falls_back_and_says_so(void)
{
	char run[WPE_PATH_SIZE], missing[TEST_DIR_PATH_SIZE];

	if (test_path_join(missing, sizeof missing, root, "no-such-folder") != 0)
		return;
	setenv("TMPDIR", missing, 1);
	said[0] = '\0';
	chk("the editor still starts", wpe_run_folder_begin(), 0);
	chk("with a folder", wpe_run_dir(run, sizeof run), 0);
	chk_true("below /tmp", strncmp(run, "/tmp/" LEAF_PREFIX, strlen("/tmp/" LEAF_PREFIX)) == 0);
	chk_true("and the trace says the TMPDIR was refused, and why, without its path",
	        strstr(said, "TMPDIR refused (No such file or directory), using /tmp") != NULL);
	wpe_run_folder_end();
}

/* @scenario SC-run-folder-23 */
static void test_a_safe_tmpdir_below_a_folder_others_can_rename_in_is_refused(void)
{
	char pub[TEST_DIR_PATH_SIZE], mine[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
	int rc;

	if (make_sub(pub, sizeof pub, "pub", OTHERS_WRITABLE) != 0)
		return;
	if (test_mkdir_mode(pub, "mine", OWNER_ONLY) != 0 || test_path_join(mine, sizeof mine, pub, "mine") != 0) {
		rmdir(pub);
		return;
	}
	base_with_tmpdir(mine, out, sizeof out, &rc);
	chk("a folder only the user can write, below one others can rename in, is refused", rc, WPE_TMP_BASE_REFUSED);
	chk_str("and the base is /tmp", out, "/tmp");
	if (test_premise_special_bits(root, S_ISVTX, "a TMPDIR below a sticky folder", "the sticky bit on a folder")
	    && test_chmod_mode(root, "pub", STICKY_OTHERS) == 0) {
		base_with_tmpdir(mine, out, sizeof out, &rc);
		real_of(mine, real, sizeof real);
		chk("the same folder below one with the sticky bit is taken", rc, WPE_TMP_BASE_TAKEN);
		chk_str("and it is the base", out, real);
	}
	rmdir(mine);
	rmdir(pub);
}

/* @scenario SC-run-folder-24 */
static void test_a_link_is_judged_where_it_leads_and_the_base_is_the_target(void)
{
	char pub[TEST_DIR_PATH_SIZE], mine[TEST_DIR_PATH_SIZE], safe[TEST_DIR_PATH_SIZE];
	char bad[TEST_DIR_PATH_SIZE], good[TEST_DIR_PATH_SIZE], out[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
	int rc;

	if (make_sub(pub, sizeof pub, "pub", OTHERS_WRITABLE) != 0 || make_sub(safe, sizeof safe, "safe", OWNER_ONLY) != 0)
		return;
	if (test_mkdir_mode(pub, "mine", OWNER_ONLY) != 0 || test_path_join(mine, sizeof mine, pub, "mine") != 0
	    || test_path_join(bad, sizeof bad, root, "lnk-bad") != 0 || test_path_join(good, sizeof good, root, "lnk-good") != 0)
		return;
	if (symlink(mine, bad) != 0 || symlink(safe, good) != 0) {
		printf("FAIL: cannot make the links: %s\n", strerror(errno));
		fails++;
		return;
	}
	base_with_tmpdir(bad, out, sizeof out, &rc);
	chk("a link to a folder below one others can rename in is refused", rc, WPE_TMP_BASE_REFUSED);
	base_with_tmpdir(good, out, sizeof out, &rc);
	real_of(safe, real, sizeof real);
	chk("a link to a safe folder is taken", rc, WPE_TMP_BASE_TAKEN);
	chk_str("and the base is the folder it leads to, never the link", out, real);
	unlink(bad);
	unlink(good);
	rmdir(mine);
	rmdir(pub);
	rmdir(safe);
}

#ifdef HAVE_USER_MOUNT_NAMESPACES
/* How the child of the user-namespace row says it could not make its namespace. */
#define NAMESPACE_UNAVAILABLE 77
#define NAMESPACE_REFUSED_OK  0
#define NAMESPACE_TAKEN_BAD   1
#define NAMESPACE_WRONG_WHY   2
#define NAMESPACE_MAP_SIZE    64
#define NAMESPACE_SHARED_DIR  "/var/tmp"

/* Write @text into the file @path of this process (the maps of a new user namespace).  0, or -1. */
static int write_map(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY);
	ssize_t put;

	if (fd < 0)
		return -1;
	put = write(fd, text, strlen(text));
	close(fd);
	return put == (ssize_t)strlen(text) ? 0 : -1;
}

/* Enter a user namespace that maps only this user (as root), as unshare -r does.  0, or -1. */
static int enter_user_namespace(void)
{
	char map[NAMESPACE_MAP_SIZE];
	uid_t uid = geteuid();
	gid_t gid = getegid();

	if (unshare(CLONE_NEWUSER) != 0 || write_map("/proc/self/setgroups", "deny") != 0)
		return -1;
	snprintf(map, sizeof map, "0 %ld 1\n", (long)uid);
	if (write_map("/proc/self/uid_map", map) != 0)
		return -1;
	snprintf(map, sizeof map, "0 %ld 1\n", (long)gid);
	return write_map("/proc/self/gid_map", map);
}

/* What the child of the namespace row does: judge /var/tmp from inside the namespace and exit with the verdict. */
static const char *namespace_dir = NAMESPACE_SHARED_DIR;   /* the folder the child offers as TMPDIR */

/* Offer @dir as TMPDIR and end with the verdict. */
static void judge_and_exit(const char *dir)
{
	char out[WPE_PATH_SIZE];
	const char *why = NULL;

	setenv("TMPDIR", dir, 1);
	if (wpe_tmp_base_why(out, sizeof out, &why) == WPE_TMP_BASE_REFUSED)
		_exit(why != NULL && strcmp(why, WPE_TMP_WHY_OWNER) == 0 ? NAMESPACE_TAKEN_BAD : NAMESPACE_WRONG_WHY);
	_exit(strcmp(out, dir) == 0 ? NAMESPACE_REFUSED_OK : NAMESPACE_WRONG_WHY);
}

static void namespace_child(void)
{
	if (enter_user_namespace() != 0)
		_exit(NAMESPACE_UNAVAILABLE);
	judge_and_exit(namespace_dir);
}

/* A namespace that maps a whole range of accounts is made by the host's helper programs, so this program runs
   itself behind unshare with this word and the folder to judge. */
#define JUDGE_WORD       "judge-as-tmpdir"
#define RANGE_COMMAND    "unshare --map-root-user --map-auto sh -c '%s' 2>/dev/null"
#define RANGE_COMMAND_SIZE 256
#define RANGE_JUDGE      "exec \"$ROW_SELF\" " JUDGE_WORD " \"$ROW_DIR\""

/* Run the shell text @what in such a namespace, for the folder @dir.  Its exit code, or -1. */
static int run_in_range_namespace(const char *what, const char *dir)
{
	char self[WPE_PATH_SIZE], command[RANGE_COMMAND_SIZE];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	int status;

	if (n <= 0)
		return -1;
	self[n] = '\0';
	setenv("ROW_SELF", self, 1);
	setenv("ROW_DIR", dir, 1);
	if (snprintf(command, sizeof command, RANGE_COMMAND, what) >= (int)sizeof command)
		return -1;
	fflush(NULL);
	status = system(command);
	return status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Run namespace_child in a child process.  Its exit code, or -1 when it did not exit. */
static int run_namespace_child(void)
{
	int status;
	pid_t pid;

	fflush(NULL);
	pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0)
		namespace_child();
	status = test_wait_child(pid, CHILD_WAIT_MS);
	if (status < 0 || !WIFEXITED(status))
		return -1;
	return WEXITSTATUS(status);
}
#endif /* HAVE_USER_MOUNT_NAMESPACES */

/* @scenario SC-run-folder-27 */
static void test_a_tmpdir_owned_by_nobody_in_a_user_namespace_is_refused(void)
{
#ifdef HAVE_USER_MOUNT_NAMESPACES
	struct stat st;
	int verdict;

	if (!test_observation(stat(NAMESPACE_SHARED_DIR, &st) == 0 && S_ISDIR(st.st_mode)
	                      && st.st_uid != geteuid() && geteuid() != 0, "a TMPDIR owned by nobody",
	                      NAMESPACE_SHARED_DIR " is not a folder of another user here, or this user is root "
	                      "(whom a namespace maps to root)"))
		return;
	verdict = run_namespace_child();
	if (!test_observation(verdict != NAMESPACE_UNAVAILABLE, "a TMPDIR owned by nobody",
	                      "a user namespace cannot be made here"))
		return;
	chk("inside a user namespace a shared sticky folder of the real root is the system's and is taken", verdict, NAMESPACE_REFUSED_OK);
#else
	test_observation(0, "a TMPDIR owned by nobody", "this platform has no user namespaces");
#endif
}

/* A folder of the real root that is not one of the system's shared places: every account outside a user
   namespace shows as nobody there, so its owner cannot be told from another user's. */
#define NAMESPACE_FOREIGN_DIR "/usr"

/* @scenario SC-run-folder-65 */
static void test_a_folder_of_an_unknown_owner_that_is_not_a_system_place_is_refused_in_a_user_namespace(void)
{
#ifdef HAVE_USER_MOUNT_NAMESPACES
	struct stat st;
	int verdict;

	if (!test_observation(stat(NAMESPACE_FOREIGN_DIR, &st) == 0 && S_ISDIR(st.st_mode)
	                      && st.st_uid != geteuid() && geteuid() != 0, "a TMPDIR of an unknown owner",
	                      NAMESPACE_FOREIGN_DIR " is not a folder of another user here, or this user is root"))
		return;
	namespace_dir = NAMESPACE_FOREIGN_DIR;
	verdict = run_namespace_child();
	namespace_dir = NAMESPACE_SHARED_DIR;
	if (!test_observation(verdict != NAMESPACE_UNAVAILABLE, "a TMPDIR of an unknown owner",
	                      "a user namespace cannot be made here"))
		return;
	chk("inside a user namespace a folder of an unknown owner that is not the system's place is refused for its owner",
	    verdict, NAMESPACE_TAKEN_BAD);
#else
	test_observation(0, "a TMPDIR of an unknown owner", "this platform has no user namespaces");
#endif
}

/* @scenario SC-run-folder-65 */
static void test_a_namespace_with_a_range_of_accounts_takes_tmp_and_refuses_a_strangers_folder(void)
{
#ifdef HAVE_USER_MOUNT_NAMESPACES
	static const char row[] = "a namespace that maps 65536 accounts";
	char dir[TEST_DIR_PATH_SIZE], real[WPE_PATH_SIZE];
	struct stat st;

	/* The number of nobody has to be one the namespace maps, which is what the row is for. */
	if (!test_observation(geteuid() != 0 && run_in_range_namespace("test $(awk \"{n+=\\$3} END{print n}\" /proc/self/uid_map) -gt 65535", "") == 0,
	                      row, "the host gives this user no range of accounts, or this user is root"))
		return;
	if (test_observation(stat("/tmp", &st) == 0 && st.st_uid == 0 && (st.st_mode & S_ISVTX) != 0, row,
	                     "/tmp is not the sticky folder of root"))
		chk("/tmp, shown as nobody's there, is the system's and is taken",
		    run_in_range_namespace(RANGE_JUDGE, "/tmp"), NAMESPACE_REFUSED_OK);
	if (make_sub(dir, sizeof dir, "range", OWNER_ONLY) != 0)
		return;
	real_of(dir, real, sizeof real);
	if (test_observation(run_in_range_namespace(RANGE_JUDGE, real) == NAMESPACE_REFUSED_OK, row,
	                     "the way to the test's own folder is not safe there")) {
		chk("the same folder, given to another account of the namespace, is refused for its owner",
		    run_in_range_namespace("chown 1000 \"$ROW_DIR\" && " RANGE_JUDGE, real), NAMESPACE_TAKEN_BAD);
		chk("and given to nobody, whom the namespace maps, it is refused too",
		    run_in_range_namespace("chown 65534 \"$ROW_DIR\" && chmod 1777 \"$ROW_DIR\" && " RANGE_JUDGE, real),
		    NAMESPACE_TAKEN_BAD);
	}
	rmdir(dir);
#else
	test_observation(0, "a namespace that maps 65536 accounts", "this platform has no user namespaces");
#endif
}

/* Which maps name everybody: what the first namespace has, the same in several lines, and everything less. */
/* @scenario SC-run-folder-65 */
static void test_a_map_names_everybody_by_the_sum_of_its_lines(void)
{
	static const struct {
		const char *what, *map;
		int everybody;
	} rows[] = {
		{"the first namespace, as the kernel writes it", "         0          0 4294967295\n", 1},
		{"two lines", "0 0 1\n1 1 4294967294\n", 1},
		{"three lines, the last with no line break", "0 1000 1\n1 0 1000\n1001 1001 4294966294", 1},
		{"two lines, one account short", "0 0 1\n1 1 4294967293\n", 0},
		{"one account", "0 1000 1\n", 0},
		{"a range of 65536", "0 1000 1\n1 100000 65536\n", 0},
		{"no line yet", "", 0},
		{"empty lines only", "\n\n", 0},
		{"a line cut after two numbers, never filled from the next", "0 0\n4294967295 1 1\n", 0},
		{"words", "every account 4294967295\n", 0},
		{"a number past every range", "0 0 99999999999999999999999\n", 1},
		{"numbers whose sum would wrap", "0 0 4294967294\n0 0 18446744073709551615\n", 1},
	};
	size_t k;

	for (k = 0; k < sizeof rows / sizeof rows[0]; k++)
		chk(rows[k].what, wpe_places_map_names_everybody(rows[k].map), rows[k].everybody);
}

/* Make folders below @start until the path is @target bytes long; the leaf's path goes to @out.  0, or -1 (counted). */
static int make_deep(const char *start, size_t target, char *out, size_t n)
{
	size_t len, step;
	char name[DEEP_FOLDER_NAME + 1];

	snprintf(out, n, "%s", start);
	for (len = strlen(out); len < target; len = strlen(out)) {
		step = target - len - 1;
		if (step > DEEP_FOLDER_NAME)
			step = (step <= 2 * DEEP_FOLDER_NAME + 2) ? step / 2 : DEEP_FOLDER_NAME;
		memset(name, 'd', step);
		name[step] = '\0';
		if (len + 1 + step >= n || snprintf(out + len, n - len, "/%s", name) < 0 || mkdir(out, OWNER_ONLY) != 0) {
			printf("FAIL: cannot make a folder of %zu bytes below %.*s: %s\n", step, (int)len, out, strerror(errno));
			fails++;
			return -1;
		}
	}
	return 0;
}

/* Remove the folders made by make_deep, deepest first, down to (not including) @stop. */
static void remove_deep(char *leaf, const char *stop)
{
	char *slash;

	while (strlen(leaf) > strlen(stop)) {
		rmdir(leaf);
		slash = strrchr(leaf, '/');
		if (slash == NULL)
			return;
		*slash = '\0';
	}
}

/* The number a row builds a deep folder to is never more than the system's own
   PATH_MAX, whatever pathconf says: macOS answered with more than its mkdir takes. */
static void test_a_deep_folder_is_never_built_past_the_systems_own_limit(void)
{
	chk_true("pathconf's answer inside the limit stands", test_path_limit_of(100, 4096) == 100);
	chk_true("an answer past PATH_MAX is cut to it", test_path_limit_of((long)WPE_PLATFORM_PATH_MAX + 300, 100000) == WPE_PLATFORM_PATH_MAX);
	chk_true("no answer means the system's number", test_path_limit_of(-1, 100000) == WPE_PLATFORM_PATH_MAX);
	chk_true("the caller's room still caps it", test_path_limit_of((long)WPE_PLATFORM_PATH_MAX, 80) == 80);
}

/* @scenario SC-run-folder-28 */
static void test_a_safe_tmpdir_too_deep_for_the_folder_falls_back_and_says_so(void)
{
	char leaf[WPE_PATH_SIZE], run[WPE_PATH_SIZE], out[WPE_PATH_SIZE], stop[TEST_DIR_PATH_SIZE];
	int rc;

	real_of(root, stop, sizeof stop);
	if (make_deep(stop, test_path_limit(stop, sizeof leaf) - DEEP_LEAF_SPARE, leaf, sizeof leaf) != 0) {
		remove_deep(leaf, stop);
		return;
	}
	base_with_tmpdir(leaf, out, sizeof out, &rc);
	chk("a deep folder the editor can use is taken as the base", rc, WPE_TMP_BASE_TAKEN);
	said[0] = '\0';
	chk("the start still goes on", wpe_run_folder_begin(), 0);
	chk("with a folder", wpe_run_dir(run, sizeof run), 0);
	chk_true("below /tmp, as its name does not fit below the deep one", strncmp(run, "/tmp/" LEAF_PREFIX, strlen("/tmp/" LEAF_PREFIX)) == 0);
	chk_true("and the trace says the base could not hold it", strstr(said, "cannot hold it") != NULL);
	wpe_run_folder_end();
	remove_deep(leaf, stop);
}

/* ---- the record and the sweep: what the next start does with what a dead editor left ---- */

#define STATE_PREFIX     "test_rundir_state"
#define RECORD_TEXT_SIZE (WPE_PATH_SIZE * 4)
#define RECORD_MODE_KEEP ((mode_t)-1)     /* leave the record the mode the writer gave it */
#define HOST_SIZE        256
#define OTHER_HOST       "another-machine.invalid"
#define SETGID_FOLDER    02700
#define ZEROS_SIZE       64
#define OWNER_FILE       0600
#define SHARED_FOLDERS   3
#define SHARED_FILES     4000              /* three folders of this many pass the bound of a start together */
#define MORE_THAN_ONE_START 500           /* entries past the bound a start removes */
#define DEAD_PID         2147483646       /* a pid no process has */
#define WRONG_START      "1"              /* a start time no process of this boot has */
#define MANY_FILES       5000
#define TOGETHER_ROUNDS  8
#define TOGETHER_EDITORS 4
#define HOLD_BYTE        'x'

static char state_root[TEST_DIR_PATH_SIZE];       /* XDG_STATE_HOME of every row: nothing reaches the user's own */

/** records_dir - The folder the records of run folders are kept in.  0, or -1 when there is none yet. */
static int records_dir(char *out, size_t n)
{
	WpeOwnDir d;
	WpeWriteOutcome o;

	if (wpe_own_dir(WPE_OWN_STATE, "run", WPE_OWN_LOOK, &d, &o) != 0)
		return -1;
	return snprintf(out, n, "%s", d.path) < (int)n ? 0 : -1;
}

/** records_count - How many records there are (0 when the folder is not there). */
static int records_count(void)
{
	char dir[WPE_PATH_SIZE];
	struct dirent *e;
	int count = 0;
	DIR *d;

	if (records_dir(dir, sizeof dir) != 0 || (d = opendir(dir)) == NULL)
		return 0;
	while ((e = readdir(d)) != NULL)
		if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
			count++;
	closedir(d);
	return count;
}

/** record_first - The text of the first record found, or "" when there is none. */
static void record_first(char *text, size_t n)
{
	char dir[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
	struct dirent *e;
	FILE *fp;
	DIR *d;

	text[0] = '\0';
	if (records_dir(dir, sizeof dir) != 0 || (d = opendir(dir)) == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.' || test_path_join(path, sizeof path, dir, e->d_name) != 0)
			continue;
		if ((fp = fopen(path, "r")) != NULL) {
			size_t got = fread(text, 1, n - 1, fp);

			text[got] = '\0';
			fclose(fp);
		}
		break;
	}
	closedir(d);
}

/** record_put - Write @text as the record numbered @number, as a dead or a wrong editor could leave one.
 * @mode: the mode to give the file, or RECORD_MODE_KEEP. */
static void record_put(int number, const char *text, mode_t mode)
{
	char path[WPE_PATH_SIZE], leaf[48];
	WpeOwnDir d;
	WpeWriteOutcome o;

	snprintf(leaf, sizeof leaf, "run-%d-%d", DEAD_PID, number);
	if (wpe_own_dir(WPE_OWN_STATE, "run", WPE_OWN_MAKE, &d, &o) != 0 || test_path_join(path, sizeof path, d.path, leaf) != 0) {
		chk("the records folder is there for a planted record", -1, 0);
		return;
	}
	chk("a record is planted", wpe_journal_write_whole(path, text, strlen(text)), 0);
	if (mode != RECORD_MODE_KEEP)
		chk("and given its mode", chmod(path, mode), 0);
}

/** record_plant - A record of the run kind, version 1.
 * @number: the number in its file name; @owner: the owner line; @folder_line: the third line;
 * @whole: the END line too. */
static void record_plant(int number, const char *owner, const char *folder_line, int whole)
{
	char text[RECORD_TEXT_SIZE];

	snprintf(text, sizeof text, "XWPE-JOURNAL run 1\n%s\n%s\n%s", owner, folder_line, whole ? "END 3\n" : "");
	record_put(number, text, RECORD_MODE_KEEP);
}

/** record_plant_head - A record with a head, an end line and a mode of its own: @head is "run 2" for another version,
 * @end the last line (with its newline), @extra lines after the folder line (with their newlines). */
static void record_plant_head(int number, const char *head, const char *owner, const char *folder_line, const char *extra,
                              const char *end, mode_t mode)
{
	char text[RECORD_TEXT_SIZE];

	snprintf(text, sizeof text, "XWPE-JOURNAL %s\n%s\n%s\n%s%s", head, owner, folder_line, extra, end);
	record_put(number, text, mode);
}

/** owner_of_nobody - An owner line of an editor with this boot's id and a pid no process has. */
static void owner_of_nobody(char *out, size_t n, const char *pid, const char *start)
{
	char boot[WPE_PROCID_BOOT_MAX];

	wpe_procid_boot(boot, sizeof boot);
	snprintf(out, n, "owner %s %s %s", pid, start, boot);
}

/** folder_line_on - The line a record keeps for a folder: @spelled as its path, the device and inode of @real,
 * and @host as the machine that wrote it (NULL for this one). */
static void folder_line_on(char *out, size_t n, const char *spelled, const char *real, const char *host)
{
	char word[WPE_PATH_SIZE * 3], host_word[HOST_SIZE * 3], mine[HOST_SIZE];
	struct stat st;

	if (stat(real, &st) != 0)
		memset(&st, 0, sizeof st);
	if (wpe_journal_word_put(word, sizeof word, spelled, strlen(spelled)) == 0)
		word[0] = '\0';
	if (host == NULL) {
		if (gethostname(mine, sizeof mine) != 0)
			mine[0] = '\0';
		host = mine;
	}
	if (wpe_journal_word_put(host_word, sizeof host_word, host, strlen(host)) == 0)
		host_word[0] = '\0';
	snprintf(out, n, "folder %s %llu %llu %s", word, (unsigned long long)st.st_dev, (unsigned long long)st.st_ino, host_word);
}

/** folder_line_as - The line a record keeps for a folder written on this machine: @spelled as its path, the device and inode of @real. */
static void folder_line_as(char *out, size_t n, const char *spelled, const char *real)
{
	folder_line_on(out, n, spelled, real, NULL);
}

/** folder_line - The line a record keeps for @path as it stands now, written on this machine. */
static void folder_line(char *out, size_t n, const char *path)
{
	folder_line_as(out, n, path, path);
}

/* An editor of a row: a process that makes its run folder, says where it is, and then waits for a
   byte.  It ends without its end (as a kill would) unless it was started to end in order. */
typedef struct {
	pid_t pid;
	int gate;                 /* the write end: a byte lets it go */
	char run[WPE_PATH_SIZE];  /* the run folder it made */
} RowEditor;

/** pipe_cloexec - A pipe whose two ends close when a program is exec'd (pipe2 is not everywhere).  0, or -1. */
static int pipe_cloexec(int fds[2])
{
	if (pipe(fds) != 0)
		return -1;
	if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(fds[1], F_SETFD, FD_CLOEXEC) != 0) {
		close(fds[0]);
		close(fds[1]);
		return -1;
	}
	return 0;
}

static int row_keeper_fd = -1;     /* a descriptor the editor of a row hands to a program that outlives it, or -1 */
static void keeper_start(int fd);

/** editor_child - What the editor of a row does after the fork. */
static void editor_child(int said_fd, int gate_fd, const char *tmpdir, int sweeps, int in_order)
{
	char run[WPE_PATH_SIZE], byte;

	setenv("TMPDIR", tmpdir, 1);
	if (wpe_run_folder_begin() != 0 || wpe_run_dir(run, sizeof run) != 0)
		_exit(2);
	if (row_keeper_fd >= 0)
		keeper_start(row_keeper_fd);
	if (sweeps)
		wpe_run_folders_sweep();
	if (write(said_fd, run, strlen(run) + 1) < 0 || read(gate_fd, &byte, 1) < 0)
		_exit(3);
	if (in_order)
		wpe_run_folder_end();
	_exit(0);
}

/** editor_start - Start the editor of a row below @tmpdir.  0, or -1 (counted) when it could not. */
static int editor_start(RowEditor *e, const char *tmpdir, int sweeps, int in_order)
{
	int said_pipe[2], gate_pipe[2];
	size_t got = 0;

	if (pipe(said_pipe) != 0 || pipe(gate_pipe) != 0 || (e->pid = fork()) < 0) {
		chk("an editor of the row starts", -1, 0);
		return -1;
	}
	if (e->pid == 0) {
		close(said_pipe[0]);
		close(gate_pipe[1]);
		editor_child(said_pipe[1], gate_pipe[0], tmpdir, sweeps, in_order);
	}
	close(said_pipe[1]);
	close(gate_pipe[0]);
	e->gate = gate_pipe[1];
	while (got < sizeof e->run && read(said_pipe[0], e->run + got, 1) == 1 && e->run[got++] != '\0')
		;
	close(said_pipe[0]);
	chk("the editor of the row made its folder", e->run[0] != '\0' && got > 1, 1);
	return e->run[0] != '\0' ? 0 : -1;
}

/** editor_end - Let the editor of a row go and wait for it: it ends, as a killed one does. */
static void editor_end(RowEditor *e)
{
	char byte = HOLD_BYTE;

	if (write(e->gate, &byte, 1) < 0)
		chk("the editor of the row is let go", -1, 0);
	close(e->gate);
	if (test_wait_child(e->pid, CHILD_WAIT_MS) < 0)
		chk("the editor of the row ended", -1, 0);
}

/** folder_exists - Is there a folder (not a link) at @path? */
static int folder_exists(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/** tmp_for_row - A fresh folder of the test for a row's TMPDIR.  0, or -1 (counted). */
static int tmp_for_row(const char *name, char *made, size_t n)
{
	return make_sub(made, n, name, OWNER_ONLY);
}

/* @scenario SC-run-folder-42 */
static void test_a_begin_writes_a_record_and_the_end_takes_it_away(void)
{
	char run[WPE_PATH_SIZE], text[RECORD_TEXT_SIZE];

	chk("no record before", records_count(), 0);
	if (begin_below_root("rec-own", run, sizeof run) != 0)
		return;
	chk("one record after the begin", records_count(), 1);
	record_first(text, sizeof text);
	chk_true("it is a record of the run kind", strncmp(text, "XWPE-JOURNAL run 1\nowner ", 25) == 0);
	chk_true("it names the folder", strstr(text, run) != NULL);
	wpe_run_folders_sweep();
	chk_true("a sweep by the editor itself leaves its folder", folder_exists(run));
	chk("and its record", records_count(), 1);
	wpe_run_folder_end();
	chk("the end takes the record away", records_count(), 0);
	end_below_root("rec-own");
}

/* @scenario SC-run-folder-43 */
static void test_the_next_start_removes_the_folder_of_a_killed_editor(void)
{
	char tmp[TEST_DIR_PATH_SIZE];
	RowEditor e;

	if (tmp_for_row("sw-dead", tmp, sizeof tmp) != 0 || editor_start(&e, tmp, 0, 0) != 0)
		return;
	put_in_folder(e.run, "we_sys", 0);
	put_in_folder(e.run, "overlay-work", 1);
	editor_end(&e);
	chk_true("the killed editor's folder stands", folder_exists(e.run));
	chk("and its record", records_count(), 1);
	wpe_run_folders_sweep();
	chk_true("the next start removes the folder with what was in it", !folder_exists(e.run));
	chk("and the record", records_count(), 0);
	end_below_root("sw-dead");
}

/** editor_signal - End the editor of a row by the signal @sig, as the system or a user does, and wait for it.
 * The editor gets no chance to run its end: only what the system frees (its lock) is left of it. */
static void editor_signal(RowEditor *e, int sig)
{
	if (kill(e->pid, sig) != 0)
		chk("the editor of the row is signalled", -1, 0);
	close(e->gate);
	if (test_wait_child(e->pid, CHILD_WAIT_MS) < 0)
		chk("the editor of the row ended by the signal", -1, 0);
}

/* @scenario SC-run-folder-64 */
static void test_the_next_start_removes_the_folder_of_an_editor_ended_by_a_signal(void)
{
	char tmp[TEST_DIR_PATH_SIZE], tmp_live[TEST_DIR_PATH_SIZE];
	RowEditor killed, termed, alive;

	if (tmp_for_row("sg-dead", tmp, sizeof tmp) != 0 || tmp_for_row("sg-live", tmp_live, sizeof tmp_live) != 0)
		return;
	if (editor_start(&killed, tmp, 0, 0) != 0 || editor_start(&termed, tmp, 0, 0) != 0
	    || editor_start(&alive, tmp_live, 0, 0) != 0)
		return;
	put_in_folder(killed.run, "we_sys", 0);
	put_in_folder(killed.run, "overlay-work", 1);
	put_in_folder(termed.run, "we_sys", 0);
	put_in_folder(alive.run, "we_sys", 0);
	editor_signal(&killed, SIGKILL);
	editor_signal(&termed, SIGTERM);
	chk_true("the folder of the editor ended by SIGKILL stands", folder_exists(killed.run));
	chk_true("the folder of the editor ended by SIGTERM stands", folder_exists(termed.run));
	chk("three records", records_count(), 3);
	wpe_run_folders_sweep();
	chk_true("the next start removes what SIGKILL left, with what was in it", !folder_exists(killed.run));
	chk_true("and what SIGTERM left", !folder_exists(termed.run));
	chk_true("a running editor's folder beside them stays", folder_exists(alive.run));
	chk("only its record is left", records_count(), 1);
	editor_end(&alive);
	wpe_run_folders_sweep();
	chk_true("once it is gone too the next start removes it", !folder_exists(alive.run));
	chk("and the records are gone", records_count(), 0);
	end_below_root("sg-dead");
	end_below_root("sg-live");
}

/* @scenario SC-run-folder-44 */
static void test_a_running_editors_folder_is_left_even_when_its_pid_means_nothing_here(void)
{
	char tmp[TEST_DIR_PATH_SIZE], owner[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4];
	RowEditor e;
	char pid[24];

	if (tmp_for_row("sw-live", tmp, sizeof tmp) != 0 || editor_start(&e, tmp, 0, 0) != 0)
		return;
	wpe_run_folders_sweep();
	chk_true("a running editor's folder is left", folder_exists(e.run));
	chk("with its record", records_count(), 1);
	/* The same editor as seen from another pid namespace: its record names a pid that no process
	   has here.  Only the lock on the folder says it is still there. */
	snprintf(pid, sizeof pid, "%d", DEAD_PID);
	owner_of_nobody(owner, sizeof owner, pid, WRONG_START);
	folder_line(line, sizeof line, e.run);
	record_plant(1, owner, line, 1);
	wpe_run_folders_sweep();
	chk_true("a record with a pid nobody has here does not give a running editor's folder away", folder_exists(e.run));
	chk("the record stays beside the editor's own", records_count(), 2);
	editor_end(&e);
	wpe_run_folders_sweep();
	chk_true("once the editor is gone the next sweep removes it", !folder_exists(e.run));
	chk("and the record", records_count(), 0);
	end_below_root("sw-live");
}

/** The distance of the start the record names from this process's own: past the one tick OpenBSD's reads of one process may differ by. */
#define START_LATER_TICKS 2ULL

/* @scenario SC-run-folder-45 */
static void test_a_pid_taken_by_another_program_does_not_keep_a_dead_editors_folder(void)
{
	char dead[TEST_DIR_PATH_SIZE], owner[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4], pid[24];

	char later_start[WPE_PROCID_START_MAX];
	WpeProcidStart mine;
	int known;

	/* The start this process has, later by more than one tick (OpenBSD reads one process 1 apart, so one
	   later is the same program there): of the shape this system reads (the bare tick count of Linux, a
	   lettered word elsewhere), so the sweep compares it and finds another program's start.
	   A start of "1" is of another shape off Linux, never compared, and the folder is kept by design. */
	wpe_procid_own_start(&mine);
	known = mine.value != 0;
	mine.value += START_LATER_TICKS;
	if (!test_observation(known && wpe_procid_start_put(later_start, sizeof later_start, &mine) == 0,
	                      "a pid taken by another program", "this system gives no start time for a process"))
		return;
	if (make_sub(dead, sizeof dead, "xwpe_Reuse1", OWNER_ONLY) != 0)
		return;
	snprintf(pid, sizeof pid, "%ld", (long)getpid());
	owner_of_nobody(owner, sizeof owner, pid, later_start);
	folder_line(line, sizeof line, dead);
	record_plant(1, owner, line, 1);
	wpe_run_folders_sweep();
	chk_true("the pid is now another program's start: the folder is removed", !folder_exists(dead));
	chk("and the record", records_count(), 0);
}

/* @scenario SC-run-folder-46 */
static void test_a_record_that_is_cut_forged_a_link_or_outside_removes_nothing(void)
{
	char victim[TEST_DIR_PATH_SIZE], inside[TEST_DIR_PATH_SIZE], link[TEST_DIR_PATH_SIZE], spelled[WPE_PATH_SIZE * 2];
	char owner[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4], pid[24];
	char vfile[TEST_DIR_PATH_SIZE], ifile[TEST_DIR_PATH_SIZE], here[WPE_PATH_SIZE];

	snprintf(pid, sizeof pid, "%d", DEAD_PID);
	owner_of_nobody(owner, sizeof owner, pid, WRONG_START);
	if (make_sub(victim, sizeof victim, "victim", OWNER_ONLY) != 0 || make_sub(inside, sizeof inside, "xwpe_Dot002", OWNER_ONLY) != 0)
		return;
	put_in_folder(victim, "precious", 0);
	put_in_folder(inside, "precious", 0);
	if (test_path_join(vfile, sizeof vfile, victim, "precious") != 0 || test_path_join(ifile, sizeof ifile, inside, "precious") != 0 ||
	    test_path_join(link, sizeof link, root, "xwpe_Link01") != 0 || symlink(victim, link) != 0) {
		chk("the rows for a forged record are set up", -1, 0);
		return;
	}
	folder_line(line, sizeof line, inside);
	record_plant(1, owner, line, 0);              /* cut: it names a real run folder, so only its shape can refuse it */
	folder_line(line, sizeof line, victim);
	record_plant(2, owner, "folder x y z", 1);
	record_plant(3, owner, line, 1);
	snprintf(spelled, sizeof spelled, "%s/../xwpe_Dot002", inside);
	folder_line_as(line, sizeof line, spelled, inside);
	record_plant(4, owner, line, 1);
	folder_line_as(line, sizeof line, "xwpe_Dot002", inside);
	record_plant(5, owner, line, 1);
	folder_line(line, sizeof line, link);
	record_plant(6, owner, line, 1);
	chk_true("the sweep starts from the test folder, where the relative name leads to a real folder", getcwd(here, sizeof here) != NULL && chdir(root) == 0);
	wpe_run_folders_sweep();
	chk("and returns to where it was", chdir(here), 0);
	chk_true("the folder a cut record or a relative name pointed at is untouched", access(ifile, F_OK) == 0);
	chk_true("the folder a cut, forged or misnamed record pointed at is untouched", access(vfile, F_OK) == 0);
	chk_true("a folder named with a '..' part is untouched", access(ifile, F_OK) == 0);
	chk_true("a link is not followed", access(vfile, F_OK) == 0);
	chk_true("and the link itself is not removed by the sweep", symlink(victim, link) != 0 && errno == EEXIST);
	chk("every such record is taken away", records_count(), 0);
	unlink(link);
	unlink(vfile);
	unlink(ifile);
	rmdir(victim);
	rmdir(inside);
}

/* @scenario SC-run-folder-47 */
static void test_a_folder_swapped_for_a_link_or_another_folder_is_not_followed(void)
{
	char tmp[TEST_DIR_PATH_SIZE], victim[TEST_DIR_PATH_SIZE], vfile[TEST_DIR_PATH_SIZE], old[WPE_PATH_SIZE + 8], file[WPE_PATH_SIZE];
	RowEditor e;

	if (tmp_for_row("sw-swap", tmp, sizeof tmp) != 0 || make_sub(victim, sizeof victim, "victim2", OWNER_ONLY) != 0)
		return;
	put_in_folder(victim, "precious", 0);
	if (test_path_join(vfile, sizeof vfile, victim, "precious") != 0 || editor_start(&e, tmp, 0, 0) != 0)
		return;
	editor_end(&e);
	chk("the dead editor's folder goes", rmdir(e.run), 0);
	chk("and a link to the victim stands at its name", symlink(victim, e.run), 0);
	wpe_run_folders_sweep();
	chk_true("the victim is untouched", access(vfile, F_OK) == 0);
	chk_true("the link stays", unlink(e.run) == 0);
	chk("the record is taken away", records_count(), 0);
	if (editor_start(&e, tmp, 0, 0) != 0)
		return;
	editor_end(&e);
	snprintf(old, sizeof old, "%s.old", e.run);
	chk("the folder is put aside", rename(e.run, old), 0);
	chk("another folder with the user's mode stands at its name", mkdir(e.run, RUN_MODE), 0);
	put_in_folder(e.run, "precious", 0);
	wpe_run_folders_sweep();
	snprintf(file, sizeof file, "%s/precious", e.run);
	chk_true("another folder at the name is untouched", access(file, F_OK) == 0);
	chk("and the record is taken away", records_count(), 0);
	(void)test_dir_remove_tree(old);
	(void)test_dir_remove_tree(e.run);
	unlink(vfile);
	rmdir(victim);
	end_below_root("sw-swap");
}

/* @scenario SC-run-folder-48 */
static void test_a_folder_with_thousands_of_files_is_removed(void)
{
	char tmp[TEST_DIR_PATH_SIZE], leaf[32];
	RowEditor e;
	int i;

	if (tmp_for_row("sw-many", tmp, sizeof tmp) != 0 || editor_start(&e, tmp, 0, 0) != 0)
		return;
	for (i = 0; i < MANY_FILES; i++) {
		snprintf(leaf, sizeof leaf, "f%d", i);
		put_in_folder(e.run, leaf, 0);
	}
	put_in_folder(e.run, "locked", 1);
	editor_end(&e);
	wpe_run_folders_sweep();
	chk_true("a folder of thousands of files and a locked folder is removed", !folder_exists(e.run));
	chk("with its record", records_count(), 0);
	end_below_root("sw-many");
}

/* @scenario SC-run-folder-49 */
static void test_a_tmpdir_changed_between_the_runs_does_not_hide_the_folder(void)
{
	char first[TEST_DIR_PATH_SIZE], second[TEST_DIR_PATH_SIZE];
	RowEditor e;

	if (tmp_for_row("sw-tmp-a", first, sizeof first) != 0 || tmp_for_row("sw-tmp-b", second, sizeof second) != 0 ||
	    editor_start(&e, first, 0, 0) != 0)
		return;
	editor_end(&e);
	setenv("TMPDIR", second, 1);
	wpe_run_folders_sweep();
	chk_true("the folder the record names is removed, wherever TMPDIR points now", !folder_exists(e.run));
	end_below_root("sw-tmp-a");
	end_below_root("sw-tmp-b");
}

/* @scenario SC-run-folder-50 */
static void test_editors_that_start_together_do_not_hurt_each_other(void)
{
	char tmp[TEST_DIR_PATH_SIZE];
	RowEditor e[TOGETHER_EDITORS];
	int round, i, alive;

	if (tmp_for_row("sw-together", tmp, sizeof tmp) != 0)
		return;
	for (round = 0; round < TOGETHER_ROUNDS; round++) {
		alive = 0;
		for (i = 0; i < TOGETHER_EDITORS; i++)
			if (editor_start(&e[i], tmp, 1, 0) == 0)
				alive++;
		for (i = 0; i < alive; i++)
			chk_true("a folder of an editor that started with others is still there", folder_exists(e[i].run));
		chk("and so is every record", records_count(), alive);
		for (i = 0; i < alive; i++)
			editor_end(&e[i]);
		wpe_run_folders_sweep();
		chk("the next start removes them all", records_count(), 0);
	}
	end_below_root("sw-together");
}

/* @scenario SC-run-folder-51 */
static void test_a_state_folder_that_cannot_be_written_costs_the_record_not_the_start(void)
{
	char ro[TEST_DIR_PATH_SIZE], run[WPE_PATH_SIZE];

	if (geteuid() == 0 || make_sub(ro, sizeof ro, "state-ro", 0500) != 0)
		return;
	setenv("XDG_STATE_HOME", ro, 1);
	said[0] = '\0';
	if (begin_below_root("rec-ro", run, sizeof run) == 0) {
		chk_true("the editor starts and says why no record was kept", strstr(said, "no record kept") != NULL);
		wpe_run_folders_sweep();
		wpe_run_folder_end();
		chk_true("and its end still removes the folder", !folder_exists(run));
		end_below_root("rec-ro");
	}
	setenv("XDG_STATE_HOME", state_root, 1);
	chmod(ro, OWNER_ONLY);
	rmdir(ro);
}

/** records_each - Give every record of the run kind its mode (@mode), or remove it (@mode is RECORD_MODE_KEEP). */
static void records_each(mode_t mode)
{
	char dir[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
	struct dirent *e;
	DIR *d;

	if (records_dir(dir, sizeof dir) != 0 || (d = opendir(dir)) == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.' || test_path_join(path, sizeof path, dir, e->d_name) != 0)
			continue;
		if (mode == RECORD_MODE_KEEP)
			unlink(path);
		else
			chmod(path, mode);
	}
	closedir(d);
}

/** dead_owner - An owner line of an editor of this boot that is gone. */
static void dead_owner(char *out, size_t n)
{
	char pid[24];

	snprintf(pid, sizeof pid, "%d", DEAD_PID);
	owner_of_nobody(out, n, pid, WRONG_START);
}

/** folder_made_below_takes_setgid - Does a folder made in the setgid folder @tmp take the setgid bit itself?
 * The row that follows is about the editor's folder in such a place: where the system gives the new folder no
 * such bit, there is no mode 2700 to find, and the row says so by name instead of failing. */
static int folder_made_below_takes_setgid(const char *tmp)
{
	char probe[TEST_DIR_PATH_SIZE];
	struct stat st;
	int took;

	if (test_path_join(probe, sizeof probe, tmp, "probe_setgid") != 0 || mkdir(probe, OWNER_ONLY) != 0)
		return 0;
	took = stat(probe, &st) == 0 && (st.st_mode & S_ISGID) != 0;
	rmdir(probe);
	return took;
}

/* @scenario SC-run-folder-52 */
static void test_a_tmpdir_with_the_setgid_bit_does_not_hide_the_folder(void)
{
	char tmp[TEST_DIR_PATH_SIZE];
	struct stat st;
	RowEditor e;

	if (tmp_for_row("sw-setgid", tmp, sizeof tmp) != 0)
		return;
	if (chmod(tmp, SETGID_FOLDER) != 0)
		return;
	if (!test_observation(folder_made_below_takes_setgid(tmp), "a TMPDIR with the setgid bit",
	                      "this system gives a folder made in a setgid folder no setgid bit (only Linux does)")) {
		chmod(tmp, OWNER_ONLY);
		end_below_root("sw-setgid");
		return;
	}
	if (editor_start(&e, tmp, 0, 0) != 0) {
		chk("the row's folder takes the setgid bit and an editor starts in it", -1, 0);
		return;
	}
	chk_true("the folder was made with the setgid bit", stat(e.run, &st) == 0 && (st.st_mode & S_ISGID) != 0);
	editor_end(&e);
	wpe_run_folders_sweep();
	chk_true("the next start removes a folder of mode 2700", !folder_exists(e.run));
	chk("and the record", records_count(), 0);
	end_below_root("sw-setgid");
}

/* @scenario SC-run-folder-53 */
static void test_a_record_of_another_version_is_left_as_it_is(void)
{
	char more[TEST_DIR_PATH_SIZE], same[TEST_DIR_PATH_SIZE], owner[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4];

	if (make_sub(more, sizeof more, "xwpe_Vers01", OWNER_ONLY) != 0 || make_sub(same, sizeof same, "xwpe_Vers02", OWNER_ONLY) != 0)
		return;
	dead_owner(owner, sizeof owner);
	folder_line(line, sizeof line, more);
	record_plant_head(1, "run 2", owner, line, "a line of a later version\n", "END 3\n", RECORD_MODE_KEEP);
	folder_line(line, sizeof line, same);
	record_plant_head(2, "run 2", owner, line, "", "END 3\n", RECORD_MODE_KEEP);
	wpe_run_folders_sweep();
	chk_true("the folder of a record of version 2 with one more line stands", folder_exists(more));
	chk_true("the folder of a record of version 2 that has the lines of version 1 stands", folder_exists(same));
	chk("and both records", records_count(), 2);
	records_each(RECORD_MODE_KEEP);
	rmdir(more);
	rmdir(same);
}

/* @scenario SC-run-folder-54 */
static void test_a_record_of_another_machine_or_of_one_that_cannot_be_named_is_left_as_it_is(void)
{
	char names[4][TEST_DIR_PATH_SIZE], owner[WPE_PATH_SIZE], other_boot[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4];
	int i, ok = 0;

	for (i = 0; i < 4; i++) {
		char leaf[32];

		snprintf(leaf, sizeof leaf, "xwpe_Host0%d", i + 1);
		ok += make_sub(names[i], sizeof names[i], leaf, OWNER_ONLY) == 0;
	}
	if (ok != 4)
		return;
	dead_owner(owner, sizeof owner);
	snprintf(other_boot, sizeof other_boot, "owner %d %s a-boot-of-another-machine", DEAD_PID, WRONG_START);
	folder_line_on(line, sizeof line, names[0], names[0], OTHER_HOST);
	record_plant(1, owner, line, 1);
	folder_line_on(line, sizeof line, names[1], names[1], OTHER_HOST);
	record_plant(2, other_boot, line, 1);
	folder_line_on(line, sizeof line, names[2], names[2], "");
	record_plant(3, owner, line, 1);
	folder_line(line, sizeof line, names[3]);
	record_plant(4, owner, line, 1);
	wpe_run_folders_sweep();
	chk_true("the folder of a record of another machine stands", folder_exists(names[0]));
	chk_true("also when the boot is another as well", folder_exists(names[1]));
	chk_true("a record that could not name its machine leaves its folder", folder_exists(names[2]));
	chk_true("a record of this machine and a dead editor takes its folder away", !folder_exists(names[3]));
	chk("the three records of the others stand and this machine's goes", records_count(), 3);
	records_each(RECORD_MODE_KEEP);
	for (i = 0; i < 3; i++)
		rmdir(names[i]);
}

/* @scenario SC-run-folder-55 */
static void test_a_folder_too_large_for_one_start_stays_with_its_record_for_the_next(void)
{
	char tmp[TEST_DIR_PATH_SIZE], leaf[32];
	RowEditor e;
	int i;

	if (tmp_for_row("sw-bound", tmp, sizeof tmp) != 0 || editor_start(&e, tmp, 0, 0) != 0)
		return;
	for (i = 0; i < WPE_RUN_SWEEP_DROP_MAX + MORE_THAN_ONE_START; i++) {
		snprintf(leaf, sizeof leaf, "f%d", i);
		put_in_folder(e.run, leaf, 0);
	}
	editor_end(&e);
	wpe_run_folders_sweep();
	chk_true("a start removes no more than its bound: the folder stands", folder_exists(e.run));
	chk("and its record", records_count(), 1);
	wpe_run_folders_sweep();
	chk_true("the next start goes on and finishes", !folder_exists(e.run));
	chk("and takes the record", records_count(), 0);
	end_below_root("sw-bound");
}

/* @scenario SC-run-folder-61 */
static void test_the_bound_of_a_start_is_shared_by_the_folders_it_finds(void)
{
	char tmp[TEST_DIR_PATH_SIZE], leaf[32];
	RowEditor e[SHARED_FOLDERS];
	int i, f, started = 0, standing = 0;

	if (tmp_for_row("sw-share", tmp, sizeof tmp) != 0)
		return;
	for (f = 0; f < SHARED_FOLDERS && editor_start(&e[f], tmp, 0, 0) == 0; f++) {
		started++;
		for (i = 0; i < SHARED_FILES; i++) {
			snprintf(leaf, sizeof leaf, "f%d", i);
			put_in_folder(e[f].run, leaf, 0);
		}
	}
	for (f = 0; f < started; f++)
		editor_end(&e[f]);
	wpe_run_folders_sweep();
	for (f = 0; f < started; f++)
		standing += folder_exists(e[f].run);
	chk("of three folders that together pass the bound two go and one stands", standing, 1);
	chk("and the one that stands keeps its record", records_count(), 1);
	wpe_run_folders_sweep();
	chk("the next start finishes it", records_count(), 0);
	end_below_root("sw-share");
}

/* @scenario SC-run-folder-62 */
static void test_two_machines_that_cannot_be_named_are_not_one_machine(void)
{
	char dead[TEST_DIR_PATH_SIZE], owner[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4];

	if (make_sub(dead, sizeof dead, "xwpe_Nonam1", OWNER_ONLY) != 0)
		return;
	dead_owner(owner, sizeof owner);
	folder_line_on(line, sizeof line, dead, dead, "");
	record_plant(1, owner, line, 1);
	hostname_refused = 1;
	wpe_run_folders_sweep();
	hostname_refused = 0;
	chk_true("a record with no machine name, swept by a machine with none, leaves the folder", folder_exists(dead));
	chk("and itself", records_count(), 1);
	records_each(RECORD_MODE_KEEP);
	rmdir(dead);
}

/* @scenario SC-run-folder-63 */
static void test_a_record_with_no_sign_of_the_editor_goes_and_one_cut_after_its_magic_stays(void)
{
	char dir[WPE_PATH_SIZE], path[WPE_PATH_SIZE], zeros[ZEROS_SIZE];
	int fd;

	memset(zeros, 0, sizeof zeros);
	record_plant_head(1, "run 1", "owner", "", "", "", RECORD_MODE_KEEP);   /* cut after the magic word and the head */
	if (records_dir(dir, sizeof dir) != 0)
		return;
	if (test_path_join(path, sizeof path, dir, "run-2147483646-2") != 0 || (fd = open(path, O_WRONLY | O_CREAT | O_EXCL, OWNER_FILE)) < 0) {
		chk("the record of zeros is made", -1, 0);
		return;
	}
	chk("and written", write(fd, zeros, sizeof zeros) == (ssize_t)sizeof zeros, 1);
	close(fd);
	wpe_run_folders_sweep();
	chk("the record of zeros goes and the cut one that has the magic word stays", records_count(), 1);
	records_each(RECORD_MODE_KEEP);
}

/** keeper_start - In the editor of a row: start a program that reads @fd and outlives the editor. */
static void keeper_start(int fd)
{
	int execd[2], null;
	char byte;
	pid_t pid;

	if (pipe_cloexec(execd) != 0)
		_exit(2);
	pid = fork();
	if (pid != 0) {
		close(execd[1]);
		while (read(execd[0], &byte, 1) < 0 && errno == EINTR)
			;                  /* the end of the file comes when the child has exec'd (or died): it no longer holds the lock */
		close(execd[0]);
		return;
	}
	null = open("/dev/null", O_WRONLY);
	if (null < 0 || dup2(fd, STDIN_FILENO) < 0 || dup2(null, STDOUT_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0)
		_exit(2);
	execl("/bin/cat", "cat", (char *)NULL);
	_exit(127);
}

/* @scenario SC-run-folder-56 */
static void test_a_program_the_editor_started_does_not_keep_its_folder(void)
{
	char tmp[TEST_DIR_PATH_SIZE];
	int hold[2];
	RowEditor e;

	if (tmp_for_row("sw-exec", tmp, sizeof tmp) != 0 || pipe_cloexec(hold) != 0)   /* only the program's standard input stays open in it */
		return;
	row_keeper_fd = hold[0];
	if (editor_start(&e, tmp, 0, 0) != 0) {
		row_keeper_fd = -1;
		close(hold[0]);
		close(hold[1]);
		return;
	}
	row_keeper_fd = -1;
	close(hold[0]);
	editor_end(&e);
	wpe_run_folders_sweep();
	chk_true("the folder goes while a program the editor started still runs", !folder_exists(e.run));
	chk("and its record", records_count(), 0);
	close(hold[1]);
	wpe_run_folders_sweep();
	end_below_root("sw-exec");
}

/* @scenario SC-run-folder-57 */
static void test_a_record_with_a_wrong_end_or_cut_short_names_a_folder_that_stays(void)
{
	char real[TEST_DIR_PATH_SIZE], owner[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4];

	if (make_sub(real, sizeof real, "xwpe_End001", OWNER_ONLY) != 0)
		return;
	dead_owner(owner, sizeof owner);
	folder_line(line, sizeof line, real);
	record_plant_head(1, "run 1", owner, line, "", "END 2\n", RECORD_MODE_KEEP);
	record_plant_head(2, "run 1", owner, line, "", "", RECORD_MODE_KEEP);
	record_plant_head(3, "run 1", owner, line, "", "END 3 and more\n", RECORD_MODE_KEEP);
	wpe_run_folders_sweep();
	chk_true("a record with another last line leaves the real folder it names", folder_exists(real));
	chk("and each of them is taken away", records_count(), 0);
	rmdir(real);
}

/* @scenario SC-run-folder-58 */
static void test_a_folder_that_cannot_be_opened_keeps_its_record(void)
{
	char tmp[TEST_DIR_PATH_SIZE];
	RowEditor e;

	if (geteuid() == 0 || tmp_for_row("sw-noopen", tmp, sizeof tmp) != 0 || editor_start(&e, tmp, 0, 0) != 0)
		return;
	editor_end(&e);
	chk("the folder around it takes no permission", chmod(tmp, 0), 0);
	wpe_run_folders_sweep();
	chk("the folder around it is given back", chmod(tmp, OWNER_ONLY), 0);
	chk_true("a folder that could not be opened stands", folder_exists(e.run));
	chk("with its record", records_count(), 1);
	wpe_run_folders_sweep();
	chk_true("and the next start, able to open it, removes it", !folder_exists(e.run));
	chk("and the record", records_count(), 0);
	end_below_root("sw-noopen");
}

/* @scenario SC-run-folder-59 */
static void test_a_record_that_cannot_be_read_is_kept_and_one_that_is_malformed_goes(void)
{
	char dead[TEST_DIR_PATH_SIZE], owner[WPE_PATH_SIZE], line[WPE_PATH_SIZE * 4];

	if (geteuid() == 0 || make_sub(dead, sizeof dead, "xwpe_Mode01", OWNER_ONLY) != 0)
		return;
	dead_owner(owner, sizeof owner);
	folder_line(line, sizeof line, dead);
	record_plant_head(1, "run 1", owner, line, "", "END 3\n", 0);
	wpe_run_folders_sweep();
	chk_true("a record with no permission leaves its folder", folder_exists(dead));
	chk("and stays", records_count(), 1);
	records_each(OWNER_ONLY);
	wpe_run_folders_sweep();
	chk_true("read again, it takes the folder away", !folder_exists(dead));
	chk("and goes", records_count(), 0);
}

/* @scenario SC-run-folder-60 */
static void test_a_start_does_not_flush_and_a_folder_that_cannot_be_locked_gets_no_record(void)
{
	char run[WPE_PATH_SIZE];

	fsync_calls = 0;
	if (begin_below_root("rec-flush", run, sizeof run) != 0)
		return;
	chk("the record of a start is written", records_count(), 1);
	chk("and nothing is flushed to the disk", fsync_calls, 0);
	wpe_run_folder_end();
	end_below_root("rec-flush");
	flock_refused = 1;
	said[0] = '\0';
	if (begin_below_root("rec-nolock", run, sizeof run) == 0) {
		chk("a folder that could not be locked has no record", records_count(), 0);
		chk_true("and the trace says it is not locked", strstr(said, "not locked") != NULL);
		wpe_run_folder_end();
		end_below_root("rec-nolock");
	}
	flock_refused = 0;
}

/**
 * run_rows_that_need_a_safe_chain - The rows whose answer depends on "/" being a folder the editor trusts.
 *
 * Where "/" belongs to neither the user nor root (a sandbox that maps only
 * the user) every TMPDIR is refused for that reason, so these rows could not
 * tell the rule they test from it: they skip, by name, and the run stays green.
 */
static void run_rows_that_need_a_safe_chain(void)
{
	if (!chain_can_be_safe("the rows that take or refuse a TMPDIR by the folder's own mode, group and place"))
		return;
	test_a_safe_tmpdir_is_taken();
	test_a_tmpdir_others_can_write_without_the_sticky_bit_is_refused();
	test_a_tmpdir_a_group_of_others_can_write_is_refused();
	test_a_tmpdir_only_the_users_private_group_can_write_is_taken();
	test_a_group_with_another_member_is_not_private();
	test_a_group_that_is_another_accounts_primary_group_is_not_private();
	test_a_group_that_is_not_the_effective_group_is_not_private();
	test_a_safe_tmpdir_below_a_folder_others_can_rename_in_is_refused();
	test_a_link_is_judged_where_it_leads_and_the_base_is_the_target();
	test_the_folder_is_made_below_tmpdir_and_named();
	test_a_deep_folder_is_never_built_past_the_systems_own_limit();
	test_a_safe_tmpdir_too_deep_for_the_folder_falls_back_and_says_so();
}

int main(int argc, char **argv)
{
#ifdef HAVE_USER_MOUNT_NAMESPACES
	if (argc == 3 && strcmp(argv[1], JUDGE_WORD) == 0)
		judge_and_exit(argv[2]);
#else
	(void)argc;
	(void)argv;
#endif
	test_watchdog_case("test_rundir (the editor's temporary folder): a row never finished", WATCHDOG_S);
	if (test_dir_make(root, sizeof root, ROOT_PREFIX) != 0)
		return 2;
	if (test_dir_make(state_root, sizeof state_root, STATE_PREFIX) != 0)
		return 2;
	setenv("XDG_STATE_HOME", state_root, 1);
	setenv("HOME", state_root, 1);
	test_the_base_without_a_usable_tmpdir_is_tmp();
	test_a_tmpdir_that_is_too_long_is_refused();
	test_a_run_that_made_no_folder_has_no_path();
	test_the_handler_form_before_the_begin_does_nothing();
	run_rows_that_need_a_safe_chain();
	test_the_end_removes_the_folder_with_what_a_command_left_in_it();
	test_a_forked_child_never_removes_its_parents_folder();
	test_the_handler_form_removes_an_empty_folder_and_leaves_a_full_one();
	test_a_tmpdir_that_is_a_file_is_refused();
	test_a_tmpdir_owned_by_nobody_in_a_user_namespace_is_refused();
	test_a_folder_of_an_unknown_owner_that_is_not_a_system_place_is_refused_in_a_user_namespace();
	test_a_namespace_with_a_range_of_accounts_takes_tmp_and_refuses_a_strangers_folder();
	test_a_map_names_everybody_by_the_sum_of_its_lines();
	test_a_tmpdir_that_cannot_hold_it_falls_back_and_says_so();
	test_a_begin_writes_a_record_and_the_end_takes_it_away();
	test_the_next_start_removes_the_folder_of_a_killed_editor();
	test_the_next_start_removes_the_folder_of_an_editor_ended_by_a_signal();
	test_a_running_editors_folder_is_left_even_when_its_pid_means_nothing_here();
	test_a_pid_taken_by_another_program_does_not_keep_a_dead_editors_folder();
	test_a_record_that_is_cut_forged_a_link_or_outside_removes_nothing();
	test_a_folder_swapped_for_a_link_or_another_folder_is_not_followed();
	test_a_folder_with_thousands_of_files_is_removed();
	test_a_tmpdir_changed_between_the_runs_does_not_hide_the_folder();
	test_editors_that_start_together_do_not_hurt_each_other();
	test_a_state_folder_that_cannot_be_written_costs_the_record_not_the_start();
	test_a_tmpdir_with_the_setgid_bit_does_not_hide_the_folder();
	test_a_record_of_another_version_is_left_as_it_is();
	test_a_record_of_another_machine_or_of_one_that_cannot_be_named_is_left_as_it_is();
	test_a_folder_too_large_for_one_start_stays_with_its_record_for_the_next();
	test_the_bound_of_a_start_is_shared_by_the_folders_it_finds();
	test_a_program_the_editor_started_does_not_keep_its_folder();
	test_two_machines_that_cannot_be_named_are_not_one_machine();
	test_a_record_with_no_sign_of_the_editor_goes_and_one_cut_after_its_magic_stays();
	test_a_record_with_a_wrong_end_or_cut_short_names_a_folder_that_stays();
	test_a_folder_that_cannot_be_opened_keeps_its_record();
	test_a_record_that_cannot_be_read_is_kept_and_one_that_is_malformed_goes();
	test_a_start_does_not_flush_and_a_folder_that_cannot_be_locked_gets_no_record();
	(void)test_dir_remove_tree(state_root);
	if (rmdir(root) != 0) {
		printf("FAIL: the test folder %s is not empty at the end: %s\n", root, strerror(errno));
		fails++;
		/* The run's own folder goes whole even when a row left something, so a red
		   run does not leave a folder in TMPDIR for good. */
		(void)test_dir_remove_tree(root);
	}
	fails += test_dir_failures;
	if (fails)
		printf("%d failure(s)\n", fails);
	else
		printf("all rows passed\n");
	return fails ? 1 : 0;
}
