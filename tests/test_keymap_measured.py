"""What Tab with auto-indent and Save do today, measured on the editor.

The manual (help.xwpe_eng, Automatic Indentation; docs/chapters/editor.texi,
Automatic indentation) and the configuration chapter (Keep Final newline)
say what these keys write.  Each row here types the keys in a C file or a
text file and reads the line, or the bytes on disk after Save, so the
documents and the editor cannot drift apart unnoticed.
"""
import pytest

pytest.importorskip("pyte")

from edit_model.oracle import DOWN, END, F2, RIGHT, ctrl  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

TAB = "\t"
# Two lines above the one under test: the second has four blanks of indent.
# (The first line of the file is never read as "the line above".)
ABOVE = "x;\n    int a;\n"
ROW_UNDER_TEST = 2
INDENT_COLUMN = 4
AUTO_IND_COL = 3                      # the default of Auto Ind. Col.
DEFAULT_OPTIONS2 = 24                 # the editor's default Options2 bits
KEEP_FINAL_NEWLINE = 0x1000
PLAIN_RC = "[General]\nOptions2 : %d\n" % DEFAULT_OPTIONS2
KEEP_RC = "[General]\nOptions2 : %d\n" % (DEFAULT_OPTIONS2 + KEEP_FINAL_NEWLINE)


def _row_after(tmp_path, text, keys):
    """The line under test and the cursor column after @keys in a C file."""
    with EditSession(str(tmp_path), ABOVE + text, filename="t.c") as s:
        assert s.last.win.flg & 1, "auto-indent is not on for a C file"
        w = s.send([DOWN, DOWN] + keys).win
    return w.lines[ROW_UNDER_TEST][1], w.x


def test_tab_on_an_empty_line_indents_to_the_line_above(tmp_path):
    row, x = _row_after(tmp_path, "\n", [TAB])
    assert row == b" " * INDENT_COLUMN and x == INDENT_COLUMN


def test_tab_on_the_indent_goes_auto_ind_col_further(tmp_path):
    row, x = _row_after(tmp_path, "\n", [TAB, TAB])
    assert row == b" " * (INDENT_COLUMN + AUTO_IND_COL)
    assert x == INDENT_COLUMN + AUTO_IND_COL


def test_tab_past_the_indent_puts_a_tab_character_in(tmp_path):
    row, x = _row_after(tmp_path, "\n", [TAB, TAB, TAB])
    assert row == b" " * (INDENT_COLUMN + AUTO_IND_COL) + b"\t"


def test_tab_in_front_of_the_first_visible_character_puts_blanks_at_the_cursor(tmp_path):
    row, x = _row_after(tmp_path, "foo\n", [TAB])
    assert row == b" " * INDENT_COLUMN + b"foo" and x == INDENT_COLUMN


def test_tab_between_visible_characters_puts_a_tab_character_in(tmp_path):
    row, x = _row_after(tmp_path, "foo bar\n", [RIGHT, RIGHT, TAB])
    assert row == b"fo\to bar"


def test_tab_behind_the_last_character_at_the_indent_puts_a_tab_character_in(tmp_path):
    row, x = _row_after(tmp_path, "    foo\n", [END, TAB])
    assert row == b"    foo\t"


def test_tab_uses_auto_ind_col_not_the_tabstops(tmp_path):
    """The second Tab adds the 3 of Auto Ind. Col., not the 8 of Tabstops."""
    row, x = _row_after(tmp_path, "\n", [TAB, TAB])
    assert len(row) - INDENT_COLUMN == AUTO_IND_COL != 8


def _saved(tmp_path, seed, rc, keys=()):
    """The bytes Save writes for a text file read as @seed after @keys."""
    with EditSession(str(tmp_path), seed, filename="t.txt", xwperc=rc) as s:
        s.send(list(keys) + [F2])
        return s.disk()


@pytest.mark.parametrize("rc", [PLAIN_RC, KEEP_RC])
def test_save_writes_one_empty_hard_row_as_one_line_break(tmp_path, rc):
    assert _saved(tmp_path, b"\n", rc) == b"\n"


def test_save_without_keep_ends_a_file_read_without_a_final_newline_on_one(tmp_path):
    assert _saved(tmp_path, b"a\nb", PLAIN_RC) == b"a\nb\n"


def test_save_with_keep_leaves_a_file_read_without_a_final_newline_as_it_was(tmp_path):
    assert _saved(tmp_path, b"a\nb", KEEP_RC) == b"a\nb"


@pytest.mark.parametrize("rc", [PLAIN_RC, KEEP_RC])
def test_save_after_ctrl_y_on_the_only_line_and_typing_writes_no_line_break(tmp_path, rc):
    """Measured: the row that is left after the only line went is a row
    that goes on, so Save writes its text with no line break, with the box
    clear as well.  The configuration chapter says that with the box clear
    Save always ends the file on a line break; see the next row."""
    assert _saved(tmp_path, b"a\n", rc, [ctrl("y"), "x"]) == b"x"


@pytest.mark.xfail(strict=True, reason="Save with Keep Final newline clear should "
                   "always end the file on a line break (configuration chapter)")
def test_save_with_keep_clear_always_ends_the_file_on_a_line_break(tmp_path):
    assert _saved(tmp_path, b"a\n", PLAIN_RC, [ctrl("y"), "x"]) == b"x\n"
