/* test_click_time.c -- unit for when two presses are one double click
 * (we_click.h).
 *
 * What the user sees: two clicks pressed together are a double click however
 * late the editor reads them, also across the moment the display server's
 * millisecond count, which is 32 bits long, starts again at 0 (after 49.7
 * days), and two clicks pressed apart are two clicks.
 */
#include <stdio.h>
#include <string.h>

#include "linebuf.h"
#include "../we_click.h"

static int failures;

static void expect(const char *what, int got, int want)
{
 if (got != want)
 {
  printf("FAIL %s: got %d, want %d\n", what, got, want);
  failures++;
 }
}

/* A press the server timed at @ms. */
static EClickWhen served(unsigned long ms)
{
 EClickWhen when;

 memset(&when, 0, sizeof when);
 e_click_stamp(&when, ms);
 return when;
}

/* A press read at @ms of this machine, the @serial-th, waiting behind @behind. */
static EClickWhen read_at(uint32_t ms, uint32_t serial, uint32_t behind)
{
 EClickWhen when;

 memset(&when, 0, sizeof when);
 when.ms = ms;
 when.serial = serial;
 when.behind = behind;
 return when;
}

static void same_run(const char *what, EClickWhen first, EClickWhen second,
                     int want)
{
 expect(what, e_click_same_run(&first, &second), want);
}

static void made_by(const char *what, EClickWhen when, uint32_t ms, int want)
{
 expect(what, e_click_made_by(&when, ms), want);
}

int main(void)
{
 same_run("together", served(1000), served(1100), 1);
 same_run("the interval's end", served(1000), served(1000 + E_DCLICK_MS), 1);
 same_run("just apart", served(1000), served(1001 + E_DCLICK_MS), 0);
 same_run("together across the wrap", served(0xffffff00UL), served(0x40UL), 1);
 same_run("apart across the wrap", served(0xffffff00UL), served(0x400UL), 0);
 same_run("the earlier one second", served(1100), served(1000), 0);
 same_run("two clocks", served(1000), read_at(1000, 2, 1), 0);
 same_run("no server time counts as read", served(0), read_at(100, 2, 0), 1);
 same_run("read late, was waiting", read_at(1000, 1, 0), read_at(9000, 2, 1), 1);
 same_run("read late, not waiting", read_at(1000, 1, 0), read_at(9000, 2, 0), 0);
 same_run("waiting behind another click", read_at(1000, 1, 0),
          read_at(9000, 3, 2), 0);
 same_run("a server time takes no notice of waiting", served(1000),
          served(9000), 0);
 made_by("made before the screen changed", served(1000), 5000, 1);
 made_by("the last press it held", served(5000), 5000, 1);
 made_by("made after", served(5001), 5000, 0);
 made_by("before, across the wrap", served(0xffffff00UL), 0x40, 1);
 made_by("after, across the wrap", served(0x40UL), 0xffffff00UL, 0);
 made_by("no server time says nothing", read_at(10, 1, 0), 5000, 0);
 if (failures)
  return 1;
 printf("test_click_time: all passed\n");
 return 0;
}
