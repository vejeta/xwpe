"""Every character the test displays can type reaches the editor.

The displays start with a keymap that already holds the characters of
tests/typed_keymap.py, so typing one never changes the keymap under the
editor.  This row types the whole set into a buffer and reads the saved file
back.  The Wayland twin (tests/wayland/test_typed_keymap.py) runs it behind
weston, whose keymap an on-the-fly rebind never reaches.
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import typed_keymap  # noqa: E402

BATCH = 8


def _batches(characters):
    """The characters in groups of BATCH, so a lost one is named by its
    group and a long call does not wait on the whole set."""
    return [characters[i:i + BATCH] for i in range(0, len(characters), BATCH)]


# @scenario SC-harness-typed-keymap-01
def test_every_character_of_the_keymap_reaches_the_editor(xwpe):
    """Each character of the set is typed through the one sender and found,
    in order, in the saved file."""
    typed = typed_keymap.TYPED_CHARACTERS
    for group in _batches(typed):
        xwpe.type(group)
    xwpe.save()
    text = xwpe.saved_text()
    assert typed in text, \
        "typed %r, the saved file holds %r" % (typed, text[:len(typed) + 8])
