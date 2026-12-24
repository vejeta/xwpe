"""The keys that delete a word delete the same letters in a window that wraps the line as in one that does not.

Each is pressed at every place of two texts, at 40 columns and at 2000.  The text after the key, the byte the cursor is
on, and the text after one Undo and one Redo are compared: nothing here is a prediction, and nothing reads the rows.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

TEXTS = {
    # a word over three rows, one that ends at a wrap, signs at a wrap, a letter of three bytes
    "long-words": "ab " + "abcdefghij" * 9 + " " + "x" * 30 + " two--three " + "-" * 45 + " \u20ac" + "\u6f22" * 20 + "\nnext one\n",
    "a-sentence": "first\nthe quick brown fox jumps over the lazy dog and then it goes home to sleep, for some hours or so\nend\n",
}
MODERN_RC = "Options2 : 2201\nKeysNotice : 1\n"
# name -> (key style, keys): the bindings of the two actions (we_bindings.c)
KEYS = {
    "Ctrl-T": (keymap.STYLE_OLD, ["\x14"]),
    "Ctrl-Del": (keymap.STYLE_MODERN, ["\x1b[3;5~"]),
    "Ctrl-O-T": (keymap.STYLE_OLD, ["\x0f", "t"]),
    "Ctrl-Backspace": (keymap.STYLE_MODERN, ["\x1b[127;5u"]),
    "Alt-Backspace": (keymap.STYLE_MODERN, ["\x1b\x7f"]),
}


def _state(w):
    y, x = w.cursor
    text = b"".join(data + (b"\n" if end == "H" else b"") for end, data in w.lines)
    return text, sum(len(data) + (end == "H") for end, data in w.lines[:y]) + x


def _at_every_place(tmp_path, columns, name, text):
    """[(the state after the key, after Undo, after Redo)] for each place, all in one session: the Undo gives the text
    back for the next."""
    style, keys = KEYS[name]
    folder = tmp_path / str(columns)
    folder.mkdir()
    rc = "[General]\nMaxColumn : %d\n%s" % (columns, MODERN_RC if style == keymap.STYLE_MODERN else "")
    out = []
    with EditSession(str(folder), text, filename="t.txt", xwperc=rc) as s:
        w = s.send(keymap.keys_for(style, "file_start")).win
        start = _state(w)
        stops = [0]
        for c in text:
            stops.append(stops[-1] + len(c.encode()))
        for place in range(len(text)):
            if _state(w)[1] != stops[place]:        # the last key left the cursor elsewhere
                w = s.send(keymap.keys_for(style, "file_start")).win
                for _ in range(place):
                    w = s.send(keymap.keys_for(style, "right")).win
            assert _state(w) == (start[0], stops[place])
            w = s.send(keys).win
            done, changed = _state(w), w.ud
            if not changed:             # nothing to delete there: the cursor may have moved
                out.append((done, None, None))
            else:
                undone = _state(s.send(keymap.keys_for(style, "undo")).win)
                redone = _state(s.send(keymap.keys_for(style, "redo")).win)
                assert undone[0] == start[0], "one Undo gives the text back, at %d" % place
                assert redone == done, "one Redo, at %d" % place
                out.append((done, undone, redone))
                s.send(keymap.keys_for(style, "undo"))
            w = s.send(keymap.keys_for(style, "right")).win
    return out


@pytest.mark.parametrize("columns", [40, 2000])
@pytest.mark.parametrize("head,last", [("abc ", "def"), ("abc ", "def  "),
                                       ("the quick brown fox jumps over the lazy dog and then it goes ", "x" * 50)],
                         ids=["short", "blanks-behind", "wrapped"])
def test_ctrl_t_on_the_last_word_of_a_line_takes_its_break_along(tmp_path, columns, head, last):
    """The next line goes on where the word was, as at the end of a line.  The text is written out and not compared with
    another width, so that a change of all widths at once shows too."""
    text = head + last + "\nnext one\nend\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        s.send(keymap.keys_for(keymap.STYLE_OLD, "file_start"))
        for _ in range(len(head)):
            s.send(keymap.keys_for(keymap.STYLE_OLD, "right"))
        assert _state(s.send(["\x14"]).win) == ((head + "next one\nend\n").encode(), len(head))
        assert _state(s.send(["\x15"]).win)[0] == text.encode()


@pytest.mark.parametrize("columns", [40, 2000])
@pytest.mark.parametrize("last", ["end", "x" * 50], ids=["short", "wrapped"])
def test_ctrl_t_on_the_only_word_of_the_last_line_takes_the_line(tmp_path, columns, last):
    text = "first\n" + last + "\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        s.send(keymap.keys_for(keymap.STYLE_OLD, "file_start"))
        s.send(keymap.keys_for(keymap.STYLE_OLD, "down"))
        assert _state(s.send(["\x14"]).win)[0] == b"first\n"
        assert _state(s.send(["\x15"]).win)[0] == text.encode()


@pytest.mark.wpe_row_budget(300)
@pytest.mark.parametrize("text", list(TEXTS))
@pytest.mark.parametrize("name", list(KEYS))
def test_a_deleted_word_is_the_same_at_every_width(tmp_path, name, text):
    narrow = _at_every_place(tmp_path, 40, name, TEXTS[text])
    wide = _at_every_place(tmp_path, 2000, name, TEXTS[text])
    other = [i for i, (a, b) in enumerate(zip(narrow, wide)) if a != b]
    assert len(set(a[0][0] for a in wide)) > 5, "the key deletes something"
    assert not other, "%d places, the first %d:\n%r\n%r" % (len(other), other[0], narrow[other[0]], wide[other[0]])
