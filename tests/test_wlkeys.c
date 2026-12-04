/* test_wlkeys.c -- unit test for the Wayland key queue (we_wlkeys.c).
 * Links we_wlkeys.c only; no compositor, no display, always runs.
 *
 * What the user would see go wrong if a rule broke: text typed or pasted
 * while the editor was busy arrives short (a key dropped at 63), arrives in
 * another order, or a key typed twice; or keys are lost with no word.
 *
 * The cases:
 *   order       keys come out in the order they went in, flags kept
 *   growth      many keys wait, the queue grows across its wrap point
 *   take        one key taken from the middle, the others in order, also
 *               when the key is past the block's wrap point
 *   (F5)        The sentence the user reads when a key is refused is not
 *               driven here or by a pyte row: the product reads no fault
 *               variable.  It waits for the test fault owner pass, and is a
 *               manual line in WAYLAND-TESTING.txt until then.
 *   drop        the waiting keys are forgotten and counted
 *   ceiling     past the ceiling a key is refused and counted, and the
 *               refusal is told once (wpe_wlkeys_refused_take)
 *   refused     a growth the system refuses (the owner's test entry) is a
 *               counted refusal, and the keys kept stay readable
 *   interleave  100000 adds and takes mixed: order and the invariant hold
 *
 * The invariant added == taken + dropped + refused + waiting is checked
 * after every case.
 */
#include <stdio.h>
#include <stdlib.h>
#include "linebuf.h"

#include "../we_wlkeys.h"

static int failures;

static void check(int ok, const char *what)
{
 if (!ok)
 {
  printf("FAIL: %s\n", what);
  failures++;
 }
}

/** Whether added == taken + dropped + refused + waiting. */
static int invariant_holds(void)
{
 long added, taken, refused, dropped;

 wpe_wlkeys_counts(&added, &taken, &refused, &dropped);
 return added == taken + dropped + refused + wpe_wlkeys_waiting();
}

static void check_invariant(const char *when)
{
 char what[96];

 snprintf(what, sizeof what, "added == taken + dropped + refused + waiting (%s)", when);
 check(invariant_holds(), what);
}

static void test_order(void)
{
 int is_char = -1;

 wpe_wlkeys_end();
 wpe_wlkeys_add(10, 0);
 wpe_wlkeys_add(0, 0);        /* no key: ignored */
 wpe_wlkeys_add(20, 1);
 wpe_wlkeys_add(30, 0);
 check(wpe_wlkeys_waiting() == 3, "order: 3 wait (code 0 is no key)");
 check(wpe_wlkeys_next(&is_char) == 10 && is_char == 0, "order: first key and flag");
 check(wpe_wlkeys_next(&is_char) == 20 && is_char == 1, "order: second key and flag");
 check(wpe_wlkeys_next(NULL) == 30, "order: third key, no flag asked");
 check(wpe_wlkeys_next(&is_char) == 0, "order: empty queue gives 0");
 check_invariant("order");
 wpe_wlkeys_end();
}

static void test_growth(void)
{
 int i;
 int in_order = 1;

 wpe_wlkeys_end();
 for (i = 1; i <= 200; i++)
  wpe_wlkeys_add(i, i & 1);
 check(wpe_wlkeys_waiting() == 200, "growth: 200 keys kept, none dropped at 63");
 for (i = 1; i <= 200; i++)
 {
  int is_char = -1;

  if (wpe_wlkeys_next(&is_char) != i || is_char != (i & 1))
   in_order = 0;
 }
 check(in_order, "growth: 200 keys back in order");
 check_invariant("growth");

 /* Grow while the ring is wrapped: take most of a small queue, add past
    the end of the block, then force a growth. */
 wpe_wlkeys_end();
 for (i = 1; i <= 60; i++)
  wpe_wlkeys_add(i, 0);
 for (i = 1; i <= 50; i++)
  wpe_wlkeys_next(NULL);
 for (i = 61; i <= 150; i++)
  wpe_wlkeys_add(i, 0);
 in_order = 1;
 for (i = 51; i <= 150; i++)
  if (wpe_wlkeys_next(NULL) != i)
   in_order = 0;
 check(in_order, "growth: order kept across the wrap point");
 check_invariant("growth wrap");
 wpe_wlkeys_end();
}

static int is_code(int code, int is_char, void *arg)
{
 (void)is_char;
 return code == *(int *)arg;
}

static void test_take(void)
{
 int want = 5;
 int i;
 int in_order = 1;

 wpe_wlkeys_end();
 for (i = 1; i <= 9; i++)
  wpe_wlkeys_add(i, 0);
 check(wpe_wlkeys_take(is_code, &want) == 5, "take: the wanted key is returned");
 check(wpe_wlkeys_waiting() == 8, "take: one key less waits");
 check(wpe_wlkeys_take(is_code, &want) == 0, "take: a key already taken is not there");
 for (i = 1; i <= 9; i++)
 {
  if (i == 5)
   continue;
  if (wpe_wlkeys_next(NULL) != i)
   in_order = 0;
 }
 check(in_order, "take: the other keys keep their order");
 check_invariant("take");
 wpe_wlkeys_end();
}

/* A take from the middle of a queue whose oldest key is near the end of the
   block and whose wanted key is past the wrap: the keys after it move down
   across the wrap point, and every other key keeps its place. */
static void test_take_across_the_wrap(void)
{
 int want = 80;
 int i;
 int in_order = 1;

 wpe_wlkeys_end();
 for (i = 1; i <= 60; i++)
  wpe_wlkeys_add(i, 0);
 for (i = 1; i <= 50; i++)
  wpe_wlkeys_next(NULL);
 for (i = 61; i <= 100; i++)    /* the block holds 64: 61..100 wrap past its end */
  wpe_wlkeys_add(i, 0);
 check(wpe_wlkeys_take(is_code, &want) == 80, "wrap take: the key past the wrap is returned");
 check(wpe_wlkeys_waiting() == 49, "wrap take: one key less waits");
 for (i = 51; i <= 100; i++)
 {
  if (i == 80)
   continue;
  if (wpe_wlkeys_next(NULL) != i)
   in_order = 0;
 }
 check(in_order, "wrap take: the other keys keep their order");
 check_invariant("wrap take");
 wpe_wlkeys_end();
}

static void test_drop(void)
{
 int i;

 wpe_wlkeys_end();
 for (i = 1; i <= 70; i++)
  wpe_wlkeys_add(i, 0);
 check(wpe_wlkeys_drop_all() == 70, "drop: all 70 reported");
 check(wpe_wlkeys_waiting() == 0 && wpe_wlkeys_next(NULL) == 0, "drop: nothing waits");
 check_invariant("drop");
 wpe_wlkeys_add(7, 0);
 check(wpe_wlkeys_next(NULL) == 7, "drop: the queue works after a drop");
 check_invariant("after drop");
 wpe_wlkeys_end();
}

static void test_ceiling(void)
{
 int i;
 long added, taken, refused, dropped;

 wpe_wlkeys_end();
 for (i = 1; i <= WPE_WLKEYS_MAX + 10; i++)
  wpe_wlkeys_add(i, 0);
 wpe_wlkeys_counts(&added, &taken, &refused, &dropped);
 check(wpe_wlkeys_waiting() == WPE_WLKEYS_MAX, "ceiling: the ceiling's worth of keys wait");
 check(refused == 10, "ceiling: 10 keys past it are counted as refused");
 check(wpe_wlkeys_refused_take() == 10, "ceiling: the refusal is told with its count");
 check(wpe_wlkeys_refused_take() == 0, "ceiling: and told once");
 check(wpe_wlkeys_next(NULL) == 1, "ceiling: the oldest key is still the first");
 check_invariant("ceiling");
 wpe_wlkeys_end();
}

static void test_refused_growth(void)
{
 int i;
 long added, taken, refused, dropped;

 wpe_wlkeys_end();
 wpe_wlkeys_refuse_growths_from_for_test(2);   /* the doubling to 128 is refused */
 for (i = 1; i <= 100; i++)
  wpe_wlkeys_add(i, 0);
 wpe_wlkeys_counts(&added, &taken, &refused, &dropped);
 check(wpe_wlkeys_waiting() == WPE_WLKEYS_START, "refused: the first block's keys wait");
 check(refused == 100 - WPE_WLKEYS_START, "refused: every key past it is counted");
 check(wpe_wlkeys_refused_take() == 100 - WPE_WLKEYS_START, "refused: told with its count");
 for (i = 1; i <= WPE_WLKEYS_START; i++)
  if (wpe_wlkeys_next(NULL) != i)
   break;
 check(i == WPE_WLKEYS_START + 1, "refused: the keys kept are read in order");
 check_invariant("refused growth");
 wpe_wlkeys_end();
}

static void test_interleave(void)
{
 int next_in = 1;
 int next_out = 1;
 int n;
 int in_order = 1;
 unsigned seed = 12345;

 wpe_wlkeys_end();
 for (n = 0; n < 100000; n++)
 {
  seed = seed * 1103515245u + 12345u;
  if ((seed >> 16) % 3 != 0)
   wpe_wlkeys_add(next_in++, 0);
  else if (wpe_wlkeys_waiting() > 0 && wpe_wlkeys_next(NULL) != next_out++)
   in_order = 0;
 }
 while (wpe_wlkeys_waiting() > 0)
  if (wpe_wlkeys_next(NULL) != next_out++)
   in_order = 0;
 check(in_order, "interleave: 100000 steps, every key once and in order");
 check(next_in == next_out, "interleave: as many out as in");
 check_invariant("interleave");
 wpe_wlkeys_end();
}

int main(void)
{
 test_order();
 test_growth();
 test_take();
 test_take_across_the_wrap();
 test_drop();
 test_ceiling();
 test_refused_growth();
 test_interleave();
 if (failures)
 {
  printf("test_wlkeys: %d failed\n", failures);
  return 1;
 }
 printf("test_wlkeys: ok\n");
 return 0;
}
