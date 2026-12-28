"""The list of windows stays inside a small window (X11).

The terminal rows (tests/test_list_window_small.py) carry the sizes.  This row holds that the graphical display,
made narrow, draws the list's title and both its buttons on the screen: the list stood at one place whatever the
size, its right half past the edge.

The Wayland twin runs the body of this module (tests/wayland/test_list_window_small.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_list_window_small.py
"""
import pytest

import gui_owner
from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
SMALL = (320, 250)        # about 40 columns by 15 rows
ALT_W = "\033w"
WORDS = (" Windows ", "Show", "Save")


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; on X11 the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


def _shown(dump):
    """What is under the menu bar."""
    return "\n".join(line for row, line in sorted(dump.screen.items()) if row > min(dump.screen))


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_window_list_of_a_small_window_is_on_the_screen(xwpe, tmp_path):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *SMALL, str(tmp_path / TRACE))
    gui_owner.hold_for(1.0, "the editor to lay its windows out for the new size")
    shown = _shown(ses.send([ALT_W, "l"], timeout=20))
    for word in WORDS:
        assert word in shown, "%r is not on the screen:\n%s" % (word, shown)
