"""Short key sequences, each run on the model and on the editor, that hold the model to the places the editor manual
gives markers and to the count of changes: where a marker set anew stays when Undo brings text back, what a copy of a
last line without a break counts, and a block moved to its own end where that end is a wrap."""
import pytest

pytest.importorskip("pyte")

from edit_model import covering, keymap, model  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

REPLAYS = {"undo": "undo", "redo": "redo"}
WRAP_RC = "[General]\nMaxColumn : 40\n"
MODERN_WRAP_RC = "[General]\nOptions2 : 153\nMaxColumn : 40\nKeysNotice : 1\n"
# one line of 74 bytes (two rows at 40 columns), an indented line, an empty one and two short ones
TEXT = ("aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll mmmm nnnn oooo\n    int x;\n\nabab abab\nz")
LONG = "aaaa bbbb cccc dddd eeee ffff gggg hhhh" * 3 + "\nx\n"


def _state(win):
    return (list(win.lines), win.cursor, [model._dump_marker(p) for p in win.pt], win.save, (win.mb, win.me))


def _hold_the_model_to_the_editor(tmp_path, text, actions, rc=None):
    """Press @actions on the editor and apply them to the model; text, cursor, markers, count and block agree after
    every one."""
    style = keymap.STYLE_MODERN if rc and "KeysNotice" in rc else keymap.STYLE_OLD
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(rc), clip=s.last.windows.get(0))
        for action in actions:
            name, arg = action if isinstance(action, tuple) else (action, None)
            st.view = s.last.win.view
            steps = len(st.undo)
            st = model.apply(st, model.Action(name, arg))
            got = s.send(keymap.keys_for(style, name, arg), replay=REPLAYS.get(name)).win
            if name not in REPLAYS and len(st.undo) > steps:
                st.undo[-1].pieces = list(got.recs_ud)
            if name == "undo" and st.redo:
                st.redo[-1].redo_pieces = list(got.recs_rd)
            editor = _state(got)
            mine = (st.lines(), (st.y, st.x), [tuple(p) for p in st.pt],
                    st.save if st.save_known else got.save, (st.mb, st.me))
            assert mine == editor, (actions, name)


# @scenario SC-edit-model-28
@pytest.mark.parametrize("text,actions,rc", [
    (TEXT, ["home", "left", "word_right", "delete_word", ("marker_set", 1), "undo"], None),
    (TEXT, ["word_right", "end", "delete_word_left", ("marker_set", 1), "undo"], WRAP_RC),
    (LONG, ["home", "block_begin", "end", "block_end", "block_copy", "comment_toggle", "enter", ("marker_set", 1),
            "undo"], MODERN_WRAP_RC),
], ids=["word", "word-left-at-a-wrap", "return-in-a-commented-wrapped-line"])
def test_a_marker_set_anew_stays_where_it_is_when_undo_brings_text_back(tmp_path, text, actions, rc):
    """Text goes, a marker is set at that place, Ctrl-U: the marker stays in front of the text that comes back.  One at
    the start of the second half of a broken line goes back with its letter."""
    _hold_the_model_to_the_editor(tmp_path, text, actions, rc)


# @scenario SC-edit-model-26
def test_copying_a_last_line_that_got_no_break_counts_the_break(tmp_path):
    """Delete Word takes the last line's end away; Duplicate Line Up then gives it a break, which is a change of its
    own in the count towards the autosave."""
    rc = next(r for r in covering.load() if r.name == "r077").xwperc()
    _hold_the_model_to_the_editor(tmp_path, "abc\ndef\n",
                                  ["shift_file_end", "left", "delete_word", "duplicate_line_up"], rc)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("to_the_end", [["down", "home"], ["end"]], ids=["start-of-next-row", "end-of-row"])
def test_move_block_to_its_own_end_at_a_wrap_makes_no_step(tmp_path, to_the_end):
    """The end of a wrapped row and the start of the next are one place: Ctrl-K V there leaves the text, the block and
    the Undo list as they are."""
    _hold_the_model_to_the_editor(tmp_path, TEXT,
                                  ["block_begin", "end", "block_end"] + to_the_end + ["block_move", "undo"], WRAP_RC)


# @scenario SC-edit-model-33
@pytest.mark.parametrize("actions", [
    ["down", "block_line", "help_highlight", "help_strip", "undo", "redo"],
    ["window_bottom", "window_top"],
], ids=["help-marks-taken-off", "window-ends"])
def test_the_model_knows_the_help_marks_and_the_window_ends(tmp_path, actions):
    """Keys the walks draw from the editor's table: each gives the text, the cursor and the count the editor gives."""
    _hold_the_model_to_the_editor(tmp_path, TEXT, actions)


# @scenario SC-edit-model-26
def test_move_block_to_its_own_end_behind_text_undo_brought_back(tmp_path):
    """The same place, with the block an Undo marked: the text it gave back ends where the second row starts."""
    _hold_the_model_to_the_editor(tmp_path, TEXT,
                                  ["right", "right", "right", "delete_word", "undo", "down", "home", "block_move",
                                   "undo", "file_end"], WRAP_RC)
