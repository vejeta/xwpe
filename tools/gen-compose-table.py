#!/usr/bin/env python3
"""gen-compose-table.py -- write we_compose.h, the composed letters.

  gen-compose-table.py [-o we_compose.h]

A letter with an accent typed after it is stored as two characters.  A renderer
that draws one character at a time looks up here the one character Unicode
says the two make, so that it can draw the font's own accented letter.

A row is a canonical decomposition of two characters whose second is a
combining mark and which Normalization Form C composes again (the composition
exclusions are so left out).  The data is the Unicode Character Database as
Python's unicodedata carries it; its version is written in the output.
"""

import argparse
import sys
import unicodedata

PER_LINE = 4


def composition_of(cp):
    """(first, mark, cp) when a letter and a mark compose to cp, else None."""
    parts = unicodedata.decomposition(chr(cp)).split()
    if len(parts) != 2 or parts[0].startswith("<"):
        return None
    first, mark = (int(part, 16) for part in parts)
    if not unicodedata.combining(chr(mark)):
        return None
    if unicodedata.normalize("NFC", chr(first) + chr(mark)) != chr(cp):
        return None
    return first, mark, cp


def compositions():
    """Every composition, in order of first character then mark."""
    found = (composition_of(cp) for cp in range(sys.maxunicode + 1))
    return sorted(row for row in found if row)


TEMPLATE = """\
/* we_compose.h -- the character a letter and a combining mark make, from the
   Unicode Character Database.  Written by tools/gen-compose-table.py: do not
   edit.

   For drawing only: the text is stored, counted and saved as it was typed.
   The rows are in order of letter, then mark.

   Unicode data files are Copyright (C) Unicode, Inc. and are distributed
   under the Unicode License v3 (https://www.unicode.org/license.txt).

   Unicode %(version)s, %(count)d rows. */

#ifndef WE_COMPOSE_H
#define WE_COMPOSE_H

#include <stddef.h>
#include <stdint.h>

/** One row of the table: a letter, a mark and the character they make. */
struct wpe_composition
{
 uint32_t letter;
 uint32_t mark;
 uint32_t whole;
};

static const struct wpe_composition wpe_compositions[] =
{
%(rows)s
};

/**
 * wpe_compose - The one character a letter and the mark typed after it make.
 * @letter: the character before the mark; @mark: the combining mark.
 *
 * What the user gets: the accented letter the font designer drew, where a
 * renderer would otherwise lay an accent over the letter.
 * Return: the composed character, 0 when the two make none.
 */
static inline int wpe_compose(int letter, int mark)
{
 size_t low = 0;
 size_t high = sizeof(wpe_compositions) / sizeof(wpe_compositions[0]);

 while (low < high)
 {
  size_t mid = low + (high - low) / 2;
  const struct wpe_composition *row = &wpe_compositions[mid];

  if (row->letter == (uint32_t)letter && row->mark == (uint32_t)mark)
   return (int)row->whole;
  if (row->letter < (uint32_t)letter
      || (row->letter == (uint32_t)letter && row->mark < (uint32_t)mark))
   low = mid + 1;
  else
   high = mid;
 }
 return 0;
}

#endif /* WE_COMPOSE_H */
"""


def render(rows):
    """The text of we_compose.h for the compositions @rows."""
    cells = ["{0x%X,0x%X,0x%X}," % row for row in rows]
    lines = [" " + "".join(cells[i:i + PER_LINE])
             for i in range(0, len(cells), PER_LINE)]
    return TEMPLATE % {"version": unicodedata.unidata_version,
                       "count": len(rows), "rows": "\n".join(lines)}


def main():
    """Write the header."""
    parser = argparse.ArgumentParser(description="Write we_compose.h.")
    parser.add_argument("-o", "--output", default="we_compose.h")
    args = parser.parse_args()
    with open(args.output, "w", encoding="ascii") as out:
        out.write(render(compositions()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
