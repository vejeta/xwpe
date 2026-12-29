"""After Undo and Redo of a line command the cursor stands where the command had left it.

Each row puts the cursor on the first, a middle or the last row of a line that
wraps, runs the command, takes it back and makes it again.  The place after the
Undo is the one before the command, the place after the Redo the one after it:
in the rows, and as the byte the next letter would go in front of.  At Max.
Columns 2000 the same line stands on one row.

The places are compared with each other and never with the editor's Undo
record, which holds what the command wrote into it.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

LONG = "   " + " ".join("wa%02d" % i for i in range(30))
NEXT = "     " + " ".join("wd%02d" % i for i in range(60))
TEXT = "\n".join(["one", LONG, NEXT, "end", ""])
CURSOR_LINE = 1
# How far into the line the cursor is: its first row, a middle one, its last.
PLACES = {"first": 10, "middle": 60, "last": len(LONG) - 3}

MODERN_COMMANDS = ["comment_toggle", "comment_add", "move_line_up", "move_line_down", "duplicate_line",
                   "duplicate_line_up", "unindent", "delete_line"]
# Ctrl-K I and Ctrl-K U shift the lines of the block: here all of them.
SHIFTS = ["block_indent", "block_unindent"]
OLD_COMMANDS = ["delete_line"] + SHIFTS
DELETE_LINE_MODERN = ["\x1b[27;6;75~"]


def _place(w):
    """The cursor as (line of the file, byte of it)."""
    y, x = w.cursor
    line = byte = 0
    for end, data in w.lines[:y]:
        byte += len(data)
        if end == "H":
            line, byte = line + 1, 0
    return line, byte + x


def _keys(style, name):
    if style == keymap.STYLE_MODERN and name == "delete_line":
        return DELETE_LINE_MODERN
    return keymap.keys_for(style, name)


AUTO_INDENT_AND_TRIM = "[General]\nOptions2 : 2334\n"     # auto-indent always, Trim Auto-indent, the Borland block


def test_an_indent_of_other_lines_leaves_the_unused_indent_under_the_cursor(tmp_path):
    """The block is the first line; Enter behind the second gives a line that holds only its indent, and the cursor is
    on it.  Ctrl-K I leaves the cursor there, so the indent stays for what is typed next.  One Undo and one Redo leave
    both too."""
    style = keymap.STYLE_OLD
    with EditSession(str(tmp_path), "        aa\n    bb\ncc\n", filename="t.c", xwperc=AUTO_INDENT_AND_TRIM) as s:
        for key in ("file_start", "block_line", "down", "end", "enter", "left"):
            start = s.send(keymap.keys_for(style, key)).win
        assert start.lines[2] == ("H", b"    ") and start.cursor == (2, 3), start.lines
        done = s.send(keymap.keys_for(style, "block_indent")).win
        assert done.lines[0] == ("H", b"            aa"), done.lines
        assert done.lines[2] == start.lines[2] and done.cursor == start.cursor, (done.lines, done.cursor)
        undone = s.send(keymap.keys_for(style, "undo")).win
        assert (undone.lines, undone.cursor) == (start.lines, start.cursor), "Undo"
        redone = s.send(keymap.keys_for(style, "redo")).win
        assert (redone.lines, redone.cursor) == (done.lines, done.cursor), "Redo"


@pytest.mark.parametrize("keys,want", [
    (["file_start", "down", "move_line_down"], [b"aa", b"cc ", b"bb"]), (["file_end", "move_line_up"], [b"aa", b"cc ", b"bb"]),
    (["file_end", "shift_up", "move_line_up"], [b"bb", b"cc ", b"aa"]),
    (["file_end", "duplicate_line"], [b"aa", b"bb", b"cc ", b"cc "]),
    (["file_end", "duplicate_line_up"], [b"aa", b"bb", b"cc ", b"cc "])],
    ids=["a-line-down-below-it", "itself-up", "two-lines-up", "duplicate", "duplicate-up"])
def test_a_line_that_goes_below_an_open_last_line_stays_a_line(tmp_path, keys, want):
    """Ctrl-Del on the last word of the text takes the line's break along.  A line moved or copied below that line was
    then one with it in the file, though the screen showed two rows."""
    style = keymap.STYLE_MODERN
    with EditSession(str(tmp_path), "aa\nbb\ncc dd\n", filename="t.txt",
                     xwperc="[General]\nOptions2 : 2201\nKeysNotice : 1\n") as s:
        for key in ["file_start", "down", "down"] + ["right"] * 3 + ["delete_word"]:
            opened = s.send(keymap.keys_for(style, key)).win
        assert opened.lines == [("H", b"aa"), ("H", b"bb"), ("S", b"cc ")]
        for key in keys:
            w = s.send(keymap.keys_for(style, key)).win
        assert w.lines == [("H", line) for line in want]
        assert s.send(keymap.keys_for(style, "undo")).win.lines == opened.lines, "one Undo"
        assert s.send(keymap.keys_for(style, "redo")).win.lines == w.lines, "one Redo"


@pytest.mark.parametrize("n", range(1, 11))
@pytest.mark.parametrize("point,keys", [
    ("block-move", ["file_start", "down", "move_line_down"]), ("block-move", ["file_end", "move_line_up"]),
    ("block-copy", ["file_end", "duplicate_line"]), ("block-copy", ["file_end", "duplicate_line_up"])],
    ids=["down", "up", "duplicate", "duplicate-up"])
def test_memory_refused_leaves_an_open_last_line_as_it_was(tmp_path, point, keys, n):
    """The @n-th allocation of the command is refused.  The break the last line needs is part of the one change, so the
    command is made whole or the text, the Undo list, the cursor and the block are as before the key."""
    style = keymap.STYLE_MODERN
    with EditSession(str(tmp_path), "aa\nbb\ncc dd\n", filename="t.txt", env_extra={"XWPE_TEST_FAULT": "%s:%d" % (point, n)},
                     xwperc="[General]\nOptions2 : 2201\nKeysNotice : 1\n") as s:
        for key in ["file_start", "down", "down"] + ["right"] * 3 + ["delete_word"] + keys[:-1]:
            before = s.send(keymap.keys_for(style, key)).win
        assert before.lines == [("H", b"aa"), ("H", b"bb"), ("S", b"cc ")]
        w = s.send(keymap.keys_for(style, keys[-1])).win
        if n == 1:
            assert w.lines == before.lines
        if w.lines == before.lines:
            assert (w.ud, w.rd, w.cursor, w.mb, w.me) == (before.ud, before.rd, before.cursor, before.mb, before.me), w.ud
        else:
            assert w.ud == before.ud + 1 and all(end == "H" for end, _data in w.lines), w.lines


SELECTION_RC = "[General]\nOptions2 : 1048\n"      # a typed key replaces what is selected


@pytest.mark.parametrize("keys", [["down", "down", "end", "shift_right"], ["down", "shift_down", "shift_down"]],
                         ids=["the-break-alone", "two-whole-lines"])
def test_enter_over_a_selection_up_to_a_line_start_keeps_that_line_s_breakpoint(tmp_path, keys):
    """The breakpoint is on "four".  What is selected ends right in front of it, so after Enter "four" is a line of its
    own as before, and its breakpoint is on it: also after one Undo and one Redo."""
    style = keymap.STYLE_OLD
    text = "one\ntwo\nthree\nfour\nfive\n"

    def marked(w):
        return [w.lines[y][1] for y in w.brp]

    with EditSession(str(tmp_path), text, filename="t.c", xwperc=SELECTION_RC) as s:
        for key in ("file_start", "down", "down", "down"):
            s.send(keymap.keys_for(style, key))
        assert marked(s.send(keymap.BREAKPOINT_KEYS[style]).win) == [b"four"]
        for key in ["file_start"] + keys:
            s.send(keymap.keys_for(style, key))
        w = s.send(keymap.keys_for(style, "enter")).win
        assert b"four" in [data for _end, data in w.lines] and marked(w) == [b"four"], (w.lines, w.brp)
        assert marked(s.send(keymap.keys_for(style, "undo")).win) == [b"four"]
        assert marked(s.send(keymap.keys_for(style, "redo")).win) == [b"four"]


@pytest.mark.parametrize("columns", [40, 2000])
def test_enter_takes_a_marker_down_with_its_character_also_at_a_wrap(tmp_path, columns):
    """The marker stands where Enter breaks the line: right behind the first row at 40 columns, in the middle of the row
    at 2000.  It goes down with the character behind the break, and Undo and Redo take it along."""
    style = keymap.STYLE_OLD
    text = "ab " * 30 + "\nend\n"
    for folder in ("narrow", "wide"):
        (tmp_path / folder).mkdir()
    with EditSession(str(tmp_path / "narrow"), text, filename="t.txt", xwperc="[General]\nMaxColumn : 40\n") as s:
        at = len(s.send(keymap.keys_for(style, "file_start")).win.lines[0][1])
    with EditSession(str(tmp_path / "wide"), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        s.send(keymap.keys_for(style, "file_start"))
        for key in ["end"] if columns == 40 else ["right"] * at:
            s.send(keymap.keys_for(style, key))
        s.send(["\x0b", "1"])
        w = s.send(keymap.keys_for(style, "enter")).win
        assert w.cursor == (1, 0) and _place(w) == (1, 0)
        s.send(keymap.keys_for(style, "file_end"))
        assert _place(s.send(["\x0f", "1"]).win) == (1, 0)
        s.send(keymap.keys_for(style, "undo"))
        s.send(keymap.keys_for(style, "file_end"))
        assert _place(s.send(["\x0f", "1"]).win) == (0, at)
        s.send(keymap.keys_for(style, "redo"))
        s.send(keymap.keys_for(style, "file_end"))
        assert _place(s.send(["\x0f", "1"]).win) == (1, 0)


@pytest.mark.parametrize("below", [0, 1, 5])
def test_ctrl_k_u_leaves_a_cursor_below_the_block_on_its_line(tmp_path, below):
    """The block is a line of 63 bytes on two rows at Max. Columns 60 and the line after it.  Without its four blanks it
    fits one row, so every line below stands a row higher, and the cursor goes there with its line.  It went to the row
    right under the block, wherever it was."""
    style = keymap.STYLE_OLD
    text = "top\n    " + ("ab " * 20)[:59] + "\nsecond\n" + "".join("below%d\n" % i for i in range(7))
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : 60\n") as s:
        for key in ("file_start", "down", "block_begin", "down", "down", "down", "block_end") + ("down",) * below:
            start = s.send(keymap.keys_for(style, key)).win
        assert _place(start) == (3 + below, 0) and start.lines[1][0] == "S", start.lines
        done = s.send(keymap.keys_for(style, "block_unindent")).win
        assert len(done.lines) == len(start.lines) - 1,"the wrapped line gave a row back"
        assert _place(done) == _place(start)
        undone = s.send(keymap.keys_for(style, "undo")).win
        assert (undone.lines, undone.cursor) == (start.lines, start.cursor), "Undo"
        redone = s.send(keymap.keys_for(style, "redo")).win
        assert (redone.lines, redone.cursor) == (done.lines, done.cursor), "Redo"


@pytest.mark.parametrize("key", ["down", "end"], ids=["row-start", "row-end"])
def test_ctrl_k_u_that_splits_a_tab_leaves_a_cursor_below_the_block(tmp_path, key):
    """Ctrl-K U takes four columns off a line that starts with a tab, so four blanks take the tab's place.  The cursor is
    two lines below, on a line that wraps, at the start or the end of its first row: it stays there.  It went to the
    blanks."""
    style = keymap.STYLE_OLD
    text = "top\n\tone\nmid\n" + "ab " * 30 + "\nend\n"
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : 60\n") as s:
        for k in ("file_start", "down", "block_line", "down", "down", key if key == "end" else "home"):
            start = s.send(keymap.keys_for(style, k)).win
        assert start.cursor == (3, len(start.lines[3][1]) if key == "end" else 0) and start.lines[3][0] == "S"
        done = s.send(keymap.keys_for(style, "block_unindent")).win
        assert done.lines[1] == ("H", b"    one") and done.cursor == start.cursor, (done.lines, done.cursor)


@pytest.mark.parametrize("ending", ["", "\n"], ids=["no-last-break", "last-break"])
@pytest.mark.parametrize("columns", [40, 120, 2000])
def test_delete_line_on_the_last_line_goes_to_the_line_above(tmp_path, columns, ending):
    """The line above wraps: the cursor stands in its first row, at every width, and comes back there with Redo."""
    style = keymap.STYLE_OLD
    text = " ".join(["xxxx"] * 60) + "\nint zeta = alpha + omega;" + ending
    with EditSession(str(tmp_path), text, filename="t.c", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        w = s.send(keymap.keys_for(style, "file_end")).win
        while w.lines[w.cursor[0]][1] == b"":
            w = s.send(keymap.keys_for(style, "up")).win
        w = s.send(keymap.keys_for(style, "home")).win
        assert w.lines[w.cursor[0]][1].startswith(b"int zeta") and w.cursor[0] == len(w.lines) - 1, w.lines[-2:]
        done = s.send(keymap.keys_for(style, "delete_line")).win
        assert _place(done) == (0, 0)
        s.send(keymap.keys_for(style, "undo"))
        assert s.send(keymap.keys_for(style, "redo")).win.cursor == done.cursor


@pytest.mark.parametrize("columns", [40, 120, 2000])
@pytest.mark.parametrize("at", list(PLACES))
@pytest.mark.parametrize("style,name", [(keymap.STYLE_MODERN, n) for n in MODERN_COMMANDS]
                         + [(keymap.STYLE_OLD, n) for n in OLD_COMMANDS])
def test_redo_puts_the_cursor_where_the_command_had_put_it(tmp_path, style, name, at, columns):
    rc = "[General]\nMaxColumn : %d\n" % columns
    rc += "Options2 : 2201\nKeysNotice : 1\n" if style == keymap.STYLE_MODERN else ""
    with EditSession(str(tmp_path), TEXT, filename="t.c", xwperc=rc) as s:
        s.send(keymap.keys_for(style, "file_start"))
        w = s.send(keymap.keys_for(style, "down")).win
        while _place(w) < (CURSOR_LINE, PLACES[at]):
            w = s.send(keymap.keys_for(style, "right")).win
        if name in SHIFTS:
            w = s.send(keymap.keys_for(style, "block_all")).win
        start = w
        assert _place(start) == (CURSOR_LINE, PLACES[at])
        done = s.send(_keys(style, name)).win
        assert done.lines != start.lines, "the command changed the text"
        undone = s.send(keymap.keys_for(style, "undo")).win
        assert (undone.lines, undone.cursor) == (start.lines, start.cursor), "Undo"
        assert (undone.mb, undone.me) == (start.mb, start.me), "the block after Undo"
        redone = s.send(keymap.keys_for(style, "redo")).win
        assert redone.lines == done.lines
        assert (redone.cursor, _place(redone)) == (done.cursor, _place(done)), "Redo"
        assert (redone.mb, redone.me) == (done.mb, done.me), "the block after Redo"


# The lines a Duplicate Line of the rows below copies, and the keys that pick them.
COPIED = {"one-line": (1, ["file_start", "down"]),
          "two-lines": (2, ["file_start", "down", "shift_down", "shift_down"])}


@pytest.mark.parametrize("on_copy", [0, 1], ids=["upper", "lower"])
@pytest.mark.parametrize("picked", list(COPIED))
@pytest.mark.parametrize("name", ["duplicate_line", "duplicate_line_up"], ids=["down", "up"])
def test_a_marker_set_on_a_duplicated_line_keeps_its_column_after_undo(tmp_path, name, picked, on_copy):
    """After Duplicate Line the user sets a marker on the last of the upper or of the lower lines.  One Undo takes the
    copy away: the marker is on the line that remains, at its column.  Redo puts it back where it was set."""
    style = keymap.STYLE_MODERN
    n, pick = COPIED[picked]
    rc = "[General]\nOptions2 : 2201\nKeysNotice : 1\n"
    with EditSession(str(tmp_path), "one\nab cd\nef gh\nend\n", filename="t.txt", xwperc=rc) as s:
        def send(*keys):
            for key in keys:
                w = s.send(keymap.keys_for(style, key, 1) if key.startswith("marker") else
                           keymap.keys_for(style, key)).win
            return w

        def marker(*keys):
            w = send(*keys)
            x, y = w.pt[1]
            return sum(end == "H" for end, _data in w.lines[:y]), x      # no line here wraps

        send(*pick)
        send(name)
        last = n            # the line of the file the last copied line is, the first copied one being line 1
        line = last + on_copy * n
        send("file_start", *["down"] * line, "right", "right", "right")
        assert marker("marker_set") == (line, 3), "set"
        assert marker("undo") == (last, 3), "after Undo"
        assert marker("redo") == (line, 3), "after Redo"


def test_a_breakpoint_stays_on_the_upper_line_of_a_duplicate_line_up(tmp_path):
    """The breakpoint is on the line that is copied upwards: it stays on the upper of the two, where the cursor is, also
    after one Undo and one Redo."""
    style = keymap.STYLE_MODERN
    rc = "[General]\nOptions2 : 2201\nKeysNotice : 1\n"
    with EditSession(str(tmp_path), "one\nab cd\nend\n", filename="t.c", xwperc=rc) as s:
        for key in ("file_start", "down"):
            s.send(keymap.keys_for(style, key))
        assert s.send(keymap.BREAKPOINT_KEYS[style]).win.brp == [1]
        for key in ("duplicate_line_up", "undo", "redo"):
            assert s.send(keymap.keys_for(style, key)).win.brp == [1], key
