"""Quick Open, Grep and the File Manager in a project of several network mounts, each dying by itself.

The mounts are those of tests/deadfs.py, each with a flag file of its own, so one lives beside others that are dead.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_far_walks.py
"""
import os
import shlex
import signal
import sys

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import wpe_driver  # noqa: E402
from procinfo import command_line, descendants  # noqa: E402
from test_dead_mount import (ALT, ALT_S, ALT_X, CTRL_P, DEADFS, END_DEADLINE_S, ESC, ONE_WAIT_S,  # noqa: E402
                             PAST_A_FRESH_SILENCE_S, WALK_WAIT_S, _ended_with, _screen, _seconds_to_show, _session,
                             dead_mount)
from wpe_driver import wait_screen  # noqa: E402

LIFE_S = 90
LEFT_OUT = "folder not answering"
LONGEST_NAME = "m" * 255


def _editor_over_mounts(tmp_path, monkeypatch, names):
    """The editor in a project where each of @names, made in this order, is a mount; the flag that kills each."""
    flags = {name: tmp_path / ("dead%d" % number) for number, name in enumerate(names)}
    (tmp_path / "starter").mkdir()
    words = ["unshare", "-Urm"]
    for name in names:
        if not any(name.startswith(outer + "/") for outer in names):
            (tmp_path / name).mkdir(parents=True)
        words += [sys.executable, "-I", DEADFS, str(tmp_path / name), str(flags[name]),
                  str(int(gui_owner.scaled(LIFE_S))), "--"]
    words.append(os.path.abspath(wpe_driver.WPE_BIN))
    starter = tmp_path / "starter" / "wpe"
    starter.write_text("#!/bin/sh\nexec %s \"$@\"\n" % " ".join(shlex.quote(word) for word in words))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))
    return flags


def _editor(tmp_path):
    (tmp_path / "wanted.txt").write_text("needle\n")
    return _session(tmp_path, "local.txt", env={"XWPE_KEYS": "modern"})


def _quick_open(w, words, seconds=ONE_WAIT_S, says=LEFT_OUT):
    """Quick Open with @words typed: the screen.  Within @seconds of the key the list is
    there and, unless @says is None, its title says @says."""
    since = gui_owner.Stopwatch()
    w.key(CTRL_P, delay=0.1)
    _seconds_to_show(w, "wanted.txt", WALK_WAIT_S)
    if says is not None:
        _seconds_to_show(w, says, WALK_WAIT_S)
    took = since.took()
    assert took < gui_owner.scaled(seconds), "%.1f s\n%s" % (took, _screen(w))
    w.key(words, delay=0.5)
    return _screen(w)


def _leave(w):
    w.key(ESC, delay=0.5)
    w.key(ALT_X)
    assert _ended_with(w) == 0, _screen(w)


def _server_of(w, tmp_path, name):
    """The process that serves the mount @name."""
    for pid in descendants(w.proc.pid) + [w.proc.pid]:
        words = command_line(pid)
        if DEADFS in words and str(tmp_path / name) in words:
            return pid
    raise AssertionError("no server of " + name)


@dead_mount
def test_the_live_mount_among_eight_is_listed(tmp_path, monkeypatch):
    names = ["mnt%d" % number for number in range(1, 9)]
    flags = _editor_over_mounts(tmp_path, monkeypatch, names)
    with _editor(tmp_path) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        for name in names:
            if name != "mnt5":
                flags[name].touch()
        shown = _quick_open(w, "a.txt")
        assert "mnt5/a.txt" in shown and LEFT_OUT in shown, shown
        _leave(w)


@dead_mount
@pytest.mark.parametrize("dies", ["mnt", "mnt/d1"], ids=["outer", "inner"])
def test_a_mount_inside_a_mount(tmp_path, monkeypatch, dies):
    """One of the two dies: what the other still gives is listed, and nothing sleeps."""
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["mnt", "mnt/d1"])
    with _editor(tmp_path) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flags[dies].touch()
        shown = _quick_open(w, "a.txt")
        assert LEFT_OUT in shown, shown
        assert ("mnt/a.txt" in shown) == (dies != "mnt"), shown
        assert "mnt/d1/a.txt" not in shown, shown
        _leave(w)


@dead_mount
def test_a_dead_mount_with_the_longest_name(tmp_path, monkeypatch):
    flags = _editor_over_mounts(tmp_path, monkeypatch, [LONGEST_NAME])
    with _editor(tmp_path) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flags[LONGEST_NAME].touch()
        assert LEFT_OUT in _quick_open(w, "a"), _screen(w)
        _leave(w)


@dead_mount
@pytest.mark.parametrize("looks", [1, 5])
def test_a_folder_mounted_anew_is_listed_again(tmp_path, monkeypatch, looks):
    """However often the dead mount was looked for, the one in its place is found by the next Quick Open."""
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["mnt"])
    with _editor(tmp_path) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flags["mnt"].touch()
        for _ in range(looks):
            assert LEFT_OUT in _quick_open(w, "a"), _screen(w)
            w.key(ESC, delay=PAST_A_FRESH_SILENCE_S)
        os.kill(_server_of(w, tmp_path, "mnt"), signal.SIGUSR1)
        w._read_for(2, 2)
        shown = _quick_open(w, "a.txt", says=None)
        assert "mnt/a.txt" in shown and LEFT_OUT not in shown, shown
        _leave(w)


@dead_mount
def test_a_folder_a_little_slower_than_the_wait_is_listed(tmp_path, monkeypatch):
    """Slow is not dead: the rest of the list is there at once, the slow folder follows."""
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["mnt"])
    with _editor(tmp_path) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flags["mnt"].write_text("slow 2.1")
        _quick_open(w, "a.txt")
        _seconds_to_show(w, "mnt/a.txt", WALK_WAIT_S)
        assert "left out" not in _screen(w), _screen(w)
        _leave(w)


@dead_mount
def test_grep_passes_a_file_bound_from_a_dead_mount(tmp_path, monkeypatch):
    """A single file mounted into the project (a container's) is no folder: Grep must not open it and sleep."""
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["mnt"])
    inner = tmp_path / "wpe"
    inner.write_text("#!/bin/sh\nmount --bind %s %s\nexec %s \"$@\"\n" % (
        shlex.quote(str(tmp_path / "mnt" / "a.txt")), shlex.quote(str(tmp_path / "bound.txt")),
        shlex.quote(os.path.abspath(os.environ.get("WPE_BIN", "wpe")))))
    inner.chmod(0o755)
    starter = tmp_path / "starter" / "wpe"
    words = starter.read_text().rsplit(" ", 2)
    starter.write_text("%s %s \"$@\"\n" % (words[0], shlex.quote(str(inner))))
    (tmp_path / "bound.txt").write_text("")
    (tmp_path / "wanted.txt").write_text("needle\n")
    with _session(tmp_path, "local.txt", env={"XWPE_TEST_TOOLS": "unshare mount"}) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flags["mnt"].touch()
        w.key(ALT.FILE, "g", delay=1.0)
        w.key("needle", delay=0.3)
        w.key(ALT_S, delay=0.3)
        w.key("\r", delay=0.1)
        assert _seconds_to_show(w, "Grep (incomplete)", WALK_WAIT_S) < gui_owner.scaled(ONE_WAIT_S), _screen(w)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)
