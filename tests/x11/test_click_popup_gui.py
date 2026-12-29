"""Steady clicks on a menu title, on the graphical displays.

The second click of a double click that opened or closed a popup is dropped,
and so is a third; the fourth acts.  Somebody who clicks steadily on one place
is not kept waiting for a pause.  The gaps between the clicks are what is
tested (the double-click time is the editor's), so they do not follow the wait
scale.  The Wayland twin (tests/wayland/test_click_popup_gui.py) runs this
module under its own fixture.
"""
import re

import pytest

import gui_owner as owner_api
from build_config import requires_gui
from conftest import changed_pixels, _real_sleep
from gui_owner import wait_for

ENV = {"XWPE_UI_TRACE": "ui.trace"}
WAIT_S = 10
CELL_W, CELL_H = 8, 17
STEADY_CLICKS = 8
TITLE_COL = 6                  # "File" in the bar
DROPDOWN_COLS, DROPDOWN_ROWS = 22, 10   # the area a bar menu covers


def _pointer_to(xwpe, px, py):
    window = getattr(xwpe, "win", None) or xwpe.wid
    xwpe.door.pointer(px, py, window=window)
    xwpe.door.pointer(px + 1, py, window=window)


def _steady_clicks(xwpe, count, gap):
    """`count` clicks on the cell the pointer is on, `gap` seconds apart."""
    for _ in range(count):
        xwpe.door.click(1)
        _real_sleep(gap)


ABOUT_KEYS = ("alt+f", "Left", "a")      # File, the System menu, About
ABOUT_OPENED = "modal enter depth=3 the About box"
STATE_ENV = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
             "XWPE_TEST_UI_TRACE": True}
SEEDED_LINES = 40
CLICKS_AFTER_ABOUT = 9         # the first closes About, two are dropped, six act
LINES_THE_ARROW_MOVES = 6


def _trace_has(xwpe, needle):
    try:
        with open(xwpe.ui_trace) as fh:
            return needle in fh.read()
    except OSError:
        return False


@requires_gui()
@pytest.mark.parametrize("xwpe", [STATE_ENV], indirect=True)
@pytest.mark.parametrize("button, words", [(1, "the left button"), (2, "the middle button"),
                                           (3, "the right button")], ids=["left", "middle", "right"])
def test_the_key_codes_view_names_a_click(xwpe, button, words):
    """Help > Show Key Codes says which button a click was made with."""
    xwpe.key("alt+h", "s")
    owner_api.wait_for(lambda: _trace_has(xwpe, "the key-codes view"), "the view to open", WAIT_S)
    _pointer_to(xwpe, 3 * CELL_W, 3 * CELL_H)
    xwpe.door.click(button)
    owner_api.wait_for(lambda: _trace_has(xwpe, "key codes: click of " + words),
                       "the click to be named", WAIT_S)


def _keys_shown(xwpe):
    """The view's trace line of each key it wrote a "Code:" line for."""
    with open(xwpe.ui_trace) as fh:
        return [line for line in fh.read().splitlines()
                if line.startswith("key codes: sent")]


@requires_gui()
@pytest.mark.parametrize("xwpe", [STATE_ENV], indirect=True)
def test_a_click_in_the_key_codes_view_shows_no_code(xwpe):
    """A click before any key: the view shows no key and no "Code: -1" for
    it, so the one key pressed after it is the only one it has shown."""
    xwpe.key("alt+h", "s")
    owner_api.wait_for(lambda: _trace_has(xwpe, "the key-codes view"), "the view to open", WAIT_S)
    _pointer_to(xwpe, 3 * CELL_W, 3 * CELL_H)
    xwpe.door.click(1)
    owner_api.wait_for(lambda: _trace_has(xwpe, "key codes: click of the left button")
                       or _keys_shown(xwpe), "the view to take the click", WAIT_S)
    xwpe.key("x")
    owner_api.wait_for(lambda: any("[x]" in line or "78" in line for line in _keys_shown(xwpe)),
                       "the key after the click", WAIT_S)
    shown = _keys_shown(xwpe)
    assert len(shown) == 1 and "code -1 " not in shown[0], "\n".join(shown)


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [STATE_ENV], indirect=True)
@pytest.mark.parametrize("gap", [0.12, 0.25])      # a click itself takes a tenth
def test_steady_clicks_on_the_scroll_arrow_after_about_act(xwpe, gap):
    """About closed by a click on the text's down arrow, then steady clicks on
    it: the second and third are dropped with the first, the rest move the
    cursor down a line each.  The arrow's cell is the one the editor says its
    window has (the state dump's frame of the window), not one worked out from
    the size of the grid."""
    taken = owner_api.seed_text(
        xwpe, "".join("L%02d\n" % i for i in range(SEEDED_LINES)), "the numbered lines")
    for _ in range(SEEDED_LINES + 2):
        xwpe.key_now("Up")
    owner_api.keys_taken(xwpe, taken + SEEDED_LINES + 2, "the Up keys")
    state = owner_api._state_of(xwpe)

    def window():
        state.pump()
        return state.window

    owner_api.wait_for(lambda: window() is not None, "the window's frame in the dump", WAIT_S)
    frame = window()
    column, row = frame.down_arrow
    before = frame.row
    xwpe.key(*ABOUT_KEYS)
    owner_api.wait_for(lambda: _trace_has(xwpe, ABOUT_OPENED), "About to open", WAIT_S)
    _pointer_to(xwpe, column * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2)
    _steady_clicks(xwpe, CLICKS_AFTER_ABOUT, gap)
    owner_api.wait_for(lambda: window() is not None and
                       window().row - before >= LINES_THE_ARROW_MOVES,
                       "the arrow's clicks to move the cursor %d lines" % LINES_THE_ARROW_MOVES,
                       WAIT_S, state_fn=lambda: "the cursor row %s, from %d" % (
                           window().row if window() else None, before))


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("gap", [0.12, 0.25])      # a click itself takes a tenth
def test_steady_clicks_on_a_menu_title_keep_acting(xwpe, gap):
    dropdown = (TITLE_COL * CELL_W, CELL_H,
                (TITLE_COL + DROPDOWN_COLS) * CELL_W, DROPDOWN_ROWS * CELL_H)
    closed = xwpe.screenshot().crop(dropdown)
    _pointer_to(xwpe, (TITLE_COL + 1) * CELL_W + CELL_W // 2, CELL_H // 2)
    _steady_clicks(xwpe, STEADY_CLICKS, gap)
    # opens on the first click, closes on the fourth, opens on the seventh;
    # a click that never acts again leaves the menu closed
    wait_for(lambda: changed_pixels(closed, xwpe.screenshot().crop(dropdown)) > 0,
             "the File menu to be open after eight steady clicks", WAIT_S)


NUMBERED = "".join("L%02d %s\n" % (i, "a" * 70) for i in range(SEEDED_LINES))
SHOWN_ENV = {"XWPE_TEST_SOURCE": NUMBERED, "XWPE_TEST_UI_TRACE": True}
# every key the editor reads costs it longer than a double click's time
SLOW_SHOWN_ENV = dict(SHOWN_ENV, XWPE_TEST_FAULT="key-slow:700")
ABOUT_PLACED = re.compile(r"layout placed the About box at (\d+),(\d+) (\d+)x(\d+)")


def _click_cell(xwpe, column, row):
    _pointer_to(xwpe, column * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2)
    xwpe.door.click(1)


def _about_place(xwpe):
    xwpe.key(*ABOUT_KEYS)
    owner_api.wait_for(lambda: _trace_has(xwpe, ABOUT_OPENED), "About to open", WAIT_S)
    with open(xwpe.ui_trace) as fh:
        return [int(v) for v in ABOUT_PLACED.search(fh.read()).groups()]


def _two_presses_inside(xwpe, left, top, width, height):
    """A press that closes About and one on another of its rows."""
    _click_cell(xwpe, left + width // 2, top + 2)
    _click_cell(xwpe, left + 5, top + height - 3)


TEXT_TOP, TEXT_LEFT = 2, 1     # the screen's cell of the text's first cell


def _marks(xwpe):
    """(line, column) of each Q in the saved text."""
    return [(i, line.index("Q"))
            for i, line in enumerate(xwpe.saved_text().split("\n")) if "Q" in line]


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_letter_typed_between_two_queued_clicks_lands_at_the_first(xwpe):
    """Each click was let go where it was pressed: however late the editor
    reads them, the pointer having gone on since drags nothing."""
    with owner_api.held(xwpe):
        _click_cell(xwpe, 10, 5)
        xwpe.type_now("Q")
        _click_cell(xwpe, 30, 10)
    xwpe.type_now("Q")
    xwpe.save()
    first, second = (5 - TEXT_TOP, 10 - TEXT_LEFT), (10 - TEXT_TOP, 30 - TEXT_LEFT)
    assert _marks(xwpe) == [first, second], \
        "the letters did not land where clicked:\n" + xwpe.saved_text()[:2000]


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_button_let_go_before_the_editor_looked_drags_nothing(xwpe):
    """The editor waits with the button down and then is busy while it comes
    up, a letter is typed and a second click made: the first ends where it was
    let go, and the second still acts."""
    _pointer_to(xwpe, 10 * CELL_W + CELL_W // 2, 5 * CELL_H + CELL_H // 2)
    button = xwpe.door.held_button(1)
    button.__enter__()
    _real_sleep(1)               # the editor reads the press and waits
    with owner_api.held(xwpe):
        button.__exit__(None, None, None)
        xwpe.type_now("Q")
        _click_cell(xwpe, 30, 10)
    xwpe.type_now("Q")
    xwpe.save()
    first, second = (5 - TEXT_TOP, 10 - TEXT_LEFT), (10 - TEXT_TOP, 30 - TEXT_LEFT)
    assert _marks(xwpe) == [first, second], \
        "the letters did not land where clicked:\n" + xwpe.saved_text()[:2000]


def _the_text_was_not_clicked(xwpe):
    """The cursor has not left the text's first cell: a letter typed now lands
    there."""
    xwpe.type_now("Q")
    xwpe.save()
    assert xwpe.saved_text().startswith("QL00"), \
        "a press on the box moved the cursor:\n" + xwpe.saved_text()[:2000]


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_press_queued_on_a_box_still_shown_does_not_reach_the_text(xwpe):
    place = _about_place(xwpe)
    with owner_api.held(xwpe):
        _two_presses_inside(xwpe, *place)
    _the_text_was_not_clicked(xwpe)


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SLOW_SHOWN_ENV], indirect=True)
def test_a_press_on_a_box_a_slow_editor_still_shows_does_not_reach_the_text(xwpe):
    place = _about_place(xwpe)
    _two_presses_inside(xwpe, *place)
    _the_text_was_not_clicked(xwpe)


FILE_TITLE = (7, 0)            # "File" in the bar
SYSTEM_TITLE = (1, 0)          # the System menu in the bar
SAVE_ROW = (6, 5)              # "Save" in the File menu
ABOUT_ROW = (4, 2)             # "About WE" in the System menu
AWAY_CELL = (60, 30)           # a cell of the text, under no menu
BOX_ANSWERED = "a click while an information box shows"


GREP_PLACED = re.compile(r"layout placed a dialog at (\d+),(\d+) ")
CANCEL_IN_GREP = (36, 14)      # a cell of Cancel, from the box's corner
GREP_SIZE = (57, 17)


def _grep_place(xwpe):
    with open(xwpe.ui_trace) as fh:
        return [int(v) for v in GREP_PLACED.findall(fh.read())[-1]]


def _trace_count(xwpe, needle):
    with open(xwpe.ui_trace) as fh:
        return fh.read().count(needle)


def _queue_clicks(xwpe, *cells):
    for column, row in cells:
        _click_cell(xwpe, column, row)


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_press_after_esc_on_a_box_still_shown_does_not_reach_the_text(xwpe):
    left, top, width, height = _about_place(xwpe)
    with owner_api.held(xwpe):
        xwpe.key_now("Escape")
        _click_cell(xwpe, left + 5, top + height - 3)
    _the_text_was_not_clicked(xwpe)


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_press_made_before_a_new_box_was_shown_does_not_answer_it(xwpe):
    """File's Grep, opened once to learn where its Cancel stands; then, with
    the menu open, the row's letter and a press on that place before the box is
    there."""
    xwpe.key("alt+f")
    xwpe.key("g", delay=1)
    left, top = _grep_place(xwpe)
    area = (left * CELL_W, top * CELL_H, (left + GREP_SIZE[0]) * CELL_W,
            (top + GREP_SIZE[1]) * CELL_H)
    shown = xwpe.screenshot().crop(area)
    xwpe.key("Escape", delay=1)
    xwpe.key("alt+f", delay=1)
    with owner_api.held(xwpe):
        xwpe.key_now("g")
        _click_cell(xwpe, left + CANCEL_IN_GREP[0], top + CANCEL_IN_GREP[1])
    _real_sleep(1.5)
    changed = changed_pixels(shown, xwpe.screenshot().crop(area))
    assert changed < GREP_SIZE[0] * GREP_SIZE[1] * CELL_W, \
        "a press made before the box was shown closed it (%d pixels differ)" % changed


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_menu_opened_by_key_after_a_click_stays(xwpe):
    """A click that is over, the pointer gone on, then Alt-F: the menu follows
    no button and stays."""
    dropdown = (3 * CELL_W, CELL_H, 25 * CELL_W, 14 * CELL_H)
    _click_cell(xwpe, *AWAY_CELL)
    _pointer_to(xwpe, 80 * CELL_W, 20 * CELL_H)
    _real_sleep(0.5)
    closed = xwpe.screenshot().crop(dropdown)
    xwpe.key("alt+f")
    _real_sleep(1)
    assert changed_pixels(closed, xwpe.screenshot().crop(dropdown)) > 500, \
        "the File menu closed at once"


SLOW_SAVE_ENV = {"XWPE_TEST_SOURCE": "".join("L%04d %s\n" % (i, "a" * 60) for i in range(1000)),
                 "XWPE_TEST_UI_TRACE": True, "XWPE_TEST_FAULT": "save-slow:300"}


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SLOW_SAVE_ENV], indirect=True)
def test_a_click_where_a_menu_was_acts_after_a_slow_save(xwpe):
    xwpe.type_now("x")
    _real_sleep(1)
    _click_cell(xwpe, *FILE_TITLE)
    _real_sleep(1)
    _click_cell(xwpe, *SAVE_ROW)
    _real_sleep(1.5)                      # the menu is gone, the file still being written
    _click_cell(xwpe, 10, 9)
    owner_api.wait_for(lambda: _trace_has(xwpe, "work end Save"), "the save to end", 30)
    _real_sleep(1)
    xwpe.type_now("Q")
    xwpe.save(settle=30)
    assert _marks(xwpe) == [(9 - TEXT_TOP, 10 - TEXT_LEFT)], \
        "the click was lost: %s" % _marks(xwpe)


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SLOW_SAVE_ENV], indirect=True)
def test_a_press_kept_by_a_slow_save_does_not_answer_a_later_box(xwpe):
    """While the file is written the editor keeps what is typed: Alt-F, the
    letter of Grep and a press where Grep's Cancel will stand.  The press was
    made on the text, not on the box that opens after it."""
    xwpe.key("alt+f")
    xwpe.key("g", delay=1)
    left, top = _grep_place(xwpe)
    area = (left * CELL_W, top * CELL_H, (left + GREP_SIZE[0]) * CELL_W,
            (top + GREP_SIZE[1]) * CELL_H)
    shown = xwpe.screenshot().crop(area)
    xwpe.key("Escape", delay=1)
    xwpe.type_now("x")
    _real_sleep(1)
    xwpe.key_now("F2")
    _real_sleep(1.5)                      # the file is being written
    xwpe.key_now("alt+f")
    xwpe.key_now("g")
    _click_cell(xwpe, left + CANCEL_IN_GREP[0], top + CANCEL_IN_GREP[1])
    assert not _trace_has(xwpe, "work end Save"), "the save was over before the press"
    owner_api.wait_for(lambda: _trace_has(xwpe, "work end Save"), "the save to end", 30)
    _real_sleep(2)
    changed = changed_pixels(shown, xwpe.screenshot().crop(area))
    assert changed < GREP_SIZE[0] * GREP_SIZE[1] * CELL_W, \
        "a press made before the box was shown closed it (%d pixels differ)" % changed


# @scenario SC-box-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [SHOWN_ENV], indirect=True)
def test_a_press_queued_on_a_menu_whose_row_runs_does_not_reach_the_text(xwpe):
    _click_cell(xwpe, *FILE_TITLE)
    _real_sleep(1)
    with owner_api.held(xwpe):
        _queue_clicks(xwpe, SAVE_ROW, (10, 9))
    _the_text_was_not_clicked(xwpe)
