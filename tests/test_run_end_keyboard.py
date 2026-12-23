"""The end of a run leaves the window in front where it is and says on the status row where to go.

A user starts the agent from his file.  When the run ends the assistant used to bring its pane forward,
and the letters he typed landed in the pane's input row: each Enter sent a line of his code to the model.
Now nothing the assistant does by itself moves a window: the pane shows its text where it stands and the
status row says "The assistant has finished: Alt-A A to go to it" until he goes there or the next task
starts.  tests/test_ai_typed_through.py has the table of what ends while he types; here are the line, the
keys that take him to the pane, a zoomed file, and the pane a close uncovers.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_run_end_keyboard.py
"""
import os

import gui_owner
from build_config import requires
from git_standin import GitStandin
from host_tools import needs
from test_ai_changeset import _git_repo
from test_ai_queue import SLOW, _start_agent
from test_ai_typed_through import (AUTO, CLOSE_WINDOW, F6, FINISHED, SEED, WRITE_THEN_DONE, environment, front,
                                   goto, reader, shown, status_row)
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

pytestmark = requires("enable-ai")

ENDED = "agent end reason="
ESC = "\033"
PAUSE_S = 1.4                     # more than the quiet second
READING = "The assistant is reading the changes"


def run_ends(s, trace, count=1):
    assert wait_until(s, lambda: trace().count(ENDED) >= count, 60, what="the run's end"), shown(s)
    s._read_for(0.5, 1.5)


def go_to_the_pane(s):
    s.key(ALT.AI, delay=0.3)
    s.key("a", delay=0.8)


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
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert "t.c" in front(s), "the start took him out of his file:\n" + shown(s)
        assert "task: TASKONE" in shown(s), "he cannot see that the run started:\n" + shown(s)
        run_ends(s, trace)
        assert "t.c" in front(s), shown(s)
        assert FINISHED in status_row(s), shown(s)
        s.key("zq", delay=0.5)
        s.key("\033OQ", delay=0.8)
    assert (tmp_path / "t.c").read_text().startswith("zq")


def test_the_line_stands_through_his_keys_and_goes_with_each_way_to_the_pane(tmp_path):
    env, trace = environment(tmp_path, "DONE ok", {})
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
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
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        go_to_the_pane(s)
        _start_agent(s, "TASKONE")
        assert "t.c" not in front(s), "the start took him out of the pane:\n" + shown(s)
        run_ends(s, trace)
        assert "t.c" not in front(s), shown(s)
        assert FINISHED not in status_row(s), "he is told to go where he is:\n" + shown(s)


def test_esc_during_the_run_goes_to_the_pane_as_the_manual_says(tmp_path):
    """Esc cancels the run: it is his key, and the pane's input row is ready."""
    env, _ = environment(tmp_path, "DONE ok", {})
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        s.key(ESC, delay=1.0)
        assert wait_screen(s, "cancelled"), shown(s)
        assert "t.c" not in front(s), shown(s)
        s.key(ESC, delay=0.8)
        assert "t.c" in front(s), "a second Esc did not take him back to his file:\n" + shown(s)


def test_esc_after_the_pane_was_reached_goes_back_to_the_file_he_came_from(tmp_path):
    """The run was started from t.c and he went to u.c meanwhile: Alt-A A and Esc bring him back to u.c."""
    (tmp_path / "u.c").write_text("int u;\n")
    env, trace = environment(tmp_path, "DONE ok", {})
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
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
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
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
def test_under_a_zoomed_file_the_status_row_speaks_and_the_review_waits_for_its_key(tmp_path):
    """Pane and Messages are hidden: the row says the run started, the review opens only with Alt-A O, which
    brings Messages in front."""
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, WRITE_THEN_DONE, AUTO)
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        zoom(s)
        _start_agent(s, "TASKONE")
        assert "t.c" in front(s), shown(s)
        assert "Alt-A A shows the pane" in status_row(s), "nothing says the run started:\n" + shown(s)
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait"), shown(s)
        assert "t.c" in front(s), shown(s)
        assert "Alt-A O opens it" in status_row(s), shown(s)
        s.key(ALT.AI, delay=0.3)
        s.key("o", delay=1.0)
        assert wait_screen(s, "answer the review first", 20), shown(s)
        assert "Messages" in front(s), shown(s)


@needs("git")
def test_an_open_review_is_named_on_the_status_row(tmp_path):
    """He pressed nothing, so the review opens by itself beside his file: the row says where to answer."""
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, WRITE_THEN_DONE, AUTO)
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "changeset review settled" in trace(), 60, what="the review"), shown(s)
        assert wait_until(s, lambda: "The assistant asks: answer in Messages" in status_row(s), 10,
                          what="the status row"), shown(s)
        assert "t.c" in front(s), shown(s)


@needs("git")
def test_a_long_look_at_the_changes_says_so_on_the_status_row(tmp_path):
    """The look at a run's end waits on a git the row holds: no box, one line that counts the seconds, and
    what he types meanwhile is in his file."""
    _git_repo(tmp_path)
    standin = GitStandin(tmp_path)
    env, _ = environment(tmp_path, "DONE ok", AUTO)
    env.update(standin.env())
    trace = reader(str(standin.trace_path))
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "mock question" in trace(), 60, what="the request"), shown(s)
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
