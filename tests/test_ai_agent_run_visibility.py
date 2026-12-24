"""A tool run is named and bounded, every denial is visible, a cut result says so.

While the agent runs a command or a web tool the editor reads no keys, so the
pane must say what is happening: its last line reads "[agent] running <tool>
... (result follows)" from before the run starts until the result lands.  A
command that never ends used to hang the editor with Esc unread; it is now
ended after AIToolTimeout seconds (default 600, here 2 through a seeded xwperc),
the model is told "TOOL ERROR: timed out after N s", the pane says so, no child
of the run is left behind and the next key reaches the editor.

A denied command, web tool or write used to answer the model "(denied by user)"
and show the user nothing; the pane now reads "[agent] denied: <tool> <arg>"
and the trace records the denial.

A command result or a file over 6000 bytes used to be cut silently, so the
model took the first 6000 bytes for the whole; the result now ends with a line
naming the cut and the size, so it knows to ask for less.

The mock backend cannot show what was fed back to the model, so the tests that
assert on the TOOL RESULT stand up a capturing OpenAI-compatible server and
read the second request's body, as the tool-safety tests do.
"""
import glob
import json
import os

import tool_result
import re
import stat
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest
from build_config import requires
import gui_owner
import procinfo
from wpe_driver import (WpeSession, ALT, WPE_BIN, pane_rows_if_drawn,
                        pane_logical_lines, pane_text_with_history,
                        wait_screen, wait_until)

import subprocess

SEED = "int main(void){return 0;}\n"
ESC = "\033"
TYPED_AFTER = "Z9"

TOOL_TIMEOUT_S = 2
RUNNING_LINE = "[agent] running run_command ... (result follows)"
# What the editor tells the model and the pane: the limit it was handed, which
# the owner stretches by the wait scale.
TOOL_LIMIT_S = gui_owner.product_option_seconds("AIToolTimeout", TOOL_TIMEOUT_S)
TIMEOUT_RESULT = "TOOL ERROR: timed out after %d s" % TOOL_LIMIT_S
TIMEOUT_PANE = "timed out after %d s" % TOOL_LIMIT_S
CUT_NOTE = "(output cut at 6000 bytes)"
RESULT_MAX = 6000
OVERSIZE = 7000
HEAD_BYTES = 4000
TAIL_BYTES = 2000
KEPT_FILE_MODE = 0o600
STATE_DIR_NAME = "run-state"
BIG_FILE_LINES = 500
WINDOW_LINES = 200
WIDE_LINE_BYTES = 40000

# Waits are bounded inside the test (the virtual environment carries no pytest
# timeout plugin): on an unfixed tree a hung command never shows these lines
# and the polls below simply run out, so the test fails instead of hanging.
RUNNING_POLL_S = 1.5
TIMEOUT_POLL_S = 12
TURN_POLL_S = 15


pytestmark = requires("enable-ai")


def _env(tmp_path, reply, policy):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": policy,
        # What a denial looks like on screen is the subject here, so the web
        # switch is answered: unanswered counts as off for an agent task, and
        # the refusal line would stand in for the denial box.
        "XWPE_AI_WEB": "1",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
    }


def _trace(tmp_path):
    trace = tmp_path / "ai.trace"
    return trace.read_text() if trace.exists() else ""


def _screen(s):
    return "\n".join(s.display(drain=0.2))


def _seen_within(s, needle, timeout):
    """Read the editor until `needle` shows or `timeout` seconds pass."""
    return wait_screen(s, needle, timeout)


def _pane_seen_within(s, needle, timeout):
    """Read the editor until the pane holds `needle` in one of its logical
    lines or `timeout` seconds pass.  The end-of-run review opens Messages
    beside the pane and halves it, so a line that was one row a moment ago
    may be two rows by the time it is read; the lines are joined back
    first."""
    def pane_holds_needle():
        rows = pane_rows_if_drawn(s.display(drain=0))
        if rows is None:
            return False
        return needle in "\n".join(pane_logical_lines(rows))
    return wait_until(s, pane_holds_needle, timeout,
                      what="%r in the AI pane" % needle)


def _seed_xwperc(tmp_path, lines):
    """Write a [Programming] section into the test HOME's xwperc.  The driver
    sets HOME to the workdir, so this is the configuration the editor reads."""
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _traced_tool_pid(trace_path):
    """The pid of the first command the editor's trace says it started."""
    starts = gui_owner.tool_starts(trace_path)
    return next((s.pid for s in starts if s.pid is not None), None)


# @scenario SC-ai-agent-40
def test_agent_slow_command_shows_running_line_and_times_out(tmp_path):
    _seed_xwperc(tmp_path, [gui_owner.product_option_line("AIToolTimeout", TOOL_TIMEOUT_S).strip()])
    reply = "TOOL run_command sleep 30@@TURN@@DONE gave up waiting"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, "auto")) as s:
        s.key(ALT.AI); s.key("g")
        s.key("wait for it"); s.key("\r", delay=0.3)
        running = _pane_seen_within(s, RUNNING_LINE, RUNNING_POLL_S)
        timed_out = _pane_seen_within(s, TIMEOUT_PANE, TIMEOUT_POLL_S)
        s._drain(1.0)
        txt = _trace(tmp_path)
        pid = _traced_tool_pid(tmp_path / "ai.trace")
        command_ended = procinfo.all_ended([pid]) if pid else None
        s.key(ESC, delay=0.8)                 # leave the pane, back to the file
        s.key(TYPED_AFTER, delay=0.4)
        screen_after = _screen(s)
        s.save()
        on_disk = s.text()

    assert running, "the pane never said the command was running"
    assert timed_out, "the pane never said the command timed out:\n" + screen_after
    assert "Command limit" in screen_after, "the pane does not say where the limit is set:\n" + screen_after
    assert TIMEOUT_RESULT in txt, \
        "the trace does not carry the timeout fed back to the model:\n" + txt
    assert "agent done" in txt, "the run did not go on after the timeout:\n" + txt
    assert "agent tool failed" not in txt, \
        "a timed-out command was said twice, as timed out and as failed:\n" + txt
    assert pid is not None, "the trace does not name the tool child's pid:\n" + txt
    assert command_ended, \
        "the timed-out command is still running as pid %d" % pid
    assert TYPED_AFTER in screen_after, \
        "a key typed after the timeout did not reach the editor:\n" + screen_after
    assert TYPED_AFTER in on_disk, \
        "the editor did not take keys after the timeout; file on disk:\n" + on_disk


# @scenario SC-ai-agent-40
def test_agent_quick_command_shows_running_line_and_completes(tmp_path):
    reply = "TOOL run_command true@@TURN@@DONE it ran"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, "auto")) as s:
        s.key(ALT.AI); s.key("g")
        s.key("run it"); s.key("\r", delay=1.6)
        s._drain(2.0)
        pane = "\n".join(pane_text_with_history(s, [RUNNING_LINE]))
    txt = _trace(tmp_path)
    assert RUNNING_LINE in pane, \
        "the pane never said the command was running:\n" + pane
    assert any(s.pid is not None for s in gui_owner.tool_starts(tmp_path / "ai.trace")), \
        "the trace does not name the tool child:\n" + txt
    assert "agent done" in txt, txt
    assert "timed out" not in txt, "the timeout fired on an instant command:\n" + txt
    assert "timed out" not in pane, pane
    assert FAILED_LINE_HEAD not in pane, "a command that succeeded was reported as failed:\n" + pane


FAILED_LINE_HEAD = "[agent] run_command failed, exit status"
MISSING_PROGRAM = "no_such_program_rmfile"
NOT_EXECUTABLE = "plain_file_no_x"      # in the workspace, mode 0600


# @scenario SC-ai-agent-40
@pytest.mark.parametrize("command,status,words", [
    (MISSING_PROGRAM, 127, "not found"),
    ("./" + NOT_EXECUTABLE, 126, "ermission denied"),
    ("echo half way; exit 3", 3, "half way"),
], ids=["program_not_found", "program_not_executable", "nonzero_exit"])
def test_agent_failed_command_says_its_status_whatever_the_model_answers(tmp_path, command, status, words):
    """A command that fails (a program the sandbox does not show, a non-zero
    exit) is said in the pane with its status and its first words, even when
    the model then answers as if it ran: the user is never left with a run
    that looks done and a review that says nothing changed."""
    reply = "TOOL run_command %s@@TURN@@DONE it ran" % command
    head = "%s %d: " % (FAILED_LINE_HEAD, status)
    plain = tmp_path / NOT_EXECUTABLE
    plain.write_text("x\n")
    plain.chmod(0o600)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, "auto")) as s:
        s.key(ALT.AI); s.key("g")
        s.key("run it"); s.key("\r", delay=1.6)
        # The run's end is the event; the failure line may have scrolled above
        # the visible rows by then (the review opens Messages and halves the
        # pane), so it is read with the history the pane keeps.
        ended = _run_ended_within(s, tmp_path)
        pane = "\n".join(pane_text_with_history(s, [head]))
    lines = [l for l in pane.splitlines() if head in l]
    assert ended and lines, "the pane does not say the command failed:\n" + pane
    assert words in lines[0], "the failure line does not carry the command's words:\n" + pane
    assert "agent done" in _trace(tmp_path), _trace(tmp_path)


def _run_ended_within(s, tmp_path):
    """Read the editor until the trace says the agent's run is over."""
    return wait_until(s, lambda: "agent done" in _trace(tmp_path), TURN_POLL_S,
                      what="the end of the agent's run in the trace")


def _failed_line(tmp_path, command, status):
    """Run @command as the agent's run_command and give the pane's failure
    line for @status ("" when the pane never said it or the run did not
    end) and the whole pane."""
    reply = "TOOL run_command %s@@TURN@@DONE it ran" % command
    head = "%s %d" % (FAILED_LINE_HEAD, status)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, "auto")) as s:
        s.key(ALT.AI); s.key("g")
        s.key("run it"); s.key("\r", delay=1.6)
        said = _pane_seen_within(s, head, TURN_POLL_S)
        ended = _run_ended_within(s, tmp_path)
        pane = "\n".join(pane_text_with_history(s, [head]))
    lines = [l for l in pane.splitlines() if head in l]
    if not (said and ended and lines):
        return "", pane + "\n-- trace --\n" + _trace(tmp_path)
    return lines[0], pane


SILENT_FAILURE_STATUS = 4


# @scenario SC-ai-agent-40
def test_agent_failed_command_that_printed_nothing_says_only_its_status(tmp_path):
    """A command that fails without a word (`test -f`, `false`) is said with
    its status alone: no colon left hanging before nothing."""
    line, pane = _failed_line(tmp_path, "exit %d" % SILENT_FAILURE_STATUS,
                              SILENT_FAILURE_STATUS)
    assert line, "the pane does not say the command failed:\n" + pane
    assert line.rstrip().endswith("exit status %d" % SILENT_FAILURE_STATUS), \
        "the failure line of a silent command does not end with its status:\n" + pane


BLANK_LEAD_STATUS = 5
FIRST_WORDS = "first real words"


# @scenario SC-ai-agent-40
def test_agent_failed_command_shows_its_first_line_that_has_words(tmp_path):
    """A command whose output starts with an empty line or a line of spaces
    (a compiler banner, a test runner's spacing) shows its first line with
    words, not a blank after the colon."""
    command = "echo; echo '   '; echo %s; exit %d" % (FIRST_WORDS, BLANK_LEAD_STATUS)
    line, pane = _failed_line(tmp_path, command, BLANK_LEAD_STATUS)
    assert line, "the pane does not say the command failed:\n" + pane
    assert FIRST_WORDS in line, "the failure line does not carry the first words:\n" + pane


def _agent_server(captured, first_reply):
    """A capturing OpenAI-compatible server: turn 1 answers `first_reply`,
    every later turn answers DONE.  What the editor fed back as the TOOL
    RESULT is read from the second request's body."""
    turn = {"n": 0}

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            b = json.dumps({"object": "list", "data": [{"id": "m"}]}).encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

        def do_POST(self):
            n = int(self.headers.get("Content-Length", 0))
            captured.append(self.rfile.read(n).decode("utf-8", "replace"))
            first = turn["n"] == 0
            turn["n"] += 1
            content = first_reply if first else "DONE finished"
            body = (('data: {"choices":[{"delta":{"content":%s}}]}\n\n'
                     % json.dumps(content)).encode()
                    + b'data: [DONE]\n\n')
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            self.wfile.write(body)

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


def _seed_openai_xwperc(tmp_path, port, policy):
    _seed_xwperc(tmp_path, ["AIBackend : 1",
                            "AIEndpoint : http://127.0.0.1:%d/v1" % port,
                            "AIModel : m",
                            "AIPolicy : %s" % policy])


def _tool_result_message(request_body):
    """The TOOL RESULT the editor fed back, read from a captured request."""
    msgs = json.loads(request_body)["messages"]
    results = [tool_result.plain(m["content"]) for m in msgs
               if m.get("role") == "user" and tool_result.is_result(m["content"])]
    assert results, "no TOOL RESULT message in the request:\n" + request_body[:1500]
    return results[-1]


def _cut_payload(result):
    """The bytes a cut result carries between its header and the cut note."""
    assert result.startswith("TOOL RESULT:\n"), result[:80]
    assert result.endswith("\n" + CUT_NOTE), \
        "a cut result does not end with the cut line:\n...%s" % result[-200:]
    return result[len("TOOL RESULT:\n"):-len("\n" + CUT_NOTE)]


def _run_openai_agent(tmp_path, first_reply, policy, answer=None, goal="do it"):
    """Drive one agent run against the capturing server.  `answer` is the key
    pressed once the approval box shows (None: nothing asks).  Returns the
    captured requests, the screen at the end and the trace."""
    captured = []
    srv, port = _agent_server(captured, first_reply)
    try:
        _seed_openai_xwperc(tmp_path, port, policy)
        env = {"XWPE_AI_ENABLE": "1", "OPENAI_API_KEY": "x",
               "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
               "XDG_STATE_HOME": str(tmp_path / STATE_DIR_NAME)}
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            s.key(ALT.AI, delay=0.6); s.key("g", delay=0.6)
            s.key(goal, delay=0.1)
            s.key("\r", delay=1.0)
            if answer is not None:
                assert _seen_within(s, "APPROVE?", TURN_POLL_S), \
                    "no approval box under ask:\n" + _screen(s)
                s.key(answer, delay=0.8)
            assert wait_until(s, lambda: len(captured) >= 2, TURN_POLL_S,
                              what="2 requests at the server"), \
                "the server saw %d of 2 requests:\n%s" % (len(captured), _screen(s))
            s._drain(1.0)
            screen = _screen(s)
    finally:
        srv.shutdown()
        srv.server_close()
    return captured, screen, _trace(tmp_path)


# @scenario SC-ai-agent-20
def test_agent_denied_command_is_visible_and_nothing_ran(tmp_path):
    captured, screen, txt = _run_openai_agent(tmp_path, "TOOL run_command echo hi",
                                              "ask", answer="n")
    assert "[agent] denied: run_command echo hi" in screen, \
        "the pane does not show the denial:\n" + screen
    assert "agent deny run_command echo hi" in txt, \
        "the trace does not record the denial:\n" + txt
    assert len(captured) >= 2, \
        "the denied tool did not trigger a follow-up turn:\n" + "\n".join(captured)
    result = _tool_result_message(captured[1])
    assert result == "TOOL RESULT:\n(denied by user)", \
        "the model was told something other than the denial:\n" + result
    assert "agent done" in txt, txt


def _search_server():
    paths = []

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            paths.append(self.path)
            body = b"<html><body>result</body></html>"
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, paths


# @scenario SC-ai-agent-20
# @scenario SC-ai-agent-27
def test_agent_denied_web_search_is_visible_and_nothing_fetched(tmp_path):
    srv, paths = _search_server()
    try:
        env = _env(tmp_path, "TOOL web_search x@@TURN@@DONE nothing to say", "ask")
        env["XWPE_AI_SEARCH_URL"] = "http://127.0.0.1:%d/find?q=%%s" % srv.server_address[1]
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            s.key(ALT.AI); s.key("g")
            s.key("look it up"); s.key("\r", delay=1.0)
            assert _seen_within(s, "APPROVE?", TURN_POLL_S), \
                "no approval box for web_search under ask:\n" + _screen(s)
            s.key("n", delay=1.0)
            s._drain(1.5)
            screen = _screen(s)
    finally:
        srv.shutdown()
        srv.server_close()
    txt = _trace(tmp_path)
    assert "[agent] denied: web_search x" in screen, \
        "the pane does not show the denial:\n" + screen
    assert "agent deny web_search x" in txt, \
        "the trace does not record the denial:\n" + txt
    assert not paths, "a denied web_search still reached the search server: %r" % paths
    assert "agent done" in txt, txt


# @scenario SC-ai-agent-20
def test_agent_denied_write_is_visible_and_nothing_written(tmp_path):
    reply = "TOOL write_file out.txt\nhello\n@@END@@TURN@@DONE gave up"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, "ask")) as s:
        s.key(ALT.AI); s.key("g")
        s.key("write"); s.key("\r", delay=1.0)
        assert _seen_within(s, " Write ", TURN_POLL_S), \
            "no write box under ask:\n" + _screen(s)
        s.key("n", delay=1.2)
        s._drain(1.0)
        screen = _screen(s)
    txt = _trace(tmp_path)
    assert not (tmp_path / "out.txt").exists(), \
        "a denied write still landed on disk"
    assert "[agent] denied: write_file out.txt" in screen, \
        "the pane does not show the denial:\n" + screen
    assert "agent write confirm out.txt -> deny" in txt, \
        "the trace does not record the write confirmation:\n" + txt
    assert "agent deny write_file out.txt" in txt, \
        "the trace does not record the denial:\n" + txt


# @scenario SC-ai-agent-15
def test_agent_cut_command_output_ends_with_the_cut_line(tmp_path):
    cmd = "dd if=/dev/zero bs=%d count=1 2>/dev/null | tr '\\0' x" % OVERSIZE
    captured, screen, txt = _run_openai_agent(tmp_path, "TOOL run_command " + cmd, "auto")
    assert len(captured) >= 2, \
        "the command did not trigger a follow-up turn:\n" + "\n".join(captured)
    got = _tool_result_message(captured[1])
    want = ("TOOL RESULT:\n" + "x" * HEAD_BYTES
            + "\n... (%d bytes omitted; read_result 1:1-200 for more) ...\n" % (OVERSIZE - HEAD_BYTES - TAIL_BYTES)
            + "x" * TAIL_BYTES)
    assert got == want, "the cut result is not head, the note with its reference, tail:\n%s" % got[-300:]
    kept = glob.glob(str(tmp_path / STATE_DIR_NAME / "xwpe" / "ai-tool-results" / "*" / "*.txt"))
    assert len(kept) == 1, kept
    assert open(kept[0]).read() == "x" * OVERSIZE, "the kept file does not hold the whole output"
    assert stat.S_IMODE(os.stat(kept[0]).st_mode) == KEPT_FILE_MODE, "the kept file is not private"


# @scenario SC-ai-agent-14
def test_agent_cut_file_ends_with_the_cut_line(tmp_path):
    (tmp_path / "big.txt").write_text("".join("line %d\n" % n for n in range(1, BIG_FILE_LINES + 1)))
    captured, screen, txt = _run_openai_agent(tmp_path, "TOOL read_file big.txt", "auto")
    assert len(captured) >= 2, \
        "read_file did not trigger a follow-up turn:\n" + "\n".join(captured)
    got = _tool_result_message(captured[1])
    want = ("TOOL RESULT:\n" + "".join("%d\tline %d\n" % (n, n) for n in range(1, WINDOW_LINES + 1))
            + "(file has %d lines; read_file big.txt:201-400 for more)" % BIG_FILE_LINES)
    assert got == want, "the window is not exactly lines 1-200 and the note:\n...%s" % got[-300:]
    assert "\n201\t" not in got, "more than the window was given"


# @scenario SC-ai-agent-14
def test_agent_one_long_line_is_cut_with_its_reference_and_read_on(tmp_path):
    (tmp_path / "wide.txt").write_text("z" * WIDE_LINE_BYTES)
    captured, screen, txt = _run_openai_agent(tmp_path, "TOOL read_file wide.txt", "auto")
    assert len(captured) >= 2, \
        "read_file did not trigger a follow-up turn:\n" + "\n".join(captured)
    got = _tool_result_message(captured[1])
    assert "...(line cut)\n" in got and "read_file wide.txt:2-" in got, \
        "a cut line gives no way to its rest:\n...%s" % got[-300:]
