"""The File Manager's two questions that can cost a file: Replace it? and Remove File:.

The box says "Enter Choose  Tab Next  Esc Cancel" on the bottom row, with Yes, No and Cancel in it.  A wrong key
here costs a file, so each is held at 80 and at 40 columns: Enter takes the button that is chosen (Yes, which is
what the box shows), Tab then Enter takes No, Esc cancels, and a letter the box does not know decides nothing and
leaves the question where it was.  After a No and after an Esc the file under the name is whole.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_file_manager_questions.py
"""
import os

import pytest

from test_file_manager_copy import (ALT_R, DEFAULT, ESC, PROMPT_ASK_REMOVE, TAB, CR, _copy, _open_files_panel, _read,
                                    _seed, _typed, _wastebasket)
from wpe_driver import WpeSession, wait_until

ROWS = {80: 24, 40: 24, 30: 10}        # the smallest screen is low as well
WIDTHS = sorted(ROWS)
REPLACE = "Replace it?"
REMOVE = "Remove File:"
ORIGINAL, SOURCE = "ORIGINAL\n", "SOURCE\n"


def _screen(s):
    return "\n".join(s.display())


def _session(wd, cols):
    return WpeSession(wd, "int main;\n", cols=cols, rows=ROWS[cols], wait=1.5)


def _asked(s, words):
    assert wait_until(s, lambda: words in _screen(s), 10, what=words), _screen(s)


def _gone(s, words):
    assert wait_until(s, lambda: words not in _screen(s), 10, what="%s to go" % words), _screen(s)


def _replace_question(tmp_path, cols):
    wd = str(tmp_path)
    _seed(wd, DEFAULT, {"src.txt": SOURCE, "dst.txt": ORIGINAL})
    return wd, _session(wd, cols)


def _remove_question(tmp_path, cols):
    wd = str(tmp_path)
    _seed(wd, PROMPT_ASK_REMOVE, {"dst.txt": ORIGINAL})
    return wd, _session(wd, cols)


def _ask_remove(s):
    _open_files_panel(s)
    _typed(s, "dst.txt")
    s.key(ALT_R)
    _asked(s, REMOVE)


# @scenario SC-unsaved-text-77
@pytest.mark.parametrize("cols", WIDTHS)
def test_replace_enter_takes_yes_and_keeps_the_old_file_in_the_wastebasket(tmp_path, cols):
    wd, session = _replace_question(tmp_path, cols)
    with session as s:
        _copy(s, "src.txt", "dst.txt")
        _asked(s, REPLACE)
        s.key(CR)
        _gone(s, REPLACE)
        assert wait_until(s, lambda: _read(os.path.join(wd, "dst.txt")) == SOURCE, 10, what="the copy in place")
        assert _read(os.path.join(_wastebasket(wd), "dst.txt")) == ORIGINAL


# @scenario SC-unsaved-text-77
@pytest.mark.parametrize("how", ["esc", "tab-enter"])
@pytest.mark.parametrize("cols", WIDTHS)
def test_replace_esc_and_no_leave_the_file_whole(tmp_path, cols, how):
    wd, session = _replace_question(tmp_path, cols)
    with session as s:
        _copy(s, "src.txt", "dst.txt")
        _asked(s, REPLACE)
        s.key(ESC if how == "esc" else TAB + CR)
        _gone(s, REPLACE)
        assert _read(os.path.join(wd, "dst.txt")) == ORIGINAL
        assert _read(os.path.join(wd, "src.txt")) == SOURCE
        assert not os.path.exists(_wastebasket(wd)) or os.listdir(_wastebasket(wd)) == []
        assert [n for n in os.listdir(wd) if "xwpe-copy" in n] == []


# @scenario SC-unsaved-text-77
@pytest.mark.parametrize("letter", ["q", " ", "x"])
@pytest.mark.parametrize("cols", WIDTHS)
def test_replace_a_stray_letter_decides_nothing(tmp_path, cols, letter):
    wd, session = _replace_question(tmp_path, cols)
    with session as s:
        _copy(s, "src.txt", "dst.txt")
        _asked(s, REPLACE)
        s.key(letter)
        _asked(s, REPLACE)                             # still there, nothing was decided
        assert _read(os.path.join(wd, "dst.txt")) == ORIGINAL
        s.key(ESC)
        _gone(s, REPLACE)
        assert _read(os.path.join(wd, "dst.txt")) == ORIGINAL


# @scenario SC-unsaved-text-77
@pytest.mark.parametrize("cols", WIDTHS)
def test_remove_enter_takes_yes(tmp_path, cols):
    wd, session = _remove_question(tmp_path, cols)
    with session as s:
        _ask_remove(s)
        s.key(CR)
        _gone(s, REMOVE)
        assert wait_until(s, lambda: not os.path.exists(os.path.join(wd, "dst.txt")), 10, what="the file to go")


# @scenario SC-unsaved-text-77
@pytest.mark.parametrize("how", ["esc", "tab-enter"])
@pytest.mark.parametrize("cols", WIDTHS)
def test_remove_esc_and_no_leave_the_file_whole(tmp_path, cols, how):
    wd, session = _remove_question(tmp_path, cols)
    with session as s:
        _ask_remove(s)
        s.key(ESC if how == "esc" else TAB + CR)
        _gone(s, REMOVE)
        assert _read(os.path.join(wd, "dst.txt")) == ORIGINAL


# @scenario SC-unsaved-text-77
@pytest.mark.parametrize("letter", ["q", " ", "x"])
@pytest.mark.parametrize("cols", WIDTHS)
def test_remove_a_stray_letter_decides_nothing(tmp_path, cols, letter):
    wd, session = _remove_question(tmp_path, cols)
    with session as s:
        _ask_remove(s)
        s.key(letter)
        _asked(s, REMOVE)
        assert _read(os.path.join(wd, "dst.txt")) == ORIGINAL
        s.key(ESC)
        _gone(s, REMOVE)
        assert _read(os.path.join(wd, "dst.txt")) == ORIGINAL
