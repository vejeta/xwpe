"""Mouse scrollbar-thumb drag for xwpe under the NATIVE Wayland backend.

Mirror of tests/x11/test_mouse_scroll.py.  The scrollbar-thumb drag
(e_scroll_drag_v/h in we_mouse.c) used the X11 pointer grab (XGrabPointer) and
the X11 event loop directly; under the native Wayland backend there is no X
display, so the drag crashed (SIGSEGV).  These tests drive the real Wayland
pointer path (wl_pointer button PRESS -> motion* -> RELEASE) via the conftest
drag() helper and assert on disk (saved_text) that the view+cursor moved -- and,
crucially, that xwpe did NOT die during the drag.
"""
import pytest

import gui_owner as owner_api

# An editor that starts with an empty window and reports its own state, which
# is what gui_owner.seed_text and keys_taken wait on.
STATE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}
UP_KEYS_TO_TOP = 70
HOME_KEYS_TO_COLUMN_0 = 1       # Home: the start of the line, one key, not 300 Left keys


def _seed_lines(xwpe, n=50):
    """Type n short numbered lines so the editor gets a vertical scrollbar.
    Returns when the editor shows them, with the number of keys it has taken."""
    text = "".join("L%02dxxxx\n" % i for i in range(n))
    return owner_api.seed_text(xwpe, text, "the numbered lines")


def _to_top(xwpe, taken):
    """Move the cursor to the first line and return once the editor has taken
    those keys (@taken: the keys it had taken before)."""
    return owner_api.send_keys_paced(xwpe, "Up", UP_KEYS_TO_TOP, taken,
                                     "the Up keys")


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_vscrollbar_thumb_drag_scrolls(xwpe):
    """Dragging the vertical scrollbar thumb to the bottom moves the view and
    the cursor far down -- a typed marker lands near the end of the file."""
    _to_top(xwpe, _seed_lines(xwpe))
    xwpe.drag(1019, 70, 1019, 480)          # vertical thumb: top -> bottom
    xwpe.type("ZMARK")
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died during scrollbar-thumb drag (Wayland)"
    lines = xwpe.saved_text().splitlines()
    idx = next((k for k, ln in enumerate(lines) if "ZMARK" in ln), -1)
    assert idx > 15, \
        "dragging the thumb to the bottom should move the view+cursor far down; " \
        "ZMARK landed at line %d of %d" % (idx, len(lines))
    assert any("L00xxxx" in ln for ln in lines), "early content should be intact"


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_hscrollbar_thumb_drag_scrolls(xwpe):
    """Dragging the horizontal scrollbar thumb right moves the view and cursor
    far right -- a typed marker lands at a high column."""
    taken = owner_api.seed_text(xwpe, "H" * 300, "the long line")
    owner_api.send_keys_paced(xwpe, "Home", HOME_KEYS_TO_COLUMN_0, taken,
                              "the Home key")    # cursor -> column 0
    xwpe.drag(220, 516, 850, 516)           # horizontal thumb: left -> right
    xwpe.type("HMARK")
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died during horizontal scrollbar drag (Wayland)"
    marked = [ln for ln in xwpe.saved_text().splitlines() if "HMARK" in ln]
    assert marked, "HMARK not found in the saved file"
    col = marked[0].index("HMARK")
    assert col > 30, \
        "dragging the horizontal thumb right should move the view+cursor far " \
        "right; HMARK landed at column %d" % col
