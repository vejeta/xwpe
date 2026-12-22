"""A request is sized for the model: window, answer room, keep-alive, temperature.

A local model started with the server's default window (4096 tokens) silently
cuts a prompt the assistant composed for a larger one.  Every request to an
Ollama model now carries the same window (options.num_ctx), the room the answer
may take (options.num_predict), the temperature and the keep-alive, and turns
the silent cut into an error (truncate and shift off).  The server's own
answer says how many tokens the prompt and the reply took and why it stopped;
the trace of a run and the waiting line show it, and the pane header names the
window.  A loopback server records the bodies and answers the model's
questions; the deterministic backend covers the gauge and the keys.
"""
import json
import os
import re
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from build_config import requires
import gui_owner
from wpe_driver import (WpeSession, ALT, WPE_BIN, contain_word, wait_screen,
                        wait_trace, wait_until)

SEED = "int main(void){return 0;}\n"
POLL_S = 20
SLOW_MS = 3000
SHOW_HOLD_CAP_S = 10   # a held /api/show answer is let go at the latest after this


pytestmark = requires("enable-ai")


class _Server(threading.Thread):
    """A loopback model server: records /api/chat bodies, answers the questions.

    chat_lines is the NDJSON the chat answers with; show and ps are the JSON
    /api/show and /api/ps answer with (None answers 404).
    """

    def __init__(self, chat_lines, show=None, ps=None,
                 content_type="application/x-ndjson", hold_shows=0,
                 models=("m",)):
        super().__init__(daemon=True)
        shows_seen = []
        self.release_show = threading.Event()
        self.bodies = []
        self.paths = []
        outer = self
        reply = "".join(chat_lines).encode()

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def _send(self, code, payload, ctype="application/json"):
                self.send_response(code)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(len(payload)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(payload)

            def do_POST(self):
                ln = int(self.headers.get("Content-Length", 0))
                body = self.rfile.read(ln).decode("utf-8", "replace") if ln else ""
                outer.paths.append(self.path)
                if self.path.endswith("/api/show"):
                    shows_seen.append(1)
                    if len(shows_seen) <= hold_shows:
                        outer.release_show.wait(SHOW_HOLD_CAP_S)
                    if show is None:
                        self._send(404, b"{}")
                    else:
                        self._send(200, json.dumps(show).encode())
                    return
                outer.bodies.append(body)
                self._send(200, reply, content_type)

            def do_GET(self):
                outer.paths.append(self.path)
                if self.path.endswith("/api/tags"):
                    self._send(200, json.dumps({"models": [{"name": n} for n in models]}).encode())
                elif self.path.endswith("/api/ps") and ps is not None:
                    self._send(200, json.dumps(ps).encode())
                elif self.path.endswith("/api/version"):
                    self._send(200, json.dumps({"version": "0.99.1"}).encode())
                else:
                    self._send(404, b"{}")

        self._srv = ThreadingHTTPServer(("127.0.0.1", 0), H)

    @property
    def url(self):
        return "http://127.0.0.1:%d" % self._srv.server_address[1]

    def run(self):
        self._srv.serve_forever()

    def stop(self):
        self._srv.shutdown()
        self._srv.server_close()

    def chat_bodies(self):
        out = []
        for b in self.bodies:
            try:
                out.append(json.loads(b))
            except ValueError:
                pass
        return out


def _final(extra=None):
    line = {"model": "m", "message": {"role": "assistant", "content": ""},
            "done": True, "done_reason": "stop"}
    line.update(extra or {})
    return json.dumps(line) + "\n"


def _text(content):
    return json.dumps({"message": {"role": "assistant", "content": content},
                       "done": False}) + "\n"


def _ollama_env(tmp_path, srv, **more):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
           "XWPE_AI_ENDPOINT": srv.url, "XWPE_AI_MODEL": "m",
           "XWPE_AI_POLICY": "ask", "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(more)
    return env


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _wait_trace(s, tmp_path, needle):
    """Drain the editor until the trace holds needle; False when POLL_S run out."""
    return wait_trace(s, tmp_path / "ai.trace", needle, POLL_S)


def _wait_bodies(s, srv, count):
    """Drain the editor until the server holds count chat bodies (or POLL_S run out)."""
    assert wait_until(s, lambda: len(srv.chat_bodies()) >= count, tmo=POLL_S,
                      what="%d request bodies at the server" % count), \
        "the server got %d of %d requests:\n%s" % (len(srv.chat_bodies()), count, _screen(s))


def _screen(s):
    return "\n".join(s.display())


def _chat(s, question):
    s.key(ALT.AI); s.key("a", delay=0.5)
    s.key(question); s.key("\r", delay=0.8)


def _agent(s, task):
    s.key(ALT.AI); s.key("g", delay=0.5)
    s.key(task); s.key("\r", delay=0.8)


def _seed_xwperc(tmp_path, lines):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


# @scenario SC-ai-runtime-30
def test_chat_body_carries_window_answer_room_and_keep_alive(tmp_path):
    srv = _Server([_text("ok"), _final()])
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_CONTEXT_TOKENS="8192",
                          XWPE_AI_MAX_OUTPUT_TOKENS="1234", XWPE_AI_KEEP_ALIVE="45m",
                          XWPE_AI_TEMPERATURE="0.35")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "hello")
            _wait_bodies(s, srv, 1)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    assert bodies, "no chat request reached the server"
    body = bodies[0]
    assert body["options"]["num_ctx"] == 8192, body
    assert body["options"]["num_predict"] == 1234, body
    assert body["options"]["temperature"] == pytest.approx(0.35), body
    assert body["keep_alive"] == "45m", body
    assert body["truncate"] is False and body["shift"] is False, body  # gnu-ok: a JSON field of the request, not the command


# @scenario SC-ai-runtime-30
def test_default_window_and_temperature_by_kind_of_request(tmp_path):
    srv = _Server([_text("ok"), _final()])
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "hello")
            _wait_bodies(s, srv, 1)
            s._drain(1.0)
            _agent(s, "look around")
            _wait_bodies(s, srv, 2)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    assert len(bodies) >= 2, bodies
    chat, agent = bodies[0], bodies[1]
    assert chat["options"]["num_ctx"] == 32768 == agent["options"]["num_ctx"], bodies
    assert chat["options"]["num_predict"] == 4096, chat
    assert chat["keep_alive"] == "30m", chat
    assert chat["options"]["temperature"] == pytest.approx(0.7), chat
    assert agent["options"]["temperature"] == pytest.approx(0.2), agent


# @scenario SC-ai-runtime-30
def test_edit_is_given_the_room_the_window_leaves(tmp_path):
    srv = _Server([_text(SEED), _final()])
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_CONTEXT_TOKENS="8192")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            s.key(ALT.AI); s.key("e"); s._drain(0.5)
            s.key("add a comment"); s.key("\r", delay=0.8)
            _wait_bodies(s, srv, 1)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    assert bodies, "no edit request reached the server"
    opt = bodies[0]["options"]
    assert opt["num_ctx"] == 8192, bodies[0]
    assert opt["num_predict"] > 4096, "an Edit returns the whole file, 4096 cuts it: %r" % opt
    assert opt["num_predict"] < 8192, opt
    assert opt["temperature"] == pytest.approx(0.2), opt


# @scenario SC-ai-runtime-31
def test_model_window_caps_the_request_and_names_itself_in_the_header(tmp_path):
    show = {"model_info": {"general.architecture": "qwen3",
                           "qwen3.context_length": 4096}, "parameters": ""}
    srv = _Server([_text("ok"), _final()], show=show)
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_CONTEXT_TOKENS="8192")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "hello")
            _wait_bodies(s, srv, 1)
            s._drain(0.5)
            screen = _screen(s)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    assert bodies, "no chat request reached the server"
    assert bodies[0]["options"]["num_ctx"] == 4096, bodies[0]
    assert "[AI: ollama | model: m | ctx: 4k | policy: ask | %s]" % contain_word() in screen, screen


# @scenario SC-ai-runtime-31
def test_header_names_the_window_when_the_user_sets_it(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "hi", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_CONTEXT_TOKENS": "8192"}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _chat(s, "hello")
        s._drain(1.0)
        screen = _screen(s)
    header = "[AI: mock | model: mock-model | ctx: 8k | policy: ask | %s]" % contain_word()
    assert header in screen, screen


# @scenario SC-ai-runtime-32
def test_agent_trace_has_each_turn_and_the_end_of_the_run(tmp_path):
    usage = {"prompt_eval_count": 701, "eval_count": 23, "prompt_eval_cached_count": 600}
    show = {"model_info": {"qwen3.context_length": 32768}}
    srv = _Server([_text("DONE all good"), _final(usage)], show=show)
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_CONTEXT_TOKENS="8192")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "look around")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    turn = re.search(r"agent turn=1 tokens_in=701 tokens_out=23 ctx=8192 est_before=\d+ "
                     r"reason=stop ms=\d+ fold=0 cached=600", trace)
    assert turn, trace
    assert "ollama version=0.99.1" in trace, trace
    assert re.search(r"agent end reason=done turns=1 tool_calls=0 tokens_in=701 "
                     r"tokens_out=23 wall_s=\d+", trace), trace


# @scenario SC-ai-runtime-32
def test_a_reply_cut_by_the_output_limit_says_length(tmp_path):
    final = {"message": {"role": "assistant", "content": ""}, "done": True,
             "done_reason": "length", "prompt_eval_count": 50, "eval_count": 4096}
    srv = _Server([_text("DONE partial"), json.dumps(final) + "\n"])
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "write a lot")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    finally:
        srv.stop()
    assert "reason=length" in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-32
def test_openai_body_asks_for_counts_and_the_counts_are_read(tmp_path):
    sse = [
        'data: {"choices":[{"delta":{"content":"DONE fine"}}]}\n\n',
        'data: {"choices":[{"delta":{},"finish_reason":"stop"}]}\n\n',
        'data: {"choices":[],"usage":{"prompt_tokens":321,"completion_tokens":12}}\n\n',
        "data: [DONE]\n\n",
    ]
    srv = _Server(sse, content_type="text/event-stream")
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_BACKEND="openai",
                          XWPE_AI_MAX_OUTPUT_TOKENS="900")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "look around")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    assert bodies, "no request reached the server"
    assert bodies[0]["stream_options"] == {"include_usage": True}, bodies[0]
    assert bodies[0]["max_tokens"] == 900, bodies[0]
    assert "options" not in bodies[0], bodies[0]
    assert "agent turn=1 tokens_in=321 tokens_out=12" in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-agent-135
def test_claude_prompt_is_the_input_and_both_cache_parts(tmp_path):
    """Claude's input_tokens leave out what it read from and wrote to its cache.  The prompt, the
    ratio and the gauge's context figure all read the three together; the cost counts keep the
    server's own input."""
    events = [
        'event: message_start\ndata: {"type":"message_start","message":{"usage":'
        '{"input_tokens":30,"cache_read_input_tokens":900,"cache_creation_input_tokens":70,'
        '"output_tokens":1}}}\n\n',
        'event: content_block_delta\ndata: {"type":"content_block_delta","delta":'
        '{"type":"text_delta","text":"DONE fine"}}\n\n',
        'event: message_delta\ndata: {"type":"message_delta","delta":'
        '{"stop_reason":"end_turn"},"usage":{"output_tokens":77}}\n\n',
        'event: message_stop\ndata: {"type":"message_stop"}\n\n',
    ]
    srv = _Server(events, content_type="text/event-stream")
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_BACKEND="claude",
                          ANTHROPIC_API_KEY="test-only", XWPE_AI_MAX_OUTPUT_TOKENS="2000")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "look around")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert "agent turn=1 tokens_in=30 tokens_out=77" in trace, trace
    assert re.search(r"agent turn=1 .* cached=900 cpt=\d+ prompt=1000 ctx_used=1077", trace), trace


# @scenario SC-ai-agent-135
def test_ollama_prompt_includes_what_it_had_cached(tmp_path):
    usage = {"prompt_eval_count": 701, "eval_count": 23, "prompt_eval_cached_count": 600}
    show = {"model_info": {"qwen3.context_length": 32768}}
    srv = _Server([_text("DONE all good"), _final(usage)], show=show)
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_CONTEXT_TOKENS="8192")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "look around")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert re.search(r"agent turn=1 .* cached=600 cpt=\d+ prompt=701 ctx_used=724", trace), trace


# @scenario SC-ai-runtime-32
def test_claude_body_keeps_every_system_message_and_the_counts_are_read(tmp_path):
    events = [
        'event: message_start\ndata: {"type":"message_start","message":{"usage":'
        '{"input_tokens":410,"output_tokens":1}}}\n\n',
        'event: content_block_delta\ndata: {"type":"content_block_delta","delta":'
        '{"type":"text_delta","text":"DONE fine"}}\n\n',
        'event: message_delta\ndata: {"type":"message_delta","delta":'
        '{"stop_reason":"max_tokens"},"usage":{"output_tokens":77}}\n\n',
        'event: message_stop\ndata: {"type":"message_stop"}\n\n',
    ]
    srv = _Server(events, content_type="text/event-stream")
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_BACKEND="claude",
                          ANTHROPIC_API_KEY="test-only", XWPE_AI_MAX_OUTPUT_TOKENS="2000")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "look around")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    assert bodies, "no request reached the server"
    body = bodies[0]
    assert body["max_tokens"] == 2000, body
    assert all(m["role"] != "system" for m in body["messages"]), body
    assert "FILES OPEN IN THE EDITOR" in body["system"], "later system messages were dropped"
    assert "agent turn=1 tokens_in=410 tokens_out=77" in _trace(tmp_path), _trace(tmp_path)
    assert "reason=length" in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-33
def test_waiting_line_shows_the_window_gauge(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "TOOL list_dir .@@TURN@@DONE ok",
           "XWPE_AI_MOCK_USAGE": "2900,100", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_CONTEXT_TOKENS": "8192",
           **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", SLOW_MS)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "wait")
        shown = wait_screen(s, "ctx 3k/8k", tmo=POLL_S)
        rows = [r.strip() for r in s.display(drain=0) if "[agent] working" in r]
    assert shown, "the second turn's waiting line never showed ctx 3k/8k"
    assert any("ctx 3k/8k  (Esc cancels)" in r for r in rows), rows


# @scenario SC-ai-runtime-33
def test_a_partly_cpu_model_is_named_with_the_setting_that_helps(tmp_path):
    srv = _Server([_text("hi"), _final()],
                  ps={"models": [{"name": "m", "size": 9000, "size_vram": 4000}]})
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_CONTEXT_TOKENS="8192")
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "hello")
            assert _wait_trace(s, tmp_path, "placement model=m"), _trace(tmp_path)
            s._drain(1.0)
            flat = " ".join(r.strip() for r in s.display())
    finally:
        srv.stop()
    assert "m is partly on the CPU at ctx 8k - expect it slow; lower AIContextTokens" in flat, flat
    assert "placement model=m size=9000 size_vram=4000" in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-34
def test_xwperc_keys_size_the_request(tmp_path):
    _seed_xwperc(tmp_path, ["AIContextTokens : 6144", "AIMaxOutputTokens : 777",
                            "AIKeepAlive : 5m", "AITemperature : 0.9"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "hi", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _chat(s, "hello")
        assert _wait_trace(s, tmp_path, "mock options"), _trace(tmp_path)
    assert "mock options num_ctx=6144 num_predict=777 temperature=0.9 keep_alive=5m" in \
        _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-34
def test_the_environment_overrides_the_file_for_one_session(tmp_path):
    _seed_xwperc(tmp_path, ["AIContextTokens : 6144", "AIMaxOutputTokens : 777"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "hi", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_CONTEXT_TOKENS": "12288",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _chat(s, "hello")
        assert _wait_trace(s, tmp_path, "mock options"), _trace(tmp_path)
    assert "mock options num_ctx=12288 num_predict=777 " in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-34
def test_a_mistyped_value_keeps_the_default(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "hi", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_CONTEXT_TOKENS": "lots", "XWPE_AI_MAX_OUTPUT_TOKENS": "-5",
           "XWPE_AI_TEMPERATURE": "hot",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _chat(s, "hello")
        assert _wait_trace(s, tmp_path, "mock options"), _trace(tmp_path)
    assert "mock options num_ctx=32768 num_predict=4096 temperature=0.7 keep_alive=30m" in \
        _trace(tmp_path), _trace(tmp_path)


def _mock_options(tmp_path, **settings):
    """The 'mock options' trace line of one chat made with the given XWPE_AI_ settings."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "hi", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(settings)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _chat(s, "hello")
        assert _wait_trace(s, tmp_path, "mock options"), _trace(tmp_path)
    return [l for l in _trace(tmp_path).splitlines() if "mock options" in l][0]


# @scenario SC-ai-runtime-34
@pytest.mark.parametrize("typed", [".5", "+0.5", "0x1p-1", "0.50"])
def test_a_temperature_written_oddly_still_reaches_the_server_as_json(tmp_path, typed):
    srv = _Server([_text("ok"), _final()])
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_TEMPERATURE=typed)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "hello")
            assert wait_until(s, lambda: srv.bodies, tmo=POLL_S, what="a request body"), _screen(s)
        raw = list(srv.bodies)
    finally:
        srv.stop()
    assert raw, "no chat request reached the server"
    body = json.loads(raw[0])
    assert body["options"]["temperature"] == pytest.approx(0.5), raw[0]


# @scenario SC-ai-runtime-34
@pytest.mark.parametrize("typed,window", [
    ("8k", 8192), ("8192", 8192), ("8K", 8192),
    ("32 k", 32768), ("8kb", 32768), ("1e4", 32768), ("lots", 32768),
    ("-8k", 32768), ("512", 32768), ("2k", 32768), ("4096", 32768)])
def test_context_tokens_take_the_forms_the_header_shows(tmp_path, typed, window):
    line = _mock_options(tmp_path, XWPE_AI_CONTEXT_TOKENS=typed)
    assert "num_ctx=%d " % window in line, line


# @scenario SC-ai-runtime-34
def test_a_window_that_leaves_no_room_for_the_input_is_ignored(tmp_path):
    line = _mock_options(tmp_path, XWPE_AI_CONTEXT_TOKENS="6k",
                         XWPE_AI_MAX_OUTPUT_TOKENS="5500")
    assert "num_ctx=32768 num_predict=5500 " in line, line


# @scenario SC-ai-runtime-34
@pytest.mark.parametrize("typed,sent", [
    ("-1", -1), ("0", 0), ("300", 300), ("5m", "5m"), ("1h30m", "1h30m"),
    ("500ms", "500ms"), ("soon", "30m"), ("5 m", "30m"), ("5x", "30m"), ("m", "30m")])
def test_keep_alive_goes_as_the_json_type_the_server_reads(tmp_path, typed, sent):
    srv = _Server([_text("ok"), _final()])
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, XWPE_AI_KEEP_ALIVE=typed)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "hello")
            _wait_bodies(s, srv, 1)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    assert bodies, "no chat request reached the server"
    got = bodies[0]["keep_alive"]
    assert got == sent and type(got) is type(sent), bodies[0]


# @scenario SC-ai-runtime-31
def test_a_model_window_missed_once_is_not_picked_up_by_a_later_task(tmp_path):
    show = {"model_info": {}, "parameters": "num_ctx 8192"}
    srv = _Server([_text("ok"), _final()], show=show, hold_shows=1)
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "first")
            _wait_bodies(s, srv, 1)
            srv.release_show.set()
            s._drain(1.0)
            _chat(s, "second")
            _wait_bodies(s, srv, 2)
        bodies = srv.chat_bodies()
        shows = [p for p in srv.paths if p.endswith("/api/show")]
    finally:
        srv.stop()
    assert len(bodies) >= 2, bodies
    windows = [b["options"]["num_ctx"] for b in bodies[:2]]
    assert windows[0] == windows[1], "the window changed between tasks: %r" % windows
    assert len(shows) == 1, "the server was asked again: %r" % srv.paths


# What the editor counts a window in.  WINDOW_MAX is the largest number of
# tokens it can hold; WINDOW_DEFAULT is the window a model with none reported
# gets, and so the window every request below is sized with.
WINDOW_MAX = 2147483647
WINDOW_DEFAULT = 32768


# @scenario SC-ai-runtime-31
@pytest.mark.parametrize("shown,want_window", [
    (2 ** 32 + 16384, 0),        # its low 32 bits name a small window
    (-1, 0),
    (WINDOW_MAX, WINDOW_MAX),    # the largest window the editor can count
    (WINDOW_MAX + 1, 0),
], ids=["past-32-bits", "negative", "the-largest", "largest-plus-one"])
def test_a_window_outside_the_editors_count_is_no_window(tmp_path, shown, want_window):
    """A window /api/show reports outside the range the editor counts tokens in
    is no window at all, not the number its low bits happen to name: the model
    keeps the window the user or the default gives, so a server that answers
    with a number the editor cannot hold never cuts every request to a window
    nobody said."""
    show = {"model_info": {"general.architecture": "qwen3",
                           "qwen3.context_length": shown}, "parameters": ""}
    srv = _Server([_text("ok"), _final()], show=show)
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _chat(s, "hello")
            _wait_bodies(s, srv, 1)       # fails by itself, with the screen
            assert _wait_trace(s, tmp_path, "profile model=m window="), _trace(tmp_path)
        bodies = srv.chat_bodies()
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert "profile model=m window=%d modelfile_ctx=0 effective=%d think=0" \
        % (want_window, WINDOW_DEFAULT) in trace, trace
    assert bodies, "no chat request reached the server"
    assert bodies[0]["options"]["num_ctx"] == WINDOW_DEFAULT, bodies[0]
