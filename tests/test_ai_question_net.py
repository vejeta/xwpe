"""A question of the assistant that opens for a user who is typing is unarmed.

The step that waits (test_ai_steps_at_turn.py) is the comfortable case for a
question that can be foreseen.  Every opener of a question is also behind a
net where the answer is read: when the user pressed keys since his last act,
the question opens unarmed, its last row names the key that arms it, no key
and no click answers until that key comes, and Esc is a no.  In a question
that opened by itself Enter answers nothing until another key was pressed in
it, because a held Enter cannot be told from a new one on a terminal.  The
rows type one key every 300 ms.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_net.py
"""
import os
import textwrap

import pytest
import gui_owner
from build_config import requires
from wpe_driver import (ALT, OwnWaySession, go_to_the_pane, WAIT_SCALE, wait_screen,
                        wait_trace, wait_until)

pytestmark = requires("enable-ai")

ORIG = "int a = 1;\nint b = 2;\n"
RETURN = "\r"
ESC = "\033"
KEY_GAP_S = 0.3
SILENCE_S = 1.2            # longer than the second a question waits for
REPLY_DELAY_MS = 2000      # the owner stretches it
UNARMED = "question opens unarmed"
ARM_ROW = "Alt-A O to answer"
WAITS = "a question waits for you"
APPROVE = "APPROVE?"

HOST_ENGINE = textwrap.dedent('''\
    import sys, json, time
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    open("hold.fifo").read()        # the row lets the engine go when it has typed
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Bash",
        "input": {"command": "echo hi"}}})
    resp = sys.stdin.readline()
    open("answer.txt", "w").write(resp)
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')


def _read(path):
    return path.read_text() if path.exists() else ""


def _release(tmp_path):
    """Let the stand-in engine, which reads hold.fifo before it asks, go on."""
    os.close(os.open(str(tmp_path / "hold.fifo"), os.O_WRONLY))


def _screen(s):
    return "\n".join(s.display())


def _env(tmp_path, reply, policy="ask", delay_ms=REPLY_DELAY_MS):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply,
            **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", delay_ms),
            "XWPE_AI_POLICY": policy, "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
            "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}


def _type_on(s, keys, gap=KEY_GAP_S):
    s.key_at_his_pace(*keys, pace=gap)


def _start(s, key="g", task="go"):
    s.key(ALT.AI)
    s.key(key)
    s.key(task)
    s.key(RETURN, delay=0.3)


def _arm(s):
    s.key(ALT.AI)
    s.key("o")


# ---- the policy decides what asks ----------------------------------------

@pytest.mark.parametrize("policy,reply,name", [
    ("auto", "TOOL run_command touch %s", "RAN"),
    ("edits", "TOOL write_file %s\nhello\n@@END", "WROTE"),
])
# @scenario SC-ai-turn-11
def test_a_tool_the_dial_passes_runs_while_the_user_types(tmp_path, policy, reply, name):
    """With the dial at auto (a command) or edits (a write) the run asks nothing:
    it goes on and finishes while the user types, no question waits."""
    target = tmp_path / name
    env = _env(tmp_path, (reply % target) + "@@TURN@@DONE ok", policy)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bcydefghijklmn")
        assert wait_until(s, target.exists, what="the tool the dial passes"), _screen(s)
        # The tool did not wait for him.  The end of the run, which brings its
        # review, is a question of its own: it waits for the user who is still
        # typing, but only after the tool ran.
        text = _read(tmp_path / "ai.trace")
        waited = text.find("question waits for the user")
        assert waited < 0 or waited > text.find("agent tool="), text


# @scenario SC-ai-turn-12
def test_a_command_the_dial_asks_about_waits_under_edits(tmp_path):
    """Under edits a command still asks: it waits for the user who types."""
    marker = tmp_path / "PWNED"
    env = _env(tmp_path, "TOOL run_command touch %s" % marker, "edits")
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bcydefghijklmn")
        assert wait_screen(s, WAITS), _screen(s)
        assert not marker.exists()


# ---- the line stays ---------------------------------------------------------

# @scenario SC-ai-turn-13
def test_the_waiting_line_stays_on_the_status_row_through_typed_letters(tmp_path):
    """Ten more letters after the question began to wait: the status row still
    says it, not the key hints."""
    marker = tmp_path / "PWNED"
    env = _env(tmp_path, "TOOL run_command touch %s" % marker)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bcdefghijkl")
        assert wait_screen(s, WAITS), _screen(s)
        _type_on(s, "mnopqrstuv")
        last = s.display(drain=0)[-1]
        assert "Alt-A O" in last, "the status row lost the line:\n%s" % _screen(s)
        assert not marker.exists()


def test_the_waiting_line_is_back_on_the_status_row_when_a_quit_is_taken_back(tmp_path):
    """A question waits, the file he typed in is unsaved, Alt-X asks about it and Esc takes the quit back: the
    status row names the key that opens the question again when the box is gone, not only after his next key."""
    marker = tmp_path / "PWNED"
    env = _env(tmp_path, "TOOL run_command touch %s" % marker)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bcdefghijkl")
        assert wait_screen(s, WAITS), _screen(s)
        s.key("\033x", delay=0.6)                      # Alt-X: the file has his letters in it, and the task waits
        assert wait_screen(s, "Quit xwpe?") and "unsaved changes" in _screen(s), _screen(s)
        s.key("\033", delay=0.4)                       # Esc: the quit is taken back
        assert wait_until(s, lambda: "Alt-A O" in s.display(drain=0)[-1], what="the row to say the key again"), \
            _screen(s)
        assert not marker.exists()


def test_the_reviews_line_is_back_on_the_status_row_when_a_quit_is_taken_back(tmp_path):
    """The run wrote a file while he typed, so its review waits for his key and the row names the key; Alt-X asks
    about his unsaved letters, Esc takes the quit back: the row names the key again when the box is gone."""
    target = tmp_path / "WROTE"
    env = _env(tmp_path, "TOOL write_file %s\nhello\n@@END" % target, "edits")
    env["XWPE_AI_MOCK_REPLY"] += "@@TURN@@DONE ok"
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bcdefghijklmn")
        assert wait_until(s, target.exists, what="the run's write"), _screen(s)
        assert wait_until(s, lambda: "Alt-A O" in s.display(drain=0)[-1], what="the row to name the key"), _screen(s)
        s.key("\033x", delay=0.6)
        assert wait_screen(s, "NOT saved!"), _screen(s)      # his letters alone: the review is kept for the next start
        s.key("\033", delay=0.4)
        assert wait_until(s, lambda: "Alt-A O" in s.display(drain=0)[-1], what="the row to name the key again"), \
            _screen(s)


# @scenario SC-ai-turn-27
def test_the_waiting_line_leaves_the_status_row_when_esc_cancels_the_run(tmp_path):
    """Esc cancels the run whose question waits: nothing waits any more, and the
    status row does not go on saying Alt-A O opens it."""
    marker = tmp_path / "PWNED"
    env = _env(tmp_path, "TOOL run_command touch %s" % marker)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bcdefghijkl")
        assert wait_screen(s, WAITS), _screen(s)
        s.key(ESC, delay=1.0)
        assert wait_trace(s, tmp_path / "ai.trace", "agent cancelled", 10), _read(tmp_path / "ai.trace")
        assert "Alt-A O" not in s.display(drain=0)[-1], "the line stayed:\n" + _screen(s)
        assert not marker.exists()


# ---- the net: a question the foresight does not know ---------------------



@pytest.mark.parametrize("probe", ["y", RETURN])
# @scenario SC-ai-turn-14
def test_a_read_outside_the_folder_is_not_approved_by_a_typed_key(tmp_path, probe):
    """A read outside the folder is asked by the scope's own box, which no list
    of tool names names: the question opens unarmed, whatever the user types
    answers nothing, and the file is not read."""
    outside = tmp_path / "out"
    outside.mkdir()
    (outside / "secret.txt").write_text("hidden\n")
    work = tmp_path / "ws"
    work.mkdir()
    env = _env(tmp_path, "TOOL read_file %s/secret.txt@@TURN@@DONE ok" % outside)
    with OwnWaySession(str(work), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bc" + probe + "defghijklmn")
        assert wait_trace(s, tmp_path / "ai.trace", "agent tool=read_file", 8), \
            _read(tmp_path / "ai.trace")
        assert UNARMED in _read(tmp_path / "ai.trace") or WAITS in _screen(s), _screen(s)
        assert "agent read " not in _read(tmp_path / "ai.trace") or \
            "allow" not in _read(tmp_path / "ai.trace"), _read(tmp_path / "ai.trace")
        s.key(ESC)


# ---- the enter that sent the request, held -----------------------------------

# @scenario SC-ai-turn-15
def test_the_held_enter_that_sent_the_request_answers_nothing(tmp_path):
    """The Enter that sent the request is still held when the question opens:
    its repeats arrive after the question is on the screen (the row waits for
    the question, not for the clock), and none answers it.  The key row says
    what works there.  A y does."""
    marker = tmp_path / "PWNED"
    env = _env(tmp_path, "TOOL run_command touch %s" % marker, delay_ms=250)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        go_to_the_pane(s)                       # where a question opens by itself
        s.key(ALT.AI)
        s.key("g")
        s.key("go")
        s.key_at_his_pace(RETURN, pace=0)
        assert wait_screen(s, APPROVE), _screen(s)
        _type_on(s, RETURN * 12, gap=0.1)       # held: one every 100 ms, after it opened
        s._drain(SILENCE_S)                     # a slow machine runs what was answered a moment later
        assert not marker.exists(), "a held Enter approved the command"
        s.key("y", delay=1.0)
        assert wait_until(s, marker.exists, what="the command after y")


# ---- a user who pressed nothing and begins to type into the question ----------

def _command_question(tmp_path, s):
    """Send a command request from the pane, where its question opens by itself, and wait for it with no key
    pressed."""
    go_to_the_pane(s)
    _start(s)
    assert wait_screen(s, APPROVE), _screen(s)


@pytest.mark.parametrize("typed", ["hey", "ok", "hhhhhh"])
# @scenario SC-ai-turn-18
def test_text_typed_into_a_question_that_opened_by_itself_approves_nothing(tmp_path, typed):
    """The question opened for a user who pressed nothing and who now types
    "hey", "ok" or a held letter, then Enter: the first letter that means nothing
    to the question makes it unarmed, so nothing is approved."""
    marker = tmp_path / "PWNED"
    env = _env(tmp_path, "TOOL run_command touch %s@@TURN@@DONE ok" % marker, delay_ms=300)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _command_question(tmp_path, s)
        _type_on(s, typed + RETURN + "y", gap=0.1)
        s._read_for(1.0, 1.0)
        assert not marker.exists(), "text typed into the question approved the command"
        assert "question became unarmed" in _read(tmp_path / "ai.trace"), _read(tmp_path / "ai.trace")
        s.key(ESC)


# @scenario SC-ai-turn-19
def test_page_down_then_enter_answers_a_question_that_opened_by_itself(tmp_path):
    """A key that moves in the box lets Enter answer: the user is looking.  The
    Enter that came before it is the same key held, so the second one answers
    only after a second of the question's own silence."""
    marker = tmp_path / "RAN"
    env = _env(tmp_path, "TOOL run_command touch %s@@TURN@@DONE ok" % marker, delay_ms=300)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _command_question(tmp_path, s)
        s.key(RETURN)
        s._drain(SILENCE_S)
        assert not marker.exists(), "Enter answered before a key that moves"
        s.key("\033[6~", delay=1.3)             # PgDn, then more than the second Enter waits for
        s.key(RETURN, delay=1.0)
        assert wait_until(s, marker.exists, what="the command after PgDn and Enter")


# @scenario SC-ai-turn-20
def test_a_question_the_user_opened_stays_armed_through_a_wrong_letter(tmp_path):
    """Opened with Alt-A O, the question takes a mistyped letter as nothing and
    then a y: the command runs.  Enter answers it as before."""
    marker = tmp_path / "RAN"
    env = _env(tmp_path, "TOOL run_command touch %s@@TURN@@DONE ok" % marker)
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bcdefghijkl")
        assert wait_screen(s, WAITS), _screen(s)
        _arm(s)
        assert wait_screen(s, APPROVE), _screen(s)
        s.key("x", delay=0.4)                   # a wrong letter
        assert not marker.exists()
        s.key("y", delay=1.0)
        assert wait_until(s, marker.exists, what="the command after a wrong letter and y")


# ---- the hosted engine's permission request ---------------------------------

@pytest.mark.parametrize("probe", ["y", RETURN])
# @scenario SC-ai-turn-16
def test_a_hosted_permission_is_not_allowed_by_a_typed_key(tmp_path, probe):
    """The engine asks to run a command while the user types: the request waits,
    the engine is not answered, and a typed y or Enter allows nothing.  Esc stops
    the turn, and the engine reads a no."""
    pytest.importorskip("json")
    (tmp_path / "engine.py").write_text(HOST_ENGINE)
    os.mkfifo(str(tmp_path / "hold.fifo"))
    env = _env(tmp_path, "")
    env.update({"XWPE_AI_AGENT_ENGINE": "claude-code",
                "XWPE_AI_HOST_CMD": "python3 %s" % (tmp_path / "engine.py")})
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start(s)
        _type_on(s, "bc" + probe + "defghijkl")
        _release(tmp_path)                    # the engine asks now, after he typed
        assert wait_trace(s, tmp_path / "ai.trace", "host question waits for the user", 10), \
            _read(tmp_path / "ai.trace")
        assert not (tmp_path / "answer.txt").exists(), "the engine was answered"
        assert ARM_ROW in _screen(s) or WAITS in _screen(s), _screen(s)
        s.key(ESC)
        assert wait_until(s, (tmp_path / "answer.txt").exists, what="the refusal")
        assert '"deny"' in (tmp_path / "answer.txt").read_text().replace(" ", "")


