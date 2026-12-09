"""A menu is opened by the press and followed by the pointer (X11).

The way Turbo Vision and every menu bar since do it: the press on a title
opens its dropdown at once, the pointer is followed across the other titles
while the button is down (the dropdown under it opens), and the release on a
row runs it while a release anywhere else closes the menu.  The editor sleeps
in its own loop meanwhile, so the request to end it is served with the
button down.

The menu is the held-button owner's follow shape (we_hold.c, EHoldPace
E_HOLD_ON_EVENT in WpeHandleSubmenu_run).  Native Wayland runs the same
rows (tests/wayland/test_hold_follow.py); the terminal's twin is
tests/test_hold_follow.py.

The CPU and end-request rows run WITHOUT the state dump: a spinning editor
blocks on the dump's full pipe and reads as idle there.
"""
import signal
import time

import pytest

from conftest import changed_pixels
from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from test_box_layout import _door, _window

PLAIN_ENV = {"XWPE_TEST_SOURCE": ""}   # no state dump: a spin must show
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
SETTLE_S = 0.8                    # for the editor to be inside its wait
CPU_WATCH_S = 2.0                 # how long the CPU row watches the editor
FILE_TITLE = (50, 8)              # on the menu bar, the File title
EDIT_TITLE = (110, 8)             # on the menu bar, the Edit title
FILE_MANAGER_ROW = (80, 42)       # the File dropdown's first row
ON_THE_DESK = (500, 300)          # in the text, off every dropdown
SAME_SCREEN_PIXELS = 200          # a screen that did not change differs by less
MENU_OPEN_PIXELS = 5000           # a dropdown on the screen differs by more
MENU_SWITCHED_PIXELS = 5000       # one dropdown replaced by another differs by more
ROW_RAN_PIXELS = 20000            # a window opened by a row differs by more


def _move(xwpe, where):
    """The pointer to @where."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))


def _hold_at(xwpe, where):
    """Move to @where and press, returning the context that keeps the
    button down."""
    _move(xwpe, where)
    return _door(xwpe).held_button(1)


def _the_editor_ends_by_sigterm(xwpe):
    """Send SIGTERM and return the status once the editor has ended."""
    xwpe.proc.send_signal(signal.SIGTERM)
    xwpe.proc.wait(timeout=END_BOUND_S)
    return xwpe.proc.returncode


# @scenario SC-hold-follow-01
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_press_on_a_title_opens_its_dropdown_at_once(xwpe):
    """The File title is pressed and held: the dropdown is on the screen
    before the button comes up."""
    before = xwpe.screenshot()
    with _hold_at(xwpe, FILE_TITLE):
        time.sleep(SETTLE_S)
        held = xwpe.screenshot()
    assert changed_pixels(before, held) > MENU_OPEN_PIXELS, \
        "the dropdown did not open under the held press"


# @scenario SC-hold-follow-02
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_dragging_across_titles_switches_the_open_menu(xwpe):
    """The File title is held and the pointer moves to Edit: the Edit
    dropdown replaces the File one with the button still down."""
    with _hold_at(xwpe, FILE_TITLE):
        time.sleep(SETTLE_S)
        file_open = xwpe.screenshot()
        _move(xwpe, EDIT_TITLE)
        time.sleep(SETTLE_S)
        edit_open = xwpe.screenshot()
    assert changed_pixels(file_open, edit_open) > MENU_SWITCHED_PIXELS, \
        "the Edit dropdown did not open while the pointer was dragged to it"


# @scenario SC-hold-follow-03
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_release_on_a_row_runs_it(xwpe):
    """Press on File, drag to its File-Manager row, let go: the file
    manager opens."""
    with _hold_at(xwpe, FILE_TITLE):
        time.sleep(SETTLE_S)
        held = xwpe.screenshot()
        _move(xwpe, FILE_MANAGER_ROW)
        time.sleep(SETTLE_S)
    time.sleep(SETTLE_S)
    after = xwpe.screenshot()
    assert changed_pixels(held, after) > ROW_RAN_PIXELS, \
        "the row under the pointer did not run on the release"


# @scenario SC-hold-follow-04
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_release_off_the_menu_closes_it_and_runs_nothing(xwpe):
    """Press on File, drag out onto the text, let go: the menu closes and
    the screen is what it was."""
    before = xwpe.screenshot()
    with _hold_at(xwpe, FILE_TITLE):
        time.sleep(SETTLE_S)
        _move(xwpe, ON_THE_DESK)
        time.sleep(SETTLE_S)
    time.sleep(SETTLE_S)
    after = xwpe.screenshot()
    assert changed_pixels(before, after) < SAME_SCREEN_PIXELS, \
        "the menu stayed or something ran after a release off the menu"


# @scenario SC-hold-follow-05
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_menu_held_open_uses_no_cpu(xwpe):
    """The File title held for seconds with the pointer still: the editor
    sleeps."""
    with _hold_at(xwpe, FILE_TITLE):
        time.sleep(SETTLE_S)
        used = _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with a menu held open" % (used * 100)


# @scenario SC-hold-follow-06
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_sigterm_with_a_menu_held_open_ends_the_editor(xwpe):
    """The File title held and SIGTERM: the editor ends within seconds
    instead of waiting for the button."""
    with _hold_at(xwpe, FILE_TITLE):
        time.sleep(SETTLE_S)
        status = _the_editor_ends_by_sigterm(xwpe)
    assert status is not None

