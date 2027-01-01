"""A mark of no column keeps the window's frame, on the graphical editor.

Twin of test_a_mark_of_no_column_keeps_the_frame in tests/test_utf8_border.py,
for the rows that read the cells the editor drew from its dump
(we_testdump.c) and not a terminal.  The module has its own name because
other test modules import tests/test_utf8_border.py as a helper, and a module
of the same name in this folder would be imported in its place.  The Wayland
twin runs these bodies.

test_a_mark_of_no_column_keeps_the_frame
    A combining accent and a zero-width joiner each have a cell of the
    window's grid, so the text after them stays on its row and the frame on
    the right stays in its column on every row of the window.
test_a_mark_alone_is_shown_on_its_blank
    The accent and the joiner that have no letter of their own are drawn on
    a blank of their cell, so the user still sees them.
"""
import pytest

pytest.importorskip("pyte", reason="the dump reader needs the terminal driver's modules")

from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)
from edit_model.gui_session import GuiEditSession  # noqa: E402

JOINED = "\U0001F468\u200d\U0001F4BB"     # two characters of two cells, one picture of two
JOINED_SAVES = 2
ZERO_WIDTH_TEXT = ("e\u0301x a\u200db " + JOINED + " end\n"
                   "line2\n")
MARK_ROW = {"XWPE_TEST_SOURCE": ZERO_WIDTH_TEXT, "XWPE_TEST_STATE_DUMP": True}
FILE_NAME = "t.c"
FRAME_ROWS = 6                 # the rows of the window the frame is read on


def _last_column(dump, row):
    """The column of the last cell the editor drew on screen row @row.  The
    reader of the dump counts each character of the joined pair."""
    return dump.screen_cells(row)[-1][0] - JOINED_SAVES * dump.screen[row].count(JOINED)


@pytest.mark.parametrize("xwpe", [MARK_ROW], indirect=True)
def test_a_mark_of_no_column_keeps_the_frame(xwpe):
    """The row with the marks keeps its text after them and the next line
    stays on its row; the frame's cell on the right is in one column over the
    first rows of the window, and it is the window's right edge."""
    dump = GuiEditSession(xwpe, FILE_NAME).last
    rows = sorted(dump.screen)
    first = next((r for r in rows if "x a" in dump.screen[r]), None)
    assert first is not None, dump.screen
    assert "end" in dump.screen[first], \
        "the text after the marks left its row: %r" % dump.screen[first]
    assert "line2" in dump.screen.get(first + 1, ""), \
        "the next line moved: %r" % dump.screen.get(first + 1)
    columns = {_last_column(dump, r) for r in range(first, first + FRAME_ROWS)
               if r in dump.screen}
    assert len(columns) == 1, \
        "the right frame is not in one column: %r\n%s" % (sorted(columns),
                                                          dump.screen)
    assert columns == {dump.win.view[5]}, \
        "the frame is not at the window's right edge %d: %r" \
        % (dump.win.view[5], columns)


@pytest.mark.parametrize("xwpe", [MARK_ROW], indirect=True)
def test_a_mark_alone_is_shown_on_its_blank(xwpe):
    """The cell that holds the accent of e\\u0301 and the one that holds the
    joiner of a\\u200db each draw that mark on a blank: the screen the user
    sees still carries both marks the file holds."""
    dump = GuiEditSession(xwpe, FILE_NAME).last
    first = next((r for r in sorted(dump.screen) if "x a" in dump.screen[r]),
                 None)
    assert first is not None, dump.screen
    assert "\u0301" in dump.screen[first], \
        "the accent is not on the screen: %r" % dump.screen[first]
    assert "\u200d" in dump.screen[first], \
        "the joiner is not on the screen: %r" % dump.screen[first]
