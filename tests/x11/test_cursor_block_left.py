"""No cursor block stays behind when the cursor goes off or away (X11; the
Wayland twin runs this module).

The graphical displays draw the cursor themselves, as a cell in reverse.  A
box that switches the cursor off as it leaves a field, as the File Manager
does, left that cell in reverse: after Esc a yellow block stood in the middle
of the text.
"""
import pytest

from build_config import requires_gui
from conftest import changed_pixels, _real_sleep

SETTLE_S = 1.5
CELL_W, CELL_H = 8, 17
HOME, TEXT_ROW = 1, 2          # the screen's cell of the text's first cell


def _picture(xwpe):
    _real_sleep(SETTLE_S)
    return xwpe.screenshot()


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("opened", [("alt+f", "m"), ("alt+f", "o"), ("alt+f", "g"), ("alt+s", "f")],
                         ids=["the File Manager", "Open", "Grep", "Find"])
def test_a_box_that_is_closed_leaves_no_cursor_block(xwpe, opened):
    before = _picture(xwpe)
    for name in opened:
        xwpe.key(name)
    _real_sleep(SETTLE_S)
    xwpe.key("Escape")
    changed = changed_pixels(before, _picture(xwpe))
    assert changed == 0, "%d pixels differ from the screen before the box" % changed


def _background(picture, column):
    """The colour in the corner of a cell of the text's first row."""
    return picture.getpixel((column * CELL_W, TEXT_ROW * CELL_H))


# @scenario SC-box-04
@requires_gui()
def test_a_box_that_hides_the_cursor_leaves_no_block_in_the_text(xwpe):
    """Ctrl-L with nothing searched says so in a box, which takes the keys and
    hides the cursor: the cell the cursor stood on, beside the box, is text
    again.  No menu opens over that cell on the way."""
    before = _picture(xwpe)
    assert _background(before, HOME) != _background(before, HOME + 1), "no cursor to lose"
    xwpe.key("ctrl+l")
    shown = _picture(xwpe)
    assert _background(shown, HOME) == _background(shown, HOME + 1), \
        "a cursor block stands in the text behind the box"
