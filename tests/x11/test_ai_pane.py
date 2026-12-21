"""AI assistant -- the AI pane paints under the X11/Xft backend.

Backend parity: the AI pane is an ordinary FENSTER, so it must
render under xwpe's real Xft path too, not just ncurses.  This drives a real
xwpe under the headless X server, opens the AI chat (deterministic mock reply),
and asserts the screen changed -- i.e. the pane painted.  Self-skips if the X11
harness or --enable-ai is missing.
"""
import pytest
from build_config import requires_gui
from conftest import changed_pixels

from edit_model.gui_session import GuiEditSession


AI_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": "PONGMARKER hello from the mock",
}


# @scenario SC-ai-chat-49
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_ai_pane_paints_under_x11(xwpe):
    before = xwpe.screenshot()
    xwpe.key("alt+a")                 # AI prefix
    xwpe.key("a", delay=0.6)          # a = Ask -> prompt dialog
    xwpe.key("h", "i")                # a prompt
    xwpe.key("Return", delay=1.6)     # submit -> the AI pane paints the reply
    after = xwpe.screenshot()
    assert xwpe.proc.poll() is None, "xwpe died opening the AI chat"
    assert changed_pixels(before, after) > 2000, \
        "the AI pane did not paint under X11/Xft (screen barely changed)"


ACCENT = "\u0301"
# A letter no frame piece, bar or row of the editor's own chrome is drawn
# with, so every one of them in the pane is the reply's.
LETTER = "z"
# More letters than the terminal row's sixty: the graphical screen is wider,
# and the reply must take several of the pane's rows to be wrapped at all.
CLUSTERS = 150
PANE_NAME = "AI"
REPLY_S = 20                 # the answer of one key while the reply streams
REPLY_TRIES = 12             # dumps taken until the pane holds the reply
ALT_A = "\033a"              # the assistant's prefix
DOWN = "\033[B"              # a key that changes nothing of the reply
RETURN = "\r"
WRAP_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": (LETTER + ACCENT) * CLUSTERS,
    "XWPE_TEST_STATE_DUMP": True,
}


def _pane_letters(dump):
    """The reply's letters the editor drew inside the pane's frame.

    The cells are read from the dump's screen rows, so a letter a row holds
    but the painter cut at the pane's edge is not counted."""
    for window in dump.windows.values():
        if window.name == PANE_NAME:
            _cy, _cx, top, left, bottom, right = window.view
            return sum(1 for row in range(top + 1, bottom)
                       for col, char in dump.screen_cells(row)
                       if left < col < right and char == LETTER)
    return 0


# @scenario SC-ai-chat-15
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [WRAP_ENV], indirect=True)
def test_the_pane_wraps_by_cells_with_accents(xwpe):
    """Sixty letters with an accent each are wrapped into the pane's rows and
    every one of them is in a row: a wrap that counts a cell the painter does
    not draw pushes the end of each row past the pane's edge."""
    ses = GuiEditSession(xwpe, "t.c")
    ses.send([ALT_A, "a", "h", "i", RETURN], timeout=REPLY_S)
    shown = 0
    for _ in range(REPLY_TRIES):
        shown = _pane_letters(ses.send([DOWN], timeout=REPLY_S))
        if shown >= CLUSTERS:
            break
    assert xwpe.proc.poll() is None, "xwpe died on the wrapped reply"
    assert shown == CLUSTERS, \
        "the pane holds %d of the %d letters of the reply" % (shown, CLUSTERS)
