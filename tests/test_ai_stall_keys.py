"""The choices of a long wait: Alt-G W, Alt-G L, AIStallPolicy and AIStallNotice.

A notice tells the user that the model has been silent, and what the server says.  Its keys are two
rows of the Alt-G menu that exist only while the notice stands: Keep waiting (W, always) and Retry with
less context (L, only for an agent or multi-file run whose turn can be folded shorter).  W puts the
notice away for one more notice time; L gives the held turn up and sends it again with the oldest step
folded, bounded by three a run, never a step of the run and never a cancel.  AIStallPolicy chooses for a
run nobody watches: ask (default), wait, retry or cancel; retry never acts on a model that is loading,
and before the first byte only once the editor measured how long a prompt of this size takes.
AIStallNotice sets the notice time in the options file as XWPE_AI_STALL_NOTICE does for a session, read
by the same strict rule: a value with a unit keeps the built-in times.

A loopback Ollama answers the chat as each row's script says (a reply, or a hold before it) and records
the bodies it was sent; its list of loaded models is programmable.  A file of twelve kilobytes is read by
every scripted turn, so a folded step is far larger than the line the fold leaves in its place.
"""
import json
import os
import re
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
import gui_owner
from wpe_driver import WpeSession, ALT, WPE_BIN, wait_trace, wait_until

SEED = "int main(void){return 0;}\n"
POLL_S = 40
UNDER_BUILTIN_NOTICE_HOLD_S = 8   # a hold, unscaled, that ends before the built-in 15 s notice
NOTICE_S = 2             # the notice time at scale 1; the editor is handed it scaled
WIDE = 180
BIG_FILES = 12            # the files the scripted turns read, one each: a repeated call would stop the run
BIG_LINE = "line of a file the agent reads, long enough to weigh something in the prompt\n"
BIG_LINES = 160           # about 12 kB a file
FULL_GPU = {"models": [{"name": "m", "model": "m", "size": 4000000000, "size_vram": 4000000000}]}
NOTHING_LOADED = {"models": []}
# What a finished turn reports: the prompt was read in 120 ms, so the editor learns a speed.
USAGE = {"prompt_eval_count": 1200, "prompt_eval_duration": 120000000, "eval_count": 8,
         "eval_duration": 80000000, "load_duration": 1000000}


def _ai_build():
    try:
        out = subprocess.run(["strings", os.path.abspath(WPE_BIN)],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"autonomous coding agent" in out
    except Exception:
        return False


pytestmark = pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")


class _Script(threading.Thread):
    """A loopback Ollama whose k-th chat answers as script[k] says: (content, hold_s).

    Past the end the last item repeats.  A held request is answered after its hold, or never when the
    editor gave it up first.  bodies keeps every chat body; ps is the JSON /api/ps answers with.
    """

    HOLD_CAP_S = 90

    def __init__(self, script, ps=None, usage=True):
        super().__init__(daemon=True)
        self.bodies = []
        self.ps_hits = 0
        self._release = threading.Event()
        outer = self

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
                if self.path.endswith("/api/show"):
                    self._send(404, b"{}")
                    return
                outer.bodies.append(body)
                content, hold = script[min(len(outer.bodies), len(script)) - 1]
                if hold:
                    outer._release.wait(min(hold, outer.HOLD_CAP_S))
                final = {"model": "m", "message": {"role": "assistant", "content": ""},
                         "done": True, "done_reason": "stop"}
                if usage:
                    final.update(usage if isinstance(usage, dict) else USAGE)
                reply = (json.dumps({"message": {"role": "assistant", "content": content},
                                     "done": False}) + "\n" + json.dumps(final) + "\n").encode()
                try:
                    self._send(200, reply, "application/x-ndjson")
                except OSError:
                    pass                    # the editor gave the request up

            def do_GET(self):
                if self.path.endswith("/api/ps"):
                    outer.ps_hits += 1
                    self._send(200, json.dumps(ps if ps is not None else FULL_GPU).encode())
                else:
                    self._send(404, b"{}")

        self._srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self._srv.daemon_threads = True
        self._srv.block_on_close = False

    @property
    def url(self):
        return "http://127.0.0.1:%d" % self._srv.server_address[1]

    def run(self):
        self._srv.serve_forever()

    def stop(self):
        self._release.set()
        try:
            self._srv.shutdown()
            self._srv.server_close()
        except OSError:
            pass

    def messages(self, k):
        return json.loads(self.bodies[k])["messages"]


def _env(tmp_path, srv, notice=NOTICE_S, **more):
    """The editor's environment.  @notice is the seconds of silence before the
    notice at scale 1 (the editor gets it scaled like the row's waits), or None
    to leave the notice time to the options file."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
           "XWPE_AI_ENDPOINT": srv.url, "XWPE_AI_MODEL": "m",
           "XWPE_AI_POLICY": "auto",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    if notice is not None:
        env.update(gui_owner.product_env("XWPE_AI_STALL_NOTICE", notice))
    env.update(more)
    return env


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _screen(s):
    return "\n".join(s.display())


def _flat(s):
    rows = [r.strip("x│ ").strip() for r in s.display()]
    return re.sub(r"\s+", " ", " ".join(rows))


def _agent(s, task):
    s.key(ALT.AI); s.key("g", delay=0.5)
    s.key(task); s.key("\r", delay=0.8)


def _wait_screen_has(s, needle):
    return wait_until(s, lambda: needle in _flat(s), tmo=POLL_S, what="%r on the screen" % needle)


def _wait_trace(s, tmp_path, needle, count=1):
    return wait_trace(s, tmp_path / "ai.trace", needle, POLL_S, count)


def _seed_big(tmp_path):
    for k in range(BIG_FILES):
        (tmp_path / ("big%d.txt" % k)).write_text("".join("%d %d %s" % (k, i, BIG_LINE) for i in range(BIG_LINES)))


def _read(k):
    """The reply that makes the agent read the k-th file."""
    return "TOOL read_file big%d.txt" % (k % BIG_FILES)


def _seed_xwperc(tmp_path, lines):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l.rstrip("\n") + "\n" for l in lines))


def _held_agent(turns_before, hold_s, rest=None):
    """A script: @turns_before quick turns that read the big file, then one held turn, then @rest."""
    quick = [(_read(k), 0) for k in range(turns_before)]
    held = [(_read(turns_before), gui_owner.scaled(hold_s))]
    return quick + held + (rest or [(_read(k), 0) for k in range(turns_before + 1, BIG_FILES)])


# @scenario SC-ai-runtime-52
def test_the_menu_offers_the_keys_of_a_notice_only_while_it_stands(tmp_path):
    """Before the notice the Alt-G menu has neither row; while it stands, a held fifth turn offers
    both; the notice names both keys; an Edit's notice offers Keep waiting and not Retry."""
    _seed_big(tmp_path)
    srv = _Script(_held_agent(4, 14, [("DONE ok", 0)]))
    srv.start()
    try:
        env = _env(tmp_path, srv, notice=6)
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert wait_until(s, lambda: len(srv.bodies) >= 5, tmo=POLL_S, what="the held turn")
            s.key(ALT.AI, delay=0.6)
            before = _screen(s)
            s.key("\x1b", delay=0.5)
            assert _wait_screen_has(s, "Alt-G W keep waiting"), _screen(s)
            assert "Alt-G L retry with less context" in _flat(s), _flat(s)
            s.key(ALT.AI, delay=0.6)
            during = _screen(s)
            s.key("\x1b", delay=0.5)
    finally:
        srv.stop()
    assert "Ask (chat)" in before and "Keep waiting" not in before and "Retry with less" not in before, before
    assert "Keep waiting" in during and "Retry with less context" in during, during


# @scenario SC-ai-runtime-52
def test_an_edits_notice_offers_keep_waiting_and_no_retry(tmp_path):
    srv = _Script([("DONE ok", gui_owner.scaled(8))])
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            s.key(ALT.AI); s.key("e", delay=0.8)
            s.key("rename it"); s.key("\r", delay=0.8)
            assert _wait_screen_has(s, "Alt-G W keep waiting"), _screen(s)
            notice = _flat(s)
            s.key(ALT.AI, delay=0.6)
            menu = _screen(s)
            s.key("\x1b", delay=0.5)
    finally:
        srv.stop()
    assert "Alt-G L" not in notice, notice
    assert "Keep waiting" in menu and "Retry with less context" not in menu, menu


# @scenario SC-ai-runtime-55
def test_policy_wait_keeps_waiting_at_the_turn_and_the_run_ends_when_the_answer_comes(tmp_path):
    srv = _Script([("DONE ok", gui_owner.scaled(9))])
    srv.start()
    try:
        env = _env(tmp_path, srv, XWPE_AI_STALL_NOTICE="3", XWPE_AI_STALL_POLICY="wait")
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent wait keep=1 by=policy"), _trace(tmp_path)
            assert _wait_trace(s, tmp_path, "agent end reason=done"), _trace(tmp_path)
    finally:
        srv.stop()
    assert len(srv.bodies) == 1, "keeping waiting sent the request again"
    _assert_each_policy_act_ran_at_the_turn(_trace(tmp_path), "keep", r"agent wait keep=\d+ ")


# @scenario SC-ai-runtime-53
def test_alt_g_w_keeps_waiting_and_the_next_notice_comes_one_notice_time_later(tmp_path):
    srv = _Script([("DONE ok", gui_owner.scaled(9))])
    srv.start()
    try:
        env = _env(tmp_path, srv, notice=3)
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent wait notice=1"), _trace(tmp_path)
            s.key(ALT.AI); s.key("w", delay=0.8)
            assert _wait_trace(s, tmp_path, "agent wait keep=1 by=key"), _trace(tmp_path)
            assert _wait_trace(s, tmp_path, "agent wait notice=2"), _trace(tmp_path)
            assert _wait_trace(s, tmp_path, "agent end reason=done"), _trace(tmp_path)
    finally:
        srv.stop()
    assert len(srv.bodies) == 1, "keeping waiting sent the request again"
    first, second = [int(n) for n in re.findall(r"agent wait notice=\d+ probe=\w+ silence_s=(\d+)", _trace(tmp_path))[:2]]
    notice = int(gui_owner.product_duration("XWPE_AI_STALL_NOTICE", 3))   # what the editor was handed
    assert second >= first + notice, "the second notice came %d s into the silence, not one notice time after the key: %d" % (second, first)


# @scenario SC-ai-runtime-53
def test_the_notice_key_in_the_options_file_is_read_strictly(tmp_path):
    """AIStallNotice : 2 brings the notice at two seconds; AIStallNotice : 1m keeps the built-in
    15 s, so a row held for eight seconds has no notice."""
    srv = _Script([("DONE ok", gui_owner.scaled(8))])
    srv.start()
    try:
        _seed_xwperc(tmp_path, [gui_owner.product_option_line("AIStallNotice", 2)])
        env = _env(tmp_path, srv, notice=None)
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent wait notice=1"), _trace(tmp_path)
            assert _wait_trace(s, tmp_path, "agent end reason=done"), _trace(tmp_path)
    finally:
        srv.stop()
    # The built-in 15 s is a product constant the scale cannot stretch, so the
    # stand-in holds a fixed time under it; the row's own waits are scaled.
    srv = _Script([("DONE ok", UNDER_BUILTIN_NOTICE_HOLD_S)])
    srv.start()
    other = tmp_path / "unit"
    other.mkdir()
    try:
        _seed_xwperc(other, [gui_owner.product_option_malformed("AIStallNotice", "1m")])
        env = _env(other, srv, notice=None)
        with WpeSession(str(other), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, other, "agent end reason=done"), _trace(other)
    finally:
        srv.stop()
    assert "agent wait notice" not in _trace(other), _trace(other)


# @scenario SC-ai-runtime-54
def test_two_alt_g_l_typed_ahead_spend_one_retry(tmp_path):
    """The notice is over once the turn is sent again: the second Alt-G L, already in the input, finds
    no notice and no row to act on."""
    _seed_big(tmp_path)
    srv = _Script(_held_agent(3, 12))
    srv.start()
    try:
        env = _env(tmp_path, srv, XWPE_AI_AGENT_MAX_STEPS="5")
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "Alt-G L retry with less context"), _screen(s)
            s.key(ALT.AI + "l" + ALT.AI + "l", delay=0.8)
            s.key("\x1b", delay=0.5)            # a letter the menu has no row for opens the menu: close it
            assert _wait_trace(s, tmp_path, "agent end reason=step-limit"), _trace(tmp_path)
    finally:
        srv.stop()
    assert len(re.findall(r"agent stall retry=", _trace(tmp_path))) == 1, _trace(tmp_path)


# @scenario SC-ai-runtime-54
def test_a_fold_that_frees_nothing_withdraws_retry_from_the_next_notice(tmp_path):
    """Exchanges as small as the line a fold leaves in their place: the first retry shrinks nothing, so
    the notice of the turn sent again does not offer Alt-G L again."""
    quick = [("TOOL glob %s" % name, 0) for name in "xyz"]
    srv = _Script(quick + [("TOOL glob w", gui_owner.scaled(14))], usage=False)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "Alt-G L retry with less context"), _screen(s)
            s.key(ALT.AI); s.key("l", delay=0.8)
            assert _wait_trace(s, tmp_path, "agent wait notice=1", count=2), _trace(tmp_path)
            flat = _flat(s)
    finally:
        srv.stop()
    m = re.search(r"agent stall retry=1 est_before=(\d+) est_after=(\d+)", _trace(tmp_path))
    assert m and int(m.group(2)) >= int(m.group(1)), "the fold shrank the request, so the premise fails: %s" % _trace(tmp_path)
    assert flat.count("Alt-G L retry with less context") == 1, "the second notice offered Alt-G L again:\n" + flat


# @scenario SC-ai-runtime-46
def test_a_warm_cached_turn_keeps_the_expected_time_right(tmp_path):
    """The server read 600 tokens of a request of ten thousand in 0.6 s, the rest being cached.  The speed
    is the request over that time, so the next request is expected in about a second; counting the 600
    evaluated tokens as the request would expect it in ten."""
    _seed_big(tmp_path)
    warm = dict(USAGE, prompt_eval_count=600, prompt_eval_duration=600000000)
    srv = _Script(_held_agent(3, 8), usage=warm)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent wait notice=1"), _trace(tmp_path)
    finally:
        srv.stop()
    m = re.search(r"agent wait notice=1 probe=\w+ silence_s=\d+ expected_s=(\d+)", _trace(tmp_path))
    assert m and 0 < int(m.group(1)) <= 3, _trace(tmp_path)


# @scenario SC-ai-runtime-54
def test_alt_g_l_sends_a_shorter_body_with_the_anchors_and_no_new_step(tmp_path):
    """Turn 4 of an agent run is held; Alt-G L sends it again with the oldest step folded: fewer
    messages, the system message and the goal byte for byte, the trace and the pane line with both
    sizes, and the step limit still comes after the same number of tool calls."""
    _seed_big(tmp_path)
    srv = _Script(_held_agent(3, 12))
    srv.start()
    try:
        env = _env(tmp_path, srv, XWPE_AI_AGENT_MAX_STEPS="5")
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "Alt-G L retry with less context"), _screen(s)
            s.key(ALT.AI); s.key("l", delay=0.8)
            assert _wait_trace(s, tmp_path, "agent end reason=step-limit"), _trace(tmp_path)
            assert _wait_screen_has(s, "retrying with a shorter context ("), _screen(s)
            flat = _flat(s)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert re.search(r"agent stall retry=1 est_before=\d+ est_after=\d+ by=key", trace), trace
    first, held, again = srv.messages(0), srv.messages(3), srv.messages(4)
    assert len(again) < len(held), (len(again), len(held))
    assert again[0] == first[0] and again[1] == first[1], "the system message and the goal changed"
    assert len(re.findall(r"agent tool=", trace)) == 5, trace
    assert "->" in flat and "tokens)" in flat, flat


# @scenario SC-ai-runtime-55
def test_policy_retry_sends_the_held_turn_again_three_times_and_then_stops_the_run(tmp_path):
    _seed_big(tmp_path)
    srv = _Script(_held_agent(4, 60, [(_read(5), gui_owner.scaled(60))]))
    srv.start()
    try:
        env = _env(tmp_path, srv, XWPE_AI_STALL_POLICY="retry")
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent end reason=stall"), _trace(tmp_path)
            assert _wait_screen_has(s, "AIStallPolicy"), _screen(s)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert len(re.findall(r"agent stall retry=\d+ ", trace)) == 3, trace
    assert "agent stall retry=3 " in trace and "by=policy" in trace, trace
    _assert_each_policy_act_ran_at_the_turn(trace, "retry", r"agent stall retry=\d+ ")


def _assert_each_policy_act_ran_at_the_turn(trace, kind, act_pattern):
    """The heartbeat only asks: every act the policy took is preceded by the line the key loop's turn
    writes, one for one.  An act taken inside the heartbeat's timer has no such line before it."""
    marks = "agent policy at turn %s" % kind
    seq = [("turn" if marks in ln else "act") for ln in trace.splitlines()
           if marks in ln or re.search(act_pattern + r".*by=policy", ln)]
    assert seq and len(seq) % 2 == 0 and seq == ["turn", "act"] * (len(seq) // 2), (seq, trace)


# @scenario SC-ai-runtime-55
def test_policy_retry_does_not_retry_a_model_that_is_loading(tmp_path):
    _seed_big(tmp_path)
    srv = _Script(_held_agent(4, 60, [(_read(5), gui_owner.scaled(60))]), ps=NOTHING_LOADED)
    srv.start()
    try:
        env = _env(tmp_path, srv, XWPE_AI_STALL_POLICY="retry")
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent wait notice=1 probe=loading"), _trace(tmp_path)
            assert _wait_trace(s, tmp_path, "agent wait keep=2 by=policy"), _trace(tmp_path)
            s.key("\x1b", delay=0.8)
            assert _wait_trace(s, tmp_path, "agent end reason=cancelled"), _trace(tmp_path)
    finally:
        srv.stop()
    assert "agent stall retry" not in _trace(tmp_path), _trace(tmp_path)
    _assert_each_policy_act_ran_at_the_turn(_trace(tmp_path), "keep", r"agent wait keep=\d+ ")


# @scenario SC-ai-runtime-55
def test_policy_retry_waits_when_nothing_is_measured_and_no_byte_has_come(tmp_path):
    """The server reports no prompt time, so no speed is learned: at the fourth turn, held before its
    first byte, a retry would be open (three steps to fold) but the editor has no expectation to have passed."""
    _seed_big(tmp_path)
    srv = _Script(_held_agent(3, 60, [(_read(4), gui_owner.scaled(60))]), usage=False)
    srv.start()
    try:
        env = _env(tmp_path, srv, XWPE_AI_STALL_POLICY="retry")
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "retry with less context"), _screen(s)
            assert _wait_trace(s, tmp_path, "agent wait keep=2 by=policy"), _trace(tmp_path)
            s.key("\x1b", delay=0.8)
            assert _wait_trace(s, tmp_path, "agent end reason=cancelled"), _trace(tmp_path)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert "agent stall retry" not in trace and "reason=stall" not in trace, trace
    assert len(srv.bodies) == 4, "the held turn was sent again"


# @scenario SC-ai-runtime-55
def test_policy_cancel_ends_at_the_first_notice_naming_the_key(tmp_path):
    srv = _Script([("DONE ok", gui_owner.scaled(60))])
    srv.start()
    try:
        env = _env(tmp_path, srv, XWPE_AI_STALL_POLICY="cancel")
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent end reason=stall"), _trace(tmp_path)
            assert _wait_screen_has(s, "cancelled by AIStallPolicy"), _screen(s)
    finally:
        srv.stop()


# @scenario SC-ai-runtime-55
def test_policy_in_the_options_file_and_a_mistyped_value_is_ask(tmp_path):
    srv = _Script([("DONE ok", gui_owner.scaled(7))])
    srv.start()
    try:
        _seed_xwperc(tmp_path, ["AIStallPolicy : cancel"])
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert _wait_trace(s, tmp_path, "agent end reason=stall"), _trace(tmp_path)
    finally:
        srv.stop()
    other = tmp_path / "typo"
    other.mkdir()
    srv = _Script([("DONE ok", gui_owner.scaled(7))])
    srv.start()
    try:
        env = _env(other, srv, XWPE_AI_STALL_POLICY="cancle")
        with WpeSession(str(other), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_trace(s, other, "agent end reason=done"), _trace(other)
    finally:
        srv.stop()
    assert "reason=stall" not in _trace(other), _trace(other)
