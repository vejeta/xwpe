"""The helper's side of a held start, and the editor's end with one held.

A start made with --hold says READY on its channel once its checks passed, then waits for one order:
GO runs the command, ABORT or the end of the channel (the editor is gone) ends the start with nothing
run, and a signal byte that comes with GO is the command's.  Each row starts the helper the way the
editor does (its channel on the standard input) and plays the editor's part by hand.
"""
import os
import signal
import socket
import subprocess
import sys

import pytest

import gui_owner
from contain_support import CHANNEL_READ_MAX, channel_words
from host_tools import needs
from test_ai_contain_stage2 import PYTHON, RUN_TIMEOUT_S, helper_binaries
from wpe_driver import wait_trace

READY_FLAG = 0x04000000
ORDER_GO = 0xA1
EXIT_LOCK_FAILED = 126
RAN_WORD = "RAN-WORD"
GOT_WORD = "GOT-SIGNAL"

pytestmark = [needs("fact:namespaces")]


@pytest.fixture(params=[h[1] for h in helper_binaries()] or [None],
                ids=[h[0] for h in helper_binaries()] or ["missing"])
def helper(request):
    if request.param is None:
        pytest.skip("xwpe-contain is not built (configure --enable-ai)")
    if sys.platform != "linux":
        pytest.skip("the held start is Linux's")
    return request.param


def _start_held(helper_path, command):
    """The helper with --hold and its channel; (the process, the editor's end of the channel)."""
    mine, theirs = socket.socketpair()
    proc = subprocess.Popen([helper_path, "--stage2", "--hold", "--"] + list(command), stdin=theirs,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    theirs.close()
    return proc, mine


def _read_ready(mine):
    """Read the helper's words until READY; the words read."""
    words = []
    while READY_FLAG not in words:
        data = mine.recv(CHANNEL_READ_MAX)
        assert data, "the helper ended before it said READY: %r" % words
        words += channel_words(data)
    return words


def _finish(proc):
    try:
        out, _ = proc.communicate(timeout=gui_owner.scaled(RUN_TIMEOUT_S))
    except subprocess.TimeoutExpired:
        proc.kill()
        out, _ = proc.communicate()
        pytest.fail("the held start never ended")
    return out.decode("utf-8", "replace")


# @scenario SC-ai-contain-bind-swap-p4-helper-editor-gone
def test_a_channel_that_ends_before_go_never_runs_the_command(helper):
    proc, mine = _start_held(helper, [PYTHON, "-c", "print(%r)" % RAN_WORD])
    _read_ready(mine)
    mine.close()                         # the editor died: no order will come
    out = _finish(proc)
    assert RAN_WORD not in out, "the command ran for an editor that was gone:\n" + out
    assert proc.returncode == EXIT_LOCK_FAILED, "the helper did not end the start: %r" % proc.returncode


# @scenario SC-ai-contain-bind-swap-p4-helper-abort-signal
def test_a_signal_before_go_ends_the_start(helper):
    proc, mine = _start_held(helper, [PYTHON, "-c", "print(%r)" % RAN_WORD])
    _read_ready(mine)
    mine.send(bytes([signal.SIGINT]))    # the user's Ctrl-C for a command that does not exist yet
    out = _finish(proc)
    mine.close()
    assert RAN_WORD not in out, "the command ran after an interrupt that came before GO:\n" + out
    assert proc.returncode == EXIT_LOCK_FAILED


# @scenario SC-ai-contain-bind-swap-p4-helper-go-signal
def test_a_signal_that_came_with_go_reaches_the_command(helper):
    code = ("import signal,sys\n"
            "signal.signal(signal.SIGUSR1, lambda *a: (print(%r), sys.exit(0)))\n"
            "signal.pause()\n" % GOT_WORD)
    proc, mine = _start_held(helper, [PYTHON, "-I", "-c", code])
    _read_ready(mine)
    mine.send(bytes([ORDER_GO, signal.SIGUSR1]))     # one write: the order and a signal behind it
    out = _finish(proc)
    mine.close()
    assert GOT_WORD in out or proc.returncode == -signal.SIGUSR1 or proc.returncode == 128 + signal.SIGUSR1, \
        "the signal that came with GO was dropped (the command never ended by it):\n%s\nstatus %r" % (out, proc.returncode)


# @scenario SC-ai-contain-bind-swap-p4-helper-quit-held
def test_the_editor_quitting_with_a_start_held_leaves_no_process(tmp_path):
    """Alt-X while a start is held: the editor ends, and nothing of the start stays (no helper, no
    wrapper, no room)."""
    from test_ai_contain_overlay_hold_async import (GATE_VARIABLE, COMMIT_WORD, SHUT, _gate, _hooks, _press_c,
                                                    _session, RUN_EDIT)
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nexit 0\n"})
    gate = str(tmp_path / "ready.gate")
    ui = tmp_path / "ui.trace"
    env = {"XWPE_UI_TRACE": str(ui), GATE_VARIABLE: COMMIT_WORD + gate}

    def steps(s, trace):
        _gate(gate)
        _press_c(s)
        assert wait_trace(s, str(ui), SHUT), "the commit's start was never held"
        s.key("\033x", delay=0.5)        # the editor's own end, with the start held
        s.ended_within(30, what="the editor to end with a start held")

    try:
        _session(tmp_path, ws, RUN_EDIT, steps, more=env)
    except Exception:                    # _session's last key goes to an editor that is gone
        pass
    mark = str(tmp_path).encode()

    def left():
        found = []
        for pid in os.listdir("/proc"):
            if not pid.isdigit() or int(pid) == os.getpid():
                continue
            try:
                with open("/proc/%s/cmdline" % pid, "rb") as fh:
                    if mark in fh.read():
                        found.append(pid)
            except OSError:
                continue
        return found

    assert gui_owner.holds_within(lambda: not left(), "the held start's processes to be gone", 20), \
        "a process of the held start stayed: %s" % left()
    rooms = ui.read_text() if ui.exists() else ""
    assert rooms.count("contain room dropped") >= 1, "no room was dropped:\n" + rooms[-600:]
