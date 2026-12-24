"""The last cell of the bottom row is drawn after a resize, so no cell of the old screen stays in it.

The terminal driver skipped the cell at the lower right corner, so a screen that got smaller kept there what
the cell held when it lay inside a window: the right edge or the scroll bar's arrow of the old size, at the end
of the bottom row ("Alt-X Quit  x").  Curses writes that cell as the terminal allows.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_resize_last_cell.py
"""
import pytest

from wpe_driver import ALT, WpeSession, wait_screen, wait_until

SEED = "int main(void){return 0;}\n"
FIRST = (80, 24)
SMALLER = [(80, 15), (80, 12), (80, 10)]      # as wide as before: the bar's words end before the last cell


def _last_cell(s):
    return s.display()[-1][-1]


# @scenario SC-term-16
@pytest.mark.parametrize("size", SMALLER, ids=["%dx%d" % s for s in SMALLER])
def test_no_cell_of_the_old_screen_stays_at_the_end_of_the_bottom_row(tmp_path, size):
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=FIRST[0], rows=FIRST[1], wait=1.5) as s:
        s.resize(*size, delay=1.0)
        assert wait_until(s, lambda: _last_cell(s) == " ", 10, what="the last cell of the bottom row to be blank"), \
            "\n".join(s.display())


# @scenario SC-term-16
def test_the_same_with_a_window_open_that_reached_the_edge(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=FIRST[0], rows=FIRST[1], wait=1.5) as s:
        s.menu(ALT.FILE, "a")
        assert wait_screen(s, "Directory:", tmo=10), "\n".join(s.display())
        s.resize(80, 15, delay=1.0)
        assert wait_until(s, lambda: _last_cell(s) == " ", 10, what="the last cell of the bottom row to be blank"), \
            "\n".join(s.display())
