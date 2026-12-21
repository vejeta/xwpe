"""The Messages cursor counts a letter and its accent once.

A program that runs under the debugger and prints half a line leaves the
cursor at the end of that row of Messages, where the answer the user types
will appear (e_d_cursor_at_row_end, we_debug.c).  The row's columns were
counted one per code point, so an accent of no column of its own pushed the
cursor a cell past the row's end and a wide character left it inside the row.

The program prints Qe<accent>x and waits, so its half line stays on the
screen: the cursor must stand three cells right of the row's first cell, one
for the Q, one for the letter with its accent and one for the x.

Run: WPE_BIN=$PWD/wpe pytest tests/test_messages_cluster.py
"""
import pytest

from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_screen

F7 = "\033[18~"          # Trace: starts the debug session
CTRL_G = "\x07"          # the debugger's command prefix
ACCENT = "\u0301"
MARK = "Q"               # finds the program's own row on the screen
TEXT = MARK + "e" + ACCENT + "x"
CELLS = 3                # Q, the letter with its accent, x
SETTLE_S = 20
PROGRAM = (
    '#include <stdio.h>\n'
    'int main(void)\n'
    '{\n'
    '    printf("Qe\\314\\201x");\n'
    '    fflush(stdout);\n'
    '    getchar();\n'
    '    return 0;\n'
    '}\n')


def _cursor_of_the_program_row(w):
    """(the cursor column, the row it is on) once the program's half line is
    on the screen."""
    assert wait_screen(w, MARK + "e", SETTLE_S), \
        "the program's half line never reached Messages"
    row = w.screen.cursor.y
    return w.screen.cursor.x, w.display()[row]


# @scenario SC-messages-cluster-01
@needs("gcc", "gdb")
def test_the_messages_cursor_counts_an_accent_once(tmp_path):
    """The cursor stands at the end of the program's row, counting the letter
    and its accent as the one cell they are drawn in."""
    with WpeSession(str(tmp_path), PROGRAM, filename="t.c") as w:
        w.key(F7, delay=3.0)
        w.key(CTRL_G, "r", delay=2.0)
        cursor, row = _cursor_of_the_program_row(w)
        at = row.index(MARK)
        w.key("\r", delay=1.0)                 # the program's getchar returns
        w.menu(ALT.DEBUG, "q", delay=1.0)
        assert w.alive(), "wpe died in the debug session:\n%s" % row
    assert cursor == at + CELLS, (
        "the cursor is at column %d, the row %r ends at %d" % (cursor, row, at + CELLS))
