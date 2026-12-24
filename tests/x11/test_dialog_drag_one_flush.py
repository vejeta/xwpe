"""A dialog dragged by its title by the mouse sends one flush for each cell it moves (X11 and Wayland).

Find is dragged two rows down by its title.  The windows under the old place are drawn again and the dialog
is drawn at the new one in each step; the paint owner holds the flushes of the step and sends one, which its
trace says as "paint flush owed N, sent once".  Two cells moved, two such lines.

The Wayland twin runs the body of this module (tests/wayland/test_dialog_drag_one_flush.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_dialog_drag_one_flush.py
"""
import re

import pytest

from conftest import wait_for

TRACE = "ui.trace"
CELL_W, CELL_H = 8, 17
PLACED = re.compile(r"layout placed a dialog at (-?\d+),(-?\d+) (\d+)x(\d+)")
SETTLE_S = 1.0
ROWS_DRAGGED = 2


def _text(path):
    try:
        return open(path).read()
    except OSError:
        return ""


@pytest.mark.parametrize("xwpe", [{"XWPE_UI_TRACE": TRACE}], indirect=True)
def test_a_drag_of_a_dialog_by_its_title_sends_one_flush_for_each_cell_it_moves(xwpe, tmp_path):
    trace = str(tmp_path / TRACE)
    wait_for(lambda: xwpe.proc.poll() is None, "the editor to be alive", 3.0)
    xwpe.menu("s", "f", delay=SETTLE_S)
    placed = PLACED.findall(_text(trace))
    assert placed, "no dialog was placed:\n" + _text(trace)[-600:]
    left, top, width, _height = (int(v) for v in placed[-1])
    x = (left + 3) * CELL_W + CELL_W // 2
    y = top * CELL_H + CELL_H // 2
    before = _text(trace).count("sent once")
    xwpe.drag(x, y, x, y + ROWS_DRAGGED * CELL_H, steps=ROWS_DRAGGED, delay=SETTLE_S)
    sent_once = _text(trace).count("sent once") - before
    assert sent_once == ROWS_DRAGGED, \
        "%d steps sent one flush, %d were to be (the trace tail):\n%s" % (sent_once, ROWS_DRAGGED, _text(trace)[-800:])
    xwpe.key("Escape", delay=SETTLE_S)
