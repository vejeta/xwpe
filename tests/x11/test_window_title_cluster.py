"""A window's title counts a letter and its accent once, on the graphical editor.

Twin of tests/test_window_title_cluster.py for the rows that read the title
from the dump's screen rows (we_testdump.c): the cells the editor drew, not a
terminal.  The Wayland twin runs these bodies.

test_a_title_counts_an_accent_once
    The title of a file named e<accent>.txt holds the accent on its letter,
    in the one cell they are drawn in, and no blank cell between the two.
"""
import pytest

pytest.importorskip("pyte", reason="the dump reader needs the terminal driver's modules")

from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)
from edit_model.gui_session import GuiEditSession  # noqa: E402

ACCENT = "\u0301"
NAME = "e" + ACCENT + ".txt"
ACCENT_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
              "XWPE_TEST_FILE": NAME}


@pytest.mark.parametrize("xwpe", [ACCENT_ROW], indirect=True)
def test_a_title_counts_an_accent_once(xwpe):
    """The title read from the drawn cells is the name as the file holds it:
    the accent is on its letter, not in a cell of its own."""
    dump = GuiEditSession(xwpe, NAME).last
    got = dump.frame_title(dump.top)
    assert got == NAME, "the cells hold %r, the name is %r" % (got, NAME)
