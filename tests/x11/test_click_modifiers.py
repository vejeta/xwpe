"""A click with several modifiers held reaches the editor with all of them (X11).

The graphical readers publish the modifiers of a click in e_mouse.k as bits:
Shift 3, Ctrl 4, Alt 8, OR-ed (native Wayland does the same, we_wayland.c).  The
X11 reader used to keep only one of them (a ternary chain that ended at the
first modifier it found), and its second reader, the one a wait takes a press
from, kept Shift only.  Both now go through one helper, which traces what it
publishes ("x11 click modifiers k=N") so a row can read it.
"""
import pytest

import gui_owner
from conftest import changed_pixels
from test_box_layout import _door, _window

SOURCE = "".join("L%03dxxxx\n" % i for i in range(40))
TRACED = {"XWPE_TEST_SOURCE": SOURCE, "XWPE_TEST_UI_TRACE": True}
TEXT_AT = (300, 250)              # inside the text, in the editor's window
SHIFT, CTRL = 3, 4                # the bits e_mouse.k carries
TRACE_WAIT_S = 10.0
NEXT_CLICK_DOWN = 40              # pixels: some rows of text
CURSOR_PIXELS = 20                # a cursor that moved changes at least these
CLICK_PREFIX = "x11 click modifiers k="


def _clicks_seen(xwpe):
    """The k of every click the editor traced so far, oldest first."""
    try:
        with open(xwpe.ui_trace) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return []
    return [int(line.split(CLICK_PREFIX, 1)[1])
            for line in lines if CLICK_PREFIX in line]


def _click_with(xwpe, modifiers):
    """Click in the text with the keys of @modifiers held, and return the k
    the editor traced for that click."""
    door = _door(xwpe)
    before = len(_clicks_seen(xwpe))
    # Each click on a row of its own, so the cursor moves every time and the
    # screen says the editor took the click, whatever it traced about it.
    door.pointer(TEXT_AT[0], TEXT_AT[1] + NEXT_CLICK_DOWN * before,
                 window=_window(xwpe))
    screen = xwpe.screenshot()
    held = [door.held_key(name) for name in modifiers]
    for hold in held:
        hold.__enter__()
    try:
        door.click(1)
    finally:
        for hold in reversed(held):
            hold.__exit__(None, None, None)
    gui_owner.wait_for(
        lambda: changed_pixels(screen, xwpe.screenshot()) > CURSOR_PIXELS,
        "the editor to take the click", TRACE_WAIT_S)
    seen = _clicks_seen(xwpe)
    assert len(seen) > before, \
        "the editor took the click without publishing its modifiers"
    return seen[before]


# @scenario SC-click-modifiers-01
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_ctrl_shift_click_carries_both_modifiers(xwpe):
    """Ctrl+Shift held for a click: e_mouse.k is Shift OR Ctrl, as on Wayland."""
    assert _click_with(xwpe, ["Shift_L", "Control_L"]) == (SHIFT | CTRL)


# @scenario SC-click-modifiers-02
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_click_with_one_modifier_carries_only_it(xwpe):
    """Ctrl alone: only Ctrl; no modifier: none."""
    assert _click_with(xwpe, ["Control_L"]) == CTRL
    assert _click_with(xwpe, []) == 0
