"""A window or a dialog dragged with the button held (X11).

The title drag, the corner resize and the dialog's title drag follow the
pointer through the one owner of held buttons (we_hold.c, e_hold_follow): the
editor sleeps between the pointer's moves, so a request to end it is served
with the button down, a key typed or a new size ends the drag where it stands,
and nothing spins.  Native Wayland runs the same rows
(tests/wayland/test_hold_geometry.py); the terminal's twin is
tests/test_hold_geometry.py.

The rows that need the editor to sleep or to end run WITHOUT the state dump: a
spinning editor blocks on the dump's full pipe and reads as idle there.
"""
import signal
import time

import pytest

import gui_owner as owner_api
from conftest import changed_pixels
from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from test_box_layout import _door, _window
from test_drag_keys import _seed, _text_holds, DRAG_ENV

PLAIN_ENV = {"XWPE_TEST_SOURCE": ""}   # no state dump: a spin must show
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
SETTLE_S = 0.8                    # for the editor to be inside its wait
CPU_WATCH_S = 2.0                 # how long the CPU rows watch the editor
KEYS_WAIT_S = 20.0
KEPT = "qzxkept"
TITLE = (300, 25)                 # on the window's title row, off the buttons
TITLE_MOVED_TO = (330, 70)
TITLE_FARTHER = (360, 110)        # the pointer moved on after a new size
SAME_SCREEN_PIXELS = 200          # a screen that did not change differs by less
CORNER = (4, 25)                  # the window's top-left corner
CORNER_MOVED_TO = (200, 200)
DIALOG_TITLE = (400, 127)         # the Grep dialog's top frame row, off the close box
DIALOG_MOVED_TO = (400, 227)
CORNER_FARTHER = (300, 300)       # the pointer moved on after a key ended the drag
DIALOG_FARTHER = (450, 300)
KEY_THAT_ENDS = "q"               # one printable key typed with the button held
WINDOW_MOVED_PIXELS = 5000        # a window that moved or shrank differs by more
SMALL_W, SMALL_H = 640, 480       # a new size for the editor's window


def _move(xwpe, where):
    """The pointer to @where."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))


def _hold_at(xwpe, where):
    """Move to @where and press, returning the context that keeps the
    button down."""
    _move(xwpe, where)
    return _door(xwpe).held_button(1)


def _ends_by_sigterm(xwpe):
    """Send SIGTERM and return the status once the editor has ended."""
    xwpe.proc.send_signal(signal.SIGTERM)
    xwpe.proc.wait(timeout=END_BOUND_S)
    return xwpe.proc.returncode


def _open_the_grep_dialog(xwpe):
    """Alt-F then g: the Grep dialog is on the screen."""
    xwpe.key("alt+f", delay=SETTLE_S)
    xwpe.key("g", delay=SETTLE_S)


# @scenario SC-hold-geometry-12
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_corner_dragged_with_the_button_held_resizes_the_window(xwpe):
    """The top-left corner pressed and dragged: the screen shows the window
    smaller before the button comes up."""
    before = xwpe.screenshot()
    with _hold_at(xwpe, CORNER):
        _move(xwpe, CORNER_MOVED_TO)
        time.sleep(SETTLE_S)
        held = xwpe.screenshot()
    assert changed_pixels(before, held) > WINDOW_MOVED_PIXELS, \
        "the window did not follow the corner while the button was held"


# @scenario SC-hold-geometry-13
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_title_dragged_with_the_button_held_moves_the_window(xwpe):
    """The title pressed and dragged: the screen shows the window moved
    before the button comes up."""
    before = xwpe.screenshot()
    with _hold_at(xwpe, TITLE):
        _move(xwpe, TITLE_MOVED_TO)
        time.sleep(SETTLE_S)
        held = xwpe.screenshot()
    assert changed_pixels(before, held) > WINDOW_MOVED_PIXELS, \
        "the window did not follow its title while the button was held"


# @scenario SC-hold-geometry-14
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_sigterm_with_a_title_held_ends_the_editor(xwpe):
    """The title pressed and dragged, SIGTERM: the editor ends by the signal."""
    with _hold_at(xwpe, TITLE):
        _move(xwpe, TITLE_MOVED_TO)
        time.sleep(SETTLE_S)
        status = _ends_by_sigterm(xwpe)
    assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-geometry-15
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_sigterm_with_a_corner_held_ends_the_editor(xwpe):
    """The corner pressed and dragged, SIGTERM: the editor ends by the signal."""
    with _hold_at(xwpe, CORNER):
        _move(xwpe, CORNER_MOVED_TO)
        time.sleep(SETTLE_S)
        status = _ends_by_sigterm(xwpe)
    assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-geometry-16
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_sigterm_with_a_dialog_title_held_ends_the_editor(xwpe):
    """The Grep dialog's title pressed and dragged, SIGTERM: the editor ends
    by the signal."""
    _open_the_grep_dialog(xwpe)
    with _hold_at(xwpe, DIALOG_TITLE):
        _move(xwpe, DIALOG_MOVED_TO)
        time.sleep(SETTLE_S)
        status = _ends_by_sigterm(xwpe)
    assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-geometry-17
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_dialog_dragged_by_its_title_moves(xwpe):
    """The dialog's title dragged: the screen shows the dialog moved while
    the button is held."""
    _open_the_grep_dialog(xwpe)
    before = xwpe.screenshot()
    with _hold_at(xwpe, DIALOG_TITLE):
        _move(xwpe, DIALOG_MOVED_TO)
        time.sleep(SETTLE_S)
        held = xwpe.screenshot()
    assert changed_pixels(before, held) > WINDOW_MOVED_PIXELS, \
        "the dialog did not follow its title while the button was held"


# @scenario SC-hold-geometry-18
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_title_held_with_nothing_to_do_uses_no_cpu(xwpe):
    """The title held for seconds with the pointer still: the editor sleeps."""
    with _hold_at(xwpe, TITLE):
        time.sleep(SETTLE_S)
        used = _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with a title held" % (used * 100)


# @scenario SC-hold-geometry-19
@pytest.mark.parametrize("xwpe", [DRAG_ENV], indirect=True)
def test_a_key_typed_during_a_title_drag_is_read_once_after_it(xwpe):
    """A word typed with the title held reaches the text once, whole, after
    the drag."""
    _seed(xwpe)
    with _hold_at(xwpe, TITLE):
        _move(xwpe, TITLE_MOVED_TO)
        time.sleep(SETTLE_S)
        _door(xwpe).type(KEPT, window=_window(xwpe))
        time.sleep(SETTLE_S)
    owner_api.wait_for(lambda: _text_holds(xwpe, KEPT),
                       "the editor to take the keys typed during the drag", KEYS_WAIT_S)
    state = xwpe.owned.state
    state.pump()
    assert state.text.count(KEPT.encode()) == 1, \
        "the word typed during the drag was not read exactly once"
    assert xwpe.proc.poll() is None, "xwpe died"


# @scenario SC-hold-geometry-20
@pytest.mark.parametrize("xwpe", [DRAG_ENV], indirect=True)
def test_a_key_typed_during_a_corner_drag_is_read_once_after_it(xwpe):
    """The same with the corner."""
    _seed(xwpe)
    with _hold_at(xwpe, CORNER):
        _move(xwpe, CORNER_MOVED_TO)
        time.sleep(SETTLE_S)
        _door(xwpe).type(KEPT, window=_window(xwpe))
        time.sleep(SETTLE_S)
    owner_api.wait_for(lambda: _text_holds(xwpe, KEPT),
                       "the editor to take the keys typed during the drag", KEYS_WAIT_S)
    state = xwpe.owned.state
    state.pump()
    assert state.text.count(KEPT.encode()) == 1, \
        "the word typed during the drag was not read exactly once"
    assert xwpe.proc.poll() is None, "xwpe died"


# @scenario SC-hold-geometry-21
@pytest.mark.window_manager_xfwm4
@pytest.mark.parametrize("xwpe", [DRAG_ENV], indirect=True)
def test_a_new_size_during_a_title_drag_ends_it_and_the_editor_goes_on(xwpe):
    """The editor's window resized with the title held: the drag ends, the
    editor stays up and a word typed after the release reaches the text.  The
    row runs under xfwm4, which resizes the window."""
    _seed(xwpe)
    with _hold_at(xwpe, TITLE):
        _move(xwpe, TITLE_MOVED_TO)
        time.sleep(SETTLE_S)
        _door(xwpe).resize(_window(xwpe), SMALL_W, SMALL_H, wait=False)
        time.sleep(1.0)
        assert _door(xwpe).geometry(_window(xwpe)) == (SMALL_W, SMALL_H), \
            "the window manager did not give the editor's window the new size"
        time.sleep(SETTLE_S)
        settled = xwpe.screenshot()
        _move(xwpe, TITLE_FARTHER)
        time.sleep(SETTLE_S)
        assert changed_pixels(settled, xwpe.screenshot()) < SAME_SCREEN_PIXELS, \
            "the window followed the pointer after the new size"
    time.sleep(SETTLE_S)
    assert xwpe.proc.poll() is None, "xwpe died"
    _door(xwpe).type(KEPT, window=_window(xwpe))
    owner_api.wait_for(lambda: _text_holds(xwpe, KEPT),
                       "a word typed after the drag a new size cut short to be read",
                       KEYS_WAIT_S)


def _a_key_ends_the_drag(xwpe, start, moved_to, farther):
    """Drag from @start to @moved_to with the button held, type one key, then
    move on to @farther.

    A key typed during a drag ends it where it stands: the screen does not
    change when the pointer moves on, and the editor sleeps from the key to
    the release instead of waiting for a key it never reads."""
    with _hold_at(xwpe, start):
        _move(xwpe, moved_to)
        time.sleep(SETTLE_S)
        _door(xwpe).type(KEY_THAT_ENDS, window=_window(xwpe))
        time.sleep(SETTLE_S)
        settled = xwpe.screenshot()
        used = _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)
        _move(xwpe, farther)
        time.sleep(SETTLE_S)
        moved_on = changed_pixels(settled, xwpe.screenshot())
    assert moved_on < SAME_SCREEN_PIXELS, \
        "the drag went on after a key was typed"
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core from the key to the release" % (used * 100)
    assert xwpe.proc.poll() is None, "xwpe died"


# @scenario SC-hold-geometry-22
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_key_ends_a_title_drag_and_the_editor_sleeps(xwpe):
    """A key typed with the title held ends the drag: a later motion leaves
    the window in place and the editor uses no CPU until the release."""
    _a_key_ends_the_drag(xwpe, TITLE, TITLE_MOVED_TO, TITLE_FARTHER)


# @scenario SC-hold-geometry-23
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_key_ends_a_corner_drag_and_the_editor_sleeps(xwpe):
    """The same with the corner."""
    _a_key_ends_the_drag(xwpe, CORNER, CORNER_MOVED_TO, CORNER_FARTHER)


# @scenario SC-hold-geometry-24
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_key_ends_a_dialog_title_drag_and_the_editor_sleeps(xwpe):
    """The same with the Grep dialog's title."""
    _open_the_grep_dialog(xwpe)
    _a_key_ends_the_drag(xwpe, DIALOG_TITLE, DIALOG_MOVED_TO, DIALOG_FARTHER)
