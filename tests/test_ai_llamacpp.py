"""The editor works with llama.cpp's server as it does with Ollama: no setting, no key.

A stand-in of llama-server answers with the shape of the real one (copied once from the machine's own
server, with no generation): `/v1/models` carries `data[].meta.n_ctx`, `/props` carries
`default_generation_settings.n_ctx`, a request with no key is served, a reasoning model streams
`reasoning_content`, and a prompt past the window is refused with `exceeds the available context size`.
Other servers of the same shape say the window their own way (vLLM `max_model_len`, LM Studio
`loaded_context_length`).  The rows read the editor's trace, which says the window each turn was sized for.
"""
import json
import re
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from build_config import requires
from wpe_driver import (WpeSession, ALT, click_into_pane, go_to_the_pane, pane_text_with_history, read_pane,
                        wait_trace)

SEED = "int main(void){return 0;}\n"
POLL_S = 40
WHOLE_TRANSCRIPT = ["words no pane shows"]     # never found, so the pane is read up to its top
MODEL = "qwen4-35b-a3b"
WINDOW = 65536
SLIDE = 100
SLIDES = 5
CUT_MARK = "@@CUT@@"          # a reply that starts with it is sent as cut by the output limit

pytestmark = requires("enable-ai")

# What llama-server answers at /v1/models (the machine's own, kept as it was, the window per slot).
LLAMA_ENTRY = {"id": MODEL, "aliases": [MODEL], "tags": [], "object": "model",
               "architecture": {"input_modalities": ["text"], "output_modalities": ["text"]},
               "created": 1797981801, "owned_by": "llamacpp",
               "meta": {"vocab_type": 2, "n_vocab": 248320, "n_ctx": WINDOW, "n_ctx_train": 1048576,
                        "n_embd": 2048, "n_params": 56376690560, "size": 32025533952,
                        "ftype": "IQ4_XS - 4.25 bpw"}}
LLAMA_PROPS = {"default_generation_settings": {"params": {"seed": 4294967295, "temperature": 1.0},
                                               "n_ctx": WINDOW}, "total_slots": 2, "model_alias": MODEL}
EXCEEDED = {"error": {"code": 400, "type": "exceed_context_size_error", "n_prompt_tokens": 70000,
                      "n_ctx": WINDOW,
                      "message": "request (70000 tokens) exceeds the available context size (%d tokens), "
                                 "try increasing it" % WINDOW}}


def vllm_entry(window):
    return {"id": MODEL, "object": "model", "created": 1, "owned_by": "vllm", "root": MODEL,
            "max_model_len": window}


def lmstudio_entry(window):
    return {"id": MODEL, "object": "model", "owned_by": "organization_owner",
            "loaded_context_length": window, "max_context_length": 4 * window}


class Llama(threading.Thread):
    """A llama-server stand-in on the loopback: lists, props, chat; records what it was asked."""

    def __init__(self, entry=None, props=None, replies=None, exceed_over=0, listing_extra=None, list_delay=0):
        super().__init__(daemon=True)
        self.late = threading.Event()          # never set: a wait on it is a delay of the server's own
        self.list_delay = list_delay
        self.listed = 0                        # how many times its models were asked
        self.entry = LLAMA_ENTRY if entry is None else entry
        self.props = props
        self.replies = replies or ["DONE ok"]
        self.exceed_over = exceed_over
        self.paths = []
        self.authorization = []
        self.bodies = []
        self.exceeded = 0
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
                outer.paths.append(self.path)
                outer.authorization.append(self.headers.get("Authorization", ""))
                if self.path.endswith("/v1/models"):
                    outer.listed += 1
                    if outer.list_delay and outer.listed == 1:
                        outer.late.wait(outer.list_delay)          # a server slow to say its models, once
                    data = [] if outer.entry == [] else [outer.entry]
                    self._json(200, {"models": [], "object": "list", "data": data})
                elif self.path == "/props" and outer.props is not None:
                    self._json(200, outer.props)
                else:
                    self._json(404, {"error": {"code": 404, "message": "File Not Found"}})

            def do_POST(self):
                outer.paths.append(self.path)
                outer.authorization.append(self.headers.get("Authorization", ""))
                n = int(self.headers.get("Content-Length", 0))
                raw = self.rfile.read(n).decode("utf-8", "replace")
                outer.bodies.append(raw)
                if outer.exceed_over and len(raw) > outer.exceed_over:
                    outer.exceeded += 1
                    self._json(400, EXCEEDED)
                    return
                i = len(outer.bodies) - outer.exceeded - 1
                text = outer.replies[min(i, len(outer.replies) - 1)]
                reason = "stop"
                if isinstance(text, str) and text.startswith(CUT_MARK):      # a reply the output limit cut
                    text, reason = text[len(CUT_MARK):], "length"
                deltas = text if isinstance(text, list) else [{"content": text}]
                body = "".join("data: %s\n\n" % json.dumps({"choices": [{"delta": d}]}) for d in deltas)
                body += 'data: {"choices":[{"delta":{},"finish_reason":"%s"}],' \
                        '"usage":{"prompt_tokens":120,"completion_tokens":12}}\n\ndata: [DONE]\n\n' % reason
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


def _env(tmp_path, srv, **more):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "openai", "XWPE_AI_ENDPOINT": srv.url,
           "XWPE_AI_MODEL": MODEL, "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(more)
    return env


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _data_file(tmp_path):
    lines = ["line %03d of the data file, padded out to some length" % i for i in range(1, 6 * SLIDE)]
    (tmp_path / "data.txt").write_text("\n".join(lines) + "\n")


def _run_agent(tmp_path, srv, task="read the data file", **more):
    """One agent run against @srv, to its end; (trace, pane text as logical lines)."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv, **more)) as s:
        s.key(ALT.AI); s.key("g", delay=0.5)
        s.key(task); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S), _trace(tmp_path)
        pane = "\n".join(pane_text_with_history(s, WHOLE_TRANSCRIPT))
    return _trace(tmp_path), pane


def _windows(trace):
    return [int(n) for n in re.findall(r"agent turn=\d+ .* ctx=(\d+) ", trace)]


@pytest.fixture
def server():
    made = []

    def make(**how):
        srv = Llama(**how)
        srv.start()
        made.append(srv)
        return srv
    yield make
    for srv in made:
        srv.stop()


# @scenario SC-ai-agent-183
def test_a_server_slow_once_for_its_window_is_asked_again_and_the_pane_says_so_once(tmp_path, server):
    """The server takes longer than the wait to say its models, the first time only: the first task is sized without
    the window and the pane says so once; the next task asks again, gets the window and uses it."""
    srv = server(list_delay=1.0)
    _data_file(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv)) as s:
        for n in (1, 2):
            s.key(ALT.AI); s.key("g", delay=0.5)
            s.key("read the data file"); s.key("\r", delay=0.8)
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S, n), _trace(tmp_path)
    asked = [p for p in srv.paths if p.endswith("/v1/models")]
    assert len(asked) == 2, (asked, _trace(tmp_path))
    windows = _windows(_trace(tmp_path))
    assert windows and windows[-1] == WINDOW and windows[0] != WINDOW, (windows, _trace(tmp_path))
    assert _trace(tmp_path).count("window unknown said") == 1, _trace(tmp_path)
    assert _trace(tmp_path).count("window unknown written under the task") == 1, _trace(tmp_path)


# @scenario SC-ai-agent-150
@pytest.mark.parametrize("entry", [LLAMA_ENTRY, vllm_entry(WINDOW), lmstudio_entry(WINDOW)],
                         ids=["llama.cpp", "vllm", "lm-studio"])
def test_the_window_is_read_from_the_servers_list_of_models(tmp_path, server, entry):
    """No AIContextTokens: the gauge, the fold and the refusal are sized for the window the server says."""
    srv = server(entry=entry)
    trace, _ = _run_agent(tmp_path, srv)
    assert _windows(trace) == [WINDOW], trace
    assert "profile model=%s window=%d" % (MODEL, WINDOW) in trace, trace


# @scenario SC-ai-agent-150
def test_a_list_with_no_meta_is_followed_by_props(tmp_path, server):
    srv = server(entry={"id": MODEL, "object": "model", "owned_by": "llamacpp"}, props=LLAMA_PROPS)
    trace, _ = _run_agent(tmp_path, srv)
    assert _windows(trace) == [WINDOW], trace
    assert "/props" in srv.paths, srv.paths


# @scenario SC-ai-agent-150
def test_props_is_asked_only_of_a_list_that_looks_like_llamacpps(tmp_path, server):
    """/props is llama-server's own: a provider whose list says nothing of the kind is never asked it."""
    srv = server(entry={"id": MODEL, "object": "model", "owned_by": "someone"}, props=LLAMA_PROPS)
    trace, _ = _run_agent(tmp_path, srv)
    assert "/props" not in srv.paths, srv.paths
    assert "says no window" in trace, trace


# @scenario SC-ai-agent-150
def test_a_server_that_says_nothing_about_its_window_stays_as_it_was(tmp_path, server):
    srv = server(entry={"id": MODEL, "object": "model"})
    trace, _ = _run_agent(tmp_path, srv)
    windows = _windows(trace)
    assert len(windows) == 1 and windows[0] != WINDOW, trace
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-150
def test_a_window_the_user_set_is_kept_when_it_is_smaller(tmp_path, server):
    srv = server()
    trace, _ = _run_agent(tmp_path, srv, XWPE_AI_CONTEXT_TOKENS="16384")
    assert _windows(trace) == [16384], trace


# @scenario SC-ai-agent-150
def test_a_turn_with_no_key_set_is_served_and_sends_no_authorization(tmp_path, server):
    srv = server()
    trace, pane = _run_agent(tmp_path, srv, OPENAI_API_KEY="")
    assert "agent end reason=done" in trace, trace
    assert srv.bodies, "the server was never asked for a turn"
    assert not any(srv.authorization), srv.authorization


# @scenario SC-ai-agent-150
def test_a_reasoning_server_shows_its_reasoning_when_it_says_nothing_else(tmp_path, server):
    """llama-server streams the chain of thought as reasoning_content: where Ollama's thinking goes."""
    srv = server(replies=[[{"reasoning_content": "weighing the two ways "},
                           {"reasoning_content": "REASONWORDS"}]])
    trace, pane = _run_agent(tmp_path, srv)
    assert "REASONWORDS" in pane, "the reasoning of the server was dropped:\n" + pane
    assert "(no answer)" not in pane, pane


def _meta_entry(window):
    """The server's own entry with another window."""
    entry = dict(LLAMA_ENTRY)
    entry["meta"] = dict(LLAMA_ENTRY["meta"], n_ctx=window)
    return entry


def _ends(tmp_path):
    return _trace(tmp_path).count("agent end reason=")


# @scenario SC-ai-agent-150
def test_a_server_restarted_with_another_window_is_asked_again_at_the_next_task(tmp_path, server):
    """The window of a server is its start-up setting: the next task is sized for the one it has now."""
    srv = server(replies=["DONE one", "DONE two"])
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv)) as s:
        s.key(ALT.AI); s.key("g", delay=0.5)
        s.key("first task"); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S), _trace(tmp_path)
        srv.entry = _meta_entry(16384)
        s.key(ALT.AI); s.key("g", delay=0.5)
        s.key("second task"); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S, count=2), _trace(tmp_path)
    assert _windows(_trace(tmp_path)) == [WINDOW, 16384], _trace(tmp_path)


# @scenario SC-ai-agent-150
def test_the_props_question_goes_with_the_key_the_list_question_went_with(tmp_path, server):
    srv = server(entry={"id": MODEL, "object": "model", "owned_by": "llamacpp"}, props=LLAMA_PROPS)
    trace, _ = _run_agent(tmp_path, srv, OPENAI_API_KEY="k-listing")
    assert "/props" in srv.paths, srv.paths
    keyed = [a for p, a in zip(srv.paths, srv.authorization) if p in ("/props", "/v1/models")]
    assert keyed == ["Bearer k-listing"] * len(keyed) and len(keyed) == 2, (srv.paths, srv.authorization)


# @scenario SC-ai-agent-150
def test_a_server_window_the_agent_cannot_work_in_is_used_as_the_base_used_it(tmp_path, server):
    """A server started with -c 4096: the task is sent, with less room for the answer, as before; not refused."""
    srv = server(entry=_meta_entry(4096))
    trace, pane = _run_agent(tmp_path, srv)
    assert "agent refuse" not in trace and "agent end reason=done" in trace, trace
    assert _windows(trace) == [4096], trace
    assert json.loads(srv.bodies[0])["max_tokens"] < 4096 - 1024, srv.bodies[0][:200]


# @scenario SC-ai-agent-150
def test_a_task_that_cannot_fit_names_the_servers_own_setting(tmp_path, server):
    (tmp_path / ".xwpe-ai.md").write_text("Keep the house style in every file you touch.\n" * 1200)
    srv = server(entry=_meta_entry(4096))
    trace, pane = _run_agent(tmp_path, srv)
    assert "agent end reason=window" in trace, trace
    assert "llama-server -c" in pane and "AIContextTokens" not in pane, pane


def _too_big_for(tmp_path, server, entry, **more):
    (tmp_path / ".xwpe-ai.md").write_text("Keep the house style in every file you touch.\n" * 1200)
    return _run_agent(tmp_path, server(entry=entry), **more)


# @scenario SC-ai-agent-150
def test_the_advice_names_the_setting_that_caps(tmp_path, server):
    """What to raise is what holds the window: the user's own figure when it is the smaller, the server's own else."""
    trace, pane = _too_big_for(tmp_path, server, vllm_entry(4096))
    assert "agent end reason=window" in trace and "the server's context size" in pane, pane
    assert "llama-server -c" not in pane and "AIContextTokens" not in pane, pane


SHORT_ROWS = 22          # a pane of so few rows does not hold what the refused task says


# @scenario SC-ai-agent-150
@pytest.mark.parametrize("letter", ["g", "f"])
def test_the_editor_reads_keys_after_a_task_that_did_not_fit(tmp_path, server, letter):
    """Nothing was sent, so there was no stream to let go of: the keyboard is still the editor's.  He types in his
    file, a click and Alt-A A take him to the pane, and PgUp scrolls it."""
    (tmp_path / ".xwpe-ai.md").write_text("Keep the house style in every file you touch.\n" * 1200)
    env = _env(tmp_path, server(entry=vllm_entry(4096)))
    with WpeSession(str(tmp_path), SEED, env_extra=env, rows=SHORT_ROWS) as s:
        s.key(ALT.AI); s.key(letter, delay=0.5)
        s.key("read the data file"); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "refuse reason=window", POLL_S), _trace(tmp_path)
        s._drain(1.0)
        s.key("Zq", delay=0.5)
        assert "Zq" + SEED.split("\n")[0] in "\n".join(s.display()), "no key is read:\n" + "\n".join(s.display())
        for go in (lambda: click_into_pane(s), lambda: go_to_the_pane(s)):
            go()
            assert " AI " in next(r for r in s.display() if "✕" in r), "not in the pane:\n" + "\n".join(s.display())
            below = read_pane(s)
            s.key("\033[5~", delay=0.5)
            if letter == "g":                      # its text is longer than its window
                assert read_pane(s) != below, "PgUp does not scroll the pane:\n" + "\n".join(s.display())
            s.key("\033[6~", delay=0.5)            # PgDn: at its end again for the next way in
            s.key("\033[17~", delay=0.5)           # F6: on to another window


# @scenario SC-ai-agent-150
def test_the_advice_names_the_users_own_figure_when_it_is_the_smaller(tmp_path, server):
    trace, pane = _too_big_for(tmp_path, server, LLAMA_ENTRY, XWPE_AI_CONTEXT_TOKENS="5200")
    assert "agent end reason=window" in trace and "Raise AIContextTokens" in pane, pane
    assert "llama-server -c" not in pane, pane


# @scenario SC-ai-agent-150
@pytest.mark.parametrize("window", [5200, 5600, 6000, 8192])
def test_a_window_that_leaves_the_task_a_little_room_is_not_refused_before_a_request(tmp_path, server, window):
    """The full answer room is not kept as soon as one token is left for the input: every larger window works."""
    trace, _ = _run_agent(tmp_path, server(entry=_meta_entry(window)))
    assert "agent refuse" not in trace and "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-150
@pytest.mark.parametrize("window", [8192, 9216])
def test_a_cut_answer_is_not_asked_again_for_a_room_that_cannot_grow(tmp_path, server, window):
    """The answer room of a small window is half of what it leaves: asking again "with more room" would give the
    same room and cut the answer again, so the run says it was cut at once."""
    srv = server(entry=_meta_entry(window), replies=[CUT_MARK + "part of a long answer", "DONE after"])
    trace, pane = _run_agent(tmp_path, srv)
    assert len(srv.bodies) == 1, len(srv.bodies)
    assert "retry=none" in trace and "agent end reason=cut" in trace, trace


# @scenario SC-ai-agent-150
def test_a_cut_answer_in_a_large_window_is_asked_again_with_more_room(tmp_path, server):
    """Guard."""
    srv = server(replies=[CUT_MARK + "part of a long answer", "DONE after"])
    trace, _ = _run_agent(tmp_path, srv)
    assert len(srv.bodies) == 2 and "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-150
@pytest.mark.parametrize("window", [2 ** 31 - 1, 2 ** 30 + 1, 2 ** 40])
def test_a_window_too_large_to_be_true_is_no_window(tmp_path, server, window):
    trace, _ = _run_agent(tmp_path, server(entry=_meta_entry(window)))
    assert "says no window" in trace and "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-150
@pytest.mark.parametrize("value", [1, True, 65536.5, 1000, "7", None, [65536]],
                         ids=["one", "true", "fraction", "under-1024", "digit-string", "null", "array"])
def test_a_figure_that_is_no_window_is_no_window(tmp_path, server, value):
    srv = server(entry=_meta_entry(value))
    trace, _ = _run_agent(tmp_path, srv)
    assert "says no window" in trace and "agent end reason=done" in trace, trace
    assert "agent refuse" not in trace, trace


# @scenario SC-ai-agent-150
def test_a_prompt_past_the_window_is_folded_and_sent_again_as_ollamas_is(tmp_path, server):
    """The server's words ("exceeds the available context size") are met as Ollama's are."""
    _data_file(tmp_path)
    reads = ["TOOL read_file data.txt:%d-%d" % (1 + i * SLIDE, (i + 1) * SLIDE) for i in range(SLIDES)]
    srv = server(replies=reads + ["DONE read it"], exceed_over=14000)
    trace, pane = _run_agent(tmp_path, srv)
    assert srv.exceeded, "the stand-in never refused a body: %s" % [len(b) for b in srv.bodies]
    assert "agent exceeded n=1" in trace and "agent fold dropped=" in trace, trace
    assert "agent end reason=done" in trace, trace
