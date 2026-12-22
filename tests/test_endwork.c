/* test_endwork.c -- unit test for the owner of the work that is pending when
 * the editor ends (we_endwork.c).  The box that shows the one question, the
 * voice that says a start-up failure and the trace a row reads are hooks the
 * editor sets; here they are stand-ins that record what the owner asked and
 * answer what the row says, so the screen, the windows and the assistant are
 * never linked.  Always runs.
 *
 * What the user would see go wrong if a rule broke: a question that names the
 * work in another order than its owners registered it, or leaves a kind out
 * because its count was not read; Enter that stops a running build instead of
 * cancelling; a kind silently missing because the table was full; a set that
 * grew while the box was open settled without being asked again; a note of the
 * last session that another user can read, that a link planted at its name
 * leads elsewhere, that holds a name as it came from outside, or that is shown
 * for a note of another folder.
 */
/* @scenario SC-editor-end-73 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../edit.h"
#include "../we_endwork.h"
#include "../we_fit.h"
#include "../we_path.h"
#include "../we_places.h"
#include "../we_write.h"
#include "seam_arm.h"
#include "testdir.h"

/** What the seam owner is told this test is called. */
#define FAULT_PROGRAM "test_endwork"

static int fails;

static void chk_int(const char *what, long got, long want)
{
 if (got != want) {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

static void chk_str(const char *what, const char *got, const char *want)
{
 if (strcmp(got, want) != 0) {
  printf("FAIL: %s: got \"%s\" want \"%s\"\n", what, got, want);
  fails++;
 }
}

static void chk_has(const char *what, const char *got, const char *want)
{
 if (!strstr(got, want)) {
  printf("FAIL: %s: \"%s\" lacks \"%s\"\n", what, got, want);
  fails++;
 }
}

static void chk_lacks(const char *what, const char *got, const char *not_want)
{
 if (strstr(got, not_want)) {
  printf("FAIL: %s: \"%s\" has \"%s\"\n", what, got, not_want);
  fails++;
 }
}

/* ---- the editor's side, as stubs (what we_write.c reaches) ---- */

void (*WpeMouseChangeShape)(WpeMouseShape s) = NULL;
void (*WpeMouseRestoreShape)(void) = NULL;
int e_emergency_save_running(void) { return(0); }
void e_status_say_until_key(FENSTER *f, const char *t) { (void)f; (void)t; }
void e_switch_window(int num, FENSTER *f) { (void)num; (void)f; }
int e_message(int sw, char *s, FENSTER *f) { (void)sw; (void)s; (void)f; return('Y'); }
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; snprintf(buf, size, "nul"); }
char *e_mkfilename(char *dr, char *fn) { char *s = malloc(strlen(dr) + strlen(fn) + 2); sprintf(s, "%s/%s", dr, fn); return(s); }
char *e_bakfilename(char *s) { return(strdup(s)); }
int e_eol_write(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final)
{
 (void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final;
 return(0);
}

/* ---- the stand-in kinds ---- */

#define STUB_SLOTS 4

/* What each stand-in kind answers, and what the owner gave it. */
static int stub_count[STUB_SLOTS];
static int stub_settle_rc[STUB_SLOTS];
static char stub_says[STUB_SLOTS][WPE_ENDWORK_LINE_MAX];
static int stub_count_calls[STUB_SLOTS];
static int stub_say_calls[STUB_SLOTS];
static int stub_say_count[STUB_SLOTS];
static int stub_settle_calls[STUB_SLOTS];
static int stub_settle_answer[STUB_SLOTS];
static int stub_keep_calls[STUB_SLOTS];

/* The records of a stand-in kind's note: how many, and each one's words and
   file. */
static int stub_recs[STUB_SLOTS];
static char stub_rec_words[STUB_SLOTS][WPE_ENDWORK_RECS_MAX][WPE_ENDWORK_NOTE_WORDS * 2];
static char stub_rec_path[STUB_SLOTS][WPE_ENDWORK_RECS_MAX][WPE_PATH_SIZE];

#define STUB_KIND(N)                                                          \
static int stub_note_##N(int i, WpeEndworkNoteRec *rec)                       \
{ if (i >= stub_recs[N]) return 0;                                            \
  snprintf(rec->words, sizeof rec->words, "%s", stub_rec_words[N][i]);        \
  snprintf(rec->path, sizeof rec->path, "%s", stub_rec_path[N][i]);           \
  return 1; }                                                                 \
static int stub_count_##N(void)                                               \
{ stub_count_calls[N]++; return stub_count[N]; }                              \
static void stub_say_##N(char *out, size_t n, int count)                      \
{ stub_say_calls[N]++; stub_say_count[N] = count;                             \
  snprintf(out, n, "%s", stub_says[N]); }                                     \
static int stub_settle_##N(int answer)                                        \
{ stub_settle_calls[N]++; stub_settle_answer[N] = answer;                     \
  return stub_settle_rc[N]; }                                                 \
static void stub_keep_##N(void) { stub_keep_calls[N]++; }

STUB_KIND(0)
STUB_KIND(1)
STUB_KIND(2)
STUB_KIND(3)

static const struct {
 int (*count)(void);
 void (*say)(char *out, size_t n, int count);
 int (*settle)(int answer);
 void (*keep)(void);
 int (*note)(int i, WpeEndworkNoteRec *rec);
} stub_fns[STUB_SLOTS] = {
 { stub_count_0, stub_say_0, stub_settle_0, stub_keep_0, stub_note_0 },
 { stub_count_1, stub_say_1, stub_settle_1, stub_keep_1, stub_note_1 },
 { stub_count_2, stub_say_2, stub_settle_2, stub_keep_2, stub_note_2 },
 { stub_count_3, stub_say_3, stub_settle_3, stub_keep_3, stub_note_3 }
};

/* Which optional parts a stand-in kind has. */
#define STUB_SETTLE   1
#define STUB_KEEP     2
#define STUB_ENDED_BY 4
#define STUB_NOTE     8

/* ---- the stand-in box, voice and trace ---- */

#define BOX_ROWS WPE_ENDWORK_KINDS_MAX
#define BOX_ANSWERS 4

/* What the box saw on its last call. */
static int box_calls, box_count, box_save_shown, box_choice_seen;
static WpeEndworkForm box_form;
static WpeEndworkAnswer box_default;
static char box_ids[BOX_ROWS][WPE_ENDWORK_LINE_MAX];
static char box_lines[BOX_ROWS][WPE_FIT_SIZE(WPE_ENDWORK_LINE_MAX)];

/* What the box answers, one entry per call (the last one repeats), and the
   check box's state it writes back. */
static WpeEndworkAnswer box_answers[BOX_ANSWERS];
static int box_choices[BOX_ANSWERS];

/* A set that changes while the box is open: on the first call the stand-in
   gives this slot this count, as a reply that arrives or a build that ends
   does under the box.  A negative slot changes nothing. */
static int box_change_slot, box_change_to;

/* The same for a sentence: on the first call this slot's sentence becomes
   this one (the same count, another file), when the slot is not negative. */
static int box_say_slot;
static char box_say_to[WPE_ENDWORK_LINE_MAX];

static void box_reset(void)
{
 int i;

 box_calls = box_count = box_save_shown = box_choice_seen = 0;
 box_form = WPE_ENDWORK_LIST;
 box_default = WPE_ENDWORK_ANSWER_STAY;
 for (i = 0; i < BOX_ROWS; i++) {
  box_ids[i][0] = '\0';
  box_lines[i][0] = '\0';
 }
 for (i = 0; i < BOX_ANSWERS; i++) {
  box_answers[i] = WPE_ENDWORK_ANSWER_DROP;
  box_choices[i] = 0;
 }
 box_change_slot = -1;
 box_change_to = 0;
 box_say_slot = -1;
 box_say_to[0] = '\0';
}

static WpeEndworkAnswer stub_box(WpeEndworkQuestion *q)
{
 int call = box_calls, at = call < BOX_ANSWERS ? call : BOX_ANSWERS - 1, i;

 box_calls++;
 box_form = q->form;
 box_save_shown = q->save_shown;
 box_default = q->default_answer;
 box_choice_seen = q->choice;
 box_count = q->count < BOX_ROWS ? q->count : BOX_ROWS;
 for (i = 0; i < box_count; i++) {
  snprintf(box_ids[i], sizeof box_ids[i], "%s", q->ids[i]);
  snprintf(box_lines[i], sizeof box_lines[i], "%s", q->lines[i]);
 }
 if (call == 0 && box_change_slot >= 0)
  stub_count[box_change_slot] = box_change_to;
 if (call == 0 && box_say_slot >= 0)
  snprintf(stub_says[box_say_slot], sizeof stub_says[0], "%s", box_say_to);
 q->choice = box_choices[at];
 return box_answers[at];
}

/* What the voice said. */
#define VOICE_LINES 8
static char voice_lines[VOICE_LINES][WPE_ENDWORK_LINE_MAX];
static int voice_calls;

static void voice_reset(void)
{
 int i;

 voice_calls = 0;
 for (i = 0; i < VOICE_LINES; i++)
  voice_lines[i][0] = '\0';
}

static void stub_voice(const char *line)
{
 if (voice_calls < VOICE_LINES)
  snprintf(voice_lines[voice_calls], sizeof voice_lines[0], "%s", line);
 voice_calls++;
}

/* What the trace was given, as one text. */
static char trace_lines[4096];

static void trace_reset(void)
{
 trace_lines[0] = '\0';
}

static void stub_trace(const char *line)
{
 size_t used = strlen(trace_lines);

 if (used + strlen(line) + 2 >= sizeof trace_lines)
  return;
 if (used)
  trace_lines[used++] = '\n';
 snprintf(trace_lines + used, sizeof trace_lines - used, "%s", line);
}

/** stub_reset - Every stand-in answers nothing and has recorded nothing. */
static void stub_reset(void)
{
 int i;

 for (i = 0; i < STUB_SLOTS; i++) {
  stub_count[i] = 0;
  stub_settle_rc[i] = 0;
  snprintf(stub_says[i], sizeof stub_says[i], "the work of kind %d", i);
  stub_count_calls[i] = 0;
  stub_say_calls[i] = 0;
  stub_say_count[i] = -1;
  stub_settle_calls[i] = 0;
  stub_settle_answer[i] = -1;
  stub_keep_calls[i] = 0;
  stub_recs[i] = 0;
 }
 box_reset();
 voice_reset();
 trace_reset();
}

/**
 * stub_rec - Give a stand-in kind one more record of its note.
 * @slot: the stand-in; @words: what happened; @path: the file it is about, or "".
 */
static void stub_rec(int slot, const char *words, const char *path)
{
 int i = stub_recs[slot]++;

 snprintf(stub_rec_words[slot][i], sizeof stub_rec_words[slot][i], "%s", words);
 snprintf(stub_rec_path[slot][i], sizeof stub_rec_path[slot][i], "%s", path);
}

/**
 * stub_register - Register one stand-in kind.
 * @slot: which stand-in's functions it uses; @id: its name; @fate: its fate;
 * @has: which optional parts it has (STUB_*).
 * Return: what wpe_endwork_register answered.
 */
static int stub_register(int slot, const char *id, WpeEndworkFate fate, int has)
{
 WpeEndworkKind kind;

 memset(&kind, 0, sizeof kind);
 kind.id = id;
 kind.fate = fate;
 kind.count = stub_fns[slot].count;
 kind.say = stub_fns[slot].say;
 if (has & STUB_SETTLE)
  kind.settle = stub_fns[slot].settle;
 if (has & STUB_KEEP)
  kind.keep = stub_fns[slot].keep;
 if (has & STUB_ENDED_BY)
  kind.ended_by = "e_stub_end_at_exit";
 if (has & STUB_NOTE)
  kind.note = stub_fns[slot].note;
 return wpe_endwork_register(&kind);
}

/* ---- the row's folder, and the variables the places are read from ---- */

static char dir[TEST_DIR_PATH_SIZE];
static char *state_kept, *home_kept;

static void path_of(char *out, size_t n, const char *name)
{
 test_path_join(out, n, dir, name);
}

/**
 * row_start - A fresh folder, the state folder below it, and an owner as a
 * start of the editor finds it.
 * @folder_name: the name, below the row's folder, of the folder the note is of.
 */
static void row_start(const char *folder_name)
{
 const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
 char state_at[TEST_DIR_PATH_SIZE], folder[TEST_DIR_PATH_SIZE];

 free(state_kept);
 free(home_kept);
 state_kept = state != NULL ? strdup(state) : NULL;
 home_kept = home != NULL ? strdup(home) : NULL;
 if (test_dir_make(dir, sizeof dir, "ew") != 0 && dir[0] == '\0')
  exit(2);
 path_of(state_at, sizeof state_at, "state");
 path_of(folder, sizeof folder, folder_name);
 if (mkdir(folder, 0700) != 0) {
  printf("FAIL: the row's folder: %s\n", strerror(errno));
  fails++;
 }
 setenv("XDG_STATE_HOME", state_at, 1);
 wpe_endwork_test_forget();
 wpe_endwork_folder_set(folder);
 wpe_endwork_trace_set(stub_trace);
 stub_reset();
}

/** row_end - Put the environment back and remove what the row made. */
static void row_end(void)
{
 if (state_kept != NULL)
  setenv("XDG_STATE_HOME", state_kept, 1);
 else
  unsetenv("XDG_STATE_HOME");
 if (home_kept != NULL)
  setenv("HOME", home_kept, 1);
 free(state_kept);
 free(home_kept);
 state_kept = home_kept = NULL;
 wpe_endwork_test_forget();
 test_dir_remove_tree(dir);
 dir[0] = '\0';
}

/**
 * notes_dir - Make the folder the notes live in, as the write owner makes it.
 * @out/@n: receive its path.
 * Return: 0, or -1 when it cannot be made (no place, or something in the way).
 */
static int notes_dir(char *out, size_t n)
{
 WpeOwnDir d;
 WpeWriteOutcome o;

 if (wpe_own_dir(WPE_OWN_STATE, "end-notes", WPE_OWN_MAKE, &d, &o) != 0)
  return(-1);
 return(wpe_path_copy(out, n, d.path));
}

/**
 * note_place_for - The path of the note of @folder written by @pid, or "".
 * @folder: the folder the note is of; @pid: the editor that wrote it.
 */
static void note_place_for(const char *folder, long pid, char *out, size_t n)
{
 char notes[TEST_DIR_PATH_SIZE], leaf[TEST_DIR_PATH_SIZE];

 out[0] = '\0';
 if (wpe_endwork_note_leaf(folder, pid, leaf, sizeof leaf) != 0
     || notes_dir(notes, sizeof notes) != 0)
  return;
 if (wpe_path_join(out, n, notes, leaf) != 0)
  out[0] = '\0';
}

/** note_place_of - The path of this process's note of the row's folder, or "". */
static void note_place_of(char *out, size_t n)
{
 char full[TEST_DIR_PATH_SIZE];

 path_of(full, sizeof full, "folder");
 note_place_for(full, (long)getpid(), out, n);
}

/** note_text - What the note of the row's folder holds, "" when there is none. */
static void note_text(char *out, size_t n)
{
 char path[TEST_DIR_PATH_SIZE];
 FILE *fp;
 size_t got;

 out[0] = '\0';
 note_place_of(path, sizeof path);
 if (path[0] == '\0')
  return;
 fp = fopen(path, "r");
 if (fp == NULL)
  return;
 got = fread(out, 1, n - 1, fp);
 out[got] = '\0';
 (void)fclose(fp);
}

/** note_mode - The mode of the note of the row's folder, or -1 when there is none. */
static long note_mode(void)
{
 char path[TEST_DIR_PATH_SIZE];
 struct stat st;

 note_place_of(path, sizeof path);
 if (path[0] == '\0' || stat(path, &st) != 0)
  return(-1);
 return((long)(st.st_mode & 07777));
}

/** note_exists - Is there anything at the note's name of the row's folder? */
static int note_exists(void)
{
 char path[TEST_DIR_PATH_SIZE];

 note_place_of(path, sizeof path);
 return(path[0] != '\0' && access(path, F_OK) == 0);
}

/**
 * plant_note - Put a file of @mode with @text at the note's name.
 * Return: 0, or -1 with the failure counted (the notes folder could not be
 * made, or the file could not be written).
 */
static int plant_note(const char *text, mode_t mode)
{
 char notes[TEST_DIR_PATH_SIZE], path[TEST_DIR_PATH_SIZE];
 FILE *fp;

 if (notes_dir(notes, sizeof notes) != 0) {
  printf("FAIL: the notes folder could not be made\n");
  fails++;
  return(-1);
 }
 note_place_of(path, sizeof path);
 if (path[0] == '\0') {
  printf("FAIL: the note has no place\n");
  fails++;
  return(-1);
 }
 fp = fopen(path, "w");
 if (fp == NULL) {
  printf("FAIL: the planted note: %s\n", strerror(errno));
  fails++;
  return(-1);
 }
 fputs(text, fp);
 (void)fclose(fp);
 if (chmod(path, mode) != 0) {
  printf("FAIL: the planted note's mode: %s\n", strerror(errno));
  fails++;
  return(-1);
 }
 return(0);
}

/* A note of the row's folder, as the owner writes one, for a row that plants
   it by hand. */
#define NOTE_OF_FOLDER_FMT "xwpe end note 2\ndate 2026-12-22 14:03\n" \
 "why sigterm\nfolder %s\nkind build 1\nrec A build was stopped.\n"

/* The head of a note, to plant a part of one. */
#define NOTE_HEAD "xwpe end note 2\ndate 2026-12-22 14:03\nwhy sigterm\n"

/* ---- W-1 and W-2: the set the question is built from ---- */

/* @scenario SC-editor-end-74 */
static void test_the_kinds_are_asked_in_registration_order(void)
{
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_register(2, "ai-turn", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 2;
 stub_count[1] = 1;
 stub_count[2] = 1;
 snprintf(stub_says[0], sizeof stub_says[0], "2 files have unsaved changes");
 snprintf(stub_says[1], sizeof stub_says[1], "A build is running");
 snprintf(stub_says[2], sizeof stub_says[2], "The assistant is working");
 wpe_endwork_box_set(stub_box);
 chk_int("three kinds are pending", wpe_endwork_pending(), 3);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the box was shown once", box_calls, 1);
 chk_int("it holds one line per kind", box_count, 3);
 chk_str("the first line is the first kind registered", box_ids[0], "unsaved");
 chk_str("the second is the second", box_ids[1], "build");
 chk_str("the third is the third", box_ids[2], "ai-turn");
 chk_str("the first line is its kind's sentence", box_lines[0],
         "2 files have unsaved changes");
 chk_str("the second is its own", box_lines[1], "A build is running");
 chk_int("a sentence got its own kind's count", stub_say_count[0], 2);
 chk_int("and another its own", stub_say_count[1], 1);
 chk_has("the trace names the kinds in order", trace_lines,
         "endwork ask kinds=unsaved,build,ai-turn");
 chk_has("and the answer", trace_lines, "endwork answer=drop");
 chk_has("and that the answer was settled", trace_lines, "endwork settled");
 chk_has("and that the editor may end", trace_lines, "endwork answer=go");
 chk_int("the saved kind settled", stub_settle_calls[0], 1);
 chk_int("with the answer the box gave", stub_settle_answer[0], 0);
 chk_int("an ended kind has no settle", stub_settle_calls[1], 0);
 row_end();
}

/* @scenario SC-editor-end-75 */
static void test_a_kind_with_no_work_has_no_line(void)
{
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_register(2, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_count[0] = 1;
 stub_count[1] = 0;                 /* the build ended while the user looked */
 stub_count[2] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("two kinds are pending", wpe_endwork_pending(), 2);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the box holds a line for each", box_count, 2);
 chk_str("the kind with no work has no line", box_ids[0], "unsaved");
 chk_str("and the order of the others is kept", box_ids[1], "debug");
 chk_int("a kind with no work was not settled", stub_settle_calls[1], 0);
 chk_int("the kind that survives ran its keep", stub_keep_calls[2], 1);
 row_end();
}

/* ---- W-3: the buttons, the default and the form of the box ---- */

/* @scenario SC-editor-end-76 */
static void test_the_buttons_and_the_default_follow_what_is_pending(void)
{
 /* Only work that can be saved: the button that saves, and Enter takes it. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 2;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the save button is shown", box_save_shown, 1);
 chk_int("Enter saves", box_default, WPE_ENDWORK_ANSWER_SAVE);
 row_end();

 /* The same with a choice beside it: a choice never moves the default. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_count[0] = 1;
 stub_count[1] = 3;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the save button is shown", box_save_shown, 1);
 chk_int("Enter still saves", box_default, WPE_ENDWORK_ANSWER_SAVE);
 row_end();

 /* Saved work and work that will be stopped: Enter cancels. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 1;
 stub_count[1] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the save button is shown", box_save_shown, 1);
 chk_int("Enter cancels, because a build would be stopped", box_default,
         WPE_ENDWORK_ANSWER_STAY);
 row_end();

 /* Nothing that can be saved, something that will be stopped: Enter cancels. */
 row_start("folder");
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("no save button is shown", box_save_shown, 0);
 chk_int("Enter cancels", box_default, WPE_ENDWORK_ANSWER_STAY);
 row_end();

 /* Only work that survives: Enter quits. */
 row_start("folder");
 stub_register(0, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("no save button is shown", box_save_shown, 0);
 chk_int("Enter quits", box_default, WPE_ENDWORK_ANSWER_DROP);
 row_end();

 /* Only a choice: Enter quits, and the box is off until the user ticks it. */
 row_start("folder");
 stub_register(0, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_count[0] = 3;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("no save button is shown", box_save_shown, 0);
 chk_int("Enter quits", box_default, WPE_ENDWORK_ANSWER_DROP);
 chk_int("the check box is off until the user ticks it", box_choice_seen, 0);
 row_end();

 /* With nothing pending there is no box at all, as today. */
 row_start("folder");
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 wpe_endwork_box_set(stub_box);
 chk_int("nothing is pending", wpe_endwork_pending(), 0);
 chk_int("the editor ends without a question", wpe_endwork_ask(),
         WPE_ENDWORK_GO);
 chk_int("no box was shown", box_calls, 0);
 row_end();

 /* Nothing pending still runs the keeps: the options with autosave on have no
    line and rely on it. */
 row_start("folder");
 stub_register(0, "options", WPE_ENDWORK_KEPT, STUB_KEEP);
 wpe_endwork_box_set(stub_box);
 chk_int("nothing is pending", wpe_endwork_pending(), 0);
 chk_int("the editor ends", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("no box was shown", box_calls, 0);
 chk_int("the keep ran", stub_keep_calls[0], 1);
 row_end();
}

/* @scenario SC-editor-end-77 */
static void test_one_unsaved_file_keeps_the_box_it_has_always_had(void)
{
 row_start("folder");
 stub_register(0, WPE_ENDWORK_UNSAVED_ID, WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("one unsaved file is the box of today", box_form,
         WPE_ENDWORK_ONE_FILE);
 row_end();

 /* The same count of another kind is the list, and so are two files. */
 row_start("folder");
 stub_register(0, "project", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("one item of another kind is the list", box_form, WPE_ENDWORK_LIST);
 row_end();

 row_start("folder");
 stub_register(0, WPE_ENDWORK_UNSAVED_ID, WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 2;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("two files are the list", box_form, WPE_ENDWORK_LIST);
 row_end();
}

/* @scenario SC-editor-end-78 */
static void test_the_answer_settles_each_kind_as_its_fate_says(void)
{
 /* Save all and quit: the saved kinds are written, the choice keeps its own
    answer, and the kinds that survive put what they keep on disk. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_register(2, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_register(3, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_KEEP);
 stub_count[0] = stub_count[1] = stub_count[2] = stub_count[3] = 1;
 box_answers[0] = WPE_ENDWORK_ANSWER_SAVE;
 box_choices[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the saved kind settled with save", stub_settle_answer[0], 1);
 chk_int("the choice settled with the check box's state",
         stub_settle_answer[1], 1);
 chk_int("the kept kind ran its keep", stub_keep_calls[2], 1);
 chk_int("an ended kind may keep what survives", stub_keep_calls[3], 1);
 chk_int("an ended kind has no settle", stub_settle_calls[3], 0);
 row_end();

 /* Quit without saving: the saved kinds are told to drop, the choice still
    answers with the state the user ticked. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_count[0] = stub_count[1] = 1;
 box_answers[0] = WPE_ENDWORK_ANSWER_DROP;
 box_choices[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the saved kind settled with drop", stub_settle_answer[0], 0);
 chk_int("the choice kept the state the user ticked", stub_settle_answer[1], 1);
 row_end();

 /* Cancel: nothing is settled, nothing is written (no keep runs: the editor is
    exactly as it was), and the editor stays. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_count[0] = stub_count[1] = 1;
 box_answers[0] = WPE_ENDWORK_ANSWER_STAY;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer keeps the editor", wpe_endwork_ask(), WPE_ENDWORK_STAY);
 chk_int("nothing was settled", stub_settle_calls[0], 0);
 chk_int("and nothing was written", stub_keep_calls[1], 0);
 chk_has("the trace says the answer", trace_lines, "endwork answer=stay");
 chk_lacks("and not that anything was settled", trace_lines, "endwork settled");
 row_end();

 /* A settle that fails has said why itself: the quit is off, the kinds after
    it are not settled and nothing is written. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_register(2, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_count[0] = stub_count[1] = stub_count[2] = 1;
 stub_settle_rc[0] = -1;
 box_answers[0] = WPE_ENDWORK_ANSWER_SAVE;
 wpe_endwork_box_set(stub_box);
 chk_int("a failed save keeps the editor", wpe_endwork_ask(),
         WPE_ENDWORK_STAY);
 chk_int("the kind after it was not settled", stub_settle_calls[1], 0);
 chk_int("and nothing was written", stub_keep_calls[2], 0);
 chk_lacks("the trace does not say it was settled", trace_lines,
           "endwork settled");
 row_end();

 /* With no box there is no way to ask: nothing is ended or written, and it is
    said. */
 row_start("folder");
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_KEEP);
 stub_count[0] = 1;
 wpe_endwork_voice_set(stub_voice);
 chk_int("with no box the editor stays", wpe_endwork_ask(), WPE_ENDWORK_STAY);
 chk_int("it is said once", voice_calls, 1);
 chk_has("and the line says what happened", voice_lines[0], "cannot ask");
 chk_int("and nothing was written", stub_keep_calls[0], 0);
 row_end();
}

/* ---- W-4 and W-5: the table and the keeps ---- */

/* @scenario SC-editor-end-79 */
static void test_a_full_table_refuses_and_says(void)
{
 static char ids[WPE_ENDWORK_KINDS_MAX + 1][8];
 int i;

 row_start("folder");
 wpe_endwork_voice_set(stub_voice);
 for (i = 0; i < WPE_ENDWORK_KINDS_MAX + 1; i++)
  snprintf(ids[i], sizeof ids[i], "k%d", i);
 for (i = 0; i < WPE_ENDWORK_KINDS_MAX; i++)
  chk_int("a kind up to the table's room registers",
          stub_register(i % STUB_SLOTS, ids[i], WPE_ENDWORK_ENDED,
                        STUB_ENDED_BY), 0);
 chk_int("the kind after the table is refused",
         stub_register(0, ids[WPE_ENDWORK_KINDS_MAX], WPE_ENDWORK_ENDED,
                       STUB_ENDED_BY), -1);
 chk_int("and it is said", voice_calls, 1);
 chk_has("the line says the kind was not registered", voice_lines[0],
         "not registered");
 chk_int("the table holds what fits", wpe_endwork_pending(), 0);
 row_end();
}

/* @scenario SC-editor-end-80 */
static void test_an_incomplete_kind_is_refused(void)
{
 WpeEndworkKind kind;

 row_start("folder");
 wpe_endwork_voice_set(stub_voice);
 memset(&kind, 0, sizeof kind);
 kind.id = "no-say";
 kind.fate = WPE_ENDWORK_ENDED;
 kind.count = stub_fns[0].count;
 kind.ended_by = "e_stub_end_at_exit";
 chk_int("a kind with no sentence is refused", wpe_endwork_register(&kind), -1);
 kind.say = stub_fns[0].say;
 kind.ended_by = NULL;
 chk_int("an ended kind with no function that ends it is refused",
         wpe_endwork_register(&kind), -1);
 kind.ended_by = "e_stub_end_at_exit";
 kind.id = NULL;
 chk_int("a kind with no name is refused", wpe_endwork_register(&kind), -1);
 kind.id = "no-count";
 kind.count = NULL;
 chk_int("a kind with no count is refused", wpe_endwork_register(&kind), -1);
 kind.count = stub_fns[0].count;
 kind.fate = WPE_ENDWORK_SAVED;
 chk_int("a saved kind with no settle is refused", wpe_endwork_register(&kind),
         -1);
 kind.settle = stub_fns[0].settle;
 kind.keep = stub_fns[0].keep;
 chk_int("a saved kind with a keep is refused", wpe_endwork_register(&kind), -1);
 chk_int("each refusal was said", voice_calls, 6);
 chk_int("nothing of them is in the table", wpe_endwork_pending(), 0);
 row_end();
}

/* @scenario SC-editor-end-81 */
static void test_keep_all_runs_every_keep_once_and_again(void)
{
 row_start("folder");
 stub_register(0, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_register(1, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_register(2, "ai-turn", WPE_ENDWORK_KEPT, STUB_KEEP);
 wpe_endwork_keep_all();
 chk_int("every keep ran once", stub_keep_calls[0], 1);
 chk_int("and the last kind's too", stub_keep_calls[2], 1);
 wpe_endwork_keep_all();
 chk_int("a second call runs them again", stub_keep_calls[0], 2);
 chk_int("a kind without one is passed over", stub_keep_calls[1], 0);
 row_end();
}

/* ---- W-6, W-7 and W-8: the note ---- */

/* @scenario SC-editor-end-82 */
static void test_the_place_hash_names_a_file_by_its_folder(void)
{
 /* The hash the assistant's conversation files have always been named by: a
    change here would leave every conversation, and every note, of an older
    editor unread, so the values are pinned. */
 chk_int("no text", (long)wpe_place_hash(""), 5381);
 chk_int("one letter", (long)wpe_place_hash("a"), 177670);
 chk_int("a file name", (long)wpe_place_hash("p.c"), 193500582);
 chk_int("a folder", (long)wpe_place_hash("/home/u/project"),
         (long)4259964410424110343UL);
}

/* @scenario SC-editor-end-83 */
static void test_the_note_is_private_replaced_whole_and_never_through_a_link(void)
{
 char text[WPE_ENDWORK_NOTE_MAX + 1], out[WPE_ENDWORK_NOTE_MAX + 1];
 char path[TEST_DIR_PATH_SIZE], elsewhere[TEST_DIR_PATH_SIZE];
 char full[TEST_DIR_PATH_SIZE], notes[TEST_DIR_PATH_SIZE];

 row_start("folder");
 path_of(full, sizeof full, "folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE | STUB_NOTE);
 stub_register(1, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_NOTE);
 stub_count[0] = 2;
 stub_count[1] = 1;
 snprintf(stub_says[0], sizeof stub_says[0],
          "2 files have unsaved changes: a.c, b.c");
 snprintf(stub_says[1], sizeof stub_says[1], "A build is running");
 stub_rec(0, "Unsaved changes were kept beside the file.", "/p/a.c.ESV");
 stub_rec(0, "Unsaved changes were kept beside the file.", "/p/b.c.ESV");
 stub_rec(1, "A build was stopped.", "");
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGHUP);
 note_text(text, sizeof text);
 chk_int("the note is there", note_exists(), 1);
 chk_int("and no other user can read it", note_mode(), 0600);
 chk_has("it says what it is", text, "xwpe end note 2");
 chk_has("the reason", text, "why sighup");
 chk_has("the folder it is of", text, "folder ");
 chk_has("with its whole path", text, full);
 chk_has("the date", text, "date 20");
 chk_has("one record per kind", text, "kind unsaved 2\n");
 chk_has("with the words of what happened", text,
         "rec Unsaved changes were kept beside the file.\npath /p/a.c.ESV\n");
 chk_has("and one record per file", text,
         "rec Unsaved changes were kept beside the file.\npath /p/b.c.ESV\n");
 chk_has("and one for the other kind", text, "kind build 1\nrec A build was stopped.\n");
 chk_lacks("the sentence of the box is never stored", text, "is running");
 chk_has("the trace says it was written", trace_lines,
         "endwork note written why=sighup");
 chk_str("the reason of a closed terminal, in the user's words",
         wpe_endwork_why_words(WPE_ENDWORK_WHY_SIGHUP),
         "the terminal was closed");

 /* A second end replaces the note whole: no record of the first is left. */
 stub_count[1] = 0;
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGTERM);
 note_text(text, sizeof text);
 chk_has("the new reason is there", text, "why sigterm");
 chk_lacks("the old one is not", text, "sighup");
 chk_lacks("and neither is the kind that had no work", text, "kind build");

 /* The next start reads it, shows it and removes it. */
 chk_int("the note is taken", wpe_endwork_note_take(out, sizeof out),
         WPE_ENDWORK_NOTE_SHOWN);
 chk_has("the lines say why the session ended", out,
         "the editor was asked to end");
 chk_has("and what happened to each file", out,
         "Unsaved changes were kept beside the file. (/p/a.c.ESV)");
 chk_has("and to the other", out,
         "Unsaved changes were kept beside the file. (/p/b.c.ESV)");
 chk_int("the note is gone", note_exists(), 0);
 chk_has("the trace says it was shown", trace_lines, "endwork note shown");
 chk_int("with no note there is nothing to show",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_NONE);

 /* A link planted at the note's name is never followed. */
 if (notes_dir(notes, sizeof notes) != 0) {
  printf("FAIL: the notes folder could not be made\n");
  fails++;
  row_end();
  return;
 }
 note_place_of(path, sizeof path);
 path_of(elsewhere, sizeof elsewhere, "elsewhere.txt");
 if (symlink(elsewhere, path) != 0) {
  printf("FAIL: the planted link: %s\n", strerror(errno));
  fails++;
 }
 wpe_endwork_voice_set(stub_voice);
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGHUP);
 note_text(text, sizeof text);
 chk_lacks("nothing was written through the link", text, "kind unsaved");
 chk_int("the file the link names was not made", access(elsewhere, F_OK), -1);
 chk_int("and the refusal was said once", voice_calls, 1);
 row_end();
}

/* @scenario SC-editor-end-84 */
static void test_a_note_holds_no_name_as_it_came_from_outside(void)
{
 char text[WPE_ENDWORK_NOTE_MAX + 1];

 row_start("folder");
 stub_register(0, "ai-command", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_NOTE);
 stub_count[0] = 1;
 /* A command the assistant chose is in the sentence of the box and never in
    the note: the note holds what happened. */
 snprintf(stub_says[0], sizeof stub_says[0],
          "A command is running (rm -rf /tmp/x): it will be stopped.");
 /* A file name from outside, with a bell in it, a character that reorders a
    line and a byte that is no character. */
 stub_rec(0, "A command of the assistant was stopped.",
          "/tmp/x\007 \342\200\256 \200");
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGTERM);
 note_text(text, sizeof text);
 chk_lacks("the note holds no command line", text, "rm -rf");
 chk_lacks("nor the sentence of the box", text, "will be stopped");
 chk_has("it holds what happened", text, "rec A command of the assistant was stopped.");
 chk_has("and the file's name", text, "path /tmp/x");
 chk_lacks("but not the bell byte", text, "\007");
 chk_has("which is spelled", text, "^G");
 chk_lacks("nor the character that reorders a line", text, "\342\200\256");
 chk_has("which is spelled as a character", text, "\\u202e");
 chk_lacks("nor a byte that is no character", text, "\200");
 chk_has("which is spelled as a byte", text, "\\x80");
 row_end();
}

/* @scenario SC-editor-end-85 */
static void test_a_note_that_does_not_parse_is_removed_and_reported(void)
{
 char out[WPE_ENDWORK_LINE_MAX * 2];

 row_start("folder");
 /* A file of ours at the note's name that is no note. */
 if (plant_note("not a note of the editor\n", 0600) != 0) {
  row_end();
  return;
 }
 chk_int("a note that does not parse is reported",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_UNREADABLE);
 chk_has("and the line says it could not be read", out, "could not be read");
 chk_int("the note is removed", note_exists(), 0);
 chk_has("the trace says what happened", trace_lines, "endwork note unreadable");

 /* The same for a note with a record that is none of the six. */
 if (plant_note("xwpe end note 2\ndate 2026-12-22 14:03\nnonsense 1 x\n",
                0600) != 0) {
  row_end();
  return;
 }
 chk_int("a record that is none of the six is no note",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_UNREADABLE);
 chk_int("and it is removed too", note_exists(), 0);
 row_end();
}

/** One planted text that is no note, taken, and what became of it. */
static void bad_note(const char *what, const char *text)
{
 char out[WPE_ENDWORK_LINE_MAX * 2];

 if (plant_note(text, 0600) != 0)
  return;
 chk_int(what, wpe_endwork_note_take(out, sizeof out),
         WPE_ENDWORK_NOTE_UNREADABLE);
 chk_int("and it is removed", note_exists(), 0);
}

/* @scenario SC-editor-end-89 */
static void test_a_note_missing_what_a_note_has_is_no_note(void)
{
 char text[1024], full[TEST_DIR_PATH_SIZE], id[96];

 row_start("folder");
 path_of(full, sizeof full, "folder");
 snprintf(text, sizeof text, NOTE_HEAD "folder %s\n", full);
 bad_note("a note with no kind in it is no note", text);
 snprintf(text, sizeof text, "xwpe end note 2\nwhy sigterm\nfolder %s\n"
          "kind build 1\n", full);
 bad_note("a note with no date is no note", text);
 snprintf(text, sizeof text, "xwpe end note 2\ndate 2026-12-22 14:03\n"
          "folder %s\nkind build 1\n", full);
 bad_note("a note with no reason is no note", text);
 snprintf(text, sizeof text, NOTE_HEAD "kind build 1\n");
 bad_note("a note with no folder is no note", text);
 snprintf(text, sizeof text, NOTE_HEAD "folder %s\nkind build 1 now\n", full);
 bad_note("junk after a count is no note", text);
 snprintf(text, sizeof text, NOTE_HEAD "folder %s\nkind build\n", full);
 bad_note("a kind with no count is no note", text);
 snprintf(text, sizeof text, NOTE_HEAD "folder %s\nrec A build was stopped.\n",
          full);
 bad_note("a record before any kind is no note", text);
 snprintf(text, sizeof text, NOTE_HEAD "folder %s\nkind build 1\npath /a\n",
          full);
 bad_note("a path before any record is no note", text);
 memset(id, 'k', sizeof id - 1);
 id[sizeof id - 1] = '\0';
 snprintf(text, sizeof text, NOTE_HEAD "folder %s\nkind %s 1\n", full, id);
 bad_note("an id past its bound is no note", text);
 row_end();
}

/* @scenario SC-editor-end-86 */
static void test_a_note_of_another_folder_or_another_hand_is_left_alone(void)
{
 char out[WPE_ENDWORK_LINE_MAX * 2], text[2048];
 char full[TEST_DIR_PATH_SIZE], other[TEST_DIR_PATH_SIZE], path[TEST_DIR_PATH_SIZE];
 FILE *fp;

 row_start("folder");
 path_of(full, sizeof full, "folder");
 path_of(other, sizeof other, "other");
 if (mkdir(other, 0700) != 0) {
  printf("FAIL: the other folder: %s\n", strerror(errno));
  fails++;
 }
 /* A note of another folder at this folder's name: a hash that collided, or a
    file somebody moved.  It is neither shown nor removed. */
 snprintf(text, sizeof text, NOTE_OF_FOLDER_FMT, other);
 if (plant_note(text, 0600) != 0) {
  row_end();
  return;
 }
 chk_int("another folder's note is not shown",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_NONE);
 chk_int("and it is left where it is", note_exists(), 1);

 /* A folder whose name is as long as this one's, and only that: the folder
    line is compared as a whole, not by its length. */
 path_of(other, sizeof other, "folde2");
 snprintf(text, sizeof text, NOTE_OF_FOLDER_FMT, other);
 if (plant_note(text, 0600) != 0) {
  row_end();
  return;
 }
 chk_int("a note of a folder of the same length is not shown",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_NONE);
 chk_int("and it is left where it is too", note_exists(), 1);

 /* A note of this folder that another user can read: not ours to show. */
 snprintf(text, sizeof text, NOTE_OF_FOLDER_FMT, full);
 if (plant_note(text, 0644) != 0) {
  row_end();
  return;
 }
 out[0] = '\0';
 chk_int("a note another user can read is refused",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_REFUSED);
 chk_has("and one line says so", out, "left alone");
 chk_int("it is not removed", note_exists(), 1);

 /* A link at the name: the open does not follow it, and nothing is removed. */
 note_place_of(path, sizeof path);
 if (unlink(path) != 0) {
  printf("FAIL: the planted note: %s\n", strerror(errno));
  fails++;
 }
 if (symlink("/etc/hostname", path) != 0) {
  printf("FAIL: the planted link: %s\n", strerror(errno));
  fails++;
 }
 out[0] = '\0';
 chk_int("a link at the note's name is refused",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_REFUSED);
 chk_int("and the link is left", note_exists(), 1);

 /* A link to a whole note of this folder, ours at 0600: a read that followed
    the link would show it, so only the refusal tells the two apart. */
 if (unlink(path) != 0) {
  printf("FAIL: the planted link: %s\n", strerror(errno));
  fails++;
 }
 path_of(other, sizeof other, "linked-note.txt");
 snprintf(text, sizeof text, NOTE_OF_FOLDER_FMT, full);
 fp = fopen(other, "w");
 if (fp == NULL) {
  printf("FAIL: the linked note: %s\n", strerror(errno));
  fails++;
 } else {
  fputs(text, fp);
  (void)fclose(fp);
  chmod(other, 0600);
 }
 if (symlink(other, path) != 0) {
  printf("FAIL: the planted link: %s\n", strerror(errno));
  fails++;
 }
 out[0] = '\0';
 chk_int("a link to a whole note is refused too",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_REFUSED);
 chk_int("and the note it names is left", access(other, F_OK), 0);

 /* A file bigger than a note: read no further, removed as one that is not
    ours. */
 if (unlink(path) != 0) {
  printf("FAIL: the planted link: %s\n", strerror(errno));
  fails++;
 }
 fp = fopen(path, "w");
 if (fp == NULL) {
  printf("FAIL: the planted file: %s\n", strerror(errno));
  fails++;
 } else {
  size_t i;

  fputs(NOTE_HEAD, fp);
  for (i = 0; i < (size_t)WPE_ENDWORK_NOTE_MAX; i++)
   fputc('x', fp);
  (void)fclose(fp);
  chmod(path, 0600);
 }
 chk_int("a file too big to be a note is not read",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_UNREADABLE);
 chk_int("and it is removed", note_exists(), 0);

 /* A pipe planted at the name is judged and left, never waited on: the row
    has no writer, so a blocking open would hang here. */
 if (mkfifo(path, 0600) != 0) {
  printf("FAIL: the planted pipe: %s\n", strerror(errno));
  fails++;
 }
 out[0] = '\0';
 chk_int("a pipe at the note's name is refused",
         wpe_endwork_note_take(out, sizeof out), WPE_ENDWORK_NOTE_REFUSED);
 chk_int("and the pipe is left", note_exists(), 1);
 row_end();
}

/* @scenario SC-editor-end-87 */
static void test_a_clean_end_writes_no_note_and_a_homeless_one_says_it_once(void)
{
 char text[WPE_ENDWORK_NOTE_MAX + 1];

 row_start("folder");
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGHUP);
 chk_int("with nothing pending no note is written", note_exists(), 0);

 /* The user's own quit, which was asked about, writes no note either. */
 stub_count[0] = 1;
 wpe_endwork_note_write(WPE_ENDWORK_WHY_ASKED);
 chk_int("an end that was asked about writes no note", note_exists(), 0);

 /* With no place for the editor's state there is nowhere to keep it, and
    that is said once: the terminal lines are all the user gets.  A relative
    HOME is no place either, but the home of the password file is one, so the
    row arms the seam that answers none. */
 unsetenv("XDG_STATE_HOME");
 unsetenv("HOME");
 chk_int("the password file is armed to answer none",
         test_seam_arm(FAULT_PROGRAM, TEST_SEAM_NO_PASSWD_HOME), 0);
 wpe_endwork_voice_set(stub_voice);
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGTERM);
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGTERM);
 chk_int("the missing place is said once", voice_calls, 1);
 note_text(text, sizeof text);
 chk_int("no note appeared", text[0] == '\0', 1);
 chk_int("the note has no place to be at", note_exists(), 0);
 row_end();
}

/* @scenario SC-editor-end-90 */
static void test_a_record_that_is_too_long_is_cut_and_marked_not_dropped(void)
{
 char out[WPE_ENDWORK_NOTE_MAX + 1], words[WPE_ENDWORK_NOTE_WORDS];

 row_start("folder");
 stub_register(0, "ai-command", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_NOTE);
 stub_count[0] = 1;
 /* Control bytes are spelled with two cells each, so this passes the room of
    a line once it is in its shown form. */
 memset(words, '\007', sizeof words - 1);
 words[sizeof words - 1] = '\0';
 stub_rec(0, words, "");
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGTERM);
 chk_int("the note is taken", wpe_endwork_note_take(out, sizeof out),
         WPE_ENDWORK_NOTE_SHOWN);
 chk_has("the record is there, cut and marked", out, "...");
 chk_has("and it is the spelled form", out, "^G^G");
 row_end();
}

/* @scenario SC-editor-end-91 */
static void test_a_deep_folder_is_kept_and_one_too_deep_is_said(void)
{
 char folder[3300], out[WPE_ENDWORK_NOTE_MAX + 1], path[WPE_PATH_SIZE];
 size_t at = 0;

 row_start("folder");
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_NOTE);
 stub_count[0] = 1;
 stub_rec(0, "A build was stopped.", "");
 /* A folder of 1000 bytes: more than the room of a sentence. */
 while (at < 1000) {
  at += (size_t)snprintf(folder + at, sizeof folder - at, "/%.*s", 249,
                         "dddddddddddddddddddddddddddddddddddddddddddddddddd"
                         "dddddddddddddddddddddddddddddddddddddddddddddddddd"
                         "dddddddddddddddddddddddddddddddddddddddddddddddddd"
                         "dddddddddddddddddddddddddddddddddddddddddddddddddd"
                         "dddddddddddddddddddddddddddddddddddddddddddddddddd");
 }
 wpe_endwork_folder_set(folder);
 wpe_endwork_voice_set(stub_voice);
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGHUP);
 note_place_for(folder, (long)getpid(), path, sizeof path);
 chk_int("a folder of a thousand bytes has its note", path[0] != '\0'
         && access(path, F_OK) == 0, 1);
 chk_int("and nothing was said", voice_calls, 0);
 chk_int("the next start shows it", wpe_endwork_note_take(out, sizeof out),
         WPE_ENDWORK_NOTE_SHOWN);
 chk_has("with what happened", out, "A build was stopped.");

 /* A folder whose name cannot be in a note is said, never silently left. */
 memset(folder, 'e', sizeof folder - 1);
 folder[0] = '/';
 folder[sizeof folder - 1] = '\0';
 wpe_endwork_folder_set(folder);
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGHUP);
 chk_int("a folder too long for a note is said", voice_calls, 1);
 chk_has("with the reason", voice_lines[0], "too long");
 note_place_for(folder, (long)getpid(), path, sizeof path);
 chk_int("and no note was written", path[0] != '\0' && access(path, F_OK) == 0, 0);
 row_end();
}

/* @scenario SC-editor-end-92 */
static void test_two_editors_ended_in_one_folder_are_both_told(void)
{
 char out[WPE_ENDWORK_NOTE_MAX + 1], first[TEST_DIR_PATH_SIZE];
 char second[TEST_DIR_PATH_SIZE], full[TEST_DIR_PATH_SIZE];
 char text[1024];
 FILE *fp;

 row_start("folder");
 path_of(full, sizeof full, "folder");
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_NOTE);
 stub_count[0] = 1;
 stub_rec(0, "A build was stopped.", "");
 wpe_endwork_note_write(WPE_ENDWORK_WHY_SIGHUP);
 /* The other editor of the logout, with a process number of its own. */
 note_place_for(full, (long)getpid() + 1, second, sizeof second);
 snprintf(text, sizeof text, "xwpe end note 2\ndate 2026-12-22 14:03\n"
          "why sighup\nfolder %s\nkind ai-command 1\n"
          "rec A command of the assistant was stopped.\n", full);
 fp = fopen(second, "w");
 if (fp == NULL) {
  printf("FAIL: the other editor's note: %s\n", strerror(errno));
  fails++;
  row_end();
  return;
 }
 fputs(text, fp);
 (void)fclose(fp);
 chmod(second, 0600);
 note_place_of(first, sizeof first);
 chk_int("this editor's note is there", access(first, F_OK), 0);
 chk_int("and so is the other's", access(second, F_OK), 0);
 chk_int("the next start shows", wpe_endwork_note_take(out, sizeof out),
         WPE_ENDWORK_NOTE_SHOWN);
 chk_has("what the first editor stopped", out, "A build was stopped.");
 chk_has("and what the second did", out,
         "A command of the assistant was stopped.");
 chk_int("this editor's note is gone", access(first, F_OK), -1);
 chk_int("and so is the other's", access(second, F_OK), -1);
 row_end();
}

/* ---- W-9: a set that changes while the box is open ---- */

/* @scenario SC-editor-end-88 */
static void test_a_grown_set_is_asked_again_and_a_shrunk_one_is_not(void)
{
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 1;
 stub_count[1] = 1;
 /* Under the box the build's work grows: the set is asked again with its new
    lines, and nothing is settled before that second answer. */
 box_change_slot = 1;
 box_change_to = 2;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the box was shown twice", box_calls, 2);
 chk_int("the second time with the grown count", stub_say_count[1], 2);
 chk_int("and the saved kind settled once, after that answer",
         stub_settle_calls[0], 1);
 row_end();

 /* A kind whose work ended under the box: the set is not the one the user
    answered, so it is asked again, and the kind that went to zero is never
    settled. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_count[0] = 1;
 stub_count[1] = 1;
 box_change_slot = 1;
 box_change_to = 0;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("a set that shrank is asked again", box_calls, 2);
 chk_int("and the second question holds the one kind left", box_count, 1);
 chk_int("the kind that went to zero was not settled", stub_settle_calls[1], 0);
 chk_int("the one that is left was settled once", stub_settle_calls[0], 1);
 row_end();

 /* The same count of another file: the name changed under the box, so the
    answer the user gave was about a file they did not see. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 1;
 snprintf(stub_says[0], sizeof stub_says[0], "File a.c has unsaved changes");
 box_say_slot = 0;
 snprintf(box_say_to, sizeof box_say_to, "File b.c has unsaved changes");
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("a changed name is asked again", box_calls, 2);
 chk_str("with the new name", box_lines[0], "File b.c has unsaved changes");
 chk_int("and settled once, after the second answer", stub_settle_calls[0], 1);
 row_end();

 /* A set that went to nothing under the box ends without a second question. */
 row_start("folder");
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 1;
 box_change_slot = 0;
 box_change_to = 0;
 wpe_endwork_box_set(stub_box);
 chk_int("the editor ends", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("with one question", box_calls, 1);
 row_end();

 /* A kind that had no line and gets work under the box is asked about. */
 row_start("folder");
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "ai-turn", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 1;
 stub_count[1] = 0;
 box_change_slot = 1;
 box_change_to = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the new kind was asked about", box_calls, 2);
 chk_int("on a question that holds it", box_count, 2);
 chk_str("as the second line, in registration order", box_ids[1], "ai-turn");
 row_end();
}

int main(void)
{
 if (test_seam_lane_restore(FAULT_PROGRAM) != 0)
  return(2);
 test_the_kinds_are_asked_in_registration_order();
 test_a_kind_with_no_work_has_no_line();
 test_the_buttons_and_the_default_follow_what_is_pending();
 test_one_unsaved_file_keeps_the_box_it_has_always_had();
 test_the_answer_settles_each_kind_as_its_fate_says();
 test_a_full_table_refuses_and_says();
 test_an_incomplete_kind_is_refused();
 test_keep_all_runs_every_keep_once_and_again();
 test_the_place_hash_names_a_file_by_its_folder();
 test_the_note_is_private_replaced_whole_and_never_through_a_link();
 test_a_note_holds_no_name_as_it_came_from_outside();
 test_a_note_that_does_not_parse_is_removed_and_reported();
 test_a_note_missing_what_a_note_has_is_no_note();
 test_a_record_that_is_too_long_is_cut_and_marked_not_dropped();
 test_a_deep_folder_is_kept_and_one_too_deep_is_said();
 test_two_editors_ended_in_one_folder_are_both_told();
 test_a_note_of_another_folder_or_another_hand_is_left_alone();
 test_a_clean_end_writes_no_note_and_a_homeless_one_says_it_once();
 test_a_grown_set_is_asked_again_and_a_shrunk_one_is_not();
 if (fails != 0) {
  printf("test_endwork: %d failure(s)\n", fails);
  return(1);
 }
 printf("test_endwork: all rows passed\n");
 return(0);
}
