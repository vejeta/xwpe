"""The write of the repository's settings after the user's yes, when something goes wrong beside it.

The process that holds git's lock is killed, his own git comes in the middle, the folder takes no new file, the
disk is full, the settings are a link.  The settings are the old ones or the new ones, whole, no lock stays, and
what git answers is what happened.  tests/test_gitlock.c holds the process that keeps the lock by itself.
"""
import os
import shlex
import signal
import stat
import subprocess
import threading

import pytest

import wpe_driver
from build_config import requires
from host_tools import needs
from test_ai_contain_host_git_held import WAIT_S, home   # noqa: F401 (home is a fixture)
from test_ai_git_asked import ADD, _asking, _box, _done
from test_ai_git_hands import _works
from wpe_driver import wait_until

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

ADD_AND_TELL = ADD + "; echo act=$?; git remote | tr '\\n' ' '"
STOPPED = ("T", "t")


def _state(pid):
    """The state letter, the parent and the session of the process @pid."""
    with open("/proc/%d/stat" % pid) as fh:
        words = fh.read().rsplit(")", 1)[1].split()
    return words[0], int(words[1]), int(words[3])


def _children(pid):
    with open("/proc/%d/task/%d/children" % (pid, pid)) as fh:
        return [int(word) for word in fh.read().split()]


def _stop_at_the_lock(pid, lock, over, stopped):
    """Hold the editor @pid still as soon as the file @lock is there; give up when @over is set."""
    while not over.is_set():
        if os.path.exists(lock):
            os.kill(pid, signal.SIGSTOP)
            stopped.set()
            return


def _holder(pid):
    """The child of the editor @pid that is in a session of its own and holds the lock, two pipes and nothing else."""
    found = []
    for child in _children(pid):
        try:
            held = [os.readlink("/proc/%d/fd/%s" % (child, fd)) for fd in os.listdir("/proc/%d/fd" % child)]
        except OSError:
            continue
        held = [name for name in held if not name.endswith("/.git/config.lock")]
        if _state(child)[2] == child and len(held) == 2 and all(name.startswith("pipe:") for name in held):
            found.append(child)
    return found


@pytest.mark.parametrize("killed", [False, True], ids=["his-git", "holder-killed"])
def test_the_editor_held_still_under_the_lock(tmp_path, home, killed):
    """In the middle of the write his own git is told that the settings are locked, and nothing else goes wrong;
    the holder of the lock has no terminal and no pipe of the assistant.  Killed there, it leaves no lock."""
    run, config = _asking(tmp_path, home, ADD_AND_TELL)
    lock, over, stopped = str(run.ws / ".git" / "config.lock"), threading.Event(), threading.Event()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        watcher = threading.Thread(target=_stop_at_the_lock, args=(s.proc.pid, lock, over, stopped))
        watcher.start()
        s.key("y", delay=0)
        seen = stopped.wait(WAIT_S)
        over.set()
        watcher.join()
        try:
            assert seen, "the lock was never seen"
            assert wait_until(s, lambda: _state(s.proc.pid)[0] in STOPPED, WAIT_S, what="the editor to stand still")
            holder = _holder(s.proc.pid)
            if os.path.exists(lock):
                assert len(holder) == 1, holder
                his = subprocess.run(["git", "config", "his.word", "x"], cwd=run.ws, capture_output=True, text=True)
                assert his.returncode != 0 and "lock" in his.stderr, his.stderr
                if killed:
                    os.kill(holder[0], signal.SIGKILL)
        finally:
            os.kill(s.proc.pid, signal.SIGCONT)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and "up" in out, out
    assert config.read_text().count('[remote "up"]') == 1
    _works(run.ws)


def test_a_folder_that_takes_no_new_file_is_told(tmp_path, home):
    run, config = _asking(tmp_path, home, ADD_AND_TELL)
    before, folder = config.read_text(), run.ws / ".git"
    mode = stat.S_IMODE(folder.stat().st_mode)
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        folder.chmod(0o555)
        try:
            s.key("y", delay=0.8)
            out = _done(run, s)
        finally:
            folder.chmod(mode)
        run.end_engine(s)
    assert "could not be locked: Permission denied" in out and "act=0" not in out, out
    assert config.read_text() == before
    _works(run.ws)


@pytest.mark.parametrize("where", ["../shared.config", "real.config"], ids=["outside", "beside"])
def test_settings_that_are_a_link(tmp_path, home, where):
    """.git/config is a link to a file: the box names that file, a yes writes it, and the link stays one."""
    run, config = _asking(tmp_path, home, ADD_AND_TELL)
    real = (run.ws / ".git" / where).resolve()
    config.rename(real)
    config.symlink_to(where)
    with run.editor(rows=50, cols=200) as s:
        run.ask(s)
        box = "".join(line.strip("│║ ") for line in _box(run, s).splitlines())
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "are a link" in box and real.name in box, box
    assert config.is_symlink() and '[remote "up"]' in real.read_text() and "act=0" in out, out + real.read_text()
    assert not os.path.lexists(str(real) + ".lock")


#: The folder .git on a disk of its own, which the command fills before it changes the settings.
FULL = ("head -c 9000000 /dev/zero > .git/fill 2>/dev/null; echo filled=$?; " + ADD + "; echo act=$?; "
        "cat .git/config; ls .git; : > .git/fill; " + ADD + "; echo again=$?")
SMALL_DISK = ("cp -a \"$0/.git\" \"$0/.was\" && mount -t tmpfs -o size=4m,mode=700 none \"$0/.git\" && "
              "cp -a \"$0/.was/.\" \"$0/.git/\" && exec \"$@\"")


def test_a_full_disk_leaves_the_old_settings(tmp_path, home, monkeypatch):
    run, config = _asking(tmp_path, home, FULL)
    before = config.read_text()
    (tmp_path / "starter").mkdir()
    starter = tmp_path / "starter" / "wpe"
    starter.write_text("#!/bin/sh\nexec unshare -Urm /bin/sh -c %s %s %s \"$@\"\n" % (
        shlex.quote(SMALL_DISK), shlex.quote(str(run.ws)), shlex.quote(os.path.abspath(wpe_driver.WPE_BIN))))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))
    run.env["XWPE_TEST_TOOLS"] = "unshare mount"
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.key("y", delay=0.8)
        _box(run, s, count=2)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    first, second = out.split("act=", 1)
    assert "filled=1" in first and not second.startswith("0"), out
    assert before in second and "config.lock" not in second and "again=0" in second, out
