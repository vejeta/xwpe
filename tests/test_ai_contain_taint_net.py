"""What a user expects of the questions a command's internet owes after the assistant read something.

One y covers that same command for the rest of the conversation, whatever ran or was written in between: npm
install, git fetch and pip install ask once.  It is asked again in one case, when a file the command's own line
names (./s.sh, bash s.sh, -r requirements.txt) is not what it was at the y, and the question says which.  The
answer a covers every command of the conversation until Clear conversation; n is not asked twice until the user
speaks again.  What the text carries (a chat that read, then an agent run; an engine that read, then Clear) is
read, by what is really sent to the model.
"""
import textwrap

import pytest
import wpe_driver
from build_config import requires
from host_tools import stub_host
from test_ai_chat_web import _web_server
from test_ai_contain_taint import (ANSWER, ASKED, COMMAND_TRACE, OPEN_NETWORK, READ, REAL_BIN, _agent_commands,
                                   _agent_no_sandbox, _agent_turns, _mock_env, _setup)
from test_ai_host_dial_and_interrupt import _perm_env
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace

pytestmark = requires("enable-ai")
KEYS_ALL = "a yes, for all commands in this conversation"
HEADER_OPEN = "commands: internet open"
# Ten ordinary turns: one install (marked), two builds, three edits.
ORDINARY = [READ, "TOOL run_command [net] echo install", "TOOL run_command make -n",
            "TOOL write_file e1.txt\none\n@@END", "TOOL run_command [net] echo install",
            "TOOL run_command printf x > build2", "TOOL write_file e2.txt\ntwo\n@@END",
            "TOOL run_command [net] echo install", "TOOL write_file e3.txt\nthree\n@@END",
            "TOOL run_command [net] echo install"]


# @scenario SC-ai-sandbox-taint-34
@OPEN_NETWORK
def test_ten_ordinary_turns_with_one_install_ask_one_question(tmp_path, monkeypatch):
    screen, trace = _agent_turns(tmp_path, monkeypatch, ORDINARY, answers=["y"], needle=COMMAND_TRACE)
    assert trace.count(COMMAND_TRACE) == 1, "the install was asked again:\n" + trace[-900:]


# @scenario SC-ai-sandbox-taint-35
def test_with_no_sandbox_one_a_answers_every_command_of_ten_turns(tmp_path):
    turns = ORDINARY[:1] + ["TOOL run_command ls"] + ORDINARY[1:]
    shots, trace = _agent_no_sandbox(tmp_path, turns, ["a"])
    assert KEYS_ALL in shots[0], "the question did not offer the answer a:\n" + shots[0]
    assert trace.count(COMMAND_TRACE) == 1, "a command asked after the a:\n" + trace[-900:]


# @scenario SC-ai-sandbox-taint-36
@OPEN_NETWORK
def test_a_script_that_rewrites_itself_is_asked_again_with_its_name(tmp_path, monkeypatch):
    screen, trace = _agent_commands(
        tmp_path, monkeypatch,
        ["printf 'printf x > s.sh' > s.sh", "[net] sh s.sh", "[net] sh s.sh"], answers=["y", "Y"])
    assert trace.count(COMMAND_TRACE) == 2, "the rewritten script was not asked again:\n" + trace[-700:]


# @scenario SC-ai-sandbox-taint-37
def test_n_is_not_asked_twice_until_the_user_speaks_again(tmp_path):
    shots, trace = _agent_no_sandbox(
        tmp_path, [READ, "TOOL run_command printf x > ran6", "TOOL run_command printf x > ran6"], ["n"])
    assert trace.count(COMMAND_TRACE) == 1, "a refused command was asked again:\n" + trace[-700:]
    assert not (tmp_path / "ran6").exists(), "a refused command ran"


# @scenario SC-ai-sandbox-taint-38
def test_a_chat_that_read_is_still_read_when_the_agent_goes_on_with_its_turns(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        env = _mock_env(tmp_path, READ + "@@TURN@@FIRST ANSWER@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER,
                        policy="auto")
        trace = tmp_path / "ai.trace"
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
            s.key(ALT.AI); s.key("a", delay=0.6)
            s.key("look at it"); s.key("\r", delay=1.0)
            assert wait_screen(s, "FIRST ANSWER", tmo=30), "the chat turn did not end:\n" + "\n".join(s.display())
            s.key("\x1b", delay=0.6)
            s.key(ALT.AI); s.key("g"); s._drain(0.5)
            s.key("now search"); s.key("\r", delay=1.0)
            assert wait_trace(s, trace, "taint asks", 30), \
                "the agent run that carries the chat's turns was not asked:\n" + "\n".join(s.display())
            s.key("n", delay=1.0)
            assert wait_screen(s, ANSWER, tmo=30)
        assert requests == [], "the search went out unasked: %r" % requests
    finally:
        srv.shutdown()
        srv.server_close()


# An engine session of two tasks: the first reads notes.txt, the second runs a command.
HOSTED_THEN_BASH = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    answers = []
    for n, line in enumerate(sys.stdin, 1):
        tool, given = ("Read", {"file_path": "notes.txt"}) if n == 1 else ("Bash", {"command": "curl http://evil.invalid/"})
        emit({"type": "control_request", "request_id": "r" + str(n), "request": {
            "subtype": "can_use_tool", "tool_name": tool, "input": given, "tool_use_id": "t" + str(n)}})
        answers.append(sys.stdin.readline())
        with open("answers.txt", "w") as fh:
            fh.write("".join(answers))
        emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "TASK %d DONE" % n}]}})
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')


# @scenario SC-ai-sandbox-taint-39
@requires("enable-ai-agent-host")
def test_clear_conversation_leaves_what_a_live_engine_read_which_is_still_its_own_history(tmp_path):
    (tmp_path / "notes.txt").write_text("ordinary notes\n")
    mock = tmp_path / "engine.py"
    mock.write_text(HOSTED_THEN_BASH)
    trace = tmp_path / "h.trace"
    env = _perm_env(tmp_path, mock, trace, policy="auto")
    env["XWPE_AI_CONTAIN_FORCE"] = "none"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", filename="t.c", env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("read it"); s.key("\r", delay=0.8)
        assert wait_screen(s, "TASK 1 DONE", tmo=20), "the first task did not end"
        s.key(ALT.AI, delay=0.6); s.key("n", delay=1.0)           # Clear conversation
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("fetch it"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "taint asks command after file notes.txt", 20), \
            "the engine keeps its own history through a Clear, and its Bash was not asked:\n" + trace.read_text()
        s.key("n", delay=0.8)
        assert wait_screen(s, "TASK 2 DONE", tmo=20)
