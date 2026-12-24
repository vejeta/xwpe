"""Letters of a line that wraps, copied, moved or pasted: they are letters on however many rows they stand, so the line they go
into keeps its breakpoint, as in a window that does not wrap.  At the start of a line they were taken for lines, and the
breakpoint of the line there was gone."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
TEXT = "top\nalpha beta gamma delta epsilon zeta eta theta\nint x;\nend\n"
WITH_BREAKPOINT = (1, 2)            # the lines
LETTERS = [(3, 25), (0, 25), (15, 30)]      # of line 1; at 20 columns each stands on two rows or more
PLACES = [(0, 0), (1, 0), (2, 0), (2, 2), (3, 0)]       # line and letter


def _to(s, line, letter):
    w = s.send(keymap.keys_for(STYLE, "file_start")).win
    row = 0
    while line > 0:
        line -= w.lines[row][0] == "H"
        row += 1
    return s.send(keymap.keys_for(STYLE, "down") * row + keymap.keys_for(STYLE, "home")
                  + keymap.keys_for(STYLE, "right") * letter).win


def _state(w):
    """(the text, the lines with a breakpoint)."""
    starts = [y for y in range(len(w.lines)) if y == 0 or w.lines[y - 1][0] == "H"]
    return (b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines), [starts.index(y) for y in sorted(w.brp)])


def _done(folder, columns, keys, letters, place):
    folder.mkdir()
    with EditSession(str(folder), TEXT, filename="t.c", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        for line in WITH_BREAKPOINT:
            _to(s, line, 0)
            s.send(keymap.BREAKPOINT_KEYS[STYLE])
        for letter, end in zip(letters, ("block_begin", "block_end")):
            _to(s, 1, letter)
            s.send(keymap.keys_for(STYLE, end))
        before = _state(_to(s, *place))
        for key in keys:
            w = s.send(keymap.keys_for(STYLE, key)).win
        done = _state(w)
        undone = _state(s.send(keymap.keys_for(STYLE, "undo")).win) if done != before else before
        assert undone == before, "one Undo gives text and breakpoints back"
        return done


# @scenario SC-edit-model-26
@pytest.mark.parametrize("place", PLACES, ids=["%d-%d" % p for p in PLACES])
@pytest.mark.parametrize("letters", LETTERS, ids=["%d-%d" % p for p in LETTERS])
@pytest.mark.parametrize("keys", [["block_copy"], ["block_move"], ["edit_copy", "edit_paste"]], ids=["copy", "move", "paste"])
def test_letters_that_wrap_go_into_a_line_that_keeps_its_breakpoint(tmp_path, keys, letters, place):
    narrow = _done(tmp_path / "narrow", 20, keys, letters, place)
    assert narrow == _done(tmp_path / "wide", 250, keys, letters, place)
    assert len(narrow[1]) == len(WITH_BREAKPOINT), "both breakpoints are there"
