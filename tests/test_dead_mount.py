"""A file whose folder stopped answering (a dead network mount) and nothing changed: the editor still closes it and ends.

The folder is a FUSE folder of tests/deadfs.py, mounted in namespaces of the editor's own: while a flag file is there,
a stat, open or read on it sleeps in the kernel.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_dead_mount.py
"""
import os
import shlex
import sys

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import wpe_driver  # noqa: E402
from host_tools import needs  # noqa: E402
from wpe_driver import WpeSession, wait_screen, wait_until  # noqa: E402

pytestmark = needs("fact:fuse-mount", "unshare")

CTRL_W = "\x17"                    # Close the active window
ALT_X = "\x1bx"                    # Quit
DEADFS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "deadfs.py")
TEXT_OF_THE_FILE = "alpha one"
END_DEADLINE_S = 10                # the editor has closed or ended this long after the key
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


def _open_the_file(tmp_path):
    """The editor on mnt/a.txt, unchanged.  The seed lies under the mount, where the editor never sees it."""
    return WpeSession(str(tmp_path), "under the mount\n", filename="mnt/a.txt",
                      env_extra={"XWPE_TEST_TOOLS": "unshare"})


def _ended_with(w):
    """The editor's exit status, or None when it did not end in time."""
    if wait_until(w, lambda: w.proc.poll() is not None, END_DEADLINE_S, what="the editor to end"):
        return w.proc.poll()
    return None


# @scenario SC-editor-end-141
def test_quit_ends_with_an_unchanged_file_of_a_dead_mount(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _open_the_file(tmp_path) as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), "\n".join(w.display())
        flag.touch()
        w.key(ALT_X)
        assert _ended_with(w) == 0, "\n".join(w.display(drain=0))


# @scenario SC-editor-end-142
def test_closing_the_window_of_a_dead_mount_leaves_an_editor_that_answers(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _open_the_file(tmp_path) as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), "\n".join(w.display())
        flag.touch()
        w.key(CTRL_W)
        assert wait_until(w, lambda: TEXT_OF_THE_FILE not in "\n".join(w.display(drain=0)), END_DEADLINE_S,
                          what="the window to close"), "\n".join(w.display(drain=0))
        w.key(ALT_X)
        assert _ended_with(w) == 0, "\n".join(w.display(drain=0))
