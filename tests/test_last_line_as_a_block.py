"""Ctrl-K L marks a line.  The last line of the text has no row below it for the block to end at, yet copied or moved above
another line it is a line there, as every other line is."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

CLOSED = "aa\nbb\ncc\ndd\n"
OPEN = "aa\nbb\ncc\ndd"
LONG = "aa\nbb\ncc\none two three four five six\n"
STYLE = keymap.STYLE_OLD


def _press(s, *names):
    w = None
    for name in names:
        w = s.send(keymap.keys_for(STYLE, name)).win
    return w


def _text(w):
    return b"".join(data + (b"\n" if end == "H" else b"") for end, data in w.lines)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command,to,want", [
    ("block_copy", ["file_start", "down", "home"], b"aa\n%s\nbb\ncc\n%s\n"),
    ("block_move", ["file_start", "down", "home"], b"aa\n%s\nbb\ncc\n"),
    ("block_copy", ["file_start", "home"], b"%s\naa\nbb\ncc\n%s\n"),
    ("block_move", ["file_start", "home"], b"%s\naa\nbb\ncc\n"),
    ("block_copy", ["file_start", "down", "home", "right"], b"aa\nb%s\nb\ncc\n%s\n"),
    ("block_move", ["file_start", "down", "home", "right"], b"aa\nb%s\nb\ncc\n"),
], ids=["copy", "move", "copy-to-the-top", "move-to-the-top", "copy-into-a-line", "move-into-a-line"])
@pytest.mark.parametrize("text", [CLOSED, OPEN, LONG], ids=["ended", "not-ended", "wrapped"])
def test_the_last_line_marked_as_a_line_stays_a_line(tmp_path, text, command, to, want):
    line = text.split("\n")[3].encode()
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : 20\n") as s:
        before = _press(s, "file_end", "block_line", *to)
        done = _press(s, command)
        assert _text(done) == want.replace(b"%s", line), _text(done)
        assert (done.me, done.mb[0]) == (done.cursor, before.cursor[0]), (done.mb, done.me, done.cursor)
        undone = _press(s, "undo")
        assert (undone.lines, undone.mb, undone.me, undone.ud) == (before.lines, before.mb, before.me, before.ud), undone.mb
        redone = _press(s, "redo")
        assert (redone.lines, redone.mb, redone.me, redone.cursor) == (done.lines, done.mb, done.me, done.cursor), redone.mb


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["block_copy", "block_move"])
@pytest.mark.parametrize("between", [("undo",), ("undo", "redo", "undo")], ids=["undo", "undo-redo-undo"])
def test_the_line_an_undo_gives_back_is_still_a_line(tmp_path, command, between):
    """Copy or move it, take that back, do it again."""
    with EditSession(str(tmp_path), CLOSED, filename="t.txt") as s:
        first = _press(s, "file_end", "block_line", "file_start", "down", "home", command)
        assert _press(s, *between).lines == [("H", d) for d in (b"aa", b"bb", b"cc", b"dd")]
        again = _press(s, "file_start", "down", "home", command)
        assert (again.lines, again.mb, again.me) == (first.lines, first.mb, first.me), again.lines


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command,want", [("block_copy", [b"aa", b"dd ", b"bb", b"cc", b"dd "]),
                                          ("block_move", [b"aa", b"dd ", b"bb", b"cc"])])
def test_a_last_line_whose_break_ctrl_t_took_is_a_line_too(tmp_path, command, want):
    with EditSession(str(tmp_path), "aa\nbb\ncc\ndd ee\n", filename="t.txt") as s:
        before = _press(s, "file_end", "home", "right", "right", "right", "delete_word", "block_line")
        assert before.lines[-1] == ("S", b"dd "), before.lines
        w = _press(s, "file_start", "down", "home", command)
        assert w.lines == [("H", line) for line in want], w.lines
        assert _press(s, "undo").lines == before.lines
        assert _press(s, "redo").lines == w.lines


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["block_copy", "block_move"])
@pytest.mark.parametrize("to", [["home"], ["home", "right"]], ids=["line-start", "in-a-line"])
def test_the_markers_go_as_with_any_other_line(tmp_path, command, to):
    """A marker on every line.  The same keys with a line "ee" below the marked one say where each marker is to be."""
    places = []
    for text in (CLOSED + "ee\n", CLOSED):
        with EditSession(str(tmp_path), text, filename="t%d.txt" % len(places)) as s:
            for line in range(4):
                _press(s, "file_start", *(["down"] * line + ["home", "right"]))
                s.send(keymap.keys_for(STYLE, "marker_set", line))
            _press(s, "file_start", "down", "down", "down", "block_line", "up", "up", *to)
            w = _press(s, command)
            done = [w.pt[:4], w.mb, w.me, w.cursor]
            w = _press(s, "undo")
            places.append(done + [w.pt[:4]])
    assert places[0] == places[1], places


# @scenario SC-edit-model-26
def test_a_last_line_moved_above_lines_that_read_the_same_takes_no_step(tmp_path):
    with EditSession(str(tmp_path), "aa\ndd\ndd\n", filename="t.txt") as s:
        before = _press(s, "file_end", "block_line", "up", "home")
        w = _press(s, "block_move")
        assert (w.lines, w.ud, w.save) == (before.lines, before.ud, before.save), (w.lines, w.ud, w.save)
        assert (w.mb, w.me, w.cursor) == ((1, 0), (2, 0), (2, 0)), (w.mb, w.me, w.cursor)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("n", range(1, 13))
@pytest.mark.parametrize("command,point", [("block_copy", "block-copy"), ("block_move", "block-move")])
def test_memory_refused_changes_nothing(tmp_path, command, point, n):
    with EditSession(str(tmp_path), CLOSED, filename="t.txt", env_extra={"XWPE_TEST_FAULT": "%s:%d" % (point, n)}) as s:
        before = _press(s, "file_end", "block_line", "file_start", "down", "home", "right")
        w = _press(s, command)
        if n == 1:
            assert w.lines == before.lines
        if w.lines == before.lines:
            assert (w.ud, w.rd, w.cursor, w.mb, w.me) == (before.ud, before.rd, before.cursor, before.mb, before.me)
        else:
            assert w.ud == before.ud + 1 and _text(w).startswith(b"aa\nbdd\nb\ncc\n"), w.lines


# @scenario SC-edit-model-26
def test_any_other_line_marked_the_same_way_gives_the_same_text(tmp_path):
    """The rule the rows above follow: the line before the last, moved into the same places."""
    with EditSession(str(tmp_path), "aa\nbb\ndd\ncc\n", filename="t.txt") as s:
        w = _press(s, "file_start", "down", "down", "block_line", "up", "home", "right", "block_move")
        assert _text(w) == b"aa\nbdd\nb\ncc\n"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["block_copy", "block_move"])
def test_on_the_marked_line_itself_nothing_happens(tmp_path, command):
    with EditSession(str(tmp_path), CLOSED, filename="t.txt") as s:
        before = _press(s, "file_end", "block_line", "end")
        w = _press(s, command)
        assert (w.lines, w.ud, w.mb, w.me) == (before.lines, before.ud, before.mb, before.me)


# @scenario SC-edit-model-26
def test_letters_marked_one_by_one_to_the_end_of_the_text_stay_letters(tmp_path):
    """Ctrl-K B and Ctrl-K K around "dd": two letters, which go into the line they are copied to."""
    with EditSession(str(tmp_path), CLOSED, filename="t.txt") as s:
        w = _press(s, "file_end", "home", "block_begin", "end", "block_end", "file_start", "down", "home", "block_copy")
        assert _text(w) == b"aa\nddbb\ncc\ndd\n"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command,left", [("edit_copy", b"bb\ncc\n%s\n"), ("edit_cut", b"bb\ncc\n")])
@pytest.mark.parametrize("text", [CLOSED, OPEN, LONG], ids=["ended", "not-ended", "wrapped"])
def test_the_last_line_through_the_clipboard_stays_a_line(tmp_path, text, command, left):
    """Ctrl-Ins or Shift-Del, then Shift-Ins above another line: a line goes in, and a Cut leaves no empty line."""
    line = text.split("\n")[3].encode()
    with EditSession(str(tmp_path), text, filename="t.txt", xwperc="[General]\nMaxColumn : 20\n") as s:
        _press(s, "file_end", "block_line", command, "file_start", "down", "home")
        w = _press(s, "edit_paste")
        assert _text(w) == b"aa\n" + line + b"\n" + left.replace(b"%s", line), _text(w)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("style", [keymap.STYLE_OLD, keymap.STYLE_MODERN], ids=["old", "modern"])
@pytest.mark.parametrize("text", [CLOSED, OPEN, LONG, "aa\n\tdd\n", "dd\n", "dd", "aa\n\ndd\n"],
                         ids=["ended", "not-ended", "wrapped", "a-tab", "the-only-line", "the-only-line-not-ended", "below-an-empty-one"])
def test_the_last_line_cut_and_pasted_on_the_spot_is_back(tmp_path, text, style):
    """The rows are as before, with one Undo step for each key; a second Paste gives the line once more, below."""
    rc = (keymap.xwperc_for(style) or "[General]\n") + "MaxColumn : 20\n"

    def press(s, *names):
        for name in names:
            w = s.send(keymap.keys_for(style, name)).win
        return w

    with EditSession(str(tmp_path), text, filename="t.txt", xwperc=rc) as s:
        before = press(s, "file_end", "block_line")
        cut = press(s, "edit_cut")
        w = press(s, "edit_paste")
        assert (w.lines, w.cursor, w.ud) == (before.lines, before.me, before.ud + 2), (w.lines, w.cursor)
        again = press(s, "edit_paste")
        line = text.rstrip("\n").split("\n")[-1].encode()
        assert _text(again).rstrip(b"\n") == text.encode().rstrip(b"\n") + b"\n" + line
        w = press(s, "undo", "undo")
        assert (w.lines, w.cursor) == (cut.lines, cut.cursor)
        w = press(s, "redo")
        assert (w.lines, w.cursor) == (before.lines, before.me)


# @scenario SC-edit-model-26
def test_letters_cut_at_the_end_of_the_text_are_pasted_as_letters(tmp_path):
    with EditSession(str(tmp_path), CLOSED, filename="t.txt") as s:
        _press(s, "file_end", "home", "block_begin", "end", "block_end", "edit_copy", "file_end")
        assert _text(_press(s, "edit_paste")) == b"aa\nbb\ncc\ndddd\n"


# @scenario SC-edit-model-26
@pytest.mark.parametrize("n", range(1, 13))
def test_a_paste_of_the_last_line_with_no_memory_changes_nothing(tmp_path, n):
    with EditSession(str(tmp_path), CLOSED, filename="t.txt", env_extra={"XWPE_TEST_FAULT": "block-copy:%d" % n}) as s:
        cut = _press(s, "file_end", "block_line", "edit_cut")
        clip = s.last.windows[0].lines
        w = _press(s, "edit_paste")
        assert s.last.windows[0].lines == clip
        if n == 1:
            assert w.lines == cut.lines
        if w.lines == cut.lines:
            assert (w.ud, w.cursor) == (cut.ud, cut.cursor)
        else:
            assert _text(w) == CLOSED.encode() and w.ud == cut.ud + 1


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["block_delete", "edit_cut"])
@pytest.mark.parametrize("text", [CLOSED, OPEN, LONG], ids=["ended", "not-ended", "wrapped"])
def test_the_last_line_deleted_goes_with_its_break(tmp_path, text, command):
    """No empty line stays, one Undo gives the line back marked as it was, with a marker and a breakpoint on it."""
    with EditSession(str(tmp_path), text, filename="t.c", xwperc="[General]\nMaxColumn : 20\n") as s:
        _press(s, "file_end")
        s.send(keymap.BREAKPOINT_KEYS[STYLE])
        s.send(keymap.keys_for(STYLE, "marker_set", 3))
        before = _press(s, "block_line")
        done = _press(s, command)
        assert _text(done) == b"aa\nbb\ncc\n" and done.cursor == done.mb == done.me == (2, 2), (done.lines, done.cursor)
        assert (done.ud, done.brp) == (before.ud + 1, []), (done.ud, done.brp)
        undone = _press(s, "undo")
        assert (undone.lines, undone.mb, undone.me, undone.cursor) == (before.lines, before.mb, before.me, before.me)
        assert (undone.brp, undone.pt) == (before.brp, before.pt), (undone.brp, undone.pt)
        redone = _press(s, "redo")
        assert (redone.lines, redone.cursor, redone.brp) == (done.lines, done.cursor, [])
        assert _text(_press(s, "undo", "file_start", "home", "block_copy")).startswith(text.split("\n")[3].encode() + b"\naa")


# @scenario SC-edit-model-26
@pytest.mark.parametrize("style,between", [
    (style, keys) for style in (keymap.STYLE_OLD, keymap.STYLE_MODERN)
    for keys in (["type"], ["backspace"], ["enter", "backspace"], ["move_line_up", "move_line_down"])
    if style == keymap.STYLE_MODERN or "move_line_up" not in keys])        # Move Line has a key there only
def test_the_last_line_is_still_a_line_after_keys_on_it(tmp_path, style, between):
    """A letter more or less in the marked line, a Return taken back, or the line moved up and down again: the block goes
    along, and Cut takes the line with its break."""
    with EditSession(str(tmp_path), CLOSED, filename="t.c", xwperc=keymap.xwperc_for(style)) as s:
        for name in ["file_end", "block_line"] + between + ["edit_cut"]:
            w = s.send(keymap.keys_for(style, name, b"x" if name == "type" else None)).win
        assert _text(w) == b"aa\nbb\ncc\n", w.lines


# @scenario SC-edit-model-26
def test_the_only_line_deleted_leaves_the_empty_line_a_text_has(tmp_path):
    with EditSession(str(tmp_path), "dd\n", filename="t.txt") as s:
        before = _press(s, "block_line")
        w = _press(s, "block_delete")
        assert [d for _e, d in w.lines] == [b""] and w.cursor == (0, 0)
        w = _press(s, "undo")
        assert (w.lines, w.mb, w.me) == (before.lines, before.mb, before.me)


# @scenario SC-edit-model-26
def test_a_breakpoint_stays_on_the_line_the_last_one_goes_above(tmp_path):
    with EditSession(str(tmp_path), CLOSED, filename="t.c") as s:
        _press(s, "file_start", "down")
        s.send(keymap.BREAKPOINT_KEYS[STYLE])
        w = _press(s, "file_end", "block_line", "file_start", "down", "home", "block_move")
        assert [w.lines[y][1] for y in w.brp] == [b"bb"], w.brp
        w = _press(s, "undo")
        assert [w.lines[y][1] for y in w.brp] == [b"bb"], w.brp
