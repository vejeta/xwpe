/* test_thumb.c -- unit for the thumb's geometry (we_thumb.h).
 *
 * What the user sees: in a very long file (millions of lines) the thumb of
 * the scrollbar is at the top of its track on the first line and at the end
 * of its track on the last page.  The place is the text's position times the
 * track's length; with 32-bit arithmetic that product wraps for a file of
 * about a million lines and the thumb is drawn in the wrong place.
 */
#include <stdio.h>
#include <stdlib.h>

#include "linebuf.h"
#include "../we_thumb.h"

static int failures;

static void expect(const char *what, long long got, long long want)
{
 if (got != want)
 {
  printf("FAIL %s: got %lld, want %lld\n", what, got, want);
  failures++;
 }
}

/* The thumb of one view, with the same arithmetic in 64 bits as reference. */
static void check_text(int total, int track_start, int track_len, int visible)
{
 char what[96];
 int start, len, pos, last = total - visible, prev = -1;
 long long ref_len, ref_start;

 ref_len = (long long)visible * track_len / total;
 if (ref_len < WPE_THUMB_MIN_PX) ref_len = WPE_THUMB_MIN_PX;

 wpe_thumb_geometry(track_start, track_len, total, visible, 0,
                    WPE_THUMB_MIN_PX, track_len, &start, &len);
 sprintf(what, "total=%d track=%d first: start", total, track_len);
 expect(what, start, track_start);
 sprintf(what, "total=%d track=%d first: len", total, track_len);
 expect(what, len, ref_len);

 wpe_thumb_geometry(track_start, track_len, total, visible, last,
                    WPE_THUMB_MIN_PX, track_len, &start, &len);
 sprintf(what, "total=%d track=%d last: end", total, track_len);
 expect(what, start + len, track_start + track_len);

 /* Half way and a tenth of the way are where the 64-bit product puts them,
    and the thumb never goes backwards as the position grows. */
 for (pos = 0; pos <= last; pos += last / 7 + 1)
 {
  wpe_thumb_geometry(track_start, track_len, total, visible, pos,
                     WPE_THUMB_MIN_PX, track_len, &start, &len);
  ref_start = track_start + (long long)pos * (track_len - len) / last;
  sprintf(what, "total=%d track=%d pos=%d start", total, track_len, pos);
  expect(what, start, ref_start);
  if (start < prev) expect("thumb moves forward", start, prev);
  prev = start;
 }
}

int main(void)
{
 static const int totals[] = { 2000000, 100000000 };
 static const int tracks[] = { 600, 1080, 2160 };
 unsigned t, k;

 for (t = 0; t < sizeof totals / sizeof totals[0]; t++)
  for (k = 0; k < sizeof tracks / sizeof tracks[0]; k++)
   check_text(totals[t], 20, tracks[k], 50);

 if (failures)
 {
  printf("%d failure(s)\n", failures);
  return 1;
 }
 printf("test_thumb: ok\n");
 return 0;
}
