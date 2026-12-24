"""A field keeps what the user typed across a resize (X11).

The terminal rows (tests/test_field_resize.py) hold what the field shows; this
row holds that the graphical display's resize reaches the field the same way:
Find, "ab" typed, the window resized, "cd" typed.  The file holds "cd abcd" and
the search lands on the match, so the letter typed next goes where the match
is: past the first three bytes when the field says abcd, at the start when the
resize made it cd.

The Wayland twin runs the body of this module (tests/wayland/test_field_resize.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_field_resize.py
"""
import pytest

from conftest import wait_for

BIGGER = (1000, 700)
FIRST_BYTE_OF_THE_MATCH = 3


TRACE = "ui.trace"


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; on X11 the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


# @scenario SC-field-resize-09
@pytest.mark.parametrize("xwpe", [{"XWPE_UI_TRACE": TRACE}], indirect=True)
def test_find_keeps_ab_across_a_resize(xwpe, tmp_path):
    """Search > Find, ab, a resize, cd, Enter: the match is abcd (the next
    letter lands at or after byte 3), not the cd at the start of the line."""
    xwpe.type("cd abcd")
    xwpe.key("Home")
    xwpe.menu("s", "f")
    xwpe.type("ab")
    _resize(xwpe, *BIGGER, str(tmp_path / TRACE))       # the editor takes it in order, before the keys typed next
    wait_for(lambda: xwpe.proc.poll() is None, "the editor to be alive", 3.0)
    xwpe.type("cd")
    xwpe.key("Return", delay=1.0)
    xwpe.type("#")
    xwpe.save()
    text = xwpe.saved_text()
    assert "#" in text, text
    assert text.index("#") >= FIRST_BYTE_OF_THE_MATCH, text
