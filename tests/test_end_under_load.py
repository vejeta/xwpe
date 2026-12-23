"""The end of the editor on a machine that gives it almost no processor time.

A logout, a closed terminal or a "kill PID" reaches an editor that may run at
the lowest priority on a busy machine.  The end's five seconds (WPE_END_GRACE_S)
are wall clock time: an editor that got little processor for most of them is not
one whose loop has a bug, and its unsaved windows must still be written to
their .ESV files.

The load is CPU-bound processes on the one core the row runs on, and the editor
is moved to the idle scheduling class, so its share of that core is nearly none.
This is a guard: at the scale a row can make, the end of an editor at rest is
cheap and is served in time.  An end with real work to do (a review's rooms to
drop, many children) is the part this row does not reach.

Run: taskset -c <one core> tests/.venv/bin/python -m pytest -q tests/test_end_under_load.py
"""
import os
import signal
import subprocess
import sys

import pytest

pytest.importorskip("pyte")

from test_signal_save import TYPED, esv_text, type_into_buffer, wait_for_exit  # noqa: E402
from wpe_driver import WpeSession  # noqa: E402

EXIT_DEADLINE_S = 10
BURNERS = 24
SPIN = "while True: pass"


class Burners:
    """Processes that use all the processor they get, ended by the row."""

    def __init__(self, count):
        self.procs = [subprocess.Popen([sys.executable, "-I", "-c", SPIN]) for _ in range(count)]

    def end(self):
        for proc in self.procs:
            proc.terminate()
        for proc in self.procs:
            proc.wait()


# @scenario SC-editor-end-107
@pytest.mark.parametrize("sig", [signal.SIGTERM, signal.SIGHUP])
def test_a_starved_editor_still_keeps_unsaved_text_when_ended(tmp_path, sig):
    burners = Burners(BURNERS)
    try:
        with WpeSession(str(tmp_path), "") as w:
            os.sched_setscheduler(w.proc.pid, os.SCHED_IDLE, os.sched_param(0))
            type_into_buffer(w)
            os.kill(w.proc.pid, sig)
            code = wait_for_exit(w, EXIT_DEADLINE_S)
            assert code is not None, "the editor did not end"
            assert TYPED in esv_text(str(tmp_path))
    finally:
        burners.end()
