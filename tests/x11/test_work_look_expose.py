"""An uncovered window is drawn again while a long work runs (X11).

A work that holds the key loop looks at the keys, and the look answers the
window's Expose and resize events first (we_edit.c e_paint_typed_look).  The
editor is held by $XWPE_UI_HOLD="work Undo=<fifo>" at the Undo's first look
and at its last.  The row covers the window while it is held at the first,
uncovers it, lets the first look go, and reads the corner of the window at the
last: it is the editor's picture again, not the blank window the cover left,
although the key loop has not run.

There is no Wayland twin: a Wayland compositor keeps the buffer the editor
committed, so an uncovered window never asks for its picture again.
"""
import os

import pytest
from host_tools import needs

from conftest import changed_pixels, display_name, launch_client, wait_for
from display_state import door_on
from test_resize import PAINTED_MIN_PIXELS, _painted_pixels
from test_work_look import HOLD_ENV, UndoHeld

from wpe_driver import release_fifo_hold

COVER_UP_S = 1.5
COVER_CLASS = "XLogo"
CORNER = (0, 0, 480, 160)
REPAINT_TOLERANCE_PX = 200
HELD_AT_LAST = 2
EXPOSE_ANSWERED = "x11 expose answered"      # the editor's own word for an expose it answered
WAIT_S = 20.0


def _uncover():
    door = door_on(display_name())
    for win in door.window_ids("--class", COVER_CLASS):
        door.tool("windowunmap", win)


@needs("xlogo")
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_the_window_is_drawn_again_by_the_look_of_a_work(xwpe, request, gui_owner, tmp_path):
    h = UndoHeld(xwpe)
    xwpe.type("Z")
    reference = xwpe.screenshot().crop(CORNER)
    assert _painted_pixels(reference) > PAINTED_MIN_PIXELS
    xwpe.key("ctrl+u", delay=0.2)
    wait_for(lambda: h.ui().count("hold work Undo") >= 1, "the first hold", WAIT_S)
    answered = h.ui().count(EXPOSE_ANSWERED)
    launch_client(gui_owner, tmp_path, request, ["xlogo"])
    wait_for(lambda: changed_pixels(reference, xwpe.screenshot().crop(CORNER)) > REPAINT_TOLERANCE_PX,
             "the cover to cover the window", COVER_UP_S * 10)
    assert h.ui().count(EXPOSE_ANSWERED) == answered, "nothing answers an expose while the editor is held"
    _uncover()
    release_fifo_hold(h.fifo, WAIT_S)
    wait_for(lambda: h.ui().count("hold work Undo") >= HELD_AT_LAST, "the last hold", WAIT_S)
    assert h.ui().count(EXPOSE_ANSWERED) > answered, \
        "the look did not answer the window's expose: the key loop has not run"
    release_fifo_hold(h.fifo, WAIT_S)
    wait_for(lambda: "work end Undo" in h.ui(), "the Undo to end", WAIT_S)
