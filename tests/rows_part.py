"""One part of a run's rows, for a file too long for one process.

XWPE_TEST_ROWS_PART=K/N keeps every Nth collected row from the Kth on.  The
N parts together are the whole and share no row, whatever rows are added
later: no list of names is kept anywhere.  contrib/bsd-test/rows-side-by-side.sh
sets it for FILE:K/N.
"""
import re

VARIABLE = "XWPE_TEST_ROWS_PART"
PART = re.compile(r"([0-9]+)/([0-9]+)")


def kept_and_left(rows, word):
    """Split @rows as the part @word ("K/N", or nothing for all) says: the rows it keeps, and the others.
    ValueError for a word that is no part."""
    if not word:
        return list(rows), []
    said = PART.fullmatch(word)
    number, parts = (int(said.group(1)), int(said.group(2))) if said else (0, 0)
    if not 1 <= number <= parts:
        raise ValueError("%s=%s: a part is K/N, K from 1 to N" % (VARIABLE, word))
    kept = list(rows[number - 1::parts])
    left = [row for at, row in enumerate(rows) if at % parts != number - 1]
    return kept, left
