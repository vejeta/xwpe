"""The one-shot request of the Claude CLI is judged by what the engine says it started with.

`claude -p --output-format json` writes one object with no start-up record, so the gate the hosted agent has
(we_ai_hostinit.c) saw nothing of a one-shot chat, edit or completion.  The request now asks for the event
stream, and its first record, the engine's own account of its tools and permission mode, is judged against what
the request asked when it was made: an engine that started with a tool the request denied, or a looser
permission mode, gives no answer, is ended at that record, and the pane says why.

The stand-in writes the records a real engine writes.  It waits at two gates, named pipes the row opens when it
wants the engine to go on: one before its record (so the row can turn the web switch while the engine runs) and
one after it (so a row can tell that an engine ended at its record never went on).  No clock decides anything.
"""
import json
import os
import pathlib
import socket

import procinfo
import pytest
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, home_beside, pane_text_with_history, wait_until, wait_screen

pytestmark = requires("enable-ai")

REPLY = "the stand-in's answer, shown only when its start was clean"
ASKED = "hello"
SEED = "int main(void){return 0;}\n"
TOGGLE_WEB = "\033w"           # Alt-W in Options > AI
DIALOG_OK = "\033o"            # Alt-O
GATE_WAIT_S = 15


def _record(**fields):
    base = {"type": "system", "subtype": "init", "tools": ["Read", "Grep"], "mcp_servers": [],
            "plugins": [], "permissionMode": "default"}
    base.update(fields)
    return base


class Engine:
    """The stand-in `claude`: where it keeps its words, its pid and its two gates."""

    def __init__(self, tmp_path, init, lead_gate=False, reply=None, later=None):
        self.dir = tmp_path
        self.bin = tmp_path / "bin"
        self.bin.mkdir()
        self.argv = tmp_path / "argv.txt"
        self.pid = tmp_path / "pid.txt"
        self.lead = tmp_path / "lead.gate"
        self.more = tmp_path / "more.gate"
        self.did_more = tmp_path / "did-more"
        os.mkfifo(self.lead)
        os.mkfifo(self.more)
        first = REPLY if reply is None else reply

        def records(text):
            return "\n".join([
                json.dumps({"type": "assistant", "message": {"id": "m1", "usage": {"input_tokens": 1}}}),
                json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": text})])
        wait_lead = "read _ < %s\n" % self.lead if lead_gate else ""
        self.starts = tmp_path / "starts.txt"
        self.prompts = tmp_path / "prompts.txt"     # what the editor handed each start, one after the other
        texts = [first] + (later if isinstance(later, list) else [first if later is None else later])
        cases = "".join("%s) cat <<'EOF_%d'\n%s\nEOF_%d\n;;\n"
                        % ("*" if n == len(texts) else n, n, records(text), n) for n, text in enumerate(texts, 1))
        script = ("#!/bin/sh\necho \"$*\" > %s\necho $$ > %s\necho start >> %s\ncat >> %s\n%s"
                  "cat <<'EOF_FIRST'\n%s\nEOF_FIRST\nread _ < %s\ntouch %s\n"
                  "case $(grep -c . %s) in\n%sesac\n"
                  % (self.argv, self.pid, self.starts, self.prompts, wait_lead, json.dumps(init), self.more,
                     self.did_more, self.starts, cases))
        stub = self.bin / "claude"
        stub.write_text(script)
        stub.chmod(0o755)

    def env(self, **extra):
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "default",
               "XWPE_AI_TRACE": str(self.dir / "ai.trace"),
               "PATH": str(self.bin) + ":" + os.environ.get("PATH", ""),
               "XWPE_AI_CONTAIN_PATH_ALLOW": str(self.bin)}
        env.update(extra)
        return env

    def open_gate(self, session, gate, until=None):
        """Let the engine pass @gate: write to the pipe once the engine is reading it.  With @until, give up as
        soon as that is true (the engine was ended and will never read).  True when it passed."""
        def tried():
            if until is not None and until():
                return True
            try:
                fd = os.open(str(gate), os.O_WRONLY | os.O_NONBLOCK)
            except OSError:
                return False             # nobody reads it yet
            os.write(fd, b"go\n")
            os.close(fd)
            return True
        return wait_until(session, tried, GATE_WAIT_S, what="the stand-in to wait at its gate")

    def still_there(self):
        """Does the stand-in still run?  The number it wrote is its own in the sandbox's process space, not
        the host's, and the editor starts the engine detached, so it is no descendant of the editor either:
        it is looked for by its command line (which names this row's own folder) among every process that
        has not ended.  The number says only that it started."""
        if not self.pid.exists():
            return False
        mine = str(self.bin / "claude")
        return any(procinfo.run_state(pid) not in (procinfo.GONE, procinfo.ZOMBIE)
                   and mine in (procinfo.command_line(pid) or "")
                   for pid in procinfo.process_table())


def _trace(tmp_path):
    path = tmp_path / "ai.trace"
    return path.read_text() if path.exists() else ""


def _start_chat(s):
    s.key(ALT.AI)
    s.key("a")
    s.key(ASKED)
    s.key("\r", delay=1.0)


def _ask(tmp_path, init, web="0"):
    """One question to the stand-in, the web switch @web; (screen, its words, the trace)."""
    eng = Engine(tmp_path, init)
    with WpeSession(str(tmp_path), SEED, env_extra=eng.env(XWPE_AI_WEB=web)) as s:
        _start_chat(s)
        assert wait_until(s, eng.argv.exists, 15, what="the stand-in claude to be started")
        done = lambda: "chat done" in _trace(tmp_path)
        assert eng.open_gate(s, eng.more, until=done), "the engine reached neither its second gate nor its end"
        assert wait_until(s, done, 15, what="the end of the turn")
        screen = "\n".join(s.display())
    return screen, eng.argv.read_text(), _trace(tmp_path)


def _ask_turning_the_web(tmp_path, tools, web_at_start):
    """Ask once with the switch @web_at_start (saved in xwperc, so the dialog can turn it), turn it the other way
    in Options > AI while the engine waits before its record, then let the engine go on; the screen at the end."""
    eng = Engine(tmp_path, _record(tools=tools), lead_gate=True)
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\nAIWeb : %s\n" % ("on" if web_at_start else "off"))
    with WpeSession(str(tmp_path), SEED, env_extra=eng.env()) as s:
        _start_chat(s)
        assert wait_until(s, eng.argv.exists, 15, what="the stand-in claude to be started")
        s.key(ALT.OPTIONS)
        s.key("i", delay=1.0)
        assert wait_screen(s, "AI settings"), "\n".join(s.display(drain=0))
        s.key(TOGGLE_WEB, delay=0.5)
        s.key(DIALOG_OK, delay=1.2)
        want = "AIWeb : %s" % ("off" if web_at_start else "on")
        assert wait_until(s, lambda: want in (cfg / "xwperc").read_text(), 10, what="the saved switch to turn"), \
            "the switch was not turned while the engine ran: " + (cfg / "xwperc").read_text()
        assert eng.open_gate(s, eng.lead), "the engine never waited at its first gate"
        done = lambda: "chat done" in _trace(tmp_path)
        assert eng.open_gate(s, eng.more, until=done), "the engine reached neither its second gate nor its end"
        assert wait_until(s, done, 30, what="the end of the turn")
        return "\n".join(s.display())


def _turn_the_web(s, xwperc, want):
    """Turn the web switch in Options > AI and wait until @want ("on" or "off") is saved."""
    s.key(ALT.OPTIONS)
    s.key("i", delay=1.0)
    assert wait_screen(s, "AI settings"), "\n".join(s.display(drain=0))
    s.key(TOGGLE_WEB, delay=0.5)
    s.key(DIALOG_OK, delay=1.2)
    assert wait_until(s, lambda: "AIWeb : %s" % want in xwperc.read_text(), 10, what="the switch saved"), \
        xwperc.read_text()


def _engine_waiting(tmp_path, web_at_start):
    """A stand-in that waits after its start record, the switch @web_at_start saved; (engine, xwperc)."""
    eng = Engine(tmp_path, _record(tools=["Read"]))
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\nAIWeb : %s\n" % ("on" if web_at_start else "off"))
    return eng, cfg / "xwperc"


def _stopped_for_the_web(tmp_path, kind, start):
    """@start a request with the web on, switch it off while the engine works; the screen afterwards."""
    eng, xwperc = _engine_waiting(tmp_path, web_at_start=True)
    with WpeSession(str(tmp_path), SEED, env_extra=eng.env(XWPE_AI_AGENT_ENGINE="builtin")) as s:
        start(s)
        assert wait_until(s, eng.pid.exists, 15, what="the stand-in claude to be started")
        assert wait_until(s, eng.still_there, 15, what="the stand-in to run")
        _turn_the_web(s, xwperc, "off")
        assert wait_until(s, lambda: "%s stopped, web switched off" % kind in _trace(tmp_path), 10,
                          what="the request to be stopped"), "it went on:\n" + "\n".join(s.display())
        assert wait_until(s, lambda: not eng.still_there(), 10, what="the engine to be gone"), "it still runs"
        screen = "\n".join(s.display())
    assert not eng.did_more.exists(), "the engine went on"
    return screen


def _start_task(s):
    s.key(ALT.AI)
    s.key("g")
    s.key(ASKED)
    s.key("\r", delay=1.0)


# @scenario SC-ai-sandbox-webswitch-11
def test_the_web_turned_off_stops_a_chat_reply_that_holds_it(tmp_path):
    screen = _stopped_for_the_web(tmp_path, "chat", _start_chat)
    assert "web access was switched off, so the reply was stopped" in screen, screen
    assert REPLY not in screen, screen
    assert "init refused" not in _trace(tmp_path), "it was refused, not stopped:\n" + _trace(tmp_path)


# @scenario SC-ai-sandbox-webswitch-12
def test_the_web_turned_off_stops_a_task_that_holds_it(tmp_path):
    screen = _stopped_for_the_web(tmp_path, "task", _start_task)
    assert "web access was switched off, so the task was stopped" in screen, screen


SECOND = "a second request"
KEPT_LINE = "the queued request is kept and runs without the web"
TALL = 90                      # rows enough for the pane to hold both requests and what was said between them


def _queue_a_task(s):
    s.key(ALT.AI)
    s.key("g")
    s.key(SECOND)
    s.key("\r", delay=1.0)
    assert wait_screen(s, "queued"), "the second request was not queued:\n" + "\n".join(s.display(drain=0))


def _starts(eng):
    """How many engines were started (each run has a process space of its own, so their numbers repeat)."""
    return len(eng.starts.read_text().split()) if eng.starts.exists() else 0


def _second_engine_started(s, eng):
    """The queued request reached an engine of its own, started without the web."""
    assert wait_until(s, lambda: _starts(eng) > 1 and eng.still_there(), 30,
                      what="the queued request to start"), "it was dropped:\n" + "\n".join(s.display())
    argv = eng.argv.read_text()
    assert "WebSearch" in argv.split("--disallowedTools")[-1], "it started with the web: " + argv


@pytest.mark.parametrize("kind,start", [("task", _start_task), ("chat", _start_chat)])
# @scenario SC-ai-sandbox-webswitch-14
def test_a_request_queued_behind_the_stopped_one_starts_without_the_web(tmp_path, kind, start):
    eng, xwperc = _engine_waiting(tmp_path, web_at_start=True)
    with WpeSession(str(tmp_path), SEED, rows=TALL, env_extra=eng.env(XWPE_AI_AGENT_ENGINE="builtin")) as s:
        start(s)
        assert wait_until(s, eng.still_there, 15, what="the stand-in to run")
        _queue_a_task(s)
        _turn_the_web(s, xwperc, "off")
        assert wait_until(s, lambda: "%s stopped, web switched off" % kind in _trace(tmp_path), 10,
                          what="the request to be stopped"), "it went on:\n" + "\n".join(s.display())
        _second_engine_started(s, eng)
        screen = "\n".join(pane_text_with_history(s, [KEPT_LINE]))
    assert KEPT_LINE in screen, "the pane does not say so:\n" + screen


# @scenario SC-ai-sandbox-webswitch-15
def test_a_queued_request_waits_for_the_review_of_the_stopped_task(tmp_path):
    eng = Engine(tmp_path, _record(tools=["Read"]), reply="TOOL write_file old.txt\nthe run's\n@@END")
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    xwperc = cfg / "xwperc"
    xwperc.write_text("[Programming]\nAIWeb : on\n")
    with WpeSession(str(tmp_path), SEED,
                    env_extra=eng.env(XWPE_AI_AGENT_ENGINE="builtin", XWPE_AI_POLICY="edits")) as s:
        _start_task(s)
        assert wait_until(s, eng.still_there, 15, what="the stand-in to run")
        _queue_a_task(s)
        assert eng.open_gate(s, eng.more), "the first step never waited"
        assert wait_until(s, lambda: (tmp_path / "old.txt").exists() and _starts(eng) == 2 and eng.still_there(),
                          30, what="the step after the write"), "\n".join(s.display())
        _turn_the_web(s, xwperc, "off")
        assert wait_until(s, lambda: "review question waits for the user" in _trace(tmp_path), 20,
                          what="the queued request to wait"), "\n".join(s.display())
        assert _starts(eng) == 2, "the queued request did not wait:\n" + "\n".join(s.display())
        s.open_question_by_key()
        s.key("a", delay=1.0)
        assert wait_screen(s, "AI agent task", tmo=30), "it never came back:\n" + "\n".join(s.display())
        assert SECOND in "\n".join(s.display()) and _starts(eng) == 2, "\n".join(s.display())
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: _starts(eng) == 3 and eng.still_there(), 30, what="the queued request"), \
            "it did not start:\n" + "\n".join(s.display())


ENDED_COMMAND = "the command was ended because web access was switched off"
ENDED_PAGE = "the page was not read because web access was switched off"


def _running(marker):
    """Does a program whose command line names @marker still run?"""
    return any(procinfo.run_state(pid) not in (procinfo.GONE, procinfo.ZOMBIE)
               and marker in (procinfo.command_line(pid) or "")
               for pid in procinfo.process_table())


def _start_the_queued_request_after_the_review(s, tmp_path, eng):
    """The task that ran leaves a review: the queued request waits for the answer to it, then starts."""
    starts = _starts(eng)
    on_screen = lambda: "a = keep all" in "\n".join(s.display())
    assert wait_until(s, lambda: on_screen() or "review question waits for the user" in _trace(tmp_path), 30,
                      what="the review"), "\n".join(s.display())
    if not on_screen():
        s.open_question_by_key()
    s.key("a", delay=1.0)
    assert wait_until(s, lambda: _starts(eng) == starts + 1 and eng.still_there(), 30, what="the queued request"), \
        "it did not start:\n" + "\n".join(s.display())


def _web_engine(tmp_path, reply, later="done"):
    """A stand-in that asks for @reply first and says @later afterwards, the web on; (engine, xwperc).  The user's
    home lies beside the workspace: a command is refused where the workspace holds it."""
    eng = Engine(tmp_path, _record(tools=["Read"]), reply=reply, later=later)
    eng.home = home_beside(tmp_path)
    cfg = pathlib.Path(eng.home) / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[Programming]\nAIWeb : on\n")
    return eng, cfg / "xwperc"


def _web_session(tmp_path, eng, **env):
    return WpeSession(str(tmp_path), SEED, rows=TALL,
                      env_extra=eng.env(XWPE_AI_AGENT_ENGINE="builtin", XWPE_AI_POLICY="auto", HOME=eng.home, **env))


# @scenario SC-ai-sandbox-webswitch-16
def test_the_web_turned_off_ends_the_command_that_holds_it(tmp_path):
    held, behind = tmp_path / "held-open", tmp_path / "held-behind"
    held.write_text("")
    behind.write_text("")
    eng, xwperc = _web_engine(tmp_path, "TOOL run_command tail -f %s & exec tail -f %s" % (behind, held))
    with _web_session(tmp_path, eng) as s:
        _start_task(s)
        assert wait_until(s, eng.still_there, 15, what="the stand-in to run")
        _queue_a_task(s)
        assert eng.open_gate(s, eng.more), "the first step never waited"
        assert wait_until(s, lambda: _running(str(held)) and _running(str(behind)), 30, what="the command"), \
            "\n".join(s.display())
        _turn_the_web(s, xwperc, "off")
        assert wait_until(s, lambda: not _running(str(held)) and not _running(str(behind)), 20,
                          what="the command's group to end"), "it kept the network:\n" + "\n".join(s.display())
        assert wait_until(s, lambda: _starts(eng) == 2 and eng.still_there(), 30, what="the task to go on"), \
            "\n".join(s.display())
        assert ENDED_COMMAND in eng.prompts.read_text(), "the model was not told:\n" + eng.prompts.read_text()
        screen = "\n".join(pane_text_with_history(s, [ENDED_COMMAND, "run_command failed"]))
        assert eng.open_gate(s, eng.more), "the second step never waited"
        _start_the_queued_request_after_the_review(s, tmp_path, eng)
        argv = eng.argv.read_text()
    assert ENDED_COMMAND in screen, "the pane does not say so:\n" + screen
    assert "run_command failed" not in screen, "it was also told as a failure:\n" + screen
    assert "WebSearch" in argv.split("--disallowedTools")[-1], "the queued request had the web: " + argv


# @scenario SC-ai-sandbox-webswitch-18
@needs("fact:namespaces")
def test_a_command_whose_network_is_closed_runs_on_when_the_web_is_turned_off(tmp_path):
    """After a read the command runs with no network: the switch has nothing of it to take back."""
    gate, done = tmp_path / "command.gate", tmp_path / "command-done"
    os.mkfifo(gate)
    eng, xwperc = _web_engine(tmp_path, "TOOL read_file t.c",
                              later=["TOOL run_command read x < %s; touch %s" % (gate, done), "done"])
    with _web_session(tmp_path, eng) as s:
        _start_task(s)
        assert wait_until(s, eng.still_there, 15, what="the stand-in to run")
        assert eng.open_gate(s, eng.more), "the first step never waited"
        assert wait_until(s, lambda: _starts(eng) == 2 and eng.still_there(), 30, what="the step after the read")
        assert eng.open_gate(s, eng.more), "the second step never waited"
        assert wait_until(s, lambda: _running(str(gate)), 30, what="the command"), "\n".join(s.display())
        _turn_the_web(s, xwperc, "off")
        assert eng.open_gate(s, gate), "the command was ended"
        assert wait_until(s, lambda: _starts(eng) == 3 and eng.still_there(), 30, what="the task to go on"), \
            "\n".join(s.display())
        prompts = eng.prompts.read_text()
    assert done.exists() and ENDED_COMMAND not in prompts, "the command was ended:\n" + prompts


UNSANDBOXED = ("this system cannot close a command's network, and a program that detached itself may run on")


# @scenario SC-ai-sandbox-webswitch-19
def test_without_a_sandbox_the_pane_does_not_say_that_everything_was_ended(tmp_path):
    held, began = tmp_path / "held-detached", tmp_path / "began"
    held.write_text("")
    # The detached program ends by itself (an alarm), so the row leaves nothing running.  With its
    # environment emptied the editor cannot know it for the command's on any system.
    detach = "import os, signal; os.setsid(); signal.alarm(120); signal.pause()"
    eng, xwperc = _web_engine(tmp_path, "TOOL run_command env -i python3 -c '%s' %s & touch %s; wait" % (detach, held, began))
    with _web_session(tmp_path, eng, XWPE_AI_CONTAIN_FORCE="none") as s:
        _start_task(s)
        assert wait_until(s, eng.still_there, 15, what="the stand-in to run")
        assert eng.open_gate(s, eng.more), "the first step never waited"
        assert wait_until(s, lambda: began.exists() and _running(str(held)), 30, what="the command"), \
            "\n".join(s.display())
        _turn_the_web(s, xwperc, "off")
        assert wait_until(s, lambda: _starts(eng) == 2 and eng.still_there(), 30, what="the task to go on"), \
            "\n".join(s.display())
        assert _running(str(held)), "the row's premise: the detached program runs on"
        prompts = eng.prompts.read_text()
        screen = "\n".join(pane_text_with_history(s, [UNSANDBOXED, "goes on without the web"]))
    assert UNSANDBOXED in prompts, "the model was not told the truth:\n" + prompts
    assert UNSANDBOXED in screen, "the pane does not say so:\n" + screen
    assert "goes on without the web" not in screen, screen


@pytest.mark.parametrize("kind,start", [("task", _start_task), ("chat", _start_chat)])
# @scenario SC-ai-sandbox-webswitch-17
def test_the_web_turned_off_gives_up_the_page_being_fetched(tmp_path, kind, start):
    server = socket.socket()                     # it takes the connection and never answers
    server.bind(("127.0.0.1", 0))
    server.listen(1)
    server.settimeout(0)
    eng, xwperc = _web_engine(tmp_path, "TOOL web_fetch http://127.0.0.1:%d/page" % server.getsockname()[1])
    taken = []

    def connected():
        try:
            taken.append(server.accept()[0])
        except BlockingIOError:
            return False
        return True

    def closed():
        try:
            while taken[0].recv(4096, socket.MSG_DONTWAIT):
                pass
        except BlockingIOError:
            return False
        return True

    with server, _web_session(tmp_path, eng) as s:
        start(s)
        assert wait_until(s, eng.still_there, 15, what="the stand-in to run")
        assert eng.open_gate(s, eng.more), "the first step never waited"
        assert wait_until(s, connected, 30, what="the fetch"), "\n".join(s.display())
        _turn_the_web(s, xwperc, "off")
        assert wait_until(s, closed, 20, what="the fetch to be given up"), "\n".join(s.display())
        assert wait_until(s, lambda: _starts(eng) == 2 and eng.still_there(), 30, what="%s to go on" % kind), \
            "\n".join(s.display())
        assert ENDED_PAGE in eng.prompts.read_text(), "the model was not told:\n" + eng.prompts.read_text()
        screen = "\n".join(pane_text_with_history(s, [ENDED_PAGE]))
        taken[0].close()
    assert ENDED_PAGE in screen, "the pane does not say so:\n" + screen


# @scenario SC-ai-sandbox-webswitch-13
def test_a_reply_started_without_the_web_goes_on_when_the_switch_is_turned(tmp_path):
    eng, xwperc = _engine_waiting(tmp_path, web_at_start=False)
    with WpeSession(str(tmp_path), SEED, env_extra=eng.env()) as s:
        _start_chat(s)
        assert wait_until(s, eng.pid.exists, 15, what="the stand-in claude to be started")
        _turn_the_web(s, xwperc, "on")
        _turn_the_web(s, xwperc, "off")
        done = lambda: "chat done" in _trace(tmp_path)
        assert eng.open_gate(s, eng.more, until=done), "the engine was ended"
        assert wait_until(s, done, 30, what="the end of the turn")
        screen = "\n".join(s.display())
    assert eng.did_more.exists() and REPLY in screen, "the reply was stopped:\n" + screen


# @scenario SC-ai-contain-p4b-env
def test_the_web_turned_on_while_the_engine_runs_does_not_let_a_web_tool_pass(tmp_path):
    """The request was made with the web off and denied the web tools: an engine that lists one anyway is
    refused, though the switch is on by the time its record comes."""
    screen = _ask_turning_the_web(tmp_path, ["Read", "WebSearch"], web_at_start=False)
    assert REPLY not in screen, "a web tool passed because the switch was turned meanwhile:\n" + screen
    assert "WebSearch" in screen, "the pane does not say which tool:\n" + screen


# @scenario SC-ai-contain-p4b-env
def test_the_one_shot_asks_for_the_event_stream(tmp_path):
    screen, argv, trace = _ask(tmp_path, _record())
    assert "--output-format stream-json" in argv and "--verbose" in argv, argv
    assert REPLY in screen, "a clean start gave no answer:\n" + screen


# @scenario SC-ai-contain-p4b-env
def test_an_engine_that_started_with_a_tool_the_editor_refused_gives_no_answer(tmp_path):
    screen, argv, trace = _ask(tmp_path, _record(tools=["Read", "WebSearch"]))
    assert REPLY not in screen, "the answer of an engine that started with a refused tool was shown:\n" + screen
    assert "WebSearch" in screen, "the pane does not say which tool:\n" + screen
    assert "claudecli init refused" in trace, trace


# @scenario SC-ai-contain-p4b-env
@pytest.mark.parametrize("tool", ["Write", "Edit", "MultiEdit", "NotebookEdit", "Bash"])
def test_every_tool_the_text_only_request_denies_is_refused_when_the_engine_starts_with_it(tmp_path, tool):
    """The gate reads the one list the request's --disallowedTools is made from, not a list of its own."""
    screen, argv, trace = _ask(tmp_path, _record(tools=["Read", tool]))
    assert tool in argv, "the request does not deny %s: %s" % (tool, argv)
    assert REPLY not in screen, "the answer of an engine that started with %s was shown:\n%s" % (tool, screen)
    assert tool in screen, "the pane does not say which tool:\n" + screen


# @scenario SC-ai-contain-p4b-env
def test_with_the_web_on_at_the_start_a_web_tool_is_what_was_asked_for(tmp_path):
    """The switch is read when the request is made: the engine started with the web on may list its web tools."""
    screen, argv, trace = _ask(tmp_path, _record(tools=["Read", "WebSearch"]), web="1")
    assert REPLY in screen, "the web was on when the request was made, and its answer was thrown away:\n" + screen


# @scenario SC-ai-contain-p4b-env
def test_an_engine_with_a_refused_tool_is_ended_at_its_first_record(tmp_path):
    """The refusal comes with the first record, not with the end of the reply: the engine is ended there.  The
    stand-in waits at its second gate, which this row never opens, so only the editor can end it."""
    eng = Engine(tmp_path, _record(tools=["Read", "WebSearch"]))
    with WpeSession(str(tmp_path), SEED, env_extra=eng.env(XWPE_AI_WEB="0")) as s:
        _start_chat(s)
        assert wait_screen(s, "WebSearch", GATE_WAIT_S), "the refusal never came:\n" + "\n".join(s.display())
        assert eng.pid.exists(), "the engine never started"
        assert wait_until(s, lambda: not eng.still_there(), GATE_WAIT_S, what="the engine to be ended"), \
            "the engine was left running after its start-up record"
    assert not eng.did_more.exists(), "the engine went on after its start-up record"


# @scenario SC-ai-contain-p4b-env
def test_an_engine_that_started_in_a_looser_mode_gives_no_answer(tmp_path):
    screen, argv, trace = _ask(tmp_path, _record(permissionMode="bypassPermissions"))
    assert REPLY not in screen, "the answer of an engine in a looser mode was shown:\n" + screen
    assert "bypassPermissions" in screen, "the pane does not say which mode:\n" + screen


# @scenario SC-ai-contain-p4b-env
def test_a_server_of_the_users_own_is_told_in_the_trace_and_the_answer_comes(tmp_path):
    screen, argv, trace = _ask(tmp_path, _record(mcp_servers=[{"name": "mine", "status": "connected"}]))
    assert REPLY in screen, "the engine's own server stopped the answer:\n" + screen
    assert "claudecli init note" in trace and "mine" in trace, trace
