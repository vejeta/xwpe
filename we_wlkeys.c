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
 * 512 KB for the life of the editor.
 */
#include <stdlib.h>
#include <string.h>

#include "we_testseam.h"
#include "we_wlkeys.h"

typedef struct
{
 int code;
 int is_char;
} WlKey;

static WlKey *keys;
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
 WlKey *bigger;
 int want = wlkeys_next_capacity();
 int i;

 if (want > WPE_WLKEYS_MAX)
  return 0;
 if (wlkeys_fault_refuses())
  return 0;
 bigger = malloc((size_t)want * sizeof *bigger);
 if (bigger == NULL)
  return 0;
 for (i = 0; i < count; i++)
  bigger[i] = keys[(head + i) % capacity];
 free(keys);
 keys = bigger;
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

void wpe_wlkeys_add(int code, int is_char)
{
 if (code == 0)
  return;
 n_added++;
 if (count == capacity && !wlkeys_grow())
 {
  wlkeys_refuse();
  return;
 }
 keys[(head + count) % capacity].code = code;
 keys[(head + count) % capacity].is_char = is_char;
 count++;
}

int wpe_wlkeys_next(int *is_char)
{
 int code;

 if (count == 0)
  return 0;
 code = keys[head].code;
 if (is_char)
  *is_char = keys[head].is_char;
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

 for (i = at; i + 1 < count; i++)
  keys[(head + i) % capacity] = keys[(head + i + 1) % capacity];
 count--;
}

int wpe_wlkeys_take(int (*is_it)(int code, int is_char, void *arg), void *arg)
{
 int i;
 int code;

 for (i = 0; i < count; i++)
 {
  WlKey *k = &keys[(head + i) % capacity];

  if (is_it(k->code, k->is_char, arg))
  {
   code = k->code;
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

void wpe_wlkeys_end(void)
{
 free(keys);
 keys = NULL;
 capacity = 0;
 head = 0;
 count = 0;
 n_added = n_taken = n_refused = n_dropped = n_refused_told = 0;
 fault_from = 0;
 growths_made = 0;
}
