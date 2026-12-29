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
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "../edit.h"
#include "../we_journal.h"
#include "../we_testseam.h"
#include "procid_expect.h"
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
	WpeProcidStart start, other_start, st2;
	char boot[WPE_JOURNAL_BOOT_MAX], line[WPE_JOURNAL_OWNER_MAX], kind[WPE_JOURNAL_KIND_MAX], b2[WPE_JOURNAL_BOOT_MAX];
	char text[TEXT_MAX];
	unsigned long version;
	unsigned long long pid;

	wpe_procid_own_start(&start);
	other_start = start;
	other_start.value += PROCID_EXPECT_OTHER_STEP;
	wpe_procid_boot(boot, sizeof boot);
	chk_true("this system gives this editor a start time exactly where procid_expect.h says it must", (start.value != 0) == (PROCID_EXPECT_START != 0));
	chk_true("this system gives a real boot id exactly where procid_expect.h says it must", (boot[0] != '\0' && strcmp(boot, WPE_PROCID_NO_BOOT) != 0) == procid_expect_boot_is_id());
	chk_true("this editor is alive", wpe_journal_owner_alive((unsigned long long)getpid(), &start, boot));
	chk_true("a pid that is gone is not", !wpe_journal_owner_alive(NO_SUCH_PID, &start, boot));
	/* Another start is another process wherever the system gives a start; where it gives none, the pid decides. */
	chk("a pid with another start time is not", wpe_journal_owner_alive((unsigned long long)getpid(), &other_start, boot), !PROCID_EXPECT_START);
	/* Another boot is another process wherever the system gives a boot id; where it gives none, the start decides. */
	chk("another boot is not", wpe_journal_owner_alive((unsigned long long)getpid(), &start, "another-boot"), !procid_expect_boot_is_id());
	if (procid_expect_boot_is_id()) {
		char other_ns[WPE_JOURNAL_BOOT_MAX], other_boot[WPE_JOURNAL_BOOT_MAX], id[WPE_JOURNAL_BOOT_MAX];

		/* A record of another pid namespace of this boot: its pid is a number of another table. */
		snprintf(id, sizeof id, "%.*s", (int)strcspn(boot, "/"), boot);
		snprintf(other_ns, sizeof other_ns, "%s/pid:[4026599999]", id);
		snprintf(other_boot, sizeof other_boot, "another-boot/pid:[4026599999]");
		chk("a record of another pid namespace of this boot is not judged gone, whatever its pid",
		    wpe_journal_owner_alive(NO_SUCH_PID, &start, other_ns), 1);
		chk("it is not another boot", wpe_journal_owner_other_boot(other_ns), 0);
		chk("another boot's record is gone, whatever its namespace", wpe_journal_owner_alive((unsigned long long)getpid(), &start, other_boot), 0);
		chk("and it is another boot", wpe_journal_owner_other_boot(other_boot), 1);
	}
	wpe_journal_owner_put(line, sizeof line);
	snprintf(text, sizeof text, "XWPE-JOURNAL room 1\n%s\n", line);
	chk_true("the owner line is the head's second line", wpe_journal_head(text, kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
	chk_true("it names the kind and the version", strcmp(kind, "room") == 0 && version == 1);
	chk_true("and this editor", pid == (unsigned long long)getpid() && st2.value == start.value && st2.shape == start.shape && strcmp(b2, boot) == 0);
	chk_true("so its text is alive", wpe_journal_text_alive(text));
	chk_true("a text with no second line is not a head", !wpe_journal_head("XWPE-JOURNAL room 1\n", kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
	chk_true("a magic that is not ours is not a head",
	         !wpe_journal_head("XWPE-WATCH-JOURNAL 1\nowner 1 1 x\n", kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
	chk_true("a kind with an upper-case letter is not a head",
	         !wpe_journal_head("XWPE-JOURNAL Room 1\nowner 1 1 x\n", kind, sizeof kind, &version, &pid, &st2, b2, sizeof b2));
}

#define PROCID_SEAM_START "procid-start-unknown:1"
#define PROCID_SEAM_BOOT  "procid-boot-unknown:1"
#define CHILD_END_MS      5000             /* how long the second process may take to end once its pipe is closed */
#define OTHER_START_STEP  1000ULL         /* a start that is another process's on every system, slack included */
#define OLDER_START_WORD  12345ULL         /* a bare number an editor with no shape would have written */

/** arm - Arm the seams @fault (NULL for none) for this run. */
static void arm(const char *fault)
{
	chk("the seams are read", wpe_test_seams_begin_from("test_journal", "1", fault, NULL), 0);
}

/** split_owner - The words of the owner line this editor writes, in @copy, split. Return their count. */
static size_t split_owner(char *copy, size_t n, char **w, size_t max)
{
	char line[WPE_JOURNAL_OWNER_MAX];

	wpe_journal_owner_put(line, sizeof line);
	snprintf(copy, n, "%s", line);
	return wpe_journal_split(copy, w, max);
}

/** all_digits - Is @s a non-empty run of decimal digits? */
static int all_digits(const char *s)
{
	if (!*s)
		return 0;
	for (; *s; s++)
		if (*s < '0' || *s > '9')
			return 0;
	return 1;
}

/* @scenario SC-procid-journal-start-word */
static void test_the_start_word_off_linux_is_not_a_plain_number(void)
{
	char copy[WPE_JOURNAL_OWNER_MAX], text[TEXT_MAX], kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], *w[8];
	unsigned long long v, pid;
	unsigned long version;
	WpeProcidStart s;
	size_t n = split_owner(copy, sizeof copy, w, 8);

	chk("the owner line has four words", (long)n, 4);
	if (n != 4)
		return;
	if (PROCID_EXPECT_SHAPE == '\0') {
		chk_true("the start word of this system is the bare decimal it has always been", all_digits(w[2]) || !PROCID_EXPECT_START);
		chk("and an editor that reads only numbers can read it", wpe_journal_u(w[2], &v), 0);
	} else {
		chk("the start word of this system begins with its letter", w[2][0], PROCID_EXPECT_SHAPE);
		chk_true("then the decimal", all_digits(w[2] + 1));
		chk("an editor that reads only numbers refuses it", wpe_journal_u(w[2], &v), -1);
	}
	snprintf(text, sizeof text, "XWPE-JOURNAL room 1\nowner %llu f123 %%\n", NO_SUCH_PID);
	chk_true("a head with a lettered start is a head", wpe_journal_head(text, kind, sizeof kind, &version, &pid, &s, boot, sizeof boot));
	chk_true("it keeps the letter and the number", s.shape == 'f' && s.value == 123);
	chk("a plain number does not read a lettered word", wpe_journal_u("f123", &v), -1);
	snprintf(text, sizeof text, "XWPE-JOURNAL room 1\nowner %llu x123 %%\n", NO_SUCH_PID);
	chk_true("a letter that is no shape is not a head", !wpe_journal_head(text, kind, sizeof kind, &version, &pid, &s, boot, sizeof boot));
	snprintf(text, sizeof text, "XWPE-JOURNAL room 1\nowner %llu 123 %%\n", NO_SUCH_PID);
	chk_true("a bare start is a head, of no letter", wpe_journal_head(text, kind, sizeof kind, &version, &pid, &s, boot, sizeof boot) &&
	         s.shape == 0 && s.value == 123);
}

/** u_and_start_agree - Do a record's number and a bare start word take @word alike, to the same value? */
static int u_and_start_agree(const char *word)
{
	unsigned long long v = 0;
	WpeProcidStart s;
	int as_u = wpe_journal_u(word, &v) == 0;
	int as_start = wpe_procid_start_take(word, &s) == 0;

	if (as_u != as_start)
		return 0;
	return !as_u || (s.shape == 0 && s.value == v);
}

/* @scenario SC-procid-journal-one-decimal */
static void test_a_record_number_and_a_start_word_have_one_grammar(void)
{
	static const char *const words[] = {
		"0", "7", "00012", "4294967296", "18446744073709551609", "18446744073709551610", "18446744073709551615",
		"18446744073709551616", "18446744073709551620", "99999999999999999999", "184467440737095516150",
		"", "-1", "+1", " 1", "1 ", "1x", "0x10", NULL
	};
	unsigned long long v = 0;
	int i;

	for (i = 0; words[i]; i++)
		chk_true(words[i][0] ? words[i] : "(empty word)", u_and_start_agree(words[i]));
	chk("every number a record writes with %llu is read back, the largest too", wpe_journal_u("18446744073709551615", &v), 0);
	chk_true("whole", v == 18446744073709551615ULL);
	chk("one past it does not fit", wpe_journal_u("18446744073709551616", &v), -1);
}

/** older_text - A record head by an editor that has no shape: owner @pid, the bare start @start, no boot. */
static void older_text(char *out, size_t n, unsigned long long pid, unsigned long long start)
{
	snprintf(out, n, "XWPE-JOURNAL room 1\nowner %llu %llu %%\n", pid, start);
}

/* @scenario SC-procid-journal-older-record */
static void test_a_record_older_than_the_reader_is_judged_by_its_pid(void)
{
	char text[TEXT_MAX];
	WpeProcidStart me;
	unsigned long long word = OLDER_START_WORD;
	int compared_here = PROCID_EXPECT_START && PROCID_EXPECT_SHAPE == '\0';

	wpe_procid_own_start(&me);
	if (word == me.value)
		word++;
	older_text(text, sizeof text, (unsigned long long)getpid(), word);
	chk("a bare start is compared only where this system's start is a bare number", wpe_journal_text_alive(text), !compared_here);
	older_text(text, sizeof text, NO_SUCH_PID, word);
	chk("and a pid that is gone is not alive whatever the start", wpe_journal_text_alive(text), 0);
}

/* @scenario SC-procid-journal-unknown-start */
static void test_an_unknown_start_leaves_the_pid_to_decide(void)
{
	WpeProcidStart me, other;
	char boot[WPE_JOURNAL_BOOT_MAX];

	wpe_procid_own_start(&me);
	wpe_procid_boot(boot, sizeof boot);
	other = me;
	other.value += OTHER_START_STEP;
	chk("another start is another process where the system gives one", wpe_journal_owner_alive((unsigned long long)getpid(), &other, boot), !PROCID_EXPECT_START);
	arm(PROCID_SEAM_START);
	chk("a start the system cannot give now is not a difference: the pid decides", wpe_journal_owner_alive((unsigned long long)getpid(), &other, boot), 1);
	chk("a pid that is gone is gone all the same", wpe_journal_owner_alive(NO_SUCH_PID, &other, boot), 0);
	arm(NULL);
}

enum { PID_GONE, PID_THIS, PID_LIVE_OTHER, PID_UNREAPED, PID_KINDS };
enum { START_ZERO, START_SAME, START_OTHER, START_OTHER_SHAPE, START_KINDS };
enum { BOOT_EMPTY, BOOT_NONE, BOOT_SAME, BOOT_OTHER, BOOT_KINDS };

/** is_id - Is @word a boot id, not "" and not the word of a system that has none? */
static int is_id(const char *word)
{
	return word[0] != '\0' && strcmp(word, WPE_PROCID_NO_BOOT) != 0;
}

/** shape_apart_from - A shape letter that is not @shape. */
static char shape_apart_from(char shape)
{
	return shape == '\0' ? 'f' : '\0';
}

/** table_alive - What the rule of liveness answers for these facts, written from the rule and not from the product:
    another boot (two real ids that differ) is not alive; a pid that is gone is not; one that ended and that nobody
    waited for is not, where the system says so; two starts of one shape that differ are not; everything unknown leaves
    the others to decide. */
static int table_alive(int pid_kind, const WpeProcidStart *recorded, int start_known_now, const WpeProcidStart *real,
                       const char *rec_boot, const char *now_boot)
{
	if (is_id(rec_boot) && is_id(now_boot) && strcmp(rec_boot, now_boot) != 0)
		return 0;
	if (pid_kind == PID_GONE)
		return 0;
	if (pid_kind == PID_UNREAPED && start_known_now)
		return 0;
	if (recorded->value != 0 && start_known_now && real->value != 0 && recorded->shape == real->shape &&
	    recorded->value != real->value)
		return 0;
	return 1;
}

/** recorded_start - The start a record of kind @kind holds for a process whose real start is @real. */
static WpeProcidStart recorded_start(int kind, const WpeProcidStart *real)
{
	WpeProcidStart s = *real;

	if (kind == START_ZERO)
		s.value = 0;
	if (kind == START_OTHER)
		s.value = real->value + OTHER_START_STEP;
	if (kind == START_OTHER_SHAPE) {      /* another number too: read as digits alone it would be another process */
		s.shape = shape_apart_from(real->shape);
		s.value = real->value + OTHER_START_STEP;
	}
	return s;
}

/** recorded_boot - The boot word a record of kind @kind holds on a system whose boot word is @real. */
static const char *recorded_boot(int kind, const char *real)
{
	if (kind == BOOT_EMPTY)
		return "";
	if (kind == BOOT_NONE)
		return WPE_PROCID_NO_BOOT;
	if (kind == BOOT_SAME)
		return real;
	return "an-id-of-another-boot";
}

/** live_other - Start a process that waits for @fd to close; its pid, or -1. */
static pid_t live_other(int fd[2])
{
	pid_t pid;
	char c;

	if (pipe(fd) != 0)
		return -1;
	pid = fork();
	if (pid == 0) {
		close(fd[1]);
		if (read(fd[0], &c, 1) < 0)
			_exit(1);
		_exit(0);
	}
	close(fd[0]);
	return pid;
}

/** unreaped_child - A process that has ended and that nobody has waited for; its pid, or -1. */
static pid_t unreaped_child(void)
{
	siginfo_t si;
	pid_t pid = fork();

	if (pid == 0)
		_exit(0);
	if (pid > 0 && waitid(P_PID, (id_t)pid, &si, WEXITED | WNOWAIT) != 0)
		return -1;
	return pid;
}

/** pid_of_kind - The pid of kind @kind: none that exists, this process, or @others' own of that kind. */
static unsigned long long pid_of_kind(int kind, const pid_t *others)
{
	if (kind == PID_GONE)
		return NO_SUCH_PID;
	if (kind == PID_THIS)
		return (unsigned long long)getpid();
	return (unsigned long long)others[kind];
}

/** one_combination - Ask the product and the table about one set of facts; say when they differ. */
static void one_combination(int pid_kind, int start_kind, int start_unknown, int boot_kind, int boot_unknown,
                            const WpeProcidStart *real, const char *real_boot, const pid_t *others)
{
	char what[160];
	WpeProcidStart rec = recorded_start(start_kind, real);
	const char *rec_boot = recorded_boot(boot_kind, real_boot);
	const char *now_boot = boot_unknown ? "" : real_boot;
	int want = table_alive(pid_kind, &rec, !start_unknown && PROCID_EXPECT_START, real, rec_boot, now_boot);
	int got;

	if (start_unknown && boot_unknown)
		arm(PROCID_SEAM_START "," PROCID_SEAM_BOOT);
	else if (start_unknown)
		arm(PROCID_SEAM_START);
	else if (boot_unknown)
		arm(PROCID_SEAM_BOOT);
	else
		arm(NULL);
	got = wpe_journal_owner_alive(pid_of_kind(pid_kind, others), &rec, rec_boot);
	snprintf(what, sizeof what, "liveness: pid %d, recorded start %d, start now %s, recorded boot '%s', boot now %s",
	         pid_kind, start_kind, start_unknown ? "unknown" : "known", rec_boot, boot_unknown ? "unknown" : "known");
	chk(what, got, want);
}

/* @scenario SC-procid-journal-combinations */
static void test_liveness_is_the_table_for_every_combination(void)
{
	WpeProcidStart real[PID_KINDS];
	WpeProcid p;
	char real_boot[WPE_JOURNAL_BOOT_MAX];
	int fd[2], pk, sk, su, bk, bu;
	pid_t other = live_other(fd), ended = unreaped_child();
	const pid_t others[PID_KINDS] = { [PID_LIVE_OTHER] = other, [PID_UNREAPED] = ended };

	chk_true("a second process is running", other > 0);
	chk_true("a third has ended and nobody has waited for it", ended > 0);
	if (other <= 0 || ended <= 0)
		return;
	wpe_procid_own_start(&real[PID_THIS]);
	real[PID_GONE] = real[PID_THIS];
	wpe_procid_read((long)other, &p);
	real[PID_LIVE_OTHER] = p.start;
	wpe_procid_read((long)ended, &p);
	real[PID_UNREAPED] = p.start;
	chk("the system says that the third has ended", p.state, PROCID_EXPECT_START ? WPE_PROCID_ENDED : WPE_PROCID_UNKNOWN);
	wpe_procid_boot(real_boot, sizeof real_boot);
	for (pk = 0; pk < PID_KINDS; pk++)
		for (sk = 0; sk < START_KINDS; sk++)
			for (su = 0; su < 2; su++)
				for (bk = 0; bk < BOOT_KINDS; bk++)
					for (bu = 0; bu < 2; bu++)
						one_combination(pk, sk, su, bk, bu, &real[pk], real_boot, others);
	arm(NULL);
	close(fd[1]);
	chk_true("the third was still there to be waited for", test_wait_child(ended, CHILD_END_MS) != -1);
	chk_true("the second process ended when its pipe closed", test_wait_child(other, CHILD_END_MS) != -1);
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

static void make_side(const char *record, const char *leaf, const char *text);

/* A writer that ended and that nobody waited for keeps its number in the table and writes no more. */
static void test_what_a_writer_left_that_ended_unwaited_is_removed(void)
{
	char half[64], record[64], side[64], path[WPE_PATH_SIZE];
	pid_t ended = unreaped_child();

	chk_true("a child has ended and nobody has waited for it", ended > 0);
	snprintf(half, sizeof half, "t-%ld-1.tmp", (long)ended);
	snprintf(record, sizeof record, "t-%ld-2", (long)ended);
	snprintf(side, sizeof side, "%s.d", record);
	put(half, "half");
	make_side(record, "0", "x");
	run_replay();
	snprintf(path, sizeof path, "%s", side);
	chk_true("the temporary file of a writer that ended unwaited is removed", !exists(half));
	chk_true("and its side folder with no record", !exists(path));
	chk_true("the record itself never was there", !exists(record));
	chk_true("the writer is reaped", ended > 0 && test_wait_child(ended, CHILD_END_MS) != -1);
}

/* @scenario SC-ai-contain-d185-journal-namespace-name */
static void test_a_name_with_a_pid_namespace_is_written_and_read_by_one_owner(void)
{
	char name[64], tag[WPE_JOURNAL_TAG_MAX], dead[256], text[TEXT_MAX], other[64];
	long long pid = 0;

	chk("the old form is written", wpe_journal_name_put("j-", 4242, "", 7, name, sizeof name), 0);
	chk_true("as it always was", strcmp(name, "j-4242-7") == 0);
	chk_true("and read", wpe_journal_name_take(name, &pid, tag, sizeof tag) == 1 && pid == 4242 && tag[0] == '\0');
	chk("the form with a namespace is written", wpe_journal_name_put("j-", 4242, "4026532001", 7, name, sizeof name), 0);
	chk_true("it carries the tag after the pid", strcmp(name, "j-4242.4026532001-7") == 0);
	chk_true("and is read, with the tag", wpe_journal_name_take(name, &pid, tag, sizeof tag) == 1 && pid == 4242
	         && strcmp(tag, "4026532001") == 0);
	chk_true("a tag that is not digits is no name", wpe_journal_name_take("j-1.ab-2", &pid, tag, sizeof tag) == 0);
	chk_true("nor a tag with no number after it", wpe_journal_name_take("j-1.40-", &pid, tag, sizeof tag) == 0);
	owner_dead(dead, sizeof dead);
	chk("a kind is registered", wpe_journal_kind("test", on_replay), 0);
	record(text, sizeof text, "test", dead);
	chk("the name of a record of the dead is made", wpe_journal_name_put("t-", (long)NO_SUCH_PID, "4026532001", 1, name, sizeof name), 0);
	put(name, text);
	run_replay();
	chk("a record named with a namespace is replayed", replayed, 1);
	chk_true("and removed", !exists(name));
	chk("the name of a half written file of another namespace", wpe_journal_name_put("t-", (long)NO_SUCH_PID, "4026532001", 2, other, sizeof other), 0);
	strncat(other, ".tmp", sizeof other - strlen(other) - 1);
	put(other, "half");
	run_replay();
	chk_true("its pid says nothing here: it is left", exists(other));
	remove_record(other);
}

/** The side folder of a host editor that lives, seen from a pid namespace of its own: what the child of the row does. */
static void other_table_child(const char *side, pid_t host_pid)
{
	char name[64];
	pid_t inner;

#ifdef CLONE_NEWPID
	if (unshare(CLONE_NEWUSER | CLONE_NEWPID) != 0)
		_exit(77);
#else
	_exit(77);                     /* no pid namespace to look from: the row is skipped */
#endif
	inner = fork();
	if (inner != 0) {
		int st = test_wait_child(inner, CHILD_END_MS);
		_exit(st != -1 && WIFEXITED(st) ? WEXITSTATUS(st) : 1);
	}
	snprintf(name, sizeof name, "t-%ld-7.d", (long)host_pid);
	(void)side;
	wpe_journal_replay_all(base, on_say, NULL);
	_exit(exists(name) ? 0 : 2);
}

/* @scenario SC-ai-contain-d185-journal-namespace-name */
static void test_a_side_folder_of_an_editor_of_the_first_table_is_left_by_an_editor_of_another(void)
{
	char name[64], path[PATH_MAX];
	pid_t kid, host = getpid();
	int st;

	snprintf(name, sizeof name, "t-%ld-7.d", (long)host);
	snprintf(path, sizeof path, "%s/%s", base, name);
	if (mkdir(path, 0700) != 0) {
		chk("the side folder is made", -1, 0);
		return;
	}
	fflush(NULL);
	kid = fork();
	if (kid == 0)
		other_table_child(name, host);
	st = test_wait_child(kid, CHILD_END_MS);
	if (st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 77) {
		printf("SKIP: a pid namespace cannot be made here\n");
	} else {
		chk("the side folder of a living editor of the host stays when an editor of another pid table walks", st != -1 && WIFEXITED(st) ? WEXITSTATUS(st) : -1, 0);
	}
	rmdir(path);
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
	unsigned long long pid;
	WpeProcidStart start;

	wpe_procid_own_start(&start);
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

/* @scenario SC-ai-contain-d185-journal-replay */
static void test_a_record_that_cannot_be_opened_is_kept_and_an_empty_one_goes(void)
{
	char dead[256], text[TEXT_MAX], path[PATH_MAX];

	owner_dead(dead, sizeof dead);
	record(text, sizeof text, "test", dead);
	put("k-1-1", text);
	snprintf(path, sizeof path, "%s/k-1-1", base);
	if (getuid() != 0) {
		chk("the record of an editor that is gone is given no permission", chmod(path, 0), 0);
		run_replay();
		chk("a record that cannot be opened is not replayed", replayed, 0);
		chk_true("it is kept, for it may be readable again", exists("k-1-1"));
		chk_true("and the walk says it was kept", strstr(said, "was kept") != NULL);
		chmod(path, 0600);
	}
	run_replay();
	chk("once it can be read it is replayed", replayed, 1);
	chk_true("and removed", !exists("k-1-1"));
	put("k-2-1", "");
	run_replay();
	chk_true("a record that is read and is empty is removed", !exists("k-2-1"));
	put("k-3-1", "noise a cut write left\n");
	put("k-4-1", "XWPE-JOURNAL te");
	put("k-5-1", "XWPE-WATCH-JOURNAL");
	run_replay();
	chk_true("a file with no magic word names no folder and goes", !exists("k-3-1"));
	chk_true("one that begins with the magic word and is cut stays", exists("k-4-1"));
	chk_true("and so does one that begins with the older head's name", exists("k-5-1"));
	remove("k-4-1");
	remove("k-5-1");
}

/* @scenario SC-ai-contain-d185-journal-write-read */
static void test_a_record_written_without_a_flush_is_whole_and_replaces_the_old_one(void)
{
	char path[PATH_MAX], *text = NULL;
	const char *why = "";
	size_t len = 0;

	snprintf(path, sizeof path, "%s/j-unflushed", base);
	chk("a record is written without the flush", wpe_journal_write_unflushed(path, "abc\n", 4), 0);
	chk("and read back", wpe_journal_read(path, &text, &len, &why), 0);
	chk_true("with its bytes", text && len == 4 && memcmp(text, "abc\n", 4) == 0);
	free(text);
	chk("a second one replaces it", wpe_journal_write_unflushed(path, "defg\n", 5), 0);
	chk("and is read back", wpe_journal_read(path, &text, &len, &why), 0);
	chk_true("whole", text && len == 5 && memcmp(text, "defg\n", 5) == 0);
	free(text);
}

/** Is the record's text this one? */
static int record_holds(const char *path, const char *want)
{
	char *text = NULL;
	const char *why = "";
	size_t len = 0;
	int same = wpe_journal_read(path, &text, &len, &why) == 0 && len == strlen(want) && memcmp(text, want, len) == 0;

	free(text);
	return same;
}

/* @scenario SC-ai-open-run-U09 */
static void test_lines_are_added_whole_or_not_at_all_and_only_to_the_users_own_record(void)
{
	char path[PATH_MAX], other[PATH_MAX], big[4096];
	struct rlimit was, small;

	snprintf(path, sizeof path, "%s/j-grows", base);
	snprintf(other, sizeof other, "%s/j-grows-too", base);
	chk("a record that is not there is not made", wpe_journal_add(path, "one\n", 4, 0), -1);
	chk_true("and nothing is there", access(path, F_OK) != 0);
	chk("the record", wpe_journal_write_whole(path, "head\n", 5), 0);
	chk("a line", wpe_journal_add(path, "one\n", 4, 0), 0);
	chk("two lines, on the disk at once", wpe_journal_add(path, "two\nthree\n", 10, 1), 0);
	chk_true("they stand behind it", record_holds(path, "head\none\ntwo\nthree\n"));
	chk("a text with no line break at its end is refused", wpe_journal_add(path, "cut", 3, 0), -1);
	chk("nothing is refused too", wpe_journal_add(path, "", 0, 0), -1);

	memset(big, 'x', sizeof big);
	big[sizeof big - 1] = '\n';
	signal(SIGXFSZ, SIG_IGN);                      /* a file that may not grow stands for a disk that is full */
	getrlimit(RLIMIT_FSIZE, &was);
	small = was;
	small.rlim_cur = 1000;
	setrlimit(RLIMIT_FSIZE, &small);
	chk("a line that does not fit on the disk", wpe_journal_add(path, big, sizeof big, 0), -1);
	setrlimit(RLIMIT_FSIZE, &was);
	chk_true("leaves the record as it was", record_holds(path, "head\none\ntwo\nthree\n"));
	chk("and the next line stands behind it", wpe_journal_add(path, "four\n", 5, 0), 0);
	chk_true("whole", record_holds(path, "head\none\ntwo\nthree\nfour\n"));

	chk("a second name for it", link(path, other), 0);
	chk("a record with two names is not written into", wpe_journal_add(path, "x\n", 2, 0), -1);
	unlink(other);
	chk("a link to it", symlink(path, other), 0);
	chk("nor one through a link", wpe_journal_add(other, "x\n", 2, 0), -1);
	unlink(other);
	chmod(path, 0622);
	chk("nor one that others can write", wpe_journal_add(path, "x\n", 2, 0), -1);
	chmod(path, 0600);
	chk_true("none of them left anything", record_holds(path, "head\none\ntwo\nthree\nfour\n"));
}

/* @scenario SC-ai-open-run-U10 */
static void test_a_program_is_known_again_by_its_word_and_no_other_is(void)
{
	char word[WPE_JOURNAL_OWNER_MAX], other[WPE_JOURNAL_OWNER_MAX], *at;
	pid_t child = fork();

	if (child == 0) {
		pause();
		_exit(0);
	}
	chk("the word of a program that runs", wpe_journal_program_put((long)child, word, sizeof word), 0);
	chk("it is that one", wpe_journal_program_alive((long)child, word), 1);
	chk("no pid", wpe_journal_program_alive(0, word), 0);
	chk("a word that is none", wpe_journal_program_alive((long)child, "12"), 0);
	chk("nothing at all", wpe_journal_program_alive((long)child, ""), 0);
	chk("too little room for the word", wpe_journal_program_put((long)child, other, 3), -1);
#ifdef __linux__
	chk("another program's word", wpe_journal_program_put((long)getpid(), other, sizeof other), 0);
	chk("is not the child's", strcmp(word, other) != 0 && wpe_journal_program_alive((long)child, other) == 0, 1);
	snprintf(other, sizeof other, "%s", word);
	at = strchr(other, '@');
	if (at && at[1])
		at[1] = at[1] == '0' ? '1' : '0';
	chk("nor is one of another boot", wpe_journal_program_alive((long)child, other), 0);
#else
	(void)at;
#endif
	kill(child, SIGKILL);
	waitpid(child, NULL, 0);
	chk("and when it has ended", wpe_journal_program_alive((long)child, word), 0);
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
	test_the_start_word_off_linux_is_not_a_plain_number();
	test_a_record_number_and_a_start_word_have_one_grammar();
	test_a_record_older_than_the_reader_is_judged_by_its_pid();
	test_an_unknown_start_leaves_the_pid_to_decide();
	test_liveness_is_the_table_for_every_combination();
	test_a_word_survives_what_a_line_cannot_hold();
	test_a_folder_is_replayed_by_kind_and_liveness();
	test_the_temporary_file_of_a_cut_write_is_removed_only_when_its_editor_is_gone();
	test_what_a_writer_left_that_ended_unwaited_is_removed();
	test_a_name_with_a_pid_namespace_is_written_and_read_by_one_owner();
	test_a_side_folder_of_an_editor_of_the_first_table_is_left_by_an_editor_of_another();
	test_the_head_the_watch_wrote_before_the_records_shared_one_is_still_read();
	test_a_replay_that_asks_to_keep_its_record_is_called_again_by_the_next_walk();
	test_a_side_folder_is_never_read_as_a_record();
	test_a_record_that_cannot_be_opened_is_kept_and_an_empty_one_goes();
	test_a_record_written_without_a_flush_is_whole_and_replaces_the_old_one();
	test_lines_are_added_whole_or_not_at_all_and_only_to_the_users_own_record();
	test_a_program_is_known_again_by_its_word_and_no_other_is();
	nftw(base, rm_one, 16, FTW_DEPTH | FTW_PHYS);
	if (fails)
		printf("%d FAILED\n", fails);
	else
		printf("all passed\n");
	return fails ? 1 : 0;
}
