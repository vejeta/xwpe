"""The rescue copies an end writes: ends in a row, a held folder, a Save As.

Run: tests/.venv/bin/python -m pytest -q tests/test_rescue_copies.py
"""
import fcntl
import os
import signal

import pytest

pytest.importorskip("pyte")

from test_editor_end import ALT_WINDOW  # noqa: E402
from test_signal_save import wait_for_exit  # noqa: E402
from wpe_driver import ALT, WpeSession, wait_until  # noqa: E402

EXIT_DEADLINE_S = 10
COPY_NAMES = 36
# A file time long ago (2001): the copies are older than the one the editor writes.
OLD_COPY_TIME = 1000000000
SETTLED_S = 12


def _copies(folder, name):
    """The rescue copies of @name in @folder, sorted."""
    return sorted(n for n in os.listdir(str(folder)) if n == name + ".ESV" or n.startswith(name + ".ESV."))


def _read(path):
    with open(str(path)) as fh:
        return fh.read()


def _end(w, sig=signal.SIGHUP):
    os.kill(w.proc.pid, sig)
    code = wait_for_exit(w, EXIT_DEADLINE_S)
    assert code is not None, "the editor did not end after the signal"


# @scenario SC-editor-end-102
def test_six_ends_of_a_recovered_window_leave_one_copy_with_every_letter(tmp_path):
    """Type, end, wpe -r, type, end, and again: the window owns its copy and
    writes over it, so one copy holds everything that was typed."""
    (tmp_path / "t.c").write_text("int t;\n")
    typed = ""
    for round_no in range(6):
        letter = "abcdef"[round_no]
        if round_no == 0:
            session = WpeSession(str(tmp_path), "int t;\n", wait=1.5, cols=100)
        else:
            session = WpeSession(str(tmp_path), "int u;\n", filename="u.c", args=("-r",), wait=1.5, cols=100)
        with session as w:
            if round_no > 0:
                w.key(ALT_WINDOW % 1, delay=0.5)
            w.key(letter, delay=0.5)
            typed = letter + typed
            _end(w)
        assert _copies(tmp_path, "t.c") == ["t.c.ESV"], _copies(tmp_path, "t.c")
        assert _read(tmp_path / "t.c.ESV") == typed + "int t;\n"


# @scenario SC-editor-end-103
def test_three_windows_recovered_and_ended_again_keep_three_copies(tmp_path):
    for name in ("a.c", "b.c"):
        (tmp_path / name).write_text("int %s;\n" % name[0])
    for round_no in range(3):
        if round_no == 0:
            session = WpeSession(str(tmp_path), "int t;\n", args=("a.c", "b.c"), wait=1.5, cols=100)
        else:
            session = WpeSession(str(tmp_path), "int u;\n", filename="u.c", args=("-r",), wait=1.5, cols=100)
        with session as w:
            for number in (1, 2, 3) if round_no == 0 else (1, 2, 3):
                w.key(ALT_WINDOW % number, delay=0.5)
                w.key("k", delay=0.4)
            _end(w)
        found = [n for n in sorted(os.listdir(str(tmp_path))) if ".ESV" in n]
        assert len(found) == 3, found


# @scenario SC-editor-end-104
def test_a_folder_another_program_holds_locked_does_not_hold_the_end(tmp_path):
    """All 36 names of the copy are taken and a program holds a lock on the
    folder: the end goes on without the lock and the text
    is in the oldest copy's place."""
    with WpeSession(str(tmp_path), "int t;\n", wait=1.5, cols=100) as w:
        for k in range(1, COPY_NAMES + 1):
            name = "t.c.ESV" if k == 1 else "t.c.ESV.%d" % k
            (tmp_path / name).write_text("old copy %d\n" % k)
            os.utime(str(tmp_path / name), (OLD_COPY_TIME + k, OLD_COPY_TIME + k))
        w.key("Q", delay=0.5)
        folder = os.open(str(tmp_path), os.O_RDONLY | os.O_DIRECTORY)
        try:
            fcntl.flock(folder, fcntl.LOCK_EX)
            _end(w)
        finally:
            os.close(folder)
    texts = [_read(tmp_path / n) for n in _copies(tmp_path, "t.c")]
    assert "Qint t;\n" in texts, texts
    assert len(texts) == COPY_NAMES


# @scenario SC-editor-end-105
def test_after_save_as_the_rescue_goes_under_the_new_name(tmp_path):
    """A window recovered from a.c.ESV is saved as new.c and typed on: its
    rescue copy is new.c.ESV, and a.c.ESV is not written over."""
    (tmp_path / "a.c").write_text("int a;\n")
    with WpeSession(str(tmp_path), "int t;\n", filename="a.c", wait=1.5, cols=100) as w:
        w.key("P", delay=0.5)
        _end(w)
    first = _read(tmp_path / "a.c.ESV")
    with WpeSession(str(tmp_path), "int u;\n", filename="u.c", args=("-r",), wait=1.5, cols=100) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.menu(ALT.FILE, "a")
        w.key("new.c")
        w.key("\033s", delay=1.0)
        assert wait_until(w, lambda: (tmp_path / "new.c").exists(), SETTLED_S,
                          what="the Save As to write new.c"), "no new.c"
        w.key("Z", delay=0.5)
        _end(w)
    assert _read(tmp_path / "a.c.ESV") == first
    assert _read(tmp_path / "new.c.ESV").startswith("Z")

