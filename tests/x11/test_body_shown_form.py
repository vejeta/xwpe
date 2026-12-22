"""The text body shows a byte that is no character by its value, on the
graphical editor.

Twin of tests/test_body_shown_form.py for the backends that read the cells
the editor drew from its dump (we_testdump.c).  The Wayland twin runs these
bodies.
"""
import pytest

pytest.importorskip("pyte", reason="the dump reader needs the terminal driver's modules")

from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)
from edit_model.gui_session import GuiEditSession  # noqa: E402

SEED = b"q\xffw\xa9e\x85r\xc3t\xe2\x80\xaeZ end\nnext\n"
SHOWN = r"q\xffw\xa9e\x85r\xc3t\u202eZ end"
ROW = {"XWPE_TEST_SOURCE": SEED, "XWPE_TEST_STATE_DUMP": True}


# @scenario SC-body-shown-01
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_a_byte_that_is_no_character_is_shown_by_its_value(xwpe):
    """Each such byte is its \\xnn, the override its \\u202e, and the text
    after them keeps its place."""
    dump = GuiEditSession(xwpe, "t.c").last
    row = next((text for text in dump.screen.values() if "Z end" in text), None)
    assert row is not None, "the line is not on the screen: %r" % dump.screen
    assert SHOWN in row, "the bytes are not shown by their value: %r" % row
