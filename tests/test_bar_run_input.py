"""The bar of a program that runs under the debugger and waits for input keeps its keys on a narrow screen.

While the program waits for what he types, the bar under the window names where his input goes ("Runs: its
input in Messages, Ctrl-G P" in his file, "You type to the program (Ctrl-D ends it)" in Messages).  Those words
have no key.  At 60 columns the words had been the last entry of the bar, so they stayed and Quit went; at 40
Help, Pause and Quit all went.  The words go first now: at 80, 60 and 40 columns Help, Pause and Quit stand, a
click on Quit ends the session, and a click on the words does nothing.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_bar_run_input.py
"""
import contextlib

import pytest

from host_tools import require
from test_debugged_program_terminal import ALT_1, CTRL_G, IN_HIS_FILE, IN_MESSAGES, PY, SHOW_S, _bottom, _go, _text
from wpe_driver import WpeSession, wait_until

HELP, PAUSE = "F1 Help", "Pause"
QUIT_WORDS = ("Quit", "Stop")          # the Borland bar says Quit, the Modern one Stop
SENTENCES = {"his file": IN_HIS_FILE, "messages": IN_MESSAGES}
CLICK_ROW = 24
EDITING_BAR = "F2 Save"                # the editor's own bar is back when the session has ended; "Search" does not fit at 40
QUIT_QUESTION = "Quit Debugger"        # what a click on Quit asks, with Yes, No and Cancel


@contextlib.contextmanager
def _program_waiting(tmp_path, cols, where):
    """A Python program under the debugger that waits for input, with his file or Messages in front."""
    require("python3")
    with WpeSession(str(tmp_path), PY["asks"], filename="p.py", cols=cols, rows=24, wait=2.0) as w:
        _go(w, "name?")
        if where == "his file":
            w.key(ALT_1, delay=0.5)
        assert wait_until(w, lambda: SENTENCES[where] in _bottom(w) or cols < 80, SHOW_S, what="the bar of a program that waits")
        yield w


def _has_quit(bar):
    return any(word in bar for word in QUIT_WORDS)


# @scenario SC-bar-fit-09
@pytest.mark.parametrize("where", ["his file", "messages"])
@pytest.mark.parametrize("cols", [80, 60, 40])
def test_help_pause_and_quit_stand_beside_the_words_that_say_where_his_input_goes(tmp_path, cols, where):
    with _program_waiting(tmp_path, cols, where) as w:
        bar = _bottom(w)
        assert HELP in bar and PAUSE in bar and _has_quit(bar), "the bar lost a key at %d columns: %r" % (cols, bar)
        if cols < 80:
            assert SENTENCES[where] not in bar, "the words stand where a key should: %r" % bar


# @scenario SC-bar-fit-09
@pytest.mark.parametrize("cols", [60, 40])
def test_a_click_on_quit_ends_the_session_where_it_is_drawn(tmp_path, cols):
    with _program_waiting(tmp_path, cols, "his file") as w:
        bar = _bottom(w)
        word = next(x for x in QUIT_WORDS if x in bar)
        x = bar.rindex(word) + len(word) // 2
        w.key("\033[<0;%d;%dM" % (x + 1, CLICK_ROW), delay=0.2)
        w.key("\033[<0;%d;%dm" % (x + 1, CLICK_ROW), delay=0.5)
        assert wait_until(w, lambda: QUIT_QUESTION in _text(w), SHOW_S, what="the question that ends the session"), _text(w)
        w.key("y", delay=0.3)                       # Yes
        assert wait_until(w, lambda: EDITING_BAR in _bottom(w) and PAUSE not in _bottom(w), SHOW_S,
                          what="the editing bar again, the session ended"), _text(w)


# @scenario SC-bar-fit-09
def test_a_click_on_the_words_does_nothing(tmp_path):
    with _program_waiting(tmp_path, 80, "his file") as w:
        bar = _bottom(w)
        assert IN_HIS_FILE in bar, repr(bar)
        x = bar.index(IN_HIS_FILE) + len(IN_HIS_FILE) // 2
        w.key("\033[<0;%d;%dM" % (x + 1, CLICK_ROW), delay=0.2)
        w.key("\033[<0;%d;%dm" % (x + 1, CLICK_ROW), delay=0.6)
        assert HELP in _bottom(w) and PAUSE in _bottom(w) and IN_HIS_FILE in _bottom(w), \
            "the click on the words did something: %r" % _bottom(w)
        w.key(CTRL_G, "p", delay=0.4)             # the program is still there to answer
        assert wait_until(w, lambda: IN_MESSAGES in _bottom(w), SHOW_S, what="that he types to it"), _text(w)
