"""A thought is shown and never acted on.

A reasoning model streams its thought in a field of its own (`reasoning` on the OpenAI shape, `reasoning_content`
on llama-server, `thinking` on Ollama), and a turn can be only that.  What the model only thought about is not a
call, a plan, a new file or a suggestion: the agent, the plan, Edit and Complete get an empty reply and the chat
shows the thought and takes no tool line from it.  A stand-in server streams the thought and records every request.
"""
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_trace, wait_screen, wait_until, pane_text_with_history

SEED = "int main(void){return 0;}\n"
POLL_S = 25
MODEL = "qwen4-35b-a3b"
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
    return "\n".join(pane_text_with_history(s, []))


def _run(tmp_path, srv, keys, wait_for):
    """One session: the keys that start a task, then wait for @wait_for in the trace; (pane, trace)."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv), filename="t.c") as s:
        for k, delay in keys:
            s.key(k, delay=delay)
        assert wait_trace(s, tmp_path / "ai.trace", wait_for, POLL_S), \
            (tmp_path / "ai.trace").read_text() if (tmp_path / "ai.trace").exists() else ""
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
    assert len(srv.bodies) == 2, len(srv.bodies)          # asked again: the thought was an empty reply
    assert "your last reply was empty" in srv.bodies[1], srv.bodies[1]
    assert "@@END" in pane, pane                           # the thought was shown, to its end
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
        assert wait_screen(s, "no response", tmo=POLL_S), "\n".join(s.display())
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


TAGGED_MORE = {
    "second block": [["<think>a</think>\n<think>\n" + CALL + "</think>\nDONE ok"]],
    "second block, split": [["<think>a</think>\n<th", "ink>\n" + CALL + "</thi", "nk>\nDONE ok"]],
    "capitals": [["<THINK>\n" + CALL + "</THINK>\nDONE ok"]],
    "thinking": [["<thinking>\n" + CALL + "</thinking>\nDONE ok"]],
    "thinking, mixed case, split": [["<Thinking", ">\n" + CALL + "</THINK", "ING>\nDONE ok"]],
    "lone close": [[CALL + "</think>\nDONE ok"]],
    "lone close, split": [[CALL + "</th", "ink>\nDONE ok"]],
    "lone close, capitals": [[CALL + "</THINK>\nDONE ok"]],
}


# @scenario SC-ai-agent-160
@pytest.mark.parametrize("name", sorted(TAGGED_MORE))
def test_every_block_that_opens_the_reply_and_a_lone_closing_tag_are_thought(tmp_path, server, name):
    """Blocks one after another, either spelling and any case, and a closing tag with no opening one (a server
    that eats it: all before it is thought): a call in any of them is never run."""
    srv = server(*[[{"content": c} for c in turn] for turn in TAGGED_MORE[name]], said("DONE ok"))
    _run(tmp_path, srv, _agent_keys("make ran.txt"), "agent end reason=")
    assert not (tmp_path / "ran.txt").exists()


# @scenario SC-ai-agent-160
def test_a_closing_tag_in_a_code_block_of_the_answer_is_text(tmp_path, server):
    srv = server(said("DONE the tag looks like this:\n```\n</think>\n```\nand that is all"))
    pane, trace = _go(tmp_path, srv)
    assert "</think>" in pane and "and that is all" in pane, pane


# @scenario SC-ai-agent-160
def test_a_chat_runs_no_tool_from_before_a_lone_closing_tag(tmp_path, server):
    (tmp_path / "t.c").write_text(SEED)
    srv = server(said("TOOL read_file %s\n</think>\nTHEANSWER" % (tmp_path / "t.c")), said("ANSWERMARK99"))
    pane, shown = _run(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("what does this do", 0.1), ("\r", 1.0)],
                       "chat done")
    assert len(srv.bodies) == 1 and "ANSWERMARK99" not in shown, shown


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
        assert wait_screen(s, "no response", tmo=POLL_S), "\n".join(s.display())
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
        assert wait_until(s, lambda: len(srv.bodies) >= 2, tmo=POLL_S, what="the second question to reach the server")
    assert len(srv.bodies) == 2, len(srv.bodies)
    assert "ZQXTHOUGHT" not in srv.bodies[1], srv.bodies[1]


# ---- a reply that looks like a call and is none we can read is never "done" ----

# The shapes of the evaluation's unreadable replies (a server answered in the tags it was trained on).
UNREAD = {
    "tag-lines": "<tool_call>read_file\n/var/tmp/x\n</tool_call>",
    "tag-then-name": "<tool_call>\nread_file\nTASK.md\n</tool_call>",
    "function-parameter": "<tool_call>\n<function=read_files>\n<parameter=textkit.h\n</parameter>\n</function>\n</tool_call>",
    "tag-blank-our-line": "<tool_call> TOOL read_file TASK.md",     # (the tag at once before our line is read: see below)
    "function":"<function=read_file>\n<parameter=path>TASK.md</parameter>\n</function>",
    "json": "{\"name\": \"read_file\", \"arguments\": {\"path\": \"TASK.md\"}}",
    "capitals": "TOOL: read_file TASK.md",
    "gpt-oss": "<|channel|>commentary to=functions.read_file<|message|>{\"path\":\"TASK.md\"}",
    "after-a-sentence": "Let me read the file first.\n<tool_call>\nread_file\nTASK.md",
    "mistral": "[TOOL_CALLS][{\"name\": \"read_file\", \"arguments\": {\"path\": \"TASK.md\"}}]",
}
PLACEHOLDER = "(a tool call in another form)"
LATE_ERROR = "TOOL ERROR: your last reply looks like a tool call"


# @scenario SC-ai-agent-161
def test_a_tagged_call_is_asked_again_and_the_run_goes_on(tmp_path, server):
    (tmp_path / "t.c").write_text(SEED)
    srv = server(said("<tool_call>read_file\nZQXMARK\n</tool_call>"), said("TOOL read_file t.c"),
                 said("DONE read it"))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 3, len(srv.bodies)
    assert "reason=done" in _end(trace) and "tool_calls=1 " in _end(trace), _end(trace)
    assert "agent unreadable n=1 kind=call" in trace, trace
    assert "head=<tool_call>read_file|ZQXMARK|</tool_call>" in trace, trace      # the trace keeps how it began
    assert LATE_ERROR in srv.bodies[1], srv.bodies[1]


# @scenario SC-ai-agent-161
def test_a_call_tag_in_front_of_our_line_and_one_behind_it_reach_the_tool_without_them(tmp_path, server):
    """The replies of 2026-12-23 that lost whole runs: `<tool_call>TOOL read_file TASK.md` and then the closing
    lines of the same wrapper, and a TOOL line that ends with the tag.  Nothing is asked again; the tool gets
    the line without the tag."""
    (tmp_path / "t.c").write_text(SEED)
    srv = server(said("<tool_call>TOOL read_file t.c\n</parameter>\n</tool_call>"),
                 said("TOOL list_dir .<tool_call>"), said("DONE read it"))
    pane, trace = _go(tmp_path, srv)
    assert "agent unreadable" not in trace, trace
    assert "agent tool=read_file arg=t.c\n" in trace and "agent tool=list_dir arg=.\n" in trace, trace
    assert "reason=done" in _end(trace) and "tool_calls=2 " in _end(trace), _end(trace)


# @scenario SC-ai-agent-161
def test_a_call_the_wrapper_opens_and_closes_on_its_line_runs_without_either_tag(tmp_path, server):
    """No command runs with a tag in it: the closing tag of a line the tag opened is cut, a read is for the file,
    and the end line of a write may carry the closing tag."""
    (tmp_path / "t.c").write_text(SEED)
    srv = server(said("<tool_call>TOOL run_command touch ran.txt</tool_call>"),
                 said("<tool_call>TOOL read_file t.c</tool_call>"),
                 said("<tool_call>TOOL write_file doc.md\nhello\n@@END</tool_call>"), said("DONE ok"))
    pane, trace = _go(tmp_path, srv)
    assert (tmp_path / "ran.txt").exists() and not list(tmp_path.glob("*</tool_call>*")), sorted(tmp_path.iterdir())
    assert "agent tool=read_file arg=t.c\n" in trace and "agent unreadable" not in trace, trace
    assert (tmp_path / "doc.md").read_text() == "hello\n", (tmp_path / "doc.md").read_text()
    assert "tool_calls=3 " in _end(trace), _end(trace)


# @scenario SC-ai-agent-161
def test_a_closing_tag_that_ends_a_line_the_model_did_not_open_with_the_tag_is_cut_too(tmp_path, server):
    (tmp_path / "t.c").write_text(SEED)
    srv = server(said("TOOL run_command touch ran.txt</tool_call>"), said("TOOL read_file t.c</tool_call>"),
                 said("TOOL write_file doc.md</tool_call>\nhello\n@@END"), said("DONE ok"))
    pane, trace = _go(tmp_path, srv)
    assert (tmp_path / "ran.txt").exists() and not list(tmp_path.glob("*tool_call*")), sorted(tmp_path.iterdir())
    assert "agent tool=read_file arg=t.c\n" in trace and (tmp_path / "doc.md").read_text() == "hello\n", trace


# @scenario SC-ai-agent-161
def test_a_write_no_tag_opened_that_ends_in_the_closing_tag_gets_the_text_only(tmp_path, server):
    """The end line of a write may carry the closing tag whatever opened the write: the file is its text and
    the tag is no line of it."""
    (tmp_path / "t.c").write_text(SEED)
    srv = server(said("TOOL write_file doc.md\nhello\n@@END</tool_call>"), said("DONE ok"))
    pane, trace = _go(tmp_path, srv)
    assert (tmp_path / "doc.md").read_text() == "hello\n", (tmp_path / "doc.md").read_text()
    assert "agent unreadable" not in trace and "tool_calls=1 " in _end(trace), trace


# @scenario SC-ai-agent-161
@pytest.mark.parametrize("name", sorted(UNREAD))
def test_the_replies_of_the_evaluation_never_end_a_run_as_done(tmp_path, server, name):
    srv = server(said(UNREAD[name]), said("DONE read it"))
    pane, trace = _go(tmp_path, srv)
    assert "agent unreadable n=1 kind=call" in trace, trace
    assert len(srv.bodies) == 2, len(srv.bodies)
    assert "tool_calls=0 " in _end(trace), _end(trace)


# @scenario SC-ai-agent-161
def test_nothing_runs_from_a_call_that_could_not_be_read(tmp_path, server):
    srv = server(said("<tool_call> TOOL run_command touch ran.txt"), said("DONE no"))     # a blank after the tag
    _go(tmp_path, srv)
    assert not (tmp_path / "ran.txt").exists()


# @scenario SC-ai-agent-161
def test_three_unreadable_calls_in_a_row_end_the_run_and_say_why(tmp_path, server):
    srv = server(said(UNREAD["tag-lines"]), said(UNREAD["json"]), said(UNREAD["function"]), said("DONE late"))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 3, len(srv.bodies)
    assert "agent end reason=tool-form" in trace, trace
    assert "stopped: the model gave 3 tool calls in a row that could not be read" in pane, pane
    assert "tool_calls=0 " in _end(trace), _end(trace)


# @scenario SC-ai-agent-161
def test_a_call_that_is_read_starts_the_count_again(tmp_path, server):
    (tmp_path / "t.c").write_text(SEED)
    bad = said(UNREAD["tag-lines"])
    srv = server(bad, bad, said("TOOL read_file t.c"), bad, bad, said("DONE fine"))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 6, len(srv.bodies)
    assert "reason=done" in _end(trace), _end(trace)


# @scenario SC-ai-agent-161
def test_an_empty_reply_is_not_done_and_is_named_as_empty(tmp_path, server):
    srv = server([], said("DONE after all"))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 2, len(srv.bodies)
    assert "agent unreadable n=1 kind=empty" in trace, trace
    assert "your last reply was empty" in srv.bodies[1] and LATE_ERROR not in srv.bodies[1], srv.bodies[1]
    assert "empty reply; asked again (1 of 2)" in pane, pane


# @scenario SC-ai-agent-161
def test_three_empty_replies_end_the_run_and_say_they_were_empty(tmp_path, server):
    srv = server([], [], [], said("DONE late"))
    pane, trace = _go(tmp_path, srv)
    assert "agent end reason=tool-form" in trace, trace
    assert "the model gave 3 empty replies in a row" in pane, pane


# @scenario SC-ai-agent-161
def test_the_placeholder_sent_back_by_the_model_does_not_end_the_run(tmp_path, server):
    srv = server(said(UNREAD["tag-lines"]), said(PLACEHOLDER), said("DONE ok"))
    pane, trace = _go(tmp_path, srv)
    assert "agent unreadable n=2 kind=call" in trace, trace
    assert len(srv.bodies) == 3, len(srv.bodies)


# @scenario SC-ai-agent-161
def test_the_last_reply_of_a_run_that_ended_unread_stays_and_the_ones_asked_again_do_not(tmp_path, server):
    srv = server(said(UNREAD["tag-lines"]), said(UNREAD["json"]), said(UNREAD["function"]))
    pane, _ = _go(tmp_path, srv)
    kept = "".join(p.read_text() for p in tmp_path.rglob("*.session"))
    assert "<function=read_file>" in kept and "<tool_call>" not in kept and '"arguments"' not in kept, kept
    assert PLACEHOLDER not in kept, kept
    assert "</function>" in pane, pane                                  # the last reply stays on the pane


# @scenario SC-ai-agent-161
def test_the_whole_reply_is_on_the_pane_when_it_is_asked_again(tmp_path, server):
    srv = server(said("Let me read it.\n<tool_call>run_command ENDWORDX"), said("DONE ok"))
    pane, _ = _go(tmp_path, srv)
    assert "<tool_call>run_command ENDWORDX" in pane, pane      # the reply as it came, not cut to a row


# @scenario SC-ai-agent-161
def test_a_reply_of_control_bytes_writes_no_line_of_its_own(tmp_path, server):
    srv = server(said("<tool_call>read_file\n\x1b[2J\x07\u202eabc"), said("DONE ok"))
    pane, _ = _go(tmp_path, srv)
    assert "\x1b" not in pane and "\x07" not in pane, repr(pane)


# @scenario SC-ai-agent-161
def test_mixed_replies_end_with_the_words_that_count_each_kind(tmp_path, server):
    srv = server(said(UNREAD["tag-lines"]), [], said(UNREAD["json"]), said("DONE late"))
    pane, trace = _go(tmp_path, srv)
    assert "the model gave 3 replies xwpe cannot use (2 tool calls in another form, 1 empty)" in pane, pane


# @scenario SC-ai-agent-161
def test_a_tagged_call_followed_by_a_done_line_is_asked_again(tmp_path, server):
    srv = server(said("<tool_call>run_command touch ran.txt</tool_call>\nDONE all good"), said("DONE ok"))
    pane, trace = _go(tmp_path, srv)
    assert "agent unreadable n=1 kind=call" in trace and len(srv.bodies) == 2, trace
    assert not (tmp_path / "ran.txt").exists()


# @scenario SC-ai-agent-161
def test_a_call_we_can_read_is_the_reply_whatever_is_around_it(tmp_path, server):
    """The call comes first: a tag around it cannot refuse it."""
    srv = server(said("<tool_call>\nTOOL run_command touch ran.txt\n</tool_call>"), said("DONE ok"))
    _go(tmp_path, srv)
    assert (tmp_path / "ran.txt").exists()


CALL = "TOOL run_command touch ran.txt"
RIGHT = {
    "after a bracket tag": "[plan] First I make the file.\n" + CALL,
    "after a link": "[plan](plan.md) says to make it.\n" + CALL,
    "after words that name a tool": "Tool: run_command, to make the file.\n" + CALL,
    "after json": "{\"plan\": \"make it\"}\n" + CALL,
    "in a fence": "```\n" + CALL + "\n```",
    "a command that holds the closing tag": "TOOL run_command echo '</think>' > ran.txt",
    "after a line that names the closing tag": "I look for `</think>` first.\n" + CALL,
}
BODIES = {
    "a file whose text holds the closing tag": ("TOOL write_file b.txt\nfirst\n</think>\nlast\n@@END", "b.txt",
                                               "first\n</think>\nlast"),
    "a file whose text holds marks": ("TOOL write_file b.txt\n{\"name\": \"grep\"}\n<tool_call>run_command x</tool_call>\n@@END",
                                      "b.txt", "<tool_call>run_command x</tool_call>"),
}


# @scenario SC-ai-agent-161
@pytest.mark.parametrize("name", sorted(RIGHT))
def test_a_right_call_is_run_whatever_comes_before_it(tmp_path, server, name):
    srv = server(said(RIGHT[name]), said("DONE ok"))
    pane, trace = _go(tmp_path, srv)
    assert (tmp_path / "ran.txt").exists() and "unreadable" not in trace, trace


# @scenario SC-ai-agent-161
@pytest.mark.parametrize("name", sorted(BODIES))
def test_the_body_of_a_call_is_written_whole(tmp_path, server, name):
    reply, path, wanted = BODIES[name]
    srv = server(said(reply), said("DONE ok"))
    pane, trace = _go(tmp_path, srv)
    assert wanted in (tmp_path / path).read_text() and "unreadable" not in trace, trace


HONEST = {
    "tilde fence": "The form is:\n~~~\n<tool_call>run_command ls</tool_call>\n~~~\nENDWORD",
    "four backticks": "The form is:\n````\n```\n<tool_call>run_command ls</tool_call>\n```\n````\nENDWORD",
    "indented code": "The form is:\n\n    <tool_call>run_command ls</tool_call>\n\nENDWORD",
    "a list item with an indented call": "1. Send this:\n    <tool_call>run_command ls</tool_call>\nENDWORD",
    "a quote": "It says:\n> <tool_call>run_command ls</tool_call>\nENDWORD",
    "an element of a file": "The root element is\n<invoker id=\"1\">\nENDWORD",
    "a tag inside a sentence": "Replies that hold <invoke> blocks are parsed. ENDWORD",
    "in Spanish": "El modelo escribe la llamada asi: <tool_call>run_command ls</tool_call>, y no la lee. ENDWORD",
    "a TOOL line explained": "You can write it yourself:\n`TOOL run_command ls` runs ls in the folder.\nENDWORD",
    "words that name a tool": "Two programs are used.\ntool grep finds the lines.\nENDWORD",
    "a card": "What I used:\nTool: grep\nFiles: 3\nENDWORD",
    "a bracket tag": "[plan] Build first, then test.\nENDWORD",
    "a table": "| tool | use |\n|---|---|\n| grep | find |\nENDWORD",
    "json with a name of ours": "package.json says:\n{\"name\": \"grep\", \"version\": \"1.0\"}\nENDWORD",
    "json with a plan key": "The account is:\n{\"plan\": \"free\", \"seats\": 3}\nENDWORD",
    "a link": "[plan](docs/plan.md) holds the steps.\nENDWORD",
    "a list of tools": "- grep: finds\n- glob: names\n* plan: steps\nENDWORD",
}


# @scenario SC-ai-agent-161
@pytest.mark.parametrize("name", sorted(HONEST))
def test_an_honest_answer_that_shows_a_call_is_an_answer(tmp_path, server, name):
    srv = server(said(HONEST[name]), said("DONE never"))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 1 and "unreadable" not in trace, trace
    assert "ENDWORD" in pane, pane


# @scenario SC-ai-agent-161
def test_the_follow_up_row_says_stopped_after_a_tool_form_end(tmp_path, server):
    srv = server(said(UNREAD["tag-lines"]), said(UNREAD["json"]), said(UNREAD["function"]))
    pane, _ = _go(tmp_path, srv)
    assert "stopped - type a follow-up below" in pane and "done - type a follow-up" not in pane, pane


# @scenario SC-ai-agent-161
def test_the_example_sent_back_holds_none_of_the_models_text(tmp_path, server):
    srv = server(said("<tool_call>read_file ZQXMARK\n</tool_call>"), said("DONE ok"))
    _go(tmp_path, srv)
    assert "ZQXMARK" not in srv.bodies[1], srv.bodies[1]
    assert PLACEHOLDER in srv.bodies[1], srv.bodies[1]


# @scenario SC-ai-agent-161
def test_an_answer_after_done_may_quote_a_call(tmp_path, server):
    """Guard."""
    srv = server(said("DONE the format is <tool_call>x</tool_call> in some servers"))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 1 and "unreadable" not in trace, trace


# @scenario SC-ai-agent-161
def test_a_fenced_example_in_an_answer_is_an_answer(tmp_path, server):
    """Guard."""
    srv = server(said("The form is:\n```\n<tool_call>read_file x</tool_call>\n```\nThat is all."))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 1 and "unreadable" not in trace, trace


# @scenario SC-ai-agent-161
def test_plain_prose_is_still_an_answer(tmp_path, server):
    """Guard."""
    srv = server(said("The file has three lines and no bug."))
    pane, trace = _go(tmp_path, srv)
    assert len(srv.bodies) == 1 and "reason=done" in _end(trace), trace


@pytest.mark.parametrize("pad", [0, 1])
def test_the_head_of_an_unreadable_reply_in_the_trace_is_whole_characters(tmp_path, server, pad):
    """The trace keeps the first bytes of a reply that is asked again.  Whichever
    byte of a two-byte letter the cut falls on, the head holds whole letters and
    ends in the mark: the trace reads as text, never a lone half of a letter."""
    srv = server(said("<tool_call>read_file\n" + "a" * pad + "\u00e9" * 200 + "\n</tool_call>"),
                 said("TOOL read_file t.c"), said("DONE read it"))
    (tmp_path / "t.c").write_text(SEED)
    pane, trace = _go(tmp_path, srv)
    head = [l for l in trace.splitlines() if "agent unreadable" in l][0].split("head=", 1)[1]
    assert head.endswith("..."), head
