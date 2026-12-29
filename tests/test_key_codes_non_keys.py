"""The key-codes view shows keys, and only keys.

A click, a wheel step and the end of a paste are not keys: pressing one while the view is open leaves the
last key's lines as they were, and the key after it shows its own bytes alone.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_key_codes_non_keys.py
"""
import pytest

from test_palette import ESC, _screen, _session, _view_line, expect_screen
from wpe_driver import ALT

CLICK = "\x1b[<0;5;3M\x1b[<0;5;3m"      # SGR: the left button pressed and let go in the text
WHEEL_DOWN = "\x1b[<65;5;3M"             # SGR: the wheel one step down
PASTE_END_AFTER = "\x1b[200~ab\x1b[201~"  # a bracketed paste of two letters


def _open_view(w):
    w.menu(ALT.HELP, "s")
    expect_screen(w, "Key codes")


@pytest.mark.parametrize("what", [CLICK, WHEEL_DOWN], ids=["click", "wheel"])
def test_a_click_or_a_wheel_step_does_not_replace_the_last_keys_lines(tmp_path, what):
    """After a key, the pointer: the view still shows the key."""
    with _session(tmp_path) as w:
        _open_view(w)
        w.key("x", delay=0.6)
        before = [_view_line(w, label) for label in ("Sent:", "Code:", "Does:")]
        w.key(what, delay=0.6)
        after = [_view_line(w, label) for label in ("Sent:", "Code:", "Does:")]
        assert after == before, _screen(w)


@pytest.mark.parametrize("button, words", [(0, "the left button"), (1, "the middle button"),
                                           (2, "the right button")], ids=["left", "middle", "right"])
def test_a_click_is_named_as_a_click(tmp_path, button, words):
    """The view says what arrived when it was a click, first thing and after a key."""
    click = f"\x1b[<{button};5;3M\x1b[<{button};5;3m"
    with _session(tmp_path) as w:
        _open_view(w)
        w.key(click, delay=0.6)
        assert _view_line(w, "Click:") == f"Click: {words}, no key", _screen(w)
        assert "Code:" not in _screen(w), _screen(w)


def test_the_key_after_a_click_shows_its_own_bytes_alone(tmp_path):
    with _session(tmp_path) as w:
        _open_view(w)
        w.key(CLICK, delay=0.6)
        w.key("x", delay=0.6)
        assert _view_line(w, "Sent:") == "Sent: 78", _screen(w)
        assert "Click:" not in _screen(w), _screen(w)


def test_the_key_after_the_end_of_a_paste_shows_its_own_bytes_alone(tmp_path):
    with _session(tmp_path) as w:
        _open_view(w)
        w.key(PASTE_END_AFTER, delay=0.6)
        w.key("x", delay=0.6)
        assert _view_line(w, "Sent:") == "Sent: 78", _screen(w)
