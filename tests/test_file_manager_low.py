"""A File Manager on very few rows stays inside its frame, and its row of keys leaves the frame whole.

On a screen under 12 rows the window was cut no lower than its usual rows need, so its lists' rows and scroll
bar were drawn over the status row.  Its field and lists stand close together inside the frame now.  And a row
of key words that ended exactly at the frame painted the blank after its last word over it.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_file_manager_low.py
"""
import pytest

from wpe_driver import WpeSession, ALT, wait_until

SEED = "int a;\n"
NAME = "aaa_first.c"
ESC, ENTER, DOWN = "\033", "\r", "\033[B"
ALT_F = "\033f"
WAIT = 10


def _screen(s):
    return "\n".join(s.display())


def _open_manager(s):
    s.menu(ALT.FILE, "m", delay=1.0)


@pytest.mark.parametrize("cols", [30, 40, 80])
@pytest.mark.parametrize("rows", [6, 7, 8, 10, 11])
def test_a_low_manager_is_drawn_inside_its_frame(tmp_path, cols, rows):
    (tmp_path / NAME).write_text("int x;\n")
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        _open_manager(s)
        shown = s.display()
        edge = shown[rows - 2].strip()
        assert edge.startswith("m") or " m" in shown[rows - 2], "the lower frame is not on the screen:\n" + _screen(s)
        assert edge.endswith("j"), "the lower frame's corner is gone:\n" + _screen(s)
        status = shown[rows - 1]
        assert "F1" in status and NAME[:3] not in status and "<" not in status, "over the status row:\n" + _screen(s)
        assert any(NAME[:6] in row for row in shown[1:rows - 2]), "no name in the list:\n" + _screen(s)
        s.key(ESC, delay=0.6)


@pytest.mark.parametrize("cols,rows", [(30, 6), (30, 8), (80, 7)])
def test_a_file_is_chosen_in_a_low_manager(tmp_path, cols, rows):
    (tmp_path / NAME).write_text("int in_the_first;\n")
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        _open_manager(s)
        s.key(ALT_F, delay=0.8)
        s.key(ENTER, delay=1.0)
        assert wait_until(s, lambda: "in_the_first" in _screen(s), WAIT, what="the chosen file open"), _screen(s)


def test_a_click_on_the_field_of_a_low_manager_takes_the_keys_there(tmp_path):
    (tmp_path / NAME).write_text("int x;\n")
    with WpeSession(str(tmp_path), SEED, cols=80, rows=8) as s:
        _open_manager(s)
        s.key(ALT_F, delay=0.8)                      # the keys go to the list
        y, x = next((n, row.rindex("*")) for n, row in enumerate(s.display()) if "*" in row)
        s.key("\033[<0;%d;%dM" % (x + 1, y + 1), delay=0.1)
        s.key("\033[<0;%d;%dm" % (x + 1, y + 1), delay=0.8)
        s.key("qqname", delay=0.8)
        assert "qqname" in s.display()[y], "the field did not take the keys:\n" + _screen(s)


@pytest.mark.parametrize("cols,rows", [(50, 15), (50, 24)])
def test_a_row_of_keys_leaves_the_frame_whole(tmp_path, cols, rows):
    """50 columns: the three words of Open Project are as wide as the room up to the frame.  The frame is
    drawn before the words when the screen changes size."""
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        s.menu(ALT.PROJECT, "p", delay=1.0)
        s.resize(cols, rows)
        assert wait_until(s, lambda: len(s.display()[0]) == cols and "Esc:Cancel" in _screen(s), WAIT,
                          what="the window at the new size"), _screen(s)
        s.key("", delay=0.8)
        row = next(r.rstrip() for r in s.display() if "Esc:Cancel" in r)
        assert "Alt-C:ChDir" in row and "Enter:Select File" in row, "a word is gone:\n" + _screen(s)
        assert row.endswith("x"), "the frame is painted over:\n" + _screen(s)
        s.key(ESC, delay=0.6)
