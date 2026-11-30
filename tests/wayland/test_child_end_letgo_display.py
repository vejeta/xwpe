"""A compositor that goes away under the native-Wayland editor ends a kept job.

The Wayland twin of the display-lost row of
tests/x11/test_child_end_letgo_display.py: a background job of an assistant
command, which ignores SIGTERM, is kept until the editor ends, and the
editor's end through its lost-display exit takes it with it.  A compositor's
own close of a window (the X11 twin's first row) cannot be sent in this
harness, so that row has no twin here.
"""
import os
import subprocess
import sys

import pytest

import gui_owner as owner_api
from conftest import (SCREEN, WL_HEIGHT, WL_WIDTH, serve_display, wait_for,
                      XWPE_BIN)

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import program_gate  # noqa: E402

TRACE_NAME = "ai.trace"
STEP_WAIT_S = 30.0
EXIT_WAIT_S = 20.0
GONE_S = 10.0
DONE_TRACE = "agent tool done status=0 timed_out=0"
JOB_PID_FILE = "members.pid"
STANDIN = """#!/bin/sh
( trap '' TERM; %(stay)s ) >/dev/null 2>&1 &
echo $! >> %(pidfile)s
echo READY
"""
AGENT_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_POLICY": "auto",
    "XWPE_AI_CONTAIN": "off",
    "XWPE_AI_MOCK_REPLY": "TOOL run_command ./standin@@TURN@@DONE the command ran",
    "XWPE_AI_TRACE": TRACE_NAME,
}


def _has_ai():
    try:
        out = subprocess.run(["strings", XWPE_BIN],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"Alt-G AI" in out
    except Exception:
        return False


@pytest.fixture
def xserver(gui_owner, tmp_path, request):
    """An X server and a weston of this row, in place of the suite's: the row
    ends the weston."""
    log_dir = str(tmp_path)
    x_display = owner_api.start_x_server(gui_owner, request, log_dir, SCREEN)
    compositor = owner_api.start_compositor(gui_owner, request, x_display,
                                            log_dir, WL_WIDTH, WL_HEIGHT)
    with serve_display(compositor):
        yield compositor


def _text(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-child-end-4
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [AGENT_ENV], indirect=True)
def test_the_compositor_going_away_ends_a_kept_job(xserver, xwpe):
    """The compositor ends under the editor with a job kept: the editor exits
    through its lost-display end and the job is gone."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    folder = os.path.dirname(xwpe.srcfile)
    gate = program_gate.ProgramGate(folder)
    standin = os.path.join(folder, "standin")
    with open(standin, "w") as fh:
        fh.write(STANDIN % {"stay": gate.stay_line("sh"),
                            "pidfile": os.path.join(folder, JOB_PID_FILE)})
    os.chmod(standin, 0o755)
    xwpe.key("alt+g")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: DONE_TRACE in _text(os.path.join(folder, TRACE_NAME)),
             "the tool step to be done", STEP_WAIT_S)
    words = _text(os.path.join(folder, JOB_PID_FILE)).split()
    assert words and words[0].isdigit(), "the stand-in wrote no job pid"
    job = int(words[0])
    try:
        assert owner_api.process_running(job), "the job ended with its command"
        xserver.compositor.end()
        xwpe.proc.wait(timeout=EXIT_WAIT_S)
        wait_for(lambda: not owner_api.process_running(job),
                 "the kept job to end with the editor", GONE_S)
    finally:
        if owner_api.process_running(job):
            os.kill(job, 9)
