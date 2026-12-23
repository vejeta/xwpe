"""A model's tool line reaches what runs, whole or not at all.

Evidence rows for the class "a line cut by a fixed buffer": the agent, the
chat and the plan each take the model's tool line into an array of about
1100 bytes, so a longer command or path runs cut.  The rows drive `wpe` with
the mock backend, in a scratch folder, with no display and no keys.

A row that is red on the tree it was written against names the defect in its
assertion message; a row that is green is a guard.
"""
import os
import re
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest
import deep_folder
import program_gate
from build_config import requires
from wpe_driver import WpeSession, ALT, expect_until, wait_until, incoherence

SEED = "int main(void){return 0;}\n"
TURN_POLL_S = 20          # seconds on an idle machine; the driver stretches it
SETTLE_S = 0.8
AGENT_KEY = "g"
CHAT_KEY = "a"
PLAN_KEY = "f"
OLD_LINE_MAX = 1100       # the array every loop takes the line into today
BIG_SCREEN = (200, 60)


pytestmark = requires("enable-ai")


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text(errors="replace") if t.exists() else ""


def _env(tmp_path, reply, **more):
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
    }
    env.update(more)
    return env


def _run(tmp_path, reply, mode, end, task="go", size=None, **more):
    """Run one task in `mode` until the log holds `end`; return (log, screen)."""
    kw = {}
    if size:
        kw["cols"], kw["rows"] = size
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, **more), **kw) as s:
        s.key(ALT.AI)
        s.key(mode, delay=0.6)
        s.key(task)
        s.key("\r", delay=1.0)
        expect_until(s, lambda: end in _trace(tmp_path), TURN_POLL_S, end)
        s._drain(SETTLE_S)
        screen = "\n".join(s.display())
    (tmp_path / "screen-at-end.txt").write_text(screen)
    return _trace(tmp_path), screen


def _agent(tmp_path, reply, **more):
    return _run(tmp_path, reply, AGENT_KEY, "agent done", **more)


def _chat(tmp_path, reply, **more):
    return _run(tmp_path, reply, CHAT_KEY, "chat done", **more)


def _plan(tmp_path, reply, **more):
    return _run(tmp_path, reply, PLAN_KEY, "mock history tool-results=1", **more)


def _padded_command(tmp_path, total, first="a", last="z"):
    """A shell line of `total` bytes: it writes <first>, pads with no-ops, and
    writes <last> as its very last word."""
    head = "printf A > %s/%s" % (tmp_path, first)
    tail = "; printf Z > %s/%s" % (tmp_path, last)
    pad = "; true" * ((total - len(head) - len(tail)) // len("; true"))
    line = head + pad + tail
    fill = total - len(line)
    return head + pad + " " * fill + tail if fill else line


def _long_relative_path(tmp_path, total, name="deep.txt", text="LINE_FILE_TEXT\n"):
    """Create <folders of 200 bytes>/<name> under tmp_path; return its relative
    path, `total` bytes long.  A system whose path limit is below the whole
    path (macOS and the BSDs hold 1024 bytes) cannot have such a file, and the
    row skips, naming the limit."""
    deep_folder.held(tmp_path, len(str(tmp_path)) + len(os.sep) + total)
    parts = []
    room = total - len(name) - 1
    while room > 0:
        n = min(200, room - 1) if room > 201 else room - 1
        if n <= 0:
            break
        parts.append("d" * n)
        room -= n + 1
    rel = "/".join(parts + [name])
    os.makedirs(os.path.join(str(tmp_path), *parts), exist_ok=True)
    with open(os.path.join(str(tmp_path), rel), "w") as f:
        f.write(text)
    return rel


# ----------------------------------------------------- findings 1, 2, 3 --

# @scenario SC-ai-tool-line-01
def test_L1_agent_runs_a_1101_byte_line_whole(tmp_path):
    cmd = _padded_command(tmp_path, OLD_LINE_MAX + 1 - len("TOOL run_command "))
    log, _ = _agent(tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)
    assert (tmp_path / "a").exists(), "the head of the line did not run:\n" + log
    assert (tmp_path / "z").exists(), \
        "finding 1: the agent ran its line cut short, the last word never ran"


LINE_SIZES = [pytest.param(OLD_LINE_MAX - 200, id="under"),
              pytest.param(OLD_LINE_MAX + 1, id="1101")]


# @scenario SC-ai-tool-line-02
@pytest.mark.parametrize("size", LINE_SIZES)
def test_L2_chat_reads_the_whole_path_of_a_long_line(tmp_path, size):
    rel = _long_relative_path(tmp_path, size - len("TOOL read_file "))
    log, _ = _chat(tmp_path, "TOOL read_file %s@@TURN@@ANSWER ok" % rel)
    assert "LINE_FILE_TEXT" in log, \
        "finding 2: the chat cut the path, the model did not get the file:\n" + log[-600:]


# @scenario SC-ai-tool-line-03
@pytest.mark.parametrize("size", LINE_SIZES)
def test_L3_plan_reads_the_whole_path_of_a_long_line(tmp_path, size):
    rel = _long_relative_path(tmp_path, size - len("TOOL read_file "))
    log, _ = _plan(tmp_path, "TOOL read_file %s@@TURN@@@@PLAN-DONE none" % rel)
    assert "LINE_FILE_TEXT" in log, \
        "finding 3: the plan cut the path, the model did not get the file:\n" + log[-600:]


# @scenario SC-ai-tool-line-12
def test_L12_agent_writes_the_file_a_1101_byte_line_names(tmp_path):
    rel = _long_relative_path(tmp_path, OLD_LINE_MAX + 1 - len("TOOL write_file "),
                              name="target.txt", text="OLD_BODY\n")
    reply = "TOOL write_file %s\nWRITTEN_BODY\n@@END@@TURN@@DONE ok" % rel
    log, _ = _agent(tmp_path, reply)
    got = (tmp_path / rel).read_text()
    assert "WRITTEN_BODY" in got, \
        "finding 1 (write): the file the line names was not written:\n" + log[-600:]


# ------------------------------------------------------------ finding 18 --

# @scenario SC-ai-tool-line-09
def test_L9_agent_drops_the_carriage_return_of_the_line(tmp_path):
    reply = "TOOL run_command printf A > %s/a.txt\r\n@@TURN@@DONE ok" % tmp_path
    _agent(tmp_path, reply)
    names = sorted(p.name for p in tmp_path.iterdir() if p.name.startswith("a.txt"))
    assert names == ["a.txt"], "finding 18 (agent): the file is named %r" % names


# @scenario SC-ai-tool-line-09
def test_L9_chat_drops_the_carriage_return_of_the_line(tmp_path):
    (tmp_path / "notes.txt").write_text("LINE_FILE_TEXT\n")
    log, _ = _chat(tmp_path, "TOOL read_file notes.txt\r\n@@TURN@@ANSWER ok")
    assert "LINE_FILE_TEXT" in log, "finding 18 (chat): the guard fails:\n" + log[-500:]


# @scenario SC-ai-tool-line-09
def test_L9_plan_drops_the_carriage_return_of_the_line(tmp_path):
    (tmp_path / "notes.txt").write_text("LINE_FILE_TEXT\n")
    log, _ = _plan(tmp_path, "TOOL read_file notes.txt\r\n@@TURN@@@@PLAN-DONE none")
    assert "LINE_FILE_TEXT" in log, \
        "finding 18 (plan): the path kept its carriage return:\n" + log[-500:]


# ------------------------------------------------------------- finding 10 --

def _status_line_rows(screen):
    """The pane rows of the `reading` status line: its first row and the rows
    the pane wrapped it into, up to the reply that follows it."""
    rows = screen.splitlines()
    first = next((i for i, r in enumerate(rows) if "reading" in r), None)
    if first is None:
        return []
    reply = next((i for i in range(first, len(rows)) if "ANSWER ok" in rows[i]), None)
    assert reply is not None, "no reply after the status line:\n" + screen
    return rows[first:reply]


# @scenario SC-ai-tool-line-11
def test_L11_chat_status_line_marks_a_cut_path(tmp_path):
    rel = _long_relative_path(tmp_path, 700 - len("TOOL read_file "))
    _, screen = _chat(tmp_path, "TOOL read_file %s@@TURN@@ANSWER ok" % rel, size=BIG_SCREEN,
                      XWPE_AI_MOCK_DELAY_MS="1500")
    rows = _status_line_rows(screen)
    whole = any("deep.txt" in r for r in rows)
    marked = any("..." in r for r in rows)
    assert rows, "no status line on the screen:\n" + screen
    assert whole or marked, "finding 10: the status line cuts the path with no mark: %r" % rows


# ---------------------------------------------- findings 4, 19: the approval --

def _approval_asked(s, tmp_path):
    """True once the approval question is up in either of its forms: the
    APPROVE? row of a wide pane, or the box that has settled to read keys."""
    if "box approve settled" in _trace(tmp_path):
        return True
    return "APPROVE?" in "\n".join(s.display(drain=0))


def _ask_probe(tmp_path, cmd, size, words):
    """Ask under the `ask` dial; return (screen at the question, did the last
    word of the command run after `y`)."""
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, XWPE_AI_POLICY="ask"),
                    cols=size[0], rows=size[1]) as s:
        s.key(ALT.AI)
        s.key(AGENT_KEY, delay=0.6)
        s.key("go")
        s.key("\r", delay=1.0)
        # The question takes two forms: on a wide screen an APPROVE? row in
        # the pane, on 80x30 a box titled "Allow this command?" that says
        # "box approve settled" once it reads keys.  Wait for either.
        asked = wait_until(s, lambda: _approval_asked(s, tmp_path), TURN_POLL_S,
                           what="the approval question")
        screen = "\n".join(s.display(drain=0))
        assert asked, "no approval box reading keys:\n" + screen
        s.key("y")
        done = wait_until(s, lambda: "agent done" in _trace(tmp_path), TURN_POLL_S,
                          what="agent done")
        assert done, "the run did not end after y:\n" + _trace(tmp_path)[-2000:]
        s._drain(SETTLE_S)
        raw = bytes(s.raw)
    compact = "".join(screen.split())
    shown = [w for w in words if w in compact]
    (tmp_path / "screen-at-question.txt").write_text(screen)
    return shown, (tmp_path / "ZQXTAIL").exists(), raw


def _approval_command(tmp_path, total):
    # The markers are named relative to the workspace (the session's folder):
    # with tmp_path in them the command's length, and so where the pane's
    # 80-column wrap falls, changed with the temp path, and a 76-character
    # path cut HEADWORD in two.
    head = "printf A > HEADWORD"
    tail = "; printf B > ZQXTAIL"
    return head + "; true" * ((total - len(head) - len(tail)) // 6) + tail


# @scenario SC-ai-tool-line-A0
@pytest.mark.parametrize("size,total", [(BIG_SCREEN, 784), ((80, 30), 600)],
                         ids=["200x60-784", "80x30-600"])
def test_A0_the_user_is_never_asked_to_allow_what_was_not_shown(tmp_path, size, total):
    cmd = _approval_command(tmp_path, total)
    shown, ran, _ = _ask_probe(tmp_path, cmd, size, ["HEADWORD", "ZQXTAIL"])
    assert len(shown) == 2 or not ran, \
        "finding 4: asked with part of the command off screen (%d of 2 ends shown); y ran it" % len(shown)


# @scenario SC-ai-tool-line-A4
def test_A4_control_bytes_of_a_command_do_not_reach_the_terminal(tmp_path):
    cmd = "printf A > %s/ZQXTAIL; echo \x1b]0;CTLMARK\x07 end" % tmp_path
    shown, ran, raw = _ask_probe(tmp_path, cmd, BIG_SCREEN, ["CTLMARK"])
    assert ran, "the question was never answered yes; the row proves nothing"
    assert shown == ["CTLMARK"], "the control bytes were not shown in a printable form"
    assert b"\x1b]0;CTLMARK" not in raw, \
        "finding 19: the command's escape sequence was written to the terminal"


# -------------------------------------------- findings 6, 7, 8, 9, 14: shown --

def _compact(screen):
    return "".join(screen.split())


def _words(total, last):
    """One line of words, `total` bytes long, ending in `last`."""
    body = ("word " * (total // 5))[:total - len(last) - 1]
    return body + " " + last


# @scenario SC-ai-tool-line-D1
@pytest.mark.parametrize("total", [
    600,
    pytest.param(1500, marks=incoherence(
        "P2 (what is shown): an answer line is cut by the pane's line array")),
], ids=["600", "1500"])
def test_D1_an_answer_line_is_shown_to_its_end(tmp_path, total):
    _, screen = _agent(tmp_path, "DONE\n" + _words(total, "ZQXEND."), size=BIG_SCREEN)
    assert "ZQXEND." in _compact(screen), "finding 6: the answer's end is not shown"


# @scenario SC-ai-tool-line-D3
@pytest.mark.parametrize("total", [
    600,
    pytest.param(1500, marks=incoherence(
        "P2 (what is shown): a thought before a tool line is cut by the preamble array")),
], ids=["600", "1500"])
def test_D3_a_thought_before_a_tool_line_is_shown_to_its_end(tmp_path, total):
    reply = _words(total, "ZQXEND.") + "\nTOOL run_command true@@TURN@@DONE ok"
    _, screen = _agent(tmp_path, reply, size=BIG_SCREEN)
    assert "ZQXEND." in _compact(screen), "finding 7: the thought's end is not shown"


# @scenario SC-ai-tool-line-D4
@incoherence("P2 (what is shown): a plain plan reply shows its first line only")
def test_D4_a_plain_plan_reply_shows_its_second_line(tmp_path):
    _, screen = _run(tmp_path, "FIRSTLINE here\nSECONDLINE there", PLAN_KEY, "plan proposals",
                     size=BIG_SCREEN)
    assert "SECONDLINE" in screen, "finding 8: the plan reply shows only its first line"


# @scenario SC-ai-tool-line-D5
@incoherence("P2 (what is shown): the record line of a long command is cut with no mark")
def test_D5_a_long_command_record_line_is_whole_or_marked(tmp_path):
    stay = program_gate.ProgramGate(tmp_path).stay_line("sh")
    cmd = "printf A > %s/a; %s printf B > %s/ZQXEND; %s" % (tmp_path, "true; " * 100, tmp_path, stay)
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply), cols=BIG_SCREEN[0],
                    rows=BIG_SCREEN[1]) as s:
        s.key(ALT.AI)
        s.key(AGENT_KEY, delay=0.6)
        s.key("go")
        s.key("\r", delay=1.0)
        expect_until(s, lambda: "agent tool=run_command" in _trace(tmp_path), TURN_POLL_S,
                     "agent tool=run_command")
        s._drain(SETTLE_S)
        screen = "\n".join(s.display(drain=0))
    assert "[agent]" in screen, "the record line is not on the screen:\n" + screen
    compact = _compact(screen)
    assert "ZQXEND" in compact, \
        "finding 9: the [agent] record lines of a 700-byte command end at 640 bytes, no mark"


# @scenario SC-ai-tool-line-D6
@incoherence("P2 (what is shown): the 33rd checklist step is dropped with no word")
def test_D6_the_33rd_checklist_step_is_not_dropped_silently(tmp_path):
    steps = "\n".join("step%02d" % i for i in range(33))
    _, screen = _agent(tmp_path, "TOOL plan\n%s\n@@END@@TURN@@DONE ok" % steps, size=BIG_SCREEN)
    compact = _compact(screen)
    assert "step32" in compact or "more" in compact, \
        "finding 14: the 33rd step is dropped with no word"


# -------------------------------------------- finding 15 guard, and capacity --

# @scenario SC-ai-tool-line-L8
def test_G15_a_grep_of_1060_quotes_runs_with_its_whole_pattern(tmp_path):
    (tmp_path / "f.txt").write_text("'" * 1060 + "\n")
    log, _ = _agent(tmp_path, "TOOL grep %s@@TURN@@DONE ok" % ("'" * 1060))
    assert "tool command read status=0" in log, \
        "finding 15 is not safe today: the quoted pattern did not run whole:\n" + log[-500:]


# @scenario SC-ai-tool-line-L4
def test_CAP_a_bound_sized_line_reaches_the_editor_through_the_environment(tmp_path):
    cmd = _padded_command(tmp_path, TOOL_LINE_MAX - len("TOOL run_command "))
    log, _ = _agent(tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)
    assert "agent done" in log and (tmp_path / "a").exists(), \
        "the row's own carrier failed, rows L4/L5 cannot rest on it:\n" + log[-300:]


# ------------------------------------------------ the bound of the line --

TOOL_LINE_MAX = 65536    # WPE_TOOL_LINE_MAX
TOOL_COMMAND_MAX = 131071  # WPE_TOOL_COMMAND_MAX


def _refusal_words(log, screen, tool, what, bytes_, limit):
    """The pane sentence and the model's result both name the bytes and the bound."""
    flat = " ".join(screen.split())
    pane = "%s not run: the %s is %d bytes, more than the %d" % (tool, what, bytes_, limit)
    assert pane in flat, "the pane lacks the refusal sentence %r:\n%s" % (pane, flat[-600:])
    assert "tool refused %s" % tool in log, "the refusal left no trace:\n" + log[-400:]


# @scenario SC-ai-tool-line-L4
def test_L4_agent_runs_a_line_of_exactly_the_bound_whole(tmp_path):
    cmd = _padded_command(tmp_path, TOOL_LINE_MAX - len("TOOL run_command "))
    log, _ = _agent(tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)
    assert (tmp_path / "z").exists(), "the last word of a line of the bound did not run:\n" + log[-300:]


# @scenario SC-ai-tool-line-L5
def test_L5_agent_runs_nothing_of_a_line_over_the_bound(tmp_path):
    cmd = _padded_command(tmp_path, TOOL_LINE_MAX + 1 - len("TOOL run_command "))
    log, screen = _agent(tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd, size=BIG_SCREEN)
    assert not (tmp_path / "a").exists(), "the prefix of a too long line ran"
    _refusal_words(log, screen, "run_command", "line", TOOL_LINE_MAX + 1, TOOL_LINE_MAX)
    assert "agent done" in log, "the run did not go on after the refusal:\n" + log[-300:]


def _grep_reply(pattern):
    return "TOOL grep %s@@TURN@@DONE ok" % pattern


# @scenario SC-ai-tool-line-L6
def test_L6_chat_starts_no_command_for_a_line_over_the_bound(tmp_path):
    pattern = "x" * (TOOL_LINE_MAX + 1 - len("TOOL grep "))
    log, screen = _run(tmp_path, "TOOL grep %s@@TURN@@ANSWER ok" % pattern, CHAT_KEY,
                       "chat done", size=BIG_SCREEN)
    assert "tool command read" not in log, "a command started for a too long line:\n" + log[-300:]
    _refusal_words(log, screen, "grep", "line", TOOL_LINE_MAX + 1, TOOL_LINE_MAX)


# @scenario SC-ai-tool-line-L7
def test_L7_plan_starts_no_command_for_a_line_over_the_bound(tmp_path):
    pattern = "x" * (TOOL_LINE_MAX + 1 - len("TOOL grep "))
    log, screen = _run(tmp_path, "TOOL grep %s@@TURN@@@@PLAN-DONE none" % pattern, PLAN_KEY,
                       "mock history tool-results=1", size=BIG_SCREEN)
    assert "tool command read" not in log, "a command started for a too long line:\n" + log[-300:]
    _refusal_words(log, screen, "grep", "line", TOOL_LINE_MAX + 1, TOOL_LINE_MAX)


# @scenario SC-ai-tool-line-L8
def test_L8_agent_refuses_a_grep_whose_command_is_over_the_command_bound(tmp_path):
    quotes = 40000       # the line fits; each quote is four bytes in the command
    log, screen = _agent(tmp_path, _grep_reply("'" * quotes), size=BIG_SCREEN)
    assert "tool command read" not in log, "a command started for a too long command:\n" + log[-300:]
    flat = " ".join(screen.split())
    assert "grep not run: the command is" in flat and \
        "more than the %d" % TOOL_COMMAND_MAX in flat, \
        "the pane lacks the command sentence:\n" + flat[-600:]


# ------------------------------------------------ finding 5: the hosted ask --

HOST_ASKS_BASH = '''\
import sys, json
def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
sys.stdin.readline()
emit({"type": "system", "subtype": "init", "session_id": "m"})
emit({"type": "control_request", "request_id": "r1", "request": {
    "subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": %r}}})
resp = sys.stdin.readline()
emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
'''


# @scenario SC-ai-tool-line-A3
@requires("enable-ai-agent-host")
def test_A3_a_hosted_ask_shows_the_whole_command_or_is_refused(tmp_path):
    cmd = _approval_command(tmp_path, 784)
    stand = tmp_path / "stand_in.py"
    stand.write_text(HOST_ASKS_BASH % cmd)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_POLICY": "ask", "XWPE_AI_HOST_CMD": "python3 %s" % stand,
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env, cols=BIG_SCREEN[0],
                    rows=BIG_SCREEN[1]) as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key(AGENT_KEY, delay=0.5)
        s.key("go")
        s.key("\r", delay=0.8)
        expect_until(s, lambda: "y = allow" in "\n".join(s.display(drain=0)), TURN_POLL_S,
                     "y = allow")
        screen = "\n".join(s.display(drain=0))
    compact = _compact(screen)
    assert "HEADWORD" in compact and "ZQXTAIL" in compact, \
        "finding 5: the hosted approval does not show the whole command"


# ----------------------------------------------- findings 11, 12, 13: the web --

SEARCH_PREFIX = "/s?q="


def _loopback(paths):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"

        def log_message(self, *a):
            pass

        def do_GET(self):
            paths.append(self.path)
            body = b"<html><body><p>LOOPBACK_PAGE_WORD</p></body></html>"
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def _web_run(tmp_path, tool, arg_for_port, mode_run):
    """Run a web tool whose argument is built from the loopback port; return
    (paths the server got, log)."""
    paths = []
    srv = _loopback(paths)
    port = srv.server_address[1]
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\nAISearchURL : http://127.0.0.1:%d%s%%s\n"
                                % (port, SEARCH_PREFIX))
    try:
        log, _ = mode_run(tmp_path, "TOOL %s %s@@TURN@@DONE ok" % (tool, arg_for_port(port)),
                          XWPE_AI_WEB="1")
    finally:
        srv.shutdown()
        srv.server_close()
    return paths, log


# @scenario SC-ai-tool-line-W1
@pytest.mark.parametrize("path_bytes", [
    511,
    pytest.param(600, marks=incoherence(
        "P4 (the web): a URL path over 512 bytes is refused as malformed")),
    pytest.param(1200, marks=incoherence(
        "P4 (the web): a URL path over 512 bytes is refused as malformed")),
], ids=["path511", "path600", "path1200"])
def test_W1_a_search_whose_url_path_is_long_is_sent_whole(tmp_path, path_bytes):
    query = "q" * (path_bytes - len(SEARCH_PREFIX) - 4) + "TAIL"
    paths, log = _web_run(tmp_path, "web_search", lambda port: query, _agent)
    assert len(paths) == 1 and paths[0].endswith("TAIL"), \
        "finding 12: a search with a %d-byte path never reached the server; the model read: %s" % (
            path_bytes, [l for l in log.splitlines() if "malformed" in l][:1])


# @scenario SC-ai-tool-line-W2
@incoherence("P4 (the web): a fetch with a 600-byte path is refused as malformed")
def test_W2_a_fetch_of_a_600_byte_path_is_sent_whole(tmp_path):
    paths, log = _web_run(tmp_path, "web_fetch",
                          lambda port: "http://127.0.0.1:%d/%s" % (port, "p" * 600 + "TAIL"),
                          _agent)
    assert len(paths) == 1 and paths[0].endswith("TAIL"), \
        "finding 12: a fetch with a 600-byte path never reached the server"


# @scenario SC-ai-tool-line-W3
@incoherence("P4 (the web): an over-long search URL is refused with the word malformed")
def test_W3_a_search_over_the_url_bound_is_refused_in_the_right_words(tmp_path):
    query = "q" * 5000
    paths, log = _web_run(tmp_path, "web_search", lambda port: query, _agent)
    assert not paths, "a cut search reached the network"
    assert "malformed" not in log, \
        "finding 12: the refusal says the URL is malformed, which is false of a long one"
