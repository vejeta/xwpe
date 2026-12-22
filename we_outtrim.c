/* we_outtrim.c -- keep a capture of a program's output below a size.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2). */

#include <string.h>

#include "we_outtrim.h"
#include "we_utf8.h"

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

/**
 * wpe_outtrim_char_start - Where the first whole character of @buf from
 * @from on begins, as the editor's one reader of characters says
 * (we_utf8.h): a base and its combining marks are not cut apart.  The newest
 * text is never dropped for want of a line to cut at: a progress display
 * that never ends a line is cut at a character.
 */
static int wpe_outtrim_char_start(const char *buf, int from, int end)
{
 const unsigned char *s = (const unsigned char *)buf;
 EUtf8Cluster c;
 int at = e_utf8_cluster_floor(s, end, from);

 if (at < from && at < end)
  at += e_utf8_cluster_at(s + at, end - at, &c);
 return(at);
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
 {
  cut = wpe_outtrim_line_start(buf, *len - keep, *len);
  if (cut >= *len)
   cut = *len - keep;
  cut = wpe_outtrim_char_start(buf, cut, *len);
 }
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
