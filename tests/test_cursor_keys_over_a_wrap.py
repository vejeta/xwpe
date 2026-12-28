"""The same presses of Left, Right and the word keys go as far in a line that wraps as in one that does not.

The end of a row that goes on in the row below and the start of that row are
one place of the text.  The keys that go along the text stop there once, so the
number of presses, and what Shift marks with them, does not depend on Max.
Columns.  End still goes to the end of the row.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

# Words with a sign and a letter past ASCII behind them, a word and a run of signs wider than the narrow windows,
# and a word that the wrap cuts at its dash.
LINE = ("aaa, bb " + " ".join("w%02d-é" % i for i in range(20)) + " " + "long" * 45 + " x " + "-" * 130 + " y "
        + " ".join("re-use%d" % i for i in range(12)))
TEXT = "one\n" + LINE + "\nlast line\n"
STYLE = keymap.STYLE_OLD


def _bytes_before(w, place):
    """How many bytes of the text stand before @place, a line break as one."""
    y, x = place
    return sum(len(data) + (end == "H") for end, data in w.lines[:y]) + x


def _session(tmp_path, columns):
    return EditSession(str(tmp_path), TEXT, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns)


def _press(s, name, times):
    w = None
    for _ in range(times):
        w = s.send(keymap.keys_for(STYLE, name)).win
    return w


PARAGRAPH = "a ab ab abc abcdef ab abcd a abcdef a a abc abcde abc"
MARKED = 29         # its first three rows in 12 columns
MARK = "file_start block_begin down down down home block_end".split()
INTO = "XYZQ-rst uvw"
COPIED = len(PARAGRAPH + "\n\nX") + MARKED
MOVED = len(PARAGRAPH + "\n\nX")          # what left the paragraph stands behind the X now
# name, the key that takes the block, the keys that put it behind the X, the bytes in front of the cursor then
LANDINGS = [
    ("copy", [], "block_copy", COPIED),
    ("copy-redone", [], "block_copy undo redo", COPIED),
    ("move", [], "block_move", MOVED),
    ("move-redone", [], "block_move undo redo", MOVED),
    ("copy-then-its-end", [], "block_copy file_start block_goto_end", COPIED),
    ("move-then-its-end", [], "block_move file_start block_goto_end", MOVED),
    ("paste", ["edit_copy"], "edit_paste", COPIED),
    ("paste-redone", ["edit_copy"], "edit_paste undo redo", COPIED),
]


@pytest.mark.parametrize("take,put,behind", [row[1:] for row in LANDINGS], ids=[row[0] for row in LANDINGS])
def test_a_block_that_ends_at_a_wrap_leaves_the_cursor_on_the_row_below(tmp_path, take, put, behind):
    """Whole wrapped rows, put inside another line, can end where a row of that line ends: the cursor stands at the
    start of the row below, and not behind the last character of the row above."""
    text = PARAGRAPH + "\n\n" + INTO + "\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : 12\n") as s:
        for name in MARK + take:
            w = _press(s, name, 1)
        down = [data.startswith(b"XYZ") for _end, data in w.lines].index(True) - w.cursor[0]
        for name in ["down"] * down + ["home", "right"] + put.split():
            w = _press(s, name, 1)
        y, x = w.cursor
        assert x == 0 and w.lines[y - 1][0] == "S", (w.cursor, w.lines)
        assert _bytes_before(w, w.cursor) == behind


@pytest.mark.parametrize("put", ["block_copy", "block_copy undo redo"], ids=["copy", "copy-redone"])
def test_a_block_that_was_marked_to_the_end_of_a_row_leaves_the_cursor_on_that_row(tmp_path, put):
    """Marked with End, the block ends on its row, and so does its copy: the cursor stands behind the copied letters,
    where End left it in the text they came from."""
    with EditSession(str(tmp_path), PARAGRAPH + "\n\n" + INTO + "\n", filename="t.txt",
                     xwperc="[General]\nMaxColumn : 12\n") as s:
        for name in "file_start block_begin end block_end".split():
            w = _press(s, name, 1)
        down = [data.startswith(b"XYZ") for _end, data in w.lines].index(True) - w.cursor[0]
        for name in ["down"] * down + ["home"] + put.split():
            w = _press(s, name, 1)
        y, x = w.cursor
        assert x == len(w.lines[y][1]) and w.lines[y] == ("S", PARAGRAPH[:x].encode()), (w.cursor, w.lines)


@pytest.mark.parametrize("keys", ["help_end", "help_end undo redo"], ids=["pressed", "redone"])
def test_the_help_page_mark_goes_in_at_the_start_of_the_line_and_not_of_the_row(tmp_path, keys):
    """Ctrl-O E from a row that a line goes on in puts the end-of-page mark in front of the whole line."""
    seen = []
    for columns in (8, 250):
        folder = tmp_path / str(columns)
        folder.mkdir()
        with EditSession(str(folder), "aaaa bbbb cccc\nend\n", filename="t.txt",
                         xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
            w = _press(s, "right", 7)
            for name in keys.split():
                w = _press(s, name, 1)
            seen.append((b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines), _bytes_before(w, w.cursor)))
    assert seen[0] == seen[1]


@pytest.mark.parametrize("columns", [40, 120, 2000])
def test_each_press_of_right_and_left_goes_over_one_character(tmp_path, columns):
    chars = len(LINE)
    with _session(tmp_path, columns) as s:
        _press(s, "file_start", 1)
        start = _bytes_before(_press(s, "down", 1), (1, 0))
        for n in range(1, chars + 1):
            w = _press(s, "right", 1)
            assert _bytes_before(w, w.cursor) == start + len(LINE[:n].encode()), n
        for n in range(chars - 1, -1, -1):
            w = _press(s, "left", 1)
            assert _bytes_before(w, w.cursor) == start + len(LINE[:n].encode()), n


@pytest.mark.parametrize("columns", [40, 120, 2000])
def test_shift_right_and_left_mark_one_character_a_press(tmp_path, columns):
    with _session(tmp_path, columns) as s:
        _press(s, "file_start", 1)
        _press(s, "down", 1)
        w = _press(s, "shift_right", 150)
        assert _bytes_before(w, w.me) - _bytes_before(w, w.mb) == len(LINE[:150].encode())
        w = _press(s, "shift_left", 100)
        assert _bytes_before(w, w.me) - _bytes_before(w, w.mb) == len(LINE[:50].encode())


def _word_stops(s, name, times):
    stops = []
    for _ in range(times):
        w = _press(s, name, 1)
        stops.append(_bytes_before(w, w.cursor))
    return stops


def test_the_word_keys_stop_at_the_same_places_at_every_width(tmp_path):
    seen = {}
    for columns in (40, 120, 2000):
        folder = tmp_path / str(columns)
        folder.mkdir()
        with _session(folder, columns) as s:
            _press(s, "file_start", 1)
            _press(s, "down", 1)
            seen[columns] = (_word_stops(s, "word_right", 60), _word_stops(s, "word_left", 60))
    assert seen[40] == seen[2000]
    assert seen[120] == seen[2000]


def test_a_press_from_the_end_of_a_wrapped_row_goes_over_the_first_character_below(tmp_path):
    """End puts the cursor at the end of the row, right in front of the first character of the row below: Right goes
    over that one, and Shift-Right takes it into the block that Shift-End marked."""
    with _session(tmp_path, 40) as s:
        _press(s, "file_start", 1)
        _press(s, "down", 1)
        w = _press(s, "end", 1)
        row = w.lines[1][1]
        over = len(LINE[len(row.decode())].encode())
        assert w.lines[1][0] == "S" and w.cursor == (1, len(row))
        assert _press(s, "right", 1).cursor == (2, over)
        assert _press(s, "left", 1).cursor == (2, 0)
        _press(s, "up", 1)
        _press(s, "home", 1)
        _press(s, "shift_end", 1)
        w = _press(s, "shift_right", 1)
        assert _bytes_before(w, w.me) - _bytes_before(w, w.mb) == len(row) + over


def _stops_of(tmp_path, columns, text, name, times, before):
    folder = tmp_path / ("%s-%d" % (name, columns))
    folder.mkdir()
    with EditSession(str(folder), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        for key in before:
            _press(s, key, 1)
        return _word_stops(s, name, times)


@pytest.mark.parametrize("columns", [40, 2000])
def test_a_wrap_behind_a_letter_with_an_accent_of_its_own_ends_no_word(tmp_path, columns):
    """A row ends on a letter with a combining accent, whose last byte is no letter: the word goes on below, and the
    word keys stop only at the starts of the words, at bytes 4, 186 and 190."""
    text = "one " + "e\u0301" * 60 + "x two three\n"
    assert _stops_of(tmp_path, columns, text, "word_right", 3, ["file_start"]) == [4, 186, 190]
    assert _stops_of(tmp_path, columns, text, "word_left", 3, ["file_start"] + ["word_right"] * 3) == [186, 4, 0]


def test_ctrl_right_from_the_end_of_a_wrapped_row_inside_a_word_goes_on_to_the_next_word(tmp_path):
    text = "one " + "z" * 100 + " two\n"
    assert _stops_of(tmp_path, 40, text, "word_right", 1, ["file_start", "down", "end"]) == [105]


@pytest.mark.parametrize("letters", [1, 2, 3, 4])
def test_ctrl_left_from_inside_a_word_goes_to_its_start(tmp_path, letters):
    before = ["file_start"] + ["right"] * (6 + letters)
    assert _stops_of(tmp_path, 120, "alpha beta gamma\n", "word_left", 2, before) == [6, 0]
