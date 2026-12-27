/*--------------------------------------------------------------------------*\
  we_askkey.c -- what a key does at a question (we_askkey.h).
\*--------------------------------------------------------------------------*/
#include "we_askkey.h"

/** net_typed - Is this a key that writes: a letter, whatever it means to the question, or Enter? */
static int net_typed(WpeNetKey key)
{
 return key == WPE_NET_KEY_YES || key == WPE_NET_KEY_NO || key == WPE_NET_KEY_ENTER || key == WPE_NET_KEY_TEXT;
}

/** net_yes - A key that says yes: it answers when all of it was seen, and after its second or at his own opening. */
static WpeNetAct net_yes(const WpeNetKeyFacts *q)
{
 if (!q->whole)
  return WPE_NET_SAYS_UNREAD;                  /* a second of waiting would not help him */
 if (q->state == WPE_NET_OWN || q->quiet)
  return WPE_NET_ANSWERS;
 return WPE_NET_WAITS;
}

/**
 * net_named - Alt with a button's letter, or a click on it: it answers at any pace, asleep or awake.
 *
 * Only at a question that is awake, right behind a key it does not know, it
 * waits its second: Alt-Q Alt-Y is a habit from another editor.
 */
static WpeNetAct net_named(const WpeNetKeyFacts *q)
{
 return q->state != WPE_NET_ASLEEP && q->typing && !q->quiet ? WPE_NET_WAITS : WPE_NET_ANSWERS;
}

/**
 * net_after_prefix - The key after Alt-A belongs to it and is never an answer.
 *
 * What the user gets: Alt-A O makes the question his, Alt-A Esc takes Alt-A
 * back, and Alt-A Y or Alt-A A does not say yes.
 */
static void net_after_prefix(WpeNetKey key, int opens, WpeNetStep *step)
{
 if (opens) {
  step->act = WPE_NET_WAKES;
  step->state = WPE_NET_OWN;
 } else if (net_typed(key) && key != WPE_NET_KEY_ENTER)
  step->act = WPE_NET_ELSEWHERE;
 else
  step->act = WPE_NET_PREFIX_BACK;
}

/** net_asleep - He types elsewhere: only a click on it reaches it.  Where his text is kept, every key of his is. */
static void net_asleep(const WpeNetKeyFacts *q, WpeNetKey key, WpeNetStep *step)
{
 if (key == WPE_NET_KEY_CLICK_ON) {
  step->act = WPE_NET_WAKES;
  step->state = WPE_NET_OWN;
 } else if (q->keeps_text)
  step->act = WPE_NET_HIS_TEXT;
}

/** net_awake - It is in front of him. */
static void net_awake(const WpeNetKeyFacts *q, WpeNetKey key, WpeNetStep *step)
{
 switch (key) {
 case WPE_NET_KEY_YES:
  step->act = net_yes(q);
  break;
 case WPE_NET_KEY_NO:                          /* the n of "not" is no answer: he is typing */
  step->act = q->typing && !q->quiet ? WPE_NET_WAITS : WPE_NET_ANSWERS;
  break;
 case WPE_NET_KEY_ENTER:                       /* it may be the held key that sent the request */
  step->act = q->enter_answers && (q->his || q->moved) ? net_yes(q) : WPE_NET_NAMES_KEYS;
  break;
 case WPE_NET_KEY_MOVE:
  step->act = WPE_NET_MOVES;
  break;
 case WPE_NET_KEY_TEXT:                        /* one he opened stays in his sight and gets its second back */
  step->act = q->his ? WPE_NET_NAMES_KEYS : WPE_NET_SLEEPS;
  step->state = q->his ? WPE_NET_AWAKE : WPE_NET_ASLEEP;
  break;
 case WPE_NET_KEY_FOREIGN:                     /* the letter behind it may belong to it */
  step->act = WPE_NET_NAMES_KEYS;
  step->state = WPE_NET_AWAKE;
  break;
 case WPE_NET_KEY_PASTE:
  step->act = q->whole ? WPE_NET_SAYS_PASTE : WPE_NET_SAYS_UNREAD;
  step->state = WPE_NET_AWAKE;
  break;
 default:
  break;
 }
}

/** wpe_net_step - See we_askkey.h. */
WpeNetStep wpe_net_step(const WpeNetKeyFacts *q, WpeNetKey key, int opens)
{
 WpeNetStep step = { WPE_NET_NOTHING, q->state, 0 };

 if (key == WPE_NET_KEY_RESIZE) {
  step.act = WPE_NET_DRAWS;
  step.prefix = q->prefix;
 } else if (key == WPE_NET_KEY_EARLY)
  step.act = q->state == WPE_NET_ASLEEP ? WPE_NET_NOTHING : q->whole ? WPE_NET_SAYS_EARLY : WPE_NET_SAYS_UNREAD;
 else if (q->prefix)
  net_after_prefix(key, opens, &step);
 else if (key == WPE_NET_KEY_PREFIX) {
  step.act = WPE_NET_PREFIX_ON;
  step.prefix = 1;
 } else if (key == WPE_NET_KEY_CLOSE)
  step.act = WPE_NET_ANSWERS;                  /* Esc refuses or leaves for later, however it stands */
 else if (key == WPE_NET_KEY_NAMED)
  step.act = net_named(q);
 else if (key == WPE_NET_KEY_PAGE)
  step.act = WPE_NET_MOVES;                    /* at once, also right behind a key it does not know */
 else if (q->state == WPE_NET_ASLEEP)
  net_asleep(q, key, &step);
 else if (q->held)
  step.act = WPE_NET_LET_GO;                   /* the repeat of the key that opened it says nothing to it */
 else
  net_awake(q, key, &step);
 return step;
}
