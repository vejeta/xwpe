"""A dead key or a Compose key then its letters gives the character, on every
graphical display.

The bodies run under the X11 display (tests/x11) and, through
tests/wayland/test_dead_keys.py, under the native Wayland display.  Each
display has one owner of its input method (we_xim.c, we_wlim.c); the rows
state what a user types and what the saved text holds, so the two owners
cannot drift.  The typed layout (tests/typed_keymap.py) has the dead acute,
the dead grave and the Compose key (Multi_key).

Rows:

  test_a_dead_key_then_a_vowel_gives_the_accented_letter
        dead acute then e, dead grave then a.
  test_a_compose_sequence_gives_its_character
        Compose, o, c gives the copyright sign.
  test_a_cancelled_sequence_types_nothing
        a sequence that does not exist types nothing and the key after it
        is plain.
  test_a_key_with_no_text_ends_a_sequence_and_is_eaten
        Right in the middle of a sequence ends it and does not move the
        cursor.
  test_the_first_key_of_a_session_may_be_a_dead_key
        the owner is open before the first key, so the first dead key keeps
        its accent.
  test_a_chord_that_would_continue_a_sequence_resets_it
        Compose, Ctrl-S, s is not Compose, s, s.
  test_a_dead_key_dropped_with_the_type_ahead_leaves_no_accent
  test_a_dead_key_does_not_survive_the_keyboard_leaving
  test_a_compose_line_of_two_characters_types_both
        the user's own Compose file gives two characters for one sequence.

The X11 rows with XMODIFIERS=@im=none (second id) run Xlib's local input
method, which composes from the Compose file; the Wayland display has no such
variant.
"""
import os

import pytest

from conftest import launch_client
from gui_owner import wait_for
from host_tools import needs
from test_box_layout import _door, _window
from test_question_typeahead import ABOUT_ENV, BoxHeld

ON_WAYLAND = os.path.basename(os.path.dirname(os.path.abspath(__file__))) \
    == "wayland"
# What the display's owner of the input method says in the editor's trace.
OPENED_LINE = "wl im open compose=" if ON_WAYLAND else "xim open im=1 ic=1"
FOCUS_OUT = "wl im focus out" if ON_WAYLAND else "xim focus out"
# The native Wayland display says nothing when the keyboard returns.
FOCUS_IN = None if ON_WAYLAND else "xim focus in"

TRACED = {"XWPE_TEST_UI_TRACE": True}
NO_INPUT_METHOD = {"XWPE_TEST_UI_TRACE": True,
                   "XWPE_TEST_ENV_FOR": lambda folder: {"XMODIFIERS": "@im=none"}}
COMPOSE_FILE = "compose.txt"
TWO_CHARACTERS = 'include "%L"\n<Multi_key> <x> <x> : "ab"\n'
WITH_OWN_COMPOSE = {
    "XWPE_TEST_UI_TRACE": True,
    "XWPE_TEST_ENV_FOR": lambda folder: _own_compose(folder)}
if ON_WAYLAND:
    VARIANTS, VARIANT_IDS = [TRACED], ["input-method"]
    ABOUT_VARIANTS, ABOUT_IDS = [ABOUT_ENV], ["input-method"]
else:
    VARIANTS, VARIANT_IDS = [TRACED, NO_INPUT_METHOD], ["input-method", "im-none"]
    ABOUT_VARIANTS = [ABOUT_ENV, dict(ABOUT_ENV, XMODIFIERS="@im=none")]
    ABOUT_IDS = ["input-method", "im-none"]

DEAD_ACUTE = "dead_acute"
DEAD_GRAVE = "dead_grave"
COMPOSE_KEY = "Multi_key"
HARMLESS_CHORD = "ctrl+s"
WINDOW_S = 10.0
OTHER_AT = (850, 620)                 # the second window, a corner of the screen
OTHER_SIZE = 120


def _own_compose(folder):
    """A Compose file of the row's own, that keeps the locale's sequences and
    adds one that gives two characters, and the variable that names it."""
    path = os.path.join(str(folder), COMPOSE_FILE)
    with open(path, "w") as out:
        out.write(TWO_CHARACTERS)
    return {"XCOMPOSEFILE": path}


def _trace(xwpe):
    """The editor's trace so far, or "" when it wrote none yet."""
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


def _count(xwpe, needle):
    """How many lines of the editor's trace hold @needle."""
    return _trace(xwpe).count(needle)


def _typed_then_saved(xwpe, *keys):
    """Press @keys one after the other, save, and return the saved text."""
    for key in keys:
        xwpe.key(key)
    xwpe.save()
    return xwpe.saved_text()


# @scenario SC-input-method-02
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_dead_key_then_a_vowel_gives_the_accented_letter(xwpe):
    """L-I2: dead acute then e, dead grave then a: the text on disk starts
    with e acute and a grave where the keys were typed."""
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "e", DEAD_GRAVE, "a")
    assert "éàint main" in text, \
        "dead acute e, dead grave a should type 'éà': %r" % text[:30]


# @scenario SC-input-method-09
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_compose_sequence_gives_its_character(xwpe):
    """Compose, o, c gives the copyright sign."""
    text = _typed_then_saved(xwpe, COMPOSE_KEY, "o", "c")
    assert "©int main" in text, \
        "Compose o c should type the copyright sign: %r" % text[:30]


# @scenario SC-input-method-10
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_cancelled_sequence_types_nothing(xwpe):
    """A dead acute then x is no sequence: nothing is typed for the pair and
    the e after it is plain.  An accented letter is typed first, so a row
    that types nothing at all cannot pass."""
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "e", DEAD_ACUTE, "x", "e")
    assert "éeint main" in text, \
        "a sequence that does not exist should type nothing: %r" % text[:30]


# @scenario SC-input-method-11
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_key_with_no_text_ends_a_sequence_and_is_eaten(xwpe):
    """Right in the middle of a sequence ends it and is not read as a cursor
    key: the e after it is plain and goes where the cursor was."""
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "e", DEAD_ACUTE, "Right", "e")
    assert "éeint main" in text, \
        "a key with no text should end the sequence and move nothing: %r" \
        % text[:30]


@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_dead_key_then_a_blank_gives_the_accent_itself(xwpe):
    """Dead acute then the space bar types the accent as a character (the
    Compose table of the locale gives the plain apostrophe and grave); both
    displays give the same two characters.  An accented letter follows, so
    a row that types nothing cannot pass."""
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "space", DEAD_GRAVE, "space",
                             DEAD_ACUTE, "e")
    assert "'`éint main" in text, \
        "dead key and a blank should type the accent itself: %r" % text[:30]


@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_escape_drops_a_dead_key_and_types_no_accent(xwpe):
    """A dead acute, then Escape, then e: the e is plain."""
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "Escape", "e")
    assert "eint main" in text and "é" not in text[:10], \
        "Escape should drop the pending accent: %r" % text[:30]


# @scenario SC-input-method-12
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_first_key_of_a_session_may_be_a_dead_key(xwpe):
    """The owner is open before any key (the trace says so), and the first
    two keys of the session, a dead acute and e, give the accented letter."""
    assert OPENED_LINE in _trace(xwpe), \
        "the input method was not open before the first key: %r" \
        % _trace(xwpe)[-300:]
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "e")
    assert "éint main" in text, \
        "the first dead key of the session lost its accent: %r" % text[:30]


# @scenario SC-input-method-05
@pytest.mark.parametrize("xwpe", VARIANTS, indirect=True, ids=VARIANT_IDS)
def test_a_chord_that_would_continue_a_sequence_resets_it(xwpe):
    """L-I8: an accented letter first, then Compose, Ctrl-S (it saves, and
    its key is the s of the sequence) and s: the s is plain.  Without the
    chord's own reset Compose, s, s gives the sharp s."""
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "e", COMPOSE_KEY, HARMLESS_CHORD,
                             "s")
    assert "és" in text and "ß" not in text, \
        "a chord left a sequence waiting: %r" % text[:30]


# @scenario SC-input-method-06
@pytest.mark.parametrize("xwpe", ABOUT_VARIANTS, indirect=True, ids=ABOUT_IDS)
def test_a_dead_key_dropped_with_the_type_ahead_leaves_no_accent(xwpe):
    """L-I9: an accented letter first, then a dead acute typed before the
    About box is read is dropped with the type-ahead; after the box is gone
    the e is plain, not a second accented letter."""
    xwpe.key(DEAD_ACUTE)
    xwpe.key("e")
    h = BoxHeld(xwpe)
    xwpe.esc_menu("#", "a", delay=0.2)
    h.wait_hold("the About box")
    xwpe.key(DEAD_ACUTE)
    h.release()
    h.dropped("the About box")
    xwpe.key("q")
    xwpe.key("e")
    xwpe.save()
    text = xwpe.saved_text()
    assert "éeint main" in text and "éé" not in text, \
        "the dropped dead key was glued onto the next letter: %r" % text[:30]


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
    if held != str(_window(xwpe)):
        ins = _count(xwpe, FOCUS_IN) if FOCUS_IN else 0
        _door(xwpe).focus(_window(xwpe))
        if FOCUS_IN:
            wait_for(lambda: _count(xwpe, FOCUS_IN) > ins,
                     "the editor to see its window get the keyboard back",
                     WINDOW_S)
    return window


def _focus_leaves_and_returns(xwpe, other, outs, ins):
    """Give @other the keyboard, then the editor again, and wait until the
    editor's trace holds the pair: one more focus out than @outs and, where
    the display says it, one more focus in than @ins."""
    _door(xwpe).focus(other)
    wait_for(lambda: _count(xwpe, FOCUS_OUT) > outs,
             "the editor to see its window lose the keyboard", WINDOW_S,
             state_fn=lambda: _trace(xwpe)[-300:])
    _door(xwpe).focus(_window(xwpe))
    if FOCUS_IN is None:
        return
    wait_for(lambda: _count(xwpe, FOCUS_IN) > ins,
             "the editor to see its window get the keyboard back", WINDOW_S,
             state_fn=lambda: _trace(xwpe)[-300:])


# @scenario SC-input-method-07
@needs("xlogo")
@pytest.mark.parametrize("xwpe", VARIANTS, indirect=True, ids=VARIANT_IDS)
def test_a_dead_key_does_not_survive_the_keyboard_leaving(
        xwpe, gui_owner, tmp_path, request):
    """L-I3: an accented letter, a dead acute, the keyboard goes to another
    window and comes back, then e: the letter is typed plain.

    The owner of the input method drops the half typed sequence when the
    window loses the keyboard (XmbResetIC on FocusOut under X11, the
    keyboard leave under Wayland).  An accent typed before the window left
    is not glued onto the first letter typed when it is back."""
    other = _other_window(gui_owner, tmp_path, request, xwpe)
    outs = _count(xwpe, FOCUS_OUT)
    ins = _count(xwpe, FOCUS_IN) if FOCUS_IN else 0
    xwpe.key(DEAD_ACUTE)
    xwpe.key("e")
    xwpe.key(DEAD_ACUTE)
    _focus_leaves_and_returns(xwpe, other, outs, ins)
    xwpe.key("e")
    xwpe.save()
    text = xwpe.saved_text()
    assert "éeint main" in text, \
        "a dead key survived the keyboard leaving: %r" % text[:30]


# @scenario SC-input-method-13
@pytest.mark.parametrize("xwpe", [WITH_OWN_COMPOSE], indirect=True)
def test_a_compose_line_of_two_characters_types_both(xwpe):
    """The user's own Compose file ($XCOMPOSEFILE, keeping the locale's
    lines with include) gives two characters for one sequence: both are
    typed, and the locale's own sequences still work."""
    text = _typed_then_saved(xwpe, DEAD_ACUTE, "e", COMPOSE_KEY, "x", "x")
    assert "éabint main" in text, \
        "Compose x x should type 'ab' after the accented letter: %r" % text[:30]
