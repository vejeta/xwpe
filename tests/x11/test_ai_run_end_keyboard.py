"""The end of a run leaves the keyboard in the window the user types in, under X11/Xft.

The terminal rows are in tests/test_run_end_keyboard.py and tests/test_ai_typed_through.py.  A graphical
row cannot read the screen, so where his letters went is read from the file he saved, what was sent to the
model and what the status row says from the editor's trace.  The same module runs under the native Wayland
backend through tests/wayland/test_ai_run_end_keyboard.py.  Self-skips if the graphical harness or
--enable-ai is missing.
"""
import os

import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner

WAIT_S = 30.0
LATE_MS = 4000                   # the run ends this late, so he can type before it does
AI_TRACE = "ai.trace"            # relative: the editor runs in the row's folder
BEFORE = ("call_a();", "call_b();", "call_c();")
AFTER = ("call_d();", "call_e();")
TASK_STARTED = "agent task=TASKONE"
SAYS = "status row says The assistant has finished: Alt-A A to go to it"


def _env():
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_MOCK_REPLY": "DONE finished",
        "XWPE_AI_TRACE": AI_TRACE,
    }
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_MS))
    return env


ENV = _env()


def _trace(xwpe):
    try:
        with open(os.path.join(os.path.dirname(xwpe.srcfile), AI_TRACE)) as fh:
            return fh.read()
    except OSError:
        return ""


def _wait_trace(xwpe, needle):
    wait_for(lambda: needle in _trace(xwpe), "the editor's trace to say %r" % needle, WAIT_S)


def _start_agent(xwpe):
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("TASKONE")
    xwpe.key_now("Return")      # the waiting line animates: no picture settles after it
    _wait_trace(xwpe, TASK_STARTED)


def _type_lines(xwpe, lines):
    for line in lines:
        xwpe.type_now(line)
        xwpe.key_now("Return")


def _saved(xwpe, last):
    xwpe.key_now("F2")
    wait_for(lambda: last in open(xwpe.srcfile).read(), "the saved file to hold %r" % last, WAIT_S)
    with open(xwpe.srcfile) as fh:
        return fh.read()


@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_code_typed_through_a_runs_end_is_in_the_file_under_x11(xwpe):
    _start_agent(xwpe)
    _type_lines(xwpe, BEFORE)
    _wait_trace(xwpe, SAYS)
    _type_lines(xwpe, AFTER)
    text = _saved(xwpe, AFTER[-1])
    assert "\n".join(BEFORE + AFTER) in text, "what he typed is not in his file, in order:\n" + text
    assert "chat prompt=" not in _trace(xwpe), "a line he typed was sent to the model"


@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_run_nobody_typed_during_leaves_the_keyboard_in_the_file_under_x11(xwpe):
    _start_agent(xwpe)
    _wait_trace(xwpe, SAYS)
    _type_lines(xwpe, AFTER)
    text = _saved(xwpe, AFTER[-1])
    assert "\n".join(AFTER) in text, "what he typed is not in his file, in order:\n" + text
    assert "chat prompt=" not in _trace(xwpe), "a line he typed was sent to the model"
