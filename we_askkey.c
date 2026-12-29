/*--------------------------------------------------------------------------*\
  we_askkey.c -- what a key does at a question (we_askkey.h).
\*--------------------------------------------------------------------------*/
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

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

/** place_word_ends - Does the name of a key end before @c: a blank, the stroke between two keys, or the row's end? */
static int place_word_ends(char c)
{
 return c == ' ' || c == '/' || c == '\0';
}

/**
 * place_key_at - Does the name of a key stand here?
 * @s: the row from here; @letters, @words: as wpe_net_row_places takes them; @len: receives the name's bytes.
 * Return: the key, or 0.
 */
static int place_key_at(const char *s, const char *letters, const WpeNetWord *words, int *len)
{
 int up = toupper((unsigned char)*s);

 for (; words && words->word; words++) {
  *len = (int)strlen(words->word);
  if (!strncmp(s, words->word, (size_t)*len) && place_word_ends(s[*len])) return words->key;
 }
 *len = 1;
 return up && letters && strchr(letters, up) && place_word_ends(s[1]) ? (unsigned char)*s : 0;   /* as the row writes it */
}

/**
 * place_word_in - The first key that counts behind other words, in one answer's text.
 * @s, @n: the text; @words: the named keys; @at, @len: receive where its name stands.
 * Return: the key, or 0.
 */
static int place_word_in(const char *s, int n, const WpeNetWord *words, int *at, int *len)
{
 const WpeNetWord *w;

 for (*at = 0; *at < n; ++*at)
  for (w = words; w && w->word; w++) {
   *len = (int)strlen(w->word);
   if (w->anywhere && *at + *len <= n && !strncmp(s + *at, w->word, (size_t)*len) && place_word_ends(s[*at + *len]))
    return w->key;
  }
 return 0;
}

/** place_put - Note one answer.  @p: where; @key: its key; @at, @len: its bytes; @name_len: its name, at the front. */
static void place_put(WpeNetPlace *p, int key, int at, int len, int name_len)
{
 p->key = key;
 p->at = p->name_at = at;
 p->len = len;
 p->name_len = name_len;
}

/**
 * place_answer - Note the keys of one answer's text: "y allow", "n / Esc deny", "PgUp/PgDn".
 * @row: the row; @at, @end: the text's bytes; the rest as wpe_net_row_places takes it.
 *
 * Each key has the cells from its name to the next name, so the words belong to the last one.
 * Return: how many were noted.
 */
static int place_answer(const char *row, int at, int end, const char *letters, const WpeNetWord *words,
                        WpeNetPlace *place, int max)
{
 int n = 0, len, next, key = place_key_at(row + at, letters, words, &len), name;

 if (key == 0) {
  key = max > 0 ? place_word_in(row + at, end - at, words, &name, &len) : 0;
  if (key == 0) return 0;
  place_put(place, key, at + name, len, len);
  return 1;
 }
 while (key != 0 && n < max) {
  int then = 0, then_len = 0;

  next = at + len;
  next += (int)strspn(row + next, " /");
  if (next < end) then = place_key_at(row + next, letters, words, &then_len);
  place_put(&place[n++], key, at, then ? next - at : end - at, len);
  at = next;
  key = then;
  len = then_len;
 }
 return n;
}

/** wpe_net_row_places - See we_askkey.h. */
int wpe_net_row_places(const char *row, const char *letters, const WpeNetWord *words, WpeNetPlace *place, int max)
{
 int at = 0, n = 0;

 for (;;) {
  const char *gap;
  int end;

  at += (int)strspn(row + at, " ");
  if (row[at] == '\0') return n;
  gap = strstr(row + at, WPE_NET_ROW_GAP);
  end = gap ? (int)(gap - row) : (int)strlen(row);
  while (row[end - 1] == ' ') end--;
  n += place_answer(row, at, end, letters, words, place + n, max - n);
  at = end;
 }
}

/** wpe_net_click_counts - See we_askkey.h. */
int wpe_net_click_counts(WpeNetRest *rest, int x, int y, int key, int quiet)
{
 int same_cell = rest->known && rest->y == y && abs(rest->x - x) <= 1;
 int missed = rest->known && rest->key == 0 && rest->x != x;      /* he clicked beside the words, and now on them */
 int changed = same_cell && rest->key != key && !missed;
 int counts = quiet || (!changed && !(same_cell && rest->told));

 rest->told = !counts;
 rest->known = 1;
 rest->x = x;
 rest->y = y;
 rest->key = key;
 return counts;
}
