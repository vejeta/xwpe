/* we_paint.h -- the screen has one owner: who may draw, and when.
   Copyright (C) 2026 Juan Manuel Méndez Rey
   This is free software; see the file COPYING.

   Content drawn from outside the user's own keys (a build's output, the
   program's output, a stop, a reply, a language server's answer) is drawn
   only when no box owns the screen and a text window is on top.  What
   arrives while a box is up is kept here and drawn, once, when the editor
   is back in its key loop.  A box, a menu or a prefix tells the owner it
   has the screen through one call.  Display repaints of what is already
   on the screen (an expose, a resize) are the display's and are not
   gated.

   The owner is plain C: it knows the editor's desk only through the hooks
   of WpePaintDesk, so it can be tested on its own.

   The owner also holds the editor's one trace-line writer, and the flags
   every trace file is opened with: a trace that reaches the session's file
   size limit costs the line and never the editor, and a program the editor
   starts never inherits a descriptor of it.  A writer that keeps its file
   open (a language server's wire, a trace build's own lines) opens it with
   the same flags and writes under the same guard. */

#ifndef WE_PAINT_H
#define WE_PAINT_H

#include <fcntl.h>
#include <stdarg.h>

/* Distinct paints kept while a box is up; one more is refused, and the
   status row names it once the editor is back. */
#define WPE_PAINT_DEFER_MAX   16
/* Nested boxes; deeper is a bug, written to the trace. */
#define WPE_PAINT_DEPTH_MAX   32
/* Paints run by one replay: one that keeps asking for itself is a bug and
   must not hold the key loop. */
#define WPE_PAINT_REPLAY_MAX  (4 * WPE_PAINT_DEFER_MAX)

typedef void (*WpePaintReplay)(void *data);

typedef enum
{
 WPE_PAINT_NOW,          /* drawn at once */
 WPE_PAINT_DEFERRED,     /* kept; drawn when the editor is back */
 WPE_PAINT_REFUSED       /* the queue was full: named on the status row */
} WpePaintVerdict;

/* What wpe_paint_take_key is asked for when any key will do. */
#define WPE_PAINT_ANY_KEY     0

/* The keys a waiting box keeps (wpe_paint_keys_hold): where the queue
   starts, doubling, and its ceiling, the Wayland key queue's. */
#define WPE_PAINT_KEPT_START  64
#define WPE_PAINT_KEPT_MAX    65536

/* What a display's take of one thing typed says. */
#define WPE_TYPED_NONE        0   /* the display has nothing typed */
#define WPE_TYPED_KEY         1   /* a key press, a click or a pasted character */
#define WPE_TYPED_OTHER       2   /* something was taken that is no press (a wheel step, a release, half a sequence) */
#define WPE_TYPED_RESIZED     3   /* a new size was taken and applied */
#define WPE_TYPED_PASTE_END   4   /* the end of a bracketed paste was taken */
#define WPE_TYPED_WHEEL       5   /* a wheel step was taken; the key is its scroll code (no press: a hold drops it, the key loop's turn keeps it) */

/* The states e_u_paste_given_back and the desk's paste_back take. */
#define WPE_PASTE_BACK_TYPED    0   /* the key given back was typed */
#define WPE_PASTE_BACK_PASTED   1   /* the key given back was pasted */
#define WPE_PASTE_BACK_DECODER  2   /* nothing kept is left: the decoder's own state */
#define WPE_PASTE_BACK_END      3   /* the kept paste ends here */

/* One thing the user did, as a display's reader gave it. */
typedef struct WpeTypedKey
{
 int key;                         /* the code, not folded for any reader */
 int mouse_x, mouse_y, mouse_k;   /* the click's place, for a click */
 unsigned char pasted;            /* it came inside a paste */
 unsigned char paste_end;         /* no key: the paste that was kept ends here */
} WpeTypedKey;

/* What the owner needs to know of the editor, given once at start. */
typedef struct
{
 int  (*text_on_top)(void);         /* a text window is on top of the desk */
 int  (*read_key)(void);            /* the display's key reader */
 void (*box_opens)(void);           /* a box takes the screen */
 void (*say_lost)(const char *what);   /* a refused paint, said on the status row */
 int  (*take_key)(int want);        /* the display's key taken without waiting */
 unsigned long (*top_count)(void);  /* how often what is on top has changed */
 /* A question is read: the display lets what the editor sent finish, then
    drops every key and click typed before (set *pasted when a paste went)
    and says how many presses went. */
 int  (*settle_and_drop)(const char *what, int *pasted);
 int  (*paste_streaming)(void);     /* a paste is still arriving */
 /* The keys read now answer the question @what, which ignored @dropped
    presses and, when @pasted is set, pasted text. */
 void (*question_begins)(const char *what, int dropped, int pasted);
 void (*question_ends)(void);
 /* One blocking read that serves nothing and draws nothing, for a wait while
    the screen is handed to a command (NULL where no display waits so). */
 int  (*handed_key)(void);
 /* Take a size the display only noted (a window system's configure); 1 when
    the desk was laid out for it, 0 for none or none to take (the terminal's
    decoder takes its size inside every read). */
 int  (*take_resize)(void);
 /* The display's own refresh: what the editor drew is sent to the screen.
    Every content flush of the editor (e_refresh) goes through the owner
    and ends here. */
 int  (*flush)(void);
 /* The key reader of a list window (the project list, the window list): a
    window of its own that reads the style's window and program keys.  A list
    that belongs to a box (the field history dropdown) reads as the box does.
    NULL where the display has none; the box's reader then serves. */
 int  (*read_window_key)(void);
 /* A waiting box keeps what was typed before it: the display lets what the
    editor sent finish (and a test may stop the editor here, once, by the
    name @what), and nothing is dropped. */
 void (*settle_typed)(const char *what);
 /* The next thing typed, without waiting, as a WPE_TYPED_* kind; for a key
    *out is filled (the code, whether it was a character, a click's place,
    whether it came inside a paste). */
 int  (*typed_take)(struct WpeTypedKey *out);
 /* A kept paste is given back: WPE_PASTE_BACK_* says which state the readers
    of the paste flag see, or that the paste's end is reached.  Returns
    WPE_PASTE_END when a reader asked for the end as a key, else 0. */
 int  (*paste_back)(int state);
 /* Keys typed before a wait that the ceiling refused, said once on the
    status row. */
 void (*say_keys_lost)(int count);
 /* The key a box reads: what a display reported, folded as every box's key
    is (a key the style binds to nothing is the key it stands for). */
 int  (*fold_box_key)(int raw);
} WpePaintDesk;

/* How a loop that owns the screen without a box reads. */
typedef enum
{
 WPE_LOOP_READ_TAKE,    /* only a key already typed (take_key) */
 WPE_LOOP_READ_HANDED   /* one blocking read, nothing served or drawn */
} WpeLoopRead;

/* A loop that owns the screen without a box: a program's run, a scrollbar
   drag, the wait after a command, the User Screen. */
typedef struct WpeLoop
{
 const char *what;               /* the trace's name */
 void (*resized)(void *self);    /* after the desk was laid out for a new
                                    size: draw what the loop owns, recompute
                                    what it kept; NULL for none */
 void *self;
} WpeLoop;

/* One question put to the user; a new question is a new WpeAsk, made with
   WPE_ASK.  Only we_paint.c writes its fields.  The struct is tagged so a
   box that serves a question and a place to type can carry a pointer to one
   without including this header. */
typedef struct WpeAsk
{
 const char *what;     /* names it in the trace and in a test's dump */
 int shown;            /* its first read has settled and dropped */
 int dropped;          /* key and button presses it ignored */
 int pasted;           /* pasted text it ignored */
 int series;           /* one of a series the user answers on purpose: it
                          keeps what was typed before it (WPE_ASK_SERIES) */
} WpeAsk;
#define WPE_ASK(what) { (what), 0, 0, 0, 0 }
/* The box of a series the user answers on purpose, as a field is typed in:
   each "Replace this occurrence?" of a Find/Replace.  The keys typed ahead
   are the answers to the boxes that follow, so none is dropped. */
#define WPE_ASK_SERIES(what) { (what), 0, 0, 0, 1 }

void wpe_paint_desk_set(const WpePaintDesk *desk);

int  wpe_paint_idle(void);
void wpe_paint_trace_say(const char *line);
void wpe_ui_trace(const char *fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 1, 2)))
#endif
    ;
/* The editor's one trace-line writer, and how a trace file is opened: the
   caller says O_WRONLY, and these say that the line goes at the end of what
   is there, that the file is made when it is not there, and that a program
   the editor starts never inherits the descriptor.  Spelled once here, so the
   writer of one line and a writer that keeps its file open (a language
   server's wire, a trace build's own lines) cannot drift apart; a kept file
   is written under the same size guard as one line is.  @path is the name a
   trace variable holds; NULL or "" means no trace at all, so a caller hands
   the variable over as it read it. */
#define WPE_TRACE_OPEN_AT_END (O_APPEND | O_CREAT | O_CLOEXEC)
/* The bits a new trace file is asked to be, before the umask takes its share:
   a file of the user who traced the run, and of nobody else. */
#define WPE_TRACE_FILE_MODE 0666
void wpe_trace_vline(const char *path, const char *fmt, va_list ap);
void wpe_paint_modal_enter(const char *what);
void wpe_paint_modal_leave(void);
int  wpe_paint_modal_depth(void);
int  wpe_paint_modal_getch(void);
int  wpe_paint_window_getch(void);
int  wpe_paint_letter_getch(void);
int  wpe_paint_ask_settle(WpeAsk *ask);
void wpe_paint_ask_again(WpeAsk *ask);
int  wpe_paint_ask_key(WpeAsk *ask);
int  wpe_paint_box_key(WpeAsk *ask);
int  wpe_paint_ask_dropped(const WpeAsk *ask);
int  wpe_paint_ask_pasted(const WpeAsk *ask);
int  wpe_paint_ask_shown(const WpeAsk *ask);
int  wpe_paint_take_key(int want);
/* A hold a test lifts through a fifo the loop watches; @released runs from the loop (test only). */
int  wpe_paint_hold_watch(const char *what, void (*released)(void));
/* A waiting box keeps what was typed before it and gives it back. */
void wpe_paint_keys_hold(const char *what);
int  wpe_paint_keys_wait_key(void);
int  wpe_paint_keys_release(const char *what);
int  wpe_paint_keys_next(WpeTypedKey *out);
int  wpe_paint_keys_kept(void);
void wpe_paint_loop_enter(const WpeLoop *loop);
void wpe_paint_loop_leave(const WpeLoop *loop);
int  wpe_paint_loop_resized(const WpeLoop *loop);
int  wpe_paint_loop_may_take_resize(void);
int  wpe_paint_loop_key(const WpeLoop *loop, WpeLoopRead how);
int  wpe_paint_loop_user_key(const WpeLoop *loop, WpeLoopRead how);

WpePaintVerdict wpe_paint_request(WpePaintReplay fn, void *data,
                                  const char *what);
/* Work that reads keys (a box, a tooltip, a menu): ask for the key loop's
   turn.  Never runs @fn in the caller. */
WpePaintVerdict wpe_paint_at_turn(WpePaintReplay fn, void *data,
                                  const char *what);
/* The key loop's turn: draw what waited and run the work asked for the turn.
   Called from e_eingabe only, between two keys. */
void wpe_paint_turn(void);
/* A display reader's wait: note what it has seen before, ask after. */
typedef struct
{
 unsigned long top;     /* how often what is on top had changed */
 unsigned long turns;   /* the requests for the turn the last turn had seen */
} WpeWaitMark;
WpeWaitMark wpe_paint_wait_begin(void);
int  wpe_paint_wait_notice(const WpeWaitMark *before);   /* 0 or WPE_TOP_CHANGED */
/* How many boxes took the screen inside a callback, and inside a paint
   replay (the trace names each); a test holds that none did. */
int  wpe_paint_modal_under_callback_count(void);
int  wpe_paint_modal_under_replay_count(void);
int  wpe_paint_in_callback(void);

/* For code reached from the user's key, from a callback and from a replay:
   the owner decides now or later (see wpe_paint_show in we_paint.c). */
WpePaintVerdict wpe_paint_show(WpePaintReplay fn, void *data,
                               const char *what);
/* The one flush of the editor's content; e_refresh() expands to it. */
int  wpe_paint_flush(void);
/* The layout walk and a box's own drawing say when they draw (on non-zero)
   and when they stop; the cells they write are not strays. */
void wpe_paint_owner_draws(int on);
/* The loop's own work that is no callback (a finished write, a stall said)
   says when it runs (on non-zero) and when it ends. */
void wpe_paint_loop_work(int on);
/* The layout says a box's slot is drawn on the screen (drawn non-zero) or
   hidden or gone (zero); @slot is the depth the box took. */
void wpe_paint_slot_drawn(int slot, int drawn);
/* How many callbacks drew under a drawn box so far (the trace names each). */
int  wpe_paint_stray_count(void);

void wpe_paint_chrome_suppress(int on);
int  wpe_paint_chrome_suppressed(void);

#endif /* WE_PAINT_H */
