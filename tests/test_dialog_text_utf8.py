"""A text of the editor's own surfaces is drawn a letter at a time.

The writers that put a caption, a menu row or a file name into the cells
(we_e_aus.c) took one byte of the text per cell, so a name above ASCII was
put into the cells as its UTF-8 bytes: the terminal's sanitiser blanks a
byte that is no character, and the user saw blanks where the letters of the
name were.  These rows draw such a text and read the cells back.

Run: WPE_BIN=$PWD/wpe pytest tests/test_dialog_text_utf8.py
"""
import os

from wpe_driver import WpeSession

F3 = "\033OR"                 # the File Manager (xterm-256color kf3)
TAB = "\t"
# A name with a letter of two bytes and one of two cells.
NAME = "café中.txt"


def _panel_rows(s):
    """The rows of the File Manager's Files panel, trailing blanks off."""
    rows = [row.rstrip() for row in s.display()]
    for at, row in enumerate(rows):
        if "Files:" in row:
            return rows[at + 1:]
    return rows


# @scenario SC-dialog-text-utf8-01
def test_a_list_name_shows_its_letters(tmp_path):
    """The Files panel draws every letter of a name above ASCII in its own
    cells, and the wide one in the two cells it takes."""
    with open(os.path.join(str(tmp_path), NAME), "w") as fh:
        fh.write("x\n")
    with WpeSession(str(tmp_path), "int main;\n") as s:
        s.key(F3)
        s.key(TAB)
        rows = _panel_rows(s)
        assert s.alive(), "wpe died in the File Manager:\n%s" % "\n".join(rows)
    assert any(NAME in row for row in rows), (
        "the panel does not show %r:\n%s" % (NAME, "\n".join(rows)))
