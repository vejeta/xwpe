"""A dialog is never dead on a small screen: the field that has the focus is on the screen.

With one column or one row less than its size a dialog used to take no key, say nothing and lose what was
typed.  Now it shows the part of itself that holds the focus.  Every box here is opened at every size of the
evidence table; what is typed is on the screen, Esc closes the box, and a screen made bigger shows the text
that was typed.
"""
import re

import pytest
import gui_owner
from wpe_driver import WpeSession, ALT, wait_until

ESC = "\033"
SEED = "int main(void){return 0;}\n" * 30
TYPED = "QXJ"
SIZES = [(c, r) for c in (80, 60, 50, 40, 30) for r in (24, 15, 10)]
BIG = (80, 24)


def _open_find(s):
    s.key(ALT.SEARCH, delay=0.4)
    s.key("f", delay=0.6)


def _open_goto_line(s):
    s.key(ALT.SEARCH, delay=0.4)
    s.key("g", delay=0.6)


BOXES = {"find": _open_find, "goto": _open_goto_line}
# Go to Line takes digits only
TEXT = {"find": TYPED, "goto": "7391"}


def _screen(s):
    return "\n".join(s.display())


def _typed_row(s, box):
    """The row that shows what was typed, or None."""
    for i, row in enumerate(s.display()):
        if TEXT[box] in row:
            return i
    return None


@pytest.mark.parametrize("box", sorted(BOXES))
@pytest.mark.parametrize("cols,rows", SIZES)
def test_what_is_typed_in_a_box_is_on_the_screen_and_esc_closes_it(tmp_path, box, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        BOXES[box](s)
        s.key(TEXT[box], delay=0.4)
        shown = _typed_row(s, box)
        assert shown is not None, "the box takes the letters and shows none of them:\n" + _screen(s)
        cursor = s.screen.cursor
        assert cursor.y == shown, "the cursor is not on the row of the typed text (%d, %d):\n%s" % (
            cursor.x, cursor.y, _screen(s))
        s.key(ESC, delay=0.6)
        assert _typed_row(s, box) is None, "Esc did not close the box:\n" + _screen(s)
        assert "int main" in _screen(s), _screen(s)


@pytest.mark.parametrize("box", sorted(BOXES))
@pytest.mark.parametrize("cols,rows", [(40, 24), (60, 24), (80, 10), (30, 15)])
def test_what_was_typed_in_a_small_box_is_there_when_the_screen_grows(tmp_path, box, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        BOXES[box](s)
        s.key(TEXT[box], delay=0.4)
        s.resize(*BIG)
        assert _typed_row(s, box) is not None, "the typed text is gone after the resize:\n" + _screen(s)
        s.key(ESC, delay=0.6)
        assert _typed_row(s, box) is None, _screen(s)


# Every dialog of the engine that a menu row opens and the user fills in: (menu letter, row letter, name).
# Message boxes, which ask a question, keep their own rule.
ENGINE_BOXES = [
    ("f", "f", "find-file"), ("f", "g", "grep"), ("s", "f", "find"), ("s", "r", "replace"), ("s", "g", "goto"),
    ("r", "a", "arguments"), ("r", "s", "show-definition"), ("r", "b", "beautify"), ("d", "w", "add-watch"),
    ("d", "o", "debugger-options"), ("o", "s", "save-options"), ("o", "e", "editor"), ("o", "f", "file-manager"),
    ("o", "h", "info-path"), ("o", "g", "programming"), ("o", "i", "ai"),
]
PLACED = re.compile(r"layout placed a dialog at (-?\d+),(-?\d+) (\d+)x(\d+)")
MODAL = re.compile(r"modal (?:enter|leave) depth=(\d+)")
TABS = 14
TAB_REDRAW_S = 5          # seconds a Tab may take to show on the screen of the slowest box (AI settings)


def _modal_depth(path):
    found = MODAL.findall(gui_owner.trace_text(path))
    return int(found[-1]) if found else 0


def _frame(path):
    """(left, top, width, height) of the last dialog the editor placed."""
    found = PLACED.findall(gui_owner.trace_text(path))
    assert found, "no dialog was placed:\n" + gui_owner.trace_text(path)[-800:]
    return tuple(int(v) for v in found[-1])


PARKED = (1, 2)       # where a box with the focus on a switch or a button leaves the cursor


def _cursor_in_frame(s, frame, where):
    """A cursor that is on a text entry is inside the box; one on a switch or button is parked."""
    left, top, width, height = frame
    c = s.screen.cursor
    inside = left < c.x < left + width - 1 and top < c.y < top + height - 1
    assert inside or (c.x, c.y) == PARKED, "%s: the cursor (%d, %d) is not inside the box %s:\n%s" % (
        where, c.x, c.y, frame, _screen(s))


def _look(s):
    """Every cell of the screen with its colours: a focus mark that moves, or a box that scrolls, changes it."""
    s._drain(0.15)
    return [(c.data, c.bg, c.fg, c.reverse) for y in range(len(s.screen.display) - 1)
            for c in (s.screen.buffer[y][x] for x in range(s.screen.columns))]


@pytest.mark.parametrize("letter,row,name", ENGINE_BOXES, ids=[b[2] for b in ENGINE_BOXES])
@pytest.mark.parametrize("cols,rows", SIZES)
def test_a_box_of_the_engine_takes_tab_with_its_focus_in_view_and_esc_closes_it(tmp_path, letter, row, name,
                                                                              cols, rows):
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows, env_extra={"XWPE_UI_TRACE": str(trace)}) as s:
        s.key("\033" + letter, delay=0.4)
        s.key(row, delay=0.9)
        assert _modal_depth(trace) > 0, "the box did not open:\n" + _screen(s)
        frame = _frame(trace)
        _cursor_in_frame(s, frame, "at the start")
        for tab in range(TABS):
            before = _look(s)
            s.key("\t", delay=0.2)
            # the box draws again after the key: wait for the picture, not for a pause (the AI box is slow under load)
            moved = wait_until(s, lambda: _look(s) != before, TAB_REDRAW_S, what="Tab %d to change the screen" % (tab + 1))
            assert moved, "Tab %d changed nothing on the screen:\n%s" % (tab + 1, _screen(s))
            _cursor_in_frame(s, frame, "after Tab %d" % (tab + 1))
        s.key(ESC, delay=0.6)
        assert _modal_depth(trace) == 0, "Esc did not close the box:\n" + _screen(s)


def _box_text(s, trace):
    """The box as the screen shows it: its frame (where the editor placed it) and the characters inside."""
    left, top, width, height = _frame(trace)
    rows = s.display()
    return (left, top, width, height), [r[left:left + width].rstrip() for r in rows[top:top + height]]


def _open_box(s, letter, row):
    s.key("\033" + letter, delay=0.4)
    s.key(row, delay=0.9)


@pytest.mark.parametrize("letter,row,name", ENGINE_BOXES, ids=[b[2] for b in ENGINE_BOXES])
def test_a_box_scrolled_on_a_small_screen_is_the_box_a_big_screen_shows_when_it_grows(tmp_path, letter, row, name):
    traces = [tmp_path / "first.trace", tmp_path / "second.trace"]
    with WpeSession(str(tmp_path), SEED, cols=40, rows=15, env_extra={"XWPE_UI_TRACE": str(traces[0])}) as s:
        _open_box(s, letter, row)
        for _ in range(5):
            s.key("\t", delay=0.2)
        s.resize(100, 40)
        grown = _box_text(s, traces[0])
    with WpeSession(str(tmp_path), SEED, cols=100, rows=40, env_extra={"XWPE_UI_TRACE": str(traces[1])}) as s:
        _open_box(s, letter, row)
        for _ in range(5):
            s.key("\t", delay=0.2)
        fresh = _box_text(s, traces[1])
    # the layout owner may centre the box one row apart after a resize; its size and its contents are the question
    (left, _top, width, height), text = grown
    (fresh_left, _fresh_top, fresh_width, fresh_height), fresh_text = fresh
    differing = ["%r != %r" % (a, b) for a, b in zip(text, fresh_text) if a != b]
    assert (left, width, height) == (fresh_left, fresh_width, fresh_height) and text == fresh_text, \
        "the box differs: %s %s: %s" % (grown[0], fresh[0], differing[:4])


def test_a_long_value_in_a_narrowed_entry_keeps_the_cursor_in_the_box(tmp_path):
    long_value = "abcdefghij" * 7
    with WpeSession(str(tmp_path), SEED, cols=40, rows=15) as s:
        _open_find(s)
        s.key(long_value, delay=0.5)
        entry_row = s.screen.cursor.y
        for key, where in (("", "at the end"), ("\033[H", "at the start")):
            if key:
                s.key(key, delay=0.4)
            c = s.screen.cursor
            assert 0 < c.x < 39 and c.y == entry_row, "%s: the cursor is at (%d, %d):\n%s" % (
                where, c.x, c.y, _screen(s))
        assert [r for r in s.display() if "abcdefghij" in r], "none of what was typed is on the screen:\n" + _screen(s)
        s.key("XYZ", delay=0.4)         # typing at the start goes in at the start
        assert [r for r in s.display() if "XYZabcdefg" in r], "what is typed at the start is not shown:\n" + _screen(s)
        s.key(ESC, delay=0.6)
        assert not [r for r in s.display() if "abcdefghij" in r], _screen(s)


@pytest.mark.parametrize("cols,rows", [(80, 8), (80, 6), (40, 8), (30, 7)])
def test_a_message_box_with_one_button_closes_with_enter_on_a_small_screen(tmp_path, cols, rows):
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows, env_extra={"XWPE_UI_TRACE": str(trace)}) as s:
        _open_find(s)
        s.key("ZZQQ", delay=0.3)
        s.key("\r", delay=1.0)                # the search finds nothing: a message box with its Ok
        depth = _modal_depth(trace)
        assert depth >= 1, "no message box came up:\n" + _screen(s)
        s.key("\r", delay=0.8)
        assert _modal_depth(trace) < depth, "Enter did not close the message box:\n" + _screen(s)


HOME_KEY = "\033[H"
END_KEY = "\033[F"
LIST_SIZES = [(80, 24), (60, 15), (40, 15), (30, 10)]


@pytest.mark.parametrize("cols,rows", LIST_SIZES)
def test_the_compiler_list_follows_its_selection_on_a_small_screen(tmp_path, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        s.key(ALT.OPTIONS, delay=0.4)
        s.key("c", delay=0.9)
        assert "Add Compiler" in _screen(s), _screen(s)
        s.key(END_KEY, delay=0.5)
        assert "Algol68" in _screen(s), "the last choice is selected and not on the screen:\n" + _screen(s)
        s.key(HOME_KEY, delay=0.5)
        assert "Add Compiler" in _screen(s), "the first choice is selected and not on the screen:\n" + _screen(s)
        s.key(ESC, delay=0.6)
        assert "Add Compiler" not in _screen(s) and "int main" in _screen(s), _screen(s)


PAGE_DOWN = "\033[6~"
WHEEL_DOWN = "\033[<65;5;3M"


@pytest.mark.parametrize("cols,rows,letter,last_line", [(40, 10, "a", "redistribute"), (30, 10, "a", "redistribute"),
                                                       (40, 10, "s", "Number of Files"),
                                                       (30, 10, "s", "Number of Files")])
@pytest.mark.parametrize("key", [PAGE_DOWN, "\033[B", WHEEL_DOWN], ids=["PgDn", "Down", "wheel"])
def test_the_about_and_information_boxes_scroll_to_their_last_line(tmp_path, cols, rows, letter, last_line, key):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        s.key("\033#", delay=0.4)
        s.key(letter, delay=0.9)
        assert last_line not in _screen(s), "the last line is on the screen already:\n" + _screen(s)
        for _ in range(40):
            if last_line in _screen(s):
                break
            s.key(key, delay=0.3)
        assert last_line in _screen(s), "the last line never came into view:\n" + _screen(s)
        s.key(ESC, delay=0.6)
        assert last_line not in _screen(s) and "int main" in _screen(s), _screen(s)


LONG_SEED = "".join("int f%d(int x) { return x * %d; }\n" % (i, i) for i in range(60))


def test_an_information_box_scrolled_and_then_made_larger_shows_its_lines_from_the_top(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=40, rows=10) as s:
        s.key("\033#", delay=0.4)
        s.key("s", delay=0.9)
        for _ in range(8):
            s.key(PAGE_DOWN, delay=0.3)
        assert "Number of Files" in _screen(s), _screen(s)
        s.resize(80, 30)
        shown = _screen(s)
        assert "Current File" in shown and "Number of Files" in shown, \
            "the box made larger does not show all of its lines:\n" + shown
        s.key("\033[5~", delay=0.6)             # PgUp: the box has nothing to scroll now, any key takes it away
        s.key(ESC, delay=0.6)
        assert "Number of Files" not in _screen(s) and "Information" not in _screen(s), \
            "the box left its picture on the text:\n" + _screen(s)


ALT_F2 = "\033\033OQ"            # Esc prefix + F2: the terminal's Alt-F2, the box's keyboard move


def _title_rows(s):
    return [i for i, r in enumerate(s.display()) if "Find" in r and "q" in r]


def _move_the_box_down(s):
    s.key("\t", delay=0.3)          # off the text entry, which takes the keys it knows
    s.key(ALT_F2, delay=0.6)
    s.key("\033[B", delay=0.4)
    s.key("\r", delay=0.6)


def test_a_box_cut_by_the_screen_that_is_moved_leaves_nothing_of_its_old_place(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=40, rows=22) as s:
        _open_find(s)
        _move_the_box_down(s)
        assert len(_title_rows(s)) == 1, "the old title row is still on the screen:\n" + _screen(s)


def test_a_box_moved_down_and_up_leaves_the_windows_as_they_were_with_their_scroll_marks(tmp_path):
    with WpeSession(str(tmp_path), LONG_SEED, cols=80, rows=24) as s:
        before = [r.rstrip() for r in s.display()[1:-1]]
        assert any("▮" in r for r in before), "the window shows no scroll mark to keep:\n" + _screen(s)
        _open_find(s)
        _move_the_box_down(s)
        s.key(ALT_F2, delay=0.6)
        s.key("\033[A", delay=0.4)
        s.key("\r", delay=0.6)
        s.key(ESC, delay=0.8)
        after = [r.rstrip() for r in s.display()[1:-1]]
        assert after == before, "the window under the box is not as it was:\n" + "\n".join(
            "%r != %r" % (a, b) for a, b in zip(before, after) if a != b)


def test_a_box_moved_by_the_keyboard_then_tab_still_has_its_focus_in_view(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=40, rows=22) as s:      # tall enough for the box to move down
        _open_find(s)
        top = _title_rows(s)[0]
        _move_the_box_down(s)
        moved = _title_rows(s)[-1]
        assert moved == top + 1, "the box did not move down one row (%d, %d):\n%s" % (top, moved, _screen(s))
        for tab in range(8):
            s.key("\t", delay=0.2)
            c = s.screen.cursor
            assert (c.x, c.y) == PARKED or (0 < c.x < 39 and moved < c.y < moved + 12), \
                "after Tab %d the cursor is at (%d, %d):\n%s" % (tab + 1, c.x, c.y, _screen(s))
        s.key(ESC, delay=0.6)
        assert "int main" in _screen(s), _screen(s)
