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


class _LayoutlessDisplay:
    """A display of the owner's that never got the typed layout (a server
    started without -noreset)."""
    typed_layout = False


# @scenario SC-harness-typed-keymap-05
def test_the_sender_refuses_a_key_name_the_layout_lacks():
    """A key whose name is a character outside the set, or no key at all,
    is refused naming it; US keys and keys of the set pass."""
    door = display_state.Door(None, None)
    with pytest.raises(typed_keymap.CharacterNotInKeymap) as caught:
        door.key("alt+U0E01")
    assert "U+0E01" in str(caught.value)
    with pytest.raises(typed_keymap.CharacterNotInKeymap) as caught:
        door.key("NoSuchKeyName")
    assert "NoSuchKeyName" in str(caught.value)
    typed_keymap.require_keys(["alt+f", "F3", "Return", "ctrl+minus", "70",
                               "eacute", "U20AC", "KP_Enter"])


# @scenario SC-harness-typed-keymap-06
def test_a_display_without_the_layout_refuses_any_non_ascii_character():
    """The owner knows it did not load the layout there: the message says
    the display has no typed layout, even for a character of the set, for
    type and for key."""
    door = display_state.Door(None, _LayoutlessDisplay())
    with pytest.raises(typed_keymap.CharacterNotInKeymap) as caught:
        door.type("a" + "€")
    assert "no typed layout" in str(caught.value)
    with pytest.raises(typed_keymap.CharacterNotInKeymap) as caught:
        door.key("eacute")
    assert "no typed layout" in str(caught.value)


# @scenario SC-harness-typed-keymap-07
def test_the_owner_records_whether_it_loaded_the_layout():
    """start_x_server loads the layout only with noreset and says so on the
    display it returns."""
    import gui_owner
    assert gui_owner.XDisplay(":9", None).typed_layout is False
    assert gui_owner.XDisplay(":9", None, True).typed_layout is True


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
    assert len(keys) == (len(typed_keymap.TYPED_CHARACTERS)
                         + len(typed_keymap.DEAD_KEYS))
    assert len({l.split()[1] for l in keys}) == len(keys)
    with open(folder + "/rules/" + typed_keymap.RULES) as fh:
        rules = fh.read()
    assert typed_keymap.SYMBOLS_LIST in rules
    assert typed_keymap.SYMBOLS_LIST.endswith("+" + typed_keymap.SYMBOLS)
