/* test_ai_ckrec.c -- unit test for the checkpoint's record (we_ai_ckrec.c).
 * Links we_ai_ckrec.c, we_read.c, we_seen.c, we_places.c and we_path.c;
 * always runs, on real folders the test makes.
 *
 * What goes wrong if the record breaks: a file of the user's that the run
 * renamed (alone or with its folder) is called new and `r` deletes the only
 * copy; a file the run removed or made unreadable is told as "unchanged"; a
 * folder nobody could read is told as "nothing there"; the review says
 * everything is back while part of the workspace was never seen.
 *
 * The first row is a table: every state a name can have at the checkpoint
 * (held with a copy, listed, asked and absent, not there in a folder read to
 * the end, in a folder the bound cut, in a folder that was refused, in a
 * folder nobody reads) against every state it can have afterwards, with the
 * verdict each pair must give, written from the design and not from the
 * owner.  The other rows are the cases the table cannot say: renames, order,
 * bounds, the two spellings of a path, the words.
 */
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "testdir.h"
#include "seen_rows.h"
#include "seam_arm.h"
#include "dot_name_cases.h"
#include "../we_ai_ckrec.h"
#include "../we_ai_ownnames.h"

#define SEAM_PROGRAM     "test_ai_ckrec"   /* what the seam owner is told this test is called */
#define ROW_NO_VERDICT   (-1)
#define BOUND_SMALL      5
#define BOUND_BIG        10
#define FILES_MANY       8
#define NEW_FEW          3
#define NAME_MAX_TEST    TEST_DIR_PATH_SIZE

static int fails;
static int rows;
static char dir[TEST_DIR_PATH_SIZE];
static int folder_serial;
/* The folder the walk's test seam swaps for a link, once, just before the walk enters its subfolders. */
static char swap_w[NAME_MAX_TEST];
static char swap_to[NAME_MAX_TEST];

/* ---- the folder the rows work in ------------------------------------------ */

static void say_fail(const char *row, const char *fmt, ...)
{
 va_list ap;
 fails++;
 printf("FAIL: %s: ", row);
 va_start(ap, fmt);
 vprintf(fmt, ap);
 va_end(ap);
 printf("\n");
}

/** One folder per row, under the test's own folder, with a name no row shares. */
static void row_folder(char *out, size_t n)
{
 char name[32];
 snprintf(name, sizeof name, "w%d", ++folder_serial);
 if (test_path_join(out, n, dir, name) != 0) return;
 if (mkdir(out, 0700) != 0) say_fail("setup", "mkdir %s: %s", out, strerror(errno));
}

static void path_of(char *out, size_t n, const char *w, const char *rel)
{
 (void)test_path_join(out, n, w, rel);
}

/** A folder beside the row folders that a link can lead to: the place "outside" the workspace. */
static void outside_folder(char *out, size_t n)
{
 if (test_path_join(out, n, dir, "elsewhere") != 0) return;
 if (mkdir(out, 0700) != 0 && errno != EEXIST) say_fail("setup", "mkdir %s: %s", out, strerror(errno));
}

static void make_folder(const char *w, const char *rel)
{
 char p[NAME_MAX_TEST];
 path_of(p, sizeof p, w, rel);
 if (mkdir(p, 0700) != 0 && errno != EEXIST) say_fail("setup", "mkdir %s: %s", p, strerror(errno));
}

static void put_file(const char *w, const char *rel, const char *text)
{
 char p[NAME_MAX_TEST];
 FILE *fp;
 path_of(p, sizeof p, w, rel);
 fp = fopen(p, "w");
 if (!fp) { say_fail("setup", "fopen %s: %s", p, strerror(errno)); return; }
 fputs(text, fp);
 fclose(fp);
}

static void rename_to(const char *w, const char *from, const char *to)
{
 char a[NAME_MAX_TEST], b[NAME_MAX_TEST];
 path_of(a, sizeof a, w, from);
 path_of(b, sizeof b, w, to);
 if (rename(a, b) != 0) say_fail("setup", "rename %s: %s", a, strerror(errno));
}

static void remove_file(const char *w, const char *rel)
{
 char p[NAME_MAX_TEST];
 path_of(p, sizeof p, w, rel);
 if (unlink(p) != 0) say_fail("setup", "unlink %s: %s", p, strerror(errno));
}

static void link_file(const char *w, const char *from, const char *to)
{
 char a[NAME_MAX_TEST], b[NAME_MAX_TEST];
 path_of(a, sizeof a, w, from);
 path_of(b, sizeof b, w, to);
 if (link(a, b) != 0) say_fail("setup", "link %s: %s", a, strerror(errno));
}

static void symlink_folder(const char *w, const char *rel, const char *target)
{
 char p[NAME_MAX_TEST];
 path_of(p, sizeof p, w, rel);
 if (symlink(target, p) != 0) say_fail("setup", "symlink %s: %s", p, strerror(errno));
}

static void remove_entry_quiet(const char *w, const char *rel)
{
 char p[NAME_MAX_TEST];
 path_of(p, sizeof p, w, rel);
 (void)remove(p);
}

/** Replace a file by another object under its name: the new one is made first, so it cannot get the old one's number. */
static void replace_file(const char *w, const char *rel, const char *text)
{
 char tmp[NAME_MAX_TEST];
 snprintf(tmp, sizeof tmp, "%s.new", rel);
 put_file(w, tmp, text);
 rename_to(w, tmp, rel);
}

/* ---- the record ------------------------------------------------------------ */

static WpeCkRecord *new_record(int bound)
{
 WpeCkAsk ask;
 memset(&ask, 0, sizeof ask);
 ask.bound = bound;
 return wpe_ckrec_new(&ask);
}

/**
 * swap_folder_for_link - The test seam: put a link where the folder "d" was, once.
 *
 * A walk that is about to enter "d" meets a link instead and must refuse it.
 * The folder itself is kept as "d.real" so a row can put it back.
 */
static void swap_folder_for_link(void)
{
 char d[NAME_MAX_TEST], real[NAME_MAX_TEST];
 if (!swap_w[0]) return;
 path_of(d, sizeof d, swap_w, "d");
 path_of(real, sizeof real, swap_w, "d.real");
 if (rename(d, real) != 0 || symlink(swap_to, d) != 0) say_fail("setup", "swap of d: %s", strerror(errno));
 swap_w[0] = '\0';
}

static WpeCkRecord *new_record_with_swap(int bound, const char *w, const char *to)
{
 WpeCkAsk ask;
 memset(&ask, 0, sizeof ask);
 ask.bound = bound;
 ask.before_enter = swap_folder_for_link;
 snprintf(swap_w, sizeof swap_w, "%s", w);
 snprintf(swap_to, sizeof swap_to, "%s", to);
 return wpe_ckrec_new(&ask);
}

static void hold_image(WpeCkRecord *r, const char *w, const char *rel, int image)
{
 char p[NAME_MAX_TEST];
 WpeSeen seen;
 path_of(p, sizeof p, w, rel);
 if (wpe_seen_look_name(p, 0, &seen) != 0) { say_fail("setup", "look %s", p); return; }
 wpe_ckrec_then_image(r, p, image, &seen, NULL);
}

static void walk_side(WpeCkRecord *r, WpeCkSide side, const char *w)
{
 if (side == WPE_CK_NOW) wpe_ckrec_now_begin(r);
 wpe_ckrec_walk(r, side, w);
}

/** A tool lists @rel on @side and the workspace is complete: the way git's list fills a side. */
static void list_one(WpeCkRecord *r, WpeCkSide side, const char *w, const char *rel)
{
 char p[NAME_MAX_TEST];
 path_of(p, sizeof p, w, rel);
 wpe_ckrec_listed(r, side, p);
}

/** The verdict kind of one path, or ROW_NO_VERDICT. */
static int kind_at(WpeCkRecord *r, const char *w, const char *rel, WpeCkVerdict *v)
{
 char p[NAME_MAX_TEST];
 path_of(p, sizeof p, w, rel);
 if (!wpe_ckrec_verdict_of(r, p, v)) return ROW_NO_VERDICT;
 return (int)v->kind;
}

static int note_count(WpeCkRecord *r)
{
 const WpeCkNote *n;
 return wpe_ckrec_notes(r, WPE_CK_THEN, &n) + wpe_ckrec_notes(r, WPE_CK_NOW, &n);
}

static const char *kind_name(int kind)
{
 static const char *names[] = { "STAYED", "CREATED", "REMOVED", "REMOVED_NO_COPY", "MOVED", "MOVED_HIDDEN", "LINKED",
                                "MAYBE_COPY", "REPLACED", "CHANGED_NO_COPY", "NOT_READABLE_NOW", "CANNOT_SAY",
                                "CHANGED_SINCE", "DOUBT", "MISSING", "BITS", "BITS_DOUBT" };
 if (kind == ROW_NO_VERDICT) return "none";
 return names[kind];
}

static void expect_kind(const char *row, WpeCkRecord *r, const char *w, const char *rel, int want)
{
 WpeCkVerdict v;
 int got = kind_at(r, w, rel, &v);
 rows++;
 if (got != want) say_fail(row, "%s is %s, wanted %s", rel, kind_name(got), kind_name(want));
}

static void expect_why(const char *row, WpeCkRecord *r, const char *w, const char *rel, WpeCkWhy want)
{
 WpeCkVerdict v;
 rows++;
 if (kind_at(r, w, rel, &v) != (int)WPE_CK_CANNOT_SAY) { say_fail(row, "%s is not CANNOT_SAY", rel); return; }
 if (v.why != want) say_fail(row, "%s cannot be said for why %d, wanted %d", rel, (int)v.why, (int)want);
}

static void expect_count(const char *row, const char *what, int got, int want)
{
 rows++;
 if (got != want) say_fail(row, "%s: %d, wanted %d", what, got, want);
}

/* ---- row 1: the table ------------------------------------------------------- */

/** The states of a name at the checkpoint. */
enum { T_HELD, T_LISTED, T_ASKED_ABSENT, T_NOT_THERE, T_FOLDER_CUT, T_FOLDER_REFUSED, T_FOLDER_UNREAD };
/** The states it can have afterwards. */
enum { N_SAME, N_REPLACED, N_ABSENT };

typedef struct { int then, now, want; } TableRow;

/* What each pair must give, from the design (section 2.3), not from the owner. */
static const TableRow table[] = {
 { T_HELD,           N_SAME,     WPE_CK_STAYED },
 { T_HELD,           N_REPLACED, WPE_CK_STAYED },
 { T_HELD,           N_ABSENT,   WPE_CK_REMOVED },
 { T_LISTED,         N_SAME,     ROW_NO_VERDICT },
 { T_LISTED,         N_REPLACED, WPE_CK_REPLACED },
 { T_LISTED,         N_ABSENT,   WPE_CK_REMOVED_NO_COPY },
 { T_ASKED_ABSENT,   N_SAME,     WPE_CK_CREATED },
 { T_ASKED_ABSENT,   N_ABSENT,   ROW_NO_VERDICT },
 { T_NOT_THERE,      N_SAME,     WPE_CK_CREATED },
 { T_NOT_THERE,      N_ABSENT,   ROW_NO_VERDICT },
 { T_FOLDER_CUT,     N_SAME,     WPE_CK_CANNOT_SAY },
 { T_FOLDER_REFUSED, N_SAME,     WPE_CK_CANNOT_SAY },
 { T_FOLDER_UNREAD,  N_SAME,     WPE_CK_CANNOT_SAY },
};

/** The reason a name cannot be said, for the states that cannot. */
static WpeCkWhy table_why(int then)
{
 if (then == T_FOLDER_CUT) return WPE_CK_WHY_BOUND;
 if (then == T_FOLDER_REFUSED) return WPE_CK_WHY_REFUSED;
 return WPE_CK_WHY_NOT_LISTED;
}

/** The checkpoint's side of a table row: the folder "d", and the name "d/x" in the state the row names. */
static void table_make_then(WpeCkRecord *r, const char *w, int then)
{
 WpeReadOutcome gone;
 make_folder(w, "d");
 wpe_read_outcome_errno(&gone, ENOENT);
 switch (then) {
 case T_HELD:
  put_file(w, "d/x", "A\n");
  walk_side(r, WPE_CK_THEN, w);
  hold_image(r, w, "d/x", 0);
  return;
 case T_LISTED:
  put_file(w, "d/x", "A\n");
  break;
 case T_ASKED_ABSENT: {
  char p[NAME_MAX_TEST];
  path_of(p, sizeof p, w, "d/x");
  wpe_ckrec_then_asked(r, p, &gone);
  break;
 }
 case T_NOT_THERE:
  break;
 case T_FOLDER_CUT:
  put_file(w, "d/f1", "1\n"); put_file(w, "d/f2", "2\n"); put_file(w, "d/f3", "3\n");
  put_file(w, "d/f4", "4\n"); put_file(w, "d/f5", "5\n"); put_file(w, "d/f6", "6\n");
  break;
 case T_FOLDER_REFUSED:
 case T_FOLDER_UNREAD:
  break;
 }
 walk_side(r, WPE_CK_THEN, w);
 if (then == T_FOLDER_UNREAD) {
  char p[NAME_MAX_TEST];
  path_of(p, sizeof p, w, "d");
  wpe_ckrec_unread(r, WPE_CK_THEN, p);
 }
}

/** Bring the workspace to a state for the "now" side. */
static void table_make_now(const char *w, int then, int now)
{
 if (now == N_ABSENT) {
  if (then == T_HELD || then == T_LISTED) remove_file(w, "d/x");
  return;
 }
 if (then == T_FOLDER_REFUSED) {
  remove_entry_quiet(w, "d");
  rename_to(w, "d.real", "d");
 }
 if (now == N_REPLACED) { replace_file(w, "d/x", "B-is-longer-than-A\n"); return; }
 if (then == T_HELD || then == T_LISTED) return;
 put_file(w, "d/x", "X\n");
}

/** The "now" side of a table row: a walk, or what a tool lists where a walk is not allowed to go. */
static void table_fill_now(WpeCkRecord *r, const char *w, int then)
{
 char p[NAME_MAX_TEST], root[NAME_MAX_TEST];
 if (then != T_FOLDER_CUT && then != T_FOLDER_REFUSED && then != T_FOLDER_UNREAD) {
  walk_side(r, WPE_CK_NOW, w);
  return;
 }
 wpe_ckrec_now_begin(r);
 snprintf(root, sizeof root, "%s", w);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, root);
 path_of(p, sizeof p, w, "d/x");
 wpe_ckrec_listed(r, WPE_CK_NOW, p);
 wpe_ckrec_complete(r, WPE_CK_NOW, root);
}

/* @scenario SC-ai-checkpoint-20 */
static void row_table(void)
{
 size_t i;
 for (i = 0; i < sizeof table / sizeof table[0]; i++) {
  char w[NAME_MAX_TEST], outside[NAME_MAX_TEST], row[80];
  const TableRow *t = &table[i];
  WpeCkRecord *r;
  row_folder(w, sizeof w);
  outside_folder(outside, sizeof outside);
  r = t->then == T_FOLDER_REFUSED ? new_record_with_swap(BOUND_SMALL, w, outside) : new_record(BOUND_SMALL);
  snprintf(row, sizeof row, "table then=%d now=%d", t->then, t->now);
  table_make_then(r, w, t->then);
  table_make_now(w, t->then, t->now);
  table_fill_now(r, w, t->then);
  expect_kind(row, r, w, "d/x", t->want);
  if (t->want == WPE_CK_CANNOT_SAY) expect_why(row, r, w, "d/x", table_why(t->then));
  wpe_ckrec_free(r);
 }
}

/** A folder nobody read is a note when the walk is the one that was refused or cut. */
static void row_table_notes(void)
{
 char w[NAME_MAX_TEST], outside[NAME_MAX_TEST];
 WpeCkRecord *r;
 WpeCkVerdict v;
 outside_folder(outside, sizeof outside);
 row_folder(w, sizeof w);
 r = new_record_with_swap(BOUND_SMALL, w, outside);
 table_make_then(r, w, T_FOLDER_REFUSED);
 table_make_now(w, T_FOLDER_REFUSED, N_SAME);
 walk_side(r, WPE_CK_NOW, w);
 expect_count("refused folder", "notes", note_count(r), 1);
 expect_count("refused folder", "whole", wpe_ckrec_whole(r), 0);
 expect_count("refused folder", "no verdict for what nobody read", kind_at(r, w, "d/x", &v), ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/* ---- row 2: a rename is not a creation -------------------------------------- */

static void row_renames(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 make_folder(w, "d");
 put_file(w, "d/f.c", "USER DATA\n");
 put_file(w, "n.txt", "NOTES\n");
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "d", "e");
 rename_to(w, "n.txt", "m.txt");
 put_file(w, "e/new.c", "NEW\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("renamed file", r, w, "m.txt", WPE_CK_MOVED);
 expect_kind("renamed folder", r, w, "e", WPE_CK_MOVED);
 expect_kind("file in a renamed folder", r, w, "e/f.c", WPE_CK_MOVED);
 rows++;
 if (kind_at(r, w, "e/f.c", &v) == WPE_CK_MOVED && !v.under_folder) say_fail("file in a renamed folder", "the folder's move does not act for it");
 expect_kind("file made in a renamed folder", r, w, "e/new.c", WPE_CK_CREATED);
 expect_kind("the old name of a moved file", r, w, "n.txt", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/** Did the status-change time of @rel move from @before, as the file system's clock reads it? */
static int ctime_moved(const char *w, const char *rel, const struct timespec *before)
{
 char p[NAME_MAX_TEST];
 struct stat st;
 struct timespec now;
 path_of(p, sizeof p, w, rel);
 if (stat(p, &st) != 0) return 1;
 now = WPE_STAT_CTIM(&st);
 return now.tv_sec != before->tv_sec || now.tv_nsec != before->tv_nsec;
}

/** The status-change time of @rel now; zero when it cannot be read. */
static struct timespec ctime_of(const char *w, const char *rel)
{
 char p[NAME_MAX_TEST];
 struct stat st;
 struct timespec none = { 0, 0 };
 path_of(p, sizeof p, w, rel);
 if (stat(p, &st) != 0) return none;
 return WPE_STAT_CTIM(&st);
}

/* How often the date of one file is set again before its file system's clock is taken to stand still: far more than
   one tick of a coarse clock lasts, or one second. */
#define DATE_TRIES 20000000L

/**
 * wait_for_a_new_date - Return once the clock that dates the files beside @w gives another date than @since.
 *
 * A row is faster than one tick of a coarse file-system clock, and a folder it makes then has the date of one it has
 * just removed, which no run of a command after a checkpoint does.  The clock is read where it is used: a file of its
 * own beside @w, so that no number is taken or given back in between.
 */
static void wait_for_a_new_date(const char *w, const struct timespec *since)
{
 char p[NAME_MAX_TEST + 8];
 struct stat st;
 struct timespec now;
 long i;
 int fd;

 snprintf(p, sizeof p, "%s.clock", w);
 fd = open(p, O_WRONLY | O_CREAT, 0600);
 if (fd < 0) { say_fail("setup", "open %s: %s", p, strerror(errno)); return; }
 for (i = 0; i < DATE_TRIES; i++) {
  if (futimens(fd, NULL) != 0 || fstat(fd, &st) != 0) break;
  now = WPE_STAT_MTIM(&st);
  if (now.tv_sec != since->tv_sec || now.tv_nsec != since->tv_nsec) break;
 }
 if (i == DATE_TRIES) say_fail("setup", "the clock of %s gives no new date", p);
 close(fd);
}

static void row_second_name(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkVerdict v;
 struct timespec first;
 int first_kind = WPE_CK_CHANGED_NO_COPY;
 row_folder(w, sizeof w);
 put_file(w, "a", "SAME BYTES\n");
 walk_side(r, WPE_CK_THEN, w);
 first = ctime_of(w, "a");
 link_file(w, "a", "b");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("a second name", r, w, "b", WPE_CK_LINKED);
 /* a second name changes the status-change time of the first: the judge says "changed, no copy"
    for it, the known over-report of that rule, in the direction of saying more.  A file system
    whose clock did not tick between the walk and the link (OpenBSD stamps by the clock tick)
    shows the first name untouched, and then nothing is said of it. */
 if (!ctime_moved(w, "a", &first)) first_kind = ROW_NO_VERDICT;
 expect_kind("the first name", r, w, "a", first_kind);
 path_of(p, sizeof p, w, "b");
 rows++;
 if (wpe_ckrec_may_remove(r, p, &v)) say_fail("a second name", "may_remove said yes for a name of an object the checkpoint saw");
 wpe_ckrec_free(r);
}

/** Two spellings of a name: one entry on a disk that takes them for one, and two on every other, also when both are
    names of one object.  Seen by a walk and by a tool's list. */
static void row_other_spelling(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkSide now = WPE_CK_NOW;
 WpeSeen seen;
 int listed, one;

 for (listed = 0; listed <= 1; listed++) {
  WpeCkRecord *r = new_record(BOUND_BIG);
  row_folder(w, sizeof w);
  put_file(w, "Name", "HIS\n");
  walk_side(r, WPE_CK_THEN, w);
  path_of(p, sizeof p, w, "dir");
  make_folder(w, "dir");
  wpe_ckrec_folder_bits(r, p, 0755);      /* a folder's bits come with the question whether the disk takes two spellings for one */
  path_of(p, sizeof p, w, "name");
  one = wpe_seen_look_name(p, 0, &seen) == 0;
  if (one) put_file(w, "name", "THE RUN'S\n");
  else link_file(w, "Name", "name");
  if (listed) {
   wpe_ckrec_now_begin(r);
   list_one(r, now, w, "name");
   if (!one) list_one(r, now, w, "Name");
  } else
   walk_side(r, now, w);
  expect_kind("the other spelling", r, w, "name", one ? ROW_NO_VERDICT : WPE_CK_LINKED);
  if (one) expect_kind("his own spelling", r, w, "Name", WPE_CK_CHANGED_NO_COPY);
  wpe_ckrec_free(r);
 }
}

/** A folder renamed by one capital, with a link to it left at its old name: his file is at the new place, moved. */
static void row_link_at_the_old_spelling(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeSeen seen;

 row_folder(w, sizeof w);
 make_folder(w, "src");
 put_file(w, "src/inner.txt", "HIS\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "src");
 wpe_ckrec_folder_bits(r, p, 0755);
 path_of(p, sizeof p, w, "Src");
 if (wpe_seen_look_name(p, 0, &seen) != 0) {      /* where the disk takes both for one there is no room for the link */
  rename_to(w, "src", "Src");
  symlink_folder(w, "src", "Src");
  walk_side(r, WPE_CK_NOW, w);
  expect_kind("behind a link of the old spelling", r, w, "Src/inner.txt", WPE_CK_MOVED);
 }
 wpe_ckrec_free(r);
}

static void row_replaced_then_moved(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 make_folder(w, "s");
 put_file(w, "s/a.c", "OLD A\n");
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "s/a.c", "s/b.c");
 put_file(w, "s/a.c", "BRAND NEW CONTENT\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("moved away", r, w, "s/b.c", WPE_CK_MOVED);
 expect_kind("new file under the old name", r, w, "s/a.c", WPE_CK_REPLACED);
 rows++;
 if (kind_at(r, w, "s/a.c", &v) == WPE_CK_REPLACED && v.object != WPE_CK_CREATED)
  say_fail("new file under the old name", "the object now at the name is not told: %d", (int)v.object);
 wpe_ckrec_free(r);
}

/* ---- row 3: nothing depends on the order the system listed ------------------- */

/**
 * order_kind_name - How a verdict is spelled in the text two orders are compared by.
 * @v: the verdict; @doubt: births prove nothing here, so a new file can be in doubt.
 *
 * Without a birth that proves, the one new file that took a removed file's
 * number is "new, or that file renamed and changed" and the others are new.
 * Which file that is, is the system's choice: r keeps it, and no other answer
 * may change with it, so the doubt is read as "new" here.
 */
static const char *order_kind_name(const WpeCkVerdict *v, int doubt)
{
 if (doubt && v->kind == WPE_CK_MAYBE_COPY && v->number_came_back) return kind_name(WPE_CK_CREATED);
 return kind_name((int)v->kind);
}

/** One workspace made in the order of @perm, judged, as one string; @doubt as in order_kind_name. */
static void order_text(const int *perm, int doubt, char *out, size_t n)
{
 static const char *names[] = { "a.c", "b.c", "c.c", "d.c" };
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const WpeCkVerdict *all;
 int i, nv;
 row_folder(w, sizeof w);
 for (i = 0; i < 4; i++) put_file(w, names[perm[i]], "then\n");
 walk_side(r, WPE_CK_THEN, w);
 /* what happens to each name does not depend on the order it was made in */
 replace_file(w, "a.c", "now and longer\n");
 remove_file(w, "b.c");
 replace_file(w, "c.c", "now and longer\n");
 remove_file(w, "d.c");
 for (i = 0; i < 4; i++) {
  char f[16];
  if (perm[i] == 3) continue;
  snprintf(f, sizeof f, "n%d.c", perm[i]);
  put_file(w, f, "new\n");
 }
 walk_side(r, WPE_CK_NOW, w);
 nv = wpe_ckrec_judge_all(r, &all);
 out[0] = '\0';
 for (i = 0; i < nv; i++) {
  size_t len = strlen(out);
  snprintf(out + len, n - len, "%s=%s;", strrchr(all[i].path, '/') + 1, order_kind_name(&all[i], doubt));
 }
 wpe_ckrec_free(r);
}

/** The same run in three orders gives one text; @doubt as in order_kind_name. */
static void expect_one_text_in_every_order(const char *row, int doubt)
{
 static const int p1[] = { 0, 1, 2, 3 }, p2[] = { 3, 2, 1, 0 }, p3[] = { 2, 0, 3, 1 };
 char a[1024], b[1024], c[1024];
 order_text(p1, doubt, a, sizeof a);
 order_text(p2, doubt, b, sizeof b);
 order_text(p3, doubt, c, sizeof c);
 rows++;
 if (strcmp(a, b) != 0 || strcmp(a, c) != 0)
  say_fail(row, "the verdicts depend on the creation order:\n  %s\n  %s\n  %s", a, b, c);
}

static void row_order(void)
{
 expect_one_text_in_every_order("order", seen_rows_birth_fact(dir) != SEEN_BIRTH_TRUSTED);
}

/* ---- row 4 and 5: the bound ------------------------------------------------- */

static void many_files(const char *w, const char *prefix, int n)
{
 int i;
 for (i = 0; i < n; i++) {
  char f[64];
  snprintf(f, sizeof f, "%s%02d", prefix, i);
  put_file(w, f, "x\n");
 }
}

static void row_then_bound(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_SMALL);
 WpeCkVerdict v;
 const WpeCkNote *notes;
 row_folder(w, sizeof w);
 many_files(w, "k", FILES_MANY);
 walk_side(r, WPE_CK_THEN, w);
 wpe_ckrec_now_begin(r);
 {
  char p[NAME_MAX_TEST];
  wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
  path_of(p, sizeof p, w, "late");
  put_file(w, "late", "L\n");
  wpe_ckrec_listed(r, WPE_CK_NOW, p);
  wpe_ckrec_complete(r, WPE_CK_NOW, w);
 }
 expect_kind("a new name in a folder the bound cut", r, w, "late", WPE_CK_CANNOT_SAY);
 expect_why("a new name in a folder the bound cut", r, w, "late", WPE_CK_WHY_BOUND);
 expect_count("the bound", "then notes", wpe_ckrec_notes(r, WPE_CK_THEN, &notes), 1);
 rows++;
 if (notes && notes[0].why != WPE_CK_WHY_BOUND) say_fail("the bound", "the note is not the bound's");
 rows++;
 if (kind_at(r, w, "k00", &v) == WPE_CK_CANNOT_SAY) say_fail("the bound", "a name the walk never met is judged");
 wpe_ckrec_free(r);
}

static void row_now_bound_counts_only_new_names(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const WpeCkNote *notes;
 int i, created = 0;
 row_folder(w, sizeof w);
 many_files(w, "k", FILES_MANY);
 walk_side(r, WPE_CK_THEN, w);
 many_files(w, "n", BOUND_BIG - 1);
 walk_side(r, WPE_CK_NOW, w);
 for (i = 0; i < BOUND_BIG - 1; i++) {
  char f[64];
  WpeCkVerdict v;
  snprintf(f, sizeof f, "n%02d", i);
  if (kind_at(r, w, f, &v) == WPE_CK_CREATED) created++;
 }
 expect_count("the now bound", "new names found beside known ones", created, BOUND_BIG - 1);
 expect_count("the now bound", "now notes", wpe_ckrec_notes(r, WPE_CK_NOW, &notes), 0);
 many_files(w, "z", NEW_FEW + 1);
 walk_side(r, WPE_CK_NOW, w);
 expect_count("the now bound", "now notes when new names pass the bound", wpe_ckrec_notes(r, WPE_CK_NOW, &notes), 1);
 rows++;
 if (notes && notes[0].why != WPE_CK_WHY_BOUND) say_fail("the now bound", "the note is not the bound's");
 expect_count("the now bound", "whole after a bound", wpe_ckrec_whole(r), 0);
 wpe_ckrec_free(r);
}

/** A removed name in a folder read to the end is "cannot say" when the review's bound cut another place. */
static void row_removed_beside_a_cut_place(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 make_folder(w, "a");
 put_file(w, "gone", "G\n");
 walk_side(r, WPE_CK_THEN, w);
 remove_file(w, "gone");
 {
  int i;
  for (i = 0; i < BOUND_BIG + 1; i++) {
   char f[64];
   snprintf(f, sizeof f, "a/n%02d", i);
   put_file(w, f, "n\n");
  }
 }
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("removed beside a cut place", r, w, "gone", WPE_CK_CANNOT_SAY);
 expect_why("removed beside a cut place", r, w, "gone", WPE_CK_WHY_BOUND);
 wpe_ckrec_free(r);
}

/**
 * clear_seen_hook - Stop playing a system whose birth time proves nothing, or only goes back.
 *
 * What the user gets: the rows after this one judge identity on the file
 * system they really run on.  The hook is a lie told to every look made while
 * it is set, so a row that sets it clears it on every way out of itself, and
 * the clearing lives here in one place instead of one copy per path.
 */
static void clear_seen_hook(void)
{
 (void)test_seam_lane_restore(SEAM_PROGRAM);
}

/**
 * play_back_only_system - Play FreeBSD: the owner can move a birth back and no call moves it forward.
 *
 * Every look made until clear_seen_hook reads its statx birth as back-only,
 * which is how the real system's stat reports it there.
 */
static void play_back_only_system(void)
{
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_BIRTH_BACK_ONLY);
}

/**
 * row_claimed_removal_under_a_cut - A removal a new name claims, in a review the bound cut.
 *
 * What the user gets: an answer for the file the run removed, even when a file
 * the review found looks like it.  A system that hands a removed file's number
 * back to the next file made, and whose birth time proves nothing (the three
 * BSDs and macOS, and any file system that keeps no birth), lets the new name
 * claim the removed one.  The review was cut, so nobody can tell a move from a
 * number that came back: the removed name reads CANNOT_SAY with the bound's
 * cause instead of going silent, and the new name, whose bytes are others, is
 * kept as one that may be the removed file.  The row plays that system with the identity owner's own hook, and skips by name on a
 * file system that never gives a number back.
 */
static void row_claimed_removal_under_a_cut(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], f[64];
 WpeCkRecord *r = new_record(BOUND_BIG);
 struct stat removed, taken;
 const char *row = "a claimed removal under a cut";
 int i, reused;
 row_folder(w, sizeof w);
 make_folder(w, "a");
 put_file(w, "gone", "GONE\n");
 path_of(p, sizeof p, w, "gone");
 if (stat(p, &removed) != 0) {
  say_fail(row, "stat gone: %s", strerror(errno));
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_NO_BIRTH);
 walk_side(r, WPE_CK_THEN, w);
 remove_file(w, "gone");
 /* the next file made is the one a recycling system gives the number to, and
    it sits in a folder the walk reads to its end, so the cut below never hides it */
 put_file(w, "a/taken", "T\n");
 path_of(p, sizeof p, w, "a/taken");
 if (stat(p, &taken) != 0) {
  say_fail(row, "stat a/taken: %s", strerror(errno));
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 reused = removed.st_dev == taken.st_dev && removed.st_ino == taken.st_ino;
 if (!test_observation(reused, row, "this folder's file system never gives a removed file's number back")) {
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 make_folder(w, "a/deep");
 for (i = 0; i < BOUND_BIG + 1; i++) {
  snprintf(f, sizeof f, "a/deep/n%02d", i);
  put_file(w, f, "n\n");
 }
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind(row, r, w, "gone", WPE_CK_CANNOT_SAY);
 expect_why(row, r, w, "gone", WPE_CK_WHY_BOUND);
 expect_kind(row, r, w, "a/taken", WPE_CK_MAYBE_COPY);
 wpe_ckrec_free(r);
}

/**
 * later_birth_possible - Can a row about a birth that goes later run on this system and folder?
 * @w: the row's folder; @row: the name a skip carries.
 *
 * What the user gets: a row that plays FreeBSD says by name where it cannot
 * (macOS, a build with no birth, a file system with none) instead of failing
 * for a reason that is the system's.
 * Return: 1 when the row can run.
 */
static int later_birth_possible(const char *w, const char *row)
{
 if (!test_observation(seen_rows_birth_back_only_route(), row, "a birth time can go either way on this system"))
  return 0;
 return test_observation(seen_rows_birth_fact(w) != SEEN_BIRTH_ABSENT, row, "this folder's file system keeps no birth time");
}

/** Did the file system give the removed object's device and number to the object made after it? */
static int number_came_back(const struct stat *removed, const struct stat *made)
{
 return removed->st_dev == made->st_dev && removed->st_ino == made->st_ino;
}

/** Is the birth of the second look later than the first's? */
static int birth_is_later(const WpeSeen *first, const WpeSeen *second)
{
 if (second->seen_birth.tv_sec != first->seen_birth.tv_sec)
  return second->seen_birth.tv_sec > first->seen_birth.tv_sec;
 return second->seen_birth.tv_nsec > first->seen_birth.tv_nsec;
}

/**
 * later_birth_reached - Did the row make the two objects it is about: one number, a later birth?
 * @removed/@made: what stat said of each; @first/@second: what the identity owner looked at.
 *
 * Two births on one tick of the file system's clock prove nothing in either
 * direction, so that is a skip by name and not a failure.
 * Return: 1 when the row may go on.
 */
static int later_birth_reached(const char *row, const struct stat *removed, const struct stat *made,
                               const WpeSeen *first, const WpeSeen *second)
{
 if (!test_observation(number_came_back(removed, made), row, "this folder's file system never gives a removed file's number back"))
  return 0;
 return test_observation(birth_is_later(first, second), row, "the two births fall on one tick of the clock here");
}

/**
 * removal_beside_a_later_birth - Remove a file, make another that takes its number, on a system where a birth only goes back.
 * @row: the row's name; @made_text: the text of the file made after the removal; @made_want: the verdict it must get.
 *
 * What the user gets: a file the run removed is told as removed even when a
 * file the run made afterwards took its number.  FreeBSD hands the number
 * back and cannot prove the two objects apart by equality, but no call moves
 * a birth forward, so the newer birth proves another object.  The row plays
 * that system with the identity owner's own hook.  The text of the new file
 * decides whether it can be a copy: another size is CREATED, the same size is
 * MAYBE_COPY (kept), and the removed name reads REMOVED_NO_COPY either way.
 */
static void removal_beside_a_later_birth(const char *row, const char *made_text, int made_want)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 struct stat removed, made;
 WpeSeen first, second;
 row_folder(w, sizeof w);
 make_folder(w, "a");
 put_file(w, "gone", "GONE\n");
 if (!later_birth_possible(w, row)) {
  wpe_ckrec_free(r);
  return;
 }
 play_back_only_system();
 path_of(p, sizeof p, w, "gone");
 if (stat(p, &removed) != 0 || wpe_seen_look_name(p, 0, &first) != 0) {
  say_fail(row, "look at gone: %s", strerror(errno));
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 walk_side(r, WPE_CK_THEN, w);
 remove_file(w, "gone");
 put_file(w, "a/taken", made_text);
 path_of(p, sizeof p, w, "a/taken");
 if (stat(p, &made) != 0 || wpe_seen_look_name(p, 0, &second) != 0) {
  say_fail(row, "look at a/taken: %s", strerror(errno));
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 if (!later_birth_reached(row, &removed, &made, &first, &second)) {
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind(row, r, w, "gone", WPE_CK_REMOVED_NO_COPY);
 expect_kind(row, r, w, "a/taken", made_want);
 wpe_ckrec_free(r);
}

/** A removal beside a later birth, the new file another size: the removed file is told, the new one is new. */
static void row_removed_beside_a_later_birth(void)
{
 removal_beside_a_later_birth("a removal beside a later birth", "A LONGER TEXT THAN GONE\n", WPE_CK_CREATED);
}

/** The same with a file as large as the removed one: it may be a copy, so r keeps it. */
static void row_removed_beside_a_later_birth_same_size(void)
{
 removal_beside_a_later_birth("a removal beside a later birth, same size", "GONE\n", WPE_CK_MAYBE_COPY);
}

/**
 * row_removed_folder_beside_a_later_birth - A removed folder, and a folder that took its number.
 *
 * What the user gets: the same answer for a folder as for a file.  A file in a
 * folder the run removed is told as removed, and a file in the folder the run
 * made after it is new, instead of the new folder reading as the old one moved
 * (which says MOVED for a file that is new, and nothing for the one removed).
 */
static void row_removed_folder_beside_a_later_birth(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a removed folder beside a later birth";
 struct stat removed, made;
 WpeSeen first, second;
 row_folder(w, sizeof w);
 make_folder(w, "d");
 put_file(w, "d/x", "X\n");
 if (!later_birth_possible(w, row)) {
  wpe_ckrec_free(r);
  return;
 }
 play_back_only_system();
 path_of(p, sizeof p, w, "d");
 if (stat(p, &removed) != 0 || wpe_seen_look_name(p, 0, &first) != 0) {
  say_fail(row, "look at d: %s", strerror(errno));
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 walk_side(r, WPE_CK_THEN, w);
 remove_file(w, "d/x");
 remove_entry_quiet(w, "d");
 make_folder(w, "e");
 put_file(w, "e/x", "NEW\n");
 path_of(p, sizeof p, w, "e");
 if (stat(p, &made) != 0 || wpe_seen_look_name(p, 0, &second) != 0) {
  say_fail(row, "look at e: %s", strerror(errno));
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 if (!later_birth_reached(row, &removed, &made, &first, &second)) {
  clear_seen_hook();
  wpe_ckrec_free(r);
  return;
 }
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind(row, r, w, "d/x", WPE_CK_REMOVED_NO_COPY);
 expect_kind(row, r, w, "e/x", WPE_CK_CREATED);
 wpe_ckrec_free(r);
}

/**
 * row_removed_folder_with_no_birth - A removed folder, and a new one with its number, where no birth time is kept.
 *
 * What the user gets: on OpenBSD the file that was in the removed folder is told as removed, and what the run made is
 * new.  It used to read as the old folder moved, and the removed file was not in the review.
 */
static void row_removed_folder_with_no_birth(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a removed folder with no birth time";
 struct stat removed, made;
 struct timespec date;
 row_folder(w, sizeof w);
 make_folder(w, "d");
 put_file(w, "d/x", "X\n");
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_NO_BIRTH);
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "d");
 if (stat(p, &removed) != 0) say_fail(row, "stat d: %s", strerror(errno));
 date = WPE_STAT_MTIM(&removed);
 wait_for_a_new_date(w, &date);   /* before the removal: its own file must not take the number d gives back */
 remove_file(w, "d/x");
 remove_entry_quiet(w, "d");
 make_folder(w, "e");
 put_file(w, "e/x", "NEW\n");
 path_of(p, sizeof p, w, "e");
 if (stat(p, &made) != 0) say_fail(row, "stat e: %s", strerror(errno));
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 if (test_observation(number_came_back(&removed, &made), row, "this folder's file system never gives a removed file's number back")) {
  expect_kind(row, r, w, "d/x", WPE_CK_REMOVED_NO_COPY);
  expect_kind(row, r, w, "e", WPE_CK_CREATED);
 }
 wpe_ckrec_free(r);
}

/**
 * row_moved_folder_with_no_birth - The guard of the row above: a folder that moved is still told as moved there.
 * @more: a file came into it after the move, so its own date is another one.
 */
static void row_moved_folder_with_no_birth(int more)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = more ? "a moved folder with a new file and no birth time" : "a moved folder with no birth time";
 row_folder(w, sizeof w);
 make_folder(w, "d");
 make_folder(w, "d/in");
 put_file(w, "d/in/x", "X\n");
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_NO_BIRTH);
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "d", "e");
 if (more) put_file(w, "e/new", "NEW\n");
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind(row, r, w, "e", WPE_CK_MOVED);
 expect_kind(row, r, w, "e/in/x", WPE_CK_MOVED);
 expect_kind(row, r, w, "d/in/x", ROW_NO_VERDICT);
 if (more) expect_kind(row, r, w, "e/new", WPE_CK_CREATED);
 wpe_ckrec_free(r);
}

/**
 * row_a_rename_on_a_back_only_birth -A rename keeps its birth, so it is still a move on FreeBSD.
 *
 * What the user gets: the guard against a question that is too eager.  A file
 * the run renamed keeps its birth time, so on a system where a birth only goes
 * back the two looks agree and the new name is still MOVED, with no row of its
 * own for the old name.  Green before the fix and after: it pins that the new
 * question never turns a real move into a removal.
 */
static void row_a_rename_on_a_back_only_birth(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a rename on a back-only birth";
 row_folder(w, sizeof w);
 put_file(w, "a.c", "USER\n");
 if (!later_birth_possible(w, row)) {
  wpe_ckrec_free(r);
  return;
 }
 play_back_only_system();
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "a.c", "b.c");
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind(row, r, w, "b.c", WPE_CK_MOVED);
 expect_kind(row, r, w, "a.c", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/** bring_in - Put @rel of the folder @out into @w: an object older than the run that the checkpoint never listed. */
static void bring_in(const char *out, const char *w, const char *rel)
{
 char a[NAME_MAX_TEST], b[NAME_MAX_TEST];
 path_of(a, sizeof a, out, rel);
 path_of(b, sizeof b, w, rel);
 if (rename(a, b) != 0) say_fail("setup", "rename %s: %s", a, strerror(errno));
}

/**
 * wait_for_a_later_run - Return once a run that begins now begins after the file @st was written.
 *
 * A record takes its beginning from the coarse clock, and a system may stamp its files with a finer one.
 */
static void wait_for_a_later_run(const struct stat *st)
{
 struct timespec date = WPE_STAT_MTIM(st);
 WpeSeenMoment now;
 long i;
 for (i = 0; i < DATE_TRIES; i++) {
  wpe_seen_moment_now(&now);
  if (now.moment_at.tv_sec > date.tv_sec ||
      (now.moment_at.tv_sec == date.tv_sec && now.moment_at.tv_nsec > date.tv_nsec)) return;
 }
 say_fail("setup", "no run begins after the file was written");
}

/** tool_side - Fill a side the way git's list does: the @n files @names of @w, and nothing else is there. */
static void tool_side(WpeCkRecord *r, WpeCkSide side, const char *w, const char *const *names, int n)
{
 int i;
 if (side == WPE_CK_NOW) wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, side, w);
 for (i = 0; i < n; i++) list_one(r, side, w, names[i]);
 wpe_ckrec_complete(r, side, w);
}

/**
 * row_folders_the_checkpoint_did_not_list - A folder of his that no list names is called moved only for what it holds.
 *
 * git names no empty folder.  With a new file in it (or in a folder inside it) it is his, and was there all the
 * time; with a file older than the run in it, it came from somewhere, and so did every folder around that file.
 */
static void row_folders_the_checkpoint_did_not_list(void)
{
 static const char row[] = "folders the checkpoint did not list";
 static const char *const names[] = { "old/in/f.txt", "came/in/his.txt", "came/new.txt" };
 char w[NAME_MAX_TEST], out[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r;
 struct stat st;
 row_folder(w, sizeof w);
 row_folder(out, sizeof out);
 if (!test_observation(seen_rows_birth_fact(w) == SEEN_BIRTH_TRUSTED, row, "a file's birth time proves its age here"))
  return;
 make_folder(out, "old");
 make_folder(out, "old/in");
 make_folder(out, "came");
 make_folder(out, "came/in");
 put_file(out, "came/in/his.txt", "USER\n");
 path_of(p, sizeof p, out, "came/in/his.txt");
 if (stat(p, &st) != 0) say_fail("setup", "stat %s: %s", p, strerror(errno));
 wait_for_a_later_run(&st);
 r = new_record(BOUND_BIG);
 tool_side(r, WPE_CK_THEN, w, NULL, 0);
 bring_in(out, w, "old");
 bring_in(out, w, "came");
 put_file(w, "old/in/f.txt", "RUN\n");
 put_file(w, "came/new.txt", "RUN\n");
 tool_side(r, WPE_CK_NOW, w, names, (int)(sizeof names / sizeof *names));
 expect_kind(row, r, w, "old", ROW_NO_VERDICT);
 expect_kind(row, r, w, "old/in", ROW_NO_VERDICT);
 expect_kind(row, r, w, "old/in/f.txt", WPE_CK_CREATED);
 expect_kind(row, r, w, "came", WPE_CK_MOVED);
 expect_kind(row, r, w, "came/in", WPE_CK_MOVED);
 expect_kind(row, r, w, "came/in/his.txt", WPE_CK_MOVED);
 expect_kind(row, r, w, "came/new.txt", WPE_CK_CREATED);
 wpe_ckrec_free(r);
}

/**
 * row_older_file_in_a_folder_that_was_there - The file came, the folder did not.
 *
 * git's list of untracked files names neither a folder of tracked files nor an empty one, and the checkpoint saw both
 * when it noted the folders' bits.  What the user gets: an older file the run moves into one is named itself, and his
 * folder is not called moved here.
 */
static void row_older_file_in_a_folder_that_was_there(void)
{
 static const char row[] = "an older file in a folder that was there";
 static const char *const names[] = { "src/his.txt", "src/came/deep.txt" };
 char w[NAME_MAX_TEST], out[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r;
 WpeCkVerdict v;
 struct stat st;
 row_folder(w, sizeof w);
 row_folder(out, sizeof out);
 if (!test_observation(seen_rows_birth_fact(w) == SEEN_BIRTH_TRUSTED, row, "a file's birth time proves its age here"))
  return;
 make_folder(w, "src");
 make_folder(out, "src");
 make_folder(out, "src/came");
 put_file(out, "src/came/deep.txt", "USER\n");
 put_file(out, "src/his.txt", "USER\n");
 path_of(p, sizeof p, out, "src/his.txt");
 if (stat(p, &st) != 0) say_fail("setup", "stat %s: %s", p, strerror(errno));
 wait_for_a_later_run(&st);
 r = new_record(BOUND_BIG);
 tool_side(r, WPE_CK_THEN, w, NULL, 0);
 path_of(p, sizeof p, w, "src");
 wpe_ckrec_folder_bits(r, p, 0700);
 bring_in(out, w, "src/his.txt");
 bring_in(out, w, "src/came");
 tool_side(r, WPE_CK_NOW, w, names, (int)(sizeof names / sizeof *names));
 expect_kind(row, r, w, "src", ROW_NO_VERDICT);
 expect_kind(row, r, w, "src/his.txt", WPE_CK_MOVED);
 if (kind_at(r, w, "src/his.txt", &v) == WPE_CK_MOVED) expect_count(row, "under_folder of the file", v.under_folder, 0);
 expect_kind(row, r, w, "src/came", WPE_CK_MOVED);
 if (kind_at(r, w, "src/came/deep.txt", &v) == WPE_CK_MOVED)
  expect_count(row, "under_folder of a file in a folder that came", v.under_folder, 1);
 wpe_ckrec_free(r);
}

/**
 * row_older_folder_nobody_read_came_in - A folder git ignores came inside another, older than the run.
 *
 * The ones there before the run are in the checkpoint's list, empty or not.  What the user gets: the folder round one
 * that is new to the list is said to have come, as it is for an ignored file.
 */
static void row_older_folder_nobody_read_came_in(void)
{
 static const char row[] = "an older ignored folder came in";
 char w[NAME_MAX_TEST], out[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r;
 struct stat st;
 row_folder(w, sizeof w);
 row_folder(out, sizeof out);
 if (!test_observation(seen_rows_birth_fact(w) == SEEN_BIRTH_TRUSTED, row, "a file's birth time proves its age here"))
  return;
 make_folder(out, "came");
 make_folder(out, "came/build");
 put_file(out, "came/build/x.o", "OBJECT\n");
 path_of(p, sizeof p, out, "came/build/x.o");
 if (stat(p, &st) != 0) say_fail("setup", "stat %s: %s", p, strerror(errno));
 wait_for_a_later_run(&st);
 r = new_record(BOUND_BIG);
 tool_side(r, WPE_CK_THEN, w, NULL, 0);
 bring_in(out, w, "came");
 put_file(w, "came/new.txt", "RUN\n");
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 list_one(r, WPE_CK_NOW, w, "came/new.txt");
 path_of(p, sizeof p, w, "came/build");
 wpe_ckrec_unread(r, WPE_CK_NOW, p);
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind(row, r, w, "came", WPE_CK_MOVED);
 expect_kind(row, r, w, "came/build", WPE_CK_MOVED);
 expect_kind(row, r, w, "came/new.txt", WPE_CK_CREATED);
 wpe_ckrec_free(r);
}

/**
 * row_empty_folder_a_walk_did_not_see - A walk lists empty folders too, so an older one it did not list came in.
 */
static void row_empty_folder_a_walk_did_not_see(void)
{
 static const char row[] = "an empty folder a walk did not see";
 char w[NAME_MAX_TEST], out[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r;
 struct stat st;
 row_folder(w, sizeof w);
 row_folder(out, sizeof out);
 if (!test_observation(seen_rows_birth_fact(w) == SEEN_BIRTH_TRUSTED, row, "a file's birth time proves its age here"))
  return;
 make_folder(w, "his");
 make_folder(out, "came");
 path_of(p, sizeof p, out, "came");
 if (stat(p, &st) != 0) say_fail("setup", "stat %s: %s", p, strerror(errno));
 wait_for_a_later_run(&st);
 r = new_record(BOUND_BIG);
 walk_side(r, WPE_CK_THEN, w);
 bring_in(out, w, "came");
 put_file(w, "his/new.txt", "RUN\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind(row, r, w, "came", WPE_CK_MOVED);
 expect_kind(row, r, w, "his", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/**
 * row_order_on_a_back_only_system - The verdicts do not depend on the order the files were made, on FreeBSD's rules.
 *
 * What the user gets: the same answer whichever of the new files the file
 * system gave a removed file's number to.  This is the red a FreeBSD run
 * reported; the run here plays that system's birth rule and so guards the
 * reported symptom on every Linux run, not only the synthetic row.
 */
/* What row_order's run is: two names replaced, two removed with no copy and
   three created.  Equal answers in every order are not enough on their own:
   the three orders can agree on a wrong story, two removed names silent. */
#define ORDER_TRUE_STORY \
 "a.c=REPLACED;b.c=REMOVED_NO_COPY;c.c=REPLACED;d.c=REMOVED_NO_COPY;" \
 "n0.c=CREATED;n1.c=CREATED;n2.c=CREATED;"

static void row_order_on_a_back_only_system(void)
{
 static const int first[] = { 0, 1, 2, 3 };
 const char *row = "order on a back-only system";
 char story[1024], w[NAME_MAX_TEST];
 play_back_only_system();
 expect_one_text_in_every_order(row, seen_rows_birth_fact(dir) != SEEN_BIRTH_TRUSTED);
 /* The true story needs a birth that can only go back: where the play
    cannot give one (NetBSD, OpenBSD, a file system with no birth) the
    orders agreeing is all this row can ask. */
 row_folder(w, sizeof w);
 if (!later_birth_possible(w, row)) {
  clear_seen_hook();
  return;
 }
 order_text(first, 0, story, sizeof story);
 rows++;
 if (strcmp(story, ORDER_TRUE_STORY) != 0)
  say_fail("order on a back-only system", "the run's story is not the true one:\n  got  %s\n  want %s",
           story, ORDER_TRUE_STORY);
 clear_seen_hook();
}

/**
 * row_order_with_no_birth - Every removed file is told as removed where the file system keeps no birth time.
 *
 * What the user gets: on OpenBSD a file the run removed is not answered by a
 * new file that took its number.  It used to be told as "moved by the run",
 * for one file or another by the order the files were made in, and the file
 * itself was missing from the review.
 */
static void row_order_with_no_birth(void)
{
 static const int first[] = { 0, 1, 2, 3 };
 const char *row = "order with no birth time";
 char story[1024];
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_NO_BIRTH);
 expect_one_text_in_every_order(row, 1);
 order_text(first, 1, story, sizeof story);
 clear_seen_hook();
 rows++;
 if (strcmp(story, ORDER_TRUE_STORY) != 0)
  say_fail(row, "the run's story is not the true one:\n  got  %s\n  want %s", story, ORDER_TRUE_STORY);
}

/**
 * row_replaced_names_its_source - A name another file was moved over names where that file came from.
 *
 * What the user gets: when the run moves b.c over a c.c that was already
 * there, the sentence for c.c names b.c, the file the checkpoint listed.  The
 * claim lets b.c go without a row of its own, so its name must be said
 * somewhere; saying "another file" left the user not knowing b.c had gone.
 */
static void row_replaced_names_its_source(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], line[WPE_CK_SENTENCE_MAX];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a replaced name names its source";
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 put_file(w, "b.c", "BEE\n");
 put_file(w, "c.c", "SEA, THE OLD ONE\n");
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "b.c", "c.c");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind(row, r, w, "c.c", WPE_CK_REPLACED);
 expect_kind(row, r, w, "b.c", ROW_NO_VERDICT);
 path_of(p, sizeof p, w, "c.c");
 rows++;
 if (!wpe_ckrec_verdict_of(r, p, &v) || v.from == NULL) {
  say_fail(row, "the verdict of c.c carries no source");
  wpe_ckrec_free(r);
  return;
 }
 (void)wpe_ckrec_sentence(line, sizeof line, &v);
 rows++;
 if (!strstr(line, v.from)) say_fail(row, "the sentence does not name the file that moved here: %s", line);
 wpe_ckrec_free(r);
}

/**
 * row_replaced_folder_names_its_source - A folder moved over another folder is not silent either.
 *
 * What the user gets: the same as for a file.  An empty folder b renamed over
 * an empty folder c leaves one verdict, for c, and b is named nowhere else, so
 * c's sentence must name b.
 */
static void row_replaced_folder_names_its_source(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], line[WPE_CK_SENTENCE_MAX];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a replaced folder names its source";
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 make_folder(w, "b");
 make_folder(w, "c");
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "b", "c");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind(row, r, w, "c", WPE_CK_REPLACED);
 expect_kind(row, r, w, "b", ROW_NO_VERDICT);
 path_of(p, sizeof p, w, "c");
 rows++;
 if (!wpe_ckrec_verdict_of(r, p, &v) || v.from == NULL) {
  say_fail(row, "the verdict of c carries no source");
  wpe_ckrec_free(r);
  return;
 }
 rows++;
 if (wpe_ckrec_sentence(line, sizeof line, &v) <= 0) {
  say_fail(row, "the verdict of c has no sentence");
  wpe_ckrec_free(r);
  return;
 }
 rows++;
 if (!strstr(line, v.from)) say_fail(row, "the sentence does not name the folder that moved here: %s", line);
 wpe_ckrec_free(r);
}

/**
 * row_folder_renamed_under_a_cut - A folder renamed, in a review the bound cut, with no birth time.
 *
 * What the user gets: an answer for every name the checkpoint listed, even when
 * the name moved with its folder and the review stopped early.  Renaming a
 * folder leaves the status-change time of the files inside it alone, so on a
 * system that keeps no birth time the two looks of such a file agree on every
 * field the judge reads and agreement alone says SAME.  That is not proof: a
 * number the file system gave back to a file the run made agrees the same way,
 * which is what the row above is about.  So the claim is not proven, a review
 * the bound cut cannot tell this move from a removal, and the old name reads
 * CANNOT_SAY with the bound's cause instead of going silent, while the new name
 * still reads MOVED.  The row plays that system with the identity owner's own
 * hook, so it runs on a file system that keeps a birth time too.
 */
static void row_folder_renamed_under_a_cut(void)
{
 char w[NAME_MAX_TEST], f[64];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a renamed folder's child under a cut";
 int i;
 row_folder(w, sizeof w);
 make_folder(w, "a");
 put_file(w, "a/child", "CHILD\n");
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_NO_BIRTH);
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "a", "b");
 /* the bound is spent below the renamed folder, so the folder and the child in
    it are both listed before the walk stops */
 make_folder(w, "b/deep");
 for (i = 0; i < BOUND_BIG + 1; i++) {
  snprintf(f, sizeof f, "b/deep/n%02d", i);
  put_file(w, f, "n\n");
 }
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind(row, r, w, "b", WPE_CK_MOVED);
 expect_kind(row, r, w, "b/child", WPE_CK_MOVED);
 expect_kind(row, r, w, "a/child", WPE_CK_CANNOT_SAY);
 expect_why(row, r, w, "a/child", WPE_CK_WHY_BOUND);
 wpe_ckrec_free(r);
}

/**
 * birth_time_here - Can a look in this row's folder prove an object is the one?
 * @w: the row's folder; @rel: a name in it to look at; @row: the name a skip carries.
 *
 * What the user gets: a row whose answer rests on a birth time says by name
 * when the file system keeps none, instead of failing for a reason that is the
 * system's and not the record's.
 * Return: 1 when a birth time is there to judge with.
 */
static int birth_time_here(const char *w, const char *rel, const char *row)
{
 char p[NAME_MAX_TEST];
 WpeSeen seen;

 path_of(p, sizeof p, w, rel);
 if (wpe_seen_look_name(p, 0, &seen) != 0) {
  say_fail(row, "look %s: %s", rel, strerror(errno));
  return 0;
 }
 return test_observation(seen.seen_has_birth, row, "this folder's file system keeps no birth time");
}

/**
 * row_proven_rename_under_a_cut - A rename the birth time proves, in a review the bound cut.
 *
 * What the user gets: a file the run renamed is still told as moved when the
 * review stopped early, and the name it had is not a second row of its own.
 * The proof is the birth time the file system keeps, so this row plays no
 * hook: the object at the new name is the object the checkpoint saw, and that
 * answer does not wait on how far the review read.  Losing it would turn every
 * rename in a workspace too large for one review into a "cannot say", so the
 * user would be asked about a file that is sitting under the name the run gave
 * it, and a revert would leave the old name alone as though nothing held it.
 * The row skips by name on a file system that keeps no birth time.
 */
static void row_proven_rename_under_a_cut(void)
{
 char w[NAME_MAX_TEST], f[64];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a proven rename under a cut";
 int i;
 row_folder(w, sizeof w);
 make_folder(w, "a");
 put_file(w, "a/notes", "USER\n");
 if (!birth_time_here(w, "a/notes", row)) {
  wpe_ckrec_free(r);
  return;
 }
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "a/notes", "a/notes.moved");
 /* the bound is spent in a deeper folder, so the folder of the rename is read to its end */
 make_folder(w, "a/deep");
 for (i = 0; i < BOUND_BIG + 1; i++) {
  snprintf(f, sizeof f, "a/deep/n%02d", i);
  put_file(w, f, "n\n");
 }
 walk_side(r, WPE_CK_NOW, w);
 expect_kind(row, r, w, "a/notes.moved", WPE_CK_MOVED);
 expect_kind(row, r, w, "a/notes", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/**
 * row_proven_claim_survives_a_later_one - Two names claim one old name in a review the bound cut.
 *
 * What the user gets: one row for the file the run moved, and no question about
 * the name it had.  A file moved out of a folder the run then renamed leaves
 * two names claiming the old one: the name it moved to, which proves the move,
 * and a new file at its old place below the renamed folder, which the review
 * reads as a move of the same old name and proves nothing.  The proof the first
 * claim gave is kept, so a workspace too large for one review does not ask about
 * a file that is sitting under the name the run gave it.  The row skips by name
 * on a file system that keeps no birth time, where no claim can be proven.
 */
static void row_proven_claim_survives_a_later_one(void)
{
 char w[NAME_MAX_TEST], f[64];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "a proven claim beside a later one";
 int i;
 row_folder(w, sizeof w);
 make_folder(w, "d");
 put_file(w, "d/f.c", "USER\n");
 if (!birth_time_here(w, "d/f.c", row)) {
  wpe_ckrec_free(r);
  return;
 }
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "d/f.c", "b.c");
 rename_to(w, "d", "e");
 put_file(w, "e/f.c", "BRAND NEW\n");
 /* the bound is spent in a deeper folder, so the folders of both claims are read to their end */
 make_folder(w, "e/deep");
 for (i = 0; i < BOUND_BIG + 1; i++) {
  snprintf(f, sizeof f, "e/deep/n%02d", i);
  put_file(w, f, "n\n");
 }
 walk_side(r, WPE_CK_NOW, w);
 expect_kind(row, r, w, "b.c", WPE_CK_MOVED);
 expect_kind(row, r, w, "e/f.c", WPE_CK_MOVED);
 expect_kind(row, r, w, "d/f.c", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/** A folder a tool ignored, replaced by another folder, keeps its cause: nothing under it is new. */
static void row_unread_folder_replaced(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 make_folder(w, "build");
 put_file(w, "build/x", "USER\n");
 wpe_ckrec_tool_begin(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "build");
 wpe_ckrec_unread(r, WPE_CK_THEN, p);
 wpe_ckrec_complete(r, WPE_CK_THEN, w);
 rename_to(w, "build", "b2");
 make_folder(w, "build");
 rename_to(w, "b2/x", "build/x");
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 path_of(p, sizeof p, w, "build/x");
 wpe_ckrec_listed(r, WPE_CK_NOW, p);
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind("a replaced ignored folder", r, w, "build/x", WPE_CK_CANNOT_SAY);
 expect_why("a replaced ignored folder", r, w, "build/x", WPE_CK_WHY_NOT_LISTED);
 wpe_ckrec_free(r);
}

/** An ignored file is present on both sides: never removed, never new. */
static void row_ignored_files_on_both_sides(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], q[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 put_file(w, "foo.o", "OBJ\n");
 path_of(p, sizeof p, w, "foo.o");
 wpe_ckrec_tool_begin(r, WPE_CK_THEN, w);
 wpe_ckrec_listed_ignored(r, WPE_CK_THEN, p);
 wpe_ckrec_complete(r, WPE_CK_THEN, w);
 put_file(w, "bar.o", "NEW OBJ\n");
 path_of(q, sizeof q, w, "bar.o");
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 wpe_ckrec_listed_ignored(r, WPE_CK_NOW, p);
 wpe_ckrec_listed_ignored(r, WPE_CK_NOW, q);
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind("an ignored file that stayed", r, w, "foo.o", ROW_NO_VERDICT);
 expect_kind("an ignored file the run made", r, w, "bar.o", ROW_NO_VERDICT);
 expect_count("ignored files", "whole", wpe_ckrec_whole(r), 1);
 wpe_ckrec_free(r);
}

/** A watched root that a link replaced is not walked as the checkpoint's folder. */
static void row_root_replaced_by_a_link(void)
{
 char w[NAME_MAX_TEST], other[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const WpeCkNote *notes;
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 make_folder(w, "out");
 put_file(w, "out/f.txt", "OWN\n");
 outside_folder(other, sizeof other);
 {
  char root[NAME_MAX_TEST], file[NAME_MAX_TEST], theirs[NAME_MAX_TEST];
  path_of(root, sizeof root, w, "out");
  path_of(theirs, sizeof theirs, other, "f.txt");
  wpe_ckrec_walk(r, WPE_CK_THEN, root);
  put_file(other, "f.txt", "THEIRS\n");
  rename_to(w, "out", "out.real");
  symlink_folder(w, "out", other);
  path_of(file, sizeof file, w, "out/f.txt");
  wpe_ckrec_now_begin(r);
  wpe_ckrec_walk(r, WPE_CK_NOW, root);
  expect_count("a root replaced by a link", "now notes", wpe_ckrec_notes(r, WPE_CK_NOW, &notes), 1);
  rows++;
  if (notes && notes[0].why != WPE_CK_WHY_ROOT_REPLACED) say_fail("root link", "the note is not the root's");
  rows++;
  if (wpe_ckrec_may_remove(r, file, &v)) say_fail("root link", "may_remove said yes under a replaced root");
 }
 wpe_ckrec_free(r);
}

/** A held file under a watched root that a link replaced is never read, diffed or restored. */
static void row_held_file_under_a_replaced_root(void)
{
 char w[NAME_MAX_TEST], other[NAME_MAX_TEST], root[NAME_MAX_TEST], file[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkVerdict v;
 size_t len;
 int image = -1;
 row_folder(w, sizeof w);
 make_folder(w, "out");
 put_file(w, "out/x.c", "SEED\n");
 outside_folder(other, sizeof other);
 put_file(other, "x.c", "THEIRS\n");
 path_of(root, sizeof root, w, "out");
 wpe_ckrec_walk(r, WPE_CK_THEN, root);
 hold_image(r, w, "out/x.c", 3);
 rename_to(w, "out", "out.real");
 symlink_folder(w, "out", other);
 wpe_ckrec_now_begin(r);
 wpe_ckrec_walk(r, WPE_CK_NOW, root);
 path_of(file, sizeof file, w, "out/x.c");
 expect_kind("held file under a replaced root", r, w, "out/x.c", WPE_CK_CANNOT_SAY);
 expect_why("held file under a replaced root", r, w, "out/x.c", WPE_CK_WHY_ROOT_REPLACED);
 rows++;
 if (wpe_ckrec_may_restore(r, file, &image)) say_fail("replaced root", "may_restore said yes");
 rows++;
 if (wpe_ckrec_now_text(r, 3, &len, &v) != NULL) say_fail("replaced root", "now_text read the file behind the link");
 rows++;
 if (v.kind != WPE_CK_CANNOT_SAY) say_fail("replaced root", "now_text did not say it cannot say");
 wpe_ckrec_free(r);
}

/** Which verdicts are about a path that is not there now: the answer the jump list uses. */
static void row_gone_kinds(void)
{
 rows++;
 if (!wpe_ckrec_kind_is_gone(WPE_CK_REMOVED) || !wpe_ckrec_kind_is_gone(WPE_CK_REMOVED_NO_COPY) ||
     !wpe_ckrec_kind_is_gone(WPE_CK_MOVED_HIDDEN))
  say_fail("gone kinds", "a removed or hidden-moved path is said to be there");
 rows++;
 if (wpe_ckrec_kind_is_gone(WPE_CK_CREATED) || wpe_ckrec_kind_is_gone(WPE_CK_MOVED) ||
     wpe_ckrec_kind_is_gone(WPE_CK_STAYED) || wpe_ckrec_kind_is_gone(WPE_CK_REPLACED))
  say_fail("gone kinds", "a path that is there is said to be gone");
}

/** note_made - Tell the owner of the editor's own names that the editor made @rel in @w. */
static void note_made(const char *w, const char *rel)
{
 char full[NAME_MAX_TEST];

 path_of(full, sizeof full, w, rel);
 wpe_own_made(full);
}

/** A listed file renamed to a name the editor made gets its own verdict, on the old name. */
static void row_renamed_to_a_hidden_name(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 wpe_own_begin(w);
 make_folder(w, "d");
 put_file(w, "d/notes.txt", "USER\n");
 walk_side(r, WPE_CK_THEN, w);
 note_made(w, "d/.ai-hook-notes");
 rename_to(w, "d/notes.txt", "d/.ai-hook-notes");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("renamed to a hidden name", r, w, "d/notes.txt", WPE_CK_MOVED_HIDDEN);
 expect_kind("the hidden name itself", r, w, "d/.ai-hook-notes", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/**
 * A name the run chose that looks like the editor's own is a name like any
 * other: the same rename to a name nobody noted is a move, and the new name is a row.
 */
static void row_renamed_to_a_look_alike_is_a_move(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 wpe_own_begin(w);
 make_folder(w, "d");
 put_file(w, "d/notes.txt", "USER\n");
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "d/notes.txt", "d/.ai-hook-notes");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("renamed to a look-alike: the new name", r, w, "d/.ai-hook-notes", WPE_CK_MOVED);
 expect_kind("renamed to a look-alike: the old name", r, w, "d/notes.txt", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/** `.git` is the editor's own name only at the repository root the run began with. */
static void row_git_folder_is_own_only_at_the_root(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 make_folder(w, ".git");
 put_file(w, ".git/HEAD", "ref\n");
 make_folder(w, "sub");
 put_file(w, "keep.c", "USER\n");
 wpe_own_begin(w);
 walk_side(r, WPE_CK_THEN, w);
 make_folder(w, "sub/.git");
 put_file(w, "sub/.git/config", "[core]\n");
 put_file(w, ".git/index", "x\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("a nested git folder's config", r, w, "sub/.git/config", WPE_CK_CREATED);
 expect_kind("the root's own git folder", r, w, ".git/index", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/**
 * A dot file or folder the run makes is a created path like any other; only the
 * editor's own names are no row (we_ai_ownnames.h).
 */
static void row_new_dot_paths_are_created(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 wpe_own_begin(w);
 put_file(w, "keep.c", "USER\n");
 walk_side(r, WPE_CK_THEN, w);
 put_file(w, ".newrc", "x\n");
 make_folder(w, ".husky");
 put_file(w, ".husky/pre-commit", "x\n");
 make_folder(w, ".github");
 make_folder(w, ".github/workflows");
 put_file(w, ".github/workflows/x.yml", "x\n");
 put_file(w, ".ai-hook-1-1", "x\n");
 put_file(w, ".ai-hook-2-2", "x\n");
 note_made(w, ".ai-hook-2-2");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("a new dot file", r, w, ".newrc", WPE_CK_CREATED);
 expect_kind("a file in a new dot folder", r, w, ".husky/pre-commit", WPE_CK_CREATED);
 expect_kind("a workflow in a new dot folder", r, w, ".github/workflows/x.yml", WPE_CK_CREATED);
 expect_kind("a look-alike of the editor's own copy", r, w, ".ai-hook-1-1", WPE_CK_CREATED);
 expect_kind("the editor's own copy", r, w, ".ai-hook-2-2", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/** dot_make_parents - Create each parent of a nested name-battery path. */
static void dot_make_parents(const char *w, const char *rel)
{
 char partial[NAME_MAX_TEST];
 char *slash;

 snprintf(partial, sizeof partial, "%s", rel);
 slash = strchr(partial, '/');
 while (slash) {
  *slash = '\0';
  make_folder(w, partial);
  *slash = '/';
  slash = strchr(slash + 1, '/');
 }
}

/** dot_case_relative - Put a shared table name at the root or two folders down. */
static void dot_case_relative(char *out, size_t n, const char *name, int deep)
{
 if (deep) snprintf(out, n, "one/two/%s", name);
 else snprintf(out, n, "%s", name);
}

/** dot_put_file - Create a table path after making any folders its spelling needs. */
static void dot_put_file(const char *w, const char *rel)
{
 dot_make_parents(w, rel);
 put_file(w, rel, "USER\n");
}

/**
 * dot_walk_case - One name must be a new review row unless the owner hides it.
 *
 * A fresh record for every case keeps the walk's entry bound out of this
 * battery.  The repository's root .git already exists at the first walk; every
 * other case is a path the run creates between the two walks.
 */
static void dot_walk_case(const WpeDotNameCase *item, int repository, int deep, int made)
{
 char w[NAME_MAX_TEST];
 char rel[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 int root_git;
 int want;

 row_folder(w, sizeof w);
 if (repository) make_folder(w, ".git");
 put_file(w, "keep.c", "USER\n");
 wpe_own_begin(w);
 walk_side(r, WPE_CK_THEN, w);
 dot_case_relative(rel, sizeof rel, item->relative, deep);
 root_git = repository && !deep && strcmp(item->relative, ".git") == 0;
 if (!root_git) dot_put_file(w, rel);
 if (made) note_made(w, rel);
 walk_side(r, WPE_CK_NOW, w);
 want = WPE_CK_CREATED;
 if (root_git || (made && item->hidden_when_made)) want = ROW_NO_VERDICT;
 expect_kind("rule 30 shared name battery", r, w, rel, want);
 wpe_ckrec_free(r);
}

/** row_dot_name_walk_battery - The record walk agrees with the owner over the one shared table. */
static void row_dot_name_walk_battery(void)
{
 size_t i;
 int repository;
 int deep;

 for (repository = 0; repository <= 1; repository++) {
  for (deep = 0; deep <= 1; deep++) {
   for (i = 0; i < WPE_DOT_NAME_COUNT; i++) dot_walk_case(&wpe_dot_name_cases[i], repository, deep, 0);
  }
 }
 for (deep = 0; deep <= 1; deep++) {
  for (i = 0; i < WPE_DOT_NAME_COUNT; i++) dot_walk_case(&wpe_dot_name_cases[i], 0, deep, 1);
 }
}

/** More hidden entries than the cap are said, not dropped in silence; a failed look is a note. */
static void row_hidden_cap_and_unlooked(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_SMALL);
 const WpeCkNote *notes;
 int i;
 row_folder(w, sizeof w);
 for (i = 0; i < BOUND_SMALL + 2; i++) {
  char f[32];
  snprintf(f, sizeof f, ".xwpe-held.%d", i);
  put_file(w, f, "h\n");
  note_made(w, f);
 }
 walk_side(r, WPE_CK_THEN, w);
 expect_count("hidden cap", "then notes", wpe_ckrec_notes(r, WPE_CK_THEN, &notes), 1);
 wpe_ckrec_free(r);
 r = new_record(BOUND_BIG);
 {
  char gone[NAME_MAX_TEST];
  path_of(gone, sizeof gone, w, "nowhere");
  wpe_ckrec_complete(r, WPE_CK_THEN, gone);
 }
 expect_count("a folder that cannot be looked at", "then notes", wpe_ckrec_notes(r, WPE_CK_THEN, &notes), 1);
 wpe_ckrec_free(r);
}

/* ---- the editor's own places ------------------------------------------------ */

#define PLACE_NAME "st"

/** A row's workspace with the editor's own folder in it: "st" holding st/f.txt, named a place, plus t.c. */
static void place_workspace(char *w, size_t n)
{
 row_folder(w, n);
 make_folder(w, PLACE_NAME);
 put_file(w, PLACE_NAME "/f.txt", "own\n");
 put_file(w, "t.c", "USER\n");
 wpe_own_begin(w);
 {
  char p[NAME_MAX_TEST];
  path_of(p, sizeof p, w, PLACE_NAME);
  wpe_own_place(p);
 }
}

/** The checkpoint's side by a tool's list: t.c and the editor's own file, then the workspace complete. */
static void place_then_by_tool(WpeCkRecord *r, const char *w)
{
 wpe_ckrec_tool_begin(r, WPE_CK_THEN, w);
 list_one(r, WPE_CK_THEN, w, "t.c");
 list_one(r, WPE_CK_THEN, w, PLACE_NAME "/f.txt");
 wpe_ckrec_complete(r, WPE_CK_THEN, w);
}

/** A name a tool lists below a place is no entry and no verdict: present, or gone by the time it is looked at. */
static void row_place_tool_names(void)
{
 char w[NAME_MAX_TEST];
 const WpeCkNote *notes;
 WpeCkRecord *r = new_record(BOUND_BIG);
 place_workspace(w, sizeof w);
 place_then_by_tool(r, w);
 put_file(w, PLACE_NAME "/g.txt", "new own\n");
 put_file(w, "u.c", "NEW\n");
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 list_one(r, WPE_CK_NOW, w, "t.c");
 list_one(r, WPE_CK_NOW, w, "u.c");
 list_one(r, WPE_CK_NOW, w, PLACE_NAME "/f.txt");
 list_one(r, WPE_CK_NOW, w, PLACE_NAME "/g.txt");
 list_one(r, WPE_CK_NOW, w, PLACE_NAME "/room-1/journal");
 list_one(r, WPE_CK_NOW, w, "gone.c");
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind("place: a name listed below it, new", r, w, PLACE_NAME "/g.txt", ROW_NO_VERDICT);
 expect_kind("place: a name listed below it, known", r, w, PLACE_NAME "/f.txt", ROW_NO_VERDICT);
 expect_kind("place: a name listed below it, gone", r, w, PLACE_NAME "/room-1/journal", ROW_NO_VERDICT);
 expect_kind("place: a file of the user's, new", r, w, "u.c", WPE_CK_CREATED);
 expect_count("place: the names below it leave no note, the user's gone file one", "notes",
              wpe_ckrec_notes(r, WPE_CK_NOW, &notes), 1);
 wpe_ckrec_free(r);
}

/** What a tool says it ignored, and a folder it left unread, below a place: nothing is recorded. */
static void row_place_ignored_and_unread(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 place_workspace(w, sizeof w);
 make_folder(w, PLACE_NAME "/sub");
 wpe_ckrec_tool_begin(r, WPE_CK_THEN, w);
 list_one(r, WPE_CK_THEN, w, "t.c");
 {
  char p[NAME_MAX_TEST];
  path_of(p, sizeof p, w, PLACE_NAME "/sub");
  wpe_ckrec_unread(r, WPE_CK_THEN, p);
  path_of(p, sizeof p, w, PLACE_NAME "/f.txt");
  wpe_ckrec_listed_ignored(r, WPE_CK_THEN, p);
 }
 wpe_ckrec_complete(r, WPE_CK_THEN, w);
 put_file(w, PLACE_NAME "/sub/n.txt", "own\n");
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 list_one(r, WPE_CK_NOW, w, "t.c");
 list_one(r, WPE_CK_NOW, w, PLACE_NAME "/sub/n.txt");
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind("place: a file in a folder left unread below it", r, w, PLACE_NAME "/sub/n.txt", ROW_NO_VERDICT);
 expect_count("place: an unread folder and an ignored file below it", "unseen", wpe_ckrec_unseen(r), 0);
 expect_kind("place: the ignored file below it", r, w, PLACE_NAME "/f.txt", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/** A tool's walk of a folder that is the place itself, or lies in it, enters nothing. */
static void row_place_nested_walk(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 place_workspace(w, sizeof w);
 path_of(p, sizeof p, w, PLACE_NAME);
 wpe_ckrec_tool_begin(r, WPE_CK_THEN, w);
 list_one(r, WPE_CK_THEN, w, "t.c");
 wpe_ckrec_walk(r, WPE_CK_THEN, p);
 wpe_ckrec_unread(r, WPE_CK_THEN, p);
 wpe_ckrec_complete(r, WPE_CK_THEN, w);
 put_file(w, PLACE_NAME "/x.txt", "own\n");
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 list_one(r, WPE_CK_NOW, w, "t.c");
 wpe_ckrec_walk(r, WPE_CK_NOW, p);
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind("place: a tool's walk of the place itself", r, w, PLACE_NAME "/x.txt", ROW_NO_VERDICT);
 expect_count("place: nothing of the place is unseen", "unseen", wpe_ckrec_unseen(r), 0);
 wpe_ckrec_free(r);
}

/** A folder git ignores that is the place itself is no unread folder of the record, even when the run removes it. */
static void row_place_itself_unread(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 place_workspace(w, sizeof w);
 path_of(p, sizeof p, w, PLACE_NAME);
 wpe_ckrec_tool_begin(r, WPE_CK_THEN, w);
 list_one(r, WPE_CK_THEN, w, "t.c");
 wpe_ckrec_unread(r, WPE_CK_THEN, p);
 wpe_ckrec_complete(r, WPE_CK_THEN, w);
 remove_file(w, PLACE_NAME "/f.txt");
 remove_entry_quiet(w, PLACE_NAME);
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 list_one(r, WPE_CK_NOW, w, "t.c");
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind("place named unread then removed", r, w, PLACE_NAME, ROW_NO_VERDICT);
 expect_count("place named unread then removed", "unseen", wpe_ckrec_unseen(r), 0);
 wpe_ckrec_free(r);
}

/** The record's own walk meets the place as one hidden entry: nothing below it, no verdict, no sentence. */
static void row_place_walk(void)
{
 char w[NAME_MAX_TEST];
 const WpeCkNote *notes;
 WpeCkRecord *r = new_record(BOUND_BIG);
 place_workspace(w, sizeof w);
 make_folder(w, "other");
 make_folder(w, "other/" PLACE_NAME);
 put_file(w, "other/" PLACE_NAME "/b.txt", "USER\n");
 walk_side(r, WPE_CK_THEN, w);
 put_file(w, PLACE_NAME "/new.txt", "own\n");
 put_file(w, "other/" PLACE_NAME "/new2.txt", "USER2\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("place: a file made below it", r, w, PLACE_NAME "/new.txt", ROW_NO_VERDICT);
 expect_kind("place: the folder itself", r, w, PLACE_NAME, ROW_NO_VERDICT);
 expect_kind("place: a look-alike folder elsewhere", r, w, "other/" PLACE_NAME "/new2.txt", WPE_CK_CREATED);
 expect_count("place: the walk leaves no note", "notes", wpe_ckrec_notes(r, WPE_CK_NOW, &notes), 0);
 wpe_ckrec_free(r);
}

/**
 * The run moves the place and puts a new folder at its name, snapshot mode:
 * the moved folder is the place's own object under a new name, so it is a
 * MOVED row (a row `r` leaves alone and says so), what is in it cannot be
 * said (the place was a hidden entry, never entered), and no revert may
 * remove or restore a name in it.  The new folder at the place's name is the
 * place: no row.
 */
static void row_place_moved_by_the_run(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkVerdict one;
 int image;
 WpeCkRecord *r = new_record(BOUND_BIG);
 place_workspace(w, sizeof w);
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, PLACE_NAME, "moved");
 make_folder(w, PLACE_NAME);
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("place moved, snapshot: the moved folder", r, w, "moved", WPE_CK_MOVED);
 expect_kind("place moved, snapshot: a file in it", r, w, "moved/f.txt", WPE_CK_CANNOT_SAY);
 expect_kind("place moved, snapshot: the new folder at the name", r, w, PLACE_NAME, ROW_NO_VERDICT);
 rows++;
 if (!wpe_ckrec_kind_is_kept(WPE_CK_MOVED)) say_fail("place moved", "a MOVED row is one a revert acts on");
 path_of(p, sizeof p, w, "moved/f.txt");
 rows++;
 if (wpe_ckrec_may_remove(r, p, &one) || wpe_ckrec_may_restore(r, p, &image))
  say_fail("place moved", "a revert may write a name in the moved place");
 wpe_ckrec_free(r);
}

/**
 * The same move, git's list: the record never saw below the place, so what
 * is in the moved folder is new, as any file the run made.  Pinned so a
 * change of this answer is a decision.
 */
static void row_place_moved_by_the_run_in_a_list(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 place_workspace(w, sizeof w);
 place_then_by_tool(r, w);
 rename_to(w, PLACE_NAME, "moved");
 make_folder(w, PLACE_NAME);
 wpe_ckrec_now_begin(r);
 wpe_ckrec_tool_begin(r, WPE_CK_NOW, w);
 list_one(r, WPE_CK_NOW, w, "t.c");
 list_one(r, WPE_CK_NOW, w, "moved/f.txt");
 wpe_ckrec_complete(r, WPE_CK_NOW, w);
 expect_kind("place moved, list: a file in the moved folder", r, w, "moved/f.txt", WPE_CK_CREATED);
 wpe_ckrec_free(r);
}

/** The place rows. */
static void row_places(void)
{
 row_place_tool_names();
 row_place_ignored_and_unread();
 row_place_nested_walk();
 row_place_itself_unread();
 row_place_walk();
 row_place_moved_by_the_run();
 row_place_moved_by_the_run_in_a_list();
}

/* ---- row 6: places that cannot be opened ------------------------------------ */

static void row_refusals(void)
{
 char w[NAME_MAX_TEST], outside[NAME_MAX_TEST], line[WPE_CK_SENTENCE_MAX];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const WpeCkNote *notes;
 row_folder(w, sizeof w);
 outside_folder(outside, sizeof outside);
 symlink_folder(w, "lnk", outside);
 put_file(w, "plain", "p\n");
 walk_side(r, WPE_CK_THEN, w);
 expect_count("refusal", "notes for a link met in a listing (one entry, never entered)",
              wpe_ckrec_notes(r, WPE_CK_THEN, &notes), 0);
 wpe_ckrec_free(r);
 r = new_record(BOUND_BIG);
 wpe_ckrec_walk(r, WPE_CK_THEN, outside);
 {
  char file[NAME_MAX_TEST];
  path_of(file, sizeof file, w, "plain");
  wpe_ckrec_walk(r, WPE_CK_THEN, file);
 }
 expect_count("refusal", "notes for a root that is a file", wpe_ckrec_notes(r, WPE_CK_THEN, &notes), 1);
 rows++;
 line[0] = '\0';
 if (notes) wpe_ckrec_note_sentence(line, sizeof line, &notes[0]);
 if (!strstr(line, "not watched")) say_fail("refusal", "the sentence of a refused folder is %s", line);
 wpe_ckrec_free(r);
}

/** A name asked for at the checkpoint and not there is absent: its folder is not a place nobody reached. */
static void row_absent_is_not_unreached(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeReadOutcome gone;
 row_folder(w, sizeof w);
 wpe_read_outcome_errno(&gone, ENOENT);
 path_of(p, sizeof p, w, "out/x.c");
 wpe_ckrec_then_asked(r, p, &gone);
 walk_side(r, WPE_CK_THEN, w);
 make_folder(w, "out");
 put_file(w, "out/x.c", "X\n");
 put_file(w, "out/y.c", "Y\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("asked and absent", r, w, "out/x.c", WPE_CK_CREATED);
 expect_kind("beside it", r, w, "out/y.c", WPE_CK_CREATED);
 expect_count("asked and absent", "notes", note_count(r), 0);
 wpe_ckrec_free(r);
}

/* ---- row 7: no birth time ---------------------------------------------------- */

static void row_no_birth(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 put_file(w, "a.c", "USER\n");
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "a.c", "b.c");
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_NO_BIRTH);
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind("a rename on a system with no birth time", r, w, "b.c", WPE_CK_MOVED);
 /* the review was read to its end, so a claim it could not prove still answers for the old name */
 expect_kind("a rename on a system with no birth time", r, w, "a.c", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/**
 * row_no_birth_renamed_and_changed - A file the run renamed and then changed, with no birth time.
 *
 * What the user gets: nothing proves whether the new name holds his file or a
 * new one, so r keeps it, the sentence names the file it may be, and that
 * file's own name is told as removed.
 */
static void row_no_birth_renamed_and_changed(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], line[WPE_CK_SENTENCE_MAX];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *row = "renamed and changed with no birth time";
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 put_file(w, "a.c", "USER\n");
 (void)test_seam_arm(SEAM_PROGRAM, TEST_SEAM_SEEN_NO_BIRTH);
 walk_side(r, WPE_CK_THEN, w);
 rename_to(w, "a.c", "b.c");
 put_file(w, "b.c", "USER, AND MORE\n");
 walk_side(r, WPE_CK_NOW, w);
 clear_seen_hook();
 expect_kind(row, r, w, "b.c", WPE_CK_MAYBE_COPY);
 expect_kind(row, r, w, "a.c", WPE_CK_REMOVED_NO_COPY);
 path_of(p, sizeof p, w, "b.c");
 rows++;
 if (wpe_ckrec_may_remove(r, p, &v)) say_fail(row, "may_remove said yes");
 rows++;
 if (!wpe_ckrec_verdict_of(r, p, &v) || v.from == NULL || wpe_ckrec_sentence(line, sizeof line, &v) <= 0
     || !strstr(line, v.from) || strstr(line, "as large as"))
  say_fail(row, "the sentence does not say which file it may be");
 wpe_ckrec_free(r);
}

/* ---- row 8: the same size is kept ---------------------------------------------- */

static void row_maybe_copy(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 put_file(w, "lost", "TWELVE BYTES\n");
 walk_side(r, WPE_CK_THEN, w);
 put_file(w, "same", "SAME SIZE!!!\n");
 put_file(w, "bigger", "ONE BYTE LONGER\n");
 remove_file(w, "lost");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("a new file as large as a removed one", r, w, "same", WPE_CK_MAYBE_COPY);
 expect_kind("a larger one", r, w, "bigger", WPE_CK_CREATED);
 expect_kind("the removed one", r, w, "lost", WPE_CK_REMOVED_NO_COPY);
 path_of(p, sizeof p, w, "same");
 rows++;
 if (wpe_ckrec_may_remove(r, p, &v)) say_fail("maybe a copy", "may_remove said yes");
 path_of(p, sizeof p, w, "bigger");
 rows++;
 if (!wpe_ckrec_may_remove(r, p, &v)) say_fail("created", "may_remove said no for a created file");
 wpe_ckrec_free(r);
}

/** The fresh look refuses a file that is no longer the object the review judged. */
static void row_may_remove_looks_again(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkVerdict v;
 row_folder(w, sizeof w);
 walk_side(r, WPE_CK_THEN, w);
 put_file(w, "made", "RUN\n");
 walk_side(r, WPE_CK_NOW, w);
 path_of(p, sizeof p, w, "made");
 rows++;
 if (!wpe_ckrec_may_remove(r, p, &v)) say_fail("may_remove", "no for a file the run made");
 replace_file(w, "made", "USER PUT THIS HERE\n");
 rows++;
 if (wpe_ckrec_may_remove(r, p, &v)) say_fail("may_remove", "yes for another object put under the name since");
 wpe_ckrec_free(r);
}

/* ---- row 9: one spelling per path ------------------------------------------- */

static void row_spelling(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], odd[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 int image = -1;
 row_folder(w, sizeof w);
 make_folder(w, "d");
 put_file(w, "d/f.c", "F\n");
 snprintf(odd, sizeof odd, "%s/d//f.c", w);
 {
  WpeSeen seen;
  path_of(p, sizeof p, w, "d/f.c");
  if (wpe_seen_look_name(p, 0, &seen) != 0) say_fail("spelling", "look");
  wpe_ckrec_then_image(r, odd, 7, &seen, NULL);
 }
 rows++;
 if (!wpe_ckrec_may_restore(r, p, &image) || image != 7) say_fail("spelling", "one spelling does not find the image of the other");
 rows++;
 if (!wpe_ckrec_may_restore(r, odd, &image) || image != 7) say_fail("spelling", "the odd spelling does not find its own image");
 wpe_ckrec_free(r);
}

/* ---- row 10: a record with no look ------------------------------------------ */

static void row_no_look_is_no_identity(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "ghost");
 wpe_ckrec_unread(r, WPE_CK_THEN, p);
 make_folder(w, "other");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("a folder with no look then", r, w, "other", WPE_CK_CREATED);
 wpe_ckrec_free(r);
}

/* ---- row 12: changed, no copy; what the checkpoint knew; late copies ----------- */

/** The look of a name as it is now. */
static void look_of(const char *w, const char *rel, WpeSeen *seen)
{
 char p[NAME_MAX_TEST];
 path_of(p, sizeof p, w, rel);
 if (wpe_seen_look_name(p, 0, seen) != 0) say_fail("setup", "look %s: %s", p, strerror(errno));
}

/** Write more bytes into a file where it stands: the same object, a new size and status-change time. */
static void rewrite_in_place(const char *w, const char *rel)
{
 put_file(w, rel, "REWRITTEN IN PLACE BY THE RUN, LONGER THAN BEFORE\n");
}

/** Check one verdict's words: the row text, and a sentence that names the file and says r cannot put it back. */
static void expect_changed_words(const char *row, WpeCkRecord *r, const char *w, const char *rel)
{
 WpeCkVerdict v;
 char line[WPE_CK_SENTENCE_MAX];
 const char *text;
 rows++;
 if (kind_at(r, w, rel, &v) != (int)WPE_CK_CHANGED_NO_COPY) { say_fail(row, "%s is not CHANGED_NO_COPY", rel); return; }
 text = wpe_ckrec_row_text(&v);
 if (!text || strcmp(text, "[AI] changed, no copy") != 0) say_fail(row, "the row text is %s", text ? text : "none");
 (void)wpe_ckrec_sentence(line, sizeof line, &v);
 if (!strstr(line, rel) || !strstr(line, "changed during the run") || !strstr(line, "r cannot put it back"))
  say_fail(row, "the sentence is: %s", line);
 if (!wpe_ckrec_kind_is_kept(v.kind) || wpe_ckrec_kind_is_gone(v.kind))
  say_fail(row, "a changed file is kept and is still there");
}

/** J1: a listed file with no copy is "changed, no copy" when it is the same object and was written. */
static void row_changed_no_copy(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkVerdict v;
 int image;
 row_folder(w, sizeof w);
 put_file(w, "same.c", "SAME\n");
 put_file(w, "grown.c", "GROWS\n");
 put_file(w, "other.c", "OTHER\n");
 put_file(w, "held.c", "HELD\n");
 put_file(w, ".env", "KEY=1\n");
 make_folder(w, "d");
 walk_side(r, WPE_CK_THEN, w);
 hold_image(r, w, "held.c", 0);
 rewrite_in_place(w, "grown.c");
 rewrite_in_place(w, ".env");
 rewrite_in_place(w, "held.c");
 /* the new file is made before the replace frees other.c's inode number: a
    system with no birth time to tell them apart (OpenBSD) gives that number to
    the next file made, the case row_claimed_removal_under_a_cut plays */
 put_file(w, "d/new.c", "NEW\n");
 replace_file(w, "other.c", "ANOTHER OBJECT, LONGER\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("listed, not written", r, w, "same.c", ROW_NO_VERDICT);
 expect_kind("listed, written in place", r, w, "grown.c", WPE_CK_CHANGED_NO_COPY);
 expect_kind("a user's dot file written in place", r, w, ".env", WPE_CK_CHANGED_NO_COPY);
 expect_kind("listed, another object now", r, w, "other.c", WPE_CK_REPLACED);
 expect_kind("held, written in place: the diff, not a row of its own", r, w, "held.c", WPE_CK_STAYED);
 expect_kind("a folder a name was made in", r, w, "d", ROW_NO_VERDICT);
 expect_kind("a file made in it", r, w, "d/new.c", WPE_CK_CREATED);
 expect_changed_words("changed words", r, w, "grown.c");
 expect_count("changed file", "whole", wpe_ckrec_whole(r), 1);
 path_of(p, sizeof p, w, "grown.c");
 rows++;
 if (wpe_ckrec_may_remove(r, p, &v) || wpe_ckrec_may_restore(r, p, &image))
  say_fail("changed file", "a revert may remove or restore a file the checkpoint holds no copy of");
 wpe_ckrec_free(r);
}

/** The names of what then_of answers, for a failure line. */
static const char *then_name(int then)
{
 static const char *names[] = { "HELD", "LISTED", "ABSENT", "UNREAD" };
 return names[then];
}

/** What then_of must say for a path, and for an UNREAD one, why. */
static void expect_then(const char *row, WpeCkRecord *r, const char *w, const char *rel, const WpeSeen *now,
                        WpeCkThen want, WpeCkWhy want_why)
{
 char p[NAME_MAX_TEST];
 WpeSeen seen;
 WpeCkWhy why = WPE_CK_WHY_NONE;
 WpeCkThen got;
 path_of(p, sizeof p, w, rel);
 got = wpe_ckrec_then_of(r, p, now, &seen, &why);
 rows++;
 if (got != want) { say_fail(row, "%s is %s, wanted %s", rel, then_name((int)got), then_name((int)want)); return; }
 if (got == WPE_CK_THEN_UNREAD && why != want_why) say_fail(row, "%s is unread for why %d, wanted %d", rel, (int)why, (int)want_why);
}

typedef struct { int then; WpeCkThen want; WpeCkWhy why; } ThenRow;

/* What the checkpoint says of "d/x" for each of its states, written from the design, not from the owner. */
static const ThenRow then_rows[] = {
 { T_HELD,           WPE_CK_THEN_HELD,   WPE_CK_WHY_NONE },
 { T_LISTED,         WPE_CK_THEN_LISTED, WPE_CK_WHY_NONE },
 { T_ASKED_ABSENT,   WPE_CK_THEN_ABSENT, WPE_CK_WHY_NONE },
 { T_NOT_THERE,      WPE_CK_THEN_ABSENT, WPE_CK_WHY_NONE },
 { T_FOLDER_CUT,     WPE_CK_THEN_UNREAD, WPE_CK_WHY_BOUND },
 { T_FOLDER_REFUSED, WPE_CK_THEN_UNREAD, WPE_CK_WHY_REFUSED },
 { T_FOLDER_UNREAD,  WPE_CK_THEN_UNREAD, WPE_CK_WHY_NOT_LISTED },
};

/**
 * then_of and the judge agree: "the door copies nothing because ABSENT" is true exactly where the
 * judge calls a file made under that name new, and a place nobody read is unread for both, with
 * the same cause.  The question is asked before the review's side is filled at all.
 */
static void row_then_of_agrees_with_the_judge(void)
{
 size_t i;
 for (i = 0; i < sizeof then_rows / sizeof then_rows[0]; i++) {
  char w[NAME_MAX_TEST], outside[NAME_MAX_TEST], row[80];
  const ThenRow *t = &then_rows[i];
  WpeCkRecord *r;
  row_folder(w, sizeof w);
  outside_folder(outside, sizeof outside);
  r = t->then == T_FOLDER_REFUSED ? new_record_with_swap(BOUND_SMALL, w, outside) : new_record(BOUND_SMALL);
  snprintf(row, sizeof row, "then_of, then=%d", t->then);
  table_make_then(r, w, t->then);
  expect_then(row, r, w, "d/x", NULL, t->want, t->why);
  table_make_now(w, t->then, N_SAME);
  table_fill_now(r, w, t->then);
  if (t->want == WPE_CK_THEN_ABSENT) expect_kind(row, r, w, "d/x", WPE_CK_CREATED);
  if (t->want == WPE_CK_THEN_UNREAD) { expect_kind(row, r, w, "d/x", WPE_CK_CANNOT_SAY); expect_why(row, r, w, "d/x", t->why); }
  wpe_ckrec_free(r);
 }
}

/**
 * A file the run moved and then writes is the object the checkpoint saw: found by its identity
 * (and by its folder's, when the folder moved), never "absent", so it is not taken for a file the
 * run made.  A new object under another name is still absent.
 */
static void row_then_of_follows_the_object(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeSeen look;
 row_folder(w, sizeof w);
 put_file(w, "a.c", "USER\n");
 put_file(w, "h.c", "HELD\n");
 make_folder(w, "d");
 put_file(w, "d/x", "X\n");
 walk_side(r, WPE_CK_THEN, w);
 hold_image(r, w, "h.c", 0);
 rename_to(w, "a.c", "b.c");
 look_of(w, "b.c", &look);
 expect_then("a moved file", r, w, "b.c", &look, WPE_CK_THEN_LISTED, WPE_CK_WHY_NONE);
 expect_then("a moved file, its look not known", r, w, "b.c", NULL, WPE_CK_THEN_ABSENT, WPE_CK_WHY_NONE);
 rename_to(w, "h.c", "i.c");
 look_of(w, "i.c", &look);
 expect_then("a moved held file", r, w, "i.c", &look, WPE_CK_THEN_HELD, WPE_CK_WHY_NONE);
 rename_to(w, "d", "e");
 look_of(w, "e/x", &look);
 expect_then("a file in a moved folder", r, w, "e/x", &look, WPE_CK_THEN_LISTED, WPE_CK_WHY_NONE);
 put_file(w, "n.c", "A NEW OBJECT\n");
 look_of(w, "n.c", &look);
 expect_then("a new object", r, w, "n.c", &look, WPE_CK_THEN_ABSENT, WPE_CK_WHY_NONE);
 wpe_ckrec_free(r);
}

/**
 * J2, J3, J4: a write the editor knew of, to a file nobody looked at, outside what the review's
 * walk reaches.  Told afterwards, the file is changed; with a look first, only when it differs
 * from that look; with an absent look, when it is there now; and a removed file is removed, with no
 * copy, unless it was never there.
 */
static void row_declared_writes(void)
{
 char w[NAME_MAX_TEST], out[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeSeen look, none;
 WpeCkWhy why;
 row_folder(w, sizeof w);
 outside_folder(out, sizeof out);
 memset(&none, 0, sizeof none);
 put_file(out, "dc_told", "THEN\n");
 put_file(out, "dc_look", "THEN\n");
 put_file(out, "dc_still", "THEN\n");
 put_file(out, "dc_gone", "THEN\n");
 put_file(out, "dc_told_gone", "THEN\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, out, "dc_told");
 rows++;
 if (wpe_ckrec_then_of(r, p, NULL, &look, &why) != WPE_CK_THEN_UNREAD || why != WPE_CK_WHY_NOT_LISTED)
  say_fail("declared", "a file outside every folder the checkpoint read is not unread");
 path_of(p, sizeof p, out, "dc_told");
 expect_count("declared", "before the declaration", wpe_ckrec_declared(r, p), 0);
 wpe_ckrec_declare(r, p, NULL);
 expect_count("declared", "after the declaration", wpe_ckrec_declared(r, p), 1);
 rewrite_in_place(out, "dc_told");
 look_of(out, "dc_look", &look);
 path_of(p, sizeof p, out, "dc_look");
 wpe_ckrec_declare(r, p, &look);
 rewrite_in_place(out, "dc_look");
 look_of(out, "dc_still", &look);
 path_of(p, sizeof p, out, "dc_still");
 wpe_ckrec_declare(r, p, &look);
 path_of(p, sizeof p, out, "dc_made");
 wpe_ckrec_declare(r, p, &none);
 put_file(out, "dc_made", "MADE BY THE RUN\n");
 path_of(p, sizeof p, out, "dc_nothing");
 wpe_ckrec_declare(r, p, &none);
 look_of(out, "dc_gone", &look);
 path_of(p, sizeof p, out, "dc_gone");
 wpe_ckrec_declare(r, p, &look);
 remove_file(out, "dc_gone");
 path_of(p, sizeof p, out, "dc_told_gone");
 wpe_ckrec_declare(r, p, NULL);
 remove_file(out, "dc_told_gone");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("J3: told afterwards, present", r, out, "dc_told", WPE_CK_CHANGED_NO_COPY);
 expect_kind("J2: a look first, written since", r, out, "dc_look", WPE_CK_CHANGED_NO_COPY);
 expect_kind("J2: a look first, not written", r, out, "dc_still", ROW_NO_VERDICT);
 expect_kind("J2: an absent look, made since", r, out, "dc_made", WPE_CK_CHANGED_NO_COPY);
 expect_kind("J2: an absent look, still absent", r, out, "dc_nothing", ROW_NO_VERDICT);
 expect_kind("J4: a look first, removed", r, out, "dc_gone", WPE_CK_REMOVED_NO_COPY);
 expect_kind("J4: told afterwards, removed", r, out, "dc_told_gone", WPE_CK_REMOVED_NO_COPY);
 expect_changed_words("declared words", r, out, "dc_told");
 expect_count("declared writes", "unseen", wpe_ckrec_unseen(r), 0);
 wpe_ckrec_free(r);
}

/**
 * A declared write to a file the review's own walk lists is judged with the names present now,
 * the same rules as outside the walk, and the checkpoint's copy-less look still decides J1.
 */
static void row_declared_write_inside_the_walk(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeSeen none;
 row_folder(w, sizeof w);
 memset(&none, 0, sizeof none);
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "made.c");
 wpe_ckrec_declare(r, p, &none);
 put_file(w, "made.c", "MADE\n");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("an absent look, made in the walk", r, w, "made.c", WPE_CK_CHANGED_NO_COPY);
 wpe_ckrec_free(r);
}

/**
 * A copy taken at the first write of a file the checkpoint never looked at: the record then holds
 * it (r puts it back), says in one note that it is from the first write, and never says "the
 * review saw everything".  A second call for the path adds no second note.
 */
static void row_late_copy(void)
{
 char w[NAME_MAX_TEST], out[NAME_MAX_TEST], p[NAME_MAX_TEST], line[WPE_CK_SENTENCE_MAX];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const WpeCkNote *notes;
 WpeCkVerdict v;
 WpeSeen look;
 WpeCkWhy why;
 int image = -1;
 row_folder(w, sizeof w);
 outside_folder(out, sizeof out);
 put_file(out, "lc", "THEN\n");
 walk_side(r, WPE_CK_THEN, w);
 look_of(out, "lc", &look);
 path_of(p, sizeof p, out, "lc");
 wpe_ckrec_then_image_late(r, p, 7, &look, NULL, WPE_CK_WHY_NOT_LISTED);
 wpe_ckrec_then_image_late(r, p, 7, &look, NULL, WPE_CK_WHY_NOT_LISTED);
 rows++;
 if (wpe_ckrec_then_of(r, p, NULL, &look, &why) != WPE_CK_THEN_HELD) say_fail("late copy", "the path is not held");
 expect_count("late copy", "one THEN note", wpe_ckrec_notes(r, WPE_CK_THEN, &notes), 1);
 if (notes) {
  (void)wpe_ckrec_note_sentence(line, sizeof line, &notes[0]);
  rows++;
  if (!strstr(line, p) || !strstr(line, "did not look at") || !strstr(line, "nobody reads that place") ||
      !strstr(line, "first write") || !strstr(line, "r puts that text back"))
   say_fail("late copy", "the note says: %s", line);
 }
 rows++;
 if (!wpe_ckrec_may_restore(r, p, &image) || image != 7) say_fail("late copy", "r cannot put the copy back");
 rewrite_in_place(out, "lc");
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("late copy", r, out, "lc", WPE_CK_STAYED);
 expect_count("late copy", "unseen", wpe_ckrec_unseen(r), 1);
 expect_count("late copy", "whole", wpe_ckrec_whole(r), 0);
 rows++;
 if (!wpe_ckrec_verdict_of(r, p, &v) || v.image != 7) say_fail("late copy", "the verdict does not carry the image");
 wpe_ckrec_free(r);
}

/** List each name of @rels in the order given, as git would list files it ignores. */
static void list_ignored(WpeCkRecord *r, WpeCkSide side, const char *w, const char *const *rels, int n)
{
 int i;
 wpe_ckrec_tool_begin(r, side, w);
 for (i = 0; i < n; i++) {
  char p[NAME_MAX_TEST];
  path_of(p, sizeof p, w, rels[i]);
  wpe_ckrec_listed_ignored(r, side, p);
 }
 wpe_ckrec_complete(r, side, w);
}

/**
 * A file git ignores that the run changed is no row but is named, once: written in place, or
 * another object now.  One the editor was told it wrote is a row.  An unchanged one is not named,
 * and neither is a name the editor keeps for itself.
 */
static void row_quiet_names(void)
{
 static const char *const rels[] = { "bar.o", "baz.o", "foo.o", "ign.o" };
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], line[WPE_CK_SENTENCE_MAX];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char **names = NULL;
 int n;
 row_folder(w, sizeof w);
 put_file(w, "bar.o", "BAR\n");
 put_file(w, "baz.o", "BAZ\n");
 put_file(w, "foo.o", "FOO\n");
 put_file(w, "ign.o", "IGN\n");
 put_file(w, ".git", "gitdir: elsewhere\n");
 wpe_own_begin(w);
 list_ignored(r, WPE_CK_THEN, w, rels, 4);
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "ign.o");
 wpe_ckrec_declare(r, p, NULL);
 rewrite_in_place(w, "foo.o");
 rewrite_in_place(w, "ign.o");
 rewrite_in_place(w, ".git");
 replace_file(w, "bar.o", "ANOTHER OBJECT, LONGER\n");
 wpe_ckrec_now_begin(r);
 list_ignored(r, WPE_CK_NOW, w, rels, 4);
 expect_kind("a quiet file written in place", r, w, "foo.o", ROW_NO_VERDICT);
 expect_kind("a quiet file another object now", r, w, "bar.o", ROW_NO_VERDICT);
 expect_kind("a quiet file not written", r, w, "baz.o", ROW_NO_VERDICT);
 expect_kind("a quiet file the editor knew it wrote", r, w, "ign.o", WPE_CK_CHANGED_NO_COPY);
 expect_kind("the editor's own name", r, w, ".git", ROW_NO_VERDICT);
 n = wpe_ckrec_quiet_changed(r, &names);
 expect_count("quiet names", "how many", n, 2);
 if (n == 2) {
  rows++;
  path_of(p, sizeof p, w, "bar.o");
  if (strcmp(names[0], p) != 0) say_fail("quiet names", "the first is %s", names[0]);
  path_of(p, sizeof p, w, "foo.o");
  if (strcmp(names[1], p) != 0) say_fail("quiet names", "the second is %s", names[1]);
  (void)wpe_ckrec_quiet_sentence(line, sizeof line, (const char *const *)names, n);
  if (!strstr(line, "2 files the review does not list") || !strstr(line, "changed during the run") || !strstr(line, "no copy"))
   say_fail("quiet names", "the sentence is: %s", line);
 }
 free(names);
 wpe_ckrec_free(r);
}

/** The quiet sentence names the first few and says that more were cut. */
static void row_quiet_sentence_is_bounded(void)
{
 static const char *const names[] = { "n1", "n2", "n3", "n4", "n5", "n6", "n7", "n8" };
 char line[WPE_CK_SENTENCE_MAX];
 rows++;
 (void)wpe_ckrec_quiet_sentence(line, sizeof line, names, 8);
 if (!strstr(line, "8 files") || !strstr(line, "n6") || strstr(line, "n7") || !strstr(line, "..."))
  say_fail("quiet sentence", "eight names: %s", line);
 rows++;
 (void)wpe_ckrec_quiet_sentence(line, sizeof line, names, 1);
 if (!strstr(line, "1 file the review does not list was changed") || !strstr(line, "n1"))
  say_fail("quiet sentence", "one name: %s", line);
 rows++;
 (void)wpe_ckrec_wrote_sentence(line, sizeof line, "/w/x");
 if (!strstr(line, "/w/x") || !strstr(line, "was written with no copy"))
  say_fail("quiet sentence", "the wrote line: %s", line);
}

/* ---- row 11: the words --------------------------------------------------------- */

/**
 * kind_names_its_source - Is this a kind whose verdict carries the name its object came from, so its sentence must print it?
 * @is_folder: 1 for a folder's verdict, which speaks only for a move and a replacement.
 */
static int kind_names_its_source(int kind, int is_folder)
{
 if (kind == WPE_CK_MOVED || kind == WPE_CK_REPLACED)
  return 1;
 if (is_folder)
  return 0;
 return kind == WPE_CK_MOVED_HIDDEN || kind == WPE_CK_LINKED || kind == WPE_CK_MAYBE_COPY;
}

/**
 * words_name_their_source - Every verdict that carries a source prints it, for a file and for a folder.
 *
 * What the user gets: no name the checkpoint listed goes unmentioned.  The
 * check is over kinds, not over one bug, so the next kind that gains a source
 * is caught too.  A REPLACED verdict names its source only when the object at
 * the name is one the checkpoint knew, so the object is MOVED.
 */
static void words_name_their_source(void)
{
 static const WpeCkVerdictKind kinds[] = { WPE_CK_MOVED, WPE_CK_MOVED_HIDDEN, WPE_CK_LINKED, WPE_CK_MAYBE_COPY, WPE_CK_REPLACED };
 char line[WPE_CK_SENTENCE_MAX];
 size_t i;
 int is_folder;
 for (is_folder = 0; is_folder <= 1; is_folder++) {
  for (i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
   WpeCkVerdict v;
   if (!kind_names_its_source((int)kinds[i], is_folder)) continue;
   memset(&v, 0, sizeof v);
   v.kind = kinds[i];
   v.object = WPE_CK_MOVED;
   v.is_folder = is_folder;
   v.path = "/w/p";
   v.from = "/w/q";
   v.folder_now = WPE_CK_FOLDER_THERE;
   (void)wpe_ckrec_sentence(line, sizeof line, &v);
   rows++;
   if (!strstr(line, "/w/q"))
    say_fail("words", "%s%s carries a source and its sentence does not name it: %s", is_folder ? "a folder's " : "",
             kind_name((int)kinds[i]), line);
  }
 }
}

/**
 * row_stopped_note - A review the user stopped is written as its own cause, read back, and said as the user's stop.
 *
 * Red before the cause existed: a stopped round was written as "tool" and said "git could not list".
 */
static void row_stopped_note(void)
{
 WpeCkRecord *r = new_record(0);
 const WpeCkNote *notes = NULL;
 WpeCkNote n;
 char stopped_line[WPE_CK_SENTENCE_MAX], tool_line[WPE_CK_SENTENCE_MAX], trace[WPE_CK_SENTENCE_MAX];

 wpe_ckrec_unreached(r, WPE_CK_NOW, WPE_CK_WHY_STOPPED, "/w/d", NULL);
 wpe_ckrec_unreached(r, WPE_CK_NOW, WPE_CK_WHY_STOPPED, "/w/d", NULL);
 expect_count("the stopped note", "notes of one place and cause", wpe_ckrec_notes(r, WPE_CK_NOW, &notes), 1);
 rows++;
 if (notes[0].why != WPE_CK_WHY_STOPPED) say_fail("the stopped note", "the cause read back is not the stop");
 memset(&n, 0, sizeof n);
 n.side = WPE_CK_NOW;
 n.where = "/w/d";
 n.why = WPE_CK_WHY_TOOL;
 (void)wpe_ckrec_note_sentence(tool_line, sizeof tool_line, &n);
 n.why = WPE_CK_WHY_STOPPED;
 (void)wpe_ckrec_note_sentence(stopped_line, sizeof stopped_line, &n);
 (void)wpe_ckrec_note_trace(trace, sizeof trace, &n, "changeset");
 rows++;
 if (!strstr(stopped_line, "you stopped the review") || strstr(stopped_line, "git could not list"))
  say_fail("the stopped note", "the sentence does not say the user stopped it: %s", stopped_line);
 rows++;
 if (!strstr(trace, "stopped") || strstr(trace, "tool"))
  say_fail("the stopped note", "the trace line does not name the stop: %s", trace);
 rows++;
 if (strcmp(stopped_line, tool_line) == 0) say_fail("the stopped note", "the stop is said as git's failure");
 wpe_ckrec_free(r);
}

/**
 * row_sandbox_note - A git the sandbox would not start has its own sentence, and is said once per place.
 *
 * Red before the cause existed: the note could only say "git could not list", and two refused questions
 * about one workspace were two notes of the same sentence.
 */
static void row_sandbox_note(void)
{
 WpeCkRecord *r = new_record(0);
 const WpeCkNote *notes = NULL;
 WpeCkNote tool;
 char sandbox_line[WPE_CK_SENTENCE_MAX], tool_line[WPE_CK_SENTENCE_MAX];
 int count;

 wpe_ckrec_unreached(r, WPE_CK_NOW, WPE_CK_WHY_SANDBOX, "/w/d", NULL);
 wpe_ckrec_unreached(r, WPE_CK_NOW, WPE_CK_WHY_SANDBOX, "/w/d", NULL);
 expect_count("the sandbox note", "notes of one place and cause", wpe_ckrec_notes(r, WPE_CK_NOW, &notes), 1);
 wpe_ckrec_unreached(r, WPE_CK_NOW, WPE_CK_WHY_TOOL, "/w/d", NULL);
 wpe_ckrec_unreached(r, WPE_CK_NOW, WPE_CK_WHY_SANDBOX, "/w/e", NULL);
 wpe_ckrec_unreached(r, WPE_CK_THEN, WPE_CK_WHY_SANDBOX, "/w/d", NULL);
 count = wpe_ckrec_notes(r, WPE_CK_NOW, &notes) + wpe_ckrec_notes(r, WPE_CK_THEN, &notes);
 expect_count("the sandbox note", "notes of another cause, another place or the other side", count, 4);
 memset(&tool, 0, sizeof tool);
 tool.side = WPE_CK_NOW;
 tool.why = WPE_CK_WHY_TOOL;
 tool.where = "/w/d";
 (void)wpe_ckrec_note_sentence(tool_line, sizeof tool_line, &tool);
 tool.why = WPE_CK_WHY_SANDBOX;
 (void)wpe_ckrec_note_sentence(sandbox_line, sizeof sandbox_line, &tool);
 rows++;
 if (!strstr(sandbox_line, "sandbox that holds git could not be started") || strstr(sandbox_line, "git could not list"))
  say_fail("the sandbox note", "the sentence does not name the sandbox: %s", sandbox_line);
 rows++;
 if (strcmp(sandbox_line, tool_line) == 0) say_fail("the sandbox note", "the sandbox note says what the tool note says");
 wpe_ckrec_free(r);
}

static void row_words(void)
{
 static const WpeCkVerdictKind kinds[] = { WPE_CK_STAYED, WPE_CK_CREATED, WPE_CK_REMOVED, WPE_CK_REMOVED_NO_COPY,
                                           WPE_CK_MOVED, WPE_CK_MOVED_HIDDEN, WPE_CK_LINKED, WPE_CK_MAYBE_COPY,
                                           WPE_CK_REPLACED, WPE_CK_CHANGED_NO_COPY,
                                           WPE_CK_NOT_READABLE_NOW, WPE_CK_CANNOT_SAY, WPE_CK_CHANGED_SINCE,
                                           WPE_CK_BITS, WPE_CK_SAVED_BY_YOU };
 static const WpeCkWhy whys[] = { WPE_CK_WHY_REFUSED, WPE_CK_WHY_BOUND, WPE_CK_WHY_NOT_LISTED,
                                  WPE_CK_WHY_ROOT_REPLACED, WPE_CK_WHY_TOOL, WPE_CK_WHY_IMAGE_LOST,
                                  WPE_CK_WHY_LATE_COPY, WPE_CK_WHY_SANDBOX, WPE_CK_WHY_STOPPED, WPE_CK_WHY_BITS };
 char line[WPE_CK_SENTENCE_MAX];
 size_t i;
 words_name_their_source();
 for (i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
  WpeCkVerdict v;
  const char *text;
  int len;
  memset(&v, 0, sizeof v);
  v.kind = kinds[i];
  v.path = "/w/p";
  v.from = "/w/q";
  v.why = WPE_CK_WHY_NOT_LISTED;
  v.folder_now = WPE_CK_FOLDER_THERE;
  text = wpe_ckrec_row_text(&v);
  len = wpe_ckrec_sentence(line, sizeof line, &v);
  rows++;
  if (kinds[i] != WPE_CK_STAYED && kinds[i] != WPE_CK_CANNOT_SAY && (!text || !*text))
   say_fail("words", "%s has no row text", kind_name((int)kinds[i]));
  if (text && strlen(text) > WPE_CK_ROW_MAX) say_fail("words", "%s: the row text is too long for Messages", text);
  if (kinds[i] != WPE_CK_STAYED && kinds[i] != WPE_CK_CREATED && len <= 0)
   say_fail("words", "%s has no sentence", kind_name((int)kinds[i]));
 }
 for (i = 0; i < sizeof whys / sizeof whys[0]; i++) {
  WpeCkNote n;
  char trace[WPE_CK_SENTENCE_MAX];
  memset(&n, 0, sizeof n);
  n.side = i % 2 ? WPE_CK_NOW : WPE_CK_THEN;
  n.why = whys[i];
  n.where = "/w/d";
  snprintf(n.reason, sizeof n.reason, "Permission denied");
  rows++;
  if (wpe_ckrec_note_sentence(line, sizeof line, &n) <= 0) say_fail("words", "a note of why %d has no sentence", (int)whys[i]);
  if (wpe_ckrec_note_trace(trace, sizeof trace, &n, "changeset") <= 0) say_fail("words", "a note of why %d has no trace line", (int)whys[i]);
 }
 rows++;
 wpe_ckrec_last_line(line, sizeof line, 0, 0, 0, 0);
 if (!strstr(line, "ALL changes reverted")) say_fail("words", "the full revert is not said when nothing is left: %s", line);
 wpe_ckrec_last_line(line, sizeof line, 0, 1, 0, 0);
 if (strstr(line, "ALL changes reverted")) say_fail("words", "a kept file is said as a full revert: %s", line);
 if (!strstr(line, "reverted; 1 kept (the pane")) say_fail("words", "a part that is zero is said: %s", line);
 wpe_ckrec_last_line(line, sizeof line, 0, 0, 0, 2);
 if (!strstr(line, "reverted; 2 saved by you (the pane")) say_fail("words", "what he saved is not counted alone: %s", line);
 wpe_ckrec_last_line(line, sizeof line, 2, 1, 0, 0);
 if (!strstr(line, "2 not put back, 1 kept (")) say_fail("words", "what was refused is counted as kept: %s", line);
 wpe_ckrec_last_line(line, sizeof line, 1, 0, 0, 0);
 if (!strstr(line, "1 file not put back")) say_fail("words", "one refused file: %s", line);
 wpe_ckrec_last_line_closed(line, sizeof line, "d", 1);
 if (!strstr(line, "d stays closed")) say_fail("words", "a closed folder is not named: %s", line);
 wpe_ckrec_last_line(line, sizeof line, 0, 0, 1, 0);
 if (strstr(line, "ALL changes reverted")) say_fail("words", "an unseen place is said as a full revert: %s", line);
 wpe_ckrec_header(line, sizeof line, 0, 0);
 if (!strstr(line, "no files changed")) say_fail("words", "the header of an empty review: %s", line);
 wpe_ckrec_header(line, sizeof line, 0, 2);
 if (strstr(line, "no files changed")) say_fail("words", "no files changed is said with places unseen: %s", line);
}

/* ---- the work folder ----------------------------------------------------------- */

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
 (void)st;
 (void)flag;
 (void)ftw;
 return remove(path);
}

static void remove_test_folder(void)
{
 (void)nftw(dir, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

/* ---- where the text a write replaces is held (rows U1 to U10) --------------- */

/** A text of the given digit: sixty-four of one character stand for a SHA-256 the row never computes. */
static WpeCkText text_of(char c)
{
 WpeCkText t;
 memset(&t, 0, sizeof t);
 t.known = 1;
 memset(t.hex, c, WPE_CK_TEXT_HEX - 1);
 return t;
}

/** A text nobody could read. */
static WpeCkText text_unreadable(void)
{
 WpeCkText t;
 memset(&t, 0, sizeof t);
 return t;
}

static const char *old_name(WpeCkOld old)
{
 static const char *names[] = { "NOTHING", "HELD", "OWN", "EDITED", "MADE", "NO_COPY", "NOT_CHECKED", "ASK_TOOL", "UNSURE" };
 return names[old];
}

/** The old-text answer for @rel of folder @w, the file's look taken as it stands now (no file: a look that is not known). */
static WpeCkOld old_at(WpeCkRecord *r, const char *w, const char *rel, const WpeCkText *now, WpeCkSource *from)
{
 char p[NAME_MAX_TEST];
 WpeSeen look;
 path_of(p, sizeof p, w, rel);
 if (wpe_seen_look_name(p, 0, &look) != 0) memset(&look, 0, sizeof look);
 return wpe_ckrec_old_text(r, p, &look, now, from);
}

static void expect_old(const char *row, WpeCkRecord *r, const char *w, const char *rel, const WpeCkText *now,
                       WpeCkOld want)
{
 WpeCkOld got = old_at(r, w, rel, now, NULL);
 rows++;
 if (got != want) say_fail(row, "%s is %s, wanted %s", rel, old_name(got), old_name(want));
}

static void expect_from(const char *row, WpeCkRecord *r, const char *w, const char *rel, const WpeCkText *now,
                        WpeCkSource want)
{
 WpeCkSource got = WPE_CK_FROM_IMAGE;
 (void)old_at(r, w, rel, now, &got);
 rows++;
 if (got != want) say_fail(row, "%s: the checkpoint's text is held by %d, wanted %d", rel, (int)got, (int)want);
}

/** U1: the file is the text the run's own last write left: OWN, for a file the checkpoint holds and for one it never had. */
static void row_old_own_text(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a'), t = text_of('t');
 char p[NAME_MAX_TEST];
 WpeSeen look;
 row_folder(w, sizeof w);
 put_file(w, "u.c", "ORIGINAL\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "u.c");
 look_of(w, "u.c", &look);
 wpe_ckrec_then_image(r, p, 0, &look, &t);
 put_file(w, "u.c", "RUN TEXT\n");
 wpe_ckrec_wrote(r, p, &a);
 expect_old("own text, a held file", r, w, "u.c", &a, WPE_CK_OLD_OWN);
 put_file(w, "n.c", "MADE BY THE RUN\n");
 path_of(p, sizeof p, w, "n.c");
 wpe_ckrec_wrote(r, p, &a);
 expect_old("own text, a file the run made", r, w, "n.c", &a, WPE_CK_OLD_OWN);
 wpe_ckrec_free(r);
}

/** U2: another text of any size, even the very same, is never the run's own: the bytes decide, not a stat. */
static void row_old_other_text_is_not_own(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], q[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a'), b = text_of('b'), t = text_of('t');
 row_folder(w, sizeof w);
 put_file(w, "u.c", "ORIGINAL\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "u.c");
 {
  WpeSeen look;
  look_of(w, "u.c", &look);
  wpe_ckrec_then_image(r, p, 0, &look, &t);
 }
 put_file(w, "u.c", "RUN TEXT\n");
 wpe_ckrec_wrote(r, p, &a);
 put_file(w, "u.c", "USER TEXT\n");        /* the same size as the run's text, in the same tick */
 expect_old("not own: a same-size text, a held file", r, w, "u.c", &b, WPE_CK_OLD_EDITED);
 /* The write was noted with the file not as sent: those bytes are nobody's to claim. */
 wpe_ckrec_may_have_written(r, p, &b);
 expect_old("unlike: the bytes found then, a held file", r, w, "u.c", &b, WPE_CK_OLD_UNSURE);
 expect_old("unlike: the text sent is still the run's own", r, w, "u.c", &a, WPE_CK_OLD_OWN);
 expect_old("unlike: the checkpoint's text is still held", r, w, "u.c", &t, WPE_CK_OLD_HELD);
 {
  WpeCkText c = text_of('c');
  expect_old("unlike: a third text is somebody's change", r, w, "u.c", &c, WPE_CK_OLD_EDITED);
 }
 wpe_ckrec_wrote(r, p, &a);
 expect_old("unlike: the next note forgets it", r, w, "u.c", &b, WPE_CK_OLD_EDITED);
 put_file(w, "n.c", "MADE BY THE RUN\n");
 path_of(q, sizeof q, w, "n.c");
 wpe_ckrec_wrote(r, q, &a);
 put_file(w, "n.c", "USER TEXT OVER IT\n");
 expect_old("not own: a same-size text, a file the run made", r, w, "n.c", &b, WPE_CK_OLD_MADE);
 {
  WpeCkText gone = text_unreadable();
  wpe_ckrec_wrote(r, q, &gone);               /* a write whose text is not known is forgotten */
 }
 expect_old("not own: a forgotten write", r, w, "n.c", &a, WPE_CK_OLD_MADE);
 wpe_ckrec_free(r);
}

/** U3: the checkpoint's own image: this very text is HELD, any other EDITED, an image with no digest never HELD. */
static void row_old_image_text(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], q[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a'), b = text_of('b');
 WpeSeen look;
 row_folder(w, sizeof w);
 put_file(w, "u.c", "ORIGINAL\n");
 put_file(w, "v.c", "ORIGINAL TOO\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "u.c");
 path_of(q, sizeof q, w, "v.c");
 look_of(w, "u.c", &look);
 wpe_ckrec_then_image(r, p, 0, &look, &a);
 look_of(w, "v.c", &look);
 wpe_ckrec_then_image(r, q, 1, &look, NULL);
 expect_old("image text, the same", r, w, "u.c", &a, WPE_CK_OLD_HELD);
 expect_old("image text, another", r, w, "u.c", &b, WPE_CK_OLD_EDITED);
 expect_from("image text is held by an image", r, w, "u.c", &a, WPE_CK_FROM_IMAGE);
 expect_old("image with no digest", r, w, "v.c", &a, WPE_CK_OLD_EDITED);
 wpe_ckrec_free(r);
}

/** U4: a file the run moved and then writes is found by its object, and its image's text is the one compared. */
static void row_old_moved_file_by_object(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a'), b = text_of('b');
 WpeSeen look;
 row_folder(w, sizeof w);
 put_file(w, "h.c", "HELD\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "h.c");
 look_of(w, "h.c", &look);
 wpe_ckrec_then_image(r, p, 0, &look, &a);
 rename_to(w, "h.c", "i.c");
 expect_old("moved file, its own text", r, w, "i.c", &a, WPE_CK_OLD_HELD);
 expect_old("moved file, another text", r, w, "i.c", &b, WPE_CK_OLD_EDITED);
 wpe_ckrec_free(r);
}

/** The checkpoint's side by a tool's list of the workspace (as git's list fills it), and files the rows write below. */
static void old_tool_workspace(char *w, size_t n, WpeCkRecord *r)
{
 place_workspace(w, n);
 place_then_by_tool(r, w);
}

/** U5: where a tool's list covers the folder, the tool is asked, and what it says is kept. */
static void row_old_asks_the_tool(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a'), b = text_of('b');
 old_tool_workspace(w, sizeof w, r);
 put_file(w, "u1.c", "X\n");
 put_file(w, "u2.c", "X\n");
 put_file(w, "u3.c", "X\n");
 expect_old("tool: nothing asked yet", r, w, "u1.c", &a, WPE_CK_OLD_ASK_TOOL);
 expect_from("tool: the text is the tool's", r, w, "u1.c", &a, WPE_CK_FROM_TOOL);
 path_of(p, sizeof p, w, "u1.c");
 wpe_ckrec_then_text(r, p, &a);
 expect_old("tool: its text, the same", r, w, "u1.c", &a, WPE_CK_OLD_HELD);
 expect_old("tool: its text, another", r, w, "u1.c", &b, WPE_CK_OLD_EDITED);
 expect_from("tool: held by the tool", r, w, "u1.c", &a, WPE_CK_FROM_TOOL);
 path_of(p, sizeof p, w, "u2.c");
 wpe_ckrec_then_no_text(r, p, WPE_CK_WHY_NONE, NULL);
 expect_old("tool: no such file in its commit", r, w, "u2.c", &a, WPE_CK_OLD_MADE);
 path_of(p, sizeof p, w, "u3.c");
 wpe_ckrec_then_no_text(r, p, WPE_CK_WHY_TOOL, "git took too long");
 expect_old("tool: it did not answer", r, w, "u3.c", &a, WPE_CK_OLD_NOT_CHECKED);
 {
  WpeCkText none = text_unreadable();
  wpe_ckrec_then_text(r, p, &none);           /* a text that is not known records nothing */
 }
 expect_old("tool: an unknown text changes no answer", r, w, "u3.c", &a, WPE_CK_OLD_NOT_CHECKED);
 wpe_ckrec_free(r);
}

/** U5b: the tool is asked only below the folder it listed; a walked folder beside it says "not there" itself. */
static void row_old_asks_the_tool_only_below_its_folder(void)
{
 char w[NAME_MAX_TEST], d[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText e = text_of('e');
 row_folder(w, sizeof w);
 make_folder(w, "d");
 put_file(w, "d/f.c", "X\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(d, sizeof d, w, "d");
 wpe_ckrec_tool_begin(r, WPE_CK_THEN, d);
 wpe_ckrec_complete(r, WPE_CK_THEN, d);
 put_file(w, "n.c", "X\n");
 put_file(w, "d/x.c", "X\n");
 expect_old("tool folder: a name below it", r, w, "d/x.c", &e, WPE_CK_OLD_ASK_TOOL);
 expect_old("tool folder: a sibling name of the walked folder", r, w, "n.c", &e, WPE_CK_OLD_MADE);
 wpe_ckrec_free(r);
}

/** U6: a folder the walk read to its end says a name that is not in it was not there, and nobody asks a tool. */
static void row_old_walked_folder_says_made(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a');
 row_folder(w, sizeof w);
 put_file(w, "u.c", "X\n");
 walk_side(r, WPE_CK_THEN, w);
 put_file(w, "n.c", "MADE LATER\n");
 expect_old("walked folder, no entry", r, w, "n.c", &a, WPE_CK_OLD_MADE);
 expect_from("walked folder, held by no tool", r, w, "n.c", &a, WPE_CK_FROM_IMAGE);
 wpe_ckrec_free(r);
}

/** U6b: a git checkpoint that fell back to copies starts the record again: no folder is a tool's any more. */
static void row_old_fallback_to_copies_asks_no_tool(void)
{
 char w[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a');
 old_tool_workspace(w, sizeof w, r);
 put_file(w, "u.c", "X\n");
 expect_old("before the fallback", r, w, "u.c", &a, WPE_CK_OLD_ASK_TOOL);
 wpe_ckrec_then_begin(r);
 walk_side(r, WPE_CK_THEN, w);
 put_file(w, "v.c", "X\n");
 expect_old("after the fallback", r, w, "v.c", &a, WPE_CK_OLD_MADE);
 wpe_ckrec_free(r);
}

/** U7: a file the checkpoint looked at and has no copy of, a place nobody read, and a declared write: NO_COPY. */
static void row_old_no_copy(void)
{
 char w[NAME_MAX_TEST], out[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a');
 WpeSeen look;
 old_tool_workspace(w, sizeof w, r);
 expect_old("no copy: a name the tool listed", r, w, "t.c", &a, WPE_CK_OLD_NO_COPY);
 outside_folder(out, sizeof out);
 put_file(out, "oc", "X\n");
 expect_old("no copy: a place the checkpoint never read", r, out, "oc", &a, WPE_CK_OLD_NO_COPY);
 path_of(p, sizeof p, out, "oc");
 look_of(out, "oc", &look);
 wpe_ckrec_declare(r, p, &look);
 expect_old("no copy: a declared write", r, out, "oc", &a, WPE_CK_OLD_NO_COPY);
 wpe_ckrec_free(r);
}

/** U8: the file's bytes could not be read, or there is no file: NO_COPY when it is there, NOTHING when it is not. */
static void row_old_unreadable_now(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText none = text_unreadable(), a = text_of('a');
 WpeSeen look, nothing;
 row_folder(w, sizeof w);
 put_file(w, "u.c", "X\n");
 walk_side(r, WPE_CK_THEN, w);
 path_of(p, sizeof p, w, "u.c");
 look_of(w, "u.c", &look);
 memset(&nothing, 0, sizeof nothing);
 expect_old("unreadable: the file is there", r, w, "u.c", &none, WPE_CK_OLD_NO_COPY);
 rows++;
 if (wpe_ckrec_old_text(r, p, &look, NULL, NULL) != WPE_CK_OLD_NO_COPY) say_fail("unreadable", "no digest at all is not NO_COPY");
 rows++;
 if (wpe_ckrec_old_text(r, p, &nothing, &none, NULL) != WPE_CK_OLD_NOTHING) say_fail("unreadable", "no file is not NOTHING");
 rows++;
 if (wpe_ckrec_old_text(r, p, &nothing, &a, NULL) == WPE_CK_OLD_NOTHING) say_fail("unreadable", "a digest of a file that is there said NOTHING");
 wpe_ckrec_free(r);
}

/** U9: texts of a path never make a verdict: a file the run made is still CREATED, and a later review is unchanged. */
static void row_old_texts_change_no_verdict(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a');
 row_folder(w, sizeof w);
 put_file(w, "u.c", "X\n");
 walk_side(r, WPE_CK_THEN, w);
 put_file(w, "n.c", "MADE\n");
 path_of(p, sizeof p, w, "n.c");
 wpe_ckrec_wrote(r, p, &a);
 wpe_ckrec_then_text(r, p, &a);
 wpe_ckrec_then_no_text(r, p, WPE_CK_WHY_NONE, NULL);
 walk_side(r, WPE_CK_NOW, w);
 expect_kind("texts: a file the run made", r, w, "n.c", WPE_CK_CREATED);
 expect_kind("texts: a file nobody touched", r, w, "u.c", ROW_NO_VERDICT);
 wpe_ckrec_free(r);
}

/** U10: the kept copies are found by the spelling the write owner used, "//" folded, and only the listed ones. */
static void row_kept_copies(void)
{
 char w[NAME_MAX_TEST], bak[NAME_MAX_TEST], file[NAME_MAX_TEST], spelled[NAME_MAX_TEST], other[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 const char *of;
 row_folder(w, sizeof w);
 path_of(bak, sizeof bak, w, "u.c.bak");
 path_of(file, sizeof file, w, "u.c");
 path_of(other, sizeof other, w, "v.c.bak");
 snprintf(spelled, sizeof spelled, "%s//u.c.bak", w);
 rows++;
 if (wpe_ckrec_kept_is(r, bak)) say_fail("kept", "a copy nobody listed is kept");
 wpe_ckrec_kept(r, bak, file, WPE_CK_OLD_EDITED, WPE_CK_FROM_IMAGE, NULL);
 wpe_ckrec_kept(r, bak, file, WPE_CK_OLD_MADE, WPE_CK_FROM_IMAGE, NULL);   /* listed again: one entry */
 rows++;
 if (!wpe_ckrec_kept_is(r, bak)) say_fail("kept", "a listed copy is not kept");
 rows++;
 if (!wpe_ckrec_kept_is(r, spelled)) say_fail("kept", "the same copy with a doubled slash is not kept");
 rows++;
 if (wpe_ckrec_kept_is(r, other)) say_fail("kept", "a name that only ends in .bak is kept");
 rows++;
 if (wpe_ckrec_kept_is(r, file)) say_fail("kept", "the file itself is a kept copy");
 of = wpe_ckrec_kept_file(r, bak);
 rows++;
 if (!of || strcmp(of, file) != 0) say_fail("kept", "the file of a kept copy is %s", of ? of : "none");
 {
  WpeCkText a = text_of('a');
  wpe_ckrec_wrote(r, file, &a);
 }
 wpe_ckrec_then_begin(r);
 rows++;
 if (wpe_ckrec_kept_is(r, bak)) say_fail("kept", "the checkpoint started again and still keeps the copy");
 {
  WpeCkText a = text_of('a');
  put_file(w, "u.c", "X\n");
  expect_old("the checkpoint started again forgets the run's own text", r, w, "u.c", &a, WPE_CK_OLD_NO_COPY);
 }
 wpe_ckrec_free(r);
}

/** Does a sentence hold a word?  The row says which. */
static void expect_has(const char *row, const char *line, const char *word)
{
 rows++;
 if (!strstr(line, word)) say_fail(row, "\"%s\" is not in: %s", word, line);
}

/** The words of the five answers that keep a copy, of the four that keep none, and of the refusal. */
static void row_kept_sentences(void)
{
 char line[WPE_CK_SENTENCE_MAX];
 static const WpeCkOld wordless[] = { WPE_CK_OLD_NOTHING, WPE_CK_OLD_HELD, WPE_CK_OLD_OWN, WPE_CK_OLD_ASK_TOOL };
 size_t i;
 for (i = 0; i < sizeof wordless / sizeof wordless[0]; i++) {
  rows++;
  if (wpe_ckrec_kept_sentence(line, sizeof line, wordless[i], WPE_CK_FROM_IMAGE, "/w/u.c", "/w/u.c.bak", NULL) != 0 || line[0])
   say_fail("kept words", "%s says something", old_name(wordless[i]));
 }
 (void)wpe_ckrec_kept_sentence(line, sizeof line, WPE_CK_OLD_EDITED, WPE_CK_FROM_IMAGE, "/w/u.c", "/w/u.c.bak", NULL);
 expect_has("edited, an image", line, "/w/u.c was changed during the run");
 expect_has("edited, an image", line, "is in /w/u.c.bak");
 expect_has("edited, an image", line, "from the start of the run");
 (void)wpe_ckrec_kept_sentence(line, sizeof line, WPE_CK_OLD_EDITED, WPE_CK_FROM_TOOL, "/w/u.c", "/w/u.c.bak", NULL);
 expect_has("edited, git's form", line, "not as git's checkpoint holds it");
 expect_has("edited, git's form", line, "r puts back git's copy");
 rows++;
 if (strstr(line, "not by the assistant")) say_fail("edited, git's form", "claims who changed it: %s", line);
 (void)wpe_ckrec_kept_sentence(line, sizeof line, WPE_CK_OLD_MADE, WPE_CK_FROM_IMAGE, "/w/u.c", "/w/u.c.bak", NULL);
 expect_has("made", line, "was not there under this name when the run began");
 rows++;
 if (strstr(line, "did not make")) say_fail("made", "claims who made it: %s", line);
 (void)wpe_ckrec_kept_sentence(line, sizeof line, WPE_CK_OLD_NO_COPY, WPE_CK_FROM_IMAGE, "/w/u.c", "/w/u.c.bak", NULL);
 expect_has("no copy", line, "the checkpoint has no copy of /w/u.c");
 expect_has("no copy", line, "r cannot restore this file");
 (void)wpe_ckrec_kept_sentence(line, sizeof line, WPE_CK_OLD_NOT_CHECKED, WPE_CK_FROM_TOOL, "/w/u.c", "/w/u.c.bak", "git did not answer");
 expect_has("not checked", line, "could not be compared with the checkpoint (git did not answer)");
 expect_has("not checked", line, "is in /w/u.c.bak");
 (void)wpe_ckrec_kept_sentence(line, sizeof line, WPE_CK_OLD_UNSURE, WPE_CK_FROM_IMAGE, "/w/u.c", "/w/u.c.bak", NULL);
 expect_has("unsure", line, "may hold the assistant's own text or a change of yours, it cannot be told");
 expect_has("unsure", line, "is in /w/u.c.bak");
 (void)wpe_ckrec_unkept_sentence(line, sizeof line, "/w/u.c", "/w/u.c.bak", "No space left on device", ENOSPC);
 expect_has("refusal", line, "Cannot write /w/u.c");
 expect_has("refusal", line, "Nothing was written");
 expect_has("refusal", line, "Free space in /w, then ask again");
 (void)wpe_ckrec_unkept_sentence(line, sizeof line, "/w/u.c", "/w/u.c.bak", "File exists", EEXIST);
 expect_has("refusal, name taken", line, "Move what is at /w/u.c.bak aside, then ask again");
 if (strstr(line, "Free space")) say_fail("refusal, name taken", "advises room for a taken name: %s", line);
 (void)wpe_ckrec_unkept_sentence(line, sizeof line, "/w/u.c", "/w/u.c.bak", "Permission denied", EACCES);
 expect_has("refusal, folder closed", line, "The folder /w takes no new file: make it writable, then ask again");
 if (strstr(line, "Free space")) say_fail("refusal, folder closed", "advises room for a closed folder: %s", line);
 (void)wpe_ckrec_unkept_sentence(line, sizeof line, "/w/u.c", "/w/u.c.bak", "File too large", EFBIG);
 expect_has("refusal, size limit", line, "Free space in /w, then ask again");
 (void)wpe_ckrec_unkept_sentence(line, sizeof line, "/w/u.c", "/w/u.c.bak", "File name too long", ENAMETOOLONG);
 expect_has("refusal, name too long", line, "The name of its copy is too long for the folder /w: shorten the file's name");
 if (strstr(line, "Free space")) say_fail("refusal, name too long", "advises room for a long name: %s", line);
 if (strstr(line, "/w/u.c.bak is too long")) say_fail("refusal, name too long", "calls the name tried too long: %s", line);
 (void)wpe_ckrec_unkept_sentence(line, sizeof line, "/w/u.c", "/w/u.c~/x", "Not a directory", ENOTDIR);
 expect_has("refusal, other cause", line, "Not a directory");
 expect_has("refusal, other cause", line, "Nothing was written.");
 if (strstr(line, "Free space") || strstr(line, "make it writable") || strstr(line, "aside"))
  say_fail("refusal, other cause", "gives advice for another cause: %s", line);
}

/** U11: the words a tool gave for not answering stay with the path, so a later write says the same cause. */
static void row_old_reason_is_kept(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], q[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 old_tool_workspace(w, sizeof w, r);
 path_of(p, sizeof p, w, "u3.c");
 path_of(q, sizeof q, w, "u4.c");
 rows++;
 if (strcmp(wpe_ckrec_old_reason(r, p), "") != 0) say_fail("reason", "a path nobody asked about has a reason");
 wpe_ckrec_then_no_text(r, p, WPE_CK_WHY_TOOL, "the question ran past the time limit");
 rows++;
 if (strcmp(wpe_ckrec_old_reason(r, p), "the question ran past the time limit") != 0)
  say_fail("reason", "the reason is %s", wpe_ckrec_old_reason(r, p));
 wpe_ckrec_then_no_text(r, q, WPE_CK_WHY_NONE, "not a reason of a missing file");
 rows++;
 if (strcmp(wpe_ckrec_old_reason(r, q), "") != 0) say_fail("reason", "a file the tool does not hold has a reason");
 wpe_ckrec_then_begin(r);
 rows++;
 if (strcmp(wpe_ckrec_old_reason(r, p), "") != 0) say_fail("reason", "a new checkpoint kept the reason");
 wpe_ckrec_free(r);
}

/** U12: a text the tool holds over what the editor copies is NO_COPY from then on, with the tool never asked again. */
static void row_old_too_large_is_no_copy(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 WpeCkText a = text_of('a');
 old_tool_workspace(w, sizeof w, r);
 put_file(w, "big.c", "X\n");
 expect_old("too large: not asked yet", r, w, "big.c", &a, WPE_CK_OLD_ASK_TOOL);
 path_of(p, sizeof p, w, "big.c");
 wpe_ckrec_then_too_large(r, p);
 expect_old("too large: no copy", r, w, "big.c", &a, WPE_CK_OLD_NO_COPY);
 expect_from("too large: the tool's", r, w, "big.c", &a, WPE_CK_FROM_TOOL);
 wpe_ckrec_free(r);
}

/** U13: the copy kept of a file is found by the file, and a new checkpoint forgets it. */
static void row_kept_copy_of_a_file(void)
{
 char w[NAME_MAX_TEST], bak[NAME_MAX_TEST], file[NAME_MAX_TEST], other[NAME_MAX_TEST], line[WPE_CK_SENTENCE_MAX];
 char second[NAME_MAX_TEST];
 WpeCkRecord *r = new_record(BOUND_BIG);
 row_folder(w, sizeof w);
 path_of(bak, sizeof bak, w, "u.c.bak");
 path_of(file, sizeof file, w, "u.c");
 path_of(other, sizeof other, w, "v.c");
 rows++;
 if (wpe_ckrec_kept_row_note_of(r, file, line, sizeof line) != 0 || line[0] != '\0')
  say_fail("row note of", "a file nobody kept a copy of has a note: %s", line);
 wpe_ckrec_kept(r, bak, file, WPE_CK_OLD_EDITED, WPE_CK_FROM_IMAGE, NULL);
 rows++;
 if (wpe_ckrec_kept_row_note_of(r, bak, line, sizeof line) != 0)
  say_fail("row note of", "the copy itself has a note: %s", line);
 (void)wpe_ckrec_kept_target_sentence(line, sizeof line, "/w/u.c.bak", "/w/u.c");
 expect_has("kept target", line, "Cannot write /w/u.c.bak");
 expect_has("kept target", line, "holds an earlier text of /w/u.c, kept during this run, and is not overwritten");
 expect_has("kept target", line, "Nothing was written");
 /* @scenario SC-bak-owner-U14: the row names every copy kept of the file, each by its own name. */
 (void)wpe_ckrec_kept_row_note_of(r, file, line, sizeof line);
 rows++;
 if (strcmp(line, " (kept: u.c.bak)") != 0) say_fail("row note of", "one copy: %s", line);
 path_of(second, sizeof second, w, "u.c.bak.1");
 wpe_ckrec_kept(r, second, file, WPE_CK_OLD_EDITED, WPE_CK_FROM_IMAGE, NULL);
 (void)wpe_ckrec_kept_row_note_of(r, file, line, sizeof line);
 rows++;
 if (strcmp(line, " (kept: u.c.bak, u.c.bak.1)") != 0) say_fail("row note of", "two copies: %s", line);
 rows++;
 if (wpe_ckrec_kept_row_note_of(r, other, line, sizeof line) != 0 || line[0] != '\0')
  say_fail("row note of", "another file has a note: %s", line);
 wpe_ckrec_then_begin(r);
 rows++;
 if (wpe_ckrec_kept_row_note_of(r, file, line, sizeof line) != 0)
  say_fail("row note of", "a new checkpoint kept the copies: %s", line);
 wpe_ckrec_free(r);
}

/* @scenario SC-ai-open-run-U12: after a run that was cut off, what nobody can say whose it is: r leaves it, f asks. */
static void row_doubt_words(void)
{
 static const WpeCkVerdictKind asks[] = { WPE_CK_DOUBT, WPE_CK_MISSING, WPE_CK_BITS_DOUBT };
 char line[WPE_CK_SENTENCE_MAX];
 size_t i;
 for (i = 0; i < sizeof asks / sizeof asks[0]; i++) {
  WpeCkVerdict v = wpe_ckrec_verdict_kept(asks[i], "/w/a.c", 3);
  rows++;
  if (!wpe_ckrec_kind_is_kept(asks[i]) || !wpe_ckrec_kind_asks(asks[i])) say_fail("doubt", "%s: r would act on it, or f would not ask", kind_name((int)asks[i]));
  rows++;
  if (!wpe_ckrec_row_text(&v) || strlen(wpe_ckrec_row_text(&v)) > WPE_CK_ROW_MAX) say_fail("doubt", "%s: its row", kind_name((int)asks[i]));
  wpe_ckrec_sentence(line, sizeof line, &v);
  expect_has("doubt", line, "by the run or by you");
  expect_has("doubt", line, "f asks");
  wpe_ckrec_asks_question(line, sizeof line, asks[i], "a.c");
  expect_has("doubt", line, "by the run or by you");
  expect_has("doubt", line, "y = ");
  expect_has("doubt", line, "n = ");
 }
 rows++;
 if (wpe_ckrec_kind_is_gone(WPE_CK_DOUBT) || !wpe_ckrec_kind_is_gone(WPE_CK_MISSING)) say_fail("doubt", "which of the two is gone");
 rows++;
 if (wpe_ckrec_kind_asks(WPE_CK_CHANGED_SINCE) || wpe_ckrec_kind_asks(WPE_CK_CREATED)) say_fail("doubt", "a kind that is no doubt asks");
}

static int  bits_said;
static char bits_path[NAME_MAX_TEST];
static mode_t bits_was, bits_now;

static void bits_hear(const char *path, mode_t was, mode_t now, void *data)
{
 (void)data;
 bits_said++;
 snprintf(bits_path, sizeof bits_path, "%s", path);
 bits_was = was & 07777;
 bits_now = now & 07777;
}

/* @scenario SC-ai-revert-bits-U06: the two looks of the record tell each plain file with other bits, once, and no link. */
static void row_bits_changed(void)
{
 char w[NAME_MAX_TEST], other[NAME_MAX_TEST], line[WPE_CK_ROW_MAX + 1];
 WpeCkRecord *r = new_record(BOUND_BIG);

 row_folder(w, sizeof w);
 put_file(w, "same.txt", "s\n");
 put_file(w, "other.txt", "o\n");
 symlink_folder(w, "link", "other.txt");
 path_of(other, sizeof other, w, "other.txt");
 if (chmod(other, 0640) != 0) say_fail("bits", "chmod");
 walk_side(r, WPE_CK_THEN, w);
 if (chmod(other, 0750) != 0) say_fail("bits", "chmod");
 put_file(w, "new.txt", "n\n");
 walk_side(r, WPE_CK_NOW, w);
 bits_said = 0;
 wpe_ckrec_bits_changed(r, bits_hear, NULL);
 rows++;
 if (bits_said != 1 || strcmp(bits_path, other) != 0 || bits_was != 0640 || bits_now != 0750)
  say_fail("bits", "%d said, the last %s from %04o to %04o", bits_said, bits_path, (unsigned)bits_was, (unsigned)bits_now);
 wpe_ckrec_bits_row(line, sizeof line, 0, (4u << 9) | 0755u, 0);     /* setuid, as a number: no file gets it */
 expect_has("bits", line, "mode 4755 to 0000");
 wpe_ckrec_free(r);
}

/* ---- the checkpoint's side as lines ------------------------------------------ */

#define DUMP_MAX 16384
#define HEX_64   "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define ODD_NAME "a b\\n\nc.c"           /* a blank, a backslash and a line break in one name */

/** Give a text line by line to a record; the number of lines that were refused. */
static int take_lines(WpeCkRecord *r, const char *root, const char *text)
{
 char *own = strdup(text), *line = own, *next;
 int refused = 0;
 if (!own) return -1;
 for (; *line; line = next) {
  next = strchr(line, '\n');
  if (!next) { refused++; break; }
  *next++ = '\0';
  if (wpe_ckrec_take_line(r, root, NULL, line) != 0) { say_fail("lines", "refused: %s", line); refused++; }
 }
 free(own);
 return refused;
}

/** Everything the review would say, in one text. */
static void dump_verdicts(WpeCkRecord *r, char *out, size_t n)
{
 const WpeCkVerdict *all;
 int i, nv = wpe_ckrec_judge_all(r, &all);
 size_t len = 0;
 out[0] = '\0';
 for (i = 0; i < nv && len < n; i++)
  len += (size_t)snprintf(out + len, n - len, "%s %s<-%s image=%d folder=%d why=%d\n", kind_name((int)all[i].kind),
                          all[i].path, all[i].from ? all[i].from : "", all[i].image, all[i].is_folder, (int)all[i].why);
 if (len < n) snprintf(out + len, n - len, "unseen=%d whole=%d\n", wpe_ckrec_unseen(r), wpe_ckrec_whole(r));
}

/** A record of a workspace with one name of every kind, and what the run then does there. */
static void lines_workspace(WpeCkRecord *r, const char *w)
{
 char p[NAME_MAX_TEST], bak[NAME_MAX_TEST];
 WpeSeen seen;
 make_folder(w, "d");
 make_folder(w, "gone");
 put_file(w, "held.c", "held\n");
 put_file(w, "listed.c", "listed\n");
 put_file(w, "same.c", "same\n");
 put_file(w, "his.c", "his\n");
 put_file(w, "told.c", "told\n");
 put_file(w, "d/in.c", "in\n");
 put_file(w, "gone/g.c", "g\n");
 put_file(w, ".hidden", "h\n");
 put_file(w, ODD_NAME, "odd\n");
 walk_side(r, WPE_CK_THEN, w);
 hold_image(r, w, "held.c", 0);
 path_of(p, sizeof p, w, "d");
 wpe_ckrec_folder_bits(r, p, 0750);
 path_of(p, sizeof p, w, "told.c");
 wpe_ckrec_declare(r, p, NULL);
 path_of(bak, sizeof bak, w, "held.c.bak");
 path_of(p, sizeof p, w, "held.c");
 wpe_ckrec_kept(r, bak, p, WPE_CK_OLD_EDITED, WPE_CK_FROM_TOOL, "git said no");
 replace_file(w, "his.c", "his own save\n");
 path_of(p, sizeof p, w, "his.c");
 if (wpe_seen_look_name(p, 0, &seen) == 0) wpe_ckrec_user_saved(r, p, &seen);
}

static void lines_run(const char *w)
{
 replace_file(w, "held.c", "now and longer\n");
 remove_file(w, "listed.c");
 remove_file(w, "gone/g.c");
 rename_to(w, "d", "e");
 rename_to(w, ODD_NAME, "plain.c");
 replace_file(w, "told.c", "written by somebody\n");
 put_file(w, "made.c", "made\n");
}

/* @scenario SC-ai-open-run-U01: a record read back from its lines judges as the one that wrote them. */
static void row_lines_round_trip(int bound)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], *text, *again;
 static char a[DUMP_MAX], b[DUMP_MAX];
 WpeCkRecord *r = new_record(bound), *s = new_record(bound);
 const char *of;
 mode_t mode = 0;
 WpeSeen seen;
 row_folder(w, sizeof w);
 lines_workspace(r, w);
 text = wpe_ckrec_then_lines(r);
 rows++;
 if (!text || take_lines(s, w, text) != 0) say_fail("lines", "bound %d: a line of the record's own was refused", bound);
 again = wpe_ckrec_then_lines(s);
 rows++;
 if (!text || !again || strcmp(text, again) != 0) say_fail("lines", "bound %d: read and written again:\n%s\n---\n%s", bound, text, again);
 lines_run(w);
 walk_side(r, WPE_CK_NOW, w);
 walk_side(s, WPE_CK_NOW, w);
 dump_verdicts(r, a, sizeof a);
 dump_verdicts(s, b, sizeof b);
 rows++;
 if (strcmp(a, b) != 0) say_fail("lines", "bound %d: the verdicts differ:\n%s---\n%s", bound, a, b);
 path_of(p, sizeof p, w, "held.c.bak");
 of = wpe_ckrec_kept_file(s, p);
 rows++;
 if (!of || strcmp(strrchr(of, '/'), "/held.c") != 0) say_fail("lines", "the kept copy is lost: %s", of ? of : "none");
 path_of(p, sizeof p, w, "his.c");
 rows++;
 if (wpe_seen_look_name(p, 0, &seen) != 0 || !wpe_ckrec_user_saved_is(s, p, &seen)) say_fail("lines", "his own save is lost");
 path_of(p, sizeof p, w, "d");
 rows++;
 if (!wpe_ckrec_then_mode(s, p, &mode) || (mode & 07777) != (wpe_ckrec_then_mode(r, p, &mode) ? (mode & 07777) : 0))
  say_fail("lines", "the folder's bits differ");
 free(text);
 free(again);
 wpe_ckrec_free(r);
 wpe_ckrec_free(s);
}

/* @scenario SC-ai-open-run-U02: what the record learns during the run is added behind it, and the last line counts. */
static void row_lines_of_one_path(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], *text, *more;
 WpeCkRecord *r = new_record(BOUND_BIG), *s = new_record(BOUND_BIG);
 int image = WPE_CK_NO_IMAGE;
 row_folder(w, sizeof w);
 put_file(w, "a.c", "then\n");
 walk_side(r, WPE_CK_THEN, w);
 text = wpe_ckrec_then_lines(r);
 hold_image(r, w, "a.c", 7);
 path_of(p, sizeof p, w, "a.c");
 more = wpe_ckrec_path_lines(r, p);
 replace_file(w, "a.c", "now and longer\n");
 rows++;
 if (!text || !more || take_lines(s, w, text) != 0 || take_lines(s, w, more) != 0) say_fail("path lines", "refused");
 walk_side(s, WPE_CK_NOW, w);
 rows++;
 if (!wpe_ckrec_may_restore(s, p, &image) || image != 7) say_fail("path lines", "the copy taken at the write is not known: %d", image);
 free(more);
 path_of(p, sizeof p, w, "nothing.c");
 more = wpe_ckrec_path_lines(r, p);
 rows++;
 if (!more || more[0]) say_fail("path lines", "a path nobody knows has a line: %s", more ? more : "NULL");
 free(more);
 free(text);
 wpe_ckrec_free(r);
 wpe_ckrec_free(s);
}

/* @scenario SC-ai-open-run-U20: his save of a file the run had changed is known again from its line, a line cut before
   its end leaves what the lines before it say, and a write in place after his save makes the file the run's. */
static void row_lines_of_a_save_over_a_change(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], *text, *more, *cut;
 WpeCkRecord *r = new_record(BOUND_BIG), *s = new_record(BOUND_BIG);
 WpeCkText same = { 1, "aa" }, other = { 1, "bb" };
 WpeSeen saved, now;
 row_folder(w, sizeof w);
 put_file(w, "a.c", "then\n");
 walk_side(r, WPE_CK_THEN, w);
 text = wpe_ckrec_then_lines(r);
 path_of(p, sizeof p, w, "a.c");
 rows++;
 if (wpe_seen_look_name(p, 0, &saved) != 0) say_fail("save over", "no look at the file");
 wpe_ckrec_user_saved(r, p, &saved);
 wpe_ckrec_saved_over(r, p);
 more = wpe_ckrec_path_lines(r, p);
 rows++;
 if (!text || !more || take_lines(s, w, text) != 0 || take_lines(s, w, more) != 0) say_fail("save over", "refused");
 rows++;
 if (!wpe_ckrec_user_saved_is(s, p, &saved) || !wpe_ckrec_saved_over_is(s, p)) say_fail("save over", "not known again: %s", more ? more : "NULL");
 cut = more ? strstr(more, "U ") : NULL;
 if (cut) cut[strlen("U 1,2")] = '\0';
 rows++;
 if (!cut || wpe_ckrec_take_line(s, w, NULL, cut) == 0 || !wpe_ckrec_user_saved_is(s, p, &saved) || !wpe_ckrec_saved_over_is(s, p))
  say_fail("save over", "a line that was cut changed what was known");
 wpe_ckrec_user_saved_text(s, p, "aa");
 rows++;
 if (chmod(p, 0600) != 0 || wpe_seen_look_name(p, 0, &now) != 0 || wpe_ckrec_user_saved_is(s, p, &now) ||
     !wpe_ckrec_user_saved_asks_text(s, p, &now) || wpe_ckrec_user_saved_still(s, p, &now, &other) ||
     !wpe_ckrec_user_saved_still(s, p, &now, &same) || !wpe_ckrec_user_saved_is(s, p, &now))
  say_fail("save over", "a file whose bits were set is not told by its text");
 put_file(w, "a.c", "then the run\n");
 rows++;
 if (wpe_seen_look_name(p, 0, &now) != 0 || wpe_ckrec_user_saved_is(s, p, &now) ||
     wpe_ckrec_user_saved_still(s, p, &now, &other) || wpe_ckrec_user_saved_is(s, p, &now))
  say_fail("save over", "a write in place after his save still counts as his");
 free(more);
 free(text);
 wpe_ckrec_free(r);
 wpe_ckrec_free(s);
}

/* @scenario SC-ai-open-run-U03: a line that is not whole, or not of this workspace, is refused and changes nothing. */
static void row_lines_foreign_text(void)
{
#define ENTRY_HEAD "e 2 0 0 0 0 0 0 -1 0 0 0 0 \\e "
#define ENTRY_LOOK "32768,1,2,3,4,420,5,1,6,7,8,9,0,0,0,0"
 static const char *const bad[] = {
  "", " ", "e", "x 1", "z", ENTRY_HEAD ENTRY_LOOK " -",
  ENTRY_HEAD ENTRY_LOOK " - /elsewhere/a.c",                 /* not below the workspace */
  ENTRY_HEAD ENTRY_LOOK " - /wspace/a.c",                    /* only its name begins the same */
  ENTRY_HEAD ENTRY_LOOK " - /ws/../etc/passwd",
  ENTRY_HEAD ENTRY_LOOK " - /ws/d/..",
  ENTRY_HEAD ENTRY_LOOK " - /ws//a.c",
  ENTRY_HEAD ENTRY_LOOK " - ws/a.c",
  ENTRY_HEAD ENTRY_LOOK " - \\e",
  ENTRY_HEAD ENTRY_LOOK " - /ws/a.c more",
  ENTRY_HEAD ENTRY_LOOK " - /ws/a\\x.c",
  ENTRY_HEAD ENTRY_LOOK " - /ws/a.c\\",
  ENTRY_HEAD "1,2,3 - /ws/a.c",
  ENTRY_HEAD ENTRY_LOOK ",1 - /ws/a.c",
  ENTRY_HEAD "32768,1,2,3,4,420,99999999999999999999,1,6,7,8,9,0,0,0,0 - /ws/a.c",
  "e 9 0 0 0 0 0 0 -1 0 0 0 0 \\e " ENTRY_LOOK " - /ws/a.c",
  "e -1 0 0 0 0 0 0 -1 0 0 0 0 \\e " ENTRY_LOOK " - /ws/a.c",
  "e 3 0 0 0 0 0 0 -1 0 0 0 0 \\e " ENTRY_LOOK " - /ws/a.c",   /* held, and no copy */
  "e 2 0 0 0 0 0 0 4 0 0 0 0 \\e " ENTRY_LOOK " - /ws/a.c",    /* a copy, and not held */
  "e 3 0 0 0 0 0 0 999999999999 0 0 0 0 \\e " ENTRY_LOOK " - /ws/a.c",
  "e 2 0 2 0 0 0 0 -1 0 0 0 0 \\e " ENTRY_LOOK " - /ws/a.c",
  "e 3 0 0 0 0 0 0 1 0 0 0 0 " HEX_64 "0 " ENTRY_LOOK " - /ws/a.c",
  "e 3 0 0 0 0 0 0 1 0 0 0 0 abc " ENTRY_LOOK " - /ws/a.c",
  "k 3 0 \\e /ws/a.bak /etc/passwd", "k 99 0 \\e /ws/a.bak /ws/a", "u - /etc/passwd", "u /ws/a.c", "b 99999 /ws/d",
  "b 448 /etc", "t /", "c 1 2 3", "c -1 0 0 0 0", "n 1 0 \\e", "n 77 0 \\e /ws" };
 WpeCkRecord *r = new_record(BOUND_BIG);
 char *before = wpe_ckrec_then_lines(r), *after, longpath[WPE_PATH_SIZE + 200];
 size_t i, head;
 for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
  rows++;
  if (wpe_ckrec_take_line(r, "/ws", "/home/me/link",bad[i]) == 0) say_fail("foreign lines", "taken: %s", bad[i]);
 }
 head = (size_t)snprintf(longpath, sizeof longpath, "%s", ENTRY_HEAD ENTRY_LOOK " - /ws/");
 memset(longpath + head, 'a', sizeof longpath - head - 1);
 longpath[sizeof longpath - 1] = '\0';
 rows++;
 if (wpe_ckrec_take_line(r, "/ws", "/home/me/link",longpath) == 0) say_fail("foreign lines", "a name longer than the system's was taken");
 after = wpe_ckrec_then_lines(r);
 rows++;
 if (!before || !after || strcmp(before, after) != 0) say_fail("foreign lines", "a refused line left something:\n%s", after);
 rows++;
 if (wpe_ckrec_take_line(r, "/ws", "/home/me/link",ENTRY_HEAD ENTRY_LOOK " - /ws/a..b/c...c") != 0) say_fail("foreign lines", "dots inside a name were refused");
 rows++;
 if (wpe_ckrec_take_line(r, "/ws", "/home/me/link", ENTRY_HEAD ENTRY_LOOK " - /home/me/link/a.c") != 0)
  say_fail("foreign lines", "a name by the workspace's other name was refused");
 rows++;
 if (wpe_ckrec_take_line(r, "/ws", NULL, ENTRY_HEAD ENTRY_LOOK " - /home/me/link/a.c") == 0)
  say_fail("foreign lines", "a name by another name nobody gave was taken");
 free(before);
 free(after);
 wpe_ckrec_free(r);
}

/* @scenario SC-ai-open-run-U04: the workspace's disk has another number after a restart; another disk below it has not. */
static void row_lines_other_device(void)
{
 char w[NAME_MAX_TEST], p[NAME_MAX_TEST], *text;
 WpeCkRecord *r = new_record(BOUND_BIG), *s = new_record(BOUND_BIG);
 WpeSeen seen;
 dev_t here = 0;
 row_folder(w, sizeof w);
 put_file(w, "a.c", "then\n");
 path_of(p, sizeof p, w, "a.c");
 if (wpe_seen_look_name(p, 0, &seen) == 0) here = seen.seen_dev;
 walk_side(r, WPE_CK_THEN, w);
 wpe_ckrec_change_device(r, here, here + 1000);     /* the lines an editor wrote before the restart */
 text = wpe_ckrec_then_lines(r);
 if (!text || take_lines(s, w, text) != 0) say_fail("device", "refused");
 wpe_ckrec_change_device(s, here + 2000, here);
 walk_side(s, WPE_CK_NOW, w);
 expect_kind("device: another disk's number is left alone", s, w, "a.c", WPE_CK_CANNOT_SAY);
 wpe_ckrec_change_device(s, here + 1000, here);
 walk_side(s, WPE_CK_NOW, w);
 expect_kind("device: the workspace's own number follows, nothing changed", s, w, "a.c", ROW_NO_VERDICT);
 free(text);
 wpe_ckrec_free(r);
 wpe_ckrec_free(s);
}

int main(void)
{
 if (test_seam_lane_restore(SEAM_PROGRAM) != 0)
  return 2;
 if (test_dir_make(dir, sizeof dir, "ckrec") != 0) {
  printf("test_ai_ckrec: no test folder\n");
  return 1;
 }
 row_table();
 row_table_notes();
 row_renames();
 row_second_name();
 row_other_spelling();
 row_link_at_the_old_spelling();
 row_replaced_then_moved();
 row_order();
 row_order_on_a_back_only_system();
 row_order_with_no_birth();
 row_then_bound();
 row_now_bound_counts_only_new_names();
 row_refusals();
 row_absent_is_not_unreached();
 row_no_birth();
 row_no_birth_renamed_and_changed();
 row_maybe_copy();
 row_may_remove_looks_again();
 row_spelling();
 row_no_look_is_no_identity();
 row_removed_beside_a_cut_place();
 row_claimed_removal_under_a_cut();
 row_removed_beside_a_later_birth();
 row_removed_beside_a_later_birth_same_size();
 row_removed_folder_beside_a_later_birth();
 row_removed_folder_with_no_birth();
 row_moved_folder_with_no_birth(0);
 row_moved_folder_with_no_birth(1);
 row_a_rename_on_a_back_only_birth();
 row_replaced_names_its_source();
 row_replaced_folder_names_its_source();
 row_folder_renamed_under_a_cut();
 row_proven_rename_under_a_cut();
 row_proven_claim_survives_a_later_one();
 row_unread_folder_replaced();
 row_ignored_files_on_both_sides();
 row_root_replaced_by_a_link();
 row_renamed_to_a_hidden_name();
 row_renamed_to_a_look_alike_is_a_move();
 row_git_folder_is_own_only_at_the_root();
 row_held_file_under_a_replaced_root();
 row_gone_kinds();
 row_new_dot_paths_are_created();
 row_dot_name_walk_battery();
 row_hidden_cap_and_unlooked();
 row_places();
 row_changed_no_copy();
 row_then_of_agrees_with_the_judge();
 row_then_of_follows_the_object();
 row_declared_writes();
 row_declared_write_inside_the_walk();
 row_late_copy();
 row_quiet_names();
 row_quiet_sentence_is_bounded();
 row_words();
 row_sandbox_note();
 row_stopped_note();
 row_old_own_text();
 row_old_other_text_is_not_own();
 row_old_image_text();
 row_old_moved_file_by_object();
 row_folders_the_checkpoint_did_not_list();
 row_older_file_in_a_folder_that_was_there();
 row_older_folder_nobody_read_came_in();
 row_empty_folder_a_walk_did_not_see();
 row_old_asks_the_tool();
 row_old_asks_the_tool_only_below_its_folder();
 row_old_walked_folder_says_made();
 row_old_fallback_to_copies_asks_no_tool();
 row_old_no_copy();
 row_old_unreadable_now();
 row_old_texts_change_no_verdict();
 row_kept_copies();
 row_kept_sentences();
 row_old_reason_is_kept();
 row_old_too_large_is_no_copy();
 row_kept_copy_of_a_file();
 row_doubt_words();
 row_bits_changed();
 row_lines_round_trip(BOUND_BIG * 10);
 row_lines_round_trip(BOUND_SMALL);
 row_lines_of_one_path();
 row_lines_of_a_save_over_a_change();
 row_lines_foreign_text();
 row_lines_other_device();
 remove_test_folder();
 fails += test_dir_failures;
 printf("test_ai_ckrec: %d checks, %d failed\n", rows, fails);
 return fails != 0;
}
