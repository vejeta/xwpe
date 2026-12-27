"""The list of a review longer than its window, under X11/Xft (and under native Wayland through the twin).

The terminal's rows go through the whole list (tests/test_ai_review_list.py).  Here: it stands at its first
row, PgDn moves it and Home brings the same picture back, the wheel over the list moves it, and none of
these is an answer.
"""
import pytest

import gui_owner
from build_config import requires_gui
from conftest import changed_pixels, wait_for
from test_ai_second_kinds import _env, _start
from test_question_typeahead import Held, WAIT_S

MANY = "TOOL run_command for i in $(seq 101 170); do echo x > many$i.txt; done@@TURN@@DONE ok"
MOVED = 400                       # changed pixels of a list that moved; a caret changes fewer
WHEEL_DOWN, WHEEL_UP = 5, 4


# @scenario SC-ai-review-list-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env(MANY, "auto")], indirect=True, ids=["many"])
def test_a_long_list_begins_at_its_first_row_and_scrolls(xwpe):
    h = Held(xwpe)
    _start(xwpe, "g")
    gui_owner.go_to_the_review(xwpe, h.ai, WAIT_S)
    wait_for(lambda: "question shows its rows from the first" in h.ai(), "the list at its first row", WAIT_S)
    gui_owner.hold_for(0.5, "the last paint of the list")
    first = xwpe.screenshot()
    xwpe.key("Page_Down", delay=0.5)
    assert changed_pixels(first, xwpe.screenshot()) > MOVED, "PgDn did not move the list"
    xwpe.key("Home", delay=0.5)
    assert changed_pixels(first, xwpe.screenshot()) < MOVED, "Home did not bring the first row back"
    width, height = first.size
    over_the_list = (width // 4, height * 3 // 4)
    xwpe.click(*over_the_list, delay=0.5, button=WHEEL_DOWN)
    assert changed_pixels(first, xwpe.screenshot()) > MOVED, "the wheel did not move the list"
    xwpe.click(*over_the_list, delay=0.5, button=WHEEL_UP)
    assert changed_pixels(first, xwpe.screenshot()) < MOVED, "the wheel did not bring it back"
    assert "changeset keep all" not in h.ai() and "changeset revert" not in h.ai(), h.ai()[-600:]
