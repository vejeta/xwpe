"""A word is a word in any script.  Every key that knows one (Ctrl-Right, Ctrl-Left, Ctrl-Del, Ctrl-T, Ctrl-Backspace,
Ctrl-O T, Mark Word, the field of a dialog) and Whole Words of Find read the same letters: the letters and digits of any
script and `_`, no punctuation, no sign and no blank."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

RC = "[General]\nOptions2 : 2201\nKeysNotice : 1\nMaxColumn : %d\n"       # the Modern keys
WIDE, NARROW = 250, 12
CTRL_D = "\x04"
# name: the text, and the words it is made of
TEXTS = {
    "spanish": ("casa ñu perro año", ["casa", "ñu", "perro", "año"]),
    "german": ("Grüße an alle Öfen", ["Grüße", "an", "alle", "Öfen"]),
    "french": ("où est été là", ["où", "est", "été", "là"]),
    "russian": ("дом и сад", ["дом", "и", "сад"]),
    "japanese": ("日本語 の 本", ["日本語", "の", "本"]),
    "mixed": ("be 語 seven", ["be", "語", "seven"]),
    "punctuation": ("dijo: «qué», y — calló… “ñam”", ["dijo", "qué", "y", "calló", "ñam"]),
    "wide-blanks": ("本\u3000語\u00a0ñu", ["本", "語", "ñu"]),
    "accents-of-their-own": ("cafe\u0301 man\u0303ana", ["cafe\u0301", "man\u0303ana"]),
    "ascii": ("foo_1 (bar) + baz", ["foo_1", "bar", "baz"]),
}


def _offsets(name):
    """The byte each word of the text starts at."""
    text, words = TEXTS[name]
    raw, out, at = text.encode(), [], 0
    for word in words:
        at = raw.index(word.encode(), at)
        out.append(at)
        at += len(word.encode())
    return out


def _press(s, *names):
    w = None
    for name in names:
        w = s.send(keymap.keys_for(keymap.STYLE_MODERN, name)).win
    return w


def _text(w):
    return b"".join(d for _e, d in w.lines)


def _flat(w, place):
    """The byte of the text of one line @place is."""
    return len(b"".join(d for _e, d in w.lines[:place[0]])) + place[1]


def _open(tmp_path, text, width=WIDE, **more):
    return EditSession(str(tmp_path), text + "\n", filename="t.txt", xwperc=RC % width, **more)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("width", [WIDE, NARROW])
@pytest.mark.parametrize("name", sorted(TEXTS))
def test_the_word_keys_stop_at_the_start_of_every_word(tmp_path, name, width):
    text, starts = TEXTS[name][0], _offsets(name)
    with _open(tmp_path, text, width) as s:
        _press(s, "file_start")
        stops = [_flat(w, w.cursor) for w in (_press(s, "word_right") for _ in starts)]
        assert stops == starts[1:] + [len(text.encode())]
        _press(s, "file_end")
        stops = [_flat(w, w.cursor) for w in (_press(s, "word_left") for _ in starts)]
        assert stops == starts[::-1]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("width", [WIDE, NARROW])
@pytest.mark.parametrize("name", sorted(TEXTS))
def test_one_key_deletes_one_word_and_what_is_behind_it(tmp_path, name, width):
    text, starts = TEXTS[name][0], _offsets(name)
    raw = text.encode()
    with _open(tmp_path, text, width) as s:
        _press(s, "file_start")
        for at in starts[1:]:
            assert _text(_press(s, "delete_word")) == raw[at:]
        assert _text(_press(s, *["undo"] * (len(starts) - 1))) == raw
        _press(s, "file_end")
        for at in starts[::-1]:
            assert _text(_press(s, "delete_word_left")) == raw[:at]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("width", [WIDE, NARROW])
@pytest.mark.parametrize("name", sorted(TEXTS))
def test_mark_word_marks_the_whole_word(tmp_path, name, width):
    text, words = TEXTS[name]
    raw = text.encode()
    with _open(tmp_path, text, width) as s:
        _press(s, "file_start")
        for n, word in enumerate(words):
            if n:
                _press(s, "word_right")
            w = s.send([CTRL_D]).win
            assert raw[_flat(w, w.mb):_flat(w, w.me)].decode() == word, (w.mb, w.me)


FIRST_TEXT_ROW, FIRST_TEXT_COLUMN = 3, 2       # as a terminal counts them: from 1, under the bar and the frame


def _click(s, row, column):
    at = "%d;%d" % (FIRST_TEXT_COLUMN + column, FIRST_TEXT_ROW + row)
    return s.send(["\x1b[<0;%sM" % at, "\x1b[<0;%sm" % at]).win


# @scenario SC-edit-model-26
def test_a_second_click_selects_the_word_and_a_third_the_line(tmp_path):
    text = "casa ñu perro"
    with _open(tmp_path, text) as s:
        w = _click(s, 0, 6)
        assert w.cursor == (0, len("casa ñ".encode())), w.cursor
        w = _click(s, 0, 6)
        assert text.encode()[w.mb[1]:w.me[1]].decode() == "ñu", (w.mb, w.me)
        w = _click(s, 0, 6)
        assert (w.mb, w.me) == ((0, 0), (0, len(text.encode()))), (w.mb, w.me)


# @scenario SC-edit-model-26
def test_a_word_over_two_rows_is_clicked_as_one(tmp_path):
    """Max. Columns 12: a word of twenty letters stands on two rows; the click is on the second."""
    word = "ñandúñandúñandúñandú"
    with _open(tmp_path, "a " + word + " b", NARROW) as s:
        rows = _press(s, "file_start").lines
        row = next(y for y, (_e, d) in enumerate(rows) if b"b" in d)
        _click(s, row, 1)
        w = _click(s, row, 1)
        assert w.mb[0] < w.me[0], (w.mb, w.me)
        assert _text(w)[_flat(w, w.mb):_flat(w, w.me)].decode() == word
        w = _click(s, row, 1)
        assert (_flat(w, w.mb), _flat(w, w.me)) == (0, len(_text(w))), (w.mb, w.me)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("locale", ["C", "en_US.UTF-8", "C.UTF-8"])
def test_a_letter_is_one_in_every_locale(tmp_path, locale):
    with _open(tmp_path, "casa ñu дом 語", env_extra={"LC_ALL": locale}) as s:
        _press(s, "file_start")
        assert [_text(_press(s, "delete_word")).decode() for _ in range(3)] == ["ñu дом 語", "дом 語", "語"]


# @scenario SC-edit-model-26
def test_a_letter_of_a_latin_1_file_is_a_letter(tmp_path):
    with EditSession(str(tmp_path), "casa \xf1u a\xf1o \xabqu\xe9\xbb y".encode("latin-1"), filename="t.txt", xwperc=RC % WIDE) as s:
        _press(s, "file_start")
        got = [_text(_press(s, "delete_word")).decode("latin-1") for _ in range(4)]
        assert got == ["\xf1u a\xf1o \xabqu\xe9\xbb y", "a\xf1o \xabqu\xe9\xbb y", "qu\xe9\xbb y", "y"]
