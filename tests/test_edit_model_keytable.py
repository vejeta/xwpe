"""No key of the text is forgotten by the walks: the editor's own key table says which there are (edit_model/keytable.py)."""
import os

import pytest

pytest.importorskip("pyte")

from edit_model import covering, keymap, keytable, lockstep, walk  # noqa: E402

pytestmark = pytest.mark.skipif(not os.access(keytable.TOOL, os.X_OK), reason="tools/keymap-texi is not built")


# @scenario SC-edit-model-33
@pytest.mark.parametrize("style", keymap.STYLES)
def test_every_key_of_the_text_is_walked_or_says_why_not(style):
    """A new key in we_bindings.c is red here until its command is an action of the walks or has its reason."""
    assert keytable.table(style), "the table is there"
    assert keytable.unaccounted(style) == []


# @scenario SC-edit-model-33
def test_a_new_command_of_the_table_is_named(monkeypatch):
    real = keytable.table
    monkeypatch.setattr(keytable, "table", lambda style: real(style) + (("Editing", "Ctrl-Shift-J", "Join lines"),))
    assert keytable.unaccounted(keymap.STYLE_MODERN) == [("Ctrl-Shift-J", "Join lines")]


# @scenario SC-edit-model-33
def test_the_lists_name_no_command_the_table_lacks():
    there = {command for style in keymap.STYLES for _context, _key, command in keytable.table(style)}
    assert sorted((set(keytable.ACTIONS) | set(keytable.NOT_WALKED)) - there) == []
    assert not set(keytable.ACTIONS) & set(keytable.NOT_WALKED)


# @scenario SC-edit-model-33
def test_what_the_table_calls_walked_is_drawn():
    """An action behind a key of the table is one the walks draw, in some style."""
    drawn = set(walk.drawn_actions())
    behind = {keytable.action_of(*row) for style in keymap.STYLES for row in keytable.table(style)} - {None}
    assert sorted(behind - drawn) == []


# @scenario SC-edit-model-33
@pytest.mark.parametrize("style", keymap.STYLES)
def test_only_keys_no_terminal_sends_have_no_bytes(style):
    """Every other key of a walked command can be pressed: a name the reader of the table does not know is no silent gap."""
    without = {key for context, key, command in keytable.table(style)
               if keytable.action_of(context, key, command) and ".." not in key
               and None in [keytable.key_bytes(part) for part in key.split(" ")]}
    assert {key for key in without if not key.startswith("Sun ")} <= set(keytable.NO_BYTES)


# @scenario SC-edit-model-33
def test_a_walk_presses_second_keys_and_says_which(tmp_path):
    row = next(r for r in covering.load() if r.lv["keys"] == keymap.STYLE_OLD and r.lv["window"] == "file")
    w = lockstep.Walk(str(tmp_path), None, 1, 60, row=row).run()
    assert w.disagreements == [] and w.lost == []
    pressed = [h for h in w.history if " by " in h]
    assert pressed, "one of the second keys was drawn in 60 steps"
    assert all(w.key_choices[h.split(" ")[0]] for h in pressed)
