/* test_journal.c -- unit test for the records of an editor that ends without
 * its end (we_journal.c).
 *
 * Covers what every kind of record shares: the write that is whole or absent,
 * the strict read (a file of the user's own that nobody else can write, not
 * empty), the owner line and who is still running (by pid, by start time and
 * by boot), the words a record's lines are made of, and the replay of a folder:
 * a record of a running editor is left, of another a registered kind's replay
 * runs and the record is removed, a whole record whose head does not parse or
 * of a kind nobody registered is left with nothing acted on or said, the head
 * the watch wrote before the records shared one is read as kind `watch`, the
 * temporary file of a write cut by a dead editor is removed, and a file that
 * is not named like a record is never touched.
 *
 * The folders it makes are under /var/tmp, removed by exact path.
 */
#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "../edit.h"
#include "../we_journal.h"
#include "procid_expect.h"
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

#define NO_SUCH_PID     2147483646ULL
#define TEXT_MAX        1024
#define WATCHDOG_S      30
#define BOOT_WORD_MAX   (WPE_JOURNAL_BOOT_MAX * 3)   /* every byte of the id may be written as %XX */

static int fails;
static char base[PATH_MAX];
static char said[4096];
static int replayed;
static char replayed_text[TEXT_MAX];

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

static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st; (void)flag; (void)ftw;
	return remove(path);
}

/** put - Make the file @name of the test's folder hold @text (private, as the write owner makes a record). */
static void put(const char *name, const char *text)
{
	char path[PATH_MAX];
	FILE *fp;

	snprintf(path, sizeof path, "%s/%s", base, name);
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

/** exists - Is there anything at @name of the test's folder? */
static int exists(const char *name)
{
	char path[PATH_MAX];
	struct stat st;

	snprintf(path, sizeof path, "%s/%s", base, name);
	return lstat(path, &st) == 0;
}

/** boot_word - This boot's id as a record carries it: a word, a lone % where the owner of process
    identity could not read one, so a record written here reads as the editor's own. */
static void boot_word(char *out, size_t n)
{
	char boot[WPE_JOURNAL_BOOT_MAX];

	wpe_procid_boot(boot, sizeof boot);
	if (wpe_journal_word_put(out, n, boot, strlen(boot)) == 0)
		out[0] = '\0';
}

/** own_start - The start time of this process as the owner of process identity gives it; 0 when it gives none. */
static unsigned long long own_start(void)
{
	WpeProcidStart s;

	wpe_procid_own_start(&s);
	return s.value;
}

/** owner_line - The owner line of an editor that is gone (pid, start 1, this boot). */
static void owner_dead(char *line, size_t n)
{
	char boot[BOOT_WORD_MAX];

	boot_word(boot, sizeof boot);
	snprintf(line, n, "owner %llu 1 %s", NO_SUCH_PID, boot);
}

/** record - The text of a record of @kind written by @owner. */
static void record(char *out, size_t n, const char *kind, const char *owner)
{
	snprintf(out, n, "XWPE-JOURNAL %s 1\n%s\nbody\nEND 3\n", kind, owner);
}

static void on_say(const char *line, void *data)
{
	size_t used = strlen(said);

	(void)data;
	if (used + strlen(line) + 2 < sizeof said)
		snprintf(said + used, sizeof said - used, "%s\n", line);
}

static int answer_to_give = WPE_JOURNAL_DONE;

static int on_replay(const char *path, char *text, size_t len, WpeJournalSay say, void *data)
{
	(void)path; (void)len; (void)say; (void)data;
	replayed++;
	snprintf(replayed_text, sizeof replayed_text, "%s", text);
	return answer_to_give;
}

/* @scenario SC-ai-contain-d185-journal-write-read */
static void test_a_record_is_written_whole_and_read_strictly(void)
{
	char path[PATH_MAX], *text = NULL;
	const char *why = "";
	size_t len = 0;
	struct stat st;

	snprintf(path, sizeof path, "%s/j-whole", base);
	chk("a record is written", wpe_journal_write_whole(path, "abc\n", 4), 0);
	chk_true("it is private to the user", lstat(path, &st) == 0 && (st.st_mode & 077) == 0);
	chk("it is read back", wpe_journal_read(path, &text, &len, &why), 0);
	chk_true("with its bytes", text && len == 4 && memcmp(text, "abc\n", 4) == 0);
	free(text);
	chmod(path, 0666);
	chk("a record others can write is not trusted", wpe_journal_read(path, &text, &len, &why), -1);
	chk_true("and the reason says whose it must be", strstr(why, "only you can write") != NULL);
	chmod(path, 0600);
	put("j-empty", "");
	snprintf(path, sizeof path, "%s/j-empty", base);
	chk("an empty record is not read", wpe_journal_read(path, &text, &len, &why), -1);
	chk_true("and it is said to be empty", strstr(why, "empty") != NULL);
	snprintf(path, sizeof path, "%s/j-missing", base);
	chk("a missing record is not read", wpe_journal_read(path, &text, &len, &why), -1);
	if (getuid() != 0) {
		chk("a file of another user is not read", wpe_journal_read("/etc/passwd", &text, &len, &why), -1);
		chk_true("and the reason says it is not yours", strstr(why, "only you can write") != NULL);
	}
}

/* @scenario SC-ai-contain-d185-journal-owner */
static void test_the_owner_is_alive_by_pid_start_and_boot(void)
{
	unsigned long long start = own_start();
	char boot[WPE_JOURNAL_BOOT_MAX], line[WPE_JOURNAL_OWNER_MAX], kind[WPE_JOURNAL_KIND_MAX], b2[WPE_JOURNAL_BOOT_MAX];
	char text[TEXT_MAX];
	unsigned long version;
	unsigned long long pid, st2;

	wpe_procid_boot(boot, sizeof boot);
	chk_true("this system gives this editor a start time exactly where procid_expect.h says it must", (start != 0) == (PROCID_EXPECT_START != 0));
	chk_true("this system gives a real boot id exactly where procid_expect.h says it must", (boot[0] != '\0' && strcmp(boot, WPE_PROCID_NO_BOOT) != 0) == procid_expect_boot_is_id());
	chk_true("this editor is alive", wpe_journal_owner_alive((unsigned long long)getpid(), start, boot));
	chk_true("a pid that is gone is not", !wpe_journal_owner_alive(NO_SUCH_PID, start, boot));
	/* Another start is another process wherever the system gives a start; where it gives none, the pid decides. */
	chk("a pid with another start time is not", wpe_journal_owner_alive((unsigned long long)getpid(), start + 1, boot), !PROCID_EXPECT_START);
	/* Another boot is another process wherever the system gives a boot id; where it gives none, the start decides. */
	chk("another boot is not", wpe_journal_owner_alive((unsigned long long)getpid(), start, "another-boot"), !procid_expect_boot_is_id());
	wpe_journal_owner_put(line, sizeof line);
	snprintf(text, sizeof text, "XWPE-JOURNAL room 1\n%s\n", line);
	chk_true("the owner line is the head's second line", wpe_journal_head(text, kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
	chk_true("it names the kind and the version", strcmp(kind, "room") == 0 && version == 1);
	chk_true("and this editor", pid == (unsigned long long)getpid() && st2 == start && strcmp(b2, boot) == 0);
	chk_true("so its text is alive", wpe_journal_text_alive(text));
	chk_true("a text with no second line is not a head", !wpe_journal_head("XWPE-JOURNAL room 1\n", kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
	chk_true("a magic that is not ours is not a head",
	         !wpe_journal_head("XWPE-WATCH-JOURNAL 1\nowner 1 1 x\n", kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
	chk_true("a kind with an upper-case letter is not a head",
	         !wpe_journal_head("XWPE-JOURNAL Room 1\nowner 1 1 x\n", kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
}

/* @scenario SC-ai-contain-d185-journal-words */
static void test_a_word_survives_what_a_line_cannot_hold(void)
{
	char word[64], copy[64];
	size_t n;
	const char *odd = "a b\n%!~\xff";

	n = wpe_journal_word_put(word, sizeof word, odd, strlen(odd));
	chk_true("a word is written", n > 0 && strchr(word, ' ') == NULL && strchr(word, '\n') == NULL);
	snprintf(copy, sizeof copy, "%s", word);
	chk("and read back to the same bytes", (long)wpe_journal_word_decode(copy), (long)strlen(odd));
	chk_true("exactly", strcmp(copy, odd) == 0);
	chk_true("an empty word is a lone percent", wpe_journal_word_put(word, sizeof word, "", 0) == 1 && strcmp(word, "%") == 0);
	chk("a bad escape is refused", (long)wpe_journal_word_decode((char[]){ '%', 'Z', 'Z', 0 }), -1L);
	chk_true("a word that does not fit is not written", wpe_journal_word_put(word, 3, "abcdef", 6) == 0);
}

/** remove_record - Take a record the row left away, by its exact name in the test's folder. */
static void remove_record(const char *name)
{
	char path[PATH_MAX];

	snprintf(path, sizeof path, "%s/%s", base, name);
	remove(path);
}

/** run_replay - Replay the test's folder once; what was said and replayed is reset first. */
static void run_replay(void)
{
	said[0] = '\0';
	replayed = 0;
	replayed_text[0] = '\0';
	wpe_journal_replay_all(base, on_say, NULL);
}

/* @scenario SC-ai-contain-d185-journal-replay */
static void test_a_folder_is_replayed_by_kind_and_liveness(void)
{
	char dead[256], mine[WPE_JOURNAL_OWNER_MAX], text[TEXT_MAX];

	owner_dead(dead, sizeof dead);
	wpe_journal_owner_put(mine, sizeof mine);
	chk("a kind is registered", wpe_journal_kind("test", on_replay), 0);
	record(text, sizeof text, "test", dead);
	put("t-1-1", text);
	run_replay();
	chk("the record of an editor that is gone is replayed", replayed, 1);
	chk_true("with its text", strstr(replayed_text, "body") != NULL);
	chk_true("and it is removed", !exists("t-1-1"));
	record(text, sizeof text, "test", mine);
	put("t-2-1", text);
	run_replay();
	chk("the record of a running editor is not replayed", replayed, 0);
	chk_true("and it stays", exists("t-2-1"));
	remove("t-2-1");
	record(text, sizeof text, "unknown", dead);
	put("u-3-1", text);
	run_replay();
	chk("a record of a kind nobody registered is not acted on", replayed, 0);
	chk_true("it is left: a newer editor's record is not this one's to destroy", exists("u-3-1"));
	chk_true("and nothing is said of it", said[0] == '\0');
	remove_record("u-3-1");
	put("t-4-1", "XWPE-JOURNAL test 1\n");
	run_replay();
	chk("a whole file whose head does not parse is not acted on", replayed, 0);
	chk_true("it is left", exists("t-4-1"));
	chk_true("and nothing is said of it", said[0] == '\0');
	remove_record("t-4-1");
	put("notes", "mine\n");
	put("t-bad name-1", "XWPE-JOURNAL test 1\n");
	run_replay();
	chk_true("a file that is not named like a record is left", exists("notes"));
	chk_true("also one with a name of another shape", exists("t-bad name-1"));
}

/* @scenario SC-ai-contain-d185-journal-leftover */
static void test_the_temporary_file_of_a_cut_write_is_removed_only_when_its_editor_is_gone(void)
{
	char dead[64], live[64];

	snprintf(dead, sizeof dead, "t-%llu-1.tmp", NO_SUCH_PID);
	snprintf(live, sizeof live, "t-%ld-1.tmp", (long)getpid());
	put(dead, "half");
	put(live, "half");
	run_replay();
	chk_true("the temporary file of an editor that is gone is removed", !exists(dead));
	chk_true("one of an editor that runs is left", exists(live));
	chk_true("and the removal is said", strstr(said, "temporary journal") != NULL);
}

/** old_record - The text of a watch journal in the head the watch wrote before the records shared one. */
static void old_record(char *out, size_t n, const char *pid, unsigned long long start, const char *boot)
{
	snprintf(out, n, "XWPE-WATCH-JOURNAL 1\npid %s\nstart %llu\nboot %s\nbegan 1\nbody\nEND 6\n", pid, start, boot);
}

/* @scenario SC-ai-contain-d185-journal-older-head */
static void test_the_head_the_watch_wrote_before_the_records_shared_one_is_still_read(void)
{
	char boot[BOOT_WORD_MAX], b2[WPE_JOURNAL_BOOT_MAX], kind[WPE_JOURNAL_KIND_MAX], text[TEXT_MAX], mine[32], dead[32];
	unsigned long version;
	unsigned long long pid, start = own_start();

	boot_word(boot, sizeof boot);
	snprintf(mine, sizeof mine, "%ld", (long)getpid());
	snprintf(dead, sizeof dead, "%llu", NO_SUCH_PID);
	old_record(text, sizeof text, dead, 1, boot);
	chk_true("the older head is a head", wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, b2, sizeof b2));
	chk_true("of the watch's kind", strcmp(kind, "watch") == 0);
	chk_true("an older head of a pid that is gone is not alive", !wpe_journal_text_alive(text));
	old_record(text, sizeof text, mine, own_start(), boot);
	chk_true("one of this editor is alive", wpe_journal_text_alive(text));

	chk("the watch's kind is registered", wpe_journal_kind("watch", on_replay), 0);
	old_record(text, sizeof text, dead, 1, boot);
	put("j-1-1", text);
	run_replay();
	chk("a killed older editor's record is replayed", replayed, 1);
	chk_true("with the bytes it was written with", strncmp(replayed_text, "XWPE-WATCH-JOURNAL 1\n", 21) == 0);
	chk_true("and removed", !exists("j-1-1"));
	old_record(text, sizeof text, mine, own_start(), boot);
	put("j-2-1", text);
	run_replay();
	chk("the record of an older editor that still runs is not replayed", replayed, 0);
	chk_true("and it stays", exists("j-2-1"));
	chk_true("without a word", said[0] == '\0');
	remove_record("j-2-1");
	old_record(text, sizeof text, "x", 1, boot);
	put("j-3-1", text);
	run_replay();
	chk("an older head whose owner does not parse is not acted on", replayed, 0);
	chk_true("it is left", exists("j-3-1"));
	remove_record("j-3-1");
}

/* @scenario SC-ai-contain-d185-journal-keep */
static void test_a_replay_that_asks_to_keep_its_record_is_called_again_by_the_next_walk(void)
{
	char dead[256], text[TEXT_MAX];

	owner_dead(dead, sizeof dead);
	record(text, sizeof text, "test", dead);
	put("t-6-1", text);
	answer_to_give = WPE_JOURNAL_KEEP;
	run_replay();
	chk("a replay that answers KEEP is called", replayed, 1);
	chk_true("and its record is left", exists("t-6-1"));
	run_replay();
	chk("a second walk calls it again", replayed, 1);
	chk_true("the record is still there", exists("t-6-1"));
	answer_to_give = WPE_JOURNAL_DONE;
	run_replay();
	chk("once it answers DONE it is called a last time", replayed, 1);
	chk_true("and the record goes", !exists("t-6-1"));
}

/** make_side - Make the side folder of the record @record in the test's folder, with the file @leaf in it. */
static void make_side(const char *record, const char *leaf, const char *text)
{
	char dir[PATH_MAX], file[PATH_MAX], path[PATH_MAX];

	snprintf(path, sizeof path, "%s/%s", base, record);
	chk("a side folder is made", wpe_journal_side_make(path, dir, sizeof dir), 0);
	snprintf(file, sizeof file, "%s/%s", dir, leaf);
	{
		FILE *fp = fopen(file, "w");
		if (fp) {
			fputs(text, fp);
			fclose(fp);
		}
	}
}

/* @scenario SC-ai-contain-d185-journal-side */
static void test_a_side_folder_is_never_read_as_a_record(void)
{
	char dead[256], text[TEXT_MAX], orphan_dead[64], orphan_live[64], path[PATH_MAX], dir[PATH_MAX];

	owner_dead(dead, sizeof dead);
	record(text, sizeof text, "test", dead);
	put("t-7-1", text);
	make_side("t-7-1", "0", "old bytes");
	answer_to_give = WPE_JOURNAL_KEEP;
	run_replay();
	chk("a record with a side folder is replayed once", replayed, 1);
	chk_true("the side folder is not read as a record: nothing is said of it", said[0] == '\0');
	chk_true("a kept record keeps its side folder", exists("t-7-1") && exists("t-7-1.d/0"));
	answer_to_give = WPE_JOURNAL_DONE;
	run_replay();
	chk_true("a record that is finished is removed", !exists("t-7-1"));
	chk_true("and its side folder with it", !exists("t-7-1.d"));

	snprintf(orphan_dead, sizeof orphan_dead, "t-%llu-1", NO_SUCH_PID);
	snprintf(orphan_live, sizeof orphan_live, "t-%ld-1", (long)getpid());
	make_side(orphan_dead, "0", "x");
	make_side(orphan_live, "0", "x");
	run_replay();
	snprintf(path, sizeof path, "%s.d", orphan_dead);
	chk_true("a side folder with no record, of a pid that is gone, is removed", !exists(path));
	snprintf(path, sizeof path, "%s.d", orphan_live);
	chk_true("one of a pid that runs is left", exists(path));
	snprintf(path, sizeof path, "%s/%s", base, orphan_live);
	wpe_journal_remove(path);
	chk_true("wpe_journal_remove takes a side folder away", !exists(orphan_live) && (snprintf(dir, sizeof dir, "%s.d", orphan_live), !exists(dir)));

	make_side(orphan_dead, "0", "x");
	snprintf(path, sizeof path, "%s/%s.d/inner", base, orphan_dead);
	chk_true("a folder inside a side folder is made", mkdir(path, 0700) == 0);
	run_replay();
	snprintf(path, sizeof path, "%s.d/inner", orphan_dead);
	chk_true("a side folder that holds a folder is left", exists(path));
	chk_true("and said", strstr(said, "holds more than") != NULL);
}

int main(void)
{
	char tmpl[] = "/var/tmp/xwpe-jr-XXXXXX";

	test_watchdog_case("test_journal (the records of an editor that ended): a step never finished", WATCHDOG_S);
	if (!mkdtemp(tmpl)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return 1;
	}
	snprintf(base, sizeof base, "%s", tmpl);
	test_a_record_is_written_whole_and_read_strictly();
	test_the_owner_is_alive_by_pid_start_and_boot();
	test_a_word_survives_what_a_line_cannot_hold();
	test_a_folder_is_replayed_by_kind_and_liveness();
	test_the_temporary_file_of_a_cut_write_is_removed_only_when_its_editor_is_gone();
	test_the_head_the_watch_wrote_before_the_records_shared_one_is_still_read();
	test_a_replay_that_asks_to_keep_its_record_is_called_again_by_the_next_walk();
	test_a_side_folder_is_never_read_as_a_record();
	nftw(base, rm_one, 16, FTW_DEPTH | FTW_PHYS);
	if (fails)
		printf("%d FAILED\n", fails);
	else
		printf("all passed\n");
	return fails ? 1 : 0;
}
