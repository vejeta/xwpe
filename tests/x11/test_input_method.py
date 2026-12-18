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
  L-I2b the same with the input server switched off (XMODIFIERS=@im=none).
        Xlib then opens its local input method ("xim open im=1 ic=1" still
        holds), which composes from the Compose file: the row tests Xlib's
        local compose, not the editor's own table.  That table is the C unit
        tests/test_xim.c (case_own_table_*).
  L-I3  a dead key, the keyboard goes to another window and comes back, then
        e: the editor resets the input method on FocusOut, so the letter is
        typed plain, with the input method and with none.
  L-I4  the same pair of focus events while a scrollbar thumb is held: the
        hold hands them to the input method's owner.
  L-I5  the window does not hold the keyboard and its input context is
        believed unfocused: the first key claims the context's focus ("xim
        focus by key") and the first dead key still keeps its accent.
  L-I8, L-I9  a dead key left half typed by a chord, or dropped with the type
        ahead of a question, is not glued onto the next letter.

Not a row, and why: L-I7 (the native Wayland backend composes nothing, so a
twin of L-I2 has nothing to assert there; the gap is a recorded finding).
"""
import pytest

from conftest import launch_client
from gui_owner import wait_for
from host_tools import needs
from test_box_layout import _door, _window
from test_question_typeahead import ABOUT_ENV, BoxHeld

TRACED = {"XWPE_TEST_UI_TRACE": True}
# A text long enough for a scrollbar, whose thumb a held press drags in a hold.
THUMB_ENV = {"XWPE_TEST_UI_TRACE": True,
             "XWPE_TEST_SOURCE": "".join("L%03dxxxx\n" % i for i in range(150))}
THUMB = (1019, 70)                    # the vertical thumb at the start size
THUMB_MOVED_TO = (1019, 200)
WINDOW_S = 10.0
OTHER_AT = (850, 620)                 # the second window, a corner of the screen
OTHER_SIZE = 120
DRAG_HELD = "a scrollbar drag"        # the editor's trace once a drag holds the screen
FOCUS_OUT = "xim focus out"
NO_INPUT_METHOD = {"XWPE_TEST_UI_TRACE": True,
                   "XWPE_TEST_ENV_FOR": lambda folder: {"XMODIFIERS": "@im=none"}}
DEAD_KEY = "dead_acute"
ACCENTED = "é"
OPENED = "xim open im=1 ic=1"
FOCUS_BY_KEY = "xim focus by key"
FOCUS_IN = "xim focus in"
HARMLESS_CHORD = "ctrl+s"


def _trace(xwpe):
    """The editor's trace so far, or "" when it wrote none yet."""
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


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
    """L-I2b: with the input server off, Xlib's local input method composes
    the dead key from the Compose file (no server)."""
    text = _the_accent_is_typed(xwpe)
    assert ACCENTED + "int main" in text, \
        "input server off: dead acute then e should type %r: %r" \
        % (ACCENTED, text[:30])


def _count(xwpe, needle):
    """How many lines of the editor's trace hold @needle."""
    return _trace(xwpe).count(needle)


def _other_window(gui_owner, tmp_path, request, xwpe):
    """Map a second window and return its id; the owner ends it with the row."""
    launch_client(gui_owner, tmp_path, request,
                  ["xlogo", "-geometry", "120x120+850+620"])
    found = []

    def mapped():
        out = _door(xwpe).tool("search", "--class", "xlogo").stdout.split()
        found[:] = out
        return bool(out)

    wait_for(mapped, "the second window to appear", WINDOW_S)
    # The window manager keeps every window full-screen; one it does not
    # manage stays the small window it asked for and leaves the editor's
    # scrollbar uncovered.
    window = found[0].decode()
    _door(xwpe).tool("set_window", "--overrideredirect", "1", window)
    _door(xwpe).tool("windowunmap", "--sync", window)
    _door(xwpe).tool("windowmap", "--sync", window)
    _door(xwpe).pin_window(window, OTHER_AT[0], OTHER_AT[1], OTHER_SIZE,
                           OTHER_SIZE)
    # A new window may take the keyboard; the row starts with it back on the
    # editor's window, and the editor has seen it come back.
    held = _door(xwpe).tool("getwindowfocus").stdout.decode().strip()
    if held != str(xwpe.win):
        ins = _count(xwpe, FOCUS_IN)
        _door(xwpe).focus(xwpe.win)
        wait_for(lambda: _count(xwpe, FOCUS_IN) > ins,
                 "the editor to see its window get the keyboard back", WINDOW_S)
    return window


def _focus_leaves_and_returns(xwpe, other, outs, ins):
    """Give @other the keyboard, then the editor again, and wait until the
    editor's trace holds the pair: one more FocusOut than @outs and one more
    FocusIn than @ins."""
    _door(xwpe).focus(other)
    wait_for(lambda: _count(xwpe, FOCUS_OUT) > outs,
             "the editor to see its window lose the keyboard", WINDOW_S,
             state_fn=lambda: _trace(xwpe)[-300:])
    _door(xwpe).focus(xwpe.win)
    wait_for(lambda: _count(xwpe, FOCUS_IN) > ins,
             "the editor to see its window get the keyboard back", WINDOW_S,
             state_fn=lambda: _trace(xwpe)[-300:])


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


# @scenario SC-input-method-07
@needs("xlogo")
@pytest.mark.parametrize("xwpe", [TRACED, NO_INPUT_METHOD], indirect=True,
                         ids=["input-method", "im-none"])
def test_a_dead_key_pending_when_the_window_loses_focus_is_dropped(
        xwpe, gui_owner, tmp_path, request):
    """L-I3: a dead acute, the keyboard goes to another window and comes
    back, then e: the letter is typed plain.

    The editor resets the input method when the window loses the keyboard
    (XmbResetIC on FocusOut, as a Cocoa text view and GTK do), and drops its
    own pending dead key, with the input method (first id) and with none
    (second id).  An accent typed before the window left is not glued onto the
    first letter typed when it is back."""
    other = _other_window(gui_owner, tmp_path, request, xwpe)
    outs, ins = _count(xwpe, FOCUS_OUT), _count(xwpe, FOCUS_IN)
    xwpe.key(DEAD_KEY)
    _focus_leaves_and_returns(xwpe, other, outs, ins)
    text = _saved_with_a_plain_e(xwpe)
    assert "eint main" in text and ACCENTED not in text, \
        "a dead key survived the focus change: %r" % text[:30]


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


def _saved_with_a_plain_e(xwpe):
    """Type e, save, and return the text: it must start with the plain
    letter, not an accented one."""
    xwpe.key("e")
    xwpe.save()
    return xwpe.saved_text()


# @scenario SC-input-method-05
@pytest.mark.parametrize("xwpe", [TRACED, NO_INPUT_METHOD], indirect=True,
                         ids=["input-method", "im-none"])
def test_a_chord_after_a_dead_key_leaves_no_accent_for_the_next_letter(xwpe):
    """L-I8: a dead acute, then a chord that changes nothing on screen
    (Ctrl-S saves), then e: the letter is typed plain.  A guard row: the
    modifier press of the chord already ends a half typed accent, with the
    input method (first id) and with Xlib's local compose, no server (second
    id), so the row is green
    with or without the chord's own reset; that call is covered by the C unit
    of the reset itself."""
    xwpe.key(DEAD_KEY)
    xwpe.key(HARMLESS_CHORD)
    text = _saved_with_a_plain_e(xwpe)
    assert "eint main" in text and ACCENTED not in text, \
        "a chord left an accent waiting: %r" % text[:30]


# @scenario SC-input-method-06
@pytest.mark.parametrize("xwpe", [ABOUT_ENV, dict(ABOUT_ENV, XMODIFIERS="@im=none")],
                         indirect=True, ids=["input-method", "im-none"])
def test_a_dead_key_dropped_with_the_type_ahead_leaves_no_accent(xwpe):
    """L-I9: a dead acute typed before the About box is read is dropped with
    the type-ahead; after the box is gone, e is typed plain.  The dropped key
    would otherwise swallow the key that dismisses the box, with the input
    method (first id) and with Xlib's local compose, no server (second id)."""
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
