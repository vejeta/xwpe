"""The fail-loud side of the test displays' keymap (tests/typed_keymap.py).

No display is needed: the sender refuses a character the keymap lacks before
it sends anything, and the layout file holds one key per character of the
set.
"""
import pytest

import display_state
import typed_keymap

OUTSIDE = "ก"          # a Thai letter, in no row and not in the set


# @scenario SC-harness-typed-keymap-02
def test_the_sender_refuses_a_character_the_keymap_lacks():
    """The door names the character and the file to add it to, and sends
    nothing (it has no display to send to)."""
    door = display_state.Door(None, None)
    with pytest.raises(typed_keymap.CharacterNotInKeymap) as caught:
        door.type("ab" + OUTSIDE)
    assert "U+0E01" in str(caught.value)
    assert "TYPED_CHARACTERS" in str(caught.value)


# @scenario SC-harness-typed-keymap-03
def test_ascii_and_the_set_are_accepted():
    """Every character of the set and plain ASCII pass the check."""
    typed_keymap.require_typeable("hi\n\t" + typed_keymap.TYPED_CHARACTERS)


# @scenario SC-harness-typed-keymap-04
def test_the_layout_file_has_a_key_for_each_character(tmp_path):
    """One spare key per character, each at its own key name, and a rules
    file that lists the symbols with the spare keys last."""
    folder = typed_keymap.write_folder(str(tmp_path))
    with open(folder + "/symbols/" + typed_keymap.SYMBOLS) as fh:
        lines = fh.read().splitlines()
    keys = [l for l in lines if l.lstrip().startswith("key <I")]
    assert len(keys) == len(typed_keymap.TYPED_CHARACTERS)
    assert len({l.split()[1] for l in keys}) == len(keys)
    with open(folder + "/rules/" + typed_keymap.RULES) as fh:
        rules = fh.read()
    assert typed_keymap.SYMBOLS_LIST in rules
    assert typed_keymap.SYMBOLS_LIST.endswith("+" + typed_keymap.SYMBOLS)
