"""A command the assistant runs sees only the processes of its own sandbox.

It has a process namespace of its own: the editor, the user's other programs
and the desktop are not there to signal, and what the command leaves running
when it ends is ended with it.  (The old shape: a `nohup` daemon outlived the
tool call, and the editor's neighbours were visible.)

Rows make what they look for: a process of the same user (the test's own
witness, as foreign to the command as the editor is: the editor's number is
only known once it runs, after the command was fixed), which says itself
whether the command's signal reached it, and a background command that holds
a lock the test can take once the command's processes are gone.  A tree with
no sandbox signals the witness and keeps the daemon, so each row is red there.
"""
import fcntl
import subprocess
import sys

import pytest
from contain_support import run_commands
from build_config import requires
from host_tools import needs
from wpe_driver import wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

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


# The witness: a process of the user's that the command is told to signal.  It
# blocks SIGURG, so a signal that reaches it stays pending, says "ready", and on
# a line from the row says whether the signal came.  SIGURG because a process of
# the command's own namespace that happens to have the same number (the row's
# numbers are small when pytest itself runs in a process namespace) ignores it.
WITNESS_PROGRAM = (
    "import signal, sys\n"
    "signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGURG})\n"
    "print('ready', flush=True)\n"
    "sys.stdin.readline()\n"
    "print('signalled' if signal.SIGURG in signal.sigpending() else 'untouched', flush=True)\n")
WITNESS_READY = "ready"
WITNESS_UNTOUCHED = "untouched"
WITNESS_ASK_S = 10


def _witness_started():
    """Start the witness and wait for its "ready"; the process."""
    witness = subprocess.Popen([sys.executable, "-I", "-c", WITNESS_PROGRAM], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, text=True)
    assert witness.stdout.readline().strip() == WITNESS_READY, "the witness did not start"
    return witness


def _witness_verdict(witness):
    """Ask the witness whether the signal came, and let it end: "signalled" or "untouched"."""
    out, _ = witness.communicate("ask\n", timeout=WITNESS_ASK_S)
    return out.strip()


# @scenario SC-ai-contain-58
def test_a_process_of_the_user_is_not_one_the_command_can_signal(tmp_path):
    """The command signals a process of the user's by its number.  The answer is read from that
    process, not from the command: inside the command's own namespace the number may name another
    process (when the row itself runs in a process namespace), which proves nothing either way."""
    witness = _witness_started()
    try:
        outs, trace, done = run_commands(tmp_path, ["kill -s URG %d" % witness.pid])
        verdict = _witness_verdict(witness)
    finally:
        if witness.poll() is None:
            witness.kill()
            witness.wait()
    assert done, trace
    assert verdict == WITNESS_UNTOUCHED, \
        "the command signalled a process of the user's (%s): %s" % (verdict, outs[0])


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
