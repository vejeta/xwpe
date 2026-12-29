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
XTERM = ("--class", "XTerm")
XTERM_S = 10
PARAMS = [(dict(env, XWPE_TEST_SOURCE=text, XWPE_TEST_UI_TRACE=True), expects, steps)
          for _, expects, text, env, steps in CASES]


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

    def leave_the_shell(self):
        """The shell ran in an xterm, which waits for Return when it has ended."""
        door = self.xwpe.door
        ids = door.window_ids(*XTERM)
        assert ids, "File > Shell opened no xterm"
        door.focus(ids[-1])
        door.key("Return")
        owner_api.wait_for(lambda: not door.window_ids(*XTERM), "the xterm to close", XTERM_S)
        self.xwpe.focus()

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
                         ids=[c[0] for c in CASES])
def test_a_click_on_a_changing_screen(says_fifo, xwpe, expects, steps):
    hand = Hand(xwpe)
    hand.let_the_window_be_sized()
    play(hand, expects, steps)
