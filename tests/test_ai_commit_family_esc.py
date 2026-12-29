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
from git_standin import GitStandin
from gui_owner import GIT_VERSION_BOX, STAGE_BOX, WRITE_FACTS_BOX, box_stopped_line
from test_ai_capture_keys import _run, _ui_lines
from test_ai_contain_d185_commit import ORIG, RUN_EDIT, _env, _open_review
from test_ai_contain_d185_hooks import ESC, SLOW
from test_ai_contain_round13 import _head, _hooks
from wpe_driver import WpeSession, wait_trace, wait_until

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

HOOKS_FLOW_STEPS = 48
# The steps of a commit that wait, by the name their box and the test hold know.  The hooks' box opens at once, so
# the editor can be held there; the checks before it (who he is, git's settings, git's version) open their box only
# after a quiet second, so a stand-in git holds the commit's first starts instead (the second row below).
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


def _screen(s):
    return "\n".join(s.display(drain=0))


def _ended(trace):
    text = pathlib.Path(trace).read_text()
    return "changeset commit end" in text or "changeset not committed" in text


# @scenario SC-ai-capture-wait-commit-family-esc-starts
@pytest.mark.parametrize("family", [WRITE_FACTS_BOX, GIT_VERSION_BOX, STAGE_BOX], ids=lambda family: family.hold)
@pytest.mark.wpe_row_budget(300)
def test_an_esc_at_each_of_the_first_starts_of_a_commit_stops_it(tmp_path, family):
    """A stand-in git holds the commit's first git of a step (git's settings, git's version, the stage), past the
    quiet second: one Esc stops the commit, nothing is committed, the message is not asked after it, and the
    review is back with its keys.  Before the commit was one family the Esc stopped only the check that held it,
    and the commit went on to the message and was made."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nexit 0\n"})
    git = GitStandin(tmp_path)
    env, _ = _env(tmp_path, RUN_EDIT, git.env())
    before = _head(ws, tmp_path)
    trace = git.trace_path
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        s._drain(1.0)
        git.hold_family(family)
        s.key("c", delay=0.3)
        assert wait_until(s, lambda: git.held_pids() or "Commit message" in _screen(s), 40, what="the hold or the message")
        if not git.held_pids():
            s.key("\r", delay=0.1)
        assert wait_until(s, lambda: git.held_pids() or _ended(trace), 60, what="the hold"), _screen(s)
        s._drain(1.6)                                   # past the quiet second: the box is up
        s.key("\033", delay=0.1)
        # the git is let go once the editor says it read the Esc: a fixed time between the two let a slow editor
        # see the end of the held git first, and go on to the message with the Esc still unread
        assert wait_trace(s, trace, box_stopped_line(), 60), _screen(s)
        git.release()
        assert wait_until(s, lambda: _ended(trace), 60, what="the end of the commit"), _screen(s)
        assert "Commit message" not in _screen(s), _screen(s)
    assert _head(ws, tmp_path) == before
