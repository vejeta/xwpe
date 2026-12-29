"""Replace with "Back from Cursor" begins at the cursor and goes up.

It used to begin at the end of the text, so it changed what stands below the
cursor too.  Find's "Back from Cursor" is the measure: the first occurrence
Replace changes is the one that Find goes to from the same place.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_replace_back_from_cursor.py
"""
import pytest

from edit_model.oracle import EditSession

ENTER = "\r"
RIGHT, DOWN = "\033OC", "\033OB"
SHIFT_RIGHT = "\033[1;2C"
UNDO, REDO = "\x15", "\x12"
CHANGE_ALL, PROMPT, NEW_TEXT = "\033a", "\033p", "\033n"
REGEX, WHOLE_WORDS, BACKWARD = "\033r", "\033w", "\033b"
QUESTION = "Replace this occurrence"
ASKS_AT_MOST = 10

TEXT = "qz one qz\nqzz two qz\nthree qz qz\nqz four\n"
# behind the first qz of the third line: two occurrences stand below, or right of, the cursor
AT_THE_THIRD_LINE = [DOWN] * 2 + [RIGHT] * len("three qz")


def _replace(s, find, new, *options):
    """Open Replace, fill it and go back from the cursor; the button is the caller's."""
    s.send(["\033s"])
    s.send(["r"])
    for key in list(find) + [NEW_TEXT] + list(new) + [BACKWARD] + list(options):
        s.send([key])


def _yes_to_all(s):
    for _ in range(ASKS_AT_MOST):
        if not any(QUESTION in row for row in s.last.screen.values()):
            return
        s.send(["y"])
    raise AssertionError("Replace never stopped asking")


# name: (find, options, the text after)
CHANGES = {
    "plain": ("qz", [], "Z one Z\nZz two Z\nthree Z qz\nqz four\n"),
    "a regular expression": ("q.", [REGEX], "Z one Z\nZz two Z\nthree Z qz\nqz four\n"),
    "a line start": ("^q", [REGEX], "Zz one qz\nZzz two qz\nthree qz qz\nqz four\n"),
    "whole words": ("qz", [WHOLE_WORDS], "Z one Z\nqzz two Z\nthree Z qz\nqz four\n"),
}


@pytest.mark.parametrize("asking", [False, True], ids=["at once", "asking"])
@pytest.mark.parametrize("name", sorted(CHANGES))
def test_change_all_changes_nothing_below_the_cursor(tmp_path, name, asking):
    find, options, want = CHANGES[name]
    with EditSession(str(tmp_path), TEXT) as s:
        for key in AT_THE_THIRD_LINE:
            s.send([key])
        _replace(s, find, "Z", *(options if asking else options + [PROMPT]))
        s.send([CHANGE_ALL])
        _yes_to_all(s)
        assert s.send([ENTER]).win.disk().decode() == want


def test_change_all_back_is_one_undo(tmp_path):
    with EditSession(str(tmp_path), TEXT) as s:
        for key in AT_THE_THIRD_LINE:
            s.send([key])
        stood = s.last.win.cursor
        _replace(s, "qz", "Z", PROMPT)
        s.send([CHANGE_ALL])
        s.send([ENTER])
        undone = s.send([UNDO], replay="undo").win
        assert (undone.disk().decode(), undone.cursor) == (TEXT, stood)
        assert s.send([REDO], replay="redo").win.disk().decode() == CHANGES["plain"][2]


def test_a_selection_does_not_move_where_it_begins(tmp_path):
    """The block over "two" is no scope of Back from Cursor: the cursor behind it is where it begins."""
    keys = [DOWN] + [RIGHT] * len("qzz ") + [SHIFT_RIGHT] * len("two")
    with EditSession(str(tmp_path), TEXT) as s:
        for key in keys:
            s.send([key])
        _replace(s, "qz", "Z", PROMPT)
        s.send([CHANGE_ALL])
        assert s.send([ENTER]).win.disk().decode() == "Z one Z\nZz two qz\nthree qz qz\nqz four\n"


@pytest.mark.parametrize("steps", [0, 1, 2, 8, 9])
def test_ok_replaces_the_one_find_goes_to(tmp_path, steps):
    """At each place of the second line, with occurrences above, at and below it."""
    keys = [DOWN] + [RIGHT] * steps
    (tmp_path / "find").mkdir()
    (tmp_path / "replace").mkdir()
    with EditSession(str(tmp_path / "find"), TEXT) as s:
        for key in keys + ["\033s", "f"] + list("qz") + [BACKWARD, ENTER]:
            s.send([key])
        row, col = s.last.win.cursor
    lines = TEXT.split("\n")
    assert lines[row][col:col + 2] == "qz", "Find found nothing"
    lines[row] = lines[row][:col] + "Z" + lines[row][col + 2:]
    with EditSession(str(tmp_path / "replace"), TEXT) as s:
        for key in keys:
            s.send([key])
        _replace(s, "qz", "Z", PROMPT)
        s.send([ENTER])
        assert s.send([ENTER]).win.disk().decode() == "\n".join(lines)
