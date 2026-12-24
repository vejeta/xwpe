/* test_ai_instr.c -- unit test for the record of the project instruction files (we_ai_instr.c).
 *
 * The first session in a folder only records; a later one tells which files differ, once.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "../edit.h"
#include "../we_ai_instr.h"
#include "../we_testseam.h"
#include "test_watchdog.h"

#define WATCHDOG_S 30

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

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static void chk_true(const char *what, int cond)
{
	chk(what, cond != 0, 1);
}

static char base[256], state[300], work[300];

/** put - Write @text into the file @name of the work folder (an empty @text leaves nothing: the file is removed). */
static void put(const char *name, const char *text)
{
	char path[400];
	FILE *fp;

	snprintf(path, sizeof path, "%s/%s", work, name);
	if (!text) {
		unlink(path);
		return;
	}
	fp = fopen(path, "w");
	if (!fp) {
		printf("FAIL: open %s: %s\n", path, strerror(errno));
		fails++;
		return;
	}
	fputs(text, fp);
	fclose(fp);
}

static const char *const NAMES[] = { ".xwpe-ai.md", "AGENTS.md", "CLAUDE.md", "QWEN.md" };
#define NNAMES (sizeof NAMES / sizeof NAMES[0])

/* @scenario SC-ai-sandbox-instr-unit */
static void test_a_change_is_told_once_and_the_first_session_only_records(void)
{
	char told[WPE_AI_INSTR_NAMES_MAX];

	put("AGENTS.md", "one\n");
	chk("the first session in a folder tells nothing", wpe_ai_instr_changed(state, work, NAMES, NNAMES, told, sizeof told), 0);
	chk("the same files tell nothing", wpe_ai_instr_changed(state, work, NAMES, NNAMES, told, sizeof told), 0);
	put("AGENTS.md", "two\n");
	chk("a changed file is told", wpe_ai_instr_changed(state, work, NAMES, NNAMES, told, sizeof told), 1);
	chk_true("by name", strcmp(told, "AGENTS.md") == 0);
	chk("and only once", wpe_ai_instr_changed(state, work, NAMES, NNAMES, told, sizeof told), 0);
	put("CLAUDE.md", "new\n");
	put("AGENTS.md", NULL);
	chk("a file that appeared and one that went are both told", wpe_ai_instr_changed(state, work, NAMES, NNAMES, told, sizeof told), 1);
	chk_true("a new one by name, a gone one after it", strcmp(told, "CLAUDE.md; removed: AGENTS.md") == 0);
	put("CLAUDE.md", NULL);
	chk("a file that went and nothing else is told", wpe_ai_instr_changed(state, work, NAMES, NNAMES, told, sizeof told), 1);
	chk_true("as removed", strcmp(told, "removed: CLAUDE.md") == 0);
	chk("no state folder is a silent -1", wpe_ai_instr_changed("", work, NAMES, NNAMES, told, sizeof told), -1);
}

int main(void)
{
	char tmpl[] = "/var/tmp/xwpe-instr-XXXXXX";

	test_watchdog_case("test_ai_instr (the record of the instruction files): a step never finished", WATCHDOG_S);
	if (!mkdtemp(tmpl)) {
		printf("FAIL: mkdtemp: %s\n", strerror(errno));
		return 1;
	}
	snprintf(base, sizeof base, "%s", tmpl);
	snprintf(state, sizeof state, "%s/state", base);
	snprintf(work, sizeof work, "%s/work", base);
	if (mkdir(state, 0700) != 0 || mkdir(work, 0700) != 0) {
		printf("FAIL: mkdir: %s\n", strerror(errno));
		return 1;
	}
	test_a_change_is_told_once_and_the_first_session_only_records();
	if (fails)
		printf("%d failure(s)\n", fails);
	else
		printf("all rows passed\n");
	return fails ? 1 : 0;
}
