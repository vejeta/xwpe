"""The bottom row names the whole path of the frame under the cursor (X11).

Stopped two calls deep, Ctrl-G K opens the Stack window, whose rows read
"at p.c:3" by the file's last name.  The bottom row, in place of the key
hints, names the whole path and line of the frame under the cursor, and
follows the cursor from frame to frame.  Two kinds of evidence, both read
here: the trace line the editor writes once for each change of what the row
says, and the pixels of the status row, which differ between the hints, the
first frame's path and the second's.  A click on the row while it names a
path runs no entry of the bar that the path covers: the Stack window stays.
The terminal rows are in tests/test_debugger_integration.py; the Wayland
twin (tests/wayland/test_stack_bottom_row.py) runs this body.
"""
import os

import pytest
from host_tools import needs

from conftest import changed_pixels
from test_debug_answer_wait import (
    MIN_BAR_PIXELS, STOP_GREEN, STOP_TIMEOUT_S, _count, _go_to_line, _wait)

TRACE = "ui.trace"
CURSOR_ROW = "cursor-row "
HINTS_ROW = "-"
BREAK_LINE = 3                    # return v * v;  in leaf
STATUS_ROW_PIXELS = 24            # the bottom strip: the status row
HINTS_TO_PATH_PIXELS = 500        # a whole row of text against another
FRAME_TO_FRAME_PIXELS = 20        # "p.c:3" against "p.c:7"
SAME_SCREEN_PIXELS = 200          # the desk above the status row, unchanged
CLICK_STEP_PX = 36                # about two cells along the bottom row
CLICK_MARGIN_PX = 8
PROG = (
    "int leaf(int v)\n"
    "{\n"
    "  return v * v;\n"
    "}\n"
    "int mid(int v)\n"
    "{\n"
    "  return leaf(v) + 1;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  return mid(3);\n"
    "}\n"
)
SESSION = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_SOURCE": PROG}


def _bottom_strip(img):
    w, h = img.size
    return img.crop((0, h - STATUS_ROW_PIXELS, w, h))


def _desk(img):
    w, h = img.size
    return img.crop((0, 0, w, h - STATUS_ROW_PIXELS))


def _rows(xwpe):
    """The texts after "cursor-row " the editor traced, in order."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    if not os.path.exists(path):
        return []
    with open(path) as fh:
        return [line.rstrip("\n")[len(CURSOR_ROW):] for line in fh
                if line.startswith(CURSOR_ROW)]


def _last_row(xwpe):
    rows = _rows(xwpe)
    return rows[-1] if rows else None


def _stopped_in_leaf(xwpe):
    """Breakpoint in leaf, Ctrl-G R, and wait for the stop's green bar."""
    _go_to_line(xwpe, BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    assert _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
                 STOP_TIMEOUT_S), "the stop should be drawn as the green bar"


def _click_along_the_bottom_row(xwpe, size):
    """One click every CLICK_STEP_PX on the bottom row, so whatever entry the
    bar had under the path is hit whatever the font is."""
    y = size[1] - CLICK_MARGIN_PX
    for x in range(CLICK_MARGIN_PX, size[0], CLICK_STEP_PX):
        xwpe.click(x, y, delay=0.3)


# @scenario SC-debug-33
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_the_bottom_row_follows_the_cursor_over_the_stack_frames(xwpe):
    """The path of frame #0, then of frame #1 after Down, each one trace line
    and different pixels on the status row; Alt-1 brings the hints back."""
    name = os.path.basename(xwpe.srcfile)
    _stopped_in_leaf(xwpe)
    hints = _bottom_strip(xwpe.screenshot())
    xwpe.key("ctrl+g", "k", delay=0.8)
    assert _wait(lambda: (_last_row(xwpe) or "").endswith(name + ":3"),
                 STOP_TIMEOUT_S), \
        "frame #0's path should be traced: %s" % _rows(xwpe)
    first = _bottom_strip(xwpe.screenshot())
    assert changed_pixels(hints, first) > HINTS_TO_PATH_PIXELS, \
        "the status row should show the path in place of the hints"
    xwpe.key("Down", delay=0.6)
    assert _wait(lambda: (_last_row(xwpe) or "").endswith(name + ":7"),
                 STOP_TIMEOUT_S), \
        "frame #1's path should be traced: %s" % _rows(xwpe)
    second = _bottom_strip(xwpe.screenshot())
    assert changed_pixels(first, second) > FRAME_TO_FRAME_PIXELS, \
        "the status row should change from one frame to the next"
    xwpe.key("alt+1", delay=0.8)
    assert _wait(lambda: _last_row(xwpe) == HINTS_ROW, STOP_TIMEOUT_S), \
        "the hints should be traced when the source window is on top: %s" \
        % _rows(xwpe)
    assert len(_rows(xwpe)) == 3, \
        "one trace line for each change of the row: %s" % _rows(xwpe)


# @scenario SC-debug-33
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_a_click_on_the_bottom_row_runs_no_entry_while_it_names_a_path(xwpe):
    """Clicks along the whole row, where the bar had Close and Quit under the
    path: the editor runs, the Stack window is still the desk, the path is
    still on the row and was traced once."""
    name = os.path.basename(xwpe.srcfile)
    _stopped_in_leaf(xwpe)
    xwpe.key("ctrl+g", "k", delay=0.8)
    assert _wait(lambda: (_last_row(xwpe) or "").endswith(name + ":3"),
                 STOP_TIMEOUT_S), "the path should be traced: %s" % _rows(xwpe)
    before = xwpe.screenshot()
    _click_along_the_bottom_row(xwpe, before.size)
    after = xwpe.screenshot()
    assert xwpe.proc.poll() is None, "a click on the path ended the editor"
    assert changed_pixels(_desk(before), _desk(after)) < SAME_SCREEN_PIXELS, \
        "a click on the path changed the desk (closed the window?)"
    assert changed_pixels(_bottom_strip(before), _bottom_strip(after)) \
        < FRAME_TO_FRAME_PIXELS, "the path should still be on the row"
    assert len(_rows(xwpe)) == 1, \
        "the clicks changed what the row says: %s" % _rows(xwpe)
