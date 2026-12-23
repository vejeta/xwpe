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
            s.send(_keys("undo"), replay="undo")
            assert _saved(s) == before, "Undo gave another file"
            s.send(_keys("redo"), replay="redo")
            assert _saved(s) == after, "Redo gave another file"
