"""Check (a) of the undo-places design, over every kind of key: on wrapped text,
after Undo the text has the bytes, rows and breakpoints of before the step,
after Redo those of after it, whatever the rows the step left (a fresh wrap or
not), and also in a row of two steps undone and redone in turn.

The block kinds (copy, move, delete, cut, paste) are replayed by their own
records today and are red here until the passes of the design make them rows
records; they are marked, not hidden."""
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
NEEDS_BLOCK = ("block indent", "block delete", "cut", "paste", "block copy", "block move")
# replayed by their own records today: red until passes 2 to 4 of DESIGN-undo-places
BLOCK_RECORDS = ("block delete", "cut", "paste", "block copy", "block move")
SEEDS = int(os.environ.get("EM_PLACES_SEEDS", "4"))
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
    s.send(keymap.keys_for(STY, act, arg) if arg is not None else keymap.keys_for(STY, act))
    if s.last.ctx == "message":
        s.send(["\r"])


def _marks(name):
    return pytest.param(name, marks=pytest.mark.xfail(reason="block record, passes 2 to 4", strict=False)) \
        if name in BLOCK_RECORDS else name


# @scenario SC-edit-model-27
@pytest.mark.parametrize("name", [_marks(n) for n in KINDS])
@pytest.mark.parametrize("seed", range(FIRST, FIRST + SEEDS))
def test_undo_and_redo_of_one_step_give_back_bytes_rows_and_margin(tmp_path, name, seed):
    rng = random.Random(seed * 101 + sorted(KINDS).index(name))
    with EditSession(str(tmp_path), _text(rng), filename="t.c", xwperc=RC) as s:
        rows = list(s.last.win.lines)
        _breakpoints(s, rng, rows)
        before = _state(s)
        _step(s, rng, rows, name)
        after = _state(s)
        if after == before:
            pytest.skip("the step changed nothing")
        undos = 3 if name == "type" else 1
        for _ in range(undos):
            _send(s, "undo")
        assert _state(s) == before, "after Undo of %s" % name
        for _ in range(undos):
            _send(s, "redo")
        assert _state(s) == after, "after Redo of %s" % name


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
            pytest.skip("a step changed nothing, or typing takes several Undos")
        blocks = [n for n in kinds if n in BLOCK_RECORDS]
        for want in (states[1], states[0]):
            _send(s, "undo")
            got = _state(s)
            if got != want and blocks:
                pytest.xfail("block record, passes 2 to 4")
            assert got == want, "Undo of %s" % kinds
        for want in (states[1], states[2]):
            _send(s, "redo")
            got = _state(s)
            if got != want and blocks:
                pytest.xfail("block record, passes 2 to 4")
            assert got == want, "Redo of %s" % kinds
