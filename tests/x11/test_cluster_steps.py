"""A letter and the accent typed after it are one place, on the graphical
editor.

Twin of tests/test_cluster_steps.py for the backends that drive the editor
with keys and a pointer.  The Wayland twin runs these bodies.

Right and Left step over the letter with its accent, Backspace and Delete
take both, a click on the letter's cell puts the text cursor before the
letter and a mouse selection of that cell holds both; the file keeps the
bytes it was given.
"""
import pytest

from conftest import XWPE_BIN  # noqa: F401  (the layer's binary)

ACCENT = "\u0301"
SEED = ("e" + ACCENT + "x\n").encode("utf-8")
ROW = {"XWPE_TEST_SOURCE": SEED}

# The window's cells: a text column and line in pixels, at a cell's middle.
CELL_W, CELL_H = 8, 17
TEXT_COL, TEXT_ROW = 1, 2       # the frame; the menu bar and the title
ACCENTED_MID = {"XWPE_TEST_SOURCE": ("ae" + ACCENT + "x\n").encode("utf-8")}


def _cell(column):
    """The middle pixel of text column `column` on the first line."""
    return ((TEXT_COL + column) * CELL_W + CELL_W // 2,
            TEXT_ROW * CELL_H + CELL_H // 2)


def _first_row(xwpe):
    xwpe.save()
    return xwpe.saved_text().split("\n")[0]


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_right_over_a_letter_and_its_accent_is_one_step(xwpe):
    xwpe.key("Home")
    xwpe.key("Right")
    xwpe.key("X")
    assert _first_row(xwpe) == "e" + ACCENT + "Xx"


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_left_over_a_letter_and_its_accent_is_one_step(xwpe):
    xwpe.key("End")
    xwpe.key("Left")
    xwpe.key("Left")
    xwpe.key("X")
    assert _first_row(xwpe) == "Xe" + ACCENT + "x"


# @scenario SC-cluster-steps-02
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_backspace_takes_the_letter_with_its_accent(xwpe):
    xwpe.key("Home")
    xwpe.key("Right")
    xwpe.key("BackSpace")
    assert _first_row(xwpe) == "x"


# @scenario SC-cluster-steps-02
@pytest.mark.parametrize("xwpe", [ROW], indirect=True)
def test_delete_takes_the_letter_with_its_accent(xwpe):
    xwpe.key("Home")
    xwpe.key("Delete")
    assert _first_row(xwpe) == "x"


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("xwpe", [ACCENTED_MID], indirect=True)
def test_a_click_on_the_letters_cell_stands_before_the_letter(xwpe):
    xwpe.key("End")
    xwpe.click(*_cell(1))
    xwpe.key("X")
    assert _first_row(xwpe) == "aXe" + ACCENT + "x"


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("xwpe", [ACCENTED_MID], indirect=True)
def test_a_drag_over_the_letters_cell_copies_letter_and_accent(xwpe):
    xwpe.drag(*_cell(1), *_cell(2))
    xwpe.key("ctrl+Insert")
    xwpe.key("End")
    xwpe.key("shift+Insert")
    assert _first_row(xwpe) == "ae" + ACCENT + "xe" + ACCENT


# A man, a joiner and a laptop, and a flag of two regional letters: each is
# one place for the keys, the cells being what each piece takes.
JOINED = "\U0001F468\u200d\U0001F4BB"
FLAG = "\U0001F1EA\U0001F1F8"
JOINED_ROW = {"XWPE_TEST_SOURCE": (JOINED + "x\n").encode("utf-8")}
FLAG_ROW = {"XWPE_TEST_SOURCE": (FLAG + "x\n").encode("utf-8")}


# @scenario SC-cluster-steps-11
@pytest.mark.parametrize("xwpe", [JOINED_ROW], indirect=True)
def test_right_over_a_joined_sequence_is_one_step(xwpe):
    xwpe.key("Home")
    xwpe.key("Right")
    xwpe.key("X")
    assert _first_row(xwpe) == JOINED + "Xx"


# @scenario SC-cluster-steps-12
@pytest.mark.parametrize("xwpe", [FLAG_ROW], indirect=True)
def test_backspace_takes_the_whole_flag(xwpe):
    xwpe.key("Home")
    xwpe.key("Right")
    xwpe.key("BackSpace")
    assert _first_row(xwpe) == "x"
