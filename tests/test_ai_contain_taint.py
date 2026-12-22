"""Text the assistant read turns the outward leg into a question, once per host.

A file in the workspace may carry words an attacker wrote.  Once the assistant
has read one, a web fetch or search the user did not type asks, at every dial
including auto, naming the host it would reach and what was read before.  A y
covers that host for the rest of the run, so the next request to it does not
ask again; a run that read nothing, a request the user typed, and a run with
the web switch off never ask.

The model's side is the mock backend, the web is a loopback server that
records every request, and the answers are keys in the pane.
"""
import textwrap

import pytest
from build_config import requires
from test_ai_chat_web import _chat, _mock_env, _search_url, _seed_xwperc, _web_server
from test_ai_host_dial_and_interrupt import _perm_env
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace

pytestmark = requires("enable-ai")

READ = "TOOL read_file notes.txt"
ASKED = "after reading file notes.txt"
HOST_WORDS = "may have asked for this"
RUN_WORDS = "for the rest of the run"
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


def _agent_commands(tmp_path, commands, web="on", answers=()):
    """Run the agent at auto: read notes.txt (unless @commands starts with None), then each command; answer
    the n-th question with answers[n].  Returns the pane text at the end."""
    _setup(tmp_path, 9, web=web)
    turns = [READ] if commands[0] is not None else []
    turns += ["TOOL run_command " + c for c in commands if c is not None]
    env = _mock_env(tmp_path, "@@TURN@@".join(turns + ["DONE " + ANSWER]), policy="auto")
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("do it"); s.key("\r", delay=1.0)
        for n, key in enumerate(answers, 1):
            assert wait_trace(s, trace, COMMAND_TRACE, 20, count=n), \
                "question %d was not put:\n%s" % (n, "\n".join(s.display()))
            s.key(key, delay=1.0)
        assert wait_screen(s, ANSWER, tmo=30), "the run did not end:\n" + "\n".join(s.display())
        return "\n".join(s.display()), trace.read_text()


# @scenario SC-ai-sandbox-taint-12
def test_a_command_with_the_web_on_asks_after_a_read_under_auto_and_y_runs_it(tmp_path):
    screen, trace = _agent_commands(tmp_path, ["printf x > ran1"], answers=["y"])
    assert (tmp_path / "ran1").exists(), "y did not run the command:\n" + trace[-600:]
    assert COMMAND_TRACE in trace, trace[-600:]


# @scenario SC-ai-sandbox-taint-13
def test_n_does_not_run_the_command(tmp_path):
    screen, trace = _agent_commands(tmp_path, ["printf x > ran1"], answers=["n"])
    assert not (tmp_path / "ran1").exists(), "a denied command ran"
    assert "[agent] denied: run_command printf x > ran1" in trace or "agent deny run_command" in trace, trace[-600:]


# @scenario SC-ai-sandbox-taint-14
def test_a_command_asks_every_time_not_once_per_host(tmp_path):
    screen, trace = _agent_commands(tmp_path, ["printf a > ran1", "printf b > ran2"], answers=["y", "y"])
    assert trace.count(COMMAND_TRACE) == 2, "the second command was not asked:\n" + trace[-600:]
    assert (tmp_path / "ran1").exists() and (tmp_path / "ran2").exists()


# @scenario SC-ai-sandbox-taint-15
def test_a_command_asks_nothing_before_a_read_or_with_the_web_off(tmp_path):
    screen, trace = _agent_commands(tmp_path, [None, "printf x > ran1"])
    assert (tmp_path / "ran1").exists() and COMMAND_TRACE not in trace, "a run that read nothing was asked"
    other = tmp_path / "off"
    other.mkdir()
    screen, trace = _agent_commands(other, ["printf x > ran1"], web="off")
    assert (other / "ran1").exists() and "taint asks" not in trace, "a run with the web off was asked"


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
