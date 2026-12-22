"""A question whose box could not be drawn is Cancel, never Yes.

"Save?", "Overwrite?" and "Replace this occurrence?" are asked in the
editor's one message box.  When no memory is there for the box's background
the box is not drawn at all and its run gives back -1, which the answer
mapping used to read as Yes: a question nobody saw saved and closed a window,
wrote over a file the user only meant to ask about, and replaced the text it
had just found.  Only the Yes button and its key answer Yes now; a box that
was not drawn takes the Cancel every caller of a question already has, so the
text, the window and the other file stay as they were.  A box that only says
something (Ok alone) answers as it always did.

The seam XWPE_TEST_FAULT=message-not-drawn:1 refuses the first message box of
the run, as no memory for its background does.  The sentence of that refusal
("Not Enough Memory") is the row's proof that the question was never drawn.

RED with the old mapping (`ret == WPE_ESC ? WPE_ESC : (ret == AltN ? 'N' : 'Y')`):
the refused question answers 'Y', so t.c holds "Xalpha" after Ctrl-W and the
window is gone, Save As writes "Xalpha" over x.c, and the replace report says
"Replaced 1".

The editor is started as `wpe` (WPE_BIN), the name that keeps the whole
programming layer on.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_question_not_drawn.py
"""
import os

import pytest

pytest.importorskip("pyte")

from wpe_driver import ALT, WpeSession, wait_screen  # noqa: E402

CTRL_W = "\x17"                  # Close the active window
ENTER = "\r"
ALT_N = "\033n"                  # the dialog's next field
ALT_A = "\033a"                  # Change All
ALT_S = "\033s"                  # the File Manager's write
SEED = "alpha\n"
OLD = "old text\n"
EDITED = "Xalpha"                # the one edit, as the window shows it
NO_MEMORY = "Not Enough Memory"  # the sentence a refused box leaves
NOT_REPLACED = "Replaced 0"      # the report of a replace nobody agreed to


def _refused():
    """The run's one fault: the first message box is not drawn."""
    return {"XWPE_TEST_FAULT": "message-not-drawn:1"}


def _blob(s):
    return "\n".join(s.display())


def _read(path):
    with open(path) as fh:
        return fh.read()


def _refused_box(s):
    """Wait for the sentence of the box that was not drawn, then take it away."""
    assert wait_screen(s, NO_MEMORY), \
        "the question was drawn, or its refusal said nothing:\n" + _blob(s)
    s.key(ENTER)


# @scenario SC-unsaved-text-72
def test_a_close_question_not_drawn_keeps_the_text_and_the_window(tmp_path):
    """Ctrl-W with an unsaved edit asks "save?"; the box is refused, so the
    caller's Cancel runs: nothing is written and the window stays open."""
    with WpeSession(str(tmp_path), SEED, env_extra=_refused()) as s:
        s.key("X")
        assert wait_screen(s, EDITED), _blob(s)
        s.key(CTRL_W)
        _refused_box(s)
        assert s.disk() == SEED.encode(), \
            "the question nobody saw answered Yes and saved the file"
        assert wait_screen(s, EDITED), \
            "the window closed on a question nobody answered:\n" + _blob(s)
        assert s.alive()


# @scenario SC-unsaved-text-72
def test_an_overwrite_question_not_drawn_leaves_the_other_file(tmp_path):
    """File > Save As over a file that exists asks first; the box is refused,
    so the other file keeps its text, as it does for No and for Esc."""
    work = str(tmp_path)
    target = os.path.join(work, "x.c")
    with open(target, "w") as fh:
        fh.write(OLD)
    with WpeSession(work, SEED, env_extra=_refused()) as s:
        s.key("X")
        s.menu(ALT.FILE, "a")              # File > Save As: the File Manager
        s.key("x.c", ALT_S)                # the name, then write it
        _refused_box(s)
        assert _read(target) == OLD, \
            "the question nobody saw answered Yes and wrote over the file"
        assert s.alive()


# @scenario SC-unsaved-text-72
def test_a_replace_question_not_drawn_replaces_nothing(tmp_path):
    """Change All with a prompt asks per occurrence through the box that keeps
    the keys typed ahead of it; refused, it replaces nothing and its report
    says so, instead of replacing what it had just found."""
    with WpeSession(str(tmp_path), "a\n", env_extra=_refused()) as s:
        s.menu(ALT.SEARCH, "r")            # Search > Replace
        s.key("a", ALT_N, "b", ALT_A)      # find a, new text b, Change All
        _refused_box(s)
        assert wait_screen(s, NOT_REPLACED), \
            "the report of the replace:\n" + _blob(s)


# @scenario SC-editor-end-22
def test_the_quit_box_not_drawn_is_never_a_yes(tmp_path):
    """Alt-X with three changed files asks one box; refused, nothing is
    written and the editor stays, so neither "Save all and quit" nor "Quit
    without saving" was answered.  The next Alt-X asks again."""
    seeds = (("a.c", "int a;\n", "1"), ("b.c", "int b;\n", "2"),
             ("c.c", "int c;\n", "3"))
    for name, seed, _key in seeds[:2]:
        (tmp_path / name).write_text(seed)
    with WpeSession(str(tmp_path), seeds[2][1], filename="c.c",
                    args=("a.c", "b.c"), env_extra=_refused(), cols=100) as s:
        for number, (_name, _seed, key) in enumerate(seeds, start=1):
            s.key("\033%d" % number)
            s.key(key)
        s.menu(ALT.FILE, "q")
        _refused_box(s)
        assert s.alive(), "the editor ended on a question nobody saw"
        for name, seed, _key in seeds:
            assert _read(str(tmp_path / name)) == seed, \
                "the question nobody saw wrote " + name
        s.menu(ALT.FILE, "q")
        assert wait_screen(s, "Save all and quit"), \
            "the second Alt-X did not ask:\n" + _blob(s)
        s.key("\033")
        assert s.alive()
