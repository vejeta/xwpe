"""The Messages cursor stands where the row's text ends on the screen.

A program that runs under the debugger and prints half a line leaves the
cursor at the end of that row of Messages, where the answer the user types
will appear (e_d_cursor_at_row_end, we_debug.c).  The row's columns were
counted by a rule of their own while the window draws the row with the walk
every text window uses, which draws a letter with its accents in one cell.
Counting the letter and its accent once puts the cursor on the cell right
after the row's last character.

The program prints Qe<accent>x and waits, so its half line stays on the
screen: the cursor must stand on the cell right after the x, however many
cells the window draws the letter and its accent in.

Run: WPE_BIN=$PWD/wpe pytest tests/test_messages_cluster.py
"""
import unicodedata

import pytest

from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_screen

F7 = "\033[18~"          # Trace: starts the debug session
CTRL_G = "\x07"          # the debugger's command prefix
ACCENT = "\u0301"
MARK = "Q"               # finds the program's own row on the screen
LAST = "x"               # the last character of the program's row
SETTLE_S = 20
PROGRAM = (
    '#include <stdio.h>\n'
    'int main(void)\n'
    '{\n'
    '    printf("%s");\n'
    '    fflush(stdout);\n'
    '    getchar();\n'
    '    return 0;\n'
    '}\n')
ACCENT_ROW = "Qe\\314\\201x"     # Q, e and its accent, x (C escapes)


def _cursor_of_the_program_row(w):
    """(the cursor column, the row's cells) once the program's half line is
    on the screen.  A cell is what the terminal holds in it: a letter with
    the accents drawn on it, or a blank that carries an accent alone."""
    assert wait_screen(w, MARK, SETTLE_S), \
        "the program's half line never reached Messages"
    y = w.screen.cursor.y
    cells = [w.screen.buffer[y][x].data for x in range(w.screen.columns)]
    return w.screen.cursor.x, cells


def _row_and_cursor(workdir, printed):
    """(the cursor column, the row's cells from its Q, the column of its x)
    while the program that printed @printed waits for its answer."""
    with WpeSession(workdir, PROGRAM % printed, filename="t.c") as w:
        w.key(F7, delay=3.0)
        w.key(CTRL_G, "r", delay=2.0)
        cursor, cells = _cursor_of_the_program_row(w)
        at = cells.index(MARK)
        last = cells.index(LAST, at)
        w.key("\r", delay=1.0)                 # the program's getchar returns
        w.menu(ALT.DEBUG, "q", delay=1.0)
        assert w.alive(), "wpe died in the debug session:\n%r" % cells
    return cursor, cells[at:last + 2], last


# @scenario SC-messages-cluster-01
@needs("gcc", "gdb")
def test_the_messages_cursor_counts_an_accent_once(tmp_path):
    """The cursor stands right after the program's row, counting the letter
    and its accent as the cells the window draws them in."""
    cursor, row, last = _row_and_cursor(str(tmp_path), ACCENT_ROW)
    shown = [c.encode("unicode_escape") for c in row]
    assert unicodedata.normalize("NFD", row[1]) == "e" + ACCENT, (
        "the premise: the accent rides in the letter's cell, in %r" % shown)
    assert cursor == last + 1, (
        "the cursor is at column %d, the row %r ends at %d" % (cursor, shown, last + 1))
