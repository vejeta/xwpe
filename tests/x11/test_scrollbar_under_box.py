"""The pixel scroll bars of the window behind a dialog stay as they were (X11).

The bars are painted over the cells by their own owner (we_chrome.c), which painted nothing at all while a box
was open.  A list opened over a dialog and closed again repaints every cell, so the bars of the editor window
behind the dialog turned into the cells under them until the dialog closed.

The Wayland twin runs the body of this module (tests/wayland/test_scrollbar_under_box.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_scrollbar_under_box.py
"""
import pytest
from build_config import requires_gui

import gui_owner
from edit_model.gui_session import GuiEditSession
from test_ai_model_list_fit import RIG, ALT_O, ALT_M
from test_small_grid_windows import CELL_H, _resize_to

LINES = "".join("L%03d\n" % i for i in range(150))
BAR_X = 1019                  # a pixel column inside the bar of the window's right frame
BAR_TOP, BAR_BOTTOM = 34, 480
ENTER, ESC = "\r", "\033"


def _bar(xwpe):
    """The colours of the bar's pixel column, top to bottom."""
    pixels = xwpe.screenshot().load()
    return [pixels[BAR_X, y][:3] for y in range(BAR_TOP, BAR_BOTTOM)]


def _differing(one, two):
    return sum(1 for a, b in zip(one, two) if a != b)


ALT_F, ALT_S = "\033f", "\033s"
TEXT_AT = 400, 100            # a pixel of the window's empty text, in the window's background colour
# The box, the screen in cells, and a pixel line inside the box on the row of the window's horizontal bar
# (the File menu; the Find box).
BOXES = [([ALT_F], 80, 24, (152, 212, 274)), ([ALT_S, "f"], 60, 15, (152, 456, 172))]


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_STATE_DUMP": True, "XWPE_TEST_SOURCE": LINES,
                                   "XWPE_UI_TRACE": "ui.trace"}], indirect=True)
@pytest.mark.parametrize("keys,cols,rows,line", BOXES, ids=["menu", "dialog"])
def test_no_bar_is_painted_across_a_box(xwpe, keys, cols, rows, line, tmp_path):
    """The bars are cut away where a box covers them: nothing of the window shows inside a menu or a dialog."""
    ses = GuiEditSession(xwpe, "t.c")
    _resize_to(xwpe, cols, rows * CELL_H, str(tmp_path / "ui.trace"))
    gui_owner.hold_for(1.0, "the frame of the new size to reach the screen")
    window_colour = xwpe.screenshot().load()[TEXT_AT][:3]
    ses.send(keys, timeout=20)
    gui_owner.hold_for(1.0, "the box's frame to reach the screen")
    pixels = xwpe.screenshot().load()
    left, right, y = line
    through = [x for x in range(left, right) if pixels[x, y][:3] == window_colour]
    assert not through, "the window's bar is painted across the box, from x %d to %d" % (through[0], through[-1])


FAR_HIT = "".join("needle\n" if i == 120 else "L%03d\n" % i for i in range(300))


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_STATE_DUMP": True, "XWPE_TEST_SOURCE": FAR_HIT}], indirect=True)
def test_the_bar_stands_where_the_text_behind_a_box_stands(xwpe):
    """Replace scrolls to its hit and asks: the thumb is beside that text, at the question and at the report."""
    ses = GuiEditSession(xwpe, "t.c")
    before = _bar(xwpe)
    ses.send([ALT_S, "r", *"needle", "\033n", *"pin", ENTER], timeout=20)    # the question about line 121
    gui_owner.hold_for(1.5, "the question's frame to reach the screen")
    at_question = _bar(xwpe)
    ses.send(["n"], timeout=20)                                              # the "Found 1" report
    gui_owner.hold_for(1.5, "the report's frame to reach the screen")
    at_report = _bar(xwpe)
    ses.send([ENTER], timeout=20)
    gui_owner.hold_for(1.5, "the frame without a box to reach the screen")
    after = _bar(xwpe)
    assert _differing(before, after), "the text did not scroll, so the row shows nothing"
    assert _differing(at_question, after) == 0, "behind the question the thumb stands at another place"
    assert _differing(at_report, after) == 0, "behind the report the thumb stands at another place"


@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": RIG, "XWPE_TEST_STATE_DUMP": True,
                                   "XWPE_TEST_SOURCE": LINES}], indirect=True)
def test_the_bar_behind_a_dialog_is_the_same_after_a_list_closed_over_it(xwpe):
    try:
        ses = GuiEditSession(xwpe, "t.c")
        before = _bar(xwpe)
        ses.send([ALT_O, "i"], timeout=20)
        ses.send([ALT_M], timeout=20)
        ses.send([ENTER], timeout=20)                   # a row chosen: the list closes over the dialog
        gui_owner.hold_for(1.5, "the frame after the list to reach the screen")
        with_dialog = _bar(xwpe)
        assert _differing(before, with_dialog) == 0, "the bar is drawn another way behind the dialog"
        ses.send([ESC], timeout=20)
        gui_owner.hold_for(1.5, "the frame after the dialog to reach the screen")
        assert _differing(before, _bar(xwpe)) == 0, "the bar did not come back"
    finally:
        RIG.server.shutdown()
