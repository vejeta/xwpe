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
from wpe_driver import (ALT, OwnWaySession, WAIT_SCALE, wait_screen,
                        wait_trace, wait_until)

ORIG = "int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nint e = 5;\n"
NEW = "int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nint e = 55;\n"
MOCK_DELAY_BASE_S = 3
MOCK_DELAY_MS = MOCK_DELAY_BASE_S * 1000     # the owner stretches it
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
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, 500),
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
    """The reply is kept behind the task prompt; Return (closes the prompt) and
    "y" arrive in one write: "y" is typed into the window, the review does not
    open by itself (the user pressed keys since his request), nothing is
    applied, and the opening key brings the review whole."""
    ai_trace, ui_trace = tmp_path / "ai.trace", tmp_path / "ui.trace"
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, MOCK_DELAY_MS),
                    filename="t.c") as s:
        _start_edit(s, ai_trace)
        _open_prompt_and_outlive_the_reply(s, ai_trace)
        s.burst(RETURN, "y")
        assert wait_trace(s, ai_trace, "question waits for the user", 8), _read(ai_trace)
        assert BOX not in _screen(s), _screen(s)
        assert "edit applied" not in _read(ai_trace), _read(ai_trace)
        assert "y" in _screen(s), _screen(s)
        _open_the_question(s)
        assert wait_screen(s, BOX, 8), _screen(s)
        s.key(ESC)


# @scenario SC-ai-turn-03
def test_esc_before_the_turn_cancels_the_task(tmp_path):
    """The same gap with Esc and Esc in one write: the first closes the
    prompt, the second cancels the task, and no box opens."""
    ai_trace, ui_trace = tmp_path / "ai.trace", tmp_path / "ui.trace"
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, MOCK_DELAY_MS),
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
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(ai_trace, ui_trace, MOCK_DELAY_MS),
                    filename="t.c") as s:
        _start_edit(s, ai_trace)
        _open_prompt_and_outlive_the_reply(s, ai_trace)
        s.burst(RETURN, CTRL_W)
        assert BOX not in "\n".join(s.display(drain=1.5)), _screen(s)
        assert s.alive(), "the editor ended"
        assert "edit applied" not in _read(ai_trace), _read(ai_trace)


# ---- a question opens by itself only for a user who is waiting for it ----
#
# The user sends a request, then goes on typing in the text while the
# assistant works.  Whatever he types, a "y", an Enter, an "a", is for the
# text: no question opens, nothing is approved, the pane says which key opens
# it, and that key is never the answer.

KEY_GAP_S = 0.3                 # one key every 300 ms
SILENCE_S = 1.2                 # longer than the second a question waits for
OPEN_QUESTION = "o"             # Alt-A O
WAITS = "a question waits for you"
APPROVE = "APPROVE?"
ASK_REPLY_DELAY_MS = 2000


def _ask_env(tmp_path, reply, delay_ms=ASK_REPLY_DELAY_MS):
    env = _env(tmp_path / "ai.trace", tmp_path / "ui.trace", delay_ms)
    env["XWPE_AI_MOCK_REPLY"] = reply
    env["XWPE_AI_POLICY"] = "ask"
    return env


def _type_on(s, keys):
    """One key every KEY_GAP_S, whatever the wait scale."""
    s.key_at_his_pace(*keys, pace=KEY_GAP_S)


def _start_agent(s, task):
    s.key(ALT.AI)
    s.key("g")
    s.key(task)
    s.key(RETURN, delay=0.5)


def _open_the_question(s):
    s.key(ALT.AI)
    s.key(OPEN_QUESTION)


@pytest.mark.parametrize("probe", ["y", "a", RETURN])
# @scenario SC-ai-turn-06
def test_a_key_typed_for_the_text_does_not_approve_a_command(tmp_path, probe):
    """The agent asks to run a command while the user types on one key every
    300 ms: the command does not run, every letter is in the text, the pane
    says a question waits and which key opens it."""
    marker = tmp_path / "PWNED"
    env = _ask_env(tmp_path, "TOOL run_command touch %s" % marker)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start_agent(s, "touch it")
        _type_on(s, "bc" + probe + "defghijklmn")
        s._drain(SILENCE_S)                  # a slow machine runs what was answered a moment later
        assert not marker.exists(), "the command ran on a key typed for the text"
        assert APPROVE not in _screen(s) or "to answer" in _screen(s), _screen(s)
        assert wait_screen(s, WAITS) or "to answer" in _screen(s), \
            "no waiting line:\n%s" % _screen(s)
        assert "bc" in _screen(s) and "defghijklmn" in _screen(s), _screen(s)


# @scenario SC-ai-turn-07
def test_the_opening_key_opens_the_question_and_n_refuses(tmp_path):
    """After the waiting line, the opening key opens the whole question and is
    not its answer; n refuses and the command never runs."""
    marker = tmp_path / "PWNED"
    env = _ask_env(tmp_path, "TOOL run_command touch %s" % marker)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start_agent(s, "touch it")
        _type_on(s, "bcdefghijkl")
        assert wait_screen(s, WAITS), _screen(s)
        _open_the_question(s)
        assert wait_screen(s, APPROVE), "the question did not open:\n%s" % _screen(s)
        assert not marker.exists()
        s.key("n", delay=1.0)
        assert not marker.exists(), "n did not refuse"


# @scenario SC-ai-turn-08
def test_the_opening_key_opens_the_question_and_y_runs_it(tmp_path):
    marker = tmp_path / "PWNED"
    env = _ask_env(tmp_path, "TOOL run_command touch %s@@TURN@@DONE done" % marker)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start_agent(s, "touch it")
        _type_on(s, "bcdefghijkl")
        assert wait_screen(s, WAITS), _screen(s)
        _open_the_question(s)
        assert wait_screen(s, APPROVE), _screen(s)
        s.key("y", delay=1.0)
        assert wait_until(s, marker.exists, what="the approved command to run")


# @scenario SC-ai-turn-09
def test_a_key_typed_for_the_text_does_not_approve_a_write(tmp_path):
    """The same for write_file: the file is not made."""
    target = tmp_path / "out.txt"
    env = _ask_env(tmp_path, "TOOL write_file out.txt\nhello\n@@END")
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start_agent(s, "write it")
        _type_on(s, "bcydefghijklmn")
        s._drain(SILENCE_S)
        assert not target.exists(), "the file was written on a key typed for the text"
        assert wait_screen(s, WAITS) or "to answer" in _screen(s), _screen(s)
        _open_the_question(s)
        assert wait_screen(s, "Write out.txt"), _screen(s)
        s.key("y", delay=1.0)
        assert wait_until(s, target.exists, what="the approved write")


# @scenario SC-ai-turn-10
def test_an_edit_review_is_not_applied_by_keys_typed_in_another_window(tmp_path):
    """The user opens the File Manager after sending an Edit and types in its
    name field: the review does not open and nothing is applied; the opening
    key brings the review whole, and y applies it once."""
    ai_trace, ui_trace = tmp_path / "ai.trace", tmp_path / "ui.trace"
    env = _env(ai_trace, ui_trace, ASK_REPLY_DELAY_MS)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start_edit(s, ai_trace)
        s.key("\033OR", delay=0.5)           # the File Manager: his own act
        _type_on(s, "ayq" + "wxyz")
        assert wait_trace(s, ai_trace, "edit reply held", 20), _read(ai_trace)
        s.key(ESC)                           # the File Manager closes: the turn comes
        assert wait_trace(s, ai_trace, "question waits for the user", 20), _read(ai_trace)
        assert "edit applied" not in _read(ai_trace), _read(ai_trace)
        assert BOX not in _screen(s), _screen(s)
        _open_the_question(s)
        assert wait_screen(s, BOX, 10), _screen(s)
        s.key("y", delay=1.0)
        assert wait_trace(s, ai_trace, "edit applied", 10), _read(ai_trace)
        assert _read(ai_trace).count("edit applied") == 1
