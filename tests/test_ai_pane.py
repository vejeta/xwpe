"""The assistant's pane wraps a reply into the cells it draws.

The pane writes its own rows, wrapped to the columns it has (ai_wrap_cut),
and the window painter draws them.  Both count the cells of a row, so a
letter with its accent stays inside the pane: the pane draws every character
the wrap put in a row, and a row is never wider than the pane.

The reply here is sixty letters, each with an accent of no column of its
own.  Every one of them must be on the screen.  A wrap that counts a cell
the painter does not draw pushes the end of each row past the pane's edge,
and the user loses part of what the assistant said; a painter that drew a
cluster in fewer cells than the wrap counted would leave a row short.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_pane.py
"""
import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen

ACCENT = "\u0301"
# A letter no frame piece, no bar and no row of the editor's own chrome is
# drawn with, so every one of them on the screen is the reply's.
LETTER = "z"
CLUSTERS = 60
REPLY = (LETTER + ACCENT) * CLUSTERS
SOURCE = "int main(void){return 0;}\n"
PANE_TITLE = " AI "
SETTLE_S = 1.0                 # the drain of the screen read after the reply

pytestmark = requires("enable-ai")


def _pane_rows(rows):
    """The rows of the pane below its title row."""
    for at, row in enumerate(rows):
        if PANE_TITLE in row:
            return rows[at + 1:]
    return []


# @scenario SC-ai-chat-15
def test_the_pane_wraps_by_cells_with_accents(tmp_path):
    """Sixty letters with an accent each are wrapped over the pane's rows and
    every one of them is drawn."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": REPLY}
    with WpeSession(str(tmp_path), SOURCE, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("a", delay=0.6)
        s.key("hi", delay=0.2)
        s.key("\r", delay=1.0)
        assert wait_screen(s, LETTER, 20), "the reply never reached the pane"
        rows = s.display(drain=SETTLE_S)
        assert s.alive(), "wpe died opening the pane:\n%s" % "\n".join(rows)
    pane = _pane_rows(rows)
    shown = sum(row.count(LETTER) for row in pane)
    assert shown == CLUSTERS, (
        "the pane draws %d of the %d letters of the reply:\n%s"
        % (shown, CLUSTERS, "\n".join(pane)))
