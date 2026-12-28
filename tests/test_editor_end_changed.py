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
window of one name gets NAME.ESV.2, the third NAME.ESV.3.

Run: tests/.venv/bin/python -m pytest -q tests/test_editor_end_changed.py
"""
import os
import signal

import pytest

pytest.importorskip("pyte")

from test_editor_end import (ALT_WINDOW, EDITOR_END_S, SAVE_ALL,  # noqa: E402
                             SETTLED_S, THREE_SEEDS, _asks, _blob,
                             _change_by_number, _quit_box, _session_args3)
from test_autosave_copy import _options  # noqa: E402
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
    return sorted(n for n in os.listdir(str(folder)) if n not in (TRACE, ".config", ".local", ".xwpe", "wpe.log"))


def _read(path):
    with open(str(path)) as fh:
        return fh.read()


# @scenario SC-editor-end-26
def test_three_unnamed_windows_each_keep_their_text_on_a_signal(tmp_path):
    """File > New three times, new0, new1 and new2 typed, SIGTERM: each text is
    in a rescue copy of its own (Noname.ESV, Noname.ESV.2, Noname.ESV.3) and
    the terminal names all three."""
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5, cols=100) as w:
        for text in ("new0", "new1", "new2"):
            w.key(ALT.FILE, "n", delay=0.9)
            w.key(text, delay=0.6)
        os.kill(w.proc.pid, signal.SIGTERM)
        assert wait_for_exit(w, EXIT_DEADLINE_S) is not None
        said = bytes(w.raw).decode("utf-8", "replace")
    copies = sorted(n for n in os.listdir(str(tmp_path)) if n.startswith("Noname"))
    assert copies == ["Noname.ESV", "Noname.ESV.2", "Noname.ESV.3"], copies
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


def _term(w):
    """SIGTERM to the editor; the terminal's text up to its end."""
    os.kill(w.proc.pid, signal.SIGTERM)
    assert wait_for_exit(w, EXIT_DEADLINE_S) is not None
    return bytes(w.raw).decode("utf-8", "replace")


# @scenario SC-editor-end-40
def test_two_names_of_one_file_each_keep_their_rescue_copy(tmp_path):
    """a.c and d/a.c (d a link to the folder), a change typed in each, SIGTERM:
    a.c.ESV and a.c.ESV.2, each with its window's text, both named."""
    os.symlink(".", str(tmp_path / "d"))
    (tmp_path / "a.c").write_text("int a;\n")
    with _session(tmp_path, "int a;\n", "a.c", args=("d/a.c",)) as w:
        for number, text in ((1, "XX"), (2, "YY")):
            w.key(ALT_WINDOW % number, delay=0.5)
            w.key(text, delay=0.4)
        said = _term(w)
    assert sorted(n for n in os.listdir(str(tmp_path)) if ".ESV" in n) == \
        ["a.c.ESV", "a.c.ESV.2"], os.listdir(str(tmp_path))
    texts = sorted(_read(tmp_path / n)[:2] for n in ("a.c.ESV", "a.c.ESV.2"))
    assert texts == ["XX", "YY"], texts
    assert "a.c.ESV saved!" in said and "a.c.ESV.2 saved!" in said, said


# @scenario SC-editor-end-41
def test_a_copy_of_an_earlier_session_is_not_replaced(tmp_path):
    """a.c.ESV left by an earlier session: a new SIGTERM writes a.c.ESV.2 and
    leaves the old copy as it was.  Two signals in two sessions with no -r
    between keep all the texts."""
    (tmp_path / "a.c").write_text("int a;\n")
    (tmp_path / "a.c.ESV").write_text("old session\n")
    with _session(tmp_path, "int a;\n", "a.c") as w:
        w.key("NN", delay=0.4)
        _term(w)
    assert _read(tmp_path / "a.c.ESV") == "old session\n"
    assert _read(tmp_path / "a.c.ESV.2").startswith("NN")
    with _session(tmp_path, "int a;\n", "a.c") as w:
        w.key("MM", delay=0.4)
        _term(w)
    assert _read(tmp_path / "a.c.ESV") == "old session\n"
    assert _read(tmp_path / "a.c.ESV.2").startswith("NN")
    assert _read(tmp_path / "a.c.ESV.3").startswith("MM")


# @scenario SC-editor-end-42
def test_recovery_does_not_write_over_a_file_saved_since(tmp_path):
    """a.c.ESV of an old session and an a.c saved since: wpe -r, F2 asks
    "Write anyway?" and says the file is newer than the copy; Enter (No) keeps
    the file."""
    (tmp_path / "a.c.ESV").write_text("recovered text\n")
    os.utime(str(tmp_path / "a.c.ESV"), (1000000000, 1000000000))
    (tmp_path / "a.c").write_text("saved since\n")      # before wpe -r starts
    with _session(tmp_path, "other\n", "other.txt", args=("-r",)) as w:
        w.key(ALT_WINDOW % 1, delay=0.6)
        w.saved_text(F2, lands=False, delay=1.0, path=str(tmp_path / "a.c"))
        assert wait_until(w, lambda: "newer than the copy" in _blob(w), SETTLED_S,
                          what="the question"), _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=str(tmp_path / "a.c")) == \
            "saved since\n"


# @scenario SC-editor-end-53
def test_a_number_before_the_ending_belongs_to_the_file_not_the_editor(tmp_path):
    """mount.8.ESV is the copy of a file called mount.8, as every version read it,
    and mount.ESV.2 the second copy of mount: -r gives each its own name, and a
    save of the first writes mount.8, never mount."""
    (tmp_path / "mount.8.ESV").write_text("manual page text\n")
    with _session(tmp_path, "other\n", "other.txt", args=("-r",)) as w:
        w.key(ALT_WINDOW % 1, delay=0.6)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "mount.8"))
    assert _read(tmp_path / "mount.8").startswith("manual page text")
    assert not (tmp_path / "mount").exists(), os.listdir(str(tmp_path))


# @scenario SC-editor-end-55
def test_recovery_opens_the_copy_of_every_unnamed_window(tmp_path):
    """Three windows File > New made left Noname.ESV, Noname.ESV.2 and
    Noname.ESV.3: they are three windows, not three versions of one file, so
    -r opens all three, and a save of one asks for a name."""
    for name, text in (("Noname.ESV", "text one"), ("Noname.ESV.2", "text two"),
                       ("Noname.ESV.3", "text three")):
        (tmp_path / name).write_text(text + "\n")
    seen = ""
    with _session(tmp_path, "other\n", "other.txt", args=("-r",)) as w:
        for number in (1, 2, 3, 4):
            w.key(ALT_WINDOW % number, delay=0.6)
            seen += _blob(w)
    for text in ("text one", "text two", "text three"):
        assert text in seen, (text, seen)


# @scenario SC-editor-end-43
def test_recovery_with_no_file_there_saves_without_a_question(tmp_path):
    """a.c.ESV and no a.c: wpe -r, F2 writes a.c with no question."""
    (tmp_path / "a.c.ESV").write_text("recovered text\n")
    with _session(tmp_path, "other\n", "other.txt", args=("-r",)) as w:
        w.key(ALT_WINDOW % 1, delay=0.6)
        text = w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "a.c"))
        assert QUESTION not in _blob(w), _blob(w)
    assert text.startswith("recovered text"), text


# @scenario SC-editor-end-44
def test_recovery_offers_the_newest_copy_and_names_the_others(tmp_path):
    """a.c.ESV (old) and a.c.ESV.2 (new): -r opens the newest text and says the
    older copy stands beside it; both copies are still on disk."""
    (tmp_path / "a.c.ESV").write_text("older text\n")
    (tmp_path / "a.c.ESV.2").write_text("newer text\n")
    os.utime(str(tmp_path / "a.c.ESV"), (1000000000, 1000000000))
    with _session(tmp_path, "other\n", "other.txt", args=("-r",)) as w:
        said = _blob(w)
        w.key(ALT_WINDOW % 1, delay=0.6)
        shown = _blob(w)
        assert "newer text" in shown and "older text" not in shown, shown
        assert "Older rescue copies" in said and "a.c.ESV" in said, said
    assert (tmp_path / "a.c.ESV").exists() and (tmp_path / "a.c.ESV.2").exists()


# @scenario SC-editor-end-45
def test_the_oldest_copy_gives_way_when_every_name_is_taken(tmp_path):
    """Every NAME.ESV.N name up to the bound taken (36 of them): SIGTERM writes
    the newest text over the oldest copy, never drops it, says which copy it
    replaced and why, and leaves the others as they were."""
    (tmp_path / "a.c").write_text("int a;\n")
    names = ["a.c.ESV"] + ["a.c.ESV.%d" % number for number in range(2, 37)]
    for age, name in enumerate(names):
        (tmp_path / name).write_text("old %d\n" % age)
        os.utime(str(tmp_path / name), (1000000000 + age * 100, 1000000000 + age * 100))
    with _session(tmp_path, "int a;\n", "a.c") as w:
        w.key("ZZ", delay=0.4)
        said = _term(w)
    assert "oldest copy, replaced" in said and "a.c.ESV" in said, said
    assert _read(tmp_path / "a.c.ESV").startswith("ZZ"), _read(tmp_path / "a.c.ESV")
    for age, name in enumerate(names[1:], start=1):
        assert _read(tmp_path / name) == "old %d\n" % age, name


# @scenario SC-editor-end-58
def test_five_ends_in_a_row_with_three_unnamed_windows_leave_three_copies(tmp_path):
    """File > New three times and a signal, then four times wpe -r and a signal:
    a recovered window owns the copy it came from and writes over it, so there
    are three copies after five ends, not 3, 6, 12, 24, 36."""
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5, cols=100) as w:
        for text in ("one", "two", "three"):
            w.key(ALT.FILE, "n", delay=0.9)
            w.key(text, delay=0.6)
        _term(w)
    for _ in range(4):
        with _session(tmp_path, "other\n", "other.txt", args=("-r",)) as w:
            _term(w)
    copies = sorted(n for n in os.listdir(str(tmp_path)) if n.startswith("Noname.ESV"))
    assert len(copies) == 3, copies
    texts = sorted(_read(tmp_path / n).strip() for n in copies)
    assert texts == ["one", "three", "two"], texts


# @scenario SC-editor-end-59
def test_two_editors_ended_together_lose_no_text_when_every_name_is_taken(tmp_path):
    """35 copies stand and two editors on the same folder get SIGHUP together:
    one takes the last name and the other gives way to the oldest.  Both texts
    are in some file afterwards, and no temporary file is left."""
    (tmp_path / "a.c").write_text("int a;\n")
    names = ["a.c.ESV"] + ["a.c.ESV.%d" % number for number in range(2, 36)]
    for age, name in enumerate(names):
        (tmp_path / name).write_text("old %d\n" % age)
        os.utime(str(tmp_path / name), (1000000000 + age * 100, 1000000000 + age * 100))
    with _session(tmp_path, "int a;\n", "a.c") as first:
        with _session(tmp_path, "int a;\n", "a.c") as second:
            first.key("AAAA", delay=0.4)
            second.key("BBBB", delay=0.4)
            os.kill(first.proc.pid, signal.SIGHUP)
            os.kill(second.proc.pid, signal.SIGHUP)
            assert wait_for_exit(first, EXIT_DEADLINE_S) is not None
            assert wait_for_exit(second, EXIT_DEADLINE_S) is not None
    found = " ".join(_read(tmp_path / n) for n in os.listdir(str(tmp_path)) if ".ESV" in n)
    assert "AAAA" in found and "BBBB" in found, sorted(os.listdir(str(tmp_path)))
    assert not [n for n in os.listdir(str(tmp_path)) if n.startswith(".xwpe-copy-")]


# @scenario SC-editor-end-94
def test_a_recovered_copy_a_program_changed_is_not_written_over(tmp_path):
    """a.c.ESV is brought back by wpe -r, then another program rewrites it: the
    window's next end writes its text under a name of its own and leaves the
    program's text alone."""
    (tmp_path / "a.c.ESV").write_text("recovered text\n")
    with _session(tmp_path, "other\n", "other.txt", args=("-r",)) as w:
        (tmp_path / "a.c.ESV").write_text("another program wrote this, and it is longer\n")
        w.key(ALT_WINDOW % 1, delay=0.6)
        w.key("QQ", delay=0.4)
        _term(w)
    assert _read(tmp_path / "a.c.ESV") == "another program wrote this, and it is longer\n"
    assert "QQ" in _read(tmp_path / "a.c.ESV.2")


# @scenario SC-editor-end-57
def test_when_no_copy_can_be_given_up_the_end_says_so(tmp_path):
    """Every name taken by something that is not a copy of ours (a link), and no
    state folder to keep it in instead (.local is a file): the editor still
    ends, says the copy could not be made and why."""
    (tmp_path / ".local").write_text("")
    (tmp_path / "a.c").write_text("int a;\n")
    (tmp_path / "target").write_text("not ours to touch\n")
    for name in ["a.c.ESV"] + ["a.c.ESV.%d" % number for number in range(2, 37)]:
        os.symlink("target", str(tmp_path / name))
    with _session(tmp_path, "int a;\n", "a.c") as w:
        w.key("ZZ", delay=0.4)
        said = _term(w)
    assert "could not be saved" in said and "taken" in said, said
    assert _read(tmp_path / "target") == "not ours to touch\n"


# @scenario SC-editor-end-46
def test_a_file_only_touched_is_saved_without_a_question(tmp_path):
    """a.c is typed into, a program touches it (new times, same bytes): F2
    writes with no question, and Save all and quit writes and ends."""
    (tmp_path / "a.c").write_text("int a;\n")
    (tmp_path / "b.c").write_text("int b;\n")
    path = str(tmp_path / "a.c")
    with _session(tmp_path, "int a;\n", "a.c", args=("b.c",)) as w:
        w.key("X", delay=0.4)                 # a.c is the window on top
        os.utime(path, (1000000000, 1000000000))
        assert w.saved_text(F2, lands=True, delay=1.0, path=path).startswith("X")
        assert QUESTION not in _blob(w), _blob(w)
        w.key("Y", delay=0.4)
        w.key(ALT_WINDOW % 1, delay=0.5)      # b.c, opened first
        w.key("Z", delay=0.4)
        os.utime(path, (1100000000, 1100000000))
        _quit_box(w)
        w.key("s", delay=0.4)
        assert w.ended_within(EDITOR_END_S) == 0
    assert _read(path).startswith("XY"), _read(path)
    assert _read(tmp_path / "b.c").startswith("Z"), _read(tmp_path / "b.c")


# @scenario SC-editor-end-47
def test_a_program_that_gives_back_the_size_and_time_is_still_asked_about(tmp_path):
    """Another program writes other bytes of the same length and sets the
    times back: F2 asks, and No keeps the program's text."""
    (tmp_path / "a.c").write_text("int a;\n")
    path = str(tmp_path / "a.c")
    stamp = os.stat(path)
    with _session(tmp_path, "int a;\n", "a.c") as w:
        w.key("X", delay=0.4)
        with open(path, "w") as fh:
            fh.write("int b;\n")
        os.utime(path, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question"), _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=path) == "int b;\n"


CUT_SCREENS = ((80, 8), (40, 8), (40, 9))  # columns and lines too small for the question
DOWN = "\033[B"
ROWS_TO_THE_END = 4                        # more than the rows of the question that are out of view


# @scenario SC-editor-end-56
def test_a_question_too_long_for_the_screen_is_read_to_its_end_before_it_is_answered(tmp_path):
    """At 80 by 10 the question about a file with a long name another program
    wrote does not fit: its start is on the screen, Y does nothing, Down
    brings the end of the question ("anyway?"), and then Y answers words the
    user read."""
    name = "a" * 150 + ".c"
    (tmp_path / name).write_text("int a;\n")
    with WpeSession(str(tmp_path), "int a;\n", filename=name, wait=1.5, cols=80, rows=10) as w:
        w.key("X", delay=0.4)
        (tmp_path / name).write_text("outside\n")
        path = str(tmp_path / name)
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: "was changed or replaced" in _blob(w), SETTLED_S,
                          what="the start of the question"), _blob(w)
        assert "aaaa" in _blob(w) and "anyway?" not in _blob(w), _blob(w)
        assert w.saved_text("y", lands=False, delay=0.6, path=path) == "outside\n", "Y answered words not yet seen"
        for _ in range(ROWS_TO_THE_END):
            w.key(DOWN, delay=0.2)
        assert wait_until(w, lambda: "anyway?" in _blob(w), SETTLED_S,
                          what="the end of the question"), _blob(w)
        assert w.saved_text("y", lands=False, delay=1.0, path=path) == "Xint a;\n", _blob(w)


# @scenario SC-editor-end-35
@pytest.mark.parametrize("cols,rows", CUT_SCREENS)
def test_a_question_whose_words_are_cut_takes_no_answer_but_esc(tmp_path, cols, rows):
    """"a.c was changed or replaced ... Write anyway?" on a screen too small to
    show it: its first words are there at once, Enter and Y do nothing, the
    other program's text stays, and Esc gives up."""
    (tmp_path / "a.c").write_text("int a;\n")
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE)}
    with WpeSession(str(tmp_path), "int a;\n", filename="a.c", wait=1.5,
                    env_extra=extra, cols=cols, rows=rows) as w:
        w.key("X", delay=0.4)
        (tmp_path / "a.c").write_text("outside\n")
        path = str(tmp_path / "a.c")
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: "a.c was changed" in _blob(w), SETTLED_S,
                          what="the first words of the question"), _blob(w)
        assert "anyway?" not in _blob(w), "the row needs a question that does not fit:\n" + _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=path) == "outside\n"
        assert w.saved_text("y", lands=False, delay=0.6, path=path) == "outside\n"
        assert w.saved_text("\033", lands=False, delay=0.6, path=path) == "outside\n"
        assert w.alive()


# @scenario SC-editor-end-39
def test_enter_on_a_cut_quit_box_is_never_a_yes(tmp_path):
    """The quit box on a screen of 8 lines is cut: S still saves and ends, but
    Enter is Cancel, so nothing is written and the editor stays."""
    with _session_args3(tmp_path, rows=8) as w:
        names = _change_by_number(w)
        w.menu(ALT.FILE, "q", delay=1.0)
        w.key(ENTER, delay=0.8)
        assert w.alive()
        for name in names:
            assert _read(tmp_path / name) == dict((n, s) for n, s, _k in THREE_SEEDS)[name]
        w.menu(ALT.FILE, "q", delay=1.0)
        w.key("s", delay=0.4)
        assert w.ended_within(EDITOR_END_S) == 0


# @scenario SC-editor-end-36
def test_a_build_does_not_run_on_text_that_was_not_saved(tmp_path):
    """Alt-C on a window whose file another program changed: the save asks, No
    keeps the file, and the compiler is not run, the status row says why;
    Yes saves and the compiler runs."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    marker = tmp_path / "compiler-ran"
    stub = bindir / "gcc"
    stub.write_text('#!/bin/sh\ntouch "%s"\n' % marker)
    stub.chmod(0o755)
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE),
             "PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", wait=1.5,
                    env_extra=extra, cols=100) as w:
        path = str(tmp_path / "t.c")
        w.key("X", delay=0.4)
        (tmp_path / "t.c").write_text("outside\n")
        w.saved_text("\033c", lands=False, delay=1.0, path=path)      # Alt-C
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question of the build's save"), _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=path) == "outside\n"
        assert wait_until(w, lambda: "nothing was built" in _blob(w), SETTLED_S,
                          what="the line that the build did not start"), _blob(w)
        assert not marker.exists()


# @scenario SC-editor-end-37
def test_save_as_over_a_file_another_window_holds_makes_that_window_ask(tmp_path):
    """A new window saved as a.c replaces the text the a.c window read: that
    window's next save asks."""
    (tmp_path / "a.c").write_text("int a;\n")
    path = str(tmp_path / "a.c")
    with _session(tmp_path, "int a;\n", "a.c") as w:
        w.key("X", delay=0.4)
        w.key(ALT.FILE, "n", delay=0.9)
        w.key("N", delay=0.4)
        w.key(F2, delay=1.0)                      # Save As: the File Manager
        for ch in "a.c":
            w.key(ch, delay=0.05)
        w.key("\033s", delay=1.0)
        assert wait_until(w, lambda: "already exists" in _blob(w) or
                          "Overwrite" in _blob(w), SETTLED_S,
                          what="the question about the name"), _blob(w)
        w.key("y", delay=1.0)
        w.key(ALT_WINDOW % 1, delay=0.6)
        w.saved_text(F2, lands=False, delay=1.0, path=path)
        assert wait_until(w, lambda: QUESTION in _blob(w), SETTLED_S,
                          what="the question of the a.c window"), _blob(w)
        assert w.saved_text(ENTER, lands=False, delay=0.6, path=path).startswith("N")


# @scenario SC-editor-end-38
def test_each_window_keeps_an_autosave_copy_of_its_own(tmp_path):
    """Two new windows, both Noname, with autosave on: Noname.ASV and
    Noname.ASV.2, each with its own window's text."""
    _options(tmp_path, ["Autosave : 2", "MaxChanges : 2"])
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5, cols=100) as w:
        for text in ("AAAA", "BBBB"):
            w.key(ALT.FILE, "n", delay=0.9)
            w.key(text, delay=0.3)
        assert wait_until(w, lambda: (tmp_path / "Noname.ASV.2").exists(), SETTLED_S,
                          what="the second window's copy"), sorted(os.listdir(str(tmp_path)))
        copies = {n: _read(tmp_path / n) for n in os.listdir(str(tmp_path))
                  if n.startswith("Noname") and ".ASV" in n}
    assert sorted(copies) == ["Noname.ASV", "Noname.ASV.2"], sorted(copies)
    assert "AAA" in copies["Noname.ASV"] and "BBB" in copies["Noname.ASV.2"], copies
