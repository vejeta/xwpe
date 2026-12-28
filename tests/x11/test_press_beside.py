"""A press made beside the window, which X11's pointer grab still brings in.

X11 only: Wayland sends a surface no press made outside it.  The window
manager honours a new size, so there is a beside to press on.
"""
import pytest

import gui_owner as owner_api
from build_config import requires_gui
from conftest import _real_sleep
from resize_owner import resize_window
from test_click_popup_gui import (CELL_H, CELL_W, SHOWN_ENV, TEXT_LEFT, TEXT_TOP,
                                  _click_cell, _marks, _pointer_to)

# the window made smaller than the screen: 80 columns of 30 rows
SMALL_W, SMALL_H = 640, 510
PRESSED_AT = (20, 10)
BESIDE = (90, 0)               # on the menu bar's row, right of the window


# @scenario SC-box-04
@requires_gui()
@pytest.mark.window_manager_xfwm4
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_click_outside_the_window_after_a_drag_let_go_there_does_nothing(xwpe):
    """A drag let go outside the window and a click there, both before the
    editor looked: the pointer's grab still brings the press to the editor."""
    resize_window(xwpe, SMALL_W, SMALL_H, xwpe.ui_trace)
    _pointer_to(xwpe, PRESSED_AT[0] * CELL_W + 4, PRESSED_AT[1] * CELL_H + 8)
    button = xwpe.door.held_button(1)
    button.__enter__()
    _real_sleep(1)
    with owner_api.held(xwpe):
        button.__exit__(None, None, None)
        _click_cell(xwpe, *BESIDE)
    _real_sleep(1)
    xwpe.type_now("Q")
    xwpe.save()
    assert _marks(xwpe) == [(PRESSED_AT[1] - TEXT_TOP, PRESSED_AT[0] - TEXT_LEFT)], \
        "the press beside the window acted:\n" + xwpe.saved_text()[:2000]
