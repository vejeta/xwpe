"""One Esc during a commit stops the commit, whichever of its waits takes it.

The user started the commit with c, and knows of one thing.  The check of git's
settings, the identity, the stage, the hooks and the apply are steps of it, so
an Esc typed while any of them waits stops the commit: nothing is committed
and the review stands.  (The Esc used to stop only the step that took it, and
the hooks then ran and the commit was made.)  Once git has moved the branch
the finish does not read Esc.

The editor is held at the wait of the step by the test hold (XWPE_UI_HOLD).
"""
import os
import pathlib

import pytest

from build_config import requires
from contain_support import steps_budget
from host_tools import needs
from test_ai_capture_keys import _run, _ui_lines
from test_ai_contain_d185_commit import RUN_EDIT
from test_ai_contain_d185_hooks import ESC, SLOW
from test_ai_contain_round13 import _head, _hooks
from wpe_driver import wait_until

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

HOOKS_FLOW_STEPS = 48
# The steps of a commit that wait, by the name their box and the test hold know.  The hooks' box opens at once, so
# the editor can be held there; the checks before it (who he is, git's settings, the stage) open their box only
# after a quiet second, and no hold reaches them when git answers at once: under load they take the Esc, and the
# loop of rows in tests/test_ai_capture_keys.py (an Esc typed with the Enter) is what meets them.
WAITS = ["hooks-wait"]


def _held(tmp_path, wait):
    """(the editor's environment, the fifo): the editor stands where the box of @wait is drawn."""
    fifo = tmp_path / "step.fifo"
    os.mkfifo(str(fifo))
    return {"XWPE_UI_HOLD": "%s=%s" % (wait, fifo)}, fifo


# @scenario SC-ai-capture-wait-commit-family-esc
@pytest.mark.parametrize("wait", WAITS)
@pytest.mark.wpe_row_budget(steps_budget(HOOKS_FLOW_STEPS))
def test_an_esc_in_a_step_of_the_commit_stops_the_commit(tmp_path, wait):
    """c and the Enter of the message, then an Esc while the editor stands at the box of @wait: the hooks do not
    run to the end, nothing is committed, and the pane says so."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})
    before = _head(ws, tmp_path)
    hold, fifo = _held(tmp_path, wait)

    def steps(s, trace):
        s.key("c", delay=1.2)
        s.key("\r", delay=0.2)
        assert wait_until(s, lambda: _ui_lines(tmp_path, "hold %s" % wait), 60, what="the editor at %s" % wait)
        s.burst(ESC, delay=0.2)
        keeper = os.open(str(fifo), os.O_RDWR)
        os.write(keeper, b"x")
        os.close(keeper)
        assert wait_until(s, lambda: "changeset not committed" in pathlib.Path(trace).read_text(), 90,
                          what="the commit to end")

    shown, trace = _run(tmp_path, ws, steps, more=hold)
    assert "changeset not committed" in trace, trace[-600:]
    assert _head(ws, tmp_path) == before
