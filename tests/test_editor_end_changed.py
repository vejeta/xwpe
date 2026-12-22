"""A window never writes over text it has not seen; a rescue copy never
replaces another rescue copy.

A window knows the state of the file it last read or wrote: its identity, its
size and modification time, and how many writes of the editor's own that file
had.  When the file is not that any more (another window of the editor wrote
it, or another program, or it was not there and now is) the window has not
seen the text it would replace, and a Save asks the question the editor asks
for a file replaced on disk, with No as the default.  A save for many
(Save all and quit, File > Save All) asks nothing file by file: it writes the
others and says which file was left and why.  A window whose text is the
file's byte for byte is saved, there is nothing to lose.

The emergency save after SIGTERM gives each window its own .ESV: the second
window of one name gets NAME.2.ESV, the third NAME.3.ESV.

Run: tests/.venv/bin/python -m pytest -q tests/test_editor_end_changed.py
"""
import os
import signal

import pytest

pytest.importorskip("pyte")

from test_editor_end import (ALT_WINDOW, EDITOR_END_S, SAVE_ALL,  # noqa: E402
                             SETTLED_S, _asks, _blob, _quit_box)
from test_signal_save import wait_for_exit  # noqa: E402
from wpe_driver import ALT, WpeSession, wait_until  # noqa: E402

TRACE = "ui.trace"
CHANGED_SAYS = "changed since this window read it"
QUESTION = "Write anyway?"
F2 = "\033OQ"
ENTER = "\r"
EXIT_DEADLINE_S = 10
# One file that is not there yet, under three paths (d is a link to the folder).
THREE_PATHS = ("n.c", "sub/../n.c", "d/n.c")


def _session(tmp_path, seed, filename, args=()):
    """A session on @filename with @args opened before it, and the trace."""
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE)}
    return WpeSession(str(tmp_path), seed, filename=filename, args=args,
                      wait=1.5, env_extra=extra, cols=100)


def _name_in(folder):
    """The files below @folder, sorted, except the editor's own trace."""
    return sorted(n for n in os.listdir(str(folder)) if n not in (TRACE, ".config", ".xwpe", "wpe.log"))


def _read(path):
    with open(str(path)) as fh:
        return fh.read()


# @scenario SC-editor-end-26
def test_three_unnamed_windows_each_keep_their_text_on_a_signal(tmp_path):
    """File > New three times, new0, new1 and new2 typed, SIGTERM: each text is
    in a rescue copy of its own (Noname.ESV, Noname.2.ESV, Noname.3.ESV) and
    the terminal names all three."""
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5, cols=100) as w:
        for text in ("new0", "new1", "new2"):
            w.key(ALT.FILE, "n", delay=0.9)
            w.key(text, delay=0.6)
        os.kill(w.proc.pid, signal.SIGTERM)
        assert wait_for_exit(w, EXIT_DEADLINE_S) is not None
        said = bytes(w.raw).decode("utf-8", "replace")
    copies = sorted(n for n in os.listdir(str(tmp_path)) if n.startswith("Noname"))
    assert copies == ["Noname.2.ESV", "Noname.3.ESV", "Noname.ESV"], copies
    texts = sorted(_read(tmp_path / n).strip() for n in copies)
    assert texts == ["new0", "new1", "new2"], texts
    for name in copies:
        assert "%s saved!" % name in said, said


# @scenario SC-editor-end-27
def test_a_file_that_is_not_there_yet_is_written_once_by_save_all_and_quit(tmp_path):
    """One file that does not exist, opened under three paths (n.c,
    sub/../n.c and d/n.c with d a link to the folder), text typed into each:
    Save all and quit writes the first, leaves the others and the editor, and
    makes no n.bak; the text of the others is in their windows."""
    (tmp_path / "sub").mkdir()
    os.symlink(".", str(tmp_path / "d"))
    with _session(tmp_path, "", "t.c", args=THREE_PATHS) as w:
        for number, text in enumerate(("text1", "text2", "text3"), start=1):
            w.key(ALT_WINDOW % number, delay=0.5)
            w.key(text, delay=0.4)
        _quit_box(w)
        w.key("s", delay=0.4)
        assert wait_until(w, lambda: CHANGED_SAYS in _blob(w), SETTLED_S,
                          what="the line about the changed file"), _blob(w)
        assert w.alive() and SAVE_ALL not in _blob(w), _blob(w)
        assert _name_in(tmp_path) == ["d", "n.c", "sub", "t.c"], _name_in(tmp_path)
        written = _read(tmp_path / "n.c").strip()
        assert written in ("text1", "text2", "text3"), written
        for number in (1, 2, 3):
            w.key(ALT_WINDOW % number, delay=0.5)
        assert len(_asks(tmp_path)) == 1, open(str(tmp_path / TRACE)).read()


# @scenario SC-editor-end-28
def test_the_same_with_file_save_all(tmp_path):
    """The same three windows and File > Save All: one text is written, no
    n.bak, and Save All says which file it left."""
    (tmp_path / "sub").mkdir()
    os.symlink(".", str(tmp_path / "d"))
    with _session(tmp_path, "", "t.c", args=THREE_PATHS) as w:
        for number, text in enumerate(("text1", "text2", "text3"), start=1):
            w.key(ALT_WINDOW % number, delay=0.5)
            w.key(text, delay=0.4)
        w.menu(ALT.FILE, "l", delay=1.0)
        assert wait_until(w, lambda: CHANGED_SAYS in _blob(w), SETTLED_S,
                          what="the line about the changed file"), _blob(w)
        assert _name_in(tmp_path) == ["d", "n.c", "sub", "t.c"], _name_in(tmp_path)
        assert _read(tmp_path / "n.c").strip() in ("text1", "text2", "text3")


def _linked_pair(tmp_path):
    """a.c and b.c, one file under two names, and a session with a window on
    each: a.c holds a typed X, b.c a typed Y."""
    (tmp_path / "a.c").write_text("int a;\n")
    os.link(str(tmp_path / "a.c"), str(tmp_path / "b.c"))
    return _session(tmp_path, "int a;\n", "a.c", args=("b.c",))


# @scenario SC-editor-end-29
def test_the_second_try_does_not_write_the_second_window_over_the_first(tmp_path):
    """Two windows on one file with different changes.  Save all and quit,
    then S again: the first window's text stays, the second is refused both
    times, and F2 in the second asks (No is the default, so Enter keeps the
    file)."""
    with _linked_pair(tmp_path) as w:
        for number, key in ((1, "X"), (2, "Y")):
            w.key(ALT_WINDOW % number, delay=0.5)
            w.key(key, delay=0.4)
        _quit_box(w)
        w.key("s", delay=0.4)
        assert wait_until(w, lambda: CHANGED_SAYS in _blob(w), SETTLED_S,
                          what="the line about the changed file"), _blob(w)
        first = _read(tmp_path / "a.c")
        assert first in ("Xint a;\n", "Yint a;\n"), first
        w.menu(ALT.FILE, "q", delay=0.0)    # one window is left: the old question
        assert wait_until(w, lambda: "NOT saved" in _blob(w), SETTLED_S,
                          what="the question about the one file left"), _blob(w)
        w.key("y", delay=0.4)
        assert wait_until(w, lambda: CHANGED_SAYS in _blob(w), SETTLED_S,
                          what="the second refusal"), _blob(w)
        assert _read(tmp_path / "a.c") == first
        path = str(tmp_path / "a.c")
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question of F2"), _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=path) == first  # No
        assert w.alive()


# @scenario SC-editor-end-30
def test_two_windows_saved_in_one_second_with_equal_stamps_still_count(tmp_path):
    """The first window saves with F2; the file's modification time is put back
    to what the second window recorded (and its size is the same): the second
    window's F2 still asks, because another write of the editor's came
    between."""
    with _linked_pair(tmp_path) as w:
        before = os.stat(str(tmp_path / "a.c"))
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key("\033[3~", delay=0.3)       # Delete: the size stays the same
        w.key("X", delay=0.3)
        w.saved_text(F2, delay=1.0, path=str(tmp_path / "a.c"))
        os.utime(str(tmp_path / "a.c"), ns=(before.st_atime_ns, before.st_mtime_ns))
        w.key(ALT_WINDOW % 2, delay=0.5)
        w.key("\033[3~", delay=0.3)
        w.key("Y", delay=0.3)
        w.saved_text(F2, lands=False, delay=1.0, path=str(tmp_path / "a.c"))
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question of F2"), _blob(w)
        text = w.saved_text(ENTER, lands=False, delay=0.6, path=str(tmp_path / "a.c"))
        assert text.startswith("X"), text


# @scenario SC-editor-end-31
def test_another_program_writing_between_is_asked_about(tmp_path):
    """The editor's window read a.c; a program rewrites it; F2 asks, Enter (No)
    keeps the program's text, and Yes writes the window's over it with a
    backup of the program's."""
    (tmp_path / "a.c").write_text("int a;\n")
    with _session(tmp_path, "int a;\n", "a.c") as w:
        w.key("X", delay=0.4)
        (tmp_path / "a.c").write_text("outside\n")
        path = str(tmp_path / "a.c")
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question of F2"), _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=path) == "outside\n"
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question again"), _blob(w)
        assert w.saved_text("y", path=path) == "Xint a;\n"
        assert _read(tmp_path / "a.bak") == "outside\n"


# @scenario SC-editor-end-34
def test_a_file_that_appeared_under_a_window_of_a_missing_file_is_asked_about(tmp_path):
    """The window opened a file that was not there; another program made it;
    F2 asks, and Enter (No) keeps the program's file."""
    with _session(tmp_path, "int a;\n", "t.c", args=("new.c",)) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key("Z", delay=0.4)
        (tmp_path / "new.c").write_text("made by another program\n")
        path = str(tmp_path / "new.c")
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question of F2"), _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=path) == \
            "made by another program\n"


# @scenario SC-editor-end-32
def test_two_windows_with_the_same_text_are_both_saved(tmp_path):
    """Two windows of one file typed the same way: the second finds the file
    holds exactly its text and is saved without a question."""
    with _linked_pair(tmp_path) as w:
        for number in (1, 2):
            w.key(ALT_WINDOW % number, delay=0.5)
            w.key("X", delay=0.4)
        _quit_box(w)
        w.key("s", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert _read(tmp_path / "a.c") == "Xint a;\n"
