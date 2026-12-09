"""How a held button ends other than by its release (X11).

A key typed while a button is held ends the hold with its own reason: it is
not a release, so what the click would have chosen is not chosen, and the key
itself waits in the queue for the reader after the hold.  A press on the open
dropdown's own title closes it on the release there, while a drag from that
title to a row runs the row, as in Turbo Vision.

The terminal's rows are tests/test_hold_end_key.py.  Native Wayland runs the
same rows (tests/wayland/test_hold_end_key.py).  The release that follows a
key-ended hold is never read as a click on these displays, so the rows show
the result: the menu entry or the dialog button under the pointer did not run.
"""
import os
import signal
import time

import pytest

from conftest import changed_pixels
from test_box_layout import _door, _window

PLAIN_ENV = {"XWPE_TEST_SOURCE": ""}   # no state dump
SETTLE_S = 0.8                    # for the editor to be inside its wait
FILE_TITLE = (50, 8)              # on the menu bar, the File title
NEW_ROW = (80, 59)                # the File dropdown's New row
FILE_MANAGER_ROW = (80, 42)       # the File dropdown's first row
GREP_CANCEL = (575, 365)          # the Grep dialog's Cancel button
SAME_SCREEN_PIXELS = 200          # a screen that did not change differs by less
MENU_OPEN_PIXELS = 5000           # a dropdown on the screen differs by more
ROW_RAN_PIXELS = 20000            # a window opened by a row differs by more
DIALOG_GONE_PIXELS = 20000        # a dialog that closed differs by more


def _settle():
    """Let the editor reach its wait or draw what it was asked to."""
    time.sleep(SETTLE_S)


def _move(xwpe, where):
    """The pointer to @where."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))


def _hold_at(xwpe, where):
    """Move to @where and press, returning the context that keeps the
    button down."""
    _move(xwpe, where)
    return _door(xwpe).held_button(1)


def _click_the_file_title(xwpe):
    """Press the File title and let go on it: the dropdown stays open."""
    with _hold_at(xwpe, FILE_TITLE):
        _settle()
    _settle()


def _send_while_stopped(xwpe, send):
    """Run @send with the editor stopped (by its exact pid) and let it go on
    after, so what @send sends is all queued when the editor next wakes: the
    release and the key arrive in one wake, as they do from a fast hand."""
    os.kill(xwpe.proc.pid, signal.SIGSTOP)
    try:
        send()
    finally:
        os.kill(xwpe.proc.pid, signal.SIGCONT)


# @scenario SC-hold-end-key-01
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_key_typed_during_a_menu_hold_chooses_nothing(xwpe):
    """Pressed on File and dragged to New, Escape typed, the button let go on
    New: the menu closed as Escape closes it and New did not run."""
    before = xwpe.screenshot()
    with _hold_at(xwpe, FILE_TITLE):
        _settle()
        _move(xwpe, NEW_ROW)
        _settle()
        xwpe.key("Escape", delay=SETTLE_S)
    _settle()
    after = xwpe.screenshot()
    assert changed_pixels(before, after) < SAME_SCREEN_PIXELS, \
        "the menu stayed or New ran after a key ended the hold"


# @scenario SC-hold-end-key-03
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_key_typed_while_a_dialog_button_is_held_presses_nothing(xwpe):
    """The Grep dialog is open, its Cancel button is pressed, a key is typed
    and the button let go: the button was not pressed, the dialog stays."""
    xwpe.key("alt+f", delay=SETTLE_S)
    xwpe.key("g", delay=SETTLE_S)
    open_dialog = xwpe.screenshot()
    with _hold_at(xwpe, GREP_CANCEL):
        _settle()
        xwpe.key("Down", delay=SETTLE_S)
    _settle()
    after = xwpe.screenshot()
    assert changed_pixels(open_dialog, after) < DIALOG_GONE_PIXELS, \
        "Cancel was pressed by the release that followed a key"
    assert xwpe.proc.poll() is None, "xwpe died"


# @scenario SC-hold-end-key-05
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_press_on_the_open_menus_own_title_closes_it(xwpe):
    """File is clicked (it stays open for the keys) and clicked again: the
    dropdown closes instead of opening again."""
    before = xwpe.screenshot()
    _click_the_file_title(xwpe)
    open_menu = xwpe.screenshot()
    assert changed_pixels(before, open_menu) > MENU_OPEN_PIXELS, \
        "the first click did not leave File open"
    _click_the_file_title(xwpe)
    after = xwpe.screenshot()
    assert changed_pixels(before, after) < SAME_SCREEN_PIXELS, \
        "a press on the open menu's own title opened it again"


# @scenario SC-hold-end-key-10
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_release_followed_by_a_key_in_one_wake_runs_the_row(xwpe):
    """Pressed on File and dragged to its File-Manager row, the button let go
    and a key typed in the same call: the release came first, so the row
    ran."""
    with _hold_at(xwpe, FILE_TITLE):
        _settle()
        _move(xwpe, FILE_MANAGER_ROW)
        _settle()
        menu_open = xwpe.screenshot()
        _send_while_stopped(xwpe, lambda: _door(xwpe).release_and_key(
            1, "Down", window=_window(xwpe)))
    _settle()
    after = xwpe.screenshot()
    assert changed_pixels(menu_open, after) > ROW_RAN_PIXELS, \
        "the row did not run when the release came before the key"


# @scenario SC-hold-end-key-07
@pytest.mark.parametrize("xwpe", [PLAIN_ENV], indirect=True)
def test_a_drag_from_the_open_menus_own_title_runs_the_row_let_go_on(xwpe):
    """File is clicked (it stays open) and pressed again, then dragged to its
    File-Manager row and let go there: the file manager opens.  Only a
    release on the title closes the menu."""
    before = xwpe.screenshot()
    _click_the_file_title(xwpe)
    with _hold_at(xwpe, FILE_TITLE):
        _settle()
        _move(xwpe, FILE_MANAGER_ROW)
        _settle()
    _settle()
    after = xwpe.screenshot()
    assert changed_pixels(before, after) > ROW_RAN_PIXELS, \
        "the row under the pointer did not run after a drag from the title"
