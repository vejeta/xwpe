"""A hosted engine's first event is judged against what the editor asked for.

The engine is a stand-in script that reads the user's turn and answers with a `system/init` event.  It is either a
program named `claude`, which the editor starts with its own flags (the built-in engine), or a command of the user's
own (XWPE_AI_HOST_CMD), which the editor runs as it was written.

For the built-in engine, an init that names a looser permission mode ends the engine itself: the stand-in waits on a
named pipe of the test after its init, so a refused one has no reader left, nothing can be let go, and no file is
written.  The editor asked a command of the user's own for nothing, so what its init names is told and the session
goes on.  An MCP server of the engine's own settings is told in one line, once; so is another working folder of the
built-in engine.  A field the editor does not know is ignored.
"""
import errno
import json
import os

import pytest

from build_config import requires
from wpe_driver import ALT, WpeSession, pane_text_with_history, wait_screen, wait_trace

pytestmark = requires("enable-ai-agent-host")

TEXT = "int main(void){return 0;}\n"
WROTE = "wrote-after-init.txt"
GATE = "gate"
TURN_WAIT_S = 12
FOLDER_SHOWN_MAX = 120    # the letters of a folder's name that a sentence shows
MOCK = r'''
import json, sys
INIT = json.loads(%r)
sys.stdin.readline()
print(json.dumps(INIT), flush=True)
open(%r, "rb").read(1)
open(%r, "w").write("x")
print(json.dumps({"type": "assistant", "message": {"content": [{"type": "text", "text": "AFTER-INIT-TEXT"}]}}), flush=True)
print(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": "done"}), flush=True)
sys.stdin.readline()
'''
# One turn per line read: the record of that turn, then its answer.
TURNS_MOCK = r'''
import json, sys
RECORDS = json.loads(%r)
for turn, record in enumerate(RECORDS, 1):
    if not sys.stdin.readline():
        break
    print(json.dumps(record), flush=True)
    print(json.dumps({"type": "assistant", "message": {"content": [{"type": "text", "text": "TURN-%%d-TEXT" %% turn}]}}), flush=True)
    print(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": "done"}), flush=True)
sys.stdin.readline()
'''


def _record(**fields):
    base = {"type": "system", "subtype": "init"}
    base.update(fields)
    return base


def _env(tmp_path, script, own):
    """The editor's environment for the stand-in @script: a command of the user's own (@own), else a program named
    `claude` that the editor starts itself.  The web switch is off."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_WEB": "0",
           "XWPE_AI_TRACE": str(tmp_path / "h.trace")}
    if own:
        mock = tmp_path / "mock_init.py"
        mock.write_text(script)
        env["XWPE_AI_HOST_CMD"] = "exec python3 %s" % mock      # exec: the engine is the child itself
    else:
        folder = tmp_path / "bin"
        folder.mkdir()
        claude = folder / "claude"
        claude.write_text("#!/usr/bin/env python3\n" + script)
        claude.chmod(0o755)
        env["PATH"] = str(folder) + ":" + os.environ.get("PATH", "")
        env["XWPE_AI_CONTAIN_PATH_ALLOW"] = str(folder)
    return env


def _send(s, goal):
    s._drain(0.5)
    s.key(ALT.AI)
    s.key("g")
    s._drain(0.5)
    s.key(goal)
    s.key("\r", delay=0.8)


def _let_go(tmp_path):
    """Let the stand-in work on.  False when nothing reads the pipe any more (the engine is gone)."""
    try:
        fd = os.open(str(tmp_path / GATE), os.O_WRONLY | os.O_NONBLOCK)
    except OSError as e:
        if e.errno == errno.ENXIO:
            return False
        raise
    os.write(fd, b"x")
    os.close(fd)
    return True


def _run(tmp_path, init, shown, let_go_after_shown, own=True):
    """Start the engine; wait for @shown; let the engine go (before when the row wants its text, after else)."""
    os.mkfifo(str(tmp_path / GATE))
    env = _env(tmp_path, MOCK % (json.dumps(init), GATE, WROTE), own)
    with WpeSession(str(tmp_path), TEXT, env_extra=env, filename="t.c") as s:
        _send(s, "hello")
        if not let_go_after_shown:
            fd = os.open(str(tmp_path / GATE), os.O_WRONLY)      # blocks until the engine reads the pipe
            os.write(fd, b"x")
            os.close(fd)
        found = wait_screen(s, shown, tmo=8)
        went = _let_go(tmp_path) if let_go_after_shown else True
        s._drain(1.5)
        return found, went, "\n".join(s.display())


def _turns(tmp_path, records, needles, own=True):
    """One turn for each of @records; the pane's text, paged back until it shows every one of @needles."""
    env = _env(tmp_path, TURNS_MOCK % json.dumps(records), own)
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), TEXT, env_extra=env, filename="t.c") as s:
        for turn in range(1, len(records) + 1):
            _send(s, "goal number %d" % turn)
            assert wait_trace(s, trace, "host result", TURN_WAIT_S, count=turn), \
                "turn %d never ended:\n%s" % (turn, "\n".join(s.display()))
        return "\n".join(pane_text_with_history(s, needles))


# @scenario SC-ai-sandbox-init-1
def test_an_engine_that_started_with_a_looser_mode_is_ended_and_does_no_more_work(tmp_path):
    init = _record(permissionMode="bypassPermissions")
    found, went, screen = _run(tmp_path, init, "bypassPermissions", let_go_after_shown=True, own=False)
    assert found, "the pane did not name the mode:\n" + screen
    assert "AFTER-INIT-TEXT" not in screen, "what the engine said after its init was shown:\n" + screen
    assert not (tmp_path / WROTE).exists(), "the refused engine went on and wrote a file (let go: %s)" % went


# @scenario SC-ai-sandbox-init-1
def test_the_sentence_of_a_refused_start_names_the_agent_once(tmp_path):
    env = _env(tmp_path, TURNS_MOCK % json.dumps([_record(tools=["WebSearch"])]), own=False)
    with WpeSession(str(tmp_path), TEXT, env_extra=env, filename="t.c") as s:
        _send(s, "hello")
        assert wait_trace(s, tmp_path / "h.trace", "host result", TURN_WAIT_S), "\n".join(s.display())
        pane = "\n".join(pane_text_with_history(s, ["[agent] error: the engine started with a tool"]))
    assert "[agent] error: the engine started with a tool" in pane, "the pane did not say why:\n" + pane
    assert "[agent] error: [agent]" not in pane, "the line says twice who speaks:\n" + pane


# @scenario SC-ai-sandbox-init-3
def test_an_mcp_server_of_the_engines_own_settings_is_told_and_the_session_goes_on(tmp_path):
    init = _record(mcp_servers=[{"name": "mine", "status": "connected"}])
    found, _, screen = _run(tmp_path, init, "AFTER-INIT-TEXT", let_go_after_shown=False)
    assert found, "the session did not go on:\n" + screen
    assert "MCP server (mine)" in screen, "the pane did not tell of the server:\n" + screen


# @scenario SC-ai-sandbox-init-2
def test_an_engine_with_a_field_the_editor_does_not_know_starts(tmp_path):
    init = _record(future_field={"x": [1]}, mcp_servers=[], tools=["Read"])
    found, _, screen = _run(tmp_path, init, "AFTER-INIT-TEXT", let_go_after_shown=False)
    assert found, "an engine that only added a field did not start:\n" + screen


# @scenario SC-ai-sandbox-init-1
def test_a_command_of_the_users_own_with_a_web_tool_works(tmp_path):
    line = "your command's engine has WebSearch of its own: the web switch of the editor does not reach it."
    pane = _turns(tmp_path, [_record(tools=["Read", "WebSearch"])], [line, "TURN-1-TEXT"])
    assert "TURN-1-TEXT" in pane, "the user's own command was not let work:\n" + pane
    assert line in pane, "the pane did not tell of the web tool:\n" + pane


# @scenario SC-ai-sandbox-init-1
def test_a_command_the_user_started_in_accept_edits_works(tmp_path):
    line = "your command's engine works in the mode acceptEdits: it may act without asking here."
    pane = _turns(tmp_path, [_record(permissionMode="acceptEdits")], [line, "TURN-1-TEXT"])
    assert "TURN-1-TEXT" in pane, "the user's own command was not let work:\n" + pane
    assert line in pane, "the pane did not tell of the mode:\n" + pane


# @scenario SC-ai-sandbox-init-1
def test_a_command_of_the_users_own_in_qwens_words_is_told(tmp_path):
    """Qwen writes permission_mode, and names its web tools web_search and web_fetch."""
    web = "your command's engine has web_fetch of its own"
    mode = "your command's engine works in the mode yolo"
    pane = _turns(tmp_path, [_record(tools=["read_file", "web_fetch"], permission_mode="yolo")],
                  [web, mode, "TURN-1-TEXT"])
    assert "TURN-1-TEXT" in pane, "the user's own command was not let work:\n" + pane
    assert web in pane, "the pane did not tell of the web tool:\n" + pane
    assert mode in pane, "the pane did not tell of the mode:\n" + pane


# @scenario SC-ai-sandbox-init-3
def test_an_engines_own_server_is_told_once_in_two_turns(tmp_path):
    record = _record(mcp_servers=[{"name": "mine", "status": "connected"}])
    pane = _turns(tmp_path, [record, record], ["goal number 1", "MCP server (mine)", "TURN-1-TEXT", "TURN-2-TEXT"])
    assert "TURN-1-TEXT" in pane and "TURN-2-TEXT" in pane, "a turn gave no answer:\n" + pane
    assert pane.count("MCP server (mine)") == 1, "the server was not told exactly once:\n" + pane


# @scenario SC-ai-sandbox-init-3
def test_another_server_at_the_second_turn_is_told(tmp_path):
    records = [_record(mcp_servers=["first"]), _record(mcp_servers=["second"])]
    pane = _turns(tmp_path, records,
                  ["goal number 1", "MCP server (first)", "MCP server (second)", "TURN-2-TEXT"])
    assert "MCP server (first)" in pane, "the first server was not told:\n" + pane
    assert "MCP server (second)" in pane, "the server that came at the second turn was not told:\n" + pane


# @scenario SC-ai-sandbox-init-1
def test_an_engine_that_works_in_another_folder_is_told(tmp_path):
    folder = str(tmp_path)
    if len(folder) > FOLDER_SHOWN_MAX:                 # a long name keeps its end
        folder = "..." + folder[-FOLDER_SHOWN_MAX:]
    line = "the engine works in /usr, not in %s: a relative path it names is another file here." % folder
    pane = _turns(tmp_path, [_record(cwd="/usr")], [line, "TURN-1-TEXT"], own=False)
    assert "TURN-1-TEXT" in pane, "the session did not go on:\n" + pane
    assert line in pane, "the pane did not name both folders:\n" + pane


# @scenario SC-ai-sandbox-init-3
def test_a_mode_that_comes_back_is_told_again(tmp_path):
    mode = "works in the mode acceptEdits"
    wide = _record(permissionMode="acceptEdits")
    pane = _turns(tmp_path, [wide, _record(permissionMode="default"), wide], ["goal number 1", mode, "TURN-3-TEXT"])
    assert pane.count(mode) == 2, "the mode that came back was not told:\n" + pane


# @scenario SC-ai-sandbox-init-3
def test_what_was_told_is_not_repeated_when_another_line_changes(tmp_path):
    records = [_record(tools=["WebSearch"], mcp_servers=["first"]),
               _record(tools=["WebSearch"], mcp_servers=["second"])]
    pane = _turns(tmp_path, records,
                  ["goal number 1", "MCP server (first)", "MCP server (second)", "TURN-2-TEXT"])
    assert "MCP server (second)" in pane, "the server of the second turn was not told:\n" + pane
    assert pane.count("has WebSearch of its own") == 1, "the line already told was told again:\n" + pane


# @scenario SC-ai-sandbox-init-1
@pytest.mark.parametrize("later", [{"tools": ["WebSearch"]}, {"permissionMode": "acceptEdits"},
                                   {"permission_mode": "yolo"},
                                   {"tools": ["WebFetch"], "cwd": "/usr", "mcp_servers": ["x"]}])
def test_the_built_in_engine_is_ended_at_a_later_record(tmp_path, later):
    """The first record is fine; what a later one names ends the session all the same, also when it claims to be a
    command of the user's own."""
    records = [_record(cwd="/usr", mcp_servers=["x"]), _record(own_command=1, **later)]
    env = _env(tmp_path, TURNS_MOCK % json.dumps(records), own=False)
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), TEXT, env_extra=env, filename="t.c") as s:
        for turn in (1, 2):
            _send(s, "goal number %d" % turn)
            assert wait_trace(s, trace, "host result", TURN_WAIT_S, count=turn), "\n".join(s.display())
        pane = "\n".join(pane_text_with_history(s, ["goal number 1", "[agent] error: the engine started with"]))
    assert "host init refused" in trace.read_text(), trace.read_text()[-1500:]
    assert "TURN-2-TEXT" not in pane, "what the refused engine said was shown:\n" + pane
