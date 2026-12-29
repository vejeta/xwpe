"""A reply is acted on only when the server said it was finished.

A reply that the output limit cut, that a filter or a refusal ended, that the server says it did not finish
(load, unload, error), or that lost bytes for want of memory is never written, run or applied: the agent asks
again (the cut with more room; a filter once; the others as often as a cut), and says the server's own word
when it gives up; the chat runs no tool from it.  A word nobody has met is not guessed at: the reply's own
marks decide (a call whose body has its @@END, or a one-line call, runs; a body without the mark is not
written and is asked for again), and the trace names the word once.  A reply that ends cleanly without the
@@END of a file is a whole file, as before.

The stand-ins are loopback servers of the three protocols the editor speaks (Ollama's NDJSON, the OpenAI
shape's SSE, the claude backend's SSE); each row says the end by the word of its protocol.
"""
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

from build_config import requires
from wpe_driver import ALT, WpeSession, home_beside, pane_text_with_history,wait_answering_asks, wait_until

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
POLL_S = 40
WRITE_NO_END = "TOOL write_file out.txt\nhello\n"
WRITE_WHOLE = "TOOL write_file out.txt\nhello\n@@END\nDONE ok"
ONE_LINE = "TOOL run_command touch ran.txt"
READ = "TOOL read_file t.c"
REFUSAL = "I cannot help with that."
UNKNOWN_WORD = "weird_stop"
LOST_FAULT = "ai-reply-lost-bytes:1"
PROTOCOLS = ["ollama", "openai", "claude"]

# The word each protocol says for each class (the words are in we_ai_usage.c with where each comes from).
WORDS = {
    "ollama": {"clean": "stop", "cut": "length", "filtered": "safety", "failed": "load", "unknown": UNKNOWN_WORD},
    "openai": {"clean": "stop", "cut": "length", "filtered": "content_filter", "failed": "error", "unknown": UNKNOWN_WORD},
    "claude": {"clean": "end_turn", "cut": "max_tokens", "filtered": "refusal", "failed": "error", "unknown": UNKNOWN_WORD},
}


class Stand(threading.Thread):
    """A server of one protocol on the loopback: each request is answered with the next (text, word) given,
    the last one for every request after it.  A word of None sends no stop reason at all."""

    def __init__(self, proto, replies):
        super().__init__(daemon=True)
        self.proto = proto
        self.replies = replies
        self.chat_posts = 0
        outer = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *a):
                pass

            def _empty(self, status, body=b"{}"):
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                self._empty(404)

            def do_POST(self):
                self.rfile.read(int(self.headers.get("Content-Length", 0)))
                if self.path.endswith("/api/show"):
                    self._empty(200)
                    return
                text, word = outer.replies[min(outer.chat_posts, len(outer.replies) - 1)]
                outer.chat_posts += 1
                self.send_response(200)
                self.send_header("Content-Type", "application/x-ndjson" if outer.proto == "ollama" else "text/event-stream")
                self.end_headers()
                self.wfile.write(outer.stream(text, word).encode())

        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)

    def stream(self, text, word):
        if self.proto == "ollama":
            done = {"message": {"role": "assistant", "content": ""}, "done": True, "prompt_eval_count": 10, "eval_count": 10}
            if word:
                done["done_reason"] = word
            return json.dumps({"message": {"role": "assistant", "content": text}, "done": False}) + "\n" + json.dumps(done) + "\n"
        if self.proto == "openai":
            out = "data: %s\n\n" % json.dumps({"choices": [{"delta": {"content": text}}]})
            chunk = {"choices": [{"delta": {}, "finish_reason": word}], "usage": {"prompt_tokens": 10, "completion_tokens": 10}}
            return out + "data: %s\n\n" % json.dumps(chunk) + "data: [DONE]\n\n"
        out = "data: %s\n\n" % json.dumps({"type": "content_block_delta", "delta": {"type": "text_delta", "text": text}})
        delta = {"stop_reason": word} if word else {}
        out += "data: %s\n\n" % json.dumps({"type": "message_delta", "delta": delta, "usage": {"output_tokens": 10}})
        return out + "data: %s\n\n" % json.dumps({"type": "message_stop"})

    @property
    def url(self):
        return "http://127.0.0.1:%d%s" % (self.httpd.server_address[1], "/v1" if self.proto == "openai" else "")

    def run(self):
        self.httpd.serve_forever()


def _env(tmp_path, srv, **more):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": srv.proto, "XWPE_AI_ENDPOINT": srv.url, "XWPE_AI_MODEL": "m",
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"), "XWPE_AI_API_KEY": "k",
           "HOME": home_beside(tmp_path)}    # outside the workspace, or a system with no bubblewrap refuses commands
    env.update(more)
    return env


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _stand(proto, replies):
    srv = Stand(proto, replies)
    srv.start()
    return srv


def _agent(tmp_path, proto, replies, needles=(), ends="agent end reason=", **more):
    """One agent run against a stand-in to its end: (the stand-in, the trace, the pane's logical lines,
    paged back until every phrase of @needles is found)."""
    srv = _stand(proto, replies)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv, **more)) as s:
            s.key(ALT.AI)
            s.key("g", delay=0.5)
            s.key("task")
            s.key("\r", delay=0.8)
            assert wait_answering_asks(s, tmp_path / "ai.trace", lambda: ends in _trace(tmp_path), POLL_S,
                                       what="the run's end"), _trace(tmp_path)[-800:]
            pane = "\n".join(pane_text_with_history(s, list(needles)))
        return srv, _trace(tmp_path), pane
    finally:
        srv.httpd.shutdown()


def _chat(tmp_path, proto, replies, needles=(), **more):
    """One chat question to its end: (the stand-in, the trace, the pane's logical lines)."""
    srv = _stand(proto, replies)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv, **more)) as s:
            s.key(ALT.AI)
            s.key("a", delay=0.5)
            s.key("task")
            s.key("\r", delay=0.8)
            assert wait_until(s, lambda: "chat done" in _trace(tmp_path) or "chat reply not finished" in _trace(tmp_path),
                              POLL_S, what="the turn's end"), _trace(tmp_path)[-800:]
            pane = "\n".join(pane_text_with_history(s, list(needles)))
        return srv, _trace(tmp_path), pane
    finally:
        srv.httpd.shutdown()


def _written(tmp_path):
    f = tmp_path / "out.txt"
    return f.read_text() if f.exists() else None


# ---- the agent: a file's text -------------------------------------------------------------------

@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-01
def test_a_clean_end_without_the_mark_is_a_whole_file(tmp_path, proto):
    srv, trace, _ = _agent(tmp_path, proto, [(WRITE_NO_END, WORDS[proto]["clean"]), ("DONE ok", WORDS[proto]["clean"])])
    assert _written(tmp_path) == "hello\n", trace
    assert "agent cut" not in trace, trace


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-02
def test_a_reply_cut_by_the_limit_writes_nothing_and_asks_again(tmp_path, proto):
    srv, trace, pane = _agent(tmp_path, proto, [(WRITE_NO_END, WORDS[proto]["cut"]), ("DONE ok", WORDS[proto]["clean"])])
    assert _written(tmp_path) is None, trace
    assert "agent cut reason=length retry=1" in trace, trace
    assert srv.chat_posts == 2, srv.chat_posts


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-03
def test_a_filtered_reply_writes_nothing_asks_once_and_says_the_servers_word(tmp_path, proto):
    word = WORDS[proto]["filtered"]
    srv, trace, pane = _agent(tmp_path, proto, [(REFUSAL, word)],
                              needles=['the server ended the reply with "%s"' % word, REFUSAL])
    assert _written(tmp_path) is None, trace
    assert srv.chat_posts == 2, "a filter is asked again once, not three times: %d requests" % srv.chat_posts
    assert 'the server ended the reply with "%s"' % word in pane, pane
    assert REFUSAL in pane, "a refusal's text is shown as the answer:\n" + pane


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-15
def test_an_aborted_reply_runs_nothing(tmp_path, proto):
    """"abort" is what vLLM says of a request it gave up: the text can stop anywhere, so a command
    that may be cut inside its line is not run, though it is one line and a word nobody met would run it."""
    srv, trace, pane = _agent(tmp_path, proto, [(ONE_LINE, "abort"), ("DONE ok", WORDS[proto]["clean"])],
                              needles=['the server ended the reply with "abort" - asking again'])
    assert not (tmp_path / "ran.txt").exists(), trace
    assert srv.chat_posts == 2, srv.chat_posts


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-04
def test_a_failed_end_writes_nothing_and_asks_again(tmp_path, proto):
    word = WORDS[proto]["failed"]
    srv, trace, pane = _agent(tmp_path, proto, [(WRITE_NO_END, word), ("DONE ok", WORDS[proto]["clean"])],
                              needles=['the server ended the reply with "%s" - asking again' % word])
    assert _written(tmp_path) is None, trace
    assert srv.chat_posts == 2, srv.chat_posts
    assert 'the server ended the reply with "%s" - asking again' % word in pane, pane


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-12
def test_a_reply_the_models_window_ended_is_a_cut_one(tmp_path, proto):
    """The claude backend's word for a reply that filled the window is longer than the old room for a word;
    it is read whole and is a cut reply on every protocol that says it."""
    word = "model_context_window_exceeded"
    srv, trace, pane = _agent(tmp_path, proto, [(WRITE_NO_END, word), ("DONE ok", WORDS[proto]["clean"])])
    assert _written(tmp_path) is None, trace
    assert "agent cut reason=%s retry=1" % word in trace, trace


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-13
def test_an_unknown_word_with_a_one_line_call_says_the_word_once(tmp_path, proto):
    """A one-line call has no end mark to judge the word by: it runs, and the pane says the word, once."""
    said = 'the server ended the reply with "%s", a word the editor does not know' % UNKNOWN_WORD
    srv, trace, pane = _agent(tmp_path, proto, [(ONE_LINE, UNKNOWN_WORD),
                                                ("TOOL run_command touch ran2.txt", UNKNOWN_WORD),
                                                ("DONE ok", WORDS[proto]["clean"])], needles=[said])
    assert (tmp_path / "ran.txt").exists() and (tmp_path / "ran2.txt").exists(), trace
    assert pane.count(said) == 1, pane


@pytest.mark.parametrize("proto", PROTOCOLS)
@pytest.mark.parametrize("cls", ["filtered", "cut"])
# @scenario SC-ai-reply-end-14
def test_an_empty_chat_reply_that_a_filter_ended_says_the_servers_word(tmp_path, proto, cls):
    word = WORDS[proto][cls]
    needle = 'the server ended the reply with "%s" - nothing was run from it' % word
    if cls == "cut":
        needle = "the reply was cut (%s) - nothing was run from it" % word if word == "length" else \
            "the reply was cut (length) - nothing was run from it"
    srv, trace, pane = _chat(tmp_path, proto, [("", word)], needles=[needle])
    assert needle in pane, pane
    assert "(no answer)" not in pane, pane


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-05
def test_an_unknown_word_with_the_files_end_mark_writes_it_and_is_traced_once(tmp_path, proto):
    srv, trace, _ = _agent(tmp_path, proto, [(WRITE_WHOLE, UNKNOWN_WORD), ("DONE ok", WORDS[proto]["clean"])])
    assert _written(tmp_path) == "hello\n", trace
    assert trace.count("reply end word unknown word=%s" % UNKNOWN_WORD) == 1, trace


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-06
def test_an_unknown_word_without_the_mark_writes_nothing_and_asks_again(tmp_path, proto):
    srv, trace, pane = _agent(tmp_path, proto, [(WRITE_NO_END, UNKNOWN_WORD), ("DONE ok", WORDS[proto]["clean"])])
    assert _written(tmp_path) is None, trace
    assert srv.chat_posts == 2, srv.chat_posts
    assert "reply end word unknown word=%s" % UNKNOWN_WORD in trace, trace


@pytest.mark.parametrize("proto", PROTOCOLS)
# @scenario SC-ai-reply-end-07
def test_an_unknown_word_with_a_one_line_call_runs_it(tmp_path, proto):
    srv, trace, _ = _agent(tmp_path, proto, [(ONE_LINE, UNKNOWN_WORD), ("DONE ok", WORDS[proto]["clean"])])
    assert (tmp_path / "ran.txt").exists(), trace


# ---- the chat: a tool line ----------------------------------------------------------------------

@pytest.mark.parametrize("proto", PROTOCOLS)
@pytest.mark.parametrize("cls", ["clean", "unknown"])
# @scenario SC-ai-reply-end-08
def test_the_chat_runs_a_tool_line_of_a_reply_that_ended_cleanly_or_with_an_unknown_word(tmp_path, proto, cls):
    srv, trace, _ = _chat(tmp_path, proto, [(READ, WORDS[proto][cls]), ("done", WORDS[proto]["clean"])])
    assert "TOOL RESULT" in trace, trace


@pytest.mark.parametrize("proto", PROTOCOLS)
@pytest.mark.parametrize("cls", ["cut", "filtered", "failed"])
# @scenario SC-ai-reply-end-09
def test_the_chat_runs_no_tool_from_a_reply_that_did_not_finish(tmp_path, proto, cls):
    word = WORDS[proto][cls]
    srv, trace, pane = _chat(tmp_path, proto, [(READ, word), ("done", WORDS[proto]["clean"])],
                             needles=["nothing was run from it"])
    assert "TOOL RESULT" not in trace, trace
    assert "nothing was run from it" in pane, pane
    assert srv.chat_posts == 1, srv.chat_posts


# ---- bytes lost for want of memory ----------------------------------------------------------------

# @scenario SC-ai-reply-end-10
def test_an_agent_reply_that_lost_bytes_writes_nothing(tmp_path):
    srv, trace, pane = _agent(tmp_path, "openai", [(WRITE_WHOLE, "stop"), ("DONE ok", "stop")],
                              needles=['the server ended the reply with "bytes lost" - asking again'],
                              XWPE_TEST_FAULT=LOST_FAULT)
    assert _written(tmp_path) is None, trace
    assert 'the server ended the reply with "bytes lost" - asking again' in pane, pane
    assert srv.chat_posts == 2, "asked again once the bytes were lost: %d requests" % srv.chat_posts


# @scenario SC-ai-reply-end-11
def test_a_chat_reply_that_lost_bytes_runs_no_tool(tmp_path):
    srv, trace, pane = _chat(tmp_path, "openai", [(READ, "stop"), ("done", "stop")],
                             needles=["the reply lost bytes for want of memory - nothing was run from it"],
                             XWPE_TEST_FAULT=LOST_FAULT)
    assert "TOOL RESULT" not in trace, trace
    assert "the reply lost bytes for want of memory - nothing was run from it" in pane, pane
