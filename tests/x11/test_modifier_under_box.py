"""A modifier key let go under a box is let go for the editor too.

He types a chord just before a box appears (the About box here) and lets the
modifier go before the box reads its first key, or while it stands.  What he
typed before the box is his window's: it reaches his text after the box is
gone, once, in order and with the character the modifier gave it.  The letter
he types afterwards is that letter, and no chord of a modifier he let go.

Shift, Ctrl and AltGr (the key behind which many layouts keep @, # and {).
Their state comes with each key from the display, so these rows guard the kept
keys and not the following of a release: only the two Alt keys are followed by
the editor, and their rows are in test_alt_side.py.  The Wayland twin runs the
same bodies.
"""
import pytest

import typed_keymap
from conftest import wait_for
from test_box_layout import _door
from test_question_typeahead import ABOUT_ENV, WAIT_S, BoxHeld

BOX = "the About box"
AFTER = "c"                    # Ctrl-C, a C and an AltGr c would all be told from it
FIRST_LINE = "int main"

# modifier, the key pressed with it, what his text gets
CHORDS = [
    pytest.param("Shift_L", "b", "B", id="shift"),
    pytest.param("Control_L", "Left", "", id="ctrl"),
    pytest.param(typed_keymap.ALTGR_KEY, "q", "@", id="altgr-at"),
    pytest.param(typed_keymap.ALTGR_KEY, "d", "#", id="altgr-number-sign"),
    pytest.param(typed_keymap.ALTGR_KEY, "j", "{", id="altgr-brace"),
]


def _box_opens(xwpe):
    box = BoxHeld(xwpe)
    xwpe.esc_menu("#", "a", delay=0.2)
    box.wait_hold(BOX)
    return box


def _press(xwpe, key):
    """Press @key with the modifier that is down: the door's own key call lets the
    modifiers go first."""
    _door(xwpe).tool("key", key)


def _after_the_box(xwpe, box, wanted):
    """Close the box, type the letter and save: the file begins with @wanted and that letter."""
    xwpe.key("q")
    xwpe.key(AFTER)
    xwpe.key("F2")
    first = wanted + AFTER + FIRST_LINE
    wait_for(lambda: box.saved().startswith(first),
             "the file to begin with %r, it is %r" % (first, box.saved()[:20]), WAIT_S)


# @scenario SC-modifier-under-box-01
@pytest.mark.parametrize("modifier,key,wanted", CHORDS)
@pytest.mark.parametrize("xwpe", [ABOUT_ENV], indirect=True)
def test_a_modifier_let_go_before_the_box_reads_is_let_go(xwpe, modifier, key, wanted):
    box = _box_opens(xwpe)
    with _door(xwpe).held_key(modifier):
        _press(xwpe, key)
    box.release()
    box.dropped(BOX)
    _after_the_box(xwpe, box, wanted)


# @scenario SC-modifier-under-box-02
@pytest.mark.parametrize("modifier,key,wanted", CHORDS)
@pytest.mark.parametrize("xwpe", [ABOUT_ENV], indirect=True)
def test_a_modifier_let_go_while_the_box_stands_is_let_go(xwpe, modifier, key, wanted):
    box = _box_opens(xwpe)
    with _door(xwpe).held_key(modifier):
        _press(xwpe, key)
        box.release()
        box.dropped(BOX)
    _after_the_box(xwpe, box, wanted)
