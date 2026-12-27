#ifndef WE_AI_NET_H
#define WE_AI_NET_H
/*--------------------------------------------------------------------------*\
  we_askkey.h -- what a key does at a question.

  One function decides it for every question.  The assistant's: a command, a
  write, the review, a file of it, the plan, the hooks, a hosted engine's
  permission, in the pane and in a box (we_ai_ui.c).  The editor's own message
  boxes (we_opt.c): the save, the quit, a program that wants to start.  The
  question says which of its keys mean yes, no or move; the net says whether
  such a key answers now.  Nobody else asks whether a question is awake.

  What the user gets: no letter he types for something else, no key held down
  and no key pressed before he could read ever says yes for him.

  Plain C, no screen, no clock and no state: a unit walks every cell.
\*--------------------------------------------------------------------------*/

/* How the question stands. */
typedef enum {
 WPE_NET_ASLEEP,            /* it came by itself and he types elsewhere: only Alt-A O, a click on it or Esc reach it */
 WPE_NET_AWAKE,             /* in front of him: a yes needs a full second without a key */
 WPE_NET_OWN                /* he opened it with Alt-A O: his next key answers, without the second */
} WpeNetState;

/* What his key is to this question. */
typedef enum {
 WPE_NET_KEY_YES,           /* a letter that runs, writes, keeps or takes away */
 WPE_NET_KEY_NO,            /* the letter that refuses and changes nothing */
 WPE_NET_KEY_ENTER,
 WPE_NET_KEY_MOVE,          /* an arrow, Tab, a page, the wheel */
 WPE_NET_KEY_CLOSE,         /* Esc, a click on the close mark */
 WPE_NET_KEY_PREFIX,        /* Alt-A */
 WPE_NET_KEY_TEXT,          /* a character the question does not know */
 WPE_NET_KEY_PASTE,
 WPE_NET_KEY_EARLY,         /* pressed before the question was drawn */
 WPE_NET_KEY_CLICK_ON,      /* a click on the window that shows it */
 WPE_NET_KEY_RESIZE,
 WPE_NET_KEY_NAMED,         /* Alt with the letter of one of its buttons, or a click on it: nobody types that for a text */
 WPE_NET_KEY_PAGE,          /* turns a page of a question that is cut in pages: it says nothing to it, and he has to read it */
 WPE_NET_KEY_FOREIGN,      /* a Ctrl key or an Alt letter that is none of its: it may be half a key of another editor */
 WPE_NET_KEY_OTHER,         /* a function key, a click beside it */
 WPE_NET_KEYS
} WpeNetKey;

/* What comes of it. */
typedef enum {
 WPE_NET_NOTHING,
 WPE_NET_ANSWERS,           /* the key is the answer */
 WPE_NET_WAITS,             /* "Press y again in a second" */
 WPE_NET_LET_GO,            /* he still holds the key that opened it: "let the key go" */
 WPE_NET_NAMES_KEYS,        /* the row says the question's keys */
 WPE_NET_SLEEPS,            /* it falls asleep, and its row names Alt-A O */
 WPE_NET_MOVES,
 WPE_NET_WAKES,             /* it is his now */
 WPE_NET_PREFIX_ON,         /* Alt-A was pressed: the next key belongs to it */
 WPE_NET_PREFIX_BACK,       /* Alt-A is taken back */
 WPE_NET_ELSEWHERE,         /* Alt-A and a letter: used up, never an answer */
 WPE_NET_HIS_TEXT,          /* the key belongs to the task he is typing */
 WPE_NET_SAYS_UNREAD,       /* a part of what a yes covers was not on the screen: "read to the end first" */
 WPE_NET_SAYS_EARLY,       /* dropped, and he is told */
 WPE_NET_SAYS_PASTE,        /* a paste is never an answer, and he is told */
 WPE_NET_DRAWS              /* the question is laid out again */
} WpeNetAct;

/* What is so when the key comes. */
typedef struct {
 WpeNetState state;
 int prefix;                /* Alt-A was the key before */
 int quiet;                 /* a full second without a key was over when it came */
 int his;                   /* he opened this question, or the one it is a part of, himself */
 int moved;                 /* he has moved in it */
 int whole;                 /* every row that a yes covers was on the screen */
 int enter_answers;         /* Enter is one of its answers (a review has none) */
 int keeps_text;            /* what he types under it is kept: for the task he asked for, or for his window */
 int typing;                /* a key it does not know came within the last second */
 int held;                  /* it is the key that opened the question, and he has not let it go */
} WpeNetKeyFacts;

typedef struct {
 WpeNetAct act;
 WpeNetState state;         /* how it stands after the key */
 int prefix;                /* Alt-A waits for its letter */
} WpeNetStep;

/* What @key does at a question that stands as @q says.  @opens: the key is the letter that opens a question behind
 * Alt-A (O), whatever else it is to this one. */
WpeNetStep wpe_net_step(const WpeNetKeyFacts *q, WpeNetKey key, int opens);

#endif
