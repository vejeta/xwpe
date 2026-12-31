"""A letter typed in a list that begins no name of it is said, not left to wonder about.

A letter typed in the File Manager's lists (the files, the folder tree) jumps to the first name that begins with
the letters.  When no name does, the list stands on the next name or the last, and the bottom row says "No name
here begins with Q" until the next key.  A letter that matches says nothing.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_list_no_name.py
"""
import pytest

from wpe_driver import ALT, WpeSession, wait_screen, wait_until

SEED = "int main(void){return 0;}\n"
TAB = "\t"
DOWN = "\033[B"
SAYS = "No name here begins with"


def _screen(s):
    return "\n".join(s.display())


def _open_save_as(tmp_path, cols=80, rows=24):
    s = WpeSession(str(tmp_path), SEED, filename="t.c", cols=cols, rows=rows, wait=1.5)
    s.__enter__()
    s.menu(ALT.FILE, "a")
    assert wait_screen(s, "Directory:", tmo=10), _screen(s)
    s.key(TAB, delay=0.5)                 # from the name to the list of files
    return s


# @scenario SC-fm-keyrow-02
@pytest.mark.parametrize("size", [(80, 24), (40, 15)], ids=["80x24", "40x15"])
def test_a_letter_that_begins_no_name_is_said_until_the_next_key(tmp_path, size):
    s = _open_save_as(tmp_path, *size)
    try:
        s.key("Q", delay=0.5)
        assert wait_screen(s, SAYS + " Q", tmo=10), _screen(s)
        s.key(DOWN, delay=0.5)
        assert wait_until(s, lambda: SAYS not in _screen(s), 10, what="the words to go with the next key"), _screen(s)
    finally:
        s.__exit__(None, None, None)


ALT_T = "\033t"                       # to the folder tree
MOVES = {"up": "\033[A", "left": "\033[D", "right": "\033[C", "end": "\033[F"}
ENTER = "\r"


# @scenario SC-fm-keyrow-02
@pytest.mark.parametrize("move", list(MOVES))
def test_the_tree_finds_a_name_above_the_selection_before_it_says_none_begins_so(tmp_path, move):
    for name in ("alpha", "beta", "gamma"):
        (tmp_path / name).mkdir()
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=24, wait=1.5) as s:
        s.menu(ALT.FILE, "m")
        assert wait_screen(s, "Directory:", tmo=10), _screen(s)
        s.key(ALT_T, delay=0.5)
        s.key("g", delay=0.5)               # the selection stands on gamma
        s.key(MOVES[move], delay=0.5)       # a key that moves ends the search for "g", also one that only rolls
        s.key("a", delay=0.5)               # alpha is above it
        assert SAYS not in _screen(s), "alpha is there, and the row says none begins with a:\n" + _screen(s)
        s.key(ENTER, delay=0.8)
        # Enter goes into the selected folder: the tree then ends at it, and its two siblings are gone.
        assert wait_until(s, lambda: "alpha" in _screen(s) and "beta" not in _screen(s) and "gamma" not in _screen(s),
                          10, what="the tree to end at alpha"), _screen(s)


# @scenario SC-fm-keyrow-02
def test_a_letter_that_begins_a_name_says_nothing(tmp_path):
    s = _open_save_as(tmp_path)
    try:
        s.key("t", delay=0.8)              # t.c is in the folder
        assert SAYS not in _screen(s), _screen(s)
    finally:
        s.__exit__(None, None, None)
