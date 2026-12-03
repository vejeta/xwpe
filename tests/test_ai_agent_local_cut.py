"""A reply the output limit cut is never acted on; a stream that goes silent ends.

A local model asked for a long file stops at the output limit, and the half of
the file it produced looks like a whole reply.  The editor reads the stop
reason: a cut reply is not applied and not kept in the conversation; the run
asks again once with more room (at most twice a turn, three times a run) and
says so, and after that says the task is too large for the window.  An Edit
whose reply was cut changes nothing.  A server that sends a first byte and then
nothing ends the request after AIStallLimit seconds, naming the key, while
the editor keeps taking keys.  The deterministic backend scripts both:
XWPE_AI_MOCK_CUT lists the turns that stop at the limit, XWPE_AI_MOCK_STALL the
turns that go silent after their first line.
"""
import os
import re
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
import gui_owner
from wpe_driver import WpeSession, ALT, WPE_BIN, wait_until

SEED = "int main(void){return 0;}\n"
POLL_S = 25
STALL_S = 2
FIRST_ROOM = 4096
SECOND_ROOM = 8192


def _ai_build():
    try:
        out = subprocess.run(["strings", os.path.abspath(WPE_BIN)],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"autonomous coding agent" in out
    except Exception:
        return False


pytestmark = pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")


def _env(tmp_path, reply, **more):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(more)
    return env


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _wait_trace(s, tmp_path, needle):
    return wait_until(s, lambda: needle in _trace(tmp_path), tmo=POLL_S,
                      what="%r in the trace" % needle)


def _screen(s):
    return "\n".join(s.display())


def _agent(s, task):
    s.key(ALT.AI); s.key("g", delay=0.5)
    s.key(task); s.key("\r", delay=0.8)


def _predicts(trace):
    return [int(n) for n in re.findall(r"mock options num_ctx=\d+ num_predict=(\d+)", trace)]


# @scenario SC-ai-runtime-36
def test_cut_reply_is_not_acted_on_and_is_asked_again_with_more_room(tmp_path):
    reply = "TOOL write_file cut_out.txt\nhalf a file\n@@END@@TURN@@DONE whole answer"
    env = _env(tmp_path, reply, XWPE_AI_MOCK_CUT="1")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "write the file")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
        screen = _screen(s)
    trace = _trace(tmp_path)
    assert "agent cut reason=length retry=1" in trace, trace
    assert _predicts(trace)[:2] == [FIRST_ROOM, SECOND_ROOM], trace
    assert not (tmp_path / "cut_out.txt").exists(), "the cut reply was acted on:\n" + trace
    assert "agent tool=write_file" not in trace, trace
    assert "agent end reason=done" in trace, trace
    assert "the reply was cut" in screen, screen


# @scenario SC-ai-runtime-36
def test_a_reply_cut_again_and_again_ends_the_run_with_the_task_too_large(tmp_path):
    env = _env(tmp_path, "TOOL write_file big.txt\nstill going", XWPE_AI_MOCK_CUT="1,2,3,4,5,6")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "write the big file")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
        screen = _screen(s)
    trace = _trace(tmp_path)
    assert "agent cut reason=length retry=2" in trace, trace
    assert "retry=3" not in trace, trace
    assert "agent end reason=cut" in trace, trace
    assert "the reply was cut again" in screen, screen
    assert not (tmp_path / "big.txt").exists(), trace


# @scenario SC-ai-runtime-36
def test_with_little_room_a_turn_asks_twice_and_then_ends(tmp_path):
    """From 1024 tokens the room doubles, 1024 -> 2048 -> 4096: a turn asks
    again twice, and the third cut ends the run."""
    env = _env(tmp_path, "TOOL write_file big.txt\nstill going",
               XWPE_AI_MOCK_CUT="1,2,3,4,5,6", XWPE_AI_MAX_OUTPUT_TOKENS="1024")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "write the big file")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    trace = _trace(tmp_path)
    assert "agent cut reason=length retry=2" in trace, trace
    assert "retry=3" not in trace, trace
    assert "agent end reason=cut" in trace, trace
    assert _predicts(trace)[:3] == [1024, 2048, 4096], trace


# @scenario SC-ai-runtime-36
def test_with_little_room_a_run_asks_again_three_times_in_all(tmp_path):
    """Each turn is cut once and answered at the doubled room; the room stays
    raised, and the fourth cut of the run ends it although no turn was cut
    twice in a row."""
    reply = "@@TURN@@".join(["TOOL list_dir ."] * 7 + ["DONE fine"])
    env = _env(tmp_path, reply, XWPE_AI_MOCK_CUT="1,3,5,7",
               XWPE_AI_MAX_OUTPUT_TOKENS="1024")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "list the directory")
        assert _wait_trace(s, tmp_path, "agent end reason="), _trace(tmp_path)
    trace = _trace(tmp_path)
    asked = re.findall(r"agent cut reason=length retry=\d+ num_predict", trace)
    assert len(asked) == 3, trace
    assert "agent end reason=cut" in trace, trace


# @scenario SC-ai-runtime-36
def test_a_completion_whose_reply_was_cut_inserts_nothing(tmp_path):
    env = _env(tmp_path, "return 1;", XWPE_AI_MOCK_CUT="1")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("c", delay=0.8)
        assert wait_until(s, lambda: "[AI complete] the reply was cut" in _screen(s),
                          tmo=POLL_S, what="the cut line"), _screen(s)
        s._drain(0.5)
        screen = _screen(s)
    trace = _trace(tmp_path)
    assert "return 1;" not in screen, screen
    assert "return 0;" in screen, screen
    assert "(not applied)" in trace, trace


# @scenario SC-ai-runtime-36
def test_an_edit_whose_reply_was_cut_changes_nothing(tmp_path):
    env = _env(tmp_path, "int main(void){\n  return 1;\n", XWPE_AI_MOCK_CUT="1")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("e"); s._drain(0.4)
        s.key("return one"); s.key("\r", delay=0.8)
        assert _wait_trace(s, tmp_path, "edit cut"), _trace(tmp_path)
        s._drain(0.5)
        screen = _screen(s)
    trace = _trace(tmp_path)
    assert "edit review" not in trace and "edit applied" not in trace, trace
    assert "the reply was cut" in screen, screen
    assert "return 0;" in screen, screen


def _seed_xwperc(tmp_path, lines):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _stall_seconds():
    """STALL_S stretched by the wait scale, in whole seconds, as text.

    AIStallLimit is a limit, not a *_TIMEOUT name, so gui_owner's duration
    helpers do not know it; the stretch is the same."""
    return str(int(-(-gui_owner.scaled(STALL_S) // 1)))


# @scenario SC-ai-runtime-37
def test_a_stream_that_goes_silent_ends_naming_the_key_and_the_editor_stays_live(tmp_path):
    env = _env(tmp_path, "first words", XWPE_AI_MOCK_STALL="1",
               XWPE_AI_STALL_LIMIT=_stall_seconds())
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "think for ever")
        assert _wait_trace(s, tmp_path, "stream start backend=mock"), _trace(tmp_path)
        s.key("Z")
        assert wait_until(s, lambda: "StallLimit)" in _screen(s), tmo=POLL_S,
                          what="the stall line on the screen"), _screen(s)
        s._drain(0.5)
        screen = _screen(s)
    trace = _trace(tmp_path)
    named = _stall_seconds()
    assert ("stream stalled: no bytes from mock for %s s (AIStallLimit)" % named) in trace, trace
    assert "Zint main" in screen, "the editor did not take the key while waiting:\n" + screen
    assert "agent end reason=stall" in trace, trace


# @scenario SC-ai-runtime-37
def test_the_key_in_the_options_file_sets_the_same_bound(tmp_path):
    _seed_xwperc(tmp_path, ["AIStallLimit : " + _stall_seconds()])
    env = _env(tmp_path, "first words", XWPE_AI_MOCK_STALL="1")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "think for ever")
        assert wait_until(s, lambda: "StallLimit)" in _screen(s), tmo=POLL_S,
                          what="the stall line on the screen"), _screen(s)


# @scenario SC-ai-runtime-37
def test_no_bound_is_set_by_default_so_a_slow_model_is_never_ended(tmp_path):
    env = _env(tmp_path, "first words", XWPE_AI_MOCK_STALL="1")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "think for ever")
        assert _wait_trace(s, tmp_path, "stream start backend=mock"), _trace(tmp_path)
        s._drain(gui_owner.scaled(STALL_S + 3))
        screen = _screen(s)
    assert "StallLimit)" not in screen, screen
    assert "agent end" not in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-37
def test_a_limit_with_a_unit_is_not_read_as_seconds_so_it_ends_nothing(tmp_path):
    """"1m" once meant one second; a value that is not all digits keeps the
    default, which never ends a reply."""
    env = _env(tmp_path, "first words", XWPE_AI_MOCK_STALL="1", XWPE_AI_STALL_LIMIT="1m")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _agent(s, "think for ever")
        assert _wait_trace(s, tmp_path, "stream start backend=mock"), _trace(tmp_path)
        s._drain(gui_owner.scaled(STALL_S + 3))
        screen = _screen(s)
    assert "StallLimit)" not in screen, screen
    assert "agent end" not in _trace(tmp_path), _trace(tmp_path)


class _Silent(threading.Thread):
    """A loopback Ollama that sends one line of a reply and then nothing."""

    def __init__(self):
        super().__init__(daemon=True)
        release = threading.Event()
        self.release = release

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                self.send_response(404)
                self.send_header("Content-Length", "2")
                self.end_headers()
                self.wfile.write(b"{}")

            def do_POST(self):
                ln = int(self.headers.get("Content-Length", 0))
                self.rfile.read(ln)
                if self.path.endswith("/api/show"):
                    self.send_response(404)
                    self.send_header("Content-Length", "2")
                    self.end_headers()
                    self.wfile.write(b"{}")
                    return
                self.send_response(200)
                self.send_header("Content-Type", "application/x-ndjson")
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(b'{"message":{"role":"assistant","content":"hm"},"done":false}\n')
                self.wfile.flush()
                release.wait()

        self._srv = ThreadingHTTPServer(("127.0.0.1", 0), H)

    @property
    def url(self):
        return "http://127.0.0.1:%d" % self._srv.server_address[1]

    def run(self):
        self._srv.serve_forever()

    def stop(self):
        self.release.set()
        self._srv.shutdown()
        self._srv.server_close()


# @scenario SC-ai-runtime-37
def test_a_real_server_that_stops_mid_reply_is_named_by_host_and_port(tmp_path):
    srv = _Silent()
    srv.start()
    try:
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
               "XWPE_AI_ENDPOINT": srv.url, "XWPE_AI_MODEL": "m",
               "XWPE_AI_POLICY": "auto",
               "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
               "XWPE_AI_STALL_LIMIT": _stall_seconds()}
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _agent(s, "think for ever")
            assert wait_until(s, lambda: "StallLimit)" in _screen(s), tmo=POLL_S,
                              what="the stall line on the screen"), _screen(s)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    named = _stall_seconds()
    assert re.search(r"stream stalled: no bytes from 127\.0\.0\.1:\d+ for %s s "
                     r"\(AIStallLimit\)" % named, trace), trace
