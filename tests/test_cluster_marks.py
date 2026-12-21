"""A character the window's left edge cuts draws blanks, not one of its bytes.

One walk of a row (we_rowread.h) decides what a character of it is and how
many cells that character takes, so the cut at the left edge is its own: a
tab or a wide letter that starts left of the edge and ends past it leaves
blanks in the cells the window shows of it, and the next character of the
row starts at the column the walk gives it.  Both painters of a text row are
run, the one with syntax colours and the one without.
"""
import pytest
from wpe_driver import WpeSession

RIGHT = "\033[C"
# Right presses that put the cursor past the window's right edge twice and
# leave the view scrolled to column 39, inside the character at column 38.
SCROLL_RIGHTS = 85
# The window's first text cell: its frame is in screen column 0.
FIRST_TEXT_CELL = 1
SOFT_HYPHEN = "\u00ad"      # the last byte of U+4E2D read as a character
TAIL = "b" * 150 + "\nend\n"
WIDE_AT_EDGE = "a" * 38 + "\u4e2d" + TAIL
TAB_AT_EDGE = "a" * 38 + "\t" + TAIL
PAINTERS = ["t.c", "t.txt"]


def scrolled_row(tmp_path, filename, text):
    """The screen row of a text whose character at column 38 the left edge
    cuts, as (row, the window's first text cell, the whole row)."""
    with WpeSession(str(tmp_path), text, filename=filename) as w:
        w.burst(RIGHT * SCROLL_RIGHTS, delay=1.0)
        rows = w.display()
        assert w.alive(), "\n".join(rows)
    hits = [y for y, r in enumerate(rows) if "bbbb" in r]
    assert hits, "the scrolled row is not on the screen:\n%s" % "\n".join(rows)
    row = rows[hits[0]]
    return hits[0], row[FIRST_TEXT_CELL], row


# The wide letter straddles the edge: the cell the window shows of it is
# blank, and none of its bytes is drawn as a character of its own.
@pytest.mark.parametrize("filename", PAINTERS)
def test_a_wide_letter_cut_by_the_left_edge_draws_blanks(tmp_path, filename):
    _, cell, row = scrolled_row(tmp_path, filename, WIDE_AT_EDGE)
    assert cell == " ", "the first text cell holds %r, not a blank:\n%s" % (
        cell, row)
    assert SOFT_HYPHEN not in row, \
        "a byte of the cut letter is drawn:\n%s" % row


# A tab straddles the edge draws the same blanks and the character after it
# keeps its column, so the rest of the row is where an unscrolled row puts it.
@pytest.mark.parametrize("filename", PAINTERS)
def test_a_tab_cut_by_the_left_edge_draws_blanks(tmp_path, filename):
    _, cell, row = scrolled_row(tmp_path, filename, TAB_AT_EDGE)
    assert cell == " ", "the first text cell holds %r, not a blank:\n%s" % (
        cell, row)
    assert row[FIRST_TEXT_CELL + 1] == "b", \
        "the character after the cut tab is not in its column:\n%s" % row
