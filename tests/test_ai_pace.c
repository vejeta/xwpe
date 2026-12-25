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

int main(void)
{
 the_table();
 slow_projects();
 at_the_limit();
 a_burst();
 every_machine();
 if (fails) { fprintf(stderr, "test_ai_pace: %d of %d failed\n", fails, rows); return 1; }
 printf("test_ai_pace: %d checks\n", rows);
 return 0;
}
