"""Two editors on one folder share the conversation's record by its rules.

Every turn has a name of its own, so two records join by name in the order of the turns' birth; a clear is an event
with a number, so an editor that had not heard of it drops the turns it had from before and keeps the ones it made
since; what was read only grows.  Here the built-in chat of two editors with the scripted backend; the hosted talk's
rows are in test_ai_host_talk.py.
"""
import glob
import json

from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen, wait_until

pytestmark = requires("enable-ai")

TEXT = "int main(void){return 0;}\n"
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "mock answer"}
WAIT_S = 20


def _record(ws):
    """The built-in conversation of the folder as parsed JSON, None when there is none."""
    for path in glob.glob(str(ws / ".local" / "state" / "xwpe" / "ai" / "*.session")):
        with open(path) as fh:
            data = json.load(fh)
        if not data.get("engine"):
            return data
    return None


def _turns(ws):
    record = _record(ws)
    return [m["content"] for m in record["messages"]] if record else []


def _ask(s, text, first, answers):
    """One question to the chat; waits until @answers answers are in the record's pane."""
    if first:
        s.key(ALT.AI)
        s.key("a", delay=0.6)
    s.key(text, delay=0.3)
    s.key("\r", delay=1.0)
    assert wait_until(s, lambda: "\n".join(s.display()).count("mock answer") >= answers, WAIT_S, what="the answer")


# @scenario SC-ai-agent-186
def test_a_clear_is_not_undone_by_the_other_editors_next_save(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as b:
        _ask(b, "question one", True, 1)
        assert wait_until(b, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("a", delay=0.6)                       # the chat of A holds the record B wrote
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("n", delay=0.8)                       # A clears
            assert wait_until(a, lambda: _record(ws) is None, WAIT_S, what="the clear to take the record away")
        _ask(b, "question two", False, 2)
        assert wait_until(b, lambda: "question two" in " ".join(_turns(ws)), WAIT_S, what="B's next turn to be kept")
    turns = " ".join(_turns(ws))
    assert "question one" not in turns, "the cleared turns came back with B's save: %s" % turns
    assert _record(ws)["clears"] >= 1


# @scenario SC-ai-agent-186
def test_the_turns_made_after_a_clear_by_one_editor_and_by_the_other_are_both_kept(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as b:
        _ask(b, "question one", True, 1)
        assert wait_until(b, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("a", delay=0.6)
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("n", delay=0.8)
            assert wait_until(a, lambda: _record(ws) is None, WAIT_S, what="the clear")
            _ask(a, "question three", False, 1)
            _ask(a, "question four", False, 2)
            assert wait_until(a, lambda: "question four" in " ".join(_turns(ws)), WAIT_S, what="A's turns to be kept")
        _ask(b, "question two", False, 2)
        assert wait_until(b, lambda: "question two" in " ".join(_turns(ws)), WAIT_S, what="B's turn to be kept")
    turns = " ".join(_turns(ws))
    assert "question one" not in turns, "the cleared turn came back: %s" % turns
    assert "question three" in turns and "question four" in turns and "question two" in turns, \
        "a turn made after the clear was lost: %s" % turns
