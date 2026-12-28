"""The indent of a line is the line's, on however many rows the window shows it.  A long word leaves nothing but the blanks on
the first row of its line; Backspace and Tab took that line for a blank one and indented by another line, so the text that
is saved differed by the width of the window.  And a Shift key that starts at an end of the block grows the block from the
other end, also where that end stands at a wrap."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap, option_row  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
ABOVE = "      delta(a,b);"         # 12 columns: its first row is six blanks
HASH = "      #delta_epsilon(a);"
BRACE = "          {delta_epsilon"
RIGHT = ["right"]


def _after(folder, columns, text, keys, options=""):
    """The text and the block's two ends, as bytes of the text, after @keys."""
    folder.mkdir()
    xwperc = "[General]\n%sMaxColumn : %d\n" % (options, columns)
    with EditSession(str(folder), text, filename="t.c", xwperc=xwperc) as s:
        for key in keys:
            w = s.send([key] if len(key) == 1 else keymap.keys_for(STYLE, key)).win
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


DEEP = " " * 14              # an indent wider than a window of 12 columns


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,line,byte,keys,want", [
    ("      }\n\n%s}\n" % DEEP, 2, 14, ["backspace", "Q"], "      }\n\n      Q}\n"),
    ("    x\n  \t\tlong_identifier_that_wraps\n", 1, 4, ["backspace", "Q"], "    x\n    Qlong_identifier_that_wraps\n"),
    ("x\n%sa b c d e f\n" % DEEP, 1, 13, ["backspace", "Q"], "x\nQ a b c d e f\n"),
    ("  a\n\t\tb c d e f g h\n", 1, 2, ["backspace", "Q"], "  a\n  Qb c d e f g h\n"),
    ("%sa b c d\n" % DEEP, 0, 13, ["backspace", "Q"], None),
    ("      }\n%s}\n" % DEEP, 1, 14, ["backspace", "undo", "Q"], "      }\n%sQ}\n" % DEEP),
    ("top\n%s# x\nend\n" % DEEP, 1, 14, ["enter", "Q"], "top\n%s\n%sQ# x\nend\n" % (DEEP, DEEP)),
    ("      }\n\n%s}\n" % DEEP, 2, 14, ["backspace", "undo", "redo", "Q"], "      }\n\n      Q}\n"),
    ("#\n%sa\n" % DEEP, 1, 13, ["backspace", "undo", "redo", "Q"], None),
], ids=["backspace-to-the-indent-above", "backspace-over-tabs", "backspace-to-no-indent", "backspace-tabs-on-one-row",
        "backspace-in-the-first-line",
        "backspace-undone", "enter", "backspace-redone", "backspace-redone-with-no-indent-above"])
def test_an_indent_wider_than_the_window_is_edited_like_any_other(tmp_path, text, line, byte, keys, want):
    go = RIGHT * (sum(len(row) + 1 for row in text.split("\n")[:line]) + byte)
    narrow, _block = _after(tmp_path / "narrow", 12, text, go + keys)
    wide, _block = _after(tmp_path / "wide", 250, text, go + keys)
    assert narrow == wide
    if want is not None:
        assert narrow.decode() == want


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


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,width,byte", [
    ("         zz\nend\n", 8, 11),
    ("%szz yy xx\nend\n" % (" " * 20), 10, 28),
    ("{\n%szz;\nend\n" % (" " * 16), 8, 12),
    ("%szz" % DEEP, 10, 16),
], ids=["behind-the-words", "deeper", "in-the-indent", "last-line"])
def test_redo_of_enter_leaves_the_cursor_behind_an_indent_that_wraps(tmp_path, text, width, byte):
    keys = RIGHT * byte + ["enter", "undo", "redo", "Q"]
    narrow, _block = _after(tmp_path / "narrow", width, text, keys)
    assert narrow == _after(tmp_path / "wide", 250, text, keys)[0]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,keys", [
    ("        zz\nend\n", RIGHT * 9 + ["enter"]),
    ("        x\n              zz\nend\n", RIGHT * 22 + ["backspace"]),
    ("        x\nzz\nend\n", RIGHT * 10 + ["tab"]),
], ids=["enter", "backspace", "tab"])
def test_an_indent_as_wide_as_the_window_leaves_the_cursor_on_the_row_below(tmp_path, text, keys):
    """The text goes on below the blanks: that is where the cursor is drawn, not behind the end of their row."""
    with EditSession(str(tmp_path), text, filename="t.c", xwperc="[General]\nMaxColumn : 8\n") as s:
        for key in keys:
            w = s.send([key] if len(key) == 1 else keymap.keys_for(STYLE, key)).win
        y, x = w.cursor
        assert x == 0 and w.lines[y - 1] == ("S", b"        ") and w.lines[y][1].lstrip().startswith(b"z"), (w.cursor, w.lines)
        assert "z" in s.display()[s.screen.cursor.y], (s.screen.cursor.y, s.display()[:8])


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,keys", [
    # a blank behind the words of a wrapped line is no indent
    ("x\n    aaaaaa bb cc\nend\n", RIGHT * 13 + ["backspace"]),
    # the blanks in front of what Backspace takes stay, and the block's ends in them
    ("    x\n          zz\nend\n", RIGHT * 7 + ["block_begin"] + RIGHT * 2 + ["block_end"] + RIGHT * 6 + ["backspace"]),
], ids=["behind-words", "block-in-the-blanks"])
def test_backspace_on_a_second_row_does_what_it_does_in_a_wide_window(tmp_path, text, keys):
    assert _after(tmp_path / "narrow", 8, text, keys) == _after(tmp_path / "wide", 250, text, keys)


# @scenario SC-edit-model-26
def test_backspace_on_a_second_row_puts_the_indent_in_as_blanks(tmp_path):
    """A tab among the blanks the line begins with does not stay in the indent that replaces them."""
    keys = RIGHT * 13 + ["backspace", "Q"]
    assert _after(tmp_path / "narrow", 8, "    x\n  \t      zz\nend\n", keys)[0] == b"    x\n    Q  zz\nend\n"


# @scenario SC-edit-model-26
def test_redo_of_enter_marks_the_break_and_the_indent_it_brings_back(tmp_path):
    """Where Ctrl-R leaves the cursor is one thing, what it marks another: the break and the indent, all of it."""
    keys = RIGHT * 11 + ["enter", "undo", "redo"]
    assert _after(tmp_path / "wide", 250, "         zz\nend\n", keys)[1] == (11, 21)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,keys", [
    ("          x\n", RIGHT * 12 + ["enter", "backspace", "tab"]),
    ("            \n", ["tab"]),
    ("            \n", ["tab", "undo"]),
    ("            \n", ["tab", "undo", "redo", "Q"]),
    ("          x\n              \n", RIGHT * 12 + ["tab", "Q"]),
    ("          x\n%szz\n" % DEEP, RIGHT * 14 + ["tab", "Q"]),
    ("          x\nab%s" % DEEP, RIGHT * 14 + ["tab", "Q"]),
    ("            ", RIGHT * 2 + ["tab", "Q"]),
    ("             x\n    ab       \n", RIGHT * 18 + ["tab", "undo", "redo", "Q"]),
], ids=["after-backspace", "on-blanks", "on-blanks-undone", "on-blanks-redone", "below-a-line", "in-front-of-words",
        "behind-words", "on-the-last-line", "redone-where-the-line-wraps"])
def test_tab_on_a_line_that_wraps_indents_the_line_and_not_the_row(tmp_path, text, keys):
    narrow, _block = _after(tmp_path / "narrow", 8, text, keys)
    assert narrow == _after(tmp_path / "wide", 250, text, keys)[0]


def _options(*bits):
    return "Options2 : %d\n" % (option_row.OPTIONS2_BASE + option_row.OPT_AUTOINDENT_SOURCE + sum(bits))


TRIM = _options(option_row.OPT_TRIM)     # Options > Editor > Trim Auto-indent, with auto-indent for source files
NO_TRIM = _options()
INDENTED = "top\n%sx\nend\n" % DEEP
TO_ITS_END = RIGHT * (len("top\n") + len(DEEP) + 1)
NEW_LINE = TO_ITS_END + ["enter"]        # the line under the x gets its indent
LEAVE_UP = ["up", "up"]                  # at 12 columns the indent has two rows: the first Up stays on the line
TO_ITS_START = ["left"] * len(DEEP)
TRIMMED = "top\n%sx\n\nend\n" % DEEP
KEPT = "top\n%sx\n%s\nend\n" % (DEEP, DEEP)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("columns,text,keys", [
    (8, " " * 24 + "b\n       ifa\n", ["file_end", "tab"]),
    (12, " " * 16 + "if (a)\n" + " " * 20 + "\n        \t", ["file_end", "tab", "right", "backspace"]),
], ids=["tab-behind-text-of-a-wrapped-line", "backspace-keeps-a-tab-of-one-column"])
def test_the_window_width_does_not_decide_which_bytes_go_in(tmp_path, columns, text, keys):
    narrow, _block = _after(tmp_path / "narrow", columns, text, keys, "Tab : 3\n")
    assert narrow == _after(tmp_path / "wide", 250, text, keys, "Tab : 3\n")[0]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("above,blanks", [
    ("a", " " * 12), ("    a", " " * 12), ("a", "\t\t\t    "),
], ids=["no-indent-above", "indent-above", "tabs"])
def test_backspace_below_a_line_of_blanks_that_wraps(tmp_path, above, blanks):
    """The line of blanks goes with its break, as in a wide window, and one Ctrl-U brings it back."""
    text = "%s\n%s\nx\n" % (above, blanks)
    keys = RIGHT * (len(above) + len(blanks) + 2) + ["backspace"]
    for more in ([], ["undo"], ["undo", "redo", "Q"]):
        name = "-".join(more) or "once"
        narrow, _block = _after(tmp_path / ("narrow" + name), 8, text, keys + more, "Tab : 4\n")
        assert narrow == _after(tmp_path / ("wide" + name), 250, text, keys + more, "Tab : 4\n")[0]
        if more == ["undo"]:
            assert narrow.decode() == text


# @scenario SC-edit-model-26
@pytest.mark.parametrize("columns", [8, 9, 120])
def test_redo_of_an_enter_marks_what_it_brought_back_at_any_width(tmp_path, columns):
    """The new line's indent is wider than the narrow windows: it goes in over several rows."""
    text = " " * 9 + "zz\nend\n"
    keys = RIGHT * 11 + ["enter", "undo", "redo"]
    after, block = _after(tmp_path / "w", columns, text, keys)
    assert block == (11, 21), after


# @scenario SC-edit-model-26
@pytest.mark.parametrize("options,text,keys,want", [
    (TRIM, INDENTED, NEW_LINE + LEAVE_UP, TRIMMED),
    (TRIM, INDENTED, NEW_LINE + ["down"], TRIMMED),
    (TRIM, INDENTED, NEW_LINE + ["home"] + LEAVE_UP, TRIMMED),
    (TRIM, INDENTED, NEW_LINE + ["enter"], "top\n%sx\n\n%s\nend\n" % (DEEP, DEEP)),
    (TRIM, INDENTED, NEW_LINE + TO_ITS_START + ["enter"], None),
    (TRIM, INDENTED, NEW_LINE + LEAVE_UP + ["undo"], KEPT),
    (TRIM, INDENTED, NEW_LINE + ["enter", "undo"], KEPT),
    (TRIM, INDENTED, NEW_LINE + LEAVE_UP + ["undo", "redo"], TRIMMED),
    (TRIM, "top\n%sx" % DEEP, NEW_LINE + LEAVE_UP, None),
    (TRIM, "top\n%sx" % DEEP, NEW_LINE + ["enter"], None),
    (TRIM, "top\nx\nend\n", RIGHT * 3 + ["enter"] + [" "] * len(DEEP) + LEAVE_UP, "top\n%s\nx\nend\n" % DEEP),
    (TRIM, "top\n%s\nend\n" % DEEP, RIGHT * (len("top\n") + len(DEEP)) + LEAVE_UP, "top\n%s\nend\n" % DEEP),
    (TRIM, INDENTED, NEW_LINE + [" "] + LEAVE_UP, None),
    (NO_TRIM, INDENTED, NEW_LINE + LEAVE_UP, KEPT),
    (NO_TRIM, INDENTED, NEW_LINE + ["enter"], "top\n%sx\n%s\n%s\nend\n" % (DEEP, DEEP, DEEP)),
], ids=["up", "down", "from-home", "enter", "enter-from-home", "undone", "enter-undone", "redone", "last-line",
        "enter-on-the-last-line", "typed-blanks-stay", "blanks-of-the-file-stay", "a-blank-typed-behind-it",
        "trim-off", "trim-off-enter"])
def test_an_unused_indent_wider_than_the_window_is_taken_off(tmp_path, options, text, keys, want):
    narrow, _block = _after(tmp_path / "narrow", 12, text, keys, options)
    assert narrow == _after(tmp_path / "wide", 250, text, keys, options)[0]
    if want is not None:
        assert narrow.decode() == want
