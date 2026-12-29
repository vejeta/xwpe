"""The table of clicks on a changing screen (tests/click_table.py), in the terminal."""
import os

import pytest

import gui_owner
from click_table import CASES, SAYS_FIFO, ask_the_notice, play
from wpe_driver import WpeSession

SIZE = (120, 44)               # columns, rows
SETTLE_S = 1.5
KEYS = {"alt+f": "\033f", "alt+F2": "\033\033OQ", "ctrl+l": "\014", "ctrl+w": "\027",
        "F5": "\033[15~", "Escape": "\033\033", "Return": "\r", "Left": "\033OD",
        "Right": "\033OC", "Down": "\033OB", "alt+o": "\033o",
        "shift+Down": "\033[1;2B", "shift+Up": "\033[1;2A", "ctrl+Insert": "\033[2;5~", "shift+Insert": "\033[2;2~"}
BUTTON, MOTION = 0, 32         # what a report names


def _report(what, cell, end):
    return "\033[<%d;%d;%d%s" % (what, cell[0] + 1, cell[1] + 1, end)


class Hand:
    """The user at a terminal."""

    size = SIZE

    def __init__(self, session, trace, folder):
        self.session = session
        self.trace = trace
        self.folder = folder

    def held(self):
        return gui_owner.held(self.session)

    def ask(self):
        ask_the_notice(self.folder)

    def leave_the_shell(self):
        """A shell that has ended gives the terminal back by itself."""

    def key(self, *names):
        self.type("".join(KEYS.get(name, name) for name in names))

    def type(self, text):
        self.session.key(text, delay=0)

    def click(self, cell):
        self.type(_report(BUTTON, cell, "M") + _report(BUTTON, cell, "m"))

    def drag(self, cell, to):
        self.type(_report(BUTTON, cell, "M") + _report(MOTION, to, "M") +
                  _report(BUTTON, to, "m"))

    def resize(self, columns, rows):
        self.session.resize(columns, rows, delay=0)

    def settle(self, seconds=SETTLE_S):
        self.session.key("", delay=seconds)

    def save(self):
        self.session.save()

    def text(self):
        return self.session.text()


# @scenario SC-box-04
@pytest.mark.parametrize("name,expects,text,env,steps", CASES, ids=[c[0] for c in CASES])
def test_a_click_on_a_changing_screen(tmp_path, name, expects, text, env, steps):
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(str(tmp_path / SAYS_FIFO))
    with WpeSession(str(tmp_path), text, rows=SIZE[1], cols=SIZE[0],
                    env_extra=dict(env, XWPE_UI_TRACE=trace)) as session:
        play(Hand(session, trace, str(tmp_path)), expects, steps)
