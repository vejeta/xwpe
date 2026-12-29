#ifndef WPE_DEBKEYS_H
#define WPE_DEBKEYS_H

/* The debugger keys typed while the debugger answers.

   While gdb (or pdb, jdb, a68g, an adapter) answers the questions of a stop,
   the user keeps typing.  This file decides what each key gets in each state
   of the session and keeps the keys that wait: in typed order, at most
   E_D_KEYS_MAX of them, each with the object it was typed on.  It names a key
   in the sentences the user reads (the waiting line's tail, a key dropped,
   the key that did not fit).

   A key is applied once, in typed order, when the debugger is ready, or the
   status row says in a sentence that names it why it was not.  No function
   here drops a key without handing back its name.

   Plain C: no curses, no X11, no Wayland, no editor header. */

#include <stddef.h>

#include "we_path.h"

/* The debugger keys, one row of the table each. */
typedef enum
{
 E_D_KEY_STEP,           /* F7, Trace into */
 E_D_KEY_NEXT,           /* F8, Step over */
 E_D_KEY_RUN,            /* Ctrl-G R, Run or Continue */
 E_D_KEY_FINISH,         /* Ctrl-G F, Finish function */
 E_D_KEY_GOTO,           /* Ctrl-G U or F4, Go to cursor */
 E_D_KEY_TOGGLE,         /* Ctrl-G B, Toggle breakpoint */
 E_D_KEY_BRK_CLEAR,      /* Ctrl-G M, Remove all breakpoints */
 E_D_KEY_WATCH_ADD,      /* Ctrl-G W, Make watch */
 E_D_KEY_WATCH_EDIT,     /* Enter in Watches, Edit watch */
 E_D_KEY_WATCH_DELETE,   /* Del in Watches, Delete watch */
 E_D_KEY_WATCH_CLEAR,    /* Ctrl-G A, Remove all watches */
 E_D_KEY_FRAME,          /* Enter in Stack, follow a frame */
 E_D_KEY_STACK,          /* Ctrl-G K, Show stack */
 E_D_KEY_KINDS
} E_D_KEY_KIND;

/* What a key does to the session: MOTION runs the program, EDIT changes the
   watch list, ASK asks the debugger something, LIST changes the editor's own
   breakpoint list at the key and the route tells the debugger. */
typedef enum
{
 E_D_KEY_CLASS_MOTION,
 E_D_KEY_CLASS_EDIT,
 E_D_KEY_CLASS_ASK,
 E_D_KEY_CLASS_LIST
} E_D_KEY_CLASS;

/* What the debugger is doing when a key is typed. */
typedef enum
{
 E_D_KEYS_READY,        /* at a stop, nothing asked */
 E_D_KEYS_ANSWERING,    /* the answers of a stop are read, or its drawing waits */
 E_D_KEYS_SYNC,         /* gdb is told of a breakpoint change: the program
                           runs for the user */
 E_D_KEYS_RESYNC,       /* an answer given up on is still dropped */
 E_D_KEYS_STRANDED,     /* a prompt nobody speaks */
 E_D_KEYS_RUNNING,      /* the program runs */
 E_D_KEYS_STATES
} E_D_KEYS_STATE;

/* What the key gets. */
typedef enum
{
 E_D_KEY_NOW,           /* applied at once, by the caller */
 E_D_KEY_KEPT,          /* kept, applied when the debugger is ready */
 E_D_KEY_AS_RUNNING,    /* refused as while the program runs */
 E_D_KEY_BUSY,          /* refused with the engine's own sentence */
 E_D_KEY_FULL           /* the queue is full: said, not kept */
} E_D_KEY_VERDICT;

/* How many keys wait for one answer. */
#define E_D_KEYS_MAX 8

/* How long a watch expression a kept key carries (the box takes 128). */
#define E_D_KEY_TEXT_MAX 256

/* The object a key was typed on: the file, folder and line of a Go to
   cursor; the place in the watch list, the expression it held and the one
   typed for a watch key.  Keys with no object leave it empty. */
typedef struct
{
 E_D_KEY_KIND kind;
 int line;
 char file[WPE_PATH_SIZE];
 char dirct[WPE_PATH_SIZE];
 int pos;                         /* a watch key: its place in the list */
 char old[E_D_KEY_TEXT_MAX];      /* ... the expression it had there */
 char text[E_D_KEY_TEXT_MAX];     /* ... the expression typed for it */
} E_D_KEY;

/* The watches of a project opened while the answers of a stop still read the
   list: they wait here, owned by the queue, until nothing reads it. */
typedef struct
{
 int parked;
 void *owner;                     /* whoever opened it: handed back */
 char **exprs;                    /* malloc'd array of malloc'd strings */
 int n;
} E_D_KEYS_LOAD;

typedef struct
{
 E_D_KEY q[E_D_KEYS_MAX];
 int n;
 E_D_KEYS_LOAD load;
} E_D_KEYS;

/* The sentences, as constants so a test can name them. */
#define E_D_KEYS_FULL_FMT \
 " %d debugger keys already wait for %s: %s was not kept"
#define E_D_KEYS_KEPT_TAIL_FMT "; kept: %s"
#define E_D_KEYS_KEPT_MORE_FMT " (+%d)"
#define E_D_KEYS_NOT_APPLIED_LEAD "; not applied: "
#define E_D_KEYS_NOT_APPLIED_SAID " Not applied: "

/* Why the kept keys were dropped. */
typedef enum
{
 E_D_KEYS_DROP_CANCEL,      /* the user gave the wait up (Esc, Ctrl-C) */
 E_D_KEYS_DROP_FAILED,      /* a chain failed or the stop could not be drawn */
 E_D_KEYS_DROP_END          /* the session ended */
} E_D_KEYS_DROP_WHY;

/**
 * e_d_key_name - The words the user reads for @kind ("Step over").
 */
const char *e_d_key_name(E_D_KEY_KIND kind);

/**
 * e_d_key_class - What @kind does to the session.
 */
E_D_KEY_CLASS e_d_key_class(E_D_KEY_KIND kind);

/**
 * e_d_keys_reset - Empty the queue (a session begins).
 */
void e_d_keys_reset(E_D_KEYS *q);

/**
 * e_d_keys_count - How many keys wait.
 */
int e_d_keys_count(const E_D_KEYS *q);

/**
 * e_d_keys_decide - What a key of @kind gets in @state.
 * @q: the queue; @kind, @state: the key and the debugger's state.
 *
 * A LIST key is applied at the key in every state.  A key that waits keeps
 * order: while any key waits, a key typed at a stop waits behind it.  While
 * the program runs a motion or ask key is refused as running and a watch
 * edit is applied.  A resync or a stranded prompt refuses every queued key.
 * A full queue says the key was not kept.
 */
E_D_KEY_VERDICT e_d_keys_decide(const E_D_KEYS *q, E_D_KEY_KIND kind,
                                E_D_KEYS_STATE state);

/**
 * e_d_keys_head_ready - May the oldest kept key run now?
 * @q, @state: as above.
 *
 * A motion or ask key runs at a stop (READY).  A watch edit runs as soon as
 * nothing answers, also while the program runs.  Nothing runs while the
 * debugger answers.
 * Return: 1 when the head may run.
 */
int e_d_keys_head_ready(const E_D_KEYS *q, E_D_KEYS_STATE state);

/**
 * e_d_keys_push - Keep a key.
 * @file, @dirct, @line: its object, or NULL, NULL, 0.
 * Return: 1, or 0 when the queue is full.
 */
int e_d_keys_push(E_D_KEYS *q, E_D_KEY_KIND kind, const char *file,
                  const char *dirct, int line);

/**
 * e_d_keys_push_watch - Keep a watch key with its place in the list and its
 * expressions.
 * @pos: the place the key was typed on; @old: the expression it held there
 * (empty for Make watch); @text: the one typed (empty for a delete).
 * Return: 1, or 0 when the queue is full.
 */
int e_d_keys_push_watch(E_D_KEYS *q, E_D_KEY_KIND kind, int pos,
                        const char *old, const char *text);

/**
 * e_d_keys_head_class - What the oldest kept key does, or -1 when none waits.
 */
int e_d_keys_head_class(const E_D_KEYS *q);

/**
 * e_d_keys_park_load - Keep the watches of a project until nothing reads the
 * watch list.  A load already parked is given back and replaced.
 * @owner: handed back by e_d_keys_take_load; @exprs: a malloc'd array of
 * @n malloc'd strings, taken over.
 */
void e_d_keys_park_load(E_D_KEYS *q, void *owner, char **exprs, int n);

/**
 * e_d_keys_load_waits - Is a project's watch list parked?
 */
int e_d_keys_load_waits(const E_D_KEYS *q);

/**
 * e_d_keys_take_load - Hand over the parked project watches.
 * Return: 1 when there were some (the caller owns them now), else 0.
 */
int e_d_keys_take_load(E_D_KEYS *q, void **owner, char ***exprs, int *n);

/**
 * e_d_keys_pop - Take the oldest key out.
 * @out: receives it.
 * Return: 1, or 0 when none waits.
 */
int e_d_keys_pop(E_D_KEYS *q, E_D_KEY *out);

/**
 * e_d_keys_drop - Forget every kept key, and name them.
 * @out, @n: receive their names in typed order, joined by ", ".
 * Return: how many were dropped.  The text is empty when none.
 */
int e_d_keys_drop(E_D_KEYS *q, char *out, size_t n);

/**
 * e_d_keys_drop_motion - Pause: forget the kept keys that would run the
 * program on, and name them.  The user finds it standing; his changes to a
 * list and the windows he asked for are still done.
 * @out, @n: receive the names as in e_d_keys_drop; left alone when no such
 * key waits.
 * Return: how many were dropped.
 */
int e_d_keys_drop_motion(E_D_KEYS *q, char *out, size_t n);

/**
 * e_d_keys_tail - The end of the waiting line: "; kept: Step over (+1)".
 * @out, @n: where it goes; empty when no key waits.
 *
 * The newest key is named, the others are counted.
 */
void e_d_keys_tail(const E_D_KEYS *q, char *out, size_t n);

/**
 * e_d_keys_full_line - The sentence for a key that does not fit.
 * @name: the debugger as the waiting line names it.
 */
void e_d_keys_full_line(char *out, size_t n, const char *name,
                        E_D_KEY_KIND kind);

/**
 * e_d_keys_lines_moved - Lines were inserted or removed in @file: keys that
 * carry a line of it follow their code.
 * @from_row: the first row (0-based) that moves; @delta: lines added, or
 * minus lines removed.
 *
 * A Go to cursor kept while a line is put above it runs to the line the
 * cursor was on, not to the line number it had.  @dirct may be NULL: the
 * file name alone then names the file.
 */
void e_d_keys_lines_moved(E_D_KEYS *q, const char *dirct, const char *file,
                          int from_row, int delta);

#endif
