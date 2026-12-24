/* we_fieldview.h -- which part of a long text a one-line field shows.

   A field is narrower than what is typed into it.  Every key asks which part to show, so an answer looks at no
   more characters than the field has columns, however long the text is.

   Plain C over the place and the cell rules, so a unit test includes it and counts the characters looked at. */
#ifndef WE_FIELDVIEW_H
#define WE_FIELDVIEW_H

#include "we_shown.h"
#include "we_utf8.h"

/** The columns of a field that never hold the text before the caret: its two edge marks and the caret's own. */
#define WPE_FIELD_EDGES_AND_CARET 3
/** The columns of its two edge marks. */
#define WPE_FIELD_EDGES 2

/** A test defines it to count the characters an answer looks at. */
#ifndef WPE_FIELDVIEW_LOOKED
#define WPE_FIELDVIEW_LOOKED() ((void)0)
#endif

/** wpe_fieldview_cells - The cells of one character of a field, the bytes [@from, @to) of @t. */
static inline int wpe_fieldview_cells(const unsigned char *t, int from, int to)
{
 int w = 0;

 WPE_FIELDVIEW_LOOKED();
 while (from < to && t[from])
 {
  WpeShownUnit u = wpe_shown_cluster(t + from, to - from);

  w += u.cells;
  from += u.bytes;
 }
 return(w);
}

/**
 * wpe_fieldview_start_before - The first byte to show so that a place is the last one the field reaches.
 * @t: the text; @l: its bytes; @at: the place, a byte offset; @width: the field's columns.
 *
 * Return: the earliest character from which @at still fits, 0 when the text fits from its start.
 */
static inline int wpe_fieldview_start_before(const unsigned char *t, int l, int at, int width)
{
 int from = at, left = width - WPE_FIELD_EDGES_AND_CARET;

 while (from > 0)
 {
  int prev = e_utf8_place_before(t, from, l);

  left -= wpe_fieldview_cells(t, prev, from);
  if (left < 0)
   break;
  from = prev;
 }
 return(from);
}

/**
 * wpe_fieldview_first_shown - Which part of a long text a field shows.
 * @t: the text; @l: its bytes; @from: the first byte shown until now; @caret: the caret's byte;
 * @width: the field's columns.
 *
 * What the user gets: the text moves only as far as his caret needs, so End shows the end of what he
 * typed and typing goes on beside the letters before it.  When the text gets shorter the hidden part
 * comes back, and the field is never nearly empty while text stands left of it.
 * Return: the first byte to show.
 */
static inline int wpe_fieldview_first_shown(const unsigned char *t, int l, int from, int caret, int width)
{
 int least = wpe_fieldview_start_before(t, l, caret, width);
 int most = wpe_fieldview_start_before(t, l, l, width);

 if (caret < from)
  from = caret;
 if (from < least)
  from = least;
 if (from > most)
  from = most;
 return(from);
}

/** wpe_fieldview_goes_on - Does the text go on behind the field's right edge, shown from the byte @from? */
static inline int wpe_fieldview_goes_on(const unsigned char *t, int l, int from, int width)
{
 int left = width - WPE_FIELD_EDGES;

 while (from < l && t[from] && left >= 0)
 {
  int next = e_utf8_place_end(t, from, l);

  left -= wpe_fieldview_cells(t, from, next);
  from = next;
 }
 return(left < 0);
}

#endif /* WE_FIELDVIEW_H */
