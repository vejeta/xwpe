"""A held start never stops the editor: keys land, the screen repaints and Esc ends the start.

An overlay start is held until its helper says it is ready (see test_ai_contain_overlay_hold.py).
The wait is on the editor's loop, not a stop of it.  The test seam XWPE_TEST_HOLD_GATE makes
the editor decide a held start only once a row writes to a fifo, so a row holds a start for as long as
it likes with no clock and no sleep: whatever the row does meanwhile is done under a held start.
"""
import os
import threading

from host_tools import needs
from build_config import requires
import gui_owner
from wpe_driver import wait_trace
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import RUN_EDIT, _session, _press_c, _end_of_commit
from test_ai_contain_d185_hooks import ESC, _wait_box
from test_ai_contain_overlay_hold import HOLD_GO, HOLD_ABORT, HOOKS_PROFILE, SWAP_VARIABLE, READ_THE_KEY, FAKE_KEY, _fake_home

pytestmark = [requires("enable-ai"), needs("git", "fact:namespaces")]

GATE_VARIABLE = "XWPE_TEST_HOLD_GATE"
HELD = "child start held"
COMMIT_WORD = "commit.gpgsign=false:"       # in the command line of the commit's start only
SHUT = "child hold gate shut"
RELEASED = "contain hold released"
DEAF_VARIABLE = "XWPE_TEST_HOLD_DEAF"
BOUND_MS = 1500
BOUND_TRACE = "the helper was not ready in time"
RESIZED_COLS, RESIZED_ROWS = 120, 36


def _gate(path):
    """Make the fifo @path (beside the workspace, not in it: the editor reads it, the sandbox never does)."""
    os.mkfifo(path)


def _open_gate(path):
    """Write to the gate (the editor has it open for reading since the start was held): the decision may come."""
    def opener():
        fd = os.open(path, os.O_WRONLY)
        os.write(fd, b"x")
        os.close(fd)

    worker = threading.Thread(target=opener, daemon=True)
    worker.start()
    return worker


def _held_session(tmp_path, hook, steps, more=None):
    """A hooks' commit whose helper waits on a gate; (the repository, head before, shown, trace)."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": hook})
    gate = str(tmp_path / "ready.gate")
    before = _head(ws, tmp_path)
    ui = tmp_path / "ui.trace"
    env = dict(more or {}, XWPE_UI_TRACE=str(ui), **{GATE_VARIABLE: COMMIT_WORD + gate})   # the commit's start waits

    def run(s, trace):
        _gate(gate)                 # made once the review is open: only the commit's start waits on it
        steps(s, trace, ui, gate)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, run, more=env)
    return ws, before, shown, trace + (ui.read_text() if ui.exists() else "")


def _held_and_repainting(s, ui):
    """The start is held, and the editor still repaints: a resize reaches the screen."""
    assert wait_trace(s, str(ui), SHUT), "the commit's start was never held"
    s.resize(RESIZED_COLS, RESIZED_ROWS)
    assert len(s.display(drain=0)) == RESIZED_ROWS, "the screen did not repaint to the new size while the start was held"


# @scenario SC-ai-contain-bind-swap-p4-async-esc
def test_a_held_start_repaints_and_esc_ends_it(tmp_path):
    def steps(s, trace, ui, gate):
        _press_c(s)
        _wait_box(s, trace)                 # the hooks' box is up: a key sent now is the box's
        _held_and_repainting(s, ui)
        s.key(ESC, delay=0.5)
        assert wait_trace(s, str(ui), RELEASED), "Esc did not end the held start"

    ws, before, shown, trace = _held_session(tmp_path, "#!/bin/sh\nexit 0\n", steps)
    assert _head(ws, tmp_path) == before, "the command ran although its start was ended while held:\n" + shown


# @scenario SC-ai-contain-bind-swap-p4-async-go
def test_a_held_start_goes_on_once_its_helper_is_ready(tmp_path):
    def steps(s, trace, ui, gate):
        _press_c(s)
        _held_and_repainting(s, ui)
        _open_gate(gate)
        _end_of_commit(s, trace)

    ws, before, shown, trace = _held_session(tmp_path, "#!/bin/sh\nexit 0\n", steps)
    assert HOLD_GO in trace, "the held start never went:\n" + trace[-800:]
    assert _head(ws, tmp_path) != before, "the commit was not made:\n" + shown


# @scenario SC-ai-contain-bind-swap-p4-async-bound
def test_a_held_start_whose_helper_is_never_heard_ends_at_its_bound(tmp_path):
    """The bound is the hold's whole wait: the test's gated start never hears READY, and ends at it,
    unstarted, with words that say the sandbox was not ready (not that a folder was replaced)."""
    def steps(s, trace, ui, gate):
        _press_c(s)
        _held_and_repainting(s, ui)
        assert wait_trace(s, str(ui), RELEASED), "the held start never ended at its bound"

    more = dict(gui_owner.product_env("XWPE_TEST_HOLD_BOUND_MS", BOUND_MS), **{DEAF_VARIABLE: "1"})
    ws, before, shown, trace = _held_session(tmp_path, "#!/bin/sh\nexit 0\n", steps, more)
    assert _head(ws, tmp_path) == before, "the command ran although its helper was never ready:\n" + shown
    assert BOUND_TRACE in trace, "the bound was not said:\n" + trace[-800:]
    assert "was replaced" not in shown + trace, "the bound was said as a replaced folder:\n" + trace[-800:]


# @scenario SC-ai-contain-bind-swap-p4-async-swap
def test_a_swap_during_a_long_hold_still_aborts(tmp_path):
    home = _fake_home(tmp_path)
    ws = tmp_path / "ws"
    swap = "after:%s:%s:%s" % (ws, home, HOOKS_PROFILE)

    def steps(s, trace, ui, gate):
        _press_c(s)
        _held_and_repainting(s, ui)
        _open_gate(gate)
        assert wait_trace(s, str(ui), HOLD_ABORT), "the swap was not seen at the end of the hold"

    _, before, shown, trace = _held_session(tmp_path, READ_THE_KEY, steps, {SWAP_VARIABLE: swap})
    assert FAKE_KEY not in shown + trace, "the home showed at the swapped workspace:\n" + shown
