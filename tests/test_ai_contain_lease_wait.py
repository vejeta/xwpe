"""The next command waits for the command the user just stopped, and Esc stops that wait.

With no sandbox, a hook that ignores the end signal leaves orphans in the command's group until the end
ladder has run its course.  The review the editor asks for next needs the workspace, so its start waits.
After the usual second the family's waiting box is up and says so; Esc ends the start as stopped at once;
the other keys typed meanwhile are kept for their reader.  The X11 row is in
tests/x11/test_ai_contain_lease_wait.py (the same module runs under Wayland).
"""
import os
import pathlib

import pytest
import gui_owner
from host_tools import needs
from wpe_driver import wait_until
from build_config import requires
from test_ai_changeset import _trace_text
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import _env, _screen
from test_ai_contain_d185_hooks import ESC
from wpe_driver import ALT, WpeSession
from test_ai_changeset import ORIG

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

# The assistant's command: it writes the file, leaves a busy loop that ignores the polite end signals in its
# group (the loop runs until it is killed, so no program of the row names a time; the cpu limit ends it if the
# row does not), says it is there and waits.
STUBBORN = "printf 'int x;\\n' > t.c; ulimit -t 60; trap '' TERM HUP INT; (while :; do :; done) & echo r > ready; wait"
# With no sandbox the command's orphans stay in its group, and the editor's wait for them sets no timer
# for its bound (the test seam): it ends only when the group is empty.  The test process is the subreaper, so the
# ended orphans stay in the group, as zombies, until the row reaps them.  They alone do not hold a workspace: the
# seam procid-start-unknown plays a system whose process table cannot be read, where the editor cannot know that
# they have ended and goes on waiting.
NO_SANDBOX = {"XWPE_AI_CONTAIN_FORCE": "none", "XWPE_TEST_FAULT": "lease-no-bound:1,procid-start-unknown:1"}
STOPPED = "agent tool cancelled"
# The family whose box the waiting start speaks in: the review's round (the wait is a level inside it).
BOX_OPEN = gui_owner.box_open_line(gui_owner.LEASE_BOX)
BOX_CLOSED = gui_owner.box_closed_line(gui_owner.LEASE_BOX)
WAITED = "contain start waited for a command let go"
RELEASE = "keys release lease-wait"


def _ui(tmp_path):
    """The screen owner's trace of the row's editor."""
    return str(tmp_path / "ui.trace")


def _ui_lines(tmp_path, needle):
    p = pathlib.Path(_ui(tmp_path))
    return [l for l in (p.read_text().splitlines() if p.exists() else []) if needle in l]


def _after_the_stop(trace):
    """What the trace says after the hooks were stopped: the review that follows is the one that waits."""
    text = _trace_text(trace)
    return text.split(STOPPED, 1)[1] if STOPPED in text else ""


def _stop_the_command(s, ws, trace):
    """Ask for the run, wait until its command says it is there, then Esc: the command is let go and its orphans stay."""
    s.key(ALT.AI)
    s.key("g")
    s.key("run it")
    s.key("\r", delay=0.5)
    assert wait_until(s, lambda: (ws / "ready").exists(), 60, what="the command to say it is there"), \
        _trace_text(trace)[-600:]
    s.key(ESC, delay=0.1)
    assert wait_until(s, lambda: STOPPED in _trace_text(trace), 60, what="the task stopped"), \
        _trace_text(trace)[-600:]


def _reap_orphans():
    """Stand in for init: the hook's ended orphans are zombies of this process until somebody waits for them."""
    try:
        while os.waitpid(-1, os.WNOHANG)[0]:
            pass
    except ChildProcessError:
        pass


# @scenario SC-ai-contain-lease-wait-esc
def test_esc_during_the_wait_for_the_stopped_command_ends_the_start_as_stopped(tmp_path):
    """The box of the wait opens after its second; Esc closes it and the start is answered as stopped, not as
    a command that could not run; the keys typed before the box are kept and given back."""
    ws = tmp_path / "ws"
    _hooks(ws, {})
    env, trace_path = _env(tmp_path, STUBBORN, dict(NO_SANDBOX, XWPE_UI_TRACE=_ui(tmp_path)))
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _stop_the_command(s, ws, trace_path)
        s.burst("ab", delay=0.1)                      # typed before the box of the wait is up
        assert wait_until(s, lambda: BOX_OPEN in _after_the_stop(trace_path), 60, what="the waiting box"), \
            _trace_text(trace_path)[-600:]
        s._drain(0.3)
        s.key(ESC, delay=0.1)
        assert wait_until(s, lambda: BOX_CLOSED in _after_the_stop(trace_path), 60, what="the box closed"), \
            _trace_text(trace_path)[-600:]
        _reap_orphans()
    trace = _trace_text(trace_path)
    after = _after_the_stop_text(trace)
    assert any("back=2" in l for l in _ui_lines(tmp_path, RELEASE)), _ui_lines(tmp_path, "keys")
    unanswered = [l for l in after.splitlines() if "reply=unanswered" in l]
    assert unanswered and "status=143" in unanswered[0], unanswered      # stopped, not "could not run command"
    assert any("free=0" in l for l in _ui_lines(tmp_path, WAITED)), _ui_lines(tmp_path, "contain start")


def _after_the_stop_text(text):
    return text.split(STOPPED, 1)[1] if STOPPED in text else ""
