"""Replace offers Selected Text for every block, also one that ends on the file's first line.

With the block marked, Alt-S in the Replace dialog keeps Change All inside it.  Without the option the key does
nothing and the whole text behind the block is changed too.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import ENTER, EditSession, ctrl  # noqa: E402

TEXT = "aa bb cc dd ee ff\ngg hh ii jj\n"
ALT_A, ALT_N, ALT_P, ALT_S = (keymap.alt(c) for c in "anps")
# Ctrl-K B after "aa ", Ctrl-K K six bytes on: the block is "bb cc ".
BLOCK = ["\x1b[C"] * 3 + [ctrl("k"), "b"] + ["\x1b[C"] * 6 + [ctrl("k"), "k"]
CHANGE_ALL_IN_IT = keymap.REPLACE_PRELUDE + [" ", ALT_N, "-", ALT_S, ALT_P, ALT_A, ENTER]


def test_change_all_stays_inside_a_block_of_the_first_line(tmp_path):
    with EditSession(str(tmp_path), TEXT, filename="t.txt", xwperc="[General]\nMaxColumn : 250\n") as s:
        for k in BLOCK + CHANGE_ALL_IN_IT:
            win = s.send([k]).win
    text = b"".join(d + (b"\n" if e == "H" else b"") for e, d in win.lines)
    assert text == b"aa bb-cc-dd ee ff\ngg hh ii jj\n"
