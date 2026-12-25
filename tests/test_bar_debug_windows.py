"""The bars where he stops a program keep whole words, Help and Quit (Stop) at 60 and 40 columns.

- The run bar (a program waits for his input) in the Modern style: Pause and Stop stand with Help.  The Borland
  style is held by tests/test_bar_run_input.py.
- The Watches window's bar: its words are the words of the wide bar, none cut, with Help and Quit.
- The Stack window's bar, shown on a frame that names no file: the same.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_bar_debug_windows.py
"""
import platform

import pytest

from host_tools import require
from test_bar_run_input import HELP, PAUSE
from test_debugged_program_terminal import PY, _bottom, _go, _text
from test_debugger_integration import (
    CTRL_G, NO_LINE_BREAK_LINE, NO_LINE_FRAME_PROG, STEP_TIMEOUT_S, X86_64_MACHINES,
    _add_watch, _bottom_bar, _c_session, _cursor_on_frame, _need, _screen, _start_c_session, _stop_on,
    _switch_to_cua, _wait_for)
from wpe_driver import WpeSession

WIDE = 100
STOP = "Stop"                      # the Modern bar's Quit while a program runs
QUIT_WORDS = ("Quit", "Stop")


def _cut_words(narrow, wide):
    """The words of @narrow that the wide bar does not have: a word cut by the edge."""
    known = set(wide.split())
    return [x for x in narrow.split() if x not in known]


# @scenario SC-bar-fit-12
@pytest.mark.parametrize("cols", [60, 40])
def test_the_modern_run_bar_keeps_help_pause_and_stop(tmp_path, cols):
    require("python3")
    with WpeSession(str(tmp_path), PY["asks"], filename="p.py", cols=cols, rows=24, wait=2.0) as w:
        _go(w, "name?")
        _switch_to_cua(w)              # the Modern style has no debugger prefix: the session starts in Borland keys
        bar = _bottom(w)
        assert HELP in bar and PAUSE in bar and STOP in bar, "the Modern run bar lost a key at %d columns: %r" % (cols, bar)


def _watches_bar(tmp_path, cols):
    """The bottom row with the Watches window in front, on a screen of @cols columns."""
    with _c_session(tmp_path, cols=cols, rows=24) as w:
        _start_c_session(w)
        _add_watch(w, "x")
        assert _wait_for(w, lambda: "Watches" in _screen(w), STEP_TIMEOUT_S), _screen(w)
        return _bottom_bar(w)


# @scenario SC-bar-fit-12
@pytest.mark.parametrize("cols", [60, 40])
def test_the_watches_bar_keeps_whole_words_help_and_quit(tmp_path, cols):
    _need("gcc", "gdb")
    wide_dir = tmp_path / "wide"
    wide_dir.mkdir()
    wide = _watches_bar(wide_dir, WIDE)
    bar = _watches_bar(tmp_path, cols)
    assert HELP in bar and any(q in bar for q in QUIT_WORDS), "Help or Quit is not on the Watches bar: %r" % bar
    assert _cut_words(bar, wide) == [], "a word of the Watches bar is cut at %d columns: %r (wide: %r)" % (cols, bar, wide)


def _stack_bar(tmp_path, cols):
    """The bottom row on a frame that names no file, on a screen of @cols columns."""
    with WpeSession(str(tmp_path), NO_LINE_FRAME_PROG, filename="p.c", wait=1.5, cols=cols, rows=40) as w:
        _stop_on(w, NO_LINE_BREAK_LINE)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: "#2  " in _screen(w), STEP_TIMEOUT_S), _screen(w)
        assert _cursor_on_frame(w, 1), _screen(w)
        assert _wait_for(w, lambda: HELP in _bottom_bar(w) or cols < 100, STEP_TIMEOUT_S), _screen(w)
        return _bottom_bar(w)


# @scenario SC-bar-fit-12
@pytest.mark.parametrize("cols", [60, 40])
def test_the_stack_bar_on_a_frame_without_a_file_keeps_whole_words_and_help(tmp_path, cols):
    _need("gcc", "gdb")
    if platform.machine() not in X86_64_MACHINES:
        pytest.skip("the frame without line information is x86-64 assembler")
    wide_dir = tmp_path / "wide"
    wide_dir.mkdir()
    wide = _stack_bar(wide_dir, 160)
    bar = _stack_bar(tmp_path, cols)
    assert HELP in bar, "Help is not on the Stack bar at %d columns: %r" % (cols, bar)
    assert _cut_words(bar, wide) == [], "a word of the Stack bar is cut at %d columns: %r (wide: %r)" % (cols, bar, wide)
