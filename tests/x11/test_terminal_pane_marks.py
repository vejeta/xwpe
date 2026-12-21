"""A program's own accent is shown in the terminal pane, on the graphical editor.

The graphical backends have no terminal to hand back to a program, so Alt-F5
interprets the captured output with libvterm and paints the cells it gives
(we_vterm.c).  A cell of that terminal holds the code points the program
sent, its letter first and then the marks that belong to it, so the pane
asked the cluster owner which of them are one character: a program that
prints a letter and a combining accent shows the accent on the letter, as the
editor's own text does, and never the letter alone.

The program prints the same word twice, once with the accent as a code point
of its own and once precomposed.  The cells of the two rows are read from the
editor's dump: the accent is in the column of its letter, and the letter
after it is in the next column.  The Wayland twin runs these bodies.

test_a_program_s_accent_is_shown
    The row the program printed with e and a combining acute holds both in
    one cell, and the row it printed precomposed reads the same way.
"""
import pytest

pytest.importorskip("pyte", reason="the dump reader needs the terminal driver's modules")

from build_config import requires_gui  # noqa: E402
from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)
from edit_model.gui_session import GuiEditSession  # noqa: E402
from gui_owner import wait_for  # noqa: E402

ACCENT = "\u0301"
MARK = "Q"                    # finds the program's own rows on the screen
WORD = MARK + "e" + ACCENT + "x"
WRITTEN = MARK + "\u00e9" + "x"     # the same word, precomposed
BUILD_S = 90                  # the build and the run, on an idle machine
SCREEN_S = 30
OUTPUT_POLL_S = 0.5           # between two looks at the User Screen
CTRL_F9 = "\033[20;5~"        # Run: build and run the program
ALT_F5 = "\033[15;3~"         # the User Screen
RETURN = "\r"
PROGRAM = (
    '#include <stdio.h>\n'
    'int main(void)\n'
    '{\n'
    '    printf("Qe\\314\\201x\\n");\n'
    '    printf("Q\\303\\251x\\n");\n'
    '    return 0;\n'
    '}\n')
PANE_ROW = {"XWPE_TEST_SOURCE": PROGRAM, "XWPE_TEST_STATE_DUMP": True}


def _row_of(dump, wanted):
    """The cells of the screen row that holds the word @wanted's letters."""
    for row, text in sorted(dump.screen.items()):
        if MARK in text and "x" in text:
            cells = dump.screen_cells(row)
            letters = [char for _col, char in cells if char in (MARK, "e", "x",
                                                                "\u00e9")]
            if letters and letters[0] == MARK and wanted[1] in letters:
                return cells
    return None


def _word_cells(cells):
    """The word's cells, counted from its first letter."""
    at = next(col for col, char in cells if char == MARK)
    return [(col - at, char) for col, char in cells
            if at <= col <= at + 2 and char != " "]


def _user_screen_once_run(ses):
    """The dump of the User Screen once it holds the program's output.

    Ctrl-F9 builds and runs in the background, so the key is answered while
    the build is still going, and on a loaded machine Alt-F5 then finds no
    output yet and says so in a box.  The event waited for is the editor's
    own answer to Alt-F5: the screen holds the precomposed word, the last
    thing the program prints.  Return closes the box (or the screen) that
    did not hold it."""
    found = []

    def shown():
        dump = ses.send([ALT_F5], timeout=SCREEN_S)
        if _row_of(dump, WRITTEN) is not None:
            found.append(dump)
            return True
        ses.send([RETURN], timeout=SCREEN_S)
        return False

    wait_for(shown, "the program's output on the User Screen", BUILD_S,
             poll=OUTPUT_POLL_S)
    return found[0]


# @scenario SC-terminal-pane-cluster-01
@requires_gui("libvterm")
@pytest.mark.parametrize("xwpe", [PANE_ROW], indirect=True)
def test_a_program_s_accent_is_shown(xwpe):
    """The pane paints the accent the program sent on its letter: one cell
    for the pair, and the letter after it in the next one."""
    ses = GuiEditSession(xwpe, "t.c")
    ses.send([CTRL_F9], timeout=BUILD_S)
    dump = _user_screen_once_run(ses)
    try:
        cells = _row_of(dump, WORD)
        assert cells is not None, "the program's word is not on the screen: %r" % (
            dump.screen,)
        assert _word_cells(cells) == [(0, MARK), (1, "e"), (1, ACCENT), (2, "x")], (
            "the pane drew %r" % (_word_cells(cells),))
        written = _row_of(dump, WRITTEN)
        assert written is not None and _word_cells(written) == [
            (0, MARK), (1, "\u00e9"), (2, "x")], (
            "the premise: the precomposed word is not drawn as one cell each: %r"
            % (_word_cells(written) if written else None,))
    finally:
        ses.send([RETURN], timeout=SCREEN_S)        # leave the User Screen
