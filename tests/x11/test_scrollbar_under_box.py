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
