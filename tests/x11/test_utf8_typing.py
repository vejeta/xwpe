"""Typing UTF-8 across the key-code-overlap band works under a real X server.

The pyte suite proves the ncurses path; this proves the X11 backend end to end
with xdotool injecting real key events into a real xwpe window: a codepoint that
shares the numeric range of an xwpe key code (Latin Extended, the U+0130 that is
exactly Alt-N, Cyrillic, CJK) must be inserted as text, not swallowed as a key.
PIL is not needed here (no screenshot), so it runs where the pixel tests cannot.
"""
import pytest

CASES = [
    ("latinext_amacron", "ā"),   # 257
    ("dotted_capital_I", "İ"),   # 304 == Alt-N's key code
    ("cyrillic_de",      "д"),   # 1076
    ("cjk_ri",           "日"),   # 26085
]


def test_a_g_with_breve_a_kanji_and_an_euro_sign_typed_in_one_burst_are_saved(xwpe):
    """What the user types in a burst, three letters from three scripts
    outside Latin-1, is what the file holds after Save (X11 and Wayland)."""
    typed = "\u011f\u65e5\u20ac"
    xwpe.type(typed)
    xwpe.save()
    txt = xwpe.saved_text()
    assert typed in txt, \
        "typed %r, the file holds %r" % (typed, txt[:24])


@pytest.mark.parametrize("label,ch", CASES, ids=[c[0] for c in CASES])
def test_x11_type_utf8(xwpe, label, ch):
    marker = "X" + ch + "Y"
    # The character has a key of its own in the displays' layout
    # (tests/typed_keymap.py), so it types in the same burst as its
    # neighbours; the one pause is the settle after the burst.
    xwpe.type(marker)
    xwpe.save()
    txt = xwpe.saved_text()
    assert marker in txt, \
        "X11: typed %r (U+%04X) not saved -- got %r" % (ch, ord(ch), txt[:24])
