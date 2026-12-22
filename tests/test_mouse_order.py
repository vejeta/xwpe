"""Every click acts, in the order it was sent.

The terminal reader reads the mouse reports itself, in the order they come:
two clicks and a key that reach the editor in one read are two clicks and a
key, so the caret is on the second click and the key lands there.  curses
used to end its mouse run at the key and leave the second click behind, out
of order, and the caret stayed on the first.
"""
import pytest

from wpe_driver import WpeSession, wait_screen
from test_ai_options import SGR_PRESS, SGR_RELEASE

SEED = "".join("%02d abcdefghijklmnopqrstuvwxyz\n" % i for i in range(20))
ROWS, COLS = 24, 80
FIRST_TEXT_ROW = 2             # the screen row of the file's first line
TEXT_LEFT = 1                  # the screen column of its first character


def _click(x, y):
    """The bytes of one click on the 0-based cell (x, y)."""
    return (SGR_PRESS % (0, x + 1, y + 1)) + (SGR_RELEASE % (x + 1, y + 1))


def _row_of(rows, line):
    return rows[FIRST_TEXT_ROW + line]


# @scenario SC-term-key-reader-20
@pytest.mark.parametrize("clicks", [2, 3, 5, 7, 9])
def test_clicks_and_a_key_in_one_read_land_on_the_last_click(tmp_path, clicks):
    # Some clicks and a typed letter in one write: the letter is typed where
    # the last click put the caret, however many clicks there were.  Curses
    # keeps eight reports (four clicks) and overwrote the rest, so five, seven
    # and nine are the counts that came out wrong.
    cells = [(6 + (4 * i) % 12, FIRST_TEXT_ROW + 1 + i) for i in range(clicks)]
    with WpeSession(str(tmp_path), SEED, rows=ROWS, cols=COLS) as s:
        s.key("".join(_click(x, y) for x, y in cells) + "Q", delay=1.0)
        assert wait_screen(s, "Q"), "the key never reached the text:\n" + "\n".join(s.display())
        rows = s.display()
    last_x, last_y = cells[-1]
    line = last_y - FIRST_TEXT_ROW
    where = [y for y, r in enumerate(rows[:ROWS - 2]) if "Q" in r and y >= FIRST_TEXT_ROW]
    assert where == [last_y], "the key landed on screen row(s) %r, not on the last click's %d:\n%s" \
        % (where, last_y, "\n".join(rows))
    text = _row_of(rows, line)
    at = text.index("Q")
    assert at == last_x, "the key landed at column %d of line %d, not at the last click (%d):\n%s" \
        % (at, line, last_x, "\n".join(rows))
    for x, y in cells[:-1]:
        assert "Q" not in _row_of(rows, y - FIRST_TEXT_ROW), \
            "the key landed on an earlier click's line:\n" + "\n".join(rows)
