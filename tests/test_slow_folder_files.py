"""The File Manager in a folder that answers each call half a second late (a network folder): the bottom row says
what goes on, Esc stops it before anything was changed, and no file is lost or handled twice.

The folder is the FUSE folder of tests/deadfs.py.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_slow_folder_files.py
"""
import os

import pytest

pytest.importorskip("pyte")

from procinfo import seen_by  # noqa: E402
from test_dead_mount import (ALT_X, END_DEADLINE_S, ESC, _editor_over_dead_mount, _ended_with, _screen,  # noqa: E402
                             _session, dead_mount)
from test_dead_mount_work import _listed_by_the_file_manager  # noqa: E402
from test_slow_folder_end import _slow  # noqa: E402
from wpe_driver import wait_screen, wait_until  # noqa: E402

LATE_S = 0.5                       # each answer of the folder
SAID_S = 6                         # some calls of that length: the row names the work long before its end
WHOLE_S = 40                       # the whole operation and the list read again
FM_FILES = "\x1bf"
STOPPED = "Stopped:"
NAMES = ["a.txt", "b.txt", "d1", "d2", "many"]
# the key of the action, the name typed for the new file (None: none is asked), its row, what the folder holds after it
ACTIONS = {
    "copy": ("\x1bo", "new.txt", "Copy", sorted(NAMES + ["new.txt"])),
    "move": ("\x1bm", "new.txt", "Move", sorted(NAMES[1:] + ["new.txt"])),
    "link": ("\x1bl", "new.txt", "Link", sorted(NAMES + ["new.txt"])),
    "remove": ("\x1br", None, "Remove", NAMES[1:]),
    "mkdir": ("\x1bk", None, "Folders",sorted(NAMES + ["new.dir"])),
}


def _start_in_the_slow_folder(w, tmp_path, flag, action):
    """The action @action is taken on a.txt of the folder, which is slow from the last key on."""
    key, name, _, _ = ACTIONS[action]
    _listed_by_the_file_manager(w, tmp_path / "mnt", "a.txt")
    w.key(FM_FILES, delay=0.5)
    w.key("a.txt", delay=0.5)
    if name is not None:
        w.key(key, delay=1)
        w.key(str(tmp_path / "mnt" / name), delay=0.5)
    _slow(flag, LATE_S)
    w.key("\r" if name is not None else key, delay=0)


def _held(w, tmp_path, flag):
    """What the folder holds, once it is quick again."""
    if flag.exists():
        flag.unlink()
    return sorted(os.listdir(seen_by(w.proc.pid, str(tmp_path / "mnt"))))


def _leave(w):
    """The folder is quick again: the boxes and the File Manager close and the editor ends."""
    for _ in range(3):
        if "File-Manager" in _screen(w):
            w.key(ESC, delay=0.8)
    assert "File-Manager" not in _screen(w), _screen(w)
    w.key(ALT_X, delay=0.5)
    if "Quit xwpe?" in _screen(w):                 # the wastebasket holds the file Remove took
        w.key("\r")
    assert _ended_with(w) == 0, _screen(w)


# @scenario SC-editor-end-199
@dead_mount
@pytest.mark.parametrize("action", sorted(ACTIONS))
def test_an_action_in_a_slow_folder_is_said_and_done_once(tmp_path, monkeypatch, action):
    """The key is pressed twice more meanwhile."""
    key, name, row, after = ACTIONS[action]
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=90)
    with _session(tmp_path, "local.txt", env={"DEADFS_NAMES": "1"}) as w:
        _start_in_the_slow_folder(w, tmp_path, flag, action)
        for _ in range(2):
            w._read_for(0.3, 0)                   # pressed again because nothing seems to happen: not type-ahead
            w.key("\r" if name is not None else key, delay=0.2)
        assert wait_screen(w, row + ", ", SAID_S), _screen(w)
        assert wait_until(w, lambda: _all_there(w, tmp_path, after), WHOLE_S, what="the action to be done"), _screen(w)
        assert _held(w, tmp_path, flag) == after
        w._read_for(2, 0)
        assert _held(w, tmp_path, flag) == after, "a key pressed meanwhile did something more:\n" + _screen(w)
        _leave(w)


def _all_there(w, tmp_path, after):
    return sorted(os.listdir(seen_by(w.proc.pid, str(tmp_path / "mnt")))) == after


# @scenario SC-editor-end-200
@dead_mount
@pytest.mark.parametrize("action", sorted(ACTIONS))
def test_esc_stops_an_action_in_a_slow_folder_before_it_changes_anything(tmp_path, monkeypatch, action):
    """Esc in the first calls, while the folder and the file are still looked at."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=90)
    with _session(tmp_path, "local.txt", env={"DEADFS_NAMES": "1"}) as w:
        _start_in_the_slow_folder(w, tmp_path, flag, action)
        w._read_for(LATE_S, 0)                    # a moment inside the first look, not a wait to be stretched
        w.key(ESC, delay=0)
        assert wait_screen(w, STOPPED, END_DEADLINE_S), _screen(w)
        assert _held(w, tmp_path, flag) == NAMES
        _leave(w)
