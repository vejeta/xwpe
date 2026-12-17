"""A loop that owns the screen without a box follows a resize, on X11.

The terminal rows are in tests/test_box_layout_loops.py.  Here the window
system tells the editor its new size through an event the editor only reads
when its reader runs.  A program run from the editor (Alt-U) used to leave
that event unread until the program ended: the window of a running program
kept its old size.  The run's loop now takes the size through the screen's
owner, so the desk is laid out for the new size while the program still runs.

The Wayland twin (tests/wayland/test_box_layout_loops.py) runs the same body.
"""
import os
import re

import pytest

import gui_owner as owner_api
from conftest import _sleep
from test_box_layout import (_size, _door, _window, _let_the_window_be_sized,
                             TRACE_NAME,
                             TRACED, FULL_W, FULL_H, SMALL_W, SMALL_H,
                             START_W, START_H, SETTLE_S)

# The program prints READY and holds at a gate the row opens, then ends.
GATE_MARKER = "@@GATE@@"
GATE_SOURCE = (
    "#include <stdio.h>\n#include <unistd.h>\n"
    "int main(void)\n{\n"
    "    printf(\"READY\\n\"); fflush(stdout);\n" + GATE_MARKER + "\n"
    "    printf(\"DONE\\n\");\n    return 0;\n}\n")
GATE_PASS = 1
RESIZED_LAYOUT = re.compile(r"layout resized from \d+x\d+ to \d+x\d+")
RESIZED_LOOP = "loop resized the program's run"


def _trace(xwpe):
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    try:
        with open(path) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _has(lines, matcher):
    return any(matcher(line) for line in lines)


RUN_ENV = dict(TRACED, XWPE_TEST_SOURCE=GATE_SOURCE, XWPE_TEST_GATE="c",
               XWPE_TEST_FILE="g.c")
# The system refuses the program a terminal: its output comes on a pipe.
NO_TERMINAL_ENV = dict(RUN_ENV, XWPE_TEST_FAULT="openpty:1")


# @scenario SC-box-10
@pytest.mark.parametrize("xwpe", [RUN_ENV, NO_TERMINAL_ENV],
                         ids=["terminal", "no-terminal"], indirect=True)
def test_a_run_follows_a_resize_while_the_program_runs(xwpe):
    """Resize the window while the program is held: the trace names the
    desk laid out for the new size and the run told of it before the program
    has ended, not after; with and without a terminal for the program."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+u", delay=0.5)
        assert xwpe.gate.arrived_seen(GATE_PASS), \
            "the program never reached its gate"
        before = len(_trace(xwpe))
        _size(xwpe, SMALL_W, SMALL_H)
        lines = _trace(xwpe)[before:]
        gate_open = xwpe.gate.has_passed(GATE_PASS)
        assert not gate_open, "the program ended before the resize was read"
        assert _has(lines, lambda l: RESIZED_LAYOUT.search(l) is not None), \
            "no layout for the new size while the program ran:\n" + \
            "\n".join(_trace(xwpe))
        assert _has(lines, lambda l: RESIZED_LOOP in l), \
            "the run was not told of the new size:\n" + "\n".join(lines)
        xwpe.gate.open(GATE_PASS)
        assert xwpe.gate.seen(GATE_PASS), "the program never left its gate"
        _sleep(SETTLE_S)
        assert xwpe.proc.poll() is None, "xwpe died after the run"
    finally:
        _size(xwpe, START_W, START_H)


# A text long enough that the thumb's place on the track says where the view
# is: the vertical thumb's top at the window's right edge at the start size.
DRAG_LINES = 150
THUMB_X, THUMB_Y = 1019, 70
BELOW_THE_TRACK_Y = SMALL_H - 15       # past the new track's end: its last place
DRAG_LOOP = "loop resized a scrollbar drag"
DRAG_HELD = "a scrollbar drag"
DRAG_TRACK = re.compile(r"drag track (\d+)-(\d+)")
POINTER_MOVE_S = 0.15                   # the pointer's motion reaches the editor
BUTTON_DOWN_S = 0.2                     # the press is taken before the move
# The marker lands on the cursor, which the drag's end puts in the view: far
# down only if the view followed the pointer to the end of the new track.
FAR_DOWN = 125


DRAG_ENV = dict(TRACED, XWPE_TEST_SOURCE="", XWPE_TEST_STATE_DUMP=True)
UP_KEYS = DRAG_LINES + 20


def _seed(xwpe):
    """DRAG_LINES numbered lines in the buffer and the cursor on the first,
    and the editor has taken every key of it: the drag starts on an editor
    that has nothing left to read."""
    win = _window(xwpe)
    text = "".join("L%03dxxxx\n" % i for i in range(DRAG_LINES))
    taken = owner_api.seed_text(xwpe, text)
    _door(xwpe).tool("key", "--window", win, "--repeat", str(UP_KEYS), "Up")
    owner_api.keys_taken(xwpe, taken + UP_KEYS, "the cursor keys")


def _pointer(xwpe, x, y):
    _door(xwpe).pointer(x, y, window=_window(xwpe))
    _sleep(POINTER_MOVE_S)


def _marker_line(xwpe):
    xwpe.type("ZMARK")
    xwpe.save()
    lines = xwpe.saved_text().splitlines()
    return next((k for k, text in enumerate(lines) if "ZMARK" in text), -1)


# @scenario SC-box-10
@pytest.mark.parametrize("xwpe", [DRAG_ENV], indirect=True)
def test_a_scrollbar_drag_follows_a_resize_and_the_view_the_new_track(xwpe):
    """Take the vertical thumb, make the window smaller with the button still
    held, go on to the end of the new track and let go: the desk is laid out
    before the release, and the view is at the end of the text, the thumb
    having followed the pointer on the track the window has now."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, START_W, START_H)
        _seed(xwpe)
        _pointer(xwpe, THUMB_X, THUMB_Y)
        with _door(xwpe).held_button(1):
            _sleep(BUTTON_DOWN_S)
            _pointer(xwpe, THUMB_X, THUMB_Y + 40)
            before = len(_trace(xwpe))
            _size(xwpe, SMALL_W, SMALL_H)
            _pointer(xwpe, SMALL_W - 5, BELOW_THE_TRACK_Y - 20)
            lines = _trace(xwpe)[before:]
            held = _has(_trace(xwpe), lambda l: DRAG_HELD in l)
            _pointer(xwpe, SMALL_W - 5, BELOW_THE_TRACK_Y)
        _sleep(SETTLE_S)
        assert held, "the drag never took the screen"
        assert _has(lines, lambda l: RESIZED_LAYOUT.search(l) is not None), \
            "no layout for the new size during the drag:\n" + "\n".join(lines)
        assert _has(lines, lambda l: DRAG_LOOP in l), \
            "the drag was not told of the new size:\n" + "\n".join(lines)
        tracks = [DRAG_TRACK.search(l) for l in lines]
        tracks = [m for m in tracks if m is not None]
        assert tracks, \
            "the drag did not take the track of the new size:\n" + \
            "\n".join(lines)
        assert int(tracks[-1].group(2)) <= SMALL_H, \
            "the drag's track ends at %s, below the %d-pixel window" % (
                tracks[-1].group(2), SMALL_H)
        assert xwpe.proc.poll() is None, "xwpe died during the drag"
        at = _marker_line(xwpe)
        assert at > FAR_DOWN, \
            "the marker landed on line %d of %d: the view did not follow " \
            "the pointer to the end of the new track" % (at, DRAG_LINES)
    finally:
        _size(xwpe, START_W, START_H)
