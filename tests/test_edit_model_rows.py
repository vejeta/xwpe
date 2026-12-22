"""Rows for the disagreements the edit-model walks found, each independent of
the model: the keys written out, and the field that differed.

A row the editor has to answer for asserts what the manual or the
compatibility chapter promises and carries an incoherence marker, so it is
xfail until the editor is fixed and ``pytest -rxX`` lists it.  A row the
model got wrong asserts what the editor does, and is green: it keeps the
behaviour the model was fixed to predict.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import option_row  # noqa: E402
from edit_model.oracle import (BACKSPACE, DOWN, END, ENTER, ESC, HOME,  # noqa: E402
                               RIGHT, SHIFT_RIGHT, UP, alt, ctrl)
from edit_model.oracle import EditSession  # noqa: E402
from edit_model.render import render_disk  # noqa: E402

NARROW_RC = "[General]\nMaxColumn : 20\n"
# Two lines that the file reader wraps at Max. Columns 20 into soft rows.
WRAPPED = "one two three four five six\nseven-eight nine ten\n"
# The array's default options: the programming layer's two bits (8 and 16)
# and auto-indent by the file's kind (128).
DEFAULTS_RC = "[General]\nOptions2 : 152\nMaxColumn : 118\nTab : 8\nNumUndo : 10\n"
# The array's "mixed" file: 31 rows, one of them near the window's width.
SEED_MIXED = option_row.FILE_TEXT["mixed"]
# Three rows with a blank one in the middle: what a Backspace that takes a
# whole row away walks through.
SEED_BLANK_ROW = "ab\n\ncd\n"


def leave_box(session, dump):
    """The dump of the editor reading keys in the text again: a box the step
    left open (a Replace's "Replaced N") is closed with Esc, sent on its own
    as the editor reads a lone Esc."""
    if dump.ctx != "edit":
        return session.send([ESC])
    return dump


# @scenario SC-edit-model-17
def test_a_character_typed_at_the_end_of_a_full_wrapped_row_is_kept(tmp_path):
    """At Max. Columns 20, typing into the first row makes it exactly as
    wide as the window; End and one more character: the character is in
    the text afterwards, wherever the row wraps."""
    with EditSession(str(tmp_path), WRAPPED, filename="t.txt", xwperc=NARROW_RC) as s:
        assert s.last.win.mx == 20
        s.send([HOME, RIGHT, RIGHT, RIGHT])
        assert s.last.win.cursor == (0, 3), s.last.win.cursor
        s.send(["a"])
        s.send([END])
        w = s.send(["b"]).win
    assert render_disk(w.lines) == b"onea two three four bfive six\nseven-eight nine ten\n"


# @scenario SC-edit-model-18
def test_backspace_with_auto_indent_deletes_a_whole_character(tmp_path):
    """In a C file, where auto-indent is on, Backspace after a two-byte
    character takes the whole character away and leaves valid UTF-8, as it
    does in a plain text file."""
    with EditSession(str(tmp_path), "int x;\ncafé\n", filename="t.c") as s:
        assert s.last.win.flg & 1, "auto-indent is not on for a C file"
        s.send([DOWN, END])
        w = s.send([BACKSPACE]).win
    assert w.lines[1] == ("H", b"caf")


# @scenario SC-edit-model-46
def test_backspace_with_auto_indent_after_the_first_character_takes_only_that_character(tmp_path):
    """In a C file, Backspace with the cursor right after the first
    character that follows the indent deletes that character only; the
    manual re-indents only in front of the first visible character."""
    with EditSession(str(tmp_path), "int x;\n  x\n", filename="t.c") as s:
        assert s.last.win.flg & 1, "auto-indent is not on for a C file"
        s.send([DOWN, END])
        w = s.send([BACKSPACE]).win
    assert w.lines[1] == ("H", b"  ") and w.cursor == (1, 2), (w.lines, w.cursor)


# @scenario SC-edit-model-32
def test_backspace_in_the_empty_last_row_of_two_rows_joins_it_to_the_row_above(tmp_path):
    """A file of one line, Ctrl-End, Return, Backspace: the new empty row goes
    and the cursor is at the end of the line, as it is with three rows."""
    with EditSession(str(tmp_path), "a\n", filename="t.txt") as s:
        s.send([ESC + ctrl("e"), "\r"])
        assert s.last.win.lines == [("H", b"a"), ("H", b"")]
        w = s.send([BACKSPACE]).win
    assert w.lines == [("H", b"a")] and w.cursor == (0, 1)


# @scenario SC-edit-model-40
def test_backspace_in_the_empty_last_row_of_three_rows_types_at_the_end_of_the_row_above(tmp_path):
    """Two lines, Ctrl-End, Return, Backspace, then a character: the empty
    row goes and the character lands at the end of the second line, not the
    first."""
    with EditSession(str(tmp_path), "first\nsecond\n", filename="t.txt") as s:
        s.send([ESC + ctrl("e"), "\r"])
        w = s.send([BACKSPACE]).win
        assert w.lines == [("H", b"first"), ("H", b"second")] and w.cursor == (1, 6)
        w = s.send(["Z"]).win
    assert w.disk() == b"first\nsecondZ\n"


# @scenario SC-edit-model-70
def test_a_block_end_on_the_row_pulled_up_by_a_deletion_goes_up_with_its_text(tmp_path):
    """Ctrl-T from inside the last word of a row removes the rest of the
    word and the line break, and the next row comes up to join it.  A block
    that ends at the end of that next row ends at the end of the joined row,
    not where the cursor is."""
    with EditSession(str(tmp_path), "one-two three\nlast line", filename="t.txt") as s:
        s.send([ESC + ctrl("e")])
        s.send([ctrl("k"), "b"])
        s.send([ctrl("k"), "k"])
        s.send([UP])
        s.send([HOME] + [RIGHT] * 9)
        assert s.last.win.cursor == (0, 9), s.last.win.cursor
        w = s.send([ctrl("t")]).win
    assert w.lines == [("H", b"one-two tlast line")], w.lines
    assert (w.mb, w.me) == ((0, 18), (0, 18)), (w.mb, w.me)


# @scenario SC-edit-model-41
@pytest.mark.parametrize("seed", ["a\n", "first\nsecond\n"])
def test_undo_brings_back_the_empty_last_row_a_backspace_removed(tmp_path, seed):
    """After Backspace in the empty last row, Ctrl-U gives the empty row
    back, with the cursor on it, and the editor keeps answering."""
    with EditSession(str(tmp_path), seed, filename="t.txt") as s:
        s.send([ESC + ctrl("e"), "\r"])
        rows = list(s.last.win.lines)
        s.send([BACKSPACE])
        w = s.send([ctrl("u")]).win
    assert w.lines == rows and w.cursor[0] == len(rows) - 1


# @scenario SC-edit-model-77
def test_undo_of_a_joined_line_gives_the_block_back_as_it_was(tmp_path):
    """Change All, two Returns at the top of the file, a Backspace that joins
    the empty second row away, Shift-Right and Ctrl-U. The compatibility
    chapter's 'Undo of Ctrl-Y' puts the cursor and the block back where they
    were before the deletion: nothing was selected then, so nothing is
    selected now, and the block stays where the Change All left it."""
    with EditSession(str(tmp_path), SEED_MIXED, filename="t.c",
                     xwperc=DEFAULTS_RC) as s:
        # replace_all (b'a', b'ZZ')
        s.send([alt("s"), "r", "a", alt("n"), "Z", "Z", alt("p"), alt("g"), alt("a")])
        leave_box(s, s.last)
        s.send([ESC + ctrl("a")])  # file_start
        s.send([ENTER])  # enter
        # replace_all (b'a', b'ZZ')
        s.send([alt("s"), "r", "a", alt("n"), "Z", "Z", alt("p"), alt("g"), alt("a")])
        leave_box(s, s.last)
        s.send([ENTER])  # enter
        s.send([BACKSPACE])  # backspace
        s.send([SHIFT_RIGHT])  # shift_right
        s.send([ctrl("u")])  # undo
        w = s.last.win
    assert (w.mb, w.me) == ((32, 10), (32, 10)), (w.mb, w.me)


# @scenario SC-edit-model-78
def test_backspace_below_a_blank_indent_leaves_the_cursor_at_the_rows_start(tmp_path):
    """In a C file, where auto-indent is on, a row of four blanks with a row
    of text below it and the cursor at the start of that row.  Backspace
    there is a key in an indent, which the manual's Automatic Indentation
    gives a rule of its own: the blank row goes whole, the text row comes up
    with the indent it had, and the cursor stands at its start.  One Ctrl-U
    gives the blank row back, and the cursor with it."""
    with EditSession(str(tmp_path), "int f(void)\n{\n    \n    return 0;\n}\n",
                     filename="t.c") as s:
        assert s.last.win.flg & 1, "auto-indent is not on for a C file"
        s.send([DOWN, DOWN, DOWN, HOME])
        assert s.last.win.cursor == (3, 0), s.last.win.cursor
        w = s.send([BACKSPACE]).win
        assert w.lines == [("H", b"int f(void)"), ("H", b"{"),
                           ("H", b"    return 0;"), ("H", b"}")], w.lines
        assert w.cursor == (2, 0), w.cursor
        back = s.send([ctrl("u")]).win
    assert back.lines[2] == ("H", b"    "), back.lines
    assert back.cursor == (3, 0), back.cursor


# @scenario SC-edit-model-80
def test_undo_of_a_join_that_took_a_blank_row_gives_back_the_block_you_had(tmp_path):
    """Down onto a blank row, Backspace, Shift-Right, Ctrl-U.  A Backspace
    that takes a blank row away moves whole rows and no byte, so its Undo
    has no text of its own to mark: the block goes back where it was before
    the key, as the Undo of Ctrl-Y does, and the selection made after the
    key never grows over the row the Undo brings back."""
    with EditSession(str(tmp_path), SEED_BLANK_ROW, filename="t.txt",
                     xwperc=DEFAULTS_RC) as s:
        before = (s.last.win.mb, s.last.win.me)
        assert before[0] == before[1], before
        s.send([DOWN])
        assert s.last.win.lines[1] == ("H", b""), s.last.win.lines
        s.send([BACKSPACE])
        assert s.last.win.lines == [("H", b"ab"), ("H", b"cd")], s.last.win.lines
        s.send([SHIFT_RIGHT])
        assert s.last.win.mb != s.last.win.me, (s.last.win.mb, s.last.win.me)
        w = s.send([ctrl("u")]).win
    assert w.lines == [("H", b"ab"), ("H", b""), ("H", b"cd")], w.lines
    assert w.cursor == (1, 0), w.cursor
    assert (w.mb, w.me) == before, (w.mb, w.me, before)


# @scenario SC-edit-model-81
def test_redo_of_that_join_gives_back_the_block_the_key_left(tmp_path):
    """The same keys and one Ctrl-R: a Redo gives back the block the action
    left, whatever was marked in between, so the two keys in turn keep
    giving the same two blocks."""
    with EditSession(str(tmp_path), SEED_BLANK_ROW, filename="t.txt",
                     xwperc=DEFAULTS_RC) as s:
        s.send([DOWN])
        left = s.send([BACKSPACE]).win
        s.send([SHIFT_RIGHT])
        s.send([ctrl("u")])
        w = s.send([ctrl("r")]).win
    assert w.lines == left.lines, (w.lines, left.lines)
    assert w.cursor == left.cursor, (w.cursor, left.cursor)
    assert (w.mb, w.me) == (left.mb, left.me), (w.mb, w.me, left.mb, left.me)


# @scenario SC-edit-model-82
def test_redo_of_that_join_gives_the_block_back_after_a_later_selection(tmp_path):
    """Down onto a blank row, Backspace, Shift-Right, Ctrl-U, Shift-Right and
    Ctrl-R: the Redo gives back the block the key left even though the user
    marked something else between the two keys."""
    with EditSession(str(tmp_path), SEED_BLANK_ROW, filename="t.txt",
                     xwperc=DEFAULTS_RC) as s:
        s.send([DOWN])
        left = s.send([BACKSPACE]).win
        s.send([SHIFT_RIGHT])
        s.send([ctrl("u")])
        s.send([SHIFT_RIGHT])
        assert s.last.win.mb != s.last.win.me, (s.last.win.mb, s.last.win.me)
        w = s.send([ctrl("r")]).win
    assert w.lines == left.lines, (w.lines, left.lines)
    assert (w.mb, w.me) == (left.mb, left.me), (w.mb, w.me, left.mb, left.me)
