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

int main(void)
{
 row_written_and_read();
 row_cut_anywhere();
 row_foreign_text();
 row_the_same_folder();
 printf("test_ai_openrun: %d checks, %d failed\n", rows, fails);
 return fails != 0;
}
