"""A paste is one step, and Ctrl-U and Ctrl-R give back what the user had.

While a paste streams in, the record of each key joins the paste's first
record.  What the user sees must be what separate records gave: after Ctrl-U
the text, the cursor, the block, the breakpoints and the markers are as they
were before the paste; a Ctrl-R puts the paste back; a second Ctrl-U gives
the same state again.  The rows below are the cases a join once got wrong: a
breakpoint on the row the paste starts at, a block marked before the paste,
a marker at the cursor and a paste whose line breaks come first.
"""
import os

import pytest

pytest.importorskip("pyte")

from edit_model.oracle import EditSession  # noqa: E402

CTRL = lambda c: chr(ord(c.upper()) - 64)  # noqa: E731
DOWN, RIGHT, SHIFT_RIGHT = "\033OB", "\033OC", "\033[1;2C"
START, END = "\033[200~", "\033[201~"
ROWS = "".join("line %d\n" % n for n in range(6))
CASES = {
    "breakpoint at the start of the row": ([DOWN, CTRL("g"), "b"], "\n\n  "),
    "breakpoint at the start, letters": ([DOWN, CTRL("g"), "b"], "ab\ncd"),
    "breakpoint below the paste": ([DOWN, DOWN, CTRL("g"), "b", "\033OA"], "a\nb\nc"),
    "block over lines": ([DOWN, SHIFT_RIGHT, SHIFT_RIGHT], "a\nb"),
    "block over letters": ([DOWN, SHIFT_RIGHT, SHIFT_RIGHT], "ab"),
    "marker at the cursor": ([DOWN, CTRL("k"), "1"], "a\nb"),
    "marker later in the row": ([DOWN, RIGHT, RIGHT, RIGHT, CTRL("k"), "1", "\033OH"], "abc"),
}


def settle(session):
    """Read until the editor has painted what the paste made."""
    while True:
        session.read_quiet(0.03, 0.03)
        if not session.reader.dumps:
            return session.last
        session.last = session.reader.dumps[-1]
        session.reader.dumps.clear()
        session.keys_sent = session.last.seq


def view(win):
    return {"cursor": win.cursor, "brp": list(win.brp), "mb": win.mb, "me": win.me,
            "pt": list(win.pt), "disk": win.disk()}


@pytest.mark.parametrize("case", sorted(CASES))
def test_ctrl_u_and_ctrl_r_of_a_paste_give_back_what_the_user_had(tmp_path, case):
    keys, text = CASES[case]
    with EditSession(str(tmp_path), ROWS) as s:
        for key in keys:
            s.send([key])
        before = view(s.last.win)
        os.write(s.master_fd, (START + text + END).encode())
        settle(s)
        pasted = view(s.last.win)
        states = {}
        for name, key in (("undo", "u"), ("redo", "r"), ("undo2", "u"), ("redo2", "r")):
            s.send([CTRL(key)])
            states[name] = view(s.last.win)
    assert pasted["disk"] != before["disk"], "the paste changed nothing"
    for field in ("cursor", "brp", "mb", "me", "pt", "disk"):
        assert states["undo"][field] == before[field], "Ctrl-U: %s %r, was %r" % (
            field, states["undo"][field], before[field])
        assert states["undo2"][field] == before[field], "second Ctrl-U: %s %r, was %r" % (
            field, states["undo2"][field], before[field])
    for field in ("cursor", "brp", "disk"):
        assert states["redo"][field] == pasted[field], "Ctrl-R: %s %r, pasted %r" % (
            field, states["redo"][field], pasted[field])
    assert states["redo2"] == states["redo"], "the second Ctrl-R differs from the first"
