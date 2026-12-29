"""The keys of the text, read from the editor's own key table (we_bindings.c, by the dump of tools/keymap-texi).

A walk draws an action and presses one of the keys the table has for it, so a second key of a command (Alt-Backspace for
Undo, Shift-Del for Cut) is walked without anybody naming it here.  And every command the table has for the text is either
an action of the walks (``ACTIONS``) or stands in ``NOT_WALKED`` with the reason; ``unaccounted`` names the others, so a
new key cannot be forgotten: test_edit_model_keytable.py is red until somebody has said which it is.
"""
import functools
import os
import re

import gui_owner

from . import keymap

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
TOOL = os.path.join(ROOT, "tools", "keymap-texi")
DUMP_S = 30                 # the most the table's dump takes
TABLE_STYLE = {keymap.STYLE_OLD: "borland", keymap.STYLE_MODERN: "modern"}
# The parts of the table whose keys reach the text.
CONTEXTS = ("Editing", "Cursor keys", "After Ctrl-K", "After Ctrl-O")

# The table's words for a command -> the action a walk draws.  With Shift a cursor key is the action "shift_...".
ACTIONS = {
    "Cursor up": "up", "Cursor down": "down", "Cursor left": "left", "Cursor right": "right",
    "Word left": "word_left", "Word right": "word_right", "Page up": "page_up", "Page down": "page_down",
    "Start of line": "home", "End of line": "end", "Start of file": "file_start", "End of file": "file_end",
    "Insert/Overwrite": "insert_toggle", "Special characters": "literal_toggle",
    "Delete character": "delete", "Delete word right": "delete_word", "Delete word left": "delete_word_left",
    "Delete to end of line": "kill_to_eol", "Delete line": "delete_line",
    "Undo": "undo", "Redo": "redo", "Cut": "edit_cut", "Copy": "edit_copy", "Paste": "edit_paste", "Save": "save",
    "Begin mark": "block_begin", "End mark": "block_end", "Hide block": "block_hide", "Mark line": "block_line",
    "Mark whole text": "block_all", "Go to block start": "block_goto_begin", "Go to block end": "block_goto_end",
    "Copy block": "block_copy", "Move block": "block_move", "Delete block": "block_delete",
    "Move block right": "block_indent", "Move block left": "block_unindent",
    "Set marker": "marker_set", "Go to marker": "marker_goto",
    "Help button": "help_button", "Help highlight": "help_highlight", "Help header": "help_header",
    "Help page end": "help_end", "Delete help marks": "help_strip",
    "Top of window": "window_top", "Bottom of window": "window_bottom",
    "Toggle comment": "comment_toggle", "Comment lines": "comment_add", "Uncomment lines": "comment_remove",
    "Move line up": "move_line_up", "Move line down": "move_line_down",
    "Duplicate line": "duplicate_line", "Duplicate line up": "duplicate_line_up", "Unindent": "unindent",
    "Change case": "change_case", "Go to line": "goto_line", "Matching bracket": "matching_bracket",
    "Select word": "select_word",
}

# Actions whose keys are followed by what the user says to a dialog, so the table's keys alone do not make them.
_ASKING = ("marker_set", "marker_goto", "change_case", "goto_line")

# Every action behind a key of the table that takes no argument.
ACTIONS_WALKED = frozenset(a for name in ACTIONS.values() for a in (name, "shift_" + name)
                           if name not in _ASKING)

_SEARCH = "the model has no search of its own yet: where the next hit is and how it is marked"
_BEAUTIFY = "the model does not know the C layout rules of the beautifier"
_ELSEWHERE = "opens a box or another window and leaves the text alone"
NOT_WALKED = {
    "Find": _SEARCH, "Search again": _SEARCH, "Find previous": _SEARCH,
    "Beautify block": _BEAUTIFY, "Beautify": _BEAUTIFY,
    "Read block": "what goes in comes from a file picked in the File Manager, outside the text the model holds",
    "Replace": "the walk presses Change All from the menu; the question asked at each hit is not modelled",
    "Show buffer": _ELSEWHERE, "Write block": _ELSEWHERE, "Save as": _ELSEWHERE, "Grep": _ELSEWHERE, "New": _ELSEWHERE,
    "Close all windows": _ELSEWHERE, "Hover": _ELSEWHERE, "Show definition": _ELSEWHERE,
    "Show next definition": _ELSEWHERE, "Check help file": _ELSEWHERE,
    "Block commands": "the first half of the keys after Ctrl-K", "Editing commands": "the first half of the keys after Ctrl-O",
}

# Keys the table has that no terminal sends to it: another action takes their bytes, or there are none.
NO_BYTES = {
    "Ctrl-[": "a terminal sends Esc for it",
}

_CURSOR = {"Up": "A", "Down": "B", "Right": "C", "Left": "D", "Home": "H", "End": "F"}
_TILDE = {"Ins": 2, "Del": 3, "PgUp": 5, "PgDn": 6}
_MODIFIER = {"Shift": 1, "Alt": 2, "Ctrl": 4}
BACKSPACE_CODE = 127


def key_bytes(name):
    """What a terminal sends for one key of the table (``Ctrl-Shift-Left``), or None when no terminal sends it."""
    if name in NO_BYTES or name.startswith("Sun "):
        return None
    *mods, last = re.split(r"-(?=.)", name)
    bits = sum(_MODIFIER[m] for m in mods)
    if last in _CURSOR:
        return "\033[1;%d%s" % (bits + 1, _CURSOR[last]) if bits else "\033[" + _CURSOR[last]
    if last in _TILDE:
        return "\033[%d;%d~" % (_TILDE[last], bits + 1) if bits else "\033[%d~" % _TILDE[last]
    if last == "Tab" and mods == ["Shift"]:
        return "\033[Z"
    if last == "Backspace":
        return "\033\x7f" if mods == ["Alt"] else "\033[27;%d;%d~" % (bits + 1, BACKSPACE_CODE)
    if last == "F2" and not mods:
        return keymap.F2
    if len(last) != 1:
        return None
    if mods == ["Ctrl"] and (last.isalpha() or last in "_/"):
        return "\x1f" if last in "_/" else chr(ord(last) & 0x1F)
    if mods == ["Alt"]:
        return "\033" + last.lower()
    if not mods:
        return last.lower()
    return "\033[27;%d;%d~" % (bits + 1, ord(last))


@functools.lru_cache(maxsize=None)
def table(style):
    """((context, key, command), ...) of the text's keys in @style, as the editor's table has them."""
    out = gui_owner.run_tool([TOOL, "--dump", TABLE_STYLE[style]], DUMP_S, check=True).stdout.decode()
    rows = [line.split(" | ") for line in out.splitlines()]
    return tuple((r[0], r[2], r[3]) for r in rows if r[0] in CONTEXTS)


def action_of(context, key, command):
    """The walk's action behind a key of the table, or None."""
    action = ACTIONS.get(command)
    if action is not None and context == "Cursor keys" and re.match(r"(Ctrl-)?Shift-(?=[A-Z][a-z])", key):
        action = "shift_" + action
    return action


def keys_of(style, action):
    """Every way the table of @style has to press @action, as lists of what a terminal sends."""
    out = []
    for context, key, command in table(style):
        if ".." in key or action_of(context, key, command) != action:
            continue
        parts = [key_bytes(part) for part in key.split(" ")]
        if None not in parts:
            out.append(parts)
    return out


def unaccounted(style):
    """The keys whose command is no action of a walk and has no reason to be none."""
    return [(key, command) for context, key, command in table(style)
            if action_of(context, key, command) is None and command not in NOT_WALKED]
