"""A click on Quit of the bottom bar ends the editor (X11).

The terminal rows (tests/test_bar_fit_narrow.py, tests/test_bar_more_windows.py) carry the sizes and the keys, and
tests/x11/test_bar_fit_narrow.py the packing on a small window.  This row holds that the graphical display's pointer
reaches the entry as the bar is drawn: a click on the word Quit, where the bar stands, ends the editor.

The Wayland twin runs the body of this module (tests/wayland/test_bar_click_quit.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_bar_click_quit.py
"""
import pytest

import gui_owner as owner_api
from edit_model.gui_session import GuiEditSession
from test_box_layout import CELL_H, CELL_W

ENV = {"XWPE_TEST_STATE_DUMP": True}
QUIT = "Alt-X Quit"
END_WAIT_S = 10.0


# @scenario SC-bar-fit-13
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_click_on_quit_of_the_bar_ends_the_editor(xwpe):
    ses = GuiEditSession(xwpe, "t.c")
    dump = ses.send([], timeout=20)
    row = max(dump.screen)
    bar = dump.screen[row]
    assert QUIT in bar, "Quit is not on the bottom row: %r" % bar
    col = bar.index(QUIT) + len(QUIT) // 2
    xwpe.click(col * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2, delay=0.5)
    owner_api.wait_for(lambda: xwpe.proc.poll() is not None, "the click on Quit to end the editor", END_WAIT_S)
