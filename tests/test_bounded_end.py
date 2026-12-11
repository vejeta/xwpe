"""A terminal editor that is asked to end ends, whatever loop it is in.

SIGTERM and SIGHUP (a "kill PID", a logout, a closed terminal) are left to the
editor's key loop, which saves the unsaved windows and ends.  A loop with a
bug that never gets back to that wait used to leave the editor deaf to the
signal for ever: it outlived its terminal, its display and the test run that
started it, at full speed, for days.  The end now has a deadline
(WPE_END_GRACE_S in we_unix.c): an end request nobody served in that time
ends the editor as a second signal does.

The deaf loop is the test seam XWPE_TEST_FAULT=deaf-wait:1: the key loop's
first turn watches the terminal and never polls the end request's pipe.  The
rows send their signal only after the editor said it was there (a trace
line), so the editor is past start-up and the request is left to the loop,
not served at once.

  test_sigterm_ends_a_deaf_editor            red without the deadline: alive
  test_closing_the_terminal_ends_a_deaf_editor  after the bound, still running
  test_sigterm_at_an_idle_editor_still_saves the guard: a loop that serves the
                                             request still saves first
"""
import os
import signal
import subprocess

from wpe_driver import WpeSession, WAIT_SCALE, wait_trace

# The deadline of we_unix.c (WPE_END_GRACE_S) and the slack a loaded machine
# is given on top of it.
END_BOUND_S = 5
END_SLACK_S = 8
TRACE_NAME = "ui.trace"
DEAF_LINE = "deaf wait entered"
TYPED = "hello bounded end"
DEAF_FAULT = {"XWPE_TEST_FAULT": "deaf-wait:1"}


def _deaf_env(tmp_path):
    """The seam that makes the key loop deaf, and the trace that says when."""
    return dict(DEAF_FAULT, XWPE_UI_TRACE=os.path.join(str(tmp_path), TRACE_NAME))


def _wait_deaf(w, tmp_path):
    """Type the key that takes the editor to the deaf loop (the seam leaves the
    first turn alone) and wait until the editor says it entered it."""
    w.key("a", delay=0.3)
    assert wait_trace(w, os.path.join(str(tmp_path), TRACE_NAME), DEAF_LINE), \
        "the editor never entered the deaf loop"


def _ended_within_the_bound(w, what):
    """The editor's status once it has ended, waited for as the wait owner
    waits (the terminal is read meanwhile), within the bound plus slack."""
    w.ended_within(END_BOUND_S + END_SLACK_S, what)
    return w.proc.poll()


# @scenario SC-bounded-end-1
def test_sigterm_ends_a_deaf_editor(tmp_path):
    """SIGTERM to an editor whose loop never polls the end request: it ends
    by the signal within the bound.  Red without the deadline: it is still
    running."""
    with WpeSession(str(tmp_path), "int x;\n", env_extra=_deaf_env(tmp_path)) as w:
        _wait_deaf(w, tmp_path)
        os.kill(w.proc.pid, signal.SIGTERM)
        status = _ended_within_the_bound(w, "a deaf editor to end after SIGTERM")
        assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-bounded-end-2
def test_closing_the_terminal_ends_a_deaf_editor(tmp_path):
    """The terminal goes away (the pty hangs up, SIGHUP) under a deaf editor:
    it ends within the bound.  Red without the deadline."""
    with WpeSession(str(tmp_path), "int x;\n", env_extra=_deaf_env(tmp_path)) as w:
        _wait_deaf(w, tmp_path)
        os.close(w.master_fd)
        try:
            w.proc.wait(timeout=(END_BOUND_S + END_SLACK_S) * WAIT_SCALE)
        except subprocess.TimeoutExpired:
            pass
        assert w.proc.poll() is not None, \
            "a deaf editor was still running after its terminal closed"


# @scenario SC-bounded-end-3
def test_sigterm_at_an_idle_editor_still_saves(tmp_path):
    """The guard of the cost: an editor whose loop serves the request is not
    cut short by the deadline; it saves its unsaved window first."""
    with WpeSession(str(tmp_path), "") as w:
        w.key(TYPED, delay=0.6)
        os.kill(w.proc.pid, signal.SIGTERM)
        w.ended_within(END_BOUND_S + END_SLACK_S, "an idle editor to end after SIGTERM")
        saved = os.path.join(str(tmp_path), "t.c.ESV")
        assert os.path.exists(saved), sorted(os.listdir(str(tmp_path)))
        with open(saved) as fh:
            assert TYPED in fh.read()
