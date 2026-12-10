"""What arrives from the editor's own loop while a mouse button is held is drawn
after the release, once (terminal).

A hold sleeps in the editor's loop, so replies, debugger answers and queued
requests run meanwhile.  They must not draw over the held button: they ask the
screen's owner, which keeps the paint and replays it at the key loop.  One row
for each class of the moved callback paths that a headless run can reach:

- a gdb answer that fills the Watches window (the debugger's windows), arriving
  while a button is held;
- an assistant request queued behind one that ends (mock backend): the queued
  one is launched after the hold, not over it (the mock cannot fail a request,
  so the failure paths that call the same queue run are not driven; the queue
  run is the one function they share);
- a kept fill of a debugger session that ends before the key loop replays it
  is dropped (the session's serial), with the answer kept behind a menu.

Not reachable headless, said once: F-E, the restart of a gdb too old for MI;
F-F, the hosted agent's end bringing its pane to the front; F-H, the adapter
dying while the program runs.  They need a gdb without MI, a hosted engine of
the user's and an adapter that exits mid-run; their code shape is held by
tests/check-callback-paints.sh, which fails when a callback draws outside the
screen's owner.
"""
import os

import gui_owner
from build_config import requires
from test_debugger_integration import (CTRL_G, _c_session, _need, _start_c_session,
                                       _watch_value, _wait_for, START_TIMEOUT_S)
from wpe_driver import ALT, WpeSession, wait_until

TRACK_COL, TRACK_ROW = 80, 5      # 1-based: on the text window's vertical track
SGR_PRESS = "\x1b[<0;%d;%dM" % (TRACK_COL, TRACK_ROW)
SGR_RELEASE = "\x1b[<0;%d;%dm" % (TRACK_COL, TRACK_ROW)
WINDOWS_KEPT = "paint deferred the debugger's windows"
SHOWN_S = 10


QUEUE_REPLY_AFTER = 8000          # ms: task one's reply comes this long after it starts
QUEUE_HELD_S = 7.0                # the button is held past that


def _start_agent(w, task):
    """Alt-G g, the task, Enter: an assistant request (queued when busy)."""
    w.key(ALT.AI, delay=0.5)
    w.key("g", delay=0.6)
    w.key(task, delay=0.3)
    w.key("\r", delay=0.8)


LAUNCH_LINE = "stream start backend=mock"


def _launches(trace):
    """How many requests the editor has launched, read from its own trace.

    The pane is not the count: a waiting line and its "Esc cancel" row scroll
    an earlier reply out of the pane although both requests ran."""
    return gui_owner.trace_text(trace).count(LAUNCH_LINE)


def _read_text(path):
    """What the file holds now, "" before it exists."""
    try:
        with open(str(path), errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-hold-end-32
@requires("enable-ai")
def test_a_queued_request_is_launched_after_the_hold_not_over_it(tmp_path):
    """Task one runs slowly (mock), task two is queued behind it, a button is
    held on the track; task one finishes while it is held: task two is not
    launched under the button, and is launched once the button is up."""
    trace = tmp_path / "ai.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "DONE finished", "XWPE_AI_TRACE": str(trace),
           **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", QUEUE_REPLY_AFTER)}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env,
                    filename="t.c") as w:
        _start_agent(w, "TASKONE")
        _start_agent(w, "TASKTWO")                    # busy: queued
        assert _launches(trace) == 1, "task two was launched while task one ran:\n" \
            + gui_owner.trace_text(trace)[-600:]
        w.key(SGR_PRESS, delay=0.5)
        w.key("", delay=QUEUE_HELD_S)                          # task one ends meanwhile
        assert _launches(trace) == 1, \
            "the queued request was launched under the held button:\n" + "\n".join(w.display())
        w.key(SGR_RELEASE, delay=0.5)
        assert wait_until(w, lambda: _launches(trace) >= 2, SHOWN_S * 2,
                          "the queued task two to be launched after the release"), \
            "the queued request never ran after the release:\n" + "\n".join(w.display())


# @scenario SC-hold-end-33
def test_a_kept_fill_of_an_ended_session_is_not_drawn(tmp_path):
    """gdb's answer to a new watch comes while the Debug menu is open and is
    kept; the session is ended from that menu; the key loop then replays
    nothing: the Watches window of a dead session is not filled."""
    _need("gcc", "gdb")
    trace = tmp_path / "ui.trace"
    with _c_session(tmp_path, env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        _start_c_session(w)
        w.key(CTRL_G, "w", delay=0.8)
        w.key("x", delay=0.1)
        w.burst("\r", "\033d", delay=0.5)
        assert wait_until(w, lambda: WINDOWS_KEPT in _read_text(trace), SHOWN_S,
                          "gdb's answer to be kept behind the open menu"), \
            "the answer was not kept:\n" + _read_text(trace)[-600:]
        w.key("q", delay=1.0)
        assert w.alive()
        assert _watch_value(w, "x") is None, \
            "the Watches window of an ended session was filled:\n" + "\n".join(w.display())


# @scenario SC-hold-end-31
def test_a_watches_answer_that_arrives_during_a_hold_is_shown_after_it(tmp_path):
    """A watch is added with the button pressed the moment the dialog closes:
    gdb's answer comes while the button is held, is kept (the trace says so),
    does not fill the Watches window until the release, and does then."""
    _need("gcc", "gdb")
    trace = tmp_path / "ui.trace"
    with _c_session(tmp_path, env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        _start_c_session(w)
        w.key(CTRL_G, "w", delay=0.8)
        w.key("x", delay=0.1)
        w.burst("\r", SGR_PRESS, delay=0.5)
        assert wait_until(w, lambda: WINDOWS_KEPT in _read_text(trace), SHOWN_S,
                          "gdb's answer to be kept behind the held button"), \
            "the answer was not served while the button was held:\n" + _read_text(trace)[-600:]
        assert _watch_value(w, "x") is None, "the Watches window was filled under the held button"
        w.key(SGR_RELEASE, delay=0.5)
        assert _wait_for(w, lambda: _watch_value(w, "x") is not None, START_TIMEOUT_S), \
            "the Watches window was not filled after the release"
        assert _read_text(trace).count(WINDOWS_KEPT) == 1, "the fill was kept more than once"
