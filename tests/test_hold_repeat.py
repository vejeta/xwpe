"""The arrow buttons of a window repeat while they are held (terminal).

A press on an arrow button at the end of a scrollbar moves the cursor one
step, and keeps moving it at the repeat pace while the button is down, with
or without motion, until the release.  The editor sleeps in its own loop
between the steps (the held-button owner, we_hold.c, E_HOLD_REPEAT), so the
request to end it is served with the button down and a new size stops the
repeat.  The X11 and Wayland rows are in tests/x11/test_hold_repeat.py.

The hold is a raw SGR press with motion reports and no release, the way a
terminal reports a button still down.  The window is 80 x 30: its right edge
carries the vertical arrows (column 80, rows 3 and 20, 1-based) and its
bottom edge the horizontal ones (row 21, columns 20 and 78).
"""
import os
import re
import signal
import time

from hold_rows import (CPU_BOUND, check_click_steps, check_repeat_pace,
                       cpu_fraction as _cpu_fraction, last_repeat_hold)
from wpe_driver import WpeSession, wait_until

LINES = 120
SEED = "".join("line %03d of the text\n" % i for i in range(LINES))
BIG_SEED = "".join("line %04d of the text\n" % i for i in range(1000))
SHORT_SEED = "one\ntwo\nthree\n"      # the cursor reaches its end at once
UP_ARROW = (80, 3)                    # 1-based (col, row)
DOWN_ARROW = (80, 20)
LEFT_ARROW = (20, 21)
RIGHT_ARROW = (78, 21)
SETTLE_S = 0.6
HOLD_S = 1.2                          # about 24 steps at the repeat pace
MIN_STEPS = 8                         # far more than a press, far under the pace
MOTION_REPORTS = 100                  # in HOLD_S: far more than the pace
REPEAT_DELAY_S = 0.4                  # E_HOLD_REPEAT_DELAY_MS: before the first repeat
REPEAT_PACE_S = 0.05                  # E_HOLD_REPEAT_MS: between the repeats
SHORT_CLICK_S = 0.15                  # a click held a moment: inside the delay
PACE_LOW = 0.5                        # the fewest repeats of the pace the row accepts
PACE_HIGH = 1.25                      # the most, and ...
PACE_SLACK = 3                        # ... a few over, for a timer a turn early
LOOK_S = 0.8                          # how long a row watches the cursor stay
END_BOUND_S = 3.0
CPU_WATCH_S = 2.0
POSITION = re.compile(r"(\d+):(\d+)")


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _position(w):
    """(line, column) the status row shows, 1-based."""
    for row in w.display():
        found = POSITION.search(row)
        if found:
            return int(found.group(1)), int(found.group(2))
    raise AssertionError("no line:column on the screen:\n" + "\n".join(w.display()))


def _press(w, where):
    """Press on @where and keep the button down."""
    w.key(_sgr(0, where[0], where[1]), delay=SETTLE_S)


def _release(w, where):
    """Let the button go over @where."""
    w.key(_sgr(0, where[0], where[1], press=False), delay=SETTLE_S)


def _held_for(w, where, seconds=HOLD_S):
    """Hold the button on @where for @seconds and let it go."""
    w.key(_sgr(0, where[0], where[1]), delay=seconds)
    _release(w, where)


def _stays_put(w, what):
    """The cursor does not move from where it is for LOOK_S: the editor is
    read for that long and a move of the cursor ends the wait early."""
    first = _position(w)
    moved = wait_until(w, lambda: _position(w) != first, LOOK_S, what=what)
    assert not moved, what


def _click(w, where, held_s=0.0):
    """Press on @where, keep the button down @held_s seconds, let it go.

    The hold is real time: w.key scales its delay with XWPE_TEST_WAIT_SCALE,
    which would turn a 0.15 s click into one longer than the repeat delay, so
    the press is written and the editor is read for exactly @held_s."""
    os.write(w.input_fd, _sgr(0, where[0], where[1]).encode())
    if held_s:
        w._read_for(held_s, 0)
    _release(w, where)


# @scenario SC-hold-repeat-08
def test_a_click_on_a_vertical_arrow_moves_one_line(tmp_path):
    """A press and release in one go on the down arrow: exactly one line."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(_sgr(0, *DOWN_ARROW) + _sgr(0, *DOWN_ARROW, press=False), delay=SETTLE_S)
        assert _position(w)[0] == 2, "a click moved the cursor to line %d" % _position(w)[0]


# @scenario SC-hold-repeat-09
def test_a_click_on_a_horizontal_arrow_moves_one_column(tmp_path):
    """A press and release in one go on the right arrow: exactly one column."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(_sgr(0, *RIGHT_ARROW) + _sgr(0, *RIGHT_ARROW, press=False), delay=SETTLE_S)
        assert _position(w)[1] == 2, "a click moved the cursor to column %d" % _position(w)[1]


# @scenario SC-hold-repeat-10
def test_a_click_held_a_moment_moves_one_line_not_several(tmp_path):
    """The down arrow is held for less than the repeat's first delay: the
    repeat has not started, so the cursor is one line down.  The delay is
    counted on the editor's clock (its trace names when it read the press and
    the release), so a release that reached a loaded editor late does not
    make the row fail: the editor's own count of steps is what is judged."""
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), SEED, env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        _click(w, DOWN_ARROW, SHORT_CLICK_S)
        moved = _position(w)[0] - 1
        assert wait_until(w, lambda: last_repeat_hold(_trace_text(trace)) is not None,
                          5, what="the editor to trace the hold")
        check_click_steps(_trace_text(trace), REPEAT_DELAY_S * 1000, moved)


def _trace_text(path):
    """What the editor has traced so far, empty before it traced anything."""
    try:
        return path.read_text()
    except OSError:
        return ""


# @scenario SC-hold-repeat-01
def test_a_held_down_arrow_scrolls_by_repeat_and_stops_at_the_release(tmp_path):
    """The down arrow is held with no motion: the cursor goes down many
    lines, and stays where it was when the button came up."""
    with WpeSession(str(tmp_path), SEED) as w:
        _held_for(w, DOWN_ARROW)
        line = _position(w)[0]
        assert line - 1 >= MIN_STEPS, "the held arrow moved the cursor to line %d" % line
        _stays_put(w, "the cursor went on after the release")


# @scenario SC-hold-repeat-02
def test_a_held_up_arrow_scrolls_by_repeat_and_stops_at_the_release(tmp_path):
    """The up arrow is held after the down one took the cursor away from
    the top: the cursor goes up many lines, and stops at the release."""
    with WpeSession(str(tmp_path), SEED) as w:
        _held_for(w, DOWN_ARROW, 2.0)
        low = _position(w)[0]
        _held_for(w, UP_ARROW)
        line = _position(w)[0]
        assert low - line >= MIN_STEPS, "the held up arrow went from line %d to %d" % (low, line)
        _stays_put(w, "the cursor went on after the release")


# @scenario SC-hold-repeat-03
def test_held_horizontal_arrows_repeat_and_stop_at_the_release(tmp_path):
    """The right arrow is held, then the left one: the cursor goes along
    the line and back, many columns each time, and stops at the release."""
    with WpeSession(str(tmp_path), SEED) as w:
        _held_for(w, RIGHT_ARROW)
        col = _position(w)[1]
        assert col - 1 >= MIN_STEPS, "the held right arrow moved the cursor to column %d" % col
        _stays_put(w, "the cursor went on after the release")
        _held_for(w, LEFT_ARROW)
        back = _position(w)[1]
        assert col - back >= MIN_STEPS, "the held left arrow went from column %d to %d" % (col, back)


# @scenario SC-hold-repeat-04
def test_the_repeat_pace_does_not_follow_the_pointer_reports(tmp_path):
    """The down arrow is held while the terminal reports motion, a hundred
    reports sent one after the other over two cells.  The lines the cursor
    went down are those of the pace over the time the button was down: the
    first after the delay, then one per repeat.  A hold that stepped for
    every report would go down a hundred."""
    other_cell = (DOWN_ARROW[0], DOWN_ARROW[1] - 1)
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), BIG_SEED, env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        _press(w, DOWN_ARROW)
        for i in range(MOTION_REPORTS):
            cell = DOWN_ARROW if i % 2 == 0 else other_cell
            w.key(_sgr(32, cell[0], cell[1]), delay=0)
        w.key(_sgr(32, DOWN_ARROW[0], DOWN_ARROW[1]), delay=HOLD_S)
        _release(w, DOWN_ARROW)
        moved = _position(w)[0] - 1          # the click's own step is the first line
        assert wait_until(w, lambda: last_repeat_hold(_trace_text(trace)) is not None,
                          5, what="the editor to trace the hold")
        check_repeat_pace(_trace_text(trace), REPEAT_DELAY_S * 1000,
                          REPEAT_PACE_S * 1000, moved, PACE_LOW, PACE_HIGH, PACE_SLACK)


# @scenario SC-hold-repeat-05
def test_a_held_arrow_with_nothing_to_move_uses_no_cpu(tmp_path):
    """The down arrow held on the last line for seconds: the editor sleeps
    between the repeats."""
    with WpeSession(str(tmp_path), SHORT_SEED) as w:
        _press(w, DOWN_ARROW)
        used = _cpu_fraction(w.proc.pid, CPU_WATCH_S)
        assert used < CPU_BOUND, \
            "the editor used %.0f%% of a core with an arrow held" % (used * 100)
        _release(w, DOWN_ARROW)
        assert w.alive()


# @scenario SC-hold-repeat-06
def test_sigterm_with_an_arrow_held_ends_the_editor(tmp_path):
    """The down arrow held and SIGTERM: the editor ends within seconds."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, DOWN_ARROW)
        os.kill(w.proc.pid, signal.SIGTERM)
        w.ended_within(END_BOUND_S, "the editor to end by SIGTERM with an arrow held")
        assert w.proc.poll() == -signal.SIGTERM


# @scenario SC-hold-repeat-07
def test_a_new_size_stops_the_repeat_of_a_held_arrow(tmp_path):
    """The down arrow held and the terminal resized: the cursor moves no
    more while the button stays down."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, DOWN_ARROW)
        w.resize(100, 32, delay=SETTLE_S)
        _stays_put(w, "the repeat went on after the new size")
        _release(w, DOWN_ARROW)
        assert w.alive()
