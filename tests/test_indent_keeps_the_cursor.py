"""Ctrl-K I and Ctrl-K U shift the lines of the block, and the cursor stays on the character it stood on: in the block, above
it, below it, in a line that wraps.  In the blanks it stays where it is, and where they went it stands on the first
character behind them.  Shift-Tab follows the same rule."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
TEXT = "top\n        one two\n        three\n    four\nbelow\n"
LONG = "top\n        one two three four five six\n        seven\nbelow\n"


def _press(s, *names):
    w = None
    for name in names:
        w = s.send(keymap.keys_for(STYLE, name)).win
    return w


def _behind(w):
    """The text from the cursor on, whatever rows it stands on."""
    rest = [w.lines[w.y][1][w.x:]] + [d for _e, d in w.lines[w.y + 1:]]
    ends = [e for e, _d in w.lines[w.y:]]
    return b"".join(d + (b"\n" if e == "H" else b"") for d, e in zip(rest, ends))


def _to(line, column):
    return ["file_start"] + ["down"] * line + ["home"] + ["right"] * column


def _marked(s, first, last):
    """Lines @first to @last, whole, as the block."""
    return _press(s, *_to(first, 0), "block_begin", *_to(last + 1, 0), "block_end")


# @scenario SC-edit-model-26
@pytest.mark.parametrize("line,column,char", [
    (0, 1, b"op\n"), (1, 8, b"one two\n"), (1, 12, b"two\n"), (2, 10, b"ree\n"), (2, 13, b"\n"), (3, 6, b"ur\n"), (4, 2, b"low\n")],
    ids=["above", "first-character", "in-the-first-line", "in-the-last-line", "a-line-s-end", "next-line", "below"])
@pytest.mark.parametrize("command", ["block_indent", "block_unindent"])
def test_the_cursor_stays_on_its_character(tmp_path, command, line, column, char):
    with EditSession(str(tmp_path), TEXT, filename="t.txt") as s:
        _marked(s, 1, 2)
        before = _press(s, *_to(line, column))
        assert _behind(before).startswith(char), before.cursor
        w = _press(s, command)
        assert w.lines != before.lines
        assert w.y == line and _behind(w).startswith(char), (w.cursor, w.lines)
        assert _press(s, "undo").cursor == before.cursor
        assert _press(s, "redo").cursor == w.cursor


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command,column,want", [
    ("block_indent", 0, 0), ("block_indent", 5, 5), ("block_unindent", 0, 0), ("block_unindent", 3, 3),
    ("block_unindent", 4, 4), ("block_unindent", 6, 4), ("block_unindent", 7, 4)])
def test_in_the_blanks_it_stays_where_it_is_or_goes_to_the_first_character(tmp_path, command, column, want):
    """Tabstops 8, so a shift is of four columns: of eight blanks Ctrl-K U takes the last four."""
    with EditSession(str(tmp_path), TEXT, filename="t.txt") as s:
        _marked(s, 1, 2)
        _press(s, *_to(2, column))
        w = _press(s, command)
        assert w.cursor == (2, want), (w.cursor, w.lines)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["block_indent", "block_unindent"])
@pytest.mark.parametrize("word", [b"one", b"two", b"three", b"four", b"five", b"six", b"seven", b"below"])
def test_on_a_line_that_wraps_it_stays_on_its_character(tmp_path, command, word):
    with EditSession(str(tmp_path), LONG, filename="t.txt", xwperc="[General]\nMaxColumn : 24\n") as s:
        w = _press(s, "file_start", "down", "home", "block_line")
        for _ in range(60):
            if _behind(w).startswith(word):
                break
            w = _press(s, "right")
        rest = _behind(w)
        assert rest.startswith(word), w.cursor
        w = _press(s, command)
        assert _behind(w) == rest, (w.cursor, w.lines)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("key,style,options", [("tab", keymap.STYLE_OLD, 1048), ("unindent", keymap.STYLE_MODERN, 2201)],
                         ids=["tab", "shift-tab"])
@pytest.mark.parametrize("start,select,cursor,then,want", [
    (1, "shift_down", (3, 0), "shift_down", ((1, 0), (4, 0))), (1, "shift_down", (3, 0), "shift_up", ((1, 0), (2, 0))),
    (3, "shift_up", (1, 0), "shift_up", ((0, 0), (3, 0))), (3, "shift_up", (1, 0), "shift_down", ((2, 0), (3, 0)))],
    ids=["down-and-further", "down-and-back", "up-and-further", "up-and-back"])
def test_a_selection_goes_on_from_its_own_end_after_tab_and_shift_tab(tmp_path, key, style, options, start, select, cursor,
                                                                      then, want):
    """Two whole lines selected with Shift-Down or Shift-Up: the cursor stays at the end it is at."""
    def press(*names):
        w = None
        for name in names:
            w = s.send(keymap.keys_for(style, name)).win
        return w

    with EditSession(str(tmp_path), TEXT, filename="t.txt", xwperc="[General]\nOptions2 : %d\nKeysNotice : 1\n" % options) as s:
        before = press(*_to(start, 0), select, select)
        w = press(key)
        assert w.lines[1:3] != before.lines[1:3] and w.lines[3:] == before.lines[3:], w.lines
        assert (w.cursor, w.mb, w.me) == (cursor, (1, 0), (3, 0)), (w.cursor, w.mb, w.me)
        w = press(then)
        assert (w.mb, w.me) == want, (w.mb, w.me)


# @scenario SC-edit-model-26
def test_shift_tab_has_the_same_rule(tmp_path):
    def press(*names):
        w = None
        for name in names:
            w = s.send(keymap.keys_for(keymap.STYLE_MODERN, name)).win
        return w

    with EditSession(str(tmp_path), TEXT, filename="t.txt", xwperc="[General]\nOptions2 : 2201\nKeysNotice : 1\n") as s:
        for column, want in ((3, 3), (6, 4), (10, 6)):
            press(*_to(2, column))
            assert press("unindent").cursor == (2, want), column
            press("undo")
