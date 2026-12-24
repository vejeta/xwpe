"""A block taken from a line that wraps and dropped behind itself on the line
it ends in: Undo gives back the file it had, byte for byte, and Redo the file
the move made.  Max. Columns 40, so the long line is three rows."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

RC = "[General]\nMaxColumn : 40\nTab : 8\n"
STY = keymap.STYLE_OLD
LONG = "w" * 85
PLAIN = "head\n" + LONG + "\nnext line here\nafter\n"
ACCENT = "head\n" + LONG + "\nnext\u00e9 line here\nafter\n"


def _keys(name):
    return keymap.keys_for(STY, name)


def _goto(s, row, col):
    for _ in range(12):
        s.send(_keys("up"))
    s.send(_keys("home"))
    for _ in range(row):
        s.send(_keys("down"))
    s.send(_keys("home"))
    for _ in range(col):
        s.send(_keys("right"))


def _saved(s):
    s.send(_keys("save"))
    return s.disk()


def _mark(s, begin, end):
    _goto(s, *begin)
    s.send(_keys("block_begin"))
    _goto(s, *end)
    s.send(_keys("block_end"))


CASES = [
    ("move", (2, 0), (4, 4), (4, 6), PLAIN),
    ("move", (1, 0), (4, 4), (4, 6), PLAIN),
    ("move", (2, 0), (4, 4), (4, 6), ACCENT),
    ("move", (2, 3), (4, 4), (2, 1), PLAIN),
    ("move", (1, 3), (4, 4), (1, 1), PLAIN),
    ("move", (2, 0), (4, 4), (2, 0), PLAIN),
    ("copy", (2, 0), (4, 4), (4, 6), PLAIN),
    ("copy", (1, 0), (4, 4), (4, 6), ACCENT),
]


# @scenario SC-edit-model-27
@pytest.mark.parametrize("what,begin,end,target,text", CASES)
def test_undo_and_redo_of_a_block_on_a_wrapped_line_keep_the_file(tmp_path, what, begin, end, target, text):
    """Undo of the move or copy writes the file as it was; Redo writes the
    file the move made, and the second Undo the first file again."""
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=RC) as s:
        before = _saved(s)
        _mark(s, begin, end)
        _goto(s, *target)
        s.send(_keys("block_" + what))
        after = _saved(s)
        for _ in range(2):
            s.send(_keys("undo"))
            assert _saved(s) == before, "Undo gave another file"
            s.send(_keys("redo"))
            assert _saved(s) == after, "Redo gave another file"


# Steps made one after the other: the second is recorded on the rows the first
# left, and an Undo that gave the bytes back in other rows sent the record of
# the step before it to the wrong text.
TWO_LINES = "aword (x)bc aone two three \tword \n\n"
WIDE = "one two three bc (x)a\u4e2d\u6587word one two three \u4e2d\u6587\n" \
       "abc \u4e2d\u6587word word bc aa\n\u00e9\nbc \u00e9(x)\n\n\n"
FOUR_ROWS = "ab\n" + "x" * 41 + "\ncde\nab\n"
THREE = "bc a\ncde(x)bc \t\tcde(x)aone two three word word word bc word cdecde" + "w" * 30 + \
        "(x)a\t\nbc a" + "w" * 30
SEVERAL = [
    (20, TWO_LINES, [("move", (0, 17), (1, 16), (2, 0)), ("move", (1, 0), (2, 5), (2, 8))]),
    (20, WIDE, [("move", (0, 17), (2, 12), (0, 6))]),
    (40, FOUR_ROWS, [("copy", (1, 14), (4, 0), (1, 4)), ("copy", (1, 8), (1, 21), (1, 0))]),
    (20, THREE, [("move", (3, 16), (6, 20), (7, 1)), ("move", (3, 0), (3, 15), (8, 0)),
                 ("move", (1, 9), (7, 20), (0, 4))]),
]


# @scenario SC-edit-model-27
@pytest.mark.parametrize("columns,text,steps", SEVERAL,
                         ids=["two-moves", "a-move-over-wide-letters", "two-copies", "three-moves"])
def test_undo_of_several_blocks_on_wrapped_lines_goes_back_file_by_file(tmp_path, columns, text, steps):
    """One to three moves or copies over lines that wrap: each Undo writes the
    file as it was before that step, each Redo the file after it, byte for
    byte, and a second round of Undos the same again."""
    rc = "[General]\nMaxColumn : %d\nTab : 8\n" % columns
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        files = [_saved(s)]
        for what, begin, end, target in steps:
            _mark(s, begin, end)
            _goto(s, *target)
            s.send(_keys("block_" + what))
            files.append(_saved(s))
            assert files[-1] != files[-2], "the %s changed nothing" % what
        for key, wanted in (("undo", files[-2::-1]), ("redo", files[1:]), ("undo", files[-2::-1])):
            for nth, want in enumerate(wanted, 1):
                s.send(_keys(key))
                assert _saved(s) == want, "%s number %d gave another file" % (key, nth)
