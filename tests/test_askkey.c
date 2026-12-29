/* test_askkey.c -- unit test for what a key does at a question, the assistant's or a message box's (we_askkey.c).
 *
 * The first part is the table, a line for each cell that says something.  The second walks every state with
 * every key and holds what must be so whatever the table says: no yes from a sleeping question, from a key of
 * Alt-A, before all of it was seen, or inside the second.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linebuf.h"
#include "../we_askkey.h"

static int fails, rows;

#define ASLEEP WPE_NET_ASLEEP
#define AWAKE  WPE_NET_AWAKE
#define OWN    WPE_NET_OWN

/* The facts of a row by their letters: q quiet, h his, m moved, w whole, e Enter answers, t it keeps his text,
   y he is typing, p Alt-A was the key before, d it is the key that opened it, still down. */
static WpeNetKeyFacts facts(WpeNetState state, const char *has)
{
 WpeNetKeyFacts q = { .state = state };

 for (; *has; has++) switch (*has) {
 case 'q': q.quiet = 1; break;
 case 'h': q.his = 1; break;
 case 'm': q.moved = 1; break;
 case 'w': q.whole = 1; break;
 case 'e': q.enter_answers = 1; break;
 case 't': q.keeps_text = 1; break;
 case 'y': q.typing = 1; break;
 case 'p': q.prefix = 1; break;
 case 'd': q.held = 1; break;
 default: fprintf(stderr, "no such fact: %c\n", *has); exit(2);
 }
 return q;
}

static const struct {
 const char *what;
 WpeNetState state;
 const char *has;
 WpeNetKey key;
 WpeNetAct act;
 WpeNetState then;
} table[] = {
 { "y as it opens waits",                   AWAKE, "we",   WPE_NET_KEY_YES,   WPE_NET_WAITS,      AWAKE },
 { "y after a second answers",              AWAKE, "wqe",  WPE_NET_KEY_YES,   WPE_NET_ANSWERS,    AWAKE },
 { "y at his own answers at once",          OWN,   "whe",  WPE_NET_KEY_YES,   WPE_NET_ANSWERS,    OWN },
 { "y at the next part of his waits",       AWAKE, "wh",   WPE_NET_KEY_YES,   WPE_NET_WAITS,      AWAKE },
 { "y while he types elsewhere",            ASLEEP, "wqe", WPE_NET_KEY_YES,   WPE_NET_NOTHING,    ASLEEP },
 { "y before the last page",                AWAKE, "qe",   WPE_NET_KEY_YES,   WPE_NET_SAYS_UNREAD, AWAKE },
 { "y before the last page, as it opens",   AWAKE, "e",    WPE_NET_KEY_YES,   WPE_NET_SAYS_UNREAD, AWAKE },
 { "y before the last page of his own",     OWN,   "he",   WPE_NET_KEY_YES,   WPE_NET_SAYS_UNREAD, OWN },
 { "yyy in one piece before the last page", AWAKE, "e",    WPE_NET_KEY_PASTE, WPE_NET_SAYS_UNREAD, AWAKE },
 { "y before it was drawn, pages to read",  AWAKE, "e",    WPE_NET_KEY_EARLY, WPE_NET_SAYS_UNREAD, AWAKE },
 { "n refuses at once",                     AWAKE, "",     WPE_NET_KEY_NO,    WPE_NET_ANSWERS,    AWAKE },
 { "n refuses before the last page",        OWN,   "h",    WPE_NET_KEY_NO,    WPE_NET_ANSWERS,    OWN },
 { "the n of a word he types",              AWAKE, "why",  WPE_NET_KEY_NO,    WPE_NET_WAITS,      AWAKE },
 { "n a second after the word",             AWAKE, "whyq", WPE_NET_KEY_NO,    WPE_NET_ANSWERS,    AWAKE },
 { "Enter at one that came by itself",      AWAKE, "wqe",  WPE_NET_KEY_ENTER, WPE_NET_NAMES_KEYS, AWAKE },
 { "Enter after he moved in it",            AWAKE, "wqem", WPE_NET_KEY_ENTER, WPE_NET_ANSWERS,    AWAKE },
 { "Enter after he moved, inside a second", AWAKE, "wem",  WPE_NET_KEY_ENTER, WPE_NET_WAITS,      AWAKE },
 { "Enter at his own",                      OWN,   "whe",  WPE_NET_KEY_ENTER, WPE_NET_ANSWERS,    OWN },
 { "Enter at a review of his own",          OWN,   "wh",   WPE_NET_KEY_ENTER, WPE_NET_NAMES_KEYS, OWN },
 { "Enter before the last page",            OWN,   "he",   WPE_NET_KEY_ENTER, WPE_NET_SAYS_UNREAD, OWN },
 { "a page",                               AWAKE, "wq",   WPE_NET_KEY_MOVE,  WPE_NET_MOVES,      AWAKE },
 { "a page in his own",                     OWN,   "wh",   WPE_NET_KEY_MOVE,  WPE_NET_MOVES,      OWN },
 { "a page while it sleeps",                ASLEEP, "w",   WPE_NET_KEY_MOVE,  WPE_NET_NOTHING,    ASLEEP },
 { "Esc as it opens",                       AWAKE, "",     WPE_NET_KEY_CLOSE, WPE_NET_ANSWERS,    AWAKE },
 { "Esc while he types",                    AWAKE, "hy",   WPE_NET_KEY_CLOSE, WPE_NET_ANSWERS,    AWAKE },
 { "Esc at a sleeping one",                 ASLEEP, "",    WPE_NET_KEY_CLOSE, WPE_NET_ANSWERS,    ASLEEP },
 { "a letter at one that came by itself",   AWAKE, "wqe",  WPE_NET_KEY_TEXT,  WPE_NET_SLEEPS,     ASLEEP },
 { "a letter at his own",                   OWN,   "whe",  WPE_NET_KEY_TEXT,  WPE_NET_NAMES_KEYS, AWAKE },
 { "a letter at a part of his",             AWAKE, "whq",  WPE_NET_KEY_TEXT,  WPE_NET_NAMES_KEYS, AWAKE },
 { "a letter for his task",                 ASLEEP, "wt",  WPE_NET_KEY_TEXT,  WPE_NET_HIS_TEXT,   ASLEEP },
 { "a y for his task",                      ASLEEP, "wqt", WPE_NET_KEY_YES,   WPE_NET_HIS_TEXT,   ASLEEP },
 { "an Enter for his task",                 ASLEEP, "wt",  WPE_NET_KEY_ENTER, WPE_NET_HIS_TEXT,   ASLEEP },
 { "a paste for his task",                  ASLEEP, "wt",  WPE_NET_KEY_PASTE, WPE_NET_HIS_TEXT,   ASLEEP },
 { "a paste, or keys in one piece",         OWN,   "whe",  WPE_NET_KEY_PASTE, WPE_NET_SAYS_PASTE, AWAKE },
 { "a key from before it was drawn",        OWN,   "whe",  WPE_NET_KEY_EARLY, WPE_NET_SAYS_EARLY, OWN },
 { "the same at a sleeping one",            ASLEEP, "w",   WPE_NET_KEY_EARLY, WPE_NET_NOTHING,    ASLEEP },
 { "a click on a sleeping one",             ASLEEP, "w",   WPE_NET_KEY_CLICK_ON, WPE_NET_WAKES,   OWN },
 { "a click on one that is awake",          AWAKE, "wq",   WPE_NET_KEY_CLICK_ON, WPE_NET_NOTHING, AWAKE },
 { "a function key",                        AWAKE, "wq",   WPE_NET_KEY_OTHER, WPE_NET_NOTHING,    AWAKE },
 { "a new size",                            OWN,   "wh",   WPE_NET_KEY_RESIZE, WPE_NET_DRAWS,     OWN },
 { "Alt-A",                                 AWAKE, "wq",   WPE_NET_KEY_PREFIX, WPE_NET_PREFIX_ON, AWAKE },
 { "Alt-A Y is no yes",                     AWAKE, "wqep", WPE_NET_KEY_YES,   WPE_NET_ELSEWHERE,  AWAKE },
 { "Alt-A Y is no yes at his own",          OWN,   "whep", WPE_NET_KEY_YES,   WPE_NET_ELSEWHERE,  OWN },
 { "Alt-A N is no no",                      AWAKE, "wqep", WPE_NET_KEY_NO,    WPE_NET_ELSEWHERE,  AWAKE },
 { "Alt-A Esc takes Alt-A back",            AWAKE, "wqep", WPE_NET_KEY_CLOSE, WPE_NET_PREFIX_BACK, AWAKE },
 { "Alt-A Enter answers nothing",           OWN,   "whep", WPE_NET_KEY_ENTER, WPE_NET_PREFIX_BACK, OWN },
 { "Alt-A Alt-A",                           AWAKE, "wp",   WPE_NET_KEY_PREFIX, WPE_NET_PREFIX_BACK, AWAKE },
 { "Alt-A and a letter at a sleeping one",  ASLEEP, "wp",  WPE_NET_KEY_TEXT,  WPE_NET_ELSEWHERE,  ASLEEP },
 { "Alt-Y as it opens",                     AWAKE, "wh",   WPE_NET_KEY_NAMED, WPE_NET_ANSWERS,    AWAKE },
 { "Alt-Y while he types for his window",   ASLEEP, "wht", WPE_NET_KEY_NAMED, WPE_NET_ANSWERS,    ASLEEP },
 { "Alt-Y right behind Alt-Q",              AWAKE, "why",  WPE_NET_KEY_NAMED, WPE_NET_WAITS,      AWAKE },
 { "Alt-Y a second behind Alt-Q",           AWAKE, "whyq", WPE_NET_KEY_NAMED, WPE_NET_ANSWERS,    AWAKE },
 { "a page's key right behind Alt-R",       AWAKE, "why",  WPE_NET_KEY_PAGE,  WPE_NET_MOVES,      AWAKE },
 { "a page's key while he types for his window", ASLEEP, "wht", WPE_NET_KEY_PAGE, WPE_NET_MOVES,  ASLEEP },
 { "a page's key at his own",               OWN,   "whe",  WPE_NET_KEY_PAGE,  WPE_NET_MOVES,      OWN },
 { "PgDn, an arrow, the wheel behind Ctrl-Q", AWAKE, "why", WPE_NET_KEY_MOVE, WPE_NET_MOVES,      AWAKE },
 { "the same at one that came by itself",   AWAKE, "wy",   WPE_NET_KEY_MOVE,  WPE_NET_MOVES,      AWAKE },
 { "Ctrl-Q at his own",                    OWN,   "whe",  WPE_NET_KEY_FOREIGN, WPE_NET_NAMES_KEYS, AWAKE },
 { "Ctrl-Y for his window",                 ASLEEP, "wht", WPE_NET_KEY_FOREIGN, WPE_NET_HIS_TEXT, ASLEEP },
 { "an arrow for his window",               ASLEEP, "wht", WPE_NET_KEY_MOVE,  WPE_NET_HIS_TEXT,   ASLEEP },
 { "F2 for his window",                     ASLEEP, "wht", WPE_NET_KEY_OTHER, WPE_NET_HIS_TEXT,   ASLEEP },
 { "the key that opened it, still held",    OWN,   "whed", WPE_NET_KEY_YES,   WPE_NET_LET_GO,     OWN },
 { "Enter that opened it, still held",      OWN,   "whed", WPE_NET_KEY_ENTER, WPE_NET_LET_GO,     OWN },
 { "an arrow that opened it, still held",   OWN,   "whed", WPE_NET_KEY_MOVE,  WPE_NET_LET_GO,     OWN },
};
#define TABLE ((int)(sizeof table / sizeof table[0]))

static void check(const char *row, int ok)
{
 rows++;
 if (ok) return;
 fails++;
 fprintf(stderr, "FAIL: %s\n", row);
}

/** the_table - Every line says what comes of the key and how the question stands then. */
static void the_table(void)
{
 int i;

 for (i = 0; i < TABLE; i++) {
  WpeNetKeyFacts q = facts(table[i].state, table[i].has);
  WpeNetStep step = wpe_net_step(&q, table[i].key, 0);

  check(table[i].what, step.act == table[i].act && step.state == table[i].then);
  check("Alt-A waits for its letter only right after it", step.prefix == (table[i].act == WPE_NET_PREFIX_ON));
 }
}

/** says_yes - May this key be taken for a yes at all, as the order has it? */
static int says_yes(const WpeNetKeyFacts *q, WpeNetKey key)
{
 if (q->state == ASLEEP || q->prefix || q->held || !q->whole || !(q->state == OWN || q->quiet)) return 0;
 if (key == WPE_NET_KEY_YES) return 1;
 return key == WPE_NET_KEY_ENTER && q->enter_answers && (q->his || q->moved);
}

/** one_cell - What must never and what must always be, for one state, one key and one set of facts. */
static void one_cell(const WpeNetKeyFacts *q, WpeNetKey key, int opens)
{
 WpeNetStep step = wpe_net_step(q, key, opens);
 int of_alt_a = q->prefix && key != WPE_NET_KEY_RESIZE && key != WPE_NET_KEY_EARLY;

 if (key == WPE_NET_KEY_YES || key == WPE_NET_KEY_ENTER)
  check("a yes only where it may be one", (step.act == WPE_NET_ANSWERS) == says_yes(q, key));
 if (step.act == WPE_NET_WAITS && (key == WPE_NET_KEY_YES || key == WPE_NET_KEY_ENTER))
  check("again in a second helps him then", q->whole);
 if (step.act == WPE_NET_SAYS_EARLY || step.act == WPE_NET_SAYS_PASTE)
  check("press it again helps him then", q->whole);
 if (step.act == WPE_NET_SAYS_UNREAD)
  check("read to the end only where something is left to read", !q->whole);
 if (key == WPE_NET_KEY_CLOSE && !q->prefix)
  check("Esc always answers", step.act == WPE_NET_ANSWERS);
 if (key == WPE_NET_KEY_NAMED && !q->prefix)
  check("Alt and a button's letter answer at any pace but behind a key it does not know",
        (step.act == WPE_NET_ANSWERS) == (q->state == ASLEEP || !q->typing || q->quiet));
 if (key == WPE_NET_KEY_PAGE && !q->prefix)
  check("a page turns at once, however it stands", step.act == WPE_NET_MOVES && step.state == q->state);
 if (key == WPE_NET_KEY_MOVE && !q->prefix && !q->held && q->state != ASLEEP)
  check("he moves in it at once, whatever he typed before", step.act == WPE_NET_MOVES && step.state == q->state);
 if (key == WPE_NET_KEY_FOREIGN || key == WPE_NET_KEY_TEXT || key == WPE_NET_KEY_MOVE || key == WPE_NET_KEY_OTHER)
  check("a key that says nothing never answers", step.act != WPE_NET_ANSWERS);
 if (q->state == ASLEEP && q->keeps_text && !q->prefix && key != WPE_NET_KEY_PREFIX && key != WPE_NET_KEY_CLOSE &&
     key != WPE_NET_KEY_NAMED && key != WPE_NET_KEY_PAGE && key != WPE_NET_KEY_CLICK_ON && key != WPE_NET_KEY_RESIZE && key != WPE_NET_KEY_EARLY)
  check("no key of his is lost where his text is kept", step.act == WPE_NET_HIS_TEXT);
 if (of_alt_a)
  check("a key of Alt-A never answers", step.act != WPE_NET_ANSWERS && step.prefix == 0);
 if (of_alt_a && opens)
  check("Alt-A O makes it his, awake or not", step.act == WPE_NET_WAKES && step.state == OWN);
 if (key == WPE_NET_KEY_RESIZE)
  check("a new size changes nothing of it", step.act == WPE_NET_DRAWS && step.state == q->state && step.prefix == q->prefix);
 if (key == WPE_NET_KEY_PASTE || key == WPE_NET_KEY_EARLY)
  check("a paste and a key from before never answer", step.act != WPE_NET_ANSWERS);
 if (step.act == WPE_NET_WAITS || step.act == WPE_NET_NAMES_KEYS)
  check("a question that talks to him is awake", step.state != ASLEEP);
 if (step.state == OWN && q->state != OWN)
  check("only his own act makes it his", step.act == WPE_NET_WAKES);
 if (step.state == ASLEEP && q->state != ASLEEP)
  check("one he opened never falls asleep", !q->his && key == WPE_NET_KEY_TEXT);
}

/** every_cell - All states, all facts, all keys. */
static void every_cell(void)
{
 int state, bits, key;

 for (state = ASLEEP; state <= OWN; state++)
 for (bits = 0; bits < 1 << 9; bits++)
 for (key = 0; key < WPE_NET_KEYS; key++) {
  WpeNetKeyFacts q = { state, bits & 1, bits >> 1 & 1, bits >> 2 & 1, bits >> 3 & 1, bits >> 4 & 1, bits >> 5 & 1,
                    bits >> 6 & 1, bits >> 7 & 1, bits >> 8 & 1 };

  one_cell(&q, key, 0);
  one_cell(&q, key, 1);
 }
}

/* The keys with a name of the rows below, by numbers of their own. */
enum { ESC = 1001, ENTER, PGUP, PGDN };
static const WpeNetWord words[] = {
 { "Esc", ESC, 0 }, { "Enter", ENTER, 0 }, { "PgUp", PGUP, 1 }, { "PgDn", PGDN, 1 }, { NULL, 0, 0 } };

/* The rows the boxes show.  @under has, for each byte of the row, the key a click there is: E Esc, R Enter, U PgUp,
   D PgDn, a letter itself, '.' nothing. */
static const struct { const char *letters, *row, *under; } places[] = {
 { "YN",   " y allow  n / Esc deny  PgUp/PgDn ",
           ".YYYYYYY..NNNNEEEEEEEE..UUUUUDDDD." },
 { "YF",   " y once  f this folder  n / Esc no ",
           ".YYYYYY..FFFFFFFFFFFFF............." },
 { "YNF",  " y once  f this folder  n / Esc no ",
           ".YYYYYY..FFFFFFFFFFFFF..NNNNEEEEEE." },
 { "YAN",  " y yes  a yes to all commands  n no  PgUp PgDn ",
           ".YYYYY..AAAAAAAAAAAAAAAAAAAAA..NNNN..UUUUUDDDD." },
 { "AFQ",  " Enter/A = Apply all    F = Review file-by-file    Q/Esc = Cancel ",
           ".RRRRRRAAAAAAAAAAAAA....FFFFFFFFFFFFFFFFFFFFFFF....QQEEEEEEEEEEEE." },
 { "YN",   " 12 lines not shown: PgDn  n / Esc deny ",
           ".....................DDDD..NNNNEEEEEEEE." },
 { "YN",   " all the yes and no words ",
           ".........................." },
 { "YN",   "", "" },
};

/** key_mark - The letter of @under for a key. */
static char key_mark(int key)
{
 return key == ESC ? 'E' : key == ENTER ? 'R' : key == PGUP ? 'U' : key == PGDN ? 'D' : (char)toupper(key);
}

/** every_row_has_its_places - Each byte of each row is the key it names, or none. */
static void every_row_has_its_places(void)
{
 size_t i;

 for (i = 0; i < sizeof places / sizeof *places; i++) {
  char got[120];
  WpeNetPlace p[8];
  int k, n = wpe_net_row_places(places[i].row, places[i].letters, words, p, 8);

  memset(got, '.', sizeof got);
  got[strlen(places[i].row)] = '\0';
  for (k = 0; k < n; k++)
   memset(got + p[k].at, key_mark(p[k].key), (size_t)p[k].len);
  if (strcmp(got, places[i].under)) fprintf(stderr, "%s\n%s\n", places[i].row, got);
  check("a row's keys lie where it names them", !strcmp(got, places[i].under));
  check("no more places than there is room for", wpe_net_row_places(places[i].row, places[i].letters, words, p, 1) <= 1);
 }
}

/** the_click_at_rest - A click where he clicked before, on a key that came there since, is not at once an answer. */
static void the_click_at_rest(void)
{
 WpeNetRest rest = { 0, 0, 0, 0, 0 };

 check("the first click counts", wpe_net_click_counts(&rest, 5, 9, PGDN, 0));
 check("the same again counts", wpe_net_click_counts(&rest, 5, 9, PGDN, 0));
 check("another key under it does not at once", !wpe_net_click_counts(&rest, 6, 9, 'Y', 0));
 check("nor one more click at once", !wpe_net_click_counts(&rest, 6, 9, 'Y', 0));
 check("nor the next", !wpe_net_click_counts(&rest, 6, 9, 'Y', 0));
 check("told, and after a second it does", wpe_net_click_counts(&rest, 6, 9, 'Y', 1));
 check("changed, and after a second it does", wpe_net_click_counts(&rest, 6, 9, 'N', 1));
 check("another place counts at once", wpe_net_click_counts(&rest, 20, 9, 'N', 0));
 check("another row too", wpe_net_click_counts(&rest, 20, 8, 'Y', 0));
 check("a click beside the words", wpe_net_click_counts(&rest, 30, 9, 0, 1));
 check("then one on them counts", wpe_net_click_counts(&rest, 31, 9, 'Y', 1));
 check("a click on no answer", wpe_net_click_counts(&rest, 40, 9, 0, 1));
 check("and an answer that came to that very cell does not count at once", !wpe_net_click_counts(&rest, 40, 9, 'Y', 0));
}

int main(void)
{
 the_table();
 every_cell();
 every_row_has_its_places();
 the_click_at_rest();
 if (fails) { fprintf(stderr, "test_askkey: %d of %d failed\n", fails, rows); return 1; }
 printf("test_askkey: %d checks\n", rows);
 return 0;
}
