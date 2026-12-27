/* test_ai_openrun.c -- unit test for the file of an open run (we_ai_openrun.c).
 *
 * What goes wrong if it breaks: an editor that was ended in the middle of the assistant's work leaves nothing
 * the next one can make a review of; or, worse, a text of the user's is taken for the run's and a revert puts
 * an older one over it.  The rows write the file as the editor does, cut it, spoil it and read it back.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_ai_ckrec.h"
#include "../we_ai_openrun.h"
#include "linebuf.h"

#define ROOT  "/ws"
#define LINK  "/home/me/ws"            /* the name the workspace was opened by */
#define SHA_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define SHA_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define REF   "0123456789abcdef0123456789abcdef01234567"
#define TEXT_MAX 20000

static int fails, rows;

static void chk(const char *row, int ok)
{
 rows++;
 if (ok) return;
 fails++;
 printf("FAIL: %s\n", row);
}

static WpeCkRecord *new_record(void)
{
 WpeCkAsk ask;
 memset(&ask, 0, sizeof ask);
 return wpe_ckrec_new(&ask);
}

static WpeSeen look(long long dev, long long ino, long long birth)
{
 WpeSeen s;
 memset(&s, 0, sizeof s);
 s.known = 1;
 s.seen_kind = 0040000;
 s.seen_dev = (dev_t)dev;
 s.seen_ino = (ino_t)ino;
 s.seen_has_birth = birth != 0;
 s.seen_birth.tv_sec = (time_t)birth;
 return s;
}

/** The file of a run that has begun: a git checkpoint, one name held with a copy, one listed. */
static char *begun(int git)
{
 WpeCkRecord *r = new_record();
 WpeOpenRun o;
 WpeSeen s = look(5, 11, 0);
 char *text;
 memset(&o, 0, sizeof o);
 o.root = (char *)ROOT;
 o.as = (char *)LINK;
 o.folder = look(5, 10, 99);
 if (git) {
  o.ref = (char *)REF;
  o.alternate = (char *)"/ws/.git/objects";
 }
 wpe_ckrec_then_image(r, ROOT "/held.c", 0, &s, NULL);
 text = wpe_openrun_text(&o, r);
 wpe_ckrec_free(r);
 return text;
}

/** Put lines behind the file's text, into one buffer. */
static void behind(char *out, const char *text, const char *const *line, int n)
{
 int i;
 snprintf(out, TEXT_MAX, "%s", text);
 for (i = 0; i < n; i++) strncat(out, line[i], TEXT_MAX - strlen(out) - 1);
}

static WpeOpenRunRead read_text(WpeOpenRun *o, const char *text)
{
 WpeCkRecord *r = new_record();
 WpeOpenRunRead got = wpe_openrun_read(o, text, ROOT, r);
 wpe_ckrec_free(r);
 return got;
}

/* @scenario SC-ai-open-run-U05: what is written is read back, and the last line about a file counts. */
static void row_written_and_read(void)
{
 static char all[TEXT_MAX];
 char *text = begun(1), *copies = begun(0);
 char *line[8];
 WpeCkRecord *r = new_record();
 WpeOpenRun o;
 int i;
 line[0] = wpe_openrun_line(WPE_OPENRUN_WROTE, ROOT "/a b\nc.c", SHA_A);
 line[1] = wpe_openrun_line(WPE_OPENRUN_WROTE, ROOT "/his.c", SHA_A);
 line[2] = wpe_openrun_line(WPE_OPENRUN_SAVED, ROOT "/his.c", SHA_B);
 line[3] = wpe_openrun_line(WPE_OPENRUN_SAVED, ROOT "/again.c", SHA_A);
 line[4] = wpe_openrun_line(WPE_OPENRUN_WROTE, ROOT "/again.c", SHA_B);
 line[5] = wpe_openrun_line(WPE_OPENRUN_KEPT, ROOT "/again.c", SHA_B);
 line[6] = wpe_openrun_line_engine(4711, "l:99");
 line[7] = strdup("e 1 0 0 0 0 0 0 -1 0 0 0 0 \\e - - " LINK "/later.c\n");
 behind(all, text, (const char *const *)line, 8);
 chk("read: a whole file", wpe_openrun_read(&o, all, ROOT, r) == WPE_OPENRUN_READ);
 chk("read: the commit", o.ref && strcmp(o.ref, REF) == 0 && strcmp(o.alternate, "/ws/.git/objects") == 0);
 chk("read: the folder's look", o.folder.seen_ino == 10 && o.folder.seen_birth.tv_sec == 99);
 chk("read: a text the run left, with a blank and a line break in the name", wpe_openrun_is_the_runs(&o, ROOT "/a b\nc.c", SHA_A));
 chk("read: another text there is not the run's", !wpe_openrun_is_the_runs(&o, ROOT "/a b\nc.c", SHA_B));
 chk("read: his save ends what the run left", !wpe_openrun_is_the_runs(&o, ROOT "/his.c", SHA_A));
 chk("read: and is not the run's itself", !wpe_openrun_is_the_runs(&o, ROOT "/his.c", SHA_B));
 chk("read: the run wrote again after his save", wpe_openrun_is_the_runs(&o, ROOT "/again.c", SHA_B));
 chk("read: his yes", wpe_openrun_is_kept(&o, ROOT "/again.c", SHA_B) && !wpe_openrun_is_kept(&o, ROOT "/again.c", SHA_A));
 chk("read: a file nobody spoke of", !wpe_openrun_is_the_runs(&o, ROOT "/x.c", SHA_A) && !wpe_openrun_is_kept(&o, ROOT "/x.c", SHA_A));
 chk("read: the engine", o.engine == 4711 && strcmp(o.engine_start, "l:99") == 0);
 wpe_openrun_free(&o);
 for (i = 0; i < 8; i++) free(line[i]);
 line[0] = wpe_openrun_line_engine(4711, "l:99");
 line[1] = wpe_openrun_line_engine(0, NULL);
 behind(all, copies, (const char *const *)line, 2);
 chk("read: a checkpoint of copies", read_text(&o, all) == WPE_OPENRUN_READ && !o.ref);
 chk("read: the engine has ended", o.engine == 0 && !o.engine_start);
 wpe_openrun_free(&o);
 free(line[0]);
 free(line[1]);
 free(text);
 free(copies);
 wpe_ckrec_free(r);
}

/* @scenario SC-ai-open-run-U06: the power goes at any byte: a cut last line is dropped, a cut head is no open run. */
static void row_cut_anywhere(void)
{
 static char all[TEXT_MAX];
 char *text = begun(1), *line = wpe_openrun_line(WPE_OPENRUN_WROTE, ROOT "/a.c", SHA_A), *one[2];
 size_t head = strlen(text), n, whole;
 int wrong = 0;
 WpeOpenRun o;
 one[0] = one[1] = line;
 behind(all, text, (const char *const *)one, 2);
 whole = strlen(all);
 for (n = 0; n <= whole; n++) {
  char *cut = strdup(all);
  WpeOpenRunRead got;
  cut[n] = '\0';
  got = read_text(&o, cut);
  if (n < head) wrong += got != WPE_OPENRUN_UNREADABLE;
  else wrong += got != WPE_OPENRUN_READ || wpe_openrun_is_the_runs(&o, ROOT "/a.c", SHA_A) != (n >= head + strlen(line));
  wpe_openrun_free(&o);
  free(cut);
 }
 chk("cut: every length of the file", wrong == 0);
 free(line);
 free(text);
}

/* @scenario SC-ai-open-run-U07: another version, another folder, and a text somebody else wrote. */
static void row_foreign_text(void)
{
 static const char *const bad[] = { "w " SHA_A " /etc/passwd\n", "w " SHA_A " /ws/../etc/passwd\n", "w abc /ws/a.c\n",
  "w \\e /ws/a.c\n", "w " SHA_A "\n", "p -1 l:9\n", "p 12 \\e\n", "p 0 l:9\n", "p 99999999999 l:9\n", "\n", "?\n", "=\n",
  "g " REF " /ws/.git/objects\n" };
 static char all[TEXT_MAX];
 char *text = begun(1), *spoiled;
 WpeOpenRun o;
 size_t i;
 for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
  behind(all, text, &bad[i], 1);
  chk(bad[i], read_text(&o, all) == WPE_OPENRUN_UNREADABLE);
  wpe_openrun_free(&o);
 }
 chk("foreign: nothing at all", read_text(&o, "") == WPE_OPENRUN_UNREADABLE);
 wpe_openrun_free(&o);
 chk("foreign: another version", read_text(&o, "xwpe open run 2\nq\n") == WPE_OPENRUN_OTHER_VERSION);
 wpe_openrun_free(&o);
 snprintf(all, sizeof all, "%s", text);
 spoiled = strstr(all, "r /ws ");
 if (spoiled) memcpy(spoiled, "r /wt ", 6);
 chk("foreign: another folder", spoiled && read_text(&o, all) == WPE_OPENRUN_OTHER_FOLDER);
 wpe_openrun_free(&o);
 snprintf(all, sizeof all, "%s", text);
 spoiled = strstr(all, REF);
 if (spoiled) *spoiled = '-';
 chk("foreign: a commit's name that would be an option", spoiled && read_text(&o, all) == WPE_OPENRUN_UNREADABLE);
 wpe_openrun_free(&o);
 snprintf(all, sizeof all, "%s", text);
 spoiled = strstr(all, "\nl ");
 if (spoiled) spoiled[3]++;
 chk("foreign: one line of the record missing", spoiled && read_text(&o, all) == WPE_OPENRUN_UNREADABLE);
 wpe_openrun_free(&o);
 free(text);
}

/* @scenario SC-ai-open-run-U08: the same folder under another device number, and folders that are not it. */
static void row_the_same_folder(void)
{
 WpeOpenRun o;
 WpeCkRecord *r = new_record();
 WpeSeen same = look(5, 10, 99), moved = look(8, 10, 99), other = look(5, 12, 99), made = look(8, 10, 100),
         old = look(8, 10, 0), none;
 memset(&o, 0, sizeof o);
 memset(&none, 0, sizeof none);
 o.folder = look(5, 10, 99);
 chk("folder: as it was", wpe_openrun_same_folder(&o, &same, r));
 chk("folder: another inode", !wpe_openrun_same_folder(&o, &other, r));
 chk("folder: born at another time", !wpe_openrun_same_folder(&o, &made, r));
 chk("folder: gone", !wpe_openrun_same_folder(&o, &none, r));
 chk("folder: still on its old number", o.folder.seen_dev == 5);
 chk("folder: another number for its disk", wpe_openrun_same_folder(&o, &moved, r) && o.folder.seen_dev == 8);
 o.folder = look(5, 10, 0);
 chk("folder: a system that gives no birth", wpe_openrun_same_folder(&o, &old, r));
 wpe_ckrec_free(r);
}

/* @scenario SC-ai-open-run-U13: a text he saved, seen again by the look at a turn's end, is still his; what the run
   writes over it is the run's. */
static void row_a_save_stays_his(void)
{
 static char all[TEXT_MAX];
 char *text = begun(1);
 char *line[3];
 WpeOpenRun o;
 int i;
 line[0] = wpe_openrun_line(WPE_OPENRUN_SAVED, ROOT "/his.c", SHA_A);
 line[1] = wpe_openrun_line(WPE_OPENRUN_WROTE, ROOT "/his.c", SHA_A);
 line[2] = wpe_openrun_line(WPE_OPENRUN_WROTE, ROOT "/his.c", SHA_B);
 behind(all, text, (const char *const *)line, 2);
 chk("his save: read", read_text(&o, all) == WPE_OPENRUN_READ);
 chk("his save: a look does not make it the run's", !wpe_openrun_is_the_runs(&o, ROOT "/his.c", SHA_A));
 wpe_openrun_free(&o);
 behind(all, text, (const char *const *)line, 3);
 chk("his save: the run wrote over it", read_text(&o, all) == WPE_OPENRUN_READ && wpe_openrun_is_the_runs(&o, ROOT "/his.c", SHA_B));
 wpe_openrun_free(&o);
 for (i = 0; i < 3; i++) free(line[i]);
 free(text);
}

/* @scenario SC-ai-open-run-U14: a checkpoint taken while an engine lives names it at once. */
static void row_the_engine_from_the_start(void)
{
 WpeCkRecord *r = new_record();
 WpeOpenRun o, back;
 char *text;
 memset(&o, 0, sizeof o);
 o.root = o.as = (char *)ROOT;
 o.folder = look(5, 10, 99);
 o.engine = 4711;
 o.engine_start = (char *)"l:99";
 text = wpe_openrun_text(&o, r);
 chk("engine: read", text && read_text(&back, text) == WPE_OPENRUN_READ);
 chk("engine: named in the first text", back.engine == 4711 && back.engine_start && strcmp(back.engine_start, "l:99") == 0);
 wpe_openrun_free(&back);
 wpe_ckrec_free(r);
 free(text);
}

/* @scenario SC-ai-open-run-U17: at rest the kept list tells all; a write of the run or the next turn ends that. */
static void row_the_run_at_rest(void)
{
 static char all[TEXT_MAX];
 char *text = begun(1);
 char *line[3];
 WpeOpenRun o;
 int i;
 line[0] = wpe_openrun_line_quiet(1);
 line[1] = wpe_openrun_line(WPE_OPENRUN_SAVED, ROOT "/his.c", SHA_A);
 line[2] = wpe_openrun_line(WPE_OPENRUN_WROTE, ROOT "/x.c", SHA_B);
 for (i = 0; i <= 3; i++) {
  behind(all, text, (const char *const *)line, i);
  chk("rest: after each line", read_text(&o, all) == WPE_OPENRUN_READ && o.quiet == (i == 1 || i == 2));
  wpe_openrun_free(&o);
 }
 free(line[2]);
 line[2] = wpe_openrun_line_quiet(0);
 behind(all, text, (const char *const *)line, 3);
 chk("rest: the next turn", read_text(&o, all) == WPE_OPENRUN_READ && !o.quiet);
 wpe_openrun_free(&o);
 free(line[2]);
 line[2] = wpe_openrun_line_quiet(WPE_OPENRUN_OVER);
 behind(all, text, (const char *const *)line, 3);
 chk("rest: the run is over", read_text(&o, all) == WPE_OPENRUN_READ && o.quiet == WPE_OPENRUN_OVER);
 wpe_openrun_free(&o);
 for (i = 0; i < 3; i++) free(line[i]);
 free(text);
}

#define MANY 80000

/* @scenario SC-ai-open-run-U15: a run that wrote very many files is read in one pass over its lines. */
static void row_very_many_files(void)
{
 char *text = begun(1), *all, *at, name[64];
 size_t room = strlen(text) + (size_t)MANY * 100;
 WpeOpenRun o;
 int i, right = 0;
 all = malloc(room);
 if (!all) { chk("many: memory", 0); free(text); return; }
 at = all + snprintf(all, room, "%s", text);
 for (i = 0; i < MANY; i++) at += snprintf(at, room - (size_t)(at - all), "w %s " ROOT "/f%d.c\n", i % 2 ? SHA_A : SHA_B, i);
 chk("many: read", read_text(&o, all) == WPE_OPENRUN_READ && o.n == MANY);
 for (i = 0; i < MANY; i++) {
  snprintf(name, sizeof name, ROOT "/f%d.c", i);
  right += wpe_openrun_is_the_runs(&o, name, i % 2 ? SHA_A : SHA_B) && !wpe_openrun_is_the_runs(&o, name, i % 2 ? SHA_B : SHA_A);
 }
 chk("many: each found by its name", right == MANY);
 wpe_openrun_free(&o);
 free(all);
 free(text);
}

/* @scenario SC-ai-open-run-U16: what steers git is read back whole or not at all. */
static void row_what_steers_git(void)
{
 WpeRunHashes h, back;
 WpeRunHash e;
 char *text;
 size_t cut, whole;
 int wrong = 0;
 wpe_runhash_init(&h);
 memset(&e, 0, sizeof e);
 e.path = (char *)"/home/me/.git config\n";
 e.cls = WPE_RUNHASH_STEERS;
 e.state = WPE_RUNHASH_FILE;
 e.size = 12;
 snprintf(e.hex, sizeof e.hex, "%s", SHA_A);
 chk("steer: added", wpe_runhash_add(&h, &e) == 0);
 e.path = (char *)ROOT "/.gitattributes";
 e.state = WPE_RUNHASH_ABSENT;
 e.size = 0;
 e.hex[0] = '\0';
 chk("steer: added, a file that is not there", wpe_runhash_add(&h, &e) == 0);
 text = wpe_openrun_steer_text(&h);
 chk("steer: read back", text && wpe_openrun_steer_read(&back, text) == 0 && back.n == 2);
 chk("steer: the same", back.n == 2 && wpe_runhash_judge(&h, &back.v[0]) == WPE_RUNHASH_SAME &&
     strcmp(back.v[0].hex, SHA_A) == 0 && back.v[1].state == WPE_RUNHASH_ABSENT);
 wpe_runhash_free(&back);
 whole = text ? strlen(text) : 0;
 for (cut = 0; cut < whole; cut++) {
  char *part = strndup(text, cut);
  wrong += !part || wpe_openrun_steer_read(&back, part) == 0;
  free(part);
 }
 chk("steer: a cut list is none", wrong == 0);
 chk("steer: a name that is no path", wpe_openrun_steer_read(&back, "xwpe open run steer 1\nh 1 0 0 \\e a.c\n=\n") != 0);
 wpe_runhash_free(&h);
 free(text);
}

int main(void)
{
 row_a_save_stays_his();
 row_the_engine_from_the_start();
 row_the_run_at_rest();
 row_very_many_files();
 row_what_steers_git();
 row_written_and_read();
 row_cut_anywhere();
 row_foreign_text();
 row_the_same_folder();
 printf("test_ai_openrun: %d checks, %d failed\n", rows, fails);
 return fails != 0;
}
