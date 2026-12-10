"""A click on a row of a dropdown opened by a key runs that row (X11).

Every menu opened by a key (here the Alt-G dropdown, which goes through the
same code as F10 and Alt-F) takes a press on one of its rows as a click: the
button is pressed and let go on the row, and the row runs.  Native Wayland runs
the same row (tests/wayland/test_hold_menu_row.py); the terminal's twin is
tests/test_hold_menu_row.py.

The row waits for what the editor says in its trace, never for a time.
"""
import os
import re
import signal
import subprocess

import pytest

import gui_owner as owner_api
from conftest import XWPE_BIN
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
PANE_OPENED = "assistant's pane"           # what the Ask row's run leaves in the trace
ASK_ROW = 0                       # the dropdown's first row
TRACE_WAIT_S = 10.0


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


# @scenario SC-hold-menu-row-01
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_a_quick_click_on_a_row_of_a_key_opened_dropdown_runs_the_row(xwpe):
    """The Alt-G dropdown opened by its key, the Ask row pressed and let go
    on at once: the row ran (the trace says the assistant's pane opened).

    The editor is stopped while the click is sent, so the press and the
    release are both queued before it reads the press: a press that is read
    as the start of a drag would find the button already up."""
    xwpe.key("alt+g", delay=1.0)
    ask = _row_point(xwpe, ASK_ROW)
    _door(xwpe).pointer(ask[0], ask[1], window=_window(xwpe))
    os.kill(xwpe.proc.pid, signal.SIGSTOP)
    try:
        _door(xwpe).click()
    finally:
        os.kill(xwpe.proc.pid, signal.SIGCONT)
    owner_api.wait_for(lambda: PANE_OPENED in _trace_text(xwpe),
                       "the clicked row to run", TRACE_WAIT_S)
    assert xwpe.proc.poll() is None, "xwpe died"
