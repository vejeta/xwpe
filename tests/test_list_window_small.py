"""A list window is whole on a small screen.

Window > List All and the Project window opened at one place and size whatever the screen: on a phone over ssh
or in a tiled window their right half stood past the screen, the title and the buttons with it.  A list window
now stands inside the screen, its buttons in view and under the mouse, and a screen made smaller keeps it so.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_list_window_small.py
"""
import pytest

from test_startcmd import _open_project
from wpe_driver import WpeSession, ALT, wait_until

SEED = "int main(void){return 0;}\n"
SIZES = [(80, 24), (60, 15), (40, 15), (40, 12), (30, 10), (80, 8), (30, 8)]
WAIT = 10


def _screen(s):
    return "\n".join(s.display())


def _list_all(s):
    s.key(ALT.WINDOW, delay=0.4)
    s.key("l", delay=0.9)


def _where(s, word):
    """(column, row) of @word under the menu bar, or None."""
    for y, row in enumerate(s.display()):
        if y and word in row:
            return row.index(word), y
    return None


def _click(s, x, y):
    s.key("\033[<0;%d;%dM" % (x + 1, y + 1), delay=0.1)
    s.key("\033[<0;%d;%dm" % (x + 1, y + 1), delay=0.8)


def _whole_with(s, title, words):
    """The window's top row has its title and its right corner box; every button word is on the screen."""
    for word in (title,) + words:
        assert _where(s, word), "%r is not on the screen:\n%s" % (word, _screen(s))
    x, y = _where(s, title)
    assert s.display()[y][x + len(title):].strip(), "the title row is cut at the edge:\n" + _screen(s)


def _close_with_the_mouse(s, title):
    x, y = _where(s, "Save")
    _click(s, x, y)
    assert wait_until(s, lambda: not _where(s, title), WAIT, what="the list closed by Save"), _screen(s)


@pytest.mark.parametrize("cols,rows", SIZES)
def test_the_window_list_is_whole_and_its_buttons_answer(tmp_path, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        _list_all(s)
        _whole_with(s, " Windows ", ("Show", "Save"))
        _close_with_the_mouse(s, " Windows ")


def _frame_top(s, title):
    """(left corner, right corner) columns of the frame whose top row has @title."""
    x, y = _where(s, title)
    row = s.display()[y]
    return row.rfind("l", 0, x), row.find("k", x), row


@pytest.mark.parametrize("cols,rows,entry", [(30, 6, "Windows"), (30, 7, "entry.c"), (30, 8, "entry.c"),
                                             (80, 7, "entry.c")])
def test_the_window_list_of_a_very_low_screen_shows_an_entry(tmp_path, cols, rows, entry):
    """At 6 rows the window has one row of entries: the list's own, which is the first."""
    with WpeSession(str(tmp_path), SEED, filename="entry.c", cols=cols, rows=rows) as s:
        _list_all(s)
        _, y = _where(s, " Windows ")
        inside = s.display()[y + 1:rows - 1]
        assert any(entry in row for row in inside), "no entry in the list:\n" + _screen(s)


@pytest.mark.parametrize("cols,rows", [(30, 10), (30, 24), (34, 15)])
def test_a_screen_narrower_than_the_window_list_holds_its_whole_frame(tmp_path, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        _list_all(s)
        left, right, row = _frame_top(s, " Windows ")
        assert (left, right) == (0, cols - 1), "the frame is cut: %r\n%s" % (row, _screen(s))


def test_a_screen_made_large_grows_the_window_list(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        _list_all(s)
        left, right, _ = _frame_top(s, " Windows ")
        opening = right - left
        s.resize(160, 48)
        assert wait_until(s, lambda: _frame_top(s, " Windows ")[1] - _frame_top(s, " Windows ")[0] > opening + 10,
                          WAIT, what="the list grown with the screen"), _screen(s)


def test_a_list_the_user_made_narrow_stays_so_over_a_resize(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        _list_all(s)
        left, right, _ = _frame_top(s, " Windows ")
        opening = right - left
        s.key("\033\033OQ", delay=0.5)               # Alt-F2: Size/Move
        for _ in range(10):
            s.key("\033[1;5D", delay=0.15)           # Ctrl-Left: narrower
        s.key("\r", delay=0.8)
        narrow = _frame_top(s, " Windows ")
        assert narrow[1] - narrow[0] < opening, _screen(s)
        s.resize(82, 24)
        assert wait_until(s, lambda: len(s.display()[0]) == 82, WAIT, what="the new size"), _screen(s)
        s.key("", delay=0.8)
        left, right, _ = _frame_top(s, " Windows ")
        assert right - left < opening, "the list is back at its opening size:\n" + _screen(s)


def test_a_button_with_no_row_is_not_drawn_above_the_window(tmp_path):
    """At 7 rows the Project window has no row for its uppermost button, Options."""
    (tmp_path / "demo.prj").write_text("CMP=\tgcc\nCMPFLAGS=\t-g\nEXENAME=\tdemo\nFILES=\tmain.c\n")
    (tmp_path / "main.c").write_text(SEED)
    with WpeSession(str(tmp_path), SEED, filename="main.c", cols=40, rows=7) as s:
        _open_project(s)
        s.key(ALT.WINDOW, delay=0.4)
        s.key("p", delay=0.9)
        assert _where(s, "q Project:"), _screen(s)
        assert "Options" not in s.display()[0], "a button stands on the menu bar:\n" + _screen(s)


@pytest.mark.parametrize("cols,rows", [(40, 15), (30, 10), (80, 8)])
def test_a_screen_made_small_keeps_the_window_list_whole(tmp_path, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        _list_all(s)
        s.resize(cols, rows)
        _whole_with(s, " Windows ", ("Show", "Save"))
        _close_with_the_mouse(s, " Windows ")


@pytest.mark.parametrize("cols,rows", [(80, 24), (40, 12), (30, 10), (80, 8)])
def test_the_project_window_is_whole_and_its_buttons_answer(tmp_path, cols, rows):
    (tmp_path / "demo.prj").write_text("CMP=\tgcc\nCMPFLAGS=\t-g\nEXENAME=\tdemo\nFILES=\tmain.c\n")
    (tmp_path / "main.c").write_text(SEED)
    with WpeSession(str(tmp_path), SEED, filename="main.c", cols=cols, rows=rows) as s:
        _open_project(s)
        s.key(ALT.WINDOW, delay=0.4)
        s.key("p", delay=0.9)
        _whole_with(s, "q Project:", ("Add", "Edit", "Delete", "Save"))
        _close_with_the_mouse(s, "q Project:")
