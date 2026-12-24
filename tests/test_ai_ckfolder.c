/* test_ai_ckfolder.c -- unit test for how long a checkpoint's folder lives (we_ai_ckfolder.c).
 *
 * Covers: the record this editor writes (its own pid, so a sweep leaves the folder alone), the sweep
 * of a start (a folder of an editor that is gone is removed when nothing waits for the user, kept when
 * unanswered changes wait, however old it is, and counted for the one line the pane says), what is left
 * alone because this machine cannot tell (another host, another pid namespace, another version, a name
 * the editor does not give, a record that names another folder, no record, a link), the full disk that
 * must never leave "settled" over newer copies, the list the user keeps or drops from, and the removal
 * of a folder whose subfolders a command made read-only.
 *
 * The state folder is the test's own, below /var/tmp, removed by exact path; the user's is never read.
 */
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "../edit.h"
#include "../we_ai_ckfolder.h"
#include "../we_journal.h"
#include "../we_testseam.h"
#include "seam_arm.h"
#include "test_watchdog.h"

/* The editor's side of the write owner (we_write.c), as stubs: a record never reaches a window or a mouse. */
void (*WpeMouseChangeShape)(WpeMouseShape s) = NULL;
void (*WpeMouseRestoreShape)(void) = NULL;
int e_emergency_save_running(void) { return 0; }
void e_switch_window(int num, FENSTER *f) { (void)num; (void)f; }
void e_status_say_until_key(FENSTER *f, const char *t) { (void)f; (void)t; }
int e_message(int sw, char *s, FENSTER *f) { (void)sw; (void)s; (void)f; return 'Y'; }
int e_message_default_no(char *s, FENSTER *f) { return e_message(1, s, f); }
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; snprintf(buf, size, "nul"); }
int e_eol_write_summed(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final, void *sum)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final; (void)sum;
	return 0;
}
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
#define WORD_ROOM    1024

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
	(void)st;
	if (flag == FTW_D || flag == FTW_DNR) chmod(path, 0700);
	return 0;
}

static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st; (void)flag; (void)ftw;
	return remove(path);
}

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

/** word_of - A string as a record's word. */
static void word_of(const char *s, char *out, size_t n)
{
	if (wpe_journal_word_put(out, n, s, strlen(s)) == 0) out[0] = '\0';
}

/** host_word - This machine's id as a record's word (the test needs one: the editor writes no record without). */
static void host_word(char *out, size_t n)
{
	char id[WPE_PROCID_MACHINE_MAX];

	wpe_procid_machine(id, sizeof id);
	word_of(id, out, n);
}

/** machine_has_id - Does this system say an id for itself?  Without one the editor asks about a record of
    another editor and removes none (the row of a machine with no id says so), so the rows that expect a
    gone editor's folder to be removed are only for a system that has one. */
static int machine_has_id(void)
{
	char id[WPE_PROCID_MACHINE_MAX];

	wpe_procid_machine(id, sizeof id);      /* the raw id: a record's word for none is not empty */
	return id[0] != '\0';
}

static void pidns_word(char *out, size_t n)
{
	char ns[128];

	wpe_procid_namespace(ns, sizeof ns);
	if (ns[0] == '\0') {
		snprintf(out, n, "-");
		return;
	}
	word_of(ns, out, n);
}

/** The boot id the next record names, when a row bends it; NULL is this boot's. */
static const char *bent_boot;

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
		fputs("copy copy copy\n", fp);
		fclose(fp);
	}
	snprintf(sub, sizeof sub, "%s/ro", path);
	mkdir(sub, 0700);
	snprintf(file, sizeof file, "%s/ro/1", path);
	fp = fopen(file, "w");
	if (fp) {
		fputs("copy copy copy\n", fp);
		fclose(fp);
	}
	chmod(sub, 0555);
}

/** record_for - Write the record of folder @dir_name as an editor that is gone would, with every field
    the caller wants to bend: @named is the folder the record names, @host and @pidns override this machine's
    when not NULL, @state is the word, @version the record's. */
static void record_for(const char *dir_name, const char *named, const char *host, const char *pidns,
		       const char *state, const char *version)
{
	char path[PATH_MAX], boot[WPE_JOURNAL_BOOT_MAX], bword[WORD_ROOM], h[WORD_ROOM], p[WORD_ROOM], text[4096];
	FILE *fp;

	wpe_procid_boot(boot, sizeof boot);
	word_of(bent_boot ? bent_boot : boot, bword, sizeof bword);
	if (host) word_of(host, h, sizeof h); else host_word(h, sizeof h);
	if (pidns) word_of(pidns, p, sizeof p); else pidns_word(p, sizeof p);
	snprintf(path, sizeof path, "%s/%s/%s", checkpoints, dir_name, WPE_CKF_RECORD);
	snprintf(text, sizeof text, "XWPE-JOURNAL ckdir %s\nowner %llu 1 %s\nmachine %s\npidns %s\nfolder %s\nstate %s\n",
		 version, NO_SUCH_PID, bword, h, p, named, state);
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

static void dead_record(const char *name, const char *state)
{
	record_for(name, name, NULL, NULL, state, WPE_CKF_VERSION);
}

static void age_record(const char *name, long days)
{
	char path[PATH_MAX];
	struct timespec ts[2];

	snprintf(path, sizeof path, "%s/%s/%s", checkpoints, name, WPE_CKF_RECORD);
	ts[0].tv_sec = ts[1].tv_sec = time(NULL) - days * DAY_S;
	ts[0].tv_nsec = ts[1].tv_nsec = 0;
	utimensat(AT_FDCWD, path, ts, 0);
}

static int record_says(const char *name, const char *needle)
{
	char path[PATH_MAX], text[4096];
	FILE *fp;
	size_t n;

	snprintf(path, sizeof path, "%s/%s/%s", checkpoints, name, WPE_CKF_RECORD);
	fp = fopen(path, "r");
	if (!fp) return 0;
	n = fread(text, 1, sizeof text - 1, fp);
	fclose(fp);
	text[n] = '\0';
	return strstr(text, needle) != NULL;
}

static void test_a_folder_of_a_running_editor_is_never_touched(void)
{
	char leaf[PATH_MAX];
	WpeCkfSummary s;

	folder("1-1");
	folder("2-2");
	snprintf(leaf, sizeof leaf, "%s/1-1", WPE_CKF_SUB);
	chk_true("mark unreviewed", wpe_ckf_mark(leaf, WPE_CKF_UNREVIEWED) == 0);
	snprintf(leaf, sizeof leaf, "%s/2-2", WPE_CKF_SUB);
	chk_true("mark settled", wpe_ckf_mark(leaf, WPE_CKF_SETTLED) == 0);
	chk_true("the record names its folder", record_says("2-2", "folder 2-2\n"));
	wpe_ckf_sweep(time(NULL));
	chk_true("a running editor's unreviewed folder stays", exists("1-1"));
	chk_true("a running editor's settled folder stays", exists("2-2"));
	chk_true("a running editor's folder is not counted", wpe_ckf_summary_take(&s) == 0);
}

static void test_a_settled_folder_goes_and_an_unanswered_one_never_goes_by_a_clock(void)
{
	WpeCkfSummary s;

	if (!machine_has_id()) {
		printf("SKIP: this system has no machine id: it asks about another editor's folder, as the row of a machine with no id says\n");
		return;
	}
	folder("10-10");
	dead_record("10-10", "settled");
	folder("11-11");
	dead_record("11-11", "unreviewed");
	age_record("11-11", 400);
	folder("12-12-modes");
	dead_record("12-12-modes", "unreviewed");
	age_record("12-12-modes", 2);
	wpe_ckf_sweep(time(NULL));
	chk_true("a settled folder is removed, a read-only subfolder too", !exists("10-10"));
	chk_true("an unreviewed folder 400 days old stays", exists("11-11"));
	chk_true("a recent unreviewed folder stays", exists("12-12-modes"));
	chk_true("they are counted once", wpe_ckf_summary_take(&s) == 1 && s.count == 2 && s.bytes > 0);
	chk_true("the oldest is the old one", s.oldest <= time(NULL) - 399 * DAY_S);
	chk_true("it is told once", wpe_ckf_summary_take(&s) == 0);
}

static void test_what_this_machine_cannot_tell_stays(void)
{
	char link[PATH_MAX], target[PATH_MAX], listed[4][WPE_PATH_SIZE];
	WpeCkfSummary s;

	if (!machine_has_id()) {
		printf("SKIP: this system has no machine id: it asks about another editor's folder, as the row of a machine with no id says\n");
		return;
	}
	(void)wpe_ckf_drop(WPE_CKF_SUB "/11-11");      /* what the test before kept is not this test's count */
	(void)wpe_ckf_drop(WPE_CKF_SUB "/12-12-modes");
	folder("20-20");
	record_for("20-20", "20-20", "another-host", NULL, "settled", WPE_CKF_VERSION);
	folder("21-21");
	record_for("21-21", "21-21", NULL, "pid:[1]", "settled", WPE_CKF_VERSION);
	folder("22-22");
	record_for("22-22", "22-22", NULL, NULL, "settled", "1");
	folder("copy-of-23");
	record_for("copy-of-23", "copy-of-23", NULL, NULL, "settled", WPE_CKF_VERSION);
	folder("24-24");
	record_for("24-24", "99-99", NULL, NULL, "settled", WPE_CKF_VERSION);
	folder("25-25");
	folder("26-26");
	dead_record("26-26", "who-knows");
	path_of(target, sizeof target, "27-27");
	folder("27-27");
	dead_record("27-27", "settled");
	path_of(link, sizeof link, "28-28");
	if (symlink(target, link) != 0) {
		printf("FAIL: symlink: %s\n", strerror(errno));
		fails++;
	}
	wpe_ckf_sweep(time(NULL));
	chk_true("another host stays", exists("20-20"));
	chk_true("another pid namespace stays", exists("21-21"));
	chk_true("another version stays", exists("22-22"));
	chk_true("a folder copied by hand under another name stays", exists("copy-of-23"));
	chk_true("a record that names another folder stays", exists("24-24"));
	chk_true("a folder with no record stays", exists("25-25"));
	chk_true("a record that says something else stays", exists("26-26"));
	chk_true("the link itself is left", exists("28-28"));
	chk_true("they are told apart, with the first one's place", wpe_ckf_summary_take(&s) == 1 && s.count == 0 &&
		 s.unjudged == 7 && s.unjudged_first[0] == '/');
	chk_true("and listed", wpe_ckf_unjudged(listed, 4) == 7 && listed[0][0] == '/');
}

static void test_another_boot_of_this_machine_is_gone_whatever_the_namespace_says(void)
{
	WpeCkfSummary s;
	char boot[WPE_JOURNAL_BOOT_MAX];

	wpe_procid_boot(boot, sizeof boot);
	if (!machine_has_id() || boot[0] == '\0' || strcmp(boot, WPE_PROCID_NO_BOOT) == 0) {
		printf("SKIP: this system gives no machine id or no boot id: another boot cannot be told from this one here\n");
		return;
	}
	folder("60-60");
	bent_boot = "00000000-another-boot";
	record_for("60-60", "60-60", NULL, "pid:[1]", "settled", WPE_CKF_VERSION);
	folder("61-61");
	record_for("61-61", "61-61", NULL, "pid:[1]", "unreviewed", WPE_CKF_VERSION);
	bent_boot = NULL;
	wpe_ckf_sweep(time(NULL));
	chk_true("a settled folder of an earlier boot goes", !exists("60-60"));
	chk_true("an unreviewed one of an earlier boot stays and is counted", exists("61-61") &&
		 wpe_ckf_summary_take(&s) == 1 && s.count >= 1);
	(void)wpe_ckf_drop(WPE_CKF_SUB "/61-61");
}

static void test_a_machine_with_no_id_removes_its_own_answered_folder_and_asks_about_the_rest(void)
{
	WpeCkfSummary s;
	WpeCkfRun run[4];
	char leaf[PATH_MAX];
	int total;

	test_seam_arm("test_ai_ckfolder", "procid-machine-unknown");
	folder("70-70");
	snprintf(leaf, sizeof leaf, "%s/70-70", WPE_CKF_SUB);
	chk_true("a record is written without an id", wpe_ckf_mark(leaf, WPE_CKF_SETTLED) == 0 &&
		 record_says("70-70", "machine -\n"));
	chk_true("the editor's own answered folder is removed without an id", wpe_ckf_drop(leaf) == 0 && !exists("70-70"));
	folder("71-71");
	dead_record("71-71", "settled");
	folder("72-72");
	dead_record("72-72", "unreviewed");
	age_record("72-72", 5);
	wpe_ckf_sweep(time(NULL));
	chk_true("nothing of another is removed", exists("71-71") && exists("72-72"));
	chk_true("they are counted as not judged, with no id said", wpe_ckf_summary_take(&s) == 1 && s.no_id == 1 &&
		 s.count == 0 && s.unjudged >= 2);
	total = wpe_ckf_runs(run, 4);
	chk_true("they are offered, each as unsure", total >= 2 && run[0].unsure == 1 && run[1].unsure == 1);
	test_seam_arm("test_ai_ckfolder", NULL);
	(void)wpe_ckf_drop(WPE_CKF_SUB "/71-71");
	(void)wpe_ckf_drop(WPE_CKF_SUB "/72-72");
}

static void test_a_folder_in_use_is_never_dropped_whatever_the_user_said(void)
{
	char leaf[PATH_MAX];
	WpeCkfRun run[4];
	int in_use = 0, total, i;

	test_seam_arm("test_ai_ckfolder", "procid-machine-unknown");
	folder("80-80");
	snprintf(leaf, sizeof leaf, "%s/80-80", WPE_CKF_SUB);
	chk_true("this editor's own record", wpe_ckf_mark(leaf, WPE_CKF_UNREVIEWED) == 0);
	total = wpe_ckf_runs(run, 4);
	for (i = 0; i < total && i < 4; i++)
		chk_true("the own live folder is never in the list", strstr(run[i].leaf, "80-80") == NULL);
	chk_true("a drop of what is alive is refused and says so", wpe_ckf_drop_asked(leaf, &in_use) != 0 && in_use == 1 && exists("80-80"));
	test_seam_arm("test_ai_ckfolder", NULL);
	chk_true("a drop of what is alive is refused with an id too", wpe_ckf_drop_asked(leaf, &in_use) != 0 && in_use == 1 && exists("80-80"));
	folder("81-81");
	dead_record("81-81", "unreviewed");
	snprintf(leaf, sizeof leaf, "%s/81-81", WPE_CKF_SUB);
	chk_true("a folder of an editor that is gone is dropped", wpe_ckf_drop_asked(leaf, &in_use) == 0 && in_use == 0 && !exists("81-81"));
}

static void test_a_drop_never_follows_a_link(void)
{
	char leaf[PATH_MAX], keep[PATH_MAX], link[PATH_MAX];

	folder("30-30");
	path_of(keep, sizeof keep, "30-30");
	snprintf(leaf, sizeof leaf, "%s/31-31", WPE_CKF_SUB);
	path_of(link, sizeof link, "31-31");
	if (symlink(keep, link) != 0) {
		printf("FAIL: symlink: %s\n", strerror(errno));
		fails++;
	}
	chk_true("a drop of a link is refused", wpe_ckf_drop(leaf) != 0);
	chk_true("what the link leads to is untouched", exists("30-30"));
	snprintf(leaf, sizeof leaf, "%s/30-30", WPE_CKF_SUB);
	chk_true("a drop of a folder removes it", wpe_ckf_drop(leaf) == 0 && !exists("30-30"));
	chk_true("a drop of what is not there is no failure", wpe_ckf_drop(leaf) == 0);
}

static void test_a_full_disk_never_leaves_settled_over_newer_copies(void)
{
	char leaf[PATH_MAX];
	struct rlimit old, none;

	getrlimit(RLIMIT_FSIZE, &old);
	none.rlim_cur = 1;
	none.rlim_max = old.rlim_max;
	folder("40-40");
	snprintf(leaf, sizeof leaf, "%s/40-40", WPE_CKF_SUB);
	chk_true("the first record", wpe_ckf_mark(leaf, WPE_CKF_SETTLED) == 0 && record_says("40-40", "state settled"));
	signal(SIGXFSZ, SIG_IGN);
	setrlimit(RLIMIT_FSIZE, &none);
	chk_true("the write that cannot be made says so", wpe_ckf_mark(leaf, WPE_CKF_UNREVIEWED) != 0);
	setrlimit(RLIMIT_FSIZE, &old);
	chk_true("unreviewed could not be written: no record says settled", !record_says("40-40", "state settled"));
	chk_true("the folder stays", exists("40-40"));
	chk_true("a record that is written again says what it says", wpe_ckf_mark(leaf, WPE_CKF_UNREVIEWED) == 0 &&
		 record_says("40-40", "state unreviewed"));
	setrlimit(RLIMIT_FSIZE, &none);
	chk_true("settled that cannot be written is not said", wpe_ckf_mark(leaf, WPE_CKF_SETTLED) != 0 &&
		 !record_says("40-40", "state settled"));
	setrlimit(RLIMIT_FSIZE, &old);
}

#define CLAIMANTS 8

/** Start @n processes that claim the folder at one moment; how many got it. */
static int claimed_by(const char *leaf, int n)
{
	int gate[2], tried[2], done[2], i, status, got = 0;
	char byte = 't';

	if (pipe(gate) != 0 || pipe(tried) != 0 || pipe(done) != 0) return -1;
	for (i = 0; i < n; i++) {
		if (fork() != 0) continue;
		close(gate[1]);
		close(done[1]);
		(void)!read(gate[0], &byte, 1);                  /* all of them wait for the same end of file */
		status = wpe_ckf_claim(leaf) == WPE_CKF_CLAIMED;
		(void)!write(tried[1], &byte, 1);
		(void)!read(done[0], &byte, 1);                  /* the one that has it lives until the last has tried */
		_exit(status);
	}
	close(gate[0]);
	close(gate[1]);
	close(done[0]);
	for (i = 0; i < n; i++)
		(void)!read(tried[0], &byte, 1);
	close(done[1]);
	for (i = 0; i < n; i++)
		if (wait(&status) > 0 && WIFEXITED(status)) got += WEXITSTATUS(status);
	close(tried[0]);
	close(tried[1]);
	return got;
}

/* @scenario SC-ai-open-run-U11 */
static void test_a_folder_is_claimed_by_one_editor_and_never_from_a_living_one(void)
{
	char leaf[PATH_MAX], path[PATH_MAX];
	struct rlimit old, none;
	int fd;

	folder("60-60");
	dead_record("60-60", "unreviewed");
	snprintf(leaf, sizeof leaf, "%s/60-60", WPE_CKF_SUB);
	snprintf(path, sizeof path, "%s/60-60", checkpoints);

	fd = open(path, O_RDONLY | O_DIRECTORY);
	chk_true("another editor takes it at this moment", fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0 && wpe_ckf_claim(leaf) == WPE_CKF_HELD);
	close(fd);

	getrlimit(RLIMIT_FSIZE, &old);
	none.rlim_cur = 1;
	none.rlim_max = old.rlim_max;
	signal(SIGXFSZ, SIG_IGN);
	setrlimit(RLIMIT_FSIZE, &none);
	chk_true("a full disk: not claimed", wpe_ckf_claim(leaf) == WPE_CKF_NOT_WRITTEN);
	setrlimit(RLIMIT_FSIZE, &old);
	chk_true("and the old record still offers it", record_says("60-60", "state unreviewed") && wpe_ckf_runs(NULL, 0) > 0);

	chk_true("of many that start at once one gets it", claimed_by(leaf, CLAIMANTS) == 1);
	chk_true("the one that got it has ended: it is offered again", wpe_ckf_claim(leaf) == WPE_CKF_CLAIMED);
	chk_true("this editor lives: nobody else gets it", wpe_ckf_claim(leaf) == WPE_CKF_HELD);
	chk_true("a folder that is gone is nobody's", wpe_ckf_drop(leaf) == 0 && wpe_ckf_claim(leaf) == WPE_CKF_HELD);
}

static void test_the_list_is_oldest_first_and_counts_what_it_cannot_hold(void)
{
	WpeCkfRun run[3];
	char name[64];
	int i, total;

	for (i = 50; i < 55; i++) {
		snprintf(name, sizeof name, "%d-%d", i, i);
		folder(name);
		dead_record(name, "unreviewed");
		age_record(name, 10 - (i - 50));
	}
	{
		char index[PATH_MAX];
		FILE *fp;

		snprintf(index, sizeof index, "%s/50-50/%s", checkpoints, WPE_CKF_INDEX);
		fp = fopen(index, "w");
		if (fp) {
			fputs("/w/a.c\n/w/b.c\n/w/c.c\n/w/d.c\n/w/e.c\n", fp);
			fclose(fp);
			chmod(index, 0600);
		}
	}
	total = wpe_ckf_runs(run, 3);
	chk_true("the first three files are named and the rest counted", run[0].nfiles == 5 &&
		 strcmp(run[0].files[0], "/w/a.c") == 0 && strcmp(run[0].files[2], "/w/c.c") == 0);
	chk_true("a folder with no index names none", run[1].nfiles == 0);	chk_true("all of them are counted", total >= 5);
	chk_true("the oldest comes first", strstr(run[0].leaf, "50-50") != NULL && run[0].made <= run[1].made && run[1].made <= run[2].made);
	chk_true("each has a size", run[0].bytes > 0);
	chk_true("the leaf can be dropped", wpe_ckf_drop(run[0].leaf) == 0 && !exists("50-50"));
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
	test_a_settled_folder_goes_and_an_unanswered_one_never_goes_by_a_clock();
	test_what_this_machine_cannot_tell_stays();
	test_another_boot_of_this_machine_is_gone_whatever_the_namespace_says();
	test_a_machine_with_no_id_removes_its_own_answered_folder_and_asks_about_the_rest();
	test_a_folder_in_use_is_never_dropped_whatever_the_user_said();
	test_a_drop_never_follows_a_link();
	test_a_full_disk_never_leaves_settled_over_newer_copies();
	test_a_folder_is_claimed_by_one_editor_and_never_from_a_living_one();
	test_the_list_is_oldest_first_and_counts_what_it_cannot_hold();
	nftw(base, open_one, 16, FTW_PHYS);
	nftw(base, rm_one, 16, FTW_DEPTH | FTW_PHYS);
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("test_ai_ckfolder: ok\n");
	return 0;
}
