/* we_crash_say.h -- the one writer of the crash file's lines.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   The crash file is written by the handler that ends the editor on a signal
   it does not know, so its writer may use nothing a signal handler may not:
   write(2) and strlen, and no editor header.  It is static inline here, so
   the editor and a C test run the same statements without linking the
   editor.

   The seam a test takes, and what it guards: a test includes the system
   headers this one needs, defines `write` as a recorder of its own, and only
   then includes this file, so the writer's calls reach the recorder and a
   row can make a write come short, come back interrupted, fail, or take
   nothing.  What those four rows guard is the file a user reads after a
   crash: every line in it is whole, a write the system cut short goes on
   with the rest of the line, an interrupted one is tried again, and one that
   fails or takes nothing ends the writing there, with -1 and no endless
   loop.  No product source defines `write`. */

#ifndef WE_CRASH_SAY_H
#define WE_CRASH_SAY_H

#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

/**
 * wpe_crash_say - Add one line to the crash file.
 * @fd: the crash file's descriptor.
 * @line: the line to add, with its own newline.
 *
 * Used only when the editor is going down on a signal: a line that did not
 * fit its buffer is left out, never written cut.  A partial write goes on
 * and an interrupted one is retried, so the file ends at a whole line and
 * every line a user reads after the crash is one the editor meant to write.
 * Return: 0, or -1 when the line could not be written (the caller adds no
 * more lines).
 */
static inline int wpe_crash_say(int fd, const char *line)
{
 size_t left = strlen(line);

 while (left > 0)
 {
  ssize_t put = write(fd, line, left);

  if (put < 0 && errno == EINTR)
   continue;
  if (put <= 0)
   return(-1);
  line += put;
  left -= (size_t) put;
 }
 return(0);
}

/**
 * wpe_crash_add - Add @text to the line being built for the crash file, as far
 * as it fits.
 * @line: the line; @room: its size; @at: its length so far.
 *
 * No printf: a signal handler may not call one.
 * Return: the new length.
 */
static inline size_t wpe_crash_add(char *line, size_t room, size_t at, const char *text)
{
 while (*text != '\0' && at + 1 < room)
  line[at++] = *text++;
 line[at] = '\0';
 return(at);
}

/** wpe_crash_add_number - wpe_crash_add for a number that is not negative. */
static inline size_t wpe_crash_add_number(char *line, size_t room, size_t at, int number)
{
 char digits[24];
 size_t first = sizeof digits - 1;

 digits[first] = '\0';
 do
 {
  digits[--first] = (char)('0' + number % 10);
  number /= 10;
 }
 while (number > 0);
 return(wpe_crash_add(line, room, at, digits + first));
}

#endif
