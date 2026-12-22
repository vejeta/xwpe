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
from test_box_layout import _door, _window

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
BURST_STEPS = 20                  # a wheel rolled flat out while the editor
                                  # reads nothing: more gestures than a queue
                                  # of a fixed small size keeps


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


def _scroll_steps_one_at_a_time(xwpe, direction, steps):
    """Scroll @steps wheel steps towards @direction, each one waited for, and
    give the first text row the view ends on.  One step at a time is what a
    user's slowest roll is, so the row the burst is measured against is the
    view those very steps give, whatever a display keeps of a faster roll."""
    for _ in range(steps):
        before = _first_row_now(xwpe)
        xwpe.wheel(direction, count=1, px=WHEEL_AT[0], py=WHEEL_AT[1], delay=0.2)
        _wait_first_row_moved(xwpe, before,
                              "one wheel step to scroll the view %s" % direction)
    return _first_row_now(xwpe)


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
def test_every_wheel_step_of_a_long_burst_in_one_dispatch_scrolls(xwpe):
    """A wheel rolled flat out while the editor read nothing: every one of the
    steps scrolls, as the same steps one after the other do.  Red when the
    display keeps only a fixed small number of the gestures of one dispatch
    and forgets the rest: the view stays short of the one the slow roll gave,
    and the cursor the editor drags back into that view lands on another
    line."""
    top = _first_row_now(xwpe)
    rolled = _scroll_steps_one_at_a_time(xwpe, "down", BURST_STEPS)
    _scroll_steps_one_at_a_time(xwpe, "up", BURST_STEPS)
    _wait_first_row(xwpe, top, "the view to be back at the top")
    _held_with_a_gathering_key(
        xwpe, lambda: xwpe.wheel("down", count=BURST_STEPS, px=WHEEL_AT[0],
                                 py=WHEEL_AT[1], delay=0.2))
    _wait_first_row(xwpe, rolled,
                    "every wheel step of the burst to scroll the view")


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


PRESS_AT = (60, 144)              # in the text, line 6 of the unscrolled view
WHEEL_STEP_LINES = 3              # WPE_WHEEL_LINES in keys.h


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_wheel_step_made_during_a_held_press_is_dropped(xwpe):
    """A press in the text and the wheel rolled in one dispatch, the button
    staying down: the step is not the key reader's after the release, as
    X11's hold takes and drops the wheel presses it finds queued.  The view
    does not scroll after the release: the mark typed then lands on the
    clicked line, not on a line the scrolled view pulled the cursor to.  Red
    when the step is kept: the view scrolls after the release."""
    top = _first_row_now(xwpe)
    door = _door(xwpe)
    door.pointer(PRESS_AT[0], PRESS_AT[1], window=_window(xwpe))
    held_press = door.held_button(1)
    with gui_owner.held(xwpe) as hold:
        held_press.__enter__()              # the press, then the step, in one go
        wait_for(lambda: hold.queued_bytes() > 0, "the press to be queued", SETTLE_S)
        press_bytes = hold.queued_bytes()
        door.wheel("down")
        wait_for(lambda: hold.queued_bytes() > press_bytes,
                 "the wheel step to be queued", SETTLE_S)
    held_press.__exit__(None, None, None)
    line = _mark_line(xwpe)                 # the editor has taken all of it
    assert line == CLICK_LINE, "the press should put the cursor on line %d" % CLICK_LINE
    assert _same(_first_row_now(xwpe), top), \
        "the wheel step made during the held press scrolled the view after it"


TITLE_AT = (300, 25)              # on the editor window's title bar


def _wait_queued_beyond(hold, bytes_before, what):
    """Wait until the held editor's socket holds more than @bytes_before."""
    wait_for(lambda: hold.queued_bytes() > bytes_before, what, SETTLE_S)


def _assert_title_hold_left_the_view_alone(xwpe, top):
    """After the release: the view is the one it was and the mark typed lands
    on the first line (the title press moves no cursor)."""
    try:
        wait_for(lambda: _same(_first_row_now(xwpe), top),
                 "the view to be as it was after the title hold", SETTLE_S)
    except gui_owner.OwnerTimeout:
        line = _mark_line(xwpe)
        raise AssertionError("a wheel step made during the title hold scrolled "
                             "the view after it (the mark is on line %s)" % line)
    assert _mark_line(xwpe) == 0, \
        "a wheel step made during the title hold moved the cursor"


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_wheel_step_in_a_wake_during_the_title_hold_is_dropped(xwpe):
    """The title is pressed and the hold is running; a wheel step reaches the
    editor in one wake.  The hold drops it (X11's hold takes the wheel
    presses it finds queued) and it does not scroll the view after the
    release.  Red when the step stays queued: the mark lands on line 17."""
    top = _first_row_now(xwpe)
    door = _door(xwpe)
    door.pointer(TITLE_AT[0], TITLE_AT[1], window=_window(xwpe))
    held_press = door.held_button(1)
    held_press.__enter__()
    try:
        with gui_owner.held(xwpe) as hold:
            before = hold.queued_bytes()
            door.wheel("down")
            _wait_queued_beyond(hold, before, "the wheel step to be queued")
    finally:
        held_press.__exit__(None, None, None)
    _assert_title_hold_left_the_view_alone(xwpe, top)


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_wheel_step_and_a_key_in_one_wake_during_the_title_hold(xwpe):
    """The title is pressed and the hold is running; a wheel step and then a
    key arrive together in one wake.  The key ends the hold, the wheel step is
    dropped.  Guard of the same rule as the row above, for the wake that
    finds both after the hold began."""
    top = _first_row_now(xwpe)
    door = _door(xwpe)
    door.pointer(TITLE_AT[0], TITLE_AT[1], window=_window(xwpe))
    held_press = door.held_button(1)
    held_press.__enter__()
    try:
        with gui_owner.held(xwpe, keys=1) as hold:
            before = hold.queued_bytes()
            door.wheel("down")
            _wait_queued_beyond(hold, before, "the wheel step to be queued")
            xwpe.key_now(GATHER_KEY)
    finally:
        held_press.__exit__(None, None, None)
    _assert_title_hold_left_the_view_alone(xwpe, top)


LETTER = "z"


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_letter_typed_behind_a_click_lands_where_the_click_was_made(xwpe):
    """A click and then a letter reach the editor in one dispatch: the letter
    is typed where the click put the cursor, as X11's one event queue gives
    them in the order they were made.  Red when every waiting key is read
    before any waiting click: the letter lands at the old cursor, line 0."""
    with gui_owner.held(xwpe, keys=1):
        xwpe.click(CLICK_AT[0], CLICK_AT[1], delay=0.2)
        xwpe.key_now(LETTER)
    xwpe.save()
    wait_for(lambda: LETTER in xwpe.saved_text(), "the saved file to hold the letter",
             SETTLE_S)
    lines = xwpe.saved_text().split("\n")
    line = next((n for n, text in enumerate(lines) if LETTER in text), None)
    assert line == CLICK_LINE, \
        "the letter typed behind the click should land on line %d, it is on %s" % (
            CLICK_LINE, line)


def _click_then_wheel(xwpe):
    xwpe.click(CLICK_AT[0], CLICK_AT[1], delay=0.2)
    xwpe.wheel("down", count=1, px=CLICK_AT[0], py=CLICK_AT[1], delay=0.2)
