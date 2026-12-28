"""A hosted engine, and a command's job, do not outlive an editor that is killed outright.

The editor is killed with SIGKILL (a crash, the out-of-memory killer): it gets no time to end anything.  What the
system can do is end the process the editor forked, by the parent-death signal; what that process started is left.
These rows put the engine behind a shell, as a wrapped engine is, make it ignore SIGTERM and live until killed, kill
the row's own editor by its exact number, and ask the process table whether the engine and the shell are gone.  The
engine is a stand-in (XWPE_AI_HOST_CMD); nothing here reaches a real CLI.

Needs a build with --enable-ai-agent-host and a system with a parent-death signal; skips otherwise.
"""
import os
import signal
import sys
import textwrap

import pytest

import gui_owner
import procinfo
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_until

SEED = "int main(void){return 0;}\n"
GONE_WITHIN_S = 5            # after the kill, before scaling
POLL_S = 0.1
FOUND_WITHIN_S = 30
JOB_LIVES_S = 60             # the row ends it long before
STEP_DONE = "agent tool done status=0 timed_out=0"
SHELL_ENDED_FOR_S = 1.0      # in real seconds, for the editor to have looked at what the shell left
# A command whose job moves to a group of its own before it runs, which is what `timeout` does with its own.
OWN_GROUP_AS_TIMEOUT_DOES = ("python3 -c 'import os; os.setpgid(0, 0); "
                             "os.execlp(\"python3\", \"python3\", \"%s\")'; true")
# The same, left running by a shell that returns at once; the job takes its group around the time the shell ends.
OWN_GROUP_AFTER_ITS_SHELL = OWN_GROUP_AS_TIMEOUT_DOES.replace("; true", " >/dev/null 2>&1 & echo started")

pytestmark = [requires("enable-ai-agent-host"),
              pytest.mark.skipif(not procinfo.parent_death_signal(), reason="no parent-death signal on this system")]

# The engine: it ignores the polite signal, says who it is, and waits until it is killed.  The cpu limit ends it if the
# row does not (nothing here runs for ever).
STAND_IN = textwrap.dedent('''\
    import os, resource, signal, sys
    resource.setrlimit(resource.RLIMIT_CPU, (60, 60))
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    sys.stdin.readline()                         # the user turn
    with open("who.txt", "w") as fh:
        fh.write("%d %d %d\\n" % (os.getpid(), os.getppid(), os.getpgrp()))
    while True:
        signal.pause()
''')


def _is_gone(pid):
    """True once pid is out of the table, or ended and waiting to be reaped."""
    return procinfo.run_state(pid) in (procinfo.GONE, procinfo.ZOMBIE)


def _who(folder):
    try:
        return [int(n) for n in (folder / "who.txt").read_text().split()]
    except (OSError, ValueError):
        return None


def _with_word(word, root):
    """The numbers of the processes below @root whose command line holds @word as one of its words: how the row finds the
    engine as the host sees it (the engine's own number is the one its namespace gives)."""
    return [pid for pid in procinfo.descendants(root) if word in (procinfo.command_line(pid) or "").split()]


def _comm(pid):
    """The program of @pid, for the message of a row that fails."""
    words = (procinfo.command_line(pid) or "?").split()
    return os.path.basename(words[0]) if words else "?"


def _kids_of(parent):
    """The editor's direct children: what the editor itself forked (the leaders of its starts)."""
    return [pid for pid in procinfo.descendants(parent) if procinfo.parent_of(pid) == parent]


def _gone_within_bound(pid):
    """True when @pid is gone within the bound, False when it still runs then."""
    try:
        return gui_owner.holds_within(lambda: _is_gone(pid), "process %d to be gone" % pid, GONE_WITHIN_S, poll=POLL_S)
    except AssertionError:
        return False


def _end_by_number(pids):
    """The row's own end of what it started, by the numbers it recorded, also when the editor did not."""
    for pid in pids:
        try:
            os.kill(pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):      # gone, or a process of another user's namespace: not ours to end
            pass


def _start_job(folder, force, deaf, command="python3 %s; true"):
    """An editor whose assistant runs @command, which runs a job under a shell; the job's name."""
    job = folder / "job.py"
    job.write_text("import signal\n"
                   "signal.alarm(%d)                 # ends it if the row does not\n" % JOB_LIVES_S
                   + ("signal.signal(signal.SIGTERM, signal.SIG_IGN)\n" if deaf else "") +
                   "signal.pause()\n")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": "TOOL run_command %s\n@@END@@TURN@@DONE ok" % (command % job.name),
           "XWPE_AI_TRACE": str(folder / "a.trace")}
    if force:
        env["XWPE_AI_CONTAIN_FORCE"] = force
    return WpeSession(str(folder), SEED, env_extra=env, filename="t.c"), str(job.name)


def _running_job(s, name, folder):
    """Ask the assistant for the command and return the numbers of the job's processes."""
    s.key(ALT.AI)
    s.key("g", delay=0.5)
    s.key("work")
    s.key("\r", delay=0.8)
    assert wait_until(s, lambda: _with_word(name, s.proc.pid), FOUND_WITHIN_S,
                      what="the command's job to run"), (folder / "a.trace").read_text()[-600:]
    return _with_word(name, s.proc.pid)


# @scenario SC-ai-host-dies-with-editor
@pytest.mark.parametrize("deaf", [False, True], ids=["plain", "ignores-term"])
@pytest.mark.parametrize("force", ["", "none"], ids=["sandbox-if-any", "no-sandbox"])
def test_job_of_a_command_ends_with_a_killed_editor(tmp_path, force, deaf):
    """What a command of the assistant's left under its shell is gone soon after the editor was killed."""
    session, name = _start_job(tmp_path, force, deaf)
    seen = []
    try:
        with session as s:
            seen = _running_job(s, name, tmp_path)
            s.kill_editor()
            s.proc.wait()
            gone = [pid for pid in seen if _gone_within_bound(pid)]
    finally:
        _end_by_number(seen)
    assert gone == seen, "the job still ran after the editor was killed: %s of %s" % (set(seen) - set(gone), seen)


# @scenario SC-ai-host-dies-with-editor
@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="only Linux ends a group the command made for itself")
@pytest.mark.parametrize("command", [OWN_GROUP_AS_TIMEOUT_DOES, "bash -c 'set -m; python3 %s & wait'"],
                         ids=["takes-a-group", "job-control"])
def test_job_in_a_group_of_its_own_ends_with_a_killed_editor(tmp_path, command):
    """A program that takes a group of its own (as `timeout` does) and a shell with job control, which gives its job
    one: the job ends with the editor too.  With no sandbox, which would end it by itself."""
    session, name = _start_job(tmp_path, "none", False, command)
    seen = []
    try:
        with session as s:
            seen = _running_job(s, name, tmp_path)
            s.kill_editor()
            s.proc.wait()
            gone = [pid for pid in seen if _gone_within_bound(pid)]
    finally:
        _end_by_number(seen)
    assert gone == seen, "the job still ran after the editor was killed: %s of %s" % (set(seen) - set(gone), seen)


def _job_after_its_shell(s, folder):
    """Ask for the command and, once it has returned, the numbers of the job and of its group's leader."""
    s.key(ALT.AI)
    s.key("g", delay=0.5)
    s.key("work")
    s.key("\r", delay=0.8)
    trace = folder / "a.trace"
    said = folder / "job.pid"
    assert wait_until(s, lambda: said.exists() and said.read_text().endswith("\n")
                      and STEP_DONE in gui_owner.after_command_start(trace), FOUND_WITHIN_S,
                      what="the command to return and its job to run"), trace.read_text()[-600:]
    job = [int(n) for n in said.read_text().split()]
    s._read_for(SHELL_ENDED_FOR_S, 0)          # the editor has looked at what the shell left
    assert all(not _is_gone(pid) for pid in job), "the job did not outlive its shell: %s" % job
    return job


# @scenario SC-ai-host-dies-with-editor
@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="only Linux ends a group the command made for itself")
@pytest.mark.parametrize("sig", [signal.SIGKILL, signal.SIGTERM], ids=["killed", "asked-to-end"])
@pytest.mark.parametrize("command", [OWN_GROUP_AFTER_ITS_SHELL,
                                     "bash -c 'set -m; python3 %s >/dev/null 2>&1 & echo started'"],
                         ids=["takes-a-group", "job-control"])
def test_job_in_a_group_of_its_own_ends_after_its_shell_has_ended(tmp_path, command, sig):
    """The command has returned and its job, in a group of its own, runs on: it ends with the editor."""
    session, _ = _start_job(tmp_path, "none", False, command)
    (tmp_path / "job.py").write_text("import os, signal\n"
                                     "signal.alarm(%d)\n" % JOB_LIVES_S +
                                     "with open('job.pid', 'w') as fh:\n"
                                     "    fh.write('%d %d\\n' % (os.getpid(), os.getpgrp()))\n"
                                     "signal.pause()\n")
    seen = []
    try:
        with session as s:
            seen = _job_after_its_shell(s, tmp_path)
            s.kill_editor(sig)
            s.proc.wait()
            gone = [pid for pid in seen if _gone_within_bound(pid)]
    finally:
        _end_by_number(seen)
    assert gone == seen, "the job still ran after the editor ended: %s of %s" % (set(seen) - set(gone), seen)


# @scenario SC-ai-host-dies-with-editor
def test_only_the_killed_editor_s_job_ends(tmp_path):
    """Two editors, each with a command running: killing one leaves the other's job alone."""
    folders = [tmp_path / "one", tmp_path / "two"]
    seen = []
    try:
        for folder in folders:
            folder.mkdir()
        first, name = _start_job(folders[0], "none", False)
        second, other = _start_job(folders[1], "none", False)
        with first as a, second as b:
            ours = _running_job(a, name, folders[0])
            theirs = _running_job(b, other, folders[1])
            seen = ours + theirs
            a.kill_editor()
            a.proc.wait()
            assert all(_gone_within_bound(pid) for pid in ours), "the killed editor's job still ran"
            assert not any(_is_gone(pid) for pid in theirs), "the other editor's job was ended too"
    finally:
        _end_by_number(seen)


# @scenario SC-ai-host-dies-with-editor
@pytest.mark.parametrize("force", ["", "none"], ids=["sandbox-if-any", "no-sandbox"])
def test_engine_ends_with_a_killed_editor(tmp_path, force):
    """The engine (behind `sh -c`) is gone within the bound after the editor was killed by its number."""
    mock = tmp_path / "engine.py"
    mock.write_text(STAND_IN)
    wrapper = tmp_path / "engine.sh"                     # the leader the editor forks is a shell; the engine is its child
    wrapper.write_text("#!/bin/sh\npython3 %s\nexit 0\n" % mock)
    wrapper.chmod(0o755)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_HOST_CMD": str(wrapper), "XWPE_AI_TRACE": str(tmp_path / "h.trace"),
           "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
    if force:
        env["XWPE_AI_CONTAIN_FORCE"] = force
    seen = []
    engine_gone = False
    states = {}
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
            s.key(ALT.AI)
            s.key("g")
            s._drain(0.5)
            s.key("work")
            s.key("\r", delay=0.8)
            assert wait_until(s, lambda: _who(tmp_path) is not None, FOUND_WITHIN_S,
                              what="the engine to say who it is"), (tmp_path / "h.trace").read_text()[-600:]
            engines = _with_word(str(mock), s.proc.pid)          # the engine as the host numbers it
            leaders = _kids_of(s.proc.pid)                       # what the editor forked
            seen = engines + leaders
            assert engines, "the engine was not found by its command line"
            comms = {pid: _comm(pid) for pid in seen}
            s.kill_editor()
            s.proc.wait()
            engine_gone = all(_gone_within_bound(pid) for pid in engines)
            states = {pid: "%s %s" % (comms[pid], procinfo.run_state(pid)) for pid in seen}
    finally:
        _end_by_number(seen)
    assert engine_gone, ("the engine %s still ran after the editor was killed; states after: %s (editor's own children: %s)"
                         % (engines, states, leaders))
