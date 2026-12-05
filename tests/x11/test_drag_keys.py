"""Keys typed while a scrollbar thumb is held are kept, on X11.

The drag reads pointer events only.  The window system used to hand the drag
every event in one queue and the drag threw away all it had no use for, the
keys among them: what the user typed with the thumb held was lost without a
word.  Now the drag leaves the keys where they wait, the editor reads them as
soon as the drag is over, in the order they were typed.

The Wayland twin (tests/wayland/test_drag_keys.py) runs the same body.

test_keys_typed_during_a_scrollbar_drag_arrive_after_it_in_order
    The thumb is taken, a word is typed while it is held, the button is let
    go: the word is in the text, whole and in order.  Red before the drag
    left the keys alone: on X11 the text never held the word.
"""
import os

import pytest

import gui_owner as owner_api
from test_box_layout import TRACE_NAME, _xdo, _window

DRAG_LINES = 50
UP_KEYS = DRAG_LINES + 20
THUMB_X, THUMB_Y = 1019, 70            # the vertical thumb at the start size
THUMB_MOVE_Y = THUMB_Y + 20           # a little way down the track
DRAG_HELD = "a scrollbar drag"
KEPT = "qzxkept"
DRAG_ENV = {"XWPE_UI_TRACE": TRACE_NAME, "XWPE_TEST_SOURCE": "",
            "XWPE_TEST_STATE_DUMP": True}
DRAG_WAIT_S = 10.0
KEYS_WAIT_S = 20.0


def _trace_text(xwpe):
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _seed(xwpe):
    """DRAG_LINES numbered lines, the cursor on the first, every key taken."""
    text = "".join("L%02dxxxx\n" % i for i in range(DRAG_LINES))
    taken = owner_api.seed_text(xwpe, text)
    _xdo("key", "--window", _window(xwpe), "--repeat", str(UP_KEYS), "Up")
    owner_api.keys_taken(xwpe, taken + UP_KEYS, "the cursor keys")


def _take_the_thumb(xwpe):
    """Press on the vertical thumb, move a little, and return once the editor
    says a drag holds the screen."""
    _xdo("mousemove", "--window", _window(xwpe), str(THUMB_X), str(THUMB_Y))
    _xdo("mousedown", "1")
    _xdo("mousemove", "--window", _window(xwpe), str(THUMB_X), str(THUMB_MOVE_Y))
    owner_api.wait_for(lambda: DRAG_HELD in _trace_text(xwpe),
                       "the drag to take the screen", DRAG_WAIT_S)


def _type_with_the_button_held(xwpe, word):
    """Type @word with no --clearmodifiers: that option of xdotool lets the
    pointer button go, which would end the drag the row is about."""
    _xdo("type", "--window", _window(xwpe), word)


def _text_holds(xwpe, word):
    state = xwpe.owned.state
    state.pump()
    return word.encode() in state.text


# @scenario SC-box-11
@pytest.mark.parametrize("xwpe", [DRAG_ENV], indirect=True)
def test_keys_typed_during_a_scrollbar_drag_arrive_after_it_in_order(xwpe):
    """Type a word with the thumb held and let go: the word is in the text,
    whole, and what the editor saves holds it."""
    _seed(xwpe)
    _take_the_thumb(xwpe)
    _type_with_the_button_held(xwpe, KEPT)
    _xdo("mouseup", "1")
    owner_api.wait_for(lambda: _text_holds(xwpe, KEPT),
                       "the editor to take the keys typed during the drag",
                       KEYS_WAIT_S)
    xwpe.save()
    assert KEPT in xwpe.saved_text(), "the saved text lacks the word typed " \
        "during the drag"
    assert xwpe.proc.poll() is None, "xwpe died"
