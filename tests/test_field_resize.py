"""A field keeps what the user typed, and its caret, across a resize.

Whether the first letter replaces a field's whole text ("fresh") is a fact of
the field, kept in the field's own record: set when the user moves to it or the
box opens, cleared by the first key that edits or moves in it.  Drawing the box
again, resizing the screen or a box that came and went over it changes
nothing.  A user who resizes the terminal between two letters used to find the
next letter replacing what he had typed.

Run: tests/.venv/bin/python -m pytest -q tests/test_field_resize.py
"""
import os

import pytest

pytest.importorskip("pyte")

from wpe_driver import ALT, WpeSession  # noqa: E402
from build_config import requires  # noqa: E402

SEED = "\n".join("line %d" % n for n in range(1, 41)) + "\n"
WIDER = (100, 30)
NARROWER = (70, 24)
ESC = "\033"


def _screen(s):
    return "\n".join(s.display(drain=0.3))


def _find(s):
    s.key(ALT.SEARCH, delay=0.4)
    s.key("f", delay=0.8)


def _replace_first(s):
    s.key(ALT.SEARCH, delay=0.4)
    s.key("r", delay=0.8)


def _replace_second(s):
    _replace_first(s)
    s.key("\033n", delay=0.4)                 # Alt-N: the New Text field


def _save_as(s):
    s.key(ALT.FILE, delay=0.4)
    s.key("a", delay=0.9)


def _open(s):
    s.key(ALT.FILE, delay=0.4)
    s.key("o", delay=0.9)


def _file_manager_folder(s):
    _save_as(s)
    s.key("\033d", delay=0.5)                 # Alt-D: the Directory entry


# kind -> (opens the dialog and puts the focus in the field, what is typed
# before and after the resize, what the screen must then hold).
TEXT_KINDS = {
    "find": _find,
    "replace-find": _replace_first,
    "replace-new-text": _replace_second,
    "save-as-name": _save_as,
    "open-name": _open,
}


@pytest.mark.parametrize("size", [WIDER, NARROWER], ids=["wider", "narrower"])
@pytest.mark.parametrize("kind", sorted(TEXT_KINDS))
# @scenario SC-field-resize-01
def test_a_resize_between_two_letters_keeps_the_first(tmp_path, kind, size):
    """Type ab, resize, type cd: the field holds abcd, not cd."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", wait=1.5, cols=80, rows=24) as s:
        TEXT_KINDS[kind](s)
        s.key("ab", delay=0.3)
        s.resize(*size)
        s.key("cd", delay=0.5)
        shown = _screen(s)
        assert "abcd" in shown, "%s:\n%s" % (kind, shown)


# @scenario SC-field-resize-02
def test_a_field_not_yet_touched_stays_fresh_across_a_resize(tmp_path):
    """Find holds the last search; a resize before any key leaves the whole text
    to be replaced by the first letter: x replaces it, it is not appended."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", wait=1.5, cols=80, rows=24) as s:
        _find(s)
        s.key("line", delay=0.3)
        s.key("\r", delay=0.8)                # a search, so Find holds "line"
        _find(s)
        s.resize(*WIDER)
        s.key("x", delay=0.5)
        shown = _screen(s)
        assert "Text to Find:  x" in shown.replace("  ", "  "), shown
        assert "linex" not in shown, shown


# @scenario SC-field-resize-03
def test_the_caret_stays_where_it_was(tmp_path):
    """Type abcd, Left twice, resize, type X: the field holds abXcd."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", wait=1.5, cols=80, rows=24) as s:
        _find(s)
        s.key("abcd", delay=0.3)
        s.key("\033[D", delay=0.2)
        s.key("\033[D", delay=0.2)
        s.resize(*WIDER)
        s.key("X", delay=0.5)
        shown = _screen(s)
        assert "abXcd" in shown, shown


# @scenario SC-field-resize-04
def test_a_number_field_keeps_its_digits(tmp_path):
    """Goto Line: 1, resize, 2: the field holds 12."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", wait=1.5, cols=80, rows=24) as s:
        s.key(ALT.SEARCH, delay=0.4)
        s.key("g", delay=0.8)
        s.key("1", delay=0.3)
        s.resize(*WIDER)
        s.key("2", delay=0.5)
        s.key("\r", delay=0.8)
        # the cursor went to line 12: the status row names it
        assert "12:" in _screen(s), _screen(s)


# @scenario SC-field-resize-05
def test_the_folder_entry_of_the_file_manager_keeps_its_edit(tmp_path):
    """Save As, Alt-D, type ab, resize, type cd: the folder entry shows abcd."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", wait=1.5, cols=80, rows=24) as s:
        _file_manager_folder(s)
        s.key("ab", delay=0.3)
        s.resize(*WIDER)
        s.key("cd", delay=0.5)
        assert "abcd" in _screen(s), _screen(s)


# @scenario SC-field-resize-06
def test_a_field_loses_its_memory_when_the_user_leaves_it(tmp_path):
    """Type ab in Find, Tab away and back (the field is entered again as a
    user's move): it is fresh again, so x replaces ab."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", wait=1.5, cols=80, rows=24) as s:
        _find(s)
        s.key("ab", delay=0.3)
        s.key("\t", delay=0.3)
        s.key("\033t", delay=0.4)             # Alt-T: back to the Text field
        s.key("x", delay=0.4)
        shown = _screen(s)
        assert "Text to Find:  x" in shown, shown
        assert "abx" not in shown, shown


ENV_AI = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli"}


# @scenario SC-field-resize-07
@requires("enable-ai")
def test_the_assistants_advanced_options_field_keeps_its_edit(tmp_path):
    """Options > AI > Advanced: type into Model fallback, resize, type more."""
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 4\n")
    env = dict(ENV_AI)
    env["HOME"] = home
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c", wait=1.5,
                    cols=80, rows=30) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.7)
        s.key("\033a", delay=0.7)
        s.key("\033m", delay=0.4)
        s.key("ab", delay=0.3)
        s.resize(100, 34)
        s.key("cd", delay=0.5)
        assert "abcd" in _screen(s), _screen(s)
