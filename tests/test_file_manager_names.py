"""The File Manager draws a name by the cells it takes, not by its bytes.

A name written the way macOS writes it (a letter and its accent as two code
points), a Chinese one, one with a joiner and one that is not UTF-8 must be
drawn whole, and the size and the date after each name must stand in the same
columns as after every other name.  The row used to be padded to its name
column by bytes, so each byte beyond the first of a letter moved the columns
after it.

The directory tree draws the branch of each folder as lines and corners, and
the folder's name after it in the cells it takes.

Run: WPE_BIN=$PWD/wpe pytest tests/test_file_manager_names.py
"""
import os
import re
import unicodedata

from wpe_driver import WpeSession

SEED = "int main(void){return 0;}\n"
F3 = "\033OR"
ESC = "\033"
COLS, ROWS = 120, 30
ACCENT = "\u0301"
# The first cell of the Files list in a 120 column screen: the names and
# their columns are looked for from here to the right.
FILES_FROM = 50
NAMES = [
    "plain.txt",
    "cafe" + ACCENT + "_mac.txt",          # as macOS writes cafe + acute
    "caf\u00e9_nfc.txt",                   # the same letters precomposed
    "\u4e2d\u6587name.txt",                # two wide letters
    "j\u200dn.txt",                        # a zero-width joiner
    "vs\ufe0f_sel.txt",                    # a variation selector
]
# Every name here takes at most the name column's 13 cells, as shown: a longer
# name pushes its own size to the right, which is not what is measured.
BAD_NAME = b"b\xe9d.txt"
SHOWN_BAD = "b\\xe9d.txt"                  # the dialogs' rule: \xnn per byte
EXTENSION = ["t", "x", "t"]
SIZE_DIGIT = re.compile(r"\d")


def _cells(w, y):
    """The cells of screen row @y, one entry per column: a letter with its
    marks is one entry, the second cell of a wide letter is empty."""
    return [w.screen.buffer[y][x].data for x in range(w.screen.columns)]


def _row_text(cells):
    """What a row's cells show, one cell after the other."""
    return "".join(cells)


def _size_column(cells):
    """The column of the first digit of a name's size, which is the first
    digit cell after the name's '.txt'; None for a row that is no such name."""
    last_txt = None
    for x in range(FILES_FROM, len(cells) - 2):
        if cells[x:x + 3] == EXTENSION:
            last_txt = x + 2
    if last_txt is None:
        return None
    for x in range(last_txt + 1, len(cells)):
        if SIZE_DIGIT.fullmatch(cells[x] or " "):
            return x
    return None


def _populate(folder):
    """The folder the rows list: every name above, and one that is not UTF-8."""
    for name in NAMES:
        with open(os.path.join(folder, name), "w") as fh:
            fh.write("x\n")
    fd = os.open(os.path.join(os.fsencode(folder), BAD_NAME),
                 os.O_CREAT | os.O_WRONLY)
    os.close(fd)


def _file_manager(tmp_path):
    """The File Manager on @tmp_path's names: the screen rows' cells and
    text, read with the list on screen."""
    _populate(str(tmp_path))
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        text = w.display()
        cells = {y: _cells(w, y) for y in range(ROWS)}
        w.key(ESC, delay=0.5)
    return text, cells


# @scenario SC-fm-names-01
def test_size_and_date_stand_in_one_column_whatever_the_names_are(tmp_path):
    """Every name listed is followed by its size in the same column, a letter
    and its accent being one cell and a wide letter two."""
    text, cells = _file_manager(tmp_path)
    found = {}
    for y in range(ROWS):
        col = _size_column(cells[y])
        if col is not None:
            found[_row_text(cells[y][FILES_FROM:FILES_FROM + 24]).strip()] = col
    assert len(found) == len(NAMES) + 1, \
        "not every name is listed: %r\n%s" % (found, "\n".join(text))
    assert len(set(found.values())) == 1, \
        "the size is not in one column: %r\n%s" % (found, "\n".join(text))


# @scenario SC-fm-names-02
def test_a_name_that_is_not_utf8_is_drawn_by_the_dialogs_rule(tmp_path):
    """A name with a Latin-1 byte shows that byte as \\xe9, whole, as every
    dialog shows it, and the other names are listed as they are."""
    text, cells = _file_manager(tmp_path)
    # The terminal emulator reads a letter and its mark as the one precomposed
    # letter, so both spellings are looked for in that form.
    shown = unicodedata.normalize("NFC", "\n".join(
        _row_text(cells[y]) for y in range(ROWS)))
    assert SHOWN_BAD in shown, "the name is not shown as \\xe9:\n" + shown
    assert "caf\u00e9_nfc.txt" in shown, "the precomposed name is cut:\n" + shown
    assert "caf\u00e9_mac.txt" in shown, \
        "the name with the accent as a mark is cut:\n" + shown
    assert "\u4e2d\u6587name.txt" in shown, "the wide letters are cut:\n" + shown


# @scenario SC-fm-names-03
def test_the_directory_tree_draws_its_branches_not_their_codes(tmp_path):
    """The folders of the tree are drawn after lines and corners.  A branch
    shown as '^I^J^G' is the drawing's own code read as a control byte."""
    (tmp_path / "sub").mkdir()
    (tmp_path / ("cafe" + ACCENT + "dir")).mkdir()
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        text = w.display()
        w.key(ESC, delay=0.5)
    tree = [row[13:52] for row in text]
    assert any("sub" in row for row in tree), "the tree lacks sub:\n" + "\n".join(text)
    assert not any("^I" in row or "^N" in row or "^J" in row for row in tree), \
        "a branch is shown as control codes:\n" + "\n".join(text)
    assert any("caf\u00e9dir" in unicodedata.normalize("NFC", row)
               for row in tree), \
        "the folder's name is not whole:\n" + "\n".join(text)
