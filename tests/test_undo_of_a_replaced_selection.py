"""A selection deleted, typed over or broken with Return, then Undo: the text, the selection and the cursor are as before the
key, the cursor at the end of the selection it was at, whatever rows the text stands on.  Redo puts it where the key had."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
TEXT = "one two three four five six seven\n    eight\nnine ten\neleven\n"
KEYS = {"delete": ("delete", None), "backspace": ("backspace", None), "letter": ("type", b"Z"), "tab": ("tab", None),
        "enter": ("enter", None)}
# where the selection begins, counted in Down and Right, and the Shift keys that make it
SELECTIONS = {
    "in-a-row": ((0, 4), ["shift_right"] * 3),
    "over-a-wrap": ((0, 4), ["shift_right"] * 22),
    "over-a-break": ((2, 2), ["shift_down", "shift_right"]),
    "whole-lines": ((2, 0), ["shift_down", "shift_down"]),
    "over-a-wrap-upwards": ((1, 8), ["shift_left"] * 20),
    "over-a-break-upwards": ((3, 3), ["shift_up", "shift_left"]),
}


PLACES = {"in-a-word": (0, 5), "end-of-a-line": (1, 9), "start-of-a-line": (2, 0), "over-the-wrap": (0, 25)}
EVERY_KEY = [("type", b"Z"), ("enter", None), ("tab", None), ("backspace", None), ("delete", None), ("delete_word", None),
             ("delete_word_left", None), ("kill_to_eol", None), ("delete_line", None), ("block_delete", None),
             ("edit_cut", None), ("edit_paste", None), ("block_copy", None), ("block_move", None), ("block_indent", None),
             ("block_unindent", None), ("help_end", None), ("replace_all", (b"e", b"EE"))]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("columns", [20, 250])
@pytest.mark.parametrize("place", sorted(PLACES))
@pytest.mark.parametrize("key,arg", EVERY_KEY, ids=[k for k, _a in EVERY_KEY])
def test_one_undo_puts_the_cursor_where_it_was_before_the_key(tmp_path, key, arg, place, columns):
    """No selection at the cursor; the line "    eight" is marked with Ctrl-K L for the block commands.  At its very end,
    and for a key that finds nothing to do, there is no step and the row says nothing."""
    down, right = PLACES[place]
    with EditSession(str(tmp_path), TEXT, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        w = None
        for k in ["file_start", "down", "down" if columns == 20 else "home", "block_line", "edit_copy", "file_start"]:
            s.send(keymap.keys_for(STYLE, k))
        for k in ["down"] * (down + (columns == 20 and down > 0)) + ["home"] + ["right"] * right:
            w = s.send(keymap.keys_for(STYLE, k)).win
        before = (w.lines, w.cursor)
        w = s.send(keymap.keys_for(STYLE, key, arg)).win
        if key == "replace_all":
            s.send(["\r"])               # the box that says how many
        if w.ud == 0:
            assert w.lines == before[0]
            return
        w = s.send(keymap.keys_for(STYLE, "undo")).win
        assert (w.lines, w.cursor) == before, w.cursor


# Tab replaces a selection inside one row only; over several it indents their lines.
CASES = [(name, key) for name in sorted(SELECTIONS) for key in sorted(KEYS) if key != "tab" or name == "in-a-row"]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("columns", [20, 250])
@pytest.mark.parametrize("name,key", CASES)
@pytest.mark.parametrize("options", [1048, 1112], ids=["plain", "auto-indent"])
def test_undo_gives_the_cursor_back_too(tmp_path, options, key, name, columns):
    (down, right), select = SELECTIONS[name]
    with EditSession(str(tmp_path), TEXT, filename="t.c",
                     xwperc="[General]\nOptions2 : %d\nMaxColumn : %d\n" % (options, columns)) as s:
        w = None
        for k in ["file_start"] + ["down"] * down + ["home"] + ["right"] * right + select:
            w = s.send(keymap.keys_for(STYLE, k)).win
        before = (w.lines, w.mb, w.me, w.cursor)
        assert w.mb != w.me and w.cursor in (w.mb, w.me), before
        w = s.send(keymap.keys_for(STYLE, *KEYS[key])).win
        done = (w.lines, w.cursor)
        assert w.lines != before[0]
        w = s.send(keymap.keys_for(STYLE, "undo")).win
        assert (w.lines, w.mb, w.me, w.cursor) == before, (w.mb, w.me, w.cursor)
        w = s.send(keymap.keys_for(STYLE, "redo")).win
        assert (w.lines, w.cursor) == done, w.cursor
