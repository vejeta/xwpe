"""The bottom bar keeps Help and Quit whole on a window about 52 columns wide (X11).

The terminal rows (tests/test_bar_fit_narrow.py) carry the sizes.  This row holds that the graphical display,
after the window was made small, draws the bar of the Execute window with its Help and its Quit whole: the bar
was made for 80 columns and was cut by the window's edge.

The Wayland twin runs the body of this module (tests/wayland/test_bar_fit_narrow.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_bar_fit_narrow.py
"""
import pytest

from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
SMALL = (420, 250)        # about 52 columns by 15 rows
ALT_F = "\033f"
WORDS = ("F1 Help", "Alt-X Quit")


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; on X11 the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_execute_bar_on_a_narrow_window_keeps_help_and_quit_whole(xwpe, tmp_path):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *SMALL, str(tmp_path / TRACE))
    dump = ses.send([ALT_F, "e"], timeout=20)
    assert "Directory:" in "\n".join(dump.screen.values()), "the Execute window is not up"
    bar = dump.screen[max(dump.screen)]
    for word in WORDS:
        assert word in bar, "%s is not on the bottom row: %r" % (word, bar)
