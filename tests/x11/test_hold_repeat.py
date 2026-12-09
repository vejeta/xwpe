"""The arrow buttons of a window repeat while they are held (X11).

A press on an arrow button at the end of a scrollbar moves the cursor one
step and keeps moving it at the repeat pace while the button is down, with or
without motion, until the release.  The editor sleeps in its own loop between
the steps (the held-button owner, we_hold.c, EHoldPace E_HOLD_REPEAT), so the
request to end it is served with the button down and a new size stops the
repeat.  Native Wayland runs the same rows (tests/wayland/test_hold_repeat.py);
the terminal's twin is tests/test_hold_repeat.py.

The rows run WITHOUT the state dump: a spinning editor blocks on the dump's
full pipe and reads as idle there.  What moved is read from the screen.
"""
import signal
import time

import pytest

from conftest import changed_pixels
from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from test_box_layout import _door, _window

LINES = 120
SOURCE = "".join("L%03dxxxx\n" % i for i in range(LINES))
SEEDED = {"XWPE_TEST_SOURCE": SOURCE}   # no state dump: a spin must show
SHORT = {"XWPE_TEST_SOURCE": "one\ntwo\n"}
WIDE = {"XWPE_TEST_SOURCE": ("x" * 300 + "\n") * 5}   # a long line to walk along
UP_ARROW = (1019, 40)             # on the vertical scrollbar's ends
DOWN_ARROW = (1019, 503)
LEFT_ARROW = (154, 518)           # on the horizontal scrollbar's ends
RIGHT_ARROW = (1005, 518)
SETTLE_S = 0.8                    # for the editor to be inside its wait
HOLD_S = 3.0                      # about 60 steps at the repeat pace: the view scrolls
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
CPU_WATCH_S = 2.0
SAME_SCREEN_PIXELS = 100          # a screen that did not change differs by less
TEXT_MOVED_PIXELS = 2000          # the view scrolled by several lines differs by more
POSITION_BOX = (60, 510, 130, 528)    # the line:column of the status row
POSITION_MOVED_PIXELS = 35        # a column thirty steps away differs by more than one step's
SMALL_W, SMALL_H = 640, 480       # the editor's window, smaller than the screen


def _point(xwpe, where):
    """The pointer to @where, in the editor's window."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))


def _position_picture(xwpe):
    """The status row's line:column, as a picture."""
    return xwpe.screenshot().crop(POSITION_BOX)


def _hold_on(xwpe, where):
    """Move to @where and press, returning the context that keeps the
    button down."""
    _point(xwpe, where)
    return _door(xwpe).held_button(1)


def _held_for(xwpe, where, seconds=HOLD_S):
    """Hold the button on @where for @seconds and let it go."""
    with _hold_on(xwpe, where):
        time.sleep(seconds)
    time.sleep(SETTLE_S)


def _the_view_stays(xwpe):
    """Take two pictures a moment apart: how many pixels differ."""
    first = xwpe.screenshot()
    time.sleep(1.0)
    return changed_pixels(first, xwpe.screenshot())


# @scenario SC-hold-repeat-01
@pytest.mark.parametrize("xwpe", [SEEDED], indirect=True)
def test_a_held_down_arrow_scrolls_by_repeat_and_stops_at_the_release(xwpe):
    """The down arrow is held with no motion: the view scrolls by many
    lines, and does not move after the button came up."""
    before = xwpe.screenshot()
    _held_for(xwpe, DOWN_ARROW)
    after = xwpe.screenshot()
    assert changed_pixels(before, after) > TEXT_MOVED_PIXELS, \
        "the held arrow did not scroll the view by repeat"
    assert _the_view_stays(xwpe) < SAME_SCREEN_PIXELS, "the view went on after the release"


# @scenario SC-hold-repeat-02
@pytest.mark.parametrize("xwpe", [SEEDED], indirect=True)
def test_a_held_up_arrow_scrolls_back_by_repeat(xwpe):
    """The down arrow takes the cursor down, then the up arrow held takes
    the view back to the top."""
    top = xwpe.screenshot()
    _held_for(xwpe, DOWN_ARROW)
    down = xwpe.screenshot()
    assert changed_pixels(top, down) > TEXT_MOVED_PIXELS
    _held_for(xwpe, UP_ARROW, 2 * HOLD_S)
    back = xwpe.screenshot()
    assert changed_pixels(down, back) > TEXT_MOVED_PIXELS, \
        "the held up arrow did not scroll the view back by repeat"
    assert _the_view_stays(xwpe) < SAME_SCREEN_PIXELS, "the view went on after the release"


# @scenario SC-hold-repeat-03
@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_held_horizontal_arrows_repeat_and_stop_at_the_release(xwpe):
    """The right arrow held moves the cursor along the text, many steps;
    the left one held takes it back; each stops at the release."""
    start = _position_picture(xwpe)
    _held_for(xwpe, RIGHT_ARROW)
    right = _position_picture(xwpe)
    assert changed_pixels(start, right) > POSITION_MOVED_PIXELS, \
        "the held right arrow moved the cursor by a step or none"
    assert _the_view_stays(xwpe) < SAME_SCREEN_PIXELS, "the cursor went on after the release"
    _held_for(xwpe, LEFT_ARROW, 2 * HOLD_S)
    left = _position_picture(xwpe)
    assert changed_pixels(right, left) > POSITION_MOVED_PIXELS, \
        "the held left arrow moved the cursor by a step or none"


# @scenario SC-hold-repeat-04
@pytest.mark.parametrize("xwpe", [SEEDED], indirect=True)
def test_a_held_arrow_scrolls_while_the_pointer_keeps_moving(xwpe):
    """The down arrow held while the pointer wanders over its button: the
    view still scrolls by many lines."""
    before = xwpe.screenshot()
    with _hold_on(xwpe, DOWN_ARROW):
        for i in range(30):
            _point(xwpe, (DOWN_ARROW[0] - 2 + i % 4, DOWN_ARROW[1]))
            time.sleep(HOLD_S / 30)
    time.sleep(SETTLE_S)
    assert changed_pixels(before, xwpe.screenshot()) > TEXT_MOVED_PIXELS, \
        "the held arrow did not scroll while the pointer moved"


# @scenario SC-hold-repeat-05
@pytest.mark.parametrize("xwpe", [SHORT], indirect=True)
def test_a_held_arrow_with_nothing_to_move_uses_no_cpu(xwpe):
    """The up arrow held on the first line for seconds: the editor sleeps
    between the repeats."""
    with _hold_on(xwpe, UP_ARROW):
        time.sleep(SETTLE_S)
        used = _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with an arrow held" % (used * 100)


# @scenario SC-hold-repeat-06
@pytest.mark.parametrize("xwpe", [SEEDED], indirect=True)
def test_sigterm_with_an_arrow_held_ends_the_editor(xwpe):
    """The down arrow held and SIGTERM: the editor ends within seconds
    instead of waiting for the button."""
    with _hold_on(xwpe, DOWN_ARROW):
        time.sleep(SETTLE_S)
        xwpe.proc.send_signal(signal.SIGTERM)
        xwpe.proc.wait(timeout=END_BOUND_S)
    assert xwpe.proc.returncode == -signal.SIGTERM


# @scenario SC-hold-repeat-07
@pytest.mark.window_manager_xfwm4
@pytest.mark.parametrize("xwpe", [SEEDED], indirect=True)
def test_a_new_size_stops_the_repeat_of_a_held_arrow(xwpe):
    """The down arrow held and the window made smaller: the cursor moves no
    more while the button stays down.  Needs a window smaller than the
    screen, so the row runs under xfwm4, which resizes the window."""
    with _hold_on(xwpe, DOWN_ARROW):
        time.sleep(SETTLE_S)
        _door(xwpe).resize(_window(xwpe), SMALL_W, SMALL_H, wait=False)
        time.sleep(1.0)
        assert _door(xwpe).geometry(_window(xwpe)) == (SMALL_W, SMALL_H), \
            "the window manager did not give the editor's window the new size"
        moved = _the_view_stays(xwpe)
    assert moved < SAME_SCREEN_PIXELS, "the repeat went on after the new size"
    assert xwpe.proc.poll() is None, "xwpe died"
