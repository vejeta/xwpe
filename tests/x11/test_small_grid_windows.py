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
SPARE = 4                           # pixels a window of whole columns has over
ENTER = "\r"
COMPOSITOR_LEAST_HEIGHT = 130       # weston takes no output lower than this
GRID_WAIT_S = 20
# (columns, pixel height): 6 to 10 rows, and 22, where the windows fit the rows but not the columns
SIZES = [(80, 112), (80, 130), (80, 148), (80, 164), (80, 184), (30, 112), (30, 164), (48, 390)]
MANAGER, PROJECT = ["\033f", "m"], ["\033p", "p"]
# Window > List All opens at a fixed place: on these screens it is past the right edge and the last row.
WINDOWS = ["\033w", "l"]
CELL_W, CELL_H = 8, 17      # the cell the harness pins
DOWN = "\033[B"
TOP_LEFT = "\x01"           # the screen dump's code for a frame's top left corner


def _list_corner(screen):
    """The cell of the list's top left corner: the one corner that is not on the screen's left edge."""
    for row in sorted(screen):
        col = screen[row].find(TOP_LEFT, 1)
        if col > 0:
            return col, row
    pytest.fail("no list on the screen: %r" % (screen,))


def _resize_to(xwpe, cols, height, trace):
    """Ask this backend's door for the window and wait until the editor's grid has its new width."""
    width = cols * CELL_W + SPARE
    if xwpe.door.wayland:
        xwpe.door.resize(xwpe.wid, width, max(height, COMPOSITOR_LEAST_HEIGHT))
    else:
        from resize_owner import resize_window
        resize_window(xwpe, width, height, trace)
    taken = "grid %dx" % cols
    gui_owner.wait_for(lambda: taken in gui_owner.trace_text(trace), taken + "... taken", GRID_WAIT_S)
    gui_owner.hold_for(1.0, "the editor to lay its windows out for the new size")


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("keys", [MANAGER, PROJECT, WINDOWS], ids=["manager", "project", "windows"])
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


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("cols,height", [(80, 112), (30, 164)])
def test_a_cursor_left_below_a_shrunk_screen_is_not_read(xwpe, tmp_path, cols, height):
    """The text cursor stands low in a big window when the screen shrinks above it.  The read was past the
    screen's plane, which shows only under AddressSanitizer."""
    ses = GuiEditSession(xwpe, "t.c")
    ses.send([ENTER] * 20 + ["b"], timeout=30)
    _resize_to(xwpe, cols, height, str(tmp_path / TRACE))
    assert xwpe.proc.poll() is None, "the editor ended"


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_list_dragged_by_its_top_corner_on_a_low_screen_is_painted(xwpe, tmp_path):
    """A list is never made lower than nine rows by the drag, so on a screen of six its top goes above the
    screen.  The paint cleared the frame lines there, before the start of the screen's plane."""
    ses = GuiEditSession(xwpe, "t.c")
    trace = str(tmp_path / TRACE)
    ses.send(WINDOWS, timeout=20)
    _resize_to(xwpe, 80, 112, trace)
    col, row = _list_corner(ses.send([DOWN], timeout=20).screen)
    x, y = col * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2
    xwpe.drag(x, y, x + 3 * CELL_W, y)
    ses.send([DOWN], timeout=20)
    assert xwpe.proc.poll() is None, "the editor ended"
