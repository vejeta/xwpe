"""A window's scrollbar thumb dragged with the button held (X11).

The thumb drag follows the pointer through the one owner of held buttons
(we_hold.c, e_hold_follow_retracking, the form that takes the track again
after a new size): the editor sleeps between the pointer's moves, so
a request to end it is served with the thumb held, the editor uses no CPU
while the pointer rests, and a key typed ends the drag where it stands.  Native
Wayland runs the same rows (tests/wayland/test_hold_thumb.py); the terminal's
twin is tests/test_hold_thumb.py.  What the drag does with a new size and with
the keys typed meanwhile stays in test_box_layout_loops.py and
test_drag_keys.py.

The rows run WITHOUT the state dump: a spinning editor blocks on the dump's
full pipe and reads as idle there.
"""
import re
import signal

import pytest

import gui_owner as owner_api
from conftest import changed_pixels
from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from test_box_layout import _door, _window

LINES = 150
# Lines of different lengths, so a view that scrolled differs by many pixels.
LONG_TEXT = "".join("L%03d%s\n" % (i, "x" * (i * 7 % 41 + 3)) for i in range(LINES))
THUMB_ENV = {"XWPE_TEST_SOURCE": LONG_TEXT, "XWPE_TEST_UI_TRACE": True}
THUMB = (1019, 70)                # the vertical thumb at the start size
THUMB_MOVED_TO = (1019, 200)
THUMB_FARTHER = (1019, 320)       # the pointer moved on after a key
THUMB_LOWER_HALF = (1019, 120)    # the thumb spans pixel rows 51 to 132 at the start size
THUMB_LOWER_HALF_NUDGED = (1019, 122)   # two pixels on: less than a line of text
CURSOR_LINE = 15                  # lines below the top the cursor is moved to
THUMB_LOWER_HALF_TEN_ON = (1019, 130)
MAX_TOP_FOR_TEN_PIXELS = 8        # ten pixels of the track are a few lines of the text
MAX_TOP_FOR_TWO_PIXELS = 1        # two pixels of the track are one line of the text at most
VIEW_TOP = re.compile(r"drag view top (\d+)")
DRAG_HELD = "a scrollbar drag"
MODAL_LEFT = "modal leave"        # the trace line of a wait that ended
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
SETTLE_S = 0.8                    # for the editor to be inside its wait
CPU_WATCH_S = 2.0
TRACE_WAIT_S = 10.0
SAME_SCREEN_PIXELS = 200          # a screen that did not change differs by less
VIEW_MOVED_PIXELS = 2000          # a view that scrolled differs by more
KEY_THAT_ENDS = "q"
KEY_THAT_LEAVES_NO_MARK = "Escape"   # ends a hold and draws nothing in the text


def _trace_text(xwpe):
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


def _move(xwpe, where):
    """The pointer to @where."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))


def _hold_the_thumb(xwpe):
    """Press on the thumb and move a little, so the drag holds the screen;
    returns the context that keeps the button down."""
    _move(xwpe, THUMB)
    held = _door(xwpe).held_button(1)
    return held


def _wait_for_the_drag(xwpe):
    """Return once the editor says a drag holds the screen."""
    owner_api.wait_for(lambda: DRAG_HELD in _trace_text(xwpe),
                       "the drag to take the screen", TRACE_WAIT_S)


def _wait_for_the_view_to_move(xwpe, before):
    """Return once the screen differs from @before by a scrolled view, the
    button still down."""
    owner_api.wait_for(
        lambda: changed_pixels(before, xwpe.screenshot()) > VIEW_MOVED_PIXELS,
        "the view to follow the thumb while the button was held", TRACE_WAIT_S)


# @scenario SC-hold-thumb-01
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_a_thumb_dragged_with_the_button_held_scrolls_the_view(xwpe):
    """The vertical thumb pressed and dragged down: the screen shows the view
    scrolled before the button comes up.
    Guard: green before the thumb moved onto the hold owner too."""
    before = xwpe.screenshot()
    with _hold_the_thumb(xwpe):
        _move(xwpe, THUMB_MOVED_TO)
        _wait_for_the_drag(xwpe)
        _wait_for_the_view_to_move(xwpe, before)


# @scenario SC-hold-thumb-07
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_a_thumb_taken_by_its_lower_half_moves_with_the_pointer_and_does_not_jump(xwpe):
    """The cursor moved to line 15 first, the thumb pressed on its lower half
    and the pointer moved two pixels.  At about three pixels of track for a
    line, two pixels are at most one line of view, proportional to the
    pointer's travel, where a thumb that took its place from the cursor line,
    or put its start under the pointer, would scroll about twenty lines.  The
    view top the drag traces is never behind where it was."""
    for _ in range(CURSOR_LINE):
        _door(xwpe).key("Down", window=_window(xwpe))
    _move(xwpe, THUMB_LOWER_HALF)
    with _door(xwpe).held_button(1):
        _wait_for_the_drag(xwpe)
        _move(xwpe, THUMB_LOWER_HALF_NUDGED)
        ended = _trace_text(xwpe).count(MODAL_LEFT)
        _door(xwpe).key(KEY_THAT_LEAVES_NO_MARK, window=_window(xwpe))
        # the key ends the hold after every motion before it was taken
        owner_api.wait_for(lambda: _trace_text(xwpe).count(MODAL_LEFT) > ended,
                           "the key to end the drag", TRACE_WAIT_S)
    tops = [int(t) for t in VIEW_TOP.findall(_trace_text(xwpe))]
    top = tops[-1] if tops else 0       # no trace line: the view did not move
    assert 0 <= top <= MAX_TOP_FOR_TWO_PIXELS, \
        "two pixels of travel put the top of the view at line %d, with the cursor on line %d" \
        % (top, CURSOR_LINE)


# @scenario SC-hold-thumb-09
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_a_thumb_taken_with_the_cursor_far_from_the_view_does_not_jump(xwpe):
    """The cursor moved to line 15 first (the view stays at the top, and so
    does the thumb): the thumb pressed on its lower half and the pointer moved
    ten pixels.  The view moves by the pointer's travel, a few lines, where a
    drag that took its place on the thumb from the cursor line would put the
    top of the view near line 19.
    That a tall thumb stays under the pointer over a long drag is a pixel
    geometry this headless row does not assert; the terminal's row for the
    last cell (tests/test_hold_thumb.py) holds the mapping's end."""
    for _ in range(CURSOR_LINE):
        _door(xwpe).key("Down", window=_window(xwpe))
    _move(xwpe, THUMB_LOWER_HALF)
    with _door(xwpe).held_button(1):
        _wait_for_the_drag(xwpe)
        _move(xwpe, THUMB_LOWER_HALF_TEN_ON)
        owner_api.wait_for(lambda: VIEW_TOP.search(_trace_text(xwpe)),
                           "the view to follow the thumb", TRACE_WAIT_S)
        top = int(VIEW_TOP.search(_trace_text(xwpe)).group(1))
    assert top <= MAX_TOP_FOR_TEN_PIXELS, \
        "ten pixels of travel put the top of the view at line %d, with the cursor on line %d" \
        % (top, CURSOR_LINE)


# @scenario SC-hold-thumb-06
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_a_thumb_pressed_and_not_moved_leaves_the_view(xwpe):
    """The thumb pressed on and held still: the view stays where it was, the
    press itself scrolls nothing.
    Guard: green before the thumb moved onto the hold owner too."""
    before = xwpe.screenshot()
    with _hold_the_thumb(xwpe):
        _wait_for_the_drag(xwpe)
        _cpu_fraction(xwpe.proc.pid, SETTLE_S)      # the time a wrong step would take
        held = xwpe.screenshot()
    changed = changed_pixels(before, held)
    assert changed < SAME_SCREEN_PIXELS, \
        "a press on the thumb scrolled the view (%d pixels changed)" % changed


# @scenario SC-hold-thumb-02
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_sigterm_with_a_thumb_held_ends_the_editor(xwpe):
    """The thumb pressed and dragged, SIGTERM: the editor ends by the signal.
    Guard: green before the thumb moved onto the hold owner too."""
    before = xwpe.screenshot()
    with _hold_the_thumb(xwpe):
        _move(xwpe, THUMB_MOVED_TO)
        _wait_for_the_drag(xwpe)
        _wait_for_the_view_to_move(xwpe, before)
        xwpe.proc.send_signal(signal.SIGTERM)
        xwpe.proc.wait(timeout=END_BOUND_S)
        status = xwpe.proc.returncode
    assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-thumb-03
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_a_thumb_held_with_the_pointer_still_uses_no_cpu(xwpe):
    """The thumb held for seconds with the pointer still: the editor sleeps.
    Guard: green before the thumb moved onto the hold owner too."""
    before = xwpe.screenshot()
    with _hold_the_thumb(xwpe):
        _move(xwpe, THUMB_MOVED_TO)
        _wait_for_the_drag(xwpe)
        _wait_for_the_view_to_move(xwpe, before)
        used = _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with a thumb held" % (used * 100)


# @scenario SC-hold-thumb-04
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_a_key_ends_a_thumb_drag_and_the_editor_sleeps(xwpe):
    """A key typed with the thumb held ends the drag where it stands: a later
    motion leaves the view in place and the editor uses no CPU from the key
    to the release."""
    before = xwpe.screenshot()
    with _hold_the_thumb(xwpe):
        _move(xwpe, THUMB_MOVED_TO)
        _wait_for_the_drag(xwpe)
        _wait_for_the_view_to_move(xwpe, before)
        _door(xwpe).type(KEY_THAT_ENDS, window=_window(xwpe))
        used = _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)
        settled = xwpe.screenshot()
        _move(xwpe, THUMB_FARTHER)
        _cpu_fraction(xwpe.proc.pid, SETTLE_S)      # the time a wrong step would take
        moved_on = changed_pixels(settled, xwpe.screenshot())
    assert moved_on < SAME_SCREEN_PIXELS, \
        "the drag went on after a key was typed"
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core from the key to the release" % (used * 100)
    assert xwpe.proc.poll() is None, "xwpe died"
