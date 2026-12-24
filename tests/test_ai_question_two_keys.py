"""A key of two presses is one key: its second half never answers a question of the assistant.

Alt-A Y is the permission dial.  Pressed while a question waited for an answer, the Y was read as the answer:
the command ran, the file was written, the engine was allowed.  Alt-A N refused in the same way.  The same
holds for Alt-Q, Ctrl-G, Ctrl-K and Ctrl-O and the letter behind them.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_two_keys.py
"""
import textwrap

import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import shown
from test_ai_review_kept import Ws
from wpe_driver import ALT, wait_until

ESC = "\x1b"
CTRL_K = "\x0b"
ALT_Q = "\x1bq"
NOT_NOW = "Press that key after your answer"      # on the bottom row, or on the box's own key row
ENGINE = textwrap.dedent('''\
    import json, sys
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    emit({"type": "system", "subtype": "init", "session_id": "k"})
    sys.stdin.readline()
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "touch asked"}}})
    said = sys.stdin.readline()
    open("answer.txt", "w").write(said)
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')
HOSTED = requires("enable-ai-agent-host")
QUESTIONS = ["command", "write", pytest.param("engine", marks=HOSTED)]

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(150)]


class Asked:
    """A question that came by itself while he was in the assistant's pane."""

    def __init__(self, tmp_path, kind, **more):
        if kind == "engine":
            self.ws = Ws(tmp_path, "exits", **more)
            (self.ws.dir / "engine.py").write_text(ENGINE)
        else:
            step = {"command": "run_command touch made.now", "write": "write_file made.now\nnew\n@@END@@"}[kind]
            self.ws = Ws(tmp_path, builtin="TOOL %s@@TURN@@DONE ok" % step, **more)
        self.ws.env["XWPE_AI_POLICY"] = "ask"
        self.kind = kind

    def opens(self, s):
        s.key(ALT.AI, delay=0.4)
        s.key("a", delay=1.0)
        self.ws.ask()
        assert wait_until(s, lambda: "question settled" in self.ws.trace(), 60, what="the question"), self.ws.trace()[-1200:]
        s._drain(1.0)

    def answer(self):
        """"yes", "no", or None while nobody has answered."""
        if self.kind == "engine":
            said = self.ws.dir / "answer.txt"
            if not said.exists() or not said.read_text().endswith("\n"):
                return None
            return "yes" if '"allow"' in said.read_text() else "no"
        if (self.ws.dir / "made.now").exists():
            return "yes"
        return "no" if "agent done" in self.ws.trace() else None

    def says(self, s, what):
        assert wait_until(s, lambda: self.answer() == what, 30, what="the answer %s" % what), \
            repr(self.answer()) + shown(s) + self.ws.trace()[-1200:]


# @scenario SC-ai-two-keys-01
@pytest.mark.parametrize("kind", QUESTIONS)
@pytest.mark.parametrize("prefix,letter", [(ALT.AI, "y"), (ALT.AI, "n"), (ALT.AI, "a"), (ALT.AI, "\r"), (CTRL_K, "y"), (ALT_Q, "a")],
                         ids=["Alt-A-Y", "Alt-A-N", "Alt-A-A", "Alt-A-Enter", "Ctrl-K-Y", "Alt-Q-A"])
def test_the_second_half_of_a_key_is_no_answer(tmp_path, kind, prefix, letter):
    """Nothing is run, written, allowed or refused, however long he waits between the two; the question is still
    there, awake, and his next y is its answer."""
    q = Asked(tmp_path, kind)
    with q.ws.start() as s:
        q.opens(s)
        s.key(prefix, delay=1.3)
        s.key(letter, delay=1.3)
        assert q.answer() is None, "it answered %s:\n" % q.answer() + q.ws.trace()[-1200:]
        if prefix == ALT.AI and letter != "\r":
            assert NOT_NOW in shown(s), shown(s)
        s.key("y", delay=0.5)
        q.says(s, "yes")


# @scenario SC-ai-two-keys-06
@pytest.mark.parametrize("kind", QUESTIONS)
@pytest.mark.parametrize("keys", ["\x11y", "\x0by", "\x1bay", "\x1bqy"], ids=["Ctrl-Q-Y", "Ctrl-K-Y", "Alt-A-Y", "Alt-Q-Y"])
def test_two_keys_in_one_breath_say_no_yes(tmp_path, kind, keys):
    """Typed at once, after he had been quiet for long.  Ctrl-Q begins no key here, but it does in the editors he
    may come from: the y behind it has no second of its own.  A y after a second answers."""
    q = Asked(tmp_path, kind, **{gui_owner.KEEP_ANSWER_SILENCE: "1"})
    with q.ws.start() as s:
        q.opens(s)
        s._drain(1.5)
        s.key(keys, delay=1.5)
        assert q.answer() is None, "it answered %s:\n" % q.answer() + q.ws.trace()[-1200:]
        s.key("y", delay=0.5)
        q.says(s, "yes")


# @scenario SC-ai-two-keys-08
@pytest.mark.parametrize("kind", QUESTIONS)
@pytest.mark.parametrize("text", ["y\r", "yes\r", "you are to do this\rand that\r", "no, wait\r", "\r\r"],
                         ids=["y-Enter", "yes-Enter", "a-sentence", "no-first", "Enters"])
@pytest.mark.parametrize("his", [False, True], ids=["by-itself", "Alt-A-O"])
def test_a_text_in_one_piece_answers_nothing(tmp_path, kind, text, his):
    """A terminal that does not mark a paste gives it as keys, all at once.  Neither its y nor its n is an answer,
    also not at a question he opened himself; the question stays, and a y alone after a second answers."""
    q = Asked(tmp_path, kind, **{gui_owner.KEEP_ANSWER_SILENCE: "1"})
    with q.ws.start() as s:
        q.opens(s)
        s._drain(1.5)
        if his:
            s.key(ALT.AI, delay=0.4)
            s.key("o", delay=0.8)
        s.key(text, delay=1.5)
        assert q.answer() is None, "it answered %s:\n" % q.answer() + q.ws.trace()[-1200:]
        s.key("y", delay=0.5)
        q.says(s, "yes")


# @scenario SC-ai-two-keys-02
@pytest.mark.parametrize("kind", QUESTIONS)
def test_alt_a_o_wakes_a_question_that_is_awake_and_answers_nothing(tmp_path, kind):
    q = Asked(tmp_path, kind)
    with q.ws.start() as s:
        q.opens(s)
        s.key(ALT.AI, delay=0.4)
        s.key("o", delay=1.0)
        assert q.answer() is None, q.ws.trace()[-1200:]
        s.key("y", delay=0.5)
        q.says(s, "yes")


# @scenario SC-ai-two-keys-03
@pytest.mark.parametrize("kind", QUESTIONS)
def test_esc_after_alt_a_takes_alt_a_back_and_esc_alone_refuses(tmp_path, kind):
    q = Asked(tmp_path, kind)
    with q.ws.start() as s:
        q.opens(s)
        s.key(ALT.AI, delay=0.5)
        s.key(ESC, delay=1.3)
        assert q.answer() is None, "Alt-A Esc answered %s:\n" % q.answer() + q.ws.trace()[-1200:]
        s.key(ESC, delay=0.5)
        q.says(s, "no")
