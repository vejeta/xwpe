"""A press on the open dropdown's own title closes it, and it stays closed.

As Turbo Vision does: File opened, then a click on File: the dropdown closes
and does not open again.  The terminal's twin is tests/test_click_popup.py;
the Wayland twin (tests/wayland/test_title_close.py) runs this module.
"""
import pytest

import gui_owner as owner_api
from build_config import requires_gui
from conftest import changed_pixels

CELL_W, CELL_H = 8, 17
WAIT_S = 10.0
FILE_TITLE_CELL = 6             # "File" in the bar
DROPDOWN_COLS, DROPDOWN_ROWS = 22, 10   # the area a bar menu covers
TRACE = {"XWPE_TEST_UI_TRACE": True}


# @scenario SC-hold-title-01
@requires_gui()
@pytest.mark.parametrize("xwpe", [TRACE], indirect=True)
def test_a_press_on_the_open_dropdowns_own_title_closes_it_for_good(xwpe):
    dropdown = (FILE_TITLE_CELL * CELL_W, CELL_H,
                (FILE_TITLE_CELL + DROPDOWN_COLS) * CELL_W, DROPDOWN_ROWS * CELL_H)
    closed = xwpe.screenshot().crop(dropdown)
    xwpe.key("alt+f", delay=1.0)
    opened = xwpe.screenshot().crop(dropdown)
    assert changed_pixels(closed, opened) > 0, "the File menu did not open"
    xwpe.click((FILE_TITLE_CELL + 1) * CELL_W + CELL_W // 2, CELL_H // 2, delay=1.0)
    owner_api.wait_for(lambda: changed_pixels(closed, xwpe.screenshot().crop(dropdown)) == 0,
                       "the File menu to close", WAIT_S)
    assert changed_pixels(closed, xwpe.screenshot().crop(dropdown)) == 0, \
        "the File menu opened again"
