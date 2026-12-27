"""A click lands on the cell that is drawn under the pointer, at any window size (X11).

The window is made smaller, larger, and a height that is no multiple of the font's cell; then a cell of the text is
clicked and the editor says (XWPE_UI_TRACE) the cell it took, which must be the pixel divided by the font's cell, and
a click on the word Quit of the bottom bar, where the bar is drawn now, ends the editor.

The terminal rows (tests/test_bar_fit_narrow.py, tests/test_bar_more_windows.py) carry the sizes and the keys, and
tests/x11/test_bar_fit_narrow.py the packing on a small window.

The editor takes the new size when it reads its next key, so the row sends one (Esc) after the resize and reads the
dump that answers it: the dump the session held before is the old size's, and a click aimed with it misses.

The Wayland twin runs the body of this module (tests/wayland/test_bar_click_quit.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_bar_click_quit.py
"""
import re

import pytest

import gui_owner as owner_api
from edit_model.gui_session import GuiEditSession
from test_box_layout import CELL_H, CELL_W

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
QUIT = "Alt-X Quit"
END_WAIT_S = 10.0
TRACE_WAIT_S = 10.0
DRAW_WAIT_S = 10.0               # the editor draws the new size by itself; a look at once may be before it did
TEXT_CELL = (5, 2)
FAR_FROM_RIGHT, FAR_FROM_BOTTOM = 4, 4     # the second cell: inside the text, near the right and bottom edges
ESC = "\033"
TOOK = re.compile(r"(?:x11|wayland) pointer (-?\d+),(-?\d+) is cell (-?\d+),(-?\d+) of (\d+)x(\d+)")
# window sizes in pixels: smaller, larger, a multiple of the cell, and sizes that are no multiple
SIZES = {"smaller": (420, 250), "larger": (900, 500), "whole cells": (640, 408), "odd": (701, 333)}


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


def _clicks(xwpe, tmp_path):
    """The clicks the editor has traced so far: (pixel x, pixel y, cell x, cell y, columns, rows)."""
    with open(str(tmp_path / TRACE)) as fh:
        return [tuple(int(v) for v in found) for found in TOOK.findall(fh.read())]


def _click_and_read(xwpe, tmp_path, px, py):
    """Click at (@px, @py) and return the place the editor says it took."""
    before = len(_clicks(xwpe, tmp_path))
    xwpe.click(px, py, delay=0.3)
    owner_api.wait_for(lambda: len(_clicks(xwpe, tmp_path)) > before, "the editor to say where it took the click",
                       TRACE_WAIT_S)
    return _clicks(xwpe, tmp_path)[before]


def _colour_changes(img, x):
    """The y values at which the pixel column @x of @img changes colour: where a row of cells starts."""
    px = img.load()
    return [y for y in range(1, img.size[1]) if px[x, y] != px[x, y - 1]]


def _click_exactly(xwpe, px, py):
    """Click at the pixel (@px, @py) with no nudge: the session's click() moves the pointer one pixel right after
    it first stood on the place, to make a real motion on Wayland, and that would aim past the edge of a cell."""
    window = getattr(xwpe, "win", None) or xwpe.wid
    xwpe.door.pointer(px - CELL_W * 2, py, window=window)
    xwpe.door.pointer(px, py, window=window)
    xwpe.door.click(1)


# @scenario SC-bar-fit-14
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("edge", ["first pixel", "last pixel"])
def test_the_first_and_the_last_pixel_of_a_cell_are_that_cell(xwpe, tmp_path, edge):
    GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *SIZES["odd"], str(tmp_path / TRACE))
    width, height = SIZES["odd"]
    cols, rows = width // CELL_W, height // CELL_H
    dx, dy = (0, 0) if edge == "first pixel" else (CELL_W - 1, CELL_H - 1)
    for cell_x, cell_y in ((3, 4), (cols - FAR_FROM_RIGHT, rows - FAR_FROM_BOTTOM)):
        px, py = cell_x * CELL_W + dx, cell_y * CELL_H + dy
        before = len(_clicks(xwpe, tmp_path))
        _click_exactly(xwpe, px, py)
        owner_api.wait_for(lambda: len(_clicks(xwpe, tmp_path)) > before, "the editor to say where it took the click",
                           TRACE_WAIT_S)
        took_x, took_y, got_x, got_y, _, _ = _clicks(xwpe, tmp_path)[before]
        assert (took_x, took_y) == (px, py), "the pixel sent was %d,%d and the editor read %d,%d" % (px, py, took_x, took_y)
        assert (got_x, got_y) == (cell_x, cell_y), \
            "the %s %d,%d is cell %d,%d and the editor took %d,%d" % (edge, px, py, cell_x, cell_y, got_x, got_y)


# @scenario SC-bar-fit-13
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("size", list(SIZES))
def test_a_click_lands_on_the_cell_drawn_under_the_pointer_after_a_resize(xwpe, tmp_path, size):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *SIZES[size], str(tmp_path / TRACE))
    width, height = SIZES[size]
    cols, rows = width // CELL_W, height // CELL_H
    # no key between the resize and the click: the screen is drawn for the new size already
    owner_api.wait_for(lambda: (rows - 1) * CELL_H in _colour_changes(xwpe.screenshot(), 5 * CELL_W),
                       "the bottom row to be drawn at y=%d with no key pressed" % ((rows - 1) * CELL_H), DRAW_WAIT_S)
    far_col, far_row = cols - FAR_FROM_RIGHT, rows - FAR_FROM_BOTTOM      # a cell far from the origin
    px, py = far_col * CELL_W + CELL_W // 2, far_row * CELL_H + CELL_H // 2
    _, _, cell_x, cell_y, took_cols, took_rows = _click_and_read(xwpe, tmp_path, px, py)   # the first event
    assert (took_cols, took_rows) == (cols, rows), "the first click met a %dx%d grid, not %dx%d" % (
        took_cols, took_rows, cols, rows)
    assert (cell_x, cell_y) == (far_col, far_row), \
        "the pixel %d,%d is cell %d,%d and the editor took %d,%d" % (px, py, far_col, far_row, cell_x, cell_y)
    col, text_row = TEXT_CELL
    px, py = col * CELL_W + CELL_W // 2, text_row * CELL_H + CELL_H // 2
    _, _, cell_x, cell_y, _, _ = _click_and_read(xwpe, tmp_path, px, py)
    assert (cell_x, cell_y) == (col, text_row), \
        "the pixel %d,%d is cell %d,%d and the editor took %d,%d" % (px, py, col, text_row, cell_x, cell_y)
    dump = ses.send([ESC], timeout=20)
    row = max(dump.screen)
    assert row + 1 == rows, "the editor's grid has %d rows and the screen %d" % (rows, row + 1)
    bar = dump.screen[row]
    assert QUIT in bar, "Quit is not on the bottom row: %r" % bar
    qcol = bar.index(QUIT) + len(QUIT) // 2
    xwpe.click(qcol * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2, delay=0.5)
    owner_api.wait_for(lambda: xwpe.proc.poll() is not None, "the click on Quit to end the editor", END_WAIT_S)
