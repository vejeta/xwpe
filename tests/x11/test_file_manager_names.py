"""The File Manager draws a name by the cells it takes, on the graphical editor.

Twin of tests/test_file_manager_names.py for the backends that read the cells
the editor drew from its dump (we_testdump.c).  The Wayland twin runs these
bodies.

test_size_and_date_stand_in_one_column_whatever_the_names_are
    A name written with an accent as a mark, a precomposed one, a Chinese one
    and one that is not UTF-8 are each followed by their size in one column.
test_the_directory_tree_draws_its_branches_not_their_codes
    The tree's folders are drawn after lines and corners, never after '^I^J^G'.
"""
import os
import re

import pytest

pytest.importorskip("pyte", reason="the dump reader needs the terminal driver's modules")

from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)
from edit_model.gui_session import GuiEditSession  # noqa: E402

F3 = "\033OR"
ACCENT = "\u0301"
NAMES = ["plain.txt", "cafe" + ACCENT + "_mac.txt", "caf\u00e9_nfc.txt",
         "\u4e2d\u6587name.txt", "j\u200dn.txt",
         "longer_than_13.txt"]          # wider than the column's least width
BAD_NAME = b"b\xe9d.txt"
SHOWN_BAD = "b\\xe9d.txt"
EXTENSION = "txt"
# What a folder of the tree is drawn after: a corner or tee and its lines.
BRANCHES = ("\u2514\u2500\u2500", "\u251c\u2500\u2500", "\u2514\u2500\u252c",
            "\u2514\u252c\u2500")
SIZE_DIGIT = re.compile(r"\d")
ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}


def _populate(folder):
    for name in NAMES:
        with open(os.path.join(folder, name), "w") as fh:
            fh.write("x\n")
    os.close(os.open(os.path.join(os.fsencode(folder), BAD_NAME),
                     os.O_CREAT | os.O_WRONLY))


def _size_column(dump, y):
    """The column of the first digit after the last '.txt' of screen row
    @y's Files list, or None for a row that has no such name."""
    cells = dump.screen_cells(y)
    chars = [c for _, c in cells]
    last = None
    for i in range(len(chars) - 2):
        if "".join(chars[i:i + 3]) == EXTENSION:
            last = i + 2
    if last is None:
        return None
    for column, char in cells[last + 1:]:
        if SIZE_DIGIT.fullmatch(char):
            return column
    return None


# @scenario SC-fm-names-01
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_size_and_date_stand_in_one_column_whatever_the_names_are(xwpe):
    """Each name is followed by its size in the same column."""
    _populate(os.path.dirname(xwpe.srcfile))
    session = GuiEditSession(xwpe, os.path.basename(xwpe.srcfile))
    dump = session.send([F3])
    columns = {}
    for y in dump.screen:
        found = _size_column(dump, y)
        if found is not None:
            columns[y] = found
    assert len(columns) == len(NAMES) + 1, \
        "not every name is listed: %r\n%s" % (columns, dump.screen)
    assert len(set(columns.values())) == 1, \
        "the size is not in one column: %r\n%s" % (columns, dump.screen)
    assert SHOWN_BAD in "\n".join(dump.screen.values()), \
        "the name that is not UTF-8 is not shown as \\xe9: %r" % dump.screen


# @scenario SC-fm-names-03
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_the_directory_tree_draws_its_branches_not_their_codes(xwpe):
    """A folder of the tree has no control code written before its name."""
    folder = os.path.dirname(xwpe.srcfile)
    os.mkdir(os.path.join(folder, "treesub"))
    session = GuiEditSession(xwpe, os.path.basename(xwpe.srcfile))
    dump = session.send([F3])
    rows = [text for text in dump.screen.values() if "treesub" in text]
    assert rows, "the tree lacks the folder: %r" % dump.screen
    for text in rows:
        before = text.split("treesub")[0]
        assert "^I" not in before and "^N" not in before and "^J" not in before, \
            "a branch is shown as control codes: %r" % text
        assert before.rstrip().endswith(BRANCHES), \
            "the folder is not drawn after a corner or tee and its line: %r" % text


YEAR_NAMES = ["report_of_the_year_2025.txt", "report_of_the_year_2026.txt"]
TAB = "\t"


# @scenario SC-fm-names-05
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_two_long_names_that_differ_behind_the_cut_are_told_apart(xwpe):
    """Names wider than the column keep their ends and the marked one is said
    whole on the status row."""
    folder = os.path.dirname(xwpe.srcfile)
    for name in YEAR_NAMES:
        with open(os.path.join(folder, name), "w") as fh:
            fh.write("x\n")
    session = GuiEditSession(xwpe, os.path.basename(xwpe.srcfile))
    dump = session.send([F3, TAB])
    rows = "\n".join(dump.screen.values())
    assert "25.txt" in rows and "26.txt" in rows, \
        "the cut names lost their ends: %r" % dump.screen
    assert YEAR_NAMES[0] in dump.screen[max(dump.screen)], \
        "the status row does not say the marked name whole: %r" % dump.screen
