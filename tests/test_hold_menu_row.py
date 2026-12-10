"""A click on a row of a dropdown opened by a key runs that row (terminal).

Every menu opened by a key (here the Alt-G dropdown, which goes through the
same code as F10 and Alt-F) takes a press on one of its rows as a click: the
button is pressed and let go on the row, and the row runs.  The X11 and Wayland
rows are in tests/x11/test_hold_menu_row.py.

The press and the release are raw SGR reports, the way a terminal reports a
button.
"""
import pytest

from build_config import requires
from wpe_driver import WpeSession, ALT

pytestmark = requires("enable-ai")

ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok"}
DROPDOWN_MARK = "Ask (chat)"
PANE_MARK = "[AI: mock"           # the assistant's pane, which the Ask row opens
SETTLE_S = 0.8


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row)."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _where(w, needle):
    """(col, row), 1-based, of the first cell of `needle` on the screen."""
    for number, line in enumerate(w.display(), start=1):
        at = line.find(needle)
        if at >= 0:
            return at + 1, number
    raise AssertionError("no %r on the screen:\n%s" % (needle, "\n".join(w.display())))


# @scenario SC-hold-menu-row-01
def test_a_quick_click_on_a_row_of_a_key_opened_dropdown_runs_the_row(tmp_path):
    """The Alt-G dropdown opened by its key, a row pressed and let go on at
    once: the row ran (the assistant's pane is open) and the dropdown is
    closed."""
    with WpeSession(str(tmp_path), "hello\n", filename="notes.txt", env_extra=ENV) as w:
        w.key(ALT.AI, delay=SETTLE_S)
        ask = _where(w, DROPDOWN_MARK)
        # one write: the release is already in when the hold begins, so no
        # step of the hold ever sees the button down
        w.key(_sgr(0, ask[0] + 2, ask[1]) + _sgr(0, ask[0] + 2, ask[1], press=False),
              delay=SETTLE_S)
        shown = "\n".join(w.display())
        assert PANE_MARK in shown, "the clicked row did not run:\n" + shown
        assert DROPDOWN_MARK not in shown, "the dropdown stayed open:\n" + shown
