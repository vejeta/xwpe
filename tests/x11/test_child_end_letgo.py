"""What a program the editor let go of leaves running, on the graphical editors.

Twin of tests/test_child_end_letgo.py for the rows whose answer is the same on
every display: a background job of a command the assistant ran is kept past
its step and ended with the editor, here by the SIGTERM that ends it; and
what the user's own program (Run) left running is the user's, and the
editor's end does not touch it.  The Wayland twin runs these bodies.

Stand-ins only: the mock backend, a script and a program the row writes, and
jobs that hold at the row's gate (tests/program_gate.py).  Every process is
named by the PID file its stand-in writes.
"""
import os
import signal
import sys

import pytest

from build_config import requires_gui
from conftest import _sleep, wait_for

# The Wayland twin runs this module under its own conftest, which does not
# put tests/ on the path.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gui_owner as owner_api  # noqa: E402
import program_gate  # noqa: E402

TRACE_NAME = "ai.trace"        # relative: the editor runs in the row's folder
UI_TRACE_NAME = "ui.trace"
STEP_WAIT_S = 30.0
PID_WAIT_S = 40.0
EXIT_WAIT_S = 20.0
GONE_S = 10.0
KEPT_WATCH_S = 4.0            # longer than the grace and the kill grace together
QUIT_BOUND_S = 8.0            # the editor's bound for the children it ends, and a margin
COMMAND_TRACE = "agent tool=run_command"
DONE_TRACE = "agent tool done status=0 timed_out=0"
QUIT_ASKS_FOR_THE_WORK = "endwork ask kinds=ai-work"
JOB_PID_FILE = "members.pid"
RUN_PID_FILE = "job.pid"

# A job that ignores SIGTERM and holds at the gate, started by a shell that
# ends at once.
STANDIN = """#!/bin/sh
( trap '' TERM; %(stay)s ) >/dev/null 2>&1 &
echo $! >> %(pidfile)s
echo READY
"""

# Two jobs: one ignores SIGTERM, one writes @told when it is asked to end.
STANDIN_TWO = """#!/bin/sh
( trap '' TERM; %(stay)s ) >/dev/null 2>&1 &
echo $! >> %(pidfile)s
( trap 'echo told > %(told)s; exit 0' TERM; %(stay)s ) >/dev/null 2>&1 &
echo $! >> %(pidfile)s
echo READY
"""

# The program Run starts: it starts a job that holds at the gate, writes its
# pid and exits.  The job ignores SIGHUP: the system hangs up the terminal's
# foreground group when its leader ends, which is not the editor's doing.
# The program ignores SIGHUP before the fork, so the job has it ignored from
# its first instruction; set in the job, a hang-up that came first killed it.
SRC_LEAVES_A_JOB = r'''
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(void)
{
    pid_t job;
    FILE *fp;
    signal(SIGHUP, SIG_IGN);
    job = fork();
    if (job == 0) {
@@STAY@@
        _exit(0);
    }
    fp = fopen("%s", "w");
    fprintf(fp, "%%d", (int)job);
    fclose(fp);
    return 0;
}
''' % RUN_PID_FILE


AGENT_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_POLICY": "auto",
    "XWPE_AI_CONTAIN": "off",
    "XWPE_AI_MOCK_REPLY": "TOOL run_command ./standin@@TURN@@DONE the command ran",
    "XWPE_AI_TRACE": TRACE_NAME,
    "XWPE_UI_TRACE": UI_TRACE_NAME,
}
RUN_ENV = {"XWPE_TEST_SOURCE": SRC_LEAVES_A_JOB, "XWPE_TEST_GATE": "c"}


def _folder(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _text(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _job_pid(path):
    words = _text(path).split()
    return int(words[0]) if words and words[0].isdigit() else 0


def _run_kept_command(xwpe, folder, template, **extra):
    """Write the stand-in made from @template, run it as the assistant's
    command, wait for its step to end, and return the first job's pid."""
    gate = program_gate.ProgramGate(folder)
    standin = os.path.join(folder, "standin")
    with open(standin, "w") as fh:
        fh.write(template % dict(extra, stay=gate.stay_line("sh"),
                                 pidfile=os.path.join(folder, JOB_PID_FILE)))
    os.chmod(standin, 0o755)
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    # The checkpoint's git ends with the same line before: only what follows the command's own counts.
    wait_for(lambda: DONE_TRACE in _text(os.path.join(folder, TRACE_NAME)).partition(COMMAND_TRACE)[2],
             "the tool step to be done", STEP_WAIT_S)
    job =_job_pid(os.path.join(folder, JOB_PID_FILE))
    assert job > 0, "the stand-in wrote no job pid"
    return job


def _quit(xwpe):
    """Quit as a user does: Alt-X, and Quit on the question that says the assistant is still at work.  Enter
    would be Cancel there: the jobs its command left run on."""
    ui = os.path.join(_folder(xwpe), UI_TRACE_NAME)
    xwpe.key("alt+x", delay=0.0)
    wait_for(lambda: owner_api.QUESTION_READS_KEYS in _text(ui).partition(QUIT_ASKS_FOR_THE_WORK)[2],
             "the quit's question about the work to read keys", STEP_WAIT_S)
    xwpe.key_now("q")


def _end_job(pid):
    """Clean up after a red run: SIGKILL to the job by its exact PID."""
    if pid and owner_api.process_running(pid):
        os.kill(pid, signal.SIGKILL)


# @scenario SC-child-end-1
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AGENT_ENV], indirect=True)
def test_a_job_an_assistant_command_left_is_ended_by_the_signal_that_ends_the_editor(xwpe):
    """The command's shell ends at once and leaves a job that ignores SIGTERM:
    the step is done, the job is still there after the grace and the kill
    grace (so it was kept, not ended with its command), and SIGTERM to the
    editor takes it with it."""
    folder = _folder(xwpe)
    job = 0
    try:
        job = _run_kept_command(xwpe, folder, STANDIN)
        _sleep(KEPT_WATCH_S)
        assert owner_api.process_running(job), \
            "the job was ended with its command, not kept"
        xwpe.proc.send_signal(signal.SIGTERM)
        xwpe.proc.wait(timeout=EXIT_WAIT_S)
        wait_for(lambda: not owner_api.process_running(job),
                 "the job to end with the editor", GONE_S)
    finally:
        _end_job(job)


# @scenario SC-child-end-5
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AGENT_ENV], indirect=True)
def test_quitting_the_editor_ends_the_jobs_an_assistant_command_left(xwpe):
    """Two jobs kept, one that ignores SIGTERM and one that answers it: the
    editor's own quit ends within its bound, asks the second to end before
    it kills anything, and leaves neither."""
    folder = _folder(xwpe)
    told = os.path.join(folder, "told")
    jobs = []
    try:
        _run_kept_command(xwpe, folder, STANDIN_TWO, told=told)
        jobs = [int(w) for w in _text(os.path.join(folder, JOB_PID_FILE)).split()]
        assert len(jobs) == 2, "the stand-in wrote %r" % jobs
        _sleep(KEPT_WATCH_S)
        assert all(owner_api.process_running(j) for j in jobs), \
            "a job was ended with its command, not kept"
        _quit(xwpe)
        xwpe.proc.wait(timeout=QUIT_BOUND_S)
        for job in jobs:
            wait_for(lambda j=job: not owner_api.process_running(j),
                     "a kept job to end with the editor", GONE_S)
        assert os.path.exists(told), \
            "the job that answers SIGTERM was killed without being asked to end"
    finally:
        for job in jobs:
            _end_job(job)


# @scenario SC-child-end-2
@pytest.mark.parametrize("xwpe", [RUN_ENV], indirect=True)
def test_what_a_run_program_left_is_not_ended_by_the_signal_that_ends_the_editor(xwpe):
    """Run on a program that leaves a job: the job is the user's, and the
    editor's end by SIGTERM leaves it running."""
    folder = _folder(xwpe)
    job = 0
    try:
        xwpe.key("ctrl+F9", delay=0.5)
        wait_for(lambda: _job_pid(os.path.join(folder, RUN_PID_FILE)) > 0,
                 "the program to write its job's pid", PID_WAIT_S)
        job = _job_pid(os.path.join(folder, RUN_PID_FILE))
        assert owner_api.process_running(job)
        xwpe.proc.send_signal(signal.SIGTERM)
        xwpe.proc.wait(timeout=EXIT_WAIT_S)
        assert owner_api.process_running(job), \
            "the user's job (pid %d) was ended with the editor" % job
    finally:
        _end_job(job)
