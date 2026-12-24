"""Undo and Redo mark the text they bring back.  That mark shows what came back and is no block of the user's: it ends
when the cursor leaves the text, so no command works on lines the user has left.  A block the user marked stays."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

TEXT = "aa\nbb\ncc\ndd zz\n"
CONFIG = "[General]\nOptions2 : 2201\nKeysNotice : 1\n"       # the Modern keys
# Ctrl-Del takes "dd ", Undo gives it back and marks it; then the user goes to "bb".
BROUGHT_BACK = ("file_end", "home", "delete_word", "undo")
TO_BB = ("file_start", "down")


def _session(tmp_path, text=TEXT, config=CONFIG):
    return EditSession(str(tmp_path), text, filename="t.txt", xwperc=config)


def _press(s, *names):
    w = None
    for name in names:
        w = s.send(keymap.keys_for(keymap.STYLE_MODERN, name)).win
    return w


def _lines(w):
    return [data.decode() for _end, data in w.lines]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command,want", [
    ("duplicate_line", ["aa", "bb", "bb", "cc", "dd zz"]),
    ("move_line_up", ["bb", "aa", "cc", "dd zz"]),
    ("move_line_down", ["aa", "cc", "bb", "dd zz"]),
    ("block_indent", ["aa", "bb", "cc", "dd zz"]),
    ("block_copy", ["aa", "bb", "cc", "dd zz"]),
    ("block_move", ["aa", "bb", "cc", "dd zz"]),
    ("block_delete", ["aa", "bb", "cc", "dd zz"]),
])
def test_after_an_undo_a_command_elsewhere_leaves_the_returned_text_alone(tmp_path, command, want):
    with _session(tmp_path) as s:
        w = _press(s, *BROUGHT_BACK)
        assert (_lines(w), w.mb, w.me) == (["aa", "bb", "cc", "dd zz"], (3, 0), (3, 3)), (w.mb, w.me)
        w = _press(s, *TO_BB)
        assert w.mb == w.me, (w.mb, w.me)
        assert _lines(_press(s, command)) == want


# @scenario SC-edit-model-26
def test_the_returned_text_is_still_the_block_right_after_the_undo(tmp_path):
    with _session(tmp_path) as s:
        w = _press(s, *BROUGHT_BACK, "block_delete")
        assert _lines(w) == ["aa", "bb", "cc", "zz"]


# @scenario SC-edit-model-26
def test_the_mark_of_a_redo_ends_too(tmp_path):
    with _session(tmp_path) as s:
        s.send(["x"])
        w = _press(s, "undo", "redo")
        assert w.mb != w.me, (w.mb, w.me)
        w = _press(s, "file_end")
        assert w.mb == w.me, (w.mb, w.me)


# @scenario SC-edit-model-26
def test_a_line_command_that_takes_the_mark_along_does_not_make_it_the_users(tmp_path):
    """Undo, Duplicate Line on the text that came back, then away: the mark went to the copy and ends there."""
    with _session(tmp_path) as s:
        w = _press(s, *BROUGHT_BACK, "duplicate_line")
        assert (_lines(w)[3:], w.mb, w.me) == (["dd zz", "dd zz"], (4, 0), (4, 3)), (w.lines, w.mb, w.me)
        w = _press(s, *TO_BB, "duplicate_line")
        assert _lines(w) == ["aa", "bb", "bb", "cc", "dd zz", "dd zz"]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("back", [(), ("block_delete", "undo")], ids=["marked", "deleted-and-back"])
def test_a_block_the_user_marked_stays_when_the_cursor_leaves(tmp_path, back):
    """Ctrl-K B and Ctrl-K K around "dd ".  Deleted and brought back by Undo it is the user's block as before."""
    with _session(tmp_path) as s:
        w = _press(s, "file_end", "home", "block_begin", "right", "right", "right", "block_end", *back)
        assert (w.mb, w.me) == ((3, 0), (3, 3)), (w.mb, w.me)
        w = _press(s, *TO_BB)
        assert (w.mb, w.me) == ((3, 0), (3, 3)), (w.mb, w.me)
        assert _lines(_press(s, "block_copy")) == ["aa", "dd bb", "cc", "dd zz"]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["comment_toggle", "duplicate_line", "tab"])
def test_an_action_on_the_mark_taken_back_gives_no_block_of_the_users(tmp_path, command):
    """Undo marks "dd ", a command runs, a second Undo takes it back with the mark: still a mark that ends."""
    with _session(tmp_path) as s:
        w = _press(s, *BROUGHT_BACK, command, "undo")
        assert _lines(w) == ["aa", "bb", "cc", "dd zz"], w.lines
        w = _press(s, *TO_BB)
        assert w.mb == w.me, (w.mb, w.me)
        assert _lines(_press(s, "duplicate_line")) == ["aa", "bb", "bb", "cc", "dd zz"]


# @scenario SC-edit-model-26
def test_a_block_marked_after_the_undo_is_the_users(tmp_path):
    with _session(tmp_path) as s:
        w = _press(s, *BROUGHT_BACK, "block_line", *TO_BB)
        assert (w.mb, w.me) != (w.cursor, w.cursor) and w.mb != w.me, (w.mb, w.me)
        assert _lines(_press(s, "duplicate_line"))[3:] == ["dd zz", "dd zz"]
