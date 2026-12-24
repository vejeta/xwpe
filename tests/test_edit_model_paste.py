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


# A walk of keys and pastes in the modern keys with Max. Columns 20 and a text with wide letters: at its last
# paste the change's rows were counted too small and the editor threw away every earlier Undo step.
WALK_SEED = ("int main(void)\n{\n\tint \u00e9t\u00e9 = 1;  // one two three four five six\n"
             "\n\n  if (a) {\n    call(a, b);\n  }\n\n  return 0;\n}\nlast words here")
WALK_RC = "[General]\nOptions2 : 153\nKeysNotice : 1\nMaxColumn : 20\n"
WALK_UNDO = CTRL("z")
WALK_TURNS = [
    (["\033OC", "\033OH"], "bc \u00e9one two three \u00e9\U0001f600a\u4e2d\u6587\r\nword \r\n  a"),
    (["x"], "x" * 25 + "\u00e9\n\none two three   bc \u4e2d\u6587\u00e9"),
    (["\033[1;2C", "\033[1;2B"], "\r\n\r\n\n\U0001f600\t"),
    (["\033[2~"], "}\nbc \U0001f600  "),
    (["\033OA"], "}\nbc   \r\n}\na\r\n\U0001f600\u00e9"),
    (["\033[3~"], "\n\nbc \n\n\na{\n\n\u00e9\u00e9"),
    (["\033[20~", "\u00e9", "\033OA", "\033[1;2D"], "\r\n\n\nword \r\n\u00e9\u00e9\t{  "),
    (["\x7f", "\033[20~", "\033OB"], "{\u00e9\n\r\n\u00e9\t\n"),
    (["\033OF", "\033[1;3A", "\033[20~", "\033OB"],
     "\none two three \u00e9{  }\n\r\n" + "x" * 50 + "\n\n\u00e9word "),
    (["\033[1;2C", "x", "\033OH", "\033OB", "\033[3~"], "\t\r\nword \u4e2d\u6587word \U0001f600abc }\n"),
    (["\033OB", CTRL("k") + "1", "\t", "\033[1;2D", "\t"], "\nword a\n\r\nbc \t\n\n\n"),
]


def test_a_paste_with_a_wide_letter_in_a_wrapped_text_keeps_the_undo_history(tmp_path):
    """Every paste of the walk is one more step in the Undo list, and the editor says no change was too big
    for its record: the steps taken before a paste are still there after it."""
    with EditSession(str(tmp_path), WALK_SEED, xwperc=WALK_RC) as s:
        for keys, text in WALK_TURNS:
            for key in keys:
                s.send([key[0], key[1]] if key.startswith("\x0b") else [key])
            before = s.last.win.ud
            os.write(s.master_fd, (START + text + END).encode())
            settle(s)
            assert s.last.win.ud >= before, "the paste of %r threw the Undo steps away (%d before)" % (text, before)
        with open(s.trace_path, "rb") as fh:
            overruns = [x for x in fh.read().decode("utf-8", "replace").splitlines() if "span overrun" in x]
        assert not overruns, "a change was counted too small: %r" % overruns
        for _ in range(3):
            s.send([WALK_UNDO])
        assert s.last.win.ud < before, "Ctrl-Z took no step back"
