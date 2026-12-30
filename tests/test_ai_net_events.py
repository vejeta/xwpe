"""A key answers the next question only after a second of the question's own silence.

A terminal cannot tell a key held down, or pressed twice in a hurry, from a new
press.  The same key answers a question only when the question itself waited a
full second with nothing to read since that key's last event: a busy editor
does not count as the user's silence (the keys pile up in the terminal and are
read at once), and keys dropped as a question opens are events of their key.
A question that dropped text as it opened opens unarmed.  The key Alt-A O leaves
is good for the run it was pressed for and for no other.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_net_events.py
"""
import os
import signal
import textwrap

import pytest
import gui_owner
import premise
from build_config import requires
from test_ai_box_clicks import PRESS, RELEASE, cell_of
from wpe_driver import (ALT, QUIET_SECOND_S, OwnWaySession, go_to_the_pane, wait_question_readable,
                        wait_screen, wait_trace, wait_until)

pytestmark = requires("enable-ai")

ORIG = "int a = 1;\n"
RETURN = "\r"
ESC = "\033"
HELD_GAP_S = 0.04          # a held key repeats about every 30 ms
FIRST_GAP_S = 0.66         # and starts after about this long
ASKS_AGAIN = "echo hi %d"
PRESS_AGAIN = "Press y again in a second"
SILENCE_S = 1.2            # longer than the second a question waits for


def _read(path):
    return path.read_text() if path.exists() else ""


def _screen(s):
    return "\n".join(s.display())


def _write(s, text, wait):
    """One write to the terminal, then wait: the keys of a user, or of a held key."""
    s.key_at_his_pace(text, pace=wait)


HOST_ASKS = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    open("hold.fifo").read()
    for n in range(@N@):
        emit({"type": "control_request", "request_id": "r%d" % n, "request": {
            "subtype": "can_use_tool", "tool_name": "Bash",
            "input": {"command": "echo hi %d" % n}}})
        resp = sys.stdin.readline()
        open("answers.txt", "a").write(resp)
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')


def _hosted(tmp_path, asks):
    (tmp_path / "engine.py").write_text(HOST_ASKS.replace("@N@", str(asks)))
    os.mkfifo(str(tmp_path / "hold.fifo"))
    return {"XWPE_KEEP_ANSWER_SILENCE": "1",
            "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "",
            "XWPE_AI_POLICY": "ask", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
            "XWPE_AI_AGENT_ENGINE": "claude-code",
            "XWPE_AI_HOST_CMD": "python3 %s" % (tmp_path / "engine.py")}


def _answers(tmp_path):
    return len(_read(tmp_path / "answers.txt").split("\n")) - 1


def _first_question(s, tmp_path):
    """Send the request from the pane, where a question opens by itself, let the engine ask, and see its
    first question."""
    go_to_the_pane(s)
    s.key(ALT.AI)
    s.key("g")
    s.key("go")
    s.key(RETURN, delay=0.3)
    os.close(os.open(str(tmp_path / "hold.fifo"), os.O_WRONLY))
    assert wait_until(s, lambda: "echo hi 0" in _screen(s), what="the first question"), _screen(s)
    wait_question_readable(s, tmp_path / "ai.trace")   # its second of silence is the editor's own line


@pytest.mark.parametrize("stop_s", [1.3, 2.5])
@pytest.mark.parametrize("first_gap", [0.12, 0.35])
# @scenario SC-ai-turn-28
def test_a_busy_editor_is_not_the_users_silence(tmp_path, stop_s, first_gap):
    """y answers the first request; the editor is stopped for stop_s seconds while
    y keeps coming (held, or pressed again 0.25 s after the first); it runs on and
    asks the second: the y that piled up answers nothing.  A y after a real second
    of silence answers it."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_hosted(tmp_path, 2), filename="t.c") as s:
        _first_question(s, tmp_path)
        _write(s, "y", first_gap)
        os.kill(s.proc.pid, signal.SIGSTOP)
        try:
            s._read_for(0.4, 0.4)
            for _ in range(int((stop_s - 0.4) / HELD_GAP_S)):
                _write(s, "y", HELD_GAP_S)
        finally:
            os.kill(s.proc.pid, signal.SIGCONT)
        for _ in range(int(2.0 / HELD_GAP_S)):
            _write(s, "y", HELD_GAP_S)
        s._drain(SILENCE_S)
        assert _answers(tmp_path) == 1, "a y that piled up answered the second request:\n" + _read(tmp_path / "answers.txt")
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: _answers(tmp_path) == 2, what="the answer after a real second"), _screen(s)


@pytest.mark.parametrize("pace", [0.6, 0.9])
# @scenario SC-ai-turn-29
def test_a_y_pressed_every_so_often_says_what_to_do(tmp_path, pace):
    """y, y, y at 0.6 or 0.9 s: the second and third answer nothing and the
    question says "Press y again in a second"; the fourth press, after a second
    of silence, answers."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_hosted(tmp_path, 2), filename="t.c") as s:
        _first_question(s, tmp_path)
        gap = 0
        for _ in range(3):
            since = gui_owner.Stopwatch()
            _write(s, "y", pace)
            gap = max(gap, since.took())
        premise.skip_unless(gap < QUIET_SECOND_S, "this machine left %.2f s between two presses: a second of silence" % gap)
        assert PRESS_AGAIN in _screen(s), "the question did not say what to do:\n" + _screen(s)
        s._drain(SILENCE_S)
        assert _answers(tmp_path) == 1, _read(tmp_path / "answers.txt")
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: _answers(tmp_path) == 2, what="the fourth press"), _screen(s)


CLICK_ON_THE_QUESTION = "a click on the question's words, on none of its answers"


def _click_on_the_question(s):
    """The bytes of a click on the words the question asks with."""
    x, y = cell_of(s, "APPROVE?")
    return PRESS % (x + 1, y + 1) + RELEASE % (x + 1, y + 1)


@pytest.mark.parametrize("between", [
    "\033[<64;10;10M",                      # the wheel
    CLICK_ON_THE_QUESTION,
    "\033[6~"],                             # PgDn
    ids=["wheel", "click", "pgdn"])
# @scenario SC-ai-turn-34
def test_a_wheel_a_click_or_a_page_key_between_two_ys_is_not_silence(tmp_path, between):
    """y answers the first request; a wheel step, a click or PgDn comes; y again
    at once: it is the same held or doubled y, and answers nothing.  The silence
    is the question's own, whatever came between."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_hosted(tmp_path, 2), filename="t.c") as s:
        _first_question(s, tmp_path)
        click = _click_on_the_question(s)          # the second question is written one row and more below it
        _write(s, "y", 0.2)
        _write(s, click if between == CLICK_ON_THE_QUESTION else between, 0.2)
        _write(s, "y", 0.3)
        s._drain(SILENCE_S)
        assert _answers(tmp_path) == 1, "a y after a %r answered unread:\n%s" % (between, _read(tmp_path / "answers.txt"))
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: _answers(tmp_path) == 2, what="the answer after a real second"), _screen(s)


# @scenario SC-ai-turn-38
def test_y_enter_y_enter_in_half_a_second_allows_one(tmp_path):
    """y, Enter, y, Enter at 0.12 s: the first answers the first request, the
    others come inside the second of the next question and answer nothing."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_hosted(tmp_path, 2), filename="t.c") as s:
        _first_question(s, tmp_path)
        for key in ("y", RETURN, "y", RETURN):
            _write(s, key, 0.12)
        s._drain(SILENCE_S)
        assert _answers(tmp_path) == 1, "two answers in half a second:\n" + _read(tmp_path / "answers.txt")
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: _answers(tmp_path) == 2, what="the answer after a real second"), _screen(s)


def _quiet_since_the_last_key(trace):
    """The editor said its second is over after the last key the question took."""
    text = _read(trace)
    last = max(text.rfind(gui_owner.QUESTION_SETTLED), text.rfind("question ignored"))
    return gui_owner.QUESTION_QUIET in text[last:]


PGUP = "\033[5~"


@pytest.mark.parametrize("move", ["\033[6~", PGUP, "\033[B", "\t", "\033[<64;10;10M"],
                         ids=["pgdn", "pgup", "down", "tab", "wheel"])
# @scenario SC-ai-turn-47
def test_a_key_that_moves_after_the_second_does_not_start_it_again(tmp_path, move):
    """Once the full second has passed, PgDn, PgUp, an arrow, Tab and the wheel
    are how a long diff is read: the y that follows answers.  Before the second
    has passed, the same key starts it again and the y after it answers nothing.
    PgUp takes the question out of view: the y after it brings it back and
    answers nothing, and the next one, a quiet second later, answers."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_hosted(tmp_path, 2), filename="t.c") as s:
        _request(s)
        os.close(os.open(str(tmp_path / "hold.fifo"), os.O_WRONLY))
        trace = tmp_path / "ai.trace"
        assert wait_trace(s, trace, gui_owner.QUESTION_SETTLED, 30), _read(trace)
        # The key and the y come in one write the moment the question settled, so
        # they are read together, inside the second whatever the machine's speed;
        # the trace says the second had not passed when they were sent.
        text = _read(trace)
        assert gui_owner.QUESTION_QUIET not in text[text.rfind(gui_owner.QUESTION_SETTLED):], text[-300:]
        _write(s, move + "y", 0.3)                # inside the second: it starts it again
        s._drain(SILENCE_S)
        assert _answers(tmp_path) == 0, "a y just after a moving key answered inside the second"
        # The editor says when the second is over; then the moving key is a way of reading.
        assert wait_until(s, lambda: _quiet_since_the_last_key(trace), what="the second"), _read(trace)[-300:]
        _write(s, move + "y", 0.5)
        if move == PGUP:
            assert wait_until(s, lambda: "Press y again in a second" in _screen(s), what="the question back"), _screen(s)
            assert _answers(tmp_path) == 0, "a y answered a question he did not see"
            assert wait_until(s, lambda: _quiet_since_the_last_key(trace), what="the second"), _read(trace)[-300:]
            _write(s, "y", 0.5)
        assert wait_until(s, lambda: _answers(tmp_path) == 1, what="the answer after reading"), _screen(s)


# @scenario SC-ai-turn-30
def test_three_questions_answered_by_a_user_who_reads(tmp_path):
    """y, y, y at a reader's pace (1.3 s) answer all three questions."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_hosted(tmp_path, 3), filename="t.c") as s:
        _first_question(s, tmp_path)
        for n in range(3):
            s.key("y", delay=1.3)
        assert wait_until(s, lambda: _answers(tmp_path) == 3, what="three answers"), \
            _read(tmp_path / "answers.txt") + _screen(s)


# ---- the key Alt-A O leaves ---------------------------------------------------

def _env(tmp_path):
    ask = "TOOL run_command touch %s" % (tmp_path / "PWNED")
    return {"XWPE_KEEP_ANSWER_SILENCE": "1",
            "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": "@@TURN@@".join([ask, ask, ask, "DONE ok"]),
            **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 2000),
            "XWPE_AI_POLICY": "ask", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
            "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}


def _request(s, text="go"):
    """A request from the pane, where its question opens by itself for a user who pressed nothing."""
    go_to_the_pane(s)
    s.key(ALT.AI)
    s.key("g")
    s.key(text)
    s.key(RETURN, delay=0.3)


def _type(s, keys, gap=0.2):
    s.key_at_his_pace(*keys, pace=gap)


@pytest.mark.parametrize("typed", ["he", "y", "yy"])
@pytest.mark.parametrize("held", [True, False])
# @scenario SC-ai-turn-37
def test_text_typed_while_the_question_settles_answers_nothing(tmp_path, typed, held):
    """Text typed as the question is drawn and settled (the editor stopped just
    before its first read, or not) is dropped and noted as typing; the y that
    follows at once is inside the second and answers nothing, and says to press
    it again.  After a second of silence it answers."""
    marker = tmp_path / "PWNED"
    env = _env(tmp_path)
    env["XWPE_AI_MOCK_REPLY"] = "TOOL run_command touch %s@@TURN@@DONE ok" % marker
    fifo = tmp_path / "settle.fifo"
    if held:
        os.mkfifo(str(fifo))
        env["XWPE_UI_HOLD"] = "approve=%s" % fifo
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _request(s)
        assert wait_screen(s, "APPROVE?"), _screen(s)
        if held:
            assert wait_trace(s, tmp_path / "ui.trace", "hold approve", 10), _read(tmp_path / "ui.trace")
        _write(s, typed, 0.1)
        if held:
            release = os.open(str(fifo), os.O_RDWR)
            os.write(release, b"x")            # the editor goes on when its fifo has a byte
            assert wait_trace(s, tmp_path / "ai.trace", "question settled", 10), _read(tmp_path / "ai.trace")
            os.close(release)
        _write(s, "y", 0.3)
        s._drain(SILENCE_S)         # a slow machine runs what was answered a moment later
        assert not marker.exists(), "a y inside the second approved the command:\n" + _screen(s)
        if not held:
            return              # the letters reached the open question: it waits for Alt-A O, as for any typing
        # The letters were waiting when it opened: it waits for his key, Alt-A O;
        # after it, a second of silence, then y answers.
        trace = tmp_path / "ai.trace"
        quiet = _read(trace).count(gui_owner.QUESTION_QUIET)
        s.key(ALT.AI)
        s.key("o", delay=0.5)
        assert wait_until(s, lambda: _read(trace).count(gui_owner.QUESTION_QUIET) > quiet,
                          what="the question to be quiet for a second after Alt-A O"), _read(trace)[-300:]
        s.key("y", delay=1.0)
        assert wait_until(s, marker.exists, what="the command after a second of silence"), _screen(s)


@pytest.mark.parametrize("after", ["o", ESC, "x"])
@pytest.mark.parametrize("probe", ["enter", "hey"])
# @scenario SC-ai-turn-31
def test_the_key_alt_a_o_leaves_is_good_for_its_run_only(tmp_path, after, probe):
    """A question waits; Alt-A O and one more key arrive in one write, so that key
    is handled before the question opens; the run is cancelled (Esc) or not
    opened; a new request is sent.  Its question opens by itself: a held Enter
    answers nothing and typed letters unarm it, as for any question that opened
    by itself."""
    marker = tmp_path / "PWNED"
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(tmp_path), filename="t.c") as s:
        _request(s)
        _type(s, "bcdefgh")
        assert wait_trace(s, tmp_path / "ai.trace", "waits for the user", 10), _screen(s)
        s.key_at_his_pace(ALT.AI + "o" + after, pace=0.6)
        if after == ESC:
            assert wait_trace(s, tmp_path / "ai.trace", "agent cancelled", 10), _read(tmp_path / "ai.trace")
        elif not marker.exists() and "APPROVE?" in _screen(s):
            s.key("n", delay=0.8)              # the question the key opened: refuse it
        s.key(ESC, delay=0.5)
        _request(s, "again")
        assert wait_screen(s, "APPROVE?"), _screen(s)
        if probe == "enter":
            for _ in range(12):
                _write(s, RETURN, HELD_GAP_S)
        else:
            _type(s, "hey")
            _write(s, RETURN, 0.3)
            _write(s, "y", 0.3)
        s._drain(SILENCE_S)
        assert not marker.exists(), "the key Alt-A O left made this question armed:\n" + _screen(s)
        s.key(ESC)


# @scenario SC-ai-turn-32
def test_alt_a_o_with_no_question_waiting_leaves_nothing(tmp_path):
    """Alt-A O with no question waiting says so; the next request's question
    opens by itself and a held Enter answers nothing."""
    marker = tmp_path / "PWNED"
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(tmp_path), filename="t.c") as s:
        s.key(ALT.AI)
        s.key("o", delay=0.6)
        _request(s)
        assert wait_screen(s, "APPROVE?"), _screen(s)
        for _ in range(12):
            _write(s, RETURN, HELD_GAP_S)
        s._drain(SILENCE_S)
        assert not marker.exists(), "an Alt-A O with nothing waiting made the next question armed"
        s.key(ESC)
