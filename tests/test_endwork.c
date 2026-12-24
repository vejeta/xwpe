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
 * changed while the box was open settled without being asked again.
 */
/* @scenario SC-editor-end-89 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../edit.h"
#include "../we_endwork.h"
#include "../we_fit.h"
#include "../we_places.h"
#include "linebuf.h"
#include "seam_arm.h"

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

/* ---- the editor's side, as stubs (what the shared owners reach) ---- */

void (*WpeMouseChangeShape)(WpeMouseShape s) = NULL;
void (*WpeMouseRestoreShape)(void) = NULL;
int e_emergency_save_running(void) { return(0); }
int wpe_child_process_exists(long long pid) { (void)pid; return(0); }
void e_status_say_until_key(FENSTER *f, const char *t) { (void)f; (void)t; }
void e_switch_window(int num, FENSTER *f) { (void)num; (void)f; }
int e_message(int sw, char *s, FENSTER *f) { (void)sw; (void)s; (void)f; return('Y'); }
int e_message_default_no(char *s, FENSTER *f) { return(e_message(1, s, f)); }
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; snprintf(buf, size, "nul"); }
char *e_mkfilename(char *dr, char *fn) { char *s = malloc(strlen(dr) + strlen(fn) + 2); sprintf(s, "%s/%s", dr, fn); return(s); }
char *e_bakfilename(char *s) { return(strdup(s)); }
int e_eol_write_summed(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final, void *sum)
{
 (void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final; (void)sum;
 return(0);
}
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

/* What each stand-in's mark says: it moves when its work is another work at
   the same count, never when only its sentence is cut differently. */
static unsigned long stub_mark[STUB_SLOTS];

/* What a settle does to the world, as a save does: with @clears a SAVED kind's
   work is gone after its first settle; the first settle of the row may also
   make another file unsaved (the loop runs under a save's own question), by
   giving a slot a new sentence while its count stays. */
static int stub_settle_clears[STUB_SLOTS];
static int effect_slot;
static char effect_say[WPE_ENDWORK_LINE_MAX];

static void settle_effect(int slot)
{
 if (stub_settle_clears[slot])
  stub_count[slot] = 0;
 if (effect_slot >= 0) {
  snprintf(stub_says[effect_slot], sizeof stub_says[0], "%s", effect_say);
  stub_mark[effect_slot]++;
  stub_count[effect_slot] = 1;
  effect_slot = -1;
 }
}

#define STUB_KIND(N)                                                          \
static int stub_count_##N(void)                                               \
{ stub_count_calls[N]++; return stub_count[N]; }                              \
static void stub_say_##N(char *out, size_t n, int count)                      \
{ stub_say_calls[N]++; stub_say_count[N] = count;                             \
  snprintf(out, n, "%s", stub_says[N]); }                                     \
static int stub_settle_##N(int answer)                                        \
{ stub_settle_calls[N]++; stub_settle_answer[N] = answer;                     \
  settle_effect(N); return stub_settle_rc[N]; }                               \
static void stub_keep_##N(void) { stub_keep_calls[N]++; }                    \
static unsigned long stub_mark_##N(void) { return stub_mark[N]; }

STUB_KIND(0)
STUB_KIND(1)
STUB_KIND(2)
STUB_KIND(3)

static const struct {
 int (*count)(void);
 void (*say)(char *out, size_t n, int count);
 int (*settle)(int answer);
 void (*keep)(void);
 unsigned long (*mark)(void);
} stub_fns[STUB_SLOTS] = {
 { stub_count_0, stub_say_0, stub_settle_0, stub_keep_0, stub_mark_0 },
 { stub_count_1, stub_say_1, stub_settle_1, stub_keep_1, stub_mark_1 },
 { stub_count_2, stub_say_2, stub_settle_2, stub_keep_2, stub_mark_2 },
 { stub_count_3, stub_say_3, stub_settle_3, stub_keep_3, stub_mark_3 }
};

/* A stand-in's prepare keeps all of slot 0's work but @prepare_leaves of it. */
static int prepare_calls, prepare_leaves;

static void stub_prepare_0(void) { prepare_calls++; stub_count[0] = prepare_leaves; }

/* A stand-in's leave: slot 0's work is stopped and saved but @leave_leaves of it, which are other work than was asked. */
static int leave_calls, leave_leaves;

static void stub_leave_0(void)
{
 if (leave_calls++ == 0) {
  stub_count[0] = leave_leaves;
  stub_mark[0]++;
 }
}

/* Which optional parts a stand-in kind has. */
#define STUB_SETTLE   1
#define STUB_KEEP     2
#define STUB_ENDED_BY 4
#define STUB_PREPARE  8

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

/* The work itself changes at the same count: on the first call this slot's
   mark moves, when the slot is not negative. */
static int box_mark_slot;

/* A second ask while the box is open: on the first call the stand-in asks
   again and keeps what that answered, and how many times the box was shown
   by then. */
static int box_nest, nested_rc, nested_box_calls;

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
 box_mark_slot = -1;
 box_say_to[0] = '\0';
 box_nest = 0;
 nested_rc = -1;
 nested_box_calls = -1;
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
 if (call == 0 && box_mark_slot >= 0)
  stub_mark[box_mark_slot]++;
 if (call == 0 && box_nest) {
  nested_rc = wpe_endwork_ask();
  nested_box_calls = box_calls;
 }
 q->choice = box_choices[at];
 return box_answers[at];
}

/* A box that says its words again for new screen sizes, as the editor's does at a resize: how often it asked
   a kind for its sentence, and how often the kinds were asked for their counts while it did. */
#define REWORD_SIZES 3
static int reword_said, reword_count_calls_before, reword_count_calls_after;
static char reword_line[WPE_FIT_SIZE(WPE_ENDWORK_LINE_MAX)];

static WpeEndworkAnswer stub_box_rewords(WpeEndworkQuestion *q)
{
 int size, i;

 reword_count_calls_before = stub_count_calls[0] + stub_count_calls[1];
 for (size = 0; size < REWORD_SIZES; size++)
  for (i = 0; i < q->count; i++) {
   if (wpe_endwork_say_line(q->ids[i], q->counts[i], reword_line, sizeof reword_line) == 0)
    reword_said++;
  }
 reword_count_calls_after = stub_count_calls[0] + stub_count_calls[1];
 return WPE_ENDWORK_ANSWER_DROP;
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
  stub_settle_clears[i] = 0;
  stub_mark[i] = 0;
 }
 effect_slot = -1;
 box_reset();
 voice_reset();
 trace_reset();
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
 kind.mark = stub_fns[slot].mark;
 if (has & STUB_SETTLE)
  kind.settle = stub_fns[slot].settle;
 if (has & STUB_KEEP)
  kind.keep = stub_fns[slot].keep;
 if (has & STUB_ENDED_BY)
  kind.ended_by = "e_stub_end_at_exit";
 if (has & STUB_PREPARE)
  kind.prepare = stub_prepare_0;
 return wpe_endwork_register(&kind);
}

/** row_start - An owner as a start of the editor finds it. */
static void row_start(void)
{
 wpe_endwork_test_forget();
 wpe_endwork_trace_set(stub_trace);
 stub_reset();
}

/** row_end - Forget what the row registered. */
static void row_end(void)
{
 wpe_endwork_test_forget();
}

/* ---- W-1 and W-2: the set the question is built from ---- */

/* @scenario SC-editor-end-74 */
static void test_the_kinds_are_asked_in_registration_order(void)
{
 row_start();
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

/* @scenario SC-editor-end-122 */
static void test_a_box_made_again_for_a_size_does_not_count_the_work_again(void)
{
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "ai-review", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_count[0] = 2;
 stub_count[1] = 3;
 snprintf(stub_says[0], sizeof stub_says[0], "2 files have unsaved changes");
 snprintf(stub_says[1], sizeof stub_says[1], "3 files wait for your review");
 reword_said = 0;
 wpe_endwork_box_set(stub_box_rewords);
 (void)wpe_endwork_ask();
 chk_int("each kind's sentence was said again for each size", reword_said, 2 * REWORD_SIZES);
 chk_int("no kind was asked for its count while the box was made again",
         reword_count_calls_after - reword_count_calls_before, 0);
 chk_int("a sentence got the count the question was built with", stub_say_count[1], 3);
 row_end();
}

/* @scenario SC-editor-end-75 */
static void test_a_kind_with_no_work_has_no_line(void)
{
 row_start();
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
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 2;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the save button is shown", box_save_shown, 1);
 chk_int("Enter saves", box_default, WPE_ENDWORK_ANSWER_SAVE);
 row_end();

 /* The same with a choice beside it: a choice never moves the default. */
 row_start();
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
 row_start();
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
 row_start();
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("no save button is shown", box_save_shown, 0);
 chk_int("Enter cancels", box_default, WPE_ENDWORK_ANSWER_STAY);
 row_end();

 /* Only work that survives: Enter quits. */
 row_start();
 stub_register(0, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("no save button is shown", box_save_shown, 0);
 chk_int("Enter quits", box_default, WPE_ENDWORK_ANSWER_DROP);
 row_end();

 /* Only a choice: Enter quits, and the box is off until the user ticks it. */
 row_start();
 stub_register(0, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_count[0] = 3;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("no save button is shown", box_save_shown, 0);
 chk_int("Enter quits", box_default, WPE_ENDWORK_ANSWER_DROP);
 chk_int("the check box is off until the user ticks it", box_choice_seen, 0);
 row_end();

 /* With nothing pending there is no box at all, as today. */
 row_start();
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 wpe_endwork_box_set(stub_box);
 chk_int("nothing is pending", wpe_endwork_pending(), 0);
 chk_int("the editor ends without a question", wpe_endwork_ask(),
         WPE_ENDWORK_GO);
 chk_int("no box was shown", box_calls, 0);
 row_end();

 /* Nothing pending still runs the keeps: the options with autosave on have no
    line and rely on it. */
 row_start();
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
 row_start();
 stub_register(0, WPE_ENDWORK_UNSAVED_ID, WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("one unsaved file is the box of today", box_form,
         WPE_ENDWORK_ONE_FILE);
 row_end();

 /* The same count of another kind is the list, and so are two files. */
 row_start();
 stub_register(0, "project", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the question is asked", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("one item of another kind is the list", box_form, WPE_ENDWORK_LIST);
 row_end();

 row_start();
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
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_register(2, "debug", WPE_ENDWORK_KEPT, STUB_KEEP);
 stub_register(3, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY | STUB_KEEP);
 stub_count[0] = stub_count[1] = stub_count[2] = stub_count[3] = 1;
 stub_settle_clears[0] = 1;          /* a save leaves nothing unsaved */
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
 row_start();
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
 row_start();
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
 row_start();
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
 row_start();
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

 row_start();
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

 row_start();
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
 row_start();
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

/* @scenario SC-editor-end-130 */
static void test_work_that_was_kept_first_is_not_asked_about(void)
{
 /* All of it could be kept: he is asked nothing. */
 row_start();
 stub_register(0, "review", WPE_ENDWORK_KEPT, STUB_KEEP | STUB_PREPARE);
 stub_count[0] = 3;
 prepare_calls = prepare_leaves = 0;
 wpe_endwork_box_set(stub_box);
 chk_int("the editor may end", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("it was kept once", prepare_calls, 1);
 chk_int("and nothing was asked", box_calls, 0);
 row_end();

 /* One could not: the question is about that one. */
 row_start();
 stub_register(0, "review", WPE_ENDWORK_KEPT, STUB_KEEP | STUB_PREPARE);
 stub_count[0] = 3;
 prepare_calls = 0;
 prepare_leaves = 1;
 wpe_endwork_box_set(stub_box);
 (void)wpe_endwork_ask();
 chk_int("it was tried once", prepare_calls, 1);
 chk_int("he was asked", box_calls, 1);
 chk_int("about what is left", stub_say_count[0], 1);
 row_end();
}

/** leave_row - One kind with a leave: @leaves of its 2 stay unsaved, and the boxes answer @first and @second. */
static int leave_row(int leaves, WpeEndworkAnswer first, WpeEndworkAnswer second)
{
 WpeEndworkKind kind;

 row_start();
 memset(&kind, 0, sizeof kind);
 kind.id = "work";
 kind.fate = WPE_ENDWORK_ENDED;
 kind.count = stub_fns[0].count;
 kind.say = stub_fns[0].say;
 kind.mark = stub_fns[0].mark;
 kind.keep = stub_fns[0].keep;
 kind.ended_by = "e_stub_end_at_exit";
 kind.leave = stub_leave_0;
 chk_int("the kind is taken", wpe_endwork_register(&kind), 0);
 stub_count[0] = 2;
 leave_calls = 0;
 leave_leaves = leaves;
 box_answers[0] = first;
 box_answers[1] = second;
 wpe_endwork_box_set(stub_box);
 return wpe_endwork_ask();
}

/* @scenario SC-editor-end-131 */
static void test_what_leaving_could_not_save_is_asked_about_once(void)
{
 chk_int("all saved: the editor may end",
         leave_row(0, WPE_ENDWORK_ANSWER_DROP, WPE_ENDWORK_ANSWER_STAY), WPE_ENDWORK_GO);
 chk_int("with one question", box_calls, 1);
 chk_int("and one leave", leave_calls, 1);
 row_end();
 chk_int("he stays: nothing was stopped",
         leave_row(0, WPE_ENDWORK_ANSWER_STAY, WPE_ENDWORK_ANSWER_STAY), WPE_ENDWORK_STAY);
 chk_int("no leave ran", leave_calls, 0);
 row_end();
 /* As many are lost as he was asked about: they are other work, and he is told. */
 chk_int("two could not be saved, and he stays",
         leave_row(2, WPE_ENDWORK_ANSWER_DROP, WPE_ENDWORK_ANSWER_STAY), WPE_ENDWORK_STAY);
 chk_int("he was asked once more", box_calls, 2);
 chk_int("Enter is Cancel there", box_default, WPE_ENDWORK_ANSWER_STAY);
 chk_int("and nothing was kept for an end that did not come", stub_keep_calls[0], 0);
 row_end();
 chk_int("he leaves all the same",
         leave_row(1, WPE_ENDWORK_ANSWER_DROP, WPE_ENDWORK_ANSWER_DROP), WPE_ENDWORK_GO);
 chk_int("after two questions, not three", box_calls, 2);
 row_end();
}

/* @scenario SC-editor-end-82 */
static void test_the_place_hash_names_a_file_by_its_folder(void)
{
 /* The hash the assistant's conversation files have always been named by: a
    change here would leave every conversation of an older editor unread, so
    the values are pinned. */
 chk_int("no text", (long)wpe_place_hash(""), 5381);
 chk_int("one letter", (long)wpe_place_hash("a"), 177670);
 chk_int("a file name", (long)wpe_place_hash("p.c"), 193500582);
 chk_int("a folder", (long)wpe_place_hash("/home/u/project"),
         (long)4259964410424110343UL);
}

/* ---- W-9: a set that changes while the box is open ---- */

/* @scenario SC-editor-end-88 */
static void test_a_changed_set_is_asked_again(void)
{
 row_start();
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

 /* A kind whose work only ended under the box is not asked about again, and
    is never settled. */
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_count[0] = 1;
 stub_count[1] = 1;
 box_change_slot = 1;
 box_change_to = 0;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("work that ended is not asked about again", box_calls, 1);
 chk_int("the kind that went to zero was not settled", stub_settle_calls[1], 0);
 chk_int("the one that is left was settled once", stub_settle_calls[0], 1);
 row_end();

 /* The check box the user ticked is on the second box too. */
 row_start();
 stub_register(0, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_register(1, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 3;
 stub_count[1] = 1;
 box_choices[0] = 1;
 box_change_slot = 1;
 box_change_to = 2;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the box was shown twice", box_calls, 2);
 chk_int("the second box has the check box ticked", box_choice_seen, 1);
 row_end();

 /* A second ask under the open box answers STAY and shows no second box. */
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 1;
 box_nest = 1;
 wpe_endwork_box_set(stub_box);
 chk_int("the outer answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the second ask answered STAY", nested_rc, WPE_ENDWORK_STAY);
 chk_int("and showed no box of its own", nested_box_calls, 1);
 chk_int("the saved kind settled once, for the set the user saw",
         stub_settle_calls[0], 1);
 row_end();

 /* Work that appears while a file is being saved is asked about before
    anything cannot be undone: the choice is settled only after the second
    answer. */
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_register(1, "wastebasket", WPE_ENDWORK_CHOICE, STUB_SETTLE);
 stub_count[0] = 1;
 stub_count[1] = 2;
 snprintf(stub_says[0], sizeof stub_says[0], "File a.c has unsaved changes");
 stub_settle_clears[0] = 1;
 effect_slot = 0;                   /* another file becomes unsaved meanwhile */
 snprintf(effect_say, sizeof effect_say, "File b.c has unsaved changes");
 box_answers[0] = WPE_ENDWORK_ANSWER_SAVE;
 box_answers[1] = WPE_ENDWORK_ANSWER_SAVE;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("the new file was asked about", box_calls, 2);
 chk_str("with its name", box_lines[0], "File b.c has unsaved changes");
 chk_int("both saves ran", stub_settle_calls[0], 2);
 chk_int("the removal ran once, after the last save", stub_settle_calls[1], 1);
 row_end();

 /* The same count of another file: the name changed under the box, so the
    answer the user gave was about a file they did not see. */
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 1;
 snprintf(stub_says[0], sizeof stub_says[0], "File a.c has unsaved changes");
 box_say_slot = 0;
 box_mark_slot = 0;
 snprintf(box_say_to, sizeof box_say_to, "File b.c has unsaved changes");
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("a changed name is asked again", box_calls, 2);
 chk_str("with the new name", box_lines[0], "File b.c has unsaved changes");
 chk_int("and settled once, after the second answer", stub_settle_calls[0], 1);
 row_end();

 /* A hidden name changes at an equal count (it is behind "and N more"): the
    sentence does not show it, the mark does, so the user is asked again. */
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 3;
 snprintf(stub_says[0], sizeof stub_says[0], "3 files have unsaved changes: a.c, and 2 more");
 box_mark_slot = 0;
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("work that changed unseen is asked again", box_calls, 2);
 row_end();

 /* Only the words change (a resize cut the line another way): the work is the
    work the user saw, so the answer stands and the box is not shown again. */
 row_start();
 stub_register(0, "unsaved", WPE_ENDWORK_SAVED, STUB_SETTLE);
 stub_count[0] = 3;
 snprintf(stub_says[0], sizeof stub_says[0], "3 files have unsaved changes: a.c, and 2 more");
 box_say_slot = 0;
 snprintf(box_say_to, sizeof box_say_to, "3 files have unsaved changes: a.c, b.c, c.c");
 wpe_endwork_box_set(stub_box);
 chk_int("the answer ends the editor", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("other words for the same work are not asked again", box_calls, 1);
 chk_int("and the saved kind was settled once", stub_settle_calls[0], 1);
 row_end();

 /* A set that went to nothing under the box ends without a second question. */
 row_start();
 stub_register(0, "build", WPE_ENDWORK_ENDED, STUB_ENDED_BY);
 stub_count[0] = 1;
 box_change_slot = 0;
 box_change_to = 0;
 wpe_endwork_box_set(stub_box);
 chk_int("the editor ends", wpe_endwork_ask(), WPE_ENDWORK_GO);
 chk_int("with one question", box_calls, 1);
 row_end();

 /* A kind that had no line and gets work under the box is asked about. */
 row_start();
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
 test_a_box_made_again_for_a_size_does_not_count_the_work_again();
 test_the_buttons_and_the_default_follow_what_is_pending();
 test_one_unsaved_file_keeps_the_box_it_has_always_had();
 test_the_answer_settles_each_kind_as_its_fate_says();
 test_a_full_table_refuses_and_says();
 test_an_incomplete_kind_is_refused();
 test_keep_all_runs_every_keep_once_and_again();
 test_work_that_was_kept_first_is_not_asked_about();
 test_what_leaving_could_not_save_is_asked_about_once();
 test_the_place_hash_names_a_file_by_its_folder();
 test_a_changed_set_is_asked_again();
 if (fails != 0) {
  printf("test_endwork: %d failure(s)\n", fails);
  return(1);
 }
 printf("test_endwork: all rows passed\n");
 return(0);
}
