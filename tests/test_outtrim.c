/* test_outtrim.c -- the capture of a program's output keeps its newest text.
 *
 * A flooding program is fed to the trim in small writes, the way the
 * program's terminal delivers it: the capture never passes its size, the
 * newest lines are all there, the oldest are gone, a line at the top says
 * so, and what the user had been shown moves with the text.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_outtrim.h"
#include "linebuf.h"

#define CAP      4096
#define ROOM     (64 * 2000)   /* room for the whole flood: a trim that does nothing fails a check, not memory */
#define LINE_FMT "line %05d of the flood\n"
#define LINES    2000

static int fails;

static void chk(const char *what, int ok)
{
 if (!ok)
 {
  printf("FAIL: %s\n", what);
  fails++;
 }
}

/* What e_d_prog_output_take does: make room, then append. */
static void take(char *buf, int *len, int *shown, const char *data, int n)
{
 wpe_outtrim_make_room(buf, len, shown, CAP, n);
 memcpy(buf + *len, data, (size_t)n);
 *len += n;
 buf[*len] = '\0';
}

static void test_a_flood_keeps_the_newest(void)
{
 char *buf = malloc(ROOM);
 char line[64];
 int len = 0, shown = 0, i, biggest = 0;

 for (i = 0; i < LINES; i++)
 {
  int n = snprintf(line, sizeof line, LINE_FMT, i);

  take(buf, &len, &shown, line, n);
  if (len > biggest)
   biggest = len;
 }
 chk("the capture never passes its size", biggest < CAP);
 snprintf(line, sizeof line, LINE_FMT, LINES - 1);
 chk("the newest line is kept", strstr(buf, line) != NULL);
 snprintf(line, sizeof line, LINE_FMT, 0);
 chk("the oldest line is gone", strstr(buf, line) == NULL);
 chk("a line at the top says so",
     !strncmp(buf, WPE_OUTTRIM_MARK, strlen(WPE_OUTTRIM_MARK)));
 chk("it starts a whole line after the mark",
     !strncmp(buf + strlen(WPE_OUTTRIM_MARK), "line ", 5));
 free(buf);
}

static void test_the_shown_part_moves_with_the_text(void)
{
 char *buf = malloc(ROOM);
 char line[64];
 int len = 0, shown = 0, i, n;

 for (i = 0; i < LINES; i++)
 {
  n = snprintf(line, sizeof line, LINE_FMT, i);
  take(buf, &len, &shown, line, n);
  shown = len;                    /* the user has seen all of it */
 }
 chk("what was shown stays inside the capture", shown <= len && shown > 0);
 n = snprintf(line, sizeof line, LINE_FMT, LINES);
 take(buf, &len, &shown, line, n);
 chk("the text added since is the part still to show", len - shown == n);
 free(buf);
}

static void test_text_dropped_before_it_was_shown_shows_the_mark(void)
{
 char *buf = malloc(ROOM);
 char line[64];
 int len = 0, shown = 0, i, n;

 for (i = 0; i < LINES; i++)
 {
  n = snprintf(line, sizeof line, LINE_FMT, i);
  take(buf, &len, &shown, line, n);
 }
 chk("nothing was shown, so the mark is still to show", shown == 0);
 free(buf);
}

/* A progress display ends no line but with carriage returns: the only
   newline of the kept half is its very last byte.  The newest text is
   cut at a character then, never dropped whole. */
static void test_text_with_no_line_start_is_cut_at_a_character(void)
{
 char *buf = malloc(ROOM);
 int len = CAP - 4, shown = 0, dropped;

 memset(buf, 'p', (size_t)len - 1);
 buf[len - 1] = '\n';
 buf[len] = '\0';
 dropped = wpe_outtrim_make_room(buf, &len, &shown, CAP, 10);
 chk("something was dropped", dropped > 0);
 chk("the newest text is kept, not only the mark",
     len > CAP / 4 && buf[len - 1] == '\n');
 chk("a line at the top says so",
     !strncmp(buf, WPE_OUTTRIM_MARK, strlen(WPE_OUTTRIM_MARK)));
 free(buf);
}

static void test_a_cut_never_splits_a_utf8_character(void)
{
 char *buf = malloc(ROOM);
 int len = CAP - 4, shown = 0, i;

 for (i = 0; i + 1 < len; i += 2)
 {
  buf[i] = (char)0xC3;               /* e-acute, two bytes */
  buf[i + 1] = (char)0xA9;
 }
 buf[len - 1] = '\n';
 buf[len] = '\0';
 wpe_outtrim_make_room(buf, &len, &shown, CAP, 10);
 chk("the text after the mark starts a character",
     ((unsigned char)buf[strlen(WPE_OUTTRIM_MARK)] & 0xC0) != 0x80);
 free(buf);
}

static void test_a_small_capture_is_left_alone(void)
{
 char buf[CAP];
 int len = 0, shown = 0;

 take(buf, &len, &shown, "short\n", 6);
 chk("a capture that fits is not touched",
     len == 6 && !strcmp(buf, "short\n"));
}

int main(void)
{
 test_a_flood_keeps_the_newest();
 test_the_shown_part_moves_with_the_text();
 test_text_dropped_before_it_was_shown_shows_the_mark();
 test_a_small_capture_is_left_alone();
 test_text_with_no_line_start_is_cut_at_a_character();
 test_a_cut_never_splits_a_utf8_character();
 if (!fails)
  printf("PASS: a flooding program leaves the newest output below the size\n");
 return fails != 0;
}
