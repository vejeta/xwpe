"""A letter and the accent typed after it are one place, on the graphical
editor.

Twin of tests/test_cluster_steps.py for the backends that drive the editor
with keys of a keyboard.  The Wayland twin runs these bodies.

Right and Left step over the letter with its accent, and Backspace takes
both; the file keeps the bytes it was given.
"""
import pytest

from conftest import XWPE_BIN  # noqa: F401  (the layer's binary)

ACCENT = "\u0301"
SEED = ("e" + ACCENT + "x\n").encode("utf-8")
ROW = {"XWPE_TEST_SOURCE": SEED}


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
