"""The X11 input method has one owner, opened at start (we_xim.c).

A dead key (a dead acute) followed by a letter gives the accented letter in
the text.  The owner of the input method opens its context when the window is
mapped, before the first key, never on a key: a context made on the first key
was made after that key arrived, so the first dead key of a session lost its
accent (the Mac shim reproduces this; here the row reads the trace and the
text).

Rows (the C unit of the owner's state machine is tests/test_xim.c, L-I6):

  L-I1  the trace holds "xim open im=1 ic=1" before any key is sent.
  L-I2  dead acute then e gives e with an acute accent in the saved text (a
        parity guard on a real X server: the input method composes it).
  L-I2b the same with the input method switched off (XMODIFIERS=@im=none):
        the editor's own table composes it.
  L-I5  the window has no focus event ever (the pointer is off it, and the
        editor does not select focus events yet): the first key claims the
        context's focus ("xim focus by key") and the first dead key of the
        session still keeps its accent.

Not asserted here, and why: L-I3 and L-I4 (a focus change between the dead key
and its letter) need the focus events the next pass gives the owner; L-I7 (the
native Wayland backend composes nothing, so a twin of L-I2 has nothing to
assert there; the gap is a recorded finding, not a row).
"""
import pytest

from test_box_layout import _door
from test_question_typeahead import ABOUT_ENV, BoxHeld

TRACED = {"XWPE_TEST_UI_TRACE": True}
NO_INPUT_METHOD = {"XWPE_TEST_UI_TRACE": True,
                   "XWPE_TEST_ENV_FOR": lambda folder: {"XMODIFIERS": "@im=none"}}
DEAD_KEY = "dead_acute"
ACCENTED = "é"
OPENED = "xim open im=1 ic=1"
FOCUS_BY_KEY = "xim focus by key"
FOCUS_IN = "xim focus in"
HARMLESS_CHORD = "ctrl+s"
SMALL_W, SMALL_H = 640, 480
OFF_WINDOW = (SMALL_W + 200, SMALL_H + 150)


def _trace(xwpe):
    """The editor's trace so far, or "" when it wrote none yet."""
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


def _put_the_window_in_a_corner(xwpe):
    """Take the window out of the window manager (which keeps it full-screen)
    and give it a size smaller than the screen, so a place exists that is not
    over it."""
    door = _door(xwpe)
    door.tool("set_window", "--overrideredirect", "1", xwpe.win)
    door.tool("windowunmap", "--sync", xwpe.win)
    door.tool("windowmap", "--sync", xwpe.win)
    door.pin_window(xwpe.win, 0, 0, SMALL_W, SMALL_H)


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


# @scenario SC-input-method-02
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_dead_acute_then_e_gives_the_accented_letter(xwpe):
    """L-I2: the text on disk starts with e acute where the keys were typed."""
    text = _the_accent_is_typed(xwpe)
    assert ACCENTED + "int main" in text, \
        "dead acute then e should type %r: %r" % (ACCENTED, text[:30])


# @scenario SC-input-method-03
@pytest.mark.parametrize("xwpe", [NO_INPUT_METHOD], indirect=True)
def test_the_editors_own_table_composes_without_an_input_method(xwpe):
    """L-I2b: with no input method the dead key is the editor's to combine."""
    text = _the_accent_is_typed(xwpe)
    assert ACCENTED + "int main" in text, \
        "no input method: dead acute then e should type %r: %r" \
        % (ACCENTED, text[:30])


# @scenario SC-input-method-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_first_dead_key_of_a_session_keeps_its_accent(xwpe):
    """L-I5: no focus event reaches the editor, the first key is the dead key.

    The precondition is asserted, not assumed: the pointer is off the editor's
    window (a window under the pointer gets a focus event from the server),
    and the trace holds no "xim focus in" before the first key."""
    _put_the_window_in_a_corner(xwpe)
    _door(xwpe).pointer(OFF_WINDOW[0], OFF_WINDOW[1])
    assert FOCUS_IN not in _trace(xwpe), \
        "a focus event arrived before the first key: not this row's premise"
    assert FOCUS_BY_KEY not in _trace(xwpe), "a key was read before the row's"
    xwpe.focus()
    text = _the_accent_is_typed(xwpe)
    assert FOCUS_BY_KEY in _trace(xwpe), \
        "the first key did not claim the focus of the context: %r" \
        % _trace(xwpe)[-300:]
    assert ACCENTED + "int main" in text, \
        "the first dead key lost its accent: %r" % text[:30]


def _saved_with_a_plain_e(xwpe):
    """Type e, save, and return the text: it must start with the plain
    letter, not an accented one."""
    xwpe.key("e")
    xwpe.save()
    return xwpe.saved_text()


# @scenario SC-input-method-05
@pytest.mark.parametrize("xwpe", [TRACED, NO_INPUT_METHOD], indirect=True,
                         ids=["input-method", "editors-table"])
def test_a_chord_after_a_dead_key_leaves_no_accent_for_the_next_letter(xwpe):
    """L-I8: a dead acute, then a chord that changes nothing on screen
    (Ctrl-S saves), then e: the letter is typed plain.  A guard row: the
    modifier press of the chord already ends a half typed accent, in the
    input method (first id) and in the editor's table (second id), so the
    row is green with or without the chord's own reset; that call is covered
    by the C unit of the reset itself."""
    xwpe.key(DEAD_KEY)
    xwpe.key(HARMLESS_CHORD)
    text = _saved_with_a_plain_e(xwpe)
    assert "eint main" in text and ACCENTED not in text, \
        "a chord left an accent waiting: %r" % text[:30]


# @scenario SC-input-method-06
@pytest.mark.parametrize("xwpe", [ABOUT_ENV, dict(ABOUT_ENV, XMODIFIERS="@im=none")],
                         indirect=True, ids=["input-method", "editors-table"])
def test_a_dead_key_dropped_with_the_type_ahead_leaves_no_accent(xwpe):
    """L-I9: a dead acute typed before the About box is read is dropped with
    the type-ahead; after the box is gone, e is typed plain.  With an input
    method the dropped key would otherwise swallow the key that dismisses the
    box; with none, it would wait in the editor's own table."""
    h = BoxHeld(xwpe)
    xwpe.esc_menu("#", "a", delay=0.2)
    h.wait_hold("the About box")
    xwpe.key(DEAD_KEY)
    h.release()
    h.dropped("the About box")
    xwpe.key("q")
    text = _saved_with_a_plain_e(xwpe)
    assert "eint main" in text and ACCENTED not in text, \
        "the dropped dead key was glued onto the next letter: %r" % text[:30]
