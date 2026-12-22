"""Steady clicks on a menu title, on the graphical displays.

The second click of a double click that opened or closed a popup is dropped,
and so is a third; the fourth acts.  Somebody who clicks steadily on one place
is not kept waiting for a pause.  The gaps between the clicks are what is
tested (the double-click time is the editor's), so they do not follow the wait
scale.  The Wayland twin (tests/wayland/test_click_popup_gui.py) runs this
module under its own fixture.
"""
import pytest
from build_config import requires_gui
from conftest import changed_pixels, _real_sleep
from gui_owner import wait_for

ENV = {"XWPE_UI_TRACE": "ui.trace"}
WAIT_S = 10
CELL_W, CELL_H = 8, 17
STEADY_CLICKS = 8
TITLE_COL = 6                  # "File" in the bar
DROPDOWN_COLS, DROPDOWN_ROWS = 22, 10   # the area a bar menu covers


def _pointer_to(xwpe, px, py):
    window = getattr(xwpe, "win", None) or xwpe.wid
    xwpe.door.pointer(px, py, window=window)
    xwpe.door.pointer(px + 1, py, window=window)


def _steady_clicks(xwpe, count, gap):
    """`count` clicks on the cell the pointer is on, `gap` seconds apart."""
    for _ in range(count):
        xwpe.door.click(1)
        _real_sleep(gap)


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("gap", [0.12, 0.25])      # a click itself takes a tenth
def test_steady_clicks_on_a_menu_title_keep_acting(xwpe, gap):
    dropdown = (TITLE_COL * CELL_W, CELL_H,
                (TITLE_COL + DROPDOWN_COLS) * CELL_W, DROPDOWN_ROWS * CELL_H)
    closed = xwpe.screenshot().crop(dropdown)
    _pointer_to(xwpe, (TITLE_COL + 1) * CELL_W + CELL_W // 2, CELL_H // 2)
    _steady_clicks(xwpe, STEADY_CLICKS, gap)
    # opens on the first click, closes on the fourth, opens on the seventh;
    # a click that never acts again leaves the menu closed
    wait_for(lambda: changed_pixels(closed, xwpe.screenshot().crop(dropdown)) > 0,
             "the File menu to be open after eight steady clicks", WAIT_S)
