"""Where the model and the editor disagreed in short walks, one row per cause,
each run on the model and on the editor with the same keys and text.  The
manual or the compatibility chapter decides; the side that differs from it
is the one that was fixed.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap, model  # noqa: E402
from edit_model.oracle import END, ESC, RIGHT, EditSession, alt, ctrl  # noqa: E402

MODEL_WIDTH = 120            # Max. Columns of a window, the default
# An Undo or a Redo is answered when the editor says its step is replayed.
REPLAY_KINDS = {"undo": "undo", "redo": "redo"}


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
def test_the_dump_gives_the_find_hit_and_the_checks_hold_it_to_the_text(tmp_path):
    """The window's find hit is in the dump (fm=: start and end, row and
    column): none before a Find, the word's place while Replace asks about
    the hit it found (the mark is only shown then).  The self-check
    reports a hit that ends before it starts."""
    from edit_model import selfcheck
    from edit_model.oracle import ENTER, Window, alt
    with EditSession(str(tmp_path), "one\ntwo\nthree\n", filename="t.txt") as s:
        assert s.last.win.fm == ((-1, -1), (-1, -1))
        s.send([alt("s"), "r", "t", "w", "o", alt("n"), "2"])
        d = s.send([ENTER])                 # Replace asks about the hit it found
        assert d.ctx == "message" and d.win.fm == ((1, 0), (1, 3)), d.win.fm
        assert selfcheck.check_other_marks(d.win, d.win.lines) == []
    w = Window(["W", "1", "t.c"] + ["%s=%s" % kv for kv in {
        "ro": 0, "mx": 120, "y": 0, "x": 0, "mb": "0,0", "me": "0,0", "ks": "0,0", "ins": 1,
        "flg": 0, "save": 0, "view": "0,0,1,0,20,79", "pt": "-1,-1", "brp": "-", "ud": 0,
        "rd": 0, "fm": "1,3/1,0"}.items()])
    w.lines = [("H", b"abc"), ("H", b"abcdef")]
    assert [c for c, _d in selfcheck.check_other_marks(w, w.lines)] == ["find-mark"]


# @scenario SC-edit-model-26
def test_typing_the_byte_that_is_already_there_changes_and_counts_nothing(tmp_path):
    """Compatibility chapter: a key that types the byte that is already
    there changes nothing and does not mark the window as modified.  Keys:
    Insert (overwrite mode), Right, then Space over the space of "a b"."""
    from edit_model.oracle import INSERT
    st = _state([b"a b"], 0, 1)
    st.ins = 0                       # overwrite
    after = model.apply(st, model.Action("type", b" "))
    assert (after.save, after.ud, after.lines()) == (st.save, st.ud, st.lines()), "the model"
    assert (after.y, after.x) == (0, 2)
    with EditSession(str(tmp_path), "a b\n", filename="t.txt") as s:
        s.send([INSERT, RIGHT])
        before = s.last.win
        got = s.send([" "]).win
    assert (got.save, got.ud, list(got.lines)) == (before.save, before.ud, list(before.lines))
    assert got.cursor == (0, 2), "the editor"


# @scenario SC-edit-model-26
def test_a_bookmark_stays_put_when_a_selection_is_replaced(tmp_path):
    """Editor chapter, Markers: a marker keeps its place and one over text
    that has changed goes to the character that stands there now.  Keys, in
    the Selection block mode: End, Ctrl-K 3 (marker 3 at the end of "xé"),
    Shift-Left (selects the é), Tab.  The marker stays at column 3 and goes
    to the end of what stands there now ("x" and the tab: column 2), as one
    settling at the end of the key; it is not pushed back to column 1 by the
    half-way row with the selection gone."""
    from edit_model import covering
    from edit_model.oracle import SHIFT_LEFT
    row = next(r for r in covering.load()
               if r.lv["block"] == "selection" and r.lv["keys"] == "old"
               and r.lv["window"] == "file")
    rc = "[General]\nOptions2 : %d\n" % row.options2()
    with EditSession(str(tmp_path), "x\u00e9\n", filename="t.txt", xwperc=rc) as s:
        s.send([END, ctrl("k"), "3", SHIFT_LEFT])
        w = s.last.win
        st = model.state_from_window(w, model.Options.from_xwperc(rc))
        st.view = w.view
        want = model.apply(st, model.Action("tab"))
        got = s.send(["\t"]).win
    assert list(got.lines) == want.lines()
    assert want.pt[3] == (0, 2), "the model"
    assert model._dump_marker(got.pt[3]) == (0, 2), "the editor"


# @scenario SC-edit-model-26
def test_a_block_shift_of_no_columns_leaves_the_cursor_where_it_is(tmp_path):
    """Compatibility chapter, Ctrl-K I: the block moves Tabstops / 2 columns
    to the right.  With Tabstops 1 that is no column: the text stays and so
    does the cursor.  Keys: Tabstops 1; Ctrl-K B, Down, Right, Ctrl-K K,
    Ctrl-K I over "ab" and "cd"."""
    from edit_model.oracle import DOWN
    rc = "[General]\nTab : 1\n"
    with EditSession(str(tmp_path), "ab\ncd\n", filename="t.txt", xwperc=rc) as s:
        s.send([ctrl("k"), "b", DOWN, RIGHT, ctrl("k"), "k"])
        w = s.last.win
        st = model.state_from_window(w, model.Options.from_xwperc(rc))
        st.view = w.view
        want = model.apply(st, model.Action("block_indent"))
        got = s.send([ctrl("k"), "i"]).win
    assert (want.y, want.x) == (1, 1), "the model"
    assert got.cursor == (1, 1), "the editor"
    assert list(got.lines) == want.lines() == w.lines


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name", ["t.txt", "t.c"])
def test_show_endmark_marks_a_row_as_wide_as_max_columns(tmp_path, name):
    """Options > Editor > Show Endmark: a row that ends a line shows $ after
    its text and a row that goes on shows a backslash, also when the row is
    as wide as Max. Columns, in a C file as in a text file.  Keys: none, a
    file of one line of 30 words (two soft rows) and one row of 60 letters at
    Max. Columns 60."""
    words = " ".join("w%03d" % i for i in range(30))
    text = "head\n" + words + "\n" + "z" * 60 + "\n"
    rc = "[General]\nOptions2 : 154\nMaxColumn : 60\nTab : 4\n"
    with EditSession(str(tmp_path), text, filename=name, xwperc=rc) as s:
        rows = [r[1:78].rstrip() for r in s.display()[2:8]]
        ends = [e for e, _d in s.last.win.lines]
    assert ends == ["H", "S", "S", "H", "H"], ends
    assert rows[0].endswith("head$")
    assert rows[1].endswith("w011 \\"), rows[1]
    assert rows[2].endswith("w023 \\"), rows[2]
    assert rows[3].endswith("w029$"), rows[3]
    assert rows[4].endswith("z" * 60 + "$"), rows[4]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name", ["t.txt", "t.c"])
def test_a_row_with_tabs_is_drawn_to_the_edge_of_the_window(tmp_path, name):
    """A tab takes more columns than bytes: a row of 52 bytes that two tabs
    make 66 columns wide is drawn whole in a window 79 columns wide, in a C
    file as in a text file.  Max. Columns 66 holds it to the last cell."""
    row = "\t\t" + "abcdefghi " * 5
    with EditSession(str(tmp_path), row + "\n", filename=name,
                     xwperc="[General]\nMaxColumn : 66\nTab : 8\n") as s:
        shown = s.display()[2][1:78].rstrip()
    assert shown == (" " * 16 + "abcdefghi " * 5).rstrip(), shown


# @scenario SC-edit-model-26
@pytest.mark.parametrize("between", [("option_set", ("tabn", 8)), ("marker_set", 3)])
def test_a_block_ctrl_k_b_left_open_stays_open_over_the_option_dialog_and_a_marker(
        tmp_path, between):
    """Selection block mode: Ctrl-K B starts a block that stays open until
    Ctrl-K K, and a move does not collapse it.  The option dialog and a
    marker key write no block end, so the block is still open after them:
    Page Down leaves it empty at the place Ctrl-K B put it.  Keys: Ctrl-K B,
    the dialog (Tabstops 8) or Ctrl-K 3, then Page Down."""
    from edit_model import covering
    row = next(r for r in covering.load()
               if r.lv["block"] == "selection" and r.lv["keys"] == "old"
               and r.lv["window"] == "file")
    rc = "[General]\nOptions2 : %d\n" % row.options2()
    text = "".join("line %02d of the text\n" % i for i in range(40))
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(rc),
                                     clip=s.last.windows.get(0))
        for name, arg in (("right", None), ("right", None), ("block_begin", None), between,
                          ("page_down", None)):
            st.view = s.last.win.view
            st = model.apply(st, model.Action(name, arg))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, name, arg)).win
        assert (got.mb, got.me) == ((0, 2), (0, 2)), "the editor"
        assert (st.mb, st.me) == ((0, 2), (0, 2)), "the model"


# @scenario SC-edit-model-26
def test_a_block_indent_that_wraps_a_row_still_shifts_the_whole_block(tmp_path):
    """Ctrl-K I shifts every line of the block; an indent that makes a row of
    the block wrap pushes the block's end down by the row it added, and the
    last line of the block is still shifted.  Keys: Max. Columns 60, a block
    from the first column of the first row to the start of the row after
    "cc" over "aa", a line of 59 characters, "bb", "cc", then Ctrl-K I."""
    from edit_model.oracle import DOWN, HOME
    words = " ".join("w%03d" % i for i in range(12))
    text = "aa\n" + words + "\nbb\ncc\ndd\nee\n"
    rc = "[General]\nMaxColumn : 60\nTab : 8\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        s.send([ESC + ctrl("a"), ctrl("k"), "b"] + [DOWN] * 4 + [HOME, ctrl("k"), "k"])
        w = s.last.win
        st = model.state_from_window(w, model.Options.from_xwperc(rc))
        st.view = w.view
        want = model.apply(st, model.Action("block_indent"))
        got = s.send([ctrl("k"), "i"]).win
    assert [d for _e, d in got.lines][-3:] == [b"    cc", b"dd", b"ee"], "the editor"
    assert list(got.lines) == want.lines(), "the model"
    assert (got.mb, got.me) == (want.mb, want.me) == ((0, 0), (5, 0))


# @scenario SC-edit-model-26
@pytest.mark.parametrize("first_len", [10, 36])
def test_a_breakpoint_of_a_line_that_a_delete_joins_goes_and_comes_back_with_undo(
        tmp_path, first_len):
    """Editor chapter: a breakpoint on a line that was joined to the one above
    comes back with Undo, so while the lines are one it is on none.  When the
    joined line is too long it wraps, and what was the second line is now a
    row that goes on the first; no breakpoint stands on it.  Keys: Max.
    Columns 40, breakpoints on "int main" and on "return", the cursor at the
    end of the first row, Delete, Ctrl-U."""
    from edit_model.oracle import END
    rc = "[General]\nMaxColumn : 40\nTab : 8\n"
    text = "x" * first_len + "\nint main(void)\n{\nreturn 0;\n}\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        for name in ("down", "toggle_breakpoint", "down", "down", "toggle_breakpoint",
                     "file_start"):
            s.send(keymap.keys_for(keymap.STYLE_OLD, name))
        w = s.send([END]).win
        st = model.state_from_window(w, model.Options.from_xwperc(rc), clip=s.last.windows.get(0))
        st.view = w.view
        after = model.apply(st, model.Action("delete"))
        got = s.send(keymap.keys_for(keymap.STYLE_OLD, "delete")).win
        want_rows = [r for r in range(len(got.lines))]
        rows_now = [i for i, (e, _d) in enumerate(got.lines)]
        assert want_rows == rows_now
        continuation = [i for i in got.brp if i > 0 and got.lines[i - 1][0] == "S"]
        assert continuation == [], "the editor: a breakpoint on a row that goes on"
        assert after.brp_rows() == sorted(got.brp), "the model"
        back = s.send(keymap.keys_for(keymap.STYLE_OLD, "undo"), replay="undo").win
        assert sorted(back.brp) == [1, 3]
        again = model.apply(after, model.Action("undo"))
        assert again.brp_rows() == [1, 3]


JOINS = {
    "delete": [("end", None), ("delete", None)],
    "backspace": [("down", None), ("home", None), ("backspace", None)],
    "delete_word": [("end", None), ("delete_word", None)],
    "replace_selection": [("end", None), ("shift_right", None), ("type", b"z")],
}


# @scenario SC-edit-model-26
@pytest.mark.parametrize("width", [40, 120])
@pytest.mark.parametrize("wraps", [False, True])
@pytest.mark.parametrize("join", sorted(JOINS))
def test_a_join_that_leaves_a_row_going_on_the_one_above_drops_its_breakpoint_for_undo_and_redo(
        tmp_path, join, wraps, width):
    """Editor chapter: a breakpoint on a line that was joined to the one above
    is on none while they are one, and Ctrl-U brings it back.  Whatever joins
    the lines (Delete, Backspace at the start of a row, Ctrl-T at the end of a
    row, a typed character over a selection that crosses the break) the model
    and the editor agree on the margin after the join, Undo and Redo, when the
    joined line fits and when it wraps and the second part stays a row."""
    rc = "[General]\nMaxColumn : %d\nTab : 8\n" % width
    first = (width - 6) if wraps else 5
    text = "x" * first + "\nint main(void)\n{\nreturn 0;\n}\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        for name in ("down", "toggle_breakpoint", "down", "down", "toggle_breakpoint",
                     "file_start"):
            s.send(keymap.keys_for(keymap.STYLE_OLD, name))
        w = s.last.win
        st = model.state_from_window(w, model.Options.from_xwperc(rc), clip=s.last.windows.get(0))
        steps = JOINS[join] + [("undo", None), ("redo", None), ("undo", None)]
        marks = []
        for name, arg in steps:
            st.view = s.last.win.view
            st = model.apply(st, model.Action(name, arg))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, name, arg)).win
            on_rows = [i for i in got.brp if i > 0 and got.lines[i - 1][0] == "S"]
            assert on_rows == [], (name, "the editor: a breakpoint on a row that goes on")
            assert st.brp_rows() == sorted(got.brp), (join, name, "model", st.brp_rows(), got.brp)
            marks.append(sorted(got.brp))
        assert marks[-1] == [1, 3] and marks[-3] == [1, 3], marks


# @scenario SC-edit-model-26
@pytest.mark.parametrize("how", ["block_delete", "edit_cut"])
def test_a_break_taken_out_as_a_block_leaves_no_breakpoint_on_a_row_that_goes_on(tmp_path, how):
    """The line break alone is selected and deleted or cut.  The second line's
    text is merged into the first, so its breakpoint goes (compatibility
    chapter, Block copy, move and delete), when the joined line fits and when
    it wraps and the second line's row stays; the lines below keep theirs.
    Ctrl-U gives the line and its breakpoint back, Ctrl-R takes them away again."""
    after = {}
    for first in (5, 34):
        text = "x" * first + "\nint main(void)\n{\nreturn 0;\n}\n"
        folder = tmp_path / str(first)
        folder.mkdir()
        with EditSession(str(folder), text, filename="t.c",
                         xwperc="[General]\nMaxColumn : 40\nTab : 8\n") as s:
            for name in ("down", "toggle_breakpoint", "down", "down", "toggle_breakpoint",
                         "file_start", "end", "shift_right"):
                s.send(keymap.keys_for(keymap.STYLE_OLD, name))
            seen = []
            for k in (how, "undo", "redo", "undo"):
                w = s.send(keymap.keys_for(keymap.STYLE_OLD, k)).win
                seen.append([w.lines[i][1] for i in sorted(w.brp)])
        after[first] = seen
    both = [b"int main(void)", b"return 0;"]
    assert after[5] == after[34] == [[b"return 0;"], both, [b"return 0;"], both], after


# @scenario SC-edit-model-26
@pytest.mark.parametrize("had,steps,want", [
    (False, ("type", "toggle_breakpoint", "undo", "redo", "undo"), [[], [1], [1], [1], [1]]),
    (True, ("type", "toggle_breakpoint", "undo", "redo", "undo"), [[1], [], [], [], []]),
    (False, ("type", "undo", "toggle_breakpoint", "redo", "undo"), [[], [], [1], [1], [1]]),
], ids=["set after the key", "taken off after the key", "set after the undo"])
def test_undo_and_redo_of_a_key_leave_a_breakpoint_toggled_since_as_it_is(
        tmp_path, had, steps, want):
    """Ctrl-U takes back the text and not the user's breakpoint: one set or
    taken off on the line since the key was typed stays set or off."""
    with EditSession(str(tmp_path), "alpha\nint main(void)\n{\n}\n", filename="t.c") as s:
        s.send(keymap.keys_for(keymap.STYLE_OLD, "down"))
        if had:
            s.send(keymap.keys_for(keymap.STYLE_OLD, "toggle_breakpoint"))
        seen = [sorted(s.send(keymap.keys_for(keymap.STYLE_OLD, k, b"x" if k == "type" else None)).win.brp)
                for k in steps]
    assert seen == want, seen


# @scenario SC-edit-model-26
def test_the_dump_says_how_the_last_action_was_cut_in_records(tmp_path):
    """The window's recu= is the newest step of the Undo list (what the last
    key recorded) and recr= that of the Redo list (what the last Ctrl-U
    replayed): one record for a typed letter or a deleted one, several for a
    Backspace that took blanks out with a letter, none on an empty list."""
    with EditSession(str(tmp_path), "ab\n", filename="t.txt") as s:
        w = s.last.win
        assert w.recs_ud == [] and w.recs_rd == []
        w = s.send(keymap.keys_for(keymap.STYLE_OLD, "type", b"x")).win
        assert [k for k, _n in w.recs_ud] == ["R"] and w.recs_rd == []
        assert w.recs_ud[0][1][3] == ord("a"), "a typed change"
        numbers = w.recs_ud[0][1]
        assert len(numbers) == 23 and numbers[4:8] == (0, 0, 0, 0) and numbers[8:12] == (0, 0, 0, 1), \
            "where the change starts and ends, behind and ahead"
        assert numbers[16:18] == (0, 0), "the cursor the record kept"
        w = s.send(keymap.keys_for(keymap.STYLE_OLD, "undo"), replay="undo").win
        assert w.recs_ud == [] and [k for k, _n in w.recs_rd] == ["R"]
        w = s.send(keymap.keys_for(keymap.STYLE_OLD, "delete")).win
        assert w.recs_ud[0][1][3] == ord("r"), "a deleted change"
        assert w.recs_rd == [], "a new change empties the Redo list"


def _margin_after(tmp_path, text, setup, keys, rc="[General]\nMaxColumn : 40\nTab : 8\n"):
    """Run @setup (keys the margin and the cursor are set with, not compared),
    then @keys on the editor and the model together; the breakpoint rows after
    each, and the text, as [(action, editor rows, model rows)]."""
    out = []
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        for name in setup:
            s.send(keymap.keys_for(keymap.STYLE_OLD, name))
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(rc),
                                     clip=s.last.windows.get(0))
        for name in keys:
            st.view = s.last.win.view
            st = model.apply(st, model.Action(name))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, name)).win
            on_row = [i for i in got.brp if i > 0 and got.lines[i - 1][0] == "S"]
            out.append((name, sorted(got.brp), st.brp_rows(), on_row, list(got.lines) == st.lines()))
    return out


# @scenario SC-edit-model-26
@pytest.mark.parametrize("case", ["ctrl_y_on_the_last_row_of_a_wrapped_line",
                                  "return_at_the_wrap_then_a_breakpoint_then_undo"])
def test_a_breakpoint_never_ends_on_a_row_that_goes_on_the_row_above(tmp_path, case):
    """editor.texi: a breakpoint is on a line, never on a row that goes on.
    Where the row that would go on lies just below the rows a change replaced
    (Ctrl-Y of the last row of a wrapped line, a Return at the wrap whose
    Undo joins the line back), the breakpoint leaves the margin with the
    change and Ctrl-U or Ctrl-R gives it back or takes it away again, in the
    editor and in the model."""
    long_line = "w" * 45
    if case.startswith("ctrl_y"):
        text = long_line + "\nbelow\nend\n"
        setup = ["down", "down", "toggle_breakpoint", "up", "up", "down"]   # breakpoint on "below"
        # the cursor is on row 1, the 5 letters that go on the first row
        keys = ["delete_line", "undo", "redo", "undo"]
        got = _margin_after(tmp_path, text, setup, keys)
        assert [a for a, *_ in got] == keys
        for action, editor, mine, on_row, same_text in got:
            assert on_row == [], (action, "a breakpoint on a row that goes on", editor)
            assert editor == mine and same_text, (action, editor, mine)
        assert got[1][1] == [2], "Undo gives the breakpoint back on its line"
    else:
        text = long_line + "\nend\n"
        setup = ["down", "home"]                                         # row 1, after the wrap
        keys = ["enter", "toggle_breakpoint", "undo"]
        got = _margin_after(tmp_path, text, setup, keys)
        for action, editor, mine, on_row, same_text in got:
            assert on_row == [], (action, "a breakpoint on a row that goes on", editor)
            assert editor == mine and same_text, (action, editor, mine)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text", ["w" * 45 + "\nnext line here\nend\n",
                                  "w" * 45 + "\nnext line here\n"],
                         ids=["a row below", "the last row"])
@pytest.mark.parametrize("command", ["block_delete", "edit_cut"])
def test_a_block_delete_from_the_last_row_of_a_wrapped_line_leaves_no_breakpoint_on_a_row_that_goes_on(
        tmp_path, command, text):
    """Ctrl-K Y or Ctrl-X of a block that begins at the start of the last row
    of a wrapped line and ends inside the next line, which holds a breakpoint:
    the rest of that line goes on the wrapped row, so its breakpoint leaves
    the margin, and Ctrl-U gives it back on its line, Ctrl-R takes it off
    again, Ctrl-U gives it back.  The next line is the last of the text in the
    second case, so no row stands below it."""
    setup = ["down", "down", "toggle_breakpoint", "up", "home"]
    keys = ["block_begin", "down", "right", "right", "right", "right", "block_end",
            command, "undo", "redo", "undo"]
    got = _margin_after(tmp_path, text, setup, keys)
    for action, editor, mine, on_row, same_text in got:
        assert on_row == [], (action, "a breakpoint on a row that goes on", editor)
        assert editor == mine and same_text, (action, editor, mine)
    assert got[-4][1] == [] and got[-3][1] == [2] and got[-2][1] == [] and got[-1][1] == [2], got[-4:]


# @scenario SC-edit-model-26
def test_a_block_move_from_the_last_row_of_a_wrapped_line_leaves_no_breakpoint_on_a_row_that_goes_on(
        tmp_path):
    """Ctrl-K V of the same block to the end of the text."""
    text = "w" * 45 + "\nnext line here\nend\n"
    setup = ["down", "down", "toggle_breakpoint", "up", "home"]
    keys = ["block_begin", "down", "right", "right", "right", "right", "block_end",
            "file_end", "block_move", "undo", "redo", "undo"]
    got = _margin_after(tmp_path, text, setup, keys)
    for action, editor, mine, on_row, same_text in got:
        assert on_row == [], (action, "a breakpoint on a row that goes on", editor)
        assert editor == mine and same_text, (action, editor, mine)
    assert got[-4][1] == [] and got[-3][1] == [2] and got[-2][1] == [] and got[-1][1] == [2], got[-4:]


# @scenario SC-edit-model-26
def test_a_block_that_began_on_the_last_row_of_a_wrapped_line_leaves_the_cursor_where_it_began(
        tmp_path):
    """Ctrl-K Y of a block from the start of the last row of a wrapped line to
    the end of the text: the cut joins the line back, so the block began where
    the text now ends, and the cursor stands there, not at the start of that
    row."""
    rc = "[General]\nMaxColumn : 40\nTab : 8\n"
    line = " ".join("word%02d" % i for i in range(12))
    with EditSession(str(tmp_path), line + "\n", filename="t.txt", xwperc=rc) as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(rc),
                                     clip=s.last.windows.get(0))
        for action in ("down", "home", "block_begin", "file_end", "block_end", "block_delete"):
            st.view = s.last.win.view
            st = model.apply(st, model.Action(action))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, action),
                         replay=REPLAY_KINDS.get(action)).win
    assert list(got.lines) == st.lines()
    assert got.cursor == (st.y, st.x) and got.cursor[1] > 0, (got.cursor, (st.y, st.x))
    assert got.mb == got.me == got.cursor


# @scenario SC-edit-model-26
@pytest.mark.parametrize("key", ["up", "page_up", "shift_page_up", "shift_up"])
def test_a_byte_that_is_no_character_is_four_columns_wide_for_the_column_a_move_keeps(
        tmp_path, key):
    """A byte that is no character shows as \\xnn, four columns (compatibility
    chapter), so Up, Down and the page keys, with Shift or without, keep the
    column the user had in screen columns across a row that holds one."""
    from edit_model.oracle import END
    rows = [b"caf\xe9 table", b"\x06 end of page"] + [b"filler row %02d with words" % i
                                                    for i in range(40)]
    assert model.byte_at_col(rows[0], 9, 8) == 6 and model.visual_col(rows[0], 6, 8) == 9
    text = b"\n".join(rows) + b"\n"
    with EditSession(str(tmp_path), text, filename="t.txt") as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(None),
                                     clip=s.last.windows.get(0))
        for action in ["file_end", "up", "up", "right", "right", "right", key, "up"]:
            st.view = s.last.win.view
            st = model.apply(st, model.Action(action))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, action),
                         replay=REPLAY_KINDS.get(action)).win
            assert (got.y, got.x) == (st.y, st.x), (action, got.cursor, (st.y, st.x))


# @scenario SC-edit-model-26
@pytest.mark.parametrize("refused,then", [("block_copy", "down"), ("block_move", "right")])
def test_a_block_command_refused_leaves_the_open_block_open(tmp_path, refused, then):
    """Ctrl-K B starts a block that stays open until Ctrl-K K.  A copy or a
    move of a block with nothing in it is refused before any block end is
    written, so the block is still open and a move without Shift leaves its
    marks where they are, in the selection mode too."""
    rc = "[General]\nOptions2 : 1048\n"
    with EditSession(str(tmp_path), "int a;\nint b;\n", filename="t.c", xwperc=rc) as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(rc),
                                     clip=s.last.windows.get(0))
        for action in ("down", "block_begin", "down", refused, then):
            st.view = s.last.win.view
            st = model.apply(st, model.Action(action))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, action),
                         replay=REPLAY_KINDS.get(action)).win
            assert (got.mb, got.me) == (st.mb, st.me), (action, got.mb, got.me, st.mb, st.me)
    assert got.mb == got.me == (1, 0), "the block stays where Ctrl-K B put it"


def _run_with_pieces(tmp_path, text, actions, name="t.txt"):
    """The actions on the editor and the model, the model told after each key
    how the editor cut it in records (as the walk does); the marks, cursor and
    text of both after each."""
    out = []
    with EditSession(str(tmp_path), text, filename=name) as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(None),
                                     clip=s.last.windows.get(0))
        for action in actions:
            st.view = s.last.win.view
            before_undo = len(st.undo)
            st = model.apply(st, model.Action(action))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, action),
                         replay=REPLAY_KINDS.get(action)).win
            if action not in ("undo", "redo") and len(st.undo) > before_undo:
                st.undo[-1].pieces = list(got.recs_ud)
            if action == "undo" and st.redo:
                st.redo[-1].redo_pieces = list(got.recs_rd)
            out.append((action, (got.mb, got.me), (st.mb, st.me), got.cursor, (st.y, st.x),
                        list(got.lines) == st.lines()))
    return out


# @scenario SC-edit-model-26
def test_the_redo_of_a_deletion_moves_the_block_by_the_bytes_the_record_names(tmp_path):
    """A Delete over a selection of an empty row, Ctrl-U twice and Ctrl-R
    twice: the second Redo takes the break out again and the block, which the
    first Redo put on the break and the row after it, moves back by the
    length of what is taken out, as the record's places say, not as the diff
    of the text would put it among equal empty rows."""
    actions = ["enter", "word_left", "shift_up", "delete", "undo", "undo", "redo", "redo"]
    got = _run_with_pieces(tmp_path, "\n#include <stdio.h>\nint main(void)\n", actions)
    for action, editor, mine, cur_e, cur_m, same_text in got:
        assert same_text and editor == mine and cur_e == cur_m, (action, editor, mine, cur_e, cur_m)


# @scenario SC-edit-model-26
def test_the_anchor_after_a_redo_is_a_place_of_the_text(tmp_path):
    """The key loop copies the cursor into the anchor Shift selects from, and
    the copy is a place of the text: after the Redo of the deletion of a line
    that Undo gave back with blanks typed on it, the cursor and the anchor
    stand together at the start of the empty row, not the anchor where the
    cursor stood on the blanks (the model took the copy before the cursor was
    brought inside the row)."""
    actions = [("tab", None), ("up", None), ("delete_line", None), ("type", b" "), ("type", b" "),
               ("delete_line", None), ("undo", None), ("redo", None)]
    with EditSession(str(tmp_path), "abc\n", filename="t.txt") as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(None),
                                     clip=s.last.windows.get(0))
        for name, arg in actions:
            st.view = s.last.win.view
            before = len(st.undo)
            st = model.apply(st, model.Action(name, arg))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, name, arg),
                         replay=REPLAY_KINDS.get(name)).win
            if name not in ("undo", "redo") and len(st.undo) > before:
                st.undo[-1].pieces = list(got.recs_ud)
            if name == "undo" and st.redo:
                st.redo[-1].redo_pieces = list(got.recs_rd)
            assert got.ks == st.ks and got.cursor == (st.y, st.x), (name, got.ks, got.cursor,
                                                                    st.ks, (st.y, st.x))


# @scenario SC-edit-model-26
def test_a_breakpoint_toggled_on_the_second_row_of_a_wrapped_line_is_on_the_line(tmp_path):
    """editor.texi: a breakpoint is on a line, never on a row that goes on
    the row above.  Ctrl-G B on the second row of a wrapped line sets the
    breakpoint of the line, on its first row, and a second Ctrl-G B on either
    row takes it off."""
    rc = "[General]\nMaxColumn : 40\n"
    got = _margin_after(tmp_path, "w" * 45 + "\nnext\n", [],
                        ["down", "toggle_breakpoint", "up", "toggle_breakpoint"], rc=rc)
    for action, editor, mine, on_row, same_text in got:
        assert on_row == [] and editor == mine and same_text, (action, editor, mine, on_row)
    assert [g[1] for g in got] == [[], [0], [0], []], [g[1] for g in got]


# @scenario SC-edit-model-26
def test_the_dump_counts_the_undos_and_redos_the_editor_finished(tmp_path):
    """A lone Ctrl-U or Ctrl-R is answered when the editor says the step is
    replayed (``replays=``), so a text is never read before an Undo is done.
    An Undo with nothing to undo says so on the status row and does not
    count, and is no error; a key that is answered without the count moving
    and without a word is called a replay not done."""
    from edit_model.oracle import CTRL_R_KEY, CTRL_U_KEY, ReplayNotDone, _check_replay_for_test
    with EditSession(str(tmp_path), "ab\n", filename="t.txt") as s:
        assert s.last.replays == 0
        s.send(keymap.keys_for(keymap.STYLE_OLD, "type", b"x"))
        assert s.send([CTRL_U_KEY]).replays == 1
        d = s.send([CTRL_U_KEY], replay="undo")     # nothing left to undo: not owed, not counted
        assert d.replays == 1
        assert s.send([CTRL_R_KEY], replay="redo").replays == 2
        with pytest.raises(ReplayNotDone):
            _check_replay_for_test(s, CTRL_U_KEY, s.last.replays, s.last)


# @scenario SC-edit-model-26
def test_a_record_that_does_not_fit_the_text_is_called_wrong():
    """The records an action made, laid over the text before it, must give the
    text the model computed: a record that names another row, or whose rows do
    not balance the rows that came and went, stops the walk."""
    from edit_model.lockstep import records_disagree
    before = _state([b"a", b"b", b"c"])
    after = _state([b"a", b"x", b"b", b"c"])
    honest = [("R", (1, 0, 1, 97))]
    assert records_disagree(before, after, honest) is None
    assert "does not fit" in records_disagree(before, after, [("R", (2, 0, 1, 97))])
    assert "rows +2" in records_disagree(before, after, [("R", (1, 0, 2, 97))])
    assert records_disagree(before, after, [("a", (1, 0, 1))]) is None, "no line record, nothing to lay"
    several = [("R", (1, 0, 1, 97)), ("R", (2, 1, 1, 114))]
    assert records_disagree(before, after, several) is None
    assert "above the first span" in records_disagree(before, after, [("R", (2, 0, 1, 97)),
                                                                      ("R", (3, 1, 1, 114))])


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name", ["t.txt", "t.c"])
def test_a_mark_on_the_row_a_return_made_goes_back_to_the_end_of_the_row(tmp_path, name):
    """Return at the end of the last row, a block marked on the new row, then
    Ctrl-U: the row goes and the block goes back to where the break stood,
    the end of the row above, not to the start of it."""
    with EditSession(str(tmp_path), "int a;\n#}\n", filename=name) as s:
        s.send(keymap.keys_for(keymap.STYLE_OLD, "down"))
        s.send(keymap.keys_for(keymap.STYLE_OLD, "end"))
        for action in ("enter", "block_begin", "block_end"):
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, action),
                         replay=REPLAY_KINDS.get(action)).win
        assert (got.mb, got.me) == ((2, 0), (2, 0))
        got = s.send(keymap.keys_for(keymap.STYLE_OLD, "undo"), replay="undo").win
    assert [d for _e, d in got.lines] == [b"int a;", b"#}"]
    assert (got.mb, got.me) == ((1, 2), (1, 2)), (got.mb, got.me)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name", ["t.txt", "t.c"])
def test_the_block_after_the_undo_of_a_tab_that_took_no_blanks_out_stays_where_it_is(
        tmp_path, name):
    """A Tab that put in one tab and took nothing out is one record, so its
    Undo takes the tab out and leaves the block where the user made it, moved
    only as the text taken out moves it.  Keys: Shift-Down and Shift-Left to
    select, Tab, then a new selection with Shift-Ctrl-Home, Ctrl-U."""
    text = "int a;\nint main(void)\n{\n"
    with EditSession(str(tmp_path), text, filename=name) as s:
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(None),
                                     clip=s.last.windows.get(0))
        for action in ("end", "shift_down", "shift_left", "tab", "shift_file_start", "undo"):
            st.view = s.last.win.view
            st = model.apply(st, model.Action(action))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, action),
                         replay=REPLAY_KINDS.get(action)).win
    assert list(got.lines) == st.lines()
    assert (got.mb, got.me) == (st.mb, st.me), (got.mb, got.me, st.mb, st.me)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name", ["t.txt", "t.c"])
@pytest.mark.parametrize("where,right", [("end of the row", 99), ("middle of the row", 2)])
def test_the_block_after_the_undo_of_a_return_follows_the_row_that_goes(
        tmp_path, where, right, name):
    """Return puts one break in a row (no indent, one record): Ctrl-U takes it
    out and the block that was marked after it moves with the rows the replay
    puts back.  A mark on the new second row goes to the start of the first row
    when the Return was at the end of the row, and to where the break stood
    when it was in the middle.  Keys: Return, Ctrl-K B at the first row, the
    start of the second row, Ctrl-K K at the end of the second, Ctrl-U."""
    from edit_model.oracle import DOWN, END, HOME, RIGHT
    text = "int a;\nabcdef\nzz\n"
    with EditSession(str(tmp_path), text, filename=name) as s:
        move = [END] if right == 99 else [HOME] + [RIGHT] * right
        s.send([DOWN] + move)
        st = model.state_from_window(s.last.win, model.Options.from_xwperc(None),
                                     clip=s.last.windows.get(0))
        for name, arg in (("enter", None), ("up", None), ("block_begin", None), ("down", None),
                          ("end", None), ("block_end", None)):
            st.view = s.last.win.view
            st = model.apply(st, model.Action(name, arg))
            s.send(keymap.keys_for(keymap.STYLE_OLD, name, arg))
        st.view = s.last.win.view
        st = model.apply(st, model.Action("undo"))
        got = s.send(keymap.keys_for(keymap.STYLE_OLD, "undo"), replay="undo").win
    assert list(got.lines) == st.lines()
    assert (got.mb, got.me) == (st.mb, st.me), (got.mb, got.me, st.mb, st.me)


WRAPPED = " ".join("w%03d" % i for i in range(30))
WRAP_WIDTH = "[General]\nMaxColumn : 60\n"


def _rows(pairs):
    return [(e, d) for e, d in pairs]


# @scenario SC-edit-model-26
def test_a_block_cut_from_the_start_of_a_wrapped_row_leaves_one_line(tmp_path):
    """Compatibility chapter, Where a moved or pasted block wraps: a line a
    block delete makes, with the rows its soft-wrapped line goes on to, is
    wrapped where the file reader would.  Keys: in a line of 30 words at
    Max. Columns 60, Down Down Home, Ctrl-K B, Esc Ctrl-E, Ctrl-K K,
    Ctrl-K Y.  What is left of the line fits in one row: the row is hard and
    no empty row follows it."""
    from edit_model.oracle import DOWN, HOME
    text = "head\n" + WRAPPED + "\ntail\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=WRAP_WIDTH) as s:
        s.send([DOWN, DOWN, HOME, ctrl("k"), "b", ESC + ctrl("e"), ctrl("k"), "k"])
        w = s.last.win
        st = model.state_from_window(w, model.Options.from_xwperc(WRAP_WIDTH))
        st.view = w.view
        want = model.apply(st, model.Action("block_delete")).lines()
        got = s.send([ctrl("k"), "y"]).win.lines
    assert want == [("H", b"head"), ("H", (" ".join("w%03d" % i for i in range(12)) + " ").encode())]
    assert list(got) == want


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


# @scenario SC-edit-model-26
def test_redo_of_a_tab_typed_over_a_byte_leaves_the_block_as_it_is(tmp_path):
    """A Tab typed in overwrite mode writes over the byte under the cursor as a character does; Ctrl-U and Ctrl-R
    of it leave the block where it was.  The shrunk list of a walk on row r070: Alt-J twice, Insert, Tab, Shift-Right,
    Ctrl-U, Ctrl-R, replayed with the model beside the editor."""
    from edit_model import covering, shrink
    row = next(r for r in covering.load() if r.name == "r070")
    steps = shrink.steps_from_json([[n, None] for n in ("literal_toggle", "insert_toggle", "tab", "shift_right",
                                                         "undo", "redo")])
    walked = shrink.fresh_session(row, 1, steps, str(tmp_path))
    marks = [(d["field"], d["model"], d["editor"]) for d in walked.disagreements if d["field"] == "marks"]
    assert marks == [], marks


# @scenario SC-edit-model-26
def test_ctrl_u_of_delete_line_leaves_a_marker_where_the_line_comes_back(tmp_path):
    """Editor chapter, Markers: a marker keeps its place.  One set at the start of a line stays at the start of the
    file when Ctrl-Y takes that line and Ctrl-U gives it back (it does not move down behind the line).  The shrunk
    list of a walk on row r075: Ctrl-K 6 at the start of the text, Ctrl-Y, Ctrl-U."""
    from edit_model import covering, shrink
    row = next(r for r in covering.load() if r.name == "r075")
    steps = shrink.steps_from_json([["marker_set", 6], ["delete_line", None], ["undo", None]])
    walked = shrink.fresh_session(row, 1, steps, str(tmp_path))
    bad = [(d["field"], d["model"], d["editor"]) for d in walked.disagreements if d["field"] == "markers"]
    assert bad == [], bad


# @scenario SC-edit-model-26
def test_a_marker_at_the_end_of_a_selection_a_break_replaces_goes_behind_the_break(tmp_path):
    """Editor chapter, Markers: a marker keeps its place in the text that stays.  The text before a change and the
    text after it keep their bytes by position, so a marker at the end of a selection that Return replaces stands
    behind the line break.  The shrunk list of a walk on row r072: Ctrl-K 3 at the end of a line, Shift-Home, Return."""
    from edit_model import covering, shrink
    row = next(r for r in covering.load() if r.name == "r072")
    steps = shrink.steps_from_json([["literal_toggle", None], ["block_goto_end", None], ["marker_set", 3],
                                    ["shift_home", None], ["enter", None]])
    walked = shrink.fresh_session(row, 2, steps, str(tmp_path))
    bad = [(d["field"], d["model"], d["editor"]) for d in walked.disagreements if d["field"] == "markers"]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("row_name,seed,steps", [
    ("r004", 1, 43), ("r081", 1, 84), ("r072", 2, 44), ("r075", 1, 16), ("r066", 2, 20), ("r037", 2, 85),
    # Delete, Tab, Delete Block, Move, Duplicate Line up and Copy, and the Ctrl-U and Ctrl-R of them and of an Enter
    ("r017", 1, 118), ("r017", 2, 108), ("r022", 1, 116), ("r027", 2, 112), ("r030", 2, 118), ("r036", 1, 115),
    ("r047", 1, 112), ("r074", 2, 119), ("r075", 1, 39),
    # block commands, and Alt-Up and Alt-Down past an equal line: the command names the place, not the text
    ("r040", 2, 46), ("r077", 2, 78), ("r037", 1, 123), ("r075", 1, 48), ("r044", 5, 127), ("r058", 6, 126),
    ("r033", 6, 97), ("r070", 5, 97), ("r042", 4, 154), ("r038", 8, 127), ("r050", 3, 56), ("r021", 8, 130),
])
def test_markers_go_by_their_place_when_text_goes_in_or_out(tmp_path, row_name, seed, steps):
    """Editor chapter, Markers: a marker stays with its character.  Text put in pushes the markers behind the place it
    goes in and one standing at it; one before it stays; a change that starts at a marker leaves it on the first byte
    of what comes in; a moved block takes its markers along.  These are walks of the array where a diff of the text
    named another place, since equal bytes stand beside it."""
    from edit_model import covering, lockstep
    row = next(r for r in covering.load() if r.name == row_name)
    walked = lockstep.Walk(str(tmp_path), None, seed, steps, row=row).run()
    bad = [(d["step"], d["action"], d["model"], d["editor"]) for d in walked.disagreements
           if d["field"] == "markers"]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("last", [["type", {"bytes": "6b"}], ["enter", None], ["tab", None], ["delete", None],
                                  ["backspace", None]], ids=lambda s: s[0])
def test_the_model_replaces_a_selected_last_line_with_no_break(tmp_path, last):
    """The model's half of the row on the selected last line: two lines, Ctrl-T on the blank and the word at the end
    of the second leaves it with no line break; it is selected, a key acts on it, then Ctrl-U and Ctrl-R."""
    from edit_model import covering, shrink
    row = next(r for r in covering.load() if r.name == "r010")
    names = ("file_end", "enter", ("type", "61"), ("type", "20"), ("type", "63"), "left", "delete_word", "home",
             "shift_end")
    steps = [[n, None] if isinstance(n, str) else [n[0], {"bytes": n[1]}] for n in names]
    steps += [last, ["undo", None], ["redo", None]]
    walked = shrink.fresh_session(row, 1, shrink.steps_from_json(steps), str(tmp_path))
    assert walked.steps_run >= len(steps), "the list did not run to its end: %d" % walked.steps_run
    bad = [(d["step"], d["action"], d["field"], d["model"], d["editor"]) for d in walked.disagreements]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("row_name,seed,steps,fields", [("r035", 2, 65, ("marks",)), ("r080", 1, 20, ("marks",))])
def test_the_model_deletes_and_gives_back_a_whole_selection(tmp_path, row_name, seed, steps, fields):
    """Editor chapter, Blocks: Ctrl-U of a key over a selection marks the whole selection again, from its first byte,
    also where it began at a line's end or on an empty line."""
    from edit_model import covering, lockstep, walk
    row = next(r for r in covering.load() if r.name == row_name)
    walked = lockstep.Walk(str(tmp_path), None, seed, steps, row=row,
                           weights=walk.WEIGHTS_BEFORE_HELP_AND_WINDOW_KEYS).run()
    assert walked.steps_run >= steps, "the walk did not run to its end: %d" % walked.steps_run
    bad = [(d["step"], d["action"], d["field"], d["model"], d["editor"]) for d in walked.disagreements
           if d["field"] in fields]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("row_name,seed,steps,fields", [
    ("r003", 5, 105, ("cursor",)), ("r052", 4, 88, ("cursor",)),
    ("r064", 3, 106, ("cursor",)), ("r070", 4, 116, ("cursor",)), ("r040", 7, 71, ("cursor",)),
    ("r010", 7, 99, ("marks",)),
    ("r010", 4, 58, ("marks",)), ("r013", 3, 57, ("marks",)), ("r026", 4, 72, ("marks",)), ("r047", 3, 138, ("marks",)),
    ("r057", 4, 32, ("marks",)), ("r062", 6, 119, ("marks",)), ("r075", 1, 102, ("marks",)),
    ("r023", 8, 27, ("text",)), ("r036", 7, 72, ("text",)), ("r080", 4, 141, ("text",)),
    ("r063", 5, 96, ("breakpoints",)),
    ("r036", 5, 29, ("markers",)), ("r053", 3, 123, ("markers",)), ("r059", 3, 74, ("markers",)),
    ("r075", 6, 45, ("markers",)),
    # a block begun and not ended through Change All and the help marks; the cursor of a paste over a selection made
    # backwards; a letter over a wide one; Enter at the end of a last line with no break; a Delete that makes an unused
    # indent the user's; Num. Undo lowered before Ctrl-R; the breakpoints Ctrl-U of a move brings back; Tab over a
    # selection; a letter typed over the same one
    ("r054", 12, 112, ("marks",)), ("r010", 10, 55, ("marks",)), ("r008", 11, 93, ("marks", "steps")),
    ("r008", 9, 43, ("cursor",)), ("r053", 12, 125, ("marks",)), ("r036", 4, 130, ("markers",)),
    ("r034", 10, 125, ("text", "cursor")), ("r034", 12, 41, ("text",)), ("r000", 11, 64, ("steps",)),
    ("r050", 12, 24, ("breakpoints",)), ("r072", 9, 53, ("markers",)), ("r049", 10, 116, ("markers",)),
])
def test_the_model_follows_the_editor_where_the_text_alone_names_two_places(tmp_path, row_name, seed, steps, fields):
    """Walks where the model was wrong and the editor kept to the manual: the cursor at the end of the text after a last
    row went, or behind what a Copy put in; the block a replay gives back; the CR that goes with a new line break
    style, also out of what Ctrl-U gives; a blank typed over a blank, which is no unused indent any more; the
    breakpoint of the line below a deleted one; the markers when a change has more than one place."""
    from edit_model import covering, lockstep, walk
    row = next(r for r in covering.load() if r.name == row_name)
    walked = lockstep.Walk(str(tmp_path), None, seed, steps, row=row,
                           weights=walk.WEIGHTS_BEFORE_HELP_AND_WINDOW_KEYS).run()
    assert walked.steps_run >= steps, "the walk did not run to its end: %d" % walked.steps_run
    bad = [(d["step"], d["action"], d["field"], d["model"], d["editor"]) for d in walked.disagreements
           if d["field"] in fields]
    assert bad == [], bad


# @scenario SC-edit-model-26
def test_ctrl_u_of_a_block_delete_marks_the_block_again_as_it_was(tmp_path):
    """Editor chapter, Blocks: Ctrl-U after Block > Delete marks the text that came back as the block it was.  The
    shrunk list of a walk on row r024: the block is the line break at the end of the first line; with two equal line
    breaks one under the other the text alone does not say which one came back.  Keys: Alt-J, End, Return, Ctrl-U,
    Ctrl-R (the break is marked), Block > Delete, Ctrl-U."""
    from edit_model import covering, shrink
    row = next(r for r in covering.load() if r.name == "r024")
    steps = shrink.steps_from_json([[n, None] for n in ("literal_toggle", "end", "enter", "undo", "redo",
                                                         "block_delete", "undo")])
    walked = shrink.fresh_session(row, 2, steps, str(tmp_path))
    bad = [(d["field"], d["model"], d["editor"]) for d in walked.disagreements if d["field"] == "marks"]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("row_name,seed,names", [
    ("r077", 1, ("literal_toggle", "move_line_down", "delete", "undo", "undo", "redo")),
    ("r000", 1, ("literal_toggle", "duplicate_line", "delete", "undo", "undo", "redo")),
])
def test_ctrl_r_of_a_line_command_gives_back_the_block_it_left(tmp_path, row_name, seed, names):
    """Ctrl-R of Alt-Down, Alt-Up or Duplicate Line leaves the block as the command left it: its changes are rows
    records, which keep the block the step left.  The shrunk lists of walks on rows r077 and r000: the command, a
    Delete, Ctrl-U twice, Ctrl-R."""
    from edit_model import covering, shrink
    row = next(r for r in covering.load() if r.name == row_name)
    walked = shrink.fresh_session(row, seed, shrink.steps_from_json([[n, None] for n in names]), str(tmp_path))
    bad = [(d["field"], d["model"], d["editor"]) for d in walked.disagreements if d["field"] == "marks"]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("row_name,seed,steps", [
    ("r082", 2, [["literal_toggle", None], ["delete", None], ["move_line_down", None], ["undo", None],
                 ["undo", None], ["redo", None], ["redo", None], ["undo", None]]),
    ("r024", 2, [["literal_toggle", None], ["end", None], ["enter", None], ["undo", None], ["redo", None],
                 ["type", {"bytes": "20"}], ["block_delete", None], ["undo", None], ["undo", None], ["redo", None],
                 ["redo", None], ["undo", None]]),
    ("r024", 2, [["literal_toggle", None], ["end", None], ["enter", None], ["undo", None], ["redo", None],
                 ["type", {"bytes": "20"}], ["block_delete", None], ["type", {"bytes": "23"}], ["undo", None],
                 ["undo", None], ["undo", None], ["redo", None], ["redo", None], ["undo", None]]),
])
def test_the_model_gives_ctrl_u_after_ctrl_r_the_block_from_before_the_command(tmp_path, row_name, seed, steps):
    """Editor chapter, Blocks: Ctrl-U gives the block you had before the action, also when the action was undone and
    done again, whatever Ctrl-R of an older action marked in between.  The shrunk lists of walks on rows r082 (Alt-Down)
    and r024 (Block > Delete): the model gave the block that stood when Ctrl-R was pressed."""
    from edit_model import covering, shrink
    row = next(r for r in covering.load() if r.name == row_name)
    walked = shrink.fresh_session(row, seed, shrink.steps_from_json(steps), str(tmp_path))
    assert walked.steps_run >= len(steps), "the list did not run to its end: %d" % walked.steps_run
    bad = [(d["field"], d["model"], d["editor"]) for d in walked.disagreements if d["field"] == "marks"]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("row_name,seed,steps", [("r025", 1, 118), ("r052", 1, 120)])
def test_the_model_puts_the_cursor_behind_the_block_that_comes_back(tmp_path, row_name, seed, steps):
    """Decision D283: after Ctrl-U of a block deleted or moved, and Ctrl-R of a move, the cursor stands behind the text
    that came back, which is the block.  Walks on rows r025 (a move) and r052 (a delete), where the bytes beside the
    block are the same as its own: a diff of the texts named another place."""
    from edit_model import covering, lockstep
    row = next(r for r in covering.load() if r.name == row_name)
    walked = lockstep.Walk(str(tmp_path), None, seed, steps, row=row).run()
    bad = [(d["step"], d["action"], d["model"], d["editor"]) for d in walked.disagreements if d["field"] == "cursor"]
    assert bad == [], bad


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["move_line_down", "duplicate_line", "block_delete", "block_copy", "block_move"])
def test_ctrl_u_after_ctrl_r_marks_the_block_from_before_the_command(tmp_path, command):
    """The editor's half of the row above, its block read from the window: a letter is typed, "two" is marked, the
    command runs; then Ctrl-U twice, Ctrl-R twice (the first marks the letter) and Ctrl-U: "two" is marked again."""
    rc = keymap.xwperc_for(keymap.STYLE_MODERN)

    def press(s, name):
        return s.send(keymap.keys_for(keymap.STYLE_MODERN, name)).win

    with EditSession(str(tmp_path), "one\ntwo\nsix\nten\n", filename="t.txt", xwperc=rc) as s:
        s.send(["x"])
        for name in ("down", "home", "block_begin", "end"):
            press(s, name)
        marked = press(s, "block_end")
        block = (marked.mb, marked.me)
        assert block == ((1, 0), (1, 3)), block
        if command in ("block_copy", "block_move"):
            press(s, "down")
        assert press(s, command).lines != marked.lines, "the command changed nothing"
        press(s, "undo")
        press(s, "undo")
        letter = press(s, "redo")
        assert (letter.mb, letter.me) != block, "Ctrl-R of the letter should mark the letter"
        press(s, "redo")
        back = press(s, "undo")
        assert back.lines == marked.lines, back.lines
        assert (back.mb, back.me) == block, (back.mb, back.me)


# @scenario SC-edit-model-26
def test_a_delete_in_a_wrapped_line_takes_up_the_words_that_fit_as_the_reader_cuts_them(tmp_path):
    """Compatibility chapter, wrapping: the one wrap rule cuts a line after the last blank or dash that fits in Max.
    Columns, so after a delete the rows of this line are the rows the file reader makes of the same text: a word that
    fits the room comes up whole, one that does not stays down whole.  (Words an earlier change left split, or
    that would fit on the row above, are outside it.)  Keys: Ctrl-K B, Right n times,
    Ctrl-K K, Ctrl-K Y over the start of a line of 60 words of 5 letters with a last word 'aword'."""
    rc = "[General]\nMaxColumn : 118\n"
    line = "ab" + " ".join("wo%03d" % i for i in range(60)) + " aword"
    bad = []
    for n in range(1, 9):
        keys = [ctrl("k"), "b"] + [RIGHT] * n + [ctrl("k"), "k", ctrl("k"), "y"]
        (tmp_path / ("e%d" % n)).mkdir()
        (tmp_path / ("r%d" % n)).mkdir()
        with EditSession(str(tmp_path / ("e%d" % n)), line + "\n", filename="t.txt", xwperc=rc) as s:
            for k in keys:
                got = s.send([k]).win
            after = [(e, bytes(d)) for e, d in got.lines]
        text = b"".join(d + (b"\n" if e == "H" else b"") for e, d in after).decode()
        with EditSession(str(tmp_path / ("r%d" % n)), text, filename="t.txt", xwperc=rc) as s:
            reader = [(e, bytes(d)) for e, d in s.last.win.lines]
        if after != reader:
            bad.append((n, [len(d) for _e, d in after], [len(d) for _e, d in reader]))
    assert bad == [], "the editor's rows differ from the reader's rows of the same text: %r" % bad


# @scenario SC-edit-model-26
def test_a_marker_at_the_start_of_a_row_that_undo_takes_away_goes_back_with_its_character(tmp_path):
    """A marker stays with its character: Ctrl-U of an Enter takes the one line break away that stood before the
    marker, so the marker goes back by that one byte, onto the end of the row above, and not onto the start of the
    row behind.  The keys are those a shrunk walk left (Overwrite, no auto-indent)."""
    from edit_model import option_row
    from edit_model.oracle import CTRL_U_KEY, DELETE, ENTER, UP
    rc = "[General]\nOptions2 : 24\nMaxColumn : 118\nTab : 8\nNumUndo : 10\n"
    with EditSession(str(tmp_path), option_row.FILE_TEXT["mixed"], filename="t.c", xwperc=rc) as s:
        s.send(["{"])
        s.send(["}"])
        s.send([ENTER])
        s.send([UP])
        s.send([" "])
        s.send([DELETE])
        s.send([ENTER])
        got = s.send([ctrl("k"), "8"]).win
        x, y = got.pt[8]
        assert (y, x) == (1, 0), "marker 8 stands at the start of the new row: %s" % ((y, x),)
        got = s.send([CTRL_U_KEY]).win
    x, y = got.pt[8]
    assert (y, x) == (0, 1), "marker 8 after Ctrl-U: %s, the first row is %r" % ((y, x), [bytes(d) for _e, d in got.lines][:1])


def _send_named(s, style, *names):
    got = None
    for n in names:
        got = s.send(keymap.keys_for(style, n)).win
    return got


# @scenario SC-edit-model-26
@pytest.mark.parametrize("key,rows,cursor", [
    ("k", [("H", b"ab"), ("S", b"k")], (1, 1)),
    ("\t", [("H", b"ab"), ("S", b"\t")], (1, 1)),
    ("\r", [("H", b"ab"), ("H", b""), ("S", b"")], (2, 0)),
    ("\033[3~", [("H", b"ab")], (0, 2)),
    ("\x7f", [("H", b"ab")], (0, 2)),
], ids=["letter", "tab", "enter", "delete", "backspace"])
def test_a_selection_of_the_whole_last_line_with_no_break_is_replaced(tmp_path, key, rows, cursor):
    """Editor chapter, Blocks: typing replaces the selection.  Ctrl-T on the last word takes the break of the last line
    too; Home and Shift-End then select the whole of that line, and the row goes with it.  The letter stands on a line
    of its own again, Delete leaves the cursor at the end of the text, and Ctrl-U and Ctrl-R give each side back."""
    from edit_model import covering
    rc = next(r for r in covering.load() if r.name == "r010").xwperc()
    with EditSession(str(tmp_path), "ab\ncd e\n", filename="t.txt", xwperc=rc) as s:
        s.send(["\033OB", "\033OH", "\033OC", "\033OC", "\033OC", "\x14"])
        s.send(["\033OH"])
        w = s.send(["\033[1;2F"]).win
        assert (w.lines, w.mb, w.me) == ([("H", b"ab"), ("S", b"cd ")], (1, 0), (1, 3)), "the selection before the key"
        marked = (w.lines, w.mb, w.me)
        w = s.send([key]).win
        assert (w.lines, w.cursor) == (rows, cursor), "the text and the cursor after the key"
        w = s.send([ctrl("u")]).win
        assert (w.lines, w.mb, w.me) == marked, "Ctrl-U gives the line and its selection back"
        w = s.send([ctrl("r")]).win
        assert w.lines == rows, "Ctrl-R replaces it again"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("style,options2,text,names", [
    (keymap.STYLE_OLD, None, "     \nx\n", ("block_begin", "right", "block_end", "right", "block_move")),
    (keymap.STYLE_MODERN, 1177, "ab\n", ("shift_right", "edit_copy", "edit_paste")),
    (keymap.STYLE_OLD, None, "\n", ("delete_line",)),
], ids=["block-moved-among-blanks", "paste-over-the-same-text", "delete-line-in-an-empty-text"])
def test_a_command_that_leaves_the_text_as_it_was_takes_no_undo_step(tmp_path, style, options2, text, names):
    """Editor chapter, Undo: Ctrl-U takes back one action.  A command that leaves every line as it found it has
    nothing to take back, so it adds no step, and Ctrl-R still brings back what was undone before it.  Keys: a letter,
    Ctrl-U, the command, Ctrl-R."""
    rc = keymap.xwperc_for(style) if options2 is None else "[General]\nOptions2 : %d\n" % options2
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        s.send(["Z"])
        typed = s.last.win.lines
        before = _send_named(s, style, "undo", "file_start")
        assert (before.ud, before.rd) == (0, 1), "one step undone before the command"
        got = _send_named(s, style, *names)
        assert got.lines == before.lines, "the command changed the text: the row checks nothing"
        assert (got.ud, got.rd) == (0, 1), "the steps after the command"
        assert _send_named(s, style, "redo").lines == typed, "Ctrl-R brings the letter back"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("key", ["\033OA", "\033OB", "\033[1;5H", "\033[1;2A"],
                         ids=["up", "down", "ctrl-home", "shift-up"])
def test_the_row_of_an_unused_indent_is_drawn_again_when_the_indent_goes(tmp_path, key):
    """With the end of lines shown and Trim Auto-indent on: Enter behind "  ab" indents the new line, a cursor key leaves
    it, the unused indent goes, and the end sign of the line now empty stands in its first column."""
    from edit_model import covering, render
    rc = next(r for r in covering.load() if r.name == "r066").xwperc()
    with EditSession(str(tmp_path), "  ab\ncd\n", filename="t.c", xwperc=rc) as s:
        s.send([END])
        w = s.send(["\r"]).win
        assert w.lines[1] == ("H", b"  "), "Enter did not indent the new line: %r" % (w.lines[:2],)
        w = s.send([key]).win
        assert w.lines[1] == ("H", b""), "the unused indent did not go: %r" % (w.lines[:2],)
        bad = render.screen_disagreements(w.lines, w.view, 1, s.display(), True)
    assert bad == [], bad


# @scenario SC-edit-model-26
def test_a_block_delete_that_makes_the_line_wrap_leaves_the_cursor_where_the_text_joined(tmp_path):
    """Max. Columns 40: the line break between two lines is deleted as a block, the joined line is too long and wraps
    before its last word, and the cursor stands where the two lines met, so a letter typed goes in there."""
    first, second = "  xq-#/ -filler row 15 with some word", "last lin"
    rc = "[General]\nMaxColumn : 40\n"
    with EditSession(str(tmp_path), first + "\n" + second + "\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "end", "block_begin", "down", "home", "block_end",
                        "block_delete")
        assert [d for _e, d in w.lines] == [first[:-4].encode(), b"wordlast lin"], w.lines
        assert (w.cursor, w.mb, w.me) == ((1, 4), (1, 4), (1, 4)), "the cursor and the block"
        w = s.send(["Z"]).win
    assert w.lines[1][1] == b"wordZlast lin", "the letter typed after it: %r" % (w.lines,)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["block_delete", "edit_cut"])
@pytest.mark.parametrize("text,ends,left", [
    ("one two threethreethreet four five six seven eight nine\n", 5, "one two Qfive six seven eight nine"),
    ("one two threethreethreet four\nfive six\n", 0, "one two Qfour"),
], ids=["inside-one-line", "a-whole-row"])
def test_a_block_that_starts_a_wrapped_row_leaves_the_cursor_where_the_rest_joined(tmp_path, command, text, ends, left):
    """Max. Columns 20: the block starts at the first column of a row that goes on a wrapped line.  What is left fits
    on the row above and goes up there, and the cursor with it, so a letter typed goes in where the block was."""
    rc = "[General]\nMaxColumn : 20\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "down", "home", "block_begin", "down", "home",
                        *(["right"] * ends + ["block_end", command]))
        assert (w.mb, w.me, w.cursor) == ((0, 8), (0, 8), (0, 8)), "the cursor and the block: %r" % (w.lines,)
        w = s.send(["Q"]).win
    line = b""
    for end, data in w.lines:
        line += data
        if end == "H":
            break
    assert line.decode() == left, "the letter typed after it: %r" % (w.lines,)


# @scenario SC-edit-model-26
def test_a_block_moved_among_blanks_on_a_line_with_a_breakpoint_takes_no_undo_step(tmp_path):
    """The breakpoint stays on its line, so the move among equal blanks changes nothing there either."""
    with EditSession(str(tmp_path), "     \nx\n", filename="t.c", xwperc=keymap.xwperc_for(keymap.STYLE_OLD)) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "toggle_breakpoint", "block_begin", "right", "block_end",
                        "right", "block_move")
    assert (w.ud, sorted(w.brp)) == (0, [0]), (w.ud, w.brp)


# @scenario SC-edit-model-26
def test_a_block_of_lines_moved_back_in_its_first_line_leaves_the_cursor_at_its_end(tmp_path):
    """Block > Move leaves the cursor at the end of the block, wherever it goes: also when a block of several lines
    goes back past one letter of its first line."""
    rc = keymap.xwperc_for(keymap.STYLE_OLD)
    with EditSession(str(tmp_path), "abcdef\nxy\nzzz\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "right", "right", "block_begin", "down", "down", "block_end",
                        "up", "up", "left", "block_move")
    assert [d for _e, d in w.lines] == [b"acdef", b"xy", b"zzbz"], w.lines
    assert (w.mb, w.me, w.cursor) == ((0, 1), (2, 2), (2, 2)), "the block and the cursor at its end"


# @scenario SC-edit-model-26
def test_the_cr_a_new_line_break_style_takes_goes_from_the_screen_too(tmp_path):
    """A file read as LF shows the CR one line ends with as ^M.  File > Line Breaks to CR LF makes that CR part of the
    break, and the window shows the text it holds at once.  A letter comes first: the first menu of a session draws the
    whole desk again and hides what a later one leaves."""
    from edit_model import render
    with EditSession(str(tmp_path), "one\r\ntwo\nsix\n", filename="t.txt") as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "down")
        w = s.send(["Z"]).win
        assert w.lines[0] == ("H", b"one\r"), "the file was not read as LF: %r" % (w.lines,)
        w = s.send(keymap.keys_for(keymap.STYLE_OLD, "eol_toggle")).win
        assert w.lines[0] == ("H", b"one"), "the CR stayed in the text: %r" % (w.lines,)
        bad = render.screen_disagreements(w.lines, w.view, 8, s.display(), False)
    assert bad == [], bad


# Each: the text, the keys before the marker is set, those between it and the command, the command, and the marker's
# place (row, column) when it is set, after the command, and so after Ctrl-U and Ctrl-R again.
MARKER_CASES = [
    ("copy-at-the-marker", keymap.STYLE_OLD, None, "abab\n",
     ("block_begin", "right", "right", "block_end"), (), "block_copy", (0, 2), (0, 4)),
    ("paste-at-the-marker", keymap.STYLE_MODERN, 1177, "abab\n",
     ("shift_right", "shift_right", "edit_copy", "home", "right", "right"), (), "edit_paste", (0, 2), (0, 4)),
    ("marker-in-moved-lines", keymap.STYLE_OLD, None, "one\ntwo\nsix\nten\n",
     ("block_begin", "down", "down", "block_end", "up", "right"), ("home", "down", "down"), "block_move",
     (1, 1), (2, 1)),
    ("marker-between-a-moved-block-and-its-place", keymap.STYLE_OLD, None, "one\ntwo\nsix\nten\n",
     ("block_begin", "down", "block_end", "down", "right"), ("home", "down"), "block_move", (2, 1), (1, 1)),
    ("line-moved-up-past-an-equal-one", keymap.STYLE_MODERN, 153, "aa\naa\nbb\n",
     ("down", "right"), (), "move_line_up", (1, 1), (0, 1)),
    ("line-moved-down-past-the-marked-equal-one", keymap.STYLE_MODERN, 153, "aa\naa\nbb\n",
     ("down", "right"), ("up",), "move_line_down", (1, 1), (0, 1)),
    ("backspace-on-an-empty-last-line", keymap.STYLE_OLD, None, "#\nqqx\n\n",
     ("down", "down"), (), "backspace", (2, 0), (1, 3)),
    ("tab-replaced-by-blanks", keymap.STYLE_OLD, None, "\tx\n",
     ("block_begin", "right", "block_end", "home"), (), "block_unindent", (0, 0), (0, 0)),
]


# @scenario SC-edit-model-28
@pytest.mark.parametrize("name,style,options2,text,before,between,command,stood,goes", MARKER_CASES,
                         ids=[c[0] for c in MARKER_CASES])
def test_a_marker_stays_with_its_character_through_a_command_undo_and_redo(
        tmp_path, name, style, options2, text, before, between, command, stood, goes):
    """Editor chapter, Markers.  The text beside the place is the same as the text that comes in, or the block moves:
    only the command knows where the character of the marker went.  Ctrl-U and Ctrl-R give it back, twice."""
    rc = keymap.xwperc_for(style) if options2 is None else "[General]\nOptions2 : %d\n" % options2
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        _send_named(s, style, "file_start", *before)
        w = s.send([ctrl("k"), "6"]).win if style == keymap.STYLE_OLD else s.send(keymap.keys_for(style, "marker_set", 6)).win
        assert w.pt[6][::-1] == stood, "the marker before the command: %r" % (w.pt[6],)
        if between:
            _send_named(s, style, *between)
        lines = s.last.win.lines
        w = _send_named(s, style, command)
        assert command in ("move_line_up", "move_line_down") or w.lines != lines, "the command changed nothing"
        assert w.pt[6][::-1] == goes, "the marker after %s in %r" % (command, w.lines)
        for _ in range(2):
            w = _send_named(s, style, "undo")
            assert (w.lines, w.pt[6][::-1]) == (lines, stood), "Ctrl-U"
            w = _send_named(s, style, "redo")
            assert w.pt[6][::-1] == goes, "Ctrl-R"


# @scenario SC-edit-model-28
@pytest.mark.parametrize("over", [False, True], ids=["enter", "enter-over-a-selection"])
def test_a_marker_at_the_end_of_a_text_with_no_break_stands_behind_what_goes_in(tmp_path, over):
    """The marker stands behind the last letter, where the text ends with no line break.  Enter there, and Enter over a
    selection that ends there, leave it at the end of the text: on the line that opened."""
    from edit_model import covering
    style = keymap.STYLE_OLD
    rc = next(r for r in covering.load() if r.name == "r010").xwperc()
    with EditSession(str(tmp_path), "ab\ncd e\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, style, "file_start", "down", "home", "right", "right", "right", "delete_word")
        assert w.lines[-1] == ("S", b"cd "), w.lines
        w = s.send([ctrl("k"), "6"]).win
        assert w.pt[6][::-1] == (1, 3), w.pt[6]
        if over:
            _send_named(s, style, "home", "shift_end")
        w = s.send(["\r"]).win
    assert len(w.lines) == 3 and w.cursor[0] == 2, (w.lines, w.cursor)
    assert w.pt[6][::-1] == w.cursor, "the marker %r, the cursor %r" % (w.pt[6][::-1], w.cursor)


# @scenario SC-edit-model-28
def test_undo_of_a_move_leaves_a_marker_set_since_where_the_user_set_it(tmp_path):
    """Marker 6 goes with the moved lines; the user then sets it on another line.  Ctrl-U moves the lines back and
    leaves the marker on the line it was set on."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "one\ntwo\nsix\nten\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        _send_named(s, style, "file_start", "block_begin", "down", "down", "block_end", "up", "right")
        s.send([ctrl("k"), "6"])
        w = _send_named(s, style, "home", "down", "down", "block_move")
        assert w.pt[6][::-1] == (2, 1), w.pt[6]
        _send_named(s, style, "file_start", "down", "down", "down", "right", "right")
        w = s.send([ctrl("k"), "6"]).win
        assert w.pt[6][::-1] == (3, 2), w.pt[6]
        w = _send_named(s, style, "undo")
        assert [d for _e, d in w.lines] == [b"one", b"two", b"six", b"ten"]
    assert w.pt[6][::-1] == (3, 2), "the marker the user set on the last line: %r" % (w.pt[6],)


# Each: the block (keys from the start of the text), the keys to where the command runs, the command, the keys to where
# the marker is set after it and its place there, its place after Ctrl-U, and after Ctrl-R again.
SINCE_CASES = [
    ("cut-at-the-place", ("down", "block_begin", "down", "down", "block_end"), (), "edit_cut",
     ("file_start", "down"), (1, 0), (1, 0), (1, 0)),
    ("cut-behind-it", ("down", "block_begin", "down", "down", "block_end"), (), "edit_cut",
     ("file_start", "down", "right"), (1, 1), (3, 1), (1, 1)),
    ("copy-inside-it", ("block_begin", "down", "block_end"), ("down",), "block_copy",
     ("file_start", "down", "down", "right"), (2, 1), (2, 0), (2, 1)),      # its letter comes back, and it with it
    ("move-on-the-block", ("block_begin", "down", "block_end"), ("down", "down"), "block_move",
     ("file_start", "down", "down", "right"), (2, 1), (0, 1), (2, 1)),
]


# @scenario SC-edit-model-28
@pytest.mark.parametrize("name,marked,to,command,then,stood,back,again", SINCE_CASES, ids=[c[0] for c in SINCE_CASES])
def test_a_marker_set_after_a_command_goes_by_its_places_through_undo_and_redo(
        tmp_path, name, marked, to, command, then, stood, back, again):
    """Editor chapter, Markers: a marker the user sets again after a change stays where it was set when Ctrl-U brings text
    back at that place, and stays with its letter when it stands on another one."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "one\ntwo\nsix\nten\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        before = _send_named(s, style, "file_start", *marked).lines
        w = _send_named(s, style, *(to + (command,)))
        assert w.lines != before, "the command changed nothing"
        _send_named(s, style, *then)
        w = s.send([ctrl("k"), "6"]).win
        assert w.pt[6][::-1] == stood, "where the marker was set: %r in %r" % (w.pt[6], w.lines)
        w = _send_named(s, style, "undo")
        assert (w.lines, w.pt[6][::-1]) == (before, back), "Ctrl-U"
        w = _send_named(s, style, "redo")
        assert w.pt[6][::-1] == again, "Ctrl-R in %r" % (w.lines,)


# @scenario SC-edit-model-26
def test_ctrl_r_of_a_key_that_empties_the_text_takes_the_breakpoint_off_again(tmp_path):
    """Ctrl-T on the only word takes the line and its breakpoint.  Ctrl-U brings both back, and Ctrl-R takes both."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "ab\n", filename="t.c") as s:
        s.send(keymap.keys_for(style, "file_start"))
        assert s.send(keymap.BREAKPOINT_KEYS[style]).win.brp == [0]
        w = _send_named(s, style, "delete_word")
        assert (w.lines, w.brp) == ([("H", b"")], []), (w.lines, w.brp)
        for _ in range(2):
            w = _send_named(s, style, "undo")
            assert (w.lines, w.brp) == ([("H", b"ab")], [0]), (w.lines, w.brp)
            w = _send_named(s, style, "redo")
            assert (w.lines, w.brp) == ([("H", b"")], []), (w.lines, w.brp)


# @scenario SC-edit-model-28
def test_a_marker_in_a_deleted_selection_of_equal_rows_comes_back_to_its_own_row(tmp_path):
    """Three equal rows, a marker at the end of the third.  Delete takes the selection over all of them; Ctrl-U brings
    the marker back to the third row, not to one that reads the same."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "ab\nab\nab\nend\n", filename="t.txt", xwperc="[General]\nOptions2 : 1048\n") as s:
        _send_named(s, style, "file_start", "down", "down", "end")
        w = s.send(keymap.keys_for(style, "marker_set", 6)).win
        assert w.pt[6][::-1] == (2, 2), w.pt[6]
        before = _send_named(s, style, "file_start", "end", "shift_down", "shift_down")
        assert (before.mb, before.me) == ((0, 2), (2, 2)), (before.mb, before.me)
        w = _send_named(s, style, "delete")
        assert (len(w.lines), w.pt[6][::-1]) == (2, (0, 2)), (w.lines, w.pt[6])
        w = _send_named(s, style, "undo")
        assert (w.lines, w.pt[6][::-1]) == (before.lines, (2, 2)), w.pt[6]


# @scenario SC-edit-model-28
def test_a_marker_set_where_a_line_was_deleted_stays_in_front_of_it(tmp_path):
    """Ctrl-Y takes a line out and the user sets a marker at its place.  Ctrl-U brings the line back behind the marker.
    A marker that stood on the line below all along goes down with that line."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "one\ntwo\nsix\n", filename="t.txt") as s:
        _send_named(s, style, "file_start", "down", "down")
        s.send(keymap.keys_for(style, "marker_set", 1))
        _send_named(s, style, "up", "delete_line")
        w = s.send(keymap.keys_for(style, "marker_set", 2)).win
        assert (w.pt[1][::-1], w.pt[2][::-1]) == ((1, 0), (1, 0)), w.pt[1:3]
        w = _send_named(s, style, "undo")
        assert (w.pt[1][::-1], w.pt[2][::-1]) == ((2, 0), (1, 0)), w.pt[1:3]
        w = _send_named(s, style, "redo")
        assert (w.pt[1][::-1], w.pt[2][::-1]) == ((1, 0), (1, 0)), w.pt[1:3]


# @scenario SC-edit-model-28
def test_ctrl_r_of_an_indented_enter_marks_the_break_and_the_indent_it_put_in(tmp_path):
    """Always auto-indent; Enter at the end of "  ab" with a line below indented the same: Ctrl-R marks from where the
    cursor stood to where it goes, not the new line."""
    rc = "[General]\nOptions2 : 2335\n"
    with EditSession(str(tmp_path), "  ab\n  cd\n", filename="t.c", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_MODERN, "file_start", "end", "enter", "undo", "redo")
    assert [d for _e, d in w.lines][:3] == [b"  ab", b"  ", b"  cd"], w.lines
    assert (w.mb, w.me, w.cursor) == ((0, 4), (1, 2), (1, 2)), "the block Ctrl-R marks"


# @scenario SC-edit-model-28
def test_change_all_leaves_a_marker_on_the_first_letter_of_what_took_its_place(tmp_path):
    """Editor chapter, Markers: the marked letter is replaced, so the marker stands on the first byte of the new text."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "Zax main\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        _send_named(s, style, "file_start", "right")
        w = s.send([ctrl("k"), "6"]).win
        assert w.pt[6][::-1] == (0, 1), w.pt[6]
        _send_named(s, style, "file_start")
        w = s.send(keymap.keys_for(style, "replace_all", (b"a", b"QQ"))).win
    assert w.lines[0][1] == b"ZQQx mQQin", w.lines
    assert w.pt[6][::-1] == (0, 1), "the marker: %r" % (w.pt[6],)


# @scenario SC-edit-model-28
def test_a_marker_set_on_the_empty_line_of_an_emptied_text_stays_there(tmp_path):
    """The only line is deleted and the user sets a marker on the empty line that is left: Ctrl-U brings the line back
    and leaves the marker where it was set."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "abcd\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        _send_named(s, style, "file_start", "delete_line")
        s.send([ctrl("k"), "6"])
        w = _send_named(s, style, "undo")
    assert w.lines == [("H", b"abcd")] and w.pt[6][::-1] == (0, 0), (w.lines, w.pt[6])


# @scenario SC-edit-model-26
def test_a_block_from_the_end_of_a_wrapped_row_to_the_next_one_is_empty(tmp_path):
    """Max. Columns 20: the end of a wrapped row and the start of the next are one place of the text, so a block between
    them holds nothing and Block > Copy puts nothing in, no empty row either."""
    rc = "[General]\nMaxColumn : 20\n"
    with EditSession(str(tmp_path), "one two three four five six seven\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "end", "block_begin", "down", "home", "block_end")
        assert (w.mb[0], w.me) == (0, (1, 0)) and w.lines[0][0] == "S", (w.lines, w.mb, w.me)
        lines = w.lines
        w = _send_named(s, keymap.STYLE_OLD, "down", "home", "block_copy")
    assert (w.lines, w.ud) == (lines, 0), w.lines


# @scenario SC-edit-model-26
def test_undo_and_redo_of_shift_tab_give_back_the_users_block(tmp_path):
    """Shift-Tab on a line that begins with a tab and blanks, a block marked on another line: the command marks the
    cursor's line for its own work, and neither Ctrl-U nor Ctrl-R shows that block to the user."""
    style = keymap.STYLE_MODERN
    with EditSession(str(tmp_path), "one\n\t x\nsix\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        _send_named(s, style, "file_start", "block_begin", "right", "right", "block_end", "down", "end")
        mine = (s.last.win.mb, s.last.win.me)
        assert mine == ((0, 0), (0, 2)), mine
        lines = s.last.win.lines
        w = _send_named(s, style, "unindent")
        assert w.lines != lines and (w.mb, w.me) == mine, (w.lines, w.mb, w.me)
        w = _send_named(s, style, "undo")
        assert w.lines == lines, "Ctrl-U"
        w = _send_named(s, style, "redo")
    assert (w.mb, w.me) == mine, "the block after Ctrl-R: %r to %r" % (w.mb, w.me)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["block_move", "block_copy"])
def test_a_block_that_begins_at_the_end_of_a_wrapped_row_puts_no_empty_row_in(tmp_path, command):
    """Max. Columns 20: the block begins at the end of a wrapped row and ends on the last row.  Moved or copied to the
    start of the text, its first row is the text it holds, not an empty row."""
    rc = "[General]\nMaxColumn : 20\n"
    with EditSession(str(tmp_path), "one two three four five six seven\nend\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "end", "block_begin", "down", "down", "home", "right",
                        "block_end")
        assert (w.lines[0], w.mb, w.me) == (("S", b"one two three four "), (0, 19), (2, 1)), (w.lines, w.mb, w.me)
        w = _send_named(s, keymap.STYLE_OLD, "file_start", command)
    assert w.lines[0] == ("H", b"five six seven"), w.lines
    assert all(d for _e, d in w.lines), "an empty row: %r" % (w.lines,)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("to_row,want", [(0, b"five six sevenone two three four \nend\n"),
                                         (2, b"one two three four \nfive six sevenend\n")], ids=["above", "below"])
def test_a_wrapped_row_moved_away_whole_leaves_no_empty_row_and_keeps_the_break(tmp_path, to_row, want):
    """Max. Columns 20: all of the second row of a wrapped line is the block.  Moved to the row above or to the line
    below, it leaves no empty row, the line keeps its break, and Ctrl-U gives the rows back."""
    rc = "[General]\nMaxColumn : 20\n"
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "one two three four five six seven\nend\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, style, "file_start", "down", "home", "block_begin", "end", "block_end", "file_start",
                        *(["down"] * to_row))
        first = w.lines
        assert (w.mb, w.me) == ((1, 0), (1, 14)), (w.lines, w.mb, w.me)
        w = _send_named(s, style, "block_move")
        text = b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines)
        assert text == want, w.lines
        assert all(d for _e, d in w.lines), "an empty row: %r" % (w.lines,)
        w = _send_named(s, style, "undo")
        assert w.lines == first


# @scenario SC-edit-model-26
@pytest.mark.parametrize("words,width,column", [(12, 20, 0), (12, 20, 3), (400, 20, 0)],
                         ids=["to-the-start", "inside-the-first-row", "more-rows-than-one-splice-takes"])
def test_the_last_row_of_a_wrapped_line_moved_up_the_line_loses_no_text(tmp_path, words, width, column):
    """The block is all of the last row of a wrapped line, the cursor on its first row with rows in between.  The move
    puts the block's bytes at the cursor, takes them from the end, and changes no other byte; the file saved is that
    text, and Ctrl-U gives the rows back."""
    names = ["one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve"]
    line = " ".join(names[i % 12] for i in range(words)).encode()
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), line.decode() + "\nend\n", filename="t.txt",
                     xwperc="[General]\nMaxColumn : %d\n" % width) as s:
        w = _send_named(s, style, "file_start")
        end = [e for e, _d in w.lines].index("H")       # the wrapped line's last row
        w = _send_named(s, style, *(["down"] * end))
        last = bytes(w.lines[end][1])
        assert w.cursor[0] >= 3 and line.endswith(last), (w.cursor, last)
        w = _send_named(s, style, "home", "block_begin", "end", "block_end", "file_start", *(["right"] * column))
        rows = w.lines
        w = _send_named(s, style, "block_move", "save")
        rest = line[:-len(last)]
        want = rest[:column] + last + rest[column:] + b"\nend\n"
        assert b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines) == want
        with open(s.path, "rb") as fh:
            assert fh.read() == want
        assert _send_named(s, style, "undo").lines == rows


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command,mark", [("help_button", b"\x01"), ("help_highlight", b"\x0f"),
                                          ("help_header", b"\x02")], ids=["U", "M", "H"])
def test_the_help_marks_of_a_full_wrapped_row_stand_around_the_block(tmp_path, command, mark):
    """Ctrl-O U, M or H with the block all of a full wrapped row: the end mark makes the row wrap.  The first mark
    still stands in front of the block's first word, not of the word that went to the next row."""
    words = "w000 w001 w002 w003 w004 w005 w006 w007 w008 w009"      # 20 columns: four words a row
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), words + "\n", filename="t.txt", xwperc="[General]\nMaxColumn : 20\n") as s:
        w = _send_named(s, style, "file_start", "down", "home", "block_begin", "end", "block_end")
        rows = w.lines
        assert rows[1] == ("S", b"w004 w005 w006 w007 ") and (w.mb, w.me) == ((1, 0), (1, 20)), (rows, w.mb, w.me)
        w = _send_named(s, style, command)
        text = b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines)
        line = words.encode()
        assert text == line[:20] + mark + line[20:40] + b"\x05" + line[40:] + b"\n", w.lines
        assert _send_named(s, style, "undo").lines == rows


# @scenario SC-edit-model-26
@pytest.mark.parametrize("down", [0, 5], ids=["up", "down"])
def test_blank_lines_moved_among_equal_ones_take_no_undo_step(tmp_path, down):
    """Num. Undo 1, which keeps two steps.  Two blank lines moved up or down among blank lines leave the text as it
    was: the block is marked where they went, Ctrl-U takes back the typing before the move, and Ctrl-R types it
    again."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "a\n\n\n\n\n\nb\n", filename="t.txt", xwperc="[General]\nNumUndo : 1\n") as s:
        s.send(keymap.keys_for(style, "file_start"))
        typed = s.send(["k"]).win
        w = _send_named(s, style, "down", "down", "home", "block_begin", "down", "down", "home", "block_end",
                        "file_start", "down", *(["down"] * (down - 1)), "home")
        assert ((w.mb, w.me), w.cursor[0]) == (((2, 0), (4, 0)), max(1, down)), (w.mb, w.me, w.cursor)
        moved = _send_named(s, style, "block_move")
        assert (moved.lines, moved.ud) == (typed.lines, typed.ud), (moved.lines, moved.ud)
        assert (moved.mb, moved.me) == (((3, 0), (5, 0)) if down else ((1, 0), (3, 0))), (moved.mb, moved.me)
        assert moved.cursor == moved.me
        assert _send_named(s, style, "undo").lines[0] == ("H", b"a")
        assert _send_named(s, style, "redo").lines == typed.lines


# @scenario SC-edit-model-26
@pytest.mark.parametrize("block,drop,want", [((2, 3), 6, {1: 4, 2: 5, 3: 2}), ((3, 4), 1, {1: 4, 2: 1, 3: 2})],
                         ids=["down", "up"])
def test_blank_lines_moved_among_equal_ones_take_their_markers_along(tmp_path, block, drop, want):
    """"a", five blank lines, "b", markers 1, 2 and 3 on rows 2, 3 and 4.  The text stays as it was, but the markers go
    with their lines, those of the block and those it passes: that is a change, and Ctrl-U and Ctrl-R give it back
    and make it again."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "a\n\n\n\n\n\nb\n", filename="t.txt") as s:
        for n, row in ((1, 2), (2, 3), (3, 4)):
            _send_named(s, style, "file_start", *(["down"] * row))
            s.send(keymap.keys_for(style, "marker_set", n))
        _send_named(s, style, "file_start", *(["down"] * block[0] + ["block_begin"] + ["down"] * 2 + ["block_end"]))
        w = _send_named(s, style, "file_start", *(["down"] * drop))
        text = w.lines

        def rows_of(win):
            return {n: win.pt[n][1] for n in want}

        assert (rows_of(w), w.mb, w.me) == ({1: 2, 2: 3, 3: 4}, (block[0], 0), (block[1] + 1, 0)), (w.pt, w.mb, w.me)
        w = _send_named(s, style, "block_move")
        assert (w.lines, w.ud, rows_of(w)) == (text, 1, want), (w.ud, w.pt)
        w = _send_named(s, style, "undo")
        assert (w.lines, rows_of(w)) == (text, {1: 2, 2: 3, 3: 4}), w.pt
        w = _send_named(s, style, "redo")
        assert (w.lines, rows_of(w)) == (text, want), w.pt


# @scenario SC-edit-model-26
@pytest.mark.parametrize("markers,want", [((), ()), ((1, 8, 15), (9, 4, 15)), ((15,), (15,))],
                         ids=["none", "on-the-way", "behind-it"])
def test_a_piece_moved_among_equal_letters_takes_its_markers_along(tmp_path, markers, want):
    """Twenty times "a".  The first four are moved to column 12: the text reads the same.  A marker on the piece goes
    with it, and one it passes moves back by its length, in a step that Ctrl-U and Ctrl-R take back and make again.
    With no marker on the way nothing changes, so there is no step."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "a" * 20 + "\n", filename="t.txt") as s:
        for n, x in enumerate(markers):
            _send_named(s, style, "home", *(["right"] * x))
            s.send(keymap.keys_for(style, "marker_set", n))
        _send_named(s, style, "home", "block_begin", *(["right"] * 4 + ["block_end"]))
        before = _send_named(s, style, *(["right"] * 8))
        assert (before.mb, before.me, before.cursor) == ((0, 0), (0, 4), (0, 12)), (before.mb, before.me)

        def columns(win):
            return tuple(p[0] for p in win.pt[:len(markers)])

        w = _send_named(s, style, "block_move")
        moved = markers != want
        assert (w.lines, w.ud, columns(w), w.mb, w.me) == (before.lines, int(moved), want, (0, 8), (0, 12)), (w.ud, w.pt)
        if moved:
            assert columns(_send_named(s, style, "undo")) == markers
            assert columns(_send_named(s, style, "redo")) == want


# @scenario SC-edit-model-26
@pytest.mark.parametrize("marker", [False, True], ids=["plain", "with-a-marker-on-it"])
def test_a_wrapped_row_moved_to_its_own_end_takes_no_undo_step(tmp_path, marker):
    """Max. Columns 20.  The block is all of a wrapped row and the cursor at the start of the row below, which is the
    block's end: nothing moves, so there is no step, and a marker on the row changes nothing in that."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "one two three four five six seven\nend\n", filename="t.txt",
                     xwperc="[General]\nMaxColumn : 20\n") as s:
        s.send(keymap.keys_for(style, "file_start"))
        if marker:
            _send_named(s, style, "right")
            s.send(keymap.keys_for(style, "marker_set", 1))
        before = _send_named(s, style, "home", "block_begin", "end", "block_end", "down", "home")
        assert (before.mb, before.me, before.cursor) == ((0, 0), (0, 19), (1, 0)), (before.mb, before.me, before.cursor)
        w = _send_named(s, style, "block_move")
        assert (w.lines, w.ud, w.pt) == (before.lines, 0, before.pt), (w.lines, w.ud, w.pt)


# @scenario SC-edit-model-26
def test_an_unused_indent_blank_lines_are_moved_onto_stays(tmp_path):
    """Trim on.  Two lines of blanks are the block, Enter above them gives a third with an unused indent, and the block
    is moved in front of it: the text reads the same and no step is taken.  The line has been written on, as after any
    other move onto it, so the next key that leaves it does not take its blanks off."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "  a\n  \n  \nb\n", filename="t.c", xwperc="[General]\nOptions2 : 2328\n") as s:
        _send_named(s, style, "file_start", "down", "home", "block_begin", "down", "down", "home", "block_end",
                    "file_start", "end")
        s.send(["\r"])
        w = _send_named(s, style, "home")
        text = [("H", b"  a"), ("H", b"  "), ("H", b"  "), ("H", b"  "), ("H", b"b")]
        assert (w.lines, w.mb, w.me, w.cursor) == (text, (2, 0), (4, 0), (1, 0)), (w.lines, w.mb, w.me, w.cursor)
        w = _send_named(s, style, "block_move")
        assert (w.lines, w.ud, w.mb, w.me) == (text, 1, (1, 0), (3, 0)), (w.lines, w.ud, w.mb, w.me)
        assert _send_named(s, style, "down", "up", "up", "up").lines == text


# @scenario SC-edit-model-26
def test_a_copy_at_the_end_of_a_wrapped_row_where_the_block_ends_goes_in(tmp_path):
    """Max. Columns 20.  The block ends at the start of a row that goes on the one above, and End puts the cursor at the
    end of that one: the same place.  Ctrl-K C copies there, as with the cursor at the start of the row below."""
    style = keymap.STYLE_OLD
    text = "one two three four five six seven\nend\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : 20\n") as s:
        _send_named(s, style, "file_start", "block_begin", "down", "home", "block_end")
        w = _send_named(s, style, "up", "end")
        assert (w.mb, w.me, w.cursor) == ((0, 0), (1, 0), (0, 19)), (w.mb, w.me, w.cursor)
        first = w.lines
        w = _send_named(s, style, "block_copy")
        got = b"".join(d + (b"\n" if e == "H" else b"") for e, d in w.lines)
        assert got == b"one two three four one two three four five six seven\nend\n", w.lines
        assert _send_named(s, style, "undo").lines == first


# @scenario SC-edit-model-26
def test_a_line_moved_among_equal_ones_with_a_breakpoint_takes_its_breakpoint_along(tmp_path):
    """The text stays as it was, but the breakpoint goes with its line: that is a change, and Ctrl-U gives it back."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "a\nx\nx\nx\nb\n", filename="t.c") as s:
        _send_named(s, style, "file_start", "down")
        w = s.send(keymap.BREAKPOINT_KEYS[style]).win
        assert w.brp == [1]
        w = _send_named(s, style, "home", "block_begin", "down", "home", "block_end", "down", "down", "home",
                        "block_move")
        assert (w.ud, w.brp) == (1, [3]), (w.ud, w.brp)
        assert _send_named(s, style, "undo").brp == [1]


# @scenario SC-edit-model-26
def test_redo_of_duplicate_line_over_an_unused_indent_marks_the_block_the_command_left(tmp_path):
    """Trim on: Enter gives an indented line, one of its blanks is selected, and Duplicate Line leaves that line, so
    its unused indent goes in the same step.  Ctrl-U and Ctrl-R give the block of before and after the command."""
    style = keymap.STYLE_MODERN
    rc = "[General]\nOptions2 : 2201\nKeysNotice : 1\n"
    with EditSession(str(tmp_path), "  ab\nend\n", filename="t.c", xwperc=rc) as s:
        _send_named(s, style, "file_start", "end")
        s.send(["\r"])
        before = _send_named(s, style, "shift_left")
        assert before.mb != before.me and before.lines[1] == ("H", b"  "), (before.lines, before.mb, before.me)
        after = _send_named(s, style, "duplicate_line")
        assert [d for _e, d in after.lines] == [b"  ab", b"", b"  ", b"end"], after.lines
        w = _send_named(s, style, "undo")
        assert (w.lines, w.mb, w.me) == (before.lines, before.mb, before.me), (w.lines, w.mb, w.me)
        w = _send_named(s, style, "redo")
        assert (w.lines, w.mb, w.me) == (after.lines, after.mb, after.me), (w.lines, w.mb, w.me)


# @scenario SC-edit-model-26
def test_a_move_to_the_end_of_the_block_itself_changes_nothing(tmp_path):
    """Max. Columns 20: a block from the end of a wrapped row to the end of the next, the cursor at the block's end:
    there is nowhere to move it, so the text stays."""
    rc = "[General]\nMaxColumn : 20\n"
    with EditSession(str(tmp_path), "one two three four five six seven\nend\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "end", "block_begin", "down", "end", "block_end")
        assert (w.mb, w.me, w.cursor) == ((0, 19), (1, 14), (1, 14)), (w.mb, w.me, w.cursor)
        after = _send_named(s, keymap.STYLE_OLD, "block_move")
    assert after.lines == w.lines


# @scenario SC-edit-model-26
def test_up_from_the_line_enter_opened_at_the_end_of_a_text_keeps_the_column(tmp_path):
    """Trim on, a last line with no break: Enter, then Up.  The new line goes with its unused indent, and the cursor
    stands in the column Up gave it, as in a text that ends with a break."""
    rc = "[General]\nOptions2 : 2328\n"
    with EditSession(str(tmp_path), "one\n  ab cd\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, keymap.STYLE_OLD, "file_start", "down", "home", *(["right"] * 5 + ["delete_word"]))
        assert w.lines[-1] == ("S", b"  ab "), w.lines
        s.send(["\r"])
        w = _send_named(s, keymap.STYLE_OLD, "up")
    assert w.cursor == (1, 2), (w.lines, w.cursor)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("last,key", [("\t", "backspace"), ("   ", "tab")], ids=["backspace", "tab"])
def test_the_indent_of_a_last_line_with_no_break_is_made_again(tmp_path, last, key):
    """The last line holds only blanks and no line break.  Tab and Backspace make its indent again, that of the line
    above, as one step of Undo; they were refused as "Rows too wide"."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "  one\n%sx\n" % last, filename="t.c",
                     xwperc="[General]\nOptions2 : 280\n") as s:
        before = _send_named(s, style, "file_start", "down", "home", *(["right"] * len(last) + ["delete_word"]))
        assert before.lines[-1] == ("S", last.encode()), before.lines
        if key == "tab":
            _send_named(s, style, "home")
        w = _send_named(s, style, key)
        assert (w.lines, w.cursor) == ([("H", b"  one"), ("S", b"  ")], (1, 2)), (w.lines, w.cursor)
        assert _send_named(s, style, "undo").lines == before.lines


# @scenario SC-edit-model-26
def test_a_line_joined_to_a_wrapped_row_gives_its_breakpoint_up_and_ctrl_u_brings_it_back(tmp_path):
    """Max. Columns 20.  Delete to End of Line at the start of a wrapped line's last row leaves no empty row there, since
    the file has none; Backspace at the start of the next line, which has a breakpoint, joins it to that row.  The
    breakpoint goes with it, so no later Undo can lose it, and Ctrl-U of the Backspace brings it back."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "top\na line of some words that wraps\none\nend\n", filename="t.c",
                     xwperc="[General]\nMaxColumn : 20\n") as s:
        _send_named(s, style, "file_start", "down", "down", "down", "home")
        w = s.send(keymap.BREAKPOINT_KEYS[style]).win
        assert (w.lines[3], w.brp) == (("H", b"one"), [3]), (w.lines, w.brp)
        w = _send_named(s, style, "file_start", "down", "down", "home", "kill_to_eol")
        assert w.lines[1:3] == [("H", b"a line of some "), ("H", b"one")], w.lines
        assert w.brp == [2], w.brp
        w = _send_named(s, style, "file_start", "down", "down", "home", "backspace")
        assert (w.lines[1:3], w.brp) == ([("H", b"a line of some one"), ("H", b"end")], []), (w.lines, w.brp)
        w = _send_named(s, style, "undo")
        assert (w.lines[1:3], w.brp) == ([("H", b"a line of some "), ("H", b"one")], [2]), (w.lines, w.brp)
        w = _send_named(s, style, "redo")
        assert w.brp == [], w.brp


# @scenario SC-edit-model-26
def test_ctrl_u_of_an_indented_enter_leaves_the_step_below_it_alone(tmp_path):
    """Always auto-indent and Trim: Backspace joins an empty line with "  x"; the line is then selected, Enter is pressed
    and undone.  Undo and Redo of the Backspace mark nothing, whatever was selected for the Enter in between."""
    rc = "[General]\nOptions2 : 2335\n"
    style = keymap.STYLE_MODERN
    with EditSession(str(tmp_path), "\n  x\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, style, "file_start", "down", "home", "backspace", "shift_end")
        assert (w.lines, w.mb, w.me) == ([("H", b"  x")], (0, 0), (0, 3)), (w.lines, w.mb, w.me)
        w = _send_named(s, style, "enter")
        assert len(w.lines) == 2, "Enter did not break the line: %r" % (w.lines,)
        w = _send_named(s, style, "undo", "undo", "redo")
    assert w.lines == [("H", b"  x")], w.lines
    assert w.mb == w.me, "Ctrl-R of the Backspace marks a block: %r to %r" % (w.mb, w.me)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("options2,indent", [(2328, b"  "), (24, b"")], ids=["auto-indent", "no-indent"])
def test_enter_at_the_end_of_a_last_line_with_no_break_opens_the_line_below(tmp_path, options2, indent):
    """Ctrl-T on the last word of a file takes the line break with it.  The user types on and presses Enter: a new line
    opens below, indented as the line above, and the line itself is not touched.  Ctrl-U and Ctrl-R go both ways, and
    the next Enter opens the next line."""
    style = keymap.STYLE_OLD
    rc = "[General]\nOptions2 : %d\n" % options2
    with EditSession(str(tmp_path), "one\n  ab cd\n", filename="t.txt", xwperc=rc) as s:
        _send_named(s, style, "file_start", "down", "home", *(["right"] * 5))
        w = _send_named(s, style, "delete_word")
        assert w.lines[-1] == ("S", b"  ab "), "the last line kept its break: %r" % (w.lines,)
        before = s.send(["x"]).win.lines
        w = s.send(["\r"]).win
        want = [("H", b"one"), ("H", b"  ab x"), ("S", indent)]
        assert (w.lines, w.cursor) == (want, (2, len(indent))), "after Enter"
        w = _send_named(s, style, "undo")
        assert (w.lines, w.cursor) == (before, (1, 6)), "after Ctrl-U"
        w = _send_named(s, style, "redo")
        assert w.lines == want, "after Ctrl-R"
        w = _send_named(s, style, "file_end")
        w = s.send(["y", "\r"]).win
        assert w.lines == want[:2] + [("H", indent + b"y"), ("S", indent)], "after the next Enter"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("options2,indent,left", [(2328, b"  ", b""), (280, b"  ", b"  "), (24, b"", b"")],
                         ids=["trim", "no-trim", "no-indent"])
def test_enter_again_and_again_at_the_end_of_a_text_with_no_break_opens_a_line_each_time(
        tmp_path, options2, indent, left):
    """Three times Enter at the end of a last line with no line break: each opens a line, also when the line it is
    pressed on holds only the indent the one before gave it, which goes when Trim is on.  Each is one step of Undo."""
    style = keymap.STYLE_OLD
    rc = "[General]\nOptions2 : %d\n" % options2
    with EditSession(str(tmp_path), "one\n  ab cd\n", filename="t.txt", xwperc=rc) as s:
        w = _send_named(s, style, "file_start", "down", "home", *(["right"] * 5 + ["delete_word"]))
        assert w.lines[-1] == ("S", b"  ab "), w.lines
        states = [(w.lines, w.cursor)]
        for k in range(3):
            w = s.send(["\r"]).win
            want = [("H", b"one"), ("H", b"  ab ")] + [("H", left)] * k + [("S", indent)]
            assert (w.lines, w.cursor) == (want, (2 + k, len(indent))), "Enter number %d" % (k + 1)
            states.append((w.lines, w.cursor))
        for k in (2, 1, 0):
            w = _send_named(s, style, "undo")
            assert (w.lines, w.cursor) == states[k], "Ctrl-U back to Enter number %d" % k
        for k in (1, 2, 3):
            w = _send_named(s, style, "redo")
            assert w.lines == states[k][0], "Ctrl-R to Enter number %d" % k


# @scenario SC-edit-model-26
def test_a_line_deleted_from_an_empty_text_gives_its_breakpoint_back(tmp_path):
    """The only line is empty and has a breakpoint: Delete Line takes the breakpoint, and that is a change for Ctrl-U
    to take back."""
    with EditSession(str(tmp_path), "\n", filename="t.c", xwperc=keymap.xwperc_for(keymap.STYLE_OLD)) as s:
        got = _send_named(s, keymap.STYLE_OLD, "toggle_breakpoint", "delete_line")
        assert (sorted(got.brp), got.ud) == ([], 1), (got.brp, got.ud)
        got = _send_named(s, keymap.STYLE_OLD, "undo")
        assert sorted(got.brp) == [0], "Ctrl-U gives the breakpoint back"


# @scenario SC-edit-model-26
def test_a_wrapped_line_keeps_its_breakpoint_when_a_key_takes_its_whole_first_row(tmp_path):
    """Max. Columns 40: a line of 47 letters and more behind them is two rows or more, with a breakpoint on it.
    Ctrl-T takes the word, so the whole first row and the start of the next, as in a window where the line does not wrap.
    The line goes on, and the breakpoint stands on the row that is now its first."""
    rc = "[General]\nMaxColumn : 40\n"
    text = "Z" * 47 + "be \u8a9e  seven77  seven77\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        got = _send_named(s, keymap.STYLE_OLD, "file_start", "toggle_breakpoint")
        assert sorted(got.brp) == [0] and got.lines[0][0] == "S", (got.brp, got.lines)
        got = _send_named(s, keymap.STYLE_OLD, "delete_word")
        assert got.lines == [("H", "\u8a9e  seven77  seven77".encode())], got.lines
        assert sorted(got.brp) == [0], "the breakpoint of the line after the key: %s" % sorted(got.brp)


# @scenario SC-edit-model-26
def test_delete_word_over_the_whole_last_row_leaves_the_cursor_where_the_text_ends(tmp_path):
    """Max. Columns 40: the last row of the file, a word of nine letters behind a dash, is taken whole by Ctrl-T.
    The row goes and the cursor stands where the text now ends, behind the dash, not at the start of that row."""
    rc = "[General]\nMaxColumn : 40\n"
    text = "aaaa bbbb cccc dddd eeee ffff gg x-LLLLLLLLL\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        got = _send_named(s, keymap.STYLE_OLD, "file_end")
        last = len(got.lines) - 1
        assert got.lines[last][1] == b"LLLLLLLLL" and last > 0, got.lines
        got = _send_named(s, keymap.STYLE_OLD, "home", "delete_word")
        assert len(got.lines) == last
        assert got.cursor == (last - 1, len(got.lines[last - 1][1])), (got.cursor, got.lines)


# @scenario SC-edit-model-26
def test_a_selection_deleted_from_a_leading_empty_row_comes_back_marked_from_it(tmp_path):
    """Selection block mode, a text with an empty first row marked whole with Ctrl-K X and deleted by Delete: Ctrl-U
    brings the text back and marks it as it was marked, from the empty first row, so Ctrl-K C after it copies the
    line break too.  The keys are those a shrunk walk left."""
    from edit_model import option_row
    from edit_model.oracle import CTRL_RIGHT, CTRL_U_KEY, DELETE, ENTER, SHIFT_RIGHT, alt
    rc = "[General]\nOptions2 : 1176\nMaxColumn : 118\nTab : 8\nNumUndo : 10\n"
    with EditSession(str(tmp_path), option_row.FILE_TEXT["mixed"], filename="t.c", xwperc=rc) as s:
        s.send([ENTER])
        s.send([alt("s"), "r", "l", "i", "n", "e", alt("n"), "Z", "Z", alt("p"), alt("g"), alt("a")])
        if s.last.ctx != "edit":
            s.send([ESC])
        s.send([SHIFT_RIGHT])
        s.send([CTRL_RIGHT])
        got = s.send([ctrl("k"), "x"]).win
        before = (got.mb, got.me)
        assert before[0] == (0, 0), before
        s.send([DELETE])
        got = s.send([CTRL_U_KEY]).win
    assert (got.mb, got.me) == before, "the block after Ctrl-U: %s, it was %s" % ((got.mb, got.me), before)


# @scenario SC-edit-model-26
def test_a_window_scrolled_right_shows_no_end_sign_for_a_row_that_ends_left_of_it(tmp_path):
    """Options > Show Endmark: the sign stands where the row ends.  A window scrolled to the right shows nothing of
    a short row, and so no sign: it is not drawn in the window's first cell.  A row that ends exactly at the
    window's edge keeps its sign in that cell.  Keys: End on a row of 100 characters, under rows of 2 and 60."""
    from edit_model import covering, render
    from edit_model.oracle import DOWN
    row = next(r for r in covering.load() if r.lv["endmark"] == "on" and r.lv["keys"] == "old"
               and r.lv["window"] == "file" and r.lv["tabn"] == "8")
    rc = "[General]\nOptions2 : %d\n" % row.options2()
    text = "ab\n" + "x" * 60 + "\n" + "y" * 100 + "\nz\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        s.send([DOWN, DOWN])
        w = s.send([END]).win
        assert w.view[1] > 0, "the window did not scroll to the right: %r" % (w.view,)
        bad = render.screen_disagreements(w.lines, w.view, 8, s.display(), True)
    assert bad == [], bad


# @scenario SC-edit-model-16
def test_a_control_character_cut_by_the_editors_window_edge_shows_blank(tmp_path):
    """A window scrolled right so that its left edge falls inside a ^M: the one cell the character still has is
    blank, the editor never draws half of a character (wpe_row_edge).  A ^M whole on either side of the edge shows
    as it is, or not at all.  Keys: End on a row long enough to scroll the window."""
    from edit_model import render
    from edit_model.oracle import DOWN
    edge = SCROLLED_TO_COLUMN
    # The ^M takes the two columns before, at and after the edge in turn.
    rows = ["x" * (edge - 1) + "\rcd", "x" * edge + "\rd", "x" * (edge - 2) + "\rcde", "y" * SCROLLING_ROW]
    with EditSession(str(tmp_path), "".join(row + "\n" for row in rows), filename="t.txt") as s:
        s.send([DOWN, DOWN, DOWN])
        w = s.send([END]).win
        assert w.view[1] == edge, "the window is not scrolled to column %d: %r" % (edge, w.view)
        shown = render.render_window(w.lines, w.view, 8)
        bad = render.screen_disagreements(w.lines, w.view, 8, s.display())
    assert list(shown.values())[:3] == [" cd", "^Md", "cde"], shown
    assert bad == [], bad


# A row whose end an 80-column terminal shows by scrolling the window, and the
# column its left edge then stands at.
SCROLLING_ROW = 79
SCROLLED_TO_COLUMN = 40


# @scenario SC-edit-model-26
def test_a_block_moved_to_its_own_start_at_a_wrap_leaves_the_cursor(tmp_path):
    """Max. Columns 20.  The end of a wrapped row is the start of the next, so a block that begins there is where
    Ctrl-K V would put it: nothing moves, there is no step, and the cursor stays, as with the cursor on any other
    end of the block."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "a line of some words that wraps\nend\n", filename="t.c",
                     xwperc="[General]\nMaxColumn : 20\n") as s:
        _send_named(s, style, "file_start", "down", "home", "block_begin", "right", "right", "right", "right",
                    "right", "block_end")
        before = _send_named(s, style, "file_start", "end")
        assert before.lines[0] == ("S", b"a line of some "), before.lines
        assert (before.mb, before.me, before.cursor) == ((1, 0), (1, 5), (0, 15)), before.cursor
        after = _send_named(s, style, "block_move")
        assert (after.lines, after.ud) == (before.lines, before.ud)
        assert (after.mb, after.me, after.cursor) == (before.mb, before.me, before.cursor)


# @scenario SC-edit-model-26
def test_a_moved_block_is_marked_whole_when_its_last_row_wraps_elsewhere(tmp_path):
    """Max. Columns 20.  The block runs from the end of "top" to the "-", the cursor is behind the "-": Ctrl-K V puts
    the "-" before the block.  Without it "dd" and "eeeeee" are one word, which goes to the next row, and the block
    ends behind "dd" there with the cursor, so Ctrl-K Y takes the whole block and nothing else."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "top\naaaa bbbb cccc dd-eeeeee fff\nend\n", filename="t.c",
                     xwperc="[General]\nMaxColumn : 20\n") as s:
        _send_named(s, style, "file_start", "end", "block_begin", "down", "home", *["right"] * 17)
        before = _send_named(s, style, "block_end", "end")
        assert (before.mb, before.me, before.cursor) == ((0, 3), (1, 17), (1, 18)), before.lines
        w = _send_named(s, style, "block_move")
        assert w.lines[:3] == [("H", b"top-"), ("S", b"aaaa bbbb cccc "), ("H", b"ddeeeeee fff")], w.lines
        assert (w.mb, w.me, w.cursor) == ((0, 4), (2, 2), (2, 2))
        w = _send_named(s, style, "block_delete")
        assert w.lines[:2] == [("H", b"top-eeeeee fff"), ("H", b"end")], w.lines


# @scenario SC-edit-model-26
def test_a_block_shift_with_no_block_changes_nothing_and_leaves_the_begun_block_open(tmp_path):
    """Editor chapter, Blocks: Ctrl-K I and Ctrl-K U need a block; with only the beginning marked nothing is
    shifted and the block stays begun, so a cursor key in the Selection block mode does not end it.  Keys: Ctrl-K B,
    Ctrl-K I, Right."""
    from edit_model import covering
    row = next(r for r in covering.load()
               if r.lv["block"] == "selection" and r.lv["keys"] == "old" and r.lv["window"] == "file")
    rc = "[General]\nOptions2 : %d\n" % row.options2()
    with EditSession(str(tmp_path), "one\ntwo\n", filename="t.c", xwperc=rc) as s:
        w = s.last.win
        st = model.state_from_window(w, model.Options.from_xwperc(rc))
        st.view = w.view
        for name in ("block_begin", "block_indent", "right"):
            st = model.apply(st, model.Action(name))
            got = s.send(keymap.keys_for(keymap.STYLE_OLD, name)).win
        assert list(got.lines) == st.lines(), "the text"
        assert (got.mb, got.me) == (st.mb, st.me), "the block"
    assert (st.mb, st.me) == ((0, 0), (0, 0)), "the begun block stays where it began"


# @scenario SC-edit-model-26
def test_giving_a_file_crlf_breaks_drops_the_cr_its_lines_keep_before_the_break(tmp_path):
    """Compatibility chapter, Line breaks: a file read as LF that held some CR
    LF breaks keeps their CR at the line's end; giving it CR LF folds that CR
    into the new break, so Save writes one CR per break, not two.  A CR inside
    a line stays.  Keys: Alt-F B over "a", CR LF, "b", CR in the line, "c"."""
    text = "a\r\nb\r\nx\ry\nc\n"
    with EditSession(str(tmp_path), text, filename="t.txt") as s:
        w = s.last.win
        st = model.state_from_window(w)
        st.view = w.view
        want = model.apply(st, model.Action("eol_toggle"))
        got = s.send(keymap.keys_for(keymap.STYLE_OLD, "eol_toggle")).win
    assert list(got.lines) == want.lines(), "the model against the editor"
    assert got.save == want.save, "the modified count: the editor %d, the model %d" % (got.save, want.save)
    assert want.lines()[0][1] == b"a", "the model folds the CR of the first line"
    assert want.lines()[2][1] == b"x\ry", "and keeps the CR inside a line"


# @scenario SC-edit-model-26
def test_change_all_makes_the_mark_of_an_undo_no_block_of_the_users(tmp_path):
    """Ctrl-U marks the letter it brings back until the cursor leaves it.  Change All on that line moves the cursor
    away, so the mark ends: a block command after it must not take text nobody marked."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "one x\nsix\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        w = _send_named(s, style, "file_start", "end", "left", "delete", "undo")
        assert (w.lines[0][1], w.mb, w.me) == (b"one x", (0, 4), (0, 5)), (w.lines, w.mb, w.me)
        s.send(keymap.keys_for(style, "replace_all", (b"one", b"1234")))
        w = s.send(["\r"]).win          # the box that says how many
    assert (w.lines[0][1], w.cursor) == (b"1234 x", (0, 4)), (w.lines, w.cursor)
    assert w.mb == w.me, "the mark became a block: %r to %r" % (w.mb, w.me)


# @scenario SC-edit-model-86
@pytest.mark.parametrize("new,due", [(b"QQ", True), (b"a", False)], ids=["changed", "same-text"])
def test_the_autosave_is_due_after_a_change_all_that_changed_the_text(tmp_path, new, due):
    """Many hits in one line count as every block command does: the next autosave comes at once, however many lines
    the hits stand in.  A Change All that puts the same text back leaves the window unmodified."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "a b " * 10 + "\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        most = model.Options.from_xwperc(keymap.xwperc_for(style)).maxchg
        w = s.send(keymap.keys_for(style, "replace_all", (b"a", new))).win
    assert (w.save, w.ud) == ((most + 1, 1) if due else (0, 0)), (w.save, w.ud, most)


CASE_UP = [ctrl("k"), "d", alt("u"), alt("o")]
CASE_DOWN = [ctrl("k"), "d", alt("d"), alt("o")]


# @scenario SC-edit-model-86
@pytest.mark.parametrize("keys", [
    CASE_DOWN, [ctrl("k"), "u"], [ctrl("k"), "f"],
], ids=["change-case", "unindent", "beautify"])
def test_a_block_command_with_nothing_to_change_leaves_the_window_unmodified(tmp_path, keys):
    """The whole text is marked and already reads as the command would make it: no Undo step, no modified sign, no
    autosave to come, and the block stays."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "int a;\nint b;\n", filename="t.c", xwperc=keymap.xwperc_for(style)) as s:
        before = s.send(keymap.keys_for(style, "block_all")).win
        w = s.send(keys).win
    assert w.lines == before.lines, w.lines
    assert (w.save, w.ud, w.mb, w.me) == (0, 0, before.mb, before.me), (w.save, w.ud, w.mb, w.me)


# @scenario SC-edit-model-86
def test_change_case_makes_the_autosave_due_and_undo_and_redo_give_its_places_back(tmp_path):
    """A Change Case of one short line counts as every block command does.  Ctrl-U and Ctrl-R put the cursor and the
    block where they stood at the command, though the cursor went elsewhere and the block was hidden in between."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "one\ntwo\n", filename="t.txt", xwperc=keymap.xwperc_for(style)) as s:
        _send_named(s, style, "block_begin", "right", "right", "block_end")
        w = s.send(CASE_UP).win
        # the autosave copy is written before the next key, which sets the count of changes back to 1
        assert (w.lines[0][1], w.save, w.ud) == (b"ONe", 1, 1), (w.lines, w.save, w.ud)
        places = (w.cursor, w.mb, w.me)
        w = _send_named(s, style, "file_end", "block_hide", "undo")
        assert (w.lines[0][1], (w.cursor, w.mb, w.me)) == (b"one", places), (w.lines, w.cursor, w.mb, w.me)
        w = _send_named(s, style, "file_end", "block_hide", "redo")
    assert (w.lines[0][1], (w.cursor, w.mb, w.me)) == (b"ONe", places), (w.lines, w.cursor, w.mb, w.me)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("queue", [
    ["help_strip", "undo", "redo"],
    ["right", "block_begin", "right", "right", "block_end", "help_strip", "undo", "redo", "undo"],
], ids=["cursor", "block"])
def test_the_help_marks_taken_away_and_given_back_leave_cursor_and_block(tmp_path, queue):
    """Ctrl-O L on a line with one help mark: Ctrl-U gives the cursor and the block as they stood before it, Ctrl-R as
    it left them, neither goes to the mark."""
    from edit_model import lockstep
    w = lockstep.Walk(str(tmp_path), "old", 1, len(queue), seed_text="ab\x0fcd\ntwo\n")
    w.drawer.queue = [(name, None) for name in queue]
    w.run()
    assert w.steps_run == len(queue) and not w.lost, (w.steps_run, w.lost)
    assert w.disagreements == [], [(d["step"], d["action"], d["field"], d["model"], d["editor"]) for d in w.disagreements]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("style,seed,queue", [
    ("old", "one line\ntwo\n", [("down", None), ("block_begin", None), ("right", None), ("block_end", None),
                                ("replace_all", (b"line", b"##")), ("undo", None), ("block_begin", None),
                                ("right", None), ("block_end", None), ("redo", None), ("undo", None)]),
    ("modern", "\ntwo\n", [("duplicate_line_up", None), ("undo", None), ("marker_set", 2), ("redo", None),
                           ("undo", None)]),
], ids=["block-of-a-change-all", "marker-on-a-duplicated-line"])
def test_the_model_gives_back_the_places_of_a_step_of_one_record(tmp_path, style, seed, queue):
    """Ctrl-R of a Change All gives the block the command left, not the one marked since; Ctrl-R of Duplicate Line Up
    moves a marker set since on the line down with it."""
    from edit_model import lockstep
    w = lockstep.Walk(str(tmp_path), style, 1, len(queue), seed_text=seed)
    w.drawer.queue = list(queue)
    w.run()
    assert w.steps_run == len(queue) and not w.lost, (w.steps_run, w.lost)
    assert w.disagreements == [], [(d["step"], d["action"], d["field"], d["model"], d["editor"]) for d in w.disagreements]
