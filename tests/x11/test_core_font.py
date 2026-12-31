"""The window drawn with the X server's own font, when Xft has none.

The editor opens the Unicode form of 8x13, so letters outside ASCII and the
frame lines are drawn, and a letter the font lacks shows as '?'.
"""
import pytest

from conftest import wait_for
from test_resize import NO_FONT_ENV

# The cells of the default core font, and where the first letter of the file
# stands: under the menu bar and the window's title, right of the frame.
CELL_W = 8
CELL_H = 13
TEXT_COL = 1
TEXT_ROW = 2

# A letter at every second cell; the next to last is a wide one no 8x13 has,
# and the last is the stand-in itself to compare it with.
LINE = "\u00e9 \u00f1 \u20ac \u0416 \u4e2d ?"
LETTERS = {"\u00e9": 0, "\u00f1": 2, "\u20ac": 4, "\u0416": 6}
LACKED_AT = 8
STAND_IN_AT = 11

CORE_FONT = dict(NO_FONT_ENV, XWPE_TEST_FILE="t.txt",
                 XWPE_TEST_SOURCE=LINE + "\nsecond line\nthird line\n")


def _cell(image, col, row=0):
    x = (TEXT_COL + col) * CELL_W
    y = (TEXT_ROW + row) * CELL_H
    return image.crop((x, y, x + CELL_W, y + CELL_H)).convert("RGB")


def _ink(cell):
    """The pixels of a cell that are not of its most common colour."""
    pixels = [cell.getpixel((x, y))
              for y in range(CELL_H) for x in range(CELL_W)]
    ground = max(set(pixels), key=pixels.count)
    return frozenset(i for i, p in enumerate(pixels) if p != ground)


def _painted(xwpe):
    """The window once the file shows and the cursor has left its first
    line."""
    wait_for(lambda: _ink(_cell(xwpe.screenshot(), STAND_IN_AT)),
             "the first line of the file", 10.0)
    xwpe.key("Down")
    return xwpe.screenshot()


def _wait_cell(xwpe, col, ready, what):
    """The cell once it looks as `ready` wants it."""
    wait_for(lambda: ready(_cell(xwpe.screenshot(), col).tobytes()), what, 5.0)
    return _cell(xwpe.screenshot(), col)


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_letters_outside_ascii_are_drawn_each_as_itself(xwpe):
    image = _painted(xwpe)
    inks = {letter: _ink(_cell(image, col)) for letter, col in LETTERS.items()}
    blank = [letter for letter, ink in inks.items() if not ink]
    assert not blank, "shown as blanks: %r" % blank
    assert len(set(inks.values())) == len(inks), "two letters look the same"
    stand_in = _ink(_cell(image, STAND_IN_AT))
    assert stand_in not in inks.values(), "a letter shows as the stand-in"


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_a_letter_the_font_lacks_shows_the_stand_in(xwpe):
    image = _painted(xwpe)
    stand_in = _ink(_cell(image, STAND_IN_AT))
    assert stand_in, "the '?' of the file is not drawn: wrong cell geometry"
    assert _ink(_cell(image, LACKED_AT)) == stand_in
    assert not _ink(_cell(image, LACKED_AT + 1)), \
        "the second cell of the wide letter is not empty"


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_the_cursor_leaves_the_letter_as_it_was(xwpe):
    col = LETTERS["\u00e9"]
    before = _cell(_painted(xwpe), col)
    assert _ink(before), "the letter is not drawn"
    xwpe.key("Up")
    under = _wait_cell(xwpe, col, lambda now: now != before.tobytes(),
                       "the block on the letter")
    assert _ink(under) == _ink(before), "the block shows another glyph"
    xwpe.key("Down")
    _wait_cell(xwpe, col, lambda now: now == before.tobytes(),
               "the letter as it was once the block left")


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_the_window_frame_is_an_unbroken_line(xwpe):
    """The left frame beside the text: one column of pixels of one colour,
    not the ground's, over three rows.  '|' leaves a gap between rows."""
    image = _painted(xwpe).convert("RGB")
    top = TEXT_ROW * CELL_H
    height = 3 * CELL_H
    ground = image.getpixel((0, top))
    lines = [x for x in range(CELL_W)
             if len({image.getpixel((x, top + y))
                     for y in range(height)}) == 1
             and image.getpixel((x, top)) != ground]
    assert lines, "the frame has gaps or is not a line"
