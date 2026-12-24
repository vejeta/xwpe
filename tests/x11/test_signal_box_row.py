"""The bottom row under the box of a program that died of a signal (X11).

A program stopped by a signal shows its box at the key loop's turn.  The
bottom row must not name the stepping keys under that box, where they do
nothing; it names the box's own keys instead, and when the box is gone the
stepping bar is back.  The row reads the bottom strip of the screen as
pixels; the terminal row (tests/test_debugger_integration.py) reads the
words.  The Wayland twin (tests/wayland/test_signal_box_row.py) runs this body.
"""
import os

import pytest
from host_tools import needs

from conftest import changed_pixels
from gui_owner import holds_within

TRACE = "ui.trace"
START_WAIT_S = 60
NOTICE_QUIET_LINE = "a second of silence is over"   # the editor's line when a box has had its second
SEGV_SOURCE = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int *p = 0;\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    "  *p = 1;\n"
    "  return 0;\n"
    "}\n")
BREAK_LINE = 5
SEGV = {"XWPE_TEST_FILE": "p.c", "XWPE_TEST_SOURCE": SEGV_SOURCE, "XWPE_UI_TRACE": TRACE}
ROW_FRACTION = 0.022       # the strip of the screen's bottom edge that holds the bottom row's glyphs
SAME_PIXELS = 30           # two pictures of one bar differ by less than this
WORDS_PIXELS = 200         # a row that names keys has far more glyph pixels than this


def _traced(xwpe):
    """The lines of the editor's UI trace, in order."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    try:
        with open(path) as fh:
            return [line.rstrip("\n") for line in fh]
    except OSError:
        return []


def _wait(predicate, event):
    return holds_within(predicate, event, START_WAIT_S, poll=0.2)


def _bottom_row(xwpe):
    """The strip of the screen's bottom edge, as a picture."""
    image = xwpe.screenshot()
    width, height = image.size
    return image.crop((0, int(height * (1 - ROW_FRACTION)), width, height))


def _glyph_pixels(strip):
    """How many pixels of the strip differ from its own background."""
    background = strip.getpixel((0, 0))
    from PIL import Image
    return changed_pixels(strip, Image.new(strip.mode, strip.size, background))


# @scenario SC-debug-46
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [SEGV], indirect=True)
def test_a_signal_box_leaves_the_bottom_row_naming_no_stepping_key(xwpe):
    for _ in range(BREAK_LINE - 1):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: "stop shown line %d" % BREAK_LINE in _traced(xwpe),
                 "the stop at the breakpoint"), _traced(xwpe)
    stepping = _bottom_row(xwpe)
    assert _glyph_pixels(stepping) > WORDS_PIXELS, "the stepping bar names its keys"
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: NOTICE_QUIET_LINE in _traced(xwpe), "the signal's box and its quiet second"), \
        _traced(xwpe)
    under = _bottom_row(xwpe)
    assert changed_pixels(stepping, under) > SAME_PIXELS, "under the box the row still names the stepping keys"
    assert _glyph_pixels(under) > WORDS_PIXELS, "under the box the row is empty"
    xwpe.key("Return", delay=0.6)
    assert _wait(lambda: changed_pixels(stepping, _bottom_row(xwpe)) < SAME_PIXELS,
                 "the stepping bar to be back once the box is gone")
