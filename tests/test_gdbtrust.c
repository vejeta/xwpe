/* test_gdbtrust.c -- which entries of the user's own gdb safe-path a start gives gdb.
 *
 * A project the user downloaded, a home beside it, and entries as a
 * ~/.gdbinit may hold them.  What reaches the project, what others can write
 * and what gdb would read as something else is left out with a reason; what is
 * the user's own is admitted by its resolved path.  And the answer of gdb is
 * read as gdb writes it.
 */
#include <ftw.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../we_gdbtrust.h"
#include "test_watchdog.h"
#include "testdir.h"

#define PATH_ROOM  WPE_PATH_SIZE
#define ANSWER_MAX 256
#define MAIN_GUARD_S 60

static int failures;
static char base[PATH_ROOM];     /* the scratch folder, resolved */

static void expect_int(const char *name, int got, int want)
{
 if (got == want)
  return;
 printf("FAIL %s: got %d, want %d\n", name, got, want);
 failures++;
}

static void expect_str(const char *name, const char *got, const char *want)
{
 if (got && !strcmp(got, want))
  return;
 printf("FAIL %s: got \"%s\", want \"%s\"\n", name, got ? got : "(none)", want);
 failures++;
}

/* A path below the scratch folder; one of four buffers in turn. */
static const char *at(const char *rel)
{
 static char room[4][PATH_ROOM + 128];
 static int turn;

 turn = (turn + 1) % 4;
 test_path_join(room[turn], sizeof room[turn], base, rel);
 return room[turn];
}

static void make_dir(const char *rel, mode_t mode)
{
 if (mkdir(at(rel), 0700) != 0 || chmod(at(rel), mode) != 0) {
  perror(rel);
  exit(2);
 }
}

static void make_file(const char *rel, mode_t mode)
{
 FILE *fp = fopen(at(rel), "w");

 if (!fp || fclose(fp) != 0 || chmod(at(rel), mode) != 0) {
  perror(rel);
  exit(2);
 }
}

static void make_link(const char *to, const char *rel)
{
 if (symlink(at(to), at(rel)) != 0) {
  perror(rel);
  exit(2);
 }
}

static int remove_one(const char *path, const struct stat *st, int kind, struct FTW *w)
{
 (void)st; (void)kind; (void)w;
 return remove(path);
}

/* The project is a checkout; the program lies in its build folder. */
static void ground_of_the_project(WpeGdbGround *g)
{
 wpe_gdbtrust_ground_start(g, at("home"));
 wpe_gdbtrust_ground_add(g, at("home/dl/proj/build"));
}

static void left_out(const char *name, const WpeGdbGround *g, const char *entry, const char *want)
{
 char real[PATH_ROOM];
 const char *why;

 expect_int(name, wpe_gdbtrust_judge(g, entry, real, sizeof real, &why), WPE_GDBTRUST_LEFT_OUT);
 expect_str(name, why, want);
}

static void admitted(const char *name, const WpeGdbGround *g, const char *entry, const char *want)
{
 char real[PATH_ROOM] = "";
 const char *why;

 expect_int(name, wpe_gdbtrust_judge(g, entry, real, sizeof real, &why), WPE_GDBTRUST_ADMITTED);
 expect_str(name, real, want);
}

static void nothing(const char *name, const WpeGdbGround *g, const char *entry)
{
 char real[PATH_ROOM];
 const char *why;

 expect_int(name, wpe_gdbtrust_judge(g, entry, real, sizeof real, &why), WPE_GDBTRUST_NOTHING);
}

static void case_the_project_is_never_trusted(void)
{
 WpeGdbGround g;

 ground_of_the_project(&g);
 left_out("T1 beside the program's folder", &g, at("home/dl/proj/scripts"), "it is in the project");
 left_out("T1 a link to it", &g, at("home/to-scripts"), "it is in the project");
 left_out("T1 a file of it", &g, at("home/dl/proj/scripts/p.py"), "it is in the project");
 left_out("T1 by way of ..", &g, at("home/printers/../dl/proj/scripts"), "it is in the project");
 left_out("T9 every folder", &g, "/", "it holds the project");
 left_out("T9 a parent", &g, at("home/dl"), "it holds the project");
 left_out("T9 the home", &g, "~", "it holds the project");
 left_out("T9 the program's folder itself", &g, at("home/dl/proj/build"), "it holds the project");
 wpe_gdbtrust_ground_free(&g);
}

static void case_what_is_the_users_is_trusted(void)
{
 WpeGdbGround g;
 const struct passwd *pw = getpwuid(geteuid());
 const struct group *gr = getgrgid(getegid());

 ground_of_the_project(&g);
 wpe_gdbtrust_ground_add(&g, at("home"));       /* the editor was started at home */
 admitted("T3 ~/printers", &g, "~/printers", at("home/printers"));
 admitted("a link outside the project", &g, at("home/to-printers"), at("home/printers"));
 admitted("a file", &g, at("home/printers/p.py"), at("home/printers/p.py"));
 if (pw && gr && !strcmp(pw->pw_name, gr->gr_name) && !gr->gr_mem[0])
  admitted("T4 a private group may write it", &g, at("home/shared"), at("home/shared"));
 left_out("the home itself, all the same", &g, "~/", "it holds the project");
 wpe_gdbtrust_ground_free(&g);
}

static void case_what_others_can_write_is_not(void)
{
 WpeGdbGround g;

 ground_of_the_project(&g);
 left_out("T7 a folder all can write", &g, at("open"), "others can write it");
 left_out("T7 a file all can write", &g, at("home/printers/loose.py"), "others can write it");
 left_out("T5 below a folder all can write", &g, at("open/mine"), "others can write a folder above it");
 left_out("T5 a file there", &g, at("open/mine.py"), "others can write a folder above it");
 wpe_gdbtrust_ground_free(&g);
}

/* Who can turn a link chooses the folder gdb trusts: the entry is judged by each
   link on its way, not only by the place it leads to. */
static void case_a_link_others_can_turn_is_not_followed(void)
{
 static const char *const project = "a link on its way is in the project";
 static const char *const others = "others can change a link on its way";
 WpeGdbGround g;

 ground_of_the_project(&g);
 make_link("home/printers", "home/dl/proj/tools");
 make_link("home/dl/proj/tools", "home/by-the-project");
 make_link("home", "home/dl/proj/up");
 make_link("home/printers", "open/turned");
 left_out("a link of the project", &g, at("home/dl/proj/tools"), project);
 left_out("with a slash after it", &g, at("home/dl/proj/tools/"), project);
 left_out("behind a link of the user's", &g, "~/by-the-project", project);
 left_out("in the middle of the path", &g, at("home/dl/proj/up/printers"), project);
 left_out("by way of ..", &g, at("home/printers/../dl/proj/tools/."), project);
 left_out("a link all can turn", &g, at("open/turned"), others);
 make_dir("home/deep", 0755);
 make_dir("home/deep/er", 0755);
 make_link("home/deep/er", "home/to-deep");
 if (symlink("../printers", at("home/deep/relative")) != 0) {
  perror("home/deep/relative");
  exit(2);
 }
 admitted("a relative link of the user's", &g, "~/deep/relative", at("home/printers"));
 admitted(".. after a link is the folder it leads to's", &g, "~/to-deep/../relative", at("home/printers"));
 wpe_gdbtrust_ground_free(&g);
}

/* A folder like /tmp: others cannot move what is in it, but they can add to it. */
static void case_a_sticky_folder_is_not_but_one_below_it_is(void)
{
 WpeGdbGround g;

 /* asked of a folder: the BSDs refuse a user the sticky bit on a file only */
 if (!test_premise(test_premise_folder_takes_bits(base, S_ISVTX),"a sticky folder is not trusted",
                   "this user cannot set the sticky bit in the test folder"))
  return;
 make_dir("sticky", 01777);
 make_dir("sticky/mine", 0755);
 ground_of_the_project(&g);
 left_out("T7 with the sticky bit", &g, at("sticky"), "others can write it");
 admitted("below a sticky one only its owner moves it", &g, at("sticky/mine"), at("sticky/mine"));
 wpe_gdbtrust_ground_free(&g);
}

static void case_what_gdb_would_read_otherwise_is_not(void)
{
 WpeGdbGround g;

 ground_of_the_project(&g);
 left_out("T2 a wildcard behind a link", &g, at("home/to-weird"), "gdb cannot be given its name");
 left_out("a name that ends in a blank", &g, at("home/blank "), "gdb cannot be given its name");
 left_out("a pattern", &g, at("home/print*"), "it is a pattern, not a folder");
 left_out("a relative path", &g, "scripts", "it is not a whole path");
 left_out("another user's home", &g, "~root/x", "it is not a whole path");
 nothing("gdb's own", &g, "$debugdir");
 nothing("gdb's own scripts", &g, "$datadir/auto-load");
 nothing("one that is not there", &g, "~/gone");
 nothing("an empty one", &g, "");
 wpe_gdbtrust_ground_free(&g);
}

static void case_too_much_ground_trusts_nothing(void)
{
 WpeGdbGround g;
 char rel[64];
 int i;

 ground_of_the_project(&g);
 make_dir("many", 0700);
 for (i = 0; i < WPE_GDBTRUST_GROUND_MAX; i++) {
  snprintf(rel, sizeof rel, "many/%d", i);
  make_dir(rel, 0700);
  wpe_gdbtrust_ground_add(&g, at(rel));
 }
 left_out("a ground that is not whole", &g, "~/printers",
          "the project's folders could not all be compared with it");
 wpe_gdbtrust_ground_free(&g);
}

/* When it cannot be told where the project lies, no entry is given. */
static void case_ground_that_cannot_be_told_trusts_nothing(void)
{
 static const char *const doubt = "the project's folders could not all be compared with it";
 WpeStartPlan *p = wpe_startplan_new(WPE_START_DEBUGGER, "gdb");
 WpeGdbGround g;

 ground_of_the_project(&g);
 wpe_gdbtrust_ground_add(&g, NULL);
 wpe_gdbtrust_ground_add_file(&g, NULL, at("home/dl/proj/build"));
 wpe_gdbtrust_ground_add_file(&g, "not-built-yet", at("home/dl/proj/build"));
 admitted("no folder is no doubt", &g, "~/printers", at("home/printers"));
 wpe_gdbtrust_ground_add(&g, at("home/dl/gone"));
 left_out("a folder that is gone", &g, "~/printers", doubt);
 wpe_gdbtrust_ground_free(&g);

 ground_of_the_project(&g);
 wpe_gdbtrust_ground_add_file(&g, "gone/program", at("home/dl/proj/build"));
 left_out("a program whose folder is gone", &g, "~/printers", doubt);
 wpe_gdbtrust_ground_free(&g);

 wpe_gdbtrust_ground_start(&g, NULL);
 left_out("no HOME", &g, at("home/printers"), doubt);
 wpe_gdbtrust_admit(p, &g, at("home/printers"));
 expect_int("no HOME gives nothing", p->ntrust, 0);
 expect_int("and is said once", p->nleft, 1);
 expect_int("without HOME gdb is not asked", wpe_gdbtrust_list(NULL) == NULL, 1);
 wpe_gdbtrust_ground_free(&g);
 wpe_startplan_free(p);
}

/* The program is a link: what lies beside the file it leads to is the project's too. */
static void case_the_programs_links_are_followed(void)
{
 WpeGdbGround g;

 ground_of_the_project(&g);
 wpe_gdbtrust_ground_add_file(&g, "linked", at("home/dl/proj/build"));
 left_out("beside the real program", &g, at("home/other/scripts"), "it is in the project");
 admitted("the user's own, still", &g, "~/printers", at("home/printers"));
 wpe_gdbtrust_ground_free(&g);
}

static void case_the_plan_receives_the_judgement(void)
{
 WpeStartPlan *p = wpe_startplan_new(WPE_START_DEBUGGER, "gdb");
 WpeGdbGround g;

 ground_of_the_project(&g);
 wpe_gdbtrust_admit(p, &g, "$debugdir:$datadir/auto-load:~/printers:/:~/gone");
 expect_int("one given", p->ntrust, 1);
 expect_int("one left out", p->nleft, 1);
 if (p->ntrust == 1)
  expect_str("the given one, resolved", p->trust[0], at("home/printers"));
 if (p->nleft == 1)
  expect_str("the left one, as written", p->left[0].entry, "/");
 wpe_gdbtrust_admit(p, &g, NULL);
 expect_int("no answer is said too", p->nleft, 2);
 expect_int("told the first time", wpe_gdbtrust_first_time("/"), 1);
 expect_int("another one too", wpe_gdbtrust_first_time(""), 1);
 expect_int("not again", wpe_gdbtrust_first_time("/"), 0);
 wpe_startplan_free(p);
 wpe_gdbtrust_ground_free(&g);
}

static void case_the_answer_is_read_as_gdb_writes_it(void)
{
 char list[ANSWER_MAX];

 expect_int("an answer", wpe_gdbtrust_answer("hello\n^done,value=\"$debugdir:~/pr\"\n", list, sizeof list), 0);
 expect_str("its list", list, "$debugdir:~/pr");
 expect_int("the last one counts", wpe_gdbtrust_answer("^done,value=\"/\"\n^done,value=\"/a\"\n", list,
                                                       sizeof list), 0);
 expect_str("not the init file's", list, "/a");
 expect_int("escapes", wpe_gdbtrust_answer("^done,value=\"/a\\\"b\\\\c\\303\\251\"\n", list, sizeof list), 0);
 expect_str("read back", list, "/a\"b\\c\303\251");
 expect_int("none", wpe_gdbtrust_answer("^error,msg=\"no\"\n", list, sizeof list), -1);
 expect_int("a cut one", wpe_gdbtrust_answer("^done,value=\"/a", list, sizeof list), -1);
 expect_int("one too long", wpe_gdbtrust_answer("^done,value=\"/abcdef\"", list, 4), -1);
}

static void setup(void)
{
 char made[TEST_DIR_PATH_SIZE];

 if (test_dir_make(made, sizeof made, "xwpe-gdbtrust-") != 0 || !realpath(made, base)) {
  perror("scratch folder");
  exit(2);
 }
 make_dir("home", 0700);
 make_dir("home/dl", 0755);
 make_dir("home/dl/proj", 0755);
 make_dir("home/dl/proj/.git", 0755);
 make_dir("home/dl/proj/build", 0755);
 make_dir("home/dl/proj/scripts", 0755);
 make_file("home/dl/proj/scripts/p.py", 0644);
 make_dir("home/printers", 0755);
 make_file("home/printers/p.py", 0644);
 make_file("home/printers/loose.py", 0666);
 make_dir("home/shared", 0775);
 make_dir("home/we*ird", 0755);
 make_dir("home/blank ", 0755);
 make_link("home/we*ird", "home/to-weird");
 make_link("home/printers", "home/to-printers");
 make_link("home/dl/proj/scripts", "home/to-scripts");
 make_dir("home/other", 0755);
 make_dir("home/other/scripts", 0755);
 make_file("home/other/program", 0755);
 make_link("home/other/program", "home/dl/proj/build/linked");
 make_dir("open", 0777);
 make_dir("open/mine", 0755);
 make_file("open/mine.py", 0644);
}

int main(void)
{
 test_watchdog_arm("test_gdbtrust", MAIN_GUARD_S);
 setup();
 case_the_project_is_never_trusted();
 case_what_is_the_users_is_trusted();
 case_what_others_can_write_is_not();
 case_a_link_others_can_turn_is_not_followed();
 case_a_sticky_folder_is_not_but_one_below_it_is();
 case_what_gdb_would_read_otherwise_is_not();
 case_too_much_ground_trusts_nothing();
 case_ground_that_cannot_be_told_trusts_nothing();
 case_the_programs_links_are_followed();
 case_the_plan_receives_the_judgement();
 case_the_answer_is_read_as_gdb_writes_it();
 nftw(base, remove_one, 16, FTW_DEPTH | FTW_PHYS);
 failures += test_dir_failures;
 if (failures) {
  printf("%d failure(s)\n", failures);
  return 1;
 }
 printf("test_gdbtrust: all cases passed\n");
 return 0;
}
