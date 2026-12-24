/* @scenario SC-ai-agent-186 */
/* test_ai_record.c -- the record's rules over every run of events of two editors on one file.
 *
 * Two editors A and B hold a record each and share the file F.  A run is a short list of events, each by one of the
 * two: a turn, a read, the end of a turn (which notes the live session's reads again), a clear, a save, a refusal of
 * the session word, a new session word; and three that belong to nobody: an older editor that rewrites F without
 * names (and says one more turn), the clock set back, the file gone.  Every run of up to XWPE_REC_LEN events (5 by
 * default, 6 takes minutes) is played, with at most three saves; then each editor ends a turn and saves, twice.  Held:
 *   1. both editors and the file hold the same record;
 *   2. every turn born since the newest clear is there (an older editor's included); none before it, unless an
 *      older editor held it;
 *   3. every source of a live session is there, and every source noted since the clear, and no other;
 *   4. the word is the newest one made since the clear that was not refused;
 *   5. before the saves: joining in the other order, in another grouping and twice gives the same record.
 * Checks 2 (exactly) to 4 are held for runs without the older editor and the file gone, which lose the rules by design.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

#include "../we_ai_record.h"

#define MAXRUN 8
#define MAXTURNS 200
#define NPER 7                                   /* per editor kinds */
#define K_OLDER (NPER * 2)
#define K_BACK  (NPER * 2 + 1)
#define K_GONE  (NPER * 2 + 2)
#define NKINDS  (NPER * 2 + 3)

enum { K_TURN, K_READ, K_END, K_CLEAR, K_SAVE, K_REFUSE, K_WORD };

static unsigned long g_clock = 100;
static unsigned g_seq;
static int g_failed;
static unsigned long g_runs;

typedef struct {
 WpeRec mem[2], file;
 int legacy_n, gone;                          /* the file is an older editor's (turns only) or gone */
 int legacy_role[MAXRUN]; char legacy_text[MAXRUN][48]; char *legacy_ptr[MAXRUN];
 char last_seen[2][WPE_REC_NAME_MAX]; int seen_file[2];
 unsigned counter[2];
 char live[2][8][8]; int nlive[2];            /* the sources of each editor's live session */
 /* the oracle */
 char turns[64][WPE_REC_NAME_MAX]; int nturns;
 char older_texts[8][48]; int nolder;
 char reads[64][2][WPE_REC_NAME_MAX]; int nreads;
 char words[32][2][WPE_REC_NAME_MAX]; int nwords;
 char refused[32][WPE_REC_NAME_MAX]; int nrefused;
 char clear[WPE_REC_NAME_MAX];
 int older, gone_seen, back_seen, older_cleared;
} Run;

static void fresh_name(Run *r, int e, char *out)
{
 wpe_rec_name_new(&r->mem[e], g_clock, (unsigned)e, ++g_seq, out, WPE_REC_NAME_MAX);
 g_clock++;
}

static void copy_rec(WpeRec *out, const WpeRec *x)
{
 memset(out, 0, sizeof *out);
 wpe_rec_join(out, x, MAXTURNS);
}

static void note_last_seen(Run *r, int e)
{
 const WpeRec *m = &r->mem[e];

 r->seen_file[e] = 1;
 r->last_seen[e][0] = 0;
 if (m->n) strcpy(r->last_seen[e], m->t[m->n - 1].name);
}

static void save(Run *r, int e)
{
 if (r->gone) {
  if (r->seen_file[e]) wpe_rec_clear_gone(&r->mem[e], r->last_seen[e][0] ? r->last_seen[e] : NULL);
  wpe_rec_free(&r->file);
  r->gone = 0;
 }
 if (r->legacy_n) {
  wpe_rec_adopt(&r->mem[e], r->legacy_n, r->legacy_role, r->legacy_ptr, g_clock, (unsigned)e, &r->counter[e]);
  wpe_rec_free(&r->file);
  r->legacy_n = 0;
 } else {
  wpe_rec_join(&r->mem[e], &r->file, MAXTURNS);
  wpe_rec_free(&r->file);
 }
 copy_rec(&r->file, &r->mem[e]);
 note_last_seen(r, e);
}

static void older_write(Run *r)
{
 int i, n = 0;

 if (r->gone) return;
 if (r->legacy_n) n = r->legacy_n;
 else for (i = 0; i < r->file.n && n < MAXRUN - 1; i++, n++) {
  r->legacy_role[n] = r->file.t[i].role;
  snprintf(r->legacy_text[n], sizeof r->legacy_text[n], "%s", r->file.t[i].text);
  r->legacy_ptr[n] = r->legacy_text[n];
 }
 r->legacy_role[n] = 0;                                  /* and one turn of its own */
 snprintf(r->legacy_text[n], sizeof r->legacy_text[n], "older%lu", g_clock);
 r->legacy_ptr[n] = r->legacy_text[n];
 strcpy(r->older_texts[r->nolder++], r->legacy_text[n]);
 r->legacy_n = n + 1;
 r->older = 1;
}

static void live_add(Run *r, int e, const char *src)
{
 int i;

 for (i = 0; i < r->nlive[e]; i++)
  if (!strcmp(r->live[e][i], src)) return;
 strcpy(r->live[e][r->nlive[e]++], src);
}

static void turn_ended(Run *r, int e, const char *name)
{
 int i;

 for (i = 0; i < r->nlive[e]; i++) wpe_rec_note_read(&r->mem[e], r->live[e][i], name);
}

static void event(Run *r, int ev)
{
 char name[WPE_REC_NAME_MAX], text[96];
 int e = ev % 2, k = ev / 2;

 if (ev == K_OLDER) { older_write(r); return; }
 if (ev == K_BACK) { g_clock = g_clock > 10 ? g_clock - 10 : 1; r->back_seen = 1; return; }
 if (ev == K_GONE) { if (!r->gone) { r->gone = 1; r->gone_seen = 1; r->legacy_n = 0; } return; }
 fresh_name(r, e, name);
 switch (k) {
 case K_TURN:
  snprintf(text, sizeof text, "t%s", name);
  wpe_rec_add_turn(&r->mem[e], 0, text, name);
  strcpy(r->turns[r->nturns++], name);
  break;
 case K_READ:
  snprintf(text, sizeof text, "src%u", g_seq % 3);
  wpe_rec_note_read(&r->mem[e], text, name);
  live_add(r, e, text);
  strcpy(r->reads[r->nreads][0], text); strcpy(r->reads[r->nreads][1], name); r->nreads++;
  break;
 case K_END:
  snprintf(text, sizeof text, "a%s", name);
  wpe_rec_add_turn(&r->mem[e], 1, text, name);
  strcpy(r->turns[r->nturns++], name);
  turn_ended(r, e, name);
  break;
 case K_CLEAR:
  wpe_rec_clear(&r->mem[e], name);
  if (wpe_rec_name_cmp(name, r->clear) > 0) strcpy(r->clear, name);
  r->nlive[e] = 0;                           /* its own session is cleared */
  if (r->nolder) r->older_cleared = 1;       /* the user cleared what an older editor said (or it was in the file: it is not kept) */
  r->legacy_n = 0;
  save(r, e);                                /* a clear is written at once */
  break;
 case K_SAVE:
  save(r, e);
  break;
 case K_REFUSE:
  if (wpe_rec_word(&r->mem[e])) {
   strcpy(r->refused[r->nrefused++], wpe_rec_word(&r->mem[e]));
   wpe_rec_refuse(&r->mem[e], r->refused[r->nrefused - 1], name);
  }
  break;
 case K_WORD:
  snprintf(text, sizeof text, "w%s", name);
  wpe_rec_set_word(&r->mem[e], text, name);
  strcpy(r->words[r->nwords][0], text); strcpy(r->words[r->nwords][1], name); r->nwords++;
  turn_ended(r, e, name);                    /* a word is recorded: the session's reads are noted again */
  break;
 }
}

static int born_since(const char *name, const char *clear)
{
 return !*clear || wpe_rec_name_cmp(name, clear) >= 0;
}

static void say(const char *what, const int *run, int n)
{
 int i;
 static const char kinds[] = "TRECSXW";

 fprintf(stderr, "FAIL %s:", what);
 for (i = 0; i < n; i++) {
  if (run[i] == K_OLDER) fprintf(stderr, " Old");
  else if (run[i] == K_BACK) fprintf(stderr, " Back");
  else if (run[i] == K_GONE) fprintf(stderr, " Gone");
  else fprintf(stderr, " %c%c", kinds[run[i] / 2], "AB"[run[i] % 2]);
 }
 fprintf(stderr, "\n");
 g_failed++;
}

static int has_name(const WpeRec *x, const char *name)
{
 int i;

 for (i = 0; i < x->n; i++)
  if (!strcmp(x->t[i].name, name)) return 1;
 return 0;
}

static int has_text(const WpeRec *x, const char *text)
{
 int i;

 for (i = 0; i < x->n; i++)
  if (!strcmp(x->t[i].text, text)) return 1;
 return 0;
}

static int has_read(const WpeRec *x, const char *src)
{
 int i;

 for (i = 0; i < x->nread; i++)
  if (!strcmp(x->read[i], src)) return 1;
 return 0;
}

static void check_orders(const WpeRec *x, const WpeRec *y, const int *run, int n)
{
 WpeRec a, b, again;

 copy_rec(&a, x); wpe_rec_join(&a, y, MAXTURNS);
 copy_rec(&b, y); wpe_rec_join(&b, x, MAXTURNS);
 if (!wpe_rec_equal(&a, &b)) say("the order of a join matters", run, n);
 copy_rec(&again, &a); wpe_rec_join(&again, x, MAXTURNS);
 if (!wpe_rec_equal(&again, &a)) say("a join twice is not the same", run, n);
 wpe_rec_free(&a); wpe_rec_free(&b); wpe_rec_free(&again);
}

static void check_assoc(const WpeRec *x, const WpeRec *y, const WpeRec *z, const int *run, int n)
{
 WpeRec l, yz, r;

 copy_rec(&l, x); wpe_rec_join(&l, y, MAXTURNS); wpe_rec_join(&l, z, MAXTURNS);
 copy_rec(&yz, y); wpe_rec_join(&yz, z, MAXTURNS);
 copy_rec(&r, x); wpe_rec_join(&r, &yz, MAXTURNS);
 if (!wpe_rec_equal(&l, &r)) say("a join is not associative", run, n);
 wpe_rec_free(&l); wpe_rec_free(&yz); wpe_rec_free(&r);
}

static void check_words(Run *r, const int *run, int n)
{
 int i;
 const char *newest = NULL, *wordborn = "";

 for (i = 0; i < r->nwords; i++)
  if (born_since(r->words[i][1], r->clear) && wpe_rec_name_cmp(r->words[i][1], wordborn) > 0) {
   int refused = 0, j;                       /* a word the engine refused is not one: the newest of the others is */
   for (j = 0; j < r->nrefused; j++) if (!strcmp(r->refused[j], r->words[i][0])) refused = 1;
   if (refused) continue;
   newest = r->words[i][0]; wordborn = r->words[i][1];
  }
 if (newest) {
  if (!wpe_rec_word(&r->file) || strcmp(wpe_rec_word(&r->file), newest))
   say("the session word is not the newest one that was not refused", run, n);
 } else if (wpe_rec_word(&r->file)) say("a session word came from nowhere, was refused, or survived a clear", run, n);
}

static void check_reads(Run *r, const int *run, int n)
{
 int i, e;

 for (e = 0; e < 2; e++)
  for (i = 0; i < r->nlive[e]; i++)
   if (!has_read(&r->file, r->live[e][i])) say("a live session's source is not in the set", run, n);
 for (i = 0; i < r->nreads; i++) {
  int want = 0, j, k;                        /* noted since the clear, or in a live session */
  for (j = 0; j < r->nreads; j++)
   if (!strcmp(r->reads[j][0], r->reads[i][0]) && born_since(r->reads[j][1], r->clear)) want = 1;
  for (e = 0; e < 2; e++)
   for (k = 0; k < r->nlive[e]; k++) if (!strcmp(r->live[e][k], r->reads[i][0])) want = 1;
  if (want != has_read(&r->file, r->reads[i][0])) say("a source is missing or came back", run, n);
 }
}

static void check_final(Run *r, const int *run, int n)
{
 int i;

 if (!wpe_rec_equal(&r->mem[0], &r->mem[1]) || !wpe_rec_equal(&r->mem[0], &r->file)) {
  say("the editors and the file do not hold the same", run, n);
  return;
 }
 if (r->gone_seen || r->back_seen) return;           /* a file that was taken away and a clock that went back are not ruled */
 for (i = 0; i < r->nturns; i++)
  if (born_since(r->turns[i], r->clear) && !has_name(&r->file, r->turns[i])) say("a turn is missing", run, n);
 for (i = 0; i < r->nolder && !r->older_cleared; i++)
  if (!has_text(&r->file, r->older_texts[i])) say("an older editor's turn is missing", run, n);
 if (r->older) return;
 for (i = 0; i < r->nturns; i++)
  if (!born_since(r->turns[i], r->clear) && has_name(&r->file, r->turns[i])) say("a cleared turn came back", run, n);
 check_reads(r, run, n);
 check_words(r, run, n);
}

static void play(const int *run, int n)
{
 Run *r;
 int i, saves = 0, s;
 WpeRec c0, c1, cf;

 for (i = 0; i < n; i++)
  if (run[i] < K_OLDER && (run[i] / 2 == K_SAVE || run[i] / 2 == K_CLEAR)) saves++;
 if (saves > 3) return;
 r = calloc(1, sizeof *r);
 for (i = 0; i < n; i++) event(r, run[i]);
 if (!r->legacy_n && !r->gone) {
  copy_rec(&c0, &r->mem[0]); copy_rec(&c1, &r->mem[1]); copy_rec(&cf, &r->file);
  check_orders(&c0, &c1, run, n);
  check_orders(&c0, &cf, run, n);
  check_assoc(&c0, &c1, &cf, run, n);
  wpe_rec_free(&c0); wpe_rec_free(&c1); wpe_rec_free(&cf);
 }
 for (s = 0; s < 4; s++) {
  char name[WPE_REC_NAME_MAX];
  int e = s % 2;
  if (s < 2) { fresh_name(r, e, name); turn_ended(r, e, name); }   /* each editor ends a turn, then saves */
  save(r, e);
 }
 check_final(r, run, n);
 wpe_rec_free(&r->mem[0]); wpe_rec_free(&r->mem[1]); wpe_rec_free(&r->file);
 free(r);
 g_runs++;
}

static void walk(int *run, int at, int len)
{
 int k;

 if (at == len) { play(run, len); return; }
 for (k = 0; k < NKINDS; k++) { run[at] = k; walk(run, at + 1, len); }
}

#define EV(kind, ed) ((kind) * 2 + (ed))

/** fill_sources - @n sources named from @tag, stamped from @base, put into @r. */
static void fill_sources(WpeRec *r, char tag, int n, int base)
{
 char src[64], at[WPE_REC_NAME_MAX];
 int i;

 for (i = 0; i < n; i++) {
  snprintf(src, sizeof src, "file %c%03d", tag, i);
  snprintf(at, sizeof at, "%x-0-%c", base + i, tag);
  wpe_rec_note_read(r, src, at);
 }
}

/** Past the bound of sources the join gives the same record in either order and when done twice. */
static void check_bound_orders(void)
{
 static const int sizes[][2] = { { 30, 30 }, { 40, 40 }, { 64, 64 }, { 64, 1 }, { 1, 64 } };
 int k, run[1] = { 0 };

 for (k = 0; k < 5; k++) {
  WpeRec a, b, ab, ba, again;
  memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
  fill_sources(&a, 'a', sizes[k][0], 100);
  fill_sources(&b, 'b', sizes[k][1], 300);
  copy_rec(&ab, &a); wpe_rec_join(&ab, &b, MAXTURNS);
  copy_rec(&ba, &b); wpe_rec_join(&ba, &a, MAXTURNS);
  if (!wpe_rec_equal(&ab, &ba)) { fprintf(stderr, "sizes %d+%d: the order matters\n", sizes[k][0], sizes[k][1]); say("sources", run, 0); }
  copy_rec(&again, &ab); wpe_rec_join(&again, &a, MAXTURNS);
  if (!wpe_rec_equal(&again, &ab)) { fprintf(stderr, "sizes %d+%d: twice is not the same\n", sizes[k][0], sizes[k][1]); say("sources", run, 0); }
  wpe_rec_join(&again, &b, MAXTURNS);
  if (!wpe_rec_equal(&again, &ab)) { fprintf(stderr, "sizes %d+%d: joined with b again differs\n", sizes[k][0], sizes[k][1]); say("sources", run, 0); }
  wpe_rec_free(&a); wpe_rec_free(&b); wpe_rec_free(&ab); wpe_rec_free(&ba); wpe_rec_free(&again);
 }
}

/** The sources that do not fit are not dropped quietly: the set becomes the unknown mark, whichever way they came. */
static void check_bounds(void)
{
 WpeRec a, b;
 char src[64], at[WPE_REC_NAME_MAX], *text;
 int i;
 const int run[1] = { 0 };

 memset(&a, 0, sizeof a);
 memset(&b, 0, sizeof b);
 for (i = 0; i < 40; i++) {
  snprintf(src, sizeof src, "file a%02d", i); snprintf(at, sizeof at, "%x-0-0", 100 + i);
  wpe_rec_note_read(&a, src, at);
  snprintf(src, sizeof src, "file b%02d", i); snprintf(at, sizeof at, "%x-0-1", 200 + i);
  wpe_rec_note_read(&b, src, at);
 }
 wpe_rec_join(&a, &b, MAXTURNS);
 text = wpe_rec_read_text(&a);
 if (!text || strcmp(text, WPE_AI_SESSION_READ_UNKNOWN)) say("80 sources joined are not the unknown mark", run, 0);
 free(text);
 wpe_rec_free(&a);
 memset(&a, 0, sizeof a);
 for (i = 0; i < 12; i++) {                      /* each one fits, all of them together do not fit the text */
  snprintf(src, sizeof src, "file with a long name number %02d, longer still than a short one", i);
  snprintf(at, sizeof at, "%x-0-0", 300 + i);
  wpe_rec_note_read(&a, src, at);
 }
 text = wpe_rec_read_text(&a);
 if (!text || strcmp(text, WPE_AI_SESSION_READ_UNKNOWN)) say("sources that do not fit the text are left out quietly", run, 0);
 free(text);
 wpe_rec_free(&a);
 wpe_rec_free(&b);
}

int main(void)
{
 check_bounds();
 check_bound_orders();
 int run[MAXRUN], len, max = 5;
 const char *env = getenv("XWPE_REC_LEN");

 if (env && atoi(env) > 0 && atoi(env) <= MAXRUN) max = atoi(env);
 {   /* the runs a judge found by hand, and the ones that followed */
  int two_clears[] = { EV(K_CLEAR, 0), EV(K_CLEAR, 0), EV(K_TURN, 1), EV(K_SAVE, 0), EV(K_SAVE, 1) };
  int refused_then_new[] = { EV(K_WORD, 0), EV(K_REFUSE, 0), EV(K_WORD, 1), EV(K_TURN, 1), EV(K_SAVE, 0) };
  int older_editor[] = { EV(K_TURN, 0), EV(K_SAVE, 0), K_OLDER, EV(K_TURN, 1), EV(K_SAVE, 1), EV(K_SAVE, 0) };
  int live_session[] = { EV(K_READ, 1), EV(K_CLEAR, 0), EV(K_END, 1), EV(K_SAVE, 1), EV(K_SAVE, 0) };
  int clock_back[] = { EV(K_CLEAR, 0), K_BACK, EV(K_TURN, 0), EV(K_SAVE, 0), EV(K_SAVE, 1) };
  int older_after_clear[] = { EV(K_TURN, 0), EV(K_SAVE, 0), EV(K_CLEAR, 1), K_OLDER, EV(K_SAVE, 0) };
  play(two_clears, 5); play(refused_then_new, 5); play(older_editor, 6); play(live_session, 5);
  play(clock_back, 5); play(older_after_clear, 5);
 }
 for (len = 1; len <= max; len++) walk(run, 0, len);
 printf("%lu runs, %d failed\n", g_runs, g_failed);
 return g_failed ? 1 : 0;
}
