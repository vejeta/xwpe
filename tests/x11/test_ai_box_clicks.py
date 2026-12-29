"""A click on "y allow" in the box of a write is the y, under X11/Xft (and under native
Wayland through the twin of this module).

The box is pixels here, so the row reads from the editor's trace where the answers lie
and what the click came to.  Self-skips if the graphical harness or --enable-ai is missing.
"""
import re

import pytest
from build_config import requires_gui
from conftest import wait_for
from test_ai_second_kinds import QUIET, SETTLED, _env, _start
from test_box_layout import CELL_H, CELL_W
from test_question_typeahead import Held, WAIT_S


def _pixel(trace, key):
    """The middle of the first cell of @key in the key row drawn last."""
    row, keys = re.findall(r"box \S+ places row=(\d+)(.*)", trace)[-1]
    col = int(re.search(r" %s@(\d+)\+" % key, keys).group(1))
    return col * CELL_W + CELL_W // 2, int(row) * CELL_H + CELL_H // 2


def _asked(xwpe):
    """The box of a write is open and its second is over."""
    h = Held(xwpe)
    _start(xwpe, "g")
    wait_for(lambda: SETTLED in h.ai(), "the question to be settled", WAIT_S)
    wait_for(lambda: QUIET in h.ai()[h.ai().rfind(SETTLED):], "its second to be over", WAIT_S)
    return h


# @scenario SC-ai-box-aim-12
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "ask")],
                         indirect=True, ids=["write-box"])
def test_a_drag_that_ends_on_the_words_allows_nothing(xwpe):
    """The button goes down in the box, or on the n, and comes up on the y, the pointer moving between."""
    h = _asked(xwpe)
    (x, y), (no_x, no_y) = _pixel(h.ai(), "y"), _pixel(h.ai(), "n")
    for begin in ((x + 3 * CELL_W, y - CELL_H), (no_x, no_y), (x - 2 * CELL_W, y)):
        xwpe.drag(begin[0], begin[1], x + CELL_W, y)
        assert "answer=" not in h.ai() and not h.made("ONE"), h.ai()[-600:]
    xwpe.click(x, y, button=2)
    xwpe.click(x, y, button=3)
    assert "answer=" not in h.ai() and not h.made("ONE"), h.ai()[-600:]
    xwpe.click(x, y)
    wait_for(lambda: h.made("ONE"), "the write", WAIT_S)


# @scenario SC-ai-box-click-10
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "ask")],
                         indirect=True, ids=["write-box"])
def test_a_click_on_the_words_allows_the_write(xwpe):
    h = _asked(xwpe)
    x, y = _pixel(h.ai(), "y")
    before = h.ai().count(QUIET)
    xwpe.click(x, y - CELL_H)
    assert "answer=" not in h.ai() and not h.made("ONE"), "a click beside the words answered"
    wait_for(lambda: h.ai().count(QUIET) > before, "a second after that click", WAIT_S)
    xwpe.click(x, y)
    wait_for(lambda: h.made("ONE"), "the write", WAIT_S)
    assert "question answer clicked: y" in h.ai(), h.ai()[-600:]
