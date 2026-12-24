"""A key that shortens or deletes the first bytes of a wrapped row leaves the rows a file reader makes of the text.

The text a key leaves is the text the same keys leave in a window too wide to wrap anything; the rows are the rows
the file reader makes of that text.  Neither is read from the result of the key it checks.
"""
import pytest

pytest.importorskip("pyte")

from edit_model.oracle import BACKSPACE, DELETE, DOWN, HOME, INSERT, RIGHT, EditSession, ctrl  # noqa: E402
from wpe_driver import incoherence  # noqa: E402

WIDE = 500
SHIFT_RIGHT = "\033[1;2C"
ESC_CTRL_A = "\033" + ctrl("a")

EURO = "abcdefg\u20acopqrstuvwxyz\n"
EURO_H = "abcdefg\u20achijkl mnop\n"
WORDS = "aa bbbb cccc dddd eeee ffff\n"

# (name, text, width, letters Right over in the wide window, (rows Down, letters Right over) in the narrow one, keys)
CASES = [
    ("delete_the_wide_letter", EURO, 8, 7, (1, 0), [DELETE]),
    ("overwrite_the_wide_letter", EURO_H, 8, 7, (1, 0), [INSERT, "Z"]),
    ("overwrite_the_wide_letter_before_a_long_word", EURO, 8, 7, (1, 0), [INSERT, "Z"]),
    ("select_and_type_over_the_wide_letter", EURO_H, 8, 7, (1, 0), [SHIFT_RIGHT, "Z"]),
    ("select_and_delete_the_wide_letter", EURO, 8, 7, (1, 0), [SHIFT_RIGHT, DELETE]),
    ("backspace_on_the_blank_before_a_word", WORDS, 10, 8, (1, 0), [BACKSPACE]),
    ("delete_the_blank_before_a_word", WORDS, 10, 7, (0, 7), [DELETE]),
    ("backspace_in_the_first_word_of_a_row", WORDS, 12, 9, (1, 1), [BACKSPACE]),
    ("delete_in_the_first_word_of_a_row", WORDS, 12, 8, (1, 0), [DELETE]),
]


def _rows(win):
    return [(e, bytes(d)) for e, d in win.lines]


def _text(rows):
    return b"".join(d + (b"\n" if e == "H" else b"") for e, d in rows)


def _run(folder, text, width, moves, keys):
    folder.mkdir()
    rc = "[General]\nMaxColumn : %d\n" % width
    with EditSession(str(folder), text, filename="t.txt", xwperc=rc) as s:
        s.send([ESC_CTRL_A])
        for k in moves:
            s.send([k])
        for k in keys:
            got = s.send([k]).win
    return _rows(got)


def _rows_of_text(folder, text, width):
    folder.mkdir()
    rc = "[General]\nMaxColumn : %d\n" % width
    with EditSession(str(folder), text.decode("utf-8"), filename="t.txt", xwperc=rc) as s:
        return _rows(s.last.win)


# The cases that do not hold yet: the row above is not filled, and a word that a key made longer is not
# moved down.  The pass that mends them takes the marker off (strict: a pass that mends one is not silent).
OPEN = ("delete_the_wide_letter", "overwrite_the_wide_letter", "overwrite_the_wide_letter_before_a_long_word",
        "backspace_on_the_blank_before_a_word", "delete_the_blank_before_a_word",
        "backspace_in_the_first_word_of_a_row", "delete_in_the_first_word_of_a_row")


def _param(case):
    marks = [incoherence("the rows after the key are not the rows of the text typed wide", strict=True)] \
        if case[0] in OPEN else []
    return pytest.param(*case, marks=marks, id=case[0])


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name,text,width,wide_steps,narrow,keys", [_param(c) for c in CASES])
def test_the_rows_a_key_leaves_are_those_of_the_text_typed_in_a_window_that_does_not_wrap(
        tmp_path, name, text, width, wide_steps, narrow, keys):
    wide = _run(tmp_path / "wide", text, WIDE, [RIGHT] * wide_steps, keys)
    want_text = _text(wide)
    want_rows = _rows_of_text(tmp_path / "reader", want_text, width)
    downs, rights = narrow
    got = _run(tmp_path / "got", text, width, [DOWN] * downs + ([HOME] if downs else []) + [RIGHT] * rights, keys)
    assert _text(got) == want_text, "the text after the keys: %r, typed in a wide window: %r" % (_text(got), want_text)
    assert got == want_rows, "the rows after the keys %r, the rows of the text typed wide %r" % (got, want_rows)
