"""The indent of a line is the line's, on however many rows the window shows it.  A long word leaves nothing but the blanks on
the first row of its line; Backspace and Tab took that line for a blank one and indented by another line, so the text that
is saved differed by the width of the window.  And a Shift key that starts at an end of the block grows the block from the
other end, also where that end stands at a wrap."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
ABOVE = "      delta(a,b);"         # 12 columns: its first row is six blanks
HASH = "      #delta_epsilon(a);"
BRACE = "          {delta_epsilon"
RIGHT = ["right"]


def _after(folder, columns, text, keys):
    """The text and the block's two ends, as bytes of the text, after @keys."""
    folder.mkdir()
    with EditSession(str(folder), text, filename="t.c", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        for key in keys:
            w = s.send(keymap.keys_for(STYLE, key)).win
        starts, off = [], 0
        for end, data in w.lines:
            starts.append(off)
            off += len(data) + (end == "H")
        block = tuple(starts[y] + x for y, x in (w.mb, w.me))
        return b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines), block if block[0] != block[1] else None


# @scenario SC-edit-model-26
@pytest.mark.parametrize("above,line,letter,keys,want", [
    (ABOVE, "        z", 8, ["backspace"], "      z"),
    (ABOVE, "      z", 6, ["enter", "backspace", "backspace"], "      z"),
    (ABOVE, "z", 0, ["tab"], "      z"),
    (ABOVE, ABOVE, 6, ["tab"], "   " + ABOVE),
    (HASH, "      z", 6, ["backspace"], "z"),
    (HASH, "z", 0, ["tab"], "      z"),
    (BRACE, "z", 0, ["tab"], "          z"),
], ids=["backspace", "backspace-joins", "tab", "tab-at-the-wrap", "backspace-below-hash", "tab-below-hash", "tab-below-brace"])
def test_an_indent_is_read_from_the_whole_line_above(tmp_path, above, line, letter, keys, want):
    text = "top {\n%s\n%s\nend\n" % (above, line)
    go = RIGHT * (len("top {\n") + len(above) + 1 + letter)
    narrow, _block = _after(tmp_path / "narrow", 12, text, go + keys)
    wide, _block = _after(tmp_path / "wide", 250, text, go + keys)
    assert narrow == wide
    assert narrow.decode().splitlines()[-2] == want


# @scenario SC-edit-model-26
@pytest.mark.parametrize("above,indent", [(ABOVE, 6), (HASH, 0), (BRACE, 11)], ids=["blanks", "hash", "brace"])
def test_enter_indents_like_the_whole_line_it_ends(tmp_path, above, indent):
    text = "top {\n%s\nend\n" % above
    go = RIGHT * (len("top {\n") + len(above)) + ["enter"]
    narrow, _block = _after(tmp_path / "narrow", 12, text, go)
    assert narrow == _after(tmp_path / "wide", 250, text, go)[0]
    new = narrow.decode().splitlines()[-2]
    assert not new.strip() and len(new) == indent


# @scenario SC-edit-model-26
@pytest.mark.parametrize("key", ["shift_right", "shift_left"])
@pytest.mark.parametrize("before", [
    RIGHT * 12 + ["kill_to_eol", "undo"],
    RIGHT * 12 + ["delete_word_left", "undo"],
    RIGHT * 9 + ["block_begin"] + RIGHT * 3 + ["block_end"],
], ids=["mark-in-front", "mark-behind", "block"])
def test_a_shift_key_at_the_end_of_a_block_at_a_wrap_moves_that_end(tmp_path, before, key):
    text = "a" * 31 + "\nend\n"
    narrow = _after(tmp_path / "narrow", 12, text, before + [key])
    assert narrow == _after(tmp_path / "wide", 250, text, before + [key])
