"""A button let go inside an open dropdown acts where it is let go (terminal).

The Alt-G dropdown is opened by a key and has a divider between its actions and
its settings.  A press on a row followed by a drag onto the divider and a
release there runs nothing and leaves the dropdown open; a release off the
menu closes it and runs nothing.  The bar menus take the same path, and the
X11 and Wayland rows are in tests/x11/test_hold_menu_divider.py.

The press, the motion and the release are raw SGR reports, the way a terminal
reports a button.
"""
import pytest
from wpe_driver import WpeSession, ALT, assistant_build

pytestmark = pytest.mark.skipif(not assistant_build(),
                                reason="wpe built without --enable-ai")

ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok"}
DROPDOWN_MARK = "Ask (chat)"
DIVIDER_MARK = "-----"
PANE_MARK = "[AI: mock"           # the assistant's pane, which the Ask row opens
ON_THE_TEXT = (4, 5)              # 1-based (col, row): off the dropdown
SETTLE_S = 0.8


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _screen(w):
    return "\n".join(w.display())


def _where(w, needle):
    """(col, row), 1-based, of the first cell of `needle` on the screen."""
    for number, line in enumerate(w.display(), start=1):
        at = line.find(needle)
        if at >= 0:
            return at + 1, number
    raise AssertionError("no %r on the screen:\n%s" % (needle, _screen(w)))


def _session(tmp_path):
    return WpeSession(str(tmp_path), "hello\n", filename="notes.txt", env_extra=ENV)


# @scenario SC-hold-menu-divider-01
def test_a_release_on_a_divider_runs_no_row_and_the_dropdown_stays(tmp_path):
    """Pressed on the Ask row, dragged onto the divider and let go there: the
    dropdown is still open and no row ran (the assistant's pane did not open)."""
    with _session(tmp_path) as w:
        w.key(ALT.AI, delay=SETTLE_S)
        ask = _where(w, DROPDOWN_MARK)
        divider = _where(w, DIVIDER_MARK)
        w.key(_sgr(0, ask[0] + 2, ask[1]), delay=SETTLE_S)
        w.key(_sgr(32, divider[0] + 2, divider[1]), delay=SETTLE_S)
        w.key(_sgr(0, divider[0] + 2, divider[1], press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert DROPDOWN_MARK in shown and PANE_MARK not in shown, \
            "a release on the divider ran a row or closed the dropdown:\n" + shown
        assert w.alive()


# @scenario SC-hold-menu-divider-02
def test_a_release_off_the_dropdown_closes_it_and_runs_nothing(tmp_path):
    """Pressed on the Ask row, dragged out onto the text and let go: the
    dropdown is closed and no row ran."""
    with _session(tmp_path) as w:
        w.key(ALT.AI, delay=SETTLE_S)
        ask = _where(w, DROPDOWN_MARK)
        w.key(_sgr(0, ask[0] + 2, ask[1]), delay=SETTLE_S)
        w.key(_sgr(32, ON_THE_TEXT[0], ON_THE_TEXT[1]), delay=SETTLE_S)
        w.key(_sgr(0, ON_THE_TEXT[0], ON_THE_TEXT[1], press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert DROPDOWN_MARK not in shown, "the dropdown stayed open:\n" + shown
        assert PANE_MARK not in shown, "a row ran after a release off the menu:\n" + shown
