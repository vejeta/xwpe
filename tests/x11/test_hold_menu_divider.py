"""A button let go inside an open dropdown acts where it is let go (X11).

The Alt-G dropdown is opened by a key and has a divider between its actions
and its settings.  A press on a row followed by a drag onto the divider and a
release there runs nothing and leaves the dropdown open; a release off the
menu closes it and runs nothing.  Native Wayland runs the same rows
(tests/wayland/test_hold_menu_divider.py); the terminal's twin is
tests/test_hold_menu_divider.py.

The rows wait for what the editor shows (the screen, its trace) and never for
a time: a row that ran is the assistant's pane in the trace, and the screen
that never settles on the expected picture fails the wait.
"""
import re
import subprocess

import pytest

import gui_owner as owner_api
from conftest import changed_pixels, XWPE_BIN
from test_box_layout import _door, _window, CELL_W, CELL_H


def _has_ai():
    try:
        out = subprocess.run(["strings", XWPE_BIN],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"Alt-G AI" in out
    except Exception:
        return False


AI_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": "ok",
    "XWPE_TEST_UI_TRACE": True,
}
PLACED = re.compile(r"layout placed a prefix's dropdown at (\d+),(\d+) (\d+)x(\d+)")
HOLD_OPENED = "a menu opened by a press"   # the wait a dropdown makes for the button
PANE_OPENED = "assistant's pane"           # what the Ask row's run leaves in the trace
ASK_ROW = 0                       # the dropdown's first row
DIVIDER_ROW = 6                   # after Ask, Edit, Complete, Multi-file, Agent, Build
ON_THE_DESK = (500, 300)          # in the text, off the dropdown
TRACE_WAIT_S = 10.0
SAME_SCREEN_PIXELS = 200          # a screen that did not change differs by less


def _trace_text(xwpe):
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


def _row_point(xwpe, row):
    """The pixel inside row @row of the dropdown the editor placed."""
    owner_api.wait_for(lambda: PLACED.search(_trace_text(xwpe)),
                       "the editor to place the dropdown", TRACE_WAIT_S)
    left, top, width, _height = [int(v) for v in PLACED.search(_trace_text(xwpe)).groups()]
    return ((left + width // 2) * CELL_W, (top + 1 + row) * CELL_H + CELL_H // 2)


def _move(xwpe, where):
    """The pointer to @where."""
    _door(xwpe).pointer(where[0], where[1], window=_window(xwpe))


def _open_the_dropdown(xwpe):
    """Alt-G, and the pixel of the Ask row and of the divider."""
    xwpe.key("alt+g", delay=1.0)
    return _row_point(xwpe, ASK_ROW), _row_point(xwpe, DIVIDER_ROW)


def _wait_for_the_press_to_be_held(xwpe):
    """Return once the editor waits on the button a second time (the first
    wait was the dropdown's own opening)."""
    owner_api.wait_for(lambda: _trace_text(xwpe).count(HOLD_OPENED) >= 2,
                       "the dropdown to wait for the button held on a row",
                       TRACE_WAIT_S)


def _wait_for_the_screen_to_be(xwpe, picture, what):
    """Return once the screen is @picture (the editor drew nothing else)."""
    owner_api.wait_for(
        lambda: changed_pixels(picture, xwpe.screenshot()) < SAME_SCREEN_PIXELS,
        what, TRACE_WAIT_S)


def _drag_from_the_ask_row_to(xwpe, ask, where):
    """Press on the Ask row, move to @where and let go there."""
    _move(xwpe, ask)
    with _door(xwpe).held_button(1):
        _wait_for_the_press_to_be_held(xwpe)
        _move(xwpe, where)


# @scenario SC-hold-menu-divider-01
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_a_release_on_a_divider_runs_no_row_and_the_dropdown_stays(xwpe):
    """Pressed on the Ask row, dragged onto the divider and let go there: the
    screen settles on the open dropdown, so no row ran."""
    ask, divider = _open_the_dropdown(xwpe)
    open_menu = xwpe.screenshot()
    _drag_from_the_ask_row_to(xwpe, ask, divider)
    _wait_for_the_screen_to_be(xwpe, open_menu, "the dropdown to stay open")
    assert PANE_OPENED not in _trace_text(xwpe), "a row ran on the release at the divider"
    assert xwpe.proc.poll() is None, "xwpe died"


# @scenario SC-hold-menu-divider-02
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_a_release_off_the_dropdown_closes_it_and_runs_nothing(xwpe):
    """Pressed on the Ask row, dragged out onto the text and let go: the
    screen settles on what it was before the dropdown opened."""
    before = xwpe.screenshot()
    ask, _divider = _open_the_dropdown(xwpe)
    _drag_from_the_ask_row_to(xwpe, ask, ON_THE_DESK)
    _wait_for_the_screen_to_be(xwpe, before, "the dropdown to close")
    assert PANE_OPENED not in _trace_text(xwpe), "a row ran on the release off the menu"
