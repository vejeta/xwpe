/* test_ai_openrun.c -- unit test for the file of an open run (we_ai_openrun.c).
 *
 * What goes wrong if it breaks: an editor that was ended in the middle of the assistant's work leaves nothing
 * the next one can make a review of; or, worse, a text of the user's is taken for the run's and a revert puts
 * an older one over it.  The rows write the file as the editor does, cut it, spoil it and read it back.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_ai_ckrec.h"
#include "../we_ai_gone.h"
#include "../we_ai_openrun.h"
#include "../we_fmt.h"
#include "../we_platform.h"
#include "linebuf.h"
#include "testdir.h"

#define ROOT "/ws"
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
 chk("foreign: another version", read_text(&o, "xwpe open run 3\nq\n") == WPE_OPENRUN_OTHER_VERSION);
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
 chk("steer: the project was looked at whole", !back.cut);
 wpe_runhash_free(&back);
 free(text);
 h.cut = 1;
 text = wpe_openrun_steer_text(&h);
 chk("steer: a part was not looked at", text && wpe_openrun_steer_read(&back, text) == 0 && back.n == 2 && back.cut);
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

/* A boot, and a clock as a line about the run's work holds it, at the moment @sec. */
static WpeOpenRunClock clock_at(long sec, long long off_ms, const char *boot)
{
 WpeOpenRunClock c;

 memset(&c, 0, sizeof c);
 c.at.moment_at.tv_sec = (time_t)sec;
 c.off_ms = off_ms;
 snprintf(c.boot, sizeof c.boot, "%s", boot);
 return c;
}

/* The run's file with these lines about its work behind it, read into @o. */
static WpeOpenRunRead read_work(WpeOpenRun *o, const WpeOpenRunWork *kind, const WpeOpenRunClock *c, int n)
{
 static char all[TEXT_MAX];
 char *text = begun(1);
 WpeOpenRunRead got;
 int i;

 snprintf(all, sizeof all, "%s", text);
 for (i = 0; i < n; i++) {
  char *line = wpe_openrun_line_work(kind[i], &c[i]);

  strncat(all, line, sizeof all - strlen(all) - 1);
  free(line);
 }
 got = read_text(o, all);
 free(text);
 return got;
}

/* @scenario SC-ai-open-run-U18: the times of work, the version before, and what is no moment. */
static void row_times_of_work(void)
{
 static const char *const bad[] = { "d b x 0 0 boot\n", "d b 1 1000000000 0 boot\n", "d x 1 0 0 boot\n", "d b 1 0 0\n" };
 static char all[TEXT_MAX];
 char *text = begun(1);
 WpeOpenRunWork kind[4] = { WPE_OPENRUN_BEGINS, WPE_OPENRUN_WORKS, WPE_OPENRUN_ENDS, WPE_OPENRUN_BEGINS };
 WpeOpenRunClock c[4];
 WpeOpenRun o;
 size_t i;

 c[0] = clock_at(100, 5000, "boot");
 c[1] = clock_at(101, 5001, "boot");
 c[2] = clock_at(102, 5000, "boot");
 c[3] = clock_at(200, 5000, "boot");
 chk("work: read", read_work(&o, kind, c, 4) == WPE_OPENRUN_READ);
 chk("work: two times of it", o.spans == 2 && o.span[0].from.moment_at.tv_sec == 100 && o.span[0].to.moment_at.tv_sec == 102 &&
     o.span[1].to.moment_at.tv_sec == 200 && !o.undated);
 wpe_openrun_free(&o);
 c[3] = clock_at(101, 5000, "boot");             /* told late: it may have begun before the one before it was over */
 chk("work: a time that begins inside the one before", read_work(&o, kind, c, 4) == WPE_OPENRUN_READ && o.spans == 2 &&
     o.span[0].to.moment_at.tv_sec == 102 && o.span[1].from.moment_at.tv_sec == 101 && !o.undated);
 wpe_openrun_free(&o);
 kind[2] = WPE_OPENRUN_BEGINS;                   /* a second tool, told late, while the first is at work */
 c[2] = clock_at(98, 5000, "boot");
 chk("work: a second tool began before the first", read_work(&o, kind, c, 3) == WPE_OPENRUN_READ && o.spans == 1 &&
     o.span[0].from.moment_at.tv_sec == 98 && o.span[0].to.moment_at.tv_sec == 101 && o.at_work);
 wpe_openrun_free(&o);
 kind[2] = WPE_OPENRUN_ENDS;
 c[2] = clock_at(102, 5000, "boot");
 chk("work: a line with no beginning dates nothing", read_work(&o, kind + 1, c + 1, 2) == WPE_OPENRUN_READ && o.spans == 0);
 wpe_openrun_free(&o);
 c[1] = clock_at(101, 5000, "other");
 chk("work: two boots", read_work(&o, kind, c, 3) == WPE_OPENRUN_READ && o.undated);
 wpe_openrun_free(&o);
 c[1] = clock_at(101, 5000 - 3600000LL, "boot");
 chk("work: the clock was set", read_work(&o, kind, c, 3) == WPE_OPENRUN_READ && o.undated);
 wpe_openrun_free(&o);
 c[0] = clock_at(100, 5000, "");
 chk("work: a boot nobody can name", read_work(&o, kind, c, 1) == WPE_OPENRUN_READ && o.undated);
 wpe_openrun_free(&o);
 /* The running editor's own times: where the system names no boot, none lies between two of its lines. */
 c[0] = clock_at(100, 5000, "-");
 c[1] = clock_at(101, 5000, "-");
 memset(&o, 0, sizeof o);
 o.living = 1;
 (void)wpe_openrun_work_note(&o, WPE_OPENRUN_BEGINS, &c[0]);
 (void)wpe_openrun_work_note(&o, WPE_OPENRUN_ENDS, &c[1]);
 chk("work: a living editor's times are dated with no boot id", o.spans == 1 && !o.undated);
 c[2] = clock_at(102, 5000 - 3600000LL, "-");
 (void)wpe_openrun_work_note(&o, WPE_OPENRUN_BEGINS, &c[2]);
 chk("work: but not after the clock was set", o.undated);
 wpe_openrun_free(&o);
 for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
  behind(all, text, &bad[i], 1);
  chk(bad[i], read_text(&o, all) == WPE_OPENRUN_UNREADABLE);
  wpe_openrun_free(&o);
 }
 snprintf(all, sizeof all, "%s", text);
 chk("work: the first line names version 2", strncmp(all, "xwpe open run 2\n", 16) == 0);
 all[14] = '1';
 chk("work: version 1 is read and has none", read_text(&o, all) == WPE_OPENRUN_READ && o.spans == 0);
 wpe_openrun_free(&o);
 free(text);
}

/* A tick of the coarse clock and some. */
#define TICK_US 30000

/* The moment now, with a tick before and after it, so that it stands between what is done on its two sides. */
static WpeOpenRunClock between(void)
{
 WpeOpenRunClock c;

 usleep(TICK_US);
 wpe_openrun_clock(&c, WPE_OPENRUN_WORKS);
 snprintf(c.boot, sizeof c.boot, "boot");
 usleep(TICK_US);
 return c;
}

/** in_dir - @dir/@name into @path, a buffer of TEST_DIR_PATH_SIZE. */
static void in_dir(char *path, const char *dir, const char *name)
{
 if (test_path_join(path, TEST_DIR_PATH_SIZE, dir, name) != 0) chk("dated: a path of the row", 0);
}

static void put_file(const char *dir, const char *name, const char *text)
{
 char path[TEST_DIR_PATH_SIZE];
 FILE *f;

 in_dir(path, dir, name);
 f = fopen(path, "w");
 if (!f || fputs(text, f) == EOF || fclose(f) != 0) chk("dated: a file of the row", 0);
}

/* Give @to the text time of @from, as `touch -r` does. */
static void take_the_text_time(const char *dir, const char *from, const char *to)
{
 char source[TEST_DIR_PATH_SIZE], target[TEST_DIR_PATH_SIZE];
 struct timespec times[2];
 struct stat st;

 in_dir(source, dir, from);
 in_dir(target, dir, to);
 if (stat(source, &st) != 0) {
  chk("dated: a time of the row", 0);
  return;
 }
 times[0] = times[1] = WPE_STAT_MTIM(&st);
 chk("dated: a time of the row", utimensat(AT_FDCWD, target, times, 0) == 0);
}

static int dated(const WpeOpenRun *o, const char *dir, const char *name)
{
 char path[TEST_DIR_PATH_SIZE];

 in_dir(path, dir, name);
 return wpe_openrun_dated(o, dir, path);
}

/* @scenario SC-ai-open-run-U19: what was changed while a command was at work is dated; before the run, between two
   commands, after the last and on another disk it is not; the top is not asked, a folder below it is. */
static void row_dated_by_the_work(void)
{
 static const char *const sub[] = { "src", "sub", "gone" };
 static const WpeOpenRunWork kind[4] = { WPE_OPENRUN_BEGINS, WPE_OPENRUN_ENDS, WPE_OPENRUN_BEGINS, WPE_OPENRUN_ENDS };
 WpeOpenRunClock c[4], now;
 WpeOpenRun o;
 char dir[TEST_DIR_PATH_SIZE], path[TEST_DIR_PATH_SIZE];
 struct stat st;
 size_t i;

 if (test_dir_make(dir, sizeof dir, "openrun") != 0) return;
 for (i = 0; i < 3; i++) {
  in_dir(path, dir, sub[i]);
  chk("dated: a folder of the row", mkdir(path, 0700) == 0);
 }
 put_file(dir, "old", "his\n");
 put_file(dir, "touched", "his\n");
 put_file(dir, "removed", "his\n");
 put_file(dir, "sub/removed", "his\n");
 put_file(dir, "sub/kept", "his\n");
 put_file(dir, "gone/his_later", "his\n");
 put_file(dir, "early", "his\n");
 c[0] = between();
 in_dir(path, dir, "early");
 chk("dated: a command sets the bits of what he saved before it", chmod(path, 0600) == 0);
 put_file(dir, "first", "run\n");
 put_file(dir, "src/first", "run\n");
 put_file(dir, "src/made", "run\n");
 in_dir(path, dir, "sub/removed");
 chk("dated: removed by the run", unlink(path) == 0);
 in_dir(path, dir, "removed");
 chk("dated: removed by the run at the top", unlink(path) == 0);
 c[1] = between();
 put_file(dir, "between", "his\n");
 put_file(dir, "touched", "his between\n");
 put_file(dir, "copied", "his, with the time of a command's file\n");
 take_the_text_time(dir, "first", "copied");
 c[2] = between();
 put_file(dir, "second", "run\n");
 in_dir(path, dir, "touched");
 chk("dated: the run sets the bits of his file", chmod(path, 0600) == 0);
 in_dir(path, dir, "copied");
 chk("dated: the second sets the bits of his copy of a time", chmod(path, 0600) == 0);
 in_dir(path, dir, "src/made");
 chk("dated: the second sets the bits of a file of the first", chmod(path, 0640) == 0);
 c[3] = between();
 chk("dated: read", read_work(&o, kind, c, 4) == WPE_OPENRUN_READ && o.spans == 2);
 now = between();
 if (stat(dir, &st) == 0 && wpe_seen_disk_stamps_here(dir)) {
  chk("dated: dates count", wpe_openrun_dates_count(&o, dir, &now));
  snprintf(now.boot, sizeof now.boot, "other");
  chk("dated: not after another boot", !wpe_openrun_dates_count(&o, dir, &now));
  snprintf(now.boot, sizeof now.boot, "boot");
  now.off_ms -= 3600000LL;
  chk("dated: not after the clock was set", !wpe_openrun_dates_count(&o, dir, &now));
  now = c[0];
  chk("dated: not with a clock behind the last line", !wpe_openrun_dates_count(&o, dir, &now));
 }
 chk("dated: written in the first command", dated(&o, dir, "first"));
 chk("dated: written in the second", dated(&o, dir, "second"));
 chk("dated: in a folder below the top", dated(&o, dir, "src/first"));
 chk("dated: older than the run", !dated(&o, dir, "old"));
 chk("dated: saved before the first command, then touched by it", !dated(&o, dir, "early"));
 chk("dated: written between two commands", !dated(&o, dir, "between"));
 chk("dated: written between, then touched by a command", !dated(&o, dir, "touched"));
 chk("dated: given the text time of an earlier command, then touched", !dated(&o, dir, "copied"));
 chk("dated: a file of one command whose bits a later one set is a doubt", !dated(&o, dir, "src/made"));
 chk("dated: removed from a folder", dated(&o, dir, "sub/removed"));
 chk("dated: his file in the folder of a removal", !dated(&o, dir, "sub/kept"));
 put_file(dir, "after", "his\n");
 chk("dated: after the last command", !dated(&o, dir, "after"));
 chk("dated: a new name at the top takes nothing from the others", dated(&o, dir, "first") && dated(&o, dir, "src/first"));
 chk("dated: gone from the top, and the top changed since", !dated(&o, dir, "removed"));
 put_file(dir, "src/after", "his\n");
 chk("dated: a new name in a folder below the top", !dated(&o, dir, "src/first"));
 in_dir(path, dir, "sub/removed/deeper");
 chk("dated: a name below what is gone", wpe_openrun_dated(&o, dir, path));
 in_dir(path, dir, "gone/his_later");
 chk("dated: he removes one after the end", unlink(path) == 0 && !dated(&o, dir, "gone/his_later"));
 chk("dated: the top itself, and a name outside it", !wpe_openrun_dated(&o, dir, dir) && !wpe_openrun_dated(&o, dir, "/etc/passwd"));
 /* another disk: a time of work that covers all, and a name below "/" that lies on the disk of /proc */
 o.span[0].from.moment_at.tv_sec = 0;
 o.span[o.spans - 1].to.moment_at.tv_sec += 3600;
 if (stat("/proc/version", &st) == 0) chk("dated: not on another disk", !wpe_openrun_dated(&o, "/", "/proc/version"));
 wpe_openrun_free(&o);
 test_dir_remove_tree(dir);
}

/** gone_to - The end of the one time of work, last said at 101 s, once the keepers' file @lines is taken; @over: the
 * command's end it tells, 0 for none. */
static long gone_to(const char *run, const char *lines, int ends, long *over)
{
 WpeOpenRunWork kind[2] = { WPE_OPENRUN_BEGINS, WPE_OPENRUN_WORKS };
 WpeOpenRunClock c[2];
 WpeOpenRun o;
 char *head = wpe_gone_head(run, "boot"), *text = head ? wpe_fmt_dup("%s%s", head, lines) : NULL;
 long to = 0;

 if (ends) kind[1] = WPE_OPENRUN_ENDS;
 c[0] = clock_at(100, 5000, "boot");
 c[1] = clock_at(101, 5000, "boot");
 *over = 0;
 if (text && read_work(&o, kind, c, 2) == WPE_OPENRUN_READ) {
  wpe_openrun_gone_take(&o, text, "7-12");
  to = (long)o.span[0].to.moment_at.tv_sec;
  if (o.has_over) *over = (long)o.over.moment_at.tv_sec;
  wpe_openrun_free(&o);
 }
 free(head);
 free(text);
 return to;
}

/** over_alone - The command's end that the keepers' file @lines of the boot @boot tells of a run with no time of work. */
static long over_alone(const char *boot, const char *lines)
{
 const WpeOpenRunClock now = clock_at(200, 5000, "boot");
 char *head = wpe_gone_head("7-12", boot), *text = head ? wpe_fmt_dup("%s%s", head, lines) : NULL;
 WpeOpenRun o;

 memset(&o, 0, sizeof o);
 if (text) wpe_openrun_gone_alone(&o, text, "7-12", &now);
 free(head);
 free(text);
 return o.has_over ? (long)o.over.moment_at.tv_sec : 0;
}

/** row_the_keepers_alone - A hosted engine that told of no tool: only its keeper knows when it ended. */
static void row_the_keepers_alone(void)
{
 chk("gone alone: the command's end", over_alone("boot", "g 102 0 5000\ne 103 0 5000\n") == 103);
 chk("gone alone: an end that is not told", over_alone("boot", "g 102 0 5000\n") == 0);
 chk("gone alone: another boot", over_alone("older", "g 102 0 5000\ne 103 0 5000\n") == 0);
 chk("gone alone: the clock was set since", over_alone("boot", "g 102 0 9000\ne 103 0 9000\n") == 0);
}

/** row_the_keepers_words - What the processes beside the commands said when the editor had gone. */
static void row_the_keepers_words(void)
{
 const WpeGoneMoment seen = { { 100, 900000000L }, 5000 }, now = { { 102, 100000000L }, 5000 }, set = { { 90, 100000000L }, -7000 };
 long over;

 chk("gone: the time between two moments", wpe_gone_between_ms(&seen, &now) == 1200 && wpe_gone_between_ms(&now, &seen) == -1200);
 chk("gone: also when the clock was set between them", wpe_gone_between_ms(&seen, &set) == 1200);
 chk("gone: the time of work goes on to the editor's end", gone_to("7-12", "g 102 0 5000\ne 103 0 5000\n", 0, &over) == 102 && over == 103);
 chk("gone: the first of two that saw it, the last of two ends",
     gone_to("7-12", "g 103 0 5000\ng 102 0 5000\ne 104 0 5000\ne 105 0 5000\n", 0, &over) == 102 && over == 105);
 chk("gone: one command's end is not told", gone_to("7-12", "g 102 0 5000\ng 102 0 5000\ne 104 0 5000\n", 0, &over) == 102 && !over);
 chk("gone: nothing was at work", gone_to("7-12", "g 102 0 5000\n", 1, &over) == 101);
 chk("gone: the editor had hung", gone_to("7-12", "g 104 0 5000\n", 0, &over) == 101);
 chk("gone: another run", gone_to("7-13", "g 102 0 5000\ne 103 0 5000\n", 0, &over) == 101 && !over);
 chk("gone: a cut line", gone_to("7-12", "g 102 0 50", 0, &over) == 101);
 chk("gone: a foreign line", gone_to("7-12", "g 102 0 5000\nhis\n", 0, &over) == 101);
 chk("gone: the clock was set", gone_to("7-12", "g 102 0 9000\n", 0, &over) == 101);
 chk("gone: before the last line", gone_to("7-12", "g 99 0 5000\n", 0, &over) == 101);
}

int main(void)
{
 row_the_keepers_words();
 row_the_keepers_alone();
 row_times_of_work();
 row_dated_by_the_work();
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
