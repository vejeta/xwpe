"""A Yes/No box the program opens takes a plain key only after a second of silence, on X11.

The assistant's edit reply that would destroy the file is asked about after a
slow reply.  Text typed meanwhile must not answer it: a plain key and Enter
are dropped until a second without any key, and Escape declines.  The Wayland
twin (tests/wayland/test_message_box_net.py) runs this same body; the terminal
rows are in tests/test_message_box_net.py.
"""
import os

import gui_owner
import pytest
from gui_owner import holds_within

from conftest import _sleep

SETTLE_S = 0.5
SILENCE_S = 1.4
REPLY_DELAY_MS = 3000
QUESTION_WAIT_S = 15
SOURCE = "int a = 1;\nint b = 2;\n"


def _traces(folder):
    """The editor's own trace and the assistant's, in the row's folder."""
    return {"XWPE_UI_TRACE": str(folder / "ui.trace"), "XWPE_AI_TRACE": str(folder / "ai.trace")}


SESSION = dict(
    XWPE_TEST_SOURCE=SOURCE,
    XWPE_TEST_ENV_FOR=_traces,
    XWPE_AI_ENABLE="1",
    XWPE_AI_BACKEND="mock",
    XWPE_AI_MOCK_REPLY="I cannot do that\n",
    **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_DELAY_MS))


def _trace(xwpe, name):
    try:
        with open(os.path.join(os.path.dirname(xwpe.ui_trace), name)) as fh:
            return fh.read()
    except OSError:
        return ""


def _ask(xwpe):
    """Alt-A e, an instruction, Enter: the reply comes three seconds later."""
    _sleep(SETTLE_S)
    xwpe.key("alt+a", "e", delay=0.4)
    for letter in "do it":
        xwpe.key("space" if letter == " " else letter, delay=0.05)
    xwpe.key_now("Return")             # the waiting line animates: no settle wait from here


@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_text_typed_while_the_reply_comes_answers_nothing(xwpe):
    """Typed text, then y and Enter at the late question: they answer nothing;
    Escape declines."""
    _ask(xwpe)
    for letter in "yyyy":
        xwpe.key_now(letter)
        _sleep(0.1)
    assert holds_within(lambda: "review anyway" in _trace(xwpe, "ui.trace") or
                        "reply" in _trace(xwpe, "ai.trace"),
                        "the reply to come", QUESTION_WAIT_S, poll=0.2)
    _sleep(SETTLE_S)
    xwpe.key_now("y")
    xwpe.key_now("Return")
    _sleep(SETTLE_S)
    assert "edit reply declined" not in _trace(xwpe, "ai.trace"), \
        "a typed key answered the question"
    xwpe.key_now("Escape")
    assert holds_within(lambda: "edit reply declined" in _trace(xwpe, "ai.trace"),
                        "Escape to decline the question", QUESTION_WAIT_S, poll=0.2), \
        _trace(xwpe, "ai.trace")
    assert xwpe.proc.poll() is None, "xwpe died answering the question"


@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_a_user_who_waits_answers_the_late_question_with_his_first_key(xwpe):
    """Nothing typed: a second after the question opens, N answers it."""
    _ask(xwpe)
    assert holds_within(lambda: "reply" in _trace(xwpe, "ai.trace"),
                        "the reply to come", QUESTION_WAIT_S, poll=0.2)
    _sleep(SILENCE_S + SETTLE_S)
    xwpe.key_now("n")
    assert holds_within(lambda: "edit reply declined" in _trace(xwpe, "ai.trace"),
                        "N to decline the question", QUESTION_WAIT_S, poll=0.2), \
        _trace(xwpe, "ai.trace")
