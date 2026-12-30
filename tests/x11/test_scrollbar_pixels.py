"""The fluid pixel scrollbar's thumb, read from the screenshot (X11; the native
Wayland twin is tests/wayland/test_scrollbar_pixels.py).

Both graphical editors draw a text window's scrollbar as pixels over the cells
(the chrome owner, we_chrome.c): a thumb whose length is the fraction of the
text in view and whose place follows the view to the pixel.  The cell
scrollbar of the terminal moves a one-cell thumb a whole row at a time.  The
rows read the thumb's extent in a column of the screenshot, so they hold the
same bar on both displays.

test_the_thumb_is_as_long_as_the_view_fraction
    At the start size the thumb is the 82 pixels tests/x11/test_hold_thumb.py
    names (rows 51 to 132), not one 17 pixel cell.
test_the_thumb_moves_by_pixels_when_the_view_scrolls
    After one wheel step its top is not a whole number of cells.
test_a_dragged_thumb_follows_the_pointer_by_pixels
    A held drag puts the thumb's top where the pointer is, less the place
    the thumb was taken at, to within the line the view moves in.
test_the_bars_look_the_same_after_a_menu_was_open
    The picture after a menu was opened and left is the one before it, to the
    last shade: the bars' end arrows keep to the cells the bar repaints.
"""
import pytest

import gui_owner
from test_box_layout import _door, _window

LINES = 150
# Lines of different lengths so the window shows a vertical bar with a known
# thumb (the figures of test_hold_thumb.py).
LONG_TEXT = "".join("L%03d%s\n" % (i, "x" * (i * 7 % 41 + 3)) for i in range(LINES))
ENV = {"XWPE_TEST_SOURCE": LONG_TEXT}
THUMB_X = 1019                    # a pixel column inside the bar (the track is 4 px wide)
TRACK_TOP = 51                    # the first pixel row of the window's track
SCAN_BOTTOM = 300                 # the thumb ends well above this
THUMB_LENGTH = 82                 # pixels, at the start size
LENGTH_SLACK = 2
CELL_PX = 17
THUMB_TAKEN_AT = (THUMB_X, 70)    # the first press, 19 px below the thumb's top
THUMB_MOVED_TO = (THUMB_X, 200)
DRAG_SLACK_PX = 4                 # the view moves a line (about 3 px of thumb) at a time
WHEEL_AT = (300, 300)
MENUS_OPENED = 3                  # each one paints the bars again
BACK_S = 8                        # for the last menu to be off the screen
VIEW_MOVED_PIXELS = 3000          # a scrolled screen differs by this many pixels


def _thumb_run(image):
    """(first row, last row) of the thumb in column THUMB_X: the run of pixels
    of the thumb's colour around a point inside the start-size thumb, read
    from the track's first row down.  The colour is the one at row 70, which
    the thumb covers in the start view; after a scroll the run is looked for
    from where the thumb's colour is found first."""
    pixels = image.load()
    colour = pixels[THUMB_X, TRACK_TOP + 19][:3]
    first = None
    last = None
    for y in range(TRACK_TOP, SCAN_BOTTOM):
        if pixels[THUMB_X, y][:3] == colour:
            if first is None:
                first = y
            last = y
        elif first is not None:
            break
    return first, last


def _thumb_run_of_colour(image, colour):
    """(first row, last row) of the first run of @colour in the column."""
    pixels = image.load()
    first = None
    last = None
    for y in range(TRACK_TOP, SCAN_BOTTOM):
        if pixels[THUMB_X, y][:3] == colour:
            if first is None:
                first = y
            last = y
        elif first is not None:
            break
    return first, last


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_thumb_is_as_long_as_the_view_fraction(xwpe):
    """The thumb is the 82 pixels of the view's fraction, not one cell."""
    first, last = _thumb_run(xwpe.screenshot())
    assert first is not None, "no thumb found in the column"
    length = last - first + 1
    assert abs(length - THUMB_LENGTH) <= LENGTH_SLACK, \
        "the thumb is %d px long (rows %d to %d), wanted about %d" % (
            length, first, last, THUMB_LENGTH)


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_thumb_moves_by_pixels_when_the_view_scrolls(xwpe):
    """After one wheel step the thumb's top is below the track's first row and
    is not a whole number of 17 pixel cells from it."""
    start = xwpe.screenshot()
    pixels = start.load()
    colour = pixels[THUMB_X, TRACK_TOP + 19][:3]
    xwpe.wheel("down", count=1, px=WHEEL_AT[0], py=WHEEL_AT[1], delay=0.5)
    first, last = _thumb_run_of_colour(xwpe.screenshot(), colour)
    assert first is not None, "no thumb found after the wheel step"
    assert first > TRACK_TOP, "the thumb did not move (top row %d)" % first
    assert (first - TRACK_TOP) % CELL_PX != 0, \
        "the thumb moved by whole cells (top row %d)" % first


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_bars_look_the_same_after_a_menu_was_open(xwpe):
    """A menu opened and left with Esc leaves no pixel of the window changed,
    also not by one shade."""
    from PIL import ImageChops
    before = xwpe.screenshot()
    for _ in range(MENUS_OPENED):
        xwpe.key("alt+s", delay=0.5)
        opened = xwpe.screenshot()
        xwpe.key("Escape", delay=0.5)
    assert ImageChops.difference(before, opened).getbbox(), "no menu was opened"

    def changed():
        return ImageChops.difference(before, xwpe.screenshot()).getbbox()

    gui_owner.wait_for(lambda: changed() is None, "the picture from before the menus", BACK_S,
                       state_fn=lambda: "pixels changed in %s" % (changed(),))


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_dragged_thumb_follows_the_pointer_by_pixels(xwpe):
    """The thumb is taken 19 px below its top and the pointer moved on to row
    200: once the button is up the thumb's top is near row 181 (the pointer's
    move of 130 px from the press, on the track's first row)."""
    before = xwpe.screenshot()
    pixels = before.load()
    colour = pixels[THUMB_X, TRACK_TOP + 19][:3]
    door = _door(xwpe)
    door.pointer(THUMB_TAKEN_AT[0], THUMB_TAKEN_AT[1], window=_window(xwpe))
    with door.held_button(1):
        door.pointer(THUMB_MOVED_TO[0], THUMB_MOVED_TO[1], window=_window(xwpe))
        _wait_for_the_view_to_move(xwpe, before)
    # The bars are not painted while the button is down (the hold owns the
    # screen); the thumb is read once it is up, where the drag left the view.
    _wait_thumb_near(xwpe, colour, THUMB_MOVED_TO[1] - THUMB_TAKEN_AT[1] + TRACK_TOP)


def _wait_for_the_view_to_move(xwpe, before):
    """Wait, with the button still down, until the screen differs from
    @before by a scrolled view."""
    import gui_owner
    from conftest import changed_pixels
    gui_owner.wait_for(lambda: changed_pixels(before, xwpe.screenshot()) > VIEW_MOVED_PIXELS,
                       "the view to follow the thumb while the button was held", 15)


def _wait_thumb_near(xwpe, colour, top_row):
    """Wait until the thumb's top is within DRAG_SLACK_PX of @top_row; return
    the top row it had, or None when it never did."""
    import gui_owner
    seen = {}

    def near():
        first, _ = _thumb_run_of_colour(xwpe.screenshot(), colour)
        seen["first"] = first
        return first is not None and abs(first - top_row) <= DRAG_SLACK_PX

    if gui_owner.holds_within(near, "the thumb to follow the pointer", 15):
        return seen["first"]
    raise AssertionError("the thumb's top was %s, wanted near %d" % (
        seen.get("first"), top_row))
