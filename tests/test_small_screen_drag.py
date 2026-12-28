"""A window larger than a very small terminal, dragged by its title, stays reachable (terminal).

Window > List All is wider and higher than a screen of 30 columns and a few rows.  A drag to the left used to
put its left and top edges outside the screen, and the repaint then wrote before the start of the screen's
plane.  The twin rows of the graphical display are in tests/x11/test_small_grid_windows.py.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_small_screen_drag.py
"""
import pytest

from wpe_driver import WpeSession

SEED = "int main(void)\n{\n return 0;\n}\n"
COLS = 30
LIST_AT = 22, 3             # the column and row of the list's top left corner as it opens
TITLE_GRIP = 5              # a cell of the top edge, clear of the corner and the close box
DRAGGED_LEFT = 4
FRAME_CORNERS = "┌╔+l"       # "l" is the corner of the terminal's line drawing set as pyte shows it


@pytest.mark.parametrize("rows", [6, 9])
def test_a_list_wider_than_the_screen_dragged_by_its_title_stays_on_it(tmp_path, rows):
    col, row = LIST_AT[0] + TITLE_GRIP + 1, LIST_AT[1] + 1      # SGR reports count from 1
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=COLS, rows=rows) as w:
        w.key("\033w", delay=0.5)
        w.key("l", delay=0.8)
        w.key("\033[<0;%d;%dM" % (col, row), delay=0.2)
        w.key("\033[<32;%d;%dM" % (col - DRAGGED_LEFT, row), delay=0.2)
        w.key("\033[<0;%d;%dm" % (col - DRAGGED_LEFT, row), delay=0.6)
        screen = w.display()
    assert screen[1][0] in FRAME_CORNERS, "the list's top left corner left the screen:\n" + "\n".join(screen)
