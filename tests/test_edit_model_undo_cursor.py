"""Where Ctrl-U and Ctrl-R leave the cursor and the block, for each kind of
step, on the editor and on the model with the same keys.

The editor is right (1.5.30a does it so, and the undo layout review settles
it): after the Undo of a deletion the cursor stands behind the text that came
back, with the block on it; after a Redo that puts text in again the cursor
stands behind that text; a deleted line gives back the cursor and the block
as they were (editor chapter); a character written over another goes back
over where the cursor was and marks nothing; an Undo or Redo that only takes
text out leaves the cursor where the text began.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap, model  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

TEXT = "alpha one\nbeta two\n  gamma three\ndelta\nlast line here\n"
STYLE = keymap.STYLE_OLD
RC = keymap.xwperc_for(STYLE)

# kind: (the keys that bring the session to the place, the action under test)
SETUP_MARK = [("block_line", None)]
CASES = {
    "type_insert": ([("down", None), ("right", None), ("right", None)], ("type", b"X")),
    "type_overwrite": ([("insert_toggle", None), ("right", None), ("right", None)], ("type", b"X")),
    "backspace": ([("down", None), ("right", None), ("right", None)], ("backspace", None)),
    "backspace_joins_a_line": ([("down", None)], ("backspace", None)),
    "delete": ([("down", None), ("right", None)], ("delete", None)),
    "delete_joins_a_line": ([("down", None), ("end", None)], ("delete", None)),
    "delete_word": ([("right", None), ("right", None)], ("delete_word", None)),
    "kill_to_end_of_row": ([("right", None), ("right", None)], ("kill_to_eol", None)),
    "enter": ([("down", None), ("right", None), ("right", None)], ("enter", None)),
    "tab": ([("down", None), ("right", None)], ("tab", None)),
    "paste": (SETUP_MARK + [("down", None), ("down", None), ("right", None), ("edit_copy", None)],
              ("edit_paste", None)),
    "cut": (SETUP_MARK, ("edit_cut", None)),
    "block_copy": (SETUP_MARK + [("down", None), ("down", None), ("right", None)],
                   ("block_copy", None)),
    "block_move": (SETUP_MARK + [("down", None), ("down", None), ("right", None)],
                   ("block_move", None)),
    "block_delete": (SETUP_MARK, ("block_delete", None)),
    "block_indent": (SETUP_MARK, ("block_indent", None)),
}


def _keys(name, arg=None):
    return keymap.keys_for(STYLE, name, arg)


@pytest.mark.parametrize("kind", sorted(CASES))
def test_undo_and_redo_leave_the_cursor_and_the_block_as_the_editor_does(tmp_path, kind):
    setup, (name, arg) = CASES[kind]
    with EditSession(str(tmp_path), TEXT, filename="t.txt", xwperc=RC) as s:
        for n, a in setup:
            s.send(_keys(n, a))
        w = s.last.win
        st = model.state_from_window(w, model.Options.from_xwperc(RC), clip=s.last.windows.get(0))
        for label, action, action_arg in (("the action", name, arg), ("Undo", "undo", None),
                                          ("Redo", "redo", None)):
            st.view = s.last.win.view
            st = model.apply(st, model.Action(action, action_arg))
            got = s.send(_keys(action, action_arg)).win
            assert list(got.lines) == st.lines(), "%s: the text" % label
            assert got.cursor == (st.y, st.x), "%s: the cursor, the editor %s" % (label, got.cursor)
            assert (got.mb, got.me) == (st.mb, st.me), "%s: the block" % label
