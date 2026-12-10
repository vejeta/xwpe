"""The colours the highlighter paints, for every language group.

One fixture per syntax_def group (tests/syntax_colour/fixtures.py) is opened
under the editor, and the cells of its text rows (character, foreground,
background, bold, reverse, at 100 columns) are hashed.  The hash of each
group is compared with tests/syntax_colour/golden.txt, so a change to how a
character is classified (a reserved word, an operator, a string, a comment,
a preprocessor line) that moves a single colour in any language turns that
group's row red.

Set XWPE_SYNTAX_GOLDEN_RECORD=1 to print the hashes in the golden's format
instead of comparing; a recorded golden is read by a person before it is
committed.
"""
import hashlib
import os

import pytest

from syntax_colour.fixtures import FIX
from wpe_driver import WpeSession

HERE = os.path.dirname(os.path.abspath(__file__))
GOLDEN = os.path.join(HERE, "syntax_colour", "golden.txt")
RECORD = os.environ.get("XWPE_SYNTAX_GOLDEN_RECORD") == "1"

SCREEN_COLS = 100
SCREEN_ROWS = 40
FIRST_TEXT_ROW = 2
MAX_TEXT_ROWS = 30
FIRST_TEXT_COL = 1
LAST_TEXT_COL = 99
SETTLE = 1.5


def read_golden():
    """The recorded hash of each group, by extension."""
    golden = {}
    with open(GOLDEN) as fh:
        for line in fh:
            ext, digest = line.split()
            golden[ext] = digest
    return golden


def colour_hash(session, nrows):
    """sha256 of the cells of the text rows the editor shows."""
    session.display()
    lines = []
    for y in range(FIRST_TEXT_ROW, FIRST_TEXT_ROW + min(nrows, MAX_TEXT_ROWS)):
        cells = []
        for x in range(FIRST_TEXT_COL, LAST_TEXT_COL):
            c = session.screen.buffer[y][x]
            cells.append("%s/%s/%s/%d%d" % (c.data, c.fg, c.bg, c.bold, c.reverse))
        lines.append("|".join(cells))
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()


# @scenario SC-palette-symbols-S1a-01
@pytest.mark.parametrize("ext", sorted(FIX))
def test_syntax_colours_match_the_golden(ext, tmp_path):
    seed = FIX[ext]
    with WpeSession(str(tmp_path), seed, filename="t" + ext, wait=SETTLE,
                    cols=SCREEN_COLS, rows=SCREEN_ROWS) as w:
        digest = colour_hash(w, seed.count("\n") + 1)
    if RECORD:
        print("%s %s" % (ext, digest))
        return
    assert digest == read_golden()[ext], "the colours of %s changed" % ext


def test_golden_covers_every_fixture():
    assert sorted(read_golden()) == sorted(FIX)
