"""A question that opened while the user typed asks for nothing typed, under
X11/Xft (and under native Wayland through the twin of this module).

The terminal rows are in tests/test_ai_question_net.py, which read the screen.
The graphical harness reads the editor's own decisions, which it traces: "question
opens unarmed" says the box opened for a user who had pressed keys since his
last act, and a command asked that way is not run by a typed y or Enter.
The reply is slow (the mock's delay), so the keys really arrive while it comes.
Self-skips if the graphical harness or --enable-ai is missing.
"""
import os
import signal

import pytest
import gui_owner
from build_config import requires_gui
from conftest import wait_for
from test_ai_pane_clicks import _pixel as answer_pixel
from test_box_layout import CELL_H
from test_question_typeahead import Held, AI_TRACE, UI_TRACE, WAIT_S

WAITS = "agent question waits for the user"
UNARMED = "question became unarmed"
REPLY = "TOOL run_command printf A > ranword@@TURN@@DONE ok"
REPLY_DELAY_MS = 1500
ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_POLICY": "ask",
    "XWPE_AI_MOCK_REPLY": REPLY,
    **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_DELAY_MS),
    "XWPE_AI_TRACE": AI_TRACE,
    "XWPE_UI_TRACE": UI_TRACE,
    "XDG_STATE_HOME": "",
}


# @scenario SC-ai-turn-22
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True, ids=["slow-reply"])
def test_a_question_opened_while_he_types_is_unarmed_and_a_y_runs_nothing(xwpe):
    h = Held(xwpe)
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key_now("Return")                # sent at once: the pane counts seconds while a reply comes
    xwpe.key_now("b")                     # he types on while the reply comes: no wait for a still frame
    xwpe.key_now("c")
    # Either the step waits for the user (the keys came before the reply) or the
    # question opened and his keys then made it unarmed (they came just after).
    wait_for(lambda: WAITS in h.ai() or UNARMED in h.ai(),
             "the question to wait for the user or become unarmed", WAIT_S)
    xwpe.key("y", delay=0.5)
    xwpe.key("Return", delay=0.5)
    assert not h.made("ranword"), "a typed y or Enter ran a command nobody answered"
    xwpe.key("alt+a")                     # his own key opens it
    xwpe.key("o", delay=0.8)
    xwpe.key("y", delay=0.5)
    wait_for(lambda: h.made("ranword"), "the command after Alt-A O and y", WAIT_S)


HOST_ENGINE = """import sys, json
def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
sys.stdin.readline()
emit({"type": "system", "subtype": "init", "session_id": "m"})
open("hold.fifo").read()
for n in range(2):
    emit({"type": "control_request", "request_id": "r%d" % n, "request": {
        "subtype": "can_use_tool", "tool_name": "Bash",
        "input": {"command": "echo hi %d" % n}}})
    resp = sys.stdin.readline()
    open("answers.txt", "a").write(resp)
emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
"""
HOST_ENV = {
    "XWPE_KEEP_ANSWER_SILENCE": "1",       # the rule of the second is what this row is about
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": "",
    "XWPE_AI_POLICY": "ask",
    "XWPE_AI_TRACE": AI_TRACE,
    "XWPE_UI_TRACE": UI_TRACE,
    "XWPE_AI_AGENT_ENGINE": "claude-code",
    "XWPE_AI_HOST_CMD": "python3 engine.py",
    "XDG_STATE_HOME": "",
}
SILENCE_S = 1.3            # longer than the second a question waits for


def _answers(h):
    try:
        with open(os.path.join(h.folder, "answers.txt")) as fh:
            return len(fh.read().split("\n")) - 1
    except OSError:
        return 0


def _open_fifo_writer(h):
    try:
        return os.open(os.path.join(h.folder, "hold.fifo"), os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return None


@pytest.mark.parametrize("between", ["wheel", "click", "pgdn"])
# @scenario SC-ai-turn-35
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [HOST_ENV], indirect=True, ids=["hosted"])
def test_a_wheel_a_click_or_a_page_key_between_two_ys_is_not_silence_on_a_display(xwpe, between):
    """y answers the first hosted request; a wheel step, a click or PgDn comes; y
    again at once answers nothing; after a second of silence y answers."""
    h = Held(xwpe)
    with open(os.path.join(h.folder, "engine.py"), "w") as fh:
        fh.write(HOST_ENGINE)
    os.mkfifo(os.path.join(h.folder, "hold.fifo"))
    xwpe.key("alt+a")                  # he works in the pane, where each question opens by itself
    xwpe.key("a", delay=0.8)
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("go")
    xwpe.key_now("Return")
    os.close(wait_for(lambda: _open_fifo_writer(h), "the engine to read its hold", WAIT_S))
    wait_for(lambda: "question quiet for a second" in h.ai(),
             "the first question to be quiet for a second", WAIT_S)
    xwpe.key_now("y")
    wait_for(lambda: _answers(h) == 1, "the first answer", WAIT_S)
    # The key comes after the second question is on the screen: before that it
    # would fall in what the user does while the question opens, and the
    # question would open unarmed.
    wait_for(lambda: h.ai().count("question settled") >= 2, "the second question to settle", WAIT_S)
    quiet = h.ai().count("question quiet for a second")
    x, y = answer_pixel(h.ai(), "y")
    # The editor is stopped while the display sends the two events, so they are
    # both read at once, inside the second whatever the speed of the machine:
    # a stopped process is owed one tick when it runs again, never its whole stop.
    os.kill(xwpe.proc.pid, signal.SIGSTOP)
    try:
        if between == "wheel":
            xwpe.wheel(5, count=1, delay=0.1)
        elif between == "click":
            xwpe.click(x, y - CELL_H, delay=0.1)     # in the question's text, on none of its answers
        else:
            xwpe.key_now("Next")
        xwpe.key_now("y")
    finally:
        os.kill(xwpe.proc.pid, signal.SIGCONT)
    wait_for(lambda: "question ignored a key pressed again" in h.ai()[h.ai().rfind("question settled"):],
             "the y read inside the second", WAIT_S)
    assert _answers(h) == 1, "a y after a %s answered unread" % between
    wait_for(lambda: h.ai().count("question quiet for a second") > quiet,
             "the editor's line that the second is over", WAIT_S)
    xwpe.key("y", delay=1.0)
    wait_for(lambda: _answers(h) == 2, "the answer after a real second", WAIT_S)
