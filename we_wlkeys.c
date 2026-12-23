/* we_wlkeys.c -- the one owner of the keys the Wayland compositor delivered.
 *
 * See we_wlkeys.h for the invariants.  Mirror of the X11 backend: Xlib keeps
 * every key event in a queue that grows until the editor reads it; this queue
 * grows the same way, from WPE_WLKEYS_START slots by doubling, up to
 * WPE_WLKEYS_MAX.  Where X11 has no bound but memory, this has the ceiling,
 * so a runaway sender cannot take the machine; a key past it is refused,
 * counted and told.
 *
 * The queue is a ring over one block.  The block never shrinks: at most
 * 256 KB for the life of the editor.
 */
#include <stdlib.h>
#include <string.h>

#include "we_testseam.h"
#include "we_wlkeys.h"

/* A key is its code alone: text and keys do not share a number (we_keycode.h),
   so nothing more has to be remembered about it. */
static int *keys;
static unsigned long *holds;      /* the hold of each key, as the display knew it when it came */
static unsigned long next_hold;   /* the hold the next key added comes with */
static int last_code;             /* the key last taken, and its hold */
static unsigned long last_hold;
static int capacity;
static int head;
static int count;

static long n_added;
static long n_taken;
static long n_refused;
static long n_dropped;
static long n_refused_told;

static int fault_from;     /* first growth that is refused; 0 = none */
static int growths_made;

#ifdef WPE_WLKEYS_TEST_ENTRY
void wpe_wlkeys_refuse_growths_from_for_test(int nth)
{
 fault_from = nth;
}
#endif

/**
 * wlkeys_fault_from - The first growth a test asked to be refused.
 *
 * The unit test's own entry wins; otherwise the fault owner's answer for
 * XWPE_TEST_FAULT=keyq:N, which is 0 unless a test run armed it.
 */
static int wlkeys_fault_from(void)
{
 if (fault_from > 0)
  return fault_from;
 return wpe_test_fault_count(WPE_TEST_FAULT_KEYQ);
}

/**
 * wlkeys_fault_refuses - Whether a test asked this growth to be refused, as
 * when the system has no memory left.
 */
static int wlkeys_fault_refuses(void)
{
 int from = wlkeys_fault_from();

 return from > 0 && growths_made + 1 >= from;
}

/**
 * wlkeys_next_capacity - The size the queue grows to from its present one.
 */
static int wlkeys_next_capacity(void)
{
 if (capacity == 0)
  return WPE_WLKEYS_START;
 return capacity * 2;
}

/**
 * wlkeys_grow - Make room for one more key.
 *
 * Copies the waiting keys, oldest first, to the front of a bigger block.
 * Return: 1 when there is room now, 0 at the ceiling or when the system
 * refused the block (the queue is then as it was).
 */
static int wlkeys_grow(void)
{
 int *bigger;
 unsigned long *bigger_holds;
 int want = wlkeys_next_capacity();
 int i;

 if (want > WPE_WLKEYS_MAX)
  return 0;
 if (wlkeys_fault_refuses())
  return 0;
 bigger = malloc((size_t)want * sizeof *bigger);
 if (bigger == NULL)
  return 0;
 bigger_holds = malloc((size_t)want * sizeof *bigger_holds);
 if (bigger_holds == NULL)
 {
  free(bigger);
  return 0;
 }
 for (i = 0; i < count; i++)
 {
  bigger[i] = keys[(head + i) % capacity];
  bigger_holds[i] = holds[(head + i) % capacity];
 }
 free(keys);
 free(holds);
 keys = bigger;
 holds = bigger_holds;
 capacity = want;
 head = 0;
 growths_made++;
 return 1;
}

/**
 * wlkeys_refuse - Count a key that could not be kept.
 *
 * The only place a key is lost without being read, so the one place the
 * count of refusals moves.  The reader tells the user at its next turn.
 */
static void wlkeys_refuse(void)
{
 n_refused++;
}

void wpe_wlkeys_next_hold(unsigned long hold)
{
 next_hold = hold;
}

void wpe_wlkeys_add(int code)
{
 unsigned long hold = next_hold;

 next_hold = 0;
 if (code == 0)
  return;
 n_added++;
 if (count == capacity && !wlkeys_grow())
 {
  wlkeys_refuse();
  return;
 }
 keys[(head + count) % capacity] = code;
 holds[(head + count) % capacity] = hold;
 count++;
}

int wpe_wlkeys_next(void)
{
 int code;

 if (count == 0)
  return 0;
 code = keys[head];
 last_code = code;
 last_hold = holds[head];
 head = (head + 1) % capacity;
 count--;
 n_taken++;
 return code;
}

/**
 * wlkeys_remove_at - Take the key @at places from the oldest out of the
 * queue, the rest kept in order.
 */
static void wlkeys_remove_at(int at)
{
 int i;

 last_code = keys[(head + at) % capacity];
 last_hold = holds[(head + at) % capacity];
 for (i = at; i + 1 < count; i++)
 {
  keys[(head + i) % capacity] = keys[(head + i + 1) % capacity];
  holds[(head + i) % capacity] = holds[(head + i + 1) % capacity];
 }
 count--;
}

int wpe_wlkeys_take(int (*is_it)(int code, void *arg), void *arg)
{
 int i;
 int code;

 for (i = 0; i < count; i++)
 {
  int k = keys[(head + i) % capacity];

  if (is_it(k, arg))
  {
   code = k;
   wlkeys_remove_at(i);
   n_taken++;
   return code;
  }
 }
 return 0;
}

int wpe_wlkeys_waiting(void)
{
 return count;
}

int wpe_wlkeys_drop_all(void)
{
 int dropped = count;

 n_dropped += count;
 count = 0;
 head = 0;
 return dropped;
}

int wpe_wlkeys_refused_take(void)
{
 int fresh = (int)(n_refused - n_refused_told);

 n_refused_told = n_refused;
 return fresh;
}

void wpe_wlkeys_counts(long *added, long *taken, long *refused, long *dropped)
{
 *added = n_added;
 *taken = n_taken;
 *refused = n_refused;
 *dropped = n_dropped;
}

unsigned long wpe_wlkeys_last_hold(int code)
{
 return (code == last_code) ? last_hold : 0;
}

void wpe_wlkeys_end(void)
{
 free(keys);
 free(holds);
 keys = NULL;
 holds = NULL;
 last_code = 0;
 last_hold = 0;
 capacity = 0;
 head = 0;
 count = 0;
 n_added = n_taken = n_refused = n_dropped = n_refused_told = 0;
 fault_from = 0;
 growths_made = 0;
}
