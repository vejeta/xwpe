"""A key that shortens or deletes the first bytes of a wrapped row leaves the rows a file reader makes of the text.

The text a key leaves is the text the same keys leave in a window too wide to wrap anything; the rows are the rows
the file reader makes of that text.  Neither is read from the result of the key it checks.
"""
import os

import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import BACKSPACE, DELETE, DOWN, HOME, INSERT, RIGHT, EditSession, ctrl  # noqa: E402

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


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name,text,width,wide_steps,narrow,keys", CASES, ids=[c[0] for c in CASES])
def test_the_rows_a_key_leaves_are_those_of_the_text_typed_in_a_window_that_does_not_wrap(
        tmp_path, name, text, width, wide_steps, narrow, keys):
    wide = _run(tmp_path / "wide", text, WIDE, [RIGHT] * wide_steps, keys)
    want_text = _text(wide)
    want_rows = _rows_of_text(tmp_path / "reader", want_text, width)
    downs, rights = narrow
    got = _run(tmp_path / "got", text, width, [DOWN] * downs + ([HOME] if downs else []) + [RIGHT] * rights, keys)
    assert _text(got) == want_text, "the text after the keys: %r, typed in a wide window: %r" % (_text(got), want_text)
    assert got == want_rows, "the rows after the keys %r, the rows of the text typed wide %r" % (got, want_rows)


PASTE = "\x1b[200~%s\x1b[201~"
LINE = "the quick brown fox jumps over the lazy dog and \u4e2d\u6587 then it goes home to sleep"


def _paste(s, text):
    """Paste into the terminal, then two keys that change nothing: the rows are filled behind the last pasted byte."""
    os.write(s.master_fd, (PASTE % text).encode())
    s.read_quiet(0.3, 0.1)
    s.keys_sent = s.reader.dumps[-1].seq
    s.reader.dumps = []
    return s.send([INSERT, INSERT]).win


# @scenario SC-edit-model-26
@pytest.mark.parametrize("at", [0, 10, 14, 19, 33, 52])
@pytest.mark.parametrize("paste", ["pasted ", "one two\rthree four ", "some words to fill rows " * 4, "y" * 23],
                         ids=["a-word", "a-break", "long", "no-blank"])
def test_a_paste_into_the_terminal_fills_its_rows_once_in_its_one_step(tmp_path, paste, at):
    rc = "[General]\nMaxColumn : 20\n"
    with EditSession(str(tmp_path), LINE + "\nend\n", filename="t.txt", xwperc=rc) as s:
        w = s.send([RIGHT] * at).win if at else s.last.win
        before, cursor = _rows(w), w.cursor
        w = _paste(s, paste)
        after, left = _rows(w), w.cursor
        assert w.ud == 1, "one Undo step"
        w = s.send([ctrl("u")]).win
        assert (_rows(w), w.cursor) == (before, cursor)
        w = s.send([ctrl("r")]).win
        assert (_rows(w), w.cursor) == (after, left)
    text = _text(after)
    assert text == (LINE[:at] + paste.replace("\r", "\n") + LINE[at:] + "\nend\n").encode()
    assert after == _rows_of_text(tmp_path / "reader", text, 20)


AT_THE_WRAP = "alpha beta gamma delta epsilon zeta eta \u4e2d\u6587 iota kappa lambda mu nu xi omicron\nend\n"
# From the end of a row that goes on: what the keys do to the text a window of 2,000 columns shows, at the same byte.
ROW_END_KEYS = [("delete", ["delete"]), ("delete-twice", ["delete", "delete"]),
                ("overwrite", ["insert_toggle", "type", "type"]),
                ("blank-then-delete", ["blank", "delete"]), ("letter-then-delete", ["type", "delete"])]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("style", [keymap.STYLE_OLD, keymap.STYLE_MODERN], ids=["old", "modern"])
@pytest.mark.parametrize("from_below", [False, True], ids=["row-end", "next-row-start"])
@pytest.mark.parametrize("name,keys", ROW_END_KEYS, ids=[k[0] for k in ROW_END_KEYS])
def test_the_end_of_a_wrapped_row_is_the_start_of_the_next_for_the_keys_that_take_a_letter(
        tmp_path, name, keys, from_below, style):
    """The cursor at the end of the first row, or at the start of the second: Delete takes the letter behind it and an
    overwriting letter replaces it, whichever row the letter stands on, also when the key before moved the wrap."""
    sent = [k for name in keys
            for k in ([" "] if name == "blank" else keymap.keys_for(style, name, b"Q" if name == "type" else None))]
    texts = []
    for width in (30, WIDE):
        folder = tmp_path / str(width)
        folder.mkdir()
        rc = (keymap.xwperc_for(style) or "[General]\n") + "MaxColumn : %d\n" % width
        with EditSession(str(folder), AT_THE_WRAP, filename="t.txt", xwperc=rc) as s:
            before = len(s.last.win.lines[0][1]) if width == 30 else before
            go = [RIGHT] * before if width == WIDE else [DOWN, HOME] if from_below else keymap.keys_for(style, "end", None)
            s.send(go)
            texts.append(_text(_rows(s.send(sent).win)))
    assert texts[0] == texts[1]
    assert texts[0] != AT_THE_WRAP.encode()


# @scenario SC-edit-model-26
@pytest.mark.parametrize("style", [keymap.STYLE_OLD, keymap.STYLE_MODERN], ids=["old", "modern"])
@pytest.mark.parametrize("rows,right", [(0, 0), (0, 6), (0, None), (1, 0), (1, 9), (2, 3), (2, None)])
def test_delete_to_the_end_of_the_line_goes_over_the_wraps(tmp_path, rows, right, style):
    """From any row of a line that wraps, its end or its middle, the rest of the line goes and its break stays; one Undo
    gives it back with the cursor where it was."""
    rc = (keymap.xwperc_for(style) or "[General]\n") + "MaxColumn : 30\n"
    with EditSession(str(tmp_path), AT_THE_WRAP, filename="t.txt", xwperc=rc) as s:
        first = s.last.win
        length = len(first.lines[rows][1])
        go = [DOWN] * rows + [HOME] + ([RIGHT] * right if right is not None else keymap.keys_for(style, "end", None))
        before = s.send(go).win
        at = sum(len(d) for _e, d in first.lines[:rows]) + (length if right is None else right)
        line = AT_THE_WRAP.split("\n")[0].encode()
        assert at < len(line) or right is None
        w = s.send(keymap.keys_for(style, "kill_to_eol", None)).win
        assert _text(_rows(w)) == line[:at] + b"\nend\n"
        if at < len(line):
            assert w.ud == 1, "one Undo step"
            w = s.send(keymap.keys_for(style, "undo", None)).win
            assert (_rows(w), w.cursor) == (_rows(before), before.cursor)
        else:
            assert w.ud == 0, "nothing to delete"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("at,letters", [(3, 4), (20, 10), (22, 1), (24, 40), (0, 70)])
def test_tab_over_a_selection_inside_one_line_replaces_it_wherever_the_line_wraps(tmp_path, at, letters):
    """Selection mode: inside one line a Tab is typed over the selection, on one row of the window or over several."""
    texts = []
    for width in (30, WIDE):
        folder = tmp_path / str(width)
        folder.mkdir()
        rc = "[General]\nOptions2 : 1048\nMaxColumn : %d\n" % width
        with EditSession(str(folder), AT_THE_WRAP, filename="t.txt", xwperc=rc) as s:
            before = s.send([RIGHT] * at + [SHIFT_RIGHT] * letters).win
            w = s.send(["\t"]).win
            texts.append(_text(_rows(w)))
            assert w.ud == 1
            assert _rows(s.send([ctrl("u")]).win) == _rows(before)
    line = AT_THE_WRAP.split("\n")[0]
    assert texts[1] == (line[:at] + "\t" + line[at + letters:] + "\nend\n").encode()
    assert texts[0] == texts[1]


SHIFT_DOWN = "\033[1;2B"
TWO_LINES = "a bbbbbb ccccc\n" * 2 + "end\n"
# A key whose rows go into its own record, and keys that change two lines, so that their step is opened again.
SETTLED = [("backspace", WORDS, [DOWN, HOME], "backspace"),
           ("comment", TWO_LINES, [SHIFT_DOWN] * 4, "comment_toggle"),
           ("indent", TWO_LINES, [SHIFT_DOWN] * 4, "block_indent")]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name,text,moves,command", SETTLED, ids=[c[0] for c in SETTLED])
def test_a_key_with_no_memory_to_fill_its_rows_is_made_all_the_same(tmp_path, name, text, moves, command):
    """Memory is refused at every allocation of the settle in turn.  The key's text is there, with or without its rows
    filled; one Undo gives back the text, the rows and the cursor of before; and a letter typed next is a step of its
    own."""
    style = keymap.STYLE_MODERN
    rc = keymap.xwperc_for(style) + "MaxColumn : 10\n"
    undo = keymap.keys_for(style, "undo", None)
    seen = set()
    want = None
    for n in [0] + list(range(1, 40)):
        folder = tmp_path / ("n%d" % n)
        folder.mkdir()
        trace = folder / "ui.trace"
        env = {"XWPE_UI_TRACE": str(trace)}
        if n:
            env["XWPE_TEST_FAULT"] = "settle:%d" % n
        with EditSession(str(folder), text, filename="t.py", xwperc=rc, env_extra=env) as s:
            before = s.send(moves).win
            w = s.send(keymap.keys_for(style, command, None)).win
            made = _rows(w)
            want = want or made
            assert _text(made) == _text(want), "refused at allocation %d the text is another" % n
            seen.add(made == want)
            steps = w.ud
            assert s.send([HOME, "x"]).win.ud == steps + 1, "the letter behind a settle refused at %d is not a step" % n
            s.send(undo)
            assert _rows(s.last.win) == made, "Undo of the letter took more than the letter, refused at %d" % n
            w = s.send(undo).win
            assert (_rows(w), w.cursor) == (_rows(before), before.cursor), "refused at allocation %d" % n
        assert "buffer depth leak" not in trace.read_text(), "refused at allocation %d a step was left open" % n
        if n and made == want:
            break
    else:
        pytest.fail("the rows were never filled")
    assert seen == {True, False}, "no refusal reached the settle"
