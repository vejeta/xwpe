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

The rows that hold no key are tests/x11/test_dead_keys.py (and its Wayland
twin).
"""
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
