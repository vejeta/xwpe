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
