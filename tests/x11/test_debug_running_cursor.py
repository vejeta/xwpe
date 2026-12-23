"""The cursor stays in the window the user types in while the program runs (X11).

A debug session that runs the program keeps the Watches window open beside
the source.  Adding a watch draws that window, and the cursor block of the
editor was left standing in it, on the row under the watches, though the
keys still go to the source: two places looked active.  Wayland keeps the
cursor in the source; the row reads the screen as pixels and finds no solid
cursor block under the watches.
"""
import os
import sys

import pytest
from host_tools import needs

from conftest import changed_pixels

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_menu_debug import BLOCKED_PROG, BREAK_LINE, RUN_TIMEOUT_S, _gdb, _wait  # noqa: E402

needs_tools = needs("gdb", "gcc")      # the display tools are the fixture's: tests/x11/conftest.py REQUIRED_BINS

SETTLE_S = 10
# The Watches window sits in the bottom part of the screen; its first row
# holds the watch, so the rows below it are empty and hold no yellow at all
# unless the cursor block (the editor's text colour inverted) is there.
BELOW_WATCH_FROM = 0.77
BELOW_WATCH_TO = 0.92
YELLOW_MIN, BLUE_MAX = 200, 90
BLOCK_PIXELS = 60            # a cell of the cursor is far more than this


def _yellow_pixels_under_the_watches(image):
    width, height = image.size
    top, bottom = int(height * BELOW_WATCH_FROM), int(height * BELOW_WATCH_TO)
    found = 0
    for y in range(top, bottom):
        for x in range(width):
            r, g, b = image.getpixel((x, y))[:3]
            if r >= YELLOW_MIN and g >= YELLOW_MIN and b <= BLUE_MAX:
                found += 1
    return found


def _picture_settled(xwpe):
    """A screenshot that two looks in a row agree on."""
    seen = []

    def settled():
        seen.append(xwpe.screenshot())
        return len(seen) > 1 and changed_pixels(seen[-2], seen[-1]) == 0

    assert _wait(settled, SETTLE_S, "the screen to stop changing")
    return seen[-1]


# @scenario SC-debug-02
@needs_tools
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": BLOCKED_PROG}], indirect=True)
def test_no_cursor_block_stands_in_the_watches_while_the_program_runs(xwpe):
    """The program runs (it waits on its input), a watch is added: the
    cursor belongs to the source window, so nothing solid and yellow is
    drawn under the watch."""
    for _ in range(BREAK_LINE - 1):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b")
    xwpe.key("ctrl+g", "r")
    started = os.path.join(os.path.dirname(xwpe.srcfile), "started.txt")
    assert _wait(lambda: os.path.exists(started), RUN_TIMEOUT_S), \
        "the program should build, start under gdb and run"
    assert _gdb(xwpe), "gdb should be running"
    xwpe.key("ctrl+g", "w")
    xwpe.key("x", "Return")
    picture = _picture_settled(xwpe)
    blocks = _yellow_pixels_under_the_watches(picture)
    assert blocks < BLOCK_PIXELS, \
        "a cursor block stands in the Watches window (%d yellow pixels under the watch)" % blocks
