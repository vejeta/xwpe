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
import shutil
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
REAL_BIN = os.path.abspath(wpe_driver.WPE_BIN)       # the editor a stub host starts, whatever an earlier row put in its place

READ = "TOOL read_file notes.txt"
ASKED = "has read file notes.txt"
HOST_WORDS = "could be sent to"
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
QUESTION_SETTLED = ("question settled", "box approve settled")   # the pane's question, the box's: a key after it is read


def taint_questions(trace):
    """The trace's lines for the questions the user got after a read, "taint asks <what> after <source>".  A command
    that no sandbox holds has one line more behind its own, which says so and is no question."""
    return [line for line in trace.splitlines() if "taint asks " in line and " after " in line]


def answer_questions(s, trace, expected):
    """Answer yes to each of the @expected questions of the hosted engine, once it is open and takes keys (y, then Y:
    the same key twice within a second is a held key).  A question that does not come fails here; one more than
    expected leaves the engine waiting, and fails the row's next wait."""
    for n in range(1, expected + 1):
        assert wpe_driver.wait_trace(s, trace, " after ", 30, count=n), "question %d was not put" % n   # "... asks H after file F"
        assert question_settled(s, trace, n), "question %d did not open" % n
        s.key("yY"[(n - 1) % 2], delay=1.0)


def question_settled(s, trace, n, tmo=30):
    """True once the n-th question (in the pane or in the box) is open and takes keys: a key sent before is dropped."""
    def count():
        text = trace.read_text() if trace.exists() else ""
        return sum(text.count(w) for w in QUESTION_SETTLED)
    return wpe_driver.wait_until(s, lambda: count() >= n, tmo=tmo, what="question %d settled" % n)


def _agent_turns(tmp_path, monkeypatch, turns, web="on", answers=(), needle=COMMAND_TRACE, port=9):
    """Run the agent at auto on a stub host whose network is the open one, with the mock model giving @turns
    (tool lines) and then DONE; answer the n-th question, which shows in the trace as @needle, with answers[n].
    Returns (the pane text, the trace) at the end."""
    stub = tmp_path / "stub"
    stub.mkdir()
    host = stub_host(stub, REAL_BIN)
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
            assert question_settled(s, trace, n), "question %d did not open" % n
            s.key(key, delay=1.0)
        assert wait_screen(s, ANSWER, tmo=30), "the run did not end:\n" + "\n".join(s.display())
        return "\n".join(s.display()), trace.read_text()


def _agent_commands(tmp_path, monkeypatch, commands, web="on", answers=()):
    """_agent_turns for commands: read notes.txt first (a None among @commands leaves that read out)."""
    turns = [READ] if commands[0] is not None else []
    turns += ["TOOL run_command " + c for c in commands if c is not None]
    return _agent_turns(tmp_path, monkeypatch, turns, web=web, answers=answers)


PROBE = "python3 net_probe.py --quick dns=192.0.2.3:53"      # `dns: ok` with the open network, `dns: fail ...` closed
NEEDS_NET = 'python3 -c \'import socket; socket.create_connection(("192.0.2.3", 53), 3)\''


def _probe_copied(tmp_path):
    shutil.copyfile(os.path.join(os.path.dirname(os.path.abspath(__file__)), "net_probe.py"),
                    str(tmp_path / "net_probe.py"))


# @scenario SC-ai-sandbox-taint-12
@OPEN_NETWORK
def test_after_a_read_an_unmarked_command_runs_with_the_network_closed_and_asks_nothing(tmp_path, monkeypatch):
    _probe_copied(tmp_path)
    screen, trace = _agent_commands(tmp_path, monkeypatch, ["printf x > ran1", PROBE])
    assert (tmp_path / "ran1").exists() and COMMAND_TRACE not in trace, "an unmarked command was asked:\n" + trace[-500:]
    assert "dns: fail" in trace and "dns: ok" not in trace, "the command had the network after a read:\n" + trace[-500:]


# @scenario SC-ai-sandbox-taint-13
@OPEN_NETWORK
def test_before_a_read_a_command_has_the_network_as_it_always_did(tmp_path, monkeypatch):
    _probe_copied(tmp_path)
    screen, trace = _agent_commands(tmp_path, monkeypatch, [None, PROBE])
    assert "dns: ok" in trace and "taint asks" not in trace, "a run that read nothing lost its network:\n" + trace[-500:]


# @scenario SC-ai-sandbox-taint-14
@OPEN_NETWORK
def test_a_marked_command_asks_shown_whole_and_y_runs_it_with_the_network(tmp_path, monkeypatch):
    _probe_copied(tmp_path)
    screen, trace = _agent_commands(tmp_path, monkeypatch, ["[net] " + PROBE], answers=["y"])
    assert COMMAND_TRACE in trace and "dns: ok" in trace, trace[-600:]


# @scenario SC-ai-sandbox-taint-15
@OPEN_NETWORK
def test_n_does_not_run_a_marked_command_and_one_y_covers_that_same_command_only(tmp_path, monkeypatch):
    screen, trace = _agent_commands(tmp_path, monkeypatch, ["[net] printf x > ran1"], answers=["n"])
    assert not (tmp_path / "ran1").exists(), "a denied command ran"
    assert "agent deny run_command [net] printf x > ran1" in trace, trace[-600:]
    other = tmp_path / "again"
    other.mkdir()
    screen, trace = _agent_commands(other, monkeypatch,
                                    ["[net] printf a > ran1", "[net] printf a > ran1", "[net] printf b > ran2"],
                                    answers=["y", "Y"])         # not the same key twice in a second: that is a held key
    assert trace.count(COMMAND_TRACE) == 2, "the same command asked twice, or another did not ask:\n" + trace[-600:]
    assert (other / "ran1").exists() and (other / "ran2").exists()


# @scenario SC-ai-sandbox-taint-21
@OPEN_NETWORK
def test_a_command_that_failed_for_want_of_the_network_says_so_in_one_line(tmp_path, monkeypatch):
    screen, trace = _agent_commands(tmp_path, monkeypatch, [NEEDS_NET])
    assert "this ran without network; mark it [net] if it needs it" in trace, trace[-600:]


NET_ONCE_TRACE = "net asks command, web off"


# @scenario SC-ai-sandbox-taint-48
@OPEN_NETWORK
def test_with_web_access_off_a_marked_command_asks_and_y_opens_the_network_for_it_alone(tmp_path, monkeypatch):
    """npm install without turning web access on: the command is asked, runs with the network, is not asked again,
    and the command after it, unmarked, has none."""
    _probe_copied(tmp_path)
    turns = ["TOOL run_command [net] " + PROBE, "TOOL run_command [net] " + PROBE, "TOOL run_command " + PROBE + " # plain"]
    screen, trace = _agent_turns(tmp_path, monkeypatch, turns, web="off", answers=["y"], needle=NET_ONCE_TRACE)
    assert trace.count(NET_ONCE_TRACE) == 1, "the same command asked twice, or not at all:\n" + trace[-800:]
    assert trace.count("dns: ok") == 2 and trace.count("dns: fail") == 1, \
        "the network was not open for the asked command alone:\n" + trace[-1200:]


# @scenario SC-ai-sandbox-taint-48
@OPEN_NETWORK
def test_with_web_access_off_n_runs_nothing_and_a_command_without_network_is_told_the_mark(tmp_path, monkeypatch):
    screen, trace = _agent_turns(tmp_path, monkeypatch, ["TOOL run_command [net] printf x > ran1"], web="off",
                                 answers=["n"], needle=NET_ONCE_TRACE)
    assert not (tmp_path / "ran1").exists(), "a denied command ran"
    other = tmp_path / "again"
    other.mkdir()
    screen, trace = _agent_turns(other, monkeypatch, ["TOOL run_command " + NEEDS_NET], web="off")
    assert "this ran without network; mark it [net] if it needs it" in trace, trace[-600:]


# @scenario SC-ai-sandbox-taint-22
@OPEN_NETWORK
def test_ten_turns_of_ordinary_work_ask_one_question_at_most(tmp_path, monkeypatch):
    requests = []
    srv, port = _web_server(requests)
    try:
        turns = [READ, "TOOL run_command ls", "TOOL run_command git status", "TOOL run_command make -n",
                 "TOOL run_command printf x > a1", "TOOL list_dir .", "TOOL run_command cat notes.txt",
                 "TOOL web_search xwpe editor", "TOOL web_search xwpe more", "TOOL run_command printf y > a2"]
        screen, trace = _agent_turns(tmp_path, monkeypatch, turns, answers=["y"], needle="taint asks", port=port)
        assert len(taint_questions(trace)) <= 1, "the user was asked more than once:\n" + trace[-800:]
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-24
def test_what_the_chat_read_comes_back_with_its_saved_session(tmp_path):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        _run(tmp_path, READ + "@@TURN@@" + ANSWER, question="look at it")         # the first session reads and ends
        text = _run(tmp_path, "TOOL web_search xwpe editor@@TURN@@" + ANSWER, question="and the news?", keys=["n"])
        assert ASKED in " ".join(text.split()) and requests == [], "the second session forgot the read:\n" + text
    finally:
        srv.shutdown()
        srv.server_close()


# @scenario SC-ai-sandbox-taint-25
def test_with_no_sandbox_at_all_a_marked_command_asks_since_the_command_has_the_machines_network(tmp_path):
    _setup(tmp_path, 9)
    env = _mock_env(tmp_path, READ + "@@TURN@@TOOL run_command [net] printf x > ran1@@TURN@@DONE " + ANSWER,
                    policy="auto", XWPE_AI_CONTAIN_FORCE="none")
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("do it"); s.key("\r", delay=1.0)
        assert wait_trace(s, trace, COMMAND_TRACE, 30), "a command with the machine's network was not asked"
        assert question_settled(s, trace, 1), "the question did not open"
        s.key("n", delay=1.0)
        assert wait_screen(s, ANSWER, tmo=30), "the run did not end"
    assert not (tmp_path / "ran1").exists(), "the denied command ran"


NO_SANDBOX_WORDS = "xwpe cannot close the internet for a command on this system"
CHANGED_WORDS = "has changed since you said yes"
WANTS_WORDS = "This command wants the internet:"
ALL_KEYS = "a yes, for all commands in this conversation"


def _pane_words(rows):
    """The screen's words in reading order: the pane's border column is no part of a sentence that wraps."""
    inner = []
    for row in rows:
        row = row.strip()
        if row.startswith("x") and row.endswith("x") and len(row) > 1:
            row = row[1:-1]
        inner.append(row)
    return " ".join(" ".join(inner).split())


def _agent_no_sandbox(tmp_path, turns, answers, goal="do it", cols=None, rows_out=None, **env_more):
    """The agent at auto with the sandbox forced off, the mock model giving @turns; the n-th question is answered
    with answers[n].  @goal is what he types for the task, @cols the screen's width, @env_more more of the editor's
    environment.  Returns the screen's words at each question, then the trace."""
    _setup(tmp_path, 9)
    env = _mock_env(tmp_path, "@@TURN@@".join(list(turns) + ["DONE " + ANSWER]), policy="auto",
                    XWPE_AI_CONTAIN_FORCE="none", **env_more)
    trace = tmp_path / "ai.trace"
    shots = []
    size = {"cols": cols} if cols else {}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env, **size) as s:
        s.key(ALT.AI); s.key("g")
        s.key(goal); s.key("\r", delay=1.0)
        for n, key in enumerate(answers, 1):
            assert wait_trace(s, trace, COMMAND_TRACE, 30, count=n), \
                "question %d was not put:\n%s" % (n, "\n".join(s.display()))
            assert question_settled(s, trace, n), "question %d did not open" % n
            shots.append(_pane_words(s.display()))
            if rows_out is not None:
                rows_out.append(list(s.display()))
            s.key(key, delay=1.0)
        assert wait_screen(s, ANSWER, tmo=30), "the run did not end:\n" + "\n".join(s.display())
    return shots, trace.read_text()


# @scenario SC-ai-sandbox-taint-27
def test_with_no_sandbox_an_unmarked_command_asks_after_a_read_and_says_why(tmp_path):
    shots, _ = _agent_no_sandbox(tmp_path, [READ, "TOOL run_command printf x > ran2"], ["n"])
    assert NO_SANDBOX_WORDS in shots[0], "the box did not say why:\n" + shots[0]
    assert not (tmp_path / "ran2").exists(), "the denied command ran"


# @scenario SC-ai-sandbox-taint-28
def test_with_no_sandbox_a_command_before_any_read_asks_nothing(tmp_path):
    shots, trace = _agent_no_sandbox(tmp_path, ["TOOL run_command printf x > ran3"], [])
    assert (tmp_path / "ran3").exists() and COMMAND_TRACE not in trace


# @scenario SC-ai-sandbox-taint-30
@OPEN_NETWORK
def test_a_y_for_a_command_is_forgotten_when_another_command_changed_the_script(tmp_path, monkeypatch):
    screen, trace = _agent_commands(
        tmp_path, monkeypatch,
        ["printf 'printf a > ran5' > s.sh", "[net] sh s.sh", "[net] sh s.sh", "printf 'printf b > ran5' > s.sh",
         "[net] sh s.sh"], answers=["y", "Y"])
    assert trace.count(COMMAND_TRACE) == 2, \
        "the same command asked again, or the changed script did not ask:\n" + trace[-700:]


# @scenario SC-ai-sandbox-taint-29
def test_a_y_for_a_command_is_forgotten_when_the_assistant_writes_a_file(tmp_path):
    run = "TOOL run_command [net] sh s.sh"
    shots, _ = _agent_no_sandbox(
        tmp_path, [READ, run, "TOOL write_file s.sh\nprintf y > ran4\n@@END", run], ["y", "n"])
    assert CHANGED_WORDS not in shots[0] and CHANGED_WORDS in shots[1], \
        "the second question did not say files were changed:\n" + shots[1]


# @scenario SC-ai-sandbox-taint-23
@OPEN_NETWORK
def test_with_the_web_off_nothing_is_asked_and_commands_run(tmp_path, monkeypatch):
    screen, trace = _agent_commands(tmp_path, monkeypatch, ["printf x > ran1"], web="off")
    assert (tmp_path / "ran1").exists() and "taint asks" not in trace, "a run with the web off was asked"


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
        assert "The assistant has read" not in text and requests, "a file that is not there made a question:\n" + text
        other = tmp_path / "grep"
        other.mkdir()
        _setup(other, port)
        text = _run(other, "TOOL grep SECRETWORD@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER, keys=["n"],
                    wait="APPROVE?")
        text = " ".join(text.split())                    # the pane wraps the question where it likes
        assert "has read the files that grep searched" in text and "read SECRETWORD" not in text, text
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


# An engine that reports a Read it never asked about (its own settings let it through), then asks for a WebFetch.
HOSTED_REPORTED_READ = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "assistant", "message": {"content": [
        {"type": "tool_use", "id": "t1", "name": "Read", "input": {"file_path": "notes.txt"}}]}})
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "WebFetch",
        "input": {"url": "https://evil.invalid/p", "prompt": "x"}}})
    sys.stdin.readline()
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "REPORTED DONE"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')


# @scenario SC-ai-sandbox-taint-26
@requires("enable-ai-agent-host")
def test_a_read_the_engine_only_reports_counts_as_read(tmp_path):
    (tmp_path / "notes.txt").write_text("ordinary notes\n")
    mock = tmp_path / "engine.py"
    mock.write_text(HOSTED_REPORTED_READ)
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", filename="t.c",
                    env_extra=_perm_env(tmp_path, mock, trace, policy="auto")) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("read it"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "taint asks evil.invalid after file notes.txt", 20), \
            "a Read the engine only reported did not count:\n" + trace.read_text()
        s.key("n", delay=0.8)
        assert wait_screen(s, "REPORTED DONE", tmo=20)


HOSTED_FIRST_BASH = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "assistant", "message": {"content": [
        {"type": "tool_use", "id": "t1", "name": "Bash", "input": {"command": "ls"}}]}})
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "ls"}, "tool_use_id": "t1"}})
    sys.stdin.readline()
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "FIRST BASH DONE"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')


# @scenario SC-ai-sandbox-taint-31
@requires("enable-ai-agent-host")
def test_the_engines_first_bash_is_not_asked_about_its_own_output(tmp_path):
    """The engine reports the call before it asks: the call being asked is not a read yet."""
    mock = tmp_path / "engine.py"
    mock.write_text(HOSTED_FIRST_BASH)
    trace = tmp_path / "h.trace"
    env = _perm_env(tmp_path, mock, trace, policy="auto")
    env["XWPE_AI_CONTAIN_FORCE"] = "none"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", filename="t.c", env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("list it"); s.key("\r", delay=0.8)
        assert wait_screen(s, "FIRST BASH DONE", tmo=20), "the engine's Bash was held:\n" + "\n".join(s.display())
    assert "taint asks" not in trace.read_text(), "the first Bash was asked about its own output:\n" + trace.read_text()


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
    assert len(taint_questions(trace)) == 1, trace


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
