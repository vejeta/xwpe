"""A thought is shown and never acted on.

A reasoning model streams its thought in a field of its own (`reasoning` on the OpenAI shape, `reasoning_content`
on llama-server, `thinking` on Ollama), and a turn can be only that.  What the model only thought about is not a
call, a plan, a new file or a suggestion: the agent, the plan, Edit and Complete get an empty reply and the chat
shows the thought and takes no tool line from it.  A stand-in server streams the thought and records every request.
"""
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_trace, pane_rows, pane_logical_lines

SEED = "int main(void){return 0;}\n"
POLL_S = 25
MODEL = "qwen4-35b-a3b"
SETTLE_S = 1.5
THOUGHT_FIELDS = ["reasoning_content", "reasoning"]

pytestmark = requires("enable-ai")


class Thinker(threading.Thread):
    """An OpenAI-shaped server whose every turn is the given deltas, with the request bodies recorded."""

    def __init__(self, turns):
        super().__init__(daemon=True)
        self.turns = turns
        self.bodies = []
        outer = self

        class H(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *a):
                pass

            def _json(self, status, obj):
                body = json.dumps(obj).encode()
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                self._json(200, {"data": [{"id": MODEL, "object": "model"}]})

            def do_POST(self):
                n = int(self.headers.get("Content-Length", 0))
                outer.bodies.append(self.rfile.read(n).decode("utf-8", "replace"))
                deltas = outer.turns[min(len(outer.bodies) - 1, len(outer.turns) - 1)]
                body = "".join("data: %s\n\n" % json.dumps(d["raw"] if "raw" in d else {"choices": [{"delta": d}]})
                               for d in deltas)
                body += 'data: {"choices":[{"delta":{},"finish_reason":"stop"}],' \
                        '"usage":{"prompt_tokens":120,"completion_tokens":12}}\n\ndata: [DONE]\n\n'
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()
                self.wfile.write(body.encode())

        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), H)

    @property
    def url(self):
        return "http://127.0.0.1:%d/v1" % self.httpd.server_address[1]

    def run(self):
        self.httpd.serve_forever()

    def stop(self):
        self.httpd.shutdown()


def thought(field, text):
    return [{field: text}]


def said(text):
    return [{"content": text}]


@pytest.fixture
def server():
    made = []

    def make(*turns):
        srv = Thinker(list(turns))
        srv.start()
        made.append(srv)
        return srv
    yield make
    for srv in made:
        srv.stop()


def _env(tmp_path, srv):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "openai", "XWPE_AI_ENDPOINT": srv.url,
            "XWPE_AI_MODEL": MODEL, "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


def _pane(s):
    return "\n".join(pane_logical_lines(pane_rows(s.display())))


def _run(tmp_path, srv, keys, wait_for):
    """One session: the keys that start a task, then wait for @wait_for in the trace; (pane, trace)."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv), filename="t.c") as s:
        for k, delay in keys:
            s.key(k, delay=delay)
        assert wait_trace(s, tmp_path / "ai.trace", wait_for, POLL_S), \
            (tmp_path / "ai.trace").read_text() if (tmp_path / "ai.trace").exists() else ""
        time.sleep(SETTLE_S)
        pane = _pane(s)
        shown = "\n".join(s.display())
    return pane, shown


def _agent_keys(task):
    return [(ALT.AI, 0.2), ("g", 0.5), (task, 0.1), ("\r", 0.8)]


def _go(tmp_path, srv, task="read the data file"):
    pane = _run(tmp_path, srv, _agent_keys(task), "agent end reason=")[0]
    return pane, (tmp_path / "ai.trace").read_text()


def _end(trace):
    return [l for l in trace.splitlines() if "agent end reason=" in l][-1]


# @scenario SC-ai-agent-160
@pytest.mark.parametrize("field", THOUGHT_FIELDS)
def test_a_tool_line_in_a_thought_is_never_run(tmp_path, server, field):
    """The model thought about writing a file: nothing is written, one request is made, the thought is shown."""
    srv = server(thought(field, "I could do it:\nTOOL write_file a.txt\nAAA\n@@END"), said("DONE never"))
    pane, _ = _run(tmp_path, srv, _agent_keys("write a.txt"), "agent end reason=")
    assert not (tmp_path / "a.txt").exists(), pane
    assert len(srv.bodies) == 1, len(srv.bodies)
    assert "TOOL write_file a.txt" in pane, pane
    assert "thought only" in (tmp_path / "ai.trace").read_text()


# @scenario SC-ai-agent-160
def test_a_command_in_a_thought_is_never_run(tmp_path, server):
    srv = server(thought("reasoning_content", "TOOL run_command touch ran.txt"), said("DONE never"))
    _run(tmp_path, srv, _agent_keys("make ran.txt"), "agent end reason=")
    assert not (tmp_path / "ran.txt").exists()


# @scenario SC-ai-agent-160
def test_a_chat_shows_a_thought_and_runs_nothing_from_it(tmp_path, server):
    """The chat shows the thought as it is, TOOL line and all, and asks no second turn for a tool's result."""
    (tmp_path / "t.c").write_text(SEED)
    srv = server(thought("reasoning_content", "Let me look\nTOOL read_file: %s" % (tmp_path / "t.c")),
                 said("ANSWERMARK99"))
    pane, shown = _run(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("what does this do", 0.1), ("\r", 1.0)],
                       "chat done")
    assert len(srv.bodies) == 1, len(srv.bodies)
    assert "ANSWERMARK99" not in shown, shown
    assert "TOOL read_file" in shown and "reading" not in pane, shown


# @scenario SC-ai-agent-160
def test_an_edit_is_never_made_from_a_thought(tmp_path, server):
    """Edit takes nothing from a thought as the new file: no review opens and the file is as it was."""
    srv = server(thought("reasoning_content", "int main(void){return 7;}"), said("never"))
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv), filename="t.c") as s:
        s.key(ALT.AI); s.key("e", delay=0.8)
        s.key("return seven"); s.key("\r", delay=1.0)
        deadline = time.time() + POLL_S
        shown = ""
        while time.time() < deadline and "no response" not in shown:
            s._drain(0.3)
            shown = "\n".join(s.display())
        s._drain(SETTLE_S)
        shown = "\n".join(s.display())
    assert "no response" in shown, shown
    assert "return 7" not in shown, shown
    assert (tmp_path / "t.c").read_text() == SEED


# @scenario SC-ai-agent-160
def test_a_plan_is_never_made_from_a_thought(tmp_path, server):
    """The multi-file plan reads its proposals from the reply, and a thought is not a reply."""
    srv = server(thought("reasoning_content", "PROPOSE b.txt\nBBB\n@@END\n@@PLAN-DONE one file"), said("never"))
    pane, _ = _run(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("add b.txt", 0.1), ("\r", 0.8)],
                   "agent end reason=")
    trace = (tmp_path / "ai.trace").read_text()
    assert "plan proposals=1" not in trace and "diff-box open" not in trace, trace
    assert not (tmp_path / "b.txt").exists(), pane
    assert len(srv.bodies) == 1, len(srv.bodies)


# @scenario SC-ai-agent-160
def test_reasoning_content_is_read_as_a_thought(tmp_path, server):
    """A turn of reasoning_content only is shown as a thought, as `reasoning` is."""
    srv = server(thought("reasoning_content", "weighing the two ways"))
    pane, _ = _run(tmp_path, srv, _agent_keys("anything"), "agent end reason=")
    assert "weighing the two ways" in pane, pane


# @scenario SC-ai-agent-160
def test_a_call_in_the_answer_is_still_run(tmp_path, server):
    """Guard: a thought before an answer that holds the call changes nothing; the call runs."""
    srv = server([{"reasoning_content": "let me write it"}, {"content": "TOOL write_file a.txt\nAAA\n@@END"}],
                 said("DONE wrote"))
    _run(tmp_path, srv, _agent_keys("write a.txt"), "agent end reason=")
    assert (tmp_path / "a.txt").read_text().strip() == "AAA"


# ---- the thought that comes inside the content, in a leading <think> block ----

CALL = "TOOL run_command touch ran.txt\n"
TAGGED = {
    "whole": [["<think>\n" + CALL + "</think>\nDONE ok"]],
    "split-open": [["<thi", "nk>\n" + CALL + "</think>\nDONE ok"]],
    "split-close": [["<think>\n" + CALL + "</th", "ink>\nDONE ok"]],
    "by-byte": [list("<think>\n" + CALL + "</think>\nDONE ok")],
    "never-closed": [["<think>\n" + CALL]],
    "blank-first": [["\n  <think>\n" + CALL + "</think>\nDONE ok"]],
}


# @scenario SC-ai-agent-160
@pytest.mark.parametrize("name", sorted(TAGGED))
def test_a_call_in_think_tags_is_never_run(tmp_path, server, name):
    """The thought is one thing wherever it comes: a call in it runs nowhere, in the agent."""
    srv = server(*[[{"content": c} for c in turn] for turn in TAGGED[name]], said("DONE ok"))
    _run(tmp_path, srv, _agent_keys("make ran.txt"), "agent end reason=")
    assert not (tmp_path / "ran.txt").exists()


# @scenario SC-ai-agent-160
def test_the_answer_after_a_think_block_is_the_answer(tmp_path, server):
    srv = server([{"content": "<think>weighing it</think>\n\nThe file is fine."}])
    pane, trace = _go(tmp_path, srv)
    assert "The file is fine." in pane and "weighing it" not in pane, pane
    assert len(srv.bodies) == 1 and "reason=done" in _end(trace), trace


# @scenario SC-ai-agent-160
@pytest.mark.parametrize("text", ["Use <think> to open a thought.\nDONE ok",
                                  "DONE the tag <think>x</think> is only text here",
                                  "```\n<think>TOOL run_command touch ran.txt\n</think>\n```\nDONE ok"])
def test_a_think_tag_that_is_not_the_start_is_text(tmp_path, server, text):
    """Only a block that opens the reply is a thought; a tag later, or in a code block, is the answer's text."""
    srv = server(said(text))
    pane, trace = _go(tmp_path, srv)
    assert "think>" in pane, pane
    assert len(srv.bodies) == 1


# @scenario SC-ai-agent-160
def test_a_chat_runs_no_tool_from_think_tags(tmp_path, server):
    (tmp_path / "t.c").write_text(SEED)
    srv = server(said("<think>\nTOOL read_file %s\n</think>\n" % (tmp_path / "t.c")), said("ANSWERMARK99"))
    pane, shown = _run(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("what does this do", 0.1), ("\r", 1.0)],
                       "chat done")
    assert len(srv.bodies) == 1 and "ANSWERMARK99" not in shown, shown


# @scenario SC-ai-agent-160
def test_an_edit_is_never_made_from_think_tags(tmp_path, server):
    srv = server(said("<think>int main(void){return 7;}</think>"), said("never"))
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv), filename="t.c") as s:
        s.key(ALT.AI); s.key("e", delay=0.8)
        s.key("return seven"); s.key("\r", delay=1.0)
        deadline = time.time() + POLL_S
        shown = ""
        while time.time() < deadline and "no response" not in shown:
            s._drain(0.3)
            shown = "\n".join(s.display())
    assert "no response" in shown, shown
    assert (tmp_path / "t.c").read_text() == SEED


# @scenario SC-ai-agent-160
def test_a_thought_cut_by_an_error_is_not_kept_as_the_assistants_words(tmp_path, server):
    """Chat: the thought, then an error: the next question carries none of it."""
    srv = server([{"reasoning_content": "ZQXTHOUGHT: TOOL read_file t.c"},
                  {"raw": {"error": {"message": "boom"}}}], said("fine"))
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv), filename="t.c") as s:
        s.key(ALT.AI); s.key("a", delay=0.6)
        s.key("first question", delay=0.1); s.key("\r", delay=1.0)
        assert wait_trace(s, tmp_path / "ai.trace", "chat cut by an error", POLL_S), \
            (tmp_path / "ai.trace").read_text()
        s.key(ALT.AI); s.key("a", delay=0.6)
        s.key("second question", delay=0.1); s.key("\r", delay=1.0)
        deadline = time.time() + POLL_S
        while time.time() < deadline and len(srv.bodies) < 2:
            s._drain(0.3)
    assert len(srv.bodies) == 2, len(srv.bodies)
    assert "ZQXTHOUGHT" not in srv.bodies[1], srv.bodies[1]
