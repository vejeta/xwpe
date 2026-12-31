"""The end of a run leaves the window in front where it is and says on the status row where to go.

A user starts the agent from his file.  When the run ends the assistant used to bring its pane forward,
and the letters he typed landed in the pane's input row: each Enter sent a line of his code to the model.
Now nothing the assistant does by itself moves a window: the pane shows its text where it stands and the
status row says "The assistant has finished: Alt-A A to go to it" until he goes there or the next task
starts.  tests/test_ai_typed_through.py has the table of what ends while he types; here are the line, the
keys that take him to the pane, a zoomed file, and the pane a close uncovers.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_run_end_keyboard.py
"""
import json
import os
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

import gui_owner
from build_config import requires
from git_standin import GitStandin
from host_tools import needs
from test_ai_changeset import _git_repo
from test_ai_queue import SLOW, _start_agent
from test_ai_typed_through import (AUTO, CLOSE_WINDOW, F6, FINISHED, REVIEW, SEED, WRITE_THEN_DONE,
                                   environment, front, goto, reader, shown, status_row)
from wpe_driver import (ALT, ASKS_ROW, REVIEW_ROW, OwnWaySession, go_to_the_pane, wait_screen,
                        wait_until)

pytestmark = requires("enable-ai")

ENDED = "agent end reason="
ESC = "\033"
PAUSE_S = 1.4                     # more than the quiet second
READ_S = 5.5                      # more than the time a line of news is kept through his keys
STOPPED = "The assistant has stopped: Alt-A A to go to it"
REFUSED = "The assistant stopped: model m not found - Alt-A A to go to it"
READING = "The assistant is reading the changes"
BACK_IN_A_TEXT_WINDOW = "back in a text window"


def run_ends(s, trace, count=1):
    assert wait_until(s, lambda: trace().count(ENDED) >= count, 60, what="the run's end"), shown(s)
    s._read_for(0.5, 1.5)


def click_on(s, needle):
    """Click the first cell of @needle on the screen, as the mouse does."""
    for y, row in enumerate(s.display(drain=0.3)):
        x = row.find(needle)
        if x >= 0:
            s.key("\033[<0;%d;%dM" % (x + 1, y + 1), delay=0.2)
            s.key("\033[<0;%d;%dm" % (x + 1, y + 1), delay=0.6)
            return
    raise AssertionError("nothing on the screen says %r:\n%s" % (needle, shown(s)))


def test_a_run_nobody_typed_during_leaves_him_in_his_file_and_says_where_the_pane_is(tmp_path):
    """He pressed nothing since the launch: his window stays too, and his next letters are in his file."""
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert "t.c" in front(s), "the start took him out of his file:\n" + shown(s)
        assert "task: TASKONE" in shown(s), "he cannot see that the run started:\n" + shown(s)
        run_ends(s, trace)
        assert "t.c" in front(s), shown(s)
        assert FINISHED in status_row(s), shown(s)
        s.key("zq", delay=0.5)
        s.key("\033OQ", delay=0.8)
    assert (tmp_path / "t.c").read_text().startswith("zq")


@pytest.mark.wpe_row_budget(120)      # several runs one after the other, each with its pause
def test_the_line_stands_through_his_keys_and_goes_with_each_way_to_the_pane(tmp_path):
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        ways = [lambda: go_to_the_pane(s), lambda: s.key(F6, delay=0.8), lambda: click_on(s, "[agent] task"),
                lambda: s.key(CLOSE_WINDOW, delay=0.8)]
        for n, way in enumerate(ways, 1):
            goto(s, "t.c")
            _start_agent(s, "TASK%d" % n)
            assert FINISHED not in status_row(s), "the last run's line stands over this one:\n" + shown(s)
            run_ends(s, trace, n)
            s.key("\033[C", "\033[D", delay=0.3)
            s.key("\033[<0;5;4M", "\033[<0;5;4m", delay=0.3)        # a click in his own file keeps it too
            assert FINISHED in status_row(s), "his keys took the line away:\n" + shown(s)
            way()
            assert "t.c" not in front(s), "way %d did not take him to the pane:\n%s" % (n, shown(s))
            assert FINISHED not in status_row(s), "way %d left the line on the row:\n%s" % (n, shown(s))


def test_a_run_started_from_the_pane_leaves_him_in_the_pane(tmp_path):
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        go_to_the_pane(s)
        _start_agent(s, "TASKONE")
        assert "t.c" not in front(s), "the start took him out of the pane:\n" + shown(s)
        run_ends(s, trace)
        assert "t.c" not in front(s), shown(s)
        assert FINISHED not in status_row(s), "he is told to go where he is:\n" + shown(s)


def test_esc_in_the_pane_stops_the_run_and_leaves_him_in_the_pane(tmp_path):
    """The input row is ready there, and a second Esc goes back to his file."""
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        go_to_the_pane(s)
        _start_agent(s, "TASKONE")
        s.key(ESC, delay=1.0)
        assert wait_screen(s, "cancelled"), shown(s)
        assert "t.c" not in front(s), shown(s)
        assert STOPPED not in status_row(s), "he is told to go where he is:\n" + shown(s)
        s.key("more", delay=0.4)
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: "chat prompt=more" in trace(), 15, what="the follow-up"), shown(s)
        assert wait_until(s, lambda: "chat finish end" in trace(), 30, what="its answer"), shown(s)
        s.key(ESC, delay=0.8)
        assert "t.c" in front(s), "a second Esc did not take him back to his file:\n" + shown(s)


def test_esc_after_the_pane_was_reached_goes_back_to_the_file_he_came_from(tmp_path):
    """The run was started from t.c and he went to u.c meanwhile: Alt-A A and Esc bring him back to u.c."""
    (tmp_path / "u.c").write_text("int u;\n")
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        s.key("\033OR")
        assert wait_screen(s, "File-Manager", 15), shown(s)
        s.key("u.c", "\r", delay=0.8)
        assert "u.c" in front(s), shown(s)
        run_ends(s, trace)
        assert "u.c" in front(s), shown(s)
        go_to_the_pane(s)
        assert "u.c" not in front(s), shown(s)
        s.key(ESC, delay=0.8)
        assert "u.c" in front(s), shown(s)


def test_an_enter_in_the_pane_a_close_uncovered_sends_only_after_a_second_with_no_key(tmp_path):
    """He closes the file he types in and types on: the letters stand in the pane's row and nothing is sent
    until he has paused."""
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        run_ends(s, trace)
        s.burst(CLOSE_WINDOW, *"call_a();\r", delay=0.8)
        assert "t.c" not in front(s), shown(s)
        assert "> call_a();" in shown(s), "his letters are not in the row:\n" + shown(s)
        assert "chat prompt=" not in trace(), "the Enter he typed on with was sent:\n" + trace()[-600:]
        assert "Not sent" in status_row(s), shown(s)
        s._read_for(PAUSE_S, PAUSE_S)
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: "chat prompt=call_a();" in trace(), 15, what="the send"), shown(s)


def zoom(s):
    """The file in front takes the whole screen (Window, Zoom)."""
    s.key("\033w", delay=0.4)
    s.key("z", delay=0.6)


@needs("git")
@pytest.mark.wpe_row_budget(120)      # a run with its checkpoint, a long line typed and a review
def test_under_a_zoomed_file_the_status_row_speaks_and_the_review_waits_for_its_key(tmp_path):
    """Pane and Messages are hidden: the row says the run started, the review opens only with Alt-A O, which
    brings Messages in front."""
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, WRITE_THEN_DONE, AUTO)
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        zoom(s)
        _start_agent(s, "TASKONE")
        assert "t.c" in front(s), shown(s)
        assert "Alt-A A shows the pane" in status_row(s), "nothing says the run started:\n" + shown(s)
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait"), shown(s)
        assert "t.c" in front(s), shown(s)
        assert REVIEW in status_row(s), shown(s)
        s.open_question_by_key()
        assert wait_screen(s, "answer the review first", 20), shown(s)
        assert "Messages" in front(s), shown(s)


@needs("git")
def test_alt_a_o_in_a_text_window_never_says_to_go_back_to_one(tmp_path):
    """He is in his file when Alt-A O opens the review: the editor never tells him to come back to a text
    window, on any turn of the wait until the review has settled."""
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, WRITE_THEN_DONE, AUTO)
    said = []
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait"), shown(s)
        s.open_question_by_key()

        def settled():
            said.append(BACK_IN_A_TEXT_WINDOW in shown(s))
            return "changeset review settled" in trace()

        assert wait_until(s, settled, 30, what="the review"), shown(s)
    assert not any(said), "the editor told him to go back to a text window while he was in one"


@needs("git")
@pytest.mark.parametrize("dial,settles,waits", [(AUTO, "changeset review settled", REVIEW_ROW),
                                                ({}, "question settled", ASKS_ROW)],
                         ids=["review", "write"])
def test_the_row_asks_no_more_for_a_key_he_has_pressed(tmp_path, dial, settles, waits):
    """The row names Alt-A O for a review or a question that waits, and he presses it.  From the first look after
    the key until it has settled the row does not name it again: a second Alt-A O, pressed because it did, is
    typed in front of the question, and one pressed after the answer leaves the assistant's menu open."""
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, WRITE_THEN_DONE, dial)
    rows = []
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        s.key("\033[C", delay=0.3)              # he goes on in his file: the question waits for its key
        assert wait_until(s, lambda: waits in status_row(s), 60, what="the question to wait"), shown(s)
        s.key(ALT.AI, delay=0.3)
        s.key("o", delay=0.1)

        def settled():
            rows.append(status_row(s))
            return settles in trace()

        assert wait_until(s, settled, 30, what="the question"), shown(s)
    assert not [row for row in rows if waits in row], rows


@needs("git")
def test_a_review_waits_for_a_user_who_pressed_nothing_and_the_answer_takes_him_back(tmp_path):
    """The review is in Messages and he is in his file: no key of his is its answer until Alt-A O takes him
    there; the answer takes him back."""
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, WRITE_THEN_DONE, AUTO)
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait"), shown(s)
        s._read_for(2.5, 2.5)
        assert REVIEW in status_row(s) and "t.c" in front(s), shown(s)
        s.key("r", delay=0.8)
        assert (tmp_path / "ONE").exists(), "a letter typed in his file reverted the run"
        s.open_question_by_key()
        assert wait_until(s, lambda: "changeset review settled" in trace(), 30, what="the review"), shown(s)
        assert "Messages" in front(s), shown(s)
        s.key("a", delay=1.0)
        assert wait_until(s, lambda: "changeset keep all" in trace(), 10, what="the answer"), shown(s)
        assert wait_until(s, lambda: "t.c" in front(s), 10, what="his file in front"), shown(s)


@pytest.mark.parametrize("wait", [0.3, 0.7, 1.6])     # sooner, a loaded editor reads Esc and f as Alt-F
def test_code_typed_on_after_the_esc_that_stops_a_run_is_code(tmp_path, wait):
    """Esc means stop: he stays in his file, and the line he goes on with, at once or after a pause, is in it."""
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        s.key(ESC, delay=wait)
        s.key(*"foo();\r", delay=0.1)
        assert wait_until(s, lambda: STOPPED in status_row(s), 10, what="the line that it has stopped"), shown(s)
        assert "t.c" in front(s), shown(s)
        s.key("\033OQ", delay=0.8)
    assert (tmp_path / "t.c").read_text() == "foo();\n" + SEED
    assert "chat prompt=" not in trace(), "his line of code was sent:\n" + trace()[-500:]


class Refusing(BaseHTTPRequestHandler):
    """A model server that lists the model and refuses every request with its reason."""

    def _send(self, status, body):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass

    def do_GET(self):
        self._send(200, {"data": [{"id": "m"}]})

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        self._send(404, {"error": {"message": "model m not found"}})


@pytest.mark.parametrize("letter", ["g", "f", "a"])
def test_a_task_the_server_refused_says_why_on_the_status_row(tmp_path, letter):
    """An agent, a Multi-file edit and a chat whose server answers with an error: the row has the server's words."""
    srv = ThreadingHTTPServer(("127.0.0.1", 0), Refusing)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "openai", "XWPE_AI_MODEL": "m",
           "XWPE_AI_ENDPOINT": "http://127.0.0.1:%d/v1" % srv.server_address[1]}
    try:
        with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
            s.key(ALT.AI, delay=0.5)
            s.key(letter, delay=0.6)
            if letter == "a":
                s.burst(*"TASKONE", "\r", F6, delay=0.5)  # the question is sent from the pane; he goes back to his file
            else:
                s.key("TASKONE", "\r", delay=0.5)
            assert "t.c" in front(s), shown(s)
            assert wait_until(s, lambda: REFUSED in status_row(s), 30, what="the reason on the row"), shown(s)
            assert "has finished" not in shown(s) and "has answered" not in shown(s), shown(s)
    finally:
        srv.shutdown()


def test_the_line_gives_way_to_the_key_hints_once_it_was_read(tmp_path):
    """He has had the line before him for some seconds: his next key in the file brings the key hints back."""
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        run_ends(s, trace)
        assert FINISHED in status_row(s), shown(s)
        s._read_for(READ_S, READ_S)
        assert FINISHED in status_row(s), "it went with no key:\n" + shown(s)
        s.key("\033[C", delay=0.5)
        assert "F1 Help" in status_row(s), "the key hints did not come back:\n" + shown(s)


@needs("git")
def test_a_long_look_at_the_changes_says_so_on_the_status_row(tmp_path):
    """The look at a run's end waits on a git the row holds: no box, one line that counts the seconds, and
    what he types meanwhile is in his file."""
    _git_repo(tmp_path)
    standin = GitStandin(tmp_path)
    env, _ = environment(tmp_path, "TOOL run_command true@@TURN@@DONE ok", AUTO)      # a run that could write has a look at its end
    env.update(standin.env())
    trace = reader(str(standin.trace_path))
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "agent step covered by the checkpoint" in trace(), 60, what="the command"), shown(s)
        standin.hold_family(gui_owner.ROUND_BOX)
        s.key("k", delay=0.3)
        assert wait_until(s, lambda: READING in status_row(s), 30, what="the line of the look"), shown(s)
        os.write(s.input_fd, b"abc")
        s._read_for(0.5, 1.0)
        standin.release()
        run_ends(s, trace)
        assert READING not in status_row(s), "the line stayed:\n" + shown(s)
        assert FINISHED in status_row(s), shown(s)
        assert "kabcint main" in shown(s), "his keys are not in his file:\n" + shown(s)
