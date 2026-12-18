"""The state dump says what the editor drew, row by row.

A test of a graphical editor has no terminal to read.  The dump the editor
writes before it waits for a key (we_testdump.c) carries, besides the windows'
text, one R line per screen row that holds anything: the cells the editor
drew, read back from its cell grid, not what any function returned.  A wide
character is there once, its spacer left out.

Run: WPE_BIN=$PWD/wpe pytest tests/test_testdump.py
"""
import pytest

pytest.importorskip("pyte")

from edit_model.oracle import EditSession             # noqa: E402

WIDE_THEN_ASCII = "日a"
SEED = (WIDE_THEN_ASCII + "\n").encode("utf-8")
WIDE_CELLS = 2
FIRST_TEXT_ROW_BELOW_TITLE = 1


# @scenario SC-test-paths-03
def test_dump_screen_rows_are_the_cells(tmp_path):
    """A window with `日a` in its text: the dump's row holds `日a` once, with
    no blank between the wide character and the letter, and the letter is two
    columns after it, where the grid has it.  Red when the spacer cell is
    written as a blank: the row then reads `日 a`."""
    with EditSession(str(tmp_path), SEED, cols=80, rows=30) as s:
        d = s.last
        row = d.win.view[2] + FIRST_TEXT_ROW_BELOW_TITLE
        text = d.screen.get(row, "")
        assert WIDE_THEN_ASCII in text, "the dump's row %d is %r" % (row, text)
        assert text.count("日") == 1, "the wide character is there twice: %r" % text
        columns = {char: at for at, char in d.screen_cells(row)}
        assert columns["a"] - columns["日"] == WIDE_CELLS, (
            "the letter is not two columns after the wide character: %r" % columns)
