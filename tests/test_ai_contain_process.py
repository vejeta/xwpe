"""A command the assistant runs sees only the processes of its own sandbox.

It has a process namespace of its own: the editor, the user's other programs
and the desktop are not there to signal, and what the command leaves running
when it ends is ended with it.  (The old shape: a `nohup` daemon outlived the
tool call, and the editor's neighbours were visible.)

Rows make what they look for: the number of a process of the same user (the
test's own, as foreign to the command as the editor is: the editor's number
is only known once it runs, after the command was fixed) and a background
command that holds a lock the test can take once the command's processes are
gone.  A tree with no sandbox finds the process and keeps the daemon, so each
row is red there.
"""
import fcntl
import os

import pytest
from contain_support import (python_command, install_probe, run_commands, probe_lines,
                             must_have_sandbox)
from wpe_driver import wait_until

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")

LOCK_NAME = "bg.lock"
LOCK_WAIT_S = 6
BACKGROUND_S = 40           # a leaked daemon ends by itself (SIGALRM) soon after the row

# The daemon: forks a child that makes its own session, closes the command's
# output (so the tool call can end), takes the lock and tells its parent; the
# parent prints "1" once the lock is held and ends.  The child then waits for
# SIGALRM, a signal, with no clock of the row's own.
DAEMON_PROGRAM = (
    "import fcntl, os, signal\n"
    "r, w = os.pipe()\n"
    "if os.fork() == 0:\n"
    "    os.setsid()\n"
    "    null = os.open('/dev/null', os.O_RDWR)\n"
    "    os.dup2(null, 1); os.dup2(null, 2)\n"
    "    f = open(%r, 'w')\n"
    "    fcntl.flock(f, fcntl.LOCK_EX)\n"
    "    os.write(w, b'1')\n"
    "    signal.alarm(%d)\n"
    "    signal.pause()\n"
    "else:\n"
    "    os.read(r, 1)\n"
    "    print(1)\n")


def _lock_is_free(path):
    """Can the test take the lock the background command held (it is gone)?"""
    with open(path, "a") as fh:
        try:
            fcntl.flock(fh, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return True
        except OSError:
            return False


# @scenario SC-ai-contain-58
def test_a_process_of_the_user_is_not_one_the_command_can_signal(tmp_path):
    install_probe(tmp_path)
    mine = os.getpid()
    outs, trace, done = run_commands(tmp_path, [python_command(tmp_path, "kill", str(mine))])
    answer = probe_lines(outs[0]).get("kill %d" % mine, "no line")
    assert done, trace
    assert answer.split()[0] == "absent", \
        "the command could see a process of the user's: %s" % answer


# @scenario SC-ai-contain-59
def test_a_process_the_command_leaves_running_ends_with_it(tmp_path):
    program = tmp_path / "daemon.py"
    program.write_text(DAEMON_PROGRAM % (str(tmp_path / LOCK_NAME), BACKGROUND_S))
    free = {}

    def lock_after_the_call(s):
        free["yes"] = wait_until(s, lambda: _lock_is_free(str(tmp_path / LOCK_NAME)),
                                 LOCK_WAIT_S, what="the daemon's lock to be free")

    outs, trace, done = run_commands(tmp_path, ["python3 %s" % program],
                                     session=lock_after_the_call)
    assert done, trace
    assert "1" in outs[0], "the background command never held its lock:\n" + outs[0]
    assert free.get("yes"), "a process the command left running outlived the tool call"


# @scenario SC-ai-contain-60
def test_the_command_sees_its_own_few_processes_only(tmp_path):
    outs, trace, done = run_commands(tmp_path, ["ps -e -o pid=,comm="])
    lines = [l.split() for l in outs[0].splitlines() if l.split()]
    assert done, trace
    assert lines, "ps printed nothing:\n" + outs[0]
    names = {l[1] for l in lines if len(l) > 1}
    assert "wpe" not in names and "xwpe" not in names, \
        "the command saw the editor in its process list:\n" + outs[0]
    assert len(lines) < 20, "the command saw %d processes, not its sandbox's own:\n%s" % (
        len(lines), outs[0])
