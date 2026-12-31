"""A click on a key the bottom row names is that key, under X11/Xft (and native Wayland through the twin).

The terminal's rows go through the lines and their keys (tests/test_row_keys.py).  Here: a click beside the
key of the line that says a review waits does nothing, a click in the File Manager on "Esc, then Alt-A O"
leaves it, and a click on "Alt-A O to open it" opens the review.
"""
import pytest

from build_config import requires_gui
from conftest import wait_for
from test_ai_question_row import AI_TRACE, AWAY, ENV, HERE, UI_TRACE, WAIT_S, _last_words, _read
from test_box_layout import CELL_H, CELL_W

import gui_owner

SAID = "status row words: "
CLICKED = "status row key clicked"
DROPPED = "status row click dropped"
FIRST_COL = 1                   # the column a line of the bottom row begins in


def _click(xwpe, line, words):
    """Click the middle of @words in @line, which the bottom row shows."""
    col = FIRST_COL + line[len(SAID):].index(words) + len(words) // 2
    rows = xwpe.screenshot().size[1] // CELL_H
    xwpe.click(col * CELL_W + CELL_W // 2, (rows - 1) * CELL_H + CELL_H // 2, delay=0.8)


# @scenario SC-row-keys-08
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_click_on_the_key_the_row_names_is_that_key(xwpe):
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("do it")
    xwpe.key("Return", delay=1.0)
    xwpe.type("x")                             # he goes on typing in his file: the question waits for his key
    wait_for(lambda: _last_words(xwpe) == HERE, "the row to name the key in his file", WAIT_S)
    _click(xwpe, HERE, "The review")
    assert CLICKED not in _read(xwpe, UI_TRACE), "a click beside the key was taken for it"
    xwpe.key("alt+o")                          # Options > File Manager
    xwpe.key("r", delay=0.6)
    wait_for(lambda: _last_words(xwpe).startswith(AWAY), "the row to say to leave first", WAIT_S)
    _click(xwpe, AWAY, "Esc, then Alt-A O")
    wait_for(lambda: _last_words(xwpe) == HERE, "the click to leave the File Manager", WAIT_S)
    assert gui_owner.REVIEW_SETTLED not in _read(xwpe, AI_TRACE)
    gui_owner.hold_for(0.5, "he reads the new line")
    _click(xwpe, AWAY, "Esc, then Alt-A O")    # the spot of the click before, where the row has changed since
    wait_for(lambda: _read(xwpe, UI_TRACE).count(DROPPED) == 1, "the click on the resting spot to be dropped", WAIT_S)
    _click(xwpe, HERE, "to open it")           # elsewhere on the line's key, away from the resting spot
    wait_for(lambda: gui_owner.REVIEW_SETTLED in _read(xwpe, AI_TRACE), "the click to open the review", WAIT_S)
    _click(xwpe, HERE, "to open it")           # one more, as an impatient hand does
    wait_for(lambda: _read(xwpe, UI_TRACE).count(DROPPED) == 2, "the second click to be dropped", WAIT_S)
    assert _read(xwpe, UI_TRACE).count(CLICKED) == 2, "the second click was taken for a key"
