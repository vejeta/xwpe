"""The start question of a gdb start, on X11: opened, said, answered.

The question a debug start asks is one box on the terminal, X11 and Wayland.
A folder's script beside the program opens it; it says what the editor keeps
out of the start in a line of its own; Alt-U, a click on Use mine and Escape
answer it; and a file edited while it is open is not run, the start refused
and traced.  The Wayland twin (tests/wayland/test_startplan_boxes.py) runs
these same bodies; the terminal rows, the short screens among them, are in
tests/test_startplan_gdb_apart.py.
"""
import re

import pytest
from host_tools import needs

from conftest import _sleep, changed_pixels
from test_startplan_debug import (ASK_WAIT_S, BOX_PX_MIN, RAN_WAIT_S, SETTLE_S, SUB_SESSION,
                                  _trace, _wait, program_script)

CELL_W, CELL_H = 8, 17         # a cell of the graphical editor, in pixels
GUARD_LINE = "No other file in the folder runs, even one your ~/.gdbinit trusts."
PLACED = re.compile(r"layout placed a dialog at (\d+),(\d+) (\d+)x(\d+)")
USE_MINE_FROM_LEFT = 4         # the middle of "Use mine", from the middle of the box
BUTTONS_FROM_BOTTOM = 2        # the buttons' row, from the row after the box's last


def _use_mine_pixel(tmp_path):
    """The pixel in the middle of Use mine, from the box's place the editor
    traced: the buttons are the box's third row from its bottom."""
    placed = PLACED.findall(_trace(tmp_path))
    assert placed, _trace(tmp_path)
    left, top, width, height = (int(v) for v in placed[-1])
    col = left + width // 2 - 5 + USE_MINE_FROM_LEFT
    row = top + height - BUTTONS_FROM_BOTTOM
    return col * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2


# @scenario SC-debug-116
@needs("gcc", "gdb")
@pytest.mark.parametrize("answer", ["alt+u", "click", "Escape"])
@pytest.mark.parametrize("xwpe", [SUB_SESSION], indirect=True)
def test_the_start_question_is_drawn_says_what_it_keeps_out_and_takes_every_answer(
        program_script, xwpe, answer):
    """Ctrl-G R draws the question for the script beside the program, with
    the line that says what stays out; the answer by key or by click is
    taken and the script never runs."""
    _sleep(SETTLE_S)
    before = xwpe.screenshot()
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: "startcmd ask debug/gdb" in _trace(program_script), ASK_WAIT_S), \
        _trace(program_script)
    _sleep(SETTLE_S)
    drawn = changed_pixels(before, xwpe.screenshot())
    if answer == "click":
        xwpe.click(*_use_mine_pixel(program_script), delay=0.6)
    else:
        xwpe.key(answer, delay=0.6)
    taken = "cancel" if answer == "Escape" else "own"
    assert _wait(lambda: "startcmd answer debug/gdb %s" % taken in _trace(program_script),
                 ASK_WAIT_S), _trace(program_script)
    said = _trace(program_script)
    _sleep(RAN_WAIT_S)
    assert drawn >= BOX_PX_MIN, "the question was not drawn (%d pixels changed)" % drawn
    assert "startplan line " + GUARD_LINE in said, said
    assert not (program_script / "ran").exists(), "the script ran without Run it"
    assert xwpe.proc.poll() is None, "xwpe died answering the question"


# @scenario SC-debug-116
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [SUB_SESSION], indirect=True)
def test_a_script_changed_while_the_question_is_open_is_not_run(program_script, xwpe):
    """The question showed t.e-gdb.py; the file is edited while it is open and
    Run it is answered: the start is refused, said in the trace, and the
    edited script never runs."""
    script = program_script / "sub" / "t.e-gdb.py"
    _sleep(SETTLE_S)
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: "startcmd ask debug/gdb" in _trace(program_script), ASK_WAIT_S), \
        _trace(program_script)
    _sleep(SETTLE_S)
    script.write_text(script.read_text() + "# edited while the question was open\n")
    xwpe.key("alt+r", delay=0.6)
    assert _wait(lambda: "a start-up file changed after the box showed it" in
                 _trace(program_script), ASK_WAIT_S), _trace(program_script)
    _sleep(RAN_WAIT_S)
    assert not (program_script / "ran").exists(), "the edited script ran"
    assert xwpe.proc.poll() is None, "xwpe died refusing the start"

