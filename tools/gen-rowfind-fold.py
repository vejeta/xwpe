#!/usr/bin/env python3
"""gen-rowfind-fold.py -- write we_rowfind_fold.h, the case fold of Find.

  gen-rowfind-fold.py UnicodeData.txt [-o we_rowfind_fold.h]
                      [--unicode-version 17.0.0] [--rowfind-header we_rowfind.h]

With "Case sensitive" off, Find reads two characters as one when they have the
same fold.  The fold is the same on every system because it is carried in the
source: it is made here from the Unicode Character Database, never asked of
the C library.

The fold of a character c is lower(upper(c)), the simple one-to-one mappings
of UnicodeData.txt (fields 12 and 13).  A character with no mapping is its own
image.  Only the characters whose fold is another character are written.

The generator refuses, with a message and a non-zero exit, a fold that would
make Find unsafe:
  - not idempotent (fold of an image is not the image);
  - a case class (the characters joined by their upper and lower mappings)
    whose members do not all have the same fold, which would make "finds" not
    symmetric;
  - an image that is not a Unicode scalar value, or that lies in the range the
    row's owner uses as stand-ins for bytes that are no character;
  - a character in the stand-in range that has a case mapping.

The Unicode version is read from the ReadMe.txt that sits beside
UnicodeData.txt (override it with --unicode-version).  The output carries the
input's sha256, the counts and a digest, so a different input is visible.
"""

import argparse
import hashlib
import os
import re
import sys

SCALAR_MAX = 0x10FFFF
SURROGATE_FIRST = 0xD800
SURROGATE_LAST = 0xDFFF
ASCII_LIMIT = 0x80
FNV64_OFFSET = 0xCBF29CE484222325
FNV64_PRIME = 0x100000001B3
MASK64 = 0xFFFFFFFFFFFFFFFF
STANDIN_BASE_NAME = "WPE_ROWFIND_STANDIN_BASE"
STANDIN_LAST_NAME = "WPE_ROWFIND_STANDIN_BAD_GLYPH"


class Refused(Exception):
    """The input gives a fold that Find must not use."""


def is_scalar(cp):
    """True when cp is a Unicode scalar value (no surrogate, in range)."""
    if cp < 0 or cp > SCALAR_MAX:
        return False
    return not SURROGATE_FIRST <= cp <= SURROGATE_LAST


def utf8_length(cp):
    """Bytes of the UTF-8 form of cp."""
    if cp < 0x80:
        return 1
    if cp < 0x800:
        return 2
    if cp < 0x10000:
        return 3
    return 4


def read_mappings(path):
    """Return (upper, lower): the simple case mappings of UnicodeData.txt."""
    upper = {}
    lower = {}
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            fields = line.rstrip("\n").split(";")
            if len(fields) < 14:
                continue
            cp = int(fields[0], 16)
            if fields[12]:
                upper[cp] = int(fields[12], 16)
            if fields[13]:
                lower[cp] = int(fields[13], 16)
    return upper, lower


def fold_of(cp, upper, lower):
    """The fold of cp: lower(upper(cp)), each step the identity when unmapped."""
    up = upper.get(cp, cp)
    return lower.get(up, up)


def case_classes(upper, lower):
    """Group the characters joined by their upper and lower mappings."""
    parent = {}

    def find(x):
        parent.setdefault(x, x)
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for table in (upper, lower):
        for src, dst in table.items():
            parent[find(src)] = find(dst)
    classes = {}
    for cp in list(parent):
        classes.setdefault(find(cp), []).append(cp)
    return classes.values()


def build_fold(upper, lower, standin_range):
    """Return the sorted list of (cp, image) with image != cp, or raise Refused."""
    first, last = standin_range
    for cp in set(upper) | set(lower):
        if first <= cp <= last:
            raise Refused("U+%04X has a case mapping inside the stand-in range" % cp)
    pairs = {}
    for cp in set(upper) | set(lower):
        image = fold_of(cp, upper, lower)
        if not is_scalar(image):
            raise Refused("U+%04X folds to U+%X, which is no scalar value" % (cp, image))
        if first <= image <= last:
            raise Refused("U+%04X folds to U+%X, inside the stand-in range" % (cp, image))
        if fold_of(image, upper, lower) != image:
            raise Refused("the fold of U+%04X is not idempotent (U+%04X then U+%04X)"
                          % (cp, image, fold_of(image, upper, lower)))
        if image != cp:
            pairs[cp] = image
    for members in case_classes(upper, lower):
        check_one_image(members, upper, lower)
    return sorted(pairs.items())


def check_one_image(members, upper, lower):
    """Refuse a case class whose members do not all fold to the same character."""
    images = {fold_of(m, upper, lower) for m in members}
    if len(images) != 1:
        raise Refused("the case class of U+%04X has %d images: %s"
                      % (min(members), len(images),
                         " ".join("U+%04X" % i for i in sorted(images))))


def fnv1a64(pairs):
    """FNV-1a, 64 bits, over each pair as cp then image, 4 bytes little endian."""
    digest = FNV64_OFFSET
    for cp, image in pairs:
        for value in (cp, image):
            for shift in (0, 8, 16, 24):
                digest ^= (value >> shift) & 0xFF
                digest = (digest * FNV64_PRIME) & MASK64
    return digest


def standin_range_from(header_path):
    """Read the stand-in range from the owner's header, so it is said once."""
    with open(header_path, encoding="utf-8") as fh:
        text = fh.read()
    found = {}
    for name in (STANDIN_BASE_NAME, STANDIN_LAST_NAME):
        match = re.search(r"#define\s+%s\s+(0x[0-9A-Fa-f]+)" % name, text)
        if not match:
            raise Refused("%s not found in %s" % (name, header_path))
        found[name] = int(match.group(1), 16)
    return found[STANDIN_BASE_NAME], found[STANDIN_LAST_NAME]


def unicode_version_from(data_path):
    """Read 'Version X of the Unicode Standard' from the ReadMe.txt beside the data."""
    readme = os.path.join(os.path.dirname(os.path.abspath(data_path)), "ReadMe.txt")
    try:
        with open(readme, encoding="utf-8") as fh:
            text = fh.read()
    except OSError:
        return None
    match = re.search(r"Version\s+(\d+\.\d+\.\d+)\s+of the Unicode Standard", text)
    return match.group(1) if match else None


def sha256_of(path):
    """Hex sha256 of the file's bytes."""
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


HEADER_TOP = """\
/* we_rowfind_fold.h -- the case fold of Find, from the Unicode Character
   Database.  Written by tools/gen-rowfind-fold.py: do not edit.

   With "Case sensitive" off, two characters are one for Find when they have
   the same fold.  The fold is carried here so that every system finds the
   same hits; it is never asked of the C library.  fold(c) is
   lower(upper(c)), the simple mappings of UnicodeData.txt.  The table holds
   the characters whose fold is another character, in order of code point,
   and the ASCII letters are folded inline.

   Unicode data files are Copyright (C) Unicode, Inc. and are distributed
   under the Unicode License v3 (https://www.unicode.org/license.txt).

   Made by: tools/gen-rowfind-fold.py UnicodeData.txt
   Input:   UnicodeData.txt of Unicode %(version)s
   sha256:  %(sha)s
   Entries: %(total)d (%(ascii)d ASCII, %(table)d in the table), %(changing)d
            change the length of the UTF-8 form. */

#ifndef WE_ROWFIND_FOLD_H
#define WE_ROWFIND_FOLD_H

#include <stddef.h>
#include <stdint.h>

#define WPE_ROWFIND_FOLD_UNICODE_VERSION "%(version)s"
#define WPE_ROWFIND_FOLD_INPUT_SHA256 "%(sha)s"
/* Characters with a fold other than themselves, ASCII included. */
#define WPE_ROWFIND_FOLD_COUNT %(total)d
/* Of those, the folds whose image has another number of UTF-8 bytes. */
#define WPE_ROWFIND_FOLD_COUNT_LENGTH_CHANGING %(changing)d
/* FNV-1a, 64 bits, over every (character, fold) in order of character, each
   value as 4 bytes little endian. */
#define WPE_ROWFIND_FOLD_DIGEST UINT64_C(0x%(digest)016X)

/** One row of the table: a character and the character Find reads for it. */
struct wpe_rowfind_fold_pair
{
 uint32_t cp;
 uint32_t image;
};

static const struct wpe_rowfind_fold_pair wpe_rowfind_fold_table[] =
{
%(rows)s
};

#define WPE_ROWFIND_FOLD_TABLE_SIZE \\
 (sizeof(wpe_rowfind_fold_table) / sizeof(wpe_rowfind_fold_table[0]))

"""

HEADER_FUNCTION = """\
/**
 * wpe_rowfind_fold - The character Find reads for @cp when case is ignored.
 * @cp: a Unicode scalar value; anything else (a negative number, a surrogate,
 *      a value above U+10FFFF) is returned as it is.
 *
 * Two characters are the same letter for Find, with "Case sensitive" off, when
 * this returns the same value for both.  So a search for "e acute" finds its
 * capital, and a letter whose capital takes more bytes than itself (the long s,
 * the Kelvin sign, the German capital sharp s) is found from either case.  The
 * answer comes from the carried table and does not depend on the system's
 * library or locale.
 * Return: the fold of @cp, which is @cp itself for a character with no other
 * case.
 */
static inline int wpe_rowfind_fold(int cp)
{
 size_t low = 0;
 size_t high = WPE_ROWFIND_FOLD_TABLE_SIZE;

 if (cp < 0x80)
 {
  if (cp >= 'A' && cp <= 'Z')
   return cp + ('a' - 'A');
  return cp;
 }
 while (low < high)
 {
  size_t mid = low + (high - low) / 2;

  if (wpe_rowfind_fold_table[mid].cp == (uint32_t)cp)
   return (int)wpe_rowfind_fold_table[mid].image;
  if (wpe_rowfind_fold_table[mid].cp < (uint32_t)cp)
   low = mid + 1;
  else
   high = mid;
 }
 return cp;
}

#endif /* WE_ROWFIND_FOLD_H */
"""


def render(pairs, version, sha):
    """The text of we_rowfind_fold.h for the fold pairs."""
    table = [p for p in pairs if p[0] >= ASCII_LIMIT]
    rows = ",\n".join(" {0x%05X, 0x%05X}" % p for p in table)
    values = {
        "version": version,
        "sha": sha,
        "total": len(pairs),
        "ascii": len(pairs) - len(table),
        "table": len(table),
        "changing": sum(1 for cp, im in pairs if utf8_length(cp) != utf8_length(im)),
        "digest": fnv1a64(pairs),
        "rows": rows,
    }
    return HEADER_TOP % values + HEADER_FUNCTION


def main(argv):
    """Read the data, build and check the fold, write the header."""
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser(description="Write we_rowfind_fold.h.")
    parser.add_argument("unicode_data", help="path of UnicodeData.txt")
    parser.add_argument("-o", "--output", default="we_rowfind_fold.h")
    parser.add_argument("--unicode-version", default=None)
    parser.add_argument("--rowfind-header",
                        default=os.path.join(here, os.pardir, "we_rowfind.h"))
    args = parser.parse_args(argv)
    version = args.unicode_version or unicode_version_from(args.unicode_data)
    if not version:
        print("gen-rowfind-fold: no Unicode version: pass --unicode-version",
              file=sys.stderr)
        return 2
    try:
        upper, lower = read_mappings(args.unicode_data)
        pairs = build_fold(upper, lower, standin_range_from(args.rowfind_header))
    except Refused as why:
        print("gen-rowfind-fold: refused: %s" % why, file=sys.stderr)
        return 1
    text = render(pairs, version, sha256_of(args.unicode_data))
    with open(args.output, "w", encoding="utf-8") as out:
        out.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
