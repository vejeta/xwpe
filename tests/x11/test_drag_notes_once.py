"""A window or a dialog dragged by its title asks the display once what was pressed, not at each step.

Each time a window stands elsewhere the editor asks the display which clicks were made before that could be
seen, which is one trip to the server and back.  The user makes no other press while he drags, so the question
is put when the drag ends: on a slow line the window keeps up with the pointer.  A click made after the drag,
on the place the window came to, acts.

The Wayland twin (tests/wayland/test_drag_notes_once.py) runs the body of this module.
"""
import re

import pytest

import gui_owner as owner_api
from build_config import requires_gui
from click_table import TEXT_LEFT, TEXT_TOP
from conftest import _real_sleep
from test_click_table_gui import Hand

STEPS = 12
STEP_S = 0.1                   # longer than a step takes, so each is drawn
SETTLE_S = 1.5
SMALLER_BY = 60                # columns, so there is room to drag the window in
TITLE = (30, 1)                # a cell of the first window's title
TEXT = "".join("L%02d %s\n" % (i, "a" * 60) for i in range(60))
ENV = {"XWPE_TEST_SOURCE": TEXT, "XWPE_TEST_UI_TRACE": True}
NOTED = re.compile(r"click screen \d+ shown")
PLACED = re.compile(r"layout placed a dialog at (\d+),(\d+) ")


def _noted(hand):
    return len(NOTED.findall(owner_api.trace_text(hand.trace)))


def _drag(hand, cell):
    """Drag @cell to the right, one column and a stop at a time; how often the
    editor asked what was pressed meanwhile and at the end."""
    before = _noted(hand)
    hand._point(cell)
    with hand.xwpe.door.held_button(1):
        for step in range(1, STEPS + 1):
            hand._point((cell[0] + step, cell[1]))
            _real_sleep(STEP_S)
    hand.settle(SETTLE_S)
    return _noted(hand) - before


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_window_dragged_asks_once_and_a_click_on_its_new_place_acts(xwpe):
    hand = Hand(xwpe)
    hand.key("alt+F2", *["shift+Left"] * SMALLER_BY)
    hand.key("Return")
    hand.settle()
    assert _drag(hand, TITLE) == 1
    row, column = 5, 10        # of the text
    hand.click((STEPS + TEXT_LEFT + column, TEXT_TOP + row))
    hand.settle()
    hand.type("Q")
    hand.save()
    assert hand.text().split("\n")[row].index("Q") == column


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_dialog_dragged_asks_once(xwpe):
    hand = Hand(xwpe)
    hand.key("alt+f", "g")
    hand.settle()
    left, top = PLACED.findall(owner_api.trace_text(hand.trace))[-1]
    assert _drag(hand, (int(left) + 3, int(top))) == 1
