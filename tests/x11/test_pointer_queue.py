"""Pointer events that reach the editor in one dispatch are all acted on, in
the order they were made (X11, and through its twin native Wayland).

X11 keeps its ButtonPress events in the server's order; the native Wayland
display kept one slot, so the second of two events heard in one dispatch
replaced the first.  The rows stop the editor (gui_owner.held), send the
gestures and then one harmless key, which tells the row the compositor has
put every earlier event on the editor's socket, and let the editor run: it
meets the gestures together.

What a row reads is what the user sees: the first text row of the view (both
displays paint it) and the line the typed mark lands on in the saved file.
"""
import pytest
from conftest import wait_for
import gui_owner

SEED = "".join("int line_%d;\n" % n for n in range(120))
ENV = {"XWPE_TEST_SOURCE": SEED, "XWPE_TEST_FILE": "a.c"}
TEXT_ROW_TOP_PX = 36              # the first text row of the view, inside its cell
TEXT_ROW_BOTTOM_PX = 49           # (menu bar and frame above, 17 px cells)
TEXT_ROW_LEFT_PX = 24             # past the first columns, where the cursor sits
TEXT_ROW_RIGHT_PX = 160           # and over the line's number
CLICK_AT = (60, 144)              # the cell of line 6 of the unscrolled view
CLICK_LINE = 6
WHEEL_AT = (300, 300)
GATHER_KEY = "Left"               # harmless at the first column: it only
                                  # tells the row the events are queued
MARK = "zq"
SETTLE_S = 20


def _first_text_row(image):
    """The first text row of the view in a screenshot."""
    return image.crop((TEXT_ROW_LEFT_PX, TEXT_ROW_TOP_PX,
                       TEXT_ROW_RIGHT_PX, TEXT_ROW_BOTTOM_PX))


def _same(image_a, image_b):
    import conftest
    return conftest.changed_pixels(image_a, image_b) == 0


def _first_row_now(xwpe):
    return _first_text_row(xwpe.screenshot())


def _wait_first_row(xwpe, reference, what):
    """Wait until the view's first text row is the one in @reference."""
    wait_for(lambda: _same(_first_row_now(xwpe), reference), what, SETTLE_S)


def _wait_first_row_moved(xwpe, reference, what):
    """Wait until the view's first text row is not the one in @reference."""
    wait_for(lambda: not _same(_first_row_now(xwpe), reference), what, SETTLE_S)


def _mark_line(xwpe):
    """Type the mark, save, and give the 0-based line of the saved file that
    holds it."""
    xwpe.type(MARK, delay=0.3)
    xwpe.save()
    wait_for(lambda: MARK in xwpe.saved_text(), "the saved file to hold the mark",
             SETTLE_S)
    for number, line in enumerate(xwpe.saved_text().split("\n")):
        if MARK in line:
            return number
    return None


def _held_with_a_gathering_key(xwpe, send):
    """Stop the editor, run @send, then one key behind it, and let the editor
    run once the socket holds that key (and so the events before it)."""
    with gui_owner.held(xwpe, keys=1):
        send()
        xwpe.key_now(GATHER_KEY)


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_two_wheel_steps_in_one_dispatch_scroll_twice(xwpe):
    """Two wheel steps heard together scroll the view two steps, as the same
    two steps one after the other do.  Red when the second replaces the
    first: the view moves one step."""
    top = _first_row_now(xwpe)
    xwpe.wheel("down", count=1, px=WHEEL_AT[0], py=WHEEL_AT[1], delay=0.5)
    _wait_first_row_moved(xwpe, top, "the first wheel step to scroll the view")
    one_step = _first_row_now(xwpe)
    xwpe.wheel("down", count=1, px=WHEEL_AT[0], py=WHEEL_AT[1], delay=0.5)
    _wait_first_row_moved(xwpe, one_step, "the second wheel step to scroll the view")
    two_steps = _first_row_now(xwpe)
    xwpe.wheel("up", count=2, px=WHEEL_AT[0], py=WHEEL_AT[1], delay=0.5)
    _wait_first_row(xwpe, top, "the view to be back at the top")
    _held_with_a_gathering_key(
        xwpe, lambda: xwpe.wheel("down", count=2, px=WHEEL_AT[0], py=WHEEL_AT[1],
                                 delay=0.2))
    _wait_first_row(xwpe, two_steps,
                    "two wheel steps heard together to scroll two steps")


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_click_and_a_wheel_step_in_one_dispatch_both_act(xwpe):
    """A click and then a wheel step heard together: the cursor goes where the
    click was made and the view scrolls.  Red when the wheel step replaces the
    click: the view scrolls and the cursor is not where it was clicked."""
    top = _first_row_now(xwpe)
    _held_with_a_gathering_key(xwpe, lambda: _click_then_wheel(xwpe))
    _wait_first_row_moved(xwpe, top, "the wheel step after the click to scroll")
    assert _mark_line(xwpe) == CLICK_LINE, \
        "the click heard with a wheel step should put the cursor on line %d" \
        % CLICK_LINE


def _click_then_wheel(xwpe):
    xwpe.click(CLICK_AT[0], CLICK_AT[1], delay=0.2)
    xwpe.wheel("down", count=1, px=CLICK_AT[0], py=CLICK_AT[1], delay=0.2)
