"""The end of the editor during a Save on a slow folder (a network folder) keeps the text of every window.

The folder is the FUSE folder of tests/deadfs.py, each of its answers S seconds late.  A Save there is some twenty
calls, so the end's five seconds are over before the Save is.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_slow_folder_end.py
"""
import glob
import os
import shlex
import signal
import sys

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
from procinfo import seen_by  # noqa: E402
import wpe_driver  # noqa: E402
from test_dead_mount import (ALT_WINDOW, ALT_X, DEADFS, END_DEADLINE_S, ESC, F2, TEXT_OF_THE_FILE,  # noqa: E402
                             _autosave_at_two_changes,
                             _editor_over_dead_mount, _ended_with, _read, _rescued, _screen, _server, _session,
                             _type_into, dead_mount)
from wpe_driver import WpeSession, wait_screen, wait_until  # noqa: E402

STATE_OF_THE_EDITOR = (".local", "state", "xwpe")
SLOW_END_S = 12                    # the end's five seconds, and a call or two of the folder's
SAVE_DONE_S = 60                   # a whole Save at a second a call
NEXT_START_SAYS = "could not write beside your files"
CUT_SAYS = "did not end"
CHANGED_SAYS = "changed or replaced since"
FULL_SAYS = "No space left"
SAVE_ALL_SAYS = "Save all and quit"
ALT_S = "\x1bs"


def _slow(flag, seconds):
    """Every answer of the folder is @seconds late from now on.  The flag gets its content in one step."""
    ready = str(flag) + ".new"
    with open(ready, "w") as fh:
        fh.write("slow %s" % seconds)
    os.rename(ready, str(flag))


def _kept_anywhere(folder, name):
    """The texts of the copies of @name: beside the file and in the state folder."""
    beside = [_read(path) for path in glob.glob(os.path.join(str(folder), name + ".ESV*"))]
    return beside + [text for leaf, text in _rescued(folder).items() if leaf.startswith(name + ".ESV")]


def _left_in_the_state_folder(folder):
    """What an editor left there that a later start would offer or tell of."""
    state = os.path.join(str(folder), *STATE_OF_THE_EDITOR)
    return [path for sub in ("rescue", "rescue-notes", "cut-saves")
            for path in glob.glob(os.path.join(state, sub, "**"), recursive=True) if os.path.isfile(path)]


def _save_in_a_slow_folder(w, flag, seconds, after):
    """Both windows hold typed text; F2 in the slow folder's window, and @after seconds of that Save."""
    _type_into(w, "ONE", "TWO")
    w.key(ALT_WINDOW % 1, delay=0.5)
    _slow(flag, seconds)
    w.key(F2, delay=0)
    w._read_for(after, 0)                    # not a wait to be stretched: the end comes at this moment
    assert w.proc.poll() is None, "the editor ended by itself"


def _assert_both_texts_kept(tmp_path, far_text):
    local = _kept_anywhere(tmp_path, "local.txt")
    assert any(text.startswith("TWO") for text in local), "the local window's text is lost: %s" % local
    far = _kept_anywhere(tmp_path, "a.txt")
    assert far_text.startswith("ONE") or any(text.startswith("ONE" + TEXT_OF_THE_FILE) for text in far), \
        "the saved window's text is lost: %s, the file: %r" % (far, far_text[:40])


# @scenario SC-editor-end-182
@dead_mount
@pytest.mark.parametrize("sig", [signal.SIGHUP, signal.SIGTERM], ids=["hangup", "term"])
@pytest.mark.parametrize("after", [0.5, 1.5, 3])
@pytest.mark.parametrize("seconds", [0.3, 1])
def test_the_end_during_a_save_on_a_slow_folder_keeps_every_window(tmp_path, monkeypatch, seconds, after, sig):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",), env={"DEADFS_OUTLIVES": "1"}) as w:
        inside = os.open(seen_by(w.proc.pid, str(tmp_path / "mnt")), os.O_RDONLY)
        try:
            _save_in_a_slow_folder(w, flag, seconds, after)
            os.kill(w.proc.pid, sig)
            assert _ended_with(w, SLOW_END_S) is not None, "the editor did not end:\n" + _screen(w)
            flag.unlink()
            with os.fdopen(os.open("a.txt", os.O_RDONLY, dir_fd=inside)) as fh:
                far_text = fh.read()
        finally:
            os.close(inside)
    _assert_both_texts_kept(tmp_path, far_text)


# @scenario SC-editor-end-183
@dead_mount
def test_a_folder_that_dies_during_a_slow_save_costs_no_text(tmp_path, monkeypatch):
    """The Save sleeps in a call nothing gets it out of and the terminal closes: the copies stand already."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _save_in_a_slow_folder(w, flag, 0.3, 1.5)
        server = _server(w)
        flag.write_text("hold")
        w._read_for(1, 0)
        os.kill(w.proc.pid, signal.SIGHUP)
        w._read_for(1, 0)
        assert w.proc.poll() is None, "the Save did not sleep in the folder"
        _assert_both_texts_kept(tmp_path, "")
        os.kill(server, signal.SIGUSR2)          # not even SIGKILL ends the sleeper before the folder answers
        assert _ended_with(w) is not None, _screen(w)


# @scenario SC-editor-end-188
@dead_mount
def test_a_save_after_the_question_about_a_changed_file_keeps_the_copies_too(tmp_path, monkeypatch):
    """The box's own key took the copies away; the write that follows the Yes needs them as much as the first."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        path = os.path.join(seen_by(w.proc.pid, str(tmp_path / "mnt")), "a.txt")
        with open(path, "w") as fh:
            fh.write("somebody else's\n")
        w.key(ALT_WINDOW % 1, delay=0.5)
        _slow(flag, 0.3)
        w.key(F2, delay=0)
        assert wait_screen(w, CHANGED_SAYS, SAVE_DONE_S), _screen(w)
        w.key("y", delay=0)
        w._read_for(1.5, 0)
        server = _server(w)
        flag.write_text("hold")
        w._read_for(1, 0)
        os.kill(w.proc.pid, signal.SIGHUP)
        w._read_for(1, 0)
        assert w.proc.poll() is None, "the Save did not sleep in the folder"
        _assert_both_texts_kept(tmp_path, "")
        os.kill(server, signal.SIGUSR2)
        assert _ended_with(w) is not None, _screen(w)


# @scenario SC-editor-end-189
@dead_mount
def test_quit_that_saves_into_a_slow_folder_leaves_nothing_in_the_state_folder(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=2 * SAVE_DONE_S)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        _slow(flag, 0.15)
        w.key(ALT_X)
        assert wait_screen(w, SAVE_ALL_SAYS, END_DEADLINE_S), _screen(w)
        w.key(ALT_S, delay=0)
        assert wait_until(w, lambda: _left_in_the_state_folder(tmp_path), END_DEADLINE_S, what="the copies"), _screen(w)
        assert _ended_with(w, SAVE_DONE_S) == 0, _screen(w)
    assert _read(tmp_path / "local.txt").startswith("TWO")
    rescue = os.path.join(str(tmp_path), *STATE_OF_THE_EDITOR, "rescue")
    assert not _left_in_the_state_folder(tmp_path) and not os.listdir(rescue)


# @scenario SC-editor-end-190
@dead_mount
def test_a_save_that_finds_a_slow_folder_full_costs_no_text(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",), env={"DEADFS_OUTLIVES": "1"}) as w:
        _type_into(w, "ONE", "TWO")
        w.key(ALT_WINDOW % 1, delay=0.5)
        _slow(flag, "0.15 full")
        w.key(F2, delay=0)
        assert wait_screen(w, FULL_SAYS, SAVE_DONE_S), _screen(w)
        w.key(ESC)
        os.kill(w.proc.pid, signal.SIGHUP)
        assert _ended_with(w, SLOW_END_S) is not None, _screen(w)
        flag.unlink()
    _assert_both_texts_kept(tmp_path, "")
    assert len(_kept_anywhere(tmp_path, "local.txt")) == 1, "one text, one copy"


# @scenario SC-editor-end-184
@dead_mount
def test_a_save_on_a_slow_folder_that_ended_leaves_no_copy(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=2 * SAVE_DONE_S)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _save_in_a_slow_folder(w, flag, 0.3, 1.5)
        during = _left_in_the_state_folder(tmp_path)
        w.key("Z", delay=0)                  # read once the Save has returned
        assert wait_screen(w, "ZONE", SAVE_DONE_S) or wait_screen(w, "ONEZ", 1), _screen(w)
        assert wait_until(w, lambda: not _left_in_the_state_folder(tmp_path), END_DEADLINE_S,
                          what="the copies to go"), _left_in_the_state_folder(tmp_path)
        assert not _kept_anywhere(tmp_path, "local.txt")
        flag.unlink()
    assert during, "no copy stood beside the Save"


# @scenario SC-editor-end-185
@dead_mount
def test_the_start_after_a_cut_slow_save_names_both_the_file_and_the_copies(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _save_in_a_slow_folder(w, flag, 1, 1)
        assert wait_until(w, lambda: any("cut-saves" in path for path in _left_in_the_state_folder(tmp_path)),
                          END_DEADLINE_S, what="the write of the file to begin"), _screen(w)
        os.kill(w.proc.pid, signal.SIGHUP)
        assert _ended_with(w, SLOW_END_S) is not None, _screen(w)
    monkeypatch.undo()
    with WpeSession(str(tmp_path), "int u;\n", filename="u.c", wait=1.5, cols=160) as w:
        assert wait_screen(w, CUT_SAYS, END_DEADLINE_S), _screen(w)
        w.key("\r", delay=0.5)
        assert wait_screen(w, NEXT_START_SAYS, END_DEADLINE_S), _screen(w)


# @scenario SC-editor-end-186
@dead_mount
@pytest.mark.parametrize("seconds", [0.3, 1])
def test_a_slow_home_folder_does_not_cost_the_local_text(tmp_path, monkeypatch, seconds):
    """The state folder lies on the slow folder too: the local window's copy still stands beside its file, and the
    end stays bounded."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",), env={"XDG_STATE_HOME": str(tmp_path / "mnt")}) as w:
        _save_in_a_slow_folder(w, flag, seconds, 1.5)
        os.kill(w.proc.pid, signal.SIGHUP)
        assert _ended_with(w, SLOW_END_S) is not None, _screen(w)
    assert any(text.startswith("TWO") for text in _kept_anywhere(tmp_path, "local.txt"))


def _state_on_a_mount_of_its_own(tmp_path, monkeypatch):
    """A second folder like the slow one, for the state folder; the flag that slows it."""
    (tmp_path / "home").mkdir()
    flag = tmp_path / "home-slow"
    inner = tmp_path / "wpe"
    inner.write_text("#!/bin/sh\nexec %s \"$@\"\n" % " ".join(shlex.quote(word) for word in (
        sys.executable, "-I", DEADFS, str(tmp_path / "home"), str(flag), str(int(gui_owner.scaled(SAVE_DONE_S))),
        "--", os.path.abspath(wpe_driver.WPE_BIN))))
    inner.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(inner))
    return flag


# @scenario SC-editor-end-191
@dead_mount
def test_a_home_folder_that_is_a_little_slow_does_not_hold_up_the_save(tmp_path, monkeypatch):
    """Quicker than the slow folder, but its copies are hundreds of calls: with eight windows they took 12 seconds."""
    home_flag = _state_on_a_mount_of_its_own(tmp_path, monkeypatch)
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",), env={"XDG_STATE_HOME": str(tmp_path / "home")}) as w:
        _slow(home_flag, 0.02)
        _save_in_a_slow_folder(w, flag, 0.3, 2)
        home_flag.unlink()
        rescue = os.path.join(seen_by(w.proc.pid, str(tmp_path / "home")), "xwpe", "rescue")
        assert not glob.glob(os.path.join(rescue, "*", "*")), "copies were made on a slow home folder"
        os.kill(w.proc.pid, signal.SIGHUP)
        assert _ended_with(w, SLOW_END_S) is not None, _screen(w)
    assert any(text.startswith("TWO") for text in _kept_anywhere(tmp_path, "local.txt"))


# @scenario SC-editor-end-187
@dead_mount
def test_the_end_does_not_write_its_copies_into_a_slow_folder(tmp_path, monkeypatch):
    """No Save runs.  The copy of the slow folder's window goes to the state folder, so the end takes a moment."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        _slow(flag, 1)
        os.kill(w.proc.pid, signal.SIGHUP)
        assert _ended_with(w, SLOW_END_S) is not None, _screen(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    assert _rescued(tmp_path).get("a.txt.ESV", "").startswith("ONE" + TEXT_OF_THE_FILE), _rescued(tmp_path)


# A folder that answers at once and dies inside the Save: tests/deadfs.py keeps the first request of the named
# FUSE operations and every one after it.
FUSE_WRITE, FUSE_FSYNC, FUSE_UNLINK = (16,), (20,), (10,)
FUSE_WRITE_OF_THE_FILE = ("16/2",)          # a.txt itself; the first write of a Save is its .bak


def _dies_at(flag, ops):
    ready = str(flag) + ".new"
    with open(ready, "w") as fh:
        fh.write("at " + " ".join(str(op) for op in ops))
    os.rename(ready, str(flag))


def _asleep_in_the_folder(w, flag):
    assert wait_until(w, lambda: flag.read_text() == "hold", END_DEADLINE_S, what="the call the folder dies in"), \
        _screen(w)


def _assert_both_texts_in_the_state_folder(tmp_path, far_mark):
    kept = _rescued(tmp_path)
    assert kept.get("local.txt.ESV", "").startswith("TWO"), "the local window's text is lost: %s" % kept
    assert any(text.startswith(far_mark) for name, text in kept.items() if name != "local.txt.ESV"), \
        "the saved window's text is lost: %s" % kept


def _killed_in_the_folder(w, server):
    """The editor is killed while it sleeps and the mount goes: nothing of the editor runs any more."""
    os.kill(w.proc.pid, signal.SIGKILL)
    os.kill(server, signal.SIGKILL)
    assert _ended_with(w) is not None, _screen(w)


def _assert_the_next_start_offers_the_copies(tmp_path, monkeypatch):
    monkeypatch.undo()
    with WpeSession(str(tmp_path), "int u;\n", filename="u.c", wait=1.5, cols=160) as w:
        assert wait_until(w, lambda: NEXT_START_SAYS in _screen(w) or CUT_SAYS in _screen(w), END_DEADLINE_S,
                          what="the word of the next start"), _screen(w)
        if NEXT_START_SAYS not in _screen(w):
            w.key("\r", delay=0.5)
        assert wait_screen(w, NEXT_START_SAYS, END_DEADLINE_S), _screen(w)


# @scenario SC-editor-end-194
@dead_mount
@pytest.mark.parametrize("name", ["mnt/a.txt", "link.txt"], ids=["in-the-folder", "local-link-into-it"])
@pytest.mark.parametrize("ops", [FUSE_WRITE, FUSE_WRITE_OF_THE_FILE, FUSE_FSYNC],
                         ids=["backup-write", "file-write", "fsync"])
def test_a_quick_folder_that_dies_inside_a_save_costs_no_text(tmp_path, monkeypatch, ops, name):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    os.symlink("mnt/a.txt", str(tmp_path / "link.txt"))
    # a Save of a set-user-ID file waits for the disk before it gives the bit back
    setuid = {"DEADFS_MODE": "4755"} if ops == FUSE_FSYNC else {}
    with _session(tmp_path, "local.txt", (name,), env=setuid, expect_crash=signal.SIGKILL) as w:
        _type_into(w, "ONE", "TWO")
        w.key(ALT_WINDOW % 1, delay=0.5)
        server = _server(w)
        _dies_at(flag, ops)
        w.key(F2, delay=0)
        _asleep_in_the_folder(w, flag)
        _assert_both_texts_in_the_state_folder(tmp_path, "ONE")
        _killed_in_the_folder(w, server)
    _assert_both_texts_in_the_state_folder(tmp_path, "ONE")
    _assert_the_next_start_offers_the_copies(tmp_path, monkeypatch)


# @scenario SC-editor-end-195
@dead_mount
def test_the_terminal_closes_on_a_save_asleep_in_a_folder_that_was_quick(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        w.key(ALT_WINDOW % 1, delay=0.5)
        server = _server(w)
        _dies_at(flag, FUSE_WRITE)
        w.key(F2, delay=0)
        _asleep_in_the_folder(w, flag)
        os.kill(w.proc.pid, signal.SIGHUP)
        w._read_for(1, 0)
        assert w.proc.poll() is None, "the Save did not sleep in the folder"
        _assert_both_texts_in_the_state_folder(tmp_path, "ONE")
        os.kill(server, signal.SIGUSR2)
        assert _ended_with(w) is not None, _screen(w)


# @scenario SC-editor-end-196
@dead_mount
@pytest.mark.parametrize("ops", [FUSE_WRITE, FUSE_UNLINK], ids=["write", "old-copy-taken-away"])
def test_a_quick_folder_that_dies_inside_an_autosave_costs_no_text(tmp_path, monkeypatch, ops):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    _autosave_at_two_changes(tmp_path)
    with _session(tmp_path, "local.txt", ("mnt/a.txt",), expect_crash=signal.SIGKILL) as w:
        w.key(ALT_WINDOW % 2, delay=0.5)
        w.key("TWO", delay=0.4)
        w.key(ALT_WINDOW % 1, delay=0.5)
        server = _server(w)
        if ops == FUSE_UNLINK:
            w.key("ON", delay=1)             # the first .ASV is a new file: the next one takes it away first
        _dies_at(flag, ops)
        w.key("ONE", delay=0)
        _asleep_in_the_folder(w, flag)
        _assert_both_texts_in_the_state_folder(tmp_path, "O")
        _killed_in_the_folder(w, server)
    _assert_the_next_start_offers_the_copies(tmp_path, monkeypatch)


def _rescue_folder(tmp_path):
    """The folder of the copies in the state folder.  It is there once a copy was made, empty once it went."""
    return os.path.join(str(tmp_path), *STATE_OF_THE_EDITOR, "rescue")


# @scenario SC-editor-end-197
@dead_mount
def test_a_save_into_a_quick_folder_that_ends_well_leaves_no_copy(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F2, delay=1.5)
        w.key("Z", delay=1)
        far = os.path.join(seen_by(w.proc.pid, str(tmp_path / "mnt")), "a.txt")
        assert _read(far).startswith("ONE")
        assert os.path.isdir(_rescue_folder(tmp_path)), "no copy was made ahead of the Save"
        assert not _left_in_the_state_folder(tmp_path), _left_in_the_state_folder(tmp_path)
        assert not _kept_anywhere(tmp_path, "local.txt")
    assert not flag.exists()


# @scenario SC-editor-end-198
def test_a_save_into_a_local_folder_makes_no_copy(tmp_path):
    (tmp_path / "other.txt").write_text("other\n")
    (tmp_path / "sub").mkdir()
    os.symlink("../other.txt", str(tmp_path / "sub" / "link.txt"))
    with WpeSession(str(tmp_path), "local text\n", filename="local.txt", args=("sub/link.txt",), cols=100) as w:
        _type_into(w, "ONE", "TWO")
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F2, delay=1.5)
        assert _read(tmp_path / "other.txt").startswith("ONE"), _screen(w)
        assert not os.path.exists(_rescue_folder(tmp_path)), "a copy was made for a local folder"
