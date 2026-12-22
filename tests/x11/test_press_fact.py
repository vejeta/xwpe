"""A button was down at the press: one fact, the same on every display.

The pointer readers publish where a press was, the modifiers held and, as a
fact of its own, which buttons were down.  The held-button owner reads that
fact: a fast plain drag whose press, motion and release reach the editor in
one read (the editor was busy, a starved machine) is still a drag, with its
step on the cell pressed and one on the cell let go on.  The graphical readers
used to publish the modifiers where the terminal published the buttons, so a
plain drag read as "no press" and took no step.  The editor is stopped while
the input is sent, so all of it is queued before it reads the press.  The
Wayland twin (tests/wayland/test_press_fact.py) runs this module.
"""
import os
import signal

import pytest

import gui_owner as owner_api
from build_config import requires_gui
from conftest import changed_pixels
from test_box_layout import _door, _window, CELL_W, CELL_H

TRACE = {"XWPE_TEST_UI_TRACE": True}
WAIT_S = 10.0
PRESS_CELL = (4, 3)             # inside the second line of the file
LET_GO_CELL = (10, 3)
MIDDLE_CELLS = range(6, 10)     # between the two: only a drag marks them

def _cell_pixel(cell):
    return cell[0] * CELL_W + CELL_W // 2, cell[1] * CELL_H + CELL_H // 2


def _middle(xwpe):
    """The pixels of the cells between the press and the release."""
    first, last = MIDDLE_CELLS[0], MIDDLE_CELLS[-1] + 1
    return xwpe.screenshot().crop((first * CELL_W, PRESS_CELL[1] * CELL_H,
                                   last * CELL_W, (PRESS_CELL[1] + 1) * CELL_H))


def _starved_drag(xwpe, press, let_go):
    """Press, move and let go while the editor is stopped: the editor reads
    all of it in one go once it runs again."""
    door, window = _door(xwpe), _window(xwpe)
    door.pointer(*_cell_pixel(press), window=window)
    os.kill(xwpe.proc.pid, signal.SIGSTOP)
    try:
        with door.held_button(1):
            door.pointer(*_cell_pixel(let_go), window=window)
    finally:
        os.kill(xwpe.proc.pid, signal.SIGCONT)


# @scenario SC-hold-press-fact-01
@requires_gui()
@pytest.mark.parametrize("xwpe", [TRACE], indirect=True)
def test_a_fast_plain_drag_marks_the_text_it_crossed(xwpe):
    before = _middle(xwpe)
    _starved_drag(xwpe, PRESS_CELL, LET_GO_CELL)
    owner_api.wait_for(lambda: changed_pixels(before, _middle(xwpe)) > 0,
                       "the cells the drag crossed to be marked", WAIT_S)
    assert xwpe.proc.poll() is None, "xwpe died"
