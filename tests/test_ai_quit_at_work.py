"""He quits while the assistant is at work: the editor asks before it cuts the task off.

The built-in assistant's request, a command it runs, Build & fix and a hosted engine in its turn all end with
the editor.  Each is asked about, with git and without, whether a file of the run already waits for his review
or not, and Enter is Cancel: the task goes on.  What the run changed so far is there at the next start.
"""
import os

import pytest

import gui_owner
from build_config import requires
from git_standin import GitStandin
from test_ai_review_kept import ALT_X, AT_THE_START, OLD, OWED_S, Ws
from test_ai_host_review_turn import ESC, in_his_file, shown
from wpe_driver import ALT, ENDS_WITH_WINDOW, wait_screen, wait_trace, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]

AT_WORK = "The assistant is at work: quitting ends it."
QUIT = "q"
END_S = 40
ASKED = "endwork ask kinds="
CHECKPOINT = "taking the checkpoint ("
QUIT_AFTER = "the quit asks after this ("
CTRL_W = "\x17"
# The command says that it runs and waits at a pipe until the row writes to it.
HOLDS = ": > began; read x < go"
WRITES = "TOOL write_file old.txt\nthe run's text\n@@END@@TURN@@"
REQUEST_OUT = "mock request bytes="          # the assistant's trace: the request is with the provider
HOSTED = requires("enable-ai-agent-host")


def _reply_never_comes():
    return gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 200000)


def _at_work(tmp_path, kind, git):
    """The workspace of one kind of work, and what starts it and waits until it runs."""
    if kind == "hosted":
        ws = Ws(tmp_path, "busy", git=git)

        def begin(s):
            ws.ask()
            assert wait_screen(s, "WROTE1", 60), shown(s)
        return ws, begin
    if kind == "request":
        ws = Ws(tmp_path, git=git, builtin="DONE ok", **_reply_never_comes())

        def begin(s):
            ws.ask()
            assert wait_until(s, lambda: REQUEST_OUT in ws.trace(), 60, what="the request"), shown(s)
        return ws, begin
    if kind == "build":
        ws = Ws(tmp_path, git=git, builtin="DONE ok", **_reply_never_comes())
        (ws.dir / "Makefile").write_text("all:\n\tfalse\n")

        def begin(s):
            s.key(ALT.AI, delay=0.5)
            s.key("b", delay=0.6)
            assert wait_until(s, lambda: REQUEST_OUT in ws.trace(), 60, what="Build & fix"), shown(s)
        return ws, begin
    writes = WRITES if kind == "command after a write" else ""
    ws = Ws(tmp_path, git=git, builtin=writes + "TOOL run_command " + HOLDS + "@@TURN@@DONE ok")
    os.mkfifo(ws.dir / "go")

    def begin(s):
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 60, what="the command to run"), shown(s)
    return ws, begin


def _asked(ws):
    return gui_owner.trace_text(ws.ui).count(ASKED)


def _quit_question(ws, s):
    """He presses Alt-X: the question reads keys."""
    before = _asked(ws)
    s.key(ALT_X, delay=0.0)
    assert wait_until(s, lambda: _asked(ws) > before, OWED_S, what="the quit's question"), \
        "the editor ended without a question, or asks none"
    return ws.quit_question()


KINDS = ["request", "command", "command after a write", "build", pytest.param("hosted", marks=HOSTED)]


# @scenario SC-ai-quit-at-work-01
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("kind", KINDS)
def test_a_quit_asks_before_it_cuts_a_task_off(tmp_path, kind, git):
    ws, begin = _at_work(tmp_path, kind, git)
    with ws.start() as s:
        begin(s)
        assert AT_WORK in _quit_question(ws, s), shown(s)
        s.key("\r", delay=0.5)                  # the answer of a hand that did not read: Cancel
        assert wait_until(s, lambda: AT_WORK not in shown(s), 20, what="the box to close"), shown(s)
        assert s.proc.poll() is None
        assert "cancelled" not in ws.trace() and "host target gone" not in ws.trace(), "Enter ended the task"
        assert AT_WORK in _quit_question(ws, s), "the task did not go on:\n" + shown(s)
        s.key(QUIT, delay=0.0)
        assert s.ended_within(END_S) == 0
    if kind in ("command after a write", "hosted"):
        assert (ws.dir / "old.txt").read_text() != OLD, "the row needs a change to review"
        with ws.start() as s:
            assert wait_screen(s, AT_THE_START, 20), shown(s)
            ws.open_it()
            assert "old.txt" in shown(s), shown(s)


# @scenario SC-ai-quit-at-work-02
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_a_task_that_ends_under_the_question_is_not_lost_in_it(tmp_path, git):
    """The command ends while the box is up, and the assistant's last reply waits for the box to close.  The
    files can be counted now, so he is asked again with their number, and the next start has the review.  The
    command's own result says nothing of the quit's look at the files."""
    ws, begin = _at_work(tmp_path, "command after a write", git)
    with ws.start() as s:
        begin(s)
        assert AT_WORK in _quit_question(ws, s), shown(s)
        (ws.dir / "go").write_text("go on\n")
        assert wait_until(s, lambda: "agent reply held" in ws.trace(), 60, what="the last reply"), ws.trace()[-800:]
        assert "not started" not in ws.trace(), "the quit wrote into the command's result"
        s.key(QUIT, delay=0.0)
        assert wait_until(s, lambda: "files wait for your review" in shown(s), OWED_S, what="the new question"), shown(s)
        ws.quit_question()
        s.key(QUIT, delay=0.0)
        assert s.ended_within(END_S) == 0
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 20), shown(s)


# @scenario SC-ai-quit-at-work-03
def test_a_second_alt_x_does_not_answer_the_question(tmp_path):
    ws, begin = _at_work(tmp_path, "command", True)
    with ws.start() as s:
        begin(s)
        s.key(ALT_X, delay=0.0)
        s.key(ALT_X, delay=0.0)
        assert AT_WORK in ws.quit_question(), shown(s)
        s.key(ALT_X, delay=1.5)
        assert s.proc.poll() is None and AT_WORK in shown(s), "a second Alt-X ended the task"
        s.key(QUIT, delay=0.0)
        assert s.ended_within(END_S) == 0


def _checkpoint_held(tmp_path, kind, **more):
    """A workspace whose task waits for a git that does not answer: the checkpoint is being taken."""
    held = GitStandin(tmp_path)
    if kind == "hosted":
        ws = Ws(tmp_path, "busy", standin=held, **more)
    else:
        ws = Ws(tmp_path, builtin="TOOL write_file old.txt\nthe run's text\n@@END@@TURN@@DONE ok", standin=held, **more)
    held.hold_family(gui_owner.CHECKPOINT_BOX)
    return ws, held


# @scenario SC-ai-quit-at-work-05
@pytest.mark.parametrize("kind", ["request", pytest.param("hosted", marks=HOSTED)])
def test_a_quit_while_the_checkpoint_is_taken_keeps_the_task_he_typed(tmp_path, kind):
    """The checkpoint is a part of the task's start: Alt-X is answered when it is taken, with the question
    about the work, and after Cancel the task starts and does what he asked for."""
    ws, held = _checkpoint_held(tmp_path, kind)
    with ws.start() as s:
        ws.ask()
        assert wait_screen(s, CHECKPOINT, 30), shown(s)
        s.key(ALT_X, delay=0.2)
        assert wait_screen(s, QUIT_AFTER, 10), shown(s)
        held.release()
        assert AT_WORK in ws.quit_question(), shown(s)
        s.key("\r", delay=0.3)
        assert wait_until(s, lambda: (ws.dir / "old.txt").read_text() != OLD, 60, what="the task's work"), shown(s)
        assert s.proc.poll() is None


# @scenario SC-ai-quit-at-work-08
@pytest.mark.parametrize("kind", ["request", pytest.param("hosted", marks=HOSTED)])
@pytest.mark.parametrize("ends", ["esc", "limit"])
def test_a_checkpoint_that_is_not_taken_ends_no_editor_after_one_alt_x(tmp_path, ends, kind):
    """The box promised him a question.  Git never answers, and the checkpoint ends by his Esc or by the tool
    limit: there is no task to ask about, so he stays, the pane says that nothing was started, and the next
    Alt-X is a new one."""
    more = gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", 8) if ends == "limit" else {}
    ws, held = _checkpoint_held(tmp_path, kind, **more)
    with ws.start() as s:
        ws.ask()
        assert wait_screen(s, CHECKPOINT, 30), shown(s)
        s.key(ALT_X, delay=0.2)
        assert wait_screen(s, QUIT_AFTER, 10), shown(s)
        if ends == "esc":
            s.key(ESC, delay=0.0)
        assert wait_until(s, lambda: "checkpoint stopped by=" in ws.trace(), 40, what="the checkpoint's end"), shown(s)
        assert wait_until(s, lambda: QUIT_AFTER not in shown(s), 10, what="the box to close"), shown(s)
        s._drain(1.5)                           # the loop's next turns, where the quit would come
        assert s.alive(), "one Alt-X and an Esc, or a git that hangs, ended the editor"
        assert "wait leave asked" not in ws.trace()
        held.release()
    assert (ws.dir / "old.txt").read_text() == OLD


# @scenario SC-ai-quit-at-work-06
def test_a_second_alt_x_leaves_without_waiting_for_the_checkpoint(tmp_path):
    """Git does not answer: he need not wait for it to leave, and nothing was started."""
    ws, held = _checkpoint_held(tmp_path, "request")
    with ws.start() as s:
        ws.ask()
        assert wait_screen(s, CHECKPOINT, 30), shown(s)
        s.key(ALT_X, delay=0.2)
        assert wait_screen(s, QUIT_AFTER, 10), shown(s)
        s.key(ALT_X, delay=0.0)
        assert s.ended_within(END_S) == 0
        held.release()
    assert (ws.dir / "old.txt").read_text() == OLD


# @scenario SC-ai-quit-at-work-07
@pytest.mark.parametrize("kind", ["request", "command after a write", "build", pytest.param("hosted", marks=HOSTED)])
def test_closing_the_window_of_a_task_asks_before_it_ends_it(tmp_path, kind):
    """Ctrl-W says nothing about the task: he is asked, Enter keeps the window and the work, and the other
    button ends both.  The editor stays, with what the task changed waiting for his review."""
    ws, begin = _at_work(tmp_path, kind, True)
    with ws.start() as s:
        begin(s)
        in_his_file(s)
        s.key(CTRL_W, delay=0.5)
        assert wait_screen(s, ENDS_WITH_WINDOW, 20), shown(s)
        s.key("\r", delay=0.5)
        assert wait_until(s, lambda: ENDS_WITH_WINDOW not in shown(s), 20, what="the box to close"), shown(s)
        assert "target gone" not in ws.trace(), "Enter ended the task"
        s.key(CTRL_W, delay=0.5)
        assert wait_screen(s, ENDS_WITH_WINDOW, 20), "the window or its task is gone:\n" + shown(s)
        s.key("e", delay=0.5)
        assert wait_until(s, lambda: "target gone" in ws.trace(), 20, what="the task's end"), shown(s)
        assert s.proc.poll() is None
        if kind in ("command after a write", "hosted"):
            ws.owed()


# @scenario SC-ai-quit-at-work-04
@requires("enable-ai-agent-host")
def test_a_hosted_session_between_two_turns_is_not_at_work(tmp_path):
    """The engine waits for his next words: nothing is cut off, so the quit says only what waits for him."""
    ws = Ws(tmp_path, "ends-turns")
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-1500:]
        assert AT_WORK not in _quit_question(ws, s), shown(s)
        s.key(QUIT, delay=0.0)
        assert s.ended_within(END_S) == 0
