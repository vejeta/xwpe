/* test_ai_pace.c -- unit test for how many projects the next start of git asks about (we_ai_pace.c).
 *
 * A machine is a fixed cost of a start and a cost of each project.  Covers: a quick one, a busy one, a slow git, a
 * slow start, one that changes in the middle, one that runs into the limit; and every machine of a grid: no start
 * comes near the limit unless a single project does, and a start that is dear alone never keeps the size at one.
 */
#include <stdio.h>
#include <string.h>

#include "linebuf.h"
#include "../we_ai_pace.h"

#define LIMIT_MS 10000
#define MOST     32
#define PROJECTS 101
#define TRIED_MS 8000            /* the longest a start may take that tries twice the size of the first */

static int fails, rows;

static void check(const char *row, int ok)
{
 rows++;
 if (ok) return;
 fails++;
 fprintf(stderr, "FAIL: %s\n", row);
}

typedef struct { long fixed, each; } Machine;
typedef struct { int starts, biggest, ran_out; long longest; char sizes[400]; } Look;

/** look - Ask about @n projects on @m; from project @change_at on, the machine is @then. */
static Look look(Machine m, int n, int change_at, Machine then)
{
 WpePace p;
 Look l;
 int at, k, next = 1;
 long ms;

 memset(&l, 0, sizeof l);
 wpe_pace_begin(&p, LIMIT_MS, MOST);
 for (at = 0; at < n; at += k) {
  const Machine *now = at >= change_at ? &then : &m;

  k = n - at < next ? n - at : next;
  ms = now->fixed + k * now->each;
  if (ms >= LIMIT_MS) { ms = LIMIT_MS; l.ran_out++; }
  next = wpe_pace_next(&p, k, ms);
  l.starts++;
  if (k > l.biggest) l.biggest = k;
  if (ms > l.longest) l.longest = ms;
  if (strlen(l.sizes) + 5 < sizeof l.sizes) sprintf(l.sizes + strlen(l.sizes), "%d ", k);
 }
 return l;
}

static const struct {
 const char *what;
 Machine m;
 int change_at;
 Machine then;
 int starts;
 long longest;
 const char *sizes;
} table[] = {
 { "a quick machine",                  { 100, 5 },    PROJECTS, { 0, 0 },      8,  260,  "1 2 4 8 16 32 32 6 " },
 { "a busy machine",                   { 1700, 10 },  PROJECTS, { 0, 0 },      8,  2020, "1 2 4 8 16 32 32 6 " },
 { "a machine whose starts take 4 s",  { 3900, 10 },  PROJECTS, { 0, 0 },      8,  4220, "1 2 4 8 16 32 32 6 " },
 { "a machine whose starts take 4.5 s", { 4500, 10 }, PROJECTS, { 0, 0 },      9,  4820, "1 0 2 4 8 16 32 32 6 " },
 { "a slow git",                       { 300, 200 },  PROJECTS, { 0, 0 },      11, 4300, "1 2 4 8 16 10 10 10 10 20 10 " },
 { "a slow git on a busy machine",     { 1700, 200 }, PROJECTS, { 0, 0 },      12, 5700, "1 2 4 8 10 10 10 10 20 10 10 6 " },
 { "a quick one that gets busy",       { 100, 5 },    15,       { 1700, 10 },  8,  2020, "1 2 4 8 16 32 32 6 " },
 { "a quick one whose git gets slow",  { 100, 5 },    15,       { 300, 200 },  12, 4300, "1 2 4 8 16 9 10 10 10 10 20 1 " },
 { "a busy one that gets quick",       { 1700, 200 }, 15,       { 100, 5 },    8,  3300, "1 2 4 8 10 20 32 24 " },
};
#define TABLE ((int)(sizeof table / sizeof table[0]))

/* @scenario SC-ai-contain-r5-facts-pace */
static void the_table(void)
{
 int i;

 for (i = 0; i < TABLE; i++) {
  Look l = look(table[i].m, PROJECTS, table[i].change_at, table[i].then);
  int ok = l.starts == table[i].starts && l.longest == table[i].longest && !strcmp(l.sizes, table[i].sizes) && !l.ran_out;

  check(table[i].what, ok);
  if (!ok) fprintf(stderr, "  %d starts, the longest %ld ms: %s\n", l.starts, l.longest, l.sizes);
 }
}

/** slow_projects - Five seconds each: one at a time, no start is lost, and the starts with none cost little. */
static void slow_projects(void)
{
 Machine m = { 100, 5000 };
 Look l = look(m, PROJECTS, PROJECTS, m);

 check("projects of five seconds each are asked one by one", l.biggest == 1 && l.ran_out == 0 && l.longest == 5100);
 check("and the starts with none are a few", l.starts <= PROJECTS + PROJECTS / 3);
}

/** at_the_limit - A start that ran out: half of it, and never that size again. */
static void at_the_limit(void)
{
 WpePace p;
 int i, k = 1, below = 1;

 wpe_pace_begin(&p, LIMIT_MS, MOST);
 while (k < 16) k = wpe_pace_next(&p, k, 100);
 check("half as many after a start that ran out", wpe_pace_next(&p, 16, LIMIT_MS) == 8);
 for (i = 0, k = 8; i < 20; i++) {
  k = wpe_pace_next(&p, k, 100);
  if (k >= 16) below = 0;
 }
 check("never the size that ran out again", below && k == 15);
 wpe_pace_begin(&p, LIMIT_MS, MOST);
 check("one project that runs out alone", wpe_pace_next(&p, 1, LIMIT_MS) == 1 && wpe_pace_next(&p, 1, 100) == 1);
}

/** a_burst - Another program held one start up for six seconds: the size is not small for ever. */
static void a_burst(void)
{
 WpePace p;
 int i, k = 2, biggest = 0;

 wpe_pace_begin(&p, LIMIT_MS, MOST);
 (void)wpe_pace_next(&p, 1, 2400);
 k = wpe_pace_next(&p, k, 8400);
 check("after the held up start one project", k == 1);
 for (i = 0; i < 10; i++) {
  k = wpe_pace_next(&p, k, 2400 + 10 * k);
  if (k > biggest) biggest = k;
 }
 check("and many again", biggest == MOST);
}

/* ---- a load that jumps: each start takes from a quarter of its time to four times as long ---- */

#define LOOKS 4000

static unsigned long dice;

/** jumped - What @ms is under a load that jumps.  The dice are the same in every run of this test. */
static long jumped(long ms)
{
 static const int of_ten[] = { 5, 7, 10, 14, 20 };
 int i;

 for (i = 0; i < 2; i++) {
  dice = (dice * 1103515245UL + 12345UL) & 0x7fffffffUL;
  ms = ms * of_ten[(dice >> 16) % 5] / 10;
 }
 return ms;
}

typedef struct { int lost, starts; long longest_s, all_s; } Load;

/** before - The rule before: all of a start's time was the projects', and any start that ran out ended the look. */
static int before(int k, long ms)
{
 long most = (long)k * 8, fit = ms > 0 ? (long)k * (LIMIT_MS / 5) / ms : most;

 if (fit > most) fit = most;
 if (fit > MOST) fit = MOST;
 return fit < 1 ? 1 : (int)fit;
}

/** under_load - Many looks at 101 projects on @m; a look is lost when a start that ends it ran out. */
static Load under_load(Machine m, int old)
{
 WpePace p;
 Load l;
 int look_no, at, k, next, over, lost;
 long ms, all;

 memset(&l, 0, sizeof l);
 dice = 20261225UL;
 for (look_no = 0; look_no < LOOKS; look_no++) {
  wpe_pace_begin(&p, LIMIT_MS, MOST);
  for (at = 0, next = 1, all = 0, lost = 0; !lost && at < PROJECTS; at += over) {
   k = PROJECTS - at < next ? PROJECTS - at : next;
   ms = jumped(m.fixed + k * m.each);
   over = k;
   if (ms >= LIMIT_MS) {             /* what was answered before the cut is kept; here: nothing */
    ms = LIMIT_MS;
    lost = old || k == 1;
    over = 0;
   }
   next = old ? before(k, ms) : wpe_pace_next(&p, k, ms);
   all += ms;
   l.starts++;
  }
  l.lost += lost;
  if (lost) continue;                /* it ended early: its time is no time of a look */
  l.all_s += all / 1000;
  if (all / 1000 > l.longest_s) l.longest_s = all / 1000;
 }
 return l;
}

/** a_load_that_jumps - No more looks are lost than under the rule before, and he waits no longer. */
static void a_load_that_jumps(int say)
{
 static const struct { const char *what; Machine m; } on[] = {
  { "quick",                       { 100, 5 } },
  { "1.7 s a start",               { 1700, 10 } },
  { "slow git, 0.2 s each",        { 300, 200 } },
  { "slow git on a busy machine",  { 1700, 200 } },
 };
 size_t i;

 for (i = 0; i < sizeof on / sizeof on[0]; i++) {
  Load was = under_load(on[i].m, 1), is = under_load(on[i].m, 0);

  check(on[i].what, is.lost <= was.lost);
  was.all_s /= LOOKS - was.lost;
  is.all_s /= LOOKS - is.lost;
  check("a look that ends takes about as long as before, or less", is.all_s <= was.all_s + 1 + was.all_s / 4);
  if (say)
   printf("%-27s before: %4d of %d lost, %2d starts, %3ld s, at most %3ld s;  now: %4d lost, %2d starts, %3ld s, at most %3ld s\n",
          on[i].what, was.lost, LOOKS, was.starts / LOOKS, was.all_s, was.longest_s,
          is.lost, is.starts / LOOKS, is.all_s, is.longest_s);
 }
}

/** every_machine - A grid of machines that stay as they are. */
static void every_machine(void)
{
 long fixed, each;

 for (fixed = 0; fixed < LIMIT_MS; fixed += 100)
 for (each = 0; fixed + each < LIMIT_MS; each += each < 100 ? 5 : 100) {
  Machine m = { fixed, each };
  Look l = look(m, PROJECTS, PROJECTS, m);
  long alone = fixed + each, most = fixed + (LIMIT_MS - fixed) / 3;    /* two thirds of what a start leaves stay free */

  if (most < TRIED_MS) most = TRIED_MS;
  if (most < alone) most = alone;
  check("no start runs into the limit", l.ran_out == 0);
  check("no start comes near it unless a start alone, or one project, does", l.longest <= most);
  if (alone < TRIED_MS && each <= 15)
   check("nor does one of nearly eight seconds", l.biggest == MOST);
  if (alone <= TRIED_MS / 2 && each <= 50)
   check("a dear start does not keep the size small", l.biggest == MOST);
 }
}

int main(int argc, char **argv)
{
 (void)argv;
 the_table();
 slow_projects();
 at_the_limit();
 a_burst();
 a_load_that_jumps(argc > 1);        /* with a word: the table */
 every_machine();
 if (fails) { fprintf(stderr, "test_ai_pace: %d of %d failed\n", fails, rows); return 1; }
 printf("test_ai_pace: %d checks\n", rows);
 return 0;
}
