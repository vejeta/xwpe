"""Esc in the wait for a command the user stopped, for the callers that are not the commit's hooks.

An agent task runs a command that ignores the polite end signals and leaves a busy loop in its group.
Esc ends the task; the command is let go and keeps the workspace until its group is empty.  The next
start in the same workspace waits for it: the chat's read-only tool step (a search), and the hook of an
accepted edit.  The waiting box says what it waits for and how long, Esc stops the wait, and the
pane says that the wait was stopped, never that a command failed.  The chat does not go on with another
request to the model once the user stopped its step.

The folder is no git repository, the sandbox is off and the test seam that sets no timer for the wait's
bound is on, so the wait ends only by Esc.  No program of the row runs for ever: the busy loop is capped
by `ulimit -t`, and the editor ends it with the test process.
"""
import os
import re

import pytest

import gui_owner
from build_config import requires
from wpe_driver import WpeSession, ALT, home_beside, open_the_waiting_question, wait_screen, wait_trace, wait_until

pytestmark = requires("enable-ai")

ESC = "\033"
COLS, ROWS = 160, 40      # wide enough for the pane's longest line of this row on one row
SEED = "int main(void){return 0;}\n"
CHANGED = "int main(void){return 2;}\n"
# The command of the agent task: it ignores the end signals, leaves a busy loop that is a child of its shell
# (killed, it stays in the group as an ended orphan of the test process), says it is there, and waits.
STUB = "ulimit -t 60; trap '' TERM HUP INT; (while :; do :; done) & echo r > ready; wait"
NO_SANDBOX = {"XWPE_AI_CONTAIN_FORCE": "none", "XWPE_TEST_FAULT": "lease-no-bound:1"}
BOX_WORDS = "waiting for the stopped command"
BOX_LINE = re.compile(re.escape(BOX_WORDS) + r" \(\d+ s\)")
BOX_OPEN = gui_owner.box_open_line(gui_owner.LEASE_BOX)
WAITED = "contain start waited for a command let go"
CANCELLED_AGENT = "agent tool cancelled"
CANCELLED_CHAT = "chat cancelled"
CHAT_DONE = "chat done"
REQUEST = "mock request"
REVIEW_BOX = "Proposed change"
TOOL_LINE = "[agent] stopped while waiting for the stopped command;"       # the rest wraps in the pane
HOOK_LINE = "[hook] stopped before it started: it was waiting for the stopped command"
NOT_RUN = ("127", "could not run")
REQUESTS_BEFORE = 2          # the agent task's and the chat's (or the edit's): nothing after the stop


def _text(path):
    return gui_owner.trace_text(path)


def _screen(s):
    return "\n".join(s.display(drain=0))


def _env(tmp_path, second_turn, with_hook):
    """The editor's environment: three turns, the agent's command, the second request's reply, a closing answer."""
    home = home_beside(tmp_path)
    if with_hook:
        cfg = os.path.join(home, ".config", "xwpe")
        os.makedirs(cfg)
        with open(os.path.join(cfg, "xwperc"), "w") as fh:
            fh.write("[Programming]\nAIEditHook : true\n")
    reply = "@@TURN@@".join(["TOOL run_command " + STUB, second_turn, "DONE answered after the stop"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "XWPE_UI_TRACE": str(tmp_path / "ui.trace"), "HOME": home}
    env.update(NO_SANDBOX)
    return env


def _let_go_the_stubborn_command(s, tmp_path):
    """Run the agent task, wait until its command is there, stop the task: the command is let go."""
    trace = tmp_path / "ai.trace"
    s.key(ALT.AI)
    s.key("g")
    s._drain(0.5)
    s.key("run it")
    s.key("\r", delay=0.5)
    assert wait_until(s, lambda: (tmp_path / "ready").exists(), 60, what="the command to say it is there"), \
        _text(trace)[-600:]
    s.key(ESC, delay=0.2)
    assert wait_trace(s, trace, CANCELLED_AGENT, 60), _text(trace)[-600:]
    _keep_the_stopped_tasks_review(s, trace)


def _keep_the_stopped_tasks_review(s, trace):
    """The stopped task wrote a file (it said it was there), so its review is owed and the next request waits
    for it: the row opens it (Alt-A O, as a key was pressed since the request) and keeps the change."""
    open_the_waiting_question(s)
    assert wait_trace(s, trace, "changeset review settled", 60), _text(trace)[-600:]
    s.key("a", delay=0.8)
    assert wait_trace(s, trace, "changeset keep all", 60), _text(trace)[-600:]


def _ask_the_chat(s):
    s.key(ALT.AI)
    s.key("a")
    s._drain(0.4)
    s.key("look for main")
    s.key("\r", delay=0.5)


def _edit_and_accept(s):
    s.key(ESC, delay=0.6)                      # leave the pane the stopped task left armed: back to the file
    s.key(ALT.AI)
    s.key("e")
    s._drain(0.4)
    s.key("change it")
    s.key("\r", delay=0.8)
    assert wait_screen(s, REVIEW_BOX), "no review box"
    s.key("y", delay=0.5)


def _stop_the_wait(s, tmp_path):
    """Wait for the box, read what it says, press Esc, wait until the start was answered.  Returns the box's text."""
    trace = tmp_path / "ai.trace"
    assert wait_trace(s, trace, BOX_OPEN, 60), _text(trace)[-600:]
    said = _screen(s)
    s.key(ESC, delay=0.2)
    ui = tmp_path / "ui.trace"
    assert wait_trace(s, ui, WAITED, 60), _text(ui)[-600:] + _text(trace)[-600:]
    return said


def _requests(tmp_path):
    return _text(tmp_path / "ai.trace").count(REQUEST)


def _the_chat_ended(tmp_path):
    """The chat's turn ended: by the stop (cancelled), or, in the defect, by an answer to a third request."""
    text = _text(tmp_path / "ai.trace")
    return CANCELLED_CHAT in text or CHAT_DONE in text


def _no_request_after_the_stop(s, tmp_path):
    """Wait for the end of the chat's turn, whichever way it comes, then read that the stop was it and that the
    model was asked no more than before."""
    assert wait_until(s, lambda: _the_chat_ended(tmp_path), 60, what="the end of the chat's turn"), \
        _text(tmp_path / "ai.trace")[-800:]
    assert CANCELLED_CHAT in _text(tmp_path / "ai.trace"), _text(tmp_path / "ai.trace")[-800:]
    assert _requests(tmp_path) == REQUESTS_BEFORE, _text(tmp_path / "ai.trace")[-800:]


def _assert_the_wait_was_stopped(shown, line):
    for bad in NOT_RUN:
        assert bad not in shown, shown
    assert line in shown, shown


# @scenario SC-ai-contain-lease-wait-tool-step
def test_esc_in_the_wait_stops_the_chats_tool_step_and_the_chat_asks_no_more(tmp_path):
    """The box names what it waits for and its seconds whole; Esc ends the step as stopped, the pane says so, and
    no further request goes to the model."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, "TOOL grep main", False), cols=COLS,
                    rows=ROWS) as s:
        _let_go_the_stubborn_command(s, tmp_path)
        _ask_the_chat(s)
        said = _stop_the_wait(s, tmp_path)
        assert BOX_LINE.search(said), said
        _no_request_after_the_stop(s, tmp_path)
        _assert_the_wait_was_stopped(_screen(s), TOOL_LINE)


# @scenario SC-ai-contain-lease-wait-file-hook
def test_esc_in_the_wait_stops_the_hook_of_an_accepted_edit(tmp_path):
    """The hook of an accepted edit waits for the stopped command; Esc ends it as stopped before it started, not
    as a command that could not run (exit status 127)."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, CHANGED, True), filename="t.c", cols=COLS,
                    rows=ROWS) as s:
        _let_go_the_stubborn_command(s, tmp_path)
        _edit_and_accept(s)
        said = _stop_the_wait(s, tmp_path)
        assert BOX_LINE.search(said), said
        assert wait_screen(s, "stopped before it started"), _screen(s)
        assert _requests(tmp_path) == REQUESTS_BEFORE, _text(tmp_path / "ai.trace")[-800:]
        _assert_the_wait_was_stopped(_screen(s), HOOK_LINE)
