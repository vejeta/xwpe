/* we_outtrim.c -- keep a capture of a program's output below a size.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2). */

#include <string.h>

#include "we_outtrim.h"

/**
 * wpe_outtrim_line_start - Where the first whole line of @buf from @from on
 * begins, or @from when no line ends before @end.
 */
static int wpe_outtrim_line_start(const char *buf, int from, int end)
{
 int i;

 for (i = from; i < end; i++)
  if (buf[i] == '\n')
   return(i + 1);
 return(from);
}

int wpe_outtrim_make_room(char *buf, int *len, int *shown, int max, int extra)
{
 int mark = (int)strlen(WPE_OUTTRIM_MARK);
 int keep = max / 2;
 int cut, tail;

 if (*len == 0 || *len + extra + 1 <= max)
  return(0);
 if (keep > *len - mark)
  keep = *len - mark;
 cut = *len;
 if (keep > 0)
  cut = wpe_outtrim_line_start(buf, *len - keep, *len);
 tail = *len - cut;
 memmove(buf + mark, buf + cut, (size_t)tail);
 memcpy(buf, WPE_OUTTRIM_MARK, (size_t)mark);
 if (*shown >= cut)
  *shown = *shown - cut + mark;
 else
  *shown = 0;
 *len = mark + tail;
 buf[*len] = '\0';
 return(cut);
}
