"""The keyboard the graphical twins press for the model's keys.

The model's tables write a key as the bytes a terminal sends.  The graphical
twins (tests/x11/test_edit_model.py and its Wayland twin) press the key a
user presses, through ``gui_session.gui_key``.  A key with no entry there
would stop a twin for a reason that is the adapter's, never the editor's, so
every key any row of the array can send must have one, and the entries that
differ from the plain reading (Alt, Ctrl and Shift on the CSI sequences) are
pinned one by one.  No display is needed here.
"""
import pytest

from edit_model import covering, gui_session, keymap, lockstep
from edit_model.oracle import (ALT_BACKSPACE, CTRL_DEL, CTRL_END, CTRL_HOME, CTRL_INS,
                               CTRL_LEFT, CTRL_PGDN, CTRL_PGUP, DELETE, ENTER, ESC, F2,
                               INSERT, SHIFT_DEL, SHIFT_END, SHIFT_HOME, SHIFT_INS,
                               SHIFT_LEFT, SHIFT_UP, alt, ctrl)

ROWS = covering.load()
KEYS_NEEDING_ARG = ("type", "replace_all", "option_set", "marker_set", "marker_goto")


def _every_key_of_the_tables():
    """[(where, key)]: every key the tables of both styles can send."""
    out = []
    names = set(keymap._OLD) | set(keymap.PRIMARY_ALIASES) | set(KEYS_NEEDING_ARG)
    for style in keymap.STYLES:
        for name in sorted(names):
            if not keymap.available(style, name):
                continue
            for key in keymap.keys_for(style, name, keymap.sample_arg(name)):
                out.append(("%s/%s" % (style, name), key))
    return out


def _every_key_of_the_preludes():
    """[(where, key)]: every key a row's prelude sends."""
    out = []
    for row in ROWS:
        w = lockstep.Walk("unused", None, 1, 0, row=row)
        for name, arg in row.prelude():
            for key in w.keys_of(name, arg):
                out.append(("%s/%s" % (row.name, name), key))
    return out


# @scenario SC-edit-model-62
def test_every_key_the_model_can_send_has_a_keyboard_key():
    """No key of either style's tables, and no key of any row's prelude, is
    left without the key a user presses."""
    missing = []
    for where, key in _every_key_of_the_tables() + _every_key_of_the_preludes():
        try:
            gui_session.gui_key(key)
        except gui_session.UntranslatedKey:
            missing.append((where, key))
    assert missing == [], missing


@pytest.mark.parametrize("terminal,keyboard", [
    (ENTER, ("key", "Return")),
    ("\t", ("key", "Tab")),
    (ESC, ("key", "Escape")),
    ("\x7f", ("key", "BackSpace")),
    (DELETE, ("key", "Delete")),
    (INSERT, ("key", "Insert")),
    (F2, ("key", "F2")),
    ("\033[1;3Q", ("key", "alt+F2")),
    (SHIFT_LEFT, ("key", "shift+Left")),
    (SHIFT_UP, ("key", "shift+Up")),
    (SHIFT_HOME, ("key", "shift+Home")),
    (SHIFT_END, ("key", "shift+End")),
    (CTRL_LEFT, ("key", "ctrl+Left")),
    ("\033[1;6D", ("key", "ctrl+shift+Left")),
    (CTRL_HOME, ("key", "ctrl+Home")),
    (CTRL_END, ("key", "ctrl+End")),
    (CTRL_PGUP, ("key", "ctrl+Prior")),
    (CTRL_PGDN, ("key", "ctrl+Next")),
    (CTRL_INS, ("key", "ctrl+Insert")),
    (SHIFT_INS, ("key", "shift+Insert")),
    (SHIFT_DEL, ("key", "shift+Delete")),
    (CTRL_DEL, ("key", "ctrl+Delete")),
    (ESC + INSERT, ("key", "alt+Insert")),
    (ALT_BACKSPACE, ("key", "alt+BackSpace")),
    ("\033[27;5;127~", ("key", "ctrl+BackSpace")),
    ("\033[27;6;75~", ("key", "ctrl+shift+k")),
    (ctrl("k"), ("key", "ctrl+k")),
    (ctrl("t"), ("key", "ctrl+t")),
    (alt("f"), ("key", "alt+f")),
    (ESC + ctrl("a"), ("key", "alt+ctrl+a")),
    ("x", ("text", "x")),
    ("é", ("text", "é")),
    (" ", ("text", " ")),
    ("{", ("text", "{")),
])
def test_a_terminal_key_is_the_keyboard_key_a_user_presses(terminal, keyboard):
    """Each entry that is not the plain reading of its bytes."""
    assert gui_session.gui_key(terminal) == keyboard


def test_a_key_with_no_entry_is_the_adapters_failure_and_says_so():
    """An unknown sequence raises the adapter's own error, so a hole never
    reads as an editor finding."""
    with pytest.raises(gui_session.UntranslatedKey):
        gui_session.gui_key("\033[99;9Z")
