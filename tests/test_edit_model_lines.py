"""The model's line commands (comment, move, duplicate, unindent) and the
editor's, side by side.

The first rows run the model alone: what a user sees from one command in a
small text, one step for Ctrl-U, a breakpoint that travels with a moved
line and none on a copy, a cursor on a block end that moves with the end,
and the read-only window that refuses a comment, a copy and an unindent and
pages for the two move keys.  The lockstep rows drive the Modern style of
the editor with the same keys and require that the model predicts every
step, with no disagreement left to classify.
"""
import pytest

pytest.importorskip("pyte")   # the key tables share the session's key names

from edit_model import covering, gui_session, keymap, lockstep, model  # noqa: E402
from edit_model import lines, oracle  # noqa: E402

A = model.Action
H = model.HARD
WIDTH = 120


def _state(texts, y=0, x=0, name="t.c", **options):
    """A model state whose rows are @texts (hard rows), the file called @name."""
    st = model.State()
    for data in texts:
        st.rows.append(model.Row(data, H, st.next_ident))
        st.next_ident += 1
    st.y, st.x, st.width, st.name = y, x, WIDTH, name
    st.mb = st.me = (len(texts) - 1, len(texts[-1]))
    for k, v in options.items():
        setattr(st.options, k, v)
    return st


def _do(st, *names):
    for n in names:
        st = model.apply(st, A(n))
    return st


def _text(st):
    return [r.data for r in st.rows]


def _select(st, begin, end):
    """The block from @begin to @end, as Shift-moves leave it (the cursor on its end)."""
    st.mb, st.me = begin, end
    st.y, st.x = end
    return st


# ---- the key table -----------------------------------------------------------------

# @scenario SC-edit-model-68
def test_every_line_command_has_a_modern_key_and_no_borland_key():
    """The eight commands are keys of the Modern style only: a walk of the
    Borland style never draws them, a walk of Modern can, and each one has
    a key that the graphical editor's adapter can press."""
    for name in lines.LINE_ACTIONS:
        assert keymap.available(keymap.STYLE_MODERN, name), name
        assert not keymap.available(keymap.STYLE_OLD, name), name
        for key in keymap.keys_for(keymap.STYLE_MODERN, name):
            gui_session.gui_key(key)


# @scenario SC-edit-model-68
def test_the_line_commands_are_actions_of_the_model_with_a_rule_that_names_them():
    """Each action is one the model applies, and the rules a command fires
    are registered with a source."""
    for name in lines.LINE_ACTIONS:
        assert name in model.ACTIONS, name
    for rule in ("comment_marks", "comment_refused_says", "lines_one_step",
                 "move_line_swaps", "move_line_cursor", "duplicate_line_copies",
                 "lines_locked_refuses", "unindent_step"):
        assert model.RULES[rule].source == model.SOURCE_DESIGN, rule


# ---- comments ----------------------------------------------------------------------

# @scenario SC-edit-model-68
def test_toggle_comments_the_cursor_line_and_takes_the_comment_off_again():
    """A C line gets the pair at its indent, one Ctrl-U step; the second
    toggle takes it off."""
    st = _do(_state([b"int a;", b"  int b;"], 1, 0), "comment_toggle")
    assert _text(st) == [b"int a;", b"  /* int b; */"]
    assert st.ud == 1 and "comment_marks" in st.fired
    st = _do(st, "comment_toggle")
    assert _text(st) == [b"int a;", b"  int b;"]
    assert st.ud == 2


# @scenario SC-edit-model-68
def test_a_selection_is_commented_at_the_column_its_lines_share_and_blank_lines_stay():
    """Lines of four and six blanks of indent are marked at four; the blank
    line between them is left alone."""
    st = _state([b"    a = 1", b"", b"      b = 2", b"c"], name="t.py")
    st = _do(_select(st, (0, 0), (2, 3)), "comment_toggle")
    assert _text(st) == [b"    # a = 1", b"", b"    #   b = 2", b"c"]


# @scenario SC-edit-model-68
def test_a_file_with_no_known_mark_says_so_and_changes_nothing():
    """A .txt file has no mark: the status row says so, the text stays and
    no step is made."""
    st = _do(_state([b"one"], name="t.txt"), "comment_toggle")
    assert _text(st) == [b"one"] and st.ud == 0
    assert st.status == lines.SAY_NO_MARK


# @scenario SC-edit-model-68
def test_taking_the_comment_off_lines_with_none_says_so():
    st = _do(_state([b"one", b"two"], name="t.py"), "comment_remove")
    assert _text(st) == [b"one", b"two"] and st.status == lines.SAY_NO_COMMENT


# @scenario SC-edit-model-68
def test_a_line_that_holds_the_pairs_end_is_refused_for_add_and_toggle():
    """A line with `*/` inside cannot be wrapped in a pair: the status row
    says so and the text stays."""
    for name in ("comment_add", "comment_toggle"):
        st = _do(_state([b"a */ b"]), name)
        assert _text(st) == [b"a */ b"] and st.status == lines.SAY_CLOSES, name


# ---- move --------------------------------------------------------------------------

# @scenario SC-edit-model-68
def test_a_moved_line_keeps_its_breakpoint_and_the_cursor_goes_with_it():
    """Alt-Down swaps the line with the one below; the breakpoint stays on
    the line it was on, so its row changes; one Ctrl-U step."""
    st = _state([b"a", b"b", b"c"], 0, 0)
    st.brp = {st.rows[0].ident}
    st = _do(st, "move_line_down")
    assert _text(st) == [b"b", b"a", b"c"]
    assert st.brp_rows() == [1] and (st.y, st.x) == (1, 0)
    assert st.ud == 1 and "move_line_swaps" in st.fired
    st = _do(st, "undo")
    assert _text(st) == [b"a", b"b", b"c"] and st.brp_rows() == [0]


# @scenario SC-edit-model-68
def test_the_first_line_cannot_go_up_and_the_last_cannot_go_down():
    st = _do(_state([b"a", b"b"], 0, 0), "move_line_up")
    assert st.status == lines.SAY_FIRST and st.ud == 0
    st = _do(_state([b"a", b"b"], 1, 0), "move_line_down")
    assert st.status == lines.SAY_LAST and st.ud == 0


# @scenario SC-edit-model-68
def test_a_selection_moves_as_a_whole_and_stays_selected():
    st = _select(_state([b"a", b"b", b"c", b"d"]), (0, 0), (2, 0))
    st = _do(st, "move_line_down")
    assert _text(st) == [b"c", b"a", b"b", b"d"]
    assert (st.mb, st.me) == ((1, 0), (3, 0)) and st.y == 3


# @scenario SC-edit-model-68
def test_a_cursor_on_the_traded_line_that_is_not_a_block_end_goes_the_other_way():
    """With the cursor on the neighbour that traded places, it follows that
    line, not the block: it goes up where the block goes down."""
    st = _state([b"a", b"b", b"c"], 1, 0)
    st.mb, st.me = (0, 0), (1, 0)       # the block is line 0; the cursor is on the end point
    st.y, st.x = 1, 0
    st = _do(st, "move_line_down")
    assert (st.mb, st.me) == ((1, 0), (2, 0)) and (st.y, st.x) == (2, 0)


# ---- duplicate ---------------------------------------------------------------------

# @scenario SC-edit-model-68
def test_a_copy_has_no_breakpoint_and_the_cursor_goes_to_a_copy_below_but_not_above():
    st = _state([b"a", b"b"], 0, 0)
    st.brp = {st.rows[0].ident}
    down = _do(st, "duplicate_line")
    assert _text(down) == [b"a", b"a", b"b"] and down.brp_rows() == [0]
    assert (down.y, down.x) == (1, 0) and down.ud == 1
    up = _do(st, "duplicate_line_up")
    assert _text(up) == [b"a", b"a", b"b"] and up.brp_rows() == [0]      # it stays on the upper line
    assert (up.y, up.x) == (0, 0)


# ---- read-only ---------------------------------------------------------------------

# @scenario SC-edit-model-68
@pytest.mark.parametrize("name", ["comment_toggle", "comment_add", "comment_remove",
                                  "duplicate_line", "duplicate_line_up", "unindent"])
def test_a_window_that_cannot_change_refuses_a_line_command_in_the_read_only_words(name):
    st = _state([b"    a", b"b"], 0, 2)
    st.ins = model.INS_READONLY
    done = _do(st, name)
    assert _text(done) == [b"    a", b"b"] and done.ud == 0
    assert done.status == model.STATUS_READ_ONLY


# @scenario SC-edit-model-68
@pytest.mark.parametrize("name", ["move_line_up", "move_line_down"])
def test_a_window_that_cannot_change_pages_for_the_two_move_keys(name):
    """Alt-Up and Alt-Down page a read-only window, as they did before they
    moved lines: the text stays, the cursor moves, no refusal is said."""
    st = _state([("line%d" % i).encode() for i in range(60)], 30, 0)
    st.ins = model.INS_READONLY
    done = _do(st, name)
    assert done.status is None and done.ud == 0
    assert done.y != st.y


# @scenario SC-edit-model-68
def test_a_refused_edit_key_in_a_read_only_window_keeps_the_column_the_paging_keys_use():
    """Enter in a window that cannot change is turned back before the key loop
    reads the cursor's column again: Alt-Up afterwards pages to the column the
    window had before it, not to the column the cursor stands at."""
    rows = [b"x" * 30] + [("row%02d" % i).encode() for i in range(59)]
    st = _state(rows, 30, 3)
    st.ins = model.INS_READONLY
    st.clsv = 20
    done = _do(st, "enter", "move_line_up")
    assert done.clsv == 20 and done.y < 30


# @scenario SC-edit-model-68
@pytest.mark.parametrize("name", ["edit_copy", "undo"])
def test_an_open_block_stays_open_after_a_copy_or_an_undo_that_wrote_no_block_end(name):
    """Ctrl-K B opens a block that follows the cursor; Ctrl-C copies without
    writing a block end, and an Undo with nothing to undo changes nothing, so
    the next plain move still leaves the block open, not collapsed."""
    st = _state([b"abc", b"def"], 0, 1, selection=True)
    st.ins = model.INS_INSERT
    opened = _do(st, "block_begin")
    assert opened.block_open
    done = _do(opened, name)
    assert done.block_open


# ---- cursor and block of a comment command -----------------------------------------

# @scenario SC-edit-model-68
def test_a_comment_leaves_the_cursor_on_its_character_and_undo_and_redo_put_it_back():
    """The cursor on the a of an indented line stays on the a; Ctrl-U gives the
    cursor back where it was before, Ctrl-R where it was after."""
    st = _state([b"    int a;"], 0, 8, name="t.cpp")
    done = _do(st, "comment_toggle")
    assert _text(done) == [b"    // int a;"] and (done.y, done.x) == (0, 11)
    undone = _do(done, "undo")
    assert (undone.y, undone.x) == (0, 8)
    redone = _do(undone, "redo")
    assert (redone.y, redone.x) == (0, 11)


def _long_state(length, y, x):
    """One line of @length bytes, cut into rows of WIDTH the way the editor holds it."""
    text = (b"abcdefghij" * (length // 10 + 1))[:length]
    st = model.State()
    for at in range(0, length, WIDTH):
        end = H if at + WIDTH >= length else model.SOFT
        st.rows.append(model.Row(text[at:at + WIDTH], end, st.next_ident))
        st.next_ident += 1
    st.y, st.x, st.width, st.name = y, x, WIDTH, "t.py"
    st.mb = st.me = (len(st.rows) - 1, len(st.rows[-1].data))
    return st


# @scenario SC-edit-model-68
def test_a_comment_keeps_the_cursor_on_its_character_in_a_line_of_two_rows():
    """Two rows already: the cursor on the f stays before the f.  The line has no blank but the one behind the mark, so
    the mark stands on a row of its own, as when the file is opened."""
    st = _long_state(200, 0, 5)
    done = _do(st, "comment_toggle")
    assert [r.data[:6] for r in done.rows[:2]] == [b"# ", b"abcdef"] and (done.y, done.x) == (1, 5)
    assert (_do(done, "undo").y, _do(done, "undo").x) == (0, 5)


# @scenario SC-edit-model-68
def test_a_comment_keeps_a_cursor_on_the_second_row_of_a_line_on_its_character():
    """The cursor is three bytes into the second row of a line of 205 bytes:
    the mark goes into the first row, and the cursor is still before the same
    byte, two bytes on in the line."""
    st = _long_state(205, 1, 3)
    before = b"".join(r.data for r in st.rows)
    done = _do(st, "comment_toggle")
    after = b"".join(r.data for r in done.rows)
    at = sum(len(r.data) for r in done.rows[:done.y]) + done.x
    assert after == b"# " + before and at == 125 and after[at:at + 1] == before[123:124]


# @scenario SC-edit-model-68
def test_a_comment_keeps_the_cursor_on_its_character_in_a_line_the_mark_makes_wrap():
    """119 bytes and a two byte mark make the line wrap behind the blank of the
    mark: the line has an added row, and the cursor is still before the f, back
    where it was after Ctrl-U and where it was left after Ctrl-R."""
    st = _long_state(119, 0, 5)
    done = _do(st, "comment_toggle")
    assert len(done.rows) == 2 and (done.y, done.x) == (1, 5)
    undone = _do(done, "undo")
    assert (undone.y, undone.x) == (0, 5)
    redone = _do(undone, "redo")
    assert (redone.y, redone.x) == (1, 5)


# @scenario SC-edit-model-68
def test_a_comment_keeps_the_selection_on_the_same_lines():
    st = _select(_state([b"a", b"b", b"c"], name="t.py"), (0, 0), (2, 0))
    done = _do(st, "comment_toggle")
    assert _text(done) == [b"# a", b"# b", b"c"]
    assert (done.mb, done.me, (done.y, done.x)) == ((0, 0), (2, 0), (2, 0))
    undone = _do(done, "undo")
    assert (undone.mb, undone.me, (undone.y, undone.x)) == ((0, 0), (2, 0), (2, 0))


# ---- unindent ----------------------------------------------------------------------

# @scenario SC-edit-model-68
def test_unindent_takes_one_step_off_the_cursors_line_and_keeps_the_cursor_on_its_character():
    st = _do(_state([b"        a", b"b"], 0, 9, tabn=4), "unindent")
    assert _text(st)[0] == b"      a" and (st.y, st.x) == (0, 7) and st.ud == 1


# @scenario SC-edit-model-68
def test_unindent_of_a_line_with_nothing_to_take_off_makes_no_step():
    st = _do(_state([b"a", b"b"], 0, 0), "unindent")
    assert _text(st) == [b"a", b"b"] and st.ud == 0 and st.status is None


# ---- the editor beside the model ----------------------------------------------------

SEED = ("int a;\n  int b;\n\n/* c */\n    int d;\nlast\n")
INDENTED = "        a\n        b\n    c\nd\n"
LONG_SEED = "a" * 201 + "\nint b;\n"          # a line of two rows, commented with a pair


def _steps(*names):
    return [(n, None) for n in names]


# Each command on a small C file, with the keys around it that put the
# cursor and the selection where the command's rules differ, then Ctrl-U,
# Ctrl-R and Ctrl-U again.
WALKS = {
    "comment_toggle": (SEED, _steps("down", "comment_toggle", "comment_toggle", "shift_down",
                                    "shift_down", "comment_toggle", "undo", "redo", "undo")),
    "comment_long_pair": (LONG_SEED, _steps("right", "right", "right", "right", "right", "right",
                                            "comment_toggle", "comment_toggle")),
    "comment_add": (SEED, _steps("shift_down", "shift_down", "shift_down", "comment_add",
                                 "undo", "redo", "comment_add")),
    "comment_remove": (SEED, _steps("down", "down", "down", "comment_remove", "comment_add",
                                    "comment_remove", "undo")),
    "move_line_down": (SEED, _steps("move_line_down", "move_line_down", "shift_down",
                                    "move_line_down", "undo", "redo", "undo")),
    "move_line_up": (SEED, _steps("move_line_up", "down", "down", "move_line_up",
                                  "shift_down", "move_line_up", "undo", "redo")),
    "duplicate_line": (SEED, _steps("end", "duplicate_line", "shift_down", "duplicate_line",
                                    "undo", "redo", "undo")),
    "duplicate_line_up": (SEED, _steps("down", "end", "duplicate_line_up", "shift_down",
                                       "duplicate_line_up", "undo", "redo", "undo")),
    "unindent": (INDENTED, _steps("unindent", "down", "end", "unindent", "shift_up",
                                  "unindent", "undo", "redo", "undo")),
}


# @scenario SC-edit-model-68
@pytest.mark.parametrize("name", sorted(WALKS))
def test_each_line_command_is_one_step_and_the_model_agrees_with_the_editor(tmp_path, name):
    """The Modern style's key for the command, run in the editor and the
    model side by side with the cursor and selection moves around it and
    Ctrl-U and Ctrl-R after it: the text, the cursor, the block, the undo
    depths, the modified count, the breakpoints and the status row agree
    at every step."""
    seed, queue = WALKS[name]
    w = lockstep.Walk(str(tmp_path), keymap.STYLE_MODERN, 1, len(queue), seed_text=seed)
    w.drawer.queue = list(queue)
    w.run()
    assert w.steps_run == len(queue) and not w.lost, (w.steps_run, w.lost)
    assert w.disagreements == [], w.disagreements


# Two indented rows with a blank one between them: the cursor chosen at
# column 6 of the first goes through the blank row (column 0) and must come
# back to column 6, as Up and Down always did.
STICKY_SEED = "    int a = 1;\n\n    return a;\n"
STICKY_COLUMN = 6


def _after(session, *names):
    """The cursor (row, column) after the keys of the model actions @names."""
    for name in names:
        session.send(keymap.keys_for(keymap.STYLE_MODERN, name))
    return session.last.win.cursor


# @scenario SC-edit-model-68
@pytest.mark.parametrize("down,up", [("down", "up"), ("shift_down", "shift_up")])
def test_up_and_down_through_a_blank_row_come_back_to_the_column_the_user_chose(tmp_path, down, up):
    """Down and Shift-Down over a blank row put the cursor on the column
    chosen before it, and Up and Shift-Up back again: a trip through a short
    row ends where it started, whatever the key that makes it."""
    with oracle.EditSession(str(tmp_path), STICKY_SEED, filename="t.c") as s:
        assert _after(s, *["right"] * STICKY_COLUMN) == (0, STICKY_COLUMN)
        assert _after(s, down) == (1, 0)
        assert _after(s, down) == (2, STICKY_COLUMN)
        assert _after(s, up) == (1, 0)
        assert _after(s, up) == (0, STICKY_COLUMN)


# Letters whose code point is the number of a vertical key (327, 328, 335,
# 336, and the same plus 512 or 1024 for the Shift forms): typed, each is a
# letter like any other and sets the column that Down comes back to.
VERTICAL_NUMBER_LETTERS = ["é", "Ň", "ň", "ŏ", "Ő", "͇", "͈", "͏", "͐",
                           "Շ"]


# @scenario SC-edit-model-68
@pytest.mark.parametrize("letter", VERTICAL_NUMBER_LETTERS)
def test_a_typed_letter_sets_the_column_down_comes_back_to(tmp_path, letter):
    """A letter whose code point equals the number of Up, Down, Page Up or
    Page Down (or their Shift forms) is text: after it, Down twice over a
    blank row lands on the column just after the letter, not on column 0."""
    seed = "abcdefgh\n\nabcdefgh\n"
    with oracle.EditSession(str(tmp_path), seed, filename="t.c") as s:
        s.send([letter])
        s.send(keymap.keys_for(keymap.STYLE_MODERN, "down"))
        s.send(keymap.keys_for(keymap.STYLE_MODERN, "down"))
        assert s.last.win.cursor == (2, 1), s.last.win.cursor


# @scenario SC-selection-10
@pytest.mark.parametrize("move,want", [
    ("move_line_down", b"  ab\ncd\n\nef\n"),
    ("move_line_up", b"\n  ab\ncd\nef\n"),
])
def test_an_indent_nothing_was_typed_on_goes_after_its_line_was_moved(tmp_path, move, want):
    """Configuration chapter, Trim Auto-indent: the indent Return put on a line goes when the cursor leaves it with
    nothing typed on it.  Moving the line with Alt-Down or Alt-Up types nothing on it: the blanks go with the next
    cursor key, and one Ctrl-U of that key gives them back."""
    rc = "[General]\nOptions2 : 2335\nTab : 8\nKeysNotice : 1\n"       # Modern keys, always indented, trimmed

    def press(s, name):
        return s.send(keymap.keys_for(keymap.STYLE_MODERN, name)).win

    with oracle.EditSession(str(tmp_path), "  ab\ncd\nef\n", filename="t.c", xwperc=rc) as s:
        press(s, "end")
        assert press(s, "enter").disk() == b"  ab\n  \ncd\nef\n", "Return should indent the new line"
        moved = press(s, move)
        assert b"\n  \n" in b"\n" + moved.disk(), moved.disk()
        assert press(s, "down").disk() == want
        assert press(s, "undo").disk() == moved.disk()


ROWS = {r.name: r for r in covering.load()}
# A read-only Modern row of the array: its window cannot change.
READ_ONLY_ROW = "r043"


# @scenario SC-edit-model-68
def test_a_read_only_window_pages_for_the_move_keys_and_refuses_the_rest_as_the_model_says(tmp_path):
    """The Modern read-only row: Alt-Down and Alt-Up page, a comment, a
    copy and an unindent say the text is unchanged, and nothing changes."""
    row = ROWS[READ_ONLY_ROW]
    assert row.lv["window"] == "readonly" and row.style == keymap.STYLE_MODERN
    queue = _steps("move_line_down", "move_line_up", "comment_toggle", "duplicate_line",
                   "unindent", "move_line_down")
    w = lockstep.Walk(str(tmp_path), None, 1, len(queue), row=row)
    w.drawer.queue = list(queue)
    w.run()
    assert w.steps_run == len(row.prelude()) + len(queue) and not w.lost, (w.steps_run, w.lost)
    assert w.disagreements == [], w.disagreements
