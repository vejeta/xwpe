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
                                  _subfolder, _trace, _wait, program_script)

CELL_W, CELL_H = 8, 17         # a cell of the graphical editor, in pixels
# The home of these rows trusts "/", which no start gives gdb.
GUARD_LINE = "No other file of the folder runs; not all your gdb folders load."
PLACED = re.compile(r"layout placed a dialog at (\d+),(\d+) (\d+)x(\d+)")
USE_MINE_FROM_LEFT = 4         # the middle of "Use mine", from the middle of the box
BUTTONS_FROM_BOTTOM = 2        # the buttons' row, from the row after the box's last
# The answer starts the build, whose waiting line keeps the frame moving.
BUILDS_AT_THE_ANSWER = dict(SUB_SESSION, XWPE_TEST_STREAMING=True)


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
@pytest.mark.parametrize("xwpe", [BUILDS_AT_THE_ANSWER], indirect=True)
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
@pytest.mark.parametrize("xwpe", [BUILDS_AT_THE_ANSWER], indirect=True)
def test_a_script_changed_while_the_question_is_open_is_not_run(program_script, xwpe):
    """The question, asked before the build, showed t.e-gdb.py; the file is
    edited while it is open and Run it is answered.  After the build the
    question comes again, with the new line; edited under that one, the start
    is refused, said in the trace.  The edited script never runs."""
    script = program_script / "sub" / "t.e-gdb.py"
    _sleep(SETTLE_S)
    xwpe.key("ctrl+g", "r", delay=0.6)
    for asked, line in ((1, "# edited before the build"), (2, "# edited after it")):
        assert _wait(lambda: _trace(program_script).count("startcmd ask debug/gdb") == asked, ASK_WAIT_S), \
            _trace(program_script)
        _sleep(SETTLE_S)
        shown = _trace(program_script).rsplit("startplan judge debug/gdb", 1)[1]
        assert ("# edited before the build" in shown) == (asked == 2), shown
        assert not (program_script / "ran").exists(), "the script ran before the answer"
        script.write_text(script.read_text() + line + "\n")
        xwpe.key("alt+r", delay=0.6)
    assert _wait(lambda: "a start-up file changed after the box showed it" in
                 _trace(program_script), ASK_WAIT_S), _trace(program_script)
    _sleep(RAN_WAIT_S)
    assert not (program_script / "ran").exists(), "the edited script ran"
    assert xwpe.proc.poll() is None, "xwpe died refusing the start"


WORDS_SOURCE = """#include <stdio.h>
int main(int c, char **v) {
  FILE *f = fopen("words.out", "w");
  for (int i = 1; i < c; i++) fprintf(f, "[%s]", v[i]);
  return fclose(f);
}
"""
WORDS_SESSION = dict(BUILDS_AT_THE_ANSWER, XWPE_TEST_SOURCE=WORDS_SOURCE)
FOLDER_ARGS_LINE = "Arguments = alpha beta"
STOPS = 4                      # a stop at the program's start, then on


@pytest.fixture
def folder_arguments(tmp_path):
    """The start folder's xwperc gives the program its Arguments."""
    _subfolder(tmp_path)
    (tmp_path / "xwperc").write_text("[Programming]\nArguments : alpha beta\n")
    return tmp_path


@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [WORDS_SESSION], indirect=True)
def test_a_folders_arguments_are_shown_and_reach_the_program(folder_arguments, xwpe):
    """The question names the folder's Arguments; Run it hands them over."""
    words = folder_arguments / "sub" / "words.out"
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: "startcmd ask debug/gdb" in _trace(folder_arguments), ASK_WAIT_S), \
        _trace(folder_arguments)
    assert FOLDER_ARGS_LINE in _trace(folder_arguments), _trace(folder_arguments)
    assert not words.exists(), "the program ran before the answer"
    for _ in range(STOPS):                    # too early a press is asked for again
        xwpe.key("alt+r", delay=0.6)
        if _wait(lambda: "startcmd answer debug/gdb" in _trace(folder_arguments), 3):
            break
    for _ in range(STOPS):
        if _wait(words.exists, RAN_WAIT_S):
            break
        xwpe.key("ctrl+g", "r", delay=0.8)
    assert _wait(lambda: words.exists() and words.read_text() == "[alpha][beta]",
                 ASK_WAIT_S), _trace(folder_arguments)

