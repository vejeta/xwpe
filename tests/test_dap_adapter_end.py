"""A debug adapter that is killed during a session is told to the user once.

An adapter that answers the whole start and then never reports a stop (the
program runs on) is killed from outside.  Its output is held open by nothing
here, but the editor must not depend on that: the end is told from the owner of
the process, so the session ends with the line that names how it ended, at
once, and the editor takes keys again.  The line is read once.  The terminal
row; the graphical twins are tests/x11/test_dap_adapter_end.py and
tests/wayland/test_dap_adapter_end.py.
"""
import os
import signal

from wpe_driver import ALT, WpeSession, wait_until
from test_debugger_ends import _messages_above_status_row
from test_signal_save import (ADAPTER_TURN_S, CTRL_G, DAP_RUST_PROG, DEBUGGER_START_S,
                              adapter_answered, never_stopping_adapter_env)

ADAPTER_NAME = "gdb"           # the stand-in is first on PATH under this name
DIED_WORDS = "gdb ended unexpectedly"
SAID_S = 10


def _children_named(parent, name):
    """The PIDs of the processes @parent started whose command is @name."""
    found = []
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open("/proc/%s/stat" % entry) as fh:
                stat = fh.read()
        except OSError:
            continue
        comm = stat[stat.find("(") + 1:stat.rfind(")")]
        fields = stat[stat.rfind(")") + 2:].split()
        if int(fields[1]) == parent and (comm == name or comm.startswith("python")):
            found.append(int(entry))
    return found


HOLDER = ("import os, time\n"
          "if os.fork() == 0:\n"
          "    time.sleep(%d)          # keeps the adapter's output open after it is killed\n"
          "    os._exit(0)\n")
HOLDER_LIFETIME_S = 25
READ_LOOP = "inp = sys.stdin.buffer"


def adapter_with_a_holder(tmp_path):
    """The never stopping adapter, with a process it left behind that keeps
    its output open: no end of file comes when the adapter is killed."""
    env = never_stopping_adapter_env(tmp_path)
    path = os.path.join(env["PATH"].split(":")[0], ADAPTER_NAME)
    with open(path) as fh:
        text = fh.read()
    with open(path, "w") as fh:
        fh.write(text.replace(READ_LOOP, HOLDER % HOLDER_LIFETIME_S + READ_LOOP, 1))
    return env


# @scenario SC-debug-90
def test_an_adapter_killed_during_the_session_is_told_once(tmp_path):
    with WpeSession(str(tmp_path), DAP_RUST_PROG, filename="main.rs",
                    env_extra=adapter_with_a_holder(tmp_path)) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: adapter_answered(tmp_path, "configurationDone"),
                          DEBUGGER_START_S, what="the adapter to answer configurationDone",
                          turn_s=ADAPTER_TURN_S), "\n".join(w.display())
        pids = _children_named(w.proc.pid, ADAPTER_NAME)
        assert pids, "no adapter child of the editor was found"
        for pid in pids:
            os.kill(pid, signal.SIGKILL)
        assert wait_until(w, lambda: DIED_WORDS in "\n".join(w.display()), SAID_S,
                          what="the line that says the adapter ended",
                          turn_s=ADAPTER_TURN_S), \
            "the end was not told:\n%s" % "\n".join(w.display())
        w._drain(1.0)
        assert _messages_above_status_row(w).count("ended unexpectedly") == 1, \
            "the end was not said exactly once:\n" + "\n".join(w.display())
        assert w.alive(), "the editor ended"
