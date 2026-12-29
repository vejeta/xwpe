"""Search sees the line and not the row.

A line longer than Max. Columns is shown in several rows.  What Find, Find again, Find previous, Replace and Change
All find in it, and where they leave the cursor, is what they do in a window that wraps nothing: a match that the wrap
cuts is found whole, and ^, $ and a word edge hold at the ends of the line and of its words, not of its rows.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import CTRL_PGDN, ENTER, EditSession, ctrl  # noqa: E402

NARROW, WIDE = 8, 120
# A word wider than the narrow window: it is cut behind "abcdefgh".
LONG = "abcdefghijkl mnop\nghij\n"
SAME = "aaaaaaaaaaaaaaaaaaaa\n"
ALT_A, ALT_B, ALT_E, ALT_G, ALT_N, ALT_P, ALT_R = (keymap.alt(c) for c in "abegnpr")
FIND = [keymap.alt("s"), "f"]
AGAIN = [keymap.alt("s"), "s"]


def _text(win):
    return b"".join(d + (b"\n" if e == "H" else b"") for e, d in win.lines).decode()


def _place(win):
    """The cursor as the number of bytes of the text in front of it."""
    y, x = win.cursor
    return sum(len(d) + (e == "H") for e, d in win.lines[:y]) + x


def _run(folder, text, width, keys):
    folder.mkdir()
    with EditSession(str(folder), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % width) as s:
        for k in keys:
            win = s.send([k]).win
    return _text(win), _place(win)


def _both(tmp_path, text, keys):
    return _run(tmp_path / "narrow", text, NARROW, keys), _run(tmp_path / "wide", text, WIDE, keys)


def _find(what, *options):
    return FIND + list(what) + list(options) + [ENTER]


def _change_all(what, new, *options):
    return keymap.REPLACE_PRELUDE + list(what) + [ALT_N] + list(new) + [ALT_G] + list(options) + [ALT_P, ALT_A, ENTER]


# (name, text, keys)
CASES = [
    ("find", LONG, _find("ghij")),
    ("find_again", LONG, _find("ghij") + AGAIN),
    ("find_backward", LONG, [CTRL_PGDN] + _find("ghij", ALT_B, ALT_E)),
    ("find_a_word_edge", LONG, _find("\\bij|mn", ALT_R)),
    ("find_a_line_start", LONG, _find("^ijkl|op", ALT_R)),
    ("find_a_line_end", LONG, _find("gh$|op$", ALT_R)),
    ("change_all", LONG, _change_all("ghij", "Q")),
    ("change_all_longer", LONG, _change_all("ghij", "QQQQQQQQQQ")),
    ("change_all_to_nothing", LONG, _change_all("cdefghijk", "")),
    ("change_all_across", LONG, _change_all("h.*m", "Q", ALT_R)),
    ("change_all_of_one_letter_over_three_rows", SAME, _change_all("a*", "Q", ALT_R)),
    ("change_all_asking", LONG, keymap.REPLACE_PRELUDE + list("ghij") + [ALT_N, "Q", ALT_G, ALT_A, "y", "y", ENTER]),
    ("replace_the_one", LONG, keymap.REPLACE_PRELUDE + list("ghij") + [ALT_N, "Q", ALT_G, ALT_P, ENTER, ENTER]),
    ("change_all_undone", LONG, _change_all("ghij", "Q") + [ctrl("u")]),
    ("change_all_redone", LONG, _change_all("ghij", "Q") + [ctrl("u"), ctrl("r")]),
]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text,keys", [c[1:] for c in CASES], ids=[c[0] for c in CASES])
def test_a_search_does_what_it_does_in_a_wide_window(tmp_path, text, keys):
    narrow, wide = _both(tmp_path, text, keys)
    assert narrow == wide


# An empty match at the wrap, searching back and asking: once per place, and the search ends.
@pytest.mark.parametrize("text,what", [("aa cccc dd\n", "x*"), ("ddd dd\n", "d*")], ids=["x", "d"])
def test_asking_backward_ends_and_changes_each_place_once(tmp_path, text, what):
    keys = [CTRL_PGDN] + keymap.REPLACE_PRELUDE + list(what) + [ALT_N, "Z", ALT_B, ALT_R, ALT_A]
    narrow, wide = _both(tmp_path, text, keys + ["y"] * 20 + [ENTER])
    assert narrow == wide
    assert narrow[0] != text, "nothing was changed at all"


@pytest.mark.parametrize("width", [NARROW, WIDE], ids=["wrapped", "one_row"])
def test_selected_text_is_offered_for_a_block_inside_the_first_line(tmp_path, width):
    # Ctrl-K B, Find "two" (the cursor ends behind it), Ctrl-K K: the block is "one two".
    block = [ctrl("k"), "b"] + _find("two") + [ctrl("k"), "k"]
    keys = block + _change_all("o", "0", keymap.alt("s"))
    assert _run(tmp_path / "w", "one two one two\nfoo\n", width, keys)[0] == "0ne tw0 one two\nfoo\n"


def test_the_whole_hit_is_shown_on_both_of_its_rows(tmp_path):
    with EditSession(str(tmp_path), LONG, filename="t.txt", xwperc="[General]\nMaxColumn : 8\n") as s:
        for k in _find("ghij"):
            s.send([k])
        drawn = s.display()
        top = next(i for i, line in enumerate(drawn) if "abcdefgh" in line)
        col = drawn[top].index("abcdefgh")
        plain = s.screen.buffer[top][col]
        shown = "".join(c.data for y in (top, top + 1) for c in (s.screen.buffer[y][col + x] for x in range(8))
                        if (c.fg, c.bg) != (plain.fg, plain.bg))
    assert shown == "ghij"
