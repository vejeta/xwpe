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


def _after_keys(folder, columns, text, before, keys):
    """The places after each of @keys, pressed behind @before."""
    folder.mkdir()
    with EditSession(str(folder), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        for k in before:
            s.send(keymap.keys_for(STYLE, *k))
        return [_places(s.send(keymap.keys_for(STYLE, *k)).win) for k in keys]


def _after_each_key(folder, columns, text, key, arg, x):
    return _after_keys(folder, columns, text, [("right", None)] * x,
                       [(key, arg), ("undo", None), ("redo", None), ("undo", None)])


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,key,arg,x", CASES, ids=["%s-%d-%s" % (k, x, "words" if t == WORDS else "equal")
                                                       for t, k, _a, x in CASES])
def test_the_block_after_undo_and_redo_is_on_the_same_letters_when_the_line_wraps(tmp_path, text, key, arg, x):
    narrow = _after_each_key(tmp_path / "narrow", 12, text, key, arg, x)
    assert narrow == _after_each_key(tmp_path / "wide", 250, text, key, arg, x)
    assert narrow[1][0] == text.encode(), "Undo gives the text back"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("columns", [12, 250])
@pytest.mark.parametrize("second", ["delete", "delete_word", "kill_to_eol"])
def test_the_mark_of_an_earlier_redo_ends_and_is_no_block_later(tmp_path, second, columns):
    """The letter the first Redo marked stayed marked after the second, which brought no text, and then for good: a Ctrl-K Y
    much later deleted it."""
    first, last, below = _after_keys(tmp_path / "w", columns, WORDS,
                                     [("right", None)] * 3 + [("type", b"x"), (second, None), ("undo", None), ("undo", None)],
                                     [("redo", None), ("redo", None), ("down", None)])
    assert first[2] == (3, 4), "the letter that came back is marked"
    assert last[2] is None and below[2] is None


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,x,take", [(EQUAL, 12, "backspace"), ("alpha beta gamma delta epsilon\nend\n", 11, "delete_word_left")],
                         ids=["backspace", "word-left"])
def test_move_block_at_the_end_of_an_undo_mark_at_a_wrap_is_no_move(tmp_path, text, x, take):
    """The mark ends where the cursor stands, at the end of a wrapped row and at the start of the next.  The move onto its own
    end made a step, and the Undo of that left the mark for good."""
    before = [("right", None)] * x + [(take, None), ("undo", None)]
    keys = [("block_move", None), ("undo", None), ("file_end", None)]
    narrow = _after_keys(tmp_path / "narrow", 12, text, before, keys)
    assert narrow == _after_keys(tmp_path / "wide", 250, text, before, keys)
    assert narrow[2][2] is None, "nothing is marked when the cursor has gone"


# @scenario SC-edit-model-28
def test_a_last_line_pasted_at_the_end_pushes_a_marker_there_on_when_it_wraps(tmp_path):
    """The marker went behind a line that fits one row and in front of one that wraps."""
    seen = []
    for columns in (12, 250):
        folder = tmp_path / str(columns)
        folder.mkdir()
        with EditSession(str(folder), "ab\n\nalpha beta gamma", filename="t.txt",
                         xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
            for key in ("file_end", "block_line", "edit_cut", "file_end"):
                s.send(keymap.keys_for(STYLE, key))
            s.send(keymap.keys_for(STYLE, "marker_set", 3))
            for key in ("edit_paste", "undo", "redo"):
                w = s.send(keymap.keys_for(STYLE, key)).win
                x, y = w.pt[3]
                seen.append((columns, key, len(w.lines) - 1 - y, w.lines[y][1][x:]))
    assert [(k, up, rest) for _c, k, up, rest in seen] == [("edit_paste", 0, b""), ("undo", 0, b""), ("redo", 0, b"")] * 2


# @scenario SC-edit-model-26
@pytest.mark.parametrize("take", ["edit_cut", "block_delete"])
def test_undo_of_a_cut_of_an_undo_mark_gives_a_mark_back_and_no_block(tmp_path, take):
    """The letter Redo brought back is only marked by the editor.  Cut and brought back by Undo it is that again, and it is
    not marked any more once the cursor has gone; it stayed a block, and a Ctrl-K Y much later deleted it."""
    back, away = _after_keys(tmp_path / "w", 250, WORDS,
                             [("right", None), ("type", b"x"), ("undo", None), ("redo", None), (take, None)],
                             [("undo", None), ("file_end", None)])
    assert back[2] == (1, 2) and away[2] is None


# @scenario SC-edit-model-26
def test_enter_at_the_end_of_an_undo_mark_at_a_wrap_ends_the_mark(tmp_path):
    """The letter Redo brought back ends where the line wraps.  After Enter there nothing is marked, now or later."""
    before = [("right", None)] * 11 + [("type", b"a"), ("undo", None), ("redo", None)]
    keys = [("enter", None), ("down", None)]
    narrow = _after_keys(tmp_path / "narrow", 12, EQUAL, before, keys)
    assert narrow[0][2] is None and narrow[1][2] is None
    assert narrow[0] == _after_keys(tmp_path / "wide", 250, EQUAL, before, keys)[0]


# @scenario SC-edit-model-26
def test_a_block_ctrl_k_b_left_open_at_a_wrap_is_still_open_after_enter(tmp_path):
    before = [("right", None)] * 12 + [("block_begin", None), ("enter", None)] + [("right", None)] * 2
    narrow = _after_keys(tmp_path / "narrow", 12, EQUAL, before, [("block_end", None)])
    assert narrow == _after_keys(tmp_path / "wide", 250, EQUAL, before, [("block_end", None)])
    assert narrow[0][2] == (12, 15)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("begin,end,at_end",[(9, 12, True), (0, 12, True), (12, 14, False)])
def test_enter_at_an_end_of_the_block_that_stands_at_a_wrap(tmp_path, begin, end, at_end):
    """The break falls on the side of the block it falls on in a line on one row."""
    before = ([("right", None)] * begin + [("block_begin", None)] + [("right", None)] * (end - begin) + [("block_end", None)]
              + [("left", None)] * (0 if at_end else end - begin))
    keys = [("enter", None), ("undo", None), ("redo", None)]
    narrow = _after_keys(tmp_path / "narrow", 12, EQUAL, before, keys)
    assert narrow == _after_keys(tmp_path / "wide", 250, EQUAL, before, keys)
    assert narrow[0][2] == ((begin, end) if at_end else (begin, end + 1))
