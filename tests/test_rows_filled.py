"""After Return, a move, a copy or a paste inside a wrapped paragraph its rows are the ones the file has when it is opened
again: no row ends early in the middle of it, and no empty row shows that is not in the file.

What is expected is the same text written to a file and opened by the editor, never a prediction.  One Undo gives back
the rows, the cursor and the block as they were before the key, one Redo as the key left them.
"""
import random

import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
WORDS = "the quick brown fox jumps over a lazy dog and then it goes home to sleep for some hours".split()
LETTERS = "\u6f22"          # three bytes, no blank between them
CTRL_K, CTRL_O = "\x0b", "\x0f"


def _paragraph(seed, words=60):
    rnd = random.Random(seed)
    return " ".join(rnd.choice(WORDS) for _ in range(words))


def _open(folder, text, columns, name="t.txt", options=""):
    folder.mkdir(exist_ok=True)
    return EditSession(str(folder), text, filename=name, xwperc="[General]\nMaxColumn : %d\n%s" % (columns, options))


def _press(s, *names):
    w = None
    for name in names:
        w = s.send(keymap.keys_for(STYLE, name)).win
    return w


def _go(s, y, x):
    return _press(s, "file_start", *["down"] * y + ["right"] * x)


def _text(w):
    return b"".join(data + (b"\n" if end == "H" else b"") for end, data in w.lines)


def _byte(w, place):
    """The byte of the text at @place: the end of a wrapped row is the start of the next."""
    y, x = place
    return sum(len(data) + (end == "H") for end, data in w.lines[:y]) + x


def _opened_again(tmp_path, w, columns, name="t.txt"):
    with _open(tmp_path / "again", _text(w).decode(), columns, name) as s:
        return _press(s, "file_start").lines


def _view(w):
    return w.lines, w.cursor, w.mb, w.me, w.brp


def _undo_and_redo(s, before, done):
    """One Undo is all of it, one Redo too, and again: nothing is left behind by either."""
    for _ in range(2):
        assert _view(_press(s, "undo"))[0] == before.lines, "the rows after Undo"
        redone = _press(s, "redo")
        assert (redone.lines, redone.cursor, redone.brp) == (done.lines, done.cursor, done.brp), "Redo"
    undone = _press(s, "undo")
    assert (undone.lines, undone.brp, undone.ud) == (before.lines, before.brp, before.ud), "one step"
    return undone


@pytest.mark.parametrize("columns", [40, 60, 118])
@pytest.mark.parametrize("seed", range(6))
def test_return_in_the_middle_of_a_wrapped_row(tmp_path, seed, columns):
    """At a random place of the paragraph's rows.  The cursor stands on the same character, at the start of its line."""
    rnd = random.Random(seed)
    with _open(tmp_path / "s", "first\n" + _paragraph(seed) + "\nlast\n", columns) as s:
        start = _go(s, rnd.randrange(1, 3), rnd.randrange(1, 35))
        at = _byte(start, start.cursor)
        done = _press(s, "enter")
        assert done.lines == _opened_again(tmp_path, done, columns)
        assert _byte(done, done.cursor) == at + 1 and done.cursor[1] == 0
        assert _undo_and_redo(s, start, done).cursor == start.cursor


@pytest.mark.parametrize("key", ["home", "end"])
def test_return_where_the_line_wraps_shows_no_empty_row(tmp_path, key):
    """The end of a wrapped row and the start of the next are one place: the break goes in there and the text below is a
    line of its own, on the rows it stood on."""
    with _open(tmp_path / "s", _paragraph(3) + "\nlast\n", 40) as s:
        _go(s, 1, 5)
        start = _press(s, "home") if key == "home" else _press(s, "up", "end")
        done = _press(s, "enter")
        assert len(done.lines) == len(start.lines) and b"" not in [d for _e, d in done.lines]
        assert done.lines == _opened_again(tmp_path, done, 40) and done.cursor == (1, 0)
        assert _undo_and_redo(s, start, done).cursor == start.cursor


def test_the_first_half_of_a_word_goes_up_when_it_fits(tmp_path):
    """Return inside the first word of a wrapped row: what stays of the word has room on the row above."""
    with _open(tmp_path / "s", "aaaa bbbbbbbb\nlast\n", 10) as s:
        assert _press(s, "file_start").lines[:2] == [("S", b"aaaa "), ("H", b"bbbbbbbb")]
        _go(s, 1, 3)
        done = _press(s, "enter")
        assert done.lines[:2] == [("H", b"aaaa bbb"), ("H", b"bbbbb")] and done.cursor == (1, 0)


def test_return_with_auto_indent_and_over_a_selection(tmp_path):
    """The blanks auto-indent puts in take room of the new line's first row; Return over a selection fills the rows too."""
    line = "    " + _paragraph(5)
    with _open(tmp_path / "indent", "x\n" + line + "\nlast\n", 60, "t.c") as s:
        start = _go(s, 2, 20)
        done = _press(s, "enter")
        assert done.lines[3][1].startswith(b"    ") and done.cursor == (3, 4)
        assert done.lines == _opened_again(tmp_path, done, 60, "t.c")
        _undo_and_redo(s, start, done)
    with _open(tmp_path / "selection", "x\n" + line + "\nlast\n", 60, options="Options2 : 1048\n") as s:
        _go(s, 2, 10)
        start = _press(s, *["shift_right"] * 12)
        done = _press(s, "enter")
        assert len(_text(done)) == len(_text(start)) - 11
        assert done.lines == _opened_again(tmp_path, done, 60)
        undone = _undo_and_redo(s, start, done)
        assert (undone.mb, undone.me) == (start.mb, start.me)


def _mark_and_drop(s, begin, end, drop, command):
    _go(s, *begin)
    _press(s, "block_begin")
    _go(s, *end)
    _press(s, "block_end")
    start = _go(s, *drop)
    return start, _press(s, command)


@pytest.mark.parametrize("command", ["block_move", "block_copy"])
@pytest.mark.parametrize("begin,end,drop", [
    ((1, 7), (1, 25), (4, 11)), ((4, 7), (4, 25), (1, 11)), ((1, 7), (2, 25), (4, 11)), ((3, 7), (5, 2), (1, 11)),
    ((2, 0), (3, 0), (5, 9)), ((1, 5), (1, 30), (8, 12)), ((8, 5), (9, 12), (2, 3))],
    ids=["down", "up", "rows-down", "rows-up", "a-whole-row", "to-the-next-paragraph", "from-the-next-paragraph"])
@pytest.mark.parametrize("columns", [40, 60])
def test_a_block_moved_or_copied_inside_wrapped_text(tmp_path, columns, begin, end, drop, command):
    """The block is marked where it landed with the cursor behind it; a marker near the seam stays on its character."""
    text = "first\n" + _paragraph(11) + "\n" + _paragraph(12) + "\nlast\n"
    with _open(tmp_path / "s", text, columns) as s:
        marked = _go(s, drop[0], drop[1] + 4)
        letters = _text(marked)[_byte(marked, marked.cursor):][:9]
        s.send([CTRL_K, "1"])
        start, done = _mark_and_drop(s, begin, end, drop, command)
        moved = _text(start)[_byte(start, start.mb):_byte(start, start.me)]
        assert done.lines == _opened_again(tmp_path, done, columns)
        assert _text(done)[_byte(done, done.mb):_byte(done, done.me)] == moved and done.cursor == done.me
        undone = _undo_and_redo(s, start, done)
        assert (undone.mb, undone.me) == (start.mb, start.me)
        w = s.send([CTRL_O, "1"]).win
        assert _text(w)[_byte(w, w.cursor):][:9] == letters


@pytest.mark.parametrize("command", ["enter", "block_move"])
def test_a_breakpoint_near_the_rows_that_change_stays_on_its_line(tmp_path, command):
    """One on the wrapped line itself, one on the line below it."""
    text = "int a;\n" + _paragraph(7) + "\nint b;\nint c;\n"
    with _open(tmp_path / "s", text, 40, "t.c") as s:
        for line in ("int a;", "int b;"):
            w = _go(s, 0, 0)
            while bytes(w.lines[w.cursor[0]][1]).decode() != line:
                w = _press(s, "down")
            if line == "int a;":
                _press(s, "down")
            s.send(keymap.BREAKPOINT_KEYS[STYLE])
        first = _text(w).split(b"\n")[1][:10]

        def on_lines(win):
            return [win.lines[y][1][:10] for y in win.brp]

        if command == "enter":
            start = _go(s, 2, 12)
            done = _press(s, "enter")
        else:
            start, done = _mark_and_drop(s, (2, 3), (2, 20), (4, 6), "block_move")
        assert done.lines == _opened_again(tmp_path, done, 40)
        assert on_lines(start) == on_lines(done) == [first, b"int b;"]
        _undo_and_redo(s, start, done)


@pytest.mark.parametrize("command", ["edit_cut", "block_delete"])
@pytest.mark.parametrize("upto", ["all", "a-part"])
@pytest.mark.parametrize("columns", [40, 2000])
def test_a_line_whose_text_is_cut_keeps_its_breakpoint(tmp_path, columns, upto, command):
    """The line is there still, empty or with the rest of its text; its break was not in the block.  The program stops
    there, whether the window wraps the line or not."""
    line = "call(" + ", ".join("a%02d" % i for i in range(14)) + ");"
    with _open(tmp_path / "s", "int a;\n" + line + "\nint b;\n", columns, "t.c") as s:
        _press(s, "file_start", "down")
        s.send(keymap.BREAKPOINT_KEYS[STYLE])
        taken = len(line) if upto == "all" else 50
        start = _press(s, "block_begin", *["right"] * taken, "block_end")
        done = _press(s, command)
        assert _text(done).split(b"\n")[1] == line.encode()[taken:]
        assert done.brp == [1] and start.brp == [1]
        _undo_and_redo(s, start, done)


def test_one_letter_moved_in_two_hundred_rows_without_a_blank(tmp_path):
    """More rows than one splice takes in: also the row behind the last of those is full."""
    line = "x" * (5 * 40 + 3) + "y" + "x" * (195 * 40 - 4)
    with _open(tmp_path / "s", line + "\nlast\n", 40) as s:
        start, done = _mark_and_drop(s, (5, 3), (5, 4), (120, 7), "block_move")
        assert [len(d) for _e, d in done.lines[:200]] == [40] * 200
        assert _text(done).index(b"y") == 120 * 40 + 6
        assert done.lines == _opened_again(tmp_path, done, 40)
        _undo_and_redo(s, start, done)


def test_wide_letters_that_fit_together_come_onto_one_row(tmp_path):
    """Two rows up: a hard cut leaves room for a wide letter, so a very short row above can take all that is left."""
    with _open(tmp_path / "s", "- " + LETTERS * 39 + " and more words here\nlast\n", 80) as s:
        w = _press(s, "file_start")
        # Two cells and three bytes a letter: 78 cells of letters and a blank.
        assert [len(d) for _e, d in w.lines[:2]] == [2, 39 * 3 + 1]
        _start, done = _mark_and_drop(s, (1, 39), (2, 19), (3, 0), "block_move")
        assert done.lines == _opened_again(tmp_path, done, 80)
        assert len(done.lines[0][1]) == 2 + 39 * 3
