"""A double click selects a whole word in any script, on the graphical displays.

The word is deleted as a block and the file saved, so what counts is the text
that is left.  The Wayland twin (tests/wayland/test_double_click_word.py) runs
this module under its own fixture, tests/test_words_in_any_script.py has the
terminal.
"""
import pytest

import gui_owner as owner_api
from build_config import requires_gui
from conftest import _real_sleep

WAIT_S = 10
CELL_W, CELL_H = 8, 17
FIRST_TEXT_ROW, FIRST_TEXT_COLUMN = 2, 1       # under the bar and the window's frame
BETWEEN_CLICKS_S = 0.12


def _case(text, column, want):
    return ({"XWPE_TEST_SOURCE": text + "\nend\n"}, column, want + "\nend\n")


# @scenario SC-edit-model-26
@requires_gui()
@pytest.mark.parametrize("xwpe,column,want", [
    _case("casa ñu perro", 5, "casa  perro"),
    _case("casa ñu perro", 6, "casa  perro"),
    _case("el año «qué»", 9, "el año «»"),
    _case("дом сад", 1, " сад"),
], indirect=["xwpe"], ids=["on-the-letter", "behind-it", "in-quotes", "cyrillic"])
def test_a_double_click_selects_the_whole_word(xwpe, column, want):
    x = (FIRST_TEXT_COLUMN + column) * CELL_W + CELL_W // 2
    y = FIRST_TEXT_ROW * CELL_H + CELL_H // 2
    window = getattr(xwpe, "win", None) or xwpe.wid
    xwpe.door.pointer(x, y, window=window)
    xwpe.door.pointer(x + 1, y, window=window)
    for _ in range(2):
        xwpe.door.click(1)
        _real_sleep(BETWEEN_CLICKS_S)
    xwpe.key("ctrl+k", "y")
    xwpe.save()
    owner_api.wait_for(lambda: xwpe.saved_text() == want, "the word to be gone from the file", WAIT_S,
                       state_fn=xwpe.saved_text)
