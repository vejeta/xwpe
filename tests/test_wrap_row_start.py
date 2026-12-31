"""Changing the first cells of a row that a long line continues on.

Whatever takes a letter from the start of such a row, the row above is filled again: the rows are those the file
reader makes of the text.  One Undo gives back the text, the rows and the cursor; one Redo the changed ones.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import (BACKSPACE, DELETE, DOWN, ENTER, HOME, INSERT, RIGHT, SHIFT_DEL,  # noqa: E402
                               EditSession, ctrl)
from test_edit_model_wrap_keys import ESC_CTRL_A, SHIFT_RIGHT, WIDE, _rows, _rows_of_text, _text  # noqa: E402

# A wide letter starts the second row, at 8 columns: without it "h" fits on the first.
EMOJI = "abcdefg\U0001f600hijklmnopq\n"
CJK = "abcdefg\u4e2dhijklmnopq\n"
ACCENT = "abcdefg\u20ac\u0301hijklmnopq\n"
# A tab starts the second row: without it the word behind it fits on the first.
TAB_ROW = "abcd \tef ghijkl\n"
# The second row starts a word too long for the room the first has left.
LONG_WORD = "aaaa bbbbbbbb c dd\n"
WORDS = "aa bbbb cccc dddd eeee ffff\n"


def _block_delete():
    return [ctrl("k"), "b", RIGHT, ctrl("k"), "k", ctrl("k"), "y"]


# (name, text, width, letters Right over in the wide window, (rows Down, letters Right over) in the narrow one, keys)
CASES = [
    ("delete_an_emoji", EMOJI, 8, 7, (1, 0), [DELETE]),
    ("delete_a_wide_letter", CJK, 8, 7, (1, 0), [DELETE]),
    ("delete_a_letter_with_its_accent", ACCENT, 7, 7, (1, 0), [DELETE]),
    ("overwrite_an_emoji", EMOJI, 8, 7, (1, 0), [INSERT, "Z"]),
    ("overwrite_a_letter_with_its_accent", ACCENT, 7, 7, (1, 0), [INSERT, "Z"]),
    ("backspace_from_the_rows_start", EMOJI, 8, 7, (1, 0), [BACKSPACE]),
    ("cut_an_emoji", EMOJI, 8, 7, (1, 0), [SHIFT_RIGHT, SHIFT_DEL]),
    ("delete_a_marked_block", EMOJI, 8, 7, (1, 0), _block_delete()),
    ("delete_a_tab", TAB_ROW, 8, 5, (1, 0), [DELETE]),
    ("delete_a_word", LONG_WORD, 10, 5, (1, 0), [ctrl("t")]),
    ("delete_the_word_to_the_left", LONG_WORD, 10, 5, (1, 0), [ctrl("o"), "t"]),
    ("delete_to_the_end_of_the_row", LONG_WORD, 10, 5, (1, 0), [ctrl("z")]),
]

# Two lines, each with a word at the start of its second row that a shorter one brings up.
TWO = "aa bbbb cccc dddd\naa bbbb cccc dddd\n"
TWO_AFTER = "aa bbbb c dddd\naa bbbb c dddd\n"
ONE_AFTER = "aa bbbb c dddd\naa bbbb cccc dddd\n"
ALT_A, ALT_G, ALT_P = keymap.alt("a"), keymap.alt("g"), keymap.alt("p")
# The Replace dialog, filled: "cccc" to "c", the whole file.
ASK = keymap.REPLACE_PRELUDE + list("cccc") + [keymap.alt("n"), "c", ALT_G]
# Where one Redo leaves the cursor after Ok replaced one occurrence: behind the replacement, as in a window that
# wraps nothing.  None: where the command left it.
BEHIND_THE_ONE = (0, 9)
# (name, keys to each point the user reads the screen at and the text that stands there, the cursor after Redo)
REPLACES = [
    ("change_all", [(ASK + [ALT_P, ALT_A], TWO_AFTER)], None),
    ("change_all_asking", [(ASK + [ALT_A], TWO), (["y"], ONE_AFTER), (["y"], TWO_AFTER)], None),
    ("one_occurrence_asking", [(ASK + ["\r"], TWO), (["y"], ONE_AFTER)], BEHIND_THE_ONE),
    ("one_occurrence", [(ASK + [ALT_P, "\r"], ONE_AFTER)], BEHIND_THE_ONE),
]


def _session(folder, text, width):
    folder.mkdir()
    rc = "[General]\nMaxColumn : %d\n" % width
    return EditSession(str(folder), text, filename="t.txt", xwperc=rc)


def _wide_text(folder, text, wide_steps, keys):
    with _session(folder, text, WIDE) as s:
        s.send([ESC_CTRL_A])
        for k in [RIGHT] * (wide_steps or 0):
            s.send([k])
        for k in keys:
            got = s.send([k]).win
    return _text(_rows(got))


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name,text,width,wide_steps,narrow,keys", CASES, ids=[c[0] for c in CASES])
def test_the_first_cells_of_a_continued_row_change_and_the_rows_are_filled_again(
        tmp_path, name, text, width, wide_steps, narrow, keys):
    want_text = _wide_text(tmp_path / "wide", text, wide_steps, keys)
    want_rows = _rows_of_text(tmp_path / "reader", want_text, width)
    downs, rights = narrow
    with _session(tmp_path / "got", text, width) as s:
        s.send([ESC_CTRL_A])
        go = [DOWN] * downs + [HOME] + [RIGHT] * rights
        before = s.send(go).win
        for k in keys:
            got = s.send([k]).win
        assert _text(_rows(got)) == want_text
        assert _rows(got) == want_rows, "the rows after the keys, and those of the file reader"
        steps = got.ud
        back = got
        for _ in range(steps):
            back = s.send([ctrl("u")]).win
        assert _rows(back) == _rows(before), "Undo gives back the rows"
        for _ in range(steps):
            back = s.send([ctrl("r")]).win
        assert _rows(back) == want_rows, "Redo gives the changed rows"


# Change All of a regular expression that matches nothing: (name, width, text, what it looks for, whole file).
NOTHING = [
    ("letters_that_wrap", 8, "aaaaaaaaaaaaaaaaaaaa\n", "z*"),
    ("words_that_wrap", 8, "aaaa bbbb cccc dddd\n", "b*"),
    ("end_of_line", 8, "aaaa bbbb cccc dddd\nee\n", "$"),
    ("a_replacement_that_ends_a_row", 9, "a \u4e2dab b \u4e2d\u00e9\u00e9\u00e9\u4e2d\u00e9ab\n", "b*"),
]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name,narrow,text,find", NOTHING, ids=[r[0] for r in NOTHING])
def test_an_empty_match_is_replaced_once_where_a_row_ends(tmp_path, name, narrow, text, find):
    """The end of a row that goes on and the start of the row below are one place: Change All goes there once."""
    keys = keymap.REPLACE_PRELUDE + list(find) + [keymap.alt("n"), "Q", ALT_G, keymap.alt("r"), ALT_P, ALT_A, ENTER]
    seen = []
    for width in (narrow, 120):
        with _session(tmp_path / str(width), text, width) as s:
            for k in keys:
                got = s.send([k]).win
            seen.append(_text(_rows(got)))
    assert seen[0] == seen[1]
    assert b"Q" in seen[1] and b"QQ" not in seen[1]


def test_the_rows_behind_the_report_are_drawn_filled(tmp_path):
    """What the user sees behind the box, not only what the text holds: every row of it is on the screen."""
    with _session(tmp_path / "got", TWO, 12) as s:
        s.send([ESC_CTRL_A])
        for k in ASK + [ALT_P, ALT_A]:
            got = s.send([k]).win
        drawn = s.display()
    top = next(i for i, line in enumerate(drawn) if "aa bbbb" in line)
    for at, (_end, data) in enumerate(got.lines[:2]):      # the report's box stands over the rows below
        assert drawn[top + at][1:-1].split("...")[0].rstrip() == data.decode().rstrip(), (at, drawn[top:top + 2])


def test_change_all_of_the_line_ends_asks_once_for_each_line(tmp_path):
    """The rows are filled between two questions, and the search still goes on from the replacement."""
    text = "x aa x cccc aacccc c aa \u00e9aa\naacccc\n"
    keys = keymap.REPLACE_PRELUDE + ["$", keymap.alt("n")] + list("QQQQ") + [ALT_G, keymap.alt("r"), ALT_A, "y", "y"]
    with _session(tmp_path / "got", text, 8) as s:
        for k in keys:
            got = s.send([k]).win
        assert _text(_rows(got)).decode() == text.replace("\n", "QQQQ\n")
        got = s.send([ENTER]).win            # the report: no third question stands
        assert _text(_rows(s.send(["Z"]).win)).decode().count("Z") == 1


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name,points,redone_at", REPLACES, ids=[r[0] for r in REPLACES])
def test_replace_shows_filled_rows_behind_each_of_its_boxes(tmp_path, name, points, redone_at):
    """The question about the next occurrence and the report stand over the text: its rows are filled by then."""
    with _session(tmp_path / "got", TWO, 12) as s:
        before = s.send([ESC_CTRL_A]).win
        for at, (keys, text) in enumerate(points):
            for k in keys:
                got = s.send([k]).win
            assert _text(_rows(got)) == text.encode(), "point %d" % at
            assert _rows(got) == _rows_of_text(tmp_path / ("reader%d" % at), text.encode(), 12), "point %d" % at
        left = s.send([ENTER]).win
        assert _rows(left) == _rows(got)
        assert _rows(s.send([ctrl("u")]).win) == _rows(before), "one Undo gives back every row"
        back = s.send([ctrl("r")]).win
        assert (_rows(back), back.cursor) == (_rows(left), redone_at or left.cursor), "one Redo, and the cursor"
