/* we_debkeys.c -- the debugger keys typed while the debugger answers.

   What a key gets in each state of the session, and the queue of the keys
   that wait.  See we_debkeys.h.  Pure: it knows no editor, window or
   debugger, so a unit test links it alone (tests/test_debkeys.c). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_debkeys.h"
#include "we_fmt.h"

/* One row per kind: its words, what it does, and whether it carries a line. */
typedef struct
{
 const char *name;
 E_D_KEY_CLASS class;
 int has_line;
} E_D_KEY_ROW;

static const E_D_KEY_ROW e_d_key_rows[E_D_KEY_KINDS] =
{
 /* E_D_KEY_STEP         */ { "Trace into",             E_D_KEY_CLASS_MOTION, 0 },
 /* E_D_KEY_NEXT         */ { "Step over",              E_D_KEY_CLASS_MOTION, 0 },
 /* E_D_KEY_RUN          */ { "Run",                    E_D_KEY_CLASS_MOTION, 0 },
 /* E_D_KEY_FINISH       */ { "Finish function",        E_D_KEY_CLASS_MOTION, 0 },
 /* E_D_KEY_GOTO         */ { "Go to cursor",           E_D_KEY_CLASS_MOTION, 1 },
 /* E_D_KEY_TOGGLE       */ { "Toggle breakpoint",      E_D_KEY_CLASS_LIST,   0 },
 /* E_D_KEY_BRK_CLEAR    */ { "Remove all breakpoints", E_D_KEY_CLASS_LIST,   0 },
 /* E_D_KEY_WATCH_ADD    */ { "Make watch",             E_D_KEY_CLASS_EDIT,   0 },
 /* E_D_KEY_WATCH_EDIT   */ { "Edit watch",             E_D_KEY_CLASS_EDIT,   0 },
 /* E_D_KEY_WATCH_DELETE */ { "Delete watch",           E_D_KEY_CLASS_EDIT,   0 },
 /* E_D_KEY_WATCH_CLEAR  */ { "Remove all watches",     E_D_KEY_CLASS_EDIT,   0 },
 /* E_D_KEY_FRAME        */ { "Follow frame",           E_D_KEY_CLASS_ASK,    0 },
 /* E_D_KEY_STACK        */ { "Show stack",             E_D_KEY_CLASS_ASK,    0 },
};

/* The table has one row per kind: a kind added to the enum without a row
   fails the build here. */
typedef char e_d_key_rows_cover_the_kinds
 [(sizeof(e_d_key_rows) / sizeof(e_d_key_rows[0]) == E_D_KEY_KINDS) ? 1 : -1];

#define E_D_KEY_LIST_SEP ", "

const char *e_d_key_name(E_D_KEY_KIND kind)
{
 if ((int)kind < 0 || (int)kind >= E_D_KEY_KINDS)
  return("key");
 return(e_d_key_rows[kind].name);
}

E_D_KEY_CLASS e_d_key_class(E_D_KEY_KIND kind)
{
 if ((int)kind < 0 || (int)kind >= E_D_KEY_KINDS)
  return(E_D_KEY_CLASS_MOTION);
 return(e_d_key_rows[kind].class);
}

void e_d_keys_reset(E_D_KEYS *q)
{
 q->n = 0;
}

int e_d_keys_count(const E_D_KEYS *q)
{
 return(q->n);
}

/**
 * keys_state_is_stuck - Is the debugger left on an answer given up on or on
 * a prompt nobody speaks, so that a kept key could wait for ever?
 */
static int keys_state_is_stuck(E_D_KEYS_STATE state)
{
 return(state == E_D_KEYS_RESYNC || state == E_D_KEYS_STRANDED);
}

/**
 * keys_decide_running - The verdict while the program runs.
 * A watch edit is applied (the list changes at once, the values come at the
 * next stop); a key that needs the program stopped, or the debugger, is
 * refused as running.
 */
static E_D_KEY_VERDICT keys_decide_running(E_D_KEY_CLASS class)
{
 if (class == E_D_KEY_CLASS_EDIT)
  return(E_D_KEY_NOW);
 return(E_D_KEY_AS_RUNNING);
}

/**
 * keys_decide_sync - The verdict while gdb is told of a breakpoint change:
 * the program runs for the user, so the running rule applies.
 */
static E_D_KEY_VERDICT keys_decide_sync(E_D_KEY_CLASS class)
{
 return(keys_decide_running(class));
}

/**
 * keys_decide_queued - The verdict for a key that cannot be applied now but
 * can wait: kept, or said not kept when the queue is full.
 */
static E_D_KEY_VERDICT keys_decide_queued(const E_D_KEYS *q)
{
 if (q->n >= E_D_KEYS_MAX)
  return(E_D_KEY_FULL);
 return(E_D_KEY_KEPT);
}

E_D_KEY_VERDICT e_d_keys_decide(const E_D_KEYS *q, E_D_KEY_KIND kind,
                                E_D_KEYS_STATE state)
{
 E_D_KEY_CLASS class = e_d_key_class(kind);

 if (class == E_D_KEY_CLASS_LIST)
  return(E_D_KEY_NOW);                   /* the route tells the debugger */
 if (keys_state_is_stuck(state))
  return(E_D_KEY_BUSY);
 if (state == E_D_KEYS_RUNNING)
  return(keys_decide_running(class));
 if (state == E_D_KEYS_SYNC)
  return(keys_decide_sync(class));
 if (state == E_D_KEYS_ANSWERING)
  return(keys_decide_queued(q));
 if (q->n > 0)
  return(keys_decide_queued(q));         /* order: behind the keys that wait */
 return(E_D_KEY_NOW);
}

int e_d_keys_head_ready(const E_D_KEYS *q, E_D_KEYS_STATE state)
{
 E_D_KEY_CLASS class;

 if (q->n == 0)
  return(0);
 class = e_d_key_class(q->q[0].kind);
 if (state == E_D_KEYS_READY)
  return(1);
 if (state == E_D_KEYS_RUNNING || state == E_D_KEYS_SYNC)
  return(class == E_D_KEY_CLASS_EDIT);
 return(0);
}

int e_d_keys_push(E_D_KEYS *q, E_D_KEY_KIND kind, const char *file,
                  const char *dirct, int line)
{
 E_D_KEY *k;

 if (q->n >= E_D_KEYS_MAX)
  return(0);
 k = &q->q[q->n++];
 k->kind = kind;
 k->line = line;
 if (WPE_FMT_WHOLE(k->file, "%s", file ? file : "") != WPE_FMT_OK)
  k->file[0] = '\0';        /* a name that does not fit names no file */
 if (WPE_FMT_WHOLE(k->dirct, "%s", dirct ? dirct : "") != WPE_FMT_OK)
  k->dirct[0] = '\0';
 k->pos = 0;
 k->old[0] = '\0';
 k->text[0] = '\0';
 return(1);
}

int e_d_keys_push_watch(E_D_KEYS *q, E_D_KEY_KIND kind, int pos,
                        const char *old, const char *text)
{
 E_D_KEY *k;

 if (!e_d_keys_push(q, kind, NULL, NULL, 0))
  return(0);
 k = &q->q[q->n - 1];
 k->pos = pos;
 if (WPE_FMT_WHOLE(k->old, "%s", old ? old : "") != WPE_FMT_OK)
  k->old[0] = '\0';        /* an expression that does not fit names no watch */
 if (WPE_FMT_WHOLE(k->text, "%s", text ? text : "") != WPE_FMT_OK)
  k->text[0] = '\0';
 return(1);
}

int e_d_keys_head_class(const E_D_KEYS *q)
{
 if (q->n == 0)
  return(-1);
 return((int)e_d_key_class(q->q[0].kind));
}

/**
 * keys_load_free - Give back a parked load's expressions.
 */
static void keys_load_free(E_D_KEYS_LOAD *load)
{
 int i;

 for (i = 0; i < load->n; i++)
  free(load->exprs[i]);
 free(load->exprs);
 load->exprs = NULL;
 load->n = 0;
 load->parked = 0;
}

void e_d_keys_park_load(E_D_KEYS *q, void *owner, char **exprs, int n)
{
 if (q->load.parked)
  keys_load_free(&q->load);
 q->load.parked = 1;
 q->load.owner = owner;
 q->load.exprs = exprs;
 q->load.n = n;
}

int e_d_keys_load_waits(const E_D_KEYS *q)
{
 return(q->load.parked);
}

int e_d_keys_take_load(E_D_KEYS *q, void **owner, char ***exprs, int *n)
{
 if (!q->load.parked)
  return(0);
 *owner = q->load.owner;
 *exprs = q->load.exprs;
 *n = q->load.n;
 q->load.parked = 0;
 q->load.exprs = NULL;
 q->load.n = 0;
 return(1);
}

int e_d_keys_pop(E_D_KEYS *q, E_D_KEY *out)
{
 int i;

 if (q->n == 0)
  return(0);
 *out = q->q[0];
 for (i = 1; i < q->n; i++)
  q->q[i - 1] = q->q[i];
 q->n--;
 return(1);
}

int e_d_keys_drop(E_D_KEYS *q, char *out, size_t n)
{
 WpeFmtText text;
 int i, dropped = q->n;

 if (n == 0)
 {
  q->n = 0;
  return(dropped);
 }
 wpe_fmt_begin_block(&text, out, n);
 for (i = 0; i < q->n; i++)
  if (!wpe_fmt_add_block(&text, "%s%s", i > 0 ? E_D_KEY_LIST_SEP : "",
                         e_d_key_name(q->q[i].kind)))
   break;                     /* a name that does not fit is left out whole */
 q->n = 0;
 return(dropped);
}

int e_d_keys_drop_motion(E_D_KEYS *q, char *out, size_t n)
{
 E_D_KEYS motions;
 int i, kept = 0;

 motions.n = 0;
 for (i = 0; i < q->n; i++)
  if (e_d_key_class(q->q[i].kind) == E_D_KEY_CLASS_MOTION)
   motions.q[motions.n++] = q->q[i];
  else
   q->q[kept++] = q->q[i];
 q->n = kept;
 if (motions.n == 0)
  return(0);
 return(e_d_keys_drop(&motions, out, n));
}

void e_d_keys_tail(const E_D_KEYS *q, char *out, size_t n)
{
 WpeFmtText text;

 if (n == 0)
  return;
 wpe_fmt_begin_shown(&text, out, n);
 if (q->n == 0)
  return;
 wpe_fmt_add(&text, E_D_KEYS_KEPT_TAIL_FMT,
             e_d_key_name(q->q[q->n - 1].kind));
 if (q->n > 1)
  wpe_fmt_add(&text, E_D_KEYS_KEPT_MORE_FMT, q->n - 1);
}

void e_d_keys_full_line(char *out, size_t n, const char *name,
                        E_D_KEY_KIND kind)
{
 wpe_fmt_shown(out, n, E_D_KEYS_FULL_FMT, E_D_KEYS_MAX, name,
               e_d_key_name(kind));
}

/**
 * keys_same_file - Does key @k carry a line of @file (in @dirct, when given)?
 */
static int keys_same_file(const E_D_KEY *k, const char *dirct,
                          const char *file)
{
 if (!e_d_key_rows[k->kind].has_line)
  return(0);
 if (strcmp(k->file, file))
  return(0);
 return(dirct == NULL || !strcmp(k->dirct, dirct));
}

void e_d_keys_lines_moved(E_D_KEYS *q, const char *dirct, const char *file,
                          int from_row, int delta)
{
 int i;

 for (i = 0; i < q->n; i++)
 {
  if (!keys_same_file(&q->q[i], dirct, file))
   continue;
  if (q->q[i].line - 1 >= from_row)
   q->q[i].line += delta;
  if (q->q[i].line < 1)
   q->q[i].line = 1;
 }
}
