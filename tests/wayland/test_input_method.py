"""A held key goes through the input method as every press does (native
Wayland).

The compositor sends one press and one release and leaves the repeat to the
editor, which gives the held key again at each timer expiry.  Each repeat is a
press like any other, decoded by the owner of the input method
(we_wlim.c), as the X server's repeated presses are under X11.  The rows
count the repeats the editor traced ("wl key repeat give") after the keys that
follow the release were read, n being the press and its repeats, and assert
the text computed from n.

test_a_held_letter_after_an_accent_repeats_plain
    A dead acute, then e held: the first e gives the accented letter and
    every repeat of it the plain letter, because the sequence is over.

test_a_held_dead_key_repeats_through_the_compose_state
    A dead acute held: a spacing accent on every second press (the second of
    two dead acutes), and the e typed after it is accented when the number of
    presses was odd and plain when it was even.

test_the_owner_is_open_before_the_first_key
    The owner says it is open, with the Compose table of the locale, before
    any key was typed: the first key of a session is already decoded.

test_a_locale_with_no_compose_file_still_types_accents
    No Compose file for the locale and none of the user's own: the owner says
    so in its trace and the editor's own dead key table still gives the
    accented letter.

The rows that hold no key are tests/x11/test_dead_keys.py (and its Wayland
twin).
"""
import os

import pytest

import gui_owner as owner_api
from test_key_repeat import (REPEAT_WAIT_S, SHOWN_TRACE, _repeats_given,
                             _trace_text)

TRACED = {"XWPE_TEST_UI_TRACE": True}
DEAD_ACUTE = "dead_acute"
SPACING_ACUTE = "´"
ACCENTED = "é"
MIN_GIVES = 3                  # repeats a held key gives before the release


def _hold_until_repeated(xwpe, key):
    """Hold @key until the editor gave MIN_GIVES repeats, then let it go."""
    with xwpe.door.held_key(key):
        owner_api.wait_for(lambda: _repeats_given(xwpe) >= MIN_GIVES,
                           "the held key to repeat %d times" % MIN_GIVES,
                           REPEAT_WAIT_S,
                           state_fn=lambda: _trace_text(xwpe)[-SHOWN_TRACE:])


def _presses_of_the_hold(xwpe):
    """n: the press and its repeats.  Read after a key typed after the
    release was saved, so the release was read and no repeat comes later."""
    return 1 + _repeats_given(xwpe)


# @scenario SC-input-method-14
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_held_letter_after_an_accent_repeats_plain(xwpe):
    """The held e after a dead acute: the accented letter once, then n-1
    plain letters."""
    xwpe.key(DEAD_ACUTE)
    _hold_until_repeated(xwpe, "e")
    xwpe.save()
    text = xwpe.saved_text()
    n = _presses_of_the_hold(xwpe)
    want = ACCENTED + "e" * (n - 1)
    assert text.startswith(want + "int main"), \
        "n=%d: wanted %r before the text, got %r" % (n, want, text[:n + 12])


# @scenario SC-input-method-15
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_held_dead_key_repeats_through_the_compose_state(xwpe):
    """The held dead acute: a spacing accent for every two presses, then the
    e is accented after an odd number of presses and plain after an even
    one."""
    _hold_until_repeated(xwpe, DEAD_ACUTE)
    xwpe.key("e")
    xwpe.save()
    text = xwpe.saved_text()
    n = _presses_of_the_hold(xwpe)
    last = ACCENTED if n % 2 == 1 else "e"
    want = SPACING_ACUTE * (n // 2) + last
    assert text.startswith(want + "int main"), \
        "n=%d: wanted %r before the text, got %r" % (n, want, text[:n + 12])


OPEN_WITH_TABLE = "wl im open compose=1"
OPEN_WITHOUT_TABLE = "wl im open compose=0"
EMPTY_LOCALE_FOLDER = "no-locale-data"
OPEN_WAIT_S = 10.0


def _no_locale_data(folder):
    """The editor's environment for a user whose system has no Compose file:
    XLOCALEDIR names an empty folder of the row, and neither XCOMPOSEFILE nor
    a ~/.XCompose exists (the row's HOME is its own empty folder)."""
    empty = os.path.join(str(folder), EMPTY_LOCALE_FOLDER)
    os.mkdir(empty)
    return {"XLOCALEDIR": empty}


NO_COMPOSE_FILE = {"XWPE_TEST_UI_TRACE": True,
                   "XWPE_TEST_ENV_FOR": _no_locale_data}


# @scenario SC-input-method-16
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_owner_is_open_before_the_first_key(xwpe):
    """No key was typed yet and the trace already says the owner is open with
    the locale's Compose table."""
    owner_api.wait_for(lambda: OPEN_WITH_TABLE in _trace_text(xwpe),
                       "the input method to open before any key",
                       OPEN_WAIT_S,
                       state_fn=lambda: _trace_text(xwpe)[-SHOWN_TRACE:])


# @scenario SC-input-method-17
@pytest.mark.parametrize("xwpe", [NO_COMPOSE_FILE], indirect=True)
def test_a_locale_with_no_compose_file_still_types_accents(xwpe):
    """With no Compose file the owner traces compose=0 and a dead acute then
    e still gives the accented letter, from the editor's own table."""
    owner_api.wait_for(lambda: OPEN_WITHOUT_TABLE in _trace_text(xwpe),
                       "the input method to open with no Compose table",
                       OPEN_WAIT_S,
                       state_fn=lambda: _trace_text(xwpe)[-SHOWN_TRACE:])
    xwpe.key(DEAD_ACUTE)
    xwpe.key("e")
    xwpe.save()
    text = xwpe.saved_text()
    assert text.startswith(ACCENTED + "int main"), \
        "dead acute e with no Compose table should type %r: %r" % (
            ACCENTED, text[:30])
