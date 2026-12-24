"""The one-shot request of the Claude CLI is judged by what the engine says it started with.

`claude -p --output-format json` writes one object with no start-up record, so the gate the hosted agent has
(we_ai_hostinit.c) saw nothing of a one-shot chat, edit or completion.  The request now asks for the event
stream, and its first record, the engine's own account of its tools and permission mode, is judged: an engine
that started with a tool the editor refused, or a looser permission mode, gives no answer and the pane says why.
The stand-in below writes the records a real engine writes.
"""
import json
import os

from build_config import requires
from wpe_driver import WpeSession, ALT, wait_until, wait_screen

pytestmark = requires("enable-ai")

REPLY = "the stand-in's answer, shown only when its start was clean"
ASKED = "hello"
PAUSE_S = 4                    # how long the stand-in waits after its start-up record before it does more
SEED = "int main(void){return 0;}\n"


def _record(**fields):
    base = {"type": "system", "subtype": "init", "tools": ["Read", "Grep"], "mcp_servers": [],
            "plugins": [], "permissionMode": "default"}
    base.update(fields)
    return base


def _stand_in(tmp_path, init):
    """A `claude` that writes @init, then an assistant record, then the result, as stream-json lines; it also
    keeps the words it was started with."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    argv = tmp_path / "argv.txt"
    stub = bindir / "claude"
    lines = [json.dumps(init),
             json.dumps({"type": "assistant", "message": {"id": "m1", "usage": {"input_tokens": 1}}}),
             json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": REPLY})]
    # The start-up record first, then a pause, then what the engine does next (it leaves a mark), then the rest.
    stub.write_text("#!/bin/sh\necho \"$*\" > %s\ncat > /dev/null\ncat <<'EOF_FIRST'\n%s\nEOF_FIRST\nsleep %s\n"
                    "touch %s\ncat <<'EOF_RECORDS'\n%s\nEOF_RECORDS\n"
                    % (argv, lines[0], PAUSE_S, tmp_path / "did-more", "\n".join(lines[1:])))
    stub.chmod(0o755)
    return bindir, argv


def _ask(tmp_path, init, web="0"):
    bindir, argv = _stand_in(tmp_path, init)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "default",
           "XWPE_AI_WEB": web, "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
           "XWPE_AI_CONTAIN_PATH_ALLOW": str(bindir)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("a")
        s.key(ASKED)
        s.key("\r", delay=1.0)
        assert wait_until(s, argv.exists, 15, what="the stand-in claude to be started")
        wait_until(s, lambda: "chat done" in _trace(tmp_path), 15, what="the end of the turn")
        screen = "\n".join(s.display())
    return screen, argv.read_text(), _trace(tmp_path)


def _trace(tmp_path):
    path = tmp_path / "ai.trace"
    return path.read_text() if path.exists() else ""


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
def test_an_engine_with_a_refused_tool_is_ended_at_its_first_record(tmp_path):
    """The refusal comes with the first record, not with the end of the reply: the engine is ended there, so what
    it would have done after it (the stand-in's mark, a pause later) never happens."""
    bindir, argv = _stand_in(tmp_path, _record(tools=["Read", "WebSearch"]))
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "default", "XWPE_AI_WEB": "0",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace"), "PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
           "XWPE_AI_CONTAIN_PATH_ALLOW": str(bindir)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("a")
        s.key(ASKED)
        s.key("\r", delay=1.0)
        assert wait_screen(s, "WebSearch", PAUSE_S - 1), "the refusal did not come before the engine's pause ended:\n" \
            + "\n".join(s.display())
        s._drain(PAUSE_S + 2)
    assert not (tmp_path / "did-more").exists(), "the engine went on after its start-up record"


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
