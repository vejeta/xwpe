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
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "linebuf.h"
#include "test_pathlimit.h"
#include "testdir.h"
#include "../we_path.h"
#include "../we_places.h"
#include "../we_rundir.h"
#include "../we_write.h"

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
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; (void)buf; (void)size; }
char *e_mkfilename(char *dr, char *fn) { (void)dr; (void)fn; return NULL; }
char *e_bakfilename(char *s) { (void)s; return NULL; }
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
	if (pid < 0 || waitpid(pid, &status, 0) != pid) {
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
static void namespace_child(void)
{
	char out[WPE_PATH_SIZE];
	const char *why = NULL;

	if (enter_user_namespace() != 0)
		_exit(NAMESPACE_UNAVAILABLE);
	setenv("TMPDIR", NAMESPACE_SHARED_DIR, 1);
	if (wpe_tmp_base_why(out, sizeof out, &why) != WPE_TMP_BASE_REFUSED)
		_exit(NAMESPACE_TAKEN_BAD);
	_exit(why != NULL && strcmp(why, WPE_TMP_WHY_OWNER) == 0 ? NAMESPACE_REFUSED_OK : NAMESPACE_WRONG_WHY);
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
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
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
	chk("inside a user namespace a shared folder of the real root is refused, for its owner", verdict, NAMESPACE_REFUSED_OK);
#else
	test_observation(0, "a TMPDIR owned by nobody", "this platform has no user namespaces");
#endif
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
	test_a_safe_tmpdir_too_deep_for_the_folder_falls_back_and_says_so();
}

int main(void)
{
	if (test_dir_make(root, sizeof root, ROOT_PREFIX) != 0)
		return 2;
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
	test_a_tmpdir_that_cannot_hold_it_falls_back_and_says_so();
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
