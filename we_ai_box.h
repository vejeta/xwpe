/* we_ai_box.h -- the rows of the one box that asks a question with text in it.
 *
 * The data of the box, without a line of screen code: source lines grouped in
 * sections, laid out as rows of a given width, and a record of which source
 * lines have been on the screen whole.  The box that paints it is
 * wpe_ai_box_ask (we_ai_ui.c); nothing else draws these rows.
 *
 * What the user gets from it: a line that is longer than the box is wrapped,
 * never cut; a byte that would move the cursor of a terminal is made visible
 * instead; and an answer that writes something is taken only after every line
 * it covers has been on the screen.
 */
#ifndef WE_AI_BOX_H
#define WE_AI_BOX_H

#include <stddef.h>

/* The section argument of wpe_box_unshown for "every section". */
#define WPE_BOX_ALL (-1)

/* The colour a line has when its maker gave none: the presenter paints it in the box's text colour. */
#define WPE_BOX_ATTR_DEFAULT (-1)

/* Every row after the first of a source line starts with this mark, counted in the row's width. */
#define WPE_BOX_CONT_MARK '\\'

/* The narrowest width a layout accepts: a row holds the mark and a wide character. */
#define WPE_BOX_WIDTH_MIN 4

/* A tab becomes spaces to the next multiple of this many columns. */
#define WPE_BOX_TAB_STOP 8

typedef struct WpeBoxRows WpeBoxRows;

WpeBoxRows *wpe_box_rows_new(void);
void        wpe_box_rows_free(WpeBoxRows *b);

/* The lines are sentences, not code: a row ends before a word that does not fit.  Set before the first wrap. */
void        wpe_box_prose(WpeBoxRows *b);

/* Start a section with its heading as its first source line (@heading NULL or empty: no heading line).
   Return its index, or -1 when memory is short. */
int         wpe_box_section(WpeBoxRows *b, const char *heading);

/* Add one source line, without its newline, to a section.  Return 0, or -1 when memory is short. */
int         wpe_box_line(WpeBoxRows *b, int section, const char *text, size_t len, int attr);

/* Lay every source line out as rows of @width columns.  A line that was shown stays shown. */
void        wpe_box_wrap(WpeBoxRows *b, int width);

/* The rows a section has after wpe_box_wrap(@b, @width), counted without laying the box out. */
int         wpe_box_section_rows_at(const WpeBoxRows *b, int section, int width);

/* The source lines every layout and measure has gone over since the start (a test counts steps with it). */
long        wpe_box_lines_laid(void);

int         wpe_box_row_count(const WpeBoxRows *b);

/* The text of a row, padded to the width, and its colour; NULL when @row is outside the rows. */
const char *wpe_box_row(const WpeBoxRows *b, int row, int *attr);

/* The rows [first_row, first_row + count) have been drawn and refreshed on the screen. */
void        wpe_box_painted(WpeBoxRows *b, int first_row, int count);

/* How many source lines of a section (or of every one) have not been on the screen whole. */
int         wpe_box_unshown(const WpeBoxRows *b, int section);

int         wpe_box_section_first_row(const WpeBoxRows *b, int section);
int         wpe_box_section_rows(const WpeBoxRows *b, int section);

/* The widest source line, in screen columns, before any wrap. */
int         wpe_box_natural_width(const WpeBoxRows *b);

/* ---- the question asked over the rows (wpe_ai_box_ask, we_ai_ui.c) -------------------------------- */

/** What one question asked in the box is, and which of its keys write. */
typedef struct {
 const char *what;        /* names the question in the trace */
 const char *hint;        /* the key row when every gated key is open */
 const char *free_hint;   /* the key row's free part while a gated key is closed; NULL: made from free_keys */
 const char *accept;      /* letters that end the box, upper case */
 const char *free_keys;   /* letters of accept that never write: taken at any time */
 int         ya_pref;     /* the screen row of the line the box is about, or 0 (under the menu bar), -1 as 0 */
 int         at_end;      /* open on the last page */
 int         section;     /* the section a gated key covers, or WPE_BOX_ALL; the box opens at its first row */
 int         enter_ignored; /* Enter answers nothing (a question whose default would write or commit) */
} WpeBoxAsk;

/* What wpe_ai_box_ask answers when the box could not be put up: nobody was asked, so it is neither a yes
   nor the user's Esc. */
#define WPE_AI_BOX_NOT_SHOWN (-2)

struct FNST;
/* Show @rows in the box and return the key that ended it: 13 for Enter, 27 for Esc, else the letter, upper case,
   or WPE_AI_BOX_NOT_SHOWN when the box could not be drawn. */
int wpe_ai_box_ask(struct FNST *f, WpeBoxRows *rows, const char *title, const WpeBoxAsk *ask);
/* Ask one yes or no question, in sentences, in the same box.  @what names it in the trace; @hint and @free_hint
   are its key rows.  Keys y/n, Esc no, Enter nothing: 'Y' is the one yes.  WPE_AI_BOX_NOT_SHOWN: nobody was
   asked, and the caller says what that means for the user. */
int wpe_ai_box_yes_no(struct FNST *f, const char *what, const char *title, const char *question,
                      const char *hint, const char *free_hint);
/* The width, in columns, a box lays its rows out at on this screen (the widest it will be). */
int wpe_ai_box_wrap_width(void);

/* ---- a question of the assistant opens only for a user who waits for it ---------------------------
   Every opener of a question calls wpe_ai_question_opens (nothing may open one without it: the check
   check-ai-question-net.sh names an opener that does not); a question that opens for a user who typed
   on since his last act is unarmed, and reads its keys through wpe_ai_question_key until the arming
   key comes.  Esc is a no at any time. */
struct WpeAsk;
int wpe_ai_question_opens(struct FNST *f);       /* 1: armed; 0: unarmed (the pane says which key arms it) */
/* What a question says of its own keys when it has opened.  A question that says nothing has no yes: whatever he
   types is no answer to it.  One function (we_askkey.h) then judges every key at every question. */
typedef struct {
 const char *yes;                 /* its letters that run, write, keep or take away, upper case */
 int (*yes_too)(int c);           /* more letters that mean yes, or NULL (the first notice takes every letter of the menu) */
 const char *no;                  /* its letters that refuse and change nothing, upper case */
 int enter_answers;               /* Enter is a yes too */
 int any_key;                     /* it only informs: any letter and Enter go on */
 int part;                        /* a part of a question he answered with his own key: no letter puts it to sleep */
 int (*whole)(int c, void *self);  /* was all that this key covers on the screen?  NULL: it always is */
 int (*closes)(void *self);       /* is this click on its close mark?  NULL: it has none */
 int (*place)(void *self);        /* the key whose words the pointer is on, or 0.  NULL: its keys are no places to click */
 void (*say_keys)(void *self);    /* a key that answers nothing: say the ones that do.  NULL: they are in sight */
 void *self;
 int (*spares)(struct FNST *his); /* no answer gives the text of his window another one: what he types goes in at once.
                                     NULL: one may, so it is kept until the question is over */
 int in_text;                     /* its answers are words of a window's rows (we_asktext.h): a click on them is the key */
} WpeAiQuestion;
void wpe_ai_question_is(const WpeAiQuestion *q);  /* right after wpe_ai_question_opens; copied */
int wpe_ai_question_key(struct WpeAsk *ask);     /* the key that answers: wpe_paint_ask_key behind the net */
/* The review stands where he asked for a task, and nobody opened or armed it: every plain key is his text. */
int wpe_ai_question_unasked(void);
/* The open question can wait: Alt-A and another letter leaves it, not answered, and does what that key does.
   wpe_ai_question_key then returns WPE_AI_KEY_ELSEWHERE, which is no key's code. */
#define WPE_AI_KEY_ELSEWHERE (-2)
void wpe_ai_question_can_wait(void);
int wpe_ai_messages_rows(void);                  /* how many rows Messages has now, 0 when it is not open */
int wpe_ai_messages_last_line(void);             /* the row its last line begins at, the lines that wait below left out */
/* The open question's rows begin at this row of Messages.  When they are more than the window shows, PgUp, PgDn,
   the arrows, Home and End scroll them. */
void wpe_ai_question_rows_from(int first);
struct WPE_ROW_MAP;
void wpe_ai_review_rows_follow(const struct WPE_ROW_MAP *m);   /* the review's first row, after Messages got another width */
/* ... and they stand with the first one on top, or all of them in view when the window has room for them: what
   the question begins with (what an answer came to) is read without scrolling. */
void wpe_ai_question_show_rows(void);
int wpe_ai_question_armed(void);                 /* does the open question take answers now? */
void wpe_ai_question_settled(const struct WpeAsk *ask); /* the question was shown and what was typed before it dropped: text typed unarms it */
int wpe_ai_question_repeat_key(void);           /* the key said to be pressed again in a second, or 0 */
int wpe_ai_question_unread_said(void);          /* did a yes come before all it covers was on the screen? */
int wpe_ai_question_not_now(void);             /* did Alt-A and a letter just do nothing here? */
#define WPE_AI_QUESTION_NOTE (-2)                /* wpe_ai_question_key, to a box: draw the key row again, no key came */
void wpe_ai_question_acted(void);                /* the user confirmed a dialog of the assistant's: the next question follows it */
int wpe_ai_question_enter_ok(void);             /* does Enter answer it (not while it waits for another key)? */
int wpe_ai_question_opens_by_key(struct FNST *f);   /* a question the user's own key opens: armed, Enter answers */

#endif
