"""A folder that stopped answering (a dead network mount) costs no text and no editor.

The folder is a FUSE folder of tests/deadfs.py, mounted in namespaces of the editor's own: while a flag file is there,
a stat, open or write on it sleeps in the kernel.  A folder that takes no new file (mode 555) stands for one that
refuses the rescue copy.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_dead_mount.py
"""
import glob
import os
import shlex
import signal
import sys
import time

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import wpe_driver  # noqa: E402
from host_tools import needs  # noqa: E402
from wpe_driver import WpeSession, wait_screen, wait_until  # noqa: E402

dead_mount = needs("fact:fuse-mount", "unshare")
refusing_folder = pytest.mark.skipif(os.geteuid() == 0, reason="root writes into a folder of mode 555")

CTRL_W = "\x17"                    # Close the active window
ALT_X = "\x1bx"                    # Quit
F2 = "\x1bOQ"                      # Save
ESC = "\x1b"
ALT_WINDOW = "\x1b%d"              # go to window number %d
DEADFS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "deadfs.py")
TEXT_OF_THE_FILE = "alpha one"
NO_ANSWER = "did not answer yet"
NAMED_AT_START = "could not write beside your files"
END_DEADLINE_S = 10                # the editor has closed or ended this long after the key
HANGUP_DEADLINE_S = 5              # and this long after the terminal is gone
ONE_WAIT_S = 3.5                   # one folder's wait (2 s) and not two
MOUNT_LIFE_S = 40                  # then the folder answers again, so a red row leaves no sleeper


def _editor_over_dead_mount(tmp_path, monkeypatch):
    """A starter named wpe that mounts the folder at tmp_path/mnt and becomes the editor; the flag that kills it."""
    flag = tmp_path / "dead"
    (tmp_path / "mnt").mkdir()
    (tmp_path / "starter").mkdir()
    starter = tmp_path / "starter" / "wpe"
    words = ["unshare", "-Urm", sys.executable, "-I", DEADFS, str(tmp_path / "mnt"), str(flag),
             str(int(gui_owner.scaled(MOUNT_LIFE_S))), "--", os.path.abspath(wpe_driver.WPE_BIN)]
    starter.write_text("#!/bin/sh\nexec %s \"$@\"\n" % " ".join(shlex.quote(word) for word in words))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))
    return flag


def _session(workdir, filename, args=(), env=None):
    """The editor on @args and then @filename.  A file under mnt is seeded below the mount, never seen."""
    extra = {"XWPE_TEST_TOOLS": "unshare"}
    extra.update(env or {})
    seed = "under the mount\n" if filename.startswith("mnt/") else "local text\n"
    return WpeSession(str(workdir), seed, filename=filename, args=args, env_extra=extra, cols=100)


def _screen(w):
    return "\n".join(w.display(drain=0))


def _type_into(w, *marks):
    """Window 1 gets the first mark typed, window 2 the second, and so on."""
    for number, mark in enumerate(marks, 1):
        w.key(ALT_WINDOW % number, delay=0.5)
        w.key(mark, delay=0.4)
        assert mark in _screen(w), _screen(w)


def _ended_with(w, seconds=END_DEADLINE_S):
    """The editor's exit status, or None when it did not end in time."""
    wait_until(w, lambda: w.proc.poll() is not None, seconds, what="the editor to end")
    return w.proc.poll()


def _hang_up(w, seconds=HANGUP_DEADLINE_S):
    """SIGHUP, as when the terminal closes; how long the editor took to end."""
    started = time.monotonic()
    os.kill(w.proc.pid, signal.SIGHUP)
    assert _ended_with(w, seconds) is not None, "the editor did not end:\n" + _screen(w)
    return time.monotonic() - started


def _read(path):
    with open(str(path)) as fh:
        return fh.read()


def _rescued(home):
    """The rescue copies in the state folder below @home, by their file names."""
    found = glob.glob(os.path.join(str(home), ".local", "state", "xwpe", "rescue", "*", "*"))
    return {os.path.basename(path): _read(path) for path in found}


def _far_window_and_local(tmp_path, monkeypatch, filename, args):
    """A change in each of the two windows, the far folder dead, then SIGHUP: both texts are kept."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, filename, args) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        _hang_up(w)
    marks = dict(zip(args + (filename,), ("ONE", "TWO")))
    assert _read(tmp_path / "local.txt.ESV").startswith(marks["local.txt"])
    kept = _rescued(tmp_path)
    assert kept.get("a.txt.ESV", "").startswith(marks["mnt/a.txt"] + TEXT_OF_THE_FILE), kept


# @scenario SC-editor-end-141
@dead_mount
def test_quit_ends_with_an_unchanged_file_of_a_dead_mount(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


# @scenario SC-editor-end-142
@dead_mount
def test_closing_the_window_of_a_dead_mount_leaves_an_editor_that_answers(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(CTRL_W)
        assert wait_until(w, lambda: TEXT_OF_THE_FILE not in _screen(w), END_DEADLINE_S,
                          what="the window to close"), _screen(w)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


# @scenario SC-editor-end-143
@dead_mount
def test_hangup_dead_window_in_front(tmp_path, monkeypatch):
    _far_window_and_local(tmp_path, monkeypatch, "local.txt", ("mnt/a.txt",))


# @scenario SC-editor-end-144
@dead_mount
def test_hangup_dead_window_further_back(tmp_path, monkeypatch):
    _far_window_and_local(tmp_path, monkeypatch, "mnt/a.txt", ("local.txt",))


# @scenario SC-editor-end-145
@dead_mount
def test_hangup_two_windows_of_one_dead_folder(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "mnt/b.txt", ("local.txt", "mnt/a.txt")) as w:
        _type_into(w, "ONE", "TWO", "SIX")
        flag.touch()
        took = _hang_up(w)
    assert took < gui_owner.scaled(ONE_WAIT_S), "the dead folder was waited for twice: %.1f s" % took
    assert _read(tmp_path / "local.txt.ESV").startswith("ONE")
    kept = _rescued(tmp_path)
    assert kept.get("a.txt.ESV", "").startswith("TWO"), kept
    assert kept.get("b.txt.ESV", "").startswith("SIX"), kept


def _end_beside_a_folder_that_refuses(tmp_path):
    """A change to ro/r.txt, ro then closed to new files, SIGHUP; what the terminal was told."""
    folder = tmp_path / "ro"
    folder.mkdir()
    (folder / "r.txt").write_text("ro text\n")
    (tmp_path / "local.txt").write_text("local text\n")
    try:
        with _session(tmp_path, "local.txt", ("ro/r.txt",)) as w:
            _type_into(w, "ONE")
            folder.chmod(0o555)
            _hang_up(w)
            return bytes(w.raw).decode("utf-8", "replace")
    finally:
        folder.chmod(0o755)


# @scenario SC-editor-end-146
@refusing_folder
def test_hangup_folder_refuses_the_copy(tmp_path):
    said = _end_beside_a_folder_that_refuses(tmp_path)
    kept = _rescued(tmp_path)
    assert kept.get("r.txt.ESV", "").startswith("ONE"), (kept, said[-600:])
    assert "r.txt.ESV saved!" in said, said[-600:]


# @scenario SC-editor-end-147
@dead_mount
def test_hangup_after_a_save_that_got_no_answer(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "mnt/a.txt", ("local.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        w.key(F2, delay=1.0)
        _hang_up(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("ONE")
    kept = _rescued(tmp_path)
    assert kept.get("a.txt.ESV", "").startswith("TWO"), kept


# @scenario SC-editor-end-148
@dead_mount
def test_save_to_a_dead_mount_says_so(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE")
        w.key(F2, delay=1.5)                      # the mount alive: the save says nothing
        assert NO_ANSWER not in _screen(w) and "Cannot" not in _screen(w), _screen(w)
        w.key("TWO")
        flag.touch()
        w.key(F2)
        assert wait_screen(w, NO_ANSWER, END_DEADLINE_S), _screen(w)
        w.key(ESC)
        w.key("SIX")
        assert wait_screen(w, "ONETWOSIX", END_DEADLINE_S), _screen(w)
        _hang_up(w, END_DEADLINE_S)
    kept = _rescued(tmp_path)                      # the window stayed changed, so it was rescued
    assert kept.get("a.txt.ESV", "").startswith("ONETWOSIX"), kept


# @scenario SC-editor-end-149
@dead_mount
def test_hangup_dead_state_folder(tmp_path, monkeypatch):
    """Every name of the second window's copy is taken by a link, so the end would turn to the state folder, which
    is dead.  (A folder of mode 555 would not refuse here: in its user name space the editor may write into it.)"""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "r.txt").write_text("r text\n")
    for name in ["r.txt.ESV"] + ["r.txt.ESV.%d" % number for number in range(2, 37)]:
        os.symlink("nowhere", str(tmp_path / name))
    with _session(tmp_path, "local.txt", ("r.txt",), env={"XDG_STATE_HOME": str(tmp_path / "mnt")}) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        _hang_up(w)
        said = bytes(w.raw).decode("utf-8", "replace")
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    assert "r.txt" in said and "could not be saved" in said, said[-600:]


# @scenario SC-editor-end-152
@refusing_folder
def test_next_start_names_the_rescued_text(tmp_path):
    _end_beside_a_folder_that_refuses(tmp_path)
    folders = glob.glob(str(tmp_path / ".local" / "state" / "xwpe" / "rescue" / "*"))
    assert len(folders) == 1, folders
    with _session(tmp_path, "other.txt") as w:
        assert wait_screen(w, NAMED_AT_START, END_DEADLINE_S), _screen(w)
        said = _screen(w)                          # the box wraps the path
        assert "xwpe/rescu" in said and os.path.basename(folders[0]) in said, said
    with WpeSession(folders[0], "other\n", filename="other.txt", args=("-r",), env_extra={"HOME": str(tmp_path)},
                    cols=100) as w:
        w.key(ALT_WINDOW % 1, delay=0.6)
        assert wait_screen(w, "ONE", END_DEADLINE_S), _screen(w)
