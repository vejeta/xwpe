"""Native Wayland: the resize walk reads no key, and says "no memory" at the
next read.

The X11 row (tests/x11/test_macos_resize.py, L-R6) shows it inside a hook the
macOS window system layer runs from an Xlib call; the terminal row is
tests/test_walk_no_memory_ncurses.py.  The code they pin is shared by every
backend: the layout owner keeps what the walk could not draw
(wpe_layout_note_no_memory) and the key reader's top says it once
(wpe_layout_say_pending), so a box that waits for a key is never opened from
inside a repaint.  Here the compositor's new size reaches the walk through
the reader's own apply point, and the seam XWPE_TEST_FAULT=view-in-walk:1
refuses the first view the walk makes.

RED where the walk says it itself (wpe_layout_note_no_memory always returning
0): an error box opens between "layout resized" and the end of the walk and
the reader's line "layout says no memory for ..." never appears.
"""
import pytest

import gui_owner as owner_api

RESIZE_TO = (640, 400)
WALK = "layout resized from"
SAID = "layout says no memory for"
BOX_OPENED = "modal enter"
CLOSE_KEY = "Escape"
TRACE_S = 20.0
WALK_ENV = {"XWPE_TEST_UI_TRACE": True, "XWPE_TEST_FAULT": "view-in-walk:1"}


def _trace(xwpe):
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _first(lines, prefix, after=0):
    """Index of the first line at or after @after that starts with @prefix."""
    for i in range(after, len(lines)):
        if lines[i].startswith(prefix):
            return i
    return None


def _said_or_opened(xwpe):
    """The lines once the reader said the sentence, or a box opened after the
    walk began (the failure this row names)."""
    lines = _trace(xwpe)
    walk = _first(lines, WALK)
    if walk is None:
        return None
    if _first(lines, SAID) is not None or _first(lines, BOX_OPENED, walk) is not None:
        return lines
    return None


@pytest.mark.parametrize("xwpe", [WALK_ENV], indirect=True)
def test_the_walk_says_no_memory_at_the_next_read_not_inside_itself(xwpe):
    xwpe.door.resize(xwpe.wid, RESIZE_TO[0], RESIZE_TO[1])
    lines = owner_api.wait_for(lambda: _said_or_opened(xwpe),
                               "the sentence of the refused view", TRACE_S,
                               state_fn=lambda: "\n".join(_trace(xwpe)))
    walk = _first(lines, WALK)
    said = _first(lines, SAID)
    end = len(lines) if said is None else said
    opened = [line for line in lines[walk:end] if line.startswith(BOX_OPENED)]
    assert said is not None and not opened, \
        "a box opened inside the walk (%s) before the reader said it:\n%s" % (
            opened, "\n".join(lines))
    owner_api.wait_for(lambda: _first(_trace(xwpe), BOX_OPENED, said) is not None,
                       "the error box of the sentence", TRACE_S,
                       state_fn=lambda: "\n".join(_trace(xwpe)))
    xwpe.key(CLOSE_KEY, delay=0.6)
    assert xwpe.proc.poll() is None, "the editor ended after the sentence"
