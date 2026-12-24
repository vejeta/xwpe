"""The review of a hosted session given up at its deadline opens at the key loop's turn.

He presses Esc on a hosted turn and the engine does not listen: AIToolTimeout
seconds later the editor gives the session up and offers the review of what it
changed.  That moment is a timer's, so it can come while he types or has a
dialog open.  What he gets: the review and the commit's own dialog open between
two keys and never inside the timer; what he types meanwhile is in his file and
answers nothing, a Return least of all; a dialog he had open does not make the
review disappear.

The engine is a stand-in that asks to write one file, writes it and then
ignores everything it is sent.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_host_review_turn.py
"""
import os
import textwrap

import pytest

import gui_owner
import host_git
from build_config import requires
from host_tools import needs
from test_ai_changeset import ORIG, _git_repo
from test_ai_host_dial_and_interrupt import _engine_home, _host_env
from wpe_driver import (ALT, OwnWaySession, WpeSession, open_the_waiting_question, wait_box_keys, wait_screen,
                        wait_trace, wait_until)

pytestmark = [requires("enable-ai"), requires("enable-ai-agent-host"), needs("git")]

DEAF_AFTER_A_WRITE = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()                         # the user's turn
    emit({"type": "system", "subtype": "init", "session_id": "deaf"})
    put = {"file_path": "made.txt", "content": "made by the engine\\n"}
    emit({"type": "assistant", "message": {"content": [
        {"type": "tool_use", "id": "toolu_1", "name": "Write", "input": put}]}})
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Write", "input": put, "tool_use_id": "toolu_1"}})
    sys.stdin.readline()
    with open("made.txt", "w") as fh:
        fh.write(put["content"])
    emit({"type": "user", "message": {"role": "user", "content": [
        {"type": "tool_result", "tool_use_id": "toolu_1", "is_error": False, "content": "done"}]}})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "FIRSTBLOCK"}]}})
    while sys.stdin.readline():                  # deaf: nothing it is sent ends the turn
        pass
''')

# The bound the engine ignores.  The checkpoint's git is bounded by it too, so it
# leaves room for one on a loaded machine.
TOOL_TIMEOUT_S = 20
TOOL_LIMIT_LINE = gui_owner.product_option_line("AIToolTimeout", TOOL_TIMEOUT_S).strip()
ESC = "\033"
KEPT_ALL = "changeset keep all"                  # the trace: `a` answered the review
CTRL_W = "\x17"                                  # close the window on top
F4 = "\033OS"                                   # Search > Find
F6 = "\033[17~"                                  # the next window
GIVEN_UP = "host interrupt deadline"
UNDER_CALLBACK = "modal under a callback"
REVIEW_ROWS = "=== AI changeset: 1 change"
WAITS = "question waits for the user"
MESSAGE_BOX = "Commit message"
PAST_THE_DEADLINE_S = TOOL_TIMEOUT_S + 20
CHANGES_READ_S = 90                              # a dozen git commands, on a machine that builds beside
LINES_AFTER = 4                                  # whole lines typed after the session was given up


def shown(s):
    return "\n".join(s.display())


def in_his_file(s):
    """F6 until t.c is in front (the one title with the close button)."""
    for _ in range(4):
        if any("✕" in r and "t.c" in r.split("✕")[0][-60:] for r in s.display()):
            return
        s.key(F6, delay=0.4)
    raise AssertionError("t.c never came in front:\n" + shown(s))


def open_the_review(s, ai):
    """The review came: open it with its key when it waits for one, and wait until it reads his answer."""
    def came():
        text = gui_owner.trace_text(ai)
        return WAITS in text or gui_owner.REVIEW_SETTLED in text

    assert wait_until(s, came, 60, what="the review"), shown(s)
    if WAITS in gui_owner.trace_text(ai):
        open_the_waiting_question(s, tmo=20)
    review_reads_keys(s, ai)


def review_reads_keys(s, ai):
    """The rows of the review are up and it reads his answer: git has read every change by then."""
    wait_box_keys(s, ai, gui_owner.REVIEW_SETTLED, CHANGES_READ_S)


def commit_with(s, words):
    """`c`, his words in the dialog of the message, and its Return."""
    s.key("c", delay=0.5)
    assert wait_screen(s, MESSAGE_BOX, 20), shown(s)
    s.key(words, delay=0.3)
    s.key("\r", delay=0.5)


def boxes_inside_a_callback(ui, since=0):
    """The boxes the trace, from the character @since on, says a callback opened."""
    return [l for l in gui_owner.trace_text(ui)[since:].splitlines() if UNDER_CALLBACK in l]


class Deaf:
    """A session whose hosted engine wrote made.txt and then stopped listening."""

    def __init__(self, tmp_path):
        self.dir = tmp_path
        _git_repo(tmp_path)
        side = tmp_path.parent
        engine = tmp_path / "engine.py"           # in the workspace, before the checkpoint: no change of the run's
        engine.write_text(DEAF_AFTER_A_WRITE)
        self.ai = side / (tmp_path.name + ".ai")
        self.ui = side / (tmp_path.name + ".ui")
        env = _host_env(engine, self.ai)
        env.update(HOME=str(_engine_home(tmp_path, [TOOL_LIMIT_LINE])), XWPE_AI_POLICY="auto",
                   XWPE_UI_TRACE=str(self.ui), XDG_STATE_HOME=str(side / (tmp_path.name + ".state")))
        self.session = OwnWaySession(str(tmp_path), ORIG, env_extra=env, filename="t.c")

    def __enter__(self):
        self.s = self.session.__enter__()
        return self

    def __exit__(self, *how):
        return self.session.__exit__(*how)

    def ai_trace(self):
        return gui_owner.trace_text(self.ai)

    def interrupted(self):
        """The engine has written its file, and his Esc asked it to stop."""
        s = self.s
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=0.5)
        s.key("write it")
        s.key("\r", delay=0.5)
        assert wait_screen(s, "FIRSTBLOCK", 40), shown(s)
        s.key(ESC, delay=0.2)
        assert wait_trace(s, self.ai, "host interrupt sent", 10), self.ai_trace()[-800:]

    def commits(self):
        return host_git.run([*host_git.IDENTITY, "log", "--format=%s"], cwd=self.dir, check=True,
                            capture_output=True, text=True).stdout.split("\n")[:-1]


def test_the_commits_dialog_opens_at_the_turn(tmp_path):
    """He waits, with no key pressed: Alt-A O opens the review, `c` opens the dialog of the message,
    and neither is inside the timer.  The commit is made with his words, and the session ends."""
    with Deaf(tmp_path) as e:
        s = e.s
        e.interrupted()
        stopped = len(gui_owner.trace_text(e.ui))   # before it, the wait box of a slow git is the engine's own request's
        assert wait_trace(s, e.ai, GIVEN_UP, PAST_THE_DEADLINE_S), e.ai_trace()[-800:]
        open_the_review(s, e.ai)
        commit_with(s, "his words")
        assert wait_until(s, lambda: e.commits()[0] == "his words", 40, what="the commit"), shown(s)
        assert wait_trace(s, e.ai, "host end notice=", 20), e.ai_trace()[-800:]
        strays = boxes_inside_a_callback(e.ui, stopped)
        assert not strays, "\n".join(strays)


def test_the_commits_dialog_after_an_agents_run_opens_at_the_turn(tmp_path):
    """The same review at the end of a run of the editor's own agent: the dialog of the message is
    not inside a callback either, and the commit is made with his words."""
    _git_repo(tmp_path)
    side = tmp_path.parent
    ai, ui = side / (tmp_path.name + ".ai"), side / (tmp_path.name + ".ui")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": "TOOL write_file made.txt\nmade\n@@END@@TURN@@DONE ok",
           "XWPE_AI_TRACE": str(ai), "XWPE_UI_TRACE": str(ui)}
    with WpeSession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=0.5)
        s.key("make it")
        s.key("\r", delay=0.5)
        open_the_review(s, ai)
        commit_with(s, "his words")
        assert wait_trace(s, ai, "changeset commit end", 40), gui_owner.trace_text(ai)[-800:]
        assert not boxes_inside_a_callback(ui), "\n".join(boxes_inside_a_callback(ui))


def test_what_he_types_as_the_session_is_given_up_answers_nothing(tmp_path):
    """Lines of code with their Returns, typed through the deadline: they are in his file whole,
    nothing is kept, reverted or committed by them, and Alt-A O opens the review that waits."""
    with Deaf(tmp_path) as e:
        s = e.s
        e.interrupted()
        in_his_file(s)
        lines = []

        def another_line():
            lines.append("call_%02d();" % len(lines))
            for ch in lines[-1] + "\r":
                os.write(s.input_fd, ch.encode())
                s._read_for(0.05, 0.4)
            return GIVEN_UP in e.ai_trace()

        assert wait_until(s, another_line, PAST_THE_DEADLINE_S, what="the deadline"), e.ai_trace()[-800:]
        for _ in range(LINES_AFTER):
            another_line()
        assert wait_trace(s, e.ai, WAITS, 30), "no question waits:\n" + shown(s)
        assert "changeset keep all" not in e.ai_trace(), e.ai_trace()[-800:]
        assert (tmp_path / "made.txt").exists(), "a key reverted the engine's file"
        saved = s.saved_text()
        assert "".join(l + "\n" for l in lines) in saved, "a letter went elsewhere:\n" + saved
        assert e.commits() == ["seed"], e.commits()
        open_the_review(s, e.ai)
        assert REVIEW_ROWS in shown(s), shown(s)
        s.key("a", delay=0.5)
        assert wait_trace(s, e.ai, "host end notice=", 20), e.ai_trace()[-800:]


def test_a_new_task_first_shows_the_review_that_waits(tmp_path):
    """A task he sends while the review of the given-up session waits: the review comes before any engine
    starts, and an `a` he types on keeps nothing.  Alt-A O and `a` do, and the session has ended."""
    with Deaf(tmp_path) as e:
        s = e.s
        s.goes_to_questions = False
        e.interrupted()
        in_his_file(s)
        assert wait_trace(s, e.ai, WAITS, PAST_THE_DEADLINE_S), e.ai_trace()[-800:]
        sent = e.ai_trace().count("host send")
        s.key(ALT.AI, delay=0.3)
        s.key("g", delay=0.8)
        s.key("next", delay=0.3)
        s.key("\r", delay=0.5)
        review_reads_keys(s, e.ai)
        s.key("a", delay=0.5)
        assert KEPT_ALL not in e.ai_trace(), e.ai_trace()[-800:]
        assert e.ai_trace().count("host send") == sent, e.ai_trace()[-800:]
        s.open_question_by_key()
        s.key("a", delay=0.5)
        assert wait_trace(s, e.ai, KEPT_ALL, 20), e.ai_trace()[-800:]
        assert wait_trace(s, e.ai, "host end notice=", 20), e.ai_trace()[-800:]
        assert "session ended" in shown(s), shown(s)


def test_closing_his_file_does_not_lose_the_review_that_waits(tmp_path):
    """Ctrl-W on the file the session began in, while its review waits: Alt-A O still opens the review,
    and `r` takes back what the session wrote."""
    with Deaf(tmp_path) as e:
        s = e.s
        s.goes_to_questions = False
        e.interrupted()
        in_his_file(s)
        assert wait_trace(s, e.ai, WAITS, PAST_THE_DEADLINE_S), e.ai_trace()[-800:]
        s.key(CTRL_W, delay=0.8)
        assert not any("t.c" in r.split("✕")[0][-60:] for r in s.display() if "✕" in r), shown(s)
        s.open_question_by_key()
        review_reads_keys(s, e.ai)
        s.key("r", delay=0.5)
        assert wait_until(s, lambda: not (tmp_path / "made.txt").exists(), 30, what="the revert"), shown(s)
        assert wait_trace(s, e.ai, "host end notice=", 20), e.ai_trace()[-800:]


def test_build_and_fix_first_shows_the_review_that_waits(tmp_path):
    """Build & fix takes a checkpoint of its own: the review of the given-up session comes first, with
    the session's file in it, and no run starts."""
    with Deaf(tmp_path) as e:
        s = e.s
        s.goes_to_questions = False
        e.interrupted()
        in_his_file(s)
        assert wait_trace(s, e.ai, WAITS, PAST_THE_DEADLINE_S), e.ai_trace()[-800:]
        s.key(ALT.AI, delay=0.3)
        s.key("b", delay=0.8)
        review_reads_keys(s, e.ai)
        assert REVIEW_ROWS in shown(s), shown(s)
        assert "agent task=" not in e.ai_trace(), e.ai_trace()[-800:]


def test_a_dialog_open_at_the_deadline_does_not_lose_the_review(tmp_path):
    """The Find dialog is open when the session is given up: nothing opens over it, and the
    review is there once he has closed it."""
    with Deaf(tmp_path) as e:
        s = e.s
        e.interrupted()
        s.key(F4)
        assert wait_screen(s, "Text to Find", 10), shown(s)
        s._read_for(gui_owner.scaled(TOOL_TIMEOUT_S + 2), gui_owner.scaled(TOOL_TIMEOUT_S + 3))
        assert "Text to Find" in shown(s) and REVIEW_ROWS not in shown(s), shown(s)
        s.key(ESC, delay=0.5)
        open_the_review(s, e.ai)
        assert REVIEW_ROWS in shown(s), shown(s)
