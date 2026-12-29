"""A click is aimed at what the screen showed when it was pressed (terminal).

A press on a box that was still shown never reaches what lies under it, a
press made before a new box was shown never answers it, and a press on a place
that is free again acts, also right after slow work.  Presses sent in one
write are presses made before the editor drew anything after the first.
"""
import pytest
from wpe_driver import WpeSession, wait_screen, wait_until

ROWS, COLS = 44, 120
TEXT = "".join("L%02d %s\n" % (i, "a" * 90) for i in range(60))
# 64 rows are one step of a slow Save: this many make it last some seconds
SLOW_TEXT = "".join("L%04d %s\n" % (i, "a" * 60) for i in range(1000))
SLOW_SAVE = {"XWPE_TEST_FAULT": "save-slow:300"}
PRESS, RELEASE = "\033[<0;%d;%dM", "\033[<0;%d;%dm"
TITLE_COL_ROW = (7, 0)               # "File" in the bar
SETTLE = 1.0


def _click(col, row):
    """One click on the 0-based cell, press and release."""
    return (PRESS % (col + 1, row + 1)) + (RELEASE % (col + 1, row + 1))


def _text_cell(col, row):
    """(line, column) of the text under the screen's cell."""
    return (row - 2, col - 1)


def _marks(s):
    """Type a letter and say where in the saved text the letters are."""
    s.key("Q", delay=SETTLE)
    s.save()
    return [(i, line.index("Q"))
            for i, line in enumerate(s.text().split("\n")) if "Q" in line]


def _find(s, needle):
    """The (column, row) of the first place `needle` stands on the screen."""
    assert wait_screen(s, needle), "no %r on the screen" % needle
    shown = s.display(drain=0.4)
    row = next(i for i, line in enumerate(shown) if needle in line)
    return shown[row].index(needle), row


def _about(s):
    """Open the About box; a cell inside it."""
    s.key("\033#", delay=0.5)
    s.key("\r", delay=0.6)
    return _find(s, "Kruse")


BEFORE_IT_WAS_GONE = {
    "after Esc": lambda col, row: "\033\033",
    "after a click and a letter": lambda col, row: _click(col, row) + "z",
    "after other closed boxes": lambda col, row:
        _click(col, row) + _click(*TITLE_COL_ROW) + _click(13, row),
}


@pytest.mark.parametrize("how", sorted(BEFORE_IT_WAS_GONE))
def test_a_press_on_a_box_still_shown_never_reaches_the_text(tmp_path, how):
    with WpeSession(str(tmp_path), TEXT, rows=ROWS, cols=COLS) as s:
        col, row = _about(s)
        at = (col + 2, row + 3)
        s.key(BEFORE_IT_WAS_GONE[how](col, row) + _click(*at), delay=SETTLE)
        if how == "after other closed boxes":
            s.key("\033", delay=SETTLE)      # the menu the chain opened
        assert _text_cell(*at) not in _marks(s), \
            "a press on the About box moved the cursor under it"


def test_a_press_beside_a_box_still_shown_acts(tmp_path):
    with WpeSession(str(tmp_path), TEXT, rows=ROWS, cols=COLS) as s:
        col, row = _about(s)
        s.key(_click(col, row) + _click(13, row), delay=SETTLE)
        assert _marks(s) == [_text_cell(13, row)]


def test_a_press_made_before_a_new_box_was_shown_does_not_answer_it(tmp_path):
    """File, Grep..., and in the same write a press where its Cancel will stand."""
    with WpeSession(str(tmp_path), TEXT, rows=ROWS, cols=COLS) as s:
        s.key("\033f", delay=0.5)
        item = _find(s, "Grep")
        s.key(_click(*item), delay=0.7)
        cancel = _find(s, "Cancel")
        s.key("\033\033", delay=0.7)
        assert wait_until(s, lambda: "Cancel" not in "\n".join(s.display(drain=0.2)))
        s.key("\033f", delay=0.5)
        _find(s, "Grep")
        s.key(_click(*item) + _click(cancel[0] + 2, cancel[1]), delay=SETTLE)
        assert "Cancel" in "\n".join(s.display(drain=0.4)), \
            "a press made before the box was shown closed it"


def _save_from_the_menu(s):
    """Click File's Save row and return once the menu is off the screen; the
    editor is still writing then."""
    s.key("x", delay=SETTLE)
    s.key("\033f", delay=0.6)
    col, row = _find(s, "Save")
    s.key(_click(col, row), delay=0)
    assert wait_until(s, lambda: "File-Manager" not in "\n".join(s.display(drain=0.05))), \
        "the File menu stayed"
    return col, row


@pytest.mark.parametrize("off", [(0, 0), (4, 4)], ids=["the Save row's cell", "a cell below"])
def test_a_click_where_a_menu_was_acts_after_a_slow_save(tmp_path, off):
    with WpeSession(str(tmp_path), SLOW_TEXT, rows=ROWS, cols=COLS, env_extra=SLOW_SAVE) as s:
        col, row = _save_from_the_menu(s)
        s.key("", delay=1.0)                # past the double-click time, still saving
        at = (col + off[0], row + off[1])
        s.key(_click(*at), delay=6.0)
        line, column = _text_cell(*at)
        s.key("Q", delay=SETTLE)
        s.save()
        assert wait_until(s, lambda: "Q" in s.text().split("\n")[line]), \
            "the click was lost; line %d is %r" % (line, s.text().split("\n")[line])
        assert s.text().split("\n")[line].index("Q") == column


def test_a_press_queued_on_a_menu_whose_row_runs_does_not_reach_the_text(tmp_path):
    """The menu is hidden, not closed, while its row runs: a press made on it
    with the one that chose the row was aimed at the menu."""
    with WpeSession(str(tmp_path), TEXT, rows=ROWS, cols=COLS) as s:
        s.key("\033f", delay=0.6)
        col, row = _find(s, "Save")
        at = (col + 4, row + 4)
        s.key(_click(col, row) + _click(*at), delay=SETTLE)
        assert _text_cell(*at) not in _marks(s), \
            "a press on the menu moved the cursor under it"
