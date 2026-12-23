"""Where the cursor is after Undo and Redo of the line commands: Alt-Up, Alt-Down
and Duplicate Line.

What a user expects: Ctrl-U puts the cursor where it was before the command,
Ctrl-Y (Redo) puts it where the command left it, with the moved or copied line.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STY = keymap.STYLE_MODERN
TEXT = "one\ntwo\nthree\nfour\n"


def _send(s, *names):
    keys = []
    for n in names:
        keys += keymap.keys_for(STY, n)
    return s.send(keys).win


def _cursor(win):
    return tuple(win.cursor)


# (command, rows moved down before the command, the cursor after the command)
CASES = [
    ("move_line_up", 2, (1, 2)),
    ("move_line_down", 1, (2, 2)),
    ("duplicate_line", 1, (2, 2)),
    ("duplicate_line_up", 1, (1, 2)),
]


@pytest.mark.parametrize("command,downs,after", CASES)
def test_undo_and_redo_of_a_line_command_put_the_cursor_where_a_user_expects(tmp_path, command, downs, after):
    with EditSession(str(tmp_path), TEXT, filename="t.c", xwperc=keymap.xwperc_for(STY)) as s:
        _send(s, "file_start", *(["down"] * downs), "right", "right")
        before = _cursor(s.last.win)
        _send(s, command)
        assert _cursor(s.last.win) == after, "after the command; before it %s, rows %s" % (
            before, [r[1] for r in s.last.win.lines])
        rows = [r[1] for r in s.last.win.lines]
        _send(s, "undo")
        assert _cursor(s.last.win) == before, "Ctrl-U: where the cursor was before the command"
        _send(s, "redo")
        assert _cursor(s.last.win) == after, "Ctrl-Y: where the command left it"
        assert [r[1] for r in s.last.win.lines] == rows
