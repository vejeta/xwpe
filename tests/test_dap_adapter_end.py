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
import shutil
import signal
import sys

import pytest

import procinfo
from host_tools import gdb_program, needs
from wpe_driver import ALT, WpeSession, expect_until, wait_until
from test_debugger_ends import _messages_above_status_row
from test_signal_save import (ADAPTER_TURN_S, CTRL_G, DAP_RUST_PROG, DEBUGGER_START_S,
                              adapter_answered, never_stopping_adapter_env)

ADAPTER_NAME = gdb_program()   # the stand-in is first on PATH under this name
DIED_WORDS = "gdb ended unexpectedly"
SAID_S = 10


def _children_of(parent):
    """The PIDs of the processes @parent started and that still run: the
    stand-in adapter, the only child the editor has here."""
    return [pid for pid, (ppid, state) in procinfo.process_table().items()
            if ppid == parent and state != procinfo.ZOMBIE]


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
        pids = _children_of(w.proc.pid)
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


# A "gdb" first on PATH that runs the real one and writes down how it ended.
# A limit of 1 on the core size keeps a failing run out of the system's cores.
ENDS_NAME = "gdb.ends"
RECORDING_GDB = """#!%s
import resource, subprocess, sys
resource.setrlimit(resource.RLIMIT_CORE, (1, 1))
status = subprocess.call([%r] + sys.argv[1:])
if "--interpreter=dap" in sys.argv:
    with open(%r, "a") as ends:
        ends.write("%%d\\n" %% status)
sys.exit(abs(status))
"""
SHORT_PROG = "fn main() {\n    println!(\"hi\");\n}\n"
FIRST_STOP_LINE = 2            # a first Run stops in main
CTRL_F2 = "\x1b[1;5Q"          # Debug > Quit from the keyboard
QUIT_ASKED = "Quit Debugger ?"
ALT_X = "\033x"                # quit the editor
GDB_END_S = 90                 # rustc, gdb's start and its end


def recording_gdb_env(tmp_path):
    """The environment in which gdb's DAP sessions leave their wait status."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    ends = tmp_path / ENDS_NAME
    wrapper = bindir / ADAPTER_NAME
    wrapper.write_text(RECORDING_GDB % (sys.executable, shutil.which(ADAPTER_NAME), str(ends)))
    wrapper.chmod(0o755)
    return {"XWPE_DAP_ADAPTER": "gdb",
            "PATH": "%s:%s" % (bindir, os.environ.get("PATH", "/usr/bin:/bin"))}, ends


# @scenario SC-debug-90
@needs("rustc", "gdb")
@pytest.mark.parametrize("end", ["the program ends", "ctrl-f2", "the editor quits"])
def test_the_real_gdb_adapter_exits_cleanly_at_the_end_of_a_session(tmp_path, end):
    env, ends = recording_gdb_env(tmp_path)
    with WpeSession(str(tmp_path), SHORT_PROG, filename="main.rs", wait=2.0,
                    env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        expect_until(w, lambda: w.mark_line() == FIRST_STOP_LINE, GDB_END_S,
                     "the stop at main")
        if end == "the program ends":
            w.key(CTRL_G, "r", delay=0.5)
        elif end == "ctrl-f2":
            w.key(CTRL_F2, delay=0.5)
            expect_until(w, lambda: QUIT_ASKED in "\n".join(w.display()), GDB_END_S,
                         "the question")
            w.key("y", delay=0.5)
        else:
            w.key(ALT_X, delay=0.5)
        expect_until(w, lambda: ends.exists() and ends.read_text().endswith("\n"),
                     GDB_END_S, "gdb to end")
        assert ends.read_text().split() == ["0"], \
            "gdb ended with %s (negative: by that signal)" % ends.read_text()
