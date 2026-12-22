"""The arrow buttons of a window repeat while they are held (X11).

A press on an arrow button at the end of a scrollbar moves the cursor one
step and keeps moving it at the repeat pace while the button is down, with or
without motion, until the release.  The editor sleeps in its own loop between
the steps (the held-button owner, we_hold.c, EHoldPace E_HOLD_REPEAT), so the
request to end it is served with the button down and a new size stops the
repeat.  Native Wayland runs the same rows (tests/wayland/test_hold_repeat.py);
the terminal's twin is tests/test_hold_repeat.py.

The rows that watch pixels run WITHOUT the state dump: a spinning editor
blocks on the dump's full pipe and reads as idle there.  What moved is read
from the screen.  The rows that read where the cursor is wait for the
editor's own count of the inputs they sent, a button press among them: a
dump newer than the last one the row saw can be the dump a click provoked,
and not the answer to the key that asked.
"""
import signal
import time

import pytest

import gui_owner
from conftest import changed_pixels
from edit_model.oracle import Dump
from hold_rows import (CPU_BOUND, check_click_steps, check_repeat_pace,
                       cpu_fraction as _cpu_fraction, last_repeat_hold)
from test_box_layout import _door, _window

LINES = 120
SOURCE = "".join("L%03dxxxx\n" % i for i in range(LINES))
SEEDED = {"XWPE_TEST_SOURCE": SOURCE}   # no state dump: a spin must show
SEEDED_TRACED = {"XWPE_TEST_SOURCE": SOURCE,
                 "XWPE_TEST_UI_TRACE": True}   # ... and its word on a new size
LAID_OUT_LINE = "loop resized "   # the editor's trace: a loop took a new size
SHOWN_TRACE = 2000                # the end of the trace, for a failure line
COUNTED = {"XWPE_TEST_SOURCE": SOURCE, "XWPE_TEST_STATE_DUMP": True}   # the editor says where its cursor is
TRACED = {"XWPE_TEST_SOURCE": SOURCE, "XWPE_TEST_STATE_DUMP": True,
          "XWPE_TEST_UI_TRACE": True}   # ... and its own trace of the hold
BIG_TRACED = {"XWPE_TEST_SOURCE": "".join("L%04dxxxx\n" % i for i in range(1000)),
              "XWPE_TEST_STATE_DUMP": True, "XWPE_TEST_UI_TRACE": True}
SHORT = {"XWPE_TEST_SOURCE": "one\ntwo\n"}
WIDE = {"XWPE_TEST_SOURCE": ("x" * 300 + "\n") * 5,   # a long line to walk along
        "XWPE_TEST_STATE_DUMP": True}
REPEAT_DELAY_S = 0.4              # E_HOLD_REPEAT_DELAY_MS: before the first repeat
REPEAT_PACE_S = 0.05              # E_HOLD_REPEAT_MS: between the repeats
SHORT_CLICK_S = 0.15              # a click held a moment: inside the delay
PACE_LOW = 0.5                    # the fewest repeats of the pace the row accepts
PACE_HIGH = 1.25                  # the most, and ...
PACE_SLACK = 3                    # ... a few over, for a timer a turn early
MIN_STEPS = 8                     # far more than a press, far under the pace
LOOK_S = 1.0                      # how long a row watches the view stay
RESIZE_WAIT_S = 3.0               # for the window manager to take a new size
STEP_WAIT_S = 10.0               # for the first step of a pressed arrow to show
DUMP_WAIT_S = 10.0               # for the editor's word on where its cursor is
ASK_KEY = "Right"                # the key a cursor read sends: the editor writes its
                                 # state as it comes back to read a key
ASK_STEP = 1                     # the columns that key moves the cursor, so a read says
                                 # the place the cursor has once the key was taken too
ONE_INPUT = 1                    # a key or a button press: one input the editor counts taken
SEEDED_COLUMN = 0                # the column a text the editor was seeded with starts on
CELL_PX = 16                      # more than a cell: the pointer changes cell
WANDER_REPORTS = 60              # pointer moves sent one after the other, no pause
UP_ARROW = (1019, 40)             # on the vertical scrollbar's ends
DOWN_ARROW = (1019, 503)
LEFT_ARROW = (154, 518)           # on the horizontal scrollbar's ends
RIGHT_ARROW = (1005, 518)
HOLD_S = 3.0                      # about 50 steps at the repeat pace: the view scrolls
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
CPU_WATCH_S = 2.0
SAME_SCREEN_PIXELS = 100          # a screen that did not change differs by less
POSITION_BOX = (60, 510, 130, 528)    # the line:column of the status row
SMALL_W, SMALL_H = 640, 480       # the editor's window, smaller than the screen


def _point(xwpe, where):
    """The pointer to @where, in the editor's window.  A move is no input the
    editor counts: its key reader never returns one."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))


def _position_picture(xwpe):
    """The status row's line:column, as a picture."""
    return xwpe.screenshot().crop(POSITION_BOX)


def _hold_on(xwpe, where):
    """Move to @where and press, returning the context that keeps the
    button down.  The press is one of the inputs the editor counts, as a key
    is, so a read that follows waits for the editor's count to cover it."""
    _point(xwpe, where)
    _note_input(xwpe)
    return _door(xwpe).held_button(1)


def _held_for(xwpe, where, seconds=HOLD_S):
    """Hold the button on @where for @seconds and let it go."""
    with _hold_on(xwpe, where):
        time.sleep(seconds)


def _wait_for_the_first_step(xwpe, before):
    """Wait until the arrow pressed has moved the cursor once, which the
    window shows: the editor is then inside its hold.  @before is the
    screen from before the press."""
    gui_owner.wait_for(lambda: changed_pixels(before, xwpe.screenshot()) > 0,
                       "the pressed arrow to move the cursor", STEP_WAIT_S)


def _inputs_sent(xwpe):
    """How many inputs this row has sent the editor: every key and every
    button press, which the editor counts alike (we_testdump.c,
    dump_return_is_sent_key).  A pointer move is not one."""
    return getattr(xwpe, "inputs_sent", 0)


def _note_input(xwpe):
    """Note one more input this row sent the editor -- a key or a button
    press, which the editor counts alike -- and return the tally: the count
    the editor's own has to reach before one of its dumps is the answer to
    what the row sent."""
    xwpe.inputs_sent = _inputs_sent(xwpe) + ONE_INPUT
    return xwpe.inputs_sent


def _dump_count(dump):
    """The inputs the editor had taken when it wrote @dump: the count its
    head line carries."""
    return int(dump[0].split(" ")[1])


def _cursor(xwpe):
    """(line, column) of the cursor, 0-based, as the editor says it once it
    has taken every input this row sent, the key that asks included.

    The editor writes its state each time it comes back to read a key, and
    the count in that state is the inputs it has taken.  So the read sends
    its key and waits for the dump whose count covers every input the row
    sent: the dump a click provoked, which the editor writes before that key
    reaches it, carries a lower count and cannot be taken for the answer,
    however long the editor takes to write it.  The place the answer says is
    the one the cursor has after the key that asked (ASK_STEP)."""
    state = gui_owner._state_of(xwpe)
    state.keep_whole()
    del state.whole[:]
    xwpe.key_now(ASK_KEY)
    asked = _note_input(xwpe)

    def said():
        state.pump()
        return [d for d in state.whole if _dump_count(d) >= asked]

    dumps = gui_owner.wait_for(said, "the editor's word on its cursor", DUMP_WAIT_S)
    window = Dump(dumps[-1]).win
    return window.y, window.x


def _line(xwpe):
    """The line the cursor is on, 0-based: the read's own key does not move
    it."""
    return _cursor(xwpe)[0]


def _column(xwpe):
    """The column the cursor is on, 0-based, once the read's own key stepped
    it too (ASK_STEP)."""
    return _cursor(xwpe)[1]


def _click(xwpe, where, held_s=0.0):
    """Press on @where, keep the button down @held_s seconds, let it go."""
    with _hold_on(xwpe, where):
        if held_s:
            time.sleep(held_s)


def _the_view_moves(xwpe):
    """Does the screen change within LOOK_S of a picture of it now?"""
    first = xwpe.screenshot()
    return gui_owner.holds_within(
        lambda: changed_pixels(first, xwpe.screenshot()) >= SAME_SCREEN_PIXELS,
        "the view to move", LOOK_S)


# @scenario SC-hold-repeat-01
@pytest.mark.parametrize("xwpe", [COUNTED], indirect=True)
def test_a_held_down_arrow_scrolls_by_repeat_and_stops_at_the_release(xwpe):
    """The down arrow is held with no motion: the cursor goes down many
    lines, and does not move after the button came up."""
    start = _line(xwpe)
    _held_for(xwpe, DOWN_ARROW)
    line = _line(xwpe)
    assert line - start >= MIN_STEPS, "the held arrow moved the cursor %d lines" % (line - start)
    later = _line(xwpe)
    assert later == line, "the cursor went on after the release: line %d, then %d" % (line, later)


# @scenario SC-hold-repeat-02
@pytest.mark.parametrize("xwpe", [COUNTED], indirect=True)
def test_a_held_up_arrow_scrolls_back_by_repeat(xwpe):
    """The down arrow takes the cursor down, then the up arrow held takes
    it back up by many lines, and it stays there after the release."""
    _held_for(xwpe, DOWN_ARROW)
    low = _line(xwpe)
    _held_for(xwpe, UP_ARROW, 2 * HOLD_S)
    line = _line(xwpe)
    assert low - line >= MIN_STEPS, "the held up arrow went from line %d to %d" % (low, line)
    assert _line(xwpe) == line, "the cursor went on after the release"


# @scenario SC-hold-repeat-03
@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_held_horizontal_arrows_repeat_and_stop_at_the_release(xwpe):
    """The right arrow held moves the cursor along the text, many steps;
    the left one held takes it back; each stops at the release."""
    start = _column(xwpe)
    _held_for(xwpe, RIGHT_ARROW)
    right = _column(xwpe)
    assert right - start >= MIN_STEPS, "the held right arrow moved the cursor %d columns" % (right - start)
    later = _column(xwpe)
    assert later == right + ASK_STEP, \
        "the cursor went on after the release: column %d, then %d, and the read's own key steps it %d" % (
            right, later, ASK_STEP)
    _held_for(xwpe, LEFT_ARROW, 2 * HOLD_S)
    left = _column(xwpe)
    assert right - left >= MIN_STEPS, "the held left arrow went from column %d to %d" % (right, left)


# @scenario SC-hold-repeat-04
@pytest.mark.parametrize("xwpe", [BIG_TRACED], indirect=True)
def test_the_repeat_pace_does_not_follow_the_pointer_moves(xwpe):
    """The down arrow is held while the pointer is moved sixty times, one
    move after the other over two cells, and the button stays down after
    the last one for HOLD_S.  The lines the cursor went down are those of the
    pace over the time the editor says the button was down (its trace names
    when it read the press and the release): the click's own, then one per
    repeat after the delay.  A hold that stepped for every move would go
    down once per move, many more than the pace gives."""
    start = _line(xwpe)
    with _hold_on(xwpe, DOWN_ARROW):
        for i in range(WANDER_REPORTS):
            _point(xwpe, (DOWN_ARROW[0] - (i % 2) * CELL_PX, DOWN_ARROW[1]))
        time.sleep(HOLD_S)
    moved = _line(xwpe) - start
    gui_owner.wait_for(lambda: last_repeat_hold(_trace_text(xwpe)) is not None,
                       "the editor to trace the hold", DUMP_WAIT_S)
    check_repeat_pace(_trace_text(xwpe), REPEAT_DELAY_S * 1000,
                      REPEAT_PACE_S * 1000, moved, PACE_LOW, PACE_HIGH, PACE_SLACK)


# @scenario SC-hold-repeat-08
@pytest.mark.parametrize("xwpe", [COUNTED], indirect=True)
def test_a_click_on_a_vertical_arrow_moves_one_line(xwpe):
    """A click on the down arrow: exactly one line."""
    start = _line(xwpe)
    _click(xwpe, DOWN_ARROW)
    assert _line(xwpe) == start + 1


# @scenario SC-hold-repeat-09
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_click_on_a_horizontal_arrow_moves_one_column(xwpe):
    """A click on the right arrow: exactly one column.  Each read waits for
    the editor's count of the inputs the row sent, the click's press among
    them, and the trace says the click's hold ended: the read comes neither
    before the click's step nor before its end."""
    start = _column(xwpe)
    assert start == SEEDED_COLUMN + ASK_STEP, \
        "the seeded text starts on column %d and the read's own key steps the cursor: column %d" % (
            SEEDED_COLUMN, start)
    _click(xwpe, RIGHT_ARROW)
    gui_owner.wait_for(lambda: last_repeat_hold(_trace_text(xwpe)) is not None,
                       "the editor to trace the hold of the click", DUMP_WAIT_S)
    column = _column(xwpe)
    assert column == start + ASK_STEP + 1, \
        "column %d after the click on the right arrow, from column %d (the click's step and the step the first read's key left make %d)" % (
            column, start, ASK_STEP + 1)


# @scenario SC-hold-repeat-10
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_click_held_a_moment_moves_one_line_not_several(xwpe):
    """The down arrow held for less than the repeat's first delay: the
    repeat has not started, so the cursor is one line down.  The delay is
    counted on the editor's clock (its trace names when it read the press and
    the release), so a release that reached a loaded editor late does not
    make the row fail: the editor's own count of steps is what is judged."""
    start = _line(xwpe)
    _click(xwpe, DOWN_ARROW, SHORT_CLICK_S)
    moved = _line(xwpe) - start
    gui_owner.wait_for(lambda: last_repeat_hold(_trace_text(xwpe)) is not None,
                       "the editor to trace the hold", DUMP_WAIT_S)
    check_click_steps(_trace_text(xwpe), REPEAT_DELAY_S * 1000, moved)


def _trace_text(xwpe):
    """What the editor has traced so far, empty before it traced anything."""
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-hold-repeat-05
@pytest.mark.parametrize("xwpe", [SHORT], indirect=True)
def test_a_held_arrow_with_nothing_to_move_uses_no_cpu(xwpe):
    """The up arrow held on the first line for seconds: the editor sleeps
    between the repeats."""
    with _hold_on(xwpe, UP_ARROW):
        used = _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with an arrow held" % (used * 100)


# @scenario SC-hold-repeat-06
@pytest.mark.parametrize("xwpe", [SEEDED], indirect=True)
def test_sigterm_with_an_arrow_held_ends_the_editor(xwpe):
    """The down arrow held and SIGTERM: the editor ends within seconds
    instead of waiting for the button."""
    before = xwpe.screenshot()
    with _hold_on(xwpe, DOWN_ARROW):
        _wait_for_the_first_step(xwpe, before)
        xwpe.proc.send_signal(signal.SIGTERM)
        xwpe.proc.wait(timeout=END_BOUND_S)
    assert xwpe.proc.returncode == -signal.SIGTERM


def _laid_out_count(xwpe):
    """How many times the editor has laid a loop's desk out for a new size."""
    return _trace_text(xwpe).count(LAID_OUT_LINE)


# @scenario SC-hold-repeat-07
@pytest.mark.window_manager_xfwm4
@pytest.mark.parametrize("xwpe", [SEEDED_TRACED], indirect=True)
def test_a_new_size_stops_the_repeat_of_a_held_arrow(xwpe):
    """The down arrow held and the window made smaller: the cursor moves no
    more while the button stays down.  Needs a window smaller than the
    screen, so the row runs under xfwm4, which resizes the window.  The
    view is watched from the editor's own word that it took the new size
    (its trace): the window has the size before the editor hears of it (on
    Wayland the compositor tells it later), and the repeats in between are
    the old size's."""
    before = xwpe.screenshot()
    with _hold_on(xwpe, DOWN_ARROW):
        _wait_for_the_first_step(xwpe, before)
        laid_out = _laid_out_count(xwpe)
        _door(xwpe).resize(_window(xwpe), SMALL_W, SMALL_H, wait=False)
        resized = gui_owner.holds_within(
            lambda: _door(xwpe).geometry(_window(xwpe)) == (SMALL_W, SMALL_H),
            "the window to take its new size", RESIZE_WAIT_S)
        assert resized, "the window manager did not give the editor's window the new size"
        told = gui_owner.holds_within(lambda: _laid_out_count(xwpe) > laid_out,
                                      "the editor to take the new size", RESIZE_WAIT_S)
        assert told, "the editor did not take the new size:\n" + _trace_text(xwpe)[-SHOWN_TRACE:]
        moved = _the_view_moves(xwpe)
    assert not moved, "the repeat went on after the new size"
    assert xwpe.proc.poll() is None, "xwpe died"
