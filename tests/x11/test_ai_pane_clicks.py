"""A click on the words of a question in the assistant's pane is its key, under X11/Xft (and
under native Wayland through the twin of this module).

The pane is pixels here, so the row reads from the editor's trace where the answers lie and
what the click came to.  Self-skips if the graphical harness or --enable-ai is missing.
"""
import re

import pytest
from build_config import requires_gui
from conftest import wait_for
from test_ai_second_kinds import QUIET, SETTLED, _env, _start
from test_box_layout import CELL_H, CELL_W
from test_question_typeahead import Held, WAIT_S

CLICKED = "question answer clicked"


def _pixel(trace, key):
    """The middle of the first cell of @key as the pane drew it last."""
    row, col = re.findall(r"question answer in text: %s row=(\d+) col=(\d+)" % key, trace)[-1]
    return int(col) * CELL_W + CELL_W // 2, int(row) * CELL_H + CELL_H // 2


# @scenario SC-ai-pane-aim-14
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL run_command touch ONE@@TURN@@DONE ok", "ask")],
                         indirect=True, ids=["command"])
def test_a_click_beside_and_a_drag_allow_nothing_and_a_click_on_the_words_does(xwpe):
    h = Held(xwpe)
    _start(xwpe, "g")
    wait_for(lambda: "question waits" in h.ai(), "the question", WAIT_S)
    xwpe.key("alt+a")
    xwpe.key("o")
    wait_for(lambda: SETTLED in h.ai(), "the question to be settled", WAIT_S)
    wait_for(lambda: QUIET in h.ai()[h.ai().rfind(SETTLED):], "its second to be over", WAIT_S)
    (x, y), (no_x, no_y) = _pixel(h.ai(), "y"), _pixel(h.ai(), "n")
    quiets = h.ai().count(QUIET)
    xwpe.click(x, y - CELL_H)
    xwpe.drag(no_x, no_y, x + CELL_W, y)
    xwpe.click(x, y, button=3)
    assert CLICKED not in h.ai() and not h.made("ONE"), h.ai()[-600:]
    wait_for(lambda: h.ai().count(QUIET) > quiets, "a second after that", WAIT_S)
    xwpe.click(x, y)
    wait_for(lambda: h.made("ONE"), "the command", WAIT_S)
    assert CLICKED + ": y" in h.ai(), h.ai()[-600:]
