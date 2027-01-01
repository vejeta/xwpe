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
   of WpePaintDesk, so it can be tested on its own. */

#ifndef WE_PAINT_H
#define WE_PAINT_H

#include <stddef.h>
#include <stdint.h>
#include "we_click.h"      /* when a kept click was made */

/* Distinct paints kept while a box is up; one more is refused, and the
   status row names it once the editor is back. */
#define WPE_PAINT_DEFER_MAX   16
/* How the trace and the status row name the debugger's paints, and the
   entries of the test fault paint-refuse:N@entry that choose which kept paint
   is refused (1 or none: any, so a test need not know how many others are
   kept before it). */
#define WPE_PAINT_WHAT_STOP   "the program's stop"
#define WPE_PAINT_WHAT_END    "the debugger's end"
#define WPE_PAINT_REFUSE_ANY  1
#define WPE_PAINT_REFUSE_STOP 2
#define WPE_PAINT_REFUSE_END  3
/* Nested boxes; deeper is a bug, written to the trace. */
#define WPE_PAINT_DEPTH_MAX   32
/* Paints run by one replay: one that keeps asking for itself is a bug and
   must not hold the key loop. */
#define WPE_PAINT_REPLAY_MAX  (4 * WPE_PAINT_DEFER_MAX)
/* Notices kept for the key loop's turn, and the bytes of one.  The store is
   static: the box that reports a lack of memory is its first user, so it may
   not need memory itself.  A notice past the store is counted and the count
   is said, so nothing is lost silently. */
#define WPE_PAINT_NOTICE_MAX  8
#define WPE_PAINT_NOTICE_TEXT 512   /* a notice of e_message may name a path or two */
/* Milliseconds with nothing typed after which a kept notice may open its box.
   A notice is a box the user did not ask for, and a box drops what was typed
   before it and swallows every key that is not its answer, so the notice
   waits for a pause in the typing: the turn runs between any two keys, and a
   burst the user is in the middle of stays theirs.  The pause is measured on
   the loop's own clock and its timer, never by sleeping. */
#define WPE_PAINT_NOTICE_QUIET_MS 250
/* The kind of the line that says how many notices the store refused: it is
   the owner's own text, and its box is the plain notice box. */
#define WPE_PAINT_NOTICE_COUNT 0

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
 int mouse_b;                     /* the buttons down at it (struct mouse b) */
 EClickWhen click_when;           /* when it was pressed (struct mouse when) */
 unsigned char pasted;            /* it came inside a paste */
 unsigned char paste_end;         /* no key: the paste that was kept ends here */
 unsigned char for_question;      /* typed to the open question: its reader takes it, not his window's */
 unsigned char for_text;          /* a letter for his file alone: no box that comes in between reads it */
 void *window;                    /* the window a question kept it for (an opaque FENSTER), NULL
                                     for any: the window he was in is the one that gets it */
 unsigned char window_gone;       /* that window ended after the key was kept (wpe_paint_window_closing) */
 unsigned long hold;              /* the hold of the key when it was taken (key_hold), 0 for none:
                                     it travels with the key, so a repeat read after its release
                                     is still a repeat */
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
 /* A notice the key loop's turn shows: the text kept and the kind its keeper
    gave, which is what its box answers.  Called from the turn only, so the
    box it opens is the box the user's own key would have opened. */
 void (*show_notice)(const char *text, int kind);
 /* The window on top (NULL on the empty desk): the owner only compares it, to
    tell a panel's loop whether its window is still the one in front. */
 const void *(*top_window)(void);
 /* How often the screen has taken a new size: a panel's read that served work
    while the size changed tells its reader to lay itself out again. */
 unsigned long (*layout_serial)(void);
 /* typed_take for a look at the keys of a running work: the display answers
    its window's repaint and resize events first, and leaves a half arrived
    key with its decoder.  NULL: typed_take serves. */
 int  (*typed_look)(struct WpeTypedKey *out);
 /* A key was given to a window's loop to act on (a panel, a list, the data
    window): the line kept until a key is read gives way.  The text window's
    loop does the same itself; a box's key is not one of these. */
 void (*key_to_window)(void);
 /* Does the display get a key within @ms milliseconds?  Polls the input
    descriptor, never sleeps.  NULL where the display tells a held key by its
    release; then a held key is not told here. */
 int (*wait_input)(int ms);
 /* Is @key the key the user holds down now?  0 when not (let go, another key,
    focus lost), else the number of the press that began the hold: a repeat of
    the held key has the same number, a new press a new one.  NULL on the
    terminal, which gives no release; there a held key is told by its series. */
 unsigned long (*key_hold)(int key);
 /* Is this key, as a box reads it, the key the style's table binds to Quit?  A
    waiting box takes it for the wish to leave (NULL: no key is). */
 int  (*is_quit_key)(int key);
 /* How many milliseconds until a key that has only half arrived is a key by
    itself (an Esc that may begin an arrow)?  0 when none has.  NULL where the
    display reports whole keys. */
 int  (*half_key_ms)(void);
 /* A box that said the keys it takes (wpe_paint_box_keys): the bottom row names only keys that work, and under
    a box none of the window's do, so the row names the keys the box takes (@keys) and not the window's; a
    flash or a status line on the row stays.  The last such box gone: the row names the keys of the state the
    user is in, at once.  NULL where the display has no bottom row. */
 void (*box_row_off)(const char *keys);
 void (*box_row_back)(void);
 /* The outermost box opens: what the row noted for an earlier box is over (a line on the row that stays). */
 void (*box_row_new)(void);
 /* What the user stands in changed (a box opened or closed, a key is about to be read): a line on the bottom row
    whose words follow where he stands asks for its words again.  NULL where the display has no bottom row. */
 void (*row_words)(void);
 /* Is the click just taken one more where he clicked a key of the bottom row before?  It is no new thing he does:
    the question that key opened is still the one he waits for.  NULL where the display has no bottom row. */
 int  (*click_is_again)(void);
} WpePaintDesk;
/* What key_hold answers for a display that follows no release (the terminal):
   the owner then tells a held key by its series. */
#define WPE_PAINT_NO_HOLD ((unsigned long)-1)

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
 int dropped_text;     /* the text keys among what it ignored */
 int dropped_key;      /* the last of them */
 int keeps_letters;    /* a question that opened by itself takes no plain key
                          as an answer: what he types for his file while it
                          is up is kept for his window (set by its box) */
 int kept;             /* of what it ignored, the presses that still wait to be read */
} WpeAsk;
#define WPE_ASK(what) { (what), 0, 0, 0, 0, 0, 0 }
/* The box of a series the user answers on purpose, as a field is typed in:
   each "Replace this occurrence?" of a Find/Replace.  The keys typed ahead
   are the answers to the boxes that follow, so none is dropped. */
#define WPE_ASK_SERIES(what) { (what), 0, 0, 0, 1, 0, 0 }

void wpe_paint_desk_set(const WpePaintDesk *desk);

int  wpe_paint_idle(void);
int  wpe_paint_text_on_top(void);
void wpe_paint_trace_say(const char *line);
void wpe_ui_trace(const char *fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 1, 2)))
#endif
    ;
void wpe_paint_modal_enter(const char *what);
void wpe_paint_modal_leave(void);
int  wpe_paint_modal_depth(void);
int  wpe_paint_modal_getch(void);
/* The same read, the panel's and the list window's, for an input that holds
   pasted text or a list that finds it: the others pass a paste's keys over. */
int  wpe_paint_field_getch(void);
int  wpe_paint_field_panel_getch(void);
int  wpe_paint_field_window_getch(void);
int  wpe_paint_tip_getch(void);        /* a tip any key closes: a paste goes to the text under it */
int  wpe_paint_window_getch(void);
int  wpe_paint_letter_getch(void);
int  wpe_paint_ask_settle(WpeAsk *ask);
void wpe_paint_ask_again(WpeAsk *ask);
void wpe_paint_ask_drop_piece(WpeAsk *ask);
int  wpe_paint_ask_key(WpeAsk *ask);
int  wpe_paint_box_key(WpeAsk *ask);
int  wpe_paint_ask_dropped(const WpeAsk *ask);
int  wpe_paint_ask_lost(const WpeAsk *ask);      /* of those, the presses nothing will read any more */
int  wpe_paint_ask_pasted(const WpeAsk *ask);
int  wpe_paint_ask_shown(const WpeAsk *ask);
int  wpe_paint_take_key(int want);
/* The test hold of a stretch by name (XWPE_UI_HOLD="<what>=<fifo>"): named?, then stop once. */
int  wpe_paint_test_hold_named(const char *what);
void wpe_paint_test_hold(const char *what);
void wpe_paint_test_hold_again(const char *what);
/* A hold a test lifts through a fifo the loop watches; @released runs from the loop (test only). */
int  wpe_paint_hold_watch(const char *what, void (*released)(void));
/* A waiting box keeps what was typed before it and gives it back. */
void wpe_paint_keys_hold(const char *what);
int  wpe_paint_keys_wait_key(void);
int  wpe_paint_keys_release(const char *what);
int  wpe_paint_keys_next(WpeTypedKey *out);
int  wpe_paint_keys_kept(void);
int  wpe_paint_keys_room(void);
int  wpe_paint_question_keep(int c);
int  wpe_paint_question_keep_text(int c);
int  wpe_paint_question_pasted(void);
int  wpe_paint_question_text_next(const void *window, int (*writes)(int), WpeTypedKey *out);
int  wpe_paint_question_letters(void);
int  wpe_paint_keys_give_back(void);
void wpe_paint_question_window(void *window);
void wpe_paint_window_closing(void *window);
int  wpe_paint_question_lost_take(void);
int  wpe_paint_take_is_hold(void);
/* A long work looks at the keys (we_cancel.c only): what is typed is kept in
   order and an Esc among it is told.  @take_ahead keeps what was typed
   before the work; @look keeps what is typed during it and, when @esc_stops,
   drops the presses typed before the Esc (counted in *@dropped).
   @hand_back, for a work that was stopped, uses up every Esc still kept. */
#define WPE_LOOK_ESC_ONLY       1   /* @esc_stops: Esc stops the work */
#define WPE_LOOK_ESC_OR_CTRL_C  2   /* Ctrl-C stops it too (the File Manager's folder operations) */
#define WPE_AHEAD_ESC     1   /* wpe_paint_keys_take_ahead: an Esc was among the keys */
#define WPE_AHEAD_CTRL_C  2   /* and a Ctrl-C */
int  wpe_paint_keys_take_ahead(void);
int  wpe_paint_keys_look(int esc_stops, int *dropped);
int  wpe_paint_keys_look_whole(int esc_stops, int *dropped);   /* the last look: a half arrived key is waited for */
int  wpe_paint_keys_hand_back(int drop_all);
int  wpe_paint_kept_clicks_drop(void);                         /* a program gets the screen: no click waits under it */
void wpe_paint_loop_enter(const WpeLoop *loop);
void wpe_paint_loop_leave(const WpeLoop *loop);
int  wpe_paint_loop_resized(const WpeLoop *loop);
int  wpe_paint_loop_may_take_resize(void);
int  wpe_paint_loop_key(const WpeLoop *loop, WpeLoopRead how);
int  wpe_paint_loop_user_key(const WpeLoop *loop, WpeLoopRead how);

WpePaintVerdict wpe_paint_request(WpePaintReplay fn, void *data,
                                  const char *what);
/* Work that reads keys (a box, a tooltip, a menu): ask for the key loop's
   turn.  Never runs @fn in the caller.  It runs only with a text window on
   top, because what it draws belongs in one. */
WpePaintVerdict wpe_paint_at_turn(WpePaintReplay fn, void *data,
                                  const char *what);
/* The same for work that needs no text window (what follows a build, a
   notice's box): every key loop runs it at its turn, the File Manager's, a
   list window's and the empty desk's included, so it never waits for a text
   window to come back on top. */
WpePaintVerdict wpe_paint_at_every_turn(WpePaintReplay fn, void *data,
                                        const char *what);
/* The key loop's turn: draw what waited, show what was kept for the user to
   read and run the work asked for the turn.  Notices come before entries in
   each round.  Called at the top of the text window's key round, and by a
   panel's key read between two keys (wpe_paint_panel_getch).
   Return: how many notices and entries ran. */
int  wpe_paint_turn(void);
/* The key read of a panel: the File Manager's lists and fields, a list
   window, the menu bar of the empty desk.  Folded as wpe_paint_modal_getch
   folds.  While it waits, work that needs no text window is served between
   two keys: it returns 0 once such work ran (draw yourself and read again),
   WPE_RESIZE when the screen took a new size meanwhile, and WPE_TOP_CHANGED
   when the window the panel holds is no longer on top.
   Every other read is never told. */
int  wpe_paint_panel_getch(void);
/* Is work that needs no text window waiting: a notice kept, a count of
   refused notices owed, or an entry asked without a text window? */
int  wpe_paint_desk_work_waits(void);
/* The editor's reader took a key the user typed: the quiet wait of a kept
   notice starts again.  Nothing is noted for 0, WPE_RESIZE or
   WPE_TOP_CHANGED. */
void wpe_paint_key_read(int c);
/* How many keys and mouse buttons the user pressed in all: note it at an act,
   ask later whether it moved.  Not a clock. */
unsigned long wpe_paint_user_events(void);
/* Silence is counted in ticks by a timer that runs while a question waits for
   a key: WPE_PAINT_QUIET_TICKS ticks of WPE_PAINT_QUIET_TICK_MS is one second,
   longer than the pause before a held key repeats and shorter than anybody
   takes to read a question.  A tick is owed once to a process that was stopped,
   so a busy editor is never taken for a user who waited. */
#define WPE_PAINT_QUIET_TICK_MS 100
#define WPE_PAINT_QUIET_TICKS   10
/* Did the key just read come after a full second of the open question with no
   key at all (counted from when it waits, after it is drawn)? */
int wpe_paint_key_after_silence(void);
/* The second of a waiting question begins again now (a long diff paged to its last page). */
void wpe_paint_quiet_restart(void);
void wpe_paint_keyboard_came(void);
int wpe_paint_key_after_coming(void);
/* How many ticks of silence a question waits for (WPE_PAINT_QUIET_TICKS unless a test asks less). */
void wpe_paint_quiet_need(int ticks);
/* Be told, once, each time a waiting question counts its full second of silence. */
void wpe_paint_quiet_hook(void (*fn)(void));
/* How many text keys the question dropped as it opened (typed before it was shown). */
struct WpeAsk;
int wpe_paint_ask_dropped_text(const struct WpeAsk *ask);
/* The last of them, as a key. */
int wpe_paint_ask_dropped_key(const struct WpeAsk *ask);
/* How many text keys are waiting to be read right now (typed before a question
   is drawn); they stay queued, a question's first read drops them. */
int wpe_paint_keys_waiting_text(void);
/* How many keys came in one piece with the key just read? */
int wpe_paint_keys_behind(void);
/* Does this key answer a guarded question at once: Esc, Alt with a letter,
   a click, a new size? */
int wpe_paint_key_answers_at_once(int c);
/* How long a held key's next key is waited for on the terminal, in ms: a held
   key repeats faster than this, a second press by hand never does. */
#define WPE_PAINT_HELD_MS 100
/* Is the key a question the user opened read one he still holds from before
   it opened (the same as the key that asked, with another equal one behind
   it)?  Then it and the series it starts are dropped. */
int wpe_paint_held_key(int c);
/* Does a box opening now open in the turn of the key loop that took the key
   just read?  Then it answers his own key and is not held back. */
int wpe_paint_opens_in_key_turn(void);
/* A box nobody asked for (a kept notice shown at the turn) steps aside for
   the user's keys: Esc and Enter close it and are used up; any other key
   closes it and is given back whole, so it does what it would have done
   without the box.  The answer is WPE_NOTICE_ASIDE for such a key. */
#define WPE_NOTICE_ASIDE 0x7ffffff0
int  wpe_paint_notice_answer(int c);
void wpe_paint_notice_give_back(const WpeTypedKey *k);
/* The box nobody asked for is up (its second begins) or gone (the ticks stop). */
void wpe_paint_notice_watch(void);
void wpe_paint_notice_unwatch(void);
/* A paste that ended or a dropped click gave the reader no key: ask the loop
   round once when work is kept.  Returns WPE_TOP_CHANGED or 0. */
int  wpe_paint_read_gave_no_key(void);
/* A display reader's wait: note what it has seen before, ask after. */
typedef struct
{
 unsigned long top;     /* how often what is on top had changed */
 unsigned long turns;   /* the requests for the turn the last turn had seen */
 unsigned long desk;    /* ... the requests that need no text window */
} WpeWaitMark;
WpeWaitMark wpe_paint_wait_begin(void);
int  wpe_paint_wait_notice(const WpeWaitMark *before);   /* 0, WPE_TOP_CHANGED or WPE_KEYS_KEPT */
/* How many boxes took the screen inside a callback, and inside a paint
   replay (the trace names each); a test holds that none did. */
int  wpe_paint_modal_under_callback_count(void);
int  wpe_paint_modal_under_replay_count(void);
int  wpe_paint_in_callback(void);

/* ---- work that reads keys: the gate, the editor's end, the notices ---- */

/* What the key gate answers: the work ran, or it was kept out of a place
   where a key loop must not start. */
typedef enum
{
 WPE_KEY_WORK_RAN,
 WPE_KEY_WORK_REFUSED
} WpeKeyWork;

/* May work that reads keys start here?  The one question every opener of a
   box asks, so the answer is the owner's and never the opener's own guess. */
int wpe_paint_key_work_may(void);
/* The key gate: run work that reads keys (a box, a dialog, a loop of its own)
   from the user's own key and from the key loop's turn, and nowhere else.
   @data may live on the caller's stack: the gate never keeps it.  A refusal
   is traced and counted, and the caller does what its kind of box says: a
   notice is kept, a question is not asked, the editor's end goes its own way
   (wpe_paint_end_work). */
WpeKeyWork wpe_paint_key_work(WpePaintReplay fn, void *data, const char *what);
/* The editor's last work: runs @fn now, wherever it is called from, so out of
   memory inside a callback still shows its box and still offers to save.
   While it runs, no callback that starts later opens a box over it.  @fn does
   not return.
   Return: 0 without running it when an end is already under way, else 1. */
int wpe_paint_end_work(WpePaintReplay fn, void *data, const char *what);
/* Is the editor's end under way? */
int wpe_paint_ending(void);

/* What a kept notice became: kept, already kept (the same text and kind), or
   refused because the store is full (the count is said once the last kept
   notice has been shown). */
typedef enum
{
 WPE_NOTICE_KEPT,
 WPE_NOTICE_SAME,
 WPE_NOTICE_FULL
} WpeNoticeKept;

/* Keep a notice the key loop's turn shows as the box it is, oldest first, and
   the editor's end prints when no key started it.  @kind is what its box
   answers, and travels with the text to the desk's hook. */
WpeNoticeKept wpe_paint_notice_keep(const char *text, int kind);
/* How many notices are kept. */
int wpe_paint_notices_kept(void);
/* The box that is open says the keys it takes ("Enter Ok  Esc Close"): the bottom row under it names them.  A
   box that does not say leaves the row empty. */
void wpe_paint_box_keys(const char *keys);
/* The same for the box that opens next, said before it opens (its reader opens it); NULL forgets what was said. */
void wpe_paint_box_keys_next(const char *keys);
/* The keys the open box said it takes (wpe_paint_box_keys), for whoever draws the bottom row, or NULL when no box
   that said its keys is open: a repaint of the row, a resize's among them, names these and not the window's. */
const char *wpe_paint_box_row_keys(void);
/* The oldest notice kept, taken; then the count of what a full store refused.
   Return: 1 when @out was filled, 0 when nothing is owed. */
int wpe_paint_notice_take(char *out, size_t n, int *kind);

/* For code reached from the user's key, from a callback and from a replay:
   the owner decides now or later (see wpe_paint_show in we_paint.c). */
WpePaintVerdict wpe_paint_show(WpePaintReplay fn, void *data,
                               const char *what);
/* The one flush of the editor's content; e_refresh() expands to it. */
int  wpe_paint_flush(void);
/* A step that draws in parts holds the flushes (on non-zero) and one goes out when it ends (zero). */
void wpe_paint_flush_hold(int on);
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
