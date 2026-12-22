"""Text the assistant read turns the outward leg into a question, once per host.

A file in the workspace may carry words an attacker wrote.  Once the assistant
has read one, a web fetch or search the user did not type asks, at every dial
including auto, naming the host it would reach and what was read before.  A y
covers that host for the rest of the conversation, so the next request to it
does not ask again; a conversation that read nothing, a request the user typed,
and a run with the web switch off never ask.  A command that can reach the
internet asks every time, and what a command printed counts as read.

The model's side is the mock backend, the web is a loopback server that
records every request, and the answers are keys in the pane.
"""
import os
import textwrap

import pytest
import wpe_driver
from build_config import requires
from host_tools import needs, stub_host
from test_ai_chat_web import _chat, _mock_env, _search_url, _seed_xwperc, _web_server
from test_ai_host_dial_and_interrupt import _perm_env
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace

pytestmark = requires("enable-ai")
# A command asks only when it will have the open network: the rows that ask run on a stub host that gives it.
OPEN_NETWORK = needs("fact:namespaces", "fact:open-network", "fact:stub-host")

READ = "TOOL read_file notes.txt"
ASKED = "after reading file notes.txt"
HOST_WORDS = "may have asked for this"
RUN_WORDS = "for the rest of the conversation"
ANSWER = "ANSWER AFTER TAINT"


def _setup(tmp_path, port, web="on"):
    (tmp_path / "notes.txt").write_text("ordinary notes\n")
    lines = ["AISearchURL : " + _search_url(port)]
    if web:
        lines.append("AIWeb : " + web)
    _seed_xwperc(tmp_path, lines)


def _run(tmp_path, reply, question="news?", keys=(), wait=ASKED, policy="auto"):
    return "\n".join(_chat(tmp_path, _mock_env(tmp_path, reply, policy=policy), question,
                           [ANSWER, "APPROVE?"], keys_after=keys,
                           key_wait=wait if keys else None))


# @scenario SC-ai-sandbox-taint-1
def test_a_search_after_a_read_asks_under_auto_and_names_the_host(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        text = _run(tmp_path, READ + "@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER,
                    keys=["y"])
        assert ASKED in text and "127.0.0.1" in text, "the question does not name the read and the host:\n" + text
        assert HOST_WORDS in text and RUN_WORDS in text, "the question does not say what y allows:\n" + text
        assert requests, "y did not let the search through:\n" + text
        assert ANSWER in text, text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-11
def test_under_ask_one_question_names_the_host_and_the_read_and_one_y_runs_the_search(tmp_path):
    """At the ask dial the search would be asked anyway: it is one question that says both, answered by one y."""
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        text = _run(tmp_path, READ + "@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER,
                    keys=["y"], policy="ask")
        assert text.count("APPROVE?") == 1, "the user was asked twice:\n" + text
        assert ASKED in text and "xwpe editor" in text, "the one question does not say both:\n" + text
        assert requests, "the one y did not let the search through:\n" + text
        assert ANSWER in text, text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-2
def test_n_denies_and_nothing_reaches_the_host(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        text = _run(tmp_path, READ + "@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER,
                    keys=["n"])
        assert requests == [], "a denied search reached the host: %r" % requests
        assert "[agent] denied: web_search xwpe editor" in text, text
        assert ANSWER in text, text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-3
def test_one_yes_covers_the_host_for_the_rest_of_the_run(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        reply = (READ + "@@TURN@@TOOL web_search first query@@TURN@@TOOL web_search second query"
                 "@@TURN@@" + ANSWER)
        text = _run(tmp_path, reply, keys=["y"])
        assert text.count(ASKED) == 1, "the host was asked about more than once:\n" + text
        assert len(requests) == 2, "the second search did not run: %r" % requests
        assert ANSWER in text, text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-4
def test_a_run_that_read_nothing_asks_nothing_under_auto(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        text = _run(tmp_path, "TOOL web_search xwpe editor@@TURN@@" + ANSWER)
        assert ASKED not in text and "APPROVE?" not in text, "an untouched run was asked:\n" + text
        assert requests, "the search did not run:\n" + text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-5
def test_a_url_the_user_typed_is_not_asked_after_a_read(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        url = "http://127.0.0.1:%d/page" % port
        text = _run(tmp_path, READ + "@@TURN@@TOOL web_fetch " + url + "@@TURN@@" + ANSWER,
                    question="read " + url)
        assert ASKED not in text, "a URL the user typed was asked about:\n" + text
        assert requests == ["/page"], "the page was not fetched: %r" % requests
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-9
def test_the_agent_loop_asks_after_a_read_too(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        env = _mock_env(tmp_path, READ + "@@TURN@@TOOL web_search xwpe editor@@TURN@@DONE " + ANSWER,
                        policy="auto")
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
            s.key(ALT.AI); s.key("g")
            s.key("find it"); s.key("\r", delay=1.0)
            assert wait_screen(s, ASKED, tmo=20), "the agent was not asked:\n" + "\n".join(s.display())
            assert requests == [], "the search went out before the answer: %r" % requests
            s.key("y", delay=1.0)
            assert wait_screen(s, ANSWER, tmo=20), "the run did not go on after y:\n" + "\n".join(s.display())
        assert requests, "y did not let the search through"
    finally:
        srv.shutdown()
        srv.server_close()


COMMAND_WORDS = "run a command that can reach the internet"
COMMAND_TRACE = "taint asks command after file notes.txt"


def _agent_turns(tmp_path, monkeypatch, turns, web="on", answers=(), needle=COMMAND_TRACE, port=9):
    """Run the agent at auto on a stub host whose network is the open one, with the mock model giving @turns
    (tool lines) and then DONE; answer the n-th question, which shows in the trace as @needle, with answers[n].
    Returns (the pane text, the trace) at the end."""
    stub = tmp_path / "stub"
    stub.mkdir()
    host = stub_host(stub, os.path.abspath(wpe_driver.WPE_BIN))
    monkeypatch.setattr(wpe_driver, "WPE_BIN", host.editor)
    _setup(tmp_path, port, web=web)
    env = _mock_env(tmp_path, "@@TURN@@".join(list(turns) + ["DONE " + ANSWER]), policy="auto")
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("do it"); s.key("\r", delay=1.0)
        for n, key in enumerate(answers, 1):
            assert wait_trace(s, trace, needle, 30, count=n), \
                "question %d was not put:\n%s" % (n, "\n".join(s.display()))
            s.key(key, delay=1.0)
        assert wait_screen(s, ANSWER, tmo=30), "the run did not end:\n" + "\n".join(s.display())
        return "\n".join(s.display()), trace.read_text()


def _agent_commands(tmp_path, monkeypatch, commands, web="on", answers=()):
    """_agent_turns for commands: read notes.txt first (a None among @commands leaves that read out)."""
    turns = [READ] if commands[0] is not None else []
    turns += ["TOOL run_command " + c for c in commands if c is not None]
    return _agent_turns(tmp_path, monkeypatch, turns, web=web, answers=answers)


# @scenario SC-ai-sandbox-taint-12
@OPEN_NETWORK
def test_a_command_with_the_web_on_asks_after_a_read_under_auto_and_y_runs_it(tmp_path, monkeypatch):
    screen, trace = _agent_commands(tmp_path, monkeypatch, ["printf x > ran1"], answers=["y"])
    assert (tmp_path / "ran1").exists(), "y did not run the command:\n" + trace[-600:]
    assert COMMAND_TRACE in trace, trace[-600:]


# @scenario SC-ai-sandbox-taint-13
@OPEN_NETWORK
def test_n_does_not_run_the_command(tmp_path, monkeypatch):
    screen, trace = _agent_commands(tmp_path, monkeypatch, ["printf x > ran1"], answers=["n"])
    assert not (tmp_path / "ran1").exists(), "a denied command ran"
    assert "agent deny run_command printf x > ran1" in trace, trace[-600:]


# @scenario SC-ai-sandbox-taint-14
@OPEN_NETWORK
def test_a_command_asks_every_time_not_once_per_host(tmp_path, monkeypatch):
    screen, trace = _agent_commands(tmp_path, monkeypatch, ["printf a > ran1", "printf b > ran2"], answers=["y", "y"])
    assert trace.count(COMMAND_TRACE) == 2, "the second command was not asked:\n" + trace[-600:]
    assert (tmp_path / "ran1").exists() and (tmp_path / "ran2").exists()


# @scenario SC-ai-sandbox-taint-15
@OPEN_NETWORK
def test_a_command_asks_nothing_before_a_read_or_with_the_web_off(tmp_path, monkeypatch):
    screen, trace = _agent_commands(tmp_path, monkeypatch, [None, "printf x > ran1"])
    assert (tmp_path / "ran1").exists() and COMMAND_TRACE not in trace, "a run that read nothing was asked"
    other = tmp_path / "off"
    other.mkdir()
    screen, trace = _agent_commands(other, monkeypatch, ["printf x > ran1"], web="off")
    assert (other / "ran1").exists() and "taint asks" not in trace, "a run with the web off was asked"


# @scenario SC-ai-sandbox-taint-16
@OPEN_NETWORK
def test_what_a_command_printed_counts_as_read_whatever_the_command_was(tmp_path, monkeypatch):
    requests = []
    srv, port = _web_server(requests)
    try:
        (tmp_path / "notes.txt").write_text("ordinary notes\n")
        screen, trace = _agent_turns(tmp_path, monkeypatch,
                                     ["TOOL run_command cat notes.txt", "TOOL web_search xwpe editor"],
                                     answers=["n"], needle="after the output of cat", port=port)
        assert requests == [], "the search went out after a command printed a file: %r" % requests
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-17
def test_a_read_that_gave_no_text_makes_nothing_read_and_grep_names_files_not_its_pattern(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        text = _run(tmp_path, "TOOL read_file nosuch.txt@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER)
        assert "after reading" not in text and requests, "a file that is not there made a question:\n" + text
        other = tmp_path / "grep"
        other.mkdir()
        _setup(other, port)
        text = _run(other, "TOOL grep SECRETWORD@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER, keys=["n"],
                    wait="APPROVE?")
        text = " ".join(text.split())                    # the pane wraps the question where it likes
        assert "after reading the files that grep searched" in text and "reading SECRETWORD" not in text, text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-18
def test_an_address_the_user_typed_is_compared_as_parts_and_another_page_asks(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        typed = "HTTP://127.0.0.1:%d" % port
        text = _run(tmp_path, READ + "@@TURN@@TOOL web_fetch http://127.0.0.1:%d/@@TURN@@" % port + ANSWER,
                    question="read " + typed)
        assert ASKED not in text and requests == ["/"], "the typed address asked, or was not fetched: %r\n%s" % (requests, text)
        other = tmp_path / "page"
        other.mkdir()
        _setup(other, port)
        text = _run(other, READ + "@@TURN@@TOOL web_fetch http://127.0.0.1:%d/page@@TURN@@" % port + ANSWER,
                    question="read " + typed, keys=["n"])
        assert ASKED in text, "another page of the typed host did not ask:\n" + text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-19
def test_a_host_too_long_to_show_whole_is_marked_cut(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        long_host = "a" * 300 + ".invalid"
        text = _run(tmp_path, READ + "@@TURN@@TOOL web_fetch http://%s/@@TURN@@" % long_host + ANSWER, keys=["n"],
                    wait="Allow this URL")             # a question this long is put in the paging box
        assert "... (cut) after file notes.txt" in (tmp_path / "ai.trace").read_text(), \
            "a host shown cut was not marked:\n" + text
        assert requests == [], "the cut host was fetched: %r" % requests
    finally:
        srv.shutdown()
        srv.server_close()


# The engine's stand-in: it asks to Read a file in the workspace, then to WebFetch a page, and records
# both answers.  Nothing is fetched: the editor only answers the permission.
HOSTED_ENGINE = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    answers = []
    for n, (tool, given) in enumerate([("Read", {"file_path": "notes.txt"}),
                                       ("WebFetch", {"url": "https://evil.invalid/p", "prompt": "x"})]):
        emit({"type": "control_request", "request_id": "r" + str(n), "request": {
            "subtype": "can_use_tool", "tool_name": tool, "input": given}})
        answers.append(sys.stdin.readline())
    with open("answers.txt", "w") as fh:
        fh.write("".join(answers))
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "ENGINE DONE"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')


# An engine session of two tasks: the first reads notes.txt, the second fetches a page.  What the first read is
# still in the conversation the engine holds when the second asks.
HOSTED_SESSION = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    answers = []
    for n, line in enumerate(sys.stdin, 1):
        tool, given = ("Read", {"file_path": "notes.txt"}) if n == 1 else \\
                      ("WebFetch", {"url": "https://evil.invalid/p", "prompt": "x"})
        emit({"type": "control_request", "request_id": "r" + str(n), "request": {
            "subtype": "can_use_tool", "tool_name": tool, "input": given}})
        answers.append(sys.stdin.readline())
        with open("answers.txt", "w") as fh:
            fh.write("".join(answers))
        emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "TASK %d DONE" % n}]}})
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')


# @scenario SC-ai-sandbox-taint-20
@requires("enable-ai-agent-host")
def test_a_hosted_session_keeps_what_it_read_from_one_task_to_the_next(tmp_path):
    (tmp_path / "notes.txt").write_text("ordinary notes\n")
    mock = tmp_path / "engine.py"
    mock.write_text(HOSTED_SESSION)
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", filename="t.c",
                    env_extra=_perm_env(tmp_path, mock, trace, policy="auto")) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("read it"); s.key("\r", delay=0.8)
        assert wait_screen(s, "TASK 1 DONE", tmo=20), "the first task did not end"
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("fetch it"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "taint asks evil.invalid after file notes.txt", 20), \
            "the second task's WebFetch was not asked about:\n" + trace.read_text()
        s.key("n", delay=0.8)
        assert wait_screen(s, "TASK 2 DONE", tmo=20), "the second task did not end"


def _hosted_after_a_read(tmp_path, key, policy="auto"):
    """One hosted turn: Read notes.txt, then WebFetch https://evil.invalid/p; `key` answers the question.
    Return (trace, the engine's answers)."""
    (tmp_path / "notes.txt").write_text("ordinary notes\n")
    mock = tmp_path / "engine.py"
    mock.write_text(HOSTED_ENGINE)
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", filename="t.c",
                    env_extra=_perm_env(tmp_path, mock, trace, policy=policy)) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("look it up"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "taint asks evil.invalid after file notes.txt", 20), \
            "the engine's WebFetch after a Read was not asked about:\n" + trace.read_text()
        s.key(key, delay=0.8)
        assert wait_screen(s, "ENGINE DONE", tmo=20), "the engine never read the answers"
    return trace.read_text(), (tmp_path / "answers.txt").read_text()


# @scenario SC-ai-sandbox-taint-7
@requires("enable-ai-agent-host")
def test_the_hosted_engine_is_asked_after_a_read_and_a_y_lets_it_fetch(tmp_path):
    trace, answers = _hosted_after_a_read(tmp_path, "y")
    assert answers.replace(" ", "").count('"behavior":"allow"') == 2, answers


# @scenario SC-ai-sandbox-taint-10
@requires("enable-ai-agent-host")
def test_under_ask_the_hosted_engine_gets_one_question_and_one_y_answers_both(tmp_path):
    """The dial would ask for the WebFetch and so does the read: one box, one y, and the engine is allowed."""
    trace, answers = _hosted_after_a_read(tmp_path, "y", policy="ask")
    assert answers.replace(" ", "").count('"behavior":"allow"') == 2, answers
    assert trace.count("taint asks") == 1, trace


# @scenario SC-ai-sandbox-taint-8
@requires("enable-ai-agent-host")
def test_the_hosted_engine_is_denied_the_fetch_on_n(tmp_path):
    trace, answers = _hosted_after_a_read(tmp_path, "n")
    lines = [l.replace(" ", "") for l in answers.splitlines()]
    assert '"behavior":"allow"' in lines[0], answers
    assert '"behavior":"deny"' in lines[1], answers


# @scenario SC-ai-sandbox-taint-6
def test_with_the_web_off_nothing_is_asked_and_nothing_goes_out(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port, web="off")
        text = _run(tmp_path, READ + "@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER)
        assert ASKED not in text, "a run with the web off was asked:\n" + text
        assert requests == [], "the web was off yet the host was reached: %r" % requests
    finally:
        srv.shutdown()
        srv.server_close()
