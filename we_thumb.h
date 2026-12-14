/* we_thumb.h - where a scrollbar's thumb is, from the view's position.
 *
 * ONE source for the thumb: the graphical bars paint it, the hit test finds
 * it, the terminal paints its cell, and a drag takes the place held on it and
 * maps the pointer back to a view position, all from this geometry.  A thumb
 * is the view: it shows which part of the text is on the screen.
 *
 * Pure and self-contained, so every backend uses it without linking another.
 */
#ifndef WE_THUMB_H
#define WE_THUMB_H

/** The shortest thumb of a graphical bar, in pixels. */
#define WPE_THUMB_MIN_PX 10
/** The terminal's thumb is one cell. */
#define WPE_THUMB_CELL 1

/**
 * wpe_thumb_geometry - Start and length of a thumb on its track.
 * @track_start, @track_len: the track, in the display's units (pixels, or
 * cells on the terminal);
 * @total: the text's size along the bar; @visible: how much of it shows;
 * @pos: the first line (or column) shown;
 * @min_len, @max_len: the shortest and longest the thumb may be;
 * @thumb_start, @thumb_len: receive the thumb.
 *
 * What the user gets: the thumb is as long as the part of the text shown is
 * of the whole, at the top of the track at the first line and at its end at
 * the last page.  When all the text shows the thumb fills the track.
 */
static inline void wpe_thumb_geometry(int track_start, int track_len,
                                      int total, int visible, int pos,
                                      int min_len, int max_len,
                                      int *thumb_start, int *thumb_len)
{
 int tlen = track_len, tstart = track_start;

 if (total > visible && visible > 0 && track_len > 0)
 {
  tlen = (int)(((long long)visible * track_len) / total);
  if (tlen < min_len) tlen = min_len;
  if (tlen > max_len) tlen = max_len;
  if (tlen > track_len) tlen = track_len;
  if (pos > total - visible) pos = total - visible;
  if (pos < 0) pos = 0;
  /* The product is as large as the text times the track: a file of a
     million lines overflows 32 bits, so it is taken in 64. */
  tstart = track_start + (int)(((long long)pos * (track_len - tlen))
                               / (total - visible));
 }
 else if (tlen > max_len)
  tlen = max_len;
 *thumb_start = tstart;
 *thumb_len = tlen;
}

#endif /* WE_THUMB_H */
