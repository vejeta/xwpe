/* test_ai_ckfolder.c -- unit test for how long a checkpoint's folder lives (we_ai_ckfolder.c).
 *
 * Covers: the record this editor writes (its own pid, so a sweep leaves the folder alone), the sweep
 * of a start (a folder of an editor that is gone is removed when nothing waits for the user, kept when
 * unreviewed changes wait, and removed once those were kept their days), a folder with no record or a
 * record of another version left as it is, a link never followed, and the removal of a folder whose
 * subfolders a command made read-only.
 *
 * The state folder is the test's own, below /var/tmp, removed by exact path; the user's is never read.
 */
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "../edit.h"
#include "../we_ai_ckfolder.h"
#include "../we_journal.h"
#include "../we_testseam.h"
#include "test_watchdog.h"

/* The editor's side of the write owner (we_write.c), as stubs: a record never reaches a window or a mouse. */
void (*WpeMouseChangeShape)(WpeMouseShape s) = NULL;
void (*WpeMouseRestoreShape)(void) = NULL;
int e_emergency_save_running(void) { return 0; }
void e_switch_window(int num, FENSTER *f) { (void)num; (void)f; }
void e_status_say_until_key(FENSTER *f, const char *t) { (void)f; (void)t; }
int e_message(int sw, char *s, FENSTER *f) { (void)sw; (void)s; (void)f; return 'Y'; }
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; snprintf(buf, size, "nul"); }
char *e_mkfilename(char *dr, char *fn) { char *s = malloc(strlen(dr) + strlen(fn) + 2); sprintf(s, "%s/%s", dr, fn); return s; }
char *e_bakfilename(char *s) { return strdup(s); }
int e_eol_write(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final;
	return 0;
}

#define NO_SUCH_PID  2147483646ULL
#define WATCHDOG_S   30
#define DAY_S        86400L

static int fails;
static char base[PATH_MAX], checkpoints[PATH_MAX];

static void chk_true(const char *what, int cond)
{
	if (!cond) {
		printf("FAIL: %s\n", what);
		fails++;
	}
}

/** open_one - Give a folder back its owner's bits, so the removal below can empty it. */
static int open_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)ftw;
	if (flag == FTW_D || flag == FTW_DNR) chmod(path, 0700);
	(void)st;
	return 0;
}

static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st; (void)flag; (void)ftw;
	return remove(path);
}

/** path_of - The full path of @name below the test's checkpoints folder. */
static void path_of(char *out, size_t n, const char *name)
{
	snprintf(out, n, "%s/%s", checkpoints, name);
}

static int exists(const char *name)
{
	char path[PATH_MAX];
	struct stat st;

	path_of(path, sizeof path, name);
	return lstat(path, &st) == 0;
}

/** folder - Make a checkpoint's folder @name with one copy in it and a read-only subfolder. */
static void folder(const char *name)
{
	char path[PATH_MAX], file[PATH_MAX], sub[PATH_MAX];
	FILE *fp;

	path_of(path, sizeof path, name);
	mkdir(path, 0700);
	snprintf(file, sizeof file, "%s/0", path);
	fp = fopen(file, "w");
	if (fp) {
		fputs("copy\n", fp);
		fclose(fp);
	}
	snprintf(sub, sizeof sub, "%s/ro", path);
	mkdir(sub, 0700);
	snprintf(file, sizeof file, "%s/ro/1", path);
	fp = fopen(file, "w");
	if (fp) {
		fputs("copy\n", fp);
		fclose(fp);
	}
	chmod(sub, 0555);
}

/** dead_record - Write the record of an editor that is gone into folder @name, with @state ("settled", "unreviewed"
    or any other word) and @version. */
static void dead_record(const char *name, const char *state, const char *version)
{
	char path[PATH_MAX], boot[WPE_JOURNAL_BOOT_MAX], word[WPE_JOURNAL_BOOT_MAX * 3], text[512];
	FILE *fp;

	wpe_procid_boot(boot, sizeof boot);
	if (wpe_journal_word_put(word, sizeof word, boot, strlen(boot)) == 0) word[0] = '\0';
	snprintf(path, sizeof path, "%s/%s/%s", checkpoints, name, WPE_CKF_RECORD);
	snprintf(text, sizeof text, "XWPE-JOURNAL ckdir %s\nowner %llu 1 %s\nstate %s\n", version, NO_SUCH_PID, word, state);
	fp = fopen(path, "w");
	if (!fp) {
		printf("FAIL: open %s: %s\n", path, strerror(errno));
		fails++;
		return;
	}
	fputs(text, fp);
	fclose(fp);
	chmod(path, 0600);
}

/** age_record - Make the record of folder @name older by @days days. */
static void age_record(const char *name, long days)
{
	char path[PATH_MAX];
	struct timespec ts[2];

	snprintf(path, sizeof path, "%s/%s/%s", checkpoints, name, WPE_CKF_RECORD);
	ts[0].tv_sec = ts[1].tv_sec = time(NULL) - days * DAY_S;
	ts[0].tv_nsec = ts[1].tv_nsec = 0;
	utimensat(AT_FDCWD, path, ts, 0);
}

static void test_a_folder_of_a_running_editor_is_never_touched(void)
{
	char leaf[PATH_MAX];

	folder("run-a");
	folder("run-b");
	snprintf(leaf, sizeof leaf, "%s/run-a", WPE_CKF_SUB);
	chk_true("mark unreviewed", wpe_ckf_mark(leaf, WPE_CKF_UNREVIEWED) == 0);
	snprintf(leaf, sizeof leaf, "%s/run-b", WPE_CKF_SUB);
	chk_true("mark settled", wpe_ckf_mark(leaf, WPE_CKF_SETTLED) == 0);
	wpe_ckf_sweep(time(NULL));
	chk_true("a running editor's unreviewed folder stays", exists("run-a"));
	chk_true("a running editor's settled folder stays", exists("run-b"));
	chk_true("a running editor's folder is not named", wpe_ckf_left_take(leaf, sizeof leaf, &(int){0}) == 0);
}

static void test_a_folder_of_an_editor_that_is_gone_goes_unless_changes_wait(void)
{
	char said[PATH_MAX];
	int more = -1;

	folder("gone-settled");
	dead_record("gone-settled", "settled", "1");
	folder("gone-unreviewed");
	dead_record("gone-unreviewed", "unreviewed", "1");
	folder("gone-old");
	dead_record("gone-old", "unreviewed", "1");
	age_record("gone-old", WPE_CKF_KEEP_DAYS + 1);
	folder("gone-recent");
	dead_record("gone-recent", "unreviewed", "1");
	age_record("gone-recent", WPE_CKF_KEEP_DAYS - 1);
	wpe_ckf_sweep(time(NULL));
	chk_true("a settled folder is removed, a read-only subfolder too", !exists("gone-settled"));
	chk_true("an unreviewed folder stays", exists("gone-unreviewed"));
	chk_true("an unreviewed folder past its days is removed", !exists("gone-old"));
	chk_true("an unreviewed folder inside its days stays", exists("gone-recent"));
	chk_true("the first kept folder is named", wpe_ckf_left_take(said, sizeof said, &more) == 1 && strstr(said, "gone-") != NULL);
	chk_true("the second kept folder is named", wpe_ckf_left_take(said, sizeof said, &more) == 1 && more == 0);
	chk_true("nothing more is named", wpe_ckf_left_take(said, sizeof said, &more) == 0);
}

static void test_what_cannot_be_judged_stays(void)
{
	char link[PATH_MAX], target[PATH_MAX];

	folder("no-record");
	folder("other-version");
	dead_record("other-version", "settled", "2");
	folder("odd-state");
	dead_record("odd-state", "who-knows", "1");
	path_of(target, sizeof target, "link-target");
	folder("link-target");
	dead_record("link-target", "settled", "1");
	path_of(link, sizeof link, "a-link");
	if (symlink(target, link) != 0) {
		printf("FAIL: symlink: %s\n", strerror(errno));
		fails++;
	}
	wpe_ckf_sweep(time(NULL));
	chk_true("a folder with no record stays", exists("no-record"));
	chk_true("a record of another version stays", exists("other-version"));
	chk_true("a record that says something else stays", exists("odd-state"));
	chk_true("a link is not followed", !exists("link-target") || exists("a-link"));
	chk_true("the link itself is left", exists("a-link"));
}

static void test_a_drop_never_follows_a_link(void)
{
	char leaf[PATH_MAX], keep[PATH_MAX];

	folder("keep-me");
	path_of(keep, sizeof keep, "keep-me");
	snprintf(leaf, sizeof leaf, "%s/via-link", WPE_CKF_SUB);
	{
		char link[PATH_MAX];

		path_of(link, sizeof link, "via-link");
		if (symlink(keep, link) != 0) {
			printf("FAIL: symlink: %s\n", strerror(errno));
			fails++;
		}
	}
	chk_true("a drop of a link is refused", wpe_ckf_drop(leaf) != 0);
	chk_true("what the link leads to is untouched", exists("keep-me"));
	snprintf(leaf, sizeof leaf, "%s/keep-me", WPE_CKF_SUB);
	chk_true("a drop of a folder removes it", wpe_ckf_drop(leaf) == 0 && !exists("keep-me"));
	chk_true("a drop of what is not there is no failure", wpe_ckf_drop(leaf) == 0);
}

int main(void)
{
	char tmpl[] = "/var/tmp/xwpe-ckf-XXXXXX";
	char state[PATH_MAX];

	test_watchdog_case("test_ai_ckfolder (the life of a checkpoint's folder): a step never finished", WATCHDOG_S);
	if (!mkdtemp(tmpl)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return 1;
	}
	snprintf(base, sizeof base, "%s", tmpl);
	setenv("XDG_STATE_HOME", base, 1);
	snprintf(state, sizeof state, "%s/xwpe", base);
	snprintf(checkpoints, sizeof checkpoints, "%s/%s", state, WPE_CKF_SUB);
	mkdir(state, 0700);
	mkdir(checkpoints, 0700);
	test_a_folder_of_a_running_editor_is_never_touched();
	test_a_folder_of_an_editor_that_is_gone_goes_unless_changes_wait();
	test_what_cannot_be_judged_stays();
	test_a_drop_never_follows_a_link();
	nftw(base, open_one, 16, FTW_PHYS);
	nftw(base, rm_one, 16, FTW_DEPTH | FTW_PHYS);
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("test_ai_ckfolder: ok\n");
	return 0;
}
