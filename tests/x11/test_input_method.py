"""The X11 input method has one owner, opened at start (we_xim.c).

A dead key (a dead acute) followed by a letter gives the accented letter in
the text.  The owner of the input method opens its context when the window is
mapped, before the first key, never on a key: a context made on the first key
was made after that key arrived, so the first dead key of a session lost its
accent (the Mac shim reproduces this; here the row reads the trace and the
text).

Rows (the C unit of the owner's state machine is tests/test_xim.c, L-I6):

  L-I1  the trace holds "xim open im=1 ic=1" before any key is sent.
  L-I2b dead acute then e with the input server switched off
        (XMODIFIERS=@im=none).  Xlib then opens its local input method ("xim
        open im=1 ic=1" still holds), which composes from the Compose file:
        the row tests Xlib's local compose, not the editor's own table.  That
        table is the C unit tests/test_xim.c (case_own_table_*).
  L-I4  a pair of focus events while a scrollbar thumb is held: the hold
        hands them to the input method's owner.
  L-I5  the window does not hold the keyboard and its input context is
        believed unfocused: the first key claims the context's focus ("xim
        focus by key") and the first dead key still keeps its accent.

L-I2, L-I3, L-I8 and L-I9 (a dead key then a vowel, a dead key and the
keyboard leaving, a chord, the type-ahead dropped) hold on every display and
are in tests/x11/test_dead_keys.py, with their Wayland twin.
"""
import pytest

from gui_owner import wait_for
from host_tools import needs
from test_box_layout import _door, _window
from test_dead_keys import (  # noqa: F401  (the helpers the shared rows use)
    _count, _focus_leaves_and_returns, _other_window, _trace)

TRACED = {"XWPE_TEST_UI_TRACE": True}
# A text long enough for a scrollbar, whose thumb a held press drags in a hold.
THUMB_ENV = {"XWPE_TEST_UI_TRACE": True,
             "XWPE_TEST_SOURCE": "".join("L%03dxxxx\n" % i for i in range(150))}
THUMB = (1019, 70)                    # the vertical thumb at the start size
THUMB_MOVED_TO = (1019, 200)
WINDOW_S = 10.0
DRAG_HELD = "a scrollbar drag"        # the editor's trace once a drag holds the screen
FOCUS_OUT = "xim focus out"
NO_INPUT_METHOD = {"XWPE_TEST_UI_TRACE": True,
                   "XWPE_TEST_ENV_FOR": lambda folder: {"XMODIFIERS": "@im=none"}}
DEAD_KEY = "dead_acute"
ACCENTED = "é"
OPENED = "xim open im=1 ic=1"
FOCUS_BY_KEY = "xim focus by key"
FOCUS_IN = "xim focus in"


def _the_accent_is_typed(xwpe):
    """Press the dead key, then e, and return the saved text."""
    xwpe.key(DEAD_KEY)
    xwpe.key("e")
    xwpe.save()
    return xwpe.saved_text()


# @scenario SC-input-method-01
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_input_method_is_open_before_the_first_key(xwpe):
    """L-I1: the trace shows the context at start, with no key sent yet."""
    assert OPENED in _trace(xwpe), \
        "the input method was not opened at start: %r" % _trace(xwpe)[-300:]


# @scenario SC-input-method-03
@pytest.mark.parametrize("xwpe", [NO_INPUT_METHOD], indirect=True)
def test_the_editors_own_table_composes_without_an_input_method(xwpe):
    """L-I2b: with the input server off, Xlib's local input method composes
    the dead key from the Compose file (no server)."""
    text = _the_accent_is_typed(xwpe)
    assert ACCENTED + "int main" in text, \
        "input server off: dead acute then e should type %r: %r" \
        % (ACCENTED, text[:30])


# @scenario SC-input-method-04
@needs("xlogo")
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_first_dead_key_of_a_session_keeps_its_accent(
        xwpe, gui_owner, tmp_path, request):
    """L-I5: the window does not hold the keyboard, and the first key is the
    dead key.

    A second window has the keyboard and the editor saw its own window lose
    it, so the input context is believed unfocused; the keys are sent to the
    editor's window, as a client the server tells nothing about would get
    them.  The first key claims the focus of the context itself and the
    accent survives (a context made or focused after the key arrived is the
    failure of the Mac)."""
    other = _other_window(gui_owner, tmp_path, request, xwpe)
    _door(xwpe).focus(other)
    wait_for(lambda: _count(xwpe, FOCUS_OUT) > 0,
             "the editor to see its window lose the keyboard", WINDOW_S)
    assert FOCUS_BY_KEY not in _trace(xwpe), "a key was read before the row's"
    text = _the_accent_is_typed(xwpe)
    assert FOCUS_BY_KEY in _trace(xwpe), \
        "the first key did not claim the focus of the context: %r" \
        % _trace(xwpe)[-300:]
    assert ACCENTED + "int main" in text, \
        "the first dead key lost its accent: %r" % text[:30]


# @scenario SC-input-method-08
@needs("xlogo")
@pytest.mark.parametrize("xwpe", [THUMB_ENV], indirect=True)
def test_a_focus_change_during_a_held_button_reaches_the_input_context(
        xwpe, gui_owner, tmp_path, request):
    """L-I4: a button is held on the scrollbar track (the editor is in its
    hold), the keyboard leaves the window and comes back, the button is let
    go; the editor's trace holds the pair, and a dead key and a letter
    typed after it give the accented letter.

    The hold takes and drops the pointer's events and the types the main
    reader's switch drops; focus events are the one kind it must hand to the
    input method's owner.  A hold that dropped them leaves the context
    believing the window still has the keyboard it lost, or lost the keyboard
    it has."""
    other = _other_window(gui_owner, tmp_path, request, xwpe)
    outs, ins = _count(xwpe, FOCUS_OUT), _count(xwpe, FOCUS_IN)
    _door(xwpe).pointer(THUMB[0], THUMB[1], window=_window(xwpe))
    with _door(xwpe).held_button(1):
        _door(xwpe).pointer(THUMB_MOVED_TO[0], THUMB_MOVED_TO[1],
                            window=_window(xwpe))
        wait_for(lambda: DRAG_HELD in _trace(xwpe),
                 "the editor to be inside its hold", WINDOW_S,
                 state_fn=lambda: _trace(xwpe)[-300:])
        _focus_leaves_and_returns(xwpe, other, outs, ins)
    text = _the_accent_is_typed(xwpe)
    assert ACCENTED in text, \
        "no accent after a focus change in a hold: %r" % text[:30]
