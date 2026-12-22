"""Where the model and the editor disagreed in short walks, one row per cause,
each run on the model and on the editor with the same keys and text.  The
manual or the compatibility chapter decides; the side that differs from it
is the one that was fixed.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap, model  # noqa: E402
from edit_model.oracle import END, ESC, EditSession, ctrl  # noqa: E402

MODEL_WIDTH = 120            # Max. Columns of a window, the default


def _state(rows, y=0, x=0, flg=0):
    st = model.State()
    for line in rows:
        st.rows.append(model.Row(line, model.HARD, st.next_ident))
        st.next_ident += 1
    st.flg = flg
    st.width = MODEL_WIDTH
    st.y, st.x = y, x
    st.mb = st.me = (y, x)
    return st


# @scenario SC-edit-model-26
def test_line_breaks_in_a_read_only_window_keep_the_style_and_say_why(tmp_path):
    """Editor chapter, Read-only windows: a change to a closed window is
    refused and the status row says the text is unchanged; Line Breaks keeps
    the style of a read-only window.  Keys: Alt-F B in a read-only file."""
    st = _state([b"one", b"two"])
    st.ins = model.INS_READONLY
    after = model.apply(st, model.Action("eol_toggle"))
    assert after.eol == st.eol and after.status == model.STATUS_READ_ONLY, "the model"
    with EditSession(str(tmp_path), "one\ntwo\n", filename="t.txt", file_mode=0o444) as s:
        d = s.send(keymap.keys_for(keymap.STYLE_OLD, "eol_toggle"))
        assert d.says == 1 and model.STATUS_READ_ONLY in s.display()[-1], "the editor"
        assert d.win.eol == "lf"


# @scenario SC-edit-model-26
def test_top_of_file_on_the_first_row_goes_to_the_first_column_in_both_styles(tmp_path):
    """Compatibility chapter: in both styles Ctrl-Page Up on the first row
    moves to the first column.  Keys: End, then Esc Ctrl-A (the Borland
    style's top of file)."""
    st = _state([b"hello world and more", b"second"], 0, 20)
    after = model.apply(st, model.Action("file_start"))
    assert (after.y, after.x) == (0, 0), "the model"
    with EditSession(str(tmp_path), "hello world and more\nsecond\n", filename="t.txt") as s:
        s.send([END])
        got = s.send([ESC + ctrl("a")]).win
    assert got.cursor == (0, 0), "the editor"
