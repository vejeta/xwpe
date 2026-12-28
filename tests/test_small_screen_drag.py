"""A window dragged on a low or narrow terminal stays on the desk (terminal).

A drag used to take an edge off the screen: the minimum height of a File Manager or a list pushed its lower
edge over the status row, or its top above the screen, where it could no longer be taken hold of.  The twin
rows of the graphical display are in tests/x11/test_small_grid_windows.py.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_small_screen_drag.py
"""
import pytest

from wpe_driver import WpeSession

SEED = "int main(void)\n{\n return 0;\n}\n"
MANAGER, WINDOWS = ("\033f", "m", "File-Manager"), ("\033w", "l", "Windows")
TITLE_ROW = 1                       # the desk's first row, where these windows open
TOP_LEFT, TOP_RIGHT = "l", "k"      # the corners of the terminal's line drawing set as pyte shows them
LOW_LEFT, LOW_RIGHT = "m", "j"
DRAGGED_LEFT = -4
DRAGGED_RIGHT = 3


def _open(w, kind):
    """Open the window and return the column its left edge stands on."""
    menu, entry, title = kind
    w.key(menu, delay=0.5)
    w.key(entry, delay=0.8)
    top = w.display()[TITLE_ROW]
    assert title in top, "no %s window on the screen:\n%s" % (title, "\n".join(w.display()))
    return top.rfind(TOP_LEFT, 0, top.index(title))


def _drag(w, col, row, cols):
    """Press on a cell, drag it @cols cells to the side, release.  SGR reports count from 1."""
    w.key("\033[<0;%d;%dM" % (col + 1, row + 1), delay=0.2)
    w.key("\033[<32;%d;%dM" % (col + cols + 1, row + 1), delay=0.2)
    w.key("\033[<0;%d;%dm" % (col + cols + 1, row + 1), delay=0.6)


@pytest.mark.parametrize("kind,cols,rows,corner", [
    (MANAGER, 80, 8, LOW_RIGHT), (MANAGER, 80, 8, LOW_LEFT), (MANAGER, 80, 6, LOW_LEFT),
    (MANAGER, 80, 7, LOW_RIGHT), (MANAGER, 80, 11, LOW_LEFT), (MANAGER, 60, 10, LOW_RIGHT),
    (WINDOWS, 80, 8, LOW_RIGHT), (WINDOWS, 80, 8, LOW_LEFT),
])
def test_a_lower_corner_drag_leaves_a_low_window_above_the_status_row(tmp_path, kind, cols, rows, corner):
    low = rows - 2                  # the last row above the status row, where these windows end
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=cols, rows=rows) as w:
        left = _open(w, kind)
        before = w.display()
        right = before[low].index(LOW_RIGHT, left)
        col, step = (right, -1) if corner == LOW_RIGHT else (left, 1)
        _drag(w, col, low, step)
        after = w.display()
    shown = "\n".join(after)
    assert after[low][col + step] == corner, "the lower edge left its row:\n" + shown
    assert after[-1] == before[-1], "the window covered the status row:\n" + shown


@pytest.mark.parametrize("rows", [6, 9])
def test_a_list_dragged_left_by_its_title_stays_on_the_screen(tmp_path, rows):
    """On 30 columns the list is as wide as the screen: dragged left, its left edge stays in view."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=30, rows=rows) as w:
        _open(w, WINDOWS)
        title = w.display()[TITLE_ROW].index(WINDOWS[2])
        _drag(w, title, TITLE_ROW, DRAGGED_LEFT)
        screen = w.display()
    assert screen[TITLE_ROW][0] == TOP_LEFT, "the list's left edge left the screen:\n" + "\n".join(screen)


@pytest.mark.parametrize("corner", [TOP_LEFT, TOP_RIGHT], ids=["left", "right"])
@pytest.mark.parametrize("cols,rows", [(30, 6), (80, 8)])
def test_a_top_corner_drag_of_a_low_list_keeps_its_title_on_the_screen(tmp_path, cols, rows, corner):
    """A list is not made lower than nine rows by a drag: on a lower screen its top used to go above it."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=cols, rows=rows) as w:
        left = _open(w, WINDOWS)
        top = w.display()[TITLE_ROW]
        right = top.index(TOP_RIGHT, left)
        col, step = (left, DRAGGED_RIGHT) if corner == TOP_LEFT else (right, -1)
        _drag(w, col, TITLE_ROW, step)
        screen = w.display()
    assert WINDOWS[2] in screen[TITLE_ROW], "the list's title left the screen:\n" + "\n".join(screen)
