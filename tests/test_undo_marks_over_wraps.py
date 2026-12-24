"""Undo marks the text it brings back and Redo marks only text it puts in, on however many rows the text stands: the cursor
and the block are on the same letters in a window of 12 columns as in one of 250, after the key, Undo, Redo and Undo."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
WORDS = "alpha beta    gamma delta\nend\n"       # rows of 12: "alpha beta  ", "  gamma ", "delta"
EQUAL = "a" * 31 + "\nend\n"
CASES = [
    # a letter that came up from the row below is not text that Redo put in
    (WORDS, "delete", None, 10), (WORDS, "backspace", None, 12), (EQUAL, "delete", None, 9), (EQUAL, "backspace", None, 12),
    # text deleted from several rows comes back marked
    (WORDS, "delete_word", None, 6), (WORDS, "delete_word", None, 20), (WORDS, "delete_word_left", None, 13),
    (WORDS, "kill_to_eol", None, 4),
    # the line break Redo puts in is marked, whatever rows its two lines fill
    (WORDS, "enter", None, 4), (WORDS, "enter", None, 12), (EQUAL, "enter", None, 24),
    (WORDS, "type", b"x", 11),
]


def _places(w):
    """(the text, the cursor, the block or None), the places as bytes of the text."""
    starts, off = [], 0
    for end, data in w.lines:
        starts.append(off)
        off += len(data) + (end == "H")
    cursor, begin, last = (starts[y] + x for y, x in (w.cursor, w.mb, w.me))
    return (b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines), cursor, (begin, last) if begin != last else None)


def _after_each_key(folder, columns, text, key, arg, x):
    folder.mkdir()
    with EditSession(str(folder), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        s.send(keymap.keys_for(STYLE, "right") * x)
        return [_places(s.send(keymap.keys_for(STYLE, *k)).win)
                for k in ((key, arg), ("undo", None), ("redo", None), ("undo", None))]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,key,arg,x", CASES, ids=["%s-%d-%s" % (k, x, "words" if t == WORDS else "equal")
                                                       for t, k, _a, x in CASES])
def test_the_block_after_undo_and_redo_is_on_the_same_letters_when_the_line_wraps(tmp_path, text, key, arg, x):
    narrow = _after_each_key(tmp_path / "narrow", 12, text, key, arg, x)
    assert narrow == _after_each_key(tmp_path / "wide", 250, text, key, arg, x)
    assert narrow[1][0] == text.encode(), "Undo gives the text back"
