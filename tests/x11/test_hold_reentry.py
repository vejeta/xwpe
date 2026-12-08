"""A click that does nothing is not asked for again while the button is down (X11).

The X11 key reader used to answer a click whenever it was entered with a
button down, before it waited.  A handler that returned for a click with
nothing to do (a press outside a dialog, on its bottom border, on the menu
bar row of a list window) was therefore entered again at once, over and over,
while the button stayed down: the editor spun on one core and never reached
the wait that serves the request to end it.

Now a press is reported once, on its edge, and the five handlers that used to
return with the button down wait for the release as every other click does,
through the one owner (we_hold.c).

Each row presses where the handler used to return at once and keeps the
button down; the rows read the editor's own CPU time and its status after a
terminate request.  The Wayland twin (tests/wayland/test_hold_reentry.py)
runs the same body: Wayland reports a press once already, so there the rows
guard the same behaviour.

A click on the menu bar acts when the button comes up: the fifth row shows a
dropdown replaced by another only after the release.

Not driven, said once here: the menu bar row and the "another window" branch
of a project or window list (e_data_ein_mouse) end in the same helper as the
file manager's (e_key_after_release), which the file manager row and the
dropdown row cover; a list window cannot be opened with one key sequence in
every build of the harness.
"""
import signal
import time

import pytest

from conftest import changed_pixels
from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from test_box_layout import _door, _window
from test_drag_keys import DRAG_ENV

HOLD_ENV = dict(DRAG_ENV)
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
SETTLE_S = 0.8                    # for the editor to be inside its wait
CPU_WATCH_S = 2.0                 # how long the CPU row watches the editor
OUTSIDE_DIALOG = (100, 400)       # on the desk, left of the Editor-Options box
DIALOG_BOTTOM_BORDER = (500, 436)  # on the box's last row, its lower border
MENU_BAR_ROW = (70, 9)            # on the menu bar, the File title
EDIT_TITLE = (110, 9)             # on the menu bar, the Edit title
SAME_SCREEN_PIXELS = 200          # a screen that did not change differs by less
MENU_SWITCHED_PIXELS = 5000       # one dropdown replaced by another differs by more


def _open_editor_options(xwpe):
    """Options menu, Editor: the dialog the rows press around."""
    xwpe.key("alt+o", delay=0.7)
    xwpe.key("e", delay=1.0)


def _open_file_manager(xwpe):
    """File menu, first item: the file manager."""
    xwpe.key("alt+f", delay=0.6)
    xwpe.key("Return", delay=1.0)


def _open_the_file_dropdown(xwpe):
    """File menu opened with the keyboard: a dropdown owns the screen."""
    xwpe.key("alt+f", delay=0.8)


def _hold_at(xwpe, where):
    """Move to @where and press, returning the context that keeps the
    button down."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))
    return _door(xwpe).held_button(1)


def _the_editor_ends_by_sigterm(xwpe):
    """Send SIGTERM and return the status once the editor has ended."""
    xwpe.proc.send_signal(signal.SIGTERM)
    xwpe.proc.wait(timeout=END_BOUND_S)
    return xwpe.proc.returncode


def _cpu_with_the_button_down(xwpe, where):
    """The CPU the editor uses while a press at @where is held."""
    with _hold_at(xwpe, where):
        time.sleep(SETTLE_S)
        return _cpu_fraction(xwpe.proc.pid, CPU_WATCH_S)


# @scenario SC-hold-reentry-01
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_sigterm_with_a_press_outside_a_dialog_held_ends_the_editor(xwpe):
    """Button down on the desk, outside the Editor-Options box, SIGTERM: the
    editor ends within a moment, by the signal."""
    _open_editor_options(xwpe)
    with _hold_at(xwpe, OUTSIDE_DIALOG):
        time.sleep(SETTLE_S)
        status = _the_editor_ends_by_sigterm(xwpe)
    assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-reentry-02
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_press_on_a_dialogs_bottom_border_held_uses_no_cpu(xwpe):
    """The box's lower border is outside the box for a click: a press there
    with the button down leaves the editor asleep."""
    _open_editor_options(xwpe)
    used = _cpu_with_the_button_down(xwpe, DIALOG_BOTTOM_BORDER)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with a press on the border held" % (used * 100)


# @scenario SC-hold-reentry-03
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_sigterm_with_a_press_on_the_file_managers_menu_bar_held_ends_the_editor(xwpe):
    """Button down on the menu bar row while the file manager is open,
    SIGTERM: the editor ends by the signal."""
    _open_file_manager(xwpe)
    with _hold_at(xwpe, MENU_BAR_ROW):
        time.sleep(SETTLE_S)
        status = _the_editor_ends_by_sigterm(xwpe)
    assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-reentry-04
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_press_on_the_menu_bar_under_a_dropdown_held_uses_no_cpu(xwpe):
    """A dropdown is open and the menu bar row is pressed again, on the
    same title, and held: the editor sleeps until the release."""
    _open_the_file_dropdown(xwpe)
    used = _cpu_with_the_button_down(xwpe, MENU_BAR_ROW)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with the menu bar held" % (used * 100)


# @scenario SC-hold-reentry-05
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_press_on_another_menu_title_switches_menus_after_the_release(xwpe):
    """The File dropdown is open and the Edit title is pressed: the File
    dropdown stays while the button is down and the Edit dropdown comes when
    it is let go, as every click acts."""
    _open_the_file_dropdown(xwpe)
    before = xwpe.screenshot()
    with _hold_at(xwpe, EDIT_TITLE):
        time.sleep(SETTLE_S)
        held = xwpe.screenshot()
    time.sleep(SETTLE_S)
    after = xwpe.screenshot()
    assert changed_pixels(before, held) < SAME_SCREEN_PIXELS, \
        "the menus switched under the held button"
    assert changed_pixels(before, after) > MENU_SWITCHED_PIXELS, \
        "the Edit dropdown did not come after the release"
