/* test_testseam.c -- unit test for the owner of the test seams
 * (we_testseam.c).  Links the owner alone; no editor, no display, always
 * runs.
 *
 * What the user would see go wrong if a rule broke: a stray test variable
 * left in a shell changes the editor (a Ctrl-U that says "out of memory", an
 * editor that kills itself at its first screen).  What a test author would
 * see go wrong: a row with a typo in its fault runs against an editor with
 * no fault and passes by doing nothing.
 *
 * The cases:
 *   names       every name of the table is read with a count; the name is
 *               compared whole (a prefix, a longer name, another case are
 *               unknown); the buffer's names stay what the traces print
 *   reasons     each way a value is refused is reached by one value
 *   bounds      1 and 1000000 are accepted; 0, 1000001, an overflow, a
 *               sign, a space and a hexadecimal prefix are not
 *   entry       "@k" only for a fault that takes one, in range
 *   crash       only the value 1
 *   guard       before a begin, without the guard, and with a guard that is
 *               not exactly 1, every query answers 0 and nothing is said on
 *               stderr; the trace notes name what was ignored
 *   refusal     with the guard, a malformed value makes begin answer the
 *               exit status and leaves nothing armed
 *   line        the stderr line carries the variable, the value and the
 *               reason
 *   build       a name this build lacks is refused, one it has is read
 *   git         git-refused and git-unanswered: the question number is the
 *               count, "@k" the start, nothing is armed with the guard off
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#include "linebuf.h"
#include "testdir.h"

#include "../we_testseam.h"

static int failures;

static void check(int ok, const char *what)
{
 if (!ok)
 {
  printf("FAIL: %s\n", what);
  failures++;
 }
}

/** Parse @text and say whether the answer, the id, the count and the entry
    are the ones wanted. */
static int parses_to(const char *text, WpeTestFault id, int count, int entry)
{
 WpeTestFaultSpec spec;

 memset(&spec, 0, sizeof spec);
 if (wpe_test_fault_parse(text, &spec) != WPE_TEST_PARSE_OK)
  return 0;
 return spec.id == id && spec.count == count && spec.entry == entry;
}

/** Whether @text is refused for @reason. */
static int refused_for(const char *text, WpeTestFaultParse reason)
{
 WpeTestFaultSpec spec;

 memset(&spec, 0, sizeof spec);
 return wpe_test_fault_parse(text, &spec) == reason;
}

/** Whether every query answers "nothing asked". */
static int every_query_is_silent(void)
{
 int id;

 for (id = 0; id < WPE_TEST_FAULT_COUNT; id++)
  if (wpe_test_fault_count((WpeTestFault)id) != 0 ||
      wpe_test_fault_entry((WpeTestFault)id) != 0)
   return 0;
 return !wpe_test_crash_wanted();
}

/** The name column of the table is what a trace prints, one case at a time. */
static void case_the_names_are_read_whole(void)
{
 char value[64];
 int id;

 for (id = 0; id < WPE_TEST_FAULT_COUNT; id++)
 {
  if (strcmp(wpe_test_fault_name((WpeTestFault)id), "palette-image") == 0 && !WPE_SEAM_CAIRO)
   continue;
  if (strcmp(wpe_test_fault_name((WpeTestFault)id), "keyq") == 0 && !WPE_SEAM_WAYLAND)
   continue;
  snprintf(value, sizeof value, "%s:3", wpe_test_fault_name((WpeTestFault)id));
  check(parses_to(value, (WpeTestFault)id, 3, 1), "names: a name of the table is read with its count");
 }
 check(strcmp(wpe_test_fault_name(WPE_TEST_FAULT_BLOCK_MOVE), "block-move") == 0, "names: block-move");
 check(strcmp(wpe_test_fault_name(WPE_TEST_FAULT_CHANGE_ALL), "change-all") == 0, "names: change-all");
 check(strcmp(wpe_test_fault_name(WPE_TEST_FAULT_GRID), "grid") == 0, "names: grid");
 check(strcmp(wpe_test_fault_name((WpeTestFault)-1), "none") == 0, "names: an id below the table is none");
 check(strcmp(wpe_test_fault_name(WPE_TEST_FAULT_COUNT), "none") == 0, "names: an id above the table is none");
 check(refused_for("blockmove:1", WPE_TEST_PARSE_UNKNOWN_NAME), "names: blockmove is not block-move");
 check(refused_for("gird:1", WPE_TEST_PARSE_UNKNOWN_NAME), "names: a typo is unknown");
 check(refused_for("grid2:1", WPE_TEST_PARSE_UNKNOWN_NAME), "names: a longer name is unknown");
 check(refused_for("gri:1", WPE_TEST_PARSE_UNKNOWN_NAME), "names: a prefix is unknown");
 check(refused_for("Grid:1", WPE_TEST_PARSE_UNKNOWN_NAME), "names: another case is unknown");
 check(refused_for(":1", WPE_TEST_PARSE_UNKNOWN_NAME), "names: an empty name is unknown");
 check(refused_for("undo :1", WPE_TEST_PARSE_UNKNOWN_NAME), "names: a space after the name is unknown");
}

/** One value for each reason a value is refused for. */
static void case_each_reason_is_reached(void)
{
 check(refused_for("", WPE_TEST_PARSE_EMPTY), "reasons: the empty value");
 check(refused_for("grid", WPE_TEST_PARSE_NO_COLON), "reasons: no colon");
 check(refused_for("gird:1", WPE_TEST_PARSE_UNKNOWN_NAME), "reasons: unknown name");
 check(refused_for("grid:x", WPE_TEST_PARSE_BAD_COUNT), "reasons: a count that is not a number");
 check(refused_for("grid:", WPE_TEST_PARSE_BAD_COUNT), "reasons: no count");
 check(refused_for("grid:1x", WPE_TEST_PARSE_BAD_COUNT), "reasons: text after the count");
 check(refused_for("grid:1@2", WPE_TEST_PARSE_ENTRY_NOT_TAKEN), "reasons: an entry on a fault that takes none");
 check(refused_for("grid:1@", WPE_TEST_PARSE_ENTRY_NOT_TAKEN), "reasons: an empty entry on a fault that takes none");
 check(refused_for("undo:1@0", WPE_TEST_PARSE_BAD_ENTRY), "reasons: entry 0");
 check(refused_for("undo:1@x", WPE_TEST_PARSE_BAD_ENTRY), "reasons: an entry that is not a number");
 check(refused_for("undo:1@", WPE_TEST_PARSE_BAD_ENTRY), "reasons: an empty entry");
 check(refused_for("undo:1@2x", WPE_TEST_PARSE_BAD_ENTRY), "reasons: text after the entry");
 check(refused_for("undo:1@2@3", WPE_TEST_PARSE_BAD_ENTRY), "reasons: a second entry");
}

/** The count and the entry run from 1 to 1000000, digits only. */
static void case_the_bounds_are_strict(void)
{
 check(parses_to("grid:1", WPE_TEST_FAULT_GRID, 1, 1), "bounds: 1");
 check(parses_to("grid:1000000", WPE_TEST_FAULT_GRID, 1000000, 1), "bounds: 1000000");
 check(parses_to("grid:007", WPE_TEST_FAULT_GRID, 7, 1), "bounds: leading zeros are digits");
 check(refused_for("grid:0", WPE_TEST_PARSE_BAD_COUNT), "bounds: 0");
 check(refused_for("grid:1000001", WPE_TEST_PARSE_BAD_COUNT), "bounds: 1000001");
 check(refused_for("grid:99999999999999999999", WPE_TEST_PARSE_BAD_COUNT), "bounds: an overflow");
 check(refused_for("grid:-1", WPE_TEST_PARSE_BAD_COUNT), "bounds: a minus sign");
 check(refused_for("grid:+1", WPE_TEST_PARSE_BAD_COUNT), "bounds: a plus sign");
 check(refused_for("grid: 1", WPE_TEST_PARSE_BAD_COUNT), "bounds: a space before the count");
 check(refused_for("grid:1 ", WPE_TEST_PARSE_BAD_COUNT), "bounds: a space after the count");
 check(refused_for("grid:0x1", WPE_TEST_PARSE_BAD_COUNT), "bounds: a hexadecimal count");
 check(refused_for("grid:1abc", WPE_TEST_PARSE_BAD_COUNT), "bounds: letters after the count");
 check(refused_for("grid:4294967297", WPE_TEST_PARSE_BAD_COUNT), "bounds: a count past int");
 check(refused_for("undo:1@4294967297", WPE_TEST_PARSE_BAD_ENTRY), "bounds: an entry past int");
 check(parses_to("undo:1@1000000", WPE_TEST_FAULT_UNDO_ACTION, 1, 1000000), "bounds: the largest entry");
 check(refused_for("undo:1@1000001", WPE_TEST_PARSE_BAD_ENTRY), "bounds: an entry past the largest");
}

/** "@k" belongs to the fault that says it takes one. */
static void case_the_entry_follows_the_table(void)
{
 check(parses_to("replace:1@2", WPE_TEST_FAULT_REPLACE, 1, 2), "entry: replace takes @k");
 check(parses_to("read:1@2", WPE_TEST_FAULT_READ, 1, 2), "entry: read takes @k");
 check(parses_to("undo:4", WPE_TEST_FAULT_UNDO_ACTION, 4, 1), "entry: the default is the first");
 check(refused_for("grid:2@1", WPE_TEST_PARSE_ENTRY_NOT_TAKEN), "entry: grid takes none");
}

/** XWPE_TEST_CRASH names one crash and nothing else. */
static void case_the_crash_value_is_one(void)
{
 check(wpe_test_crash_parse("1") == WPE_TEST_PARSE_OK, "crash: 1");
 check(wpe_test_crash_parse("heap") == WPE_TEST_PARSE_OK, "crash: heap");
 check(wpe_test_crash_parse("stack") == WPE_TEST_PARSE_OK, "crash: stack");
 check(wpe_test_crash_parse("nested") == WPE_TEST_PARSE_OK, "crash: nested");
 check(wpe_test_crash_parse("hang") == WPE_TEST_PARSE_OK, "crash: hang");
 check(wpe_test_crash_parse("thread") == WPE_TEST_PARSE_OK, "crash: thread");
 check(wpe_test_crash_parse("thread-stack") == WPE_TEST_PARSE_OK, "crash: thread-stack");
 check(wpe_test_crash_parse("heaps") == WPE_TEST_PARSE_BAD_CRASH, "crash: heaps");
 check(wpe_test_crash_parse("2") == WPE_TEST_PARSE_BAD_CRASH, "crash: 2");
 check(wpe_test_crash_parse("") == WPE_TEST_PARSE_BAD_CRASH, "crash: the empty value");
 check(wpe_test_crash_parse("yes") == WPE_TEST_PARSE_BAD_CRASH, "crash: yes");
 check(wpe_test_crash_parse("11") == WPE_TEST_PARSE_BAD_CRASH, "crash: 11");
}

/** Whether the notes of the last begin are exactly @want (NULL ends it). */
static int notes_are(const char *a, const char *b, const char *c)
{
 const char *want[3];
 int n;

 want[0] = a;
 want[1] = b;
 want[2] = c;
 for (n = 0; n < 3; n++)
 {
  if (want[n] == NULL)
   return wpe_test_seams_note(n) == NULL;
  if (wpe_test_seams_note(n) == NULL || strcmp(wpe_test_seams_note(n), want[n]) != 0)
   return 0;
 }
 return wpe_test_seams_note(3) == NULL;
}

/** Without a guard nothing is read, said or armed. */
static void case_without_the_guard_nothing_happens(void)
{
 check(every_query_is_silent(), "guard: before any begin every query answers 0");
 check(!wpe_test_seams_on(), "guard: before any begin the run is not a test run");
 check(wpe_test_seams_begin_from("wpe", NULL, "undo:1", "1") == 0, "guard: unset, a good value does not stop");
 check(every_query_is_silent(), "guard: unset, a stray fault and crash arm nothing");
 check(notes_are("test seams off: XWPE_TEST_FAULT ignored",
                 "test seams off: XWPE_TEST_CRASH ignored", NULL),
       "guard: unset, the notes name what was ignored");
 check(wpe_test_seams_begin_from("wpe", NULL, "grid:x", "2") == 0, "guard: unset, a malformed value does not stop");
 check(every_query_is_silent(), "guard: unset, a malformed value arms nothing");
 check(wpe_test_seams_begin_from("wpe", "yes", "undo:1", NULL) == 0, "guard: yes is not the guard");
 check(every_query_is_silent() && !wpe_test_seams_on(), "guard: yes arms nothing");
 check(notes_are("test seams off: XWPE_TEST_SEAMS is not 1",
                 "test seams off: XWPE_TEST_FAULT ignored", NULL),
       "guard: yes is noted as not 1");
 check(wpe_test_seams_begin_from("wpe", "", "undo:1", NULL) == 0 && !wpe_test_seams_on(), "guard: empty is not the guard");
 check(wpe_test_seams_begin_from("wpe", "0", "undo:1", NULL) == 0 && !wpe_test_seams_on(), "guard: 0 is not the guard");
 check(wpe_test_seams_begin_from("wpe", "11", "undo:1", NULL) == 0 && !wpe_test_seams_on(), "guard: 11 is not the guard");
 check(wpe_test_seams_begin_from("wpe", NULL, NULL, NULL) == 0 && notes_are(NULL, NULL, NULL), "guard: nothing set, nothing noted");
}

/** With the guard a good value is armed and answered. */
static void case_with_the_guard_a_value_is_armed(void)
{
 check(wpe_test_seams_begin_from("wpe", "1", "undo:3@2", NULL) == 0, "armed: a good fault is accepted");
 check(wpe_test_seams_on(), "armed: the run is a test run");
 check(wpe_test_fault_count(WPE_TEST_FAULT_UNDO_ACTION) == 3, "armed: the count");
 check(wpe_test_fault_entry(WPE_TEST_FAULT_UNDO_ACTION) == 2, "armed: the entry");
 check(wpe_test_fault_count(WPE_TEST_FAULT_REDO) == 0, "armed: another fault is not armed");
 check(wpe_test_fault_entry(WPE_TEST_FAULT_REDO) == 0, "armed: another fault has no entry");
 check(!wpe_test_crash_wanted(), "armed: no crash was asked for");
 check(notes_are("test seams on: fault undo:3", NULL, NULL), "armed: the note says the fault");
 check(wpe_test_seams_begin_from("wpe", "1", NULL, "1") == 0, "armed: a crash is accepted");
 check(wpe_test_crash_wanted(), "armed: the crash is wanted");
 check(wpe_test_fault_count(WPE_TEST_FAULT_UNDO_ACTION) == 0, "armed: a new begin forgets the old fault");
 check(notes_are("test seams on: no fault", "test seams on: crash wanted", NULL), "armed: the notes say no fault and a crash");
 check(wpe_test_seams_begin_from("wpe", "1", "grid:2", "1") == 0 && wpe_test_crash_wanted() &&
       wpe_test_fault_count(WPE_TEST_FAULT_GRID) == 2, "armed: a fault and a crash together");
}

/** Several faults in one value are each armed, each row at most once, and the steps a test makes fail are rows. */
static void case_a_list_arms_each_fault(void)
{
 char longest[200];

 check(wpe_test_seams_begin_from("wpe", "1", "undo:3@2,openpty:1,seen-no-birth:1", NULL) == 0,
       "list: three faults are accepted");
 check(wpe_test_fault_count(WPE_TEST_FAULT_UNDO_ACTION) == 3 && wpe_test_fault_entry(WPE_TEST_FAULT_UNDO_ACTION) == 2,
       "list: the first keeps its count and entry");
 check(wpe_test_fault_count(WPE_TEST_FAULT_OPENPTY) == 1 && wpe_test_fault_count(WPE_TEST_FAULT_SEEN_NO_BIRTH) == 1,
       "list: the step words are armed with 1");
 check(wpe_test_fault_count(WPE_TEST_FAULT_REDO) == 0 && wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_WRAPPER) == 0,
       "list: the others are not armed");
 check(notes_are("test seams on: fault undo:3", "test seams on: fault openpty:1", "test seams on: fault seen-no-birth:1"),
       "list: one note for each fault, in the table's order");
 check(wpe_test_seams_begin_from("wpe", NULL, "openpty:1", NULL) == 0 &&
       wpe_test_fault_count(WPE_TEST_FAULT_OPENPTY) == 0, "list: with the guard off a step word answers nothing");
 check(wpe_test_seams_begin_from("wpe", "1", "undo:1,undo:2", NULL) == WPE_TEST_SEAMS_EXIT,
       "list: a name given twice stops");
 check(every_query_is_silent(), "list: nothing is armed after a name given twice");
 check(wpe_test_seams_begin_from("wpe", "1", "undo:1,", NULL) == WPE_TEST_SEAMS_EXIT, "list: a comma at the end stops");
 check(wpe_test_seams_begin_from("wpe", "1", ",undo:1", NULL) == WPE_TEST_SEAMS_EXIT, "list: a comma at the start stops");
 check(wpe_test_seams_begin_from("wpe", "1", "undo:1,,redo:1", NULL) == WPE_TEST_SEAMS_EXIT, "list: an empty place stops");
 check(wpe_test_seams_begin_from("wpe", "1", "undo:1,gird:1", NULL) == WPE_TEST_SEAMS_EXIT, "list: a bad name later in the list stops");
 check(every_query_is_silent(), "list: the good fault is dropped with the bad one");
 memset(longest, 'a', sizeof longest - 1);
 longest[sizeof longest - 1] = '\0';
 check(wpe_test_seams_begin_from("wpe", "1", longest, NULL) == WPE_TEST_SEAMS_EXIT, "list: a fault too long to be one stops");
 check(wpe_test_seams_begin_from("wpe", "1", "XWPE_TEST_FAIL", NULL) == WPE_TEST_SEAMS_EXIT,
       "list: the variable's old name is no fault");
}

/** With the guard a malformed value stops the start and arms nothing. */
static void case_with_the_guard_a_bad_value_stops_the_start(void)
{
 check(wpe_test_seams_begin_from("wpe", "1", "grid:x", NULL) == WPE_TEST_SEAMS_EXIT, "refusal: a bad fault stops");
 check(every_query_is_silent(), "refusal: nothing is armed after a refusal");
 check(!wpe_test_seams_on(), "refusal: the run is not a test run");
 check(wpe_test_seams_begin_from("wpe", "1", "", NULL) == WPE_TEST_SEAMS_EXIT, "refusal: an empty fault stops");
 check(wpe_test_seams_begin_from("wpe", "1", "grid:1@2", NULL) == WPE_TEST_SEAMS_EXIT, "refusal: an entry on grid stops");
 check(wpe_test_seams_begin_from("wpe", "1", NULL, "2") == WPE_TEST_SEAMS_EXIT, "refusal: a bad crash stops");
 check(wpe_test_seams_begin_from("wpe", "1", NULL, "") == WPE_TEST_SEAMS_EXIT, "refusal: an empty crash stops");
 check(wpe_test_seams_begin_from("wpe", "1", "undo:1", "2") == WPE_TEST_SEAMS_EXIT, "refusal: a good fault with a bad crash stops");
 check(every_query_is_silent(), "refusal: the good fault is dropped with the bad crash");
}

/** Whether @line holds every one of the words. */
static int line_has(const char *line, const char *a, const char *b, const char *c)
{
 return strstr(line, a) != NULL && strstr(line, b) != NULL && strstr(line, c) != NULL;
}

/** The line names the program, the variable, the value and the reason. */
static void case_the_line_says_what_to_correct(void)
{
 char line[640];

 wpe_test_seams_reason_line(line, sizeof line, "wpe", "XWPE_TEST_FAULT", "gird:1",
                            WPE_TEST_PARSE_UNKNOWN_NAME);
 check(line_has(line, "wpe: XWPE_TEST_FAULT 'gird:1'", "no fault is named 'gird'", "known: block-move undo redo"),
       "line: an unknown name lists the known ones");
 wpe_test_seams_reason_line(line, sizeof line, "wpe", "XWPE_TEST_FAULT", "grid:x",
                            WPE_TEST_PARSE_BAD_COUNT);
 check(line_has(line, "'grid:x'", "the count after ':'", "1 to 1000000"), "line: a bad count");
 wpe_test_seams_reason_line(line, sizeof line, "wpe", "XWPE_TEST_FAULT", "grid:1@2",
                            WPE_TEST_PARSE_ENTRY_NOT_TAKEN);
 check(line_has(line, "'grid:1@2'", "takes no", "@<entry>"), "line: an entry that is not taken");
 wpe_test_seams_reason_line(line, sizeof line, "wpe", "XWPE_TEST_CRASH", "2",
                            WPE_TEST_PARSE_BAD_CRASH);
 check(line_has(line, "wpe: XWPE_TEST_CRASH '2'", "the values are 1, heap, stack, nested, hang, thread and thread-stack", "wpe"),
       "line: a bad crash");
 wpe_test_seams_reason_line(line, sizeof line, "wpe", "XWPE_TEST_FAULT", "undo:1@0",
                            WPE_TEST_PARSE_BAD_ENTRY);
 check(line_has(line, "'undo:1@0'", "the entry after '@'", "1 to 1000000"), "line: a bad entry");
}

/** The rows that stand for an editor's git that was refused (and remembered, or not) or gave no answer. */
static void case_the_git_rows_are_read_with_a_start(void)
{
 const char *const names[] = { "git-refused", "git-unanswered", "git-sandbox-refused" };
 const WpeTestFault ids[] = { WPE_TEST_FAULT_GIT_REFUSED, WPE_TEST_FAULT_GIT_UNANSWERED,
                              WPE_TEST_FAULT_GIT_SANDBOX_REFUSED };
 size_t i;

 for (i = 0; i < sizeof ids / sizeof ids[0]; i++)
 {
  char value[64];

  check(strcmp(wpe_test_fault_name(ids[i]), names[i]) == 0, "git: the row is named as the tests name it");
  snprintf(value, sizeof value, "%s:7", names[i]);
  check(parses_to(value, ids[i], 7, 1), "git: the question number is the count and the start is 1");
  snprintf(value, sizeof value, "%s:7@2", names[i]);
  check(parses_to(value, ids[i], 7, 2), "git: the k-th start is the entry");
  snprintf(value, sizeof value, "%s:7@0", names[i]);
  check(refused_for(value, WPE_TEST_PARSE_BAD_ENTRY), "git: start 0 is refused");
  snprintf(value, sizeof value, "%s:0", names[i]);
  check(refused_for(value, WPE_TEST_PARSE_BAD_COUNT), "git: question 0 is refused");
  snprintf(value, sizeof value, "%s:7", names[i]);
  check(wpe_test_seams_begin_from("wpe", NULL, value, NULL) == 0 && wpe_test_fault_count(ids[i]) == 0 &&
        wpe_test_fault_entry(ids[i]) == 0, "git: with the guard off the row answers nothing");
  check(wpe_test_seams_begin_from("wpe", "1", value, NULL) == 0 && wpe_test_fault_count(ids[i]) == 7 &&
        wpe_test_fault_entry(ids[i]) == 1, "git: with the guard on the row answers its question");
  check(wpe_test_fault_count(ids[i] == WPE_TEST_FAULT_GIT_REFUSED ? WPE_TEST_FAULT_GIT_UNANSWERED :
                             WPE_TEST_FAULT_GIT_REFUSED) == 0, "git: the other row answers nothing");
 }
 wpe_test_seams_begin_from("wpe", NULL, NULL, NULL);
}

/** A name this build lacks is refused with its own reason. */
static void case_a_seam_this_build_lacks_is_refused(void)
{
 if (WPE_SEAM_CAIRO)
  check(parses_to("palette-image:2", WPE_TEST_FAULT_PALETTE_IMAGE, 2, 1), "build: palette-image is read with Cairo and Pango");
 else
 {
  check(refused_for("palette-image:2", WPE_TEST_PARSE_NOT_BUILT), "build: palette-image is refused without Cairo and Pango");
  check(wpe_test_seams_begin_from("wpe", "1", "palette-image:2", NULL) == WPE_TEST_SEAMS_EXIT, "build: the start stops on it");
 }
 if (WPE_SEAM_WAYLAND)
  check(parses_to("keyq:2", WPE_TEST_FAULT_KEYQ, 2, 1), "build: keyq is read with the Wayland backend");
 else
 {
  char line[640];

  check(refused_for("keyq:2", WPE_TEST_PARSE_NOT_BUILT), "build: keyq is refused without the Wayland backend");
  wpe_test_seams_reason_line(line, sizeof line, "wpe", "XWPE_TEST_FAULT", "keyq:2", WPE_TEST_PARSE_NOT_BUILT);
  check(strstr(line, "no native Wayland backend") != NULL, "build: the keyq refusal names the Wayland backend");
 }
}

/** One byte written to a hold's fifo releases that hold only: a second hold
    of the same fifo waits for a byte of its own, so a work held at its first
    look and its last cannot find the second gone by chance. */
static void case_one_release_byte_opens_one_hold(void)
{
 char dir[TEST_DIR_PATH_SIZE], path[TEST_DIR_PATH_SIZE + 16];
 struct pollfd p;
 int w, r;

 if (test_dir_make(dir, sizeof dir, "ts") != 0)
 {
  check(0, "the folder of the hold's fifo is made");
  return;
 }
 if (test_path_join(path, sizeof path, dir, "hold.fifo") != 0 || mkfifo(path, 0600) != 0)
 {
  check(0, "the fifo is made");
  test_dir_remove_tree(dir);
  return;
 }
 r = open(path, O_RDONLY | O_NONBLOCK);
 w = open(path, O_WRONLY | O_NONBLOCK);
 check(r >= 0 && w >= 0 && write(w, "x", 1) == 1, "a test writes one release byte");
 check(wpe_test_hold_on_fifo(path, -1, NULL) == 0, "the hold ends on it");
 p.fd = r;
 p.events = POLLIN;
 check(poll(&p, 1, 0) == 0, "and the byte is gone: it opens no second hold");
 if (r >= 0)
  close(r);
 if (w >= 0)
  close(w);
 test_dir_remove_tree(dir);
}

int main(void)
{
 case_one_release_byte_opens_one_hold();
 case_the_names_are_read_whole();
 case_each_reason_is_reached();
 case_the_bounds_are_strict();
 case_the_entry_follows_the_table();
 case_the_crash_value_is_one();
 case_without_the_guard_nothing_happens();
 case_with_the_guard_a_value_is_armed();
 case_a_list_arms_each_fault();
 case_with_the_guard_a_bad_value_stops_the_start();
 case_the_line_says_what_to_correct();
 case_a_seam_this_build_lacks_is_refused();
 case_the_git_rows_are_read_with_a_start();
 if (failures != 0)
 {
  printf("test_testseam: %d failed\n", failures);
  return 1;
 }
 printf("test_testseam: ok\n");
 return 0;
}
