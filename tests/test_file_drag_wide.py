"""A wide letter painted over and painted back, on the terminal.

The screen's grid draws a wide letter in two cells: the letter's own cell and
the blank that carries its right half.  A surface that paints over those cells
and later paints them back, a file name carried over a list row by the pointer
or a list scrolled away from and back to an entry, must show what its own text
has there again: no half of a wide letter stays where it was drawn.

The rows read the screen as cells, not as the text pyte renders: its display
leaves out the cell after a wide letter, so a column counted on it is not the
column on the screen.
"""
import os

from wcwidth import wcwidth

from wpe_driver import WpeSession

F3 = "\033OR"                     # opens the File-Manager
TAB = "\t"                        # one Tab focuses the Files panel
END = "\x1b[4~"                   # the list's last entry
HOME = "\x1b[1~"                  # the list's first entry
SETTLE_S = 0.8
SEED = "int x;\n"
WIDE_NAME = "中文.txt"            # two wide letters, then ASCII
WIDE_LETTER = "中"                # the first wide letter of the name
PLAIN_NAME = "ascii.txt"
MANY_FILES = 29                   # ASCII names, so the list scrolls
FIRST_NAME = "f00"                # the first of them, and the list's top row
LIST_ROWS = 10                    # the rows of names the Files panel shows


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _row_cells(w, row):
    """The cells of screen row @row (1-based), one text per screen column."""
    line = w.screen.buffer[row - 1]
    return [line[x].data for x in range(w.screen.columns)]


def _aligned(cells):
    """Cells as one text a column of them points into: a cell a wide letter
    covers is the letter and a blank, so the text has one character per
    screen column."""
    return "".join(cell if cell else " " for cell in cells)


def _screen(w):
    rows = [_row_cells(w, row) for row in range(1, w.screen.lines + 1)]
    return "\n".join("%2d|%s|" % (number, _aligned(cells))
                     for number, cells in enumerate(rows, start=1))


def _make_files(workdir):
    for name in (WIDE_NAME, PLAIN_NAME):
        with open(os.path.join(workdir, name), "w") as handle:
            handle.write("x\n")


def _make_many_files(workdir):
    """A folder the list scrolls in: @MANY_FILES ASCII names of one length,
    all starting with the same letter, and the wide name last of them."""
    for number in range(MANY_FILES):
        with open(os.path.join(workdir, "f%02d" % number), "w") as handle:
            handle.write("x\n")
    with open(os.path.join(workdir, WIDE_NAME), "w") as handle:
        handle.write("x\n")


def _open_files_panel(w):
    """The File-Manager open with the Files panel focused."""
    w.key(F3, delay=1.0)
    w.key(TAB, delay=0.6)
    shown = _screen(w)
    assert "File-Manager" in shown, "the File-Manager did not open:\n" + shown


def _cells_of(name):
    """The cells @name is drawn in: a wide letter is its own cell and the
    blank cell that carries its right half."""
    cells = []
    for letter in name:
        cells.append(letter)
        if wcwidth(letter) > 1:
            cells.append("")
    return cells


def _name_cell(w, name):
    """The 1-based (col, row) of @name's first cell in the Files panel."""
    want = _cells_of(name)
    for row in range(1, w.screen.lines + 1):
        cells = _row_cells(w, row)
        for col in range(len(cells) - len(want) + 1):
            if cells[col:col + len(want)] == want:
                return col + 1, row
    raise AssertionError("no cell holds %r:\n%s" % (name, _screen(w)))


def _row_pair(number, want, shown):
    """The two states of one row, one under the other, for a failure line."""
    return ("row %d wanted: |%s|\nrow %d shown:  |%s|"
            % (number, _aligned(want), number, _aligned(shown)))


def test_a_carried_wide_name_leaves_the_row_it_left_as_the_list_has_it(tmp_path):
    """A wide name pressed and carried two rows down, one row at a time: the
    row the name left shows the list's own cells again, with no half of the
    carried name left on it."""
    _make_files(str(tmp_path))
    with WpeSession(str(tmp_path), SEED) as w:
        _open_files_panel(w)
        col, row = _name_cell(w, WIDE_NAME)
        # A first press and release makes the name the list's current entry:
        # only the current entry's name is carried by a drag.
        w.key(_sgr(0, col, row), delay=SETTLE_S)
        w.key(_sgr(0, col, row, press=False), delay=SETTLE_S)
        want_left = _row_cells(w, row + 1)
        want_released = _row_cells(w, row + 2)
        # Carry it: press again on the name, one row down, then one more.
        w.key(_sgr(0, col, row), delay=SETTLE_S)
        w.key(_sgr(32, col, row + 1), delay=SETTLE_S)
        w.key(_sgr(32, col, row + 2), delay=SETTLE_S)
        left = _row_cells(w, row + 1)
        w.key(_sgr(0, col, row + 2, press=False), delay=SETTLE_S)
        released = _row_cells(w, row + 2)
        assert left == want_left, (
            "the row the carried name left does not show the list's cells:\n"
            + _row_pair(row + 1, want_left, left) + "\n" + _screen(w))
        assert released == want_released, (
            "the row the carried name was let go on does not show the list's"
            " cells:\n" + _row_pair(row + 2, want_released, released)
            + "\n" + _screen(w))


def test_a_scrolled_list_row_that_takes_its_old_name_back_is_repainted(tmp_path):
    """A list scrolled to its last entry, which has a wide letter, and back
    to its first: the bottom row shows the name it had before the scroll
    again.  The list repaints its own rows and marks no area dirty, so what
    puts the old name back is the refresh's picture of what the terminal
    shows, the same picture a carried name is put back from."""
    _make_many_files(str(tmp_path))
    with WpeSession(str(tmp_path), SEED) as w:
        _open_files_panel(w)
        top = _name_cell(w, FIRST_NAME)[1]
        want = [_row_cells(w, row) for row in range(top, top + LIST_ROWS)]
        w.key(END, delay=SETTLE_S)
        scrolled = _screen(w)
        assert WIDE_LETTER in scrolled, (
            "the scroll did not bring the wide name into the list:\n"
            + scrolled)
        w.key(HOME, delay=SETTLE_S)
        back = [_row_cells(w, row) for row in range(top, top + LIST_ROWS)]
        assert back == want, (
            "the list rows are not what they were before the scroll:\n"
            + _row_pair(top + LIST_ROWS - 1, want[-1], back[-1])
            + "\n" + _screen(w))
