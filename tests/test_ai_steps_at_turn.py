"""The assistant's steps open their boxes at the key loop's turn.

A reply, a tool's page or a run's end is seen by a callback of the assistant;
the review, the approval or the diff box it leads to reads keys, so it opens
at the key loop's turn, between two keys, and never inside the callback.  The
rows use the mock backend and read the UI trace (XWPE_UI_TRACE) beside the
assistant's own (XWPE_AI_TRACE).

Seam 1: a task's reply (Edit here; Complete, Agent, Plan and the check before
a task go through the same function).

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_steps_at_turn.py
"""
import pytest
import gui_owner
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace

ORIG = "int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nint e = 5;\n"
NEW = "int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nint e = 55;\n"
MOCK_DELAY_MS = 3000            # on a machine at scale 1; the owner stretches it
BOX = "Proposed change"
PROMPT = "AI agent task"
ESC = "\033"
RETURN = "\r"
CTRL_W = "\x17"
STRAYS = ("modal under a callback", "modal under a paint replay")

pytestmark = requires("enable-ai")


def _read(path):
    return path.read_text() if path.exists() else ""


def _env(ai_trace, ui_trace, delay_ms):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": NEW,
        **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", delay_ms),
        "XWPE_AI_TRACE": str(ai_trace),
        "XWPE_UI_TRACE": str(ui_trace),
    }


def _screen(s):
    return "\n".join(s.display())


def _start_edit(s, ai_trace):
    s.key(ALT.AI)
    s.key("e")
    s._drain(0.4)
    s.key("do it")
    s.key("\r", delay=0.8)
    assert wait_trace(s, ai_trace, "edit stream fd=", 10), _read(ai_trace)


def _open_prompt_and_outlive_the_reply(s, ai_trace):
    s.key(ALT.AI, delay=0.3)
    s.key("g", delay=0.3)
    assert PROMPT in _screen(s), _screen(s)
    assert wait_trace(s, ai_trace, "edit reply held", 20), _read(ai_trace)


def _in_order(text, *needles):
    at = 0
    for needle in needles:
        found = text.find(needle, at)
        if found < 0:
            return False
        at = found + len(needle)
    return True


# @scenario SC-ai-turn-01
def test_a_reply_opens_its_box_at_the_turn(tmp_path):
    """Seam 1: the mock edit reply arrives, no key is pressed: the review box
    opens, a turn ran before its box took the screen, and nothing was opened
    inside a callback or a paint replay."""
    ai_trace, ui_trace = tmp_path / "ai.trace", tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, 500),
                    filename="t.c") as s:
        _start_edit(s, ai_trace)
        assert wait_screen(s, BOX, 15), _screen(s)
        log = _read(ui_trace)
        assert _in_order(_read(ai_trace), "edit reply kept for the turn", "edit reply delivered"), \
            _read(ai_trace)
        assert _in_order(log, "paint turn", "modal enter"), log
        for stray in STRAYS:
            assert stray not in log, log
        s.key(ESC)


# @scenario SC-ai-turn-02
def test_a_key_typed_before_the_turn_is_not_the_boxs_answer(tmp_path):
    """The reply is kept behind the task prompt; Esc (closes the prompt) and
    "y" arrive in one write: "y" is typed into the window and the box is still
    unanswered, so nothing was applied."""
    ai_trace, ui_trace = tmp_path / "ai.trace", tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, MOCK_DELAY_MS),
                    filename="t.c") as s:
        _start_edit(s, ai_trace)
        _open_prompt_and_outlive_the_reply(s, ai_trace)
        s.burst(RETURN, "y")
        assert wait_screen(s, BOX, 8), _screen(s)
        assert "edit applied" not in _read(ai_trace), _read(ai_trace)
        s.key(ESC)
        assert "y" in _screen(s), _screen(s)


# @scenario SC-ai-turn-03
def test_esc_before_the_turn_cancels_the_task(tmp_path):
    """The same gap with Esc and Esc in one write: the first closes the
    prompt, the second cancels the task, and no box opens."""
    ai_trace, ui_trace = tmp_path / "ai.trace", tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, MOCK_DELAY_MS),
                    filename="t.c") as s:
        _start_edit(s, ai_trace)
        _open_prompt_and_outlive_the_reply(s, ai_trace)
        s.burst(RETURN, ESC)
        assert wait_trace(s, ai_trace, "edit cancelled", 8), _read(ai_trace)
        assert BOX not in "\n".join(s.display(drain=1.0)), _screen(s)
        assert "edit reply delivered" not in _read(ai_trace), _read(ai_trace)


# @scenario SC-ai-turn-04
def test_a_window_closed_before_the_turn_gets_no_box(tmp_path):
    """The same gap with Esc and Ctrl-W in one write: the window the reply is
    for is gone, no box opens, nothing crashes (run under wpe-asan too)."""
    ai_trace, ui_trace = tmp_path / "ai.trace", tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, MOCK_DELAY_MS),
                    filename="t.c") as s:
        _start_edit(s, ai_trace)
        _open_prompt_and_outlive_the_reply(s, ai_trace)
        s.burst(RETURN, CTRL_W)
        assert BOX not in "\n".join(s.display(drain=1.5)), _screen(s)
        assert s.alive(), "the editor ended"
        assert "edit applied" not in _read(ai_trace), _read(ai_trace)
