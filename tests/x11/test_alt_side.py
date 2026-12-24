"""Which Alt key acts as Alt: the left one, by default (X11).

Some keyboards have two Alt keys that the server puts on the same modifier,
and a Mac has the left and right Option keys.  The editor follows the Alt_L,
Meta_L, Alt_R and Meta_R key events itself, because the modifier mask folds
both sides into one bit, and decides per key event whether the Alt bit means
Alt or is a key that composes text:

  - under libx11-compat (the stand-in preload in these rows) the left key acts
    as Alt by default: Alt-E opens the Edit menu;
  - there the right key composes: the letter typed with it is the letter
    (after a dead key, the accent), not a menu;
  - against a real libX11 both keys are Alt by default;
  - the xwpe*altSide resource gives left, right, both or none;
  - under libx11-compat the editor tells the shim once, at start, which
    Option keys give Mod1 (libx11CompatSetOptionAsMeta); against a real
    libX11 the symbol is absent and nothing is called.

The rows read the text the editor saves: a letter typed leaves "e" in front
of the first line, a menu leaves the line as it was.  The file is saved with
F2, which no Alt key is part of.  Alt_R is on Mod1 on the harness's keyboard
map like Alt_L, which is the case the decision is for.
"""
import pytest

import gui_owner as owner_api
from gui_owner import wait_for
from test_box_layout import _door, _window
from test_macos_resize import SHIM_ENV, fake_shim_lib  # noqa: F401  (the preload)
from test_question_typeahead import ABOUT_ENV, BoxHeld

FIRST_LINE = "int main"
TYPED = "eint main"
DEAD_KEY = "dead_acute"
ACCENTED = "é"
LEFT_ALT = "Alt_L"
RIGHT_ALT = "Alt_R"
OPTION_AS_META = "x11 option as meta sides="
FAKE_OPTION_AS_META = "fake option as meta sides="
MENU_PLACED = "layout placed a dropdown"
TRACE_WAIT_S = 10.0
TOOL_S = 10.0                         # the keyboard map is read within this


def _with_alt_side(side):
    """The row's environment, with the xwpe*altSide resource set to @side."""
    def env_for(folder):
        with open(folder / ".Xdefaults", "a") as fh:
            fh.write("xwpe.altSide: %s\n" % side)
        return {}
    return {"XWPE_TEST_UI_TRACE": True, "XWPE_TEST_ENV_FOR": env_for}


DEFAULT = {"XWPE_TEST_UI_TRACE": True}
# The macOS default: the window layer has libx11CompatSetOptionAsMeta, which
# the preload stands in for, and no resource is set.
MAC_DEFAULT = SHIM_ENV
ALT_LEFT = _with_alt_side("left")
ALT_RIGHT = _with_alt_side("right")
ALT_BOTH = _with_alt_side("both")
ALT_NONE = _with_alt_side("none")
ABOUT_LEFT = dict(ABOUT_ENV,
                  XWPE_TEST_ENV_FOR=_with_alt_side("left")["XWPE_TEST_ENV_FOR"])

pytestmark = pytest.mark.usefixtures("fake_shim_lib")


def _saved(xwpe):
    """Save with F2 and return what the editor wrote."""
    xwpe.key("F2")
    return xwpe.saved_text()


_KEYCODES = {}


def _keycode(xwpe, name):
    """The keycode of the key that carries the keysym @name first.

    A key is pressed by its keycode and not by its name: xdotool resolves a
    keysym name to a keycode plus the modifiers it thinks the level needs, and
    on a new xkeyboard-config it adds a phantom Alt (xdotool issue 491), which
    would make the left key part of the right key's press."""
    if not _KEYCODES:
        out = owner_api.run_tool(["xmodmap", "-pke"], TOOL_S,
                                 display=_door(xwpe).x_display
                                 ).stdout.decode()
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 4 and parts[0] == "keycode" and parts[2] == "=":
                _KEYCODES.setdefault(parts[3], parts[1])
    return _KEYCODES[name]


def _letter_with(xwpe, modifier):
    """Press e with the Alt key @modifier held down, as a user does: the
    modifier goes through the server's input and the letter is sent to the
    editor's window with the modifier state the server shows."""
    door = _door(xwpe)
    with door.held_key(_keycode(xwpe, modifier)):
        door.tool("key", "--window", str(_window(xwpe)), "e")


def _close_the_menu(xwpe):
    """Let go of a menu a chord may have opened."""
    xwpe.key("Escape")


# @scenario SC-alt-side-01
@pytest.mark.parametrize("xwpe", [MAC_DEFAULT, ALT_LEFT], indirect=True,
                         ids=["mac-default", "left"])
def test_the_left_alt_key_is_alt(xwpe):
    """Alt_L with e opens a menu: no letter reaches the text."""
    _letter_with(xwpe, LEFT_ALT)
    _close_the_menu(xwpe)
    text = _saved(xwpe)
    assert text.startswith(FIRST_LINE), \
        "the left Alt key typed a letter: %r" % text[:20]


# @scenario SC-alt-side-02
@pytest.mark.parametrize("xwpe", [MAC_DEFAULT, ALT_LEFT], indirect=True,
                         ids=["mac-default", "left"])
def test_the_right_alt_key_composes(xwpe):
    """Alt_R with e is the letter, as the right Option key of a Mac gives the
    layout's characters; it is not the Edit menu."""
    _letter_with(xwpe, RIGHT_ALT)
    text = _saved(xwpe)
    assert text.startswith(TYPED), \
        "the right Alt key did not type its letter: %r" % text[:20]


# @scenario SC-alt-side-11
@pytest.mark.parametrize("xwpe", [DEFAULT], indirect=True)
def test_on_a_real_libx11_both_alt_keys_are_alt_by_default(xwpe):
    """No shim symbol and no resource: Right Alt with e opens the Edit menu,
    as it always did.  The split is for the Mac; on a Linux server the keys
    that type @, [ and { are AltGr and never carry Alt."""
    _letter_with(xwpe, RIGHT_ALT)
    _close_the_menu(xwpe)
    text = _saved(xwpe)
    assert text.startswith(FIRST_LINE), \
        "the right Alt key typed a letter on a real libX11: %r" % text[:20]


# @scenario SC-alt-side-09
@pytest.mark.parametrize("xwpe", [MAC_DEFAULT], indirect=True)
def test_the_right_alt_key_composes_after_the_left_one_was_let_go(xwpe):
    """The left key used and let go, then the right key with e: the letter.
    A release the editor did not follow would leave the left key held in its
    mind and the right key would open the menu."""
    _letter_with(xwpe, LEFT_ALT)
    _close_the_menu(xwpe)
    _letter_with(xwpe, RIGHT_ALT)
    text = _saved(xwpe)
    assert text.startswith(TYPED), \
        "the right Alt key opened a menu after the left one: %r" % text[:20]


# @scenario SC-alt-side-10
@pytest.mark.parametrize("xwpe", [ABOUT_LEFT], indirect=True)
def test_an_alt_key_let_go_in_the_type_ahead_of_a_question_is_followed(xwpe):
    """The left Alt key pressed and let go with the e between them, typed
    before the About box is read: they answer nothing in the box and are his
    window's, so the Edit menu they ask for opens once the box is gone.  The
    release was followed all the same.  When he has left that menu the right
    key with e is the letter; a release lost under the box would leave the left
    key held in the editor's mind and the right key would open a menu."""
    box = BoxHeld(xwpe)
    xwpe.esc_menu("#", "a", delay=0.2)
    box.wait_hold("the About box")
    _letter_with(xwpe, LEFT_ALT)
    box.release()
    box.dropped("the About box")
    menus = box.ui().count(MENU_PLACED)
    xwpe.key("q")
    wait_for(lambda: box.ui().count(MENU_PLACED) == menus + 1,
             "the Edit menu he asked for before the box", TRACE_WAIT_S)
    _close_the_menu(xwpe)
    _letter_with(xwpe, RIGHT_ALT)
    text = _saved(xwpe)
    assert text.startswith(TYPED), \
        "the right Alt key opened a menu after a dropped Alt release: %r" \
        % text[:20]


# @scenario SC-alt-side-03
@pytest.mark.parametrize("xwpe", [MAC_DEFAULT], indirect=True)
def test_a_dead_key_and_the_right_alt_key_give_the_accent(xwpe):
    """A dead acute, then e with the right Alt key held: the accented letter,
    as on the layouts whose accents sit on the right Option key."""
    xwpe.key(DEAD_KEY)
    _letter_with(xwpe, RIGHT_ALT)
    text = _saved(xwpe)
    assert text.startswith(ACCENTED + FIRST_LINE), \
        "the right Alt key and a dead key gave %r" % text[:20]


# @scenario SC-alt-side-04
@pytest.mark.parametrize("xwpe", [ALT_RIGHT], indirect=True)
def test_the_resource_can_make_the_right_alt_key_the_alt(xwpe):
    """With altSide right the keys swap: Alt_R opens the menu, Alt_L types."""
    _letter_with(xwpe, RIGHT_ALT)
    _close_the_menu(xwpe)
    text = _saved(xwpe)
    assert text.startswith(FIRST_LINE), \
        "the right Alt key typed a letter: %r" % text[:20]
    _letter_with(xwpe, LEFT_ALT)
    text = _saved(xwpe)
    assert text.startswith(TYPED), \
        "the left Alt key did not type its letter: %r" % text[:20]


# @scenario SC-alt-side-05
@pytest.mark.parametrize("xwpe", [ALT_BOTH], indirect=True)
def test_the_resource_can_make_both_alt_keys_alt(xwpe):
    """With altSide both either key opens the menu."""
    for modifier in (LEFT_ALT, RIGHT_ALT):
        _letter_with(xwpe, modifier)
        _close_the_menu(xwpe)
        text = _saved(xwpe)
        assert text.startswith(FIRST_LINE), \
            "%s typed a letter: %r" % (modifier, text[:20])


# @scenario SC-alt-side-06
@pytest.mark.parametrize("xwpe", [ALT_NONE], indirect=True)
def test_the_resource_can_make_neither_alt_key_the_alt(xwpe):
    """With altSide none both keys type their letters."""
    _letter_with(xwpe, LEFT_ALT)
    _letter_with(xwpe, RIGHT_ALT)
    text = _saved(xwpe)
    assert text.startswith("ee" + FIRST_LINE), \
        "neither Alt key typed its letter: %r" % text[:20]


def _trace_lines(xwpe, needle):
    """The lines of the editor's trace that hold @needle."""
    try:
        with open(xwpe.ui_trace) as fh:
            return [line for line in fh.read().splitlines() if needle in line]
    except OSError:
        return []


# @scenario SC-alt-side-07
@pytest.mark.usefixtures("fake_shim_lib")
@pytest.mark.parametrize("xwpe", [SHIM_ENV], indirect=True)
def test_the_shim_is_told_the_alt_sides_once_when_it_has_the_call(xwpe):
    """With a shim that has libx11CompatSetOptionAsMeta the editor calls it
    once at start with the left side (the default), and traces it."""
    wait_for(lambda: _trace_lines(xwpe, FAKE_OPTION_AS_META),
             "the shim to be told the Alt sides", TRACE_WAIT_S)
    assert _trace_lines(xwpe, FAKE_OPTION_AS_META) == \
        ["fake option as meta sides=1"]
    assert _trace_lines(xwpe, OPTION_AS_META) == ["x11 option as meta sides=1"]


# @scenario SC-alt-side-08
@pytest.mark.parametrize("xwpe", [DEFAULT], indirect=True)
def test_the_shim_call_is_not_made_when_the_symbol_is_absent(xwpe):
    """Against a real libX11 the symbol is absent: no call, no trace line."""
    xwpe.key("Shift_L")
    assert _trace_lines(xwpe, OPTION_AS_META) == [], \
        "the editor called a shim function that is not there"
