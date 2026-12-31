"""Change All in a line of many rows does its work once for the line.

A line longer than Max. Columns is several rows.  Changing its occurrences
one at a time rewraps every row below each of them, so the time grew with
the square of the line.  The rows here count what a change costs by the
records its one Ctrl-U holds, and hold the result to what the user is owed:
the text, the rows the file reader makes of it, the breakpoint, the marker
and the block on their text, one Ctrl-U and one Ctrl-R, and Esc.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_change_all_long_line.py
"""
import os
import re

import pytest

from edit_model.oracle import CTRL_PGDN, EditSession

ENTER = "\r"
RIGHT, DOWN = "\033OC", "\033OB"
SHIFT_RIGHT = "\033[1;2C"
UNDO, REDO = "\x15", "\x12"
CHANGE_ALL, NO_PROMPT, NEW_TEXT = "\033a", "\033p", "\033n"
REGEX, WHOLE_WORDS, BACKWARD, GLOBAL = "\033r", "\033w", "\033b", "\033g"
BREAK_HERE, MARKER_ONE = ["\x07", "b"], ["\x0b", "1"]
TO_THE_END = [CTRL_PGDN]    # the end of the text: Back from Cursor begins at the cursor

WIDTH = 20
XWPERC = "[General]\nMaxColumn : %d\n" % WIDTH
ONE_LINE = "qz alpha beta gamma é中 " * 30 + "\nqz last\n"

# name: (text, keys before the dialog, find, replacement, options, expected text)
CHANGES = {
    "longer": (ONE_LINE, [], "qz", "XYZW", [], ONE_LINE.replace("qz", "XYZW")),
    "shorter": (ONE_LINE, [], "alpha", "a", [], ONE_LINE.replace("alpha", "a")),
    "the same length": (ONE_LINE, [], "qz", "QZ", [], ONE_LINE.replace("qz", "QZ")),
    "emptied": (ONE_LINE, [], "beta ", "", [], ONE_LINE.replace("beta ", "")),
    "holds what was found": (ONE_LINE, [], "qz", "qzqz", [], ONE_LINE.replace("qz", "qzqz")),
    "two byte characters": (ONE_LINE, [], "é", "ééé", [], ONE_LINE.replace("é", "ééé")),
    "a regular expression": (ONE_LINE, [], "q.", "Q Q", [REGEX], ONE_LINE.replace("qz", "Q Q")),
    "whole words": (ONE_LINE, [], "beta", "B", [WHOLE_WORDS], ONE_LINE.replace("beta", "B")),
    "back from the end": (ONE_LINE, TO_THE_END,"qz", "XYZW", [BACKWARD], ONE_LINE.replace("qz", "XYZW")),
    "a line with no blank": ("qzab" * 80 + "\n", [], "qz", "XYZ", [GLOBAL], "XYZab" * 80 + "\n"),
    "cut in two by a wrap": (ONE_LINE, [], "beta gamma", "BG", [], ONE_LINE.replace("beta gamma", "BG")),
    "cut in two, searching back": (ONE_LINE, TO_THE_END,"beta gamma", "gamma beta gamma", [BACKWARD],
                                   ONE_LINE.replace("beta gamma", "gamma beta gamma")),
    "no word begins at a wrap": ("abcde" * 30 + "\n", [], r"\ba", "A", [REGEX], "A" + ("abcde" * 30)[1:] + "\n"),
    "a row that grows into many":("aaaaaaaaaa\n", [], "a", "b cdefg ", [], "b cdefg " * 10 + "\n"),
}


def change_all(s, find, new, options):
    """Fill the Replace dialog, press Change All and close its box."""
    s.send(["\033s"])
    s.send(["r"])
    for key in list(find) + [NEW_TEXT] + list(new) + options + [NO_PROMPT]:
        s.send([key])
    s.send([CHANGE_ALL])
    return s.send([ENTER]).win


def at(lines, y, x):
    """(row, column) as the byte of the file it stands before."""
    return sum(len(data) + (end == "H") for end, data in lines[:y]) + x


def places(win):
    """What must stay on its text: the cursor, the block, the breakpoints and marker 1."""
    lines = win.lines
    return {"cursor": at(lines, *win.cursor), "begin": at(lines, *win.mb),
            "end": at(lines, *win.me), "breakpoints": [at(lines, y, 0) for y in win.brp],
            "marker": at(lines, win.pt[1][1], win.pt[1][0])}


def rows_of_the_file(tmp_path, data):
    """The rows the editor makes of @data when it opens it."""
    where = tmp_path / "reopened"
    where.mkdir()
    with EditSession(str(where), data, xwperc=XWPERC) as s:
        return s.send([RIGHT]).win.lines


@pytest.mark.parametrize("name", sorted(CHANGES))
def test_a_long_line_is_changed_once(tmp_path, name):
    text, keys, find, new, options, want = CHANGES[name]
    with EditSession(str(tmp_path), text, xwperc=XWPERC) as s:
        for key in keys:
            s.send([key])
        before = s.last.win.lines
        win = change_all(s, find, new, options)
        assert win.disk() == want.encode(), "every occurrence, and nothing else"
        changed_lines = sum(1 for old, now in zip(text.split("\n"), want.split("\n")) if old != now)
        assert len(win.recs_ud) <= changed_lines, \
            "one record a changed line, not one an occurrence: %d" % len(win.recs_ud)
        assert win.lines == rows_of_the_file(tmp_path, win.disk()), "the rows the reader makes"
        after = (win.lines, win.cursor)
        assert s.send([UNDO], replay="undo").win.lines == before, "one Ctrl-U gives the rows back"
        redone = s.send([REDO], replay="redo").win
        assert (redone.lines, redone.cursor) == after, "one Ctrl-R gives them again"


@pytest.mark.parametrize("scope", [GLOBAL, BACKWARD], ids=["forward", "back"])
def test_the_marks_stay_on_their_text(tmp_path, scope):
    # no occurrence on the first row: searching back, the marks stay above the rows rewritten
    text = "one two three four five six qz seven qz eight qz nine\n"
    # the breakpoint on the line, marker 1 on "two", the block over "three"
    keys = BREAK_HERE + [RIGHT] * text.index("two") + MARKER_ONE
    keys += [RIGHT] * len("two ") + [SHIFT_RIGHT] * len("three")
    keys += TO_THE_END if scope == BACKWARD else []
    want = text.replace("qz", "longer")
    with EditSession(str(tmp_path), text, xwperc=XWPERC) as s:
        for key in keys:
            s.send([key])
        stood = places(s.last.win)
        win = change_all(s, "qz", "longer", [scope])
        left = places(win)
        assert win.disk() == want.encode()
        assert left["marker"] == want.index("two"), left
        assert (left["begin"], left["end"]) == (want.index("three"), want.index("three") + 5), left
        assert left["breakpoints"] == [0], left
        assert places(s.send([UNDO], replay="undo").win) == stood, "Ctrl-U puts everything back"
        assert places(s.send([REDO], replay="redo").win) == left, "Ctrl-R leaves what was left"


def test_the_block_is_whole_after_redo_and_undo(tmp_path):
    text = "one two three four five six seven eight nine ten\nqz\n"
    keys = [DOWN] + [RIGHT] * 2
    with EditSession(str(tmp_path), text, xwperc=XWPERC) as s:
        for key in [SHIFT_RIGHT] * 8 + keys:
            s.send([key])
        stood = places(s.last.win)
        win = change_all(s, "^", "X", [REGEX, GLOBAL])
        left = places(win)
        assert places(s.send([UNDO], replay="undo").win) == stood
        assert places(s.send([REDO], replay="redo").win) == left
        assert places(s.send([UNDO], replay="undo").win) == stood


QUESTION = "Replace this occurrence"
ASKS_AT_MOST = 40

# At once, the hits are those of the line as it stood, from its start to its end.
# Asking, going back takes those same hits; going forward each search reads the text the user sees by then.
# name: (line, find, replacement, options, the line at once, the line asking)
ONE_ROW_OR_MANY = {
    "back, the longest match": ("abc ddddddddd ac", "a.*c", "x", [REGEX, BACKWARD],
                                "x", "x"),
    "back, a run of blanks": ("ab  cc ddddd ddd", " +", "-", [REGEX, BACKWARD],
                              "ab-cc-ddddd-ddd", "ab-cc-ddddd-ddd"),
    "back, a run of letters": ("xaaay ddddd ddd", "a+", "b", [REGEX, BACKWARD],
                               "xby ddddd ddd", "xby ddddd ddd"),
    "where a word begins": ("ddddd abab dddd", r"\bab", "", [REGEX, GLOBAL],
                            "ddddd ab dddd", "ddddd  dddd"),
    "whole words next to each other": ("ddddd a     a dddd", " ", "x", [WHOLE_WORDS, GLOBAL],
                                       "ddddd a xxx a dddd", "ddddd a x x a dddd"),
}


def change_all_asking(s, find, new, options):
    """Fill the Replace dialog, say yes to every question and close the report."""
    s.send(["\033s"])
    s.send(["r"])
    for key in list(find) + [NEW_TEXT] + list(new) + options:
        s.send([key])
    s.send([CHANGE_ALL])
    for _ in range(ASKS_AT_MOST):
        if not any(QUESTION in row for row in s.last.screen.values()):
            break
        s.send(["y"])
    return s.send([ENTER]).win


def changed(tmp_path, name, width, asking):
    line, find, new, options, _at_once, _asking = ONE_ROW_OR_MANY[name]
    where = tmp_path / ("%d%s" % (width, "asking" if asking else ""))
    where.mkdir()
    with EditSession(str(where), line + "\n", xwperc="[General]\nMaxColumn : %d\n" % width) as s:
        for key in TO_THE_END if BACKWARD in options else []:
            s.send([key])
        run = change_all_asking if asking else change_all
        return run(s, find, new, options).disk().decode()


@pytest.mark.parametrize("asking", [False, True], ids=["at once", "asking"])
@pytest.mark.parametrize("name", sorted(ONE_ROW_OR_MANY))
def test_the_width_of_the_window_never_decides_the_result(tmp_path, name, asking):
    want = ONE_ROW_OR_MANY[name][5 if asking else 4]
    wide = changed(tmp_path, name, 60, asking)
    narrow = changed(tmp_path, name, 8, asking)
    assert narrow == wide, "8 columns: %r, wide: %r" % (narrow, wide)
    assert wide == want + "\n", repr(wide)


def test_the_selected_text_ends_the_change_inside_a_line(tmp_path):
    text = "qz one " * 20 + "\n"
    with EditSession(str(tmp_path), text, xwperc=XWPERC) as s:
        for key in [SHIFT_RIGHT] * 40:
            s.send([key])
        win = change_all(s, "qz", "Z", ["\033s"])
        assert win.disk() == (text[:40].replace("qz", "Z") + text[40:]).encode()


@pytest.mark.parametrize("count, seen, gone", [(15, "row 0 ", None), (90, "row 89 ", "row 0 ")],
                         ids=["a file that fits the window", "a file that does not"])
def test_the_text_moves_only_when_the_last_change_is_out_of_sight(tmp_path, count, seen, gone):
    """A short file stays where he was reading it; in a long one the last change comes into view."""
    text = "".join("row %d qz\n" % n for n in range(count))
    with EditSession(str(tmp_path), text) as s:
        change_all(s, "qz", "Z", [])
        shown = "\n".join(s.display())
        assert seen in shown, shown
        assert "row %d Z" % (count - 1) in shown, shown
        assert gone is None or gone not in shown, shown
