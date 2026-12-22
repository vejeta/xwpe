/* we_outtrim.h -- keep a capture of a program's output below a size.
 *
 * What the user gets: a program that prints for hours does not grow the
 * editor without bound.  When the capture reaches its size the oldest text
 * gives way and a line at the top says so; the newest is never the one lost.
 */
#ifndef WE_OUTTRIM_H
#define WE_OUTTRIM_H

/* The line that takes the place of the text that was dropped. */
#define WPE_OUTTRIM_MARK "[earlier output was dropped]\n"

/**
 * wpe_outtrim_make_room - Drop the oldest text so @extra more bytes fit.
 * @buf: the capture; it holds *@len bytes and room for at least
 * strlen(WPE_OUTTRIM_MARK) + 1 more;
 * @len: its length, lowered; @shown: how many of its first bytes the user
 * has been shown, moved with the text; @max: the size the capture keeps;
 * @extra: the bytes about to be added.
 *
 * Half of @max is kept (the newest, from the start of a line), the rest
 * goes, and WPE_OUTTRIM_MARK stands at the top.  Does nothing while the
 * capture and @extra fit in @max.  Text that was dropped before it was shown
 * leaves @shown at 0, so the mark is shown in its place.
 * Return: how many bytes were dropped, 0 when nothing was.
 */
int wpe_outtrim_make_room(char *buf, int *len, int *shown, int max, int extra);

#endif
