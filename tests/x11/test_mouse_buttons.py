"""X11: what the middle and the right mouse button do, step for step as tests/test_mouse_buttons.py plays it in a
terminal: copy and paste in a file, cut with Shift, nothing on an entry of an open menu, paste in a box's field.
"""
import pytest

from conftest import wait_for
from test_ai_pane_clicks import Screen
from test_box_layout import CELL_H, CELL_W

SEED = "one two\nthree\nfour\n"
MIDDLE, RIGHT = 2, 3
FIND_FIELD = "Text to Find:"
WAIT_S = 10

seeded = pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": SEED, "XWPE_TEST_STATE_DUMP": "1"}],
indirect=True, ids=["seed"])


def at(screen, words, col=0):
    """The middle of the cell @col cells behind the begin of @words, in the highest row that shows them."""
    screen.wait(words)
    y, row = next((n, r) for n, r in enumerate(screen.text.split("\n")) if words in r)
    return (row.index(words) + col) * CELL_W + CELL_W // 2, y * CELL_H + CELL_H // 2


def mark_one(xwpe, screen):
    x, y = at(screen, "one two")
    xwpe.drag(x, y, x + 3 * CELL_W, y)


# @scenario SC-term-key-reader-48
@seeded
def test_the_right_button_copies_the_marked_text_and_the_middle_one_pastes_it(xwpe):
    screen = Screen(xwpe)
    mark_one(xwpe, screen)
    xwpe.click(*at(screen, "four", 2), button=RIGHT)
    xwpe.click(*at(screen, "three"), button=MIDDLE)
    screen.wait("onethree")
    xwpe.save()
    assert xwpe.saved_text() == "one two\nonethree\nfour\n"


# @scenario SC-term-key-reader-48
@seeded
def test_the_right_button_leaves_the_caret_where_it_is(xwpe):
    screen = Screen(xwpe)
    xwpe.click(*at(screen, "three", 2))
    xwpe.click(*at(screen, "four", 3), button=RIGHT)
    xwpe.type_now("Q")
    screen.wait("thQree")


# @scenario SC-term-key-reader-48
@seeded
def test_with_shift_the_left_button_extends_the_mark_and_the_right_one_cuts_it(xwpe):
    screen = Screen(xwpe)
    mark_one(xwpe, screen)
    xwpe.click(*at(screen, "one two", 7), hold="shift")
    xwpe.click(*at(screen, "one two", 1), button=RIGHT, hold="shift")
    xwpe.click(*at(screen, "three"), button=MIDDLE)
    screen.wait("one twothree")
    xwpe.save()
    assert xwpe.saved_text() == "\none twothree\nfour\n"


# @scenario SC-term-key-reader-49
@seeded
@pytest.mark.parametrize("button", [MIDDLE, RIGHT], ids=["middle", "right"])
def test_on_an_entry_of_an_open_menu_they_choose_nothing(xwpe, button):
    screen = Screen(xwpe)
    xwpe.click(*at(screen, "File"))
    quit_entry = at(screen, "Quit")
    xwpe.click(*quit_entry, button=button)
    assert xwpe.proc.poll() is None, "the button chose Quit"
    assert screen.shows("Save As"), screen.text
    xwpe.click(*quit_entry)
    wait_for(lambda: xwpe.proc.poll() is not None, "the left button to choose Quit", WAIT_S)


# @scenario SC-term-key-reader-49
@seeded
@pytest.mark.parametrize("keys", [("alt+o", "a", "e"), ("alt+o", "a", "e", "Return")], ids=["names", "one-colour"])
def test_the_colour_picker_stays_open_under_them(xwpe, keys):
    screen = Screen(xwpe)
    screen.wait("one two")
    for key in keys:
        xwpe.key(key)
    colour = at(screen, "Txt Mrk.1", -15)
    before = screen.text
    for button in (MIDDLE, RIGHT):
        xwpe.click(*colour, button=button)
        screen.shows("")
        assert screen.text == before


# @scenario SC-term-key-reader-49
@seeded
def test_in_a_box_the_middle_button_pastes_into_the_field_and_the_right_one_does_not(xwpe):
    screen = Screen(xwpe)
    mark_one(xwpe, screen)
    xwpe.click(*at(screen, "one two", 1), button=RIGHT)
    xwpe.click(*at(screen, "four", 4))
    xwpe.key("alt+s")
    xwpe.key("f")
    field = at(screen, FIND_FIELD, len(FIND_FIELD) + 4)

    def row():
        screen.shows(FIND_FIELD)
        return next(r for r in screen.text.split("\n") if FIND_FIELD in r)

    before = row()
    xwpe.click(*field, button=RIGHT)
    assert row() == before
    xwpe.click(*field, button=MIDDLE)
    wait_for(lambda: row().count("one") == 1, "the paste", WAIT_S, state_fn=lambda: screen.text)
