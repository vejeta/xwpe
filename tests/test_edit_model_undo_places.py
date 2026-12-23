"""Check (a) of the undo-places design, over every kind of key: on wrapped text,
after Undo the text has the bytes, rows and breakpoints of before the step,
after Redo those of after it, whatever the rows the step left (a fresh wrap or
not), and also in a row of two steps undone and redone in turn.

Every kind, the block commands included, keeps the rows it replaced in a record
like the others, so no combination is expected to fail.  The default seeds are
quick; EM_PLACES_SEEDS and EM_PLACES_FIRST widen the walk."""
import os
import random

import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STY = keymap.STYLE_OLD
RC = "[General]\nMaxColumn : 40\nTab : 8\n"
LINES = ["ab", "w" * 85, "aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll mmmm",
         "one two three four five six seven eight nine ten"]
KINDS = {"type": ("type", b"x"), "type blank": ("type", b" "), "wide": ("type", "\u65e5".encode()),
         "enter": ("enter", None), "backspace": ("backspace", None), "delete": ("delete", None),
         "delete word": ("delete_word", None), "delete line": ("delete_line", None),
         "to line end": ("kill_to_eol", None), "tab": ("tab", None),
         "change all": ("replace_all", (b"a", b"zzz")), "block indent": ("block_indent", None),
         "block delete": ("block_delete", None), "cut": ("edit_cut", None), "paste": ("edit_paste", None),
         "block copy": ("block_copy", None), "block move": ("block_move", None)}
# the kinds whose Undo marks the block the user had again, and whose Redo leaves the block the step left
BLOCK_BACK = ("block delete", "cut", "block move", "block copy", "paste")
NEEDS_BLOCK = ("block indent", "block delete", "cut", "paste", "block copy", "block move")
SEEDS = int(os.environ.get("EM_PLACES_SEEDS", "6"))
FIRST = int(os.environ.get("EM_PLACES_FIRST", "0"))


def _send(s, *names):
    keys = []
    for n in names:
        keys += keymap.keys_for(STY, n)
    return s.send(keys).win


def _cuts(row):
    """The byte columns of a row a letter starts at, and its end when the line ends there."""
    out, n = [], 0
    for c in bytes(row[1]).decode():
        out.append(n)
        n += len(c.encode())
    return out + ([n] if row[0] != "S" or not out else [])


def _goto(s, rows, y, x):
    chars = len(bytes(rows[y][1])[:x].decode())
    return _send(s, "file_start", *(["down"] * y + ["home"] + ["right"] * chars))


def _state(s):
    """What Undo and Redo must give back: the file written, the rows, the margin."""
    _send(s, "save")
    _send(s, "left")
    win = s.last.win
    return (s.disk(), [(r[0], bytes(r[1])) for r in win.lines], sorted(win.brp))


def _text(rng):
    return "\n".join(rng.choice(LINES) for _ in range(3)) + "\n"


def _breakpoints(s, rng, rows):
    for y in sorted(rng.sample(range(len(rows)), min(2, len(rows)))):
        _send(s, "file_start", *(["down"] * y), "toggle_breakpoint")


def _step(s, rng, rows, name):
    """Make one step of kind @name at a random place, a block marked first for the block kinds."""
    act, arg = KINDS[name]
    spots = [(y, x) for y in range(len(rows)) for x in _cuts(rows[y])]
    a, b = sorted(rng.sample(spots, 2))
    t = rng.choice(spots)
    if name in NEEDS_BLOCK:
        _goto(s, rows, *a)
        _send(s, "block_begin")
        _goto(s, rows, *b)
        _send(s, "block_end")
        if name == "paste":
            _send(s, "edit_copy")
    _goto(s, rows, *t)
    marked = (s.last.win.mb, s.last.win.me)
    s.send(keymap.keys_for(STY, act, arg) if arg is not None else keymap.keys_for(STY, act))
    if s.last.ctx == "message":
        s.send(["\r"])
    return marked


def _one(seed, name):
    return pytest.param(seed, name, id="%d-%s" % (seed, name))


# combinations kept apart from the default seeds, each a cause that was cured: 48 "delete word"
# joins the next line to a wrapped line and its breakpoint stood on the row that goes on
CURED = [(48, "delete word")]


# @scenario SC-edit-model-27
@pytest.mark.parametrize("seed,name", [_one(s, n) for s in range(FIRST, FIRST + SEEDS) for n in KINDS]
                         + [_one(s, n) for s, n in CURED if s >= FIRST + SEEDS or s < FIRST])
def test_undo_and_redo_of_one_step_give_back_bytes_rows_and_margin(tmp_path, seed, name):
    rng = random.Random(seed * 101 + sorted(KINDS).index(name))
    with EditSession(str(tmp_path), _text(rng), filename="t.c", xwperc=RC) as s:
        rows = list(s.last.win.lines)
        _breakpoints(s, rng, rows)
        before = _state(s)
        marked = _step(s, rng, rows, name)
        left = (s.last.win.mb, s.last.win.me)
        assert {k for k, _n in s.last.win.recs_ud} <= {"R"}, \
            "%s made a record that is not one of rows: %s" % (name, s.last.win.recs_ud)
        after = _state(s)
        if after == before:
            return                  # the step changed nothing: there is nothing to undo
        undos = 3 if name == "type" else 1
        for _ in range(undos):
            _send(s, "undo")
        assert _state(s) == before, "after Undo of %s" % name
        if name in BLOCK_BACK:
            assert (s.last.win.mb, s.last.win.me) == marked, "the block after Undo of %s" % name
        for _ in range(undos):
            _send(s, "redo")
        assert _state(s) == after, "after Redo of %s" % name
        if name in BLOCK_BACK:
            assert (s.last.win.mb, s.last.win.me) == left, "the block after Redo of %s" % name


# @scenario SC-edit-model-27
@pytest.mark.parametrize("seed", range(FIRST, FIRST + 3 * SEEDS))
def test_undo_and_redo_of_two_steps_in_turn_give_back_each_state(tmp_path, seed):
    """Two steps of random kinds (block kinds included), then Undo twice and Redo twice."""
    rng = random.Random(seed)
    kinds = [rng.choice(sorted(KINDS)) for _ in range(2)]
    with EditSession(str(tmp_path), _text(rng), filename="t.c", xwperc=RC) as s:
        _breakpoints(s, rng, list(s.last.win.lines))
        states = [_state(s)]
        for name in kinds:
            _step(s, rng, list(s.last.win.lines), name)
            states.append(_state(s))
        if len({str(x) for x in states}) < 3 or "type" in kinds:
            return                  # a step changed nothing, or typing takes several Undos
        for want in (states[1], states[0]):
            _send(s, "undo")
            assert _state(s) == want, "Undo of %s" % kinds
        for want in (states[1], states[2]):
            _send(s, "redo")
            assert _state(s) == want, "Redo of %s" % kinds


# @scenario SC-edit-model-27
@pytest.mark.parametrize("act", ["block_delete", "edit_cut"])
def test_a_delete_over_a_line_break_only_gives_both_lines_back(tmp_path, act):
    """Max. Columns 12, the rows "abcd efghi" and "jklmnop qr": the block is the
    line break alone, from the end of the first line to the start of the second.
    Delete Block or Cut joins them, Ctrl-U gives the two lines back, Ctrl-R joins
    them again."""
    rc = "[General]\nMaxColumn : 12\nTab : 8\n"
    with EditSession(str(tmp_path), "abcd efghi\njklmnop qr\n", filename="t.c", xwperc=rc) as s:
        before = _state(s)
        _send(s, "file_start", *(["right"] * 10), "block_begin", "down", "home", "block_end")
        _send(s, act)
        after = _state(s)
        assert after[0] == b"abcd efghijklmnop qr\n", after[0]
        _send(s, "undo")
        assert _state(s) == before
        _send(s, "redo")
        assert _state(s) == after


# @scenario SC-edit-model-26
def test_a_copy_through_a_wrapped_line_keeps_the_breakpoint_of_the_line_it_lands_on(tmp_path):
    """Max. Columns 10, two empty lines, two lines of two rows each, a breakpoint on
    each line: the block from the middle of the first wrapped line to the end of
    the first row of the second is copied to the start of the first empty line.
    That line is now joined to the end of the copy, and it, the other empty
    line and the two wrapped lines keep their breakpoints."""
    rc = "[General]\nMaxColumn : 10\nTab : 8\n"
    text = "\n\n" + "A" * 20 + "\n" + "B" * 20 + "\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        _send(s, "file_start", "toggle_breakpoint", "down", "toggle_breakpoint", "down", "toggle_breakpoint")
        _send(s, "down", "down", "toggle_breakpoint")
        assert sorted(s.last.win.brp) == [0, 1, 2, 4], s.last.win.brp
        _send(s, "file_start", "down", "down", *(["right"] * 5), "block_begin", "down", "down",
              *(["right"] * 4), "block_end")
        _send(s, "file_start", "block_copy")
        assert sorted(s.last.win.brp) == [2, 3, 4, 6], "the margin after the copy: %s" % sorted(s.last.win.brp)
        _send(s, "undo")
        assert sorted(s.last.win.brp) == [0, 1, 2, 4]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("again", ["undo", "undo_redo"])
def test_a_breakpoint_taken_off_after_a_copy_stays_off_through_undo_and_redo(tmp_path, again):
    """Max. Columns 20, a line of 50 letters, "line b" to "line e", a breakpoint on
    each line: a block from the wrapped line to the start of "line c" is copied to
    the start of "line d".  The user takes the breakpoint of "line d" off; Ctrl-U
    and Ctrl-R leave it off, as every other key does."""
    rc = "[General]\nMaxColumn : 20\nTab : 8\n"
    text = "A" * 50 + "\nline b\nline c\nline d\nline e\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        _send(s, "file_start", "toggle_breakpoint", "down", "down", "down", "toggle_breakpoint")
        for _ in range(3):
            _send(s, "down", "toggle_breakpoint")
        assert sorted(s.last.win.brp) == [0, 3, 4, 5, 6], s.last.win.brp
        _send(s, "file_start", *(["right"] * 5), "block_begin", "down", "down", "down", "down", "home", "block_end")
        _send(s, "file_start", "down", "down", "down", "down", "down", "block_copy")
        rows = s.last.win.lines
        line_d = [i for i, r in enumerate(rows) if r[1] == b"line d"][0]
        assert line_d in s.last.win.brp, "the breakpoint of line d after the copy: %s" % sorted(s.last.win.brp)
        _send(s, "file_start", *(["down"] * line_d), "toggle_breakpoint")
        assert line_d not in s.last.win.brp
        _send(s, "undo")
        rows = s.last.win.lines
        line_d = [i for i, r in enumerate(rows) if r[1] == b"line d"][0]
        assert line_d not in s.last.win.brp, "Ctrl-U gave back a breakpoint the user took off: %s" % sorted(s.last.win.brp)
        if again == "undo_redo":
            _send(s, "redo")
            rows = s.last.win.lines
            line_d = [i for i, r in enumerate(rows) if r[1] == b"line d"][0]
            assert line_d not in s.last.win.brp, "Ctrl-R gave back a breakpoint the user took off: %s" % sorted(s.last.win.brp)


# @scenario SC-edit-model-26
def test_a_breakpoint_taken_off_after_the_undo_of_a_copy_stays_off_through_redo(tmp_path):
    """The same text and copy as above: Ctrl-U, then the breakpoint of "line d" is
    taken off, then Ctrl-R, Ctrl-U and Ctrl-R again: it stays off."""
    rc = "[General]\nMaxColumn : 20\nTab : 8\n"
    text = "A" * 50 + "\nline b\nline c\nline d\nline e\n"

    def line_d(s):
        return [i for i, r in enumerate(s.last.win.lines) if r[1] == b"line d"][0]

    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        _send(s, "file_start", "toggle_breakpoint", "down", "down", "down", "toggle_breakpoint")
        for _ in range(3):
            _send(s, "down", "toggle_breakpoint")
        _send(s, "file_start", *(["right"] * 5), "block_begin", "down", "down", "down", "down", "home", "block_end")
        _send(s, "file_start", "down", "down", "down", "down", "down", "block_copy")
        _send(s, "undo")
        _send(s, "file_start", *(["down"] * line_d(s)), "toggle_breakpoint")
        assert line_d(s) not in s.last.win.brp
        for act in ("redo", "undo", "redo"):
            _send(s, act)
            assert line_d(s) not in s.last.win.brp, "%s gave back a breakpoint the user took off: %s" % (
                act, sorted(s.last.win.brp))


# @scenario SC-edit-model-26
def test_a_move_of_the_first_line_leaves_the_line_that_becomes_first_its_breakpoint(tmp_path):
    """Max. Columns 10, a line of 15 letters (two rows), "line b", "line c", "tail",
    a breakpoint on each line: the first line is moved to the start of "tail".
    "line b" is now the first row of the file, and it keeps its breakpoint."""
    rc = "[General]\nMaxColumn : 10\nTab : 8\n"
    text = "A" * 15 + "\nline b\nline c\ntail\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        _send(s, "file_start", "toggle_breakpoint", "down", "down", "toggle_breakpoint")
        _send(s, "down", "toggle_breakpoint", "down", "toggle_breakpoint")
        assert sorted(s.last.win.brp) == [0, 2, 3, 4], s.last.win.brp
        _send(s, "file_start", "block_begin", "down", "down", "block_end", "down", "down", "block_move")
        assert [r[1] for r in s.last.win.lines[:2]] == [b"line b", b"line c"]
        assert sorted(s.last.win.brp) == [0, 1, 2, 4], "the margin after the move: %s" % sorted(s.last.win.brp)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("act", ["edit_cut", "block_delete"])
def test_a_cut_through_a_wrapped_line_keeps_the_breakpoints_of_the_lines_below(tmp_path, act):
    """Max. Columns 20, "line b", a line of 50 letters (three rows), "line b",
    "line c", "line d", "line e", a breakpoint on each line: the wrapped line is
    cut whole, and the lines below keep their own breakpoints, one row up each."""
    rc = "[General]\nMaxColumn : 20\nTab : 8\n"
    text = "line b\n" + "A" * 50 + "\nline b\nline c\nline d\nline e\n"
    with EditSession(str(tmp_path), text, filename="t.c", xwperc=rc) as s:
        _send(s, "file_start", "toggle_breakpoint", "down", "toggle_breakpoint")
        _send(s, "down", "down", "down", "toggle_breakpoint")
        for _ in range(3):
            _send(s, "down", "toggle_breakpoint")
        assert sorted(s.last.win.brp) == [0, 1, 4, 5, 6, 7], s.last.win.brp
        _send(s, "file_start", "down", "block_begin", "down", "down", "down", "block_end")
        _send(s, act)
        assert [r[1] for r in s.last.win.lines[:2]] == [b"line b", b"line b"]
        assert sorted(s.last.win.brp) == [0, 1, 2, 3, 4], "the margin after the cut: %s" % sorted(s.last.win.brp)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("down", [True, False])
def test_a_moved_line_takes_its_breakpoint_along_and_undo_gives_the_margin_back(tmp_path, down):
    """Eight lines, a breakpoint on lines 1 to 5, lines 1 to 3 marked and moved
    to before line 6 (or, the other way, lines 4 and 5 to before line 1): every
    moved line keeps its breakpoint at its new place, the lines it passed keep
    theirs, and Ctrl-U and Ctrl-R give the margins back."""
    text = "".join("line %d;\n" % n for n in range(8))
    with EditSession(str(tmp_path), text, filename="t.c") as s:
        _send(s, "file_start", "down")
        for _ in range(5):
            _send(s, "toggle_breakpoint", "down")
        before = sorted(s.last.win.brp)
        assert before == [1, 2, 3, 4, 5]
        if down:                   # lines 1 to 3, dropped before line 6
            _send(s, "file_start", "down", "block_begin", "down", "down", "down", "block_end")
            _send(s, "file_start", *(["down"] * 6))
            want = [1, 2, 3, 4, 5]
        else:                      # lines 4 and 5, dropped before line 1
            _send(s, "file_start", *(["down"] * 4), "block_begin", "down", "down", "block_end")
            _send(s, "file_start", "down")
            want = [1, 2, 3, 4, 5]
        _send(s, "block_move")
        moved = s.last.win
        assert sorted(moved.brp) == want, "the margin after the move: %s" % sorted(moved.brp)
        assert moved.lines[3 if down else 1][1] == (b"line 1;" if down else b"line 4;")
        _send(s, "undo")
        assert sorted(s.last.win.brp) == before
        _send(s, "redo")
        assert sorted(s.last.win.brp) == want
