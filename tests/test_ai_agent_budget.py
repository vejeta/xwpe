"""A long task stays inside the model's window: fold, move up, or say no.

A local model forgets the start of a prompt longer than its window and says
nothing.  Before every turn the editor weighs the conversation against the
window less the room for the answer.  Past 80 percent of it the oldest steps
are folded into one ledger message (what was asked, how big the answer was,
which files were written) and the messages composed at launch stay the same
bytes; a task whose launch messages alone do not fit goes to the larger-window
AIModelFallback model, or ends with a line that says what to change.  The
chat's investigation is cut to the same budget and keeps its question.  The
deterministic backend traces each request's size, the start of its question
and its ledger; a loopback Ollama stub records the model each request named.
"""
import json
import os
import re
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from build_config import requires
from wpe_driver import (WpeSession, ALT, WPE_BIN, wait_trace, wait_until, pane_rows,
                        pane_logical_lines)

SEED = "int main(void){return 0;}\n"
POLL_S = 40
WINDOW = 8192
ROOM = 1024
SAFETY = 1024
BYTES_PER_TOKEN = 3
BUDGET = (WINDOW - ROOM - SAFETY) * BYTES_PER_TOKEN      # bytes a request may weigh
READS = 19        # with the write, 20 tool calls: inside the step limit


pytestmark = requires("enable-ai")


def _env(tmp_path, reply, **more):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(more)
    return env


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _wait_trace(s, tmp_path, needle, count=1):
    return wait_trace(s, tmp_path / "ai.trace", needle, POLL_S, count)


def _screen(s):
    return "\n".join(s.display())


def _flat(screen):
    """The screen with every run of blanks and line breaks as one space, so a
    sentence the pane wrapped reads as written."""
    return " ".join(screen.split())


def _agent(s, task):
    s.key(ALT.AI); s.key("g", delay=0.5)
    s.key(task); s.key("\r", delay=0.8)


def _chat(s, question):
    s.key(ALT.AI); s.key("a", delay=0.5)
    s.key(question); s.key("\r", delay=0.8)


# The window of lines one read gives, and how many windows the file has.
SLIDE_LINES = 100
SLIDE_MOST = 64


def _data_file(tmp_path):
    """data.txt: numbered lines; a window of 100 of them reads back as a result of about 6 KB."""
    lines = ["line %03d of the data file, padded out to some length" % i
             for i in range(1, SLIDE_LINES + SLIDE_MOST + 1)]
    (tmp_path / "data.txt").write_text("\n".join(lines) + "\n")


def _slide(i):
    """The read of the window that starts i lines down: it overlaps the one before
    and shows other text, so the run never takes it for a repeat.  (A range past the
    end of a short file gives the same text every time, and asking for it again and
    again is going round.)"""
    return "TOOL read_file data.txt:%d-%d" % (i + 1, i + SLIDE_LINES)


def _bodies(trace):
    """(bytes, msgs, anchors, anchor_hash) of every request the backend saw."""
    return [(int(b), int(m), int(a), h) for b, m, a, h in
            re.findall(r"mock body bytes=(\d+) msgs=(\d+) anchors=(\d+) anchor_hash=([0-9a-f]+)", trace)]


def _long_run_reply():
    """A write first, so the ledger has a file to name, then many reads."""
    turns = ["TOOL write_file out.txt\nhello\n@@END"]
    # Each read shows other lines, so none is a repeat the run skips.
    turns += [_slide(i) for i in range(READS)]
    turns += ["DONE all read"]
    return "@@TURN@@".join(turns)


def _window_env(tmp_path, reply, window=WINDOW, room=ROOM):
    return _env(tmp_path, reply, XWPE_AI_CONTEXT_TOKENS=str(window),
                XWPE_AI_MAX_OUTPUT_TOKENS=str(room))


# @scenario SC-ai-agent-125
def test_a_long_task_keeps_every_request_inside_the_window_budget(tmp_path):
    _data_file(tmp_path)
    env = _window_env(tmp_path, _long_run_reply())
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "read the data file again and again")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
        screen = _screen(s)
    trace = _trace(tmp_path)
    sizes = [b for b, _m, _a, _h in _bodies(trace)]
    assert len(sizes) == READS + 2, trace
    assert max(sizes) <= BUDGET, "a request outgrew the budget %d: %s" % (BUDGET, sizes)
    assert "agent end reason=done" in trace, trace
    assert "agent fold dropped=" in trace, trace
    assert re.search(r"agent fold dropped=\d+ kept=\d+ est_before=\d+ est_after=\d+", trace), trace
    assert "context folded:" in screen, screen
    assert (tmp_path / "out.txt").read_text() == "hello\n", trace


# @scenario SC-ai-agent-125
def test_the_messages_composed_at_launch_are_the_same_bytes_in_every_turn(tmp_path):
    _data_file(tmp_path)
    env = _window_env(tmp_path, _long_run_reply())
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "read the data file again and again")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    trace = _trace(tmp_path)
    assert "agent fold dropped=" in trace, trace
    bodies = _bodies(trace)
    assert len({a for _b, _m, a, _h in bodies}) == 1, bodies
    assert len({h for _b, _m, _a, h in bodies}) == 1, "the launch messages changed: %s" % bodies


# @scenario SC-ai-agent-125
def test_the_newest_result_is_always_sent_and_the_ledger_names_the_written_file(tmp_path):
    _data_file(tmp_path)
    env = _window_env(tmp_path, _long_run_reply())
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "read the data file again and again")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    trace = _trace(tmp_path)
    lasts = re.findall(r"mock request bytes=\d+ last=(.{0,12})", trace)
    assert len(lasts) == READS + 2, trace
    assert all(l.startswith("TOOL RESULT:") for l in lasts[1:]), lasts
    ledgers = re.findall(r"mock ledger=(.*)", trace)
    assert ledgers, "no request carried a ledger:\n" + trace
    assert "Files written so far: out.txt" in ledgers[-1], ledgers[-1]
    assert "read_file data.txt:1-100 -> " in ledgers[-1], ledgers[-1]
    assert "wrote out.txt" in ledgers[-1], ledgers[-1]


# @scenario SC-ai-agent-125
def test_without_a_known_window_nothing_is_folded(tmp_path):
    """The mock backend with no AIContextTokens has no window to keep: the
    run is not folded and no request is held to a budget, even with an
    answer room that would leave a known window no input at all."""
    _data_file(tmp_path)
    reads = [_slide(i) for i in range(8)]   # none a repeat
    reply = "@@TURN@@".join(reads + ["DONE ok"])
    env = _env(tmp_path, reply, XWPE_AI_MAX_OUTPUT_TOKENS="30000")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "read the data file")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    trace = _trace(tmp_path)
    assert "agent end reason=done" in trace, trace
    assert "agent fold" not in trace and "agent refuse" not in trace, trace


# @scenario SC-ai-agent-126
def test_a_task_whose_launch_messages_alone_do_not_fit_is_refused_with_the_way_out(tmp_path):
    env = _window_env(tmp_path, "DONE never asked", window=2048, room=512)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "do something")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
        screen = _screen(s)
    trace = _trace(tmp_path)
    assert "agent refuse reason=window" in trace, trace
    assert "agent end reason=window" in trace, trace
    assert "stream start backend=mock" not in trace, "a request was sent:\n" + trace
    assert "AIContextTokens" in screen and "AIModelFallback" in screen, screen


class _Stub(threading.Thread):
    """A loopback Ollama with a window per model and scripted chat replies.

    windows maps a model to the context length /api/show reports (None: the
    server cannot say, 404; a model not named gets 4096).  A chat body of
    more than exceed_over bytes, or any body from the exceed_from-th request on
    (1 based, 0 never), is answered 400 "input length exceeds context length".
    """

    def __init__(self, replies, windows=None, exceed_over=0, exceed_from=0, special=None, show_delay=None):
        super().__init__(daemon=True)
        special = special or {}
        show_delay = show_delay or {}
        self.models = []
        self.late = threading.Event()                   # never set: a wait on it is a delay of the server's own
        self.sizes = []
        self.bodies = []
        self.exceeded = []
        windows = windows or {}
        outer = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def _send(self, payload):
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(payload)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(payload)

            def do_POST(self):
                ln = int(self.headers.get("Content-Length", 0))
                body = self.rfile.read(ln).decode("utf-8", "replace") if ln else ""
                if self.path.endswith("/api/show"):
                    delay = show_delay.get(json.loads(body).get("model"), 0)
                    if delay:
                        outer.late.wait(delay)          # a server that is slow to describe a model
                    window = windows.get(json.loads(body).get("model"), 4096)
                    if window is None:
                        self.send_response(404)
                        self.send_header("Content-Length", "2")
                        self.send_header("Connection", "close")
                        self.end_headers()
                        self.wfile.write(b"{}")
                        return
                    show = {"model_info": {"general.architecture": "qwen3",
                                           "qwen3.context_length": window}, "parameters": ""}
                    self._send(json.dumps(show).encode())
                    return
                outer.models.append(json.loads(body).get("model"))
                outer.sizes.append(len(body))
                outer.bodies.append(json.loads(body))
                n = len(outer.models)
                kind = special.get(n)
                if (exceed_over and len(body) > exceed_over) or (exceed_from and n >= exceed_from) \
                        or kind == "exceed":
                    outer.exceeded.append(n)
                    err = json.dumps({"error": "the input length exceeds the context length"}).encode()
                    self.send_response(400)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", str(len(err)))
                    self.send_header("Connection", "close")
                    self.end_headers()
                    self.wfile.write(err)
                    return
                text = replies[min(n - 1, len(replies) - 1)]
                if kind == "prose_error":
                    text = "I will keep the context window small here."
                lines = [json.dumps({"message": {"role": "assistant", "content": text},
                                     "done": False}),
                         json.dumps({"done": True,
                                     "done_reason": "length" if kind == "cut" else "stop",
                                     "prompt_eval_count": 10, "eval_count": 10})]
                if kind == "prose_error":
                    lines.insert(1, json.dumps({"error": ""}))
                self._send(("\n".join(lines) + "\n").encode())

            def do_GET(self):
                if self.path.endswith("/api/tags"):
                    self._send(json.dumps({"models": [{"name": "small"}, {"name": "big"}]}).encode())
                else:
                    self._send(b"{}")

        self._srv = ThreadingHTTPServer(("127.0.0.1", 0), H)

    @property
    def url(self):
        return "http://127.0.0.1:%d" % self._srv.server_address[1]

    def run(self):
        self._srv.serve_forever()

    def stop(self):
        self._srv.shutdown()
        self._srv.server_close()


def _seed_xwperc(tmp_path, lines):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _stub_run(tmp_path, fallback, windows=None, show_delay=None):
    """A 4k-window model asked to read 6 KB: its second turn cannot fit."""
    _data_file(tmp_path)
    srv = _Stub(["TOOL read_file data.txt:1-200", "DONE read it"], windows=windows, show_delay=show_delay)
    srv.start()
    if fallback:
        _seed_xwperc(tmp_path, ["AIModelFallback : big"])
    try:
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama", "XWPE_AI_ENDPOINT": srv.url,
               "XWPE_AI_MODEL": "small", "XWPE_AI_POLICY": "auto",
               "XWPE_AI_MAX_OUTPUT_TOKENS": "2048",
               "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "read the data file")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
            disp = s.display()
            screen = "\n".join(pane_logical_lines(pane_rows(disp)))     # the pane's own lines, unwrapped
        return list(srv.models), screen
    finally:
        srv.stop()


# @scenario SC-ai-agent-126
def test_a_task_that_outgrows_a_small_window_moves_to_the_larger_fallback_model(tmp_path):
    models, screen = _stub_run(tmp_path, fallback=True, windows={"small": 4096, "big": 16384})
    trace = _trace(tmp_path)
    assert "agent fallback model=big window=16384" in trace, trace
    assert models == ["small", "big"], models
    assert "using big" in screen and "16k" in screen, screen
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-140
def test_after_a_move_to_the_fallback_the_trace_and_the_gauge_name_its_window(tmp_path):
    """The turn the fallback answers is sized by the fallback's window, so `ctx=` of its trace line (the
    figure the gauge shows beside the tokens used) is 16384 and not the configured model's 4096."""
    _stub_run(tmp_path, fallback=True, windows={"small": 4096, "big": 16384})
    windows = [int(n) for n in re.findall(r"agent turn=\d+ .* ctx=(\d+) ", _trace(tmp_path))]
    assert windows == [4096, 16384], (windows, _trace(tmp_path))


# @scenario SC-ai-agent-185
def test_a_fallback_the_server_does_not_have_does_not_say_the_models_window_is_unknown(tmp_path):
    """The model's own window is known (4096) and the server has no such fallback: the pane's "window not known"
    line is about the model of the task, so it is not said, and the task goes on in the model it started in."""
    models, screen = _stub_run(tmp_path, fallback=True, windows={"small": 4096, "big": None})
    trace = _trace(tmp_path)
    assert "profile model=big unavailable" in trace, trace
    assert "window unknown said" not in trace, trace
    assert "did not tell the window" not in screen, screen


# @scenario SC-ai-agent-182
def test_a_fallback_the_server_is_slow_to_describe_is_still_read_and_moved_to(tmp_path):
    """The server takes about half a second to describe the fallback (twice the wait a prompt gives the model it sends
    to): the fallback is read once at launch and its answer decides, so it gets a longer wait and the task moves."""
    models, screen = _stub_run(tmp_path, fallback=True, windows={"small": 4096, "big": 16384},
                               show_delay={"big": 0.6})
    trace = _trace(tmp_path)
    assert "profile model=big unavailable" not in trace, \
        "the slow server's answer was given up on, and the fallback's window pinned unknown:\n" + trace
    assert "profile model=big window=16384" in trace, trace
    assert "agent fallback model=big window=16384" in trace, trace
    assert models == ["small", "big"], models


# @scenario SC-ai-agent-126
def test_a_fallback_whose_window_the_server_reports_as_small_is_not_moved_to(tmp_path):
    models, screen = _stub_run(tmp_path, fallback=True, windows={"small": 4096, "big": 4096})
    trace = _trace(tmp_path)
    assert models == ["small"], models
    assert "agent fallback" not in trace, trace
    assert "agent end reason=window" in trace, trace
    said = _flat(screen)
    assert "AIModelFallback (big) is set but its window (4k) is no larger" in said, screen
    assert "set AIModelFallback to a model" not in said, screen


# @scenario SC-ai-agent-126
def test_a_fallback_whose_window_nobody_could_read_is_not_trusted(tmp_path):
    """No profile for big (the server answers 404): the default window it would
    get is a guess, so the task is refused after one request."""
    models, screen = _stub_run(tmp_path, fallback=True, windows={"small": 4096, "big": None})
    trace = _trace(tmp_path)
    assert models == ["small"], models
    assert "agent fallback" not in trace, trace
    assert "agent end reason=window" in trace, trace
    said = _flat(screen)
    assert "AIModelFallback (big) is set but the server did not tell its window" in said, screen
    assert "set AIModelFallback to a model" not in said, screen


def _turn_ratios(trace):
    """The bytes-per-token figure (thousandths) each turn's trace line ended with."""
    return [int(n) for n in re.findall(r"agent turn=\d+ .* cpt=(\d+)", trace)]


# @scenario SC-ai-agent-134
def test_the_learned_bytes_per_token_belong_to_one_model(tmp_path):
    """small learns a ratio on turn 1; the task then moves to big, which starts
    from the default and learns its own: it does not inherit small's figure."""
    models, screen = _stub_run(tmp_path, fallback=True, windows={"small": 4096, "big": 16384})
    assert models == ["small", "big"], models
    ratios = _turn_ratios(_trace(tmp_path))
    assert len(ratios) == 2, _trace(tmp_path)
    assert ratios[0] == ratios[1] > 3000, ratios


# @scenario SC-ai-agent-126
def test_a_task_that_outgrows_a_small_window_with_no_fallback_is_refused(tmp_path):
    models, screen = _stub_run(tmp_path, fallback=False)
    trace = _trace(tmp_path)
    assert models == ["small"], models
    assert "agent refuse reason=window" in trace, trace
    assert "agent end reason=window" in trace, trace
    assert "AIContextTokens" in screen and "AIModelFallback" in screen, screen
    assert "set AIModelFallback to a model with a larger window" in _flat(screen), screen


def _chat_investigation_reply():
    """Two questions, each answered after six reads of the data file."""
    reads = ["TOOL read_file data.txt:1-200"] * 6
    return "@@TURN@@".join(reads + ["FIRST ANSWER done"] + reads + ["SECOND ANSWER done"])


# @scenario SC-ai-chat-71
def test_a_chat_investigation_of_many_results_stays_inside_the_budget_and_keeps_its_question(tmp_path):
    _data_file(tmp_path)
    env = _window_env(tmp_path, _chat_investigation_reply())
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _chat(s, "what is in the first lines")
        assert wait_until(s, lambda: "FIRST ANSWER" in _screen(s), tmo=POLL_S,
                          what="the first answer"), _screen(s)
        _chat(s, "and in the last lines")
        assert wait_until(s, lambda: "SECOND ANSWER" in _screen(s), tmo=POLL_S,
                          what="the second answer"), _screen(s)
    trace = _trace(tmp_path)
    sizes = [b for b, _m, _a, _h in _bodies(trace)]
    assert len(sizes) == 14, trace
    assert max(sizes) <= BUDGET, "a request outgrew the budget %d: %s" % (BUDGET, sizes)
    questions = re.findall(r"mock question=(.*)", trace)
    assert questions[:7] == ["what is in the first lines"] * 7, questions
    assert questions[7:] == ["and in the last lines"] * 7, questions


# @scenario SC-ai-agent-125
def test_a_cut_that_raises_the_answer_room_past_the_window_ends_the_run_never_sends_unbounded(tmp_path):
    """Window 8192 and room 4096: the retry after a cut would ask for 8192 of
    answer and leave no input.  The room stays inside the window, and a window
    with no input room left is a refusal, never a budget switched off."""
    _data_file(tmp_path)
    reads = [_slide(i) for i in range(12)]   # none a repeat
    reply = "@@TURN@@".join(reads + ["DONE ok"])
    env = _window_env(tmp_path, reply, room=4096)
    env["XWPE_AI_MOCK_CUT"] = "1"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "read the data file again and again")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    trace = _trace(tmp_path)
    first_budget = (WINDOW - 4096 - SAFETY) * BYTES_PER_TOKEN
    sizes = [b for b, _m, _a, _h in _bodies(trace)]
    assert "agent end reason=window" in trace or max(sizes) <= first_budget, (sizes, trace)
    assert max(sizes) <= first_budget, "a request outgrew the budget %d: %s" % (first_budget, sizes)


def _plan(s, task):
    s.key(ALT.AI); s.key("f", delay=0.5)
    s.key(task); s.key("\r", delay=0.8)


def _plan_run_reply():
    """grep, then proposals that bring no result back, again and again."""
    grep = "TOOL grep line"
    turns = [grep, "PROPOSE a.txt\nA\n@@END", grep, "PROPOSE b.txt\nB\n@@END",
             "PROPOSE c.txt\nC\n@@END", grep, "PROPOSE d.txt\nD\n@@END",
             "PROPOSE e.txt\nE\n@@END", grep, "@@PLAN-DONE ok"]
    return "@@TURN@@".join(turns)


# @scenario SC-ai-agent-125
def test_a_fold_never_pairs_a_call_with_the_wrong_result_in_a_multi_file_edit(tmp_path):
    """A turn that only proposes files brings no result back, so the messages
    do not alternate.  The fold takes a reply with what came back for it, and
    every request that follows goes on with a reply of the model."""
    _data_file(tmp_path)
    env = _window_env(tmp_path, _plan_run_reply(), window=4096, room=512)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _plan(s, "change several files")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    trace = _trace(tmp_path)
    assert "agent fold dropped=" in trace, trace
    roles = re.findall(r"mock body .* first_run_role=(\w+)", trace)
    assert roles and set(roles) <= {"assistant", "none"}, roles
    ledgers = re.findall(r"mock ledger=(.*)", trace)
    assert ledgers, trace
    assert "RESULT " not in ledgers[-1].replace("TOOL RESULT:", ""), ledgers[-1]
    assert "grep line -> " in ledgers[-1], ledgers[-1]


def _exceed_run(tmp_path, replies=None, **stub):
    """A 32k-window Ollama that refuses what the editor thinks fits."""
    _data_file(tmp_path)
    srv = _Stub(replies or [_slide(i) for i in range(5)] + ["DONE read it"],
                windows={"small": 32768}, **stub)
    srv.start()
    try:
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama", "XWPE_AI_ENDPOINT": srv.url,
               "XWPE_AI_MODEL": "small", "XWPE_AI_POLICY": "auto",
               "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "read the data file")
            assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
        return srv
    finally:
        srv.stop()


# @scenario SC-ai-agent-126
def test_a_server_that_says_the_prompt_is_too_long_gets_a_folded_request_once(tmp_path):
    limit = 14000
    srv = _exceed_run(tmp_path, exceed_over=limit)
    trace = _trace(tmp_path)
    assert srv.exceeded, "the stub never refused a body: %s" % srv.sizes
    assert "agent exceeded n=1" in trace, trace
    assert "agent fold dropped=" in trace, trace
    first = srv.exceeded[0]
    assert srv.sizes[first] <= limit, "the resend is not smaller: %s" % srv.sizes
    assert "agent end reason=done" in trace, trace
    # gnu-ok: truncate is a field of the request body here, not the command
    assert srv.bodies[0]["truncate"] is False and srv.bodies[0]["shift"] is False, srv.bodies[0]


# @scenario SC-ai-agent-126
def test_a_server_that_says_it_again_for_the_folded_request_ends_the_run_with_the_window_words(tmp_path):
    srv = _exceed_run(tmp_path, exceed_from=3)
    trace = _trace(tmp_path)
    assert "agent exceeded n=1" in trace and "agent exceeded n=2" in trace, trace
    assert srv.exceeded == [3, 4], srv.exceeded
    assert "agent refuse reason=window" in trace, trace
    assert "agent end reason=window" in trace, trace
    need, have = re.search(r"agent refuse reason=window need=(\d+) have=(\d+)", trace).groups()
    assert int(need) > int(have), "the refusal names no shortfall: " + trace


# @scenario SC-ai-agent-126
def test_the_models_own_words_about_the_context_window_are_not_a_servers_answer(tmp_path):
    """The model streams a sentence naming the context window and the server
    then sends an error event with no message: that is a backend error, not a
    prompt that was too long."""
    srv = _exceed_run(tmp_path, special={2: "prose_error"})
    trace = _trace(tmp_path)
    assert "agent exceeded" not in trace, trace
    assert len(srv.models) == 2, srv.models
    assert "conv error (stopped)" in trace, trace
    assert "agent end reason=error" in trace, trace


# @scenario SC-ai-agent-126
def test_an_answer_between_two_too_long_answers_starts_the_count_again(tmp_path):
    """Too long, folded and asked again, then a cut reply, asked again with
    more room, too long again: the server did answer in between, so this is
    the first such answer again and not the second in a row.  (Only one
    exchange is left to fold, so the run still ends, but on the first answer.)"""
    reads = [_slide(i) for i in range(7)]   # none a repeat
    srv = _exceed_run(tmp_path, replies=reads + ["DONE read it"],
                      special={5: "exceed", 6: "cut", 7: "exceed"})
    trace = _trace(tmp_path)
    assert srv.exceeded == [5, 7], srv.exceeded
    assert "agent cut reason=length retry=1" in trace, trace
    assert trace.count("agent exceeded n=1") == 2, trace
    assert "agent exceeded n=2" not in trace, trace
