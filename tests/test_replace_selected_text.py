"""Replace offers Selected Text for every block, also one that ends on the file's first line.

With the block marked, Alt-S in the Replace dialog keeps Change All inside it.  Without the option the key does
nothing and the whole text behind the block is changed too.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import ENTER, EditSession, ctrl  # noqa: E402

TEXT = "aa bb cc dd ee ff\ngg hh ii jj\n"
ALT_A, ALT_G, ALT_N, ALT_P, ALT_S = (keymap.alt(c) for c in "agnps")
# Ctrl-K B after "aa ", Ctrl-K K six bytes on: the block is "bb cc ".
BLOCK = ["\x1b[C"] * 3 + [ctrl("k"), "b"] + ["\x1b[C"] * 6 + [ctrl("k"), "k"]
CHANGE_ALL_IN_IT = keymap.REPLACE_PRELUDE + [" ", ALT_N, "-", ALT_S, ALT_P, ALT_A, ENTER]


def _after(folder, keys, text=TEXT, options=""):
    """The text and the screen after @keys."""
    folder.mkdir(exist_ok=True)
    xwperc = "[General]\n%sMaxColumn : 250\n" % options
    with EditSession(str(folder), text, filename="t.txt", xwperc=xwperc) as s:
        for k in keys:
            win = s.send([k]).win
        shown = "\n".join(s.display())
    return b"".join(d + (b"\n" if e == "H" else b"") for e, d in win.lines), shown


def test_change_all_stays_inside_a_block_of_the_first_line(tmp_path):
    assert _after(tmp_path, BLOCK + CHANGE_ALL_IN_IT)[0] == b"aa bb-cc-dd ee ff\ngg hh ii jj\n"


# Alt-S with no block, or with one that holds nothing: nothing is selected, so nothing may change.
@pytest.mark.parametrize("block", [
    [],
    [ctrl("k"), "b", ctrl("k"), "k"],
    ["\x1b[B", ctrl("k"), "b", ctrl("k"), "k"],
], ids=["no-block", "empty-on-the-first-line", "empty-below-it"])
def test_selected_text_with_nothing_marked_changes_nothing_and_says_so(tmp_path, block):
    text = "aa bb cc dd ee ff\ngg hh ii jj\nkk ll\n"
    after, shown = _after(tmp_path, block + CHANGE_ALL_IN_IT[:-1], text)
    assert after == text.encode()
    assert "Nothing is marked" in shown


def test_find_in_selected_text_with_nothing_marked_says_so(tmp_path):
    keys = [keymap.alt("s"), "f", "c", "c", ALT_S, ENTER]
    assert "Nothing is marked" in _after(tmp_path / "said", keys)[1]
    assert _after(tmp_path / "moved", keys + ["Z"])[0] == ("Z" + TEXT).encode()   # the cursor stayed where it was


SHIFT_F3 = "\x1b[1;2R"
MODERN = "Options2 : 25\nKeysNotice : 1\n"      # Shift-F3 is a key of the Modern style alone
FIND_ZZ_IN_SELECTED = [keymap.alt("s"), "f", "z", "z", ALT_S, ENTER]
REPLACE_ZZ_IN_SELECTED = keymap.REPLACE_PRELUDE + ["z", "z", ALT_N, "-", ALT_S, ALT_P, ALT_A]


# The search that is repeated keeps Selected Text, so with no block it has nowhere to look either.
@pytest.mark.parametrize("first", [FIND_ZZ_IN_SELECTED, REPLACE_ZZ_IN_SELECTED], ids=["find", "replace"])
@pytest.mark.parametrize("options,again", [("", ctrl("l")), (MODERN, SHIFT_F3)], ids=["next", "previous"])
def test_search_again_in_selected_text_with_nothing_marked_says_so(tmp_path, first, options, again):
    text = "aa zz one\nbb zz two\ncc\n"
    keys = ["\x1b[B", "\x1b[B"] + first + [again]     # from the last line, so both directions have a hit to reach
    assert "Nothing is marked" in _after(tmp_path / "said", keys, text, options)[1]
    assert _after(tmp_path / "moved", keys + ["Z"], text, options)[0] == b"aa zz one\nbb zz two\nZcc\n"


def test_replace_whose_replacement_empties_the_block_ends_quietly(tmp_path):
    # the whole block is the one hit and it is replaced by nothing
    block = ["\x1b[C"] * 3 + [ctrl("k"), "b"] + ["\x1b[C"] * 2 + [ctrl("k"), "k"]
    keys = block + keymap.REPLACE_PRELUDE + ["z", "z", ALT_S, ALT_P, ALT_A]
    after, shown = _after(tmp_path, keys, "aa zz one\n")
    assert after == b"aa  one\n"
    assert "Nothing is marked" not in shown and "Replaced 1" in shown


def test_the_next_replace_opens_with_the_scope_the_last_one_had(tmp_path):
    # The blanks left are all outside the block, so a second Change All in it finds none.
    again = keymap.REPLACE_PRELUDE + [" ", ALT_N, "+", ALT_P, ALT_A, ENTER]
    assert _after(tmp_path, BLOCK + CHANGE_ALL_IN_IT + again)[0] == b"aa bb-cc-dd ee ff\ngg hh ii jj\n"


def test_global_replace_is_still_chosen_in_the_next_dialog(tmp_path):
    def row(shown):
        return next(line for line in shown.splitlines() if "Global Replace" in line)

    pick = keymap.REPLACE_PRELUDE + [" ", ALT_N, "-", ALT_G, ALT_P]
    chosen = row(_after(tmp_path / "a", pick)[1])
    again = _after(tmp_path / "b", pick + [ALT_A, ENTER] + keymap.REPLACE_PRELUDE)[1]
    assert row(again) == chosen
