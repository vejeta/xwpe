"""A breakpoint the debugger has not confirmed is drawn as an outline (X11/Xft).

The bar of a confirmed breakpoint is black text on red; one the debugger has
not confirmed yet (set while the program runs, until the next stop) is the same
red as the text colour on the editor's own background, so the user sees at a
glance which marks the debugger really has.  The terminal rows are in
tests/test_debugger_integration.py; these read the pixels the graphical
backends draw, which is where the colour entry has to end up whatever the
backend.

The Wayland twin (tests/wayland/test_breakpoint_hollow.py) runs the same
bodies; the one that needs a debug session skips there, as the Pause row of
test_menu_debug.py does, and the dialog row runs on both.
"""
import os
import sys

import pytest
from host_tools import needs
from PIL import Image, ImageChops

from conftest import _sleep, wait_for

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))

# The palette entries the colour scheme names, as the backends draw them.
RED3 = (205, 0, 0)              # entry 1: the breakpoint bar, the hollow text
EDITOR_BG = (72, 61, 139)       # entry 4: the editor's background
STOP_GREEN = (0, 255, 0)        # entry 10: the stop line's bar
STOP_SAMPLE = "Stop at Breakpoint"
STOP_SAMPLE_CELLS = len(STOP_SAMPLE)
UNCONFIRMED_SAMPLE_CELLS = len("An unconfirmed Breakpoint")
FRAME_CYAN = (0, 197, 205)      # the colour of the example pane's frame; the
                                # palette beyond it holds a swatch of the stop
                                # line's green too
MIN_BAR_PIXELS = 60             # a sample bar is a dozen cells wide
MIN_TEXT_PIXELS = 10           # glyph pixels in the outline's own colour:
                                # anti-aliasing leaves few at the exact red
SOLID_OVER_HOLLOW = 2           # the bar has this many times the red pixels
RUN_TIMEOUT_S = 40
TICK_PAUSE_WAIT_S = 10

# A program that writes a counter to a file ten times a second, as the Pause
# row of test_menu_debug.py has it: the file stops changing while gdb holds it.
# The counter is written by a ticker (tests/program_gate.py): the program
# waits at the gate, so its own clock never races the row's wait.  The body
# of the ticker keeps its own lines, so the row has a line to break on.
TICK_BODY = (
    '\n'
    '    FILE *f = fopen("tick.txt", "w");\n'
    '    fprintf(f, "%d", i);\n'
    '    fclose(f)'
)
TICK_LAST = 'FILE *g = fopen("tick.txt", "w"); fprintf(g, "%d", i); fclose(g)'


def _make_tick_prog(gate):
    """The ticking program, with the gate's folder in it."""
    return gate.fill_with(
        "#include <stdio.h>\n"
        "#include <unistd.h>\n"
        "int main(void)\n"
        "{\n"
        "  @@GATE@@\n"
        "  return 0;\n"
        "}\n",
        gate.ticker_line("c", TICK_BODY, TICK_LAST)
    )


CURSOR_TEXT = "f = fopen"       # the fopen inside the ticker's body (line 6 of
                                # the file; the exit's `g = fopen` is not it)


def _count(img, rgb):
    """How many pixels of @img are exactly @rgb."""
    colours = img.getcolors(maxcolors=img.width * img.height) or []
    return sum(count for count, px in colours if px == rgb)


def _tick(xwpe):
    path = os.path.join(os.path.dirname(xwpe.srcfile), "tick.txt")
    try:
        with open(path) as fh:
            text = fh.read().strip()
    except OSError:
        return None
    return int(text) if text.isdigit() else None


def _ticks_move(xwpe):
    before = _tick(xwpe)
    _sleep(1.5)
    after = _tick(xwpe)
    return before is not None and after is not None and after != before


def _find(xwpe, text):
    """Search > Find: put the cursor on the first place @text is.  The row
    stands on the line of the file by what the line says: the gate's line is
    long (it holds the gate's folder), so it wraps over screen rows, and a
    line number counted in screen rows would land on the wrong line."""
    xwpe.menu("s", "f", delay=0.6)
    xwpe.type(text, delay=0.4)
    xwpe.key("Return", delay=0.6)


@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": _make_tick_prog,
                                   "XWPE_TEST_GATE": "c"}],
                         indirect=True)
def test_a_breakpoint_set_while_running_stops_the_program_there(xwpe):
    """A breakpoint set on the loop gdb's program runs is applied at once:
    gdb is interrupted, told and let run on, and the program stops on the
    line at its next pass, without a Pause: the counter stops and the stop
    line's green bar is drawn."""
    xwpe.key("ctrl+g", "r", delay=2.0)          # to the start of main
    xwpe.key("ctrl+g", "r", delay=1.0)          # run on
    wait_for(lambda: _ticks_move(xwpe),
             "the program to run under gdb and write its counter",
             RUN_TIMEOUT_S)
    _find(xwpe, CURSOR_TEXT)
    xwpe.key("ctrl+g", "b", delay=1.0)
    wait_for(lambda: not _ticks_move(xwpe),
             "the breakpoint set while running to stop the program",
             TICK_PAUSE_WAIT_S)
    _sleep(1.0)
    assert _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS, \
        "the stop on the line should be drawn as the green bar"


def _wide_rows(img, rgb):
    """The rows of @img that hold at least MIN_BAR_PIXELS pixels of @rgb
    (single glyphs, window buttons and the palette's swatches are too narrow
    to count), as (row number, that row's pixels) pairs."""
    pixels = img.load()
    found = []
    for y in range(img.height):
        row = [pixels[x, y] for x in range(img.width)]
        if sum(1 for px in row if px == rgb) >= MIN_BAR_PIXELS:
            found.append((y, row))
    return found


def _example_box(img):
    """The dialog's example pane, wherever the dialog is placed: from the
    window's left edge to the pane's own frame, which is the first pixel of
    the frame colour to the right of the stop line's bar on the bar's middle
    row.  The palette, with its swatch of the same green, lies beyond that
    frame.  Without a bar the whole picture is returned, and the caller's
    assertion says the bar is missing."""
    rows = _wide_rows(img, STOP_GREEN)
    if not rows:
        return img
    _, row = rows[len(rows) // 2]
    bar_left = row.index(STOP_GREEN)
    frame = [x for x in range(bar_left, len(row)) if row[x] == FRAME_CYAN]
    if not frame:
        return img
    return img.crop((0, 0, frame[0], img.height))


def _bar_box(img, rgb):
    """The box of the one wide bar of colour @rgb in @img: the rows that hold
    at least MIN_BAR_PIXELS pixels of it (single glyphs and window buttons in
    the same green are too narrow to count), and the columns they cover."""
    diff = ImageChops.difference(img, Image.new("RGB", img.size, rgb))
    mask = diff.convert("L").point(lambda p: 255 if p == 0 else 0)
    data = mask.tobytes()
    rows = [y for y in range(mask.height)
            if sum(1 for v in data[y * mask.width:(y + 1) * mask.width]
                   if v) >= MIN_BAR_PIXELS]
    if not rows:
        return None
    left, _, right, _ = mask.crop((0, rows[0], mask.width,
                                   rows[-1] + 1)).getbbox()
    return (left, rows[0], right, rows[-1] + 1)


def test_the_colours_dialog_samples_the_unconfirmed_breakpoint(xwpe):
    """Options > Adjust Colors > Editor Colors draws a sample line below the
    stop line's: red text on the editor's blue, not a red bar like the
    confirmed breakpoint's sample above it."""
    xwpe.menu("o", "a", delay=0.8)
    xwpe.key("Return", delay=1.0)
    img = _example_box(xwpe.screenshot())
    box = _bar_box(img, STOP_GREEN)
    assert box is not None, "the stop line's sample bar should be on screen"
    left, top, right, bottom = box
    cell_w = (right - left) / STOP_SAMPLE_CELLS
    cell_h = bottom - top
    width = int(cell_w * UNCONFIRMED_SAMPLE_CELLS)
    hollow = img.crop((left, bottom, left + width, bottom + cell_h))
    solid = img.crop((left, top - cell_h, left + width, top))
    text = _count(hollow, RED3)
    assert text >= MIN_TEXT_PIXELS, \
        "the unconfirmed sample should show red text, got %d red pixels" % text
    assert _count(hollow, EDITOR_BG) > text, \
        "the unconfirmed sample should sit on the editor's background"
    assert _count(solid, RED3) >= SOLID_OVER_HOLLOW * text, \
        "the confirmed sample above should be the solid bar"
