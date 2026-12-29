/* test_debkeys.c -- unit test for the debugger keys' owner.  Links
 * we_debkeys.c only; no editor, no curses, no debugger, always runs.
 *
 * Every kind of key in every state of the session is asked what it gets, and
 * the answer is compared with a table written here by hand, from the rules
 * the user reads: a breakpoint key is applied at the key, a watch edit is
 * applied while the program runs, a motion or ask key is refused while the
 * program runs and kept while the debugger answers, a resync or a stranded
 * prompt refuses what could wait for ever, and a key behind a waiting key
 * waits in typed order.  Then the queue: order, bound, what a drop names,
 * the waiting line's tail, and what a line put above does to a Go to cursor
 * that waits.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

#include "../we_debkeys.h"

static int fails;

static void chk_int(const char *what, long got, long want)
{
 if (got != want)
 {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

static void chk_str(const char *what, const char *got, const char *want)
{
 if (!got || strcmp(got, want) != 0)
 {
  printf("FAIL: %s: got \"%s\" want \"%s\"\n", what, got ? got : "(null)",
         want);
  fails++;
 }
}

/* What each class gets in each state with an empty queue, by hand:
   rows are the states, columns MOTION, EDIT, ASK, LIST. */
static const E_D_KEY_VERDICT want_empty[E_D_KEYS_STATES][4] =
{
 /* READY     */ { E_D_KEY_NOW,        E_D_KEY_NOW, E_D_KEY_NOW,        E_D_KEY_NOW },
 /* ANSWERING */ { E_D_KEY_KEPT,       E_D_KEY_KEPT, E_D_KEY_KEPT,      E_D_KEY_NOW },
 /* SYNC      */ { E_D_KEY_AS_RUNNING, E_D_KEY_NOW, E_D_KEY_AS_RUNNING, E_D_KEY_NOW },
 /* RESYNC    */ { E_D_KEY_BUSY,       E_D_KEY_BUSY, E_D_KEY_BUSY,      E_D_KEY_NOW },
 /* STRANDED  */ { E_D_KEY_BUSY,       E_D_KEY_BUSY, E_D_KEY_BUSY,      E_D_KEY_NOW },
 /* RUNNING   */ { E_D_KEY_AS_RUNNING, E_D_KEY_NOW, E_D_KEY_AS_RUNNING, E_D_KEY_NOW },
};

/* The class of each kind, by hand (columns of want_empty). */
static const int class_column[E_D_KEY_KINDS] =
{
 0, 0, 0, 0, 0,        /* STEP NEXT RUN FINISH GOTO: motion */
 3, 3,                 /* TOGGLE BRK_CLEAR: list */
 1, 1, 1, 1,           /* the four watch keys: edit */
 2, 2                  /* FRAME STACK: ask */
};

static void every_kind_in_every_state(void)
{
 E_D_KEYS q;
 int kind, state;
 char what[96];

 e_d_keys_reset(&q);
 for (kind = 0; kind < E_D_KEY_KINDS; kind++)
  for (state = 0; state < E_D_KEYS_STATES; state++)
  {
   snprintf(what, sizeof what, "%s in state %d, empty queue",
            e_d_key_name((E_D_KEY_KIND)kind), state);
   chk_int(what, e_d_keys_decide(&q, (E_D_KEY_KIND)kind,
                                 (E_D_KEYS_STATE)state),
           want_empty[state][class_column[kind]]);
  }
}

static void a_key_behind_a_waiting_key_waits(void)
{
 E_D_KEYS q;
 int kind;
 char what[96];

 e_d_keys_reset(&q);
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 for (kind = 0; kind < E_D_KEY_KINDS; kind++)
 {
  snprintf(what, sizeof what, "%s at a stop behind a kept key",
           e_d_key_name((E_D_KEY_KIND)kind));
  chk_int(what, e_d_keys_decide(&q, (E_D_KEY_KIND)kind, E_D_KEYS_READY),
          class_column[kind] == 3 ? E_D_KEY_NOW : E_D_KEY_KEPT);
 }
 chk_int("a running program refuses a motion key behind a kept one",
         e_d_keys_decide(&q, E_D_KEY_STEP, E_D_KEYS_RUNNING),
         E_D_KEY_AS_RUNNING);
}

static void a_full_queue_says_so(void)
{
 E_D_KEYS q;
 int i;
 char line[160];

 e_d_keys_reset(&q);
 for (i = 0; i < E_D_KEYS_MAX; i++)
  chk_int("a key fits", e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0), 1);
 chk_int("the ninth key does not fit",
         e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0), 0);
 chk_int("the ninth key is said, answering",
         e_d_keys_decide(&q, E_D_KEY_NEXT, E_D_KEYS_ANSWERING), E_D_KEY_FULL);
 chk_int("the ninth key is said, at a stop",
         e_d_keys_decide(&q, E_D_KEY_NEXT, E_D_KEYS_READY), E_D_KEY_FULL);
 chk_int("a breakpoint key is still applied",
         e_d_keys_decide(&q, E_D_KEY_TOGGLE, E_D_KEYS_ANSWERING),
         E_D_KEY_NOW);
 e_d_keys_full_line(line, sizeof line, "gdb", E_D_KEY_NEXT);
 chk_str("the ninth key's sentence", line,
         " 8 debugger keys already wait for gdb: Step over was not kept");
}

static void the_queue_keeps_typed_order(void)
{
 E_D_KEYS q;
 E_D_KEY k;

 e_d_keys_reset(&q);
 e_d_keys_push(&q, E_D_KEY_STEP, NULL, NULL, 0);
 e_d_keys_push(&q, E_D_KEY_GOTO, "p.c", "/w", 12);
 e_d_keys_push(&q, E_D_KEY_RUN, NULL, NULL, 0);
 chk_int("three keys wait", e_d_keys_count(&q), 3);
 chk_int("pop 1", e_d_keys_pop(&q, &k), 1);
 chk_int("the first is Step", k.kind, E_D_KEY_STEP);
 chk_int("pop 2", e_d_keys_pop(&q, &k), 1);
 chk_int("the second is Go to cursor", k.kind, E_D_KEY_GOTO);
 chk_int("it keeps its line", k.line, 12);
 chk_str("it keeps its file", k.file, "p.c");
 chk_str("it keeps its folder", k.dirct, "/w");
 chk_int("pop 3", e_d_keys_pop(&q, &k), 1);
 chk_int("the third is Run", k.kind, E_D_KEY_RUN);
 chk_int("nothing is left", e_d_keys_pop(&q, &k), 0);
}

static void a_drop_names_what_it_forgets(void)
{
 E_D_KEYS q;
 char names[128];

 e_d_keys_reset(&q);
 chk_int("an empty drop", e_d_keys_drop(&q, names, sizeof names), 0);
 chk_str("it names nothing", names, "");
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 chk_int("two dropped", e_d_keys_drop(&q, names, sizeof names), 2);
 chk_str("both are named in typed order", names, "Step over, Step over");
 chk_int("the queue is empty after", e_d_keys_count(&q), 0);
 e_d_keys_push(&q, E_D_KEY_STEP, NULL, NULL, 0);
 e_d_keys_push(&q, E_D_KEY_FINISH, NULL, NULL, 0);
 chk_int("a name that does not fit is left out whole",
         e_d_keys_drop(&q, names, 14), 2);
 chk_str("the text is cut between names", names, "Trace into");
}

/* Pause: the program must stand, so the runs typed before it do not start; what he did to a list is still done. */
static void a_pause_takes_back_the_runs_and_leaves_the_edits(void)
{
 E_D_KEYS q;
 E_D_KEY k;
 char names[128] = "as it was";

 e_d_keys_reset(&q);
 e_d_keys_push_watch(&q, E_D_KEY_WATCH_ADD, 0, "", "n");
 chk_int("no run waits", e_d_keys_drop_motion(&q, names, sizeof names), 0);
 chk_str("the names of an earlier press stay", names, "as it was");
 e_d_keys_push(&q, E_D_KEY_STEP, NULL, NULL, 0);
 e_d_keys_push(&q, E_D_KEY_STACK, NULL, NULL, 0);
 e_d_keys_push(&q, E_D_KEY_RUN, NULL, NULL, 0);
 chk_int("two runs dropped", e_d_keys_drop_motion(&q, names, sizeof names), 2);
 chk_str("named in typed order", names, "Trace into, Run");
 chk_int("the others wait on", e_d_keys_count(&q), 2);
 e_d_keys_pop(&q, &k);
 chk_int("the watch first", k.kind, E_D_KEY_WATCH_ADD);
 chk_str("with its text", k.text, "n");
 e_d_keys_pop(&q, &k);
 chk_int("then the stack", k.kind, E_D_KEY_STACK);
}

static void the_tail_names_the_newest(void)
{
 E_D_KEYS q;
 char tail[64];

 e_d_keys_reset(&q);
 e_d_keys_tail(&q, tail, sizeof tail);
 chk_str("no key, no tail", tail, "");
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 e_d_keys_tail(&q, tail, sizeof tail);
 chk_str("one key", tail, "; kept: Step over");
 e_d_keys_push(&q, E_D_KEY_RUN, NULL, NULL, 0);
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 e_d_keys_tail(&q, tail, sizeof tail);
 chk_str("three keys: the newest and the count", tail,
         "; kept: Step over (+2)");
}

static void a_head_runs_when_the_debugger_lets_it(void)
{
 E_D_KEYS q;

 e_d_keys_reset(&q);
 chk_int("nothing waits, nothing runs",
         e_d_keys_head_ready(&q, E_D_KEYS_READY), 0);
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 chk_int("a motion key runs at a stop",
         e_d_keys_head_ready(&q, E_D_KEYS_READY), 1);
 chk_int("not while the debugger answers",
         e_d_keys_head_ready(&q, E_D_KEYS_ANSWERING), 0);
 chk_int("not while the program runs",
         e_d_keys_head_ready(&q, E_D_KEYS_RUNNING), 0);
 e_d_keys_reset(&q);
 e_d_keys_push(&q, E_D_KEY_WATCH_DELETE, NULL, NULL, 0);
 chk_int("a watch edit runs while the program runs",
         e_d_keys_head_ready(&q, E_D_KEYS_RUNNING), 1);
 chk_int("a watch edit does not run while the debugger answers",
         e_d_keys_head_ready(&q, E_D_KEYS_ANSWERING), 0);
}

static void a_line_put_above_moves_a_kept_goto(void)
{
 E_D_KEYS q;
 E_D_KEY k;

 e_d_keys_reset(&q);
 e_d_keys_push(&q, E_D_KEY_GOTO, "p.c", "/w", 12);
 e_d_keys_push(&q, E_D_KEY_GOTO, "other.c", "/w", 12);
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 e_d_keys_lines_moved(&q, "/w", "p.c", 0, 1);       /* a line put on top */
 e_d_keys_pop(&q, &k);
 chk_int("the kept line follows its code", k.line, 13);
 e_d_keys_pop(&q, &k);
 chk_int("another file's line stays", k.line, 12);
 e_d_keys_lines_moved(&q, NULL, "p.c", 20, 5);
 e_d_keys_push(&q, E_D_KEY_GOTO, "p.c", "/w", 7);
 e_d_keys_lines_moved(&q, NULL, "p.c", 20, 5);
 e_d_keys_pop(&q, &k);
 chk_int("a key with no object stays", k.kind, E_D_KEY_NEXT);
 e_d_keys_pop(&q, &k);
 chk_int("a line above the change stays", k.line, 7);
}

static void a_watch_key_keeps_its_place_and_words(void)
{
 E_D_KEYS q;
 E_D_KEY k;

 e_d_keys_reset(&q);
 chk_int("an empty queue has no head class", e_d_keys_head_class(&q), -1);
 e_d_keys_push_watch(&q, E_D_KEY_WATCH_EDIT, 2, "n", "n + 1");
 chk_int("the head is an edit", e_d_keys_head_class(&q),
         E_D_KEY_CLASS_EDIT);
 e_d_keys_push(&q, E_D_KEY_NEXT, NULL, NULL, 0);
 e_d_keys_pop(&q, &k);
 chk_int("the place", k.pos, 2);
 chk_str("the old expression", k.old, "n");
 chk_str("the typed expression", k.text, "n + 1");
 e_d_keys_pop(&q, &k);
 chk_int("a motion key carries no place", k.pos, 0);
 chk_str("... nor an expression", k.text, "");
}

static void a_parked_project_load_is_kept_and_handed_back(void)
{
 E_D_KEYS q;
 char **a, **b, **got;
 void *owner;
 int n;

 memset(&q, 0, sizeof q);
 chk_int("nothing is parked", e_d_keys_load_waits(&q), 0);
 chk_int("nothing to take", e_d_keys_take_load(&q, &owner, &got, &n), 0);
 a = malloc(2 * sizeof *a);
 a[0] = strdup("x");
 a[1] = strdup("y");
 e_d_keys_park_load(&q, &q, a, 2);
 chk_int("a load is parked", e_d_keys_load_waits(&q), 1);
 e_d_keys_reset(&q);
 chk_int("a new session does not drop it", e_d_keys_load_waits(&q), 1);
 b = malloc(sizeof *b);
 b[0] = strdup("z");
 e_d_keys_park_load(&q, &q, b, 1);           /* replaces, frees the first */
 chk_int("a later load takes the place", e_d_keys_take_load(&q, &owner, &got,
                                                            &n), 1);
 chk_int("it is the later one", n, 1);
 chk_str("with its expression", got[0], "z");
 chk_int("the owner comes back", owner == (void *)&q, 1);
 free(got[0]);
 free(got);
 chk_int("nothing is left", e_d_keys_load_waits(&q), 0);
}

static void every_kind_has_words(void)
{
 int kind;

 for (kind = 0; kind < E_D_KEY_KINDS; kind++)
  if (!e_d_key_name((E_D_KEY_KIND)kind)[0])
  {
   printf("FAIL: kind %d has no name\n", kind);
   fails++;
  }
}

int main(void)
{
 every_kind_has_words();
 every_kind_in_every_state();
 a_key_behind_a_waiting_key_waits();
 a_full_queue_says_so();
 the_queue_keeps_typed_order();
 a_drop_names_what_it_forgets();
 a_pause_takes_back_the_runs_and_leaves_the_edits();
 the_tail_names_the_newest();
 a_head_runs_when_the_debugger_lets_it();
 a_line_put_above_moves_a_kept_goto();
 a_watch_key_keeps_its_place_and_words();
 a_parked_project_load_is_kept_and_handed_back();
 if (fails)
 {
  printf("test_debkeys: %d failure(s)\n", fails);
  return(1);
 }
 printf("test_debkeys: ok\n");
 return(0);
}
