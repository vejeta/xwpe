"""The table of clicks on a changing screen (tests/click_table.py), on the
graphical displays.  The Wayland twin (tests/wayland/test_click_table_gui.py)
runs this module under its own fixture.
"""
import os

import pytest

import gui_owner as owner_api
from build_config import requires_gui
from click_table import CASES, SAYS_FIFO, ask_the_notice, play
from conftest import _real_sleep

CELL_W, CELL_H = 8, 17
SIZE = (128, 45)               # columns, rows of the window every row starts with
SETTLE_S = 1.5
# The shell of a graphical display is an xterm that waits for its user, so
# this case is the terminal's alone here.
GUI_CASES = [c for c in CASES if c[0] != "a shell and back"]
PARAMS = [(dict(env, XWPE_TEST_SOURCE=text, XWPE_TEST_UI_TRACE=True), expects, steps)
          for _, expects, text, env, steps in GUI_CASES]


class Hand:
    """The user at a window."""

    size = SIZE

    def __init__(self, xwpe):
        self.xwpe = xwpe
        self.trace = xwpe.ui_trace
        self.window = getattr(xwpe, "win", None) or xwpe.wid

    def held(self):
        return owner_api.held(self.xwpe)

    def ask(self):
        ask_the_notice(os.path.dirname(self.xwpe.srcfile))

    def key(self, *names):
        for name in names:
            self.xwpe.key_now(name)

    def type(self, text):
        self.xwpe.type_now(text)

    def _point(self, cell):
        x, y = cell[0] * CELL_W + CELL_W // 2, cell[1] * CELL_H + CELL_H // 2
        self.xwpe.door.pointer(x, y, window=self.window)
        self.xwpe.door.pointer(x + 1, y, window=self.window)

    def click(self, cell):
        self._point(cell)
        self.xwpe.door.click(1)

    def drag(self, cell, to):
        self._point(cell)
        with self.xwpe.door.held_button(1):
            self._point(to)

    def let_the_window_be_sized(self):
        """The harness's window manager keeps the window full-screen; a window
        it does not manage keeps the size it is given."""
        if getattr(self.xwpe, "win", None) is None:
            return
        door = self.xwpe.door
        door.tool("set_window", "--overrideredirect", "1", self.window)
        door.tool("windowunmap", "--sync", self.window)
        door.tool("windowmap", "--sync", self.window)
        self.xwpe.focus()

    def resize(self, columns, rows):
        self.xwpe.door.resize(self.window, columns * CELL_W, rows * CELL_H, wait=False)

    def settle(self, seconds=SETTLE_S):
        _real_sleep(seconds)

    def save(self):
        self.xwpe.save(settle=30)

    def text(self):
        return self.xwpe.saved_text()


@pytest.fixture
def says_fifo(tmp_path):
    """The fifo of the notice cases, there before the editor opens it."""
    os.mkfifo(str(tmp_path / SAYS_FIFO))


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe,expects,steps", PARAMS, indirect=["xwpe"],
                         ids=[c[0] for c in GUI_CASES])
def test_a_click_on_a_changing_screen(says_fifo, xwpe, expects, steps):
    hand = Hand(xwpe)
    hand.let_the_window_be_sized()
    play(hand, expects, steps)
