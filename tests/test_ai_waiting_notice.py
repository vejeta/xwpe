"""A long wait tells the user what it is waiting for, and what the server says.

A local model may take a long time and be well: it reads a long prompt, it
loads from disk.  The editor does not end the wait by the clock.  While the
first byte is awaited the waiting line says so; after AIStallNotice seconds of
silence (XWPE_AI_STALL_NOTICE=2 here; 15 s before the first byte and 10 s
inside an answer when unset) a wrapped row names the silence, what the server
reports (Ollama's list of loaded models, asked on the loop), and the keys.  A
server found gone ends the request as the transport error it is; a probe that
only timed out does not.  A command-line backend gets "process alive" and no
retry.  Nothing here ends a request by itself.

The loopback server answers the chat after a hold and the list of loaded models
as the row programs it; the deterministic backend stands in for a stream that
stops mid-answer; a stand-in `claude` sleeps.  The bodies of the list are the
documented shape (models[] with name, model, size, size_vram).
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
from wpe_driver import (WpeSession, ALT, WPE_BIN, wait_trace,
                        wait_until)

SEED = "int main(void){return 0;}\n"
POLL_S = 25
NOTICE_S = 2             # the notice time at scale 1; the editor is handed it scaled
HOLD_S = 6               # the chat answers this long after the request (stretched by the scale)
HOLD_LONG_S = 10         # for a row whose probe is held until its own deadline
WIDE = 180               # the notice is one wrapped row; a wide terminal keeps a phrase on one line
FULL_GPU = {"models": [{"name": "m", "model": "m", "size": 4000000000,
                        "size_vram": 4000000000, "digest": "abc",
                        "expires_at": "2026-12-08T10:00:00Z"}]}
OTHER_MODEL = {"models": [{"name": "other:1b", "model": "other:1b", "size": 5, "size_vram": 5}]}
NOTHING_LOADED = {"models": []}


pytestmark = requires("enable-ai")


class _Stub(threading.Thread):
    """A loopback Ollama: the chat answers after a hold, the list of loaded models as programmed.

    ps is the JSON /api/ps answers with (None answers 404); ps_hold keeps that
    answer back until release() or the cap; chat_hold_s holds the chat's first
    byte.  chat_seen is set when a chat request arrived, so a row can act on
    the moment the editor is waiting.  close_listener() stops the server taking
    new connections while a held chat stays open, so the next connect is refused.
    """

    HOLD_CAP_S = 60

    def __init__(self, chat_hold_s, ps=None, ps_hold=False, ps_close=False):
        super().__init__(daemon=True)
        self.chat_seen = threading.Event()
        self._release = threading.Event()
        self.ps_hits = 0
        self.chats = 0
        outer = self
        reply = (json.dumps({"message": {"role": "assistant", "content": "DONE all good"},
                             "done": False}) + "\n" +
                 json.dumps({"model": "m", "message": {"role": "assistant", "content": ""},
                             "done": True, "done_reason": "stop"}) + "\n").encode()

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
                if ln:
                    self.rfile.read(ln)
                if self.path.endswith("/api/show"):
                    self._send(404, b"{}")
                    return
                outer.chats += 1
                outer.chat_seen.set()
                outer._release.wait(chat_hold_s)
                try:
                    self._send(200, reply, "application/x-ndjson")
                except OSError:
                    pass                    # the editor gave the request up

            def do_GET(self):
                if self.path.endswith("/api/ps"):
                    outer.ps_hits += 1
                    if ps_close:
                        self.close_connection = True
                        return                  # accepted, then closed with no answer
                    if ps_hold:
                        outer._release.wait(outer.HOLD_CAP_S)
                    if ps is None:
                        self._send(404, b"{}")
                    else:
                        self._send(200, json.dumps(ps).encode())
                elif self.path.endswith("/api/version"):
                    self._send(200, json.dumps({"version": "0.99.1"}).encode())
                else:
                    self._send(404, b"{}")

        self._srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self._srv.daemon_threads = True
        self._srv.block_on_close = False

    @property
    def url(self):
        return "http://127.0.0.1:%d" % self._srv.server_address[1]

    @property
    def peer(self):
        return "127.0.0.1:%d" % self._srv.server_address[1]

    def run(self):
        self._srv.serve_forever()

    def close_listener(self):
        self._srv.shutdown()
        self._srv.server_close()

    def stop(self):
        self._release.set()
        try:
            self._srv.shutdown()
            self._srv.server_close()
        except OSError:
            pass


def _env(tmp_path, srv, notice=NOTICE_S, **more):
    """The editor's environment; @notice is the seconds of silence before the
    notice at scale 1, handed to the editor scaled like the row's waits."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
           "XWPE_AI_ENDPOINT": srv.url, "XWPE_AI_MODEL": "m",
           "XWPE_AI_POLICY": "auto",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(gui_owner.product_env("XWPE_AI_STALL_NOTICE", notice))
    env.update(more)
    return env


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _seed_xwperc(tmp_path, lines):
    """The options file the editor of a row starts with, @lines in its
    [Programming] section."""
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _screen(s):
    return "\n".join(s.display())


def _agent(s, task):
    s.key(ALT.AI); s.key("g", delay=0.5)
    s.key(task); s.key("\r", delay=0.8)


def _chat(s, question):
    s.key(ALT.AI); s.key("a", delay=0.5)
    s.key(question); s.key("\r", delay=0.8)


def _wait_screen_has(s, needle):
    return wait_until(s, lambda: needle in _screen(s), tmo=POLL_S,
                      what="%r on the screen" % needle)


def _wait_trace(s, tmp_path, needle):
    return wait_trace(s, tmp_path / "ai.trace", needle, POLL_S)


# @scenario SC-ai-runtime-47
def test_a_held_turn_gets_a_notice_that_says_what_the_server_reports(tmp_path):
    """The first byte comes after HOLD_S; the notice comes at 2 s, once the server
    has said its model is loaded at full VRAM; the user types meanwhile; the reply
    arrives and the run goes on to done."""
    srv = _Stub(gui_owner.scaled(HOLD_S), ps=FULL_GPU)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "loaded, 100% GPU"), _screen(s)
            s.key("Z")
            screen = _screen(s)
            s.save()                         # the file still has the keys: the run is not over
            on_disk = s.text()
            # His own save is not the assistant's change: the run changed nothing, so no review waits for him.
            assert _wait_trace(s, tmp_path, "agent end reason=done"), _trace(tmp_path)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert "no answer for" in screen, screen
    assert "Esc cancel" in screen and "Alt-A W keep waiting" in screen, screen
    assert "Alt-A L" not in screen, "turn 1 has nothing to fold: Retry is not offered:\n" + screen
    assert "(Esc cancels)" in screen, "the waiting line is gone while the notice stands:\n" + screen
    assert re.search(r"agent wait notice=1 probe=working silence_s=\d+ expected_s=0", trace), trace
    assert on_disk.startswith("Zint main"), "the editor did not take the key while waiting:\n" + on_disk
    assert srv.chats == 1, "the notice or its probe re-sent the request"
    assert srv.ps_hits >= 1, "the server was never asked what it was doing"


# @scenario SC-ai-runtime-47
def test_the_waiting_line_says_the_model_is_reading_the_prompt(tmp_path):
    """Before the first byte the line names what the editor waits for, with the
    prompt's estimated size; once the notice stands it carries the server's words."""
    srv = _Stub(gui_owner.scaled(HOLD_S), ps=FULL_GPU)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "model reading the prompt (~"), _screen(s)
            assert _wait_screen_has(s, "(Esc cancels)  model reading the prompt (~"), _screen(s)
            assert _wait_screen_has(s, "loaded, 100% GPU"), _screen(s)
            line = [r for r in s.display() if "(Esc cancels)" in r]
    finally:
        srv.stop()
    assert line and "tokens)" in line[-1], line


# @scenario SC-ai-runtime-47
def test_the_notice_at_80_columns_wraps_and_keeps_the_gpu_words_and_esc(tmp_path):
    """In the default 80 columns the notice is wrapped over rows: nothing of it
    is cut, so the server's words and the way out are still there."""
    srv = _Stub(gui_owner.scaled(HOLD_S), ps=FULL_GPU)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert wait_until(s, lambda: ">> " in _screen(s) and "no answer for" in _screen(s),
                              tmo=POLL_S, what="the notice row"), _screen(s)
            assert wait_until(s, lambda: "100% GPU" in _flat(s), tmo=POLL_S,
                              what="the server's words in the wrapped row"), _screen(s)
            flat = _flat(s)
    finally:
        srv.stop()
    assert "m loaded, 100% GPU" in flat and "Esc cancel" in flat, flat


def _flat(s):
    """The screen's rows joined into one line, the window frame's edges and the
    runs of blanks dropped: a wrapped row reads as one."""
    rows = [r.strip("x│ ").strip() for r in s.display()]
    return re.sub(r"\s+", " ", " ".join(rows))


def _held_with(tmp_path, ps, words, hold_s=HOLD_S, ps_hold=False, probe=None):
    """A held turn whose list of loaded models is @ps: the notice names @words and
    nothing ends; the run goes on to done."""
    srv = _Stub(gui_owner.scaled(hold_s), ps=ps, ps_hold=ps_hold)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, words), _screen(s)
            assert _wait_trace(s, tmp_path, "agent end reason=done"), _trace(tmp_path)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert "agent wait notice=1 probe=%s" % probe in trace, trace
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-runtime-48
def test_a_server_holding_another_model_is_named(tmp_path):
    _held_with(tmp_path, OTHER_MODEL, "another model is loaded", probe="busy-other")


# @scenario SC-ai-runtime-48
def test_a_server_with_nothing_loaded_is_loading_the_model(tmp_path):
    _held_with(tmp_path, NOTHING_LOADED, "loading the model", probe="loading")


# @scenario SC-ai-runtime-48
def test_a_probe_that_times_out_says_nothing_and_ends_nothing(tmp_path):
    """The list is held past the probe's 3 s: the notice says the connection is
    open and the server silent, and the request is not ended."""
    _held_with(tmp_path, FULL_GPU, "connection open, server silent", hold_s=HOLD_LONG_S,
               ps_hold=True, probe="unknown")


# @scenario SC-ai-runtime-48
def test_a_server_that_accepts_the_question_and_closes_is_not_called_gone(tmp_path):
    """The list of loaded models is accepted and the connection closed with no
    answer: that says nothing of whether the server still serves the turn.  The
    notice says the server is silent, and the run is not ended."""
    srv = _Stub(gui_owner.scaled(HOLD_S), ps=FULL_GPU, ps_close=True)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "connection open, server silent"), _screen(s)
            assert _wait_trace(s, tmp_path, "agent end reason=done"), _trace(tmp_path)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert "live probe model=m verdict=unknown" in trace, trace
    assert "reason=transport" not in trace and "verdict=gone" not in trace, trace


# @scenario SC-ai-runtime-48
def test_the_probe_asks_the_server_of_the_request_not_the_current_options(tmp_path):
    """Options change the endpoint while the run waits: the question still goes
    to the server that holds the request, and the other server is never asked."""
    held = _Stub(gui_owner.scaled(HOLD_LONG_S * 3), ps=FULL_GPU)
    other = _Stub(1, ps=OTHER_MODEL)
    held.start()
    other.start()
    try:
        env = _env(tmp_path, held, notice=12)
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert wait_until(s, held.chat_seen.is_set, tmo=POLL_S, what="the chat request"), _trace(tmp_path)
            s.key("\033o", delay=0.5); s.key("i", delay=0.8)       # Options > AI
            s.key("\033u", delay=0.5)                              # the endpoint field
            s.key("\033[F", delay=0.3)
            s.key("\x7f" * 40, delay=0.5)
            s.key(other.url, delay=0.5)
            s.key("\r", delay=1.0)                                 # Ok
            assert _wait_screen_has(s, "loaded, 100% GPU"), _screen(s)
        saved = (tmp_path / ".config" / "xwpe" / "xwperc").read_text()
    finally:
        held.stop()
        other.stop()
    assert "AIEndpoint : " + other.url in saved, saved           # the change did land
    assert held.ps_hits >= 1 and other.ps_hits == 0, (held.ps_hits, other.ps_hits)


# @scenario SC-ai-runtime-48
def test_a_server_that_is_gone_ends_the_request_at_once_naming_host_and_port(tmp_path):
    """The server stops taking connections while the chat is held: the probe is
    refused, the request ends as a transport error naming host:port, long before
    the reply or the answer deadline."""
    srv = _Stub(gui_owner.scaled(HOLD_LONG_S * 3), ps=FULL_GPU)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert wait_until(s, srv.chat_seen.is_set, tmo=POLL_S, what="the chat request"), _trace(tmp_path)
            srv.close_listener()
            assert _wait_trace(s, tmp_path, "agent end reason=transport"), _trace(tmp_path)
            screen = _screen(s)
    finally:
        srv.stop()
    trace = _trace(tmp_path)
    assert srv.peer in trace or srv.peer in screen, (srv.peer, trace, screen)
    assert "agent end reason=done" not in trace, trace
    assert "live probe model=m verdict=gone" in trace, trace
    assert "stream failed: no answer from %s" % srv.peer in trace, trace


# @scenario SC-ai-runtime-49
def test_a_stream_that_stops_says_so_ends_nothing_and_esc_cancels(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "first words", "XWPE_AI_MOCK_STALL": "1",
           "XWPE_AI_POLICY": "auto",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           **gui_owner.product_env("XWPE_AI_STALL_NOTICE", NOTICE_S)}
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
        _agent(s, "think for ever")
        assert _wait_screen_has(s, "stream stopped for"), _screen(s)
        s._drain(3 * NOTICE_S + 1)            # three notice periods more: nothing ends by itself
        standing = _screen(s)
        assert "agent end" not in _trace(tmp_path), _trace(tmp_path)
        s.key("\033", delay=1.0)
        cancelled = _screen(s)
    trace = _trace(tmp_path)
    assert "(Esc cancels)" in standing, standing
    assert "agent wait notice=1 probe=unknown" in trace, trace
    assert "[AI] cancelled" in cancelled, cancelled
    assert "(Esc cancels)" not in cancelled, "the waiting line stands after Esc:\n" + cancelled


def _claude_stub(tmp_path, body):
    bindir = tmp_path / "bin"
    bindir.mkdir()
    fake = bindir / "claude"
    fake.write_text("#!/bin/sh\n" + body)
    fake.chmod(0o755)
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli",
            "PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
            "XWPE_AI_CONTAIN_PATH_ALLOW": str(bindir),
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
            **gui_owner.product_env("XWPE_AI_STALL_NOTICE", NOTICE_S)}


def _let_go(fifo):
    """Open the hold's write end once the stand-in waits on its read end, then
    close it: the stand-in's read returns and it answers.  False while nobody
    reads yet (a non-blocking open of a fifo with no reader is refused)."""
    try:
        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return False
    os.close(fd)
    return True


# @scenario SC-ai-runtime-50
def test_a_command_line_backend_at_work_says_its_process_is_alive_and_offers_no_retry(tmp_path):
    fifo = str(tmp_path / "hold")
    os.mkfifo(fifo)
    env = _claude_stub(tmp_path, "read held < %s\n"
                       "echo '{\"type\":\"result\",\"is_error\":false,\"result\":\"ok\"}'\n" % fifo)
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
        _chat(s, "hi")
        assert _wait_screen_has(s, "the claude CLI is working (process alive)"), _screen(s)
        screen = _screen(s)
        assert wait_until(s, lambda: _let_go(fifo), tmo=POLL_S, what="the stand-in reading its hold")
        assert wait_until(s, lambda: "AI: ok" in _screen(s), tmo=POLL_S, what="the reply")
    assert "Esc cancel" in screen and "Alt-A W keep waiting" in screen, screen
    assert "Alt-A L" not in screen and "stream stopped" not in screen, screen
    assert "agent wait notice=1 probe=unknown" in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-50
def test_a_command_line_backend_that_exits_silently_keeps_its_own_ending(tmp_path):
    env = _claude_stub(tmp_path, "exit 0\n")
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
        _chat(s, "hi")
        assert _wait_screen_has(s, "claude-cli produced no output"), _screen(s)
        screen = _screen(s)
    assert "process alive" not in screen and "no answer for" not in screen, screen
    assert "agent wait notice" not in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-runtime-72
def test_a_command_line_backend_that_ends_without_an_answer_names_the_likely_reason(tmp_path):
    env = _claude_stub(tmp_path, "echo \"error: unknown option '--new-word'\" >&2\nexit 1\n")
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
        _chat(s, "hi")
        assert _wait_screen_has(s, "claude-cli produced no output; if it does so every time, its version may"), _screen(s)


# @scenario SC-ai-runtime-74
@pytest.mark.parametrize("body", [
    "printf '{\"type\":\"result\",\"is_error\":false,\"result\":\"half an ans'\nkill -9 $$\n",
    "echo 'Please log in with the login command.'\nexit 1\n"], ids=["half-an-answer", "a-sentence"])
def test_a_command_line_backend_that_wrote_something_is_not_told_as_an_old_version(tmp_path, body):
    env = _claude_stub(tmp_path, body)
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
        _chat(s, "hi")
        assert _wait_screen_has(s, "[claude-cli gave no answer]"), _screen(s)
        screen = _screen(s)
    assert "its version may" not in screen and "half an ans" not in screen, screen


ANSWER_HEAD = '{"type":"result","is_error":false,"result":"GOOD start '
ANSWER_TAIL = 'and end"}'


# @scenario SC-ai-runtime-73
@pytest.mark.parametrize("body", [
    "printf 'warning: old' >&2\nprintf '%s%s\\n' \"$HEAD\" \"$TAIL\"\n",
    "echo 'warning: old' >&2\nprintf '{\"type\":\"result\",\\n\"is_error\":false,\\n\"result\":\"GOOD start and end\"\\n}\\n'\n",
    "printf '%s%s\\n' \"$HEAD\" \"$TAIL\"\necho '{\"level\":\"debug\",\"result\":\"FORGED\"}' >&2\n",
    "printf '%s%s\\n' \"$HEAD\" \"$TAIL\"\necho '{\"level\":\"debug\",\"result\":0}' >&2\n",
    "printf '%s' \"$HEAD\"\nprintf 'INJECTED ' >&2\nprintf '%s\\n' \"$TAIL\"\n"],
    ids=["no-line-end-before", "answer-of-several-lines", "forged-result-behind", "number-behind", "inside"])
def test_the_error_output_of_a_command_line_backend_never_changes_its_answer(tmp_path, body):
    """Edit, Plan and Agent act on this answer: a word written on the error output, wherever it falls, is
    neither the answer nor a part of it."""
    env = _claude_stub(tmp_path, "HEAD='%s'\nTAIL='%s'\n%s" % (ANSWER_HEAD, ANSWER_TAIL, body))
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
        _chat(s, "hi")
        assert _wait_screen_has(s, "AI: GOOD start and end"), _screen(s)
        screen = _screen(s)
    assert "FORGED" not in screen and "INJECTED" not in screen and "warning" not in screen, screen


# @scenario SC-ai-runtime-51
def test_esc_while_the_server_is_being_asked_leaves_nothing_behind(tmp_path):
    """Run under the sanitizer build (WPE_BIN=.../wpe-asan): the list of loaded
    models is held at the server, Esc ends the request, and a second run is clean."""
    srv = _Stub(gui_owner.scaled(HOLD_LONG_S), ps=FULL_GPU, ps_hold=True)
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, "go")
            assert wait_until(s, lambda: srv.ps_hits >= 1, tmo=POLL_S, what="the probe at the server"), _trace(tmp_path)
            s.key("\033", delay=1.0)
            assert _wait_trace(s, tmp_path, "agent wait probe cancelled"), _trace(tmp_path)
            assert "[AI] cancelled" in _screen(s), _screen(s)
            _agent(s, "again")
            assert wait_until(s, lambda: srv.chats >= 2, tmo=POLL_S, what="the second run's request"), _trace(tmp_path)
            s.key("\033", delay=1.0)
            assert s.alive(), "the editor died after the second run"
    finally:
        srv.stop()


# The seconds a notice names as the deadline: 600 is what AIAnswerTimeout
# defaults to, 86400 (a day) is the largest value the editor takes.
DEADLINE_DEFAULT_S = 600
DEADLINE_MAX_S = 86400


def _deadline_named(screen):
    """The seconds the notice names as the deadline, None when it names none.

    The notice wraps, so the number and the key that sets it may sit on
    different rows: each is read on the row it stands on."""
    found = re.search(r"ends at (\d+)s", screen)
    if not found:
        return None
    return int(found.group(1))


# @scenario SC-ai-runtime-47
@pytest.mark.parametrize("value,want", [
    ("99999999", DEADLINE_DEFAULT_S),        # above the largest value taken
    (str(DEADLINE_MAX_S), DEADLINE_MAX_S),   # the largest value taken
    (str(DEADLINE_MAX_S + 1), DEADLINE_DEFAULT_S),
    ("30s", DEADLINE_DEFAULT_S),             # a unit is not whole seconds
    ("-5", DEADLINE_DEFAULT_S),              # a sign is not whole seconds
    ("", DEADLINE_DEFAULT_S),                # an empty value is no value
    ("0", DEADLINE_DEFAULT_S),               # a timeout of 0 is not "wait for ever"
], ids=["above-the-max", "the-max", "max-plus-one", "a-unit", "negative",
        "empty", "zero"])
def test_the_notice_names_the_deadline_the_timeout_value_kept(tmp_path, value, want):
    """AIAnswerTimeout is read as whole seconds up to a day, and a value that
    is not (a unit, a sign, an empty string, a number above the largest) keeps
    the 600 s default.  So the notice names a deadline the request really
    meets, a mistyped key never removes the bound, and a number too big for
    the editor's own arithmetic never becomes one that wraps.  XWPE_AI_TIMEOUT
    for one session goes through the same reader.  The values are the row's own
    text and are not stretched by the wait scale: none of them is a wait."""
    srv = _Stub(gui_owner.scaled(HOLD_LONG_S), ps=FULL_GPU)
    srv.start()
    try:
        _seed_xwperc(tmp_path, [gui_owner.product_option_malformed(
            "AIAnswerTimeout", value)])
        env = _env(tmp_path, srv)
        with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env) as s:
            _agent(s, "go")
            assert _wait_screen_has(s, "(AIAnswerTimeout)"), _screen(s)
            screen = _screen(s)
    finally:
        srv.stop()
    assert "no answer for" in screen, "the deadline stood outside a notice:\n" + screen
    assert "(AIAnswerTimeout)" in screen, "the notice named no key:\n" + screen
    assert _deadline_named(screen) == want, \
        "AIAnswerTimeout=%r named a deadline of %r s, not %d s:\n%s" % (
            value, _deadline_named(screen), want, screen)
