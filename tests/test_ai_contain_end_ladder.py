"""A command in a sandbox still ends, and is reported, the way it did without one.

The editor ends a command with a polite signal, a grace step and SIGKILL, and
reports how it ended to the model.  A sandbox with a process namespace puts
two things in the way: a signal sent to the wrapper (bwrap, pasta) ends the
whole sandbox at once, so the command never gets to catch it, and a command
that is the sandbox's first process ignores a signal it did not ask for, so it
survives `kill -SEGV $$`.  The sandbox therefore starts a small helper as its
first process (xwpe-contain): it passes the editor's orders to the command's
group, reaps it, and reports its exact end.

These rows are guards: they are green on a tree with no sandbox and must stay
green in it.  Their red is proved with the seam that takes the helper away,
XWPE_AI_CONTAIN_FORCE=naive-pid1 (the command as the first process, bwrap
without the helper), which must turn the signal row and the grace row red; the
suite reads the word from XWPE_TEST_CONTAIN_FORCE for that run.
The command's own PID is never read from inside: in a PID namespace `$$` names
another process, so every PID here is the host's, read from the editor's trace
line `agent tool pid=`.
"""
import os
import re
import signal

import gui_owner
import pytest
from contain_support import (agent_env, read_text, must_have_sandbox, pasta_available, SEED,
                             wait_until_done)
from wpe_driver import WpeSession, ALT, wait_until

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")

TOOL_TIMEOUT_S = 2
START_TIMEOUT_S = 25
GONE_TIMEOUT_S = 8


def _seed_timeout(tmp_path):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" +
                                gui_owner.product_option_line("AIToolTimeout", TOOL_TIMEOUT_S))


def _tool_pid(trace_text):
    """The host PID of the process the editor started for the run_command."""
    at = trace_text.rfind("agent tool=run_command")
    m = re.search(r"agent tool pid=(\d+)", trace_text[at:]) if at >= 0 else None
    return int(m.group(1)) if m else None


def _run_one(tmp_path, command, *, until=None, env_extra=None, after=None):
    """Run @command as the one tool step, wait until @until (a predicate; the
    end of the run when none), then run @after(session).  The editor's trace
    and what @after returned."""
    reply = "TOOL run_command (%s)@@TURN@@DONE ran it" % command
    env = agent_env(tmp_path, reply, **(env_extra or {}))
    trace = tmp_path / "ai.trace"
    result = None
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("run it"); s.key("\r", delay=0.4)
        if until:
            wait_until(s, until, START_TIMEOUT_S, what="the command's own sign")
        else:
            wait_until_done(s, trace)
        if after:
            result = after(s)
    return read_text(trace), result


def _status_of(trace_text):
    m = re.search(r"agent tool done status=(\d+)", trace_text[trace_text.rfind("agent tool=run_command"):])
    return int(m.group(1)) if m else None


# @scenario SC-ai-contain-67
def test_an_exit_number_is_reported_as_it_is(tmp_path):
    trace, _ = _run_one(tmp_path, "exit 3")
    assert _status_of(trace) == 3, trace


# @scenario SC-ai-contain-68
def test_a_command_killed_by_a_signal_is_reported_as_one(tmp_path):
    """The shell that runs the command dies of SIGSEGV: 128+11, a signal's number.
    As the sandbox's first process the shell would ignore it and report 0."""
    trace, _ = _run_one(tmp_path, "kill -SEGV $$; sleep 1")
    assert _status_of(trace) == 128 + signal.SIGSEGV, trace


# @scenario SC-ai-contain-69
def test_a_command_that_catches_sigterm_gets_it_in_the_grace_step(tmp_path):
    _seed_timeout(tmp_path)
    got = tmp_path / "got-term"
    ready = tmp_path / "ready"
    command = ("trap 'echo got-term > %s; exit 0' TERM; echo ready > %s; sleep 30 & wait"
               % (got, ready))
    trace, _ = _run_one(tmp_path, command, until=lambda: got.exists())
    assert ready.exists(), "the command never started:\n" + trace
    assert got.exists(), \
        "the command was never told to end: the polite signal did not reach it\n" + trace


def _editor_killed_ends_the_command(tmp_path, env_extra):
    started = tmp_path / "started"
    command = "echo started > %s; sleep 300" % started

    def kill_editor_and_wait(s):
        pid = _tool_pid(read_text(tmp_path / "ai.trace"))
        os.kill(s.proc.pid, signal.SIGKILL)          # the editor, by its own PID
        gone = pid is not None and wait_until(
            s, lambda: not gui_owner.process_running(pid) and not gui_owner.group_running(pid),
            GONE_TIMEOUT_S, what="the sandbox to end after its editor was killed")
        if pid is not None and not gone:
            os.killpg(pid, signal.SIGKILL)           # the group this row's editor started
        return pid, gone

    trace, (pid, gone) = _run_one(tmp_path, command, until=lambda: started.exists(),
                                  env_extra=env_extra, after=kill_editor_and_wait)
    assert started.exists(), "the command never started:\n" + trace
    assert pid is not None, "the trace named no tool pid:\n" + trace
    assert gone, "the sandbox (host pid %d) outlived the editor that was killed" % pid


# @scenario SC-ai-contain-70
def test_a_killed_editor_takes_a_sandboxed_command_with_it(tmp_path):
    _editor_killed_ends_the_command(tmp_path, {})


# @scenario SC-ai-contain-71
@pytest.mark.skipif(not pasta_available()[0], reason=pasta_available()[1])
def test_a_killed_editor_takes_a_command_behind_pasta_with_it(tmp_path):
    _editor_killed_ends_the_command(tmp_path, {"XWPE_AI_WEB": "1"})
