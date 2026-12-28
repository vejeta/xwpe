"""A window that does not fit a very small screen does not end the editor (X11).

On a screen of a few rows the File Manager and Open Project are larger than the screen.  The paint of the
graphical display cleared its frame lines for every cell of a window, past the end of the screen's plane, and
the editor died.  Under AddressSanitizer the row fails at the first such cell.

The Wayland twin runs the body of this module (tests/wayland/test_small_grid_windows.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_small_grid_windows.py
"""
import pytest

import gui_owner
from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
CELL_W, SPARE = 8, 4                # pixels of a column, and what a window of whole columns has over
COMPOSITOR_LEAST_HEIGHT = 130       # weston takes no output lower than this
GRID_WAIT_S = 20
# (columns, pixel height): 6 to 10 rows, and 22, where the windows fit the rows but not the columns
SIZES = [(80, 112), (80, 130), (80, 148), (80, 164), (80, 184), (30, 112), (30, 164), (48, 390)]
MANAGER, PROJECT = ["\033f", "m"], ["\033p", "p"]


def _resize_to(xwpe, cols, height, trace):
    """Ask this backend's door for the window and wait until the editor's grid has its new width."""
    width = cols * CELL_W + SPARE
    if xwpe.door.wayland:
        xwpe.door.resize(xwpe.wid, width, height)
    else:
        from resize_owner import resize_window
        resize_window(xwpe, width, height, trace)
    taken = "grid %dx" % cols
    gui_owner.wait_for(lambda: taken in gui_owner.trace_text(trace), taken + "... taken", GRID_WAIT_S)
    gui_owner.hold_for(1.0, "the editor to lay its windows out for the new size")


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("keys", [MANAGER, PROJECT], ids=["manager", "project"])
@pytest.mark.parametrize("cols,height", SIZES)
def test_a_window_larger_than_the_screen_is_painted(xwpe, tmp_path, cols, height, keys):
    ses = GuiEditSession(xwpe, "t.c")
    trace = str(tmp_path / TRACE)
    if xwpe.door.wayland:
        # A compositor's output that shrinks stops taking the harness's keys: the window is opened first.
        ses.send(keys, timeout=20)
        height = max(height, COMPOSITOR_LEAST_HEIGHT)
        _resize_to(xwpe, cols, height, trace)
        gui_owner.wait_for(lambda: xwpe.screenshot().size == (cols * CELL_W + SPARE, height),
                           "a frame of the new size", GRID_WAIT_S)
    else:
        _resize_to(xwpe, cols, height, trace)
        ses.send(keys, timeout=20)
        assert ses.send(["\033"], timeout=20).screen, "nothing on the screen"
    assert xwpe.proc.poll() is None, "the editor ended"
